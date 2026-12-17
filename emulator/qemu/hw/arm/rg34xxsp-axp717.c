/*
 * X-Powers AXP717 PMIC of the Anbernic RG34XX-SP (I2C slave, 0x34 on R_I2C)
 *
 * The model answers what the Linux AXP717 drivers do with the chip: the MFD
 * core and its regmap-irq chip, the regulators, the ADC, the battery and USB
 * power supplies and the power key. Register names are the ones of Linux
 * include/linux/mfd/axp20x.h:119-179; every behaviour below names the driver
 * code it follows. Linux at torvalds/linux 97d73c8 (about v7.4-rc2), TF-A
 * v2.14.0 plat/allwinner/sun50i_h616/sunxi_power.c.
 *
 * What is modelled:
 *  - the register-pointer I2C protocol and a 256-byte register file;
 *  - status, fuel gauge and ADC registers derived from three QOM properties
 *    that can be changed while the machine runs ("battery-percent",
 *    "battery-mv", "vbus"), and an optional charge or discharge current
 *    ("battery-ma", "battery-mah") that moves the fuel gauge over time;
 *  - the five interrupt enable and five interrupt status registers (write 1
 *    to clear) and the level-low IRQ pin;
 *  - the power key: press, release, short and long press events;
 *  - power off and restart through the power control register TF-A uses.
 *
 * What is not modelled:
 *  - Regulators: each rail's enable bit and voltage are decoded and shown
 *    (properties "<rail>-on", "<rail>-uv", lines "rail-uv"), with the reset
 *    values of this board's rails. No rail gates, powers or resets any
 *    other device of the machine; the CPU rail feeds the operating-point
 *    guard of rg34xxsp-power.c.
 *  - Watchdog, battery fault injection, state-of-charge warning levels,
 *    Type-C, the forced power-off of a very long key press, BC1.2 detection
 *    timing (the detected type is a constant) and ADC channel gating by the
 *    channel enable register.
 *  - Power-on defaults that come from the chip's e-fuse are not known; such
 *    reset values are marked "model choice" below.
 *
 * Desk work: written from the drivers, not checked against hardware.
 *
 * Copyright (c) 2026 The ReduxOS project
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "qapi/error.h"
#include "qapi/visitor.h"
#include "hw/i2c/i2c.h"
#include "hw/core/irq.h"
#include "hw/core/qdev.h"
#include "migration/vmstate.h"
#include "system/runstate.h"
#include "hw/arm/rg34xxsp.h"

OBJECT_DECLARE_SIMPLE_TYPE(RgAxp717State, RG_AXP717)

/* Registers: include/linux/mfd/axp20x.h:119-179 */
#define AXP717_ON_INDICATE              0x00
#define AXP717_PMU_STATUS_2             0x01
#define AXP717_CHIP_ID                  0x03 /* TF-A sunxi_power.c only */
#define AXP717_BC_DETECT                0x05
#define AXP717_PMU_FAULT                0x08
#define AXP717_MODULE_EN_CONTROL_1      0x0b
#define AXP717_INPUT_CUR_LIMIT_CTRL     0x17
#define AXP717_MODULE_EN_CONTROL_2      0x19
#define AXP717_BOOST_CONTROL            0x1e
#define AXP717_POWER_CONTROL            0x27 /* TF-A sunxi_power.c only */
#define AXP717_IRQ0_EN                  0x40
#define AXP717_IRQ4_EN                  0x44
#define AXP717_IRQ0_STATE               0x48
#define AXP717_IRQ1_STATE               0x49
#define AXP717_IRQ2_STATE               0x4a
#define AXP717_IRQ3_STATE               0x4b
#define AXP717_IRQ4_STATE               0x4c
#define AXP717_TS_PIN_CFG               0x50
#define AXP717_ICC_CHG_SET              0x62
#define AXP717_ITERM_CHG_SET            0x63
#define AXP717_CV_CHG_SET               0x64
#define AXP717_DCDC_OUTPUT_CONTROL      0x80
#define AXP717_DCDC1_CONTROL            0x83
#define AXP717_DCDC2_CONTROL            0x84
#define AXP717_DCDC3_CONTROL            0x85
#define AXP717_LDO0_OUTPUT_CONTROL      0x90
#define AXP717_LDO1_OUTPUT_CONTROL      0x91
#define AXP717_ALDO1_CONTROL            0x93
#define AXP717_ALDO3_CONTROL            0x95
#define AXP717_ALDO4_CONTROL            0x96
#define AXP717_BLDO1_CONTROL            0x97
#define AXP717_BLDO2_CONTROL            0x98
#define AXP717_CLDO1_CONTROL            0x9b
#define AXP717_CLDO3_CONTROL            0x9d
#define AXP717_CLDO4_CONTROL            0x9e
#define AXP717_CPUSLDO_CONTROL          0x9f
#define AXP717_BATT_PERCENT_DATA        0xa4
#define AXP717_BATT_V_H                 0xc4
#define AXP717_VBUS_V_H                 0xc6
#define AXP717_VSYS_V_H                 0xc8
#define AXP717_BATT_CHRG_I_H            0xca
#define AXP717_BATT_CHRG_I_L            0xcb
#define AXP717_ADC_DATA_SEL             0xcd
#define AXP717_ADC_DATA_H               0xce
#define AXP717_ADC_DATA_L               0xcf
#define AXP717_MAX_REGISTER             0xe7 /* drivers/mfd/axp20x.c:464 */

#define AXP717_NR_REGS                  256
#define AXP717_NR_IRQ_REGS              5

/* ON_INDICATE: axp20x_usb_power.c:33, axp20x_battery.c:43 */
#define AXP717_VBUS_GOOD                BIT(5)
#define AXP717_BATT_PRESENT             BIT(3)

/* PMU_STATUS_2 bits 6:5: axp20x_battery.c:36-39 */
#define AXP717_BAT_STANDBY              (0 << 5)
#define AXP717_BAT_CHRG                 (1 << 5)
#define AXP717_BAT_DISCHRG              (2 << 5)
#define AXP717_BAT_STATUS_MASK          (3 << 5)
/*
 * PMU_STATUS_2 bits 2:0, charge phase. inferred: Linux does not read them;
 * the board's notes say values 1 to 3 mean "charging". 2 is used here.
 */
#define AXP717_CHRG_PHASE               2

/* BC_DETECT bits 7:5: axp20x_usb_power.c axp20x_get_usb_type(), 3 = DCP */
#define AXP717_BC_DCP                   (3 << 5)

/* MODULE_EN_CONTROL_2: axp20x_battery.c:63 (charger), regulator boost */
#define AXP717_CHRG_ENABLE              BIT(1)

/* ICC_CHG_SET bits 5:0, 64 mA per step: axp20x_battery.c:76, 261-274 */
#define AXP717_ICC_MASK                 0x3f
#define AXP717_ICC_STEP_MA              64

/* POWER_CONTROL: bit 0 TF-A sunxi_power_down(); bit 1 see axp717_write() */
#define AXP717_POWER_OFF                BIT(0)
#define AXP717_RESTART                  BIT(1)

/* Interrupt bits: drivers/mfd/axp20x.c:666-697 (axp717_regmap_irqs) */
#define AXP717_IRQ0_GAUGE_NEW_SOC       BIT(4)
#define AXP717_IRQ1_VBUS_PLUGIN         BIT(7)
#define AXP717_IRQ1_VBUS_REMOVAL        BIT(6)
#define AXP717_IRQ1_PEK_SHORT           BIT(3)
#define AXP717_IRQ1_PEK_LONG            BIT(2)
#define AXP717_IRQ1_PEK_FAL_EDGE        BIT(1)
#define AXP717_IRQ1_PEK_RIS_EDGE        BIT(0)
#define AXP717_IRQ2_CHARG_DONE          BIT(4)
#define AXP717_IRQ2_CHARG               BIT(3)
#define AXP717_IRQ3_BC_USB_DONE         BIT(7)
#define AXP717_IRQ3_BC_USB_CHNG         BIT(6)

/* ADC: 14-bit big-endian pairs, axp20x_adc.c:53, 426-431 */
#define AXP717_ADC_MAX                  0x3fff
#define AXP717_ADC_DATA_TEMP            1    /* axp20x_adc.c:49 */

/*
 * Values the properties do not cover. Model choices, except where noted.
 */
#define AXP717_VBUS_MV                  5000 /* a plugged USB supply */
#define AXP717_VSYS_USB_MV              4500 /* system rail while on USB */
/*
 * Die temperature: axp717_adc_scale() multiplies the raw value by 100 and
 * applies no offset, so raw 300 reads as 30 degrees C. inferred from the
 * IIO unit (millidegrees), not from a datasheet.
 */
#define AXP717_DIE_TEMP_RAW             300
/*
 * Hold time after which the chip reports a long press instead of a short
 * one. inferred: the real time is configurable and no Linux driver uses
 * these two events on the AXP717.
 */
#define AXP717_PEK_LONG_MS              1500

/*
 * Regulators: Linux drivers/regulator/axp20x-regulator.c:768-847
 * (axp717_dcdc1/2/3_ranges and axp717_regulators[], same order; masks at
 * :144-146). Each rail has a selector field (voltage) and one enable bit.
 * A range is "selectors first..last give min + n * step". Registers
 * 0x86, 0x94, 0x99, 0x9a, 0x9c: include/linux/mfd/axp20x.h:148-160.
 */
typedef struct Axp717Rail {
    const char *name;           /* regulator node name in the device tree */
    uint8_t vreg, vmask, vshift;
    uint8_t ereg, ebit;
    struct {
        uint8_t first, last;
        uint32_t min_uv, step_uv;
    } range[3];
} Axp717Rail;

#define AXP717_DCDC_LOW     { 0, 70, 500000, 10000 }
#define AXP717_LDO(n, vreg, ereg, ebit)                                     \
    { n, vreg, 0x1f, 0, ereg, ebit, { { 0, 30, 500000, 100000 } } }

static const Axp717Rail axp717_rails[] = {
    { "dcdc1", AXP717_DCDC1_CONTROL, 0x7f, 0, AXP717_DCDC_OUTPUT_CONTROL, 0,
      { AXP717_DCDC_LOW, { 71, 87, 1220000, 20000 } } },
    { "dcdc2", AXP717_DCDC2_CONTROL, 0x7f, 0, AXP717_DCDC_OUTPUT_CONTROL, 1,
      { AXP717_DCDC_LOW, { 71, 87, 1220000, 20000 },
        { 88, 106, 1600000, 100000 } } },
    { "dcdc3", AXP717_DCDC3_CONTROL, 0x7f, 0, AXP717_DCDC_OUTPUT_CONTROL, 2,
      { AXP717_DCDC_LOW, { 71, 102, 1220000, 20000 } } },
    { "dcdc4", 0x86, 0x7f, 0, AXP717_DCDC_OUTPUT_CONTROL, 3,
      { { 0, 27, 1000000, 100000 } } },
    AXP717_LDO("aldo1", AXP717_ALDO1_CONTROL, AXP717_LDO0_OUTPUT_CONTROL, 0),
    AXP717_LDO("aldo2", 0x94, AXP717_LDO0_OUTPUT_CONTROL, 1),
    AXP717_LDO("aldo3", AXP717_ALDO3_CONTROL, AXP717_LDO0_OUTPUT_CONTROL, 2),
    AXP717_LDO("aldo4", AXP717_ALDO4_CONTROL, AXP717_LDO0_OUTPUT_CONTROL, 3),
    AXP717_LDO("bldo1", AXP717_BLDO1_CONTROL, AXP717_LDO0_OUTPUT_CONTROL, 4),
    AXP717_LDO("bldo2", AXP717_BLDO2_CONTROL, AXP717_LDO0_OUTPUT_CONTROL, 5),
    AXP717_LDO("bldo3", 0x99, AXP717_LDO0_OUTPUT_CONTROL, 6),
    AXP717_LDO("bldo4", 0x9a, AXP717_LDO0_OUTPUT_CONTROL, 7),
    AXP717_LDO("cldo1", AXP717_CLDO1_CONTROL, AXP717_LDO1_OUTPUT_CONTROL, 0),
    AXP717_LDO("cldo2", 0x9c, AXP717_LDO1_OUTPUT_CONTROL, 1),
    AXP717_LDO("cldo3", AXP717_CLDO3_CONTROL, AXP717_LDO1_OUTPUT_CONTROL, 2),
    AXP717_LDO("cldo4", AXP717_CLDO4_CONTROL, AXP717_LDO1_OUTPUT_CONTROL, 3),
    { "cpusldo", AXP717_CPUSLDO_CONTROL, 0x1f, 0,
      AXP717_LDO1_OUTPUT_CONTROL, 4, { { 0, 18, 500000, 50000 } } },
    { "boost", AXP717_BOOST_CONTROL, 0xf0, 4, AXP717_MODULE_EN_CONTROL_2, 4,
      { { 0, 15, 4550000, 64000 } } },
};

#define AXP717_NR_RAILS     ARRAY_SIZE(axp717_rails)

struct RgAxp717State {
    I2CSlave parent_obj;

    qemu_irq irq_n;
    qemu_irq rail_uv[AXP717_NR_RAILS];
    int32_t rail_sent[AXP717_NR_RAILS];     /* what "rail-uv" last carried */
    qemu_irq vbus_out;
    qemu_irq cldo4;             /* gpio out "cldo4": 1 while the vcc-wifi rail is enabled */
    QEMUTimer pek_timer;

    uint8_t regs[AXP717_NR_REGS];
    uint8_t ptr;                /* register pointer, survives STOP */
    bool ptr_set;               /* this write transfer has set the pointer */

    /* The world outside the chip: QOM properties and the key line */
    uint8_t battery_percent;
    uint32_t battery_mv;
    bool vbus;
    bool pek_down;

    /*
     * Battery over time (optional): a current that moves the fuel gauge.
     * battery_ma > 0 charges (only while the charger is charging), < 0
     * discharges (only while there is no USB power); 0 = the gauge stays
     * where "battery-percent" put it.
     */
    QEMUTimer gauge_timer;
    int32_t battery_ma;
    uint32_t battery_mah;
    int64_t gauge_acc;          /* mA * ms not yet turned into a percent */

    bool pek_long;              /* this press was reported as a long one */
    bool pek_release_pending;   /* release waits for the press to be acked */
};

/*
 * Level-low IRQ pin. drivers/mfd/axp20x.c:887-896 (axp717_regmap_irq_chip):
 * status and ack at 0x48, enable ("unmask_base") at 0x40, a set enable bit
 * lets the event through. The pin is low while any enabled status bit is
 * set; regmap-irq.c regmap_irq_thread() relies on it staying low until the
 * last one is acked, the parent being a level interrupt.
 */
static void axp717_irq_update(RgAxp717State *s)
{
    bool pending = false;
    int i;

    for (i = 0; i < AXP717_NR_IRQ_REGS; i++) {
        if (s->regs[AXP717_IRQ0_STATE + i] & s->regs[AXP717_IRQ0_EN + i]) {
            pending = true;
        }
    }
    qemu_set_irq(s->irq_n, !pending);
}

/*
 * Latch events in a status register.
 *
 * Model choice: an event is latched only while its enable bit is set. What
 * the chip does with a disabled event is not known; regmap-irq masks the
 * status with the enables either way (regmap_irq_thread()), and
 * "init_ack_masked" shows that Linux allows for stale bits. Dropping them
 * keeps a key press made before axp20x-pek is loaded from being reported
 * when the driver enables the event later.
 */
static void axp717_irq_raise(RgAxp717State *s, uint8_t state_reg, uint8_t bits)
{
    bits &= s->regs[state_reg - AXP717_IRQ0_STATE + AXP717_IRQ0_EN];
    if (bits) {
        s->regs[state_reg] |= bits;
        axp717_irq_update(s);
    }
}

/* axp20x_adc.c:426-431: two bytes, high first, 14 significant bits */
static void axp717_set_adc(RgAxp717State *s, uint8_t reg_h, uint32_t value)
{
    value = MIN(value, AXP717_ADC_MAX);
    s->regs[reg_h] = value >> 8;
    s->regs[reg_h + 1] = value & 0xff;
}

/*
 * Recompute every register that reports the state of the battery and of the
 * USB input. All of them are in the driver's volatile set
 * (drivers/mfd/axp20x.c:236-243), so Linux reads them from the chip each
 * time and sees a change at once.
 */
static void axp717_update_status(RgAxp717State *s)
{
    bool was_charging = (s->regs[AXP717_PMU_STATUS_2] &
                         AXP717_BAT_STATUS_MASK) == AXP717_BAT_CHRG;
    /* axp20x_battery.c:821-833: STATUS "Charging" sets the charger enable */
    bool charger_on = s->regs[AXP717_MODULE_EN_CONTROL_2] & AXP717_CHRG_ENABLE;
    bool full = s->battery_percent >= 100;
    bool charging = s->vbus && charger_on && !full;
    uint32_t adc_data = 0;

    /* axp20x_usb_power.c:356-361 (online), axp20x_battery.c:438-443 */
    s->regs[AXP717_ON_INDICATE] = AXP717_BATT_PRESENT |
                                  (s->vbus ? AXP717_VBUS_GOOD : 0);

    /* axp20x_battery.c:447-467: standby, charging or discharging */
    if (charging) {
        s->regs[AXP717_PMU_STATUS_2] = AXP717_BAT_CHRG | AXP717_CHRG_PHASE;
    } else if (s->vbus) {
        s->regs[AXP717_PMU_STATUS_2] = AXP717_BAT_STANDBY;
    } else {
        s->regs[AXP717_PMU_STATUS_2] = AXP717_BAT_DISCHRG;
    }

    /* axp20x_usb_power.c:175-204: the charger type; none without VBUS */
    s->regs[AXP717_BC_DETECT] = s->vbus ? AXP717_BC_DCP : 0;

    /* axp20x_battery.c:545-552: the raw percentage in bits 6:0 */
    s->regs[AXP717_BATT_PERCENT_DATA] = s->battery_percent;

    /* axp20x_adc.c axp717_adc_scale(): 1 mV and 1 mA per LSB, no offset */
    axp717_set_adc(s, AXP717_BATT_V_H, s->battery_mv);
    axp717_set_adc(s, AXP717_VBUS_V_H, s->vbus ? AXP717_VBUS_MV : 0);
    axp717_set_adc(s, AXP717_VSYS_V_H,
                   s->vbus ? AXP717_VSYS_USB_MV : s->battery_mv);
    /*
     * Charge current: axp20x_battery.c:519-532 reports the raw value. Model
     * choice: the programmed constant charge current while charging, else 0.
     */
    axp717_set_adc(s, AXP717_BATT_CHRG_I_H, !charging ? 0 :
                   (s->regs[AXP717_ICC_CHG_SET] & AXP717_ICC_MASK) *
                   AXP717_ICC_STEP_MA);

    /*
     * axp20x_adc.c:402-420: the channel behind ADC_DATA is the one written
     * to ADC_DATA_SEL. TS (unused on this board), VMID and the backup
     * battery read 0 (model choice).
     */
    if (s->regs[AXP717_ADC_DATA_SEL] == AXP717_ADC_DATA_TEMP) {
        adc_data = AXP717_DIE_TEMP_RAW;
    }
    axp717_set_adc(s, AXP717_ADC_DATA_H, adc_data);

    /*
     * Charger events of drivers/mfd/axp20x.c:684-685. No mainline driver
     * requests them, so Linux leaves them disabled.
     */
    if (charging && !was_charging) {
        axp717_irq_raise(s, AXP717_IRQ2_STATE, AXP717_IRQ2_CHARG);
    } else if (was_charging && s->vbus && full) {
        axp717_irq_raise(s, AXP717_IRQ2_STATE, AXP717_IRQ2_CHARG_DONE);
    }
}

/* ---- regulators ---- */

/* The voltage a rail's selector field asks for; 0 = not a listed selector */
static uint32_t axp717_rail_uv(const RgAxp717State *s, unsigned n)
{
    const Axp717Rail *r = &axp717_rails[n];
    unsigned sel = (s->regs[r->vreg] & r->vmask) >> r->vshift;
    unsigned i;

    for (i = 0; i < ARRAY_SIZE(r->range) && r->range[i].step_uv; i++) {
        if (sel >= r->range[i].first && sel <= r->range[i].last) {
            return r->range[i].min_uv +
                   (sel - r->range[i].first) * r->range[i].step_uv;
        }
    }
    return 0;
}

static bool axp717_rail_on(const RgAxp717State *s, unsigned n)
{
    return s->regs[axp717_rails[n].ereg] & (1u << axp717_rails[n].ebit);
}

/*
 * Publish every rail whose output changed on its "rail-uv" line. The model
 * switches at once: the ramp delay of the DCDCs (640 uV/us in the driver's
 * AXP_DESC_RANGES_DELAY) is the driver's wait, not something it reads back.
 */
static void axp717_rails_update(RgAxp717State *s, bool force)
{
    unsigned n;

    for (n = 0; n < AXP717_NR_RAILS; n++) {
        int32_t uv = axp717_rail_on(s, n) ? axp717_rail_uv(s, n) : 0;

        if (force || uv != s->rail_sent[n]) {
            s->rail_sent[n] = uv;
            qemu_set_irq(s->rail_uv[n], uv);
        }
    }
}

/* include/hw/arm/rg34xxsp.h */
int rg34xxsp_axp717_rail(const char *name)
{
    unsigned n;

    for (n = 0; name && n < AXP717_NR_RAILS; n++) {
        if (!strcmp(name, axp717_rails[n].name)) {
            return n;
        }
    }
    return -1;
}

static void axp717_get_rail_uv(Object *obj, Visitor *v, const char *name,
                               void *opaque, Error **errp)
{
    uint32_t value = axp717_rail_uv(RG_AXP717(obj), (uintptr_t)opaque);

    visit_type_uint32(v, name, &value, errp);
}

static void axp717_get_rail_on(Object *obj, Visitor *v, const char *name,
                               void *opaque, Error **errp)
{
    bool value = axp717_rail_on(RG_AXP717(obj), (uintptr_t)opaque);

    visit_type_bool(v, name, &value, errp);
}

/* ---- power key ---- */

/*
 * drivers/input/misc/axp20x-pek.c axp20x_pek_irq(): the key pulls the pin to
 * ground, so the falling edge ("PEK_DBF", PEK_FAL_EDGE) is the press and the
 * rising edge ("PEK_DBR", PEK_RIS_EDGE) the release.
 *
 * regmap_irq_thread() reads all status registers at once and then calls the
 * handlers in the order of the AXP717_IRQ_* enum, where the rising edge
 * comes first. A press and a release that are both latched in one read
 * would therefore reach the input layer as release, then press, and leave
 * the key down. Two host input events can arrive here without the guest
 * running in between, so the release is held back until the guest has
 * acked the press.
 */
static void axp717_pek_release(RgAxp717State *s)
{
    if (s->regs[AXP717_IRQ1_STATE] & AXP717_IRQ1_PEK_FAL_EDGE) {
        s->pek_release_pending = true;
    } else {
        s->pek_release_pending = false;
        axp717_irq_raise(s, AXP717_IRQ1_STATE, AXP717_IRQ1_PEK_RIS_EDGE);
    }
}

/*
 * PEK_SHORT and PEK_LONG are in axp717_regmap_irqs but no driver requests
 * them. inferred from their names: a long press is reported once the key
 * has been held for AXP717_PEK_LONG_MS, a short press on a release before
 * that.
 */
static void axp717_pek_long(void *opaque)
{
    RgAxp717State *s = opaque;

    if (s->pek_down) {
        s->pek_long = true;
        axp717_irq_raise(s, AXP717_IRQ1_STATE, AXP717_IRQ1_PEK_LONG);
    }
}

/* gpio in "power-key": 1 = pressed */
static void axp717_power_key(void *opaque, int line, int level)
{
    RgAxp717State *s = opaque;
    bool down = !!level;

    if (down == s->pek_down) {
        return;
    }
    s->pek_down = down;

    if (down) {
        s->pek_long = false;
        s->pek_release_pending = false;
        timer_mod(&s->pek_timer, qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL) +
                  AXP717_PEK_LONG_MS);
        axp717_irq_raise(s, AXP717_IRQ1_STATE, AXP717_IRQ1_PEK_FAL_EDGE);
    } else {
        timer_del(&s->pek_timer);
        if (!s->pek_long) {
            axp717_irq_raise(s, AXP717_IRQ1_STATE, AXP717_IRQ1_PEK_SHORT);
        }
        axp717_pek_release(s);
    }
}

/* ---- register access ---- */

static uint8_t axp717_read(RgAxp717State *s, uint8_t reg)
{
    /* drivers/mfd/axp20x.c:459-466: no rd_table, 0x00-0xe7 are readable */
    if (reg > AXP717_MAX_REGISTER) {
        qemu_log_mask(LOG_UNIMP, "%s: read of register 0x%02x\n",
                      TYPE_RG_AXP717, reg);
    }
    return s->regs[reg];
}

static void axp717_write(RgAxp717State *s, uint8_t reg, uint8_t value)
{
    switch (reg) {
    case AXP717_ON_INDICATE ... AXP717_PMU_FAULT - 1:
    case AXP717_BATT_PERCENT_DATA:
    case AXP717_BATT_V_H ... AXP717_BATT_CHRG_I_L:
    case AXP717_ADC_DATA_H:
    case AXP717_ADC_DATA_L:
        /*
         * Status, fuel gauge and ADC results: read only. They are outside
         * axp717_writeable_ranges (drivers/mfd/axp20x.c:221-234), so regmap
         * never sends such a write.
         */
        qemu_log_mask(LOG_GUEST_ERROR, "%s: write 0x%02x to read-only "
                      "register 0x%02x\n", TYPE_RG_AXP717, value, reg);
        break;

    case AXP717_PMU_FAULT:
        /* axp20x_battery.c:477-510: a fault is cleared by writing its bit */
        s->regs[reg] &= ~value;
        break;

    case AXP717_MODULE_EN_CONTROL_2:    /* charger enable */
    case AXP717_ICC_CHG_SET:            /* charge current */
    case AXP717_ADC_DATA_SEL:           /* axp20x_adc.c:402-420 */
        s->regs[reg] = value;
        axp717_update_status(s);
        axp717_rails_update(s, false);      /* 0x19 bit 4: boost enable */
        break;

    case AXP717_POWER_CONTROL:
        /*
         * TF-A sunxi_power_down() sets bit 0 to switch the board off after
         * PSCI SYSTEM_OFF. Linux's own axp20x_power_off() never gets here:
         * it sets bit 7 of register 0x32, which is not in the AXP717
         * writable table, so regmap refuses the write and the kernel goes
         * on to PSCI (drivers/mfd/axp20x.c:1241-1259).
         * Bit 1 restarts the board. inferred: no Linux or TF-A code writes
         * it; the board's notes name it from other firmware.
         */
        s->regs[reg] = value & ~(AXP717_POWER_OFF | AXP717_RESTART);
        if (value & AXP717_POWER_OFF) {
            qemu_system_shutdown_request(SHUTDOWN_CAUSE_GUEST_SHUTDOWN);
        } else if (value & AXP717_RESTART) {
            qemu_system_reset_request(SHUTDOWN_CAUSE_GUEST_RESET);
        }
        break;

    case AXP717_IRQ0_EN ... AXP717_IRQ4_EN:
        /* regmap-irq.c regmap_irq_sync_unlock(): update_bits on the enable */
        s->regs[reg] = value;
        axp717_irq_update(s);
        break;

    case AXP717_IRQ0_STATE ... AXP717_IRQ4_STATE:
        /*
         * regmap-irq.c regmap_irq_thread(): the handled bits are written
         * back as 1 to ack them; bits written as 0 stay.
         */
        s->regs[reg] &= ~value;
        if (reg == AXP717_IRQ1_STATE && s->pek_release_pending) {
            axp717_pek_release(s);
        }
        axp717_irq_update(s);
        break;

    default:
        /*
         * Regulators (axp20x-regulator.c:789-847: tracked, see
         * axp717_rails[]), charger and input limits and the registers no
         * driver touches: storage.
         */
        if (reg > AXP717_MAX_REGISTER) {
            qemu_log_mask(LOG_UNIMP, "%s: write 0x%02x to register 0x%02x\n",
                          TYPE_RG_AXP717, value, reg);
        }
        s->regs[reg] = value;
        if (reg == AXP717_BOOST_CONTROL ||
            (reg >= AXP717_DCDC_OUTPUT_CONTROL &&
             reg <= AXP717_CPUSLDO_CONTROL)) {
            axp717_rails_update(s, false);
        }
        if (reg == AXP717_LDO1_OUTPUT_CONTROL) {
            /* axp20x-regulator.c:838-840: CLDO4 is enabled by bit 3 */
            qemu_set_irq(s->cldo4, !!(value & BIT(3)));
        }
        break;
    }
}

/*
 * I2C protocol, as regmap-i2c.c uses it on an adapter with I2C_FUNC_I2C: the
 * first byte written after START is the register pointer, further bytes are
 * stored at pointer++, and a read returns reg[pointer++] (bulk reads of 2
 * ADC bytes and of the 5 status registers depend on the increment). The
 * pointer is kept over STOP: TF-A axp_read() sends the register and reads
 * the value in two separate transfers. Same structure as hw/misc/axp2xx.c.
 */
static int axp717_event(I2CSlave *i2c, enum i2c_event event)
{
    RgAxp717State *s = RG_AXP717(i2c);

    switch (event) {
    case I2C_START_SEND:
        s->ptr_set = false;
        break;
    case I2C_START_SEND_ASYNC:
        return -1;              /* not supported: NACK */
    default:
        break;
    }
    return 0;
}

static uint8_t axp717_rx(I2CSlave *i2c)
{
    RgAxp717State *s = RG_AXP717(i2c);

    return axp717_read(s, s->ptr++);
}

static int axp717_tx(I2CSlave *i2c, uint8_t data)
{
    RgAxp717State *s = RG_AXP717(i2c);

    if (!s->ptr_set) {
        s->ptr = data;
        s->ptr_set = true;
    } else {
        axp717_write(s, s->ptr++, data);
    }
    return 0;
}

/* ---- QOM properties, settable while the machine runs ---- */

static void axp717_get_battery_percent(Object *obj, Visitor *v,
                                       const char *name, void *opaque,
                                       Error **errp)
{
    RgAxp717State *s = RG_AXP717(obj);

    visit_type_uint8(v, name, &s->battery_percent, errp);
}

static void axp717_set_battery_percent(Object *obj, Visitor *v,
                                       const char *name, void *opaque,
                                       Error **errp)
{
    RgAxp717State *s = RG_AXP717(obj);
    uint8_t value;

    if (!visit_type_uint8(v, name, &value, errp)) {
        return;
    }
    if (value > 100) {
        error_setg(errp, "battery-percent must be 0 to 100");
        return;
    }
    if (value == s->battery_percent) {
        return;
    }
    s->battery_percent = value;
    if (qdev_is_realized(DEVICE(s))) {
        axp717_update_status(s);
        /* drivers/mfd/axp20x.c:669: the gauge has a new state of charge */
        axp717_irq_raise(s, AXP717_IRQ0_STATE, AXP717_IRQ0_GAUGE_NEW_SOC);
    }
}

static void axp717_get_battery_mv(Object *obj, Visitor *v, const char *name,
                                  void *opaque, Error **errp)
{
    RgAxp717State *s = RG_AXP717(obj);

    visit_type_uint32(v, name, &s->battery_mv, errp);
}

static void axp717_set_battery_mv(Object *obj, Visitor *v, const char *name,
                                  void *opaque, Error **errp)
{
    RgAxp717State *s = RG_AXP717(obj);
    uint32_t value;

    if (!visit_type_uint32(v, name, &value, errp)) {
        return;
    }
    if (value > AXP717_ADC_MAX) {
        error_setg(errp, "battery-mv must be 0 to %d (14-bit ADC, 1 mV steps)",
                   AXP717_ADC_MAX);
        return;
    }
    s->battery_mv = value;
    if (qdev_is_realized(DEVICE(s))) {
        /* No event: the irq table has none for a voltage change */
        axp717_update_status(s);
    }
}

/*
 * Fuel gauge over time. The gauge counts whole percent of "battery-mah"
 * (default 3000: charge-full-design-microamp-hours of the board device
 * tree's simple-battery node). Model choice: a plain coulomb counter, one
 * step a second of guest time; the chip's own gauge algorithm is not
 * described by any source used here. Each new percent is reported like a
 * "battery-percent" change (GAUGE_NEW_SOC, drivers/mfd/axp20x.c:669).
 */
#define AXP717_GAUGE_TICK_MS    1000

static void axp717_gauge_tick(void *opaque)
{
    RgAxp717State *s = opaque;
    bool charging = (s->regs[AXP717_PMU_STATUS_2] & AXP717_BAT_STATUS_MASK)
                    == AXP717_BAT_CHRG;
    int64_t unit = (int64_t)MAX(s->battery_mah, 1) * 36000; /* 1 % in mA ms */
    uint8_t percent = s->battery_percent;

    if ((s->battery_ma > 0 && charging) || (s->battery_ma < 0 && !s->vbus)) {
        s->gauge_acc += (int64_t)s->battery_ma * AXP717_GAUGE_TICK_MS;
    }
    while (s->gauge_acc >= unit) {
        s->gauge_acc -= unit;
        percent = MIN(percent + 1, 100);
    }
    while (s->gauge_acc <= -unit) {
        s->gauge_acc += unit;
        percent = percent ? percent - 1 : 0;
    }
    if (percent != s->battery_percent) {
        s->battery_percent = percent;
        axp717_update_status(s);
        axp717_irq_raise(s, AXP717_IRQ0_STATE, AXP717_IRQ0_GAUGE_NEW_SOC);
    }
    if (s->battery_ma) {
        timer_mod(&s->gauge_timer, qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL) +
                  AXP717_GAUGE_TICK_MS);
    }
}

static void axp717_get_battery_ma(Object *obj, Visitor *v, const char *name,
                                  void *opaque, Error **errp)
{
    RgAxp717State *s = RG_AXP717(obj);

    visit_type_int32(v, name, &s->battery_ma, errp);
}

static void axp717_set_battery_ma(Object *obj, Visitor *v, const char *name,
                                  void *opaque, Error **errp)
{
    RgAxp717State *s = RG_AXP717(obj);
    int32_t value;

    if (!visit_type_int32(v, name, &value, errp)) {
        return;
    }
    s->battery_ma = value;
    s->gauge_acc = 0;
    if (!qdev_is_realized(DEVICE(s))) {
        return;
    }
    if (value) {
        timer_mod(&s->gauge_timer, qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL) +
                  AXP717_GAUGE_TICK_MS);
    } else {
        timer_del(&s->gauge_timer);
    }
}

static void axp717_get_battery_mah(Object *obj, Visitor *v, const char *name,
                                   void *opaque, Error **errp)
{
    RgAxp717State *s = RG_AXP717(obj);

    visit_type_uint32(v, name, &s->battery_mah, errp);
}

static void axp717_set_battery_mah(Object *obj, Visitor *v, const char *name,
                                   void *opaque, Error **errp)
{
    RgAxp717State *s = RG_AXP717(obj);
    uint32_t value;

    if (!visit_type_uint32(v, name, &value, errp)) {
        return;
    }
    if (!value) {
        error_setg(errp, "battery-mah must not be 0");
        return;
    }
    s->battery_mah = value;
}

static bool axp717_get_vbus(Object *obj, Error **errp)
{
    return RG_AXP717(obj)->vbus;
}

static void axp717_set_vbus(Object *obj, bool value, Error **errp)
{
    RgAxp717State *s = RG_AXP717(obj);

    if (value == s->vbus) {
        return;
    }
    s->vbus = value;
    if (!qdev_is_realized(DEVICE(s))) {
        return;
    }
    qemu_set_irq(s->vbus_out, value);
    axp717_update_status(s);
    /*
     * axp20x_usb_power.c:725-729 requests VBUS_PLUGIN and VBUS_REMOVAL; its
     * handler then reads ON_INDICATE (axp717_usb_power_poll_vbus()).
     */
    if (value) {
        axp717_irq_raise(s, AXP717_IRQ1_STATE, AXP717_IRQ1_VBUS_PLUGIN);
        /*
         * inferred: the charger detection reports its result as well when
         * it is switched on (MODULE_EN_CONTROL_1 bit 4,
         * axp20x_usb_power.c:823). No mainline driver requests these.
         */
        if (s->regs[AXP717_MODULE_EN_CONTROL_1] & BIT(4)) {
            axp717_irq_raise(s, AXP717_IRQ3_STATE, AXP717_IRQ3_BC_USB_CHNG |
                             AXP717_IRQ3_BC_USB_DONE);
        }
    } else {
        axp717_irq_raise(s, AXP717_IRQ1_STATE, AXP717_IRQ1_VBUS_REMOVAL);
    }
}

/* ---- device ---- */

/*
 * Reset values. "boot" = the state the board's boot firmware leaves, taken
 * from the ReduxOS hardware notes; "model choice" = the hardware default is
 * an e-fuse value that is not known, and any in-range value works because
 * Linux reads the register back before it changes it. Selector encodings:
 * axp20x-regulator.c:768-847 (DCDC1-3 0.5 V + 10 mV steps up to selector
 * 70, LDOs 0.5 V + 100 mV steps, CPUSLDO 0.5 V + 50 mV steps).
 */
static const struct {
    uint8_t reg;
    uint8_t value;
} axp717_reset_values[] = {
    /* TF-A sunxi_power.c accepts an AXP717 if (reg 0x03 & 0xcf) == 0xcf */
    { AXP717_CHIP_ID,               0xcf },
    /* 2 A input limit, 100 mA + 50 mA steps (boot) */
    { AXP717_INPUT_CUR_LIMIT_CTRL,  0x26 },
    /* charger on, boost off (model choice) */
    { AXP717_MODULE_EN_CONTROL_2,   AXP717_CHRG_ENABLE },
    /* boost selector 8 = 5.062 V (model choice) */
    { AXP717_BOOST_CONTROL,         0x80 },
    /* TS pin off: the board has no thermistor (axp20x_battery.c:1001) */
    { AXP717_TS_PIN_CFG,            0x10 },
    /* 1024 mA charge, 128 mA termination (model choice), 4.1 V */
    { AXP717_ICC_CHG_SET,           0x10 },
    { AXP717_ITERM_CHG_SET,         0x02 },
    { AXP717_CV_CHG_SET,            0x01 },
    /* DCDC1 vdd-cpu 1.10 V, DCDC2 vdd-gpu-sys 0.94 V, DCDC3 vdd-dram 1.10 V */
    { AXP717_DCDC_OUTPUT_CONTROL,   0x07 },
    { AXP717_DCDC1_CONTROL,         0x3c },
    { AXP717_DCDC2_CONTROL,         0x2c },
    { AXP717_DCDC3_CONTROL,         0x3c },
    /* ALDO3, ALDO4 and BLDO2 on */
    { AXP717_LDO0_OUTPUT_CONTROL,   0x2c },
    { AXP717_ALDO1_CONTROL,         0x1c }, /* 3.3 V, off (model choice) */
    { AXP717_ALDO3_CONTROL,         0x1c }, /* 3.3 V (model choice) */
    { AXP717_ALDO4_CONTROL,         0x0d }, /* avcc 1.8 V */
    { AXP717_BLDO1_CONTROL,         0x0d }, /* 1.8 V, off */
    { AXP717_BLDO2_CONTROL,         0x0d }, /* vcc-pll 1.8 V */
    /* CLDO1, CLDO3, CLDO4 and CPUSLDO on */
    { AXP717_LDO1_OUTPUT_CONTROL,   0x1d },
    { AXP717_CLDO1_CONTROL,         0x1c }, /* speaker amplifier 3.3 V */
    { AXP717_CLDO3_CONTROL,         0x1c }, /* vcc-io 3.3 V */
    { AXP717_CLDO4_CONTROL,         0x1c }, /* vcc-wifi 3.3 V */
    { AXP717_CPUSLDO_CONTROL,       0x08 }, /* 0.9 V */
};

static void axp717_reset_enter(Object *obj, ResetType type)
{
    RgAxp717State *s = RG_AXP717(obj);
    int i;

    memset(s->regs, 0, sizeof(s->regs));
    for (i = 0; i < ARRAY_SIZE(axp717_reset_values); i++) {
        s->regs[axp717_reset_values[i].reg] = axp717_reset_values[i].value;
    }
    s->ptr = 0;
    s->ptr_set = false;

    /* The key line itself (pek_down) is driven from outside: not reset */
    timer_del(&s->pek_timer);
    s->pek_long = false;
    s->pek_release_pending = false;

    /* All interrupt enables are 0 here, so this latches no event */
    axp717_update_status(s);
}

static void axp717_reset_hold(Object *obj, ResetType type)
{
    RgAxp717State *s = RG_AXP717(obj);

    axp717_irq_update(s);
    axp717_rails_update(s, true);
    /* VBUS is the outside world's: tell the USB model what it is (it may have been set before realize) */
    qemu_set_irq(s->vbus_out, s->vbus);
    qemu_set_irq(s->cldo4, !!(s->regs[AXP717_LDO1_OUTPUT_CONTROL] & BIT(3)));
}

static void axp717_realize(DeviceState *dev, Error **errp)
{
    RgAxp717State *s = RG_AXP717(dev);

    timer_init_ms(&s->pek_timer, QEMU_CLOCK_VIRTUAL, axp717_pek_long, s);
    timer_init_ms(&s->gauge_timer, QEMU_CLOCK_VIRTUAL, axp717_gauge_tick, s);
    if (s->battery_ma) {
        timer_mod(&s->gauge_timer, qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL) +
                  AXP717_GAUGE_TICK_MS);
    }
}

static void axp717_unrealize(DeviceState *dev)
{
    RgAxp717State *s = RG_AXP717(dev);

    timer_del(&s->pek_timer);
    timer_del(&s->gauge_timer);
}

static void axp717_init(Object *obj)
{
    RgAxp717State *s = RG_AXP717(obj);
    DeviceState *dev = DEVICE(obj);

    s->battery_percent = 80;
    s->battery_mv = 3900;
    s->vbus = false;
    s->battery_mah = 3000;

    qdev_init_gpio_out_named(dev, &s->irq_n, "irq-n", 1);
    qdev_init_gpio_out_named(dev, s->rail_uv, "rail-uv", AXP717_NR_RAILS);
    qdev_init_gpio_out_named(dev, &s->vbus_out, "vbus", 1);
    qdev_init_gpio_out_named(dev, &s->cldo4, "cldo4", 1);
    qdev_init_gpio_in_named(dev, axp717_power_key, "power-key", 1);
}

static const VMStateDescription vmstate_axp717 = {
    .name = TYPE_RG_AXP717,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_I2C_SLAVE(parent_obj, RgAxp717State),
        VMSTATE_TIMER(pek_timer, RgAxp717State),
        VMSTATE_UINT8_ARRAY(regs, RgAxp717State, AXP717_NR_REGS),
        VMSTATE_UINT8(ptr, RgAxp717State),
        VMSTATE_BOOL(ptr_set, RgAxp717State),
        VMSTATE_UINT8(battery_percent, RgAxp717State),
        VMSTATE_UINT32(battery_mv, RgAxp717State),
        VMSTATE_BOOL(vbus, RgAxp717State),
        VMSTATE_BOOL(pek_down, RgAxp717State),
        VMSTATE_BOOL(pek_long, RgAxp717State),
        VMSTATE_BOOL(pek_release_pending, RgAxp717State),
        VMSTATE_INT32_ARRAY(rail_sent, RgAxp717State, AXP717_NR_RAILS),
        VMSTATE_TIMER(gauge_timer, RgAxp717State),
        VMSTATE_INT32(battery_ma, RgAxp717State),
        VMSTATE_UINT32(battery_mah, RgAxp717State),
        VMSTATE_INT64(gauge_acc, RgAxp717State),
        VMSTATE_END_OF_LIST()
    }
};

static void axp717_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    I2CSlaveClass *isc = I2C_SLAVE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->desc = "X-Powers AXP717 PMIC (Anbernic RG34XX-SP)";
    dc->realize = axp717_realize;
    dc->unrealize = axp717_unrealize;
    dc->vmsd = &vmstate_axp717;
    rc->phases.enter = axp717_reset_enter;
    rc->phases.hold = axp717_reset_hold;
    isc->event = axp717_event;
    isc->recv = axp717_rx;
    isc->send = axp717_tx;

    object_class_property_add(klass, "battery-percent", "uint8",
                              axp717_get_battery_percent,
                              axp717_set_battery_percent, NULL, NULL);
    object_class_property_set_description(klass, "battery-percent",
        "Fuel gauge state of charge, 0 to 100 (default 80)");
    object_class_property_add(klass, "battery-mv", "uint32",
                              axp717_get_battery_mv,
                              axp717_set_battery_mv, NULL, NULL);
    object_class_property_set_description(klass, "battery-mv",
        "Battery voltage in millivolts (default 3900)");
    object_class_property_add(klass, "battery-ma", "int32",
                              axp717_get_battery_ma, axp717_set_battery_ma,
                              NULL, NULL);
    object_class_property_set_description(klass, "battery-ma",
        "Current that moves the fuel gauge over guest time, mA: > 0 "
        "charges while the charger is charging, < 0 discharges while on "
        "battery, 0 (default) leaves the gauge alone");
    object_class_property_add(klass, "battery-mah", "uint32",
                              axp717_get_battery_mah, axp717_set_battery_mah,
                              NULL, NULL);
    object_class_property_set_description(klass, "battery-mah",
        "Battery capacity the gauge counts against, mAh (default 3000)");
    for (uintptr_t n = 0; n < AXP717_NR_RAILS; n++) {
        g_autofree char *uv = g_strdup_printf("%s-uv", axp717_rails[n].name);
        g_autofree char *on = g_strdup_printf("%s-on", axp717_rails[n].name);

        object_class_property_add(klass, uv, "uint32", axp717_get_rail_uv,
                                  NULL, NULL, (void *)n);
        object_class_property_set_description(klass, uv,
            "voltage the rail is programmed to, microvolts (read only)");
        object_class_property_add(klass, on, "bool", axp717_get_rail_on,
                                  NULL, NULL, (void *)n);
        object_class_property_set_description(klass, on,
            "the rail's enable bit (read only)");
    }
    object_class_property_add_bool(klass, "vbus", axp717_get_vbus,
                                   axp717_set_vbus);
    object_class_property_set_description(klass, "vbus",
        "USB power is plugged in (default off: running on battery)");
}

static const TypeInfo axp717_types[] = {
    {
        .name = TYPE_RG_AXP717,
        .parent = TYPE_I2C_SLAVE,
        .instance_size = sizeof(RgAxp717State),
        .instance_init = axp717_init,
        .class_init = axp717_class_init,
    },
};

DEFINE_TYPES(axp717_types)
