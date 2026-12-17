/*
 * Anbernic RG34XX-SP (Allwinner H700, an H616 package) machine for ReduxOS testing.
 *
 * Boots the ReduxOS kernel with its own device tree (sun50i-h700-anbernic-rg34xx-sp-redux*.dtb), so the
 * real Allwinner drivers probe against models of the real register blocks:
 *   4x Cortex-A53, GIC-400, generic timer, PSCI (QEMU, SMC conduit, as TF-A on the device)
 *   CCU and R_CCU (sunxi-ng: register file, PLL lock bits follow the enable bits)
 *   timer (sun4i timer, QEMU's allwinner-A10-timer) and watchdog (QEMU's allwinner-wdt-sun6i)
 *   UART0 console and UART1 (Bluetooth UART, no chip behind it), 16550 cores of the DW APB UART
 *   SMHC0 (TF1 boot card), SMHC1 (SDIO, no Wi-Fi chip behind it), SMHC2 (TF2 games card)
 *   R_I2C (mv64xxx-compatible TWI) with the X-Powers AXP717 PMIC at 0x34 and its NMI interrupt
 *   PIO and R_PIO pin controllers with the handheld's keys, lid switch and card-detect pads
 *   system control, SID e-fuses, GPADC (sticks through the analog mux), thermal sensor, RTC, PPU, PWM
 *   DE33 mixer + TCON TOP + LCD TCON0 + IOMMU on a 720x480 QEMU console (rg34xxsp-display.c)
 *   DMA controller and the internal audio codec (rg34xxsp-audio.c)
 *   every other H616 block as an unimplemented device (reads 0, logged with -d unimp)
 * Not modelled: Mali GPU, video engine, crypto, USB, the RTL8821CS Wi-Fi/Bluetooth chip, HDMI, boot ROM/SPL.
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
};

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
 */
static bool rg_sdhost(const char *type, hwaddr base, qemu_irq irq, int slot)
{
    DeviceState *dev = qdev_new(type);
    DriveInfo *di = slot >= 0 ? drive_get(IF_SD, slot, 0) : NULL;
    BlockBackend *blk = di ? blk_by_legacy_dinfo(di) : NULL;

    object_property_set_link(OBJECT(dev), "dma-memory", OBJECT(get_system_memory()), &error_fatal);
    sysbus_realize_and_unref(SYS_BUS_DEVICE(dev), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(dev), 0, base);
    sysbus_connect_irq(SYS_BUS_DEVICE(dev), 0, irq);
    if (!blk || !blk_is_inserted(blk)) {
        return false;
    }
    DeviceState *card = qdev_new(TYPE_SD_CARD);
    qdev_prop_set_drive_err(card, "drive", blk, &error_fatal);
    qdev_realize_and_unref(card, qdev_get_child_bus(dev, "sd-bus"), &error_fatal);
    return true;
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
    DeviceState *gic, *dev, *pio, *nmi, *input, *pmic, *pwm, *codec;
    bool tf1, tf2;
    unsigned i;

    if (machine->firmware) {
        error_report("rg34xxsp: boot ROM/SPL boot is not modelled yet; use -kernel with -dtb");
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
    qdev_prop_set_bit(gic, "has-security-extensions", false);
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
    rg_sysbus(machine, "sid", TYPE_RG_SID, H616_SID, NULL);
    rg_sysbus(machine, "rtc", TYPE_RG_RTC, H616_RTC, qdev_get_gpio_in(gic, H616_SPI_RTC));
    rg_sysbus(machine, "ppu", TYPE_RG_PPU, H616_PPU, NULL);

    /* UART0: the console (PH0/PH1). UART1: wired to the Bluetooth half of the RTL8821CS, not modelled. */
    serial_mm_init(get_system_memory(), H616_UART0, 2, qdev_get_gpio_in(gic, H616_SPI_UART0),
                   115200, serial_hd(0), DEVICE_LITTLE_ENDIAN);
    serial_mm_init(get_system_memory(), H616_UART1, 2, qdev_get_gpio_in(gic, H616_SPI_UART1),
                   115200, serial_hd(1), DEVICE_LITTLE_ENDIAN);

    /* Pin controllers, the PMIC interrupt input, and the handheld's controls */
    pio = qdev_new(TYPE_RG_PIO);
    object_property_add_child(OBJECT(machine), "pio", OBJECT(pio));
    sysbus_realize_and_unref(SYS_BUS_DEVICE(pio), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(pio), 0, H616_PIO);
    for (i = 0; i < ARRAY_SIZE(pio_eint_spi); i++) {
        sysbus_connect_irq(SYS_BUS_DEVICE(pio), i, qdev_get_gpio_in(gic, pio_eint_spi[i]));
    }
    rg_sysbus(machine, "r-pio", TYPE_RG_R_PIO, H616_R_PIO, NULL);
    nmi = rg_sysbus(machine, "nmi", TYPE_RG_NMI, H616_NMI, qdev_get_gpio_in(gic, H616_SPI_NMI));
    input = qdev_new(TYPE_RG_INPUT);
    object_property_add_child(OBJECT(machine), "controls", OBJECT(input));
    sysbus_realize_and_unref(SYS_BUS_DEVICE(input), &error_fatal);
    for (i = 0; i < ARRAY_SIZE(key_pads); i++) {
        qdev_connect_gpio_out_named(input, "key", key_pads[i],
                                    qdev_get_gpio_in_named(pio, "pad-in", key_pads[i]));
    }

    /* SMHC0: TF1, the boot card. SMHC1: SDIO to the Wi-Fi chip (empty bus). SMHC2: TF2, the games card. */
    tf1 = rg_sdhost(TYPE_AW_SDHOST_SUN50I_H616, H616_SMHC0, qdev_get_gpio_in(gic, H616_SPI_SMHC0), 0);
    rg_sdhost(TYPE_AW_SDHOST_SUN50I_H616, H616_SMHC1, qdev_get_gpio_in(gic, H616_SPI_SMHC1), -1);
    tf2 = rg_sdhost(TYPE_AW_SDHOST_SUN50I_H616_EMMC, H616_SMHC2, qdev_get_gpio_in(gic, H616_SPI_SMHC2), 1);

    /*
     * Pads the board ties to something other than a key (ReduxOS board device tree):
     * PF6 TF1 card detect and PE22 TF2 card detect, low = card in; PI3 headphone detect, high = plugged;
     * PG15 Wi-Fi interrupt line, idle high.
     */
    rg_pad(pio, RG_PIN(RG_PF, 6), !tf1);
    rg_pad(pio, RG_PIN(RG_PE, 22), !tf2);
    rg_pad(pio, RG_PIN(RG_PI, 3), 0);
    rg_pad(pio, RG_PIN(RG_PG, 15), 1);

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

    memory_region_add_subregion(get_system_memory(), H616_SDRAM, machine->ram);

    rg_binfo.loader_start = H616_SDRAM;
    rg_binfo.ram_size = machine->ram_size;
    rg_binfo.psci_conduit = QEMU_PSCI_CONDUIT_SMC;
    arm_load_kernel(cpus[0], machine, &rg_binfo);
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
}

DEFINE_MACHINE_AARCH64("rg34xxsp", rg34xxsp_machine_init)

static void rg34xxsp_register_types(void)
{
    type_register_static(&rg_ccu_info);
}

type_init(rg34xxsp_register_types)
