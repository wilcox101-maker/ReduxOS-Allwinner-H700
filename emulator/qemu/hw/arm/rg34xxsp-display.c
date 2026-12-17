/*
 * Anbernic RG34XX-SP display path: Allwinner DE33 display engine (clock unit,
 * "top", mixer 0), TCON TOP, LCD TCON0 and the sun50i IOMMU in front of the
 * mixer, with a QEMU graphic console that shows what the mixer scans out to
 * the 720x480 RGB panel.
 *
 * Written from the Linux drivers at torvalds/linux 97d73c8 (the ReduxOS pin):
 *   drivers/gpu/drm/sun4i/sun8i_mixer.[ch], sun8i_ui_layer.[ch],
 *   sun8i_vi_layer.[ch], sun8i_vi_scaler.[ch], sun4i_tcon.[ch],
 *   sun8i_tcon_top.[ch], drivers/clk/sunxi-ng/ccu-sun8i-de2.c and
 *   drivers/iommu/sun50i-iommu.c.
 * Desk work only: nothing here was checked against hardware. Reset values of
 * these blocks are not in any source read; every register resets to 0, which
 * is safe because the drivers initialise what they use.
 *
 * Not modelled: YUV formats of the VI channel, colour-space conversion,
 * the scaler's filter (scaled layers are drawn nearest-neighbour), colour
 * keying, the blender MODE and PREMULTIPLY registers, dithering (FRM), the
 * TCON line and TRI interrupts, TCON1, LVDS, and the dot clock rate (the frame
 * rate is fixed at 60 Hz).
 *
 * Copyright (c) 2026 The ReduxOS project
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "qemu/bswap.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "qemu/units.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/arm/rg34xxsp.h"
#include "migration/vmstate.h"
#include "system/memory.h"
#include "system/runstate.h"
#include "ui/console.h"

OBJECT_DECLARE_SIMPLE_TYPE(RgDisplayState, RG_DISPLAY)

/* ---- DE33: offsets inside bus@1000000 (DT nodes of series 984067) ---- */

#define DE_REGION_SIZE          (4 * MiB)
#define DE_NREGS                (DE_REGION_SIZE / 4)

/* mixer "top" at 0x8100: sun8i_mixer.h GLOBAL_CTL, SUN50I GLOBAL_SIZE */
#define DE_TOP_GLOBAL_CTL       0x008100
#define DE_TOP_GLOBAL_CTL_RT_EN BIT(0)
#define DE_TOP_GLOBAL_SIZE      0x008108

/* mixer "layers" at 0x100000: sun8i_mixer.h sun8i_channel_base(), DE33 case */
#define DE_CH_BASE(ch)          (0x100000 + 0x1000 + (ch) * 0x20000)
/* sun8i_ui_layer.h SUN8I_MIXER_CHAN_UI_LAYER_*, overlay 0 */
#define CH_ATTR                 0x00
#define CH_ATTR_EN              BIT(0)
#define CH_ATTR_ALPHA_MODE(v)   (((v) >> 1) & 3)
#define CH_ATTR_FBFMT(v)        (((v) >> 8) & 0x1f)
#define CH_ATTR_VI_RGB_MODE     BIT(15)     /* sun8i_vi_layer.h */
#define CH_ATTR_ALPHA(v)        ((v) >> 24)
#define CH_SIZE                 0x04
#define CH_UI_PITCH             0x0c
#define CH_UI_TOP_LADDR         0x10
/* sun8i_vi_layer.h SUN8I_MIXER_CHAN_VI_LAYER_PITCH/TOP_LADDR, plane 0 */
#define CH_VI_PITCH             0x0c
#define CH_VI_TOP_LADDR         0x18
/* sun8i_vi_scaler.c sun8i_vi_scaler_base(): 0x4000 + 0x20000 * channel */
#define CH_VSU_CTRL             0x3000
#define CH_VSU_CTRL_EN          BIT(0)
#define CH_VSU_OUTSIZE          0x3040

#define ALPHA_MODE_PIXEL        0
#define ALPHA_MODE_LAYER        1
#define ALPHA_MODE_COMBINED     2

/* mixer "display" at 0x280000, blender at +0x1000 (sun8i_blender_base()) */
#define DE_BLD                  0x281000
#define BLD_PIPE_CTL            (DE_BLD + 0x00)
#define BLD_PIPE_CTL_FC_EN(p)   BIT(p)
#define BLD_PIPE_CTL_EN(p)      BIT(8 + (p))
#define BLD_FCOLOR(p)           (DE_BLD + 0x04 + 0x10 * (p))
#define BLD_INSIZE(p)           (DE_BLD + 0x08 + 0x10 * (p))
#define BLD_COORD(p)            (DE_BLD + 0x0c + 0x10 * (p))
#define BLD_ROUTE               (DE_BLD + 0x80)
#define BLD_BKCOLOR             (DE_BLD + 0x88)

/* sun8i_mixer.c sun50i_h616_mixer0_cfg: vi_num 1, ui_num 3, map {0, 6, 7, 8} */
#define RG_NUM_PIPES            4
#define RG_NUM_VI               1
static const uint8_t rg_channel_map[RG_NUM_PIPES] = { 0, 6, 7, 8 };

/* ---- TCON TOP: sun8i_tcon_top.h ---- */

#define TOP_NREGS               (0x1000 / 4)
#define TOP_PORT_SEL            0x1c
#define TOP_PORT_DE0_MSK        0x3         /* TCON fed by mixer 0 */
#define TOP_LAST_KNOWN          0xff

/* ---- LCD TCON0: sun4i_tcon.h ---- */

#define TCON_NREGS              (0x1000 / 4)
#define TCON_GCTL               0x00
#define TCON_GCTL_ENABLE        BIT(31)
#define TCON_GINT0              0x04
#define TCON_GINT0_VBLANK_EN0   BIT(31)
#define TCON_GINT0_VBLANK_INT0  BIT(15)
/* interrupt flags 15:10 (vblank 0/1, line 0/1, TRI finish/counter) */
#define TCON_GINT0_FLAGS        0x0000fc00
#define TCON0_CTL               0x40
#define TCON0_CTL_ENABLE        BIT(31)
#define TCON0_BASIC0            0x48
#define TCON_MAX_REGISTER       0x800       /* sun4i_tcon_regmap_config */

/* The model has no dot clock; 60 Hz is the panel mode's nominal rate */
#define RG_FRAME_NS             (NANOSECONDS_PER_SECOND / 60)

/* ---- IOMMU: drivers/iommu/sun50i-iommu.c ---- */

#define IOMMU_REGION_SIZE       0x10000
#define IOMMU_NREGS             (0x400 / 4)
#define IOMMU_ENABLE            0x020
#define IOMMU_ENABLE_ENABLE     BIT(0)
#define IOMMU_BYPASS            0x030
#define IOMMU_TTB               0x050
#define IOMMU_TLB_FLUSH         0x080
#define IOMMU_TLB_IVLD_ENABLE   0x098
#define IOMMU_PC_IVLD_ENABLE    0x0a8
#define IOMMU_DM_AUT_CTRL(d)    (0x0b0 + ((d) / 2) * 4)
#define IOMMU_DM_AUT_RD_UNAVAIL(d, m)   (1u << ((((d) & 1) * 16) + ((m) * 2)))
#define IOMMU_INT_ENABLE        0x100
#define IOMMU_INT_CLR           0x104
#define IOMMU_INT_STA           0x108
#define IOMMU_INT_ERR_ADDR(m)   (0x110 + (m) * 4)
#define IOMMU_INT_ERR_ADDR_L1   0x130
#define IOMMU_INT_ERR_ADDR_L2   0x134
#define IOMMU_INT_ERR_DATA(m)   (0x150 + (m) * 4)
#define IOMMU_L1PG_INT          0x180
#define IOMMU_L2PG_INT          0x184
#define IOMMU_INT_INVALID_L2PG  BIT(17)
#define IOMMU_INT_INVALID_L1PG  BIT(16)
#define IOMMU_INT_MASK          0x0003003f

#define IOMMU_PAGE_SIZE         0x1000
#define IOMMU_DTE_VALID(dte)    (((dte) & 3) == 1)  /* SUN50I_DTE_PT_VALID */
#define IOMMU_DTE_PT(dte)       ((dte) & 0xfffffc00)
#define IOMMU_PTE_VALID         BIT(1)              /* SUN50I_PTE_PAGE_VALID */
#define IOMMU_PTE_ACI(pte)      (((pte) >> 4) & 0xf)
#define IOMMU_PTE_PAGE(pte)     ((pte) & 0xfffff000)

/* The mixer is IOMMU master 0: `iommus = <&iommu 0>` in the ReduxOS tree */
#define RG_MIXER_MASTER         0

/* ---- model limits ---- */

#define RG_DEF_WIDTH            720
#define RG_DEF_HEIGHT           480
#define RG_MIN_DIM              16
#define RG_MAX_DIM              2048
/* sun4i_framebuffer.c: mode_config.max_width/height = 8192 */
#define RG_MAX_SRC_DIM          8192
#define RG_FETCH_BYTES          (RG_MAX_SRC_DIM * 4)
#define RG_MAX_BAD_SPANS        (RG_FETCH_BYTES / IOMMU_PAGE_SIZE + 2)
#define RG_BLACK                0xff000000u

typedef struct RgPixFmt {
    uint8_t bytes;      /* bytes per pixel; 0 = no such format */
    uint8_t a_sh, a_bits, r_sh, r_bits, g_sh, g_bits, b_sh, b_bits;
} RgPixFmt;

/*
 * Index = the ATTR format code, sun8i_mixer.h SUN8I_MIXER_FBFMT_*. The layout
 * of each is that of the DRM fourcc the driver pairs it with (sun8i_mixer.c
 * de2_formats[]): a little-endian word, components named from its top bit.
 */
static const RgPixFmt rg_pix_fmt[32] = {
    [0]  = { 4, 24,  8, 16,  8,  8,  8,  0,  8 },   /* ARGB8888 */
    [1]  = { 4, 24,  8,  0,  8,  8,  8, 16,  8 },   /* ABGR8888 */
    [2]  = { 4,  0,  8, 24,  8, 16,  8,  8,  8 },   /* RGBA8888 */
    [3]  = { 4,  0,  8,  8,  8, 16,  8, 24,  8 },   /* BGRA8888 */
    [4]  = { 4,  0,  0, 16,  8,  8,  8,  0,  8 },   /* XRGB8888 */
    [5]  = { 4,  0,  0,  0,  8,  8,  8, 16,  8 },   /* XBGR8888 */
    [6]  = { 4,  0,  0, 24,  8, 16,  8,  8,  8 },   /* RGBX8888 */
    [7]  = { 4,  0,  0,  8,  8, 16,  8, 24,  8 },   /* BGRX8888 */
    [8]  = { 3,  0,  0, 16,  8,  8,  8,  0,  8 },   /* RGB888 */
    [9]  = { 3,  0,  0,  0,  8,  8,  8, 16,  8 },   /* BGR888 */
    [10] = { 2,  0,  0, 11,  5,  5,  6,  0,  5 },   /* RGB565 */
    [11] = { 2,  0,  0,  0,  5,  5,  6, 11,  5 },   /* BGR565 */
    [12] = { 2, 12,  4,  8,  4,  4,  4,  0,  4 },   /* ARGB4444 */
    [13] = { 2, 12,  4,  0,  4,  4,  4,  8,  4 },   /* ABGR4444 */
    [14] = { 2,  0,  4, 12,  4,  8,  4,  4,  4 },   /* RGBA4444 */
    [15] = { 2,  0,  4,  4,  4,  8,  4, 12,  4 },   /* BGRA4444 */
    [16] = { 2, 15,  1, 10,  5,  5,  5,  0,  5 },   /* ARGB1555 */
    [17] = { 2, 15,  1,  0,  5,  5,  5, 10,  5 },   /* ABGR1555 */
    [18] = { 2,  0,  1, 11,  5,  6,  5,  1,  5 },   /* RGBA5551 */
    [19] = { 2,  0,  1,  1,  5,  6,  5, 11,  5 },   /* BGRA5551 */
    [20] = { 4, 30,  2, 20, 10, 10, 10,  0, 10 },   /* ARGB2101010 */
    [21] = { 4, 30,  2,  0, 10, 10, 10, 20, 10 },   /* ABGR2101010 */
    [22] = { 4,  0,  2, 22, 10, 12, 10,  2, 10 },   /* RGBA1010102 */
    [23] = { 4,  0,  2,  2, 10, 12, 10, 22, 10 },   /* BGRA1010102 */
};

/* One blender pipe as decoded for a frame */
typedef struct RgPipe {
    bool enabled;           /* PIPE_CTL enable bit */
    bool fill;              /* PIPE_CTL fill-colour bit */
    bool layer;             /* a routed, enabled layer in a drawable format */
    bool opaque;            /* no per-pixel or global alpha to apply */
    bool scaled;
    uint32_t fcolor;
    int x, y, w, h;         /* destination rectangle on the screen */
    const RgPixFmt *fmt;
    uint32_t addr, pitch;
    int src_w, src_h;       /* what is fetched */
    int out_w, out_h;       /* what is drawn (differs when scaled) */
    unsigned alpha_mode, alpha;
} RgPipe;

enum { RG_FAULT_NONE, RG_FAULT_L1, RG_FAULT_L2, RG_FAULT_PERM };

struct RgDisplayState {
    SysBusDevice parent_obj;

    MemoryRegion de_iomem, top_iomem, tcon_iomem, iommu_iomem;
    qemu_irq tcon_irq, iommu_irq;
    MemoryRegion *dma_mr;
    AddressSpace dma_as;
    QemuConsole *con;
    QEMUTimer *vblank_timer;
    bool ignore_backlight;

    /* guest-visible state */
    uint32_t *de;               /* DE_NREGS words, flat */
    uint32_t de_nregs;
    uint32_t tcon_top[TOP_NREGS];
    uint32_t tcon[TCON_NREGS];
    uint32_t iommu[IOMMU_NREGS];
    uint32_t backlight;         /* 0..255 from the PWM */
    uint32_t frame_seq;         /* vblank ticks since reset */
    uint32_t fault_streak;      /* frames in a row that hit a bad mapping */
    int64_t next_vblank;

    /* drawing state, rebuilt as needed */
    int width, height;          /* console size the model wants */
    bool invalidate;
    bool blanked;
    bool yuv_logged;
    uint32_t drawn_seq;
    uint8_t *fetch;             /* RG_FETCH_BYTES of raw source pixels */
    uint32_t *src_argb;         /* RG_MAX_SRC_DIM converted source pixels */
    uint32_t *row_argb;         /* RG_MAX_DIM pixels of one layer row */
    uint32_t *line;             /* RG_MAX_DIM composed output pixels */
    struct {
        uint32_t off, len;
    } bad[RG_MAX_BAD_SPANS];
    unsigned nbad;
    struct {
        bool dte_valid, page_valid, page_ok;
        uint32_t dte_idx, dte, page, phys;
    } walk;                     /* translations cached within one frame */
    struct {
        int kind;
        uint32_t iova, data;
    } fault;                    /* first bad translation of the frame */
};

static inline uint32_t rg_de(RgDisplayState *s, uint32_t offset)
{
    return s->de[offset >> 2];
}

/* ------------------------------------------------------------------------- */
/* IOMMU                                                                     */
/* ------------------------------------------------------------------------- */

static void rg_iommu_update_irq(RgDisplayState *s)
{
    /* sun50i-iommu.c sun50i_iommu_irq(): faults only, gated by INT_ENABLE */
    qemu_set_irq(s->iommu_irq, (s->iommu[IOMMU_INT_STA >> 2] &
                                s->iommu[IOMMU_INT_ENABLE >> 2] &
                                IOMMU_INT_MASK) != 0);
}

/*
 * The mixer's addresses are translated while the IOMMU is enabled
 * (sun50i_iommu_enable() ends with ENABLE = 1; the ReduxOS device tree notes
 * that the H616 IOMMU then translates every master). The driver writes
 * BYPASS = 0; that a set bit m bypasses master m is inferred from the
 * register's name, no source read says so.
 */
static bool rg_iommu_active(RgDisplayState *s)
{
    return (s->iommu[IOMMU_ENABLE >> 2] & IOMMU_ENABLE_ENABLE) &&
           !(s->iommu[IOMMU_BYPASS >> 2] & BIT(RG_MIXER_MASTER));
}

static uint32_t rg_iommu_ld_entry(RgDisplayState *s, hwaddr addr)
{
    uint8_t buf[4];

    /* 32-bit little-endian entries in guest RAM; unreadable = not valid */
    if (address_space_read(&s->dma_as, addr, MEMTXATTRS_UNSPECIFIED,
                           buf, sizeof(buf)) != MEMTX_OK) {
        return 0;
    }
    return ldl_le_p(buf);
}

static void rg_iommu_note_fault(RgDisplayState *s, int kind, uint32_t iova,
                                uint32_t data)
{
    if (s->fault.kind == RG_FAULT_NONE) {
        s->fault.kind = kind;
        s->fault.iova = iova;
        s->fault.data = data;
    }
}

/*
 * Two-level walk, the same as sun50i-iommu.c sun50i_iommu_iova_to_phys():
 * iova 31:20 indexes the 4096-entry directory at TTB, 19:12 a 256-entry
 * page table, 11:0 is the offset in a 4 KiB page. The model keeps no TLB
 * across frames, only the last directory entry and page within one frame.
 */
static bool rg_iommu_translate(RgDisplayState *s, uint32_t iova, hwaddr *phys)
{
    uint32_t dti = iova >> 20, page = iova >> 12;
    uint32_t dte, pte, aci;

    if (s->walk.page_valid && s->walk.page == page) {
        *phys = (hwaddr)s->walk.phys | (iova & (IOMMU_PAGE_SIZE - 1));
        return s->walk.page_ok;
    }
    s->walk.page_valid = true;
    s->walk.page = page;
    s->walk.page_ok = false;

    if (!s->walk.dte_valid || s->walk.dte_idx != dti) {
        hwaddr ttb = s->iommu[IOMMU_TTB >> 2] & ~3u;

        s->walk.dte = rg_iommu_ld_entry(s, ttb + (hwaddr)dti * 4);
        s->walk.dte_idx = dti;
        s->walk.dte_valid = true;
    }
    dte = s->walk.dte;
    if (!IOMMU_DTE_VALID(dte)) {
        rg_iommu_note_fault(s, RG_FAULT_L1, iova, dte);
        return false;
    }
    pte = rg_iommu_ld_entry(s, (hwaddr)IOMMU_DTE_PT(dte) + (page & 0xff) * 4);
    if (!(pte & IOMMU_PTE_VALID)) {
        rg_iommu_note_fault(s, RG_FAULT_L2, iova, pte);
        return false;
    }
    /*
     * Permission domain of the page: sun50i-iommu.c IOMMU_DM_AUT_CTRL_REG()
     * and IOMMU_DM_AUT_CTRL_RD_UNAVAIL(). The mixer only reads.
     */
    aci = IOMMU_PTE_ACI(pte);
    if (s->iommu[IOMMU_DM_AUT_CTRL(aci) >> 2] &
        IOMMU_DM_AUT_RD_UNAVAIL(aci, RG_MIXER_MASTER)) {
        rg_iommu_note_fault(s, RG_FAULT_PERM, iova, pte);
        return false;
    }
    s->walk.phys = IOMMU_PTE_PAGE(pte);
    s->walk.page_ok = true;
    *phys = (hwaddr)s->walk.phys | (iova & (IOMMU_PAGE_SIZE - 1));
    return true;
}

/*
 * Latch the frame's first bad translation the way sun50i_iommu_irq() reads
 * it back: INT_STA bit 16/17 with ERR_ADDR_L1/L2 and the blamed master in
 * L1PG_INT/L2PG_INT (sun50i_iommu_handle_pt_irq()), or the master's own bit
 * with ERR_ADDR(m)/ERR_DATA(m) (sun50i_iommu_handle_perm_irq()).
 *
 * Model-only rule: a fault is reported once two composed frames in a row hit
 * one. The model samples the layer registers at an arbitrary moment, also
 * between the driver's ATTR and TOP_LADDR writes of one plane update
 * (sun8i_ui_layer.c sun8i_ui_layer_atomic_update()), where the old address
 * may already be unmapped; hardware fetches a frame at a time.
 */
static void rg_iommu_report_fault(RgDisplayState *s)
{
    uint32_t *r = s->iommu;

    if (s->fault.kind == RG_FAULT_NONE) {
        s->fault_streak = 0;
        return;
    }
    if (s->fault_streak < 1) {
        s->fault_streak++;
        return;
    }
    if (r[IOMMU_INT_STA >> 2] & IOMMU_INT_MASK) {
        return;     /* an earlier fault is still waiting for the handler */
    }
    switch (s->fault.kind) {
    case RG_FAULT_L1:
        r[IOMMU_INT_ERR_ADDR_L1 >> 2] = s->fault.iova;
        r[IOMMU_L1PG_INT >> 2] |= BIT(RG_MIXER_MASTER);
        r[IOMMU_INT_STA >> 2] |= IOMMU_INT_INVALID_L1PG;
        break;
    case RG_FAULT_L2:
        r[IOMMU_INT_ERR_ADDR_L2 >> 2] = s->fault.iova;
        r[IOMMU_L2PG_INT >> 2] |= BIT(RG_MIXER_MASTER);
        r[IOMMU_INT_STA >> 2] |= IOMMU_INT_INVALID_L2PG;
        break;
    default:
        r[IOMMU_INT_ERR_ADDR(RG_MIXER_MASTER) >> 2] = s->fault.iova;
        r[IOMMU_INT_ERR_DATA(RG_MIXER_MASTER) >> 2] = s->fault.data;
        r[IOMMU_INT_STA >> 2] |= BIT(RG_MIXER_MASTER);
        break;
    }
    rg_iommu_update_irq(s);
}

/*
 * include/hw/arm/rg34xxsp.h: one address of another IOMMU master (the video
 * engine is master 3, sun50i-h616.dtsi `iommus = <&iommu 3>`). The same
 * walk as above without the per-frame cache, with the write permission of
 * sun50i-iommu.c IOMMU_DM_AUT_CTRL_WR_UNAVAIL() for a write. A fault is
 * latched at once, in the registers sun50i_iommu_irq() reads.
 */
static RgDisplayState *rg_iommu_dev;

bool rg34xxsp_iommu_translate(unsigned master, uint32_t iova, bool write,
                              hwaddr *phys)
{
    RgDisplayState *s = rg_iommu_dev;
    uint32_t *r, dte, pte = 0, aci, sta;

    if (!s || !(s->iommu[IOMMU_ENABLE >> 2] & IOMMU_ENABLE_ENABLE) ||
        (s->iommu[IOMMU_BYPASS >> 2] & BIT(master))) {
        *phys = iova;
        return true;
    }
    r = s->iommu;
    dte = rg_iommu_ld_entry(s, (hwaddr)(r[IOMMU_TTB >> 2] & ~3u) +
                            (hwaddr)(iova >> 20) * 4);
    if (!IOMMU_DTE_VALID(dte)) {
        sta = IOMMU_INT_INVALID_L1PG;
    } else {
        pte = rg_iommu_ld_entry(s, (hwaddr)IOMMU_DTE_PT(dte) +
                                ((iova >> 12) & 0xff) * 4);
        aci = IOMMU_PTE_ACI(pte);
        if (!(pte & IOMMU_PTE_VALID)) {
            sta = IOMMU_INT_INVALID_L2PG;
        } else if (r[IOMMU_DM_AUT_CTRL(aci) >> 2] &
                   (IOMMU_DM_AUT_RD_UNAVAIL(aci, master) << (write ? 1 : 0))) {
            sta = BIT(master);
        } else {
            *phys = (hwaddr)IOMMU_PTE_PAGE(pte) | (iova & (IOMMU_PAGE_SIZE - 1));
            return true;
        }
    }
    if (!(r[IOMMU_INT_STA >> 2] & IOMMU_INT_MASK)) {
        if (sta == IOMMU_INT_INVALID_L1PG) {
            r[IOMMU_INT_ERR_ADDR_L1 >> 2] = iova;
            r[IOMMU_L1PG_INT >> 2] |= BIT(master);
        } else if (sta == IOMMU_INT_INVALID_L2PG) {
            r[IOMMU_INT_ERR_ADDR_L2 >> 2] = iova;
            r[IOMMU_L2PG_INT >> 2] |= BIT(master);
        } else {
            r[IOMMU_INT_ERR_ADDR(master) >> 2] = iova;
            r[IOMMU_INT_ERR_DATA(master) >> 2] = pte;
        }
        r[IOMMU_INT_STA >> 2] |= sta;
        rg_iommu_update_irq(s);
    }
    return false;
}

static uint64_t rg_iommu_read(void *opaque, hwaddr offset, unsigned size)
{
    RgDisplayState *s = opaque;

    if (offset >= IOMMU_NREGS * 4) {
        qemu_log_mask(LOG_UNIMP, "rg34xxsp-iommu: read of 0x%" HWADDR_PRIx
                      "\n", offset);
        return 0;
    }
    if (offset == IOMMU_INT_CLR) {
        return 0;
    }
    return s->iommu[offset >> 2];
}

static void rg_iommu_write(void *opaque, hwaddr offset, uint64_t val,
                           unsigned size)
{
    RgDisplayState *s = opaque;
    uint32_t *r = s->iommu;

    if (offset >= IOMMU_NREGS * 4) {
        qemu_log_mask(LOG_UNIMP, "rg34xxsp-iommu: write of 0x%" HWADDR_PRIx
                      "\n", offset);
        return;
    }
    switch (offset) {
    case IOMMU_TLB_FLUSH:
    case IOMMU_TLB_IVLD_ENABLE:
    case IOMMU_PC_IVLD_ENABLE:
        /*
         * sun50i_iommu_flush_all_tlb(), sun50i_iommu_zap_iova() and
         * sun50i_iommu_zap_ptw_cache() write a trigger, then poll the same
         * register until it reads 0. There is no TLB here: done at once.
         */
        r[offset >> 2] = 0;
        break;
    case IOMMU_INT_CLR:
        /* sun50i_iommu_irq(): iommu_write(INT_CLR, status) acks the fault */
        r[IOMMU_INT_STA >> 2] &= ~(uint32_t)val;
        /* inferred: the blame registers clear with their status bit */
        if (val & IOMMU_INT_INVALID_L1PG) {
            r[IOMMU_L1PG_INT >> 2] = 0;
        }
        if (val & IOMMU_INT_INVALID_L2PG) {
            r[IOMMU_L2PG_INT >> 2] = 0;
        }
        rg_iommu_update_irq(s);
        break;
    case IOMMU_INT_STA:
    case IOMMU_INT_ERR_ADDR(0) ... IOMMU_INT_ERR_ADDR_L2:
    case IOMMU_INT_ERR_DATA(0) ... IOMMU_INT_ERR_DATA(7):
    case IOMMU_L1PG_INT:
    case IOMMU_L2PG_INT:
        /* status the driver only reads (sun50i_iommu_irq()): read-only */
        break;
    case IOMMU_INT_ENABLE:
        r[offset >> 2] = val;
        rg_iommu_update_irq(s);
        break;
    default:
        /*
         * RESET, ENABLE, BYPASS, AUTO_GATING, TTB, TLB_PREFETCH, DM_AUT_CTRL,
         * the invalidation addresses: storage, used when a frame is drawn.
         */
        r[offset >> 2] = val;
        break;
    }
}

static const MemoryRegionOps rg_iommu_ops = {
    .read = rg_iommu_read,
    .write = rg_iommu_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
    .impl = { .min_access_size = 4, .max_access_size = 4 },
};

/* ------------------------------------------------------------------------- */
/* LCD TCON0                                                                 */
/* ------------------------------------------------------------------------- */

static bool rg_tcon_enabled(RgDisplayState *s)
{
    /*
     * sun4i_tcon.c sun4i_tcon_set_status(): GCTL TCON_ENABLE, then
     * sun4i_tcon_channel_set_status(): TCON0_CTL TCON_ENABLE
     */
    return (s->tcon[TCON_GCTL >> 2] & TCON_GCTL_ENABLE) &&
           (s->tcon[TCON0_CTL >> 2] & TCON0_CTL_ENABLE);
}

static void rg_tcon_update_irq(RgDisplayState *s)
{
    uint32_t gint0 = s->tcon[TCON_GINT0 >> 2];

    /* sun4i_tcon.h SUN4I_TCON_GINT0_VBLANK_ENABLE(0) and _VBLANK_INT(0) */
    qemu_set_irq(s->tcon_irq, (gint0 & TCON_GINT0_VBLANK_EN0) &&
                              (gint0 & TCON_GINT0_VBLANK_INT0));
}

static void rg_tcon_update_timer(RgDisplayState *s)
{
    if (!rg_tcon_enabled(s)) {
        timer_del(s->vblank_timer);
    } else if (!timer_pending(s->vblank_timer)) {
        s->next_vblank = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + RG_FRAME_NS;
        timer_mod(s->vblank_timer, s->next_vblank);
    }
}

static void rg_tcon_vblank(void *opaque)
{
    RgDisplayState *s = opaque;
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

    if (!rg_tcon_enabled(s)) {
        return;
    }
    /* one frame went out: sun4i_tcon_handler() looks for this flag */
    s->frame_seq++;
    s->tcon[TCON_GINT0 >> 2] |= TCON_GINT0_VBLANK_INT0;
    rg_tcon_update_irq(s);

    s->next_vblank += RG_FRAME_NS;
    if (s->next_vblank <= now) {
        s->next_vblank = now + RG_FRAME_NS;
    }
    timer_mod(s->vblank_timer, s->next_vblank);
}

static uint64_t rg_tcon_read(void *opaque, hwaddr offset, unsigned size)
{
    RgDisplayState *s = opaque;

    /*
     * The driver's regmap has no cache (sun4i_tcon_regmap_config), so each
     * regmap_update_bits() reads back what was written. No ID register.
     */
    return s->tcon[offset >> 2];
}

static void rg_tcon_write(void *opaque, hwaddr offset, uint64_t val,
                          unsigned size)
{
    RgDisplayState *s = opaque;
    uint32_t old = s->tcon[offset >> 2];
    bool was_enabled = rg_tcon_enabled(s);

    if (offset > TCON_MAX_REGISTER) {
        qemu_log_mask(LOG_UNIMP, "rg34xxsp-tcon: write of 0x%" HWADDR_PRIx
                      "\n", offset);
    }
    switch (offset) {
    case TCON_GINT0:
        /*
         * Enable bits are plain storage (sun4i_tcon_enable_vblank()).
         * Flags: sun4i_tcon_handler() acknowledges with
         * regmap_update_bits(GINT0, VBLANK_INT(0) | VBLANK_INT(1) |
         * TRI_FINISH_INT, 0), that is, it writes the flags back as 0 and
         * everything else as read. So a flag is cleared by writing 0.
         * Inferred, no source read states it: writing 1 keeps a set flag
         * and never sets a clear one, which is what keeps the enable path
         * (it writes the flags back as it read them) from raising one.
         */
        val = (val & ~TCON_GINT0_FLAGS) | (old & val & TCON_GINT0_FLAGS);
        s->tcon[offset >> 2] = val;
        rg_tcon_update_irq(s);
        break;
    case TCON_GCTL:
    case TCON0_CTL:
        s->tcon[offset >> 2] = val;
        if (rg_tcon_enabled(s) != was_enabled) {
            rg_tcon_update_timer(s);
            s->invalidate = true;
        }
        break;
    default:
        /* timings, polarity, tristate, dot clock divider and gate: storage */
        s->tcon[offset >> 2] = val;
        break;
    }
}

static const MemoryRegionOps rg_tcon_ops = {
    .read = rg_tcon_read,
    .write = rg_tcon_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
    .impl = { .min_access_size = 4, .max_access_size = 4 },
};

/* ------------------------------------------------------------------------- */
/* TCON TOP                                                                  */
/* ------------------------------------------------------------------------- */

static uint64_t rg_top_read(void *opaque, hwaddr offset, unsigned size)
{
    RgDisplayState *s = opaque;

    /*
     * sun8i_tcon_top.c: PORT_SEL (0x1c) is read-modify-written by
     * sun8i_tcon_top_de_config(), GATE_SRC (0x20) by the tcon-tv0 gate
     * clock and sun8i_tcon_top_set_hdmi_src(). No ID register, no polling.
     */
    return s->tcon_top[offset >> 2];
}

static void rg_top_write(void *opaque, hwaddr offset, uint64_t val,
                         unsigned size)
{
    RgDisplayState *s = opaque;

    if (offset > TOP_LAST_KNOWN) {
        qemu_log_mask(LOG_UNIMP, "rg34xxsp-tcon-top: write of 0x%"
                      HWADDR_PRIx "\n", offset);
    }
    s->tcon_top[offset >> 2] = val;
    if (offset == TOP_PORT_SEL) {
        s->invalidate = true;
    }
}

static const MemoryRegionOps rg_top_ops = {
    .read = rg_top_read,
    .write = rg_top_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
    .impl = { .min_access_size = 4, .max_access_size = 4 },
};

/* ------------------------------------------------------------------------- */
/* DE33 register file                                                        */
/* ------------------------------------------------------------------------- */

static uint64_t rg_de_read(void *opaque, hwaddr offset, unsigned size)
{
    RgDisplayState *s = opaque;

    /*
     * Nothing in the DE33 path reads an ID or version or polls a bit:
     * ccu-sun8i-de2.c reads its gates, resets and dividers back, and
     * sun8i_mixer.c reads only inside regmap_update_bits() (blender PIPE_CTL
     * and OUTCTL). Every word returns the last value written.
     */
    return s->de[offset >> 2];
}

static void rg_de_write(void *opaque, hwaddr offset, uint64_t val,
                        unsigned size)
{
    RgDisplayState *s = opaque;

    /*
     * Plain storage. sun8i_mixer_commit() writes no double-buffer latch on
     * DE33 (GLOBAL_DBUFF only when de_type != DE33), so the mixer state is
     * decoded from these words each time a frame is drawn.
     */
    s->de[offset >> 2] = val;
}

static const MemoryRegionOps rg_de_ops = {
    .read = rg_de_read,
    .write = rg_de_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
    .impl = { .min_access_size = 4, .max_access_size = 4 },
};

/* ------------------------------------------------------------------------- */
/* Scan-out                                                                  */
/* ------------------------------------------------------------------------- */

static inline uint32_t rg_expand(uint32_t v, unsigned bits)
{
    switch (bits) {
    case 1:
        return v ? 0xff : 0;
    case 2:
        return v * 0x55;
    case 4:
        return v * 0x11;
    case 5:
        return (v << 3) | (v >> 2);
    case 6:
        return (v << 2) | (v >> 4);
    case 10:
        return v >> 2;
    default:
        return v;
    }
}

/* Source pixels to the working layout, 0xAARRGGBB with straight alpha */
static void rg_convert_row(const RgPixFmt *f, const uint8_t *src,
                           uint32_t *dst, int n)
{
    int i;

    if (f->bytes == 4 && f->r_bits == 8 && f->r_sh == 16 && f->b_sh == 0) {
        /* ARGB8888 and XRGB8888 already are in the working layout */
        uint32_t fix = f->a_bits ? 0 : RG_BLACK;

        for (i = 0; i < n; i++) {
            dst[i] = ldl_le_p(src + 4 * i) | fix;
        }
        return;
    }
    for (i = 0; i < n; i++, src += f->bytes) {
        uint32_t v, a = 0xff, r, g, b;

        switch (f->bytes) {
        case 2:
            v = lduw_le_p(src);
            break;
        case 3:
            v = src[0] | (src[1] << 8) | (src[2] << 16);
            break;
        default:
            v = ldl_le_p(src);
            break;
        }
        if (f->a_bits) {
            a = rg_expand((v >> f->a_sh) & ((1u << f->a_bits) - 1), f->a_bits);
        }
        r = rg_expand((v >> f->r_sh) & ((1u << f->r_bits) - 1), f->r_bits);
        g = rg_expand((v >> f->g_sh) & ((1u << f->g_bits) - 1), f->g_bits);
        b = rg_expand((v >> f->b_sh) & ((1u << f->b_bits) - 1), f->b_bits);
        dst[i] = (a << 24) | (r << 16) | (g << 8) | b;
    }
}

/* Straight-alpha source-over of colour @src (alpha @a) on opaque @dst */
static inline uint32_t rg_blend_px(uint32_t dst, uint32_t src, uint32_t a)
{
    uint32_t na = 255 - a;
    uint32_t r = (((src >> 16) & 0xff) * a + ((dst >> 16) & 0xff) * na + 127)
                 / 255;
    uint32_t g = (((src >> 8) & 0xff) * a + ((dst >> 8) & 0xff) * na + 127)
                 / 255;
    uint32_t b = ((src & 0xff) * a + (dst & 0xff) * na + 127) / 255;

    return RG_BLACK | (r << 16) | (g << 8) | b;
}

/*
 * Blend a layer row over what the lower pipes left. Alpha source per the
 * layer's ATTR alpha mode (sun8i_ui_layer.h ..._ALPHA_MODE_PIXEL / _LAYER /
 * _COMBINED). The blend equation itself is inferred: the driver programs
 * BLEND_MODE with a constant it calls "unknown magic" and never writes
 * PREMULTIPLY, so the pixels are taken as straight (not premultiplied)
 * alpha, composed source-over.
 */
static void rg_blend_row(uint32_t *dst, const uint32_t *src, int n,
                         unsigned mode, unsigned alpha)
{
    int i;

    for (i = 0; i < n; i++) {
        uint32_t a = src[i] >> 24;

        if (mode == ALPHA_MODE_LAYER) {
            a = alpha;
        } else if (mode == ALPHA_MODE_COMBINED) {
            a = (a * alpha + 127) / 255;
        }
        if (a == 0xff) {
            dst[i] = src[i] | RG_BLACK;
        } else if (a) {
            dst[i] = rg_blend_px(dst[i], src[i], a);
        }
    }
}

/*
 * Read @len bytes of framebuffer at bus address @addr. With the IOMMU in
 * the way the address is an IOVA and the pages behind it are scattered
 * (dma-iommu.c iommu_dma_alloc_remap()), so the range is translated one
 * 4 KiB page at a time. A page with no mapping, or one that is not readable
 * bus memory, reads as zeroes and is listed in s->bad[] so the caller can
 * paint it black.
 */
static void rg_fb_fetch(RgDisplayState *s, uint32_t addr, uint32_t len,
                        bool translate)
{
    uint8_t *buf = s->fetch;
    uint32_t off = 0;

    s->nbad = 0;
    while (len) {
        uint32_t chunk = MIN(len, IOMMU_PAGE_SIZE -
                                  (addr & (IOMMU_PAGE_SIZE - 1)));
        hwaddr phys = addr;
        bool ok = true;

        if (translate) {
            ok = rg_iommu_translate(s, addr, &phys);
        }
        if (ok) {
            ok = address_space_read(&s->dma_as, phys, MEMTXATTRS_UNSPECIFIED,
                                    buf + off, chunk) == MEMTX_OK;
        }
        if (!ok) {
            memset(buf + off, 0, chunk);
            if (s->nbad < RG_MAX_BAD_SPANS) {
                s->bad[s->nbad].off = off;
                s->bad[s->nbad].len = chunk;
                s->nbad++;
            }
        }
        addr += chunk;      /* a 32-bit bus address: wraps like one */
        off += chunk;
        len -= chunk;
    }
}

/* Fetch and convert @n source pixels of a layer, bad spans in opaque black */
static void rg_layer_fetch(RgDisplayState *s, const RgPipe *p, uint32_t addr,
                           int n, uint32_t *dst, bool translate)
{
    unsigned bytes = p->fmt->bytes;
    unsigned i;

    rg_fb_fetch(s, addr, n * bytes, translate);
    rg_convert_row(p->fmt, s->fetch, dst, n);
    for (i = 0; i < s->nbad; i++) {
        int first = s->bad[i].off / bytes;
        int last = MIN((s->bad[i].off + s->bad[i].len - 1) / bytes, n - 1);

        for (; first <= last; first++) {
            dst[first] = RG_BLACK;
        }
    }
}

static void rg_pipe_decode(RgDisplayState *s, int n, RgPipe *p)
{
    uint32_t pipe_ctl = rg_de(s, BLD_PIPE_CTL);
    uint32_t v, attr, base, idx;
    bool vi;

    memset(p, 0, sizeof(*p));
    /* sun8i_mixer.h SUN8I_MIXER_BLEND_PIPE_CTL_EN() / _FC_EN() */
    p->enabled = pipe_ctl & BLD_PIPE_CTL_EN(n);
    if (!p->enabled) {
        return;
    }
    p->fill = pipe_ctl & BLD_PIPE_CTL_FC_EN(n);
    p->fcolor = rg_de(s, BLD_FCOLOR(n));
    /* sun8i_mixer_commit(): COORD = y << 16 | x; INSIZE = (h-1) << 16 | w-1 */
    v = rg_de(s, BLD_COORD(n));
    p->x = (int16_t)(v & 0xffff);
    p->y = (int16_t)(v >> 16);
    v = rg_de(s, BLD_INSIZE(n));
    p->w = (v & 0xffff) + 1;
    p->h = (v >> 16) + 1;

    /*
     * ROUTE holds the driver's logical layer index, 4 bits per pipe
     * (sun8i_mixer_commit()); the layer's registers sit at the channel that
     * sun50i_h616_mixer0_cfg.map gives for it (sun8i_layers_init()). That
     * the hardware resolves the index the same way is the driver's
     * assumption. Index 3 maps to channel 8, which lies above the driver's
     * "layers" regmap, so it stays disabled in practice.
     */
    idx = (rg_de(s, BLD_ROUTE) >> (4 * n)) & 0xf;
    if (idx >= RG_NUM_PIPES) {
        return;
    }
    vi = idx < RG_NUM_VI;
    base = DE_CH_BASE(rg_channel_map[idx]);
    attr = rg_de(s, base + CH_ATTR);
    /* sun8i_ui_layer_disable() / sun8i_vi_layer_disable() write ATTR = 0 */
    if (!(attr & CH_ATTR_EN)) {
        return;
    }
    if (vi && !(attr & CH_ATTR_VI_RGB_MODE)) {
        /* sun8i_vi_layer_update_attributes(): YCbCr when RGB_MODE is clear */
        if (!s->yuv_logged) {
            qemu_log_mask(LOG_UNIMP, "rg34xxsp-display: YUV format %u on the "
                          "VI channel is not drawn\n", CH_ATTR_FBFMT(attr));
            s->yuv_logged = true;
        }
        return;
    }
    p->fmt = &rg_pix_fmt[CH_ATTR_FBFMT(attr)];
    if (!p->fmt->bytes) {
        return;
    }
    /* sun8i_ui_layer_update_coord(): SIZE = (src_h-1) << 16 | (src_w-1) */
    v = rg_de(s, base + CH_SIZE);
    p->src_w = MIN((v & 0xffff) + 1, RG_MAX_SRC_DIM);
    p->src_h = MIN((v >> 16) + 1, RG_MAX_SRC_DIM);
    /* sun8i_ui_layer_update_buffer() / sun8i_vi_layer_update_buffer() */
    p->pitch = rg_de(s, base + (vi ? CH_VI_PITCH : CH_UI_PITCH));
    p->addr = rg_de(s, base + (vi ? CH_VI_TOP_LADDR : CH_UI_TOP_LADDR));
    /*
     * sun8i_vi_scaler_enable() / sun8i_vi_scaler_setup(): VSU_CTRL bit 0
     * and VSU_OUTSIZE when source and destination sizes differ.
     */
    p->out_w = p->src_w;
    p->out_h = p->src_h;
    if (rg_de(s, base + CH_VSU_CTRL) & CH_VSU_CTRL_EN) {
        v = rg_de(s, base + CH_VSU_OUTSIZE);
        p->out_w = MIN((v & 0xffff) + 1, RG_MAX_SRC_DIM);
        p->out_h = MIN((v >> 16) + 1, RG_MAX_SRC_DIM);
        p->scaled = p->out_w != p->src_w || p->out_h != p->src_h;
    }
    /* sun8i_ui_layer_update_attributes(): alpha mode 2:1, alpha 31:24 */
    p->alpha_mode = CH_ATTR_ALPHA_MODE(attr);
    p->alpha = CH_ATTR_ALPHA(attr);
    if (p->alpha_mode == ALPHA_MODE_LAYER) {
        p->opaque = p->alpha == 0xff;
    } else if (p->alpha_mode == ALPHA_MODE_COMBINED) {
        p->opaque = !p->fmt->a_bits && p->alpha == 0xff;
    } else {
        p->opaque = !p->fmt->a_bits;
    }
    p->layer = true;
}

/* Draw what pipe @p contributes to output row @y into line[0..width) */
static void rg_pipe_draw_row(RgDisplayState *s, const RgPipe *p, int y,
                             int width, uint32_t *line, bool translate)
{
    int dy = y - p->y;
    int x0 = MAX(p->x, 0);
    int x1 = MIN(p->x + p->w, width);
    int n, col, i;
    uint32_t addr, *row;

    if (!p->enabled || dy < 0 || dy >= p->h || x0 >= x1) {
        return;
    }
    if (p->fill) {
        /*
         * sun8i_mixer_init(): "fill color of bottom plane", shown where a
         * pipe has no layer pixel. Inferred: it lies under the pipe's layer.
         */
        uint32_t a = p->fcolor >> 24;

        for (i = x0; i < x1 && a; i++) {
            line[i] = a == 0xff ? (p->fcolor | RG_BLACK)
                                : rg_blend_px(line[i], p->fcolor, a);
        }
    }
    x1 = MIN(x1, p->x + p->out_w);
    if (!p->layer || dy >= p->out_h || x0 >= x1) {
        return;
    }
    n = x1 - x0;
    col = x0 - p->x;
    row = p->opaque ? line + x0 : s->row_argb;

    if (!p->scaled) {
        addr = p->addr + (uint32_t)dy * p->pitch + col * p->fmt->bytes;
        rg_layer_fetch(s, p, addr, n, row, translate);
    } else {
        /* nearest neighbour; the hardware uses a polyphase filter */
        int sy = (int64_t)dy * p->src_h / p->out_h;
        int sa = (int64_t)col * p->src_w / p->out_w;
        int sb = (int64_t)(col + n - 1) * p->src_w / p->out_w;

        addr = p->addr + (uint32_t)sy * p->pitch + sa * p->fmt->bytes;
        rg_layer_fetch(s, p, addr, sb - sa + 1, s->src_argb, translate);
        for (i = 0; i < n; i++) {
            row[i] = s->src_argb[(int64_t)(col + i) * p->src_w / p->out_w
                                 - sa];
        }
    }
    if (!p->opaque) {
        rg_blend_row(line + x0, row, n, p->alpha_mode, p->alpha);
    } else if (p->fmt->a_bits) {
        for (i = 0; i < n; i++) {
            row[i] |= RG_BLACK;
        }
    }
}

/* What reaches the panel: is there a picture at all? */
static bool rg_display_on(RgDisplayState *s)
{
    if (!s->backlight && !s->ignore_backlight) {
        return false;
    }
    if (!rg_tcon_enabled(s)) {
        return false;
    }
    /*
     * sun8i_tcon_top.c sun8i_tcon_top_de_config(): PORT_SEL bits 1:0 name
     * the TCON that mixer 0 feeds; the LCD TCON is TCON 0.
     */
    if (s->tcon_top[TOP_PORT_SEL >> 2] & TOP_PORT_DE0_MSK) {
        return false;
    }
    /* sun8i_mixer_init(): GLOBAL_CTL = RT_EN enables the mixer */
    return rg_de(s, DE_TOP_GLOBAL_CTL) & DE_TOP_GLOBAL_CTL_RT_EN;
}

/*
 * Compose one frame into the surface: every enabled pipe in zpos order
 * (pipe 0 at the bottom) over BKCOLOR, clipped to the mixer's output size.
 * Rows that changed are reported through @first and @last.
 */
static void rg_display_compose(RgDisplayState *s, DisplaySurface *surface,
                               bool on, int *first, int *last)
{
    int width = surface_width(surface), height = surface_height(surface);
    int stride = surface_stride(surface);
    uint8_t *data = surface_data(surface);
    RgPipe pipe[RG_NUM_PIPES];
    uint32_t bk = RG_BLACK, v;
    int out_w = 0, out_h = 0;
    bool translate = false;
    int x, y, n;

    s->fault.kind = RG_FAULT_NONE;
    s->walk.dte_valid = false;
    s->walk.page_valid = false;
    if (on) {
        /* sun8i_mixer_mode_set(): top GLOBAL_SIZE = (h-1) << 16 | (w-1) */
        v = rg_de(s, DE_TOP_GLOBAL_SIZE);
        out_w = MIN((int)(v & 0xffff) + 1, width);
        out_h = MIN((int)(v >> 16) + 1, height);
        /* sun8i_mixer_init(): BKCOLOR = 0xff000000, AARRGGBB */
        bk = rg_de(s, BLD_BKCOLOR) | RG_BLACK;
        translate = rg_iommu_active(s);
        for (n = 0; n < RG_NUM_PIPES; n++) {
            rg_pipe_decode(s, n, &pipe[n]);
        }
    }

    for (y = 0; y < height; y++) {
        uint32_t *line = s->line;
        uint8_t *dst = data + (size_t)y * stride;

        x = 0;
        if (y < out_h) {
            for (; x < out_w; x++) {
                line[x] = bk;
            }
        }
        for (; x < width; x++) {
            line[x] = RG_BLACK;
        }
        if (y < out_h) {
            for (n = 0; n < RG_NUM_PIPES; n++) {
                rg_pipe_draw_row(s, &pipe[n], y, out_w, line, translate);
            }
        }
        /* the surface is 32-bit xRGB in host order, as the line buffer */
        if (memcmp(dst, line, width * 4)) {
            memcpy(dst, line, width * 4);
            if (*first < 0) {
                *first = y;
            }
            *last = y;
        }
    }
}

static bool rg_dim_ok(int v)
{
    return v >= RG_MIN_DIM && v <= RG_MAX_DIM;
}

/*
 * The console is the panel: 720x480 until the TCON runs with another sane
 * active size, then that size (it stays while the TCON is off).
 */
static void rg_display_update_size(RgDisplayState *s)
{
    /* sun4i_tcon.h SUN4I_TCON0_BASIC0_X() / _Y() */
    uint32_t b0 = s->tcon[TCON0_BASIC0 >> 2];
    int tw = ((b0 >> 16) & 0xfff) + 1;
    int th = (b0 & 0xfff) + 1;

    if (rg_tcon_enabled(s) && rg_dim_ok(tw) && rg_dim_ok(th)) {
        s->width = tw;
        s->height = th;
    }
}

static bool rg_display_gfx_update(void *opaque)
{
    RgDisplayState *s = opaque;
    DisplaySurface *surface = qemu_console_surface(s->con);
    bool running = runstate_is_running();
    int first = -1, last = -1;
    int w, h;
    bool on;

    rg_display_update_size(s);
    w = s->width;
    h = s->height;
    if (surface_width(surface) != w || surface_height(surface) != h) {
        qemu_console_resize(s->con, w, h);
        surface = qemu_console_surface(s->con);
        s->invalidate = true;
    }
    if (surface_bits_per_pixel(surface) != 32 ||
        surface_width(surface) != w || surface_height(surface) != h) {
        return true;
    }

    on = rg_display_on(s);
    if (!s->invalidate) {
        if (!on && s->blanked) {
            return true;
        }
        /*
         * The picture can only change once per frame: read the framebuffer
         * at most once per vblank tick. With the machine stopped no tick
         * comes, so then draw what memory holds now.
         */
        if (on && !s->blanked && s->drawn_seq == s->frame_seq && running) {
            return true;
        }
    }

    rg_display_compose(s, surface, on, &first, &last);
    s->blanked = !on;
    s->drawn_seq = s->frame_seq;
    /* a stopped machine's device state is left alone */
    if (running) {
        if (on) {
            rg_iommu_report_fault(s);
        } else {
            s->fault_streak = 0;
        }
    }

    if (s->invalidate) {
        qemu_console_update_full(s->con);
    } else if (first >= 0) {
        qemu_console_update(s->con, 0, first, w, last - first + 1);
    }
    s->invalidate = false;
    return true;
}

static void rg_display_invalidate(void *opaque)
{
    RgDisplayState *s = opaque;

    s->invalidate = true;
}

static const GraphicHwOps rg_display_gfx_ops = {
    .invalidate = rg_display_invalidate,
    .gfx_update = rg_display_gfx_update,
};

/* gpio in "backlight": 0..255 from the PWM model, 0 = dark panel */
static void rg_display_backlight(void *opaque, int n, int level)
{
    RgDisplayState *s = opaque;
    uint32_t v = MIN(MAX(level, 0), 255);

    if (!v != !s->backlight) {
        s->invalidate = true;
    }
    s->backlight = v;
}

/* ------------------------------------------------------------------------- */
/* Device                                                                    */
/* ------------------------------------------------------------------------- */

static void rg_display_reset_hold(Object *obj, ResetType type)
{
    RgDisplayState *s = RG_DISPLAY(obj);

    memset(s->de, 0, DE_REGION_SIZE);
    memset(s->tcon_top, 0, sizeof(s->tcon_top));
    memset(s->tcon, 0, sizeof(s->tcon));
    memset(s->iommu, 0, sizeof(s->iommu));
    /* the PWM model resets to duty 0 as well */
    s->backlight = 0;
    s->frame_seq = 0;
    s->drawn_seq = 0;
    s->fault_streak = 0;
    s->next_vblank = 0;
    s->width = RG_DEF_WIDTH;
    s->height = RG_DEF_HEIGHT;
    s->blanked = false;
    s->yuv_logged = false;
    s->invalidate = true;
    timer_del(s->vblank_timer);
    qemu_irq_lower(s->tcon_irq);
    qemu_irq_lower(s->iommu_irq);
}

static int rg_display_post_load(void *opaque, int version_id)
{
    RgDisplayState *s = opaque;

    s->invalidate = true;
    s->blanked = false;
    s->drawn_seq = s->frame_seq;
    return 0;
}

static const VMStateDescription vmstate_rg_display = {
    .name = TYPE_RG_DISPLAY,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = rg_display_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_VARRAY_UINT32(de, RgDisplayState, de_nregs, 0,
                              vmstate_info_uint32, uint32_t),
        VMSTATE_UINT32_ARRAY(tcon_top, RgDisplayState, TOP_NREGS),
        VMSTATE_UINT32_ARRAY(tcon, RgDisplayState, TCON_NREGS),
        VMSTATE_UINT32_ARRAY(iommu, RgDisplayState, IOMMU_NREGS),
        VMSTATE_UINT32(backlight, RgDisplayState),
        VMSTATE_UINT32(frame_seq, RgDisplayState),
        VMSTATE_UINT32(fault_streak, RgDisplayState),
        VMSTATE_INT64(next_vblank, RgDisplayState),
        VMSTATE_TIMER_PTR(vblank_timer, RgDisplayState),
        VMSTATE_END_OF_LIST()
    },
};

static void rg_display_realize(DeviceState *dev, Error **errp)
{
    RgDisplayState *s = RG_DISPLAY(dev);
    SysBusDevice *sbd = SYS_BUS_DEVICE(dev);

    if (!s->dma_mr) {
        error_setg(errp, TYPE_RG_DISPLAY " 'dma-memory' link not set");
        return;
    }
    address_space_init(&s->dma_as, s->dma_mr, "rg34xxsp-display-dma");
    rg_iommu_dev = s;

    /* a flat word array: 4 MiB once, nothing allocated on the write path */
    s->de_nregs = DE_NREGS;
    s->de = g_new0(uint32_t, DE_NREGS);
    s->fetch = g_malloc0(RG_FETCH_BYTES);
    s->src_argb = g_new0(uint32_t, RG_MAX_SRC_DIM);
    s->row_argb = g_new0(uint32_t, RG_MAX_DIM);
    s->line = g_new0(uint32_t, RG_MAX_DIM);

    /* mmio and irq order: include/hw/arm/rg34xxsp.h */
    memory_region_init_io(&s->de_iomem, OBJECT(s), &rg_de_ops, s,
                          "rg34xxsp-de33", DE_REGION_SIZE);
    sysbus_init_mmio(sbd, &s->de_iomem);
    memory_region_init_io(&s->top_iomem, OBJECT(s), &rg_top_ops, s,
                          "rg34xxsp-tcon-top", TOP_NREGS * 4);
    sysbus_init_mmio(sbd, &s->top_iomem);
    memory_region_init_io(&s->tcon_iomem, OBJECT(s), &rg_tcon_ops, s,
                          "rg34xxsp-tcon0", TCON_NREGS * 4);
    sysbus_init_mmio(sbd, &s->tcon_iomem);
    memory_region_init_io(&s->iommu_iomem, OBJECT(s), &rg_iommu_ops, s,
                          "rg34xxsp-iommu", IOMMU_REGION_SIZE);
    sysbus_init_mmio(sbd, &s->iommu_iomem);
    sysbus_init_irq(sbd, &s->tcon_irq);
    sysbus_init_irq(sbd, &s->iommu_irq);

    qdev_init_gpio_in_named(dev, rg_display_backlight, "backlight", 1);

    s->vblank_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, rg_tcon_vblank, s);
    s->invalidate = true;
    s->width = RG_DEF_WIDTH;
    s->height = RG_DEF_HEIGHT;
    s->con = qemu_graphic_console_create(dev, 0, &rg_display_gfx_ops, s);
    qemu_console_resize(s->con, s->width, s->height);
}

static const Property rg_display_props[] = {
    DEFINE_PROP_LINK("dma-memory", RgDisplayState, dma_mr,
                     TYPE_MEMORY_REGION, MemoryRegion *),
    /* debugging aid: show the picture whatever the PWM says */
    DEFINE_PROP_BOOL("ignore-backlight", RgDisplayState, ignore_backlight,
                     false),
};

static void rg_display_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->desc = "RG34XX-SP display path (DE33, TCON TOP, TCON0, IOMMU)";
    dc->realize = rg_display_realize;
    dc->vmsd = &vmstate_rg_display;
    rc->phases.hold = rg_display_reset_hold;
    device_class_set_props(dc, rg_display_props);
    set_bit(DEVICE_CATEGORY_DISPLAY, dc->categories);
}

static const TypeInfo rg_display_types[] = {
    {
        .name = TYPE_RG_DISPLAY,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(RgDisplayState),
        .class_init = rg_display_class_init,
    },
};

DEFINE_TYPES(rg_display_types)
