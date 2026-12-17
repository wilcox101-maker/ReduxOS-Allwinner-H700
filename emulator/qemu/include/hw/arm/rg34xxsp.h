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
#include "hw/core/qdev.h"
#include "exec/hwaddr.h"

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
 * rg34xxsp-display.c: translate one bus address of IOMMU master `master` (sun50i-iommu.c page tables).
 * With the IOMMU off or the master bypassed the address comes back unchanged. False: no valid mapping or
 * no permission; the fault is then latched in the IOMMU's registers and its interrupt raised.
 */
bool rg34xxsp_iommu_translate(unsigned master, uint32_t iova, bool write, hwaddr *phys);

/*
 * rg34xxsp-ve.c (+ rg34xxsp-ve-mpeg2.c, the MPEG-2 decoding process)
 *   TYPE_RG_VE       video-codec@1c0e000 (cedrus, H616 variant). sysbus mmio 0 (0x2000). sysbus irq 0 = GIC SPI 93.
 *                    link property "dma-memory" (MemoryRegion): bus memory behind the IOMMU (master 3).
 *                    Reads the main clock unit's VE gate/reset register through rg34xxsp_ccu_peek().
 *                    MPEG-2 slices are decoded for real; H.264, HEVC and VP8 decode triggers end with the
 *                    engine's error status. Read-only QOM properties (test counters, not hardware): see file.
 */
#define TYPE_RG_VE      "rg34xxsp-ve"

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
 * rg34xxsp-crypto.c
 *   TYPE_RG_CE       crypto@1904000 (sun8i-ce, H616 variant). sysbus mmio 0 (0x800). sysbus irq 0 = GIC SPI 91.
 *                    link property "dma-memory" (MemoryRegion): bus memory tasks, keys and data are read from
 *                    and results written to (the DT node has no iommus property).
 *                    Reads the main clock unit's CE gate/reset register through rg34xxsp_ccu_peek().
 *                    QOM properties, read only, counters for a test and not hardware: "tasks", "errors",
 *                    "cipher-tasks", "hash-tasks", "trng-tasks" (uint32), and "unavailable" (string):
 *                    the variant's algorithms this build of QEMU cannot compute, e.g. "des,des3_ede,sha224".
 */
#define TYPE_RG_CE      "rg34xxsp-ce"

/*
 * rg34xxsp-axp717.c
 *   TYPE_RG_AXP717   X-Powers AXP717 PMIC, I2C slave (0x34 on R_I2C).
 *                    gpio out "irq-n" [1]: IRQ pin, 0 = asserted (board connects to the NMI "nmi-n").
 *                    gpio in "power-key" [1]: 1 = pressed.
 *                    gpio out "vbus" [1]: the "vbus" property, 1 = 5 V on the USB-C socket (board connects
 *                                         it to the USB model, which keeps no copy of its own).
 *                    QOM properties (settable at run time, e.g. QMP qom-set): "battery-percent" (uint8,
 *                    default 80), "battery-mv" (uint32, default 3900), "vbus" (bool, default false: on battery).
 *                    "battery-ma" (int32, default 0) moves the gauge over time against "battery-mah".
 *                    gpio out "rail-uv" [18]: a regulator's output in microvolts, 0 = off, in the order of
 *                    Linux axp717_regulators[] (dcdc1 = 0); read-only properties "<rail>-uv", "<rail>-on".
 */
#define TYPE_RG_AXP717  "rg34xxsp-axp717"

/*
 * rg34xxsp-power.c (board parts without registers)
 *   TYPE_RG_TFSLOT     card-detect switch of a TF socket. link property "host" (the SD host whose "sd-bus"
 *                      holds the card). gpio out "cd-n" [1]: 0 = card in (board connects to the cd pad).
 *                      Read-only QOM properties "inserted", "insertions", "removals".
 *   TYPE_RG_OPP_GUARD  alarm for a CPU clock above what the CPU rail's voltage allows by the device tree's
 *                      operating points. gpio in "cpu-khz" [1] (from the clock unit), gpio in "rail-uv" [1]
 *                      (from the PMIC's "rail-uv" line of the CPU rail). Read-only QOM properties: see file.
 *   rg34xxsp_opp_guard_load() reads the table from the device tree blob; returns cpu-supply's node name.
 */
#define TYPE_RG_TFSLOT    "rg34xxsp-tfslot"
#define TYPE_RG_OPP_GUARD "rg34xxsp-opp-guard"
const char *rg34xxsp_opp_guard_load(DeviceState *dev, const char *dtb, uint32_t speed_fuse);
/* rg34xxsp-axp717.c: index of a rail in the PMIC's "rail-uv" lines by regulator node name, or -1 */
int rg34xxsp_axp717_rail(const char *name);

/*
 * rg34xxsp-boot.c (only present when the machine boots the card instead of a -kernel)
 *   TYPE_RG_CPUCFG   CPU configuration block. sysbus mmio 0 = 0x09010000 (0x400), mmio 1 = R_CPUCFG
 *                    0x07000400 (0x400). Sets the cores' "rvbar" property and powers cores 1..3 on and off.
 *   TYPE_RG_DRAMC    DRAM controller. sysbus mmio 0 = COM 0x047fa000 (0x1000), mmio 1 = CTL 0x047fb000
 *                    (0x5000), mmio 2 = PHY 0x04800000 (0x1000). link property "ram" (the DRAM region),
 *                    uint64 property "ram-size".
 *   TYPE_RG_BOOTROM  boot ROM behaviour. sysbus mmio 0 = SRAM A1 + C 0x00020000 (0x38000, RAM).
 *   rg34xxsp_bootchain_create() creates and maps the three and registers the ROM's reset step.
 */
#define TYPE_RG_CPUCFG  "rg34xxsp-cpucfg"
#define TYPE_RG_DRAMC   "rg34xxsp-dramc"
#define TYPE_RG_BOOTROM "rg34xxsp-bootrom"
struct MachineState;
void rg34xxsp_bootchain_create(struct MachineState *machine);

/*
 * rg34xxsp-usb.c
 *   TYPE_RG_USB      phy@5100400 + its pmu0..pmu3 groups + the MUSB controller usb@5100000 (device side).
 *                    sysbus mmio 0 = MUSB 0x05100000 (0x400), mmio 1 = PHY control 0x05100400 (0x24),
 *                    mmio 2..5 = pmu0..pmu3 (0x14 each, inside the EHCI/OHCI pages at +0x800).
 *                    sysbus irq 0 = MUSB "mc" (GIC SPI 25).
 *                    gpio in "vbus" [1]: 5 V on the USB-C socket, from the AXP717's "vbus" line.
 *                    link property "ehci": the EHCI whose root port PHY 0 feeds when routed to the host side.
 *                    QOM properties: "host" (bool, default on, run time: a powered cable leads to a USB host),
 *                    "host-port-always" (bool, default off), "gadget" (string), "bus-resets" and
 *                    "fifo-written" (read only).
 *   TYPE_RG_EHCI     usb@5101000: QEMU's sysbus EHCI, Allwinner offsets, one root port.
 *   rg34xxsp_usb_create() makes those two and the companion sysbus-ohci (usb@5101400), maps them and
 *   wires GIC SPI 25, 26, 27 and the PMIC's "vbus" line; they become /machine/usb-otg, /machine/ehci, /machine/ohci.
 */
#define TYPE_RG_USB     "rg34xxsp-usb"
#define TYPE_RG_EHCI    "rg34xxsp-ehci"
#define RG_USB_NUM_PHYS 4
void rg34xxsp_usb_create(Object *machine, DeviceState *gic, DeviceState *pmic);

/*
 * rg34xxsp-wifi.c
 *   TYPE_RG_WIFI     the Wi-Fi half of the RTL8821CS: an SDIO card on SMHC1's SD bus (its child "sdio" is the
 *                    card object on that bus). No mmio.
 *                    gpio in "vcc" [1]: the vcc-wifi rail (AXP717 "cldo4"); gpio in "reset-n" [1]: PG18.
 *                    The card interrupt is the DAT1 level the SD host samples (no separate line).
 *                    Read-only bool property "powered" (supply on and reset released).
 *                    Read-only uint32 properties for tests: "cmd5-count", "firmware-bytes", "h2c-count",
 *                    "tx-count", "rx-count", "probe-responses". uint8 property "debug".
 *   rg34xxsp_wifi_class_init() adds the machine property "wifi" (bool, default on);
 *   rg34xxsp_wifi_create() creates and wires the chip unless wifi=off.
 */
#define TYPE_RG_WIFI    "rg34xxsp-rtl8821cs"
void rg34xxsp_wifi_class_init(ObjectClass *machine_class);
void rg34xxsp_wifi_create(MachineState *machine, DeviceState *pio, DeviceState *pmic);

/*
 * rg34xxsp-bt.c
 *   TYPE_RG_BT       the Bluetooth half of the RTL8821CS, behind UART1 (/machine/bt). No mmio.
 *                    gpio in "enable" [1], "device-wake" [1]: pad levels of PG19 and PG17, from PIO pad-out.
 *                    gpio out "host-wake" [1]: to PG16 (held low).
 *                    Properties: "boot-ms", "baud-switch-us", "rom-version", "crc" (set before start, e.g.
 *                    -global rg34xxsp-bt.boot-ms=...), "enable-stuck-low" (bool, run time), and read-only
 *                    facts for a test: "link-state", "baud", "uart-baud", "firmware-fragments",
 *                    "firmware-bytes", "firmware-loaded", "firmware-version", "address", "commands",
 *                    "unknown-commands", "lost-rx-bytes", "lost-tx-bytes", "bad-frames", "power-ups".
 *   rg34xxsp-dwuart-ext   UART1's DW APB registers past the 16550 core (/machine/uart1-dw).
 *   rg34xxsp_bt_init()         creates UART1 (16550 core + the above) and, unless the machine has
 *                              bluetooth=off, the chip behind it, wired to the PIO pads.
 *   rg34xxsp_bt_class_props()  adds the machine property "bluetooth" (bool, default on).
 */
#include "hw/core/boards.h"
#include "hw/core/irq.h"
#include "system/memory.h"
void rg34xxsp_bt_init(MachineState *machine, hwaddr uart_base, qemu_irq uart_irq, DeviceState *pio);
void rg34xxsp_bt_class_props(ObjectClass *oc);

/*
 * rg34xxsp-gpu.c
 *   TYPE_RG_GPU      gpu@1800000 (Mali-G31 as panfrost drives it: registers, MMU, job manager; no shader
 *                    execution). sysbus mmio 0 (0x40000). sysbus irq 0 = "job" (GIC SPI 95), 1 = "mmu" (96),
 *                    2 = "gpu" (97). link property "dma-memory" (MemoryRegion): bus memory behind the GPU's
 *                    page tables. Read-only QOM counters for a test: see the file. "hang-jobs" (uint32, run time).
 *   rg34xxsp_gpu_class_props() adds the machine property "gpu" (bool, default off);
 *   rg34xxsp_gpu_create() creates and wires the block as /machine/mali only with gpu=on.
 */
#define TYPE_RG_GPU     "rg34xxsp-gpu"
void rg34xxsp_gpu_class_props(ObjectClass *machine_class);
void rg34xxsp_gpu_create(MachineState *machine, DeviceState *gic);

/*
 * anbernic-rg34xxsp.c
 *   The main clock unit (clock@3001000) register file, for models that must look at a clock setting
 *   (the codec reads PLL_AUDIO to tell the 44.1 kHz family from the 48 kHz family).
 */
uint32_t rg34xxsp_ccu_peek(uint32_t offset);

#endif /* HW_ARM_RG34XXSP_H */
