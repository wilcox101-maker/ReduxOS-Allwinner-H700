/*
 * Anbernic RG34XX-SP (Allwinner H700 / H616 family) machine:
 * the video engine (VE).
 *
 *   TYPE_RG_VE   video-codec@1c0e000, compatible
 *                allwinner,sun50i-h616-video-engine, as Linux
 *                drivers/staging/media/sunxi/cedrus/ drives it with
 *                sun50i_h6_cedrus_variant (cedrus.c cedrus_dt_match[]:
 *                untiled output, MPEG-2, H.264, HEVC, VP8).
 *
 * What is here:
 *   - a register file over the whole 0x2000 window, so that everything a
 *     codec's setup() writes reads back;
 *   - the MPEG engine (0x100): quantiser matrices through IQMINPUT, the
 *     picture header, sizes, reference and reconstruction buffers, the
 *     bitstream window, CTRL, TRIGGER and STATUS as cedrus_mpeg2.c uses
 *     them. A HW_MPEG_VLD trigger for MPEG-2 decodes all slices in the
 *     window (rg34xxsp-ve-mpeg2.c), writes the picture in the layout
 *     VE_PRIMARY_OUT_FMT asks for and ends with SUCCESS, or with ERROR or
 *     VLD_DATA_REQ and an untouched destination;
 *   - the H.264 engine (0x200): parameter registers, the table memory
 *     behind VE_AVC_SRAM_PORT_*, the bitstream window and the bit flush
 *     the driver uses to skip the slice header, as cedrus_h264.c programs
 *     them. An AVC_SLICE_DECODE trigger decodes the slice
 *     (rg34xxsp-ve-h264.c), writes the picture and the co-located data of
 *     a reference picture and ends with SLICE_DECODE_INT, or with
 *     DECODE_ERR_INT for a broken stream or a feature the model lacks
 *     (field pictures, MBAFF);
 *   - VP8 on the H.264 engine and the HEVC engine (0x500): no decoder. A
 *     slice-decode trigger ends with that engine's error status and its
 *     interrupt, so the driver finishes the job with VB2_BUF_STATE_ERROR
 *     instead of waiting for its 2 s watchdog (cedrus_hw.c cedrus_irq(),
 *     cedrus_watchdog());
 *   - bus addresses go through the IOMMU as master 3 (sun50i-h616.dtsi:
 *     iommus = <&iommu 3>, <&iommu 2>; rg34xxsp-display.c holds the IOMMU);
 *   - the bus gate and reset of the main clock unit (VE_BGR, 0x69c).
 *
 * The SRAM claim (sunxi_sram.c sun50i_h616_ve_sram: bit 0 of system
 * control register 0x0) and the clocks need nothing here: rg34xxsp-misc.c
 * and the clock unit keep those registers.
 *
 * Written from the driver at torvalds/linux 97d73c8; comments name the
 * driver function each behaviour follows. "inferred" marks behaviour the
 * driver does not state. Desk work: nothing here was compared with real
 * hardware.
 *
 * Copyright (c) 2026 The ReduxOS project
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "qemu/bitops.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "qemu/units.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/resettable.h"
#include "hw/core/sysbus.h"
#include "migration/vmstate.h"
#include "system/dma.h"
#include "hw/arm/rg34xxsp.h"
#include "rg34xxsp-ve-mpeg2.h"
#include "rg34xxsp-ve-h264.h"

OBJECT_DECLARE_SIMPLE_TYPE(RgVeState, RG_VE)

#define RG_VE_MMIO_SIZE         0x2000  /* reg = <0x1c0e000 0x2000> */
#define RG_VE_NREGS             (RG_VE_MMIO_SIZE / 4)
#define RG_VE_IOMMU_MASTER      3       /* sun50i-h616.dtsi video-codec */

/* ---- registers: cedrus_regs.h ---- */

#define VE_MODE                 0x000
#define VE_PRIMARY_CHROMA_BUF_LEN 0x0c4
#define VE_PRIMARY_FB_LINE_STRIDE 0x0c8
#define VE_PRIMARY_OUT_FMT      0x0ec
#define VE_OUT_FMT(reg)         (((reg) >> 4) & 7)
#define VE_OUT_FMT_TILED_32     0
#define VE_OUT_FMT_YU12         2
#define VE_OUT_FMT_YV12         3
#define VE_OUT_FMT_NV12         4
#define VE_OUT_FMT_NV21         5
#define VE_VERSION              0x0f0

#define VE_MPEG_MP12HDR         0x100
#define VE_MPEG_PICCODEDSIZE    0x108
#define VE_MPEG_CTRL            0x114
#define VE_MPEG_TRIGGER         0x118
#define VE_MPEG_TRIGGER_FORMAT(reg)     (((reg) >> 24) & 7)
#define VE_MPEG_TRIGGER_MPEG2           2
#define VE_MPEG_TRIGGER_TYPE(reg)       ((reg) & 0xf)
#define VE_MPEG_TRIGGER_HW_MPEG_VLD     0xf
#define VE_MPEG_STATUS          0x11c
#define VE_MPEG_VLD_ADDR        0x128
#define VE_MPEG_VLD_OFFSET      0x12c
#define VE_MPEG_VLD_LEN         0x130
#define VE_MPEG_VLD_END_ADDR    0x134
#define VE_MPEG_REC_LUMA        0x148
#define VE_MPEG_REC_CHROMA      0x14c
#define VE_MPEG_FWD_REF_LUMA    0x150
#define VE_MPEG_FWD_REF_CHROMA  0x154
#define VE_MPEG_BWD_REF_LUMA    0x158
#define VE_MPEG_BWD_REF_CHROMA  0x15c
#define VE_MPEG_IQMINPUT        0x180
#define VE_MPEG_IQMINPUT_INTRA  BIT(14)

/* the three engines' status bits are the same three: cedrus_regs.h */
#define VE_STATUS_SUCCESS       BIT(0)  /* H.264: SLICE_DECODE_INT */
#define VE_STATUS_ERROR         BIT(1)  /* H.264: DECODE_ERR_INT */
#define VE_STATUS_DATA_REQ      BIT(2)
#define VE_STATUS_MASK          0x7

/* H.264 engine: what cedrus_h264.c cedrus_set_params() programs per slice */
#define VE_H264_SPS             0x200
#define VE_H264_PPS             0x204
#define VE_H264_PPS_ENTROPY_CODING_MODE BIT(15)
#define VE_H264_SHS             0x208
#define VE_H264_SHS_QP          0x21c
#define VE_H264_VLD_ADDR        0x230
#define VE_H264_VLD_OFFSET      0x234
#define VE_H264_VLD_LEN         0x238
#define VE_H264_VLD_END         0x23c
#define VE_H264_OUTPUT_FRAME_IDX 0x24c
#define VE_AVC_SRAM_PORT_OFFSET 0x2e0
#define VE_AVC_SRAM_PORT_DATA   0x2e4
/* model size of the table memory; the driver stays below 0x8e0 bytes */
#define VE_AVC_SRAM_WORDS       0x400
/* CEDRUS_SRAM_H264_FRAMEBUFFER_LIST << 2, struct cedrus_h264_sram_ref_pic */
#define VE_AVC_SRAM_FRAME_LIST  (0x100 * 4)
#define VE_AVC_SRAM_FRAME_WORDS 8
#define VE_AVC_FRAME_NUM        18      /* CEDRUS_H264_FRAME_NUM */
#define VE_H264_TRIGGER_INIT_SWDEC      7
#define VE_H264_TRIGGER_FLUSH_BITS      3

#define VE_H264_CTRL            0x220
#define VE_H264_TRIGGER_TYPE    0x224
#define VE_H264_TRIGGER_AVC_SLICE_DECODE 8
#define VE_H264_TRIGGER_VP8_SLICE_DECODE 10
#define VE_H264_STATUS          0x228

#define VE_H265_CTRL            0x530
#define VE_H265_TRIGGER         0x534
#define VE_H265_TRIGGER_DEC_SLICE 8
#define VE_H265_TRIGGER_INIT_SWDEC 7
#define VE_H265_TRIGGER_FLUSH_BITS 3
#define VE_H265_TRIGGER_GET_BITS 2
#define VE_H265_TRIGGER_SHOW_BITS 1
#define VE_H265_BITS_ADDR       0x540   /* VE_DEC_H265_BITS_ADDR_BASE(): >> 8 */
#define VE_H265_BITS_OFFSET     0x544
#define VE_H265_BITS_END_ADDR   0x54c
#define VE_H265_BITS_READ       0x5dc
#define VE_H265_STATUS          0x538

/* drivers/clk/sunxi-ng/ccu-sun50i-h616.c: bus_ve_clk and RST_BUS_VE */
#define CCU_VE_BGR              0x69c
#define CCU_VE_BGR_GATE         BIT(0)
#define CCU_VE_BGR_RST          BIT(16)

/* model limits, not hardware: the largest bitstream window it will copy */
#define RG_VE_MAX_BITSTREAM     (32 * MiB)
/* model timing, not hardware: a decode's interrupt comes this much later */
#define RG_VE_DECODE_NS         (200 * SCALE_US)

enum { RG_VE_ENG_MPEG, RG_VE_ENG_H264, RG_VE_ENG_H265, RG_VE_NUM_ENG };

struct RgVeState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    qemu_irq irq;
    QEMUTimer done_timer;
    MemoryRegion *dma_mr;
    AddressSpace dma_as;

    uint32_t regs[RG_VE_NREGS];
    uint8_t iqm[2][64];                 /* [non-intra, intra][zig-zag index] */
    uint32_t pending[RG_VE_NUM_ENG];    /* status bits the timer will set */
    /* the H.264 engine's table memory behind VE_AVC_SRAM_PORT_* */
    uint32_t avc_sram[VE_AVC_SRAM_WORDS];
    uint32_t avc_sram_ptr;              /* bytes */
    uint32_t h264_header_bits;          /* flushed since INIT_SWDEC */
    uint32_t h265_bit_pos;              /* the HEVC engine's bit reader */

    /* counters for a test, not hardware */
    uint32_t mpeg2_started, mpeg2_finished, mpeg2_errors;
    uint32_t h264_started, h264_errors;
    uint64_t h264_bitstream_bytes;      /* in the windows of all slices */
    /* the picture being decoded, between its slices; not migrated */
    RgVeH264Ctx *h264;
    uint32_t h264_finished, h264_unsupported;
    uint32_t h264_cavlc, h264_cabac;    /* slices finished, by entropy coder */
    uint32_t h264_max_decode_us;        /* host time of the slowest slice */
    uint64_t h264_mbs[RG_VE_H264_MB_NTYPES];
    uint64_t h264_tools[RG_VE_H264_TOOL_N];
    const char *h264_last_error;        /* static text; not migrated */
    const char *h264_last_unsupported;
    uint32_t h264_last[8];              /* state of the last slice trigger */
    uint32_t hevc_started, hevc_errors;
    uint32_t vp8_started, vp8_errors;
    uint32_t other_triggers;
    uint32_t dma_faults;
    uint64_t mpeg2_bitstream_bytes;
    uint64_t mpeg2_macroblocks;
    uint32_t last_width, last_height;
    uint32_t last_bitstream_bytes;
    uint8_t last_picture_type;
    const char *last_error;             /* static text; not migrated */
};

/* ------------------------------------------------------------------------ */
/* Interrupt                                                                */
/* ------------------------------------------------------------------------ */

/*
 * One line for the three engines. cedrus enables an engine's three causes
 * together (cedrus_mpeg2_setup(): VE_DEC_MPEG_CTRL_IRQ_MASK, bits 5:3;
 * cedrus_h264_irq_disable(): VE_H264_CTRL_INT_MASK, bits 2:0;
 * cedrus_h265_irq_disable(): VE_DEC_H265_CTRL_IRQ_MASK, bits 2:0) and
 * its handler reads the status. inferred: each enable bit gates the
 * status bit of the same name (FINISH/SUCCESS, ERROR, VLD_DATA_REQ).
 */
static void rg_ve_update_irq(RgVeState *s)
{
    uint32_t *r = s->regs;
    bool level;

    level = (r[VE_MPEG_STATUS >> 2] & (r[VE_MPEG_CTRL >> 2] >> 3) &
             VE_STATUS_MASK) ||
            (r[VE_H264_STATUS >> 2] & r[VE_H264_CTRL >> 2] &
             VE_STATUS_MASK) ||
            (r[VE_H265_STATUS >> 2] & r[VE_H265_CTRL >> 2] &
             VE_STATUS_MASK);
    qemu_set_irq(s->irq, level);
}

static void rg_ve_done(void *opaque)
{
    RgVeState *s = opaque;

    s->regs[VE_MPEG_STATUS >> 2] |= s->pending[RG_VE_ENG_MPEG];
    s->regs[VE_H264_STATUS >> 2] |= s->pending[RG_VE_ENG_H264];
    s->regs[VE_H265_STATUS >> 2] |= s->pending[RG_VE_ENG_H265];
    memset(s->pending, 0, sizeof(s->pending));
    rg_ve_update_irq(s);
}

static void rg_ve_finish_later(RgVeState *s, int engine, uint32_t status)
{
    s->pending[engine] |= status;
    timer_mod(&s->done_timer,
              qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + RG_VE_DECODE_NS);
}

/* ------------------------------------------------------------------------ */
/* Bus memory behind the IOMMU                                              */
/* ------------------------------------------------------------------------ */

static bool rg_ve_dma_rw(RgVeState *s, uint32_t iova, void *buf, size_t len,
                         bool write)
{
    uint8_t *p = buf;

    while (len) {
        size_t chunk = MIN(len, 0x1000 - (iova & 0xfff));
        hwaddr phys;

        if (!rg34xxsp_iommu_translate(RG_VE_IOMMU_MASTER, iova, write,
                                      &phys) ||
            address_space_rw(&s->dma_as, phys, MEMTXATTRS_UNSPECIFIED, p,
                             chunk, write) != MEMTX_OK) {
            s->dma_faults++;
            return false;
        }
        iova += chunk;
        p += chunk;
        len -= chunk;
    }
    return true;
}

/*
 * One plane between bus memory and a compact buffer of `rows` rows of
 * `wbytes` bytes. Untiled: rows `stride` apart. Tiled: 32x32 tiles stored
 * one after another, left to right and top to bottom
 * (Documentation/userspace-api/media/v4l/pixfmt-yuv-planar.rst,
 * V4L2_PIX_FMT_NV12_32L32; cedrus_video.c cedrus_prepare_format() sizes
 * the buffer for a stride of ALIGN(width, 32)).
 */
static bool rg_ve_plane_rw(RgVeState *s, uint32_t addr, bool tiled,
                           uint32_t stride, uint8_t *buf, uint32_t wbytes,
                           uint32_t rows, bool write)
{
    uint32_t r, tx, tiles = (wbytes + 31) / 32;

    for (r = 0; r < rows; r++) {
        uint8_t *row = buf + (size_t)r * wbytes;

        if (!tiled) {
            if (!rg_ve_dma_rw(s, addr + r * stride, row, wbytes, write)) {
                return false;
            }
            continue;
        }
        for (tx = 0; tx < tiles; tx++) {
            uint32_t off = ((r >> 5) * tiles + tx) * 1024 + (r & 31) * 32;

            if (!rg_ve_dma_rw(s, addr + off, row + tx * 32,
                              MIN(32, wbytes - tx * 32), write)) {
                return false;
            }
        }
    }
    return true;
}

typedef struct RgVeLayout {
    unsigned fmt;               /* VE_OUT_FMT_* */
    uint32_t w, h;              /* luma samples, whole macroblocks */
    uint32_t stride, cstride;   /* untiled only */
    uint32_t chroma_len;        /* planar only: bytes from Cb to Cr plane */
} RgVeLayout;

/*
 * A whole picture between bus memory and three planes of w x h, w/2 x h/2.
 * The layout is what cedrus_hw.c cedrus_dst_format_set() programs:
 * VE_PRIMARY_OUT_FMT, the line strides and, for the planar formats,
 * VE_PRIMARY_CHROMA_BUF_LEN = chroma_size / 2. inferred: with a planar
 * format the second chroma plane starts that many bytes after the first
 * (the driver gives the engine only one chroma address).
 */
static bool rg_ve_picture_rw(RgVeState *s, const RgVeLayout *l,
                             uint32_t luma, uint32_t chroma,
                             uint8_t *const plane[3], bool write)
{
    uint32_t cw = l->w / 2, ch = l->h / 2, i, n = cw * ch;
    bool tiled = l->fmt == VE_OUT_FMT_TILED_32;
    bool ok = true;

    if (!rg_ve_plane_rw(s, luma, tiled, l->stride, plane[0], l->w, l->h,
                        write)) {
        return false;
    }
    if (l->fmt == VE_OUT_FMT_YU12 || l->fmt == VE_OUT_FMT_YV12) {
        int first = l->fmt == VE_OUT_FMT_YU12 ? 1 : 2;

        return rg_ve_plane_rw(s, chroma, false, l->cstride, plane[first],
                              cw, ch, write) &&
               rg_ve_plane_rw(s, chroma + l->chroma_len, false, l->cstride,
                              plane[3 - first], cw, ch, write);
    } else {
        /* NV12: Cb first; NV21: Cr first; the tiled format is NV12 */
        int first = l->fmt == VE_OUT_FMT_NV21 ? 2 : 1;
        uint8_t *uv = g_malloc(2 * (size_t)n);

        if (write) {
            for (i = 0; i < n; i++) {
                uv[2 * i] = plane[first][i];
                uv[2 * i + 1] = plane[3 - first][i];
            }
        }
        ok = rg_ve_plane_rw(s, chroma, tiled, l->stride, uv, l->w, ch,
                            write);
        if (ok && !write) {
            for (i = 0; i < n; i++) {
                plane[first][i] = uv[2 * i];
                plane[3 - first][i] = uv[2 * i + 1];
            }
        }
        g_free(uv);
    }
    return ok;
}

/* ------------------------------------------------------------------------ */
/* MPEG engine                                                              */
/* ------------------------------------------------------------------------ */

typedef struct RgVeFrame {
    uint8_t *plane[3];
} RgVeFrame;

static void rg_ve_frame_alloc(RgVeFrame *f, const RgVeLayout *l)
{
    f->plane[0] = g_malloc0((size_t)l->w * l->h);
    f->plane[1] = g_malloc0((size_t)l->w * l->h / 4);
    f->plane[2] = g_malloc0((size_t)l->w * l->h / 4);
}

static void rg_ve_frame_free(RgVeFrame *f)
{
    g_free(f->plane[0]);
    g_free(f->plane[1]);
    g_free(f->plane[2]);
}

/*
 * cedrus_mpeg2.c cedrus_mpeg2_trigger(): HW_MPEG_VLD | MPEG2 | MB_BOUNDARY,
 * after cedrus_mpeg2_setup() wrote everything else. The picture is decoded
 * here at once; only the status and the interrupt come later.
 *
 * Model choices where the driver does not show what hardware does:
 *   - a picture that needs a reference whose address register is 0
 *     (cedrus_write_ref_buf_addr() writes 0 when no buffer has the
 *     timestamp) is an error; the model never reads bus address 0;
 *   - data that ends before the last macroblock ends with VLD_DATA_REQ
 *     ("more data wanted"; cedrus treats it as an error like ERROR);
 *   - on any error the destination buffer is left as it was.
 */
static void rg_ve_mpeg_trigger(RgVeState *s, uint32_t trigger)
{
    uint32_t *r = s->regs;
    uint32_t hdr = r[VE_MPEG_MP12HDR >> 2];
    uint32_t size = r[VE_MPEG_PICCODEDSIZE >> 2];
    uint32_t vld = r[VE_MPEG_VLD_ADDR >> 2];
    uint32_t stride = r[VE_PRIMARY_FB_LINE_STRIDE >> 2];
    uint32_t base, offset, len, status = VE_STATUS_ERROR;
    RgVeMpeg2Pic pic = { 0 };
    RgVeFrame cur = { { NULL } }, fwd = { { NULL } }, bwd = { { NULL } };
    RgVeLayout l = { 0 };
    uint8_t *data = NULL;
    int ret, i;

    if (VE_MPEG_TRIGGER_TYPE(trigger) != VE_MPEG_TRIGGER_HW_MPEG_VLD ||
        VE_MPEG_TRIGGER_FORMAT(trigger) != VE_MPEG_TRIGGER_MPEG2) {
        /* JPEG, MPEG-1, MPEG-4, the software-driven steps: cedrus uses none */
        s->other_triggers++;
        qemu_log_mask(LOG_UNIMP, "rg34xxsp-ve: MPEG engine trigger 0x%08x "
                      "is not modelled\n", trigger);
        return;
    }
    s->mpeg2_started++;
    s->last_error = NULL;

    /* VE_DEC_MPEG_MP12HDR_*: cedrus_regs.h */
    pic.coding_type = extract32(hdr, 28, 3);
    pic.f_code[0][0] = extract32(hdr, 24, 4);
    pic.f_code[0][1] = extract32(hdr, 20, 4);
    pic.f_code[1][0] = extract32(hdr, 16, 4);
    pic.f_code[1][1] = extract32(hdr, 12, 4);
    pic.intra_dc_precision = extract32(hdr, 10, 2);
    pic.picture_structure = extract32(hdr, 8, 2);
    pic.top_field_first = extract32(hdr, 7, 1);
    pic.frame_pred_frame_dct = extract32(hdr, 6, 1);
    pic.concealment_motion_vectors = extract32(hdr, 5, 1);
    pic.q_scale_type = extract32(hdr, 4, 1);
    pic.intra_vlc_format = extract32(hdr, 3, 1);
    pic.alternate_scan = extract32(hdr, 2, 1);
    /* VE_DEC_MPEG_PICCODEDSIZE: macroblocks, width 15:8, height 7:0 */
    pic.mb_width = extract32(size, 8, 8);
    pic.mb_height = extract32(size, 0, 8);
    /*
     * inferred: IQMINPUT's index counts in the order the V4L2 control has,
     * zig-zag (ext-ctrls-codec-stateless.rst), because the driver passes
     * index and value through unchanged.
     */
    memcpy(pic.non_intra_matrix, s->iqm[0], 64);
    memcpy(pic.intra_matrix, s->iqm[1], 64);

    s->last_width = pic.mb_width * 16;
    s->last_height = pic.mb_height * 16;
    s->last_picture_type = pic.coding_type;
    s->last_bitstream_bytes = 0;

    l.fmt = VE_OUT_FMT(r[VE_PRIMARY_OUT_FMT >> 2]);
    l.w = pic.mb_width * 16;
    l.h = pic.mb_height * 16;
    l.stride = extract32(stride, 0, 16);
    l.cstride = extract32(stride, 16, 16);
    l.chroma_len = r[VE_PRIMARY_CHROMA_BUF_LEN >> 2];
    switch (l.fmt) {
    case VE_OUT_FMT_TILED_32:
        break;
    case VE_OUT_FMT_YU12:
    case VE_OUT_FMT_YV12:
        if (l.cstride < l.w / 2 || !l.chroma_len) {
            s->last_error = "planar output without chroma stride or length";
        }
        /* fall through */
    case VE_OUT_FMT_NV12:
    case VE_OUT_FMT_NV21:
        if (l.stride < l.w) {
            s->last_error = "line stride smaller than the picture";
        }
        break;
    default:
        s->last_error = "output format not modelled";
        break;
    }
    if (!pic.mb_width || !pic.mb_height) {
        s->last_error = "picture size is zero";
    }
    if (s->last_error) {
        goto out;
    }

    /*
     * The bitstream window: VE_DEC_MPEG_VLD_ADDR_BASE() folds the top
     * nibble of the address into bits 3:0; offset and length are in bits.
     */
    base = (vld & 0x0ffffff0) | ((vld & 0xf) << 28);
    offset = r[VE_MPEG_VLD_OFFSET >> 2] / 8;
    len = (r[VE_MPEG_VLD_LEN >> 2] + 7) / 8;
    if (!len || len > RG_VE_MAX_BITSTREAM ||
        (uint64_t)base + offset + len > r[VE_MPEG_VLD_END_ADDR >> 2]) {
        /* inferred: nothing is read past VLD_END_ADDR, no wrap-around */
        s->last_error = "bitstream window empty, too large or past its end";
        goto out;
    }
    data = g_malloc(len);
    if (!rg_ve_dma_rw(s, base + offset, data, len, false)) {
        s->last_error = "bitstream not readable through the IOMMU";
        goto out;
    }
    pic.data = data;
    pic.data_len = len;

    rg_ve_frame_alloc(&cur, &l);
    for (i = 0; i < 3; i++) {
        pic.cur[i] = cur.plane[i];
    }
    if (pic.coding_type == RG_VE_MPEG2_TYPE_P ||
        pic.coding_type == RG_VE_MPEG2_TYPE_B) {
        if (!r[VE_MPEG_FWD_REF_LUMA >> 2]) {
            s->last_error = "forward reference address is 0";
            goto out;
        }
        rg_ve_frame_alloc(&fwd, &l);
        if (!rg_ve_picture_rw(s, &l, r[VE_MPEG_FWD_REF_LUMA >> 2],
                              r[VE_MPEG_FWD_REF_CHROMA >> 2], fwd.plane,
                              false)) {
            s->last_error = "forward reference not readable";
            goto out;
        }
        for (i = 0; i < 3; i++) {
            pic.fwd[i] = fwd.plane[i];
        }
    }
    if (pic.coding_type == RG_VE_MPEG2_TYPE_B) {
        if (!r[VE_MPEG_BWD_REF_LUMA >> 2]) {
            s->last_error = "backward reference address is 0";
            goto out;
        }
        rg_ve_frame_alloc(&bwd, &l);
        if (!rg_ve_picture_rw(s, &l, r[VE_MPEG_BWD_REF_LUMA >> 2],
                              r[VE_MPEG_BWD_REF_CHROMA >> 2], bwd.plane,
                              false)) {
            s->last_error = "backward reference not readable";
            goto out;
        }
        for (i = 0; i < 3; i++) {
            pic.bwd[i] = bwd.plane[i];
        }
    }

    ret = rg_ve_mpeg2_decode(&pic);
    s->last_bitstream_bytes = pic.bytes_consumed;
    s->mpeg2_bitstream_bytes += pic.bytes_consumed;
    s->mpeg2_macroblocks += pic.mbs_decoded;
    if (ret != RG_VE_MPEG2_OK) {
        s->last_error = pic.error;
        if (ret == RG_VE_MPEG2_INCOMPLETE) {
            status = VE_STATUS_DATA_REQ;
        }
        goto out;
    }
    if (!rg_ve_picture_rw(s, &l, r[VE_MPEG_REC_LUMA >> 2],
                          r[VE_MPEG_REC_CHROMA >> 2], cur.plane, true)) {
        s->last_error = "destination not writable through the IOMMU";
        goto out;
    }
    status = VE_STATUS_SUCCESS;

out:
    if (status == VE_STATUS_SUCCESS) {
        s->mpeg2_finished++;
    } else {
        s->mpeg2_errors++;
        qemu_log_mask(LOG_GUEST_ERROR, "rg34xxsp-ve: MPEG-2 picture not "
                      "decoded: %s\n", s->last_error ? s->last_error : "?");
    }
    g_free(data);
    rg_ve_frame_free(&cur);
    rg_ve_frame_free(&fwd);
    rg_ve_frame_free(&bwd);
    rg_ve_finish_later(s, RG_VE_ENG_MPEG, status);
}

/* ------------------------------------------------------------------------ */
/* H.264 engine                                                             */
/* ------------------------------------------------------------------------ */

enum {
    H264_LAST_SPS, H264_LAST_PPS, H264_LAST_SHS, H264_LAST_QP,
    H264_LAST_BITS, H264_LAST_HEADER_BITS, H264_LAST_OUTPUT, H264_LAST_REFS,
};

/* the output layout of cedrus_hw.c cedrus_dst_format_set(), as for MPEG-2 */
static const char *rg_ve_h264_layout(RgVeState *s, RgVeLayout *l,
                                     unsigned w, unsigned h)
{
    uint32_t stride = s->regs[VE_PRIMARY_FB_LINE_STRIDE >> 2];

    l->fmt = VE_OUT_FMT(s->regs[VE_PRIMARY_OUT_FMT >> 2]);
    l->w = w;
    l->h = h;
    l->stride = extract32(stride, 0, 16);
    l->cstride = extract32(stride, 16, 16);
    l->chroma_len = s->regs[VE_PRIMARY_CHROMA_BUF_LEN >> 2];
    switch (l->fmt) {
    case VE_OUT_FMT_TILED_32:
        return NULL;
    case VE_OUT_FMT_YU12:
    case VE_OUT_FMT_YV12:
        if (l->cstride < w / 2 || !l->chroma_len) {
            return "planar output without chroma stride or length";
        }
        /* fall through */
    case VE_OUT_FMT_NV12:
    case VE_OUT_FMT_NV21:
        return l->stride < w ? "line stride smaller than the picture" : NULL;
    default:
        return "output format not modelled";
    }
}

/*
 * cedrus_h264.c cedrus_h264_trigger(): AVC_SLICE_DECODE, one slice per
 * trigger, after cedrus_h264_setup() wrote the extra-buffer addresses,
 * scaling lists and frame list and cedrus_set_params() the bitstream
 * window, the header flush, weights, reference lists and the parameter
 * words. The slice is decoded here at once; the status and the interrupt
 * come later.
 *
 *   - Bitstream: VE_H264_VLD_ADDR (VE_H264_VLD_ADDR_VAL() folds the top
 *     nibble into bits 3:0; bits 30:28 are FIRST, LAST, VALID), length in
 *     bits in VE_H264_VLD_LEN, VE_H264_VLD_OFFSET (the driver writes 0).
 *     The buffer holds the slice NAL unit without a start code. The driver
 *     flushes header_bit_size bits (cedrus_skip_bits()), which the V4L2
 *     control counts from the start of the NAL unit. inferred: the flush
 *     counts bits after the removal of emulation prevention bytes, as
 *     clients fill the control (the engine reads the NAL unit, so it has
 *     to drop those bytes itself).
 *   - Pictures: struct cedrus_h264_sram_ref_pic gives luma_ptr and
 *     chroma_ptr per frame-list entry, in the output layout; the entry
 *     VE_H264_OUTPUT_FRAME_IDX is written. References named by the lists
 *     are read back from bus memory for every slice.
 *   - mv_col_top_ptr: the buffer of a picture's co-located data. The model
 *     stores its own words there for a reference picture (nal_ref_idc != 0,
 *     bit 12 of VE_H264_SHS) and reads those of the first entry of list 1
 *     for a B slice. The hardware's format is not known and not imitated.
 *   - VE_H264_EXTRA_BUFFER1/2 (picture and neighbour information the
 *     hardware keeps in bus memory) are not used: the model keeps the
 *     picture in progress and its macroblocks' data in host memory. A
 *     migration between two slices of one picture therefore loses them
 *     (the next slice is decoded without neighbours from earlier slices).
 *   - Model choices as for MPEG-2: on any error nothing is written; data
 *     that ends early is DECODE_ERR_INT (VLD_DATA_REQ_INT is not used).
 */
static void rg_ve_h264_trigger(RgVeState *s)
{
    uint32_t *r = s->regs, refs = 0, status = VE_STATUS_ERROR;
    uint32_t vld = r[VE_H264_VLD_ADDR >> 2], base, offset, len;
    RgVeH264Slice *sl = g_new0(RgVeH264Slice, 1);
    RgVeLayout l = { 0 };
    uint8_t *data = NULL;
    uint32_t *col_cur = NULL, *col_ref = NULL;
    int64_t t0 = g_get_monotonic_time();
    int ret = RG_VE_H264_ERROR, nlists, lx, i, p;
    size_t col_words, k;
    const char *err;

    for (i = 0; i < VE_AVC_FRAME_NUM; i++) {
        /* luma_ptr of struct cedrus_h264_sram_ref_pic: a filled entry */
        if (s->avc_sram[VE_AVC_SRAM_FRAME_LIST / 4 +
                        i * VE_AVC_SRAM_FRAME_WORDS + 3]) {
            refs++;
        }
    }
    s->h264_last[H264_LAST_SPS] = r[VE_H264_SPS >> 2];
    s->h264_last[H264_LAST_PPS] = r[VE_H264_PPS >> 2];
    s->h264_last[H264_LAST_SHS] = r[VE_H264_SHS >> 2];
    s->h264_last[H264_LAST_QP] = r[VE_H264_SHS_QP >> 2];
    s->h264_last[H264_LAST_BITS] = r[VE_H264_VLD_LEN >> 2];
    s->h264_last[H264_LAST_HEADER_BITS] = s->h264_header_bits;
    s->h264_last[H264_LAST_OUTPUT] = r[VE_H264_OUTPUT_FRAME_IDX >> 2];
    s->h264_last[H264_LAST_REFS] = refs;
    s->h264_bitstream_bytes += r[VE_H264_VLD_LEN >> 2] / 8;
    s->h264_started++;
    s->h264_last_error = NULL;

    rg_ve_h264_unpack(sl, &r[RG_VE_H264_REG_BASE >> 2], s->avc_sram);
    sl->header_bits = s->h264_header_bits;
    s->last_width = sl->mb_width * 16;
    s->last_height = sl->mb_height * 16;
    s->last_bitstream_bytes = r[VE_H264_VLD_LEN >> 2] / 8;
    s->last_picture_type = sl->slice_type == RG_VE_H264_SLICE_I ? 1 :
                           sl->slice_type == RG_VE_H264_SLICE_P ? 2 :
                           sl->slice_type == RG_VE_H264_SLICE_B ? 3 : 0;
    col_words = (size_t)sl->mb_width * sl->mb_height *
                RG_VE_H264_COL_WORDS(sl->direct_8x8_inference);
    nlists = sl->slice_type == RG_VE_H264_SLICE_P ? 1 :
             sl->slice_type == RG_VE_H264_SLICE_B ? 2 : 0;

    err = rg_ve_h264_layout(s, &l, sl->mb_width * 16, sl->mb_height * 16);
    base = (vld & 0x0ffffff0) | ((vld & 0xf) << 28);
    offset = r[VE_H264_VLD_OFFSET >> 2] / 8;
    len = (r[VE_H264_VLD_LEN >> 2] + 7) / 8;
    if (!err && (!len || len > RG_VE_MAX_BITSTREAM ||
                 (uint64_t)base + offset + len > r[VE_H264_VLD_END >> 2])) {
        /* inferred: nothing is read past VLD_END, no wrap-around */
        err = "bitstream window empty, too large or past its end";
    }
    if (!err) {
        data = g_malloc(len);
        if (!rg_ve_dma_rw(s, base + offset, data, len, false)) {
            err = "bitstream not readable through the IOMMU";
        }
    }
    for (lx = 0; lx < nlists && !err; lx++) {
        for (i = 0; i < sl->num_ref[lx] && !err; i++) {
            unsigned idx = sl->ref_list[lx][i];
            RgVeH264Frame *f = &sl->frame[MIN(idx, RG_VE_H264_NFRAMES - 1)];
            RgVeFrame tmp;

            /* an entry the driver left empty stays without a picture */
            if (idx >= RG_VE_H264_NFRAMES || idx == sl->cur || !f->luma ||
                f->plane[0]) {
                continue;
            }
            rg_ve_frame_alloc(&tmp, &l);
            for (p = 0; p < 3; p++) {
                f->plane[p] = tmp.plane[p];
            }
            if (!rg_ve_picture_rw(s, &l, f->luma, f->chroma, tmp.plane,
                                  false)) {
                err = "reference picture not readable through the IOMMU";
            }
        }
    }
    if (!err && nlists == 2 && sl->ref_list[1][0] < RG_VE_H264_NFRAMES &&
        sl->frame[sl->ref_list[1][0]].col) {
        col_ref = g_new(uint32_t, col_words);
        if (!rg_ve_dma_rw(s, sl->frame[sl->ref_list[1][0]].col, col_ref,
                          col_words * 4, false)) {
            err = "co-located data not readable through the IOMMU";
        }
        for (k = 0; k < col_words; k++) {
            le32_to_cpus(&col_ref[k]);
        }
        sl->frame[sl->ref_list[1][0]].col_data = col_ref;
    }
    if (!err && sl->nal_ref && sl->cur < RG_VE_H264_NFRAMES &&
        sl->frame[sl->cur].col) {
        col_cur = g_new0(uint32_t, col_words);
        sl->frame[sl->cur].col_data = col_cur;
    }
    if (!err) {
        sl->data = data;
        sl->data_len = len;
        ret = rg_ve_h264_decode_slice(s->h264, sl);
        err = sl->error;
    }
    if (ret == RG_VE_H264_OK) {
        RgVeH264Frame *f = &sl->frame[sl->cur];
        size_t per_mb = RG_VE_H264_COL_WORDS(sl->direct_8x8_inference) * 4;
        uint8_t *const *pic = rg_ve_h264_picture(s->h264);
        uint8_t *const plane[3] = { pic[0], pic[1], pic[2] };

        for (k = 0; col_cur && k < col_words; k++) {
            cpu_to_le32s(&col_cur[k]);
        }
        if (!f->luma || !rg_ve_picture_rw(s, &l, f->luma, f->chroma, plane,
                                          true)) {
            err = "destination not writable through the IOMMU";
        } else if (col_cur &&
                   !rg_ve_dma_rw(s, f->col + sl->first_mb * per_mb,
                                 (uint8_t *)col_cur + sl->first_mb * per_mb,
                                 sl->num_mbs * per_mb, true)) {
            err = "co-located data not writable through the IOMMU";
        } else {
            status = VE_STATUS_SUCCESS;
        }
    }

    if (status == VE_STATUS_SUCCESS) {
        s->h264_finished++;
        if (sl->cabac) {
            s->h264_cabac++;
        } else {
            s->h264_cavlc++;
        }
        for (i = 0; i < RG_VE_H264_MB_NTYPES; i++) {
            s->h264_mbs[i] += sl->mbs[i];
        }
        for (i = 0; i < RG_VE_H264_TOOL_N; i++) {
            s->h264_tools[i] += sl->tools[i];
        }
    } else {
        s->h264_errors++;
        s->h264_last_error = err ? err : "?";
        if (ret == RG_VE_H264_UNSUPPORTED) {
            s->h264_unsupported++;
            s->h264_last_unsupported = err;
        }
        qemu_log_mask(ret == RG_VE_H264_UNSUPPORTED ? LOG_UNIMP :
                      LOG_GUEST_ERROR, "rg34xxsp-ve: H.264 slice not "
                      "decoded: %s\n", s->h264_last_error);
    }
    for (i = 0; i < RG_VE_H264_NFRAMES; i++) {
        for (p = 0; p < 3; p++) {
            g_free(sl->frame[i].plane[p]);
        }
    }
    g_free(col_cur);
    g_free(col_ref);
    g_free(data);
    g_free(sl);
    s->h264_max_decode_us = MAX(s->h264_max_decode_us,
                                (uint32_t)(g_get_monotonic_time() - t0));
    rg_ve_finish_later(s, RG_VE_ENG_H264, status);
}

static char *rg_ve_get_h264_error(Object *obj, Error **errp)
{
    RgVeState *s = RG_VE(obj);

    return g_strdup(s->h264_last_error ? s->h264_last_error : "");
}

static char *rg_ve_get_h264_unsupported(Object *obj, Error **errp)
{
    RgVeState *s = RG_VE(obj);

    return g_strdup(s->h264_last_unsupported ? s->h264_last_unsupported : "");
}

/* counts of the coding tools decoded so far (RG_VE_H264_TOOL_*), as text */
static char *rg_ve_get_h264_tools(Object *obj, Error **errp)
{
    static const char *const names[RG_VE_H264_TOOL_N] = {
        "intra4x4", "intra8x8", "intra16x16", "inter-transform8x8",
        "sub8x8-partitions", "ref-idx-above-0", "bi-pred", "direct-spatial",
        "direct-temporal", "weighted-explicit", "weighted-implicit",
        "transform-beyond-16-bit"
    };
    RgVeState *s = RG_VE(obj);
    GString *str = g_string_new(NULL);
    int i;

    for (i = 0; i < RG_VE_H264_TOOL_N; i++) {
        g_string_append_printf(str, "%s%s=%" PRIu64, i ? " " : "", names[i],
                               s->h264_tools[i]);
    }
    return g_string_free(str, false);
}

/* the fields of cedrus_set_params()'s register words, as text */
static char *rg_ve_get_h264_last(Object *obj, Error **errp)
{
    RgVeState *s = RG_VE(obj);
    const uint32_t *l = s->h264_last;

    if (!s->h264_started) {
        return g_strdup("");
    }
    return g_strdup_printf(
        "mbs=%ux%u chroma-format=%u slice-type=%u first-mb=%u,%u "
        "entropy=%s qp=%u bits=%u header-bits=%u output-index=%u "
        "frame-list-entries=%u",
        extract32(l[H264_LAST_SPS], 8, 8) + 1,
        extract32(l[H264_LAST_SPS], 0, 8) + 1,
        extract32(l[H264_LAST_SPS], 19, 3),
        extract32(l[H264_LAST_SHS], 8, 4),
        extract32(l[H264_LAST_SHS], 24, 8),
        extract32(l[H264_LAST_SHS], 16, 8),
        l[H264_LAST_PPS] & VE_H264_PPS_ENTROPY_CODING_MODE ? "cabac" : "cavlc",
        extract32(l[H264_LAST_QP], 0, 6),
        l[H264_LAST_BITS], l[H264_LAST_HEADER_BITS], l[H264_LAST_OUTPUT],
        l[H264_LAST_REFS]);
}

/* ------------------------------------------------------------------------ */
/* HEVC engine: the bit reader the driver itself uses                       */
/* ------------------------------------------------------------------------ */

/*
 * cedrus_h265.c cedrus_h265_setup() finds the end of the slice header
 * with the engine's own bit reader before it triggers a decode:
 * INIT_SWDEC, cedrus_h265_skip_bits() (FLUSH_BITS, N_BITS at most 32) and
 * cedrus_h265_show_bits() (SHOW_BITS, then VE_DEC_H265_BITS_READ), and it
 * gives up with -EINVAL when the byte it looks at is 0. So the reader is
 * modelled: bits come from the window at VE_DEC_H265_BITS_ADDR, most
 * significant bit first. inferred from that use: INIT_SWDEC starts at
 * BITS_OFFSET, SHOW_BITS leaves the position, GET_BITS (not used by the
 * driver) moves it, bits past BITS_END_ADDR read 0.
 */
static void rg_ve_h265_bits(RgVeState *s, uint32_t trigger)
{
    uint32_t *r = s->regs;
    unsigned type = trigger & 0xf, n = extract32(trigger, 8, 6);
    uint32_t base = (r[VE_H265_BITS_ADDR >> 2] & 0x0fffffff) << 8;
    uint32_t end = r[VE_H265_BITS_END_ADDR >> 2] << 8;
    uint8_t buf[8] = { 0 };
    uint64_t v = 0;
    uint32_t addr, len, i;

    n = MIN(n, 32);
    if (type != VE_H265_TRIGGER_FLUSH_BITS && n) {
        addr = base + s->h265_bit_pos / 8;
        len = ((s->h265_bit_pos & 7) + n + 7) / 8;
        if (addr < end) {
            len = MIN(len, end - addr);
            if (!rg_ve_dma_rw(s, addr, buf, len, false)) {
                memset(buf, 0, sizeof(buf));
            }
        }
        for (i = 0; i < 8; i++) {
            v = (v << 8) | buf[i];
        }
        v <<= s->h265_bit_pos & 7;
        r[VE_H265_BITS_READ >> 2] = v >> (64 - n);
    }
    if (type != VE_H265_TRIGGER_SHOW_BITS) {
        s->h265_bit_pos += n;
    }
}

/* ------------------------------------------------------------------------ */
/* Registers                                                                */
/* ------------------------------------------------------------------------ */

static void rg_ve_reset_regs(RgVeState *s)
{
    /* reset values are not known from the sources read; 0 for all */
    memset(s->regs, 0, sizeof(s->regs));
    memset(s->iqm, 0, sizeof(s->iqm));
    memset(s->pending, 0, sizeof(s->pending));
    memset(s->avc_sram, 0, sizeof(s->avc_sram));
    s->avc_sram_ptr = 0;
    s->h264_header_bits = 0;
    s->h265_bit_pos = 0;
    timer_del(&s->done_timer);
    rg_ve_update_irq(s);
}

/*
 * cedrus_hw.c cedrus_hw_resume(): reset_control_reset(), then the bus,
 * module and RAM clocks; cedrus_watchdog() resets the block after a job
 * that timed out. inferred, as for the crypto engine: the registers only
 * answer with the bus reset released and the bus gate open, and asserting
 * the reset clears them.
 */
static bool rg_ve_alive(RgVeState *s, hwaddr addr, bool write)
{
    uint32_t bgr = rg34xxsp_ccu_peek(CCU_VE_BGR);

    if (!(bgr & CCU_VE_BGR_RST)) {
        rg_ve_reset_regs(s);
    }
    if ((bgr & (CCU_VE_BGR_RST | CCU_VE_BGR_GATE)) ==
        (CCU_VE_BGR_RST | CCU_VE_BGR_GATE)) {
        return true;
    }
    qemu_log_mask(LOG_GUEST_ERROR, "rg34xxsp-ve: %s of register 0x%"
                  HWADDR_PRIx " while the block is %s\n",
                  write ? "write" : "read", addr,
                  bgr & CCU_VE_BGR_RST ? "not clocked" : "in reset");
    return false;
}

static uint64_t rg_ve_read(void *opaque, hwaddr addr, unsigned size)
{
    RgVeState *s = opaque;

    if (!rg_ve_alive(s, addr, false)) {
        return 0;
    }
    if (addr == VE_VERSION) {
        /*
         * The engine's IP version (VE_VERSION_SHIFT 16). No source read
         * gives the H616's value and cedrus never reads the register, so
         * the model answers 0 rather than a guess.
         */
        qemu_log_mask(LOG_UNIMP, "rg34xxsp-ve: VE_VERSION read, the H616 "
                      "value is not known to the model\n");
        return 0;
    }
    /*
     * Everything else reads back as written. The busy bits the driver
     * polls (VE_H264_STATUS_VLD_BUSY in cedrus_h264.c
     * cedrus_skip_bits(), VE_DEC_H265_STATUS_VLD_BUSY in cedrus_h265.c,
     * VE_H264_STATUS_VP8_UPPROB_BUSY in cedrus_vp8.c) are never set here,
     * so those loops end at once. VE_DEC_H265_BITS_READ holds what
     * rg_ve_h265_bits() put there; VE_H264_BASIC_BITS, which only the VP8
     * header parser reads (cedrus_vp8.c read_bits()), reads 0.
     */
    return s->regs[addr >> 2];
}

static void rg_ve_write(void *opaque, hwaddr addr, uint64_t val,
                        unsigned size)
{
    RgVeState *s = opaque;
    uint32_t v = val;

    if (!rg_ve_alive(s, addr, true)) {
        return;
    }
    switch (addr) {
    case VE_MPEG_IQMINPUT:
        /* VE_DEC_MPEG_IQMINPUT_WEIGHT(i, v): index 13:8, weight 7:0 */
        s->iqm[!!(v & VE_MPEG_IQMINPUT_INTRA)][extract32(v, 8, 6)] = v & 0xff;
        s->regs[addr >> 2] = v;
        break;
    case VE_MPEG_STATUS:
    case VE_H264_STATUS:
    case VE_H265_STATUS:
        /*
         * cedrus_mpeg2_irq_clear() writes CHECK_MASK, cedrus_h264_irq_clear()
         * INT_MASK, cedrus_h265_irq_clear() CHECK_MASK: write one to clear.
         */
        s->regs[addr >> 2] &= ~v;
        rg_ve_update_irq(s);
        break;
    case VE_MPEG_CTRL:
    case VE_H264_CTRL:
    case VE_H265_CTRL:
        s->regs[addr >> 2] = v;
        rg_ve_update_irq(s);
        break;
    case VE_MPEG_TRIGGER:
        s->regs[addr >> 2] = v;
        rg_ve_mpeg_trigger(s, v);
        break;
    case VE_H264_TRIGGER_TYPE:
        /*
         * cedrus_h264_trigger(): AVC_SLICE_DECODE decodes the slice.
         * cedrus_vp8_trigger(): VP8_SLICE_DECODE has no decoder:
         * DECODE_ERR_INT, which cedrus_vp8_irq_status() turns into
         * CEDRUS_IRQ_ERROR. INIT_SWDEC and FLUSH_BITS count the header
         * bits cedrus_skip_bits() steps over, where the slice decode then
         * starts; the VP8 bit reader does nothing here.
         */
        s->regs[addr >> 2] = v;
        if ((v & 0xf) == VE_H264_TRIGGER_AVC_SLICE_DECODE) {
            rg_ve_h264_trigger(s);
        } else if ((v & 0xf) == VE_H264_TRIGGER_INIT_SWDEC) {
            s->h264_header_bits = 0;
        } else if ((v & 0xf) == VE_H264_TRIGGER_FLUSH_BITS) {
            /* cedrus_skip_bits(): VE_H264_TRIGGER_TYPE_N_BITS(), 13:8 */
            s->h264_header_bits += extract32(v, 8, 6);
        } else if ((v & 0xf) == VE_H264_TRIGGER_VP8_SLICE_DECODE) {
            s->vp8_started++;
            s->vp8_errors++;
            rg_ve_finish_later(s, RG_VE_ENG_H264, VE_STATUS_ERROR);
        }
        break;
    case VE_AVC_SRAM_PORT_OFFSET:
        s->regs[addr >> 2] = v;
        s->avc_sram_ptr = v;
        break;
    case VE_AVC_SRAM_PORT_DATA:
        /*
         * cedrus_h264_write_sram(): the offset once, then one word after
         * another. inferred: each data write moves the offset on by 4.
         */
        if (s->avc_sram_ptr / 4 < VE_AVC_SRAM_WORDS) {
            s->avc_sram[s->avc_sram_ptr / 4] = v;
        }
        s->avc_sram_ptr += 4;
        break;
    case VE_H265_TRIGGER:
        /* cedrus_h265_trigger(): DEC_SLICE; cedrus_h265_irq_status() */
        s->regs[addr >> 2] = v;
        switch (v & 0xf) {
        case VE_H265_TRIGGER_DEC_SLICE:
            s->hevc_started++;
            s->hevc_errors++;
            rg_ve_finish_later(s, RG_VE_ENG_H265, VE_STATUS_ERROR);
            break;
        case VE_H265_TRIGGER_INIT_SWDEC:
            s->h265_bit_pos = s->regs[VE_H265_BITS_OFFSET >> 2];
            break;
        case VE_H265_TRIGGER_FLUSH_BITS:
        case VE_H265_TRIGGER_GET_BITS:
        case VE_H265_TRIGGER_SHOW_BITS:
            rg_ve_h265_bits(s, v);
            break;
        default:
            break;
        }
        break;
    default:
        s->regs[addr >> 2] = v;
        break;
    }
}

static const MemoryRegionOps rg_ve_ops = {
    .read = rg_ve_read,
    .write = rg_ve_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
    .impl = { .min_access_size = 4, .max_access_size = 4 },
};

/* ------------------------------------------------------------------------ */
/* Device                                                                   */
/* ------------------------------------------------------------------------ */

static void rg_ve_reset_hold(Object *obj, ResetType type)
{
    RgVeState *s = RG_VE(obj);

    rg_ve_reset_regs(s);
    s->mpeg2_started = s->mpeg2_finished = s->mpeg2_errors = 0;
    s->h264_started = s->h264_errors = 0;
    s->h264_bitstream_bytes = 0;
    s->h264_finished = s->h264_unsupported = 0;
    s->h264_cavlc = s->h264_cabac = s->h264_max_decode_us = 0;
    memset(s->h264_mbs, 0, sizeof(s->h264_mbs));
    memset(s->h264_tools, 0, sizeof(s->h264_tools));
    s->h264_last_error = s->h264_last_unsupported = NULL;
    memset(s->h264_last, 0, sizeof(s->h264_last));
    s->hevc_started = s->hevc_errors = 0;
    s->vp8_started = s->vp8_errors = 0;
    s->other_triggers = 0;
    s->dma_faults = 0;
    s->mpeg2_bitstream_bytes = 0;
    s->mpeg2_macroblocks = 0;
    s->last_width = s->last_height = 0;
    s->last_bitstream_bytes = 0;
    s->last_picture_type = 0;
    s->last_error = NULL;
}

static int rg_ve_post_load(void *opaque, int version_id)
{
    rg_ve_update_irq(opaque);
    return 0;
}

static const VMStateDescription vmstate_rg_ve = {
    .name = TYPE_RG_VE,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = rg_ve_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, RgVeState, RG_VE_NREGS),
        VMSTATE_UINT8_2DARRAY(iqm, RgVeState, 2, 64),
        VMSTATE_UINT32_ARRAY(pending, RgVeState, RG_VE_NUM_ENG),
        VMSTATE_TIMER(done_timer, RgVeState),
        VMSTATE_UINT32(mpeg2_started, RgVeState),
        VMSTATE_UINT32(mpeg2_finished, RgVeState),
        VMSTATE_UINT32(mpeg2_errors, RgVeState),
        VMSTATE_UINT32_ARRAY(avc_sram, RgVeState, VE_AVC_SRAM_WORDS),
        VMSTATE_UINT32(avc_sram_ptr, RgVeState),
        VMSTATE_UINT32(h264_header_bits, RgVeState),
        VMSTATE_UINT32(h265_bit_pos, RgVeState),
        VMSTATE_UINT64(h264_bitstream_bytes, RgVeState),
        VMSTATE_UINT32_ARRAY(h264_last, RgVeState, 8),
        VMSTATE_UINT32(h264_started, RgVeState),
        VMSTATE_UINT32(h264_errors, RgVeState),
        VMSTATE_UINT32(hevc_started, RgVeState),
        VMSTATE_UINT32(hevc_errors, RgVeState),
        VMSTATE_UINT32(vp8_started, RgVeState),
        VMSTATE_UINT32(vp8_errors, RgVeState),
        VMSTATE_UINT32(other_triggers, RgVeState),
        VMSTATE_UINT32(dma_faults, RgVeState),
        VMSTATE_UINT64(mpeg2_bitstream_bytes, RgVeState),
        VMSTATE_UINT64(mpeg2_macroblocks, RgVeState),
        VMSTATE_UINT32(last_width, RgVeState),
        VMSTATE_UINT32(last_height, RgVeState),
        VMSTATE_UINT32(last_bitstream_bytes, RgVeState),
        VMSTATE_UINT8(last_picture_type, RgVeState),
        VMSTATE_UINT32(h264_finished, RgVeState),
        VMSTATE_UINT32(h264_unsupported, RgVeState),
        VMSTATE_UINT32(h264_cavlc, RgVeState),
        VMSTATE_UINT32(h264_cabac, RgVeState),
        VMSTATE_UINT64_ARRAY(h264_mbs, RgVeState, RG_VE_H264_MB_NTYPES),
        VMSTATE_UINT64_ARRAY(h264_tools, RgVeState, RG_VE_H264_TOOL_N),
        VMSTATE_END_OF_LIST()
    }
};

static void rg_ve_realize(DeviceState *dev, Error **errp)
{
    RgVeState *s = RG_VE(dev);

    if (!s->dma_mr) {
        error_setg(errp, TYPE_RG_VE " 'dma-memory' link not set");
        return;
    }
    address_space_init(&s->dma_as, s->dma_mr, "rg34xxsp-ve-dma");
    timer_init_ns(&s->done_timer, QEMU_CLOCK_VIRTUAL, rg_ve_done, s);
    rg_ve_mpeg2_init();
    s->h264 = rg_ve_h264_new();
}

static char *rg_ve_get_picture_type(Object *obj, Error **errp)
{
    static const char *const names[] = { "none", "I", "P", "B" };
    RgVeState *s = RG_VE(obj);

    return g_strdup(s->last_picture_type < G_N_ELEMENTS(names) ?
                    names[s->last_picture_type] : "other");
}

static char *rg_ve_get_last_error(Object *obj, Error **errp)
{
    RgVeState *s = RG_VE(obj);

    return g_strdup(s->last_error ? s->last_error : "");
}

static void rg_ve_init(Object *obj)
{
    RgVeState *s = RG_VE(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);
    const struct {
        const char *name;
        uint32_t *p;
    } u32[] = {
        /* MPEG-2 pictures: triggers, ended with SUCCESS, ended otherwise */
        { "mpeg2-started", &s->mpeg2_started },
        { "mpeg2-finished", &s->mpeg2_finished },
        { "mpeg2-errors", &s->mpeg2_errors },
        /*
         * H.264 slices: triggers, ended with SLICE_DECODE_INT, ended with
         * DECODE_ERR_INT (of those: for a feature the model lacks), slices
         * finished by entropy coder, host microseconds of the slowest one
         */
        { "h264-started", &s->h264_started },
        { "h264-finished", &s->h264_finished },
        { "h264-errors", &s->h264_errors },
        { "h264-unsupported", &s->h264_unsupported },
        { "h264-slices-cavlc", &s->h264_cavlc },
        { "h264-slices-cabac", &s->h264_cabac },
        { "h264-max-decode-us", &s->h264_max_decode_us },
        /* slice-decode triggers of the engines without a decoder */
        { "hevc-started", &s->hevc_started },
        { "hevc-errors", &s->hevc_errors },
        { "vp8-started", &s->vp8_started },
        { "vp8-errors", &s->vp8_errors },
        { "other-triggers", &s->other_triggers },
        { "dma-faults", &s->dma_faults },
        /* the last MPEG-2 picture or H.264 slice: coded size, bytes */
        { "last-width", &s->last_width },
        { "last-height", &s->last_height },
        { "last-bitstream-bytes", &s->last_bitstream_bytes },
    };
    size_t i;

    memory_region_init_io(&s->iomem, obj, &rg_ve_ops, s, TYPE_RG_VE,
                          RG_VE_MMIO_SIZE);
    sysbus_init_mmio(sbd, &s->iomem);
    sysbus_init_irq(sbd, &s->irq);
    for (i = 0; i < G_N_ELEMENTS(u32); i++) {
        object_property_add_uint32_ptr(obj, u32[i].name, u32[i].p,
                                       OBJ_PROP_FLAG_READ);
    }
    object_property_add_uint64_ptr(obj, "mpeg2-bitstream-bytes",
                                   &s->mpeg2_bitstream_bytes,
                                   OBJ_PROP_FLAG_READ);
    object_property_add_uint64_ptr(obj, "mpeg2-macroblocks",
                                   &s->mpeg2_macroblocks, OBJ_PROP_FLAG_READ);
    object_property_add_str(obj, "last-picture-type", rg_ve_get_picture_type,
                            NULL);
    object_property_add_str(obj, "last-error", rg_ve_get_last_error, NULL);
    object_property_add_uint64_ptr(obj, "h264-bitstream-bytes",
                                   &s->h264_bitstream_bytes,
                                   OBJ_PROP_FLAG_READ);
    object_property_add_str(obj, "h264-last-slice", rg_ve_get_h264_last, NULL);
    {
        /* macroblocks of finished H.264 slices by type */
        static const char *const mb_names[RG_VE_H264_MB_NTYPES] = {
            "h264-mb-intra", "h264-mb-p", "h264-mb-b", "h264-mb-skip",
            "h264-mb-pcm"
        };

        for (i = 0; i < RG_VE_H264_MB_NTYPES; i++) {
            object_property_add_uint64_ptr(obj, mb_names[i], &s->h264_mbs[i],
                                           OBJ_PROP_FLAG_READ);
        }
    }
    object_property_add_str(obj, "h264-tools", rg_ve_get_h264_tools, NULL);
    object_property_add_str(obj, "h264-last-error", rg_ve_get_h264_error,
                            NULL);
    object_property_add_str(obj, "h264-last-unsupported",
                            rg_ve_get_h264_unsupported, NULL);
}

static const Property rg_ve_props[] = {
    DEFINE_PROP_LINK("dma-memory", RgVeState, dma_mr, TYPE_MEMORY_REGION,
                     MemoryRegion *),
};

static void rg_ve_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->realize = rg_ve_realize;
    dc->vmsd = &vmstate_rg_ve;
    rc->phases.hold = rg_ve_reset_hold;
    device_class_set_props(dc, rg_ve_props);
}

static const TypeInfo rg_ve_types[] = {
    {
        .name = TYPE_RG_VE,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(RgVeState),
        .instance_init = rg_ve_init,
        .class_init = rg_ve_class_init,
    },
};

DEFINE_TYPES(rg_ve_types)
