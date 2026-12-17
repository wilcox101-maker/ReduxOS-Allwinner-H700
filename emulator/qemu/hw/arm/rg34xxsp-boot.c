/*
 * Anbernic RG34XX-SP (Allwinner H700 / H616 family): what the boot chain needs before Linux.
 *
 *   rg34xxsp-bootrom  boot ROM behaviour (no ROM code): loads the SPL from the card in SMHC0 into SRAM A1,
 *                     checks it as the ROM does and hands over in AArch32; the RMR warm reset to AArch64
 *   rg34xxsp-cpucfg   CPU configuration block 0x09010000 and R_CPUCFG 0x07000400: reset vectors (RVBAR),
 *                     core reset, power-on reset and power clamps of the four cores
 *   rg34xxsp-dramc    DRAM controller 0x047fa000 (COM), 0x047fb000 (CTL) and PHY 0x04800000: the status
 *                     bits u-boot's SPL polls and the address aliases its size probe looks for
 *
 * Used only when the machine starts without -kernel (hw/arm/anbernic-rg34xxsp.c); then the card's own SPL,
 * TF-A BL31 and u-boot run, and PSCI is BL31's. Register behaviour follows the code that uses the blocks:
 * u-boot v2026.10 (arch/arm/mach-sunxi, tools/sunxi_egon.c) and TF-A v2.14.0 (plat/allwinner); the function
 * is named next to each one. No boot ROM code or vendor material is used: the ROM's behaviour is written
 * from what u-boot's image tool and SPL expect of it, as QEMU's hw/arm/allwinner-h3.c does for the H3.
 * Written from source only: nothing here was checked against hardware.
 *
 * Copyright (c) 2026 The ReduxOS project
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "qemu/units.h"
#include "qemu/error-report.h"
#include "qapi/error.h"
#include "hw/core/sysbus.h"
#include "hw/core/boards.h"
#include "hw/core/cpu.h"
#include "hw/core/qdev-properties.h"
#include "hw/misc/unimp.h"
#include "migration/vmstate.h"
#include "system/block-backend.h"
#include "system/blockdev.h"
#include "system/reset.h"
#include "system/address-spaces.h"
#include "system/memory.h"
#include "target/arm/cpu.h"
#include "target/arm/cpregs.h"
#include "target/arm/arm-powerctl.h"
#include "hw/arm/rg34xxsp.h"

#define RG_BOOT_OPS(name)                                               \
    static const MemoryRegionOps name##_ops = {                         \
        .read = name##_read,                                            \
        .write = name##_write,                                          \
        .endianness = DEVICE_LITTLE_ENDIAN,                             \
        .valid = { .min_access_size = 4, .max_access_size = 4 },        \
        .impl = { .min_access_size = 4, .max_access_size = 4 },         \
    }

#define H616_NCPU           4

/* TF-A plat/allwinner/sun50i_h616/include/sunxi_mmap.h */
#define H616_SRAM_BASE      0x00020000      /* SRAM A1 (0x8000) followed by SRAM C (0x30000) */
#define H616_SRAM_SIZE      0x00038000
#define H616_DEV_BASE       0x01000000
#define H616_DEV_SIZE       0x09000000
#define H616_R_CPUCFG_BASE  0x07000400
#define H616_CPUCFG_BASE    0x09010000
/* u-boot arch/arm/include/asm/arch-sunxi/cpu_sun50i_h6.h, H616 branch */
#define H616_DRAM_COM_BASE  0x047fa000
#define H616_DRAM_CTL_BASE  0x047fb000
#define H616_DRAM_PHY_BASE  0x04800000
#define H616_DRAM_BASE      0x40000000

/* ------------------------------------------------------------------------ */
/* CPU configuration block and R_CPUCFG                                     */
/* ------------------------------------------------------------------------ */

/*
 * TF-A plat/allwinner/common/include/sunxi_cpucfg_ncat.h (the layout sunxi_cpu_ops.c uses when
 * plat_get_soc_revision() != 2; the syscon model reports revision 0). One cluster, c = 0.
 */
#define CPUCFG_RST_CTRL     0x000   /* bit n: core n reset, 0 = asserted */
#define CPUCFG_CLS_CTRL0    0x010   /* bit 24+n: AA64nAA32 of core n */
#define CPUCFG_RVBAR_LO(n)  (0x040 + (n) * 8)
#define CPUCFG_RVBAR_HI(n)  (0x044 + (n) * 8)
#define CPUCFG_DBG0         0x0c0
#define CPUCFG_SIZE         0x400
#define R_CPUCFG_PWRON_RST  0x040   /* bit n: core n power-on reset, 0 = asserted */
#define R_CPUCFG_PWROFF_GATING 0x044
#define R_CPUCFG_CLAMP(n)   (0x050 + (n) * 4)   /* 0xff = power off, 0 = power on */
#define R_CPUCFG_CPUIDLE_EN 0x100
#define R_CPUCFG_CORE_CLOSE 0x104
#define R_CPUCFG_SIZE       0x400

OBJECT_DECLARE_SIMPLE_TYPE(RgCpucfgState, RG_CPUCFG)

struct RgCpucfgState {
    SysBusDevice parent_obj;
    MemoryRegion cfg_iomem;
    MemoryRegion r_iomem;
    uint32_t cfg[CPUCFG_SIZE / 4];
    uint32_t r[R_CPUCFG_SIZE / 4];
    QEMUTimer close_timer;
    uint32_t close_pending;     /* bit n: core n is to lose power at its next WFI */
    uint32_t close_polls;
};

#define CLOSE_POLL_NS       (100 * SCALE_US)
#define CLOSE_POLL_MAX      10000       /* give up after one second of guest time */

/* The core's RVBARADDR input: QEMU samples the "rvbar" property at CPU reset (target/arm/cpu.c). */
static void rg_cpucfg_set_rvbar(RgCpucfgState *s, int n)
{
    uint64_t addr = s->cfg[CPUCFG_RVBAR_LO(n) / 4] | (uint64_t)s->cfg[CPUCFG_RVBAR_HI(n) / 4] << 32;

    object_property_set_uint(OBJECT(qemu_get_cpu(n)), "rvbar", addr, &error_abort);
}

/* Take a core's power away, unless QEMU already has it off (arm_set_cpu_off() logs that as a guest error) */
static void rg_cpucfg_core_off(int n)
{
    if (ARM_CPU(qemu_get_cpu(n))->power_state != PSCI_OFF) {
        arm_set_cpu_off(n);
    }
}

static uint64_t rg_cpucfg_read(void *opaque, hwaddr offset, unsigned size)
{
    RgCpucfgState *s = opaque;

    return s->cfg[offset / 4];
}

static void rg_cpucfg_write(void *opaque, hwaddr offset, uint64_t val, unsigned size)
{
    RgCpucfgState *s = opaque;
    uint32_t old = s->cfg[offset / 4];
    int n;

    s->cfg[offset / 4] = val;
    if (offset >= CPUCFG_RVBAR_LO(0) && offset <= CPUCFG_RVBAR_HI(H616_NCPU - 1)) {
        /* u-boot arch/arm/include/asm/arch-sunxi/boot0.h (core 0), TF-A sunxi_pm.c (all cores) */
        rg_cpucfg_set_rvbar(s, (offset - CPUCFG_RVBAR_LO(0)) / 8);
        return;
    }
    if (offset != CPUCFG_RST_CTRL) {
        return;
    }
    /*
     * TF-A sunxi_cpu_ops.c sunxi_cpu_on(): assert core reset and power-on reset, select AArch64, open the
     * power clamp, release the output clamps, release power-on reset, then release core reset. The core
     * starts at its RVBAR when the last of these, the core reset, is released; sunxi_cpu_off() and a
     * re-asserted core reset stop it. inferred: a core whose power clamp is still closed or whose power-on
     * reset is still asserted does not start (the sequence above always opens them first).
     */
    for (n = 0; n < H616_NCPU; n++) {
        uint32_t bit = BIT(n);

        if ((old ^ val) & bit & ~old) {
            uint64_t entry = s->cfg[CPUCFG_RVBAR_LO(n) / 4] |
                             (uint64_t)s->cfg[CPUCFG_RVBAR_HI(n) / 4] << 32;
            bool aa64 = s->cfg[CPUCFG_CLS_CTRL0 / 4] & BIT(24 + n);

            if (s->r[R_CPUCFG_CLAMP(n) / 4] != 0 || !(s->r[R_CPUCFG_PWRON_RST / 4] & bit)) {
                qemu_log_mask(LOG_GUEST_ERROR, "rg34xxsp-cpucfg: core %d released from reset without "
                              "power (clamp 0x%x, power-on reset 0x%x)\n", n,
                              s->r[R_CPUCFG_CLAMP(n) / 4], s->r[R_CPUCFG_PWRON_RST / 4]);
                continue;
            }
            if (!aa64) {
                /* QEMU's cortex-a53 cannot run AArch32 at EL3 (target/arm/arm-powerctl.c) */
                qemu_log_mask(LOG_UNIMP, "rg34xxsp-cpucfg: core %d start in AArch32 is not modelled\n", n);
                continue;
            }
            arm_set_cpu_on(n, entry, 0, 3, true);
        } else if ((old ^ val) & bit & old) {
            rg_cpucfg_core_off(n);
        }
    }
}

RG_BOOT_OPS(rg_cpucfg);

static uint64_t rg_r_cpucfg_read(void *opaque, hwaddr offset, unsigned size)
{
    RgCpucfgState *s = opaque;

    return s->r[offset / 4];
}

static void rg_r_cpucfg_write(void *opaque, hwaddr offset, uint64_t val, unsigned size)
{
    RgCpucfgState *s = opaque;

    s->r[offset / 4] = val;
    if (offset == R_CPUCFG_CORE_CLOSE && (s->r[R_CPUCFG_CPUIDLE_EN / 4] & 1)) {
        /*
         * TF-A sun50i_h616/sunxi_power.c sunxi_cpu_power_off_self(): enable the CPUIDLE hardware
         * (0x16aa0000 then 0xaa160001) and set the core's bit here. The core is still running then: PSCI
         * goes on to mark it off and only then executes WFI (lib/psci/psci_off.c psci_do_cpu_off()), so
         * the hardware must act at the WFI. The model watches for the core to halt in WFI and removes
         * its power then. inferred: the block's own description is not public; this is the behaviour
         * TF-A's sequence depends on.
         */
        s->close_pending |= val & MAKE_64BIT_MASK(0, H616_NCPU);
        if (s->close_pending) {
            s->close_polls = 0;
            timer_mod(&s->close_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + CLOSE_POLL_NS);
        }
    }
}

static void rg_cpucfg_close_poll(void *opaque)
{
    RgCpucfgState *s = opaque;
    int n;

    for (n = 0; n < H616_NCPU; n++) {
        if ((s->close_pending & BIT(n)) && qemu_get_cpu(n)->halted) {
            rg_cpucfg_core_off(n);
            s->close_pending &= ~BIT(n);
        }
    }
    if (!s->close_pending) {
        return;
    }
    if (++s->close_polls > CLOSE_POLL_MAX) {
        qemu_log_mask(LOG_GUEST_ERROR, "rg34xxsp-cpucfg: core close requested (0x%x) but the core did "
                      "not enter WFI\n", s->close_pending);
        s->close_pending = 0;
        return;
    }
    timer_mod(&s->close_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + CLOSE_POLL_NS);
}

RG_BOOT_OPS(rg_r_cpucfg);

static void rg_cpucfg_reset_hold(Object *obj, ResetType type)
{
    RgCpucfgState *s = RG_CPUCFG(obj);
    int n;

    memset(s->cfg, 0, sizeof(s->cfg));
    memset(s->r, 0, sizeof(s->r));
    s->close_pending = 0;
    timer_del(&s->close_timer);
    /*
     * inferred: after power-on only core 0 runs (the boot ROM and the SPL run on it and TF-A powers the
     * others on with the sequence above), so only its reset lines are released and its clamp open.
     */
    s->cfg[CPUCFG_RST_CTRL / 4] = BIT(0);
    s->r[R_CPUCFG_PWRON_RST / 4] = BIT(0);
    for (n = 1; n < H616_NCPU; n++) {
        s->r[R_CPUCFG_CLAMP(n) / 4] = 0xff;
    }
    for (n = 0; n < H616_NCPU; n++) {
        rg_cpucfg_set_rvbar(s, n);
    }
}

static void rg_cpucfg_init(Object *obj)
{
    RgCpucfgState *s = RG_CPUCFG(obj);

    memory_region_init_io(&s->cfg_iomem, obj, &rg_cpucfg_ops, s, "rg34xxsp-cpucfg", CPUCFG_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->cfg_iomem);
    memory_region_init_io(&s->r_iomem, obj, &rg_r_cpucfg_ops, s, "rg34xxsp-r-cpucfg", R_CPUCFG_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->r_iomem);
    timer_init_ns(&s->close_timer, QEMU_CLOCK_VIRTUAL, rg_cpucfg_close_poll, s);
}

static const VMStateDescription vmstate_rg_cpucfg = {
    .name = TYPE_RG_CPUCFG,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(cfg, RgCpucfgState, CPUCFG_SIZE / 4),
        VMSTATE_UINT32_ARRAY(r, RgCpucfgState, R_CPUCFG_SIZE / 4),
        VMSTATE_TIMER(close_timer, RgCpucfgState),
        VMSTATE_UINT32(close_pending, RgCpucfgState),
        VMSTATE_UINT32(close_polls, RgCpucfgState),
        VMSTATE_END_OF_LIST()
    }
};

static void rg_cpucfg_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    rc->phases.hold = rg_cpucfg_reset_hold;
    dc->vmsd = &vmstate_rg_cpucfg;
}

static const TypeInfo rg_cpucfg_info = {
    .name = TYPE_RG_CPUCFG,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(RgCpucfgState),
    .instance_init = rg_cpucfg_init,
    .class_init = rg_cpucfg_class_init,
};

/* ------------------------------------------------------------------------ */
/* DRAM controller and PHY                                                  */
/* ------------------------------------------------------------------------ */

/* u-boot arch/arm/include/asm/arch-sunxi/dram_sun50i_h616.h, struct sunxi_mctl_ctl_reg */
#define MCTL_MSTR           0x000
#define MCTL_STATR          0x004
#define MCTL_MRCTRL0        0x010
#define MCTL_DFISTAT        0x1bc
#define MCTL_ADDRMAP(n)     (0x200 + (n) * 4)
#define MCTL_SWCTL          0x320
#define MCTL_SWSTAT         0x324
#define DRAM_COM_SIZE       0x1000
#define DRAM_CTL_SIZE       0x5000
#define DRAM_PHY_SIZE       0x1000

/*
 * The memory the model pretends to be. synthetic: the device's real chip geometry is not known here.
 * Two ranks, 32-bit bus, 8 banks, 10 column bits; the row bits follow from the machine's RAM size
 * (u-boot dram_dw_helpers.c mctl_calc_size(): size = 2^(cols + rows + 3) * 4 * ranks).
 */
#define DRAM_TRUE_COLS      10
#define DRAM_PROBE_PAGE     0x1000

OBJECT_DECLARE_SIMPLE_TYPE(RgDramcState, RG_DRAMC)

struct RgDramcState {
    SysBusDevice parent_obj;
    MemoryRegion com_iomem;
    MemoryRegion ctl_iomem;
    MemoryRegion phy_iomem;
    MemoryRegion col_alias;
    MemoryRegion row_alias;
    MemoryRegion *ram;
    uint64_t ram_size;
    uint32_t true_rows;
    uint32_t com[DRAM_COM_SIZE / 4];
    uint32_t ctl[DRAM_CTL_SIZE / 4];
    uint32_t phy[DRAM_PHY_SIZE / 4];
};

/*
 * u-boot dram_dw_helpers.c mctl_auto_detect_dram_size() programs more column bits (11), then more row bits
 * (17), than any chip has, writes a pattern to the first 64 bytes of DRAM and looks for the same pattern at
 * 1 << (cols + shift) and 1 << (rows + shift): the first address bit the chip does not decode.
 * inferred: with the controller set up for more column (row) bits than the chip has, the address bit that
 * would drive the missing line is ignored, so that address reads the same cells as the start of DRAM.
 * The model shows exactly that, for the first page only (all the probe reads): an alias of DRAM's first
 * page at the first undecoded column bit and one at the first undecoded row bit, present only while the
 * ADDRMAP registers describe more bits than the pretended chip has. The geometry is read back from the
 * registers by inverting mctl_set_addrmap() (dram_sun50i_h616.c).
 */
static void rg_dramc_update_aliases(RgDramcState *s)
{
    uint32_t map3 = s->ctl[MCTL_ADDRMAP(3) / 4], map4 = s->ctl[MCTL_ADDRMAP(4) / 4];
    uint32_t map6 = s->ctl[MCTL_ADDRMAP(6) / 4], map7 = s->ctl[MCTL_ADDRMAP(7) / 4];
    bool full_width = extract32(s->ctl[MCTL_MSTR / 4], 12, 2) == 0;     /* MSTR_BUSWIDTH_FULL */
    bool programmed = s->ctl[MCTL_ADDRMAP(1) / 4] != 0;
    unsigned cols, rows, i;
    hwaddr col_off = 0, row_off = 0;

    /* columns: bits 8..11 are the four fields map3[23:16], map3[31:24], map4[7:0], map4[15:8]; 0x1f = unused */
    cols = 8;
    for (i = 2; i < 4; i++) {
        cols += extract32(map3, i * 8, 5) != 0x1f;
    }
    for (i = 0; i < 2; i++) {
        cols += extract32(map4, i * 8, 5) != 0x1f;
    }
    if (extract32(map3, 8, 5) == 0x1f) {
        cols = 7;
    }
    if (!full_width) {
        cols += 1;      /* mctl_set_addrmap(): "if (!config->bus_full_width) cols -= 1" */
    }
    /* rows: bits 12..15 in map6's four fields, 16..17 in map7's two; 0x0f = unused */
    rows = 12;
    for (i = 0; i < 4; i++) {
        rows += extract32(map6, i * 8, 4) != 0xf;
    }
    for (i = 0; i < 2; i++) {
        rows += extract32(map7, i * 8, 4) != 0xf;
    }

    if (programmed && cols > DRAM_TRUE_COLS) {
        col_off = 1ULL << (DRAM_TRUE_COLS + (full_width ? 2 : 1));
    }
    if (programmed && rows > s->true_rows) {
        /* a row bit sits above the column bits, 3 bank bits and the byte-lane bits */
        row_off = 1ULL << (s->true_rows + cols + 3 + (full_width ? 2 : 1));
    }
    if (row_off >= s->ram_size || row_off == col_off) {
        row_off = 0;
    }

    memory_region_transaction_begin();
    memory_region_set_enabled(&s->col_alias, col_off != 0);
    if (col_off) {
        memory_region_set_address(&s->col_alias, H616_DRAM_BASE + col_off);
    }
    memory_region_set_enabled(&s->row_alias, row_off != 0);
    if (row_off) {
        memory_region_set_address(&s->row_alias, H616_DRAM_BASE + row_off);
    }
    memory_region_transaction_commit();
}

static uint64_t rg_dram_com_read(void *opaque, hwaddr offset, unsigned size)
{
    RgDramcState *s = opaque;

    return s->com[offset / 4];
}

static void rg_dram_com_write(void *opaque, hwaddr offset, uint64_t val, unsigned size)
{
    RgDramcState *s = opaque;

    /* MBUS master settings and the unknown enables of mctl_sys_init()/mctl_ctrl_init(): storage */
    s->com[offset / 4] = val;
}

RG_BOOT_OPS(rg_dram_com);

static uint64_t rg_dram_ctl_read(void *opaque, hwaddr offset, unsigned size)
{
    RgDramcState *s = opaque;

    switch (offset) {
    case MCTL_STATR:
        /* mctl_phy_init(): mctl_await_completion(&mctl_ctl->statr, 3, 1), operating mode "normal" */
        return 1;
    case MCTL_DFISTAT:
        /* mctl_phy_init(): "poll DFI init complete", bit 0 */
        return 1;
    case MCTL_SWSTAT:
        /* mctl_phy_init(), mctl_ctrl_init(): swstat bit 0 follows a 1 written to swctl */
        return s->ctl[MCTL_SWCTL / 4] & 1;
    default:
        return s->ctl[offset / 4];
    }
}

static void rg_dram_ctl_write(void *opaque, hwaddr offset, uint64_t val, unsigned size)
{
    RgDramcState *s = opaque;

    if (offset == MCTL_MRCTRL0) {
        /* mctl_phy_init(): mode register write, mctl_await_completion(&mctl_ctl->mrctrl0, BIT(31), 0) */
        val &= ~BIT(31);
    }
    s->ctl[offset / 4] = val;
    if (offset == MCTL_MSTR || (offset >= MCTL_ADDRMAP(0) && offset <= MCTL_ADDRMAP(11))) {
        rg_dramc_update_aliases(s);
    }
}

RG_BOOT_OPS(rg_dram_ctl);

static uint64_t rg_dram_phy_read(void *opaque, hwaddr offset, unsigned size)
{
    RgDramcState *s = opaque;
    uint32_t v = s->phy[offset / 4];

    /* u-boot arch/arm/mach-sunxi/dram_sun50i_h616.c; every training is reported done without error */
    switch (offset) {
    case 0x180:
        /* mctl_phy_init(): mctl_await_completion(PHY + 0x180, 4, 4) */
        return v | 4;
    case 0x184:
        /* mctl_phy_read_calibration(): started by bit 0 of PHY + 8; done = 0xf, bit 5 = failed */
        return (s->phy[0x008 / 4] & 1) ? 0xf : 0;
    case 0x188:
        /* mctl_phy_write_leveling(): started by bit 2 of PHY + 8; done = 0xf */
        return (s->phy[0x008 / 4] & 4) ? 0xf : 0;
    case 0x258: case 0x25c: case 0x318: case 0x31c:
        /* mctl_phy_write_leveling(): a result of 0 or 0x3f is a failure. synthetic mid value. */
        return 0x20;
    case 0x840: case 0xa40:
        /* mctl_phy_read_training(): started by bit 0 of PHY + 0x190; bits 3:2 done, bits 1:0 error */
        return (s->phy[0x190 / 4] & 1) ? 0xc : 0;
    case 0x8e0: case 0xae0:
        /* mctl_phy_write_training(): started by bit 5 of PHY + 0x190; bits 1:0 done, bits 3:2 error */
        return (s->phy[0x190 / 4] & 0x20) ? 3 : 0;
    default:
        break;
    }
    /*
     * mctl_phy_read_training() / mctl_phy_write_training(): nine pairs of window edges per byte lane; a
     * window (right - left) of 6 or less fails. synthetic: left edge 0, right edge 0x20.
     */
    if ((offset >= 0x898 && offset < 0x8e0) || (offset >= 0xa98 && offset < 0xae0) ||
        (offset >= 0x938 && offset < 0x980) || (offset >= 0xb38 && offset < 0xb80)) {
        return 0x20;
    }
    if ((offset >= 0x850 && offset < 0x898) || (offset >= 0xa50 && offset < 0xa98) ||
        (offset >= 0x8f0 && offset < 0x938) || (offset >= 0xaf0 && offset < 0xb38)) {
        return 0;
    }
    return v;
}

static void rg_dram_phy_write(void *opaque, hwaddr offset, uint64_t val, unsigned size)
{
    RgDramcState *s = opaque;

    s->phy[offset / 4] = val;
}

RG_BOOT_OPS(rg_dram_phy);

static void rg_dramc_reset_hold(Object *obj, ResetType type)
{
    RgDramcState *s = RG_DRAMC(obj);

    memset(s->com, 0, sizeof(s->com));
    memset(s->ctl, 0, sizeof(s->ctl));
    memset(s->phy, 0, sizeof(s->phy));
    rg_dramc_update_aliases(s);
}

static int rg_dramc_post_load(void *opaque, int version_id)
{
    rg_dramc_update_aliases(opaque);
    return 0;
}

static void rg_dramc_realize(DeviceState *dev, Error **errp)
{
    RgDramcState *s = RG_DRAMC(dev);
    SysBusDevice *sbd = SYS_BUS_DEVICE(dev);
    unsigned bits;

    if (!s->ram || !is_power_of_2(s->ram_size) || s->ram_size < 512 * MiB || s->ram_size > 4 * GiB) {
        error_setg(errp, "rg34xxsp-dramc: the SPL's size probe finds 512M, 1G, 2G or 4G of RAM only");
        return;
    }
    /* size = 2^(cols + rows + 3) * 4 bytes * 2 ranks */
    bits = ctz64(s->ram_size);
    s->true_rows = bits - DRAM_TRUE_COLS - 3 - 2 - 1;

    memory_region_init_io(&s->com_iomem, OBJECT(s), &rg_dram_com_ops, s, "rg34xxsp-dram-com", DRAM_COM_SIZE);
    memory_region_init_io(&s->ctl_iomem, OBJECT(s), &rg_dram_ctl_ops, s, "rg34xxsp-dram-ctl", DRAM_CTL_SIZE);
    memory_region_init_io(&s->phy_iomem, OBJECT(s), &rg_dram_phy_ops, s, "rg34xxsp-dram-phy", DRAM_PHY_SIZE);
    sysbus_init_mmio(sbd, &s->com_iomem);
    sysbus_init_mmio(sbd, &s->ctl_iomem);
    sysbus_init_mmio(sbd, &s->phy_iomem);

    memory_region_init_alias(&s->col_alias, OBJECT(s), "rg34xxsp-dram-col-alias", s->ram, 0, DRAM_PROBE_PAGE);
    memory_region_init_alias(&s->row_alias, OBJECT(s), "rg34xxsp-dram-row-alias", s->ram, 0, DRAM_PROBE_PAGE);
    memory_region_add_subregion_overlap(get_system_memory(), H616_DRAM_BASE + DRAM_PROBE_PAGE,
                                        &s->col_alias, 1);
    memory_region_add_subregion_overlap(get_system_memory(), H616_DRAM_BASE + 2 * DRAM_PROBE_PAGE,
                                        &s->row_alias, 1);
    memory_region_set_enabled(&s->col_alias, false);
    memory_region_set_enabled(&s->row_alias, false);
}

static const VMStateDescription vmstate_rg_dramc = {
    .name = TYPE_RG_DRAMC,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = rg_dramc_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(com, RgDramcState, DRAM_COM_SIZE / 4),
        VMSTATE_UINT32_ARRAY(ctl, RgDramcState, DRAM_CTL_SIZE / 4),
        VMSTATE_UINT32_ARRAY(phy, RgDramcState, DRAM_PHY_SIZE / 4),
        VMSTATE_END_OF_LIST()
    }
};

static const Property rg_dramc_props[] = {
    DEFINE_PROP_LINK("ram", RgDramcState, ram, TYPE_MEMORY_REGION, MemoryRegion *),
    DEFINE_PROP_UINT64("ram-size", RgDramcState, ram_size, 0),
};

static void rg_dramc_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->realize = rg_dramc_realize;
    rc->phases.hold = rg_dramc_reset_hold;
    dc->vmsd = &vmstate_rg_dramc;
    device_class_set_props(dc, rg_dramc_props);
}

static const TypeInfo rg_dramc_info = {
    .name = TYPE_RG_DRAMC,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(RgDramcState),
    .class_init = rg_dramc_class_init,
};

/* ------------------------------------------------------------------------ */
/* Boot ROM behaviour                                                       */
/* ------------------------------------------------------------------------ */

/*
 * What the ROM does with a card, as u-boot describes it:
 *  - the SPL sits at 8 KiB (sector 16) of the card in SMHC0 (u-boot doc/board/allwinner/sunxi.rst,
 *    "dd if=u-boot-sunxi-with-spl.bin of=/dev/sdX bs=1k seek=8"); QEMU's hw/arm/allwinner-h3.c
 *    allwinner_h3_bootrom_setup() reads the same place;
 *  - it starts with the eGON header (u-boot include/sunxi_image.h struct boot_file_head): a branch, the
 *    magic "eGON.BT0", a checksum and the length; the checksum is the 32-bit sum of the whole image with
 *    the checksum field holding 0x5f0a6c39 (tools/sunxi_egon.c egon_verify_header(), egon_set_header());
 *  - the ROM copies it to SRAM A1 and jumps to its first word in AArch32 state: the H616 SPL starts with
 *    AArch32 instructions that switch to AArch64 (arch/arm/include/asm/arch-sunxi/boot0.h);
 *  - byte 0x28 of the copy names the boot medium, 0 = the card in SMHC0 (arch/arm/mach-sunxi/board.c
 *    sunxi_get_boot_source(), SUNXI_BOOTED_FROM_MMC0 in arch/arm/include/asm/arch-sunxi/spl.h).
 * Not modelled: the second SPL position at 256 KiB, eMMC/NAND/SPI boot, FEL (without a valid SPL on the
 * card the model warns and leaves core 0 stopped).
 */
#define EGON_SECTOR         16
#define EGON_MAGIC          "eGON.BT0"
#define EGON_STAMP          0x5f0a6c39
#define EGON_OFF_MAGIC      0x04
#define EGON_OFF_CHECKSUM   0x0c
#define EGON_OFF_LENGTH     0x10
#define EGON_OFF_BOOT_MEDIA 0x28
#define ROM_STACK_TOP       (H616_SRAM_BASE + H616_SRAM_SIZE)   /* inferred: any valid stack will do */

OBJECT_DECLARE_SIMPLE_TYPE(RgBootromState, RG_BOOTROM)

struct RgBootromState {
    SysBusDevice parent_obj;
    MemoryRegion sram;
    BlockBackend *blk;          /* the card in SMHC0 (TF1); set by the board before realize */
};

/* Returns NULL when the SPL is in SRAM A1, else why the ROM would not take this card. */
static const char *rg_bootrom_load_spl(RgBootromState *s)
{
    g_autofree uint8_t *buf = NULL;
    uint8_t head[BDRV_SECTOR_SIZE];
    uint32_t len, sum = 0, stored, i;

    if (!s->blk || !blk_is_inserted(s->blk)) {
        return "no card in SMHC0";
    }
    if (blk_pread(s->blk, EGON_SECTOR * BDRV_SECTOR_SIZE, sizeof(head), head, 0) < 0) {
        return "cannot read the card in SMHC0";
    }
    if (memcmp(head + EGON_OFF_MAGIC, EGON_MAGIC, 8)) {
        return "no eGON.BT0 header at sector 16 of the card in SMHC0";
    }
    len = ldl_le_p(head + EGON_OFF_LENGTH);
    /* inferred: the image must fit the SRAM it is copied to; lengths are whole sectors (mkimage pads) */
    if (len < sizeof(head) || len > H616_SRAM_SIZE || len % BDRV_SECTOR_SIZE) {
        return "the eGON.BT0 length is not usable";
    }
    buf = g_malloc(len);
    if (blk_pread(s->blk, EGON_SECTOR * BDRV_SECTOR_SIZE, len, buf, 0) < 0) {
        return "cannot read the card in SMHC0";
    }
    stored = ldl_le_p(buf + EGON_OFF_CHECKSUM);
    stl_le_p(buf + EGON_OFF_CHECKSUM, EGON_STAMP);
    for (i = 0; i < len; i += 4) {
        sum += ldl_le_p(buf + i);
    }
    if (sum != stored) {
        return "the eGON.BT0 checksum is wrong";
    }
    stl_le_p(buf + EGON_OFF_CHECKSUM, stored);
    buf[EGON_OFF_BOOT_MEDIA] = 0;
    memcpy(memory_region_get_ram_ptr(&s->sram), buf, len);
    memory_region_set_dirty(&s->sram, 0, len);
    return NULL;
}

/*
 * Runs at every machine reset, after the CPUs' own reset. Leaves core 0 as the ROM does when it jumps to
 * the SPL: AArch32, Secure, SVC mode, interrupts masked, at the first word of SRAM A1.
 * Difference from the device: there the core is at EL3 in AArch32. QEMU's cortex-a53 keeps EL3 in AArch64
 * (target/arm/cpu.h arm_el_is_aa64()), so the model runs these few instructions as Secure EL1 AArch32
 * under an idle AArch64 EL3. The SPL's stub reads CPSR, SCTLR and VBAR and writes RMR, which behave the
 * same there, with RMR opened to that level (below).
 */
static void rg_bootrom_reset(void *opaque)
{
    RgBootromState *s = opaque;
    CPUState *cs = qemu_get_cpu(0);
    CPUARMState *env = &ARM_CPU(cs)->env;
    const char *why = rg_bootrom_load_spl(s);

    if (why) {
        /*
         * The ROM would go on to other media and end in FEL, waiting on USB: a device that looks dead.
         * None of that is modelled; core 0 is left stopped, so the machine still starts and can be
         * inspected (QMP), as it could before this mode existed.
         */
        warn_report("rg34xxsp boot ROM: %s: nothing to boot (FEL is not modelled), the CPU is stopped. "
                    "Give a card with an SPL (-drive if=sd,index=0) or use -kernel.", why);
        /* as target/arm/internals.h arm_set_cpu_power_state(PSCI_OFF) with the CPU halted */
        ARM_CPU(cs)->power_state = PSCI_OFF;
        env->halt_reason = HALT_PSCI;
        cs->halted = 1;
        cs->exception_index = EXCP_HLT;
        return;
    }
    env->aarch64 = false;
    env->thumb = false;
    env->uncached_cpsr = ARM_CPU_MODE_SVC | CPSR_A | CPSR_I | CPSR_F;
    env->regs[13] = ROM_STACK_TOP;
    env->regs[15] = H616_SRAM_BASE;
    arm_rebuild_hflags(env);
}

/*
 * RMR, the reset management register. u-boot boot0.h and arch/arm/mach-sunxi/rmr_switch.S: after writing
 * the SPL's AArch64 entry to the core's RVBAR register (CPU configuration block), "orr r0, r0, #3" sets
 * AA64 (bit 0) and RR (bit 1): a warm reset that restarts the core in AArch64 at RVBAR.
 * QEMU's own RMR is a constant (target/arm/helper.c: "the bit is strictly a request"); this override
 * performs the request: a CPU reset, at which QEMU samples the "rvbar" property the CPUCFG model keeps.
 */
static void rg_rmr_reset_work(CPUState *cs, run_on_cpu_data data)
{
    cpu_reset(cs);
}

static void rg_rmr_write(CPUARMState *env, const ARMCPRegInfo *ri, uint64_t value)
{
    if (!(value & 2)) {
        return;
    }
    if (!arm_is_secure(env)) {
        /* the register belongs to EL3; only the Secure hand-over state described above may use it */
        qemu_log_mask(LOG_GUEST_ERROR, "rg34xxsp: RMR written from Non-secure state, ignored\n");
        return;
    }
    if (!(value & 1)) {
        qemu_log_mask(LOG_UNIMP, "rg34xxsp: RMR warm reset into AArch32 is not modelled\n");
        return;
    }
    async_run_on_cpu(env_cpu(env), rg_rmr_reset_work, RUN_ON_CPU_NULL);
}

static uint64_t rg_rmr_read(CPUARMState *env, const ARMCPRegInfo *ri)
{
    /* AA64 reads 0 while the core is in AArch32 after a cold reset */
    return 0;
}

static const ARMCPRegInfo rg_rmr_reginfo[] = {
    { .name = "RMR", .state = ARM_CP_STATE_AA32,
      .cp = 15, .opc1 = 0, .crn = 12, .crm = 0, .opc2 = 2,
      .access = PL1_RW, .type = ARM_CP_OVERRIDE | ARM_CP_NO_RAW | ARM_CP_IO,
      .readfn = rg_rmr_read, .writefn = rg_rmr_write },
};

/*
 * CNTFRQ_EL0. On the device the firmware writes 24000000 here (u-boot arch/arm/cpu/armv8/start.S with
 * COUNTER_FREQUENCY, TF-A plat_get_syscnt_freq2() = SUNXI_OSC24M_CLK_IN_HZ) and Linux reads it back.
 * QEMU's counter cannot tick at 24 MHz (see the cntfrq comment in anbernic-rg34xxsp.c), so the machine's
 * counter runs at 25 MHz and, in this mode, the register keeps saying so: writes are ignored. Difference
 * from the device, chosen so that guest time and the device models' time stay in step as with -kernel.
 */
static void rg_cntfrq_write(CPUARMState *env, const ARMCPRegInfo *ri, uint64_t value)
{
}

static void rg_bootrom_realize(DeviceState *dev, Error **errp)
{
    RgBootromState *s = RG_BOOTROM(dev);
    CPUState *cs;

    if (!memory_region_init_ram(&s->sram, OBJECT(s), "rg34xxsp.sram", H616_SRAM_SIZE, errp)) {
        return;
    }
    sysbus_init_mmio(SYS_BUS_DEVICE(dev), &s->sram);
    CPU_FOREACH(cs) {
        ARMCPU *cpu = ARM_CPU(cs);
        /* the CPU's own (per-CPU, heap) register description; only its write hook is replaced */
        ARMCPRegInfo *cntfrq = (ARMCPRegInfo *)get_arm_cp_reginfo(cpu->cp_regs,
                                                                  ENCODE_AA64_CP_REG(3, 3, 14, 0, 0));

        define_arm_cp_regs(cpu, rg_rmr_reginfo);
        if (cntfrq) {
            cntfrq->writefn = rg_cntfrq_write;
        }
    }
}

static void rg_bootrom_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->realize = rg_bootrom_realize;
}

static const TypeInfo rg_bootrom_info = {
    .name = TYPE_RG_BOOTROM,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(RgBootromState),
    .class_init = rg_bootrom_class_init,
};

/* ------------------------------------------------------------------------ */
/* Board side: everything the card-boot mode adds to the machine            */
/* ------------------------------------------------------------------------ */

/*
 * include/hw/arm/rg34xxsp.h. Call after arm_load_kernel(), so that the boot ROM's reset step runs after
 * the CPU reset that arm_load_kernel() registers.
 */
void rg34xxsp_bootchain_create(MachineState *machine)
{
    DriveInfo *di = drive_get(IF_SD, 0, 0);
    DeviceState *dev;

    /*
     * TF-A maps the whole device window (sunxi_mmap.h SUNXI_DEV_BASE/SIZE) and the firmware touches blocks
     * Linux never does. Anything in it without a model reads 0 and is logged (-d unimp) instead of
     * raising an external abort; it sits below the machine's own named unimplemented blocks.
     */
    dev = qdev_new(TYPE_UNIMPLEMENTED_DEVICE);
    qdev_prop_set_string(dev, "name", "h616-dev-window");
    qdev_prop_set_uint64(dev, "size", H616_DEV_SIZE);
    sysbus_realize_and_unref(SYS_BUS_DEVICE(dev), &error_fatal);
    sysbus_mmio_map_overlap(SYS_BUS_DEVICE(dev), 0, H616_DEV_BASE, -2000);

    dev = qdev_new(TYPE_RG_CPUCFG);
    object_property_add_child(OBJECT(machine), "cpucfg", OBJECT(dev));
    sysbus_realize_and_unref(SYS_BUS_DEVICE(dev), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(dev), 0, H616_CPUCFG_BASE);
    sysbus_mmio_map(SYS_BUS_DEVICE(dev), 1, H616_R_CPUCFG_BASE);

    dev = qdev_new(TYPE_RG_DRAMC);
    object_property_add_child(OBJECT(machine), "dramc", OBJECT(dev));
    object_property_set_link(OBJECT(dev), "ram", OBJECT(machine->ram), &error_fatal);
    qdev_prop_set_uint64(dev, "ram-size", machine->ram_size);
    sysbus_realize_and_unref(SYS_BUS_DEVICE(dev), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(dev), 0, H616_DRAM_COM_BASE);
    sysbus_mmio_map(SYS_BUS_DEVICE(dev), 1, H616_DRAM_CTL_BASE);
    sysbus_mmio_map(SYS_BUS_DEVICE(dev), 2, H616_DRAM_PHY_BASE);

    dev = qdev_new(TYPE_RG_BOOTROM);
    object_property_add_child(OBJECT(machine), "bootrom", OBJECT(dev));
    RG_BOOTROM(dev)->blk = di ? blk_by_legacy_dinfo(di) : NULL;
    sysbus_realize_and_unref(SYS_BUS_DEVICE(dev), &error_fatal);
    sysbus_mmio_map_overlap(SYS_BUS_DEVICE(dev), 0, H616_SRAM_BASE, 1);
    qemu_register_reset(rg_bootrom_reset, dev);
}

static void rg_boot_register_types(void)
{
    type_register_static(&rg_cpucfg_info);
    type_register_static(&rg_dramc_info);
    type_register_static(&rg_bootrom_info);
}

type_init(rg_boot_register_types)
