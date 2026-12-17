/*
 * Anbernic RG34XX-SP (Allwinner H700 / H616 family) machine:
 * DMA controller and internal audio codec.
 *
 *   TYPE_RG_DMA    dma-controller@3002000, as Linux drivers/dma/sun6i-dma.c
 *                  drives it with sun50i_a100_dma_cfg (the H616 fallback).
 *   TYPE_RG_CODEC  codec@5096000, the H616 playback-only audio codec, as
 *                  Linux sound/soc/sunxi/sun4i-codec.c drives it with
 *                  sun50i_h616_codec_quirks.
 *
 * The two live in one file because the codec's DAC request line (DRQ 6) is
 * what moves a DMA channel: the codec pulls PCM bytes through the DMA model
 * at the programmed sample rate from a QEMU_CLOCK_VIRTUAL timer, so period
 * interrupts reach the guest in virtual real time with any audio backend,
 * and with none.
 *
 * Written from the drivers at torvalds/linux 97d73c8 plus the ReduxOS
 * patches; comments name the driver function each behaviour follows.
 * "inferred" marks behaviour the drivers do not state. Desk work: nothing
 * here was compared with real hardware.
 *
 * Copyright (c) 2026 The ReduxOS project
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include <math.h>
#include "qapi/error.h"
#include "qemu/audio.h"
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

OBJECT_DECLARE_SIMPLE_TYPE(RgDmaState, RG_DMA)
OBJECT_DECLARE_SIMPLE_TYPE(RgCodecState, RG_CODEC)

/* ---- DMA controller registers: drivers/dma/sun6i-dma.c, its defines ---- */

#define RG_DMA_MMIO_SIZE        0x1000
#define RG_DMA_NCHAN            16      /* dma-channels = <16> */

#define DMA_IRQ_EN0             0x00    /* DMA_IRQ_EN_OFFSET_A31, ch 0-7 */
#define DMA_IRQ_EN1             0x04    /* channels 8-15 (DMA_IRQ_STRIDE_A31) */
#define DMA_IRQ_STAT0           0x10    /* DMA_IRQ_STAT_OFFSET_A31 */
#define DMA_IRQ_STAT1           0x14
#define DMA_STAT                0x30    /* read only by a dev_dbg dump */
#define DMA_COMMON_END          0x100
#define DMA_IRQ_HALF            BIT(0)
#define DMA_IRQ_PKG             BIT(1)
#define DMA_IRQ_QUEUE           BIT(2)
#define DMA_IRQ_CHAN_WIDTH      4
#define DMA_IRQ_CHAN_NR         8       /* DMA_IRQ_CHAN_NR_A31 */

#define DMA_CHAN_BASE           0x100   /* sun6i_dma_probe() */
#define DMA_CHAN_SIZE           0x40
#define DMA_CHAN_ENABLE         0x00
#define DMA_CHAN_ENABLE_START   BIT(0)
#define DMA_CHAN_PAUSE          0x04
#define DMA_CHAN_PAUSE_PAUSE    BIT(1)
#define DMA_CHAN_LLI_ADDR       0x08
#define DMA_CHAN_CUR_CFG        0x0c
#define DMA_CHAN_CUR_SRC        0x10
#define DMA_CHAN_CUR_DST        0x14
#define DMA_CHAN_CUR_CNT        0x18
#define DMA_CHAN_CUR_PARA       0x1c

/* cfg word: DMA_CHAN_CFG_{SRC,DST}_{DRQ_H6,MODE_H6,WIDTH} */
#define CFG_SRC_DRQ(cfg)        extract32(cfg, 0, 6)
#define CFG_SRC_IO              BIT(8)
#define CFG_SRC_WIDTH(cfg)      (1u << extract32(cfg, 9, 2))
#define CFG_DST_DRQ(cfg)        extract32(cfg, 16, 6)
#define CFG_DST_IO              BIT(24)
#define CFG_DST_WIDTH(cfg)      (1u << extract32(cfg, 25, 2))

#define LLI_LAST_ITEM           0xfffff800u
#define LLI_LEN_MASK            0x01ffffffu /* inferred: 32 MiB - 1 max */
#define DRQ_SDRAM               1
#define DRQ_CODEC_TX            6       /* codec node: dmas = <&dma 6> */

/* Work one call may do for the guest before it yields to the main loop */
#define RG_DMA_ITEMS_PER_RUN    64
#define RG_DMA_BYTES_PER_RUN    (1 * MiB)
#define RG_DMA_CHUNK            4096
#define RG_DMA_IO_CHUNK         256     /* fixed-address writes per step */
#define RG_DMA_IO_COST          128     /* budget one such byte costs */
#define RG_DMA_RETRY_NS         (1 * SCALE_MS)

typedef enum {
    RG_DMA_KIND_INSTANT,        /* the far end is always ready */
    RG_DMA_KIND_CODEC,          /* paced by the codec's DAC request line */
    RG_DMA_KIND_STALL,          /* no model asserts this request line */
} RgDmaKind;

typedef struct RgDmaChan {
    uint32_t en;                /* bit 0: a list is loaded and running */
    uint32_t pause;
    uint32_t lli;               /* DMA_CHAN_LLI_ADDR: the item loaded next */
    uint32_t cfg;
    uint32_t para;
    uint32_t len;               /* length of the current item */
    uint32_t cnt;               /* bytes of it still to move */
    uint64_t src;
    uint64_t dst;
} RgDmaChan;

struct RgDmaState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    qemu_irq irq;
    MemoryRegion *dma_mr;
    AddressSpace dma_as;
    RgCodecState *codec;
    QEMUTimer *timer;           /* continues work cut off by the budget */
    bool in_service;            /* a transfer loop is on the stack */

    uint32_t irq_en[2];
    uint32_t irq_stat[2];
    uint32_t regs[DMA_COMMON_END / 4];
    RgDmaChan ch[RG_DMA_NCHAN];
};

/* ---- Codec registers: sun4i-codec.c, "H616 specific registers" ---- */

#define RG_CODEC_MMIO_SIZE      0x400

#define CODEC_DAC_DPC           0x000   /* SUN4I_CODEC_DAC_DPC */
#define DAC_DPC_EN_DA           BIT(31)
#define CODEC_DAC_FIFOC         0x010   /* SUN50I_H616_CODEC_DAC_FIFOC */
#define DAC_FIFOC_MONO_EN       BIT(6)
#define DAC_FIFOC_TX_SAMPLE_BITS BIT(5)
#define DAC_FIFOC_DAC_DRQ_EN    BIT(4)
#define DAC_FIFOC_FIFO_FLUSH    BIT(0)
#define CODEC_DAC_FIFO_STA      0x014   /* SUN50I_DAC_FIFO_STA */
#define DAC_FIFO_STA_TXE_INT    BIT(3)
#define CODEC_DAC_TXDATA        0x020   /* SUN8I_H3_CODEC_DAC_TXDATA */
#define CODEC_AC_DAC            0x310   /* SUN50I_H616_DAC_AC_DAC_REG */
#define AC_DAC_LEN              BIT(15)
#define AC_DAC_REN              BIT(14)
#define AC_DAC_LINEOUTL_EN      BIT(13)
#define AC_DAC_LINEOUTR_EN      BIT(11)
#define AC_DAC_RESET            0x00150000 /* docs/hardware/audio.md (manual) */
#define CODEC_AC_MIXER          0x314   /* SUN50I_H616_DAC_AC_MIXER_REG */
#define AC_MIXER_LMIX_LDAC      BIT(21)
#define AC_MIXER_LMIX_RDAC      BIT(20)
#define AC_MIXER_RMIX_RDAC      BIT(17)
#define AC_MIXER_RMIX_LDAC      BIT(16)
#define AC_MIXER_LMIXEN         BIT(11)
#define AC_MIXER_RMIXEN         BIT(10)

/* Clock unit, drivers/clk/sunxi-ng/ccu-sun50i-h616.c pll_audio_hs_clk */
#define CCU_PLL_AUDIO           0x078   /* N - 1 in bits 15:8 */
#define CCU_PLL_AUDIO_PAT       0x178   /* sigma-delta pattern */
#define PLL_AUDIO_PAT_44K1      0xc001288d /* pll_audio_sdm_table, 90.3168M */
#define PLL_AUDIO_PAT_48K       0xc001eb85 /* pll_audio_sdm_table, 98.304M */
#define PLL_AUDIO_N_44K1        (22 - 1)
#define PLL_AUDIO_N_48K         (40 - 1)

#define RG_CODEC_RING           65536   /* bytes; a multiple of every frame */
#define RG_CODEC_CHUNK          16384   /* most bytes pulled per timer run */
#define RG_CODEC_TICK_HZ        1000    /* pull granularity */
#define RG_CODEC_MIN_NS         (250 * SCALE_US)
#define RG_CODEC_LATENCY_MS     150     /* staged audio kept at most */

struct RgCodecState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    AudioBackend *audio_be;
    SWVoiceOut *voice;
    struct audsettings as;      /* settings of the running stream */
    RgDmaState *dma;            /* set by the DMA model's realize */
    QEMUTimer *timer;

    uint32_t regs[RG_CODEC_MMIO_SIZE / 4];
    uint32_t amp;               /* PI5 pad level: speaker amplifier enable */

    bool running;
    uint32_t frame_bytes;
    int64_t base_ns;            /* virtual time the frame count starts at */
    uint64_t pulled;            /* frames taken from the DMA since then */
    int64_t armed_ns;           /* when the timer was last set to run */

    /* Counters for the host (QOM, read-only); they are not guest state */
    uint64_t stat_starts;       /* streams started */
    uint64_t stat_frames;       /* frames taken from the DMA, all streams */
    uint64_t stat_slips;        /* times the stream gave up catching up */
    uint64_t stat_slip_frames;  /* frames of stream time given up that way */
    uint64_t stat_late_max_us;  /* latest a pull ran after it was due */

    uint32_t ring_rd;
    uint32_t ring_len;
    uint32_t ring_limit;
    uint8_t ring[RG_CODEC_RING];
    uint8_t chunk[RG_CODEC_CHUNK];
};

static void rg_codec_update(RgCodecState *s);
static void rg_dma_service(RgDmaState *s, unsigned n);

/* ---- DMA controller ---- */

static void rg_dma_update_irq(RgDmaState *s)
{
    /* level, as GIC_SPI 42 IRQ_TYPE_LEVEL_HIGH in sun50i-h616.dtsi */
    qemu_set_irq(s->irq, (s->irq_stat[0] & s->irq_en[0]) ||
                         (s->irq_stat[1] & s->irq_en[1]));
}

static void rg_dma_raise(RgDmaState *s, unsigned n, uint32_t bits)
{
    unsigned reg = n / DMA_IRQ_CHAN_NR;
    unsigned shift = (n % DMA_IRQ_CHAN_NR) * DMA_IRQ_CHAN_WIDTH;

    /*
     * sun6i_dma_interrupt() masks what it reads with the type it enabled in
     * sun6i_dma_start_desc(), so it does not show whether a disabled event
     * latches. inferred: only enabled events latch, which leaves no stale
     * bit behind when a channel is reused with another interrupt type.
     */
    s->irq_stat[reg] |= (bits << shift) & s->irq_en[reg];
    rg_dma_update_irq(s);
}

/* A channel changed: the codec looks again at whether its stream runs */
static void rg_dma_kick_codec(RgDmaState *s)
{
    if (s->codec) {
        rg_codec_update(s->codec);
    }
}

static RgDmaKind rg_dma_kind(uint32_t cfg)
{
    /*
     * The request lines decide, not the channel number: sun6i_dma_tasklet()
     * hands a transfer the lowest free physical channel.
     */
    if (CFG_SRC_DRQ(cfg) != DRQ_SDRAM) {
        /*
         * Device to memory (8250_dma.c RX on DRQ 15; the H616 codec has no
         * capture). No model pushes data, so the request line never rises
         * and the channel stays busy with CUR_CNT untouched until the guest
         * stops it; completing it would hand the guest bytes nobody sent.
         */
        return RG_DMA_KIND_STALL;
    }
    if (CFG_DST_DRQ(cfg) == DRQ_CODEC_TX) {
        return RG_DMA_KIND_CODEC;
    }
    /*
     * sun6i_dma_prep_dma_memcpy() (both DRQ_SDRAM) and memory to any other
     * device, in this device tree UART1 TX on DRQ 15 (8250_dma.c
     * serial8250_tx_dma()). inferred: such a device always takes the data.
     */
    return RG_DMA_KIND_INSTANT;
}

static bool rg_dma_chan_active(const RgDmaChan *ch)
{
    return ch->en && !(ch->pause & DMA_CHAN_PAUSE_PAUSE);
}

/* Load the item DMA_CHAN_LLI_ADDR points at: struct sun6i_dma_lli */
static bool rg_dma_load(RgDmaState *s, unsigned n)
{
    RgDmaChan *ch = &s->ch[n];
    /* inferred: items are 4-byte aligned (sun6i_dma_probe() dma pool) */
    hwaddr addr = ch->lli & ~3u;
    uint32_t lli[6];

    if (dma_memory_read(&s->dma_as, addr, lli, sizeof(lli),
                        MEMTXATTRS_UNSPECIFIED) != MEMTX_OK) {
        qemu_log_mask(LOG_GUEST_ERROR, "rg34xxsp-dma: channel %u: cannot read"
                      " the descriptor at 0x%" HWADDR_PRIx ", stopped\n",
                      n, addr);
        ch->en = 0;
        return false;
    }
    ch->cfg = le32_to_cpu(lli[0]);
    ch->para = le32_to_cpu(lli[4]);
    /* sun6i_dma_set_addr(): address bits 33:32 in para 17:16 and 19:18 */
    ch->src = le32_to_cpu(lli[1]) | (uint64_t)extract32(ch->para, 16, 2) << 32;
    ch->dst = le32_to_cpu(lli[2]) | (uint64_t)extract32(ch->para, 18, 2) << 32;
    ch->len = le32_to_cpu(lli[3]) & LLI_LEN_MASK;
    ch->cnt = ch->len;
    /*
     * sun6i_get_chan_size() looks for the item whose p_lli_next equals this
     * register, so while an item runs it reads that item's link, not the
     * item's own address.
     */
    ch->lli = le32_to_cpu(lli[5]);
    return true;
}

/* The current item is finished: interrupt, then the next item or the end */
static void rg_dma_item_done(RgDmaState *s, unsigned n)
{
    RgDmaChan *ch = &s->ch[n];
    uint32_t bits = DMA_IRQ_PKG;

    if (ch->lli == LLI_LAST_ITEM) {
        /*
         * End of the list. sun6i_dma_tasklet() writes no register when a
         * descriptor completes, so the channel stops by itself.
         */
        bits |= DMA_IRQ_QUEUE;
        ch->en = 0;
    } else {
        /* a cyclic list (sun6i_dma_prep_dma_cyclic()) goes round for ever */
        rg_dma_load(s, n);
    }
    /* PKG: vchan_cyclic_callback(), one ALSA period; QUEUE: cookie complete */
    rg_dma_raise(s, n, bits);
}

static void rg_dma_advance(RgDmaState *s, unsigned n, uint32_t bytes)
{
    RgDmaChan *ch = &s->ch[n];
    uint32_t half = ch->len / 2;
    bool cross;

    /* a bus write of the step may have reprogrammed this very channel */
    bytes = MIN(bytes, ch->cnt);
    cross = ch->cnt > half && ch->cnt - bytes <= half;

    /* LINEAR_MODE addresses count up, IO_MODE addresses stay */
    if (!(ch->cfg & CFG_SRC_IO)) {
        ch->src += bytes;
    }
    if (!(ch->cfg & CFG_DST_IO)) {
        ch->dst += bytes;
    }
    ch->cnt -= bytes;
    if (cross) {
        /* inferred from the name DMA_IRQ_HALF; the driver never enables it */
        rg_dma_raise(s, n, DMA_IRQ_HALF);
    }
}

/* Fetch @len bytes of the current item from its source side */
static void rg_dma_fetch(RgDmaState *s, RgDmaChan *ch, uint8_t *buf,
                         uint32_t len)
{
    MemTxResult res;

    if (!(ch->cfg & CFG_SRC_IO)) {
        res = dma_memory_read(&s->dma_as, ch->src, buf, len,
                              MEMTXATTRS_UNSPECIFIED);
    } else {
        /* a fixed memory address: one unit of the source width, repeated */
        uint32_t width = CFG_SRC_WIDTH(ch->cfg);
        uint8_t unit[8] = { 0 };
        uint32_t i;

        res = dma_memory_read(&s->dma_as, ch->src, unit, width,
                              MEMTXATTRS_UNSPECIFIED);
        for (i = 0; i < len; i += width) {
            memcpy(buf + i, unit, MIN(width, len - i));
        }
    }
    if (res != MEMTX_OK) {
        qemu_log_mask(LOG_GUEST_ERROR, "rg34xxsp-dma: bad source address 0x%"
                      PRIx64 "\n", ch->src);
        memset(buf, 0, len);
    }
}

/* Move one bounded step of an always-ready transfer; returns its cost */
static uint32_t rg_dma_copy_step(RgDmaState *s, unsigned n)
{
    RgDmaChan *ch = &s->ch[n];
    uint8_t buf[RG_DMA_CHUNK];
    uint32_t len, cost, i;

    if (!(ch->cfg & CFG_DST_IO)) {
        len = MIN(ch->cnt, RG_DMA_CHUNK);
        cost = len;
        rg_dma_fetch(s, ch, buf, len);
        dma_memory_write(&s->dma_as, ch->dst, buf, len,
                         MEMTXATTRS_UNSPECIFIED);
    } else {
        /*
         * A device register: one bus write per unit of the destination
         * width, as set by the client (8250_dma.c: 1 byte to the UART THR).
         */
        uint32_t width = CFG_DST_WIDTH(ch->cfg);

        len = MIN(ch->cnt, RG_DMA_IO_CHUNK);
        cost = len * RG_DMA_IO_COST;
        rg_dma_fetch(s, ch, buf, len);
        for (i = 0; i < len; i += width) {
            dma_memory_write(&s->dma_as, ch->dst, buf + i,
                             MIN(width, len - i), MEMTXATTRS_UNSPECIFIED);
        }
    }
    rg_dma_advance(s, n, len);
    return cost;
}

/*
 * Run a transfer whose far end is always ready. It completes inside this
 * call, with its interrupts, unless it is longer than one call's budget
 * (a huge copy, or a cyclic list, which never ends by design); then the
 * timer carries on a millisecond later, so the main loop is never held.
 */
static void rg_dma_run_instant(RgDmaState *s, unsigned n)
{
    RgDmaChan *ch = &s->ch[n];
    unsigned items = RG_DMA_ITEMS_PER_RUN;
    int64_t budget = RG_DMA_BYTES_PER_RUN;

    s->in_service = true;
    while (rg_dma_chan_active(ch) &&
           rg_dma_kind(ch->cfg) == RG_DMA_KIND_INSTANT) {
        if (ch->cnt == 0) {
            if (items == 0) {
                break;
            }
            items--;
            rg_dma_item_done(s, n);
        } else if (budget > 0) {
            budget -= rg_dma_copy_step(s, n);
        } else {
            break;
        }
    }
    s->in_service = false;
    if (!rg_dma_chan_active(ch)) {
        return;
    }
    if (rg_dma_kind(ch->cfg) == RG_DMA_KIND_INSTANT) {
        timer_mod_ns(s->timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                     RG_DMA_RETRY_NS);
    } else {
        /* the list went on to an item of another request type */
        rg_dma_service(s, n);
    }
}

/* A channel was started or resumed: do what its request lines allow */
static void rg_dma_service(RgDmaState *s, unsigned n)
{
    RgDmaChan *ch = &s->ch[n];

    if (!rg_dma_chan_active(ch)) {
        return;
    }
    if (s->in_service) {
        /*
         * Reached through a bus write of a running transfer that landed on
         * this controller's own registers: no nesting, the timer does it.
         */
        timer_mod_ns(s->timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                     RG_DMA_RETRY_NS);
        return;
    }
    switch (rg_dma_kind(ch->cfg)) {
    case RG_DMA_KIND_INSTANT:
        rg_dma_run_instant(s, n);
        break;
    case RG_DMA_KIND_CODEC:
        rg_dma_kick_codec(s);
        break;
    case RG_DMA_KIND_STALL:
        break;
    }
}

static void rg_dma_timer(void *opaque)
{
    RgDmaState *s = opaque;
    unsigned n;

    for (n = 0; n < RG_DMA_NCHAN; n++) {
        rg_dma_service(s, n);
    }
}

/* The channel the codec's request line (DRQ 6) is moving, or -1 */
static int rg_dma_codec_chan(RgDmaState *s)
{
    unsigned n;

    for (n = 0; n < RG_DMA_NCHAN; n++) {
        if (rg_dma_chan_active(&s->ch[n]) &&
            rg_dma_kind(s->ch[n].cfg) == RG_DMA_KIND_CODEC) {
            return n;
        }
    }
    return -1;
}

/* Bytes left in the item the codec is being fed from */
static uint32_t rg_dma_codec_left(RgDmaState *s)
{
    int n = rg_dma_codec_chan(s);

    return n < 0 ? 0 : s->ch[n].cnt;
}

/*
 * The codec's DAC asks for up to @max bytes. They are read from the channel
 * whose destination request is DRQ 6; CUR_CNT counts down and every finished
 * item raises PKG and loads the next one. Returns the bytes delivered, less
 * than @max when the list ended or after RG_DMA_ITEMS_PER_RUN items.
 */
static uint32_t rg_dma_codec_pull(RgDmaState *s, uint8_t *buf, uint32_t max)
{
    int n = rg_dma_codec_chan(s);
    unsigned items = RG_DMA_ITEMS_PER_RUN;
    uint32_t done = 0;
    RgDmaChan *ch;

    if (n < 0) {
        return 0;
    }
    ch = &s->ch[n];
    while (rg_dma_chan_active(ch) &&
           rg_dma_kind(ch->cfg) == RG_DMA_KIND_CODEC) {
        if (ch->cnt == 0) {
            if (items == 0) {
                break;
            }
            items--;
            rg_dma_item_done(s, n);
        } else if (done < max) {
            uint32_t len = MIN(ch->cnt, max - done);

            /*
             * The samples are taken as they lie in guest memory; they are
             * not written through the MMIO path of DAC TXDATA (0x05096020).
             */
            rg_dma_fetch(s, ch, buf + done, len);
            rg_dma_advance(s, n, len);
            done += len;
        } else {
            break;
        }
    }
    if (rg_dma_chan_active(ch) && rg_dma_kind(ch->cfg) != RG_DMA_KIND_CODEC) {
        /* the list went on to another request type: the DMA timer's job */
        timer_mod_ns(s->timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
    }
    return done;
}

static void rg_dma_start(RgDmaState *s, unsigned n)
{
    RgDmaChan *ch = &s->ch[n];

    if (ch->lli == LLI_LAST_ITEM) {
        qemu_log_mask(LOG_GUEST_ERROR, "rg34xxsp-dma: channel %u enabled"
                      " with no descriptor\n", n);
        return;
    }
    ch->en = DMA_CHAN_ENABLE_START;
    if (rg_dma_load(s, n)) {
        rg_dma_service(s, n);
    }
}

static uint64_t rg_dma_read(void *opaque, hwaddr addr, unsigned size)
{
    RgDmaState *s = opaque;
    const RgDmaChan *ch;
    uint32_t val = 0;
    unsigned n;

    switch (addr) {
    case DMA_IRQ_EN0:
    case DMA_IRQ_EN1:
        return s->irq_en[(addr - DMA_IRQ_EN0) / 4];
    case DMA_IRQ_STAT0:
    case DMA_IRQ_STAT1:
        /* sun6i_dma_interrupt(): sun6i_read_irq_stat() */
        return s->irq_stat[(addr - DMA_IRQ_STAT0) / 4];
    case DMA_STAT:
        /* sun6i_dma_dump_com_regs() only; inferred: a busy bit per channel */
        for (n = 0; n < RG_DMA_NCHAN; n++) {
            val |= (s->ch[n].en & 1) << n;
        }
        return val;
    default:
        break;
    }
    if (addr < DMA_COMMON_END) {
        return s->regs[addr / 4];
    }
    n = (addr - DMA_CHAN_BASE) / DMA_CHAN_SIZE;
    if (n >= RG_DMA_NCHAN) {
        qemu_log_mask(LOG_UNIMP, "rg34xxsp-dma: read of unknown register 0x%"
                      HWADDR_PRIx "\n", addr);
        return 0;
    }
    ch = &s->ch[n];
    switch ((addr - DMA_CHAN_BASE) % DMA_CHAN_SIZE) {
    case DMA_CHAN_ENABLE:
        return ch->en;          /* inferred: reads back while busy */
    case DMA_CHAN_PAUSE:
        return ch->pause;
    case DMA_CHAN_LLI_ADDR:
        return ch->lli;         /* sun6i_get_chan_size() */
    case DMA_CHAN_CUR_CFG:
        return ch->cfg;         /* sun6i_dma_dump_chan_regs() */
    case DMA_CHAN_CUR_SRC:
        return (uint32_t)ch->src;
    case DMA_CHAN_CUR_DST:
        return (uint32_t)ch->dst;
    case DMA_CHAN_CUR_CNT:
        return ch->cnt;         /* sun6i_get_chan_size(): bytes left */
    case DMA_CHAN_CUR_PARA:
        return ch->para;
    default:
        return 0;               /* inferred: the driver uses nothing else */
    }
}

static void rg_dma_write(void *opaque, hwaddr addr, uint64_t val,
                         unsigned size)
{
    RgDmaState *s = opaque;
    RgDmaChan *ch;
    unsigned n;

    switch (addr) {
    case DMA_IRQ_EN0:
    case DMA_IRQ_EN1:
        /* sun6i_dma_start_desc(): one type per channel nibble */
        s->irq_en[(addr - DMA_IRQ_EN0) / 4] = val;
        rg_dma_update_irq(s);
        return;
    case DMA_IRQ_STAT0:
    case DMA_IRQ_STAT1:
        /* sun6i_dma_interrupt() writes back what it read: write 1 to clear */
        s->irq_stat[(addr - DMA_IRQ_STAT0) / 4] &= ~val;
        rg_dma_update_irq(s);
        return;
    case DMA_STAT:
        return;
    default:
        break;
    }
    if (addr < DMA_COMMON_END) {
        /*
         * Storage. Of these the driver writes only SUNXI_H3_DMA_GATE (0x28)
         * = SUNXI_H3_DMA_GATE_ENABLE in sun6i_enable_clock_autogate_h3().
         */
        s->regs[addr / 4] = val;
        return;
    }
    n = (addr - DMA_CHAN_BASE) / DMA_CHAN_SIZE;
    if (n >= RG_DMA_NCHAN) {
        qemu_log_mask(LOG_UNIMP, "rg34xxsp-dma: write of unknown register 0x%"
                      HWADDR_PRIx "\n", addr);
        return;
    }
    ch = &s->ch[n];
    switch ((addr - DMA_CHAN_BASE) % DMA_CHAN_SIZE) {
    case DMA_CHAN_ENABLE:
        if (val & DMA_CHAN_ENABLE_START) {
            /* sun6i_dma_start_desc(): LLI_ADDR first, then ENABLE */
            if (!ch->en) {
                rg_dma_start(s, n);
            }
        } else if (ch->en) {
            /* sun6i_dma_terminate_all(): stop at once, raise nothing */
            ch->en = 0;
            rg_dma_kick_codec(s);
        }
        break;
    case DMA_CHAN_PAUSE:
        /* sun6i_dma_pause() writes bit 1, sun6i_dma_resume() writes 0 */
        ch->pause = val & DMA_CHAN_PAUSE_PAUSE;
        if (ch->pause) {
            rg_dma_kick_codec(s);
        } else {
            rg_dma_service(s, n);
        }
        break;
    case DMA_CHAN_LLI_ADDR:
        ch->lli = val;
        break;
    default:
        /* CUR_* show the running transfer; the rest is not used: ignored */
        break;
    }
}

static const MemoryRegionOps rg_dma_ops = {
    .read = rg_dma_read,
    .write = rg_dma_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
    .impl = { .min_access_size = 4, .max_access_size = 4 },
};

static void rg_dma_reset_hold(Object *obj, ResetType type)
{
    RgDmaState *s = RG_DMA(obj);

    timer_del(s->timer);
    memset(s->irq_en, 0, sizeof(s->irq_en));
    memset(s->irq_stat, 0, sizeof(s->irq_stat));
    memset(s->regs, 0, sizeof(s->regs));
    memset(s->ch, 0, sizeof(s->ch));
    rg_dma_update_irq(s);
}

static int rg_dma_post_load(void *opaque, int version_id)
{
    RgDmaState *s = opaque;

    rg_dma_kick_codec(s);
    return 0;
}

static const VMStateDescription vmstate_rg_dma_chan = {
    .name = "rg34xxsp-dma-chan",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(en, RgDmaChan),
        VMSTATE_UINT32(pause, RgDmaChan),
        VMSTATE_UINT32(lli, RgDmaChan),
        VMSTATE_UINT32(cfg, RgDmaChan),
        VMSTATE_UINT32(para, RgDmaChan),
        VMSTATE_UINT32(len, RgDmaChan),
        VMSTATE_UINT32(cnt, RgDmaChan),
        VMSTATE_UINT64(src, RgDmaChan),
        VMSTATE_UINT64(dst, RgDmaChan),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_rg_dma = {
    .name = TYPE_RG_DMA,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = rg_dma_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_TIMER_PTR(timer, RgDmaState),
        VMSTATE_UINT32_ARRAY(irq_en, RgDmaState, 2),
        VMSTATE_UINT32_ARRAY(irq_stat, RgDmaState, 2),
        VMSTATE_UINT32_ARRAY(regs, RgDmaState, DMA_COMMON_END / 4),
        VMSTATE_STRUCT_ARRAY(ch, RgDmaState, RG_DMA_NCHAN, 1,
                             vmstate_rg_dma_chan, RgDmaChan),
        VMSTATE_END_OF_LIST()
    },
};

static void rg_dma_realize(DeviceState *dev, Error **errp)
{
    RgDmaState *s = RG_DMA(dev);

    if (!s->dma_mr) {
        error_setg(errp, TYPE_RG_DMA " 'dma-memory' link not set");
        return;
    }
    address_space_init(&s->dma_as, s->dma_mr, "rg34xxsp-dma");
    s->timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, rg_dma_timer, s);
    if (s->codec) {
        /* the codec's request line: it pulls with rg_dma_codec_pull() */
        s->codec->dma = s;
    }
}

static void rg_dma_init(Object *obj)
{
    RgDmaState *s = RG_DMA(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);

    memory_region_init_io(&s->iomem, obj, &rg_dma_ops, s, TYPE_RG_DMA,
                          RG_DMA_MMIO_SIZE);
    sysbus_init_mmio(sbd, &s->iomem);
    sysbus_init_irq(sbd, &s->irq);
}

static const Property rg_dma_props[] = {
    DEFINE_PROP_LINK("dma-memory", RgDmaState, dma_mr, TYPE_MEMORY_REGION,
                     MemoryRegion *),
    DEFINE_PROP_LINK("codec", RgDmaState, codec, TYPE_RG_CODEC,
                     RgCodecState *),
};

static void rg_dma_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->realize = rg_dma_realize;
    dc->vmsd = &vmstate_rg_dma;
    rc->phases.hold = rg_dma_reset_hold;
    device_class_set_props(dc, rg_dma_props);
}

/* ---- Audio codec ---- */

#define CODEC_REG(s, off)       ((s)->regs[(off) / 4])

/* Which rate family PLL_AUDIO is set for: sun4i_codec_get_mod_freq() */
static bool rg_codec_family_44k1(void)
{
    uint32_t pat = rg34xxsp_ccu_peek(CCU_PLL_AUDIO_PAT);
    uint32_t n = extract32(rg34xxsp_ccu_peek(CCU_PLL_AUDIO), 8, 8);

    /*
     * The driver picks 22.5792 MHz or 24.576 MHz with clk_set_rate() on the
     * module clock; the codec's own registers do not tell them apart.
     * inferred from pll_audio_sdm_table and ccu_nm_set_rate(), not traced
     * through the clock core: the pattern or the N factor names the family.
     */
    if (pat == PLL_AUDIO_PAT_44K1) {
        return true;
    }
    if (pat == PLL_AUDIO_PAT_48K) {
        return false;
    }
    if (n == PLL_AUDIO_N_44K1) {
        return true;
    }
    if (n != PLL_AUDIO_N_48K) {
        qemu_log_mask(LOG_UNIMP, "rg34xxsp-codec: PLL_AUDIO setting not"
                      " recognised, assuming the 48 kHz family\n");
    }
    return false;
}

/* Stream format from DAC_FIFOC: sun4i_codec_hw_params_playback() */
static void rg_codec_decode(RgCodecState *s, struct audsettings *as)
{
    /* DAC_FS codes: sun4i_codec_get_hw_rate() */
    static const int rate_48k[8] = {
        48000, 32000, 24000, 16000, 12000, 8000, 192000, 96000
    };
    static const int rate_44k1[8] = {
        44100, 33075, 22050, 14700, 11025, 7350, 176400, 88200
    };
    uint32_t fifoc = CODEC_REG(s, CODEC_DAC_FIFOC);
    unsigned fs = extract32(fifoc, 29, 3);

    as->freq = rg_codec_family_44k1() ? rate_44k1[fs] : rate_48k[fs];
    as->nchannels = fifoc & DAC_FIFOC_MONO_EN ? 1 : 2;
    /*
     * TX_SAMPLE_BITS: 24-bit samples arrive as S32_LE words through a
     * 4-byte DMA width, else S16_LE through a 2-byte one. inferred: the 24
     * valid bits are the upper ones ("padding the LSBs with 0").
     */
    as->fmt = fifoc & DAC_FIFOC_TX_SAMPLE_BITS ? AUDIO_FORMAT_S32
                                               : AUDIO_FORMAT_S16;
    as->big_endian = false;
}

static void rg_codec_update_volume(RgCodecState *s)
{
    uint32_t dpc = CODEC_REG(s, CODEC_DAC_DPC);
    uint32_t dac = CODEC_REG(s, CODEC_AC_DAC);
    uint32_t mix = CODEC_REG(s, CODEC_AC_MIXER);
    /* "DAC Playback Volume": DVOL 17:12, 0 = 0 dB, -1.16 dB a step */
    unsigned dvol = extract32(dpc, 12, 6);
    /* "Line Out Playback Volume": 4:0, 0-1 mute, 31 = 0 dB, 1.5 dB a step */
    unsigned lvol = extract32(dac, 0, 5);
    /*
     * Path per side as the DAPM routes of sun50i_h616_codec_card_routes
     * power it: DAC, mixer with one of its two DAC switches, line out.
     * inferred: a stage that is off passes nothing. Not modelled: the
     * reversed switches swapping sides, mono differential routing, the
     * ramp controller, and LMUTE/RMUTE (bits 12/10), which the driver
     * defines but never drives.
     */
    bool l_on = (dac & AC_DAC_LEN) && (dac & AC_DAC_LINEOUTL_EN) &&
                (mix & AC_MIXER_LMIXEN) &&
                (mix & (AC_MIXER_LMIX_LDAC | AC_MIXER_LMIX_RDAC));
    bool r_on = (dac & AC_DAC_REN) && (dac & AC_DAC_LINEOUTR_EN) &&
                (mix & AC_MIXER_RMIXEN) &&
                (mix & (AC_MIXER_RMIX_RDAC | AC_MIXER_RMIX_LDAC));
    /*
     * "DAC Enable" supply is EN_DA. The board's speaker amplifier is on
     * only while PI5 is high: sun4i_codec_spk_event().
     */
    bool mute = !s->amp || !(dpc & DAC_DPC_EN_DA) || lvol < 2 ||
                (!l_on && !r_on);
    double db = dvol * 1.16 + (31 - lvol) * 1.5;
    uint8_t vol = mute ? 0 : lround(255.0 * pow(10.0, -db / 20.0));

    if (s->voice) {
        audio_be_set_volume_out_lr(s->audio_be, s->voice, mute,
                                   l_on ? vol : 0, r_on ? vol : 0);
    }
}

static void rg_codec_ring_reset(RgCodecState *s)
{
    s->ring_rd = 0;
    s->ring_len = 0;
}

/* Stage PCM for the backend; when it lags, the oldest audio is dropped */
static void rg_codec_ring_push(RgCodecState *s, const uint8_t *buf,
                               uint32_t len)
{
    uint32_t wr, first;

    if (s->ring_len + len > s->ring_limit) {
        /* whole frames only (8 covers every frame size), to stay aligned */
        uint32_t drop = ROUND_UP(s->ring_len + len - s->ring_limit, 8);

        drop = MIN(drop, s->ring_len);
        s->ring_rd = (s->ring_rd + drop) % RG_CODEC_RING;
        s->ring_len -= drop;
    }
    wr = (s->ring_rd + s->ring_len) % RG_CODEC_RING;
    first = MIN(len, RG_CODEC_RING - wr);
    memcpy(s->ring + wr, buf, first);
    memcpy(s->ring, buf + first, len - first);
    s->ring_len += len;
}

/*
 * Backend callback (audio-mixeng-be.c audio_run_out()): @avail bytes fit.
 * Only what the backend takes is written; nothing here waits for it.
 */
static void rg_codec_out_cb(void *opaque, int avail)
{
    RgCodecState *s = opaque;

    while (s->voice && s->ring_len > 0 && avail > 0) {
        uint32_t len = MIN(s->ring_len, RG_CODEC_RING - s->ring_rd);
        size_t done;

        len = MIN(len, avail);
        done = audio_be_write(s->audio_be, s->voice, s->ring + s->ring_rd,
                              len);
        s->ring_rd = (s->ring_rd + done) % RG_CODEC_RING;
        s->ring_len -= done;
        avail -= done;
        if (done < len) {
            break;
        }
    }
}

/* Arm the timer for the next pull: a tick on, or the end of the DMA item */
static void rg_codec_arm(RgCodecState *s, int64_t now)
{
    uint32_t tick = MAX(s->as.freq / RG_CODEC_TICK_HZ, 1);
    uint32_t left = DIV_ROUND_UP(rg_dma_codec_left(s->dma), s->frame_bytes);
    uint32_t frames = tick;
    int64_t when;

    /*
     * End exactly on the item so that its PKG interrupt, the ALSA period
     * interrupt (pcm_dmaengine.c dmaengine_pcm_dma_complete()), comes at
     * period_len / (rate * frame bytes): 21.33 ms for 1024 frames at 48 kHz.
     */
    if (left > 0 && left <= tick + tick / 4) {
        frames = left;
    }
    when = s->base_ns + muldiv64(s->pulled + frames, NANOSECONDS_PER_SECOND,
                                 s->as.freq) + 1;
    /* never faster than RG_CODEC_MIN_NS, whatever item sizes the guest set */
    s->armed_ns = MAX(when, now + RG_CODEC_MIN_NS);
    timer_mod_ns(s->timer, s->armed_ns);
}

static void rg_codec_stop(RgCodecState *s)
{
    s->running = false;
    timer_del(s->timer);
    if (s->voice) {
        audio_be_set_active_out(s->audio_be, s->voice, false);
    }
}

static void rg_codec_start(RgCodecState *s, const struct audsettings *as)
{
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    uint32_t limit;

    if (s->audio_be) {
        /* hw/audio/lm4549.c: passing the old voice reopens it on a change */
        s->voice = audio_be_open_out(s->audio_be, s->voice, "rg34xxsp-codec",
                                     s, rg_codec_out_cb, as);
    }
    s->as = *as;
    s->frame_bytes = as->nchannels * (as->fmt == AUDIO_FORMAT_S32 ? 4 : 2);
    limit = (uint64_t)as->freq * s->frame_bytes * RG_CODEC_LATENCY_MS / 1000;
    s->ring_limit = MIN(ROUND_UP(MAX(limit, RG_CODEC_CHUNK), 8),
                        RG_CODEC_RING);
    rg_codec_ring_reset(s);
    s->base_ns = now;
    s->pulled = 0;
    s->running = true;
    s->stat_starts++;
    if (s->voice) {
        /* a reopened voice starts at nominal volume */
        rg_codec_update_volume(s);
        audio_be_set_active_out(s->audio_be, s->voice, true);
    }
    rg_codec_arm(s, now);
}

/*
 * On hardware the DAC raises DRQ 6 only with DAC_DRQ_EN
 * (sun4i_codec_start_playback()) and the DMA answers only on an enabled,
 * unpaused channel (sun6i_dma_start_desc(), sun6i_dma_pause()); either can
 * come first, and without both nothing moves. The module clock gate in the
 * clock unit is not looked at.
 */
static bool rg_codec_wanted(RgCodecState *s)
{
    return (CODEC_REG(s, CODEC_DAC_FIFOC) & DAC_FIFOC_DAC_DRQ_EN) &&
           s->dma && rg_dma_codec_chan(s->dma) >= 0;
}

/* A codec register or a DMA channel changed: start or stop the stream */
static void rg_codec_update(RgCodecState *s)
{
    struct audsettings as;

    if (!rg_codec_wanted(s)) {
        if (s->running) {
            rg_codec_stop(s);
        }
        return;
    }
    rg_codec_decode(s, &as);
    if (s->running && (as.freq != s->as.freq || as.fmt != s->as.fmt ||
                       as.nchannels != s->as.nchannels)) {
        rg_codec_stop(s);
    }
    if (!s->running) {
        rg_codec_start(s, &as);
    }
}

/* The DAC consumes samples: pull what the elapsed virtual time amounts to */
static void rg_codec_tick(void *opaque)
{
    RgCodecState *s = opaque;
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    uint32_t max_frames = RG_CODEC_CHUNK / s->frame_bytes;
    uint64_t wanted, todo;
    uint32_t got;
    bool slip;

    if (!s->running) {
        return;
    }
    s->stat_late_max_us = MAX(s->stat_late_max_us,
                              (uint64_t)MAX(now - s->armed_ns, 0) / 1000);
    wanted = muldiv64(MAX(now - s->base_ns, 0), s->as.freq,
                      NANOSECONDS_PER_SECOND);
    todo = wanted > s->pulled ? wanted - s->pulled : 0;
    /*
     * Too far behind (the host stalled, or the guest's list is made of tiny
     * items and the DMA cut the pulls short): do a bounded amount and let
     * the stream slip rather than catch up in one long burst.
     */
    slip = todo > max_frames;
    if (slip) {
        s->stat_slips++;
        s->stat_slip_frames += todo - max_frames;
        todo = max_frames;
    }
    got = rg_dma_codec_pull(s->dma, s->chunk, todo * s->frame_bytes);
    s->pulled += got / s->frame_bytes;
    s->stat_frames += got / s->frame_bytes;
    if (slip) {
        s->base_ns = now;
        s->pulled = 0;
    }
    if (s->voice) {
        rg_codec_ring_push(s, s->chunk, got);
    }
    /* else no backend voice: the samples are discarded, the pace is kept */

    if (rg_codec_wanted(s)) {
        rg_codec_arm(s, now);
    } else {
        /* the list ended (not cyclic) or went on to another request type */
        rg_codec_stop(s);
    }
}

static uint64_t rg_codec_read(void *opaque, hwaddr addr, unsigned size)
{
    RgCodecState *s = opaque;

    switch (addr) {
    case CODEC_DAC_FIFO_STA:
        /*
         * Never read by the driver. inferred: the model's FIFO drains at
         * once, so it always reports room (TXE) and no under/overrun.
         */
        return DAC_FIFO_STA_TXE_INT;
    case CODEC_DAC_TXDATA:
        return 0;               /* the write-only FIFO input */
    default:
        /*
         * regmap is REGCACHE_NONE (sun50i_h616_codec_regmap_config), so
         * every control and DAPM update reads back what was written.
         */
        return CODEC_REG(s, addr);
    }
}

static void rg_codec_write(void *opaque, hwaddr addr, uint64_t val,
                           unsigned size)
{
    RgCodecState *s = opaque;

    switch (addr) {
    case CODEC_DAC_FIFOC:
        if (val & DAC_FIFOC_FIFO_FLUSH) {
            /*
             * sun4i_codec_prepare_playback(), sun4i_codec_start_playback().
             * inferred: self-clearing; regmap_update_bits() would skip the
             * write of a bit that already reads 1.
             */
            rg_codec_ring_reset(s);
            val &= ~DAC_FIFOC_FIFO_FLUSH;
        }
        CODEC_REG(s, addr) = val;
        /* DAC_DRQ_EN: sun4i_codec_trigger(); format: hw_params */
        rg_codec_update(s);
        break;
    case CODEC_DAC_FIFO_STA:
        break;                  /* write 1 to clear; nothing ever latches */
    case CODEC_DAC_TXDATA:
        break;                  /* a CPU-written sample: dropped */
    case CODEC_DAC_DPC:
    case CODEC_AC_DAC:
    case CODEC_AC_MIXER:
        CODEC_REG(s, addr) = val;
        rg_codec_update_volume(s);
        break;
    default:
        /*
         * Storage: DAC_DG (0x028, saved over suspend by the ReduxOS patch
         * 0019), RAMP (0x31c, DAPM "Line Out Ramp Controller"), and what
         * the driver only names: DAC_CNT (0x024, no sample counting here),
         * DAP_CTL (0x0f0), everything else up to 0x3ff.
         */
        CODEC_REG(s, addr) = val;
        break;
    }
}

static const MemoryRegionOps rg_codec_ops = {
    .read = rg_codec_read,
    .write = rg_codec_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
    .impl = { .min_access_size = 4, .max_access_size = 4 },
};

/* PI5, "allwinner,pa-gpios": sun4i_codec_spk_event() drives it */
static void rg_codec_set_amp(void *opaque, int line, int level)
{
    RgCodecState *s = opaque;

    s->amp = !!level;
    rg_codec_update_volume(s);
}

static void rg_codec_reset_hold(Object *obj, ResetType type)
{
    RgCodecState *s = RG_CODEC(obj);

    rg_codec_stop(s);
    rg_codec_ring_reset(s);
    /*
     * Only the reset value of 0x310 is known (ReduxOS docs/hardware/
     * audio.md, from the H616 manual); the others start at 0. The amp
     * line keeps the level its pad has.
     */
    memset(s->regs, 0, sizeof(s->regs));
    CODEC_REG(s, CODEC_AC_DAC) = AC_DAC_RESET;
    rg_codec_update_volume(s);
}

static int rg_codec_post_load(void *opaque, int version_id)
{
    RgCodecState *s = opaque;

    /* the stream position is not migrated: start counting again from now */
    if (s->running) {
        rg_codec_stop(s);
    }
    rg_codec_update(s);
    return 0;
}

static const VMStateDescription vmstate_rg_codec = {
    .name = TYPE_RG_CODEC,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = rg_codec_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, RgCodecState, RG_CODEC_MMIO_SIZE / 4),
        VMSTATE_UINT32(amp, RgCodecState),
        VMSTATE_END_OF_LIST()
    },
};

static void rg_codec_realize(DeviceState *dev, Error **errp)
{
    RgCodecState *s = RG_CODEC(dev);
    Error *local_err = NULL;

    /*
     * hw/audio/lm4549.c lm4549_init(). Unlike there, a machine without any
     * audio backend still gets a codec: the guest's stream is then paced
     * the same and its samples are discarded.
     */
    if (!audio_be_check(&s->audio_be, &local_err)) {
        error_free(local_err);
        s->audio_be = NULL;
    }
    s->timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, rg_codec_tick, s);
    s->frame_bytes = 4;
    s->ring_limit = RG_CODEC_RING;
}

static void rg_codec_init(Object *obj)
{
    RgCodecState *s = RG_CODEC(obj);

    memory_region_init_io(&s->iomem, obj, &rg_codec_ops, s, TYPE_RG_CODEC,
                          RG_CODEC_MMIO_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
    qdev_init_gpio_in_named(DEVICE(obj), rg_codec_set_amp, "amp", 1);
    object_property_add_uint64_ptr(obj, "starts", &s->stat_starts,
                                   OBJ_PROP_FLAG_READ);
    object_property_add_uint64_ptr(obj, "frames", &s->stat_frames,
                                   OBJ_PROP_FLAG_READ);
    object_property_add_uint64_ptr(obj, "slips", &s->stat_slips,
                                   OBJ_PROP_FLAG_READ);
    object_property_add_uint64_ptr(obj, "slip-frames", &s->stat_slip_frames,
                                   OBJ_PROP_FLAG_READ);
    object_property_add_uint64_ptr(obj, "late-max-us", &s->stat_late_max_us,
                                   OBJ_PROP_FLAG_READ);
}

static const Property rg_codec_props[] = {
    DEFINE_AUDIO_PROPERTIES(RgCodecState, audio_be),
};

static void rg_codec_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->realize = rg_codec_realize;
    dc->vmsd = &vmstate_rg_codec;
    rc->phases.hold = rg_codec_reset_hold;
    device_class_set_props(dc, rg_codec_props);
}

static const TypeInfo rg_audio_types[] = {
    {
        .name = TYPE_RG_DMA,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(RgDmaState),
        .instance_init = rg_dma_init,
        .class_init = rg_dma_class_init,
    }, {
        .name = TYPE_RG_CODEC,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(RgCodecState),
        .instance_init = rg_codec_init,
        .class_init = rg_codec_class_init,
    },
};

DEFINE_TYPES(rg_audio_types)
