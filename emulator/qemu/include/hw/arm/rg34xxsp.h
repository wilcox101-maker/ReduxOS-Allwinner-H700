/*
 * Anbernic RG34XX-SP (Allwinner H700 / H616 family) machine: shared interface of its device models.
 *
 * Each model lives in its own file under hw/arm/rg34xxsp-*.c and is wired up by hw/arm/anbernic-rg34xxsp.c.
 * Cross-device signals are qdev GPIO lines only (named below), so the models do not call each other.
 * Register behaviour follows what the ReduxOS kernel's drivers do (torvalds/linux 97d73c8 + ReduxOS patches);
 * every model cites the driver file:line it was written from.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_ARM_RG34XXSP_H
#define HW_ARM_RG34XXSP_H

#include "qom/object.h"

/* ---- pin numbering shared by the PIO model, the board and the input device ---- */
/* bank index as Linux pinctrl-sunxi: PA=0 PB=1 PC=2 PD=3 PE=4 PF=5 PG=6 PH=7 PI=8; line = bank * 32 + pin */
#define RG_PIN(bank, pin)   ((bank) * 32 + (pin))
enum { RG_PA, RG_PB, RG_PC, RG_PD, RG_PE, RG_PF, RG_PG, RG_PH, RG_PI, RG_NUM_BANKS };
#define RG_NUM_PINS         (RG_NUM_BANKS * 32)

/*
 * rg34xxsp-pio.c
 *   TYPE_RG_PIO      pinctrl@300b000. sysbus mmio 0 (0x400).
 *                    sysbus irq 0..7 = EINT banks PA, PC, PD, PE, PF, PG, PH, PI (GIC SPI 51,52,53,43,54,55,56,57).
 *                    gpio in  "pad-in"  [RG_NUM_PINS]: level the outside world puts on a pad (0/1).
 *                    gpio out "pad-out" [RG_NUM_PINS]: level the SoC drives, raised whenever an output pin's
 *                                       level or direction changes (level 0/1; -1 is never sent).
 *   TYPE_RG_R_PIO    pinctrl@7022000 (PL0, PL1 only). sysbus mmio 0 (0x400). No irq, no gpio lines.
 *   TYPE_RG_NMI      interrupt-controller@7010320. sysbus mmio 0 (0x0c). sysbus irq 0 = GIC SPI 103.
 *                    gpio in "nmi-n" [1]: the NMI pad, 0 = asserted (AXP717 IRQ, level low).
 *   TYPE_RG_INPUT    host input -> pads (not an SoC block). No mmio.
 *                    gpio out "key" [RG_NUM_PINS]: level for a pad (board connects the used ones to pad-in).
 *                    gpio out "power-key" [1]: 1 = pressed (board connects to the AXP717).
 *                    gpio out "axis" [4]: stick position 0..4095 for left X, left Y, right X, right Y
 *                                         (board connects to the GPADC).
 *                    Takes host keyboard events (QEMU input handler; QMP input-send-event works) and QOM
 *                    properties, and resets every line to the released / idle level.
 */
#define TYPE_RG_PIO     "rg34xxsp-pio"
#define TYPE_RG_R_PIO   "rg34xxsp-r-pio"
#define TYPE_RG_NMI     "rg34xxsp-nmi"
#define TYPE_RG_INPUT   "rg34xxsp-input"

/*
 * rg34xxsp-misc.c
 *   TYPE_RG_SYSCON   syscon@3000000. sysbus mmio 0 (0x1000).
 *   TYPE_RG_SID      efuse@3006000. sysbus mmio 0 (0x1000). uint32 property "speed-fuse" (default 0x6c00).
 *   TYPE_RG_GPADC    adc@5070000. sysbus mmio 0 (0x400). sysbus irq 0 = GIC SPI 18.
 *                    gpio in "mux" [2]: pad levels of PI1 (index 0) and PI2 (index 1), from PIO pad-out.
 *                    gpio in "axis" [4]: stick position 0..4095 (left X, left Y, right X, right Y), as the
 *                                        stick would read before any DT inversion.
 *   TYPE_RG_THS      thermal-sensor@5070400. sysbus mmio 0 (0x400). sysbus irq 0 = GIC SPI 19.
 *                    int32 property "temperature" in millidegrees C (default 45000), all sensors.
 *   TYPE_RG_RTC      rtc@7000000 (H616 linear day counter + its clock registers). sysbus mmio 0 (0x400).
 *                    sysbus irq 0 = GIC SPI 104 (alarm 0).
 *   TYPE_RG_PPU      power-controller@7010250. sysbus mmio 0 (0x10).
 *   TYPE_RG_PWM      pwm@300a000 (backlight on channel 0). sysbus mmio 0 (0x400).
 *                    gpio out "backlight" [1]: duty of channel 0 in 0..255 (0 = off) whenever it changes.
 */
#define TYPE_RG_SYSCON  "rg34xxsp-syscon"
#define TYPE_RG_SID     "rg34xxsp-sid"
#define TYPE_RG_GPADC   "rg34xxsp-gpadc"
#define TYPE_RG_THS     "rg34xxsp-ths"
#define TYPE_RG_RTC     "rg34xxsp-rtc"
#define TYPE_RG_PPU     "rg34xxsp-ppu"
#define TYPE_RG_PWM     "rg34xxsp-pwm"

/*
 * rg34xxsp-display.c
 *   TYPE_RG_DISPLAY  DE33 mixer + TCON TOP + LCD TCON0 + the sun50i IOMMU in front of the mixer, with a QEMU
 *                    graphic console showing what the mixer scans out.
 *                    sysbus mmio 0 = display engine 0x01000000 (0x400000: DE clock unit, top, mixer)
 *                    sysbus mmio 1 = TCON TOP      0x06510000 (0x1000)
 *                    sysbus mmio 2 = LCD TCON0     0x06511000 (0x1000)
 *                    sysbus mmio 3 = IOMMU         0x030f0000 (0x10000)
 *                    sysbus irq 0 = TCON0 (GIC SPI 64), irq 1 = IOMMU (GIC SPI 61).
 *                    link property "dma-memory" (MemoryRegion): bus memory framebuffers are read from.
 *                    gpio in "backlight" [1]: 0..255 from the PWM; 0 blanks the console.
 */
#define TYPE_RG_DISPLAY "rg34xxsp-display"

/*
 * rg34xxsp-audio.c
 *   TYPE_RG_DMA      dma-controller@3002000. sysbus mmio 0 (0x1000). sysbus irq 0 = GIC SPI 42.
 *                    link property "dma-memory" (MemoryRegion). link property "codec" (TYPE_RG_CODEC): where
 *                    DRQ 6 (audio codec TX) data goes; other memory-to-device requests complete at once.
 *   TYPE_RG_CODEC    codec@5096000. sysbus mmio 0 (0x400). audiodev property (DEFINE_AUDIO_PROPERTIES).
 *                    gpio in "amp" [1]: pad level of PI5 (speaker amplifier enable), from PIO pad-out.
 */
#define TYPE_RG_DMA     "rg34xxsp-dma"
#define TYPE_RG_CODEC   "rg34xxsp-codec"

/*
 * rg34xxsp-axp717.c
 *   TYPE_RG_AXP717   X-Powers AXP717 PMIC, I2C slave (0x34 on R_I2C).
 *                    gpio out "irq-n" [1]: IRQ pin, 0 = asserted (board connects to the NMI "nmi-n").
 *                    gpio in "power-key" [1]: 1 = pressed.
 *                    QOM properties (settable at run time, e.g. QMP qom-set): "battery-percent" (uint8,
 *                    default 80), "battery-mv" (uint32, default 3900), "vbus" (bool, default false: on battery).
 */
#define TYPE_RG_AXP717  "rg34xxsp-axp717"

/*
 * anbernic-rg34xxsp.c
 *   The main clock unit (clock@3001000) register file, for models that must look at a clock setting
 *   (the codec reads PLL_AUDIO to tell the 44.1 kHz family from the 48 kHz family).
 */
uint32_t rg34xxsp_ccu_peek(uint32_t offset);

#endif /* HW_ARM_RG34XXSP_H */
