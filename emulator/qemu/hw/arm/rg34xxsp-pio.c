/*
 * Anbernic RG34XX-SP (Allwinner H700 / H616) machine: pin controllers, the
 * NMI interrupt controller and the host-input device.
 *
 *   rg34xxsp-pio     pinctrl@300b000 (PA, PC..PI; eight EINT banks)
 *   rg34xxsp-r-pio   pinctrl@7022000 (PL0, PL1)
 *   rg34xxsp-nmi     interrupt-controller@7010320 (AXP717 IRQ -> GIC SPI 103)
 *   rg34xxsp-input   host keyboard and QOM properties -> key pads, the
 *                    AXP717 power key and the two analogue sticks
 *
 * Written from the Linux drivers at torvalds/linux 97d73c8 (cited below as
 * path + function or line) and the ReduxOS board device tree. Desk work:
 * nothing here was checked against real hardware. Behaviour that no open
 * source fixes is marked "inferred".
 *
 * Host input: the key table of rg34xxsp-input.
 *
 * All pads are active low: the line "key"[RG_PIN(bank, pin)] is 1 when the
 * control is idle and 0 while it is pressed (lid: 0 = shut). "power-key" is
 * 1 while pressed. Host keys are named as QMP input-send-event names them
 * (QKeyCode); each control is also a bool QOM property (qom-set at run time).
 *
 *   Control        Pad    Linux event        Host key (QKeyCode)  Property
 *   -------------  -----  -----------------  -------------------  ----------
 *   A (east)       PA0    BTN_EAST           x                    btn-a
 *   B (south)      PA1    BTN_SOUTH          z                    btn-b
 *   Y (west)       PA2    BTN_WEST           a                    btn-y
 *   X (north)      PA3    BTN_NORTH          s                    btn-x
 *   START          PA4    BTN_START          ret                  btn-start
 *   SELECT         PA5    BTN_SELECT         shift_r              btn-select
 *   D-pad up       PA6    BTN_DPAD_UP        up                   dpad-up
 *   R2             PA7    BTN_TR2            2                    btn-r2
 *   D-pad left     PA8    BTN_DPAD_LEFT      left                 dpad-left
 *   D-pad right    PA9    BTN_DPAD_RIGHT     right                dpad-right
 *   L1             PA10   BTN_TL             q                    btn-l1
 *   L2             PA11   BTN_TL2            1                    btn-l2
 *   R1             PA12   BTN_TR             w                    btn-r1
 *   D-pad down     PE0    BTN_DPAD_DOWN      down                 dpad-down
 *   Volume up      PE1    KEY_VOLUMEUP       equal, volumeup      vol-up
 *   Volume down    PE2    KEY_VOLUMEDOWN     minus, volumedown    vol-down
 *   MENU/function  PE3    BTN_MODE           esc                  btn-menu
 *   L3 (stick)     PE8    BTN_THUMBL         3                    btn-l3
 *   R3 (stick)     PE9    BTN_THUMBR         4                    btn-r3
 *   Lid switch     PE7    SW_LID             (none)               lid-closed
 *   Headphone jack PI3    SW_HEADPHONE_INSERT (none)              headphones
 *   Power          AXP717 PWRON ("power-key") p, power            power
 *
 *   Stick axis     Line      Host keys                 ADC value  Property
 *   -------------  --------  ------------------------  ---------  ----------
 *   Left X         axis[0]   f (left)  / h (right)     4095 / 0   left-x
 *   Left Y         axis[1]   t (up)    / g (down)      0 / 4095   left-y
 *   Right X        axis[2]   j (left)  / l (right)     4095 / 0   right-x
 *   Right Y        axis[3]   i (up)    / k (down)      0 / 4095   right-y
 *
 * The axis lines and properties carry the raw ADC value. The board device
 * tree (adc-joystick, abs-range <4096 0> on both X axes) turns a high X
 * value into a low ABS_X / ABS_RX, so on the X axes the left key drives the
 * high end.
 *
 * Face buttons, shoulders, START and SELECT follow the usual emulator
 * keyboard layout (z x a s, q w, Enter, right Shift); L2/R2 sit above L1/R1
 * on the number row and L3/R3 next to them. A stick key pushes its axis to
 * the end of travel; releasing it (or holding both keys of an axis) returns
 * the axis to the centre, 2048. The axis properties are uint, 0..4095.
 *
 * Copyright (c) 2026 The ReduxOS project
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qapi/error.h"
#include "qapi/visitor.h"
#include "hw/core/irq.h"
#include "hw/core/qdev.h"
#include "hw/core/sysbus.h"
#include "hw/core/resettable.h"
#include "migration/vmstate.h"
#include "standard-headers/linux/input-event-codes.h"
#include "ui/input.h"
#include "hw/arm/rg34xxsp.h"

/*
 * PIO and R_PIO: the old sunxi pin controller register layout
 */

#define PIO_MMIO_SIZE       0x400

/* drivers/pinctrl/sunxi/pinctrl-sunxi.h:42-50 (flags 0 = old layout) */
#define PIO_BANK_STRIDE     0x24    /* BANK_MEM_SIZE */
#define PIO_CFG0            0x00    /* MUX_REGS_OFFSET, 4 bits per pin */
#define PIO_CFG3            0x0c
#define PIO_DAT             0x10    /* DATA_REGS_OFFSET, 1 bit per pin */
#define PIO_DRV0            0x14    /* DLEVEL_REGS_OFFSET, 2 bits per pin */
#define PIO_DRV1            0x18
#define PIO_PULL0           0x1c    /* PULL_REGS_OFFSET, 2 bits per pin */
#define PIO_PULL1           0x20

/* drivers/pinctrl/sunxi/pinctrl-sunxi.h:66-82 */
#define PIO_EINT_BASE       0x200   /* IRQ_REGS_OFFSET */
#define PIO_EINT_STRIDE     0x20    /* IRQ_MEM_SIZE */
#define PIO_EINT_CFG0       0x00    /* 4 bits per EINT */
#define PIO_EINT_CFG3       0x0c
#define PIO_EINT_CTL        0x10    /* 1 = enabled */
#define PIO_EINT_STATUS     0x14    /* write 1 to clear */
#define PIO_EINT_DEB        0x18

/* drivers/pinctrl/sunxi/pinctrl-sunxi.h:107-109, H616 bias variant */
#define PIO_POW_MOD_SEL     0x340
#define PIO_POW_MOD_CTL     0x344

/* drivers/pinctrl/sunxi/pinctrl-sunxi.h:94-97 */
#define PIO_MUX_INPUT       0       /* SUN4I_FUNC_INPUT */
#define PIO_MUX_OUTPUT      1       /* SUN4I_FUNC_OUTPUT */
#define PIO_MUX_EINT        6       /* SUN4I_FUNC_IRQ */
#define PIO_MUX_DISABLED    7       /* SUN4I_FUNC_DISABLED_OLD */

/* drivers/pinctrl/sunxi/pinctrl-sunxi.h:84-88 */
#define PIO_EINT_RISING     0       /* IRQ_EDGE_RISING */
#define PIO_EINT_FALLING    1       /* IRQ_EDGE_FALLING */
#define PIO_EINT_HIGH       2       /* IRQ_LEVEL_HIGH */
#define PIO_EINT_LOW        3       /* IRQ_LEVEL_LOW */
#define PIO_EINT_BOTH       4       /* IRQ_EDGE_BOTH */

/* include/dt-bindings/pinctrl/sun4i-a10.h: SUN4I_PINCTRL_PULL_UP */
#define PIO_PULL_UP         1

#define PIO_NUM_EINT_IRQS   8

typedef struct RgPioDesc {
    const char *name;
    /* pins per bank, index as Linux (PA = 0, PB = 1, ...); 0 = no bank */
    uint8_t npins[RG_NUM_BANKS];
    /* reset value of PULL0 per bank */
    uint32_t pull0_reset[RG_NUM_BANKS];
    bool has_eint;      /* EINT blocks and one sysbus irq per pin bank */
    bool has_pads;      /* "pad-in" / "pad-out" lines */
} RgPioDesc;

/*
 * drivers/pinctrl/sunxi/pinctrl-sun50i-h616.c: h616_pins[] (PA 13, PC 17,
 * PD 29, PE 23, PF 7, PG 20, PH 11, PI 17 pins, no PB), irq_banks = 8,
 * irq_bank_map = { 0, 2, 3, 4, 5, 6, 7, 8 }: the EINT block of a bank sits
 * at 0x200 + bank index * 0x20, and the n-th sysbus irq belongs to the n-th
 * bank that has pins (sun50i-h616.dtsi pinctrl@300b000 "interrupts").
 *
 * PF_PULL0 resets to 0x1040 in the H616 user manual as quoted by ReduxOS
 * docs/hardware/tf-slots.md (PF6, the TF1 card detect, pulled up; the value
 * also carries 01 in the PF3 field). Every other reset value is unknown to
 * the open sources and is modelled as 0 (inferred).
 */
static const RgPioDesc rg_pio_desc = {
    .name = TYPE_RG_PIO,
    .npins = {
        [RG_PA] = 13, [RG_PC] = 17, [RG_PD] = 29, [RG_PE] = 23,
        [RG_PF] = 7, [RG_PG] = 20, [RG_PH] = 11, [RG_PI] = 17,
    },
    .pull0_reset = { [RG_PF] = 0x1040 },
    .has_eint = true,
    .has_pads = true,
};

/*
 * drivers/pinctrl/sunxi/pinctrl-sun50i-h616-r.c: sun50i_h616_r_pins[] is
 * PL0 and PL1 at pin_base PL_BASE, so the bank sits at offset 0; no
 * irq_banks and no io_bias_cfg_variant.
 */
static const RgPioDesc rg_r_pio_desc = {
    .name = TYPE_RG_R_PIO,
    .npins = { 2 },
};

#define TYPE_RG_PIO_BASE "rg34xxsp-pio-base"
OBJECT_DECLARE_SIMPLE_TYPE(RgPioState, RG_PIO_BASE)

struct RgPioState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    const RgPioDesc *desc;
    qemu_irq irq[PIO_NUM_EINT_IRQS];
    qemu_irq pad_out[RG_NUM_PINS];

    /* guest registers, indexed by bank index */
    uint32_t cfg[RG_NUM_BANKS][4];
    uint32_t dat[RG_NUM_BANKS];             /* the output latch */
    uint32_t drv[RG_NUM_BANKS][2];
    uint32_t pull[RG_NUM_BANKS][2];
    uint32_t eint_cfg[RG_NUM_BANKS][4];
    uint32_t eint_ctl[RG_NUM_BANKS];
    uint32_t eint_status[RG_NUM_BANKS];
    uint32_t eint_deb[RG_NUM_BANKS];
    uint32_t other[PIO_MMIO_SIZE / 4];      /* everything else: storage */

    /* the outside world, one bit per pad; survives a device reset */
    uint32_t ext_driven[RG_NUM_BANKS];      /* something drives the pad */
    uint32_t ext_level[RG_NUM_BANKS];       /* and this is its level */

    /* EINT detector: pads it watched at the last update and their level */
    uint32_t sense[RG_NUM_BANKS];
    uint32_t sample[RG_NUM_BANKS];

    /* what "pad-out" last carried: direction and level per pad */
    uint32_t out_en[RG_NUM_BANKS];
    uint32_t out_level[RG_NUM_BANKS];
};

/* One bank's registers decoded into one bit per pin. */
typedef struct RgPioBankView {
    uint32_t pins;      /* pins that exist */
    uint32_t in;        /* mux 0 */
    uint32_t out;       /* mux 1 */
    uint32_t eint;      /* mux 6 */
    uint32_t pullup;    /* PULL field = 1 */
    uint32_t rising;    /* EINT mode 0 or 4 */
    uint32_t falling;   /* EINT mode 1 or 4 */
    uint32_t high;      /* EINT mode 2 */
    uint32_t low;       /* EINT mode 3 */
} RgPioBankView;

static uint32_t rg_pio_pin_mask(const RgPioState *s, unsigned bank)
{
    unsigned n = s->desc->npins[bank];

    return n >= 32 ? UINT32_MAX : (1u << n) - 1;
}

/*
 * Mask of the fields that belong to existing pins in register number @reg of
 * a group that packs @width bits per pin. Fields of pins the bank does not
 * have read as 0 and ignore writes (inferred).
 */
static uint32_t rg_pio_field_mask(const RgPioState *s, unsigned bank,
                                  unsigned reg, unsigned width)
{
    unsigned per_reg = 32 / width;
    unsigned first = reg * per_reg;
    unsigned n = s->desc->npins[bank];

    if (n <= first) {
        return 0;
    }
    n -= first;
    return n >= per_reg ? UINT32_MAX : (1u << (n * width)) - 1;
}

static void rg_pio_bank_view(const RgPioState *s, unsigned bank,
                             RgPioBankView *v)
{
    unsigned n = s->desc->npins[bank];
    unsigned pin;

    memset(v, 0, sizeof(*v));
    v->pins = rg_pio_pin_mask(s, bank);

    for (pin = 0; pin < n; pin++) {
        uint32_t bit = 1u << pin;

        /* pinctrl-sunxi.c sunxi_mux_reg(): pin n in CFG(n / 8), 4 bits */
        switch (extract32(s->cfg[bank][pin / 8], (pin % 8) * 4, 4)) {
        case PIO_MUX_INPUT:
            v->in |= bit;
            break;
        case PIO_MUX_OUTPUT:
            v->out |= bit;
            break;
        case PIO_MUX_EINT:
            v->eint |= bit;
            break;
        default:
            break;
        }

        /* pinctrl-sunxi.c sunxi_pull_reg(): pin n in PULL(n / 16), 2 bits */
        if (extract32(s->pull[bank][pin / 16], (pin % 16) * 2, 2) ==
            PIO_PULL_UP) {
            v->pullup |= bit;
        }

        /* pinctrl-sunxi.h sunxi_irq_cfg_reg(): EINT n in CFG(n / 8) */
        switch (extract32(s->eint_cfg[bank][pin / 8], (pin % 8) * 4, 4)) {
        case PIO_EINT_RISING:
            v->rising |= bit;
            break;
        case PIO_EINT_FALLING:
            v->falling |= bit;
            break;
        case PIO_EINT_HIGH:
            v->high |= bit;
            break;
        case PIO_EINT_LOW:
            v->low |= bit;
            break;
        case PIO_EINT_BOTH:
            v->rising |= bit;
            v->falling |= bit;
            break;
        default:
            /* modes 5..15: no source describes them, nothing is detected */
            break;
        }
    }
}

/*
 * Level on each pad as an input buffer sees it: what the outside world
 * drives, or else the pull (1 for pull-up; pull-down and no pull read 0).
 */
static uint32_t rg_pio_pad_level(const RgPioState *s, unsigned bank,
                                 const RgPioBankView *v)
{
    return (s->ext_level[bank] & s->ext_driven[bank]) |
           (v->pullup & ~s->ext_driven[bank]);
}

/* sysbus irq of a bank: the n-th bank that has pins (irq_bank_map) */
static int rg_pio_bank_irq(const RgPioState *s, unsigned bank)
{
    unsigned b;
    int n = 0;

    if (!s->desc->has_eint || !s->desc->npins[bank]) {
        return -1;
    }
    for (b = 0; b < bank; b++) {
        n += s->desc->npins[b] != 0;
    }
    return n < PIO_NUM_EINT_IRQS ? n : -1;
}

/*
 * Re-evaluate one bank after any change of a register or of a pad: run the
 * EINT detector, then publish the pad-out lines and the bank interrupt.
 */
static void rg_pio_update_bank(RgPioState *s, unsigned bank)
{
    RgPioBankView v;
    uint32_t level, sense, watched, rise, fall, drive, changed;
    int irq;

    if (!s->desc->npins[bank]) {
        return;
    }
    rg_pio_bank_view(s, bank, &v);
    level = rg_pio_pad_level(s, bank, &v);

    if (s->desc->has_eint) {
        /*
         * The driver fixes the register interface, not the sampling rules,
         * so the detector is inferred. It watches a pad while its mux is
         * EINT (6) or input (0): sunxi_pinctrl_gpio_get() flips an interrupt
         * pin 6 -> 0 -> 6 around every DAT read (irq_read_needs_mux), and
         * an edge inside that window must be neither lost nor made up. As
         * the detector keeps sampling through the flip, the flip is not an
         * event. A pad that starts being watched (from mux 1, 2..5 or 7) is
         * sampled without raising an edge.
         */
        sense = v.in | v.eint;
        watched = sense & s->sense[bank];
        rise = watched & ~s->sample[bank] & level;
        fall = watched & s->sample[bank] & ~level;

        s->eint_status[bank] |= (rise & v.rising) | (fall & v.falling);
        /*
         * Level modes stay pending for as long as the level holds, also
         * right after a write-1-to-clear: the level chip acks only at EOI
         * and at enable (pinctrl-sunxi.c sunxi_pinctrl_level_irq_chip).
         */
        s->eint_status[bank] |= sense & ((level & v.high) | (~level & v.low));
        s->eint_status[bank] &= v.pins;

        s->sense[bank] = sense;
        s->sample[bank] = level & sense;
    }

    /*
     * Level the SoC side puts on each pad: the latch for an output, else the
     * pull. Commit the new state before raising lines, so that a listener
     * that calls back into this device sees consistent state.
     */
    drive = ((s->dat[bank] & v.out) | (v.pullup & ~v.out)) & v.pins;
    changed = ((v.out ^ s->out_en[bank]) | (drive ^ s->out_level[bank])) &
              v.pins;
    s->out_en[bank] = v.out;
    s->out_level[bank] = drive;

    if (s->desc->has_pads) {
        while (changed) {
            unsigned pin = ctz32(changed);

            changed &= changed - 1;
            qemu_set_irq(s->pad_out[RG_PIN(bank, pin)], (drive >> pin) & 1);
        }
    }

    /*
     * pinctrl-sunxi.c sunxi_pinctrl_irq_handler() reads EINT_STATUS on the
     * bank's SPI (IRQ_TYPE_LEVEL_HIGH in sun50i-h616.dtsi); mask and unmask
     * go through EINT_CTL, so the line is (STATUS & CTL) != 0.
     */
    irq = rg_pio_bank_irq(s, bank);
    if (irq >= 0) {
        qemu_set_irq(s->irq[irq],
                     (s->eint_status[bank] & s->eint_ctl[bank]) != 0);
    }
}

/* gpio in "pad-in": 0 or 1 = the board drives the pad, -1 = nothing does */
static void rg_pio_pad_in(void *opaque, int n, int level)
{
    RgPioState *s = opaque;
    unsigned bank = n / 32;
    uint32_t bit = 1u << (n % 32);

    if (!(rg_pio_pin_mask(s, bank) & bit)) {
        return;     /* no such pad on this SoC */
    }
    if (level < 0) {
        s->ext_driven[bank] &= ~bit;
        s->ext_level[bank] &= ~bit;
    } else {
        s->ext_driven[bank] |= bit;
        s->ext_level[bank] = (s->ext_level[bank] & ~bit) | (level ? bit : 0);
    }
    rg_pio_update_bank(s, bank);
}

/* Is @offset a register of a pin bank? Returns its bank and offset in it. */
static bool rg_pio_decode_bank(const RgPioState *s, hwaddr offset,
                               unsigned *bank, unsigned *reg)
{
    if (offset >= RG_NUM_BANKS * PIO_BANK_STRIDE) {
        return false;
    }
    *bank = offset / PIO_BANK_STRIDE;
    *reg = offset % PIO_BANK_STRIDE;
    return s->desc->npins[*bank] != 0;
}

/* Is @offset one of the four kinds of EINT register of a bank with pins? */
static bool rg_pio_decode_eint(const RgPioState *s, hwaddr offset,
                               unsigned *bank, unsigned *reg)
{
    if (!s->desc->has_eint || offset < PIO_EINT_BASE ||
        offset >= PIO_EINT_BASE + RG_NUM_BANKS * PIO_EINT_STRIDE) {
        return false;
    }
    *bank = (offset - PIO_EINT_BASE) / PIO_EINT_STRIDE;
    *reg = (offset - PIO_EINT_BASE) % PIO_EINT_STRIDE;
    return s->desc->npins[*bank] != 0 && *reg <= PIO_EINT_DEB;
}

static uint64_t rg_pio_read(void *opaque, hwaddr offset, unsigned size)
{
    RgPioState *s = opaque;
    RgPioBankView v;
    unsigned bank, reg;

    if (rg_pio_decode_bank(s, offset, &bank, &reg)) {
        switch (reg) {
        case PIO_CFG0 ... PIO_CFG3:
            /* read back as written: sunxi_pinctrl_gpio_get_direction() */
            return s->cfg[bank][reg / 4];
        case PIO_DAT:
            /*
             * pinctrl-sunxi.c sunxi_pmx_set() trusts DAT to return the
             * latch of an output pin (it refreshes dat_shadow from it), and
             * sunxi_pinctrl_gpio_get() reads the pad of an input pin. Pins
             * on any other mux read 0 (inferred; the driver switches an
             * interrupt pin to mux 0 before it reads).
             */
            rg_pio_bank_view(s, bank, &v);
            return (s->dat[bank] & v.out) |
                   (rg_pio_pad_level(s, bank, &v) & v.in);
        case PIO_DRV0:
        case PIO_DRV1:
            return s->drv[bank][(reg - PIO_DRV0) / 4];
        case PIO_PULL0:
        case PIO_PULL1:
            return s->pull[bank][(reg - PIO_PULL0) / 4];
        default:
            break;
        }
    } else if (rg_pio_decode_eint(s, offset, &bank, &reg)) {
        switch (reg) {
        case PIO_EINT_CFG0 ... PIO_EINT_CFG3:
            return s->eint_cfg[bank][reg / 4];
        case PIO_EINT_CTL:
            return s->eint_ctl[bank];
        case PIO_EINT_STATUS:
            /* pinctrl-sunxi.c sunxi_pinctrl_irq_handler(): not CTL-masked */
            return s->eint_status[bank];
        case PIO_EINT_DEB:
            return s->eint_deb[bank];
        default:
            break;
        }
    }

    /*
     * Not a modelled register: plain storage. gpiolib reads the CFG words of
     * the PB slot here at probe (get_direction for all 288 lines).
     */
    return s->other[offset / 4];
}

static void rg_pio_write(void *opaque, hwaddr offset, uint64_t val64,
                         unsigned size)
{
    RgPioState *s = opaque;
    uint32_t val = val64;
    unsigned bank, reg, idx;

    if (rg_pio_decode_bank(s, offset, &bank, &reg)) {
        switch (reg) {
        case PIO_CFG0 ... PIO_CFG3:
            /* pinctrl-sunxi.c sunxi_pmx_set(): read-modify-write of CFGn */
            idx = reg / 4;
            s->cfg[bank][idx] = val & rg_pio_field_mask(s, bank, idx, 4);
            break;
        case PIO_DAT:
            /*
             * pinctrl-sunxi.c sunxi_pinctrl_gpio_set() writes its whole
             * shadow word; the write only ever changes the latch.
             */
            s->dat[bank] = val & rg_pio_pin_mask(s, bank);
            break;
        case PIO_DRV0:
        case PIO_DRV1:
            /* pinctrl-sunxi.c sunxi_pconf_set(): drive strength, stored */
            idx = (reg - PIO_DRV0) / 4;
            s->drv[bank][idx] = val & rg_pio_field_mask(s, bank, idx, 2);
            break;
        case PIO_PULL0:
        case PIO_PULL1:
            /* pinctrl-sunxi.c sunxi_pconf_set(): 0 none, 1 up, 2 down */
            idx = (reg - PIO_PULL0) / 4;
            s->pull[bank][idx] = val & rg_pio_field_mask(s, bank, idx, 2);
            break;
        default:
            return;
        }
        rg_pio_update_bank(s, bank);
        return;
    }

    if (rg_pio_decode_eint(s, offset, &bank, &reg)) {
        switch (reg) {
        case PIO_EINT_CFG0 ... PIO_EINT_CFG3:
            /* pinctrl-sunxi.c sunxi_pinctrl_irq_set_type() */
            idx = reg / 4;
            s->eint_cfg[bank][idx] = val & rg_pio_field_mask(s, bank, idx, 4);
            break;
        case PIO_EINT_CTL:
            /* pinctrl-sunxi.c sunxi_pinctrl_irq_mask() / _unmask() */
            s->eint_ctl[bank] = val & rg_pio_pin_mask(s, bank);
            break;
        case PIO_EINT_STATUS:
            /*
             * pinctrl-sunxi.c sunxi_pinctrl_irq_ack() writes 1 << n, and
             * probe writes 0xffffffff: write 1 to clear. The update below
             * sets a level-mode bit again if its level still holds.
             */
            s->eint_status[bank] &= ~val;
            break;
        case PIO_EINT_DEB:
            /* pinctrl-sunxi.c sunxi_pinctrl_setup_debounce(): stored only */
            s->eint_deb[bank] = val;
            break;
        default:
            return;
        }
        rg_pio_update_bank(s, bank);
        return;
    }

    /*
     * pinctrl-sunxi.c sunxi_pinctrl_set_io_bias_cfg(), variant
     * BIAS_VOLTAGE_PIO_POW_MODE_CTL: read-modify-write of 0x344 then 0x340,
     * one bit per bank. No behaviour hangs on them: plain storage, as is
     * everything else in the window that no driver touches.
     */
    if (!(s->desc->has_eint &&
          (offset == PIO_POW_MOD_SEL || offset == PIO_POW_MOD_CTL))) {
        qemu_log_mask(LOG_UNIMP, "%s: write 0x%08x to unmodelled register "
                      "0x%03x (stored)\n", s->desc->name, val,
                      (unsigned)offset);
    }
    s->other[offset / 4] = val;
}

static const MemoryRegionOps rg_pio_ops = {
    .read = rg_pio_read,
    .write = rg_pio_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
    .impl = { .min_access_size = 4, .max_access_size = 4 },
};

/* Register reset values; the pads (ext_*) belong to the outside world. */
static void rg_pio_reset_regs(RgPioState *s)
{
    unsigned bank, i;

    memset(s->cfg, 0, sizeof(s->cfg));
    memset(s->dat, 0, sizeof(s->dat));
    memset(s->drv, 0, sizeof(s->drv));
    memset(s->pull, 0, sizeof(s->pull));
    memset(s->eint_cfg, 0, sizeof(s->eint_cfg));
    memset(s->eint_ctl, 0, sizeof(s->eint_ctl));
    memset(s->eint_status, 0, sizeof(s->eint_status));
    memset(s->eint_deb, 0, sizeof(s->eint_deb));
    memset(s->other, 0, sizeof(s->other));
    memset(s->sense, 0, sizeof(s->sense));
    memset(s->sample, 0, sizeof(s->sample));

    for (bank = 0; bank < RG_NUM_BANKS; bank++) {
        /*
         * Every pin field resets to 7, "disabled": pinctrl-sunxi.c
         * sunxi_pinctrl_irq_request_resources() ("if at reset value").
         * DAT resets to 0; dat_shadow is seeded from it at probe.
         */
        for (i = 0; i < 4; i++) {
            s->cfg[bank][i] = 0x77777777 & rg_pio_field_mask(s, bank, i, 4);
        }
        s->pull[bank][0] = s->desc->pull0_reset[bank] &
                           rg_pio_field_mask(s, bank, 0, 2);
    }
}

static void rg_pio_reset_enter(Object *obj, ResetType type)
{
    rg_pio_reset_regs(RG_PIO_BASE(obj));
}

static void rg_pio_reset_hold(Object *obj, ResetType type)
{
    RgPioState *s = RG_PIO_BASE(obj);
    unsigned bank;

    /* pins that were outputs fall back to their pull; bank irqs drop */
    for (bank = 0; bank < RG_NUM_BANKS; bank++) {
        rg_pio_update_bank(s, bank);
    }
}

static void rg_pio_init_common(Object *obj, const RgPioDesc *desc)
{
    RgPioState *s = RG_PIO_BASE(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);
    DeviceState *dev = DEVICE(obj);
    unsigned i;

    s->desc = desc;
    memory_region_init_io(&s->iomem, obj, &rg_pio_ops, s, desc->name,
                          PIO_MMIO_SIZE);
    sysbus_init_mmio(sbd, &s->iomem);

    if (desc->has_eint) {
        for (i = 0; i < PIO_NUM_EINT_IRQS; i++) {
            sysbus_init_irq(sbd, &s->irq[i]);
        }
    }
    if (desc->has_pads) {
        qdev_init_gpio_in_named(dev, rg_pio_pad_in, "pad-in", RG_NUM_PINS);
        qdev_init_gpio_out_named(dev, s->pad_out, "pad-out", RG_NUM_PINS);
    }

    /* nothing drives any pad until the board says so (ext_driven = 0) */
    rg_pio_reset_regs(s);
}

/*
 * The two LEDs hang on output pads of this controller: board device tree,
 * leds { compatible = "gpio-leds"; led-0 (function "power", green, PI12,
 * default-state "on"), led-1 (function "status", red, PI11) }, both
 * GPIO_ACTIVE_HIGH; drivers/leds/leds-gpio.c drives the pad as an output.
 * Read-only properties show them: lit = the pad is an output and high.
 */
static const struct {
    const char *prop;
    const char *desc;
    int pad;
} rg_pio_leds[] = {
    { "led-power",  "green power LED, PI12 (read only)", RG_PIN(RG_PI, 12) },
    { "led-status", "red status LED, PI11 (read only)",  RG_PIN(RG_PI, 11) },
};

static void rg_pio_get_led(Object *obj, Visitor *v, const char *name,
                           void *opaque, Error **errp)
{
    RgPioState *s = RG_PIO_BASE(obj);
    int pad = rg_pio_leds[(uintptr_t)opaque].pad;
    bool value = (s->out_en[pad / 32] & s->out_level[pad / 32]) &
                 (1u << (pad % 32));

    visit_type_bool(v, name, &value, errp);
}

static void rg_pio_init(Object *obj)
{
    uintptr_t i;

    rg_pio_init_common(obj, &rg_pio_desc);
    for (i = 0; i < ARRAY_SIZE(rg_pio_leds); i++) {
        object_property_add(obj, rg_pio_leds[i].prop, "bool", rg_pio_get_led,
                            NULL, NULL, (void *)i);
        object_property_set_description(obj, rg_pio_leds[i].prop,
                                        rg_pio_leds[i].desc);
    }
}

static void rg_r_pio_init(Object *obj)
{
    rg_pio_init_common(obj, &rg_r_pio_desc);
}

static const VMStateDescription rg_pio_vmstate = {
    .name = "rg34xxsp-pio",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_2DARRAY(cfg, RgPioState, RG_NUM_BANKS, 4),
        VMSTATE_UINT32_ARRAY(dat, RgPioState, RG_NUM_BANKS),
        VMSTATE_UINT32_2DARRAY(drv, RgPioState, RG_NUM_BANKS, 2),
        VMSTATE_UINT32_2DARRAY(pull, RgPioState, RG_NUM_BANKS, 2),
        VMSTATE_UINT32_2DARRAY(eint_cfg, RgPioState, RG_NUM_BANKS, 4),
        VMSTATE_UINT32_ARRAY(eint_ctl, RgPioState, RG_NUM_BANKS),
        VMSTATE_UINT32_ARRAY(eint_status, RgPioState, RG_NUM_BANKS),
        VMSTATE_UINT32_ARRAY(eint_deb, RgPioState, RG_NUM_BANKS),
        VMSTATE_UINT32_ARRAY(other, RgPioState, PIO_MMIO_SIZE / 4),
        VMSTATE_UINT32_ARRAY(ext_driven, RgPioState, RG_NUM_BANKS),
        VMSTATE_UINT32_ARRAY(ext_level, RgPioState, RG_NUM_BANKS),
        VMSTATE_UINT32_ARRAY(sense, RgPioState, RG_NUM_BANKS),
        VMSTATE_UINT32_ARRAY(sample, RgPioState, RG_NUM_BANKS),
        VMSTATE_UINT32_ARRAY(out_en, RgPioState, RG_NUM_BANKS),
        VMSTATE_UINT32_ARRAY(out_level, RgPioState, RG_NUM_BANKS),
        VMSTATE_END_OF_LIST()
    },
};

static void rg_pio_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    rc->phases.enter = rg_pio_reset_enter;
    rc->phases.hold = rg_pio_reset_hold;
    dc->vmsd = &rg_pio_vmstate;
    dc->desc = "Allwinner H616 pin controller (old sunxi PIO layout)";
}

/*
 * NMI: interrupt-controller@7010320, bound by drivers/irqchip/irq-sunxi-nmi.c
 * through the fallback compatible "allwinner,sun9i-a80-nmi"
 */

#define NMI_MMIO_SIZE       0x0c

/* drivers/irqchip/irq-sunxi-nmi.c:40-42 (sun9i register offsets) */
#define NMI_CTRL            0x00    /* SUN9I_NMI_CTRL */
#define NMI_ENABLE          0x04    /* SUN9I_NMI_ENABLE */
#define NMI_PENDING         0x08    /* SUN9I_NMI_PENDING */

#define NMI_SRC_TYPE_MASK   0x3     /* SUNXI_NMI_SRC_TYPE_MASK */
#define NMI_IRQ_BIT         BIT(0)  /* SUNXI_NMI_IRQ_BIT */

/* drivers/irqchip/irq-sunxi-nmi.c:44-49 */
enum {
    NMI_SRC_LEVEL_LOW = 0,          /* SUNXI_SRC_TYPE_LEVEL_LOW */
    NMI_SRC_EDGE_FALLING,           /* SUNXI_SRC_TYPE_EDGE_FALLING */
    NMI_SRC_LEVEL_HIGH,             /* SUNXI_SRC_TYPE_LEVEL_HIGH */
    NMI_SRC_EDGE_RISING,            /* SUNXI_SRC_TYPE_EDGE_RISING */
};

OBJECT_DECLARE_SIMPLE_TYPE(RgNmiState, RG_NMI)

struct RgNmiState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    qemu_irq irq;

    uint32_t ctrl;
    uint32_t enable;
    uint32_t pending;
    /* level of the NMI pad (1 = idle); outside world, survives a reset */
    bool pad;
};

static void rg_nmi_update(RgNmiState *s)
{
    /*
     * A level source is pending for as long as the pad holds the level, also
     * right after a write-1-to-clear (inferred; the AXP717 holds its IRQ pin
     * low until its status registers are cleared, and the driver acks only
     * at EOI: handle_fasteoi_irq with IRQCHIP_EOI_THREADED).
     */
    switch (s->ctrl & NMI_SRC_TYPE_MASK) {
    case NMI_SRC_LEVEL_LOW:
        if (!s->pad) {
            s->pending |= NMI_IRQ_BIT;
        }
        break;
    case NMI_SRC_LEVEL_HIGH:
        if (s->pad) {
            s->pending |= NMI_IRQ_BIT;
        }
        break;
    default:
        break;
    }

    /*
     * irq-sunxi-nmi.c sunxi_sc_nmi_handle_irq() reads no register and masks
     * through ENABLE while the PMIC thread runs, so the line to the GIC
     * (SPI 103, level high) has to be gated by ENABLE.
     */
    qemu_set_irq(s->irq, (s->pending & s->enable & NMI_IRQ_BIT) != 0);
}

/* gpio in "nmi-n": the pad level, 0 = asserted by the AXP717 */
static void rg_nmi_pad(void *opaque, int n, int level)
{
    RgNmiState *s = opaque;
    bool pad = level != 0;      /* "nothing drives it" reads as idle high */

    if (pad != s->pad) {
        unsigned type = s->ctrl & NMI_SRC_TYPE_MASK;

        if ((!pad && type == NMI_SRC_EDGE_FALLING) ||
            (pad && type == NMI_SRC_EDGE_RISING)) {
            s->pending |= NMI_IRQ_BIT;
        }
        s->pad = pad;
    }
    rg_nmi_update(s);
}

static uint64_t rg_nmi_read(void *opaque, hwaddr offset, unsigned size)
{
    RgNmiState *s = opaque;

    switch (offset) {
    case NMI_CTRL:
        /* irq-sunxi-nmi.c sunxi_sc_nmi_set_type(): read-modify-write */
        return s->ctrl;
    case NMI_ENABLE:
        /* kernel/irq/generic-chip.c reads it once for its mask cache */
        return s->enable;
    case NMI_PENDING:
        return s->pending;
    default:
        qemu_log_mask(LOG_UNIMP, "rg34xxsp-nmi: read of register 0x%02x\n",
                      (unsigned)offset);
        return 0;
    }
}

static void rg_nmi_write(void *opaque, hwaddr offset, uint64_t val,
                         unsigned size)
{
    RgNmiState *s = opaque;

    switch (offset) {
    case NMI_CTRL:
        /*
         * irq-sunxi-nmi.c sunxi_sc_nmi_set_type(): bits [1:0] select the
         * source type; the other bits are kept as written.
         */
        s->ctrl = val;
        break;
    case NMI_ENABLE:
        /*
         * irq_gc_mask_set_bit() / irq_gc_mask_clr_bit() through
         * sunxi_sc_nmi_irq_init(): bit 0, 1 = enabled; init writes 0.
         */
        s->enable = val;
        break;
    case NMI_PENDING:
        /* irq_gc_ack_set_bit(), and init writes 1: write 1 to clear */
        s->pending &= ~(uint32_t)val & NMI_IRQ_BIT;
        break;
    default:
        qemu_log_mask(LOG_UNIMP, "rg34xxsp-nmi: write of register 0x%02x\n",
                      (unsigned)offset);
        return;
    }
    rg_nmi_update(s);
}

static const MemoryRegionOps rg_nmi_ops = {
    .read = rg_nmi_read,
    .write = rg_nmi_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
    .impl = { .min_access_size = 4, .max_access_size = 4 },
};

static void rg_nmi_reset_enter(Object *obj, ResetType type)
{
    RgNmiState *s = RG_NMI(obj);

    /* reset values are not in any open source: 0 (inferred) */
    s->ctrl = 0;
    s->enable = 0;
    s->pending = 0;
}

static void rg_nmi_reset_hold(Object *obj, ResetType type)
{
    rg_nmi_update(RG_NMI(obj));
}

static void rg_nmi_init(Object *obj)
{
    RgNmiState *s = RG_NMI(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);

    memory_region_init_io(&s->iomem, obj, &rg_nmi_ops, s, TYPE_RG_NMI,
                          NMI_MMIO_SIZE);
    sysbus_init_mmio(sbd, &s->iomem);
    sysbus_init_irq(sbd, &s->irq);
    qdev_init_gpio_in_named(DEVICE(obj), rg_nmi_pad, "nmi-n", 1);
    s->pad = true;      /* idle until the PMIC pulls it low */
}

static const VMStateDescription rg_nmi_vmstate = {
    .name = TYPE_RG_NMI,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(ctrl, RgNmiState),
        VMSTATE_UINT32(enable, RgNmiState),
        VMSTATE_UINT32(pending, RgNmiState),
        VMSTATE_BOOL(pad, RgNmiState),
        VMSTATE_END_OF_LIST()
    },
};

static void rg_nmi_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    rc->phases.enter = rg_nmi_reset_enter;
    rc->phases.hold = rg_nmi_reset_hold;
    dc->vmsd = &rg_nmi_vmstate;
    dc->desc = "Allwinner H616 NMI interrupt controller";
}

/*
 * Host input: keyboard events and QOM properties -> the handheld's controls
 */

#define RG_AXIS_MAX         4095
#define RG_AXIS_CENTRE      2048
#define RG_NUM_AXES         4

typedef struct RgControl {
    const char *prop;       /* bool QOM property */
    const char *desc;
    int pad;                /* RG_PIN() of its key pad; -1 = "power-key" */
    uint16_t key[2];        /* host keys as Linux key codes, 0 = none */
    bool active_high;       /* pad is 1 while the control is on */
} RgControl;

/*
 * Pads and polarity: the gpio-keys nodes of the board device tree
 * (gpio-keys-gamepad, gpio-keys-volume, gpio-keys-lid; every one of them
 * GPIO_ACTIVE_LOW), read by drivers/input/keyboard/gpio_keys.c. The power
 * key is the AXP717's PWRON input, not an SoC pad. This is the table in the
 * comment at the top of the file.
 */
static const RgControl rg_controls[] = {
    { "btn-a",      "A (east), PA0",        RG_PIN(RG_PA, 0),  { KEY_X } },
    { "btn-b",      "B (south), PA1",       RG_PIN(RG_PA, 1),  { KEY_Z } },
    { "btn-y",      "Y (west), PA2",        RG_PIN(RG_PA, 2),  { KEY_A } },
    { "btn-x",      "X (north), PA3",       RG_PIN(RG_PA, 3),  { KEY_S } },
    { "btn-start",  "START, PA4",           RG_PIN(RG_PA, 4),  { KEY_ENTER } },
    { "btn-select", "SELECT, PA5",          RG_PIN(RG_PA, 5),
      { KEY_RIGHTSHIFT } },
    { "dpad-up",    "D-pad up, PA6",        RG_PIN(RG_PA, 6),  { KEY_UP } },
    { "btn-r2",     "R2, PA7",              RG_PIN(RG_PA, 7),  { KEY_2 } },
    { "dpad-left",  "D-pad left, PA8",      RG_PIN(RG_PA, 8),  { KEY_LEFT } },
    { "dpad-right", "D-pad right, PA9",     RG_PIN(RG_PA, 9),  { KEY_RIGHT } },
    { "btn-l1",     "L1, PA10",             RG_PIN(RG_PA, 10), { KEY_Q } },
    { "btn-l2",     "L2, PA11",             RG_PIN(RG_PA, 11), { KEY_1 } },
    { "btn-r1",     "R1, PA12",             RG_PIN(RG_PA, 12), { KEY_W } },
    { "dpad-down",  "D-pad down, PE0",      RG_PIN(RG_PE, 0),  { KEY_DOWN } },
    { "vol-up",     "volume up, PE1",       RG_PIN(RG_PE, 1),
      { KEY_EQUAL, KEY_VOLUMEUP } },
    { "vol-down",   "volume down, PE2",     RG_PIN(RG_PE, 2),
      { KEY_MINUS, KEY_VOLUMEDOWN } },
    { "btn-menu",   "MENU/function, PE3",   RG_PIN(RG_PE, 3),  { KEY_ESC } },
    { "btn-l3",     "L3 (left stick), PE8", RG_PIN(RG_PE, 8),  { KEY_3 } },
    { "btn-r3",     "R3 (right stick), PE9", RG_PIN(RG_PE, 9), { KEY_4 } },
    { "lid-closed", "lid switch, PE7 (0 = shut)", RG_PIN(RG_PE, 7), { 0 } },
    { "power",      "power key (AXP717 PWRON)", -1,
      { KEY_P, KEY_POWER } },
    /*
     * Headphone jack switch: codec node, hp-det-gpios = PI3 GPIO_ACTIVE_HIGH
     * in the board device tree; sound/soc/sunxi/sun4i-codec.c hands it to
     * snd_soc_jack_add_gpios() (SND_JACK_HEADPHONE, 150 ms debounce), which
     * reports SW_HEADPHONE_INSERT on the card's jack input device.
     */
    { "headphones", "headphone jack, PI3 (1 = plugged)", RG_PIN(RG_PI, 3),
      { 0 }, true },
};

#define RG_NUM_CONTROLS     ARRAY_SIZE(rg_controls)

static const char *const rg_axis_props[RG_NUM_AXES] = {
    "left-x", "left-y", "right-x", "right-y",
};

/* host keys that hold a stick at one end of an axis; bit = table index */
static const struct {
    uint16_t key;
    uint8_t axis;
    bool high;
} rg_stick_keys[] = {
    /*
     * The board device tree gives both X axes abs-range <4096 0>: the ADC
     * value falls as the stick moves right, so "left" is the high end.
     */
    { KEY_F, 0, true }, { KEY_H, 0, false },    /* left stick: left, right */
    { KEY_T, 1, false }, { KEY_G, 1, true },    /* left stick: up, down */
    { KEY_J, 2, true }, { KEY_L, 2, false },    /* right stick: left, right */
    { KEY_I, 3, false }, { KEY_K, 3, true },    /* right stick: up, down */
};

OBJECT_DECLARE_SIMPLE_TYPE(RgInputState, RG_INPUT)

struct RgInputState {
    SysBusDevice parent_obj;

    QemuInputHandlerState *hs;
    qemu_irq key[RG_NUM_PINS];
    qemu_irq power_key;
    qemu_irq axis_out[RG_NUM_AXES];

    uint32_t pressed;               /* bit = index into rg_controls[] */
    uint32_t axis[RG_NUM_AXES];     /* 0..RG_AXIS_MAX */
    uint8_t stick_held;             /* bit = index into rg_stick_keys[] */
};

QEMU_BUILD_BUG_ON(RG_NUM_CONTROLS > 32);
QEMU_BUILD_BUG_ON(ARRAY_SIZE(rg_stick_keys) > 8);

static void rg_input_drive_control(RgInputState *s, unsigned c)
{
    bool on = s->pressed & (1u << c);

    if (rg_controls[c].pad < 0) {
        qemu_set_irq(s->power_key, on);
    } else {
        /* active low: gpio_keys.c reads 0 as pressed (lid: as shut) */
        qemu_set_irq(s->key[rg_controls[c].pad],
                     on == rg_controls[c].active_high);
    }
}

static void rg_input_set_control(RgInputState *s, unsigned c, bool on)
{
    if (!!(s->pressed & (1u << c)) == on) {
        return;
    }
    s->pressed ^= 1u << c;
    rg_input_drive_control(s, c);
}

static void rg_input_set_axis(RgInputState *s, unsigned axis, uint32_t value)
{
    if (s->axis[axis] == value) {
        return;
    }
    s->axis[axis] = value;
    qemu_set_irq(s->axis_out[axis], value);
}

/* QEMU input handler: evt->key.key is a Linux key code in this tree */
static void rg_input_event(DeviceState *dev, QemuConsole *src,
                           QemuInputEvent *evt)
{
    RgInputState *s = RG_INPUT(dev);
    unsigned key, i;

    if (evt->type != INPUT_EVENT_KIND_KEY || !evt->key.key) {
        return;
    }
    key = evt->key.key;

    for (i = 0; i < RG_NUM_CONTROLS; i++) {
        if (key == rg_controls[i].key[0] || key == rg_controls[i].key[1]) {
            rg_input_set_control(s, i, evt->key.down);
            return;
        }
    }

    for (i = 0; i < ARRAY_SIZE(rg_stick_keys); i++) {
        unsigned axis, pair;
        bool low, high;

        if (key != rg_stick_keys[i].key) {
            continue;
        }
        if (evt->key.down) {
            s->stick_held |= 1u << i;
        } else {
            s->stick_held &= ~(1u << i);
        }
        /* the two keys of an axis are neighbours in the table: low, high */
        axis = rg_stick_keys[i].axis;
        pair = i & ~1u;
        low = s->stick_held & (1u << pair);
        high = s->stick_held & (2u << pair);
        rg_input_set_axis(s, axis, low == high ? RG_AXIS_CENTRE :
                          high ? RG_AXIS_MAX : 0);
        return;
    }
}

static const QemuInputHandler rg_input_handler = {
    .name = "RG34XX-SP controls",
    .mask = INPUT_EVENT_MASK_KEY,
    .event = rg_input_event,
};

static void rg_input_get_control(Object *obj, Visitor *v, const char *name,
                                 void *opaque, Error **errp)
{
    RgInputState *s = RG_INPUT(obj);
    bool value = s->pressed & (1u << (uintptr_t)opaque);

    visit_type_bool(v, name, &value, errp);
}

static void rg_input_set_control_prop(Object *obj, Visitor *v,
                                      const char *name, void *opaque,
                                      Error **errp)
{
    bool value;

    if (!visit_type_bool(v, name, &value, errp)) {
        return;
    }
    rg_input_set_control(RG_INPUT(obj), (uintptr_t)opaque, value);
}

static void rg_input_get_axis(Object *obj, Visitor *v, const char *name,
                              void *opaque, Error **errp)
{
    RgInputState *s = RG_INPUT(obj);
    uint32_t value = s->axis[(uintptr_t)opaque];

    visit_type_uint32(v, name, &value, errp);
}

static void rg_input_set_axis_prop(Object *obj, Visitor *v, const char *name,
                                   void *opaque, Error **errp)
{
    uint32_t value;

    if (!visit_type_uint32(v, name, &value, errp)) {
        return;
    }
    if (value > RG_AXIS_MAX) {
        error_setg(errp, "%s: %u is outside the stick range 0..%d", name,
                   value, RG_AXIS_MAX);
        return;
    }
    rg_input_set_axis(RG_INPUT(obj), (uintptr_t)opaque, value);
}

/* Everything released, lid open, sticks centred. */
static void rg_input_reset_enter(Object *obj, ResetType type)
{
    RgInputState *s = RG_INPUT(obj);
    unsigned i;

    s->pressed = 0;
    s->stick_held = 0;
    for (i = 0; i < RG_NUM_AXES; i++) {
        s->axis[i] = RG_AXIS_CENTRE;
    }
}

static void rg_input_reset_hold(Object *obj, ResetType type)
{
    RgInputState *s = RG_INPUT(obj);
    unsigned i;

    /* drive every owned line, changed or not: the idle level */
    for (i = 0; i < RG_NUM_CONTROLS; i++) {
        rg_input_drive_control(s, i);
    }
    for (i = 0; i < RG_NUM_AXES; i++) {
        qemu_set_irq(s->axis_out[i], s->axis[i]);
    }
}

static void rg_input_realize(DeviceState *dev, Error **errp)
{
    RgInputState *s = RG_INPUT(dev);

    s->hs = qemu_input_handler_register(dev, &rg_input_handler);
}

static void rg_input_unrealize(DeviceState *dev)
{
    RgInputState *s = RG_INPUT(dev);

    qemu_input_handler_unregister(s->hs);
    s->hs = NULL;
}

static void rg_input_init(Object *obj)
{
    RgInputState *s = RG_INPUT(obj);
    DeviceState *dev = DEVICE(obj);
    unsigned i;

    qdev_init_gpio_out_named(dev, s->key, "key", RG_NUM_PINS);
    qdev_init_gpio_out_named(dev, &s->power_key, "power-key", 1);
    qdev_init_gpio_out_named(dev, s->axis_out, "axis", RG_NUM_AXES);

    for (i = 0; i < RG_NUM_AXES; i++) {
        s->axis[i] = RG_AXIS_CENTRE;
    }
}

static const VMStateDescription rg_input_vmstate = {
    .name = TYPE_RG_INPUT,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(pressed, RgInputState),
        VMSTATE_UINT32_ARRAY(axis, RgInputState, RG_NUM_AXES),
        VMSTATE_UINT8(stick_held, RgInputState),
        VMSTATE_END_OF_LIST()
    },
};

static void rg_input_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);
    uintptr_t i;

    for (i = 0; i < RG_NUM_CONTROLS; i++) {
        object_class_property_add(klass, rg_controls[i].prop, "bool",
                                  rg_input_get_control,
                                  rg_input_set_control_prop, NULL, (void *)i);
        object_class_property_set_description(klass, rg_controls[i].prop,
                                              rg_controls[i].desc);
    }
    for (i = 0; i < RG_NUM_AXES; i++) {
        object_class_property_add(klass, rg_axis_props[i], "uint32",
                                  rg_input_get_axis, rg_input_set_axis_prop,
                                  NULL, (void *)i);
        object_class_property_set_description(klass, rg_axis_props[i],
            "stick ADC value, 0..4095 (X: 0 = right, Y: 0 = up), 2048 = centred");
    }

    rc->phases.enter = rg_input_reset_enter;
    rc->phases.hold = rg_input_reset_hold;
    dc->realize = rg_input_realize;
    dc->unrealize = rg_input_unrealize;
    dc->vmsd = &rg_input_vmstate;
    dc->desc = "RG34XX-SP buttons, lid, power key and sticks from the host";
    set_bit(DEVICE_CATEGORY_INPUT, dc->categories);
}

static const TypeInfo rg_pio_types[] = {
    {
        .name = TYPE_RG_PIO_BASE,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(RgPioState),
        .class_init = rg_pio_class_init,
        .abstract = true,
    }, {
        .name = TYPE_RG_PIO,
        .parent = TYPE_RG_PIO_BASE,
        .instance_init = rg_pio_init,
    }, {
        .name = TYPE_RG_R_PIO,
        .parent = TYPE_RG_PIO_BASE,
        .instance_init = rg_r_pio_init,
    }, {
        .name = TYPE_RG_NMI,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(RgNmiState),
        .instance_init = rg_nmi_init,
        .class_init = rg_nmi_class_init,
    }, {
        .name = TYPE_RG_INPUT,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(RgInputState),
        .instance_init = rg_input_init,
        .class_init = rg_input_class_init,
    },
};

DEFINE_TYPES(rg_pio_types)
