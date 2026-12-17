/*
 * Anbernic RG34XX-SP: two board-level parts that are not SoC register blocks
 *
 *   rg34xxsp-tfslot     the card-detect switch of a TF (microSD) socket
 *   rg34xxsp-opp-guard  an alarm for "CPU clock faster than the CPU rail's
 *                       present voltage allows", checked against the
 *                       operating points of the board device tree
 *
 * Neither has registers. Both are test instruments of the model: the slot
 * makes a card change on the host visible on the pad the kernel polls, the
 * guard watches a rule of the project (never undervolt relative to the
 * operating points the image ships).
 *
 * Sources: the ReduxOS board device tree (mmc@4022000: cd-gpios PE22
 * GPIO_ACTIVE_LOW with broken-cd; cpu@0: cpu-supply; opp-table-cpu),
 * Linux at torvalds/linux 97d73c8: drivers/mmc/core/host.c mmc_of_parse(),
 * drivers/mmc/core/slot-gpio.c, drivers/cpufreq/sun50i-cpufreq-nvmem.c,
 * drivers/opp/of.c. Desk work: nothing here was compared with the device.
 *
 * Copyright (c) 2026 The ReduxOS project
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "qemu/error-report.h"
#include "qapi/error.h"
#include "qapi/visitor.h"
#include "hw/core/irq.h"
#include "hw/core/qdev.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/core/resettable.h"
#include "hw/sd/sd.h"
#include "migration/vmstate.h"
#include "system/device_tree.h"
#include "hw/arm/rg34xxsp.h"

#include <libfdt.h>

/* Read-only uint32 property; opaque = offset of the field in the object */
static void rg_power_get_u32(Object *obj, Visitor *v, const char *name,
                             void *opaque, Error **errp)
{
    uint32_t value = *(uint32_t *)((char *)obj + (uintptr_t)opaque);

    visit_type_uint32(v, name, &value, errp);
}

#define RG_POWER_RO(klass, type, name, field, text)                         \
    do {                                                                    \
        object_class_property_add(klass, name, "uint32", rg_power_get_u32,  \
                                  NULL, NULL,                               \
                                  (void *)(uintptr_t)offsetof(type, field));\
        object_class_property_set_description(klass, name, text);           \
    } while (0)

/* ------------------------------------------------------------------------ */
/* TF socket card-detect switch                                             */
/* ------------------------------------------------------------------------ */

/*
 * The socket's switch closes to ground while a card is in: the board device
 * tree gives cd-gpios as GPIO_ACTIVE_LOW with a pull-up, and "broken-cd", so
 * mmc_of_parse() sets MMC_CAP_NEEDS_POLL and mmc_gpiod_request_cd_irq()
 * requests no interrupt: mmc_rescan() reads the pad about once a second
 * (drivers/mmc/core/core.c mmc_rescan(), mmc_schedule_delayed_work(HZ)).
 *
 * QEMU's SD card (hw/sd/sd.c sd_cardchange()) tells its bus when its drive
 * gains or loses a medium (QMP blockdev-change-medium, eject, ...), and the
 * Allwinner host turns that into its own card-detect interrupt bits, which
 * this board does not use. There is no hook for a third party, so this
 * device samples sdbus_get_inserted() every RG_TFSLOT_POLL_MS of guest time
 * and moves the pad when the answer changed. Model choice: the sampling
 * period stands in for the switch; it is not a property of the hardware.
 */
#define RG_TFSLOT_POLL_MS   100

OBJECT_DECLARE_SIMPLE_TYPE(RgTfSlotState, RG_TFSLOT)

struct RgTfSlotState {
    SysBusDevice parent_obj;

    DeviceState *host;          /* link: the SD host that owns "sd-bus" */
    qemu_irq cd_n;
    QEMUTimer poll;

    bool inserted;              /* what "cd-n" last carried (inverted) */
    uint32_t insertions;
    uint32_t removals;
};

static bool rg_tfslot_sample(RgTfSlotState *s)
{
    BusState *bus = s->host ? qdev_get_child_bus(s->host, "sd-bus") : NULL;

    return bus && sdbus_get_inserted(SD_BUS(bus));
}

static void rg_tfslot_poll(void *opaque)
{
    RgTfSlotState *s = opaque;
    bool now = rg_tfslot_sample(s);

    if (now != s->inserted) {
        s->inserted = now;
        if (now) {
            s->insertions++;
        } else {
            s->removals++;
        }
        qemu_set_irq(s->cd_n, !now);
    }
    timer_mod(&s->poll, qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL) +
              RG_TFSLOT_POLL_MS);
}

/* The switch is mechanical: a machine reset only re-drives its line. */
static void rg_tfslot_reset_hold(Object *obj, ResetType type)
{
    RgTfSlotState *s = RG_TFSLOT(obj);

    s->inserted = rg_tfslot_sample(s);
    qemu_set_irq(s->cd_n, !s->inserted);
    timer_mod(&s->poll, qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL) +
              RG_TFSLOT_POLL_MS);
}

static void rg_tfslot_realize(DeviceState *dev, Error **errp)
{
    RgTfSlotState *s = RG_TFSLOT(dev);

    if (!s->host) {
        error_setg(errp, "%s: link property \"host\" is not set",
                   TYPE_RG_TFSLOT);
        return;
    }
    timer_init_ms(&s->poll, QEMU_CLOCK_VIRTUAL, rg_tfslot_poll, s);
}

static void rg_tfslot_unrealize(DeviceState *dev)
{
    timer_del(&RG_TFSLOT(dev)->poll);
}

static void rg_tfslot_init(Object *obj)
{
    RgTfSlotState *s = RG_TFSLOT(obj);

    qdev_init_gpio_out_named(DEVICE(obj), &s->cd_n, "cd-n", 1);
}

static bool rg_tfslot_get_inserted(Object *obj, Error **errp)
{
    return RG_TFSLOT(obj)->inserted;
}

static const Property rg_tfslot_props[] = {
    DEFINE_PROP_LINK("host", RgTfSlotState, host, TYPE_DEVICE, DeviceState *),
};

static const VMStateDescription vmstate_rg_tfslot = {
    .name = TYPE_RG_TFSLOT,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_TIMER(poll, RgTfSlotState),
        VMSTATE_BOOL(inserted, RgTfSlotState),
        VMSTATE_UINT32(insertions, RgTfSlotState),
        VMSTATE_UINT32(removals, RgTfSlotState),
        VMSTATE_END_OF_LIST()
    },
};

static void rg_tfslot_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->desc = "RG34XX-SP TF socket card-detect switch";
    dc->realize = rg_tfslot_realize;
    dc->unrealize = rg_tfslot_unrealize;
    dc->vmsd = &vmstate_rg_tfslot;
    device_class_set_props(dc, rg_tfslot_props);
    rc->phases.hold = rg_tfslot_reset_hold;

    object_class_property_add_bool(klass, "inserted", rg_tfslot_get_inserted,
                                   NULL);
    object_class_property_set_description(klass, "inserted",
        "a card image is in the socket (read only; change it with QMP "
        "blockdev-change-medium / eject on the slot's drive)");
    RG_POWER_RO(klass, RgTfSlotState, "insertions", insertions,
                "cards put in since the machine started");
    RG_POWER_RO(klass, RgTfSlotState, "removals", removals,
                "cards taken out since the machine started");
}

/* ------------------------------------------------------------------------ */
/* CPU operating-point guard                                                */
/* ------------------------------------------------------------------------ */

/*
 * Project rule: never undervolt relative to stock. In this model the
 * reference is the operating-point table of the board device tree the
 * machine was started with, for the speed bin of the SID model's fuse,
 * selected the way the kernel selects it:
 *
 *  - drivers/cpufreq/sun50i-cpufreq-nvmem.c sun50i_h616_efuse_xlate() maps
 *    the low 16 bits of the speed fuse to a bin 0..5;
 *    sun50i_cpufreq_nvmem_probe() then asks the OPP core for the property
 *    name "speed<bin>" and, as the table uses opp-supported-hw, for the
 *    hardware mask BIT(bin);
 *  - drivers/opp/of.c _opp_is_supported() drops a node whose
 *    opp-supported-hw has no common bit with that mask, and
 *    opp_parse_supplies() reads "opp-microvolt-speed<bin>" and falls back
 *    to plain "opp-microvolt".
 *
 * An OPP says "at this frequency the rail must be at least this high". The
 * guard therefore requires, for a CPU clock f, the voltage of the slowest
 * listed operating point whose frequency is >= f. inferred: the kernel has
 * no such rule for frequencies between two points (it only ever programs
 * listed points); the next point up is the conservative reading.
 * A clock above the fastest listed point has no reference voltage; it is
 * counted separately ("above-table-count") and never as an undervolt.
 *
 * The check runs when either input changes: the CPU clock the guest
 * programmed (gpio in "cpu-khz", from the clock unit) or the voltage of
 * the CPU rail (gpio in "rail-uv", from the PMIC; 0 = rail off). Entering
 * the bad state is counted and logged with LOG_GUEST_ERROR; staying in it
 * is not counted again.
 */
#define RG_OPP_MAX          32

OBJECT_DECLARE_SIMPLE_TYPE(RgOppGuardState, RG_OPP_GUARD)

struct RgOppGuardState {
    SysBusDevice parent_obj;

    /* the table, slowest first; machine data, fixed after start */
    uint32_t n;
    uint32_t khz[RG_OPP_MAX];
    uint32_t uv[RG_OPP_MAX];
    uint32_t speed_bin;
    char *rail;                 /* device-tree node name of cpu-supply */
    char *table;                /* the table as text, for a reader */

    /* inputs */
    uint32_t cpu_khz;
    uint32_t rail_uv;
    bool rail_known;            /* the PMIC has reported at least once */

    /* result; the counters are test instruments and survive a reset */
    bool undervolt;
    bool above_table;
    uint32_t required_uv;
    uint32_t undervolt_count;
    uint32_t above_table_count;
    uint32_t worst_deficit_uv;
};

static void rg_opp_guard_eval(RgOppGuardState *s)
{
    bool above = true, under;
    uint32_t need = 0, i;

    if (!s->n || !s->rail_known) {
        return;
    }
    for (i = 0; i < s->n; i++) {
        if (s->khz[i] >= s->cpu_khz) {
            need = s->uv[i];
            above = false;
            break;
        }
    }
    s->required_uv = need;
    under = !above && s->rail_uv < need;

    if (under) {
        s->worst_deficit_uv = MAX(s->worst_deficit_uv, need - s->rail_uv);
    }
    if (under && !s->undervolt) {
        s->undervolt_count++;
        qemu_log_mask(LOG_GUEST_ERROR, "%s: undervolt: CPU clock %u kHz "
                      "needs %u uV on %s, the rail is at %u uV (event %u)\n",
                      TYPE_RG_OPP_GUARD, s->cpu_khz, need,
                      s->rail ? s->rail : "the CPU rail", s->rail_uv,
                      s->undervolt_count);
    }
    if (above && !s->above_table) {
        s->above_table_count++;
        qemu_log_mask(LOG_GUEST_ERROR, "%s: CPU clock %u kHz is above the "
                      "fastest operating point, %u kHz (event %u)\n",
                      TYPE_RG_OPP_GUARD, s->cpu_khz, s->khz[s->n - 1],
                      s->above_table_count);
    }
    s->undervolt = under;
    s->above_table = above;
}

static void rg_opp_guard_cpu_khz(void *opaque, int n, int level)
{
    RgOppGuardState *s = opaque;

    s->cpu_khz = level;
    rg_opp_guard_eval(s);
}

static void rg_opp_guard_rail_uv(void *opaque, int n, int level)
{
    RgOppGuardState *s = opaque;

    s->rail_uv = level;
    s->rail_known = true;
    rg_opp_guard_eval(s);
}

/* sun50i-cpufreq-nvmem.c:82-124 sun50i_h616_efuse_xlate() */
static uint32_t rg_opp_speed_bin(uint32_t fuse)
{
    switch (fuse & 0xffff) {
    case 0x2400:
    case 0x7400:
    case 0x2c00:
    case 0x7c00:
        /*
         * Bin 1 for SoC revisions A and B, else 2. The kernel asks the
         * firmware (SMCCC ARCH_SOC_ID); QEMU's PSCI does not answer that
         * call, which the driver treats as "revision C or later".
         */
        return 2;
    case 0x5000:
    case 0x5400:
    case 0x6000:
        return 3;
    case 0x5c00:
        return 4;
    case 0x6c00:
        return 5;
    case 0x2000:
    case 0x5d00:
    default:
        return 0;
    }
}

static void rg_opp_guard_add(RgOppGuardState *s, uint32_t khz, uint32_t uv)
{
    uint32_t i = s->n;

    if (s->n == RG_OPP_MAX) {
        return;
    }
    /* insertion sort: the table is small and device trees list it in order */
    while (i > 0 && s->khz[i - 1] > khz) {
        s->khz[i] = s->khz[i - 1];
        s->uv[i] = s->uv[i - 1];
        i--;
    }
    s->khz[i] = khz;
    s->uv[i] = uv;
    s->n++;
}

/*
 * Fill the guard's table from the device tree blob the machine boots (the
 * very file the kernel gets). Returns the node name of the regulator that
 * cpu@0 names as cpu-supply (for the board to pick the PMIC rail), or NULL
 * when the blob has no usable table: the guard then stays silent.
 */
const char *rg34xxsp_opp_guard_load(DeviceState *dev, const char *dtb,
                                    uint32_t speed_fuse)
{
    RgOppGuardState *s = RG_OPP_GUARD(dev);
    g_autofree char *vprop = NULL;
    g_autofree void *fdt = NULL;
    GString *text;
    int size, table, node, cpu, len;
    const fdt32_t *p;
    uint32_t i;

    if (!dtb) {
        return NULL;
    }
    fdt = load_device_tree(dtb, &size);
    if (!fdt) {
        return NULL;
    }
    s->speed_bin = rg_opp_speed_bin(speed_fuse);
    vprop = g_strdup_printf("opp-microvolt-speed%u", s->speed_bin);

    table = fdt_node_offset_by_compatible(fdt, -1,
                "allwinner,sun50i-h616-operating-points");
    if (table < 0) {
        return NULL;
    }
    fdt_for_each_subnode(node, fdt, table) {
        uint64_t hz;

        p = fdt_getprop(fdt, node, "opp-hz", &len);
        if (!p || len != 8) {
            continue;
        }
        hz = ((uint64_t)fdt32_to_cpu(p[0]) << 32) | fdt32_to_cpu(p[1]);
        p = fdt_getprop(fdt, node, "opp-supported-hw", &len);
        if (p && len >= 4 && !(fdt32_to_cpu(p[0]) & (1u << s->speed_bin))) {
            continue;
        }
        p = fdt_getprop(fdt, node, vprop, &len);
        if (!p) {
            p = fdt_getprop(fdt, node, "opp-microvolt", &len);
        }
        if (!p || len < 4) {
            continue;
        }
        rg_opp_guard_add(s, hz / 1000, fdt32_to_cpu(p[0]));
    }

    text = g_string_new(NULL);
    for (i = 0; i < s->n; i++) {
        g_string_append_printf(text, "%s%u:%u", i ? " " : "", s->khz[i],
                               s->uv[i]);
    }
    g_free(s->table);
    s->table = g_string_free(text, false);

    cpu = fdt_path_offset(fdt, "/cpus/cpu@0");
    p = cpu < 0 ? NULL : fdt_getprop(fdt, cpu, "cpu-supply", &len);
    if (p && len == 4) {
        node = fdt_node_offset_by_phandle(fdt, fdt32_to_cpu(p[0]));
        if (node >= 0) {
            g_free(s->rail);
            s->rail = g_strdup(fdt_get_name(fdt, node, NULL));
        }
    }
    return s->n ? s->rail : NULL;
}

static bool rg_opp_guard_get_undervolt(Object *obj, Error **errp)
{
    return RG_OPP_GUARD(obj)->undervolt;
}

static char *rg_opp_guard_get_table(Object *obj, Error **errp)
{
    RgOppGuardState *s = RG_OPP_GUARD(obj);

    return g_strdup(s->table ? s->table : "");
}

static char *rg_opp_guard_get_rail(Object *obj, Error **errp)
{
    RgOppGuardState *s = RG_OPP_GUARD(obj);

    return g_strdup(s->rail ? s->rail : "");
}

/* Everything at one instant: separate qom-get calls can straddle a change */
static char *rg_opp_guard_get_state(Object *obj, Error **errp)
{
    RgOppGuardState *s = RG_OPP_GUARD(obj);

    return g_strdup_printf("cpu-khz=%u rail-uv=%u required-uv=%u "
                           "undervolt=%d undervolt-count=%u "
                           "above-table-count=%u worst-deficit-uv=%u",
                           s->cpu_khz, s->rail_uv, s->required_uv,
                           s->undervolt, s->undervolt_count,
                           s->above_table_count, s->worst_deficit_uv);
}

static void rg_opp_guard_init(Object *obj)
{
    DeviceState *dev = DEVICE(obj);

    qdev_init_gpio_in_named(dev, rg_opp_guard_cpu_khz, "cpu-khz", 1);
    qdev_init_gpio_in_named(dev, rg_opp_guard_rail_uv, "rail-uv", 1);
}

static void rg_opp_guard_finalize(Object *obj)
{
    RgOppGuardState *s = RG_OPP_GUARD(obj);

    g_free(s->rail);
    g_free(s->table);
}

static const VMStateDescription vmstate_rg_opp_guard = {
    .name = TYPE_RG_OPP_GUARD,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(cpu_khz, RgOppGuardState),
        VMSTATE_UINT32(rail_uv, RgOppGuardState),
        VMSTATE_BOOL(rail_known, RgOppGuardState),
        VMSTATE_BOOL(undervolt, RgOppGuardState),
        VMSTATE_BOOL(above_table, RgOppGuardState),
        VMSTATE_UINT32(required_uv, RgOppGuardState),
        VMSTATE_UINT32(undervolt_count, RgOppGuardState),
        VMSTATE_UINT32(above_table_count, RgOppGuardState),
        VMSTATE_UINT32(worst_deficit_uv, RgOppGuardState),
        VMSTATE_END_OF_LIST()
    },
};

#define RG_OPP_RO(klass, name, field, text) \
    RG_POWER_RO(klass, RgOppGuardState, name, field, text)

static void rg_opp_guard_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->desc = "RG34XX-SP CPU operating-point guard (test instrument)";
    dc->vmsd = &vmstate_rg_opp_guard;

    RG_OPP_RO(klass, "cpu-khz", cpu_khz,
              "CPU clock the guest has programmed, kHz");
    RG_OPP_RO(klass, "rail-uv", rail_uv,
              "CPU rail voltage, microvolts (0 = off)");
    RG_OPP_RO(klass, "required-uv", required_uv,
              "voltage the device tree's operating points ask for at cpu-khz");
    RG_OPP_RO(klass, "undervolt-count", undervolt_count,
              "times the rail was found below required-uv");
    RG_OPP_RO(klass, "above-table-count", above_table_count,
              "times the CPU clock was found above the fastest point");
    RG_OPP_RO(klass, "worst-deficit-uv", worst_deficit_uv,
              "largest required-uv minus rail-uv seen");
    RG_OPP_RO(klass, "speed-bin", speed_bin,
              "speed bin the table was read for");
    RG_OPP_RO(klass, "opp-count", n, "operating points in the table");
    object_class_property_add_bool(klass, "undervolt",
                                   rg_opp_guard_get_undervolt, NULL);
    object_class_property_add_str(klass, "opp-table", rg_opp_guard_get_table,
                                  NULL);
    object_class_property_set_description(klass, "opp-table",
        "the table in use, \"kHz:uV ...\", slowest first");
    object_class_property_add_str(klass, "rail", rg_opp_guard_get_rail, NULL);
    object_class_property_add_str(klass, "state", rg_opp_guard_get_state,
                                  NULL);
    object_class_property_set_description(klass, "state",
        "the inputs, the requirement and the counters, read at one instant");
}

static const TypeInfo rg_power_types[] = {
    {
        .name = TYPE_RG_TFSLOT,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(RgTfSlotState),
        .instance_init = rg_tfslot_init,
        .class_init = rg_tfslot_class_init,
    },
    {
        .name = TYPE_RG_OPP_GUARD,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(RgOppGuardState),
        .instance_init = rg_opp_guard_init,
        .instance_finalize = rg_opp_guard_finalize,
        .class_init = rg_opp_guard_class_init,
    },
};

DEFINE_TYPES(rg_power_types)
