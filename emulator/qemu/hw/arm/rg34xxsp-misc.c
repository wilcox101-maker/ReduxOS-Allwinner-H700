/*
 * Anbernic RG34XX-SP (Allwinner H700 / H616 family): the small SoC blocks.
 *
 *   rg34xxsp-syscon  syscon@3000000            system control / SRAM claims
 *   rg34xxsp-sid     efuse@3006000             security ID (eFuse) window
 *   rg34xxsp-gpadc   adc@5070000               general purpose ADC (sticks)
 *   rg34xxsp-ths     thermal-sensor@5070400    four on-die thermal sensors
 *   rg34xxsp-rtc     rtc@7000000               linear-day RTC + its clocks
 *   rg34xxsp-ppu     power-controller@7010250  PRCM power domain gates
 *   rg34xxsp-pwm     pwm@300a000               PWM, channel 0 = backlight
 *
 * Every register behaviour below follows what the Linux drivers at
 * torvalds/linux 97d73c8 (plus the H616 PWM series, patchwork 1202273 v12)
 * do with the block; the driver function is named next to each one.
 * Written from source only: nothing here was checked against hardware.
 *
 * Copyright (c) 2026 The ReduxOS project
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "qemu/cutils.h"
#include "qapi/error.h"
#include "qapi/visitor.h"
#include "hw/core/sysbus.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "migration/vmstate.h"
#include "system/rtc.h"
#include "system/system.h"
#include "hw/arm/rg34xxsp.h"

/* All seven blocks are little-endian and only take 32-bit accesses. */
#define RG_MISC_OPS(name)                                               \
    static const MemoryRegionOps name##_ops = {                         \
        .read = name##_read,                                            \
        .write = name##_write,                                          \
        .endianness = DEVICE_LITTLE_ENDIAN,                             \
        .valid = { .min_access_size = 4, .max_access_size = 4 },        \
        .impl = { .min_access_size = 4, .max_access_size = 4 },         \
    }

#define OSC24M_HZ           24000000

/* ------------------------------------------------------------------------ */
/* syscon@3000000                                                           */
/* ------------------------------------------------------------------------ */

#define SYSCON_MMIO_SIZE    0x1000
#define SYSCON_STORE_SIZE   0x200       /* registers kept as storage */
#define SYSCON_NREGS        (SYSCON_STORE_SIZE / 4)

/*
 * drivers/soc/sunxi/sunxi_sram.c: sunxi_sram_claim() reads, clears a field
 * and writes back 0x0 (bit 0, VE SRAM) and 0x4 (bit 24, SRAM C);
 * sunxi_sram_regmap_accessible_reg() exposes 0x0 (THS bit 16, cleared by
 * drivers/thermal/sun8i_thermal.c sun50i_h6_thermal_init()), 0x30 and 0x34
 * (EMAC clock registers). All of these are plain storage.
 */
#define SYSCON_VER          0x24
#define SYSCON_VER_READ_EN  BIT(15)
#define SYSCON_SOC_ID_H616  0x1823      /* TF-A plat/allwinner sunxi_def.h */

OBJECT_DECLARE_SIMPLE_TYPE(RgSysconState, RG_SYSCON)

struct RgSysconState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    uint32_t regs[SYSCON_NREGS];
};

static uint64_t rg_syscon_read(void *opaque, hwaddr offset, unsigned size)
{
    RgSysconState *s = opaque;

    if (offset >= SYSCON_STORE_SIZE) {
        qemu_log_mask(LOG_UNIMP, "rg34xxsp-syscon: read of 0x%03x\n",
                      (unsigned)offset);
        return 0;
    }
    if (offset == SYSCON_VER) {
        /*
         * TF-A plat/allwinner/common/sunxi_common.c sunxi_read_soc_id():
         * set bit 15, read the SoC id from bits 31:16, clear bit 15.
         * plat_get_soc_revision() reads bits 7:0 without that step; the
         * revision of the real chip is not known, 0 is reported.
         * The id reading 0 while bit 15 is clear is inferred (it is what
         * QEMU's hw/misc/allwinner-sramc.c does for the R40).
         */
        uint32_t val = s->regs[SYSCON_VER / 4] & SYSCON_VER_READ_EN;

        if (val) {
            val |= SYSCON_SOC_ID_H616 << 16;
        }
        return val;
    }
    return s->regs[offset / 4];
}

static void rg_syscon_write(void *opaque, hwaddr offset, uint64_t val,
                            unsigned size)
{
    RgSysconState *s = opaque;

    if (offset >= SYSCON_STORE_SIZE) {
        qemu_log_mask(LOG_UNIMP, "rg34xxsp-syscon: write of 0x%03x\n",
                      (unsigned)offset);
        return;
    }
    if (offset == SYSCON_VER) {
        /* Only the read-enable bit is kept; the id is fixed. */
        val &= SYSCON_VER_READ_EN;
    }
    s->regs[offset / 4] = val;
}

RG_MISC_OPS(rg_syscon);

static void rg_syscon_reset_hold(Object *obj, ResetType type)
{
    RgSysconState *s = RG_SYSCON(obj);

    /* Reset values are not known from the sources read; 0 works for both. */
    memset(s->regs, 0, sizeof(s->regs));
}

static void rg_syscon_realize(DeviceState *dev, Error **errp)
{
    RgSysconState *s = RG_SYSCON(dev);

    memory_region_init_io(&s->iomem, OBJECT(s), &rg_syscon_ops, s,
                          TYPE_RG_SYSCON, SYSCON_MMIO_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->iomem);
}

static const VMStateDescription vmstate_rg_syscon = {
    .name = TYPE_RG_SYSCON,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, RgSysconState, SYSCON_NREGS),
        VMSTATE_END_OF_LIST()
    }
};

static void rg_syscon_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->realize = rg_syscon_realize;
    dc->vmsd = &vmstate_rg_syscon;
    rc->phases.hold = rg_syscon_reset_hold;
}

/* ------------------------------------------------------------------------ */
/* efuse@3006000 (SID)                                                      */
/* ------------------------------------------------------------------------ */

#define SID_MMIO_SIZE       0x1000
#define SID_PRCTL           0x40
#define SID_PRCTL_OFFSET(x) (((x) >> 16) & 0x1ff)
#define SID_PRCTL_KEY_MASK  0xff00
#define SID_PRCTL_KEY       0xac00
#define SID_PRCTL_READ      BIT(1)
#define SID_RDKEY           0x60
#define SID_VALUE_OFFSET    0x200       /* sunxi_sid.c sun50i_a64_cfg */
#define SID_VALUE_SIZE      0x100
#define SID_NWORDS          (SID_VALUE_SIZE / 4)

/*
 * Fuse words that a driver decodes (sun50i-h616.dtsi nvmem cells):
 *   word 0 low half  cpu_speed_grade, sun50i-cpufreq-nvmem.c
 *                    sun50i_h616_efuse_xlate(): 0x6c00 is speed bin 5
 *   words 5 and 6    ths_calibration, sun8i_thermal.c
 *                    sun50i_h6_ths_calibrate()
 * The calibration of the real unit is not known. The words below are a
 * neutral set made for that function: factory temperature 25.0 C (0x0fa)
 * and 0xb82 (25.029 C) for each of the four sensors, which makes it write
 * the default 0x800 into every TEMP_CALIB field.
 */
#define SID_WORD_THS_CAL0   5
#define SID_WORD_THS_CAL1   6
#define SID_THS_CAL0        0x2b8200fa
#define SID_THS_CAL1        0xbb828b82

OBJECT_DECLARE_SIMPLE_TYPE(RgSidState, RG_SID)

struct RgSidState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    uint32_t speed_fuse;
    uint32_t fuse[SID_NWORDS];
    uint32_t prctl;
    uint32_t rdkey;
};

static uint64_t rg_sid_read(void *opaque, hwaddr offset, unsigned size)
{
    RgSidState *s = opaque;

    /*
     * drivers/nvmem/sunxi_sid.c sunxi_sid_read(): 32-bit reads straight
     * from base + 0x200; sunxi_sid_probe() reads all 0x100 bytes once.
     */
    if (offset >= SID_VALUE_OFFSET &&
        offset < SID_VALUE_OFFSET + SID_VALUE_SIZE) {
        return s->fuse[(offset - SID_VALUE_OFFSET) / 4];
    }

    switch (offset) {
    case SID_PRCTL:
        return s->prctl;
    case SID_RDKEY:
        return s->rdkey;
    default:
        qemu_log_mask(LOG_UNIMP, "rg34xxsp-sid: read of 0x%03x\n",
                      (unsigned)offset);
        return 0;
    }
}

static void rg_sid_write(void *opaque, hwaddr offset, uint64_t val,
                         unsigned size)
{
    RgSidState *s = opaque;

    switch (offset) {
    case SID_PRCTL:
        /*
         * sunxi_sid.c sun8i_sid_register_readout() (not used by Linux for
         * the H616, kept because the block has it): write the fuse offset,
         * the key 0xac and the READ bit, poll until READ clears, then take
         * the word from RDKEY. The read completes at once here.
         */
        s->prctl = val;
        if ((val & SID_PRCTL_KEY_MASK) == SID_PRCTL_KEY &&
            (val & SID_PRCTL_READ)) {
            uint32_t word = SID_PRCTL_OFFSET(val) / 4;

            s->rdkey = word < SID_NWORDS ? s->fuse[word] : 0;
            s->prctl &= ~SID_PRCTL_READ;
        }
        break;
    case SID_RDKEY:
        /* read only */
        break;
    default:
        /* Fuses cannot be written through the read window. */
        qemu_log_mask(LOG_UNIMP, "rg34xxsp-sid: write of 0x%03x\n",
                      (unsigned)offset);
        break;
    }
}

RG_MISC_OPS(rg_sid);

static void rg_sid_reset_hold(Object *obj, ResetType type)
{
    RgSidState *s = RG_SID(obj);

    s->prctl = 0;
    s->rdkey = 0;
}

static void rg_sid_realize(DeviceState *dev, Error **errp)
{
    RgSidState *s = RG_SID(dev);

    /*
     * Everything no driver decodes reads 0, the chip serial included.
     * The upper half of word 0 is not known and not used by cpufreq.
     */
    memset(s->fuse, 0, sizeof(s->fuse));
    s->fuse[0] = s->speed_fuse & 0xffff;
    s->fuse[SID_WORD_THS_CAL0] = SID_THS_CAL0;
    s->fuse[SID_WORD_THS_CAL1] = SID_THS_CAL1;

    memory_region_init_io(&s->iomem, OBJECT(s), &rg_sid_ops, s,
                          TYPE_RG_SID, SID_MMIO_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->iomem);
}

static const VMStateDescription vmstate_rg_sid = {
    .name = TYPE_RG_SID,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(prctl, RgSidState),
        VMSTATE_UINT32(rdkey, RgSidState),
        VMSTATE_END_OF_LIST()
    }
};

static const Property rg_sid_props[] = {
    DEFINE_PROP_UINT32("speed-fuse", RgSidState, speed_fuse, 0x6c00),
};

static void rg_sid_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->realize = rg_sid_realize;
    dc->vmsd = &vmstate_rg_sid;
    rc->phases.hold = rg_sid_reset_hold;
    device_class_set_props(dc, rg_sid_props);
}

/* ------------------------------------------------------------------------ */
/* adc@5070000 (GPADC)                                                      */
/* ------------------------------------------------------------------------ */

#define GPADC_MMIO_SIZE     0x400
#define GPADC_NREGS         (GPADC_MMIO_SIZE / 4)

/* drivers/iio/adc/sun20i-gpadc-iio.c register map */
#define GPADC_SR            0x00
#define GPADC_CTRL          0x04
#define GPADC_CTRL_ADC_EN   BIT(16)
#define GPADC_CS_EN         0x08
#define GPADC_FIFO_INTS     0x10
#define GPADC_DATA_INTC     0x28
#define GPADC_DATAL_INTS    0x30
#define GPADC_DATAH_INTS    0x34
#define GPADC_DATA_INTS     0x38
#define GPADC_CH_DATA0      0x80

/*
 * The sample rate register is never accessed by the driver. Its comment in
 * sun20i_gpadc_adc_read() gives the timing: acquire time (TACQ + 1) / 24 MHz
 * with a 16-bit TACQ, then a constant 14 / 24 MHz conversion. Where TACQ
 * sits (SR bits 15:0) and the reset value are inferred from the same field
 * layout in the THS CTRL0 register of this SoC (sun8i_thermal.c).
 */
#define GPADC_SR_RESET      0x01df002f
#define GPADC_SR_TACQ(x)    ((x) & 0xffff)
#define GPADC_CONV_CYCLES   14

#define GPADC_NUM_AXES      4
#define GPADC_AXIS_MAX      4095
#define GPADC_AXIS_CENTRE   2048        /* inferred: mid-rail */

OBJECT_DECLARE_SIMPLE_TYPE(RgGpadcState, RG_GPADC)

struct RgGpadcState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    qemu_irq irq;
    QEMUTimer *timer;
    uint32_t regs[GPADC_NREGS];
    uint8_t mux;                        /* bit 0 = PI1 pad, bit 1 = PI2 pad */
    uint16_t axis[GPADC_NUM_AXES];      /* left X, left Y, right X, right Y */
};

static void rg_gpadc_update_irq(RgGpadcState *s)
{
    /*
     * sun20i_gpadc_irq_handler() acknowledges with a write of all ones to
     * DATA_INTS; the line is level triggered (sun50i-h616.dtsi), so it
     * follows status AND enable.
     */
    qemu_set_irq(s->irq, (s->regs[GPADC_DATA_INTS / 4] &
                          s->regs[GPADC_DATA_INTC / 4]) != 0);
}

static void rg_gpadc_conversion_done(void *opaque)
{
    RgGpadcState *s = opaque;
    /*
     * The board's analog mux puts one stick axis on channel 0. With the
     * pad levels of PI1 (A0) and PI2 (A1), idx = PI2 << 1 | PI1 selects
     * 3 = left X, 2 = left Y, 1 = right X, 0 = right Y (gpio-mux with
     * active-low lines: drivers/mux/gpio.c mux_gpio_set(), the
     * mux-controls of the ReduxOS device tree; pad level = NOT state bit
     * is inferred from gpiolib polarity). PI0 is not looked at.
     */
    static const uint8_t axis_of_idx[4] = { 3, 2, 1, 0 };

    if (!(s->regs[GPADC_CTRL / 4] & GPADC_CTRL_ADC_EN)) {
        return;                         /* switched off while converting */
    }
    if (s->regs[GPADC_CS_EN / 4] & 1) {
        /* 12-bit result, bits 31:12 zero: the driver applies no mask. */
        s->regs[GPADC_CH_DATA0 / 4] = s->axis[axis_of_idx[s->mux & 3]];
        s->regs[GPADC_DATA_INTS / 4] |= 1;
    }
    /* Channels above 0 have no source on this board and are not modelled. */
    rg_gpadc_update_irq(s);
}

static void rg_gpadc_start(RgGpadcState *s)
{
    uint64_t cycles;

    if (timer_pending(s->timer)) {
        return;                         /* one conversion is on its way */
    }
    cycles = GPADC_SR_TACQ(s->regs[GPADC_SR / 4]) + 1 + GPADC_CONV_CYCLES;
    timer_mod(s->timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
              muldiv64(cycles, NANOSECONDS_PER_SECOND, OSC24M_HZ));
}

static uint64_t rg_gpadc_read(void *opaque, hwaddr offset, unsigned size)
{
    RgGpadcState *s = opaque;

    /* sun20i_gpadc_adc_read() reads CTRL and CH_DATA(0): plain values. */
    return s->regs[offset / 4];
}

static void rg_gpadc_write(void *opaque, hwaddr offset, uint64_t val,
                           unsigned size)
{
    RgGpadcState *s = opaque;

    switch (offset) {
    case GPADC_CTRL:
        /*
         * sun20i_gpadc_adc_read() sets ADC_EN for every reading and never
         * clears it, so every write with the bit set starts one single
         * conversion (no edge detect; whether the hardware clears the bit
         * by itself is not known, it stays set here: inferred). The other
         * work modes are not modelled.
         */
        s->regs[offset / 4] = val;
        if (val & GPADC_CTRL_ADC_EN) {
            rg_gpadc_start(s);
        } else {
            timer_del(s->timer);
        }
        break;
    case GPADC_DATA_INTC:
        s->regs[offset / 4] = val;
        rg_gpadc_update_irq(s);
        break;
    case GPADC_DATA_INTS:
        /* write 1 to clear: sun20i_gpadc_irq_handler() */
        s->regs[offset / 4] &= ~val;
        rg_gpadc_update_irq(s);
        break;
    case GPADC_FIFO_INTS:
    case GPADC_DATAL_INTS:
    case GPADC_DATAH_INTS:
        /* status registers of features that are not modelled: never set */
        s->regs[offset / 4] &= ~val;
        break;
    default:
        if (offset >= GPADC_CH_DATA0 && offset < GPADC_CH_DATA0 + 0x40) {
            break;                      /* results are read only */
        }
        s->regs[offset / 4] = val;
        break;
    }
}

RG_MISC_OPS(rg_gpadc);

static void rg_gpadc_set_mux(void *opaque, int n, int level)
{
    RgGpadcState *s = opaque;

    s->mux = deposit32(s->mux, n, 1, level != 0);
}

static void rg_gpadc_set_axis(void *opaque, int n, int level)
{
    RgGpadcState *s = opaque;

    s->axis[n] = MIN(MAX(level, 0), GPADC_AXIS_MAX);
}

static void rg_gpadc_reset_hold(Object *obj, ResetType type)
{
    RgGpadcState *s = RG_GPADC(obj);

    /* The mux and axis inputs belong to the board and are left alone. */
    timer_del(s->timer);
    memset(s->regs, 0, sizeof(s->regs));
    s->regs[GPADC_SR / 4] = GPADC_SR_RESET;
    qemu_irq_lower(s->irq);
}

static void rg_gpadc_realize(DeviceState *dev, Error **errp)
{
    RgGpadcState *s = RG_GPADC(dev);
    int i;

    memory_region_init_io(&s->iomem, OBJECT(s), &rg_gpadc_ops, s,
                          TYPE_RG_GPADC, GPADC_MMIO_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->iomem);
    sysbus_init_irq(SYS_BUS_DEVICE(s), &s->irq);
    qdev_init_gpio_in_named(dev, rg_gpadc_set_mux, "mux", 2);
    qdev_init_gpio_in_named(dev, rg_gpadc_set_axis, "axis", GPADC_NUM_AXES);
    s->timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, rg_gpadc_conversion_done, s);
    for (i = 0; i < GPADC_NUM_AXES; i++) {
        s->axis[i] = GPADC_AXIS_CENTRE;
    }
}

static const VMStateDescription vmstate_rg_gpadc = {
    .name = TYPE_RG_GPADC,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, RgGpadcState, GPADC_NREGS),
        VMSTATE_TIMER_PTR(timer, RgGpadcState),
        VMSTATE_UINT8(mux, RgGpadcState),
        VMSTATE_UINT16_ARRAY(axis, RgGpadcState, GPADC_NUM_AXES),
        VMSTATE_END_OF_LIST()
    }
};

static void rg_gpadc_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->realize = rg_gpadc_realize;
    dc->vmsd = &vmstate_rg_gpadc;
    rc->phases.hold = rg_gpadc_reset_hold;
}

/* ------------------------------------------------------------------------ */
/* thermal-sensor@5070400 (THS)                                             */
/* ------------------------------------------------------------------------ */

#define THS_MMIO_SIZE       0x400
#define THS_NREGS           (THS_MMIO_SIZE / 4)
#define THS_NUM_SENSORS     4           /* sun8i_thermal.c sun50i_h616_ths */
#define THS_SENSOR_MASK     ((1u << THS_NUM_SENSORS) - 1)

/* drivers/thermal/sun8i_thermal.c, the SUN50I_H6_THS_* registers */
#define THS_CTRL0           0x00
#define THS_ENABLE          0x04
#define THS_PC              0x08
#define THS_PC_PERIOD(x)    ((x) >> 12)
#define THS_DIC             0x10
#define THS_DIS             0x20
#define THS_MFC             0x30
#define THS_MFC_FILTER_EN   BIT(2)
#define THS_MFC_TYPE(x)     ((x) & 3)
#define THS_TEMP_CALIB0     0xa0
#define THS_TEMP_CALIB1     0xa4
#define THS_CALIB_RESET     0x08000800  /* CALIBRATE_DEFAULT in both fields */
#define THS_TEMP_DATA0      0xc0

/*
 * sun8i_ths_get_temp() with the H616 chip data (offset 263655, scale 810,
 * ft_deviation 8000): temp_mC = 263655 - raw * 810 / 10 + 8000
 *                             = 271655 - 81 * raw, the same for all sensors.
 */
#define THS_TEMP_AT_RAW0    271655
#define THS_MC_PER_LSB      81
#define THS_RAW_MAX         0xfff
#define THS_TEMP_DEFAULT    45000

OBJECT_DECLARE_SIMPLE_TYPE(RgThsState, RG_THS)

struct RgThsState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    qemu_irq irq;
    QEMUTimer *timer;
    uint32_t regs[THS_NREGS];
    int32_t temperature;                /* millidegrees C, all sensors */
};

static uint32_t rg_ths_raw(RgThsState *s)
{
    int64_t raw = (THS_TEMP_AT_RAW0 - (int64_t)s->temperature +
                   THS_MC_PER_LSB / 2) / THS_MC_PER_LSB;

    /*
     * 12 bits, and never 0: sun8i_ths_get_temp() takes a raw value of 0 as
     * "no data yet" (-EAGAIN) and applies no mask to the register.
     */
    return MIN(MAX(raw, 1), THS_RAW_MAX);
}

static void rg_ths_update_irq(RgThsState *s)
{
    /* level, status AND enable: sun50i_h6_irq_ack() clears bit by bit */
    qemu_set_irq(s->irq, (s->regs[THS_DIS / 4] & s->regs[THS_DIC / 4] &
                          THS_SENSOR_MASK) != 0);
}

static void rg_ths_sample(RgThsState *s, uint32_t sensors)
{
    uint32_t raw = rg_ths_raw(s);
    int i;

    for (i = 0; i < THS_NUM_SENSORS; i++) {
        if (sensors & (1u << i)) {
            s->regs[THS_TEMP_DATA0 / 4 + i] = raw;
        }
    }
}

static int64_t rg_ths_period_ns(RgThsState *s)
{
    /*
     * sun50i_h6_thermal_init(): period = (TEMP_PERIOD + 1) * 4096 *
     * filter_samples / 24 MHz, 0.25 s with the values it writes (365 and
     * a 4-sample average). The sample count of the other filter types
     * (2 << type) and of a disabled filter (1) is inferred.
     */
    uint32_t mfc = s->regs[THS_MFC / 4];
    uint64_t samples = mfc & THS_MFC_FILTER_EN ? 2u << THS_MFC_TYPE(mfc) : 1;
    uint64_t cycles = ((uint64_t)THS_PC_PERIOD(s->regs[THS_PC / 4]) + 1) *
                      4096 * samples;

    return muldiv64(cycles, NANOSECONDS_PER_SECOND, OSC24M_HZ);
}

static void rg_ths_tick(void *opaque)
{
    RgThsState *s = opaque;
    uint32_t enabled = s->regs[THS_ENABLE / 4] & THS_SENSOR_MASK;

    if (!enabled) {
        return;
    }
    /*
     * A new averaged reading: data interrupt status for each enabled
     * sensor (inferred; the driver only shows the acknowledge side).
     */
    rg_ths_sample(s, enabled);
    s->regs[THS_DIS / 4] |= enabled;
    rg_ths_update_irq(s);
    timer_mod(s->timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
              rg_ths_period_ns(s));
}

static uint64_t rg_ths_read(void *opaque, hwaddr offset, unsigned size)
{
    RgThsState *s = opaque;

    if (offset >= THS_TEMP_DATA0 &&
        offset < THS_TEMP_DATA0 + 4 * THS_NUM_SENSORS) {
        int id = (offset - THS_TEMP_DATA0) / 4;

        /*
         * sun8i_ths_get_temp(): an enabled sensor follows the
         * "temperature" property on every read, so a change made at run
         * time shows at once; a disabled one keeps its last reading
         * (0 after reset).
         */
        if (s->regs[THS_ENABLE / 4] & (1u << id)) {
            rg_ths_sample(s, 1u << id);
        }
    }
    return s->regs[offset / 4];
}

static void rg_ths_write(void *opaque, hwaddr offset, uint64_t val,
                         unsigned size)
{
    RgThsState *s = opaque;
    uint32_t old;

    switch (offset) {
    case THS_ENABLE:
        /*
         * sun50i_h6_thermal_init() enables all sensors and the thermal
         * core reads them straight after, so data is valid from the
         * moment a sensor is enabled (inferred: the first hardware sample
         * takes about 20 us) and the periodic readings start.
         */
        old = s->regs[offset / 4];
        s->regs[offset / 4] = val;
        rg_ths_sample(s, val & ~old & THS_SENSOR_MASK);
        if (!(val & THS_SENSOR_MASK)) {
            timer_del(s->timer);
        } else if (!timer_pending(s->timer)) {
            timer_mod(s->timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                      rg_ths_period_ns(s));
        }
        break;
    case THS_DIC:
        s->regs[offset / 4] = val;
        rg_ths_update_irq(s);
        break;
    case THS_DIS:
        /* write 1 to clear: sun50i_h6_irq_ack() */
        s->regs[offset / 4] &= ~val;
        rg_ths_update_irq(s);
        break;
    default:
        if (offset >= THS_TEMP_DATA0 &&
            offset < THS_TEMP_DATA0 + 4 * THS_NUM_SENSORS) {
            break;                      /* readings are read only */
        }
        /*
         * CTRL0, PC, MFC and TEMP_CALIB (sun50i_h6_ths_calibrate() only
         * reads it back for regmap_update_bits) are storage, as are the
         * alarm and shutdown registers, which the driver never touches.
         */
        s->regs[offset / 4] = val;
        break;
    }
}

RG_MISC_OPS(rg_ths);

static void rg_ths_get_temperature(Object *obj, Visitor *v, const char *name,
                                   void *opaque, Error **errp)
{
    int32_t value = RG_THS(obj)->temperature;

    visit_type_int32(v, name, &value, errp);
}

static void rg_ths_set_temperature(Object *obj, Visitor *v, const char *name,
                                   void *opaque, Error **errp)
{
    int32_t value;

    if (visit_type_int32(v, name, &value, errp)) {
        RG_THS(obj)->temperature = value;
    }
}

static void rg_ths_reset_hold(Object *obj, ResetType type)
{
    RgThsState *s = RG_THS(obj);

    timer_del(s->timer);
    memset(s->regs, 0, sizeof(s->regs));
    s->regs[THS_TEMP_CALIB0 / 4] = THS_CALIB_RESET;
    s->regs[THS_TEMP_CALIB1 / 4] = THS_CALIB_RESET;
    qemu_irq_lower(s->irq);
}

static void rg_ths_init(Object *obj)
{
    RG_THS(obj)->temperature = THS_TEMP_DEFAULT;
}

static void rg_ths_realize(DeviceState *dev, Error **errp)
{
    RgThsState *s = RG_THS(dev);

    memory_region_init_io(&s->iomem, OBJECT(s), &rg_ths_ops, s,
                          TYPE_RG_THS, THS_MMIO_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->iomem);
    sysbus_init_irq(SYS_BUS_DEVICE(s), &s->irq);
    s->timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, rg_ths_tick, s);
}

static const VMStateDescription vmstate_rg_ths = {
    .name = TYPE_RG_THS,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, RgThsState, THS_NREGS),
        VMSTATE_TIMER_PTR(timer, RgThsState),
        VMSTATE_INT32(temperature, RgThsState),
        VMSTATE_END_OF_LIST()
    }
};

static void rg_ths_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->realize = rg_ths_realize;
    dc->vmsd = &vmstate_rg_ths;
    rc->phases.hold = rg_ths_reset_hold;
    /* A class property, so that it can be set on the realized device. */
    object_class_property_add(klass, "temperature", "int32",
                              rg_ths_get_temperature, rg_ths_set_temperature,
                              NULL, NULL);
    object_class_property_set_description(klass, "temperature",
        "Temperature of all four sensors in millidegrees Celsius");
}

/* ------------------------------------------------------------------------ */
/* rtc@7000000 (RTC and its clock registers)                                */
/* ------------------------------------------------------------------------ */

#define RTC_MMIO_SIZE       0x400
#define RTC_NREGS           (RTC_MMIO_SIZE / 4)
#define RTC_SECS_PER_DAY    86400

/* drivers/rtc/rtc-sun6i.c and drivers/clk/sunxi-ng/ccu-sun6i-rtc.c */
#define RTC_LOSC_CTRL       0x00
#define RTC_LOSC_KEY_MASK   0xffff0000  /* 0x16aa on write, reads 0 */
#define RTC_LOSC_ACC_MASK   0x00000380  /* YMD / HMS / alarm access busy */
#define RTC_LOSC_MUX_MASK   0x00000003  /* osc32k and rtc-32k parent bits */
#define RTC_IOSC_CLK_CALI   0x0c
#define RTC_IOSC_CALI_CTL   0x00000003  /* CALI_EN | SRC_SEL */
#define RTC_IOSC_CALI_DIV   0x7a120000  /* 16 MHz / 32768 Hz, ones at bit 22 */
#define RTC_YMD             0x10
#define RTC_HMS             0x14
#define RTC_ALRM_COUNTER    0x20
#define RTC_ALRM_HMS        0x24
#define RTC_ALRM_EN         0x28
#define RTC_ALRM_IRQ_EN     0x2c
#define RTC_ALRM_IRQ_STA    0x30
#define RTC_ALRM1_IRQ_STA   0x4c
#define RTC_GP_DATA         0x100
#define RTC_GP_DATA_WORDS   8

/* Longest time the alarm timer is armed for; it re-arms itself after it. */
#define RTC_ALARM_MAX_SECS  (365 * RTC_SECS_PER_DAY)

OBJECT_DECLARE_SIMPLE_TYPE(RgRtcState, RG_RTC)

struct RgRtcState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    qemu_irq irq;
    QEMUTimer *alarm_timer;
    uint32_t regs[RTC_NREGS];
    int64_t offset;                     /* guest time minus host RTC time */
};

static uint32_t rg_rtc_hms_to_secs(uint32_t hms)
{
    /* SUN6I_TIME_GET_{SEC,MIN,HOUR}_VALUE in rtc-sun6i.c */
    return (hms & 0x3f) + ((hms >> 8) & 0x3f) * 60 +
           ((hms >> 16) & 0x1f) * 3600;
}

/* Seconds since 1970-01-01 as the guest's RTC counts them. */
static int64_t rg_rtc_now(RgRtcState *s)
{
    struct tm tm;
    int64_t now;

    qemu_get_timedate(&tm, s->offset);
    now = mktimegm(&tm);
    return MAX(now, 0);
}

static void rg_rtc_update_irq(RgRtcState *s)
{
    /* sun6i_rtc_alarmirq(): pending bit 0, gated by ALRM_IRQ_EN bit 0 */
    qemu_set_irq(s->irq, s->regs[RTC_ALRM_IRQ_STA / 4] &
                         s->regs[RTC_ALRM_IRQ_EN / 4] & 1);
}

static int64_t rg_rtc_alarm_time(RgRtcState *s)
{
    /* sun6i_rtc_setalarm(): linear day in 0x20, H:M:S in 0x24 */
    return (int64_t)(s->regs[RTC_ALRM_COUNTER / 4] & 0xffff) *
           RTC_SECS_PER_DAY + rg_rtc_hms_to_secs(s->regs[RTC_ALRM_HMS / 4]);
}

static void rg_rtc_arm_alarm(RgRtcState *s)
{
    int64_t now, alarm, now_ns;

    timer_del(s->alarm_timer);
    if (!(s->regs[RTC_ALRM_EN / 4] & 1)) {
        return;
    }
    /*
     * The compare rule of the hardware is not known. Inferred: the alarm
     * fires once, when the counter reaches the programmed day and H:M:S;
     * an alarm time that has already passed when it is armed does not
     * fire (the Linux RTC core refuses such alarms before programming).
     */
    now = rg_rtc_now(s);
    alarm = rg_rtc_alarm_time(s);
    if (alarm <= now) {
        return;
    }
    /* qemu_get_timedate() counts whole seconds of rtc_clock. */
    now_ns = qemu_clock_get_ns(rtc_clock);
    timer_mod(s->alarm_timer, now_ns - now_ns % NANOSECONDS_PER_SECOND +
              MIN(alarm - now, RTC_ALARM_MAX_SECS) * NANOSECONDS_PER_SECOND);
}

static void rg_rtc_alarm_expired(void *opaque)
{
    RgRtcState *s = opaque;

    if ((s->regs[RTC_ALRM_EN / 4] & 1) &&
        rg_rtc_now(s) >= rg_rtc_alarm_time(s)) {
        s->regs[RTC_ALRM_IRQ_STA / 4] |= 1;
        rg_rtc_update_irq(s);
    } else {
        rg_rtc_arm_alarm(s);            /* armed short, or the clock moved */
    }
}

static uint64_t rg_rtc_read(void *opaque, hwaddr offset, unsigned size)
{
    RgRtcState *s = opaque;
    int64_t now;
    uint32_t sod;

    switch (offset) {
    case RTC_LOSC_CTRL:
        /*
         * sun6i_rtc_settime() polls the three access bits for 0 before and
         * after each write: time writes take effect at once here, so they
         * never read 1. The key field reads 0. Bits 0 and 1 are the
         * osc32k and rtc-32k mux fields of ccu-sun6i-rtc.c, each with one
         * parent on the H616 (sun50i_h616_rtc_ccu_data), so they read 0
         * (inferred): a 1 would name a parent that does not exist.
         */
        return s->regs[offset / 4];
    case RTC_IOSC_CLK_CALI:
        /*
         * ccu_iosc_recalc_rate() takes reg >> 7 as the IOSC rate once
         * CALI_EN is set and ccu_iosc_32k_recalc_rate() reports 32768 Hz
         * once SRC_SEL is set; ccu_iosc_32k_prepare() sets both. The
         * measured divider of a 16 MHz oscillator is returned with them
         * (inferred: the driver only shows how the value is decoded).
         */
        return RTC_IOSC_CALI_DIV |
               (s->regs[offset / 4] & RTC_IOSC_CALI_CTL);
    case RTC_YMD:
        /* sun6i_rtc_gettime(), RTC_LINEAR_DAY: days since 1970-01-01 */
        return (rg_rtc_now(s) / RTC_SECS_PER_DAY) & 0xffff;
    case RTC_HMS:
        now = rg_rtc_now(s);
        sod = now % RTC_SECS_PER_DAY;
        return (sod % 60) | ((sod / 60 % 60) << 8) | ((sod / 3600) << 16);
    default:
        /*
         * Storage: IOSC_32K_CLK_DIV (0x08), the alarm registers,
         * LOSC_OUT_GATING (0x60, fan-out gate and mux), GP_DATA
         * (0x100-0x11c, sun6i_rtc_nvmem_read()), DCXO_CTRL (0x160, the
         * 16 MHz RC gate of ccu_iosc_enable()) and DCXO_GATING (0x16c).
         * None of them has a lock or ready bit that the drivers poll.
         */
        return s->regs[offset / 4];
    }
}

static void rg_rtc_write(void *opaque, hwaddr offset, uint64_t val,
                         unsigned size)
{
    RgRtcState *s = opaque;
    int64_t now;

    switch (offset) {
    case RTC_LOSC_CTRL:
        s->regs[offset / 4] = val & ~(RTC_LOSC_KEY_MASK | RTC_LOSC_ACC_MASK |
                                      RTC_LOSC_MUX_MASK);
        break;
    case RTC_YMD:
        /*
         * sun6i_rtc_settime() writes H:M:S, then the day number. The time
         * follows the host clock; what the guest sets is kept as an
         * offset from it.
         */
        now = rg_rtc_now(s);
        s->offset += (int64_t)(val & 0xffff) * RTC_SECS_PER_DAY +
                     now % RTC_SECS_PER_DAY - now;
        rg_rtc_arm_alarm(s);
        break;
    case RTC_HMS:
        now = rg_rtc_now(s);
        s->offset += (int64_t)rg_rtc_hms_to_secs(val) -
                     now % RTC_SECS_PER_DAY;
        rg_rtc_arm_alarm(s);
        break;
    case RTC_ALRM_COUNTER:
    case RTC_ALRM_HMS:
    case RTC_ALRM_EN:
        /* sun6i_rtc_setalarm(), sun6i_rtc_setaie() */
        s->regs[offset / 4] = val;
        rg_rtc_arm_alarm(s);
        break;
    case RTC_ALRM_IRQ_EN:
        s->regs[offset / 4] = val;
        rg_rtc_update_irq(s);
        break;
    case RTC_ALRM_IRQ_STA:
        /* write 1 to clear: sun6i_rtc_alarmirq(), sun6i_rtc_probe() */
        s->regs[offset / 4] &= ~val;
        rg_rtc_update_irq(s);
        break;
    case RTC_ALRM1_IRQ_STA:
        /* Alarm 1 is only switched off by sun6i_rtc_probe(): never set. */
        s->regs[offset / 4] &= ~val;
        break;
    default:
        s->regs[offset / 4] = val;
        break;
    }
}

RG_MISC_OPS(rg_rtc);

static void rg_rtc_reset_hold(Object *obj, ResetType type)
{
    RgRtcState *s = RG_RTC(obj);
    uint32_t gp[RTC_GP_DATA_WORDS];

    /*
     * The RTC is in the always-on domain: the time offset and the
     * general purpose words survive a reset of the machine (inferred).
     * The alarm and clock registers go back to 0; the drivers program
     * all of them again in sun6i_rtc_probe().
     */
    memcpy(gp, &s->regs[RTC_GP_DATA / 4], sizeof(gp));
    memset(s->regs, 0, sizeof(s->regs));
    memcpy(&s->regs[RTC_GP_DATA / 4], gp, sizeof(gp));
    timer_del(s->alarm_timer);
    qemu_irq_lower(s->irq);
}

static int rg_rtc_post_load(void *opaque, int version_id)
{
    rg_rtc_arm_alarm(opaque);
    return 0;
}

static void rg_rtc_realize(DeviceState *dev, Error **errp)
{
    RgRtcState *s = RG_RTC(dev);

    memory_region_init_io(&s->iomem, OBJECT(s), &rg_rtc_ops, s,
                          TYPE_RG_RTC, RTC_MMIO_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->iomem);
    sysbus_init_irq(SYS_BUS_DEVICE(s), &s->irq);
    s->alarm_timer = timer_new_ns(rtc_clock, rg_rtc_alarm_expired, s);
}

static const VMStateDescription vmstate_rg_rtc = {
    .name = TYPE_RG_RTC,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = rg_rtc_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, RgRtcState, RTC_NREGS),
        VMSTATE_INT64(offset, RgRtcState),
        VMSTATE_END_OF_LIST()
    }
};

static void rg_rtc_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->realize = rg_rtc_realize;
    dc->vmsd = &vmstate_rg_rtc;
    rc->phases.hold = rg_rtc_reset_hold;
}

/* ------------------------------------------------------------------------ */
/* power-controller@7010250 (PRCM PPU)                                      */
/* ------------------------------------------------------------------------ */

#define PPU_MMIO_SIZE       0x10
#define PPU_NREGS           (PPU_MMIO_SIZE / 4)

/*
 * drivers/pmdomain/sunxi/sun50i-h6-prcm-ppu.c, sun50i_h616_ppus[]:
 *   0x0 (PRCM 0x250) bit 2  "PLL", negated (0 = on), always on
 *                    bit 4  "ANA" (1 = on), always on
 *   0x4 (PRCM 0x254) bit 0  "GPU", negated (0 = on)
 * sun50i_h6_ppu_probe() reads each gate once (an always-on domain that
 * reads "off" fails pm_genpd_init()); sun50i_h6_ppu_pd_set_power() is a
 * read-modify-write and nothing is polled, so a request completes with the
 * write: the registers are storage with both always-on domains on at reset.
 * The reset values of the real block are not known.
 */
#define PPU_VDD_SYS         0x0
#define PPU_VDD_SYS_RESET   BIT(4)

OBJECT_DECLARE_SIMPLE_TYPE(RgPpuState, RG_PPU)

struct RgPpuState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    uint32_t regs[PPU_NREGS];
};

static uint64_t rg_ppu_read(void *opaque, hwaddr offset, unsigned size)
{
    RgPpuState *s = opaque;

    /* sun50i_h6_ppu_power_status() */
    return s->regs[offset / 4];
}

static void rg_ppu_write(void *opaque, hwaddr offset, uint64_t val,
                         unsigned size)
{
    RgPpuState *s = opaque;

    /* sun50i_h6_ppu_pd_set_power() */
    s->regs[offset / 4] = val;
}

RG_MISC_OPS(rg_ppu);

static void rg_ppu_reset_hold(Object *obj, ResetType type)
{
    RgPpuState *s = RG_PPU(obj);

    memset(s->regs, 0, sizeof(s->regs));
    s->regs[PPU_VDD_SYS / 4] = PPU_VDD_SYS_RESET;
}

static void rg_ppu_realize(DeviceState *dev, Error **errp)
{
    RgPpuState *s = RG_PPU(dev);

    memory_region_init_io(&s->iomem, OBJECT(s), &rg_ppu_ops, s,
                          TYPE_RG_PPU, PPU_MMIO_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->iomem);
}

static const VMStateDescription vmstate_rg_ppu = {
    .name = TYPE_RG_PPU,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, RgPpuState, PPU_NREGS),
        VMSTATE_END_OF_LIST()
    }
};

static void rg_ppu_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->realize = rg_ppu_realize;
    dc->vmsd = &vmstate_rg_ppu;
    rc->phases.hold = rg_ppu_reset_hold;
}

/* ------------------------------------------------------------------------ */
/* pwm@300a000                                                              */
/* ------------------------------------------------------------------------ */

#define PWM_MMIO_SIZE       0x400
#define PWM_NREGS           (PWM_MMIO_SIZE / 4)
#define PWM_NUM_CHANNELS    6

/* drivers/pwm/pwm-sun8i.c (patchwork series 1202273 v12), SUN8I_PWM_* */
#define PWM_PCCR(pair)      (0x20 + (pair) * 4)
#define PWM_PCCR_GATE       BIT(4)
#define PWM_PCCR_BYPASS(ch) BIT((ch) % 2 + 5)
#define PWM_PER             0x40
#define PWM_PCR(ch)         (0x60 + (ch) * 0x20)
#define PWM_PCR_ACT_STATE   BIT(8)
#define PWM_PCR_PERIOD_RDY  BIT(11)     /* 0: ready, 1: busy */
#define PWM_PPR(ch)         (0x64 + (ch) * 0x20)
#define PWM_PPR_PERIOD(x)   (((x) >> 16) + 1)
#define PWM_PPR_DUTY(x)     ((x) & 0xffff)

#define PWM_BACKLIGHT_CH    0           /* pwm-backlight of the device tree */
#define PWM_BACKLIGHT_MAX   255
/*
 * Board device tree: vibrator { compatible = "pwm-vibrator"; pwms = <&pwm 2
 * 500000 0>; pwm-names = "enable"; }. drivers/input/misc/pwm-vibra.c
 * pwm_vibrator_start() applies duty = level * period / 0xffff with the
 * channel enabled, pwm_vibrator_stop() disables it.
 */
#define PWM_VIBRATOR_CH     2

OBJECT_DECLARE_SIMPLE_TYPE(RgPwmState, RG_PWM)

struct RgPwmState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    qemu_irq backlight;
    uint32_t regs[PWM_NREGS];
    int32_t level;                      /* last value sent on "backlight" */
    int32_t vib_level;                  /* motor channel's level, 0..255 */
    uint32_t vib_starts;                /* times the motor went 0 -> on */
};

/*
 * Relative on time of a channel's output, scaled to 0..255 (inferred from
 * how the driver encodes a waveform; the block has no such register).
 */
static int rg_pwm_channel_level(RgPwmState *s, unsigned ch)
{
    uint32_t pccr = s->regs[PWM_PCCR(ch / 2) / 4];
    uint32_t ppr = s->regs[PWM_PPR(ch) / 4];
    uint32_t period, duty;
    int level;

    /*
     * Off while the pair clock gate is closed (sun8i_pwm_request()
     * opens it) or the channel is not enabled in PER (set last by the
     * apply path, cleared by the disable path).
     */
    if (!(pccr & PWM_PCCR_GATE) || !(s->regs[PWM_PER / 4] & (1u << ch))) {
        return 0;
    }
    /* Bypass: the pair clock itself is the output, 50 % duty. */
    if (pccr & PWM_PCCR_BYPASS(ch)) {
        return (PWM_BACKLIGHT_MAX + 1) / 2;
    }
    /*
     * __sun8i_pwm_round_waveform_fromhw(): period ticks = PPR[31:16] + 1,
     * active ticks = PPR[15:0] limited to the period; with the active
     * state bit clear the output is high for the rest of the period.
     */
    period = PWM_PPR_PERIOD(ppr);
    duty = MIN(PWM_PPR_DUTY(ppr), period);
    if (!(s->regs[PWM_PCR(ch) / 4] & PWM_PCR_ACT_STATE)) {
        duty = period - duty;
    }
    level = (duty * PWM_BACKLIGHT_MAX + period / 2) / period;
    /* A pulse that is there, however short, is not reported as "off". */
    return duty && !level ? 1 : level;
}

static void rg_pwm_update_backlight(RgPwmState *s)
{
    int level = rg_pwm_channel_level(s, PWM_BACKLIGHT_CH);

    if (level != s->level) {
        s->level = level;
        qemu_set_irq(s->backlight, level);
    }
}

/* The motor: no listener, only the "vibration" properties for a test */
static void rg_pwm_update_vibrator(RgPwmState *s)
{
    int level = rg_pwm_channel_level(s, PWM_VIBRATOR_CH);

    if (level && !s->vib_level) {
        s->vib_starts++;
    }
    s->vib_level = level;
}

static void rg_pwm_get_vibration(Object *obj, Visitor *v, const char *name,
                                 void *opaque, Error **errp)
{
    RgPwmState *s = RG_PWM(obj);
    uint32_t value = opaque ? s->vib_starts : s->vib_level;

    visit_type_uint32(v, name, &value, errp);
}

static bool rg_pwm_is_pcr(hwaddr offset)
{
    return offset >= PWM_PCR(0) && offset <= PWM_PCR(PWM_NUM_CHANNELS - 1) &&
           (offset - PWM_PCR(0)) % 0x20 == 0;
}

static uint64_t rg_pwm_read(void *opaque, hwaddr offset, unsigned size)
{
    RgPwmState *s = opaque;
    uint32_t val = s->regs[offset / 4];

    if (rg_pwm_is_pcr(offset)) {
        /*
         * sun8i_pwm_wait_period_ready() polls this bit for 0 before
         * every waveform update. New PCR/PPR values are taken over at
         * once here, so the channel never reads busy.
         */
        val &= ~PWM_PCR_PERIOD_RDY;
    }
    return val;
}

static void rg_pwm_write(void *opaque, hwaddr offset, uint64_t val,
                         unsigned size)
{
    RgPwmState *s = opaque;

    /*
     * Everything is storage: PCCR (clock source, divider, gate, bypass:
     * the pair clocks of sun8i_pwm_add_clk_pair()), PDZCR, PER, PCR, PPR
     * and the interrupt and capture registers, which the driver never
     * touches. Pulse mode, dead zones and capture are not modelled.
     */
    s->regs[offset / 4] = val;
    rg_pwm_update_backlight(s);
    rg_pwm_update_vibrator(s);
}

RG_MISC_OPS(rg_pwm);

static void rg_pwm_reset_hold(Object *obj, ResetType type)
{
    RgPwmState *s = RG_PWM(obj);

    memset(s->regs, 0, sizeof(s->regs));
    rg_pwm_update_backlight(s);
    rg_pwm_update_vibrator(s);          /* the start counter is kept */
}

static void rg_pwm_realize(DeviceState *dev, Error **errp)
{
    RgPwmState *s = RG_PWM(dev);

    memory_region_init_io(&s->iomem, OBJECT(s), &rg_pwm_ops, s,
                          TYPE_RG_PWM, PWM_MMIO_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->iomem);
    qdev_init_gpio_out_named(dev, &s->backlight, "backlight", 1);
}

static const VMStateDescription vmstate_rg_pwm = {
    .name = TYPE_RG_PWM,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, RgPwmState, PWM_NREGS),
        VMSTATE_INT32(level, RgPwmState),
        VMSTATE_INT32(vib_level, RgPwmState),
        VMSTATE_UINT32(vib_starts, RgPwmState),
        VMSTATE_END_OF_LIST()
    }
};

static void rg_pwm_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->realize = rg_pwm_realize;
    dc->vmsd = &vmstate_rg_pwm;
    rc->phases.hold = rg_pwm_reset_hold;

    object_class_property_add(klass, "vibration", "uint32",
                              rg_pwm_get_vibration, NULL, NULL, NULL);
    object_class_property_set_description(klass, "vibration",
        "vibration motor drive (PWM channel 2), 0 = off .. 255 (read only)");
    object_class_property_add(klass, "vibration-starts", "uint32",
                              rg_pwm_get_vibration, NULL, NULL, (void *)1);
    object_class_property_set_description(klass, "vibration-starts",
        "times the motor was switched on since the machine started");
}

/* ------------------------------------------------------------------------ */

static const TypeInfo rg_misc_types[] = {
    {
        .name = TYPE_RG_SYSCON,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(RgSysconState),
        .class_init = rg_syscon_class_init,
    }, {
        .name = TYPE_RG_SID,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(RgSidState),
        .class_init = rg_sid_class_init,
    }, {
        .name = TYPE_RG_GPADC,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(RgGpadcState),
        .class_init = rg_gpadc_class_init,
    }, {
        .name = TYPE_RG_THS,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(RgThsState),
        .instance_init = rg_ths_init,
        .class_init = rg_ths_class_init,
    }, {
        .name = TYPE_RG_RTC,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(RgRtcState),
        .class_init = rg_rtc_class_init,
    }, {
        .name = TYPE_RG_PPU,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(RgPpuState),
        .class_init = rg_ppu_class_init,
    }, {
        .name = TYPE_RG_PWM,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(RgPwmState),
        .class_init = rg_pwm_class_init,
    },
};

DEFINE_TYPES(rg_misc_types)
