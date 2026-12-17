/*
 * Anbernic RG34XX-SP (Allwinner H700, an H616 package) machine for ReduxOS testing.
 *
 * Boots the ReduxOS kernel with its own device tree (sun50i-h700-anbernic-rg34xx-sp-redux*.dtb), so the
 * real Allwinner drivers probe against models of the real register blocks:
 *   4x Cortex-A53, GIC-400, generic timer, PSCI (QEMU, SMC conduit, as TF-A on the device)
 *   CCU and R_CCU (sunxi-ng: register file, PLL lock bits follow the enable bits)
 *   timer (sun4i timer, QEMU's allwinner-A10-timer) and watchdog (QEMU's allwinner-wdt-sun6i)
 *   UART0 console and UART1 (Bluetooth half of the RTL8821CS: rg34xxsp-bt.c)
 *   SMHC0 (TF1 boot card), SMHC1 (SDIO, Wi-Fi half of the RTL8821CS: rg34xxsp-wifi.c), SMHC2 (TF2 games card)
 *   R_I2C (mv64xxx-compatible TWI) with the X-Powers AXP717 PMIC at 0x34 and its NMI interrupt
 *   PIO and R_PIO pin controllers with the handheld's keys, lid switch and card-detect pads
 *   system control, SID e-fuses, GPADC (sticks through the analog mux), thermal sensor, RTC, PPU, PWM
 *   DE33 mixer + TCON TOP + LCD TCON0 + IOMMU on a 720x480 QEMU console (rg34xxsp-display.c)
 *   DMA controller and the internal audio codec (rg34xxsp-audio.c)
 *   every other H616 block as an unimplemented device (reads 0, logged with -d unimp)
 *   USB PHY, EHCI/OHCI host port and the MUSB gadget port (rg34xxsp-usb.c), crypto engine (rg34xxsp-crypto.c)
 *   TF2 socket switch and the operating-point guard (rg34xxsp-power.c)
 *   video engine as cedrus drives it: MPEG-2 and H.264 frame pictures decoded (rg34xxsp-ve*.c)
 *   Mali-G31 as panfrost drives it, only with -M rg34xxsp,gpu=on: registers, MMU, job manager and a
 *   renderer for the 2D subset the frontends use (rg34xxsp-gpu*.c)
 * Not modelled: HDMI (no enabled node in the ReduxOS board device tree); HEVC and VP8 decoding.
 * Without -kernel the card in SMHC0 boots as on the device (boot ROM behaviour, the card's SPL, TF-A BL31 with
 * its own PSCI, u-boot): rg34xxsp-boot.c. With -kernel the kernel is started directly and QEMU answers PSCI.
 * Memory map and IRQs: Linux arch/arm64/boot/dts/allwinner/sun50i-h616.dtsi at 97d73c8 (the ReduxOS pin)
 * and the ReduxOS board device tree. Desk work: nothing here was compared with the device on a bench.
 *
 * Copyright (c) 2026 The ReduxOS project
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "qemu/error-report.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/units.h"
#include "hw/core/qdev.h"
#include "hw/core/sysbus.h"
#include "hw/core/boards.h"
#include "hw/core/qdev-properties.h"
#include "hw/char/serial-mm.h"
#include "hw/misc/unimp.h"
#include "hw/intc/arm_gic.h"
#include "hw/arm/boot.h"
#include "hw/arm/machines-qom.h"
#include "hw/sd/allwinner-sdhost.h"
#include "hw/sd/sd.h"
#include "hw/i2c/allwinner-i2c.h"
#include "hw/i2c/i2c.h"
#include "hw/timer/allwinner-a10-pit.h"
#include "hw/watchdog/allwinner-wdt.h"
#include "hw/core/irq.h"
#include "hw/core/resettable.h"
#include "hw/arm/rg34xxsp.h"
#include "system/block-backend.h"
#include "system/blockdev.h"
#include "system/system.h"
#include "system/address-spaces.h"
#include "target/arm/cpu.h"
#include "migration/vmstate.h"
#include "target/arm/cpu-qom.h"
#include "target/arm/gtimer.h"

#define H616_NUM_CPUS   4
#define H616_GIC_NUM_SPI 256

/* sun50i-h616.dtsi */
#define H616_DE         0x01000000
#define H616_SYSCON     0x03000000
#define H616_CCU        0x03001000
#define H616_DMA        0x03002000
#define H616_SID        0x03006000
#define H616_TIMER      0x03009000
#define H616_WDT        0x030090a0
#define H616_PWM        0x0300a000
#define H616_PIO        0x0300b000
#define H616_GIC_DIST   0x03021000
#define H616_GIC_CPU    0x03022000
#define H616_GIC_HYP    0x03024000
#define H616_GIC_VCPU   0x03026000
#define H616_IOMMU      0x030f0000
#define H616_SMHC0      0x04020000
#define H616_SMHC1      0x04021000
#define H616_SMHC2      0x04022000
#define H616_UART0      0x05000000
#define H616_UART1      0x05000400
#define H616_GPADC      0x05070000
#define H616_THS        0x05070400
#define H616_CODEC      0x05096000
#define H616_TCON_TOP   0x06510000
#define H616_TCON_LCD0  0x06511000
#define H616_RTC        0x07000000
#define H616_R_CCU      0x07010000
#define H616_R_CCU_SIZE 0x210
#define H616_PPU        0x07010250
#define H616_NMI        0x07010320
#define H616_R_PIO      0x07022000
#define H616_R_I2C      0x07081400
#define H616_SDRAM      0x40000000

/* GIC SPI numbers, same file */
#define H616_SPI_UART0  0
#define H616_SPI_UART1  1
#define H616_SPI_GPADC  18
#define H616_SPI_THS    19
#define H616_SPI_SMHC0  35
#define H616_SPI_SMHC1  36
#define H616_SPI_SMHC2  37
#define H616_SPI_DMA    42
#define H616_SPI_TIMER0 48
#define H616_SPI_TIMER1 49
#define H616_SPI_IOMMU  61
#define H616_SPI_TCON0  64
#define H616_SPI_NMI    103
#define H616_SPI_RTC    104
#define H616_SPI_R_I2C  105

/* PPIs: arm,armv8-timer node of sun50i-h616.dtsi (13 secure, 14 phys, 11 virt, 10 hyp), GIC maintenance 9 */
#define PPI_SECTIMER  13
#define PPI_PHYSTIMER 14
#define PPI_VIRTTIMER 11
#define PPI_HYPTIMER  10
#define PPI_MAINT      9

static const struct {
    const char *name;
    hwaddr base;
    hwaddr size;
} h616_unimplemented[] = {
    /*
     * Background only: create_unimplemented_device() maps at priority -1000, so every modelled block
     * below sits on top of these and only the gaps and the blocks without a model land here.
     */
    { "sram-a2",      0x00028000, 0x00020000 },
    { "gpu",          0x01800000, 0x00040000 },
    { "crypto",       0x01904000, 0x00000800 },
    { "video-engine", 0x01c0e000, 0x00002000 },
    { "hstimer",      0x03005000, 0x00001000 },
    { "nand",         0x04011000, 0x00001000 },
    { "uart",         0x05000000, 0x00002000 },   /* DW APB registers past the 16550 core read 0 */
    { "twi",          0x05002000, 0x00001400 },
    { "spi",          0x05010000, 0x00002000 },
    { "emac",         0x05020000, 0x00010000 },
    { "lradc",        0x05070800, 0x00000400 },
    { "spdif",        0x05093000, 0x00000400 },
    { "codec-tail",   0x05096400, 0x00000c00 },
    { "usb0",         0x05100000, 0x00001000 },
    { "usb1",         0x05101000, 0x00001000 },
    { "usb2",         0x05200000, 0x00001000 },
    { "usb3",         0x05310000, 0x00002000 },
    { "tcon",         0x06500000, 0x00010000 },
    { "r-prcm",       0x07010000, 0x00001000 },   /* around R_CCU, PPU and NMI */
    { "ir",           0x07040000, 0x00000400 },
    { "r-twi-pad",    0x07081000, 0x00000400 },
    { "r-rsb",        0x07083000, 0x00000400 },
};

/* ---- sunxi-ng clock unit: a register file whose PLL lock bits follow the enable bits ---- */

#define TYPE_RG_CCU "rg34xxsp-ccu"
OBJECT_DECLARE_SIMPLE_TYPE(RgCcuState, RG_CCU)

struct RgCcuState {
    SysBusDevice parent_obj;
    MemoryRegion iomem;
    uint32_t size;
    uint32_t pll_end;          /* PLL registers: 0 .. pll_end, enable bit 31, lock bit 28 */
    uint32_t *regs;
    qemu_irq cpu_khz;          /* main unit only: the CPU clock in kHz whenever it may have changed */
};

/*
 * The CPU clock as sunxi-ng reads it back (drivers/clk/sunxi-ng/ccu-sun50i-h616.c): "cpux" is a mux at
 * 0x500 bits 26:24 over osc24M, osc32k, iosc, pll-cpux, pll-periph0 (cpux_parents[]); pll-cpux at 0x000 is
 * a ccu_mult, 24 MHz * (N + 1) with N in bits 15:8 (ccu_mult_recalc_rate()); pll-periph0 at 0x020 is
 * 24 MHz * (N + 1) / (M + 1) / (P + 1) / 2 with M bit 1 and P bit 0 (ccu_nkmp, fixed_post_div 2). The
 * mux sits on pll-periph0 while pll-cpux changes rate (sun50i_h616_cpu_nb). A PLL whose enable bit 31 is
 * clear gives 0. iosc is taken as its nominal 16 MHz (drivers/clk/sunxi-ng/ccu-sun6i-rtc.c IOSC_ACCURACY
 * comment); nothing here depends on it. Dividers the driver does not use are not applied.
 */
static uint32_t rg_ccu_cpu_khz(RgCcuState *s)
{
    uint32_t pll = s->regs[0x000 / 4], periph = s->regs[0x020 / 4];

    switch (extract32(s->regs[0x500 / 4], 24, 3)) {
    case 0:
        return 24000;
    case 1:
        return 32;
    case 2:
        return 16000;
    case 3:
        return pll & BIT(31) ? 24000 * (extract32(pll, 8, 8) + 1) : 0;
    case 4:
        return periph & BIT(31) ? 24000 * (extract32(periph, 8, 8) + 1) /
               (extract32(periph, 1, 1) + 1) / (extract32(periph, 0, 1) + 1) / 2 : 0;
    default:
        return 0;
    }
}

static uint64_t rg_ccu_read(void *opaque, hwaddr offset, unsigned size)
{
    RgCcuState *s = opaque;
    uint32_t v = s->regs[offset / 4];

    /* sunxi-ng ccu_helper_wait_for_lock() polls bit 28 once a PLL is enabled (bit 31) */
    if (offset < s->pll_end && (v & BIT(31))) {
        v |= BIT(28);
    }
    return v;
}

static void rg_ccu_write(void *opaque, hwaddr offset, uint64_t val, unsigned size)
{
    RgCcuState *s = opaque;
    s->regs[offset / 4] = val;
    if (s->pll_end && (offset == 0x000 || offset == 0x020 || offset == 0x500)) {
        qemu_set_irq(s->cpu_khz, rg_ccu_cpu_khz(s));
    }
}

/*
 * Reset: every register 0. Model choice, and the state the machine has always started in: the hardware's
 * reset values are not needed by the driver, which programs what it uses. Without this a reboot would keep
 * the first boot's clock tree.
 */
static void rg_ccu_reset_hold(Object *obj, ResetType type)
{
    RgCcuState *s = RG_CCU(obj);

    memset(s->regs, 0, s->size);
    if (s->pll_end) {
        qemu_set_irq(s->cpu_khz, rg_ccu_cpu_khz(s));
    }
}

static const MemoryRegionOps rg_ccu_ops = {
    .read = rg_ccu_read,
    .write = rg_ccu_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
    .impl.min_access_size = 4,
};

static void rg_ccu_realize(DeviceState *dev, Error **errp)
{
    RgCcuState *s = RG_CCU(dev);
    s->regs = g_new0(uint32_t, s->size / 4);
    memory_region_init_io(&s->iomem, OBJECT(s), &rg_ccu_ops, s, TYPE_RG_CCU, s->size);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->iomem);
    qdev_init_gpio_out_named(dev, &s->cpu_khz, "cpu-khz", 1);
}

static const Property rg_ccu_props[] = {
    DEFINE_PROP_UINT32("size", RgCcuState, size, 0x1000),
    DEFINE_PROP_UINT32("pll-end", RgCcuState, pll_end, 0x100),
};

static void rg_ccu_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    dc->realize = rg_ccu_realize;
    device_class_set_props(dc, rg_ccu_props);
    RESETTABLE_CLASS(klass)->phases.hold = rg_ccu_reset_hold;
}

static RgCcuState *rg_main_ccu;

/* include/hw/arm/rg34xxsp.h: the raw value last written to a main CCU register */
uint32_t rg34xxsp_ccu_peek(uint32_t offset)
{
    if (!rg_main_ccu || offset >= rg_main_ccu->size) {
        return 0;
    }
    return rg_main_ccu->regs[offset / 4];
}

static const TypeInfo rg_ccu_info = {
    .name = TYPE_RG_CCU,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(RgCcuState),
    .class_init = rg_ccu_class_init,
};

/* ---- the machine ---- */

/* EINT banks PA, PC, PD, PE, PF, PG, PH, PI: pinctrl@300b000 interrupts in sun50i-h616.dtsi */
static const int pio_eint_spi[] = { 51, 52, 53, 43, 54, 55, 56, 57 };

/* Pads with a key or switch on them: gpio-keys-gamepad, gpio-keys-volume, gpio-keys-lid in the board DT */
static const int key_pads[] = {
    RG_PIN(RG_PA, 0), RG_PIN(RG_PA, 1), RG_PIN(RG_PA, 2), RG_PIN(RG_PA, 3), RG_PIN(RG_PA, 4),
    RG_PIN(RG_PA, 5), RG_PIN(RG_PA, 6), RG_PIN(RG_PA, 7), RG_PIN(RG_PA, 8), RG_PIN(RG_PA, 9),
    RG_PIN(RG_PA, 10), RG_PIN(RG_PA, 11), RG_PIN(RG_PA, 12),
    RG_PIN(RG_PE, 0), RG_PIN(RG_PE, 1), RG_PIN(RG_PE, 2), RG_PIN(RG_PE, 3),
    RG_PIN(RG_PE, 7), RG_PIN(RG_PE, 8), RG_PIN(RG_PE, 9),
    RG_PIN(RG_PI, 3),           /* headphone jack switch: codec hp-det-gpios */
};

/*
 * A sysbus device with one register block and at most one interrupt. It becomes /machine/<name>, so its
 * run-time properties have a stable path for qom-set.
 */
static DeviceState *rg_sysbus(MachineState *machine, const char *name, const char *type, hwaddr base,
                              qemu_irq irq)
{
    DeviceState *dev = qdev_new(type);

    object_property_add_child(OBJECT(machine), name, OBJECT(dev));
    sysbus_realize_and_unref(SYS_BUS_DEVICE(dev), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(dev), 0, base);
    if (irq) {
        sysbus_connect_irq(SYS_BUS_DEVICE(dev), 0, irq);
    }
    return dev;
}

/*
 * An SD/MMC host. slot >= 0: a card slot fed by -drive if=sd,index=<slot>; returns true when that drive
 * holds a card image, which is what the slot's card-detect switch reports.
 * hotplug (TF2): the socket always gets a card device, on an empty drive when the command
 * line gave none, so that a card image can be put in and taken out while the machine runs (QMP
 * blockdev-change-medium / eject; the drive of index 1 is "sd10"; hw/sd/sd.c sd_cardchange() tells the host). The
 * host is returned in *host for the socket's card-detect switch (rg34xxsp-power.c).
 */
static bool rg_sdhost(const char *type, hwaddr base, qemu_irq irq, int slot, DeviceState **host)
{
    DeviceState *dev = qdev_new(type);
    DriveInfo *di = slot >= 0 ? drive_get(IF_SD, slot, 0) : NULL;
    BlockBackend *blk;

    if (host) {
        *host = dev;
        if (!di) {
            /* as system/vl.c default_drive() does for the machine's first card */
            di = drive_new(drive_add(IF_SD, slot, NULL, ""), IF_SD, &error_fatal);
        }
    }
    blk = di ? blk_by_legacy_dinfo(di) : NULL;

    object_property_set_link(OBJECT(dev), "dma-memory", OBJECT(get_system_memory()), &error_fatal);
    sysbus_realize_and_unref(SYS_BUS_DEVICE(dev), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(dev), 0, base);
    sysbus_connect_irq(SYS_BUS_DEVICE(dev), 0, irq);
    if (!blk || (!host && !blk_is_inserted(blk))) {
        return false;
    }
    DeviceState *card = qdev_new(TYPE_SD_CARD);
    qdev_prop_set_drive_err(card, "drive", blk, &error_fatal);
    qdev_realize_and_unref(card, qdev_get_child_bus(dev, "sd-bus"), &error_fatal);
    return blk_is_inserted(blk);
}

/* Tie a pad to a fixed level (the PIO model keeps outside-world levels across reset) */
static void rg_pad(DeviceState *pio, int pin, int level)
{
    qemu_set_irq(qdev_get_gpio_in_named(pio, "pad-in", pin), level);
}

static struct arm_boot_info rg_binfo;

static void rg34xxsp_init(MachineState *machine)
{
    ARMCPU *cpus[H616_NUM_CPUS];
    DeviceState *gic, *dev, *pio, *nmi, *input, *pmic, *pwm, *codec, *ccu, *sid, *smhc2;
    bool tf1;
    /* Without -kernel the card boots as on the device: SPL, TF-A BL31, u-boot (rg34xxsp-boot.c) */
    bool card_boot = !machine->kernel_filename;
    unsigned i;

    if (machine->firmware) {
        error_report("rg34xxsp: -bios is not used; without -kernel the card's own SPL is started");
        exit(1);
    }

    for (i = 0; i < H616_NUM_CPUS; i++) {
        Object *cpu = object_new(machine->cpu_type);
        object_property_add_child(OBJECT(machine), "cpu[*]", cpu);
        qdev_prop_set_uint32(DEVICE(cpu), "mp-affinity", i);
        qdev_prop_set_bit(DEVICE(cpu), "start-powered-off", i > 0);
        qdev_prop_set_bit(DEVICE(cpu), "has_el3", true);
        qdev_prop_set_bit(DEVICE(cpu), "has_el2", true);
        /*
         * The device's generic timer counts osc24M (CNTFRQ 24 MHz). QEMU gives the counter a whole number
         * of nanoseconds per tick (target/arm/cpu.c gt_cntfrq_period_ns()), so 24 MHz would tick every
         * 41 ns and guest time would run 1.6 % ahead of every device timer (sound, vblank, RTC).
         * 25 MHz is the nearest rate with an exact period; Linux reads the rate from CNTFRQ.
         */
        qdev_prop_set_uint64(DEVICE(cpu), "cntfrq", 25000000);
        qdev_realize(DEVICE(cpu), NULL, &error_fatal);
        object_unref(cpu);
        cpus[i] = ARM_CPU(cpu);
    }

    gic = qdev_new(TYPE_ARM_GIC);
    qdev_prop_set_uint32(gic, "num-irq", H616_GIC_NUM_SPI + GIC_INTERNAL);
    qdev_prop_set_uint32(gic, "revision", 2);
    qdev_prop_set_uint32(gic, "num-cpu", H616_NUM_CPUS);
    qdev_prop_set_bit(gic, "has-security-extensions", card_boot);
    qdev_prop_set_bit(gic, "has-virtualization-extensions", true);
    sysbus_realize_and_unref(SYS_BUS_DEVICE(gic), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(gic), 0, H616_GIC_DIST);
    sysbus_mmio_map(SYS_BUS_DEVICE(gic), 1, H616_GIC_CPU);
    sysbus_mmio_map(SYS_BUS_DEVICE(gic), 2, H616_GIC_HYP);
    sysbus_mmio_map(SYS_BUS_DEVICE(gic), 3, H616_GIC_VCPU);

    for (i = 0; i < H616_NUM_CPUS; i++) {
        DeviceState *cpudev = DEVICE(cpus[i]);
        int ppibase = H616_GIC_NUM_SPI + i * GIC_INTERNAL + GIC_NR_SGIS;
        const int timer_irq[] = {
            [GTIMER_PHYS] = PPI_PHYSTIMER, [GTIMER_VIRT] = PPI_VIRTTIMER,
            [GTIMER_HYP] = PPI_HYPTIMER, [GTIMER_SEC] = PPI_SECTIMER,
        };
        for (int t = 0; t < ARRAY_SIZE(timer_irq); t++) {
            qdev_connect_gpio_out(cpudev, t, qdev_get_gpio_in(gic, ppibase + timer_irq[t]));
        }
        sysbus_connect_irq(SYS_BUS_DEVICE(gic), i, qdev_get_gpio_in(cpudev, ARM_CPU_IRQ));
        sysbus_connect_irq(SYS_BUS_DEVICE(gic), i + H616_NUM_CPUS, qdev_get_gpio_in(cpudev, ARM_CPU_FIQ));
        sysbus_connect_irq(SYS_BUS_DEVICE(gic), i + 2 * H616_NUM_CPUS, qdev_get_gpio_in(cpudev, ARM_CPU_VIRQ));
        sysbus_connect_irq(SYS_BUS_DEVICE(gic), i + 3 * H616_NUM_CPUS, qdev_get_gpio_in(cpudev, ARM_CPU_VFIQ));
        sysbus_connect_irq(SYS_BUS_DEVICE(gic), i + 4 * H616_NUM_CPUS,
                           qdev_get_gpio_in(gic, ppibase + PPI_MAINT));
    }

    /* Blocks without a model, and the gaps around the modelled ones: reads 0, writes logged (-d unimp) */
    for (i = 0; i < ARRAY_SIZE(h616_unimplemented); i++) {
        create_unimplemented_device(h616_unimplemented[i].name, h616_unimplemented[i].base,
                                    h616_unimplemented[i].size);
    }

    /* Clock units */
    dev = qdev_new(TYPE_RG_CCU);
    qdev_prop_set_uint32(dev, "size", 0x1000);
    qdev_prop_set_uint32(dev, "pll-end", 0x100);
    sysbus_realize_and_unref(SYS_BUS_DEVICE(dev), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(dev), 0, H616_CCU);
    rg_main_ccu = RG_CCU(dev);
    ccu = dev;
    dev = qdev_new(TYPE_RG_CCU);
    qdev_prop_set_uint32(dev, "size", H616_R_CCU_SIZE);
    qdev_prop_set_uint32(dev, "pll-end", 0);
    sysbus_realize_and_unref(SYS_BUS_DEVICE(dev), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(dev), 0, H616_R_CCU);

    /*
     * Timer: Linux drivers/clocksource/timer-sun4i.c (sun8i-a23-timer) runs timer 0 as the clock event and
     * timer 1 as the clock source, both from osc24M (clock source 1). QEMU's A10 timer has that layout.
     * The watchdog (sun6i-a31-wdt layout) sits inside the same page at +0xa0.
     */
    dev = qdev_new(TYPE_AW_A10_PIT);
    qdev_prop_set_uint32(dev, "clk0-freq", 32768);
    qdev_prop_set_uint32(dev, "clk1-freq", 24000000);
    sysbus_realize_and_unref(SYS_BUS_DEVICE(dev), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(dev), 0, H616_TIMER);
    sysbus_connect_irq(SYS_BUS_DEVICE(dev), 0, qdev_get_gpio_in(gic, H616_SPI_TIMER0));
    sysbus_connect_irq(SYS_BUS_DEVICE(dev), 1, qdev_get_gpio_in(gic, H616_SPI_TIMER1));
    dev = qdev_new(TYPE_AW_WDT_SUN6I);
    sysbus_realize_and_unref(SYS_BUS_DEVICE(dev), &error_fatal);
    sysbus_mmio_map_overlap(SYS_BUS_DEVICE(dev), 0, H616_WDT, 1);

    /* System control, e-fuses, RTC, power domains */
    rg_sysbus(machine, "syscon", TYPE_RG_SYSCON, H616_SYSCON, NULL);
    sid = rg_sysbus(machine, "sid", TYPE_RG_SID, H616_SID, NULL);
    rg_sysbus(machine, "rtc", TYPE_RG_RTC, H616_RTC, qdev_get_gpio_in(gic, H616_SPI_RTC));
    rg_sysbus(machine, "ppu", TYPE_RG_PPU, H616_PPU, NULL);

    /* UART0: the console (PH0/PH1). UART1: the Bluetooth half of the RTL8821CS (rg34xxsp-bt.c). */
    serial_mm_init(get_system_memory(), H616_UART0, 2, qdev_get_gpio_in(gic, H616_SPI_UART0),
                   115200, serial_hd(0), DEVICE_LITTLE_ENDIAN);

    /* Pin controllers, the PMIC interrupt input, and the handheld's controls */
    pio = qdev_new(TYPE_RG_PIO);
    object_property_add_child(OBJECT(machine), "pio", OBJECT(pio));
    sysbus_realize_and_unref(SYS_BUS_DEVICE(pio), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(pio), 0, H616_PIO);
    for (i = 0; i < ARRAY_SIZE(pio_eint_spi); i++) {
        sysbus_connect_irq(SYS_BUS_DEVICE(pio), i, qdev_get_gpio_in(gic, pio_eint_spi[i]));
    }
    rg_sysbus(machine, "r-pio", TYPE_RG_R_PIO, H616_R_PIO, NULL);
    rg34xxsp_bt_init(machine, H616_UART1, qdev_get_gpio_in(gic, H616_SPI_UART1), pio);  /* UART1 + RTL8821CS BT */
    nmi = rg_sysbus(machine, "nmi", TYPE_RG_NMI, H616_NMI, qdev_get_gpio_in(gic, H616_SPI_NMI));
    input = qdev_new(TYPE_RG_INPUT);
    object_property_add_child(OBJECT(machine), "controls", OBJECT(input));
    sysbus_realize_and_unref(SYS_BUS_DEVICE(input), &error_fatal);
    for (i = 0; i < ARRAY_SIZE(key_pads); i++) {
        qdev_connect_gpio_out_named(input, "key", key_pads[i],
                                    qdev_get_gpio_in_named(pio, "pad-in", key_pads[i]));
    }

    /* SMHC0: TF1, the boot card. SMHC1: SDIO to the Wi-Fi chip (empty bus). SMHC2: TF2, the games card. */
    tf1 = rg_sdhost(TYPE_AW_SDHOST_SUN50I_H616, H616_SMHC0, qdev_get_gpio_in(gic, H616_SPI_SMHC0), 0, NULL);
    rg_sdhost(TYPE_AW_SDHOST_SUN50I_H616, H616_SMHC1, qdev_get_gpio_in(gic, H616_SPI_SMHC1), -1, NULL);
    rg_sdhost(TYPE_AW_SDHOST_SUN50I_H616_EMMC, H616_SMHC2, qdev_get_gpio_in(gic, H616_SPI_SMHC2), 1, &smhc2);

    /*
     * Pads the board ties to something other than a key (ReduxOS board device tree):
     * PF6 TF1 card detect and PE22 TF2 card detect, low = card in; PG15 Wi-Fi interrupt line, idle high.
     * TF2's switch follows the card in SMHC2's socket while the machine runs (/machine/tf2).
     * PI3, the headphone jack switch, is one of the controls above ("headphones").
     * PE6 panel ID strap, low = the original panel, the one the display model is (ReduxOS u-boot patch
     * 0001 reads it to choose the device tree; Linux does not use the pad).
     */
    rg_pad(pio, RG_PIN(RG_PF, 6), !tf1);
    rg_pad(pio, RG_PIN(RG_PG, 15), 1);
    dev = qdev_new(TYPE_RG_TFSLOT);
    object_property_add_child(OBJECT(machine), "tf2", OBJECT(dev));
    object_property_set_link(OBJECT(dev), "host", OBJECT(smhc2), &error_fatal);
    sysbus_realize_and_unref(SYS_BUS_DEVICE(dev), &error_fatal);
    qdev_connect_gpio_out_named(dev, "cd-n", 0, qdev_get_gpio_in_named(pio, "pad-in", RG_PIN(RG_PE, 22)));
    rg_pad(pio, RG_PIN(RG_PE, 6), 0);

    /* R_I2C + AXP717; its IRQ pin is the SoC's NMI pad, its PWRON pin the power key */
    dev = qdev_new(TYPE_AW_I2C_SUN6I);
    sysbus_realize_and_unref(SYS_BUS_DEVICE(dev), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(dev), 0, H616_R_I2C);
    sysbus_connect_irq(SYS_BUS_DEVICE(dev), 0, qdev_get_gpio_in(gic, H616_SPI_R_I2C));
    pmic = DEVICE(i2c_slave_new(TYPE_RG_AXP717, 0x34));
    object_property_add_child(OBJECT(machine), "pmic", OBJECT(pmic));
    i2c_slave_realize_and_unref(I2C_SLAVE(pmic), (I2CBus *)qdev_get_child_bus(dev, "i2c"), &error_fatal);
    qdev_connect_gpio_out_named(pmic, "irq-n", 0, qdev_get_gpio_in_named(nmi, "nmi-n", 0));
    qdev_connect_gpio_out_named(input, "power-key", 0, qdev_get_gpio_in_named(pmic, "power-key", 0));
    /* USB: PHY, MUSB, EHCI0 + OHCI0 (rg34xxsp-usb.c); "usb0"/"usb1" above stay as the background */
    rg34xxsp_usb_create(OBJECT(machine), gic, pmic);

    /*
     * Operating-point guard: the CPU clock from the clock unit against the CPU rail from the PMIC, by the
     * operating points of the device tree being booted (table, speed bin and rail are read from it).
     */
    dev = qdev_new(TYPE_RG_OPP_GUARD);
    object_property_add_child(OBJECT(machine), "opp-guard", OBJECT(dev));
    sysbus_realize_and_unref(SYS_BUS_DEVICE(dev), &error_fatal);
    i = rg34xxsp_axp717_rail(rg34xxsp_opp_guard_load(dev, machine->dtb,
            object_property_get_uint(OBJECT(sid), "speed-fuse", &error_fatal)));
    if ((int)i >= 0) {
        qdev_connect_gpio_out_named(ccu, "cpu-khz", 0, qdev_get_gpio_in_named(dev, "cpu-khz", 0));
        qdev_connect_gpio_out_named(pmic, "rail-uv", i, qdev_get_gpio_in_named(dev, "rail-uv", 0));
    }

    /* RTL8821CS Wi-Fi on SMHC1, powered by the PMIC's cldo4 and reset by PG18 (-M rg34xxsp,wifi=off: none) */
    rg34xxsp_wifi_create(machine, pio, pmic);

    /* GPADC: both sticks through the analog mux that PI1/PI2 select. Thermal sensor. */
    dev = rg_sysbus(machine, "gpadc", TYPE_RG_GPADC, H616_GPADC, qdev_get_gpio_in(gic, H616_SPI_GPADC));
    qdev_connect_gpio_out_named(pio, "pad-out", RG_PIN(RG_PI, 1), qdev_get_gpio_in_named(dev, "mux", 0));
    qdev_connect_gpio_out_named(pio, "pad-out", RG_PIN(RG_PI, 2), qdev_get_gpio_in_named(dev, "mux", 1));
    for (i = 0; i < 4; i++) {
        qdev_connect_gpio_out_named(input, "axis", i, qdev_get_gpio_in_named(dev, "axis", i));
    }
    rg_sysbus(machine, "thermal", TYPE_RG_THS, H616_THS, qdev_get_gpio_in(gic, H616_SPI_THS));

    /* Display: DE33 mixer, TCON TOP, LCD TCON0 and the IOMMU, with the backlight from PWM channel 0 */
    dev = qdev_new(TYPE_RG_DISPLAY);
    object_property_add_child(OBJECT(machine), "display", OBJECT(dev));
    object_property_set_link(OBJECT(dev), "dma-memory", OBJECT(get_system_memory()), &error_fatal);
    sysbus_realize_and_unref(SYS_BUS_DEVICE(dev), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(dev), 0, H616_DE);
    sysbus_mmio_map(SYS_BUS_DEVICE(dev), 1, H616_TCON_TOP);
    sysbus_mmio_map(SYS_BUS_DEVICE(dev), 2, H616_TCON_LCD0);
    sysbus_mmio_map(SYS_BUS_DEVICE(dev), 3, H616_IOMMU);
    sysbus_connect_irq(SYS_BUS_DEVICE(dev), 0, qdev_get_gpio_in(gic, H616_SPI_TCON0));
    sysbus_connect_irq(SYS_BUS_DEVICE(dev), 1, qdev_get_gpio_in(gic, H616_SPI_IOMMU));
    pwm = rg_sysbus(machine, "pwm", TYPE_RG_PWM, H616_PWM, NULL);
    qdev_connect_gpio_out_named(pwm, "backlight", 0, qdev_get_gpio_in_named(dev, "backlight", 0));

    /* Audio: the internal codec fed by the DMA controller; PI5 enables the speaker amplifier */
    codec = qdev_new(TYPE_RG_CODEC);
    object_property_add_child(OBJECT(machine), "codec", OBJECT(codec));
    if (machine->audiodev) {
        qdev_prop_set_string(codec, "audiodev", machine->audiodev);
    }
    sysbus_realize_and_unref(SYS_BUS_DEVICE(codec), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(codec), 0, H616_CODEC);
    qdev_connect_gpio_out_named(pio, "pad-out", RG_PIN(RG_PI, 5), qdev_get_gpio_in_named(codec, "amp", 0));
    dev = qdev_new(TYPE_RG_DMA);
    object_property_add_child(OBJECT(machine), "dma", OBJECT(dev));
    object_property_set_link(OBJECT(dev), "dma-memory", OBJECT(get_system_memory()), &error_fatal);
    object_property_set_link(OBJECT(dev), "codec", OBJECT(codec), &error_fatal);
    sysbus_realize_and_unref(SYS_BUS_DEVICE(dev), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(dev), 0, H616_DMA);
    sysbus_connect_irq(SYS_BUS_DEVICE(dev), 0, qdev_get_gpio_in(gic, H616_SPI_DMA));

    /* Crypto engine: sun50i-h616.dtsi crypto@1904000, GIC SPI 91. It sits on top of the "crypto" background region. */
    dev = qdev_new(TYPE_RG_CE);
    object_property_add_child(OBJECT(machine), "crypto", OBJECT(dev));
    object_property_set_link(OBJECT(dev), "dma-memory", OBJECT(get_system_memory()), &error_fatal);
    sysbus_realize_and_unref(SYS_BUS_DEVICE(dev), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(dev), 0, 0x01904000);
    sysbus_connect_irq(SYS_BUS_DEVICE(dev), 0, qdev_get_gpio_in(gic, 91));
    rg34xxsp_gpu_create(machine, gic);   /* Mali-G31, only with -M rg34xxsp,gpu=on (rg34xxsp-gpu.c) */

    /* Video engine: sun50i-h616.dtsi video-codec@1c0e000, GIC SPI 93, on top of the "video-engine" background region. */
    dev = qdev_new(TYPE_RG_VE);
    object_property_add_child(OBJECT(machine), "video-engine", OBJECT(dev));
    object_property_set_link(OBJECT(dev), "dma-memory", OBJECT(get_system_memory()), &error_fatal);
    sysbus_realize_and_unref(SYS_BUS_DEVICE(dev), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(dev), 0, 0x01c0e000);
    sysbus_connect_irq(SYS_BUS_DEVICE(dev), 0, qdev_get_gpio_in(gic, 93));

    memory_region_add_subregion(get_system_memory(), H616_SDRAM, machine->ram);

    rg_binfo.loader_start = H616_SDRAM;
    rg_binfo.ram_size = machine->ram_size;
    rg_binfo.psci_conduit = card_boot ? QEMU_PSCI_CONDUIT_DISABLED : QEMU_PSCI_CONDUIT_SMC;
    arm_load_kernel(cpus[0], machine, &rg_binfo);
    if (card_boot) {
        rg34xxsp_bootchain_create(machine);
    }
}

static void rg34xxsp_machine_init(MachineClass *mc)
{
    static const char * const valid_cpu_types[] = {
        ARM_CPU_TYPE_NAME("cortex-a53"),
        NULL
    };

    mc->desc = "Anbernic RG34XX-SP (Allwinner H700, Cortex-A53), ReduxOS test model";
    mc->init = rg34xxsp_init;
    mc->block_default_type = IF_SD;
    mc->units_per_default_bus = 1;
    mc->min_cpus = mc->max_cpus = mc->default_cpus = H616_NUM_CPUS;
    mc->default_cpu_type = ARM_CPU_TYPE_NAME("cortex-a53");
    mc->valid_cpu_types = valid_cpu_types;
    mc->default_ram_size = 2 * GiB;
    mc->default_ram_id = "rg34xxsp.ram";
    mc->auto_create_sdcard = true;
    machine_add_audiodev_property(mc);
    rg34xxsp_wifi_class_init(OBJECT_CLASS(mc));
    rg34xxsp_bt_class_props(OBJECT_CLASS(mc));
    rg34xxsp_gpu_class_props(OBJECT_CLASS(mc));
}

DEFINE_MACHINE_AARCH64("rg34xxsp", rg34xxsp_machine_init)

static void rg34xxsp_register_types(void)
{
    type_register_static(&rg_ccu_info);
}

type_init(rg34xxsp_register_types)
