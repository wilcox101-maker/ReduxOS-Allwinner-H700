/*
 * Anbernic RG34XX-SP (Allwinner H700 / H616 family): USB.
 *
 *   rg34xxsp-usb   phy@5100400  the USB PHY control block and the four "PMU"
 *                               register groups that sit inside the EHCI/OHCI
 *                               pages (pmu0..pmu3)
 *                  usb@5100000  the MUSB dual-role controller in Allwinner's
 *                               register layout, device (gadget) side only
 *   rg34xxsp-ehci  usb@5101000  QEMU's sysbus EHCI with the Allwinner register
 *                               offsets and the one root port this controller
 *                               has; usb@5101400 is QEMU's sysbus-ohci as its
 *                               companion, as hw/arm/allwinner-r40.c wires
 *                               that pair
 *
 * The board's USB-C socket is PHY 0. That PHY is shared: REG_PHY_OTGCTL bit 0
 * routes it either to the MUSB controller or to the EHCI0/OHCI0 pair (Linux
 * phy-sun4i-usb.c sun4i_usb_phy0_reroute()). The model follows the route bit:
 * a QEMU USB device on the EHCI bus is plugged into the root port only while
 * the guest routes PHY 0 to the host controllers, and the MUSB side sees a
 * host only while it is routed to MUSB.
 *
 * What the outside world is (all of it host-settable, none of it in the
 * guest's hands):
 *   - "is there 5 V on the socket" is the AXP717's "vbus" property, which
 *     this model receives on its "vbus" line; it is not kept a second time
 *     here.
 *   - "host" (this device, default on): what a powered cable leads to.
 *     on = a USB host, which resets the bus once the gadget pulls D+ up and
 *     enumerates it; off = a charger, which never talks.
 *   - QEMU USB devices on the bus "usb-bus.0" are what is plugged in when the
 *     socket is used as a host.
 *
 * Register behaviour follows what the Linux drivers at torvalds/linux 97d73c8
 * plus the ReduxOS patches do with the blocks
 * (drivers/phy/allwinner/phy-sun4i-usb.c, drivers/usb/musb/sunxi.c,
 * musb_core.c, musb_gadget.c, musb_gadget_ep0.c, musb_regs.h); the function is
 * named next to each one. The test host behind the MUSB side resets the bus
 * and then enumerates the gadget over endpoint 0 (device descriptor,
 * SET_ADDRESS, configuration descriptor header, SET_CONFIGURATION) and stops
 * there: no class requests and no transfers on any other endpoint (see
 * rg_usb_host_step()).
 * Written from source only: nothing here was checked against hardware.
 *
 * Copyright (c) 2026 The ReduxOS project
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "qapi/error.h"
#include "hw/core/sysbus.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/usb/usb.h"
#include "hw/usb/hcd-ehci.h"
#include "hw/usb/hcd-ohci.h"
#include "migration/vmstate.h"
#include "hw/arm/rg34xxsp.h"

/*
 * sun50i-h616.dtsi: usb@5100000, phy@5100400 (phy_ctrl, pmu0..pmu3),
 * usb@5101000, usb@5101400
 */
#define H616_MUSB           0x05100000
#define H616_MUSB_SIZE      0x400
#define H616_USBPHY         0x05100400
#define H616_USBPHY_SIZE    0x24
#define H616_EHCI0          0x05101000
#define H616_OHCI0          0x05101400
#define H616_PMU_SIZE       0x14
static const hwaddr h616_pmu_base[RG_USB_NUM_PHYS] = {
    0x05101800, 0x05200800, 0x05310800, 0x05311800
};
/* GIC SPI numbers, same nodes */
#define H616_SPI_MUSB       25
#define H616_SPI_EHCI0      26
#define H616_SPI_OHCI0      27

/* ---- PHY control block: phy-sun4i-usb.c ---- */
#define REG_ISCR                0x00
/* 2 = forced low, 3 = forced high (ISCR_FORCE_ID_*) */
#define   ISCR_FORCE_ID_SHIFT       14
/* 2 = forced low, 3 = forced high (ISCR_FORCE_VBUS_*) */
#define   ISCR_FORCE_VBUS_SHIFT     12
#define REG_PHYCTL_A33          0x10    /* sun50i_h616_cfg.phyctl_offset */
#define   PHY_CTL_SIDDQ             BIT(3)
#define REG_PHY_OTGCTL          0x20
#define   OTGCTL_ROUTE_MUSB         BIT(0)
/* PMU group of each PHY */
#define REG_HCI_PHY_CTL         0x10

/*
 * ---- MUSB, Allwinner layout: sunxi.c "sunxi musb register layout" and its
 * SUNXI_MUSB_* offsets ----
 */
/* 0x00-0x17: one 32-bit FIFO port per endpoint */
#define SUNXI_MUSB_FIFO_END     0x18
#define SUNXI_MUSB_POWER        0x40
#define SUNXI_MUSB_DEVCTL       0x41
#define SUNXI_MUSB_INDEX        0x42
#define SUNXI_MUSB_VEND0        0x43
#define SUNXI_MUSB_INTRTX       0x44
#define SUNXI_MUSB_INTRRX       0x46
#define SUNXI_MUSB_INTRTXE      0x48
#define SUNXI_MUSB_INTRRXE      0x4a
#define SUNXI_MUSB_INTRUSB      0x4c
#define SUNXI_MUSB_INTRUSBE     0x50
#define SUNXI_MUSB_FRAME        0x54
/* 0x80-0x8f: endpoint registers of the endpoint INDEX selects */
#define SUNXI_MUSB_EPREGS       0x80
/* 0x90-0x97: TXFIFOSZ, TXFIFOADD, RXFIFOSZ, RXFIFOADD, indexed */
#define SUNXI_MUSB_FIFOCFG      0x90
/* 0x98-0x9f: FADDR / TXFUNCADDR .. RXHUBPORT, indexed */
#define SUNXI_MUSB_BUSCTL       0x98
#define SUNXI_MUSB_BUSCTL_END   0xa0

/* musb_regs.h */
#define MUSB_POWER_SOFTCONN     0x40
#define MUSB_POWER_HSENAB       0x20
#define MUSB_POWER_HSMODE       0x10
#define MUSB_POWER_RESET        0x08
#define MUSB_POWER_SUSPENDM     0x02
#define MUSB_POWER_RO           (MUSB_POWER_HSMODE | MUSB_POWER_RESET | \
                                 MUSB_POWER_SUSPENDM)
#define MUSB_INTR_SUSPEND       0x01
#define MUSB_INTR_RESET         0x04
#define MUSB_INTR_DISCONNECT    0x20
#define MUSB_DEVCTL_BDEVICE     0x80
#define MUSB_DEVCTL_VBUS        0x18
#define MUSB_DEVCTL_SESSION     0x01
/*
 * endpoint registers, offsets inside the indexed window (musb_regs.h
 * MUSB_TXCSR, MUSB_RXCSR)
 */
#define MUSB_TXCSR              0x02
#define MUSB_RXCSR              0x06
#define MUSB_COUNT0             0x08
/* CSR0, device side (the MUSB_CSR0_* and MUSB_CSR0_P_* values) */
#define MUSB_CSR0_RXPKTRDY      0x01
#define MUSB_CSR0_TXPKTRDY      0x02
#define MUSB_CSR0_P_SENTSTALL   0x04
#define MUSB_CSR0_P_DATAEND     0x08
#define MUSB_CSR0_P_SENDSTALL   0x20
#define MUSB_CSR0_P_SVDRXPKTRDY 0x40
#define MUSB_EP0_FIFOSIZE       64      /* musb_core.h */
/*
 * Bits of the CSR registers that only the controller sets (a packet arrived,
 * went out or failed) or that clear themselves (the FIFO flushes). The driver
 * writes them as 1 to leave them alone (MUSB_TXCSR_P_WZC_BITS,
 * MUSB_RXCSR_P_WZC_BITS) or to start a flush; with a host that moves no data on
 * these endpoints none of them ever reads 1. Endpoint 0 has its own code,
 * rg_musb_csr0_write().
 */
/* FIFONOTEMPTY, UNDERRUN, FLUSHFIFO, SENTSTALL, INCOMPTX */
#define MUSB_TXCSR_HW_BITS      0x00ae
/*
 * RXPKTRDY, FIFOFULL, OVERRUN, DATAERROR, FLUSHFIFO, SENTSTALL, INCOMPRX,
 * PID_ERR
 */
#define MUSB_RXCSR_HW_BITS      0x115f

/* INDEX values kept: ep0 + the 4 (H3 layout) or 5 endpoints */
#define RG_MUSB_EPS             6

/*
 * A host answers a new device with a bus reset after the attach debounce
 * interval, 100 ms (USB 2.0 specification 7.1.7.3, T_ATTDB), and an idle bus is
 * "suspended" after 3 ms (7.1.7.6).
 */
#define RG_USB_ATTACH_NS        (100 * SCALE_MS)
#define RG_USB_IDLE_NS          (3 * SCALE_MS)
/*
 * The model's host waits this long after the reset (USB 2.0 9.2.6.2: at least
 * 10 ms of reset recovery) and between two requests (9.2.6.3: 2 ms after
 * SET_ADDRESS).
 */
#define RG_USB_RESET_RECOVERY_NS (20 * SCALE_MS)
#define RG_USB_REQUEST_GAP_NS   (2 * SCALE_MS)
/* synthetic: the address the model's host hands out */
#define RG_USB_HOST_ADDRESS     1

/*
 * What the model's host is doing with the gadget; the value after a step is the
 * request in flight
 */
enum {
    RG_HOST_NONE,           /* no bus reset yet */
    RG_HOST_GET_DEVICE,     /* GET_DESCRIPTOR(DEVICE), 18 bytes */
    RG_HOST_SET_ADDRESS,
    /* GET_DESCRIPTOR(CONFIGURATION), the 9-byte header */
    RG_HOST_GET_CONFIG,
    RG_HOST_SET_CONFIG,
    RG_HOST_CONFIGURED,     /* done; the host stays quiet from here on */
    /* the gadget stalled a request or sent a descriptor that is not one */
    RG_HOST_FAILED,
};

OBJECT_DECLARE_SIMPLE_TYPE(RgUsbState, RG_USB)

struct RgUsbState {
    SysBusDevice parent_obj;
    MemoryRegion musb_mr, phy_mr, pmu_mr[RG_USB_NUM_PHYS];
    qemu_irq irq;
    QEMUTimer *bus_timer;
    QEMUTimer *host_timer;
    /* link: whose bus hangs on PHY 0 when it is routed to the host side */
    DeviceState *ehci;

    /* outside world */
    /* "vbus" line: 5 V on the socket (the PMIC's state) */
    bool cable;
    bool host;                  /* property: the cable leads to a USB host */
    /* property: ignore the route bit for the EHCI/OHCI port */
    bool host_port_always;
    /* property, read only: bus resets this model's host has sent */
    uint32_t bus_resets;

    /* PHY */
    uint8_t phy[H616_USBPHY_SIZE];
    uint8_t pmu[RG_USB_NUM_PHYS][H616_PMU_SIZE];

    /* MUSB */
    uint8_t power, devctl, index, vend0, intrusb, intrusbe;
    uint16_t intrtx, intrrx, intrtxe, intrrxe;
    uint8_t ep[RG_MUSB_EPS][16];
    uint8_t fifocfg[RG_MUSB_EPS][8];
    uint8_t busctl[RG_MUSB_EPS][8];
    /*
     * bytes the gadget pushed into the TX FIFOs of endpoints 1.. (they go
     * nowhere)
     */
    uint32_t fifo_written;
    /* endpoint 0: RXPKTRDY and SENTSTALL, the two bits that stay */
    uint8_t csr0;
    /* the SETUP packet waiting in FIFO 0 */
    uint8_t ep0_rx[8], ep0_rx_len, ep0_rx_pos;
    /* what the gadget loaded into FIFO 0 */
    uint8_t ep0_tx[MUSB_EP0_FIFOSIZE], ep0_tx_len;

    /* the model's host */
    uint8_t host_step;
    /* data stage of the request in flight */
    uint8_t host_in[MUSB_EP0_FIFOSIZE], host_in_len;
    /* from the device descriptor it read */
    uint16_t gadget_vid, gadget_pid;
    /* bConfigurationValue it selected */
    uint8_t gadget_config;
    bool link;                  /* the model's host sees the gadget's pull-up */
    bool bus_active;            /* reset done: the host keeps the bus alive */
    /* bus_timer is the 3 ms idle timer, not the attach timer */
    bool idle_pending;
    bool vbus_was;              /* VBUS as the core saw it at the last look */
    /* the host has reset the gadget since VBUS came up */
    bool session_used;
};

/* ---- what the PHY tells the controllers ---- */

static uint32_t rg_usb_iscr(RgUsbState *s)
{
    return ldl_le_p(&s->phy[REG_ISCR]);
}

/*
 * ID as the MUSB core sees it. sun4i_usb_phy0_set_id_detect(): "sunxi has the
 * phy id/vbus pins not connected, so we use the force bits". inferred: with
 * nothing forced the pin floats high (B device); the board DT wires no ID pin
 * to the PHY.
 */
static bool rg_usb_id_high(RgUsbState *s)
{
    return ((rg_usb_iscr(s) >> ISCR_FORCE_ID_SHIFT) & 3) != 2;
}

/*
 * VBUS as the MUSB core sees it: the force bits
 * (sun4i_usb_phy0_set_vbus_detect()). inferred: with nothing forced it is the
 * real VBUS, here the PMIC's state.
 */
static bool rg_usb_vbus_valid(RgUsbState *s)
{
    unsigned force = (rg_usb_iscr(s) >> ISCR_FORCE_VBUS_SHIFT) & 3;

    return force == 3 || (force != 2 && s->cable);
}

static bool rg_usb_route_musb(RgUsbState *s)
{
    return s->phy[REG_PHY_OTGCTL] & OTGCTL_ROUTE_MUSB;
}

/* ---- EHCI/OHCI side of PHY 0 ---- */

/*
 * Plug the QEMU USB devices of the EHCI bus into its root port, or pull them
 * out, as the route bit says. inferred from sun4i_usb_phy0_reroute() ("Host
 * mode. Route phy0 to EHCI/OHCI" / "Peripheral mode. Route phy0 to MUSB"): a
 * socket routed to MUSB is not on the host controllers' port. Limit: a device
 * added with device_add while the port is routed to MUSB attaches itself
 * (QEMU's USB core does that at realize) and stays until the next change of the
 * route bit.
 */
static void rg_usb_host_port_update(RgUsbState *s)
{
    bool plugged = s->host_port_always || !rg_usb_route_musb(s);
    BusState *qbus = s->ehci ? QLIST_FIRST(&s->ehci->child_bus) : NULL;
    USBPort *port;

    if (!qbus) {
        return;
    }
    QTAILQ_FOREACH(port, &USB_BUS(qbus)->used, next) {
        USBDevice *dev = port->dev;

        if (!dev || !qdev_is_realized(DEVICE(dev)) ||
            dev->attached == plugged) {
            continue;
        }
        if (plugged) {
            usb_device_attach(dev, NULL);
        } else {
            usb_device_detach(dev);
        }
    }
}

/* ---- MUSB, device side ---- */

static void rg_usb_host_start(RgUsbState *s);
static void rg_usb_host_stop(RgUsbState *s);

static void rg_usb_irq_update(RgUsbState *s)
{
    /*
     * sunxi_musb_interrupt() reads INTRUSB, INTRTX and INTRRX; the enables are
     * musb_enable_interrupts()
     */
    qemu_set_irq(s->irq, (s->intrusb & s->intrusbe) ||
                         (s->intrtx & s->intrtxe) || (s->intrrx & s->intrrxe));
}

static uint8_t rg_usb_devctl(RgUsbState *s)
{
    bool vbus = rg_usb_vbus_valid(s), id = rg_usb_id_high(s);
    uint8_t v = s->devctl & MUSB_DEVCTL_SESSION;

    /*
     * musb_start(): with VBUS at the top level (both bits) the driver leaves
     * SESSION alone, because "session started after ... vbus present/connect
     * IRQ, peripheral mode". inferred from that comment: as a B device the core
     * holds SESSION set while VBUS is valid.
     */
    if (id && vbus) {
        v |= MUSB_DEVCTL_SESSION;
    }
    return v | (id ? MUSB_DEVCTL_BDEVICE : 0) | (vbus ? MUSB_DEVCTL_VBUS : 0);
}

/* ---- the model's host: endpoint 0 only ---- */

static void rg_usb_ep0_clear(RgUsbState *s)
{
    s->csr0 = 0;
    s->ep0_rx_len = s->ep0_rx_pos = s->ep0_tx_len = s->host_in_len = 0;
}

static void rg_usb_host_stop(RgUsbState *s)
{
    timer_del(s->host_timer);
    s->host_step = RG_HOST_NONE;
    rg_usb_ep0_clear(s);
}

static void rg_usb_host_start(RgUsbState *s)
{
    rg_usb_ep0_clear(s);
    s->host_step = RG_HOST_GET_DEVICE;
    s->gadget_vid = s->gadget_pid = s->gadget_config = 0;
    timer_mod(s->host_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                             RG_USB_RESET_RECOVERY_NS);
}

/*
 * Send the SETUP packet of the current step (USB 2.0 chapter 9.4 standard
 * requests). The core puts it in FIFO 0 and reports it with CSR0.RXPKTRDY,
 * COUNT0 = 8 and the endpoint 0 bit of INTRTX: musb_g_ep0_irq() "case
 * MUSB_EP0_STAGE_SETUP" checks exactly these and musb_read_setup() reads the
 * FIFO.
 */
static void rg_usb_host_step(void *opaque)
{
    RgUsbState *s = opaque;
    static const uint8_t setup[][8] = {
        [RG_HOST_GET_DEVICE]  = { 0x80, 0x06, 0x00, 0x01, 0, 0, 18, 0 },
        [RG_HOST_SET_ADDRESS] = { 0x00, 0x05, RG_USB_HOST_ADDRESS, 0,
                                  0, 0, 0, 0 },
        [RG_HOST_GET_CONFIG]  = { 0x80, 0x06, 0x00, 0x02, 0, 0, 9, 0 },
        [RG_HOST_SET_CONFIG]  = { 0x00, 0x09, 0, 0, 0, 0, 0, 0 },
    };

    if (!s->bus_active || s->host_step < RG_HOST_GET_DEVICE ||
        s->host_step > RG_HOST_SET_CONFIG) {
        return;
    }
    memcpy(s->ep0_rx, setup[s->host_step], 8);
    if (s->host_step == RG_HOST_SET_CONFIG) {
        s->ep0_rx[2] = s->gadget_config;
    }
    s->ep0_rx_len = 8;
    s->ep0_rx_pos = 0;
    s->host_in_len = 0;
    s->csr0 |= MUSB_CSR0_RXPKTRDY;
    s->intrtx |= 1;
    rg_usb_irq_update(s);
}

/*
 * The control transfer of the current step ended; ok = its status stage went
 * through
 */
static void rg_usb_host_done(RgUsbState *s, bool ok)
{
    const uint8_t *d = s->host_in;

    switch (ok ? s->host_step : RG_HOST_FAILED) {
    case RG_HOST_GET_DEVICE:
        /*
         * USB 2.0 table 9-8: bLength 18, bDescriptorType 1, idVendor at 8,
         * idProduct at 10
         */
        ok = s->host_in_len == 18 && d[0] == 18 && d[1] == 1;
        s->gadget_vid = lduw_le_p(d + 8);
        s->gadget_pid = lduw_le_p(d + 10);
        break;
    case RG_HOST_GET_CONFIG:
        /* table 9-10: bLength 9, bDescriptorType 2, bConfigurationValue at 5 */
        ok = s->host_in_len == 9 && d[0] == 9 && d[1] == 2;
        s->gadget_config = d[5];
        break;
    case RG_HOST_SET_ADDRESS:
    case RG_HOST_SET_CONFIG:
        break;
    default:
        ok = false;
        break;
    }
    if (!ok) {
        s->host_step = RG_HOST_FAILED;
        return;
    }
    s->host_step++;
    if (s->host_step != RG_HOST_CONFIGURED) {
        timer_mod(s->host_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                                 RG_USB_REQUEST_GAP_NS);
    }
}

/*
 * The driver's side of a control transfer is all in the low byte of CSR0
 * (musb_gadget_ep0.c):
 *   SVDRXPKTRDY  "I have read the SETUP packet": RXPKTRDY drops
 *                (musb_read_setup() waits for it)
 *   TXPKTRDY     a data packet for the host is in the FIFO (ep0_txstate());
 *                the model's host takes it at once, the bit drops and
 *                endpoint 0 interrupts ("irq on clearing txpktrdy")
 *   DATAEND      with TXPKTRDY: that was the last data packet; without: a
 *                request with no data (musb_g_ep0_irq() ACKWAIT,
 *                musb_g_ep0_queue() "sequence #3"). Either way the status
 *                stage follows, DATAEND drops and endpoint 0 interrupts; the
 *                handler returns early while it still reads DATAEND.
 *   SENDSTALL    the request is refused: SENTSTALL is set and interrupts, the
 *                driver clears it by writing it as 0 ("I sent a stall.. need
 *                to acknowledge it now..")
 * The host never ends a transfer early, so SETUPEND never reads 1.
 */
static void rg_musb_csr0_write(RgUsbState *s, uint8_t val)
{
    bool busy = s->host_step >= RG_HOST_GET_DEVICE &&
                s->host_step <= RG_HOST_SET_CONFIG;

    if (val & MUSB_CSR0_P_SVDRXPKTRDY) {
        s->csr0 &= ~MUSB_CSR0_RXPKTRDY;
        s->ep0_rx_len = s->ep0_rx_pos = 0;
    }
    if (!(val & MUSB_CSR0_P_SENTSTALL)) {
        s->csr0 &= ~MUSB_CSR0_P_SENTSTALL;
    }
    if (val & MUSB_CSR0_P_SENDSTALL) {
        s->csr0 |= MUSB_CSR0_P_SENTSTALL;
        s->ep0_tx_len = 0;
        if (busy) {
            rg_usb_host_done(s, false);
        }
    } else if (val & MUSB_CSR0_TXPKTRDY) {
        unsigned n = MIN(s->ep0_tx_len, sizeof(s->host_in) - s->host_in_len);

        memcpy(s->host_in + s->host_in_len, s->ep0_tx, n);
        s->host_in_len += n;
        s->ep0_tx_len = 0;
        if (busy && (val & MUSB_CSR0_P_DATAEND)) {
            rg_usb_host_done(s, true);
        }
    } else if (val & MUSB_CSR0_P_DATAEND) {
        if (busy) {
            rg_usb_host_done(s, true);
        }
    } else {
        return;
    }
    s->intrtx |= 1;
    rg_usb_irq_update(s);
}

/*
 * Once the gadget's D+ pull-up (POWER.SOFTCONN, musb_pullup()) has been visible
 * for the debounce time the host resets the bus, and the core reports that as
 * INTRUSB.RESET with POWER.HSMODE telling the speed (musb_g_reset() reads
 * both). From then on it keeps the bus alive (no suspend).
 */
static void rg_usb_bus_reset(RgUsbState *s)
{
    s->bus_active = true;
    s->session_used = true;
    s->bus_resets++;
    s->power &= ~(MUSB_POWER_HSMODE | MUSB_POWER_SUSPENDM);
    if (s->power & MUSB_POWER_HSENAB) {
        /* the model's host is a high-speed one */
        s->power |= MUSB_POWER_HSMODE;
    }
    /*
     * a bus reset returns the device to address 0; sunxi_musb_interrupt() also
     * writes FADDR 0 itself
     */
    s->busctl[0][0] = 0;
    s->intrusb |= MUSB_INTR_RESET;
    rg_usb_irq_update(s);
    rg_usb_host_start(s);
}

static void rg_usb_bus_timer(void *opaque)
{
    RgUsbState *s = opaque;

    if (s->idle_pending) {
        /*
         * The host is gone but, with VBUS forced valid by the PHY driver, the
         * session is not over: the core only sees the bus go idle
         * (musb_handle_intr_suspend(): "We also come here if the cable is
         * removed"). inferred: SUSPENDM follows, as the bit's name says.
         */
        s->idle_pending = false;
        if (!s->link) {
            s->power |= MUSB_POWER_SUSPENDM;
            s->intrusb |= MUSB_INTR_SUSPEND;
            rg_usb_irq_update(s);
        }
    } else if (s->link && !s->bus_active) {
        rg_usb_bus_reset(s);
    }
}

/*
 * Work out again whether the model's host sees this gadget; call after any
 * input changed
 */
static void rg_usb_link_update(RgUsbState *s)
{
    bool vbus = rg_usb_vbus_valid(s);
    /*
     * inferred: PHYCTL.SIDDQ holds PHY 0 powered down (sun4i_usb_phy_init()
     * clears it on phy 0 for siddq_in_base SoCs before anything else works,
     * sun4i_usb_phy_exit() sets it again).
     */
    bool phy_on = !(s->phy[REG_PHYCTL_A33] & PHY_CTL_SIDDQ);
    bool link = s->cable && s->host && phy_on && rg_usb_route_musb(s) &&
                vbus && rg_usb_id_high(s) && (s->power & MUSB_POWER_SOFTCONN);

    if (s->vbus_was && !vbus && s->session_used) {
        /*
         * Session end. musb_handle_intr_disconnect() takes DISCONNECT in
         * B_PERIPHERAL / B_IDLE and calls musb_g_disconnect(), whose comment is
         * "called when VBUS drops below session threshold". Only reachable when
         * the PHY driver has a VBUS source to follow (usb0_vbus_power-supply or
         * usb0_vbus_det-gpios); without one it forces VBUS valid for good.
         * Model choice: reported only for a session in which the host had reset
         * the gadget, so that the PHY driver's first ISCR writes during boot
         * raise nothing.
         */
        s->session_used = false;
        s->intrusb |= MUSB_INTR_DISCONNECT;
        rg_usb_irq_update(s);
    }
    s->vbus_was = vbus;
    if (link == s->link) {
        return;
    }
    s->link = link;
    if (link) {
        s->idle_pending = false;
        timer_mod(s->bus_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                                RG_USB_ATTACH_NS);
        return;
    }
    timer_del(s->bus_timer);
    s->idle_pending = false;
    if (!s->bus_active) {
        return;
    }
    s->bus_active = false;
    rg_usb_host_stop(s);
    s->power &= ~MUSB_POWER_HSMODE;
    if (vbus && (s->power & MUSB_POWER_SOFTCONN)) {
        /* the gadget is still there, the host is not: the bus goes idle */
        s->idle_pending = true;
        timer_mod(s->bus_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                                RG_USB_IDLE_NS);
    }
}

static uint64_t rg_musb_read(void *opaque, hwaddr offset, unsigned size)
{
    RgUsbState *s = opaque;
    unsigned idx = MIN(s->index, RG_MUSB_EPS - 1);

    if (offset < SUNXI_MUSB_FIFO_END) {
        /*
         * musb_read_fifo(): FIFO 0 holds the SETUP packet; nothing ever arrives
         * on the others
         */
        if (offset < 4 && s->ep0_rx_pos < s->ep0_rx_len) {
            return s->ep0_rx[s->ep0_rx_pos++];
        }
        return 0;
    }
    switch (offset) {
    case SUNXI_MUSB_POWER:
        return s->power;
    case SUNXI_MUSB_DEVCTL:
        return rg_usb_devctl(s);
    case SUNXI_MUSB_INDEX:
        return s->index;
    case SUNXI_MUSB_VEND0:
        return s->vend0;
    case SUNXI_MUSB_INTRTX ... SUNXI_MUSB_INTRTX + 1:
        return extract32(s->intrtx, (offset & 1) * 8, 8);
    case SUNXI_MUSB_INTRRX ... SUNXI_MUSB_INTRRX + 1:
        return extract32(s->intrrx, (offset & 1) * 8, 8);
    case SUNXI_MUSB_INTRTXE ... SUNXI_MUSB_INTRTXE + 1:
        return extract32(s->intrtxe, (offset & 1) * 8, 8);
    case SUNXI_MUSB_INTRRXE ... SUNXI_MUSB_INTRRXE + 1:
        return extract32(s->intrrxe, (offset & 1) * 8, 8);
    case SUNXI_MUSB_INTRUSB:
        return s->intrusb;
    case SUNXI_MUSB_INTRUSBE:
        return s->intrusbe;
    case SUNXI_MUSB_FRAME ... SUNXI_MUSB_FRAME + 1:
        return 0;                           /* no SOF counting */
    case SUNXI_MUSB_EPREGS ... SUNXI_MUSB_FIFOCFG - 1:
        if (idx == 0 && offset == SUNXI_MUSB_EPREGS + MUSB_TXCSR) {
            return s->csr0;
        }
        if (idx == 0 && offset == SUNXI_MUSB_EPREGS + MUSB_COUNT0) {
            return s->ep0_rx_len - s->ep0_rx_pos;
        }
        return s->ep[idx][offset - SUNXI_MUSB_EPREGS];
    case SUNXI_MUSB_FIFOCFG ... SUNXI_MUSB_BUSCTL - 1:
        return s->fifocfg[idx][offset - SUNXI_MUSB_FIFOCFG];
    case SUNXI_MUSB_BUSCTL ... SUNXI_MUSB_BUSCTL_END - 1:
        return s->busctl[idx][offset - SUNXI_MUSB_BUSCTL];
    default:
        /*
         * the rest of the INTR and control words (0x4d-0x4f, 0x51-0x53,
         * 0x56-0x57) reads 0
         */
        if (offset < SUNXI_MUSB_POWER || offset >= 0x58) {
            qemu_log_mask(LOG_UNIMP, "rg34xxsp-usb: musb read 0x%" HWADDR_PRIx
                          "\n", offset);
        }
        return 0;
    }
}

static void rg_musb_write(void *opaque, hwaddr offset, uint64_t val,
                          unsigned size)
{
    RgUsbState *s = opaque;
    unsigned idx = MIN(s->index, RG_MUSB_EPS - 1);
    unsigned shift = (offset & 1) * 8, reg;
    uint16_t hw;

    if (offset < SUNXI_MUSB_FIFO_END) {
        /*
         * musb_write_fifo(): one data byte per byte written, whatever the
         * access width
         */
        if (offset >= 4) {
            s->fifo_written++;              /* accepted, never sent */
        } else if (s->ep0_tx_len < sizeof(s->ep0_tx)) {
            s->ep0_tx[s->ep0_tx_len++] = val;
        }
        return;
    }
    switch (offset) {
    case SUNXI_MUSB_POWER:
        /*
         * musb_start(), musb_pullup(): ISOUPDATE, SOFTCONN, HSENAB, ENSUSPEND,
         * RESUME come from the driver
         */
        s->power = (val & ~MUSB_POWER_RO) | (s->power & MUSB_POWER_RO);
        rg_usb_link_update(s);
        break;
    case SUNXI_MUSB_DEVCTL:
        /*
         * musb_start() / musb_stop() / sunxi_musb_work(): only SESSION is the
         * driver's to set here
         */
        s->devctl = val & MUSB_DEVCTL_SESSION;
        break;
    case SUNXI_MUSB_INDEX:
        s->index = val & 0xf;               /* musb_ep_select() */
        break;
    case SUNXI_MUSB_VEND0:
        /* sunxi_musb_init(): SUNXI_MUSB_VEND0_PIO_MODE */
        s->vend0 = val;
        break;
    /*
     * sunxi_musb_interrupt() writes back what it read: the three status
     * registers are write-1-to-clear
     */
    case SUNXI_MUSB_INTRTX ... SUNXI_MUSB_INTRTX + 1:
        s->intrtx &= ~(val << shift);
        rg_usb_irq_update(s);
        break;
    case SUNXI_MUSB_INTRRX ... SUNXI_MUSB_INTRRX + 1:
        s->intrrx &= ~(val << shift);
        rg_usb_irq_update(s);
        break;
    case SUNXI_MUSB_INTRUSB:
        s->intrusb &= ~val;
        rg_usb_irq_update(s);
        break;
    case SUNXI_MUSB_INTRTXE ... SUNXI_MUSB_INTRTXE + 1:
        s->intrtxe = deposit32(s->intrtxe, shift, 8, val);
        rg_usb_irq_update(s);
        break;
    case SUNXI_MUSB_INTRRXE ... SUNXI_MUSB_INTRRXE + 1:
        s->intrrxe = deposit32(s->intrrxe, shift, 8, val);
        rg_usb_irq_update(s);
        break;
    case SUNXI_MUSB_INTRUSBE:
        s->intrusbe = val;
        rg_usb_irq_update(s);
        break;
    case SUNXI_MUSB_FRAME ... SUNXI_MUSB_FRAME + 1:
        break;
    case SUNXI_MUSB_EPREGS ... SUNXI_MUSB_FIFOCFG - 1:
        reg = (offset - SUNXI_MUSB_EPREGS) & ~1;
        if (idx == 0 && reg == MUSB_TXCSR) {
            if (shift == 0) {
                rg_musb_csr0_write(s, val);
            } else if (val & 0x01) {
                /* MUSB_CSR0_FLUSHFIFO (0x0100), self-clearing */
                s->ep0_tx_len = 0;
            }
            break;
        }
        hw = !idx ? 0 : reg == MUSB_TXCSR ? MUSB_TXCSR_HW_BITS :
             reg == MUSB_RXCSR ? MUSB_RXCSR_HW_BITS : 0;
        s->ep[idx][offset - SUNXI_MUSB_EPREGS] = val & ~(hw >> shift);
        break;
    case SUNXI_MUSB_FIFOCFG ... SUNXI_MUSB_BUSCTL - 1:
        /* fifo_setup() */
        s->fifocfg[idx][offset - SUNXI_MUSB_FIFOCFG] = val;
        break;
    case SUNXI_MUSB_BUSCTL ... SUNXI_MUSB_BUSCTL_END - 1:
        s->busctl[idx][offset - SUNXI_MUSB_BUSCTL] = val;
        break;
    default:
        if (offset < SUNXI_MUSB_POWER || offset >= 0x58) {
            qemu_log_mask(LOG_UNIMP, "rg34xxsp-usb: musb write 0x%" HWADDR_PRIx
                          " = 0x%" PRIx64 "\n", offset, val);
        }
        break;
    }
}

/*
 * The drivers use readb, readw and readl on all three blocks; QEMU hands them
 * over a byte at a time
 */
#define RG_USB_OPS(name)                                                \
    static const MemoryRegionOps name##_ops = {                         \
        .read = name##_read,                                            \
        .write = name##_write,                                          \
        .endianness = DEVICE_LITTLE_ENDIAN,                             \
        .valid = { .min_access_size = 1, .max_access_size = 4 },        \
        .impl = { .min_access_size = 1, .max_access_size = 1 },         \
    }

RG_USB_OPS(rg_musb);

/*
 * ---- PHY control block and PMU groups: register files; ISCR, PHYCTL and
 * OTGCTL have an effect ----
 */

static uint64_t rg_phy_read(void *opaque, hwaddr offset, unsigned size)
{
    RgUsbState *s = opaque;

    return s->phy[offset];
}

static void rg_phy_write(void *opaque, hwaddr offset, uint64_t val,
                         unsigned size)
{
    RgUsbState *s = opaque;

    s->phy[offset] = val;
    if (offset == REG_PHY_OTGCTL) {
        rg_usb_host_port_update(s);         /* sun4i_usb_phy0_reroute() */
    }
    /*
     * sun4i_usb_phy0_update_iscr(), sun4i_usb_phy_init() (SIDDQ),
     * sun4i_usb_phy0_reroute()
     */
    rg_usb_link_update(s);
}

RG_USB_OPS(rg_phy);

static uint64_t rg_pmu_read(void *opaque, hwaddr offset, unsigned size)
{
    uint8_t *pmu = opaque;

    return pmu[offset];
}

static void rg_pmu_write(void *opaque, hwaddr offset, uint64_t val,
                         unsigned size)
{
    uint8_t *pmu = opaque;

    /*
     * sun4i_usb_phy_passby() sets and clears the AHB burst and ULPI bypass bits
     * at +0x00; sun4i_usb_phy_init() clears SIDDQ at +0x10, and for the H616
     * (needs_phy2_siddq) in PHY 2's group as well, whichever PHY is being
     * started. Nothing in the model depends on them.
     */
    pmu[offset] = val;
}

RG_USB_OPS(rg_pmu);

/* ---- device ---- */

static void rg_usb_vbus_in(void *opaque, int n, int level)
{
    RgUsbState *s = opaque;

    s->cable = level;
    rg_usb_link_update(s);
}

static void rg_usb_set_host(Object *obj, bool value, Error **errp)
{
    RgUsbState *s = RG_USB(obj);

    s->host = value;
    if (qdev_is_realized(DEVICE(s))) {
        rg_usb_link_update(s);
    }
}

static bool rg_usb_get_host(Object *obj, Error **errp)
{
    return RG_USB(obj)->host;
}

/*
 * What the model's host has got out of the gadget so far, for a test on the
 * QEMU side
 */
static char *rg_usb_get_gadget(Object *obj, Error **errp)
{
    RgUsbState *s = RG_USB(obj);
    static const char * const step[] = {
        [RG_HOST_NONE] = "none",
        [RG_HOST_GET_DEVICE] = "reset", [RG_HOST_SET_ADDRESS] = "reset",
        [RG_HOST_GET_CONFIG] = "addressed", [RG_HOST_SET_CONFIG] = "addressed",
        [RG_HOST_CONFIGURED] = "configured", [RG_HOST_FAILED] = "failed",
    };

    if (s->host_step <= RG_HOST_GET_DEVICE) {
        return g_strdup(step[s->host_step]);
    }
    return g_strdup_printf("%s %04x:%04x config %u", step[s->host_step],
                           s->gadget_vid, s->gadget_pid, s->gadget_config);
}

static void rg_usb_reset_hold(Object *obj, ResetType type)
{
    RgUsbState *s = RG_USB(obj);

    timer_del(s->bus_timer);
    rg_usb_host_stop(s);
    memset(s->phy, 0, sizeof(s->phy));
    memset(s->pmu, 0, sizeof(s->pmu));
    /*
     * inferred: the PHYs come up powered down (SIDDQ set): the driver clears
     * the bit in the control block for PHY 0 and in the PMU group for every PHY
     * before it uses them. The other reset values are not known from the open
     * sources; they are 0 here, and the driver writes each field it needs. That
     * leaves PHY 0 routed to the host controllers until the driver says
     * otherwise.
     */
    s->phy[REG_PHYCTL_A33] = PHY_CTL_SIDDQ;
    for (int i = 0; i < RG_USB_NUM_PHYS; i++) {
        s->pmu[i][REG_HCI_PHY_CTL] = PHY_CTL_SIDDQ;
    }
    s->power = s->devctl = s->index = s->vend0 = s->intrusb = s->intrusbe = 0;
    s->intrtx = s->intrrx = s->intrtxe = s->intrrxe = 0;
    memset(s->ep, 0, sizeof(s->ep));
    memset(s->fifocfg, 0, sizeof(s->fifocfg));
    memset(s->busctl, 0, sizeof(s->busctl));
    s->fifo_written = 0;
    s->link = s->bus_active = s->idle_pending = false;
    s->vbus_was = s->session_used = false;
    /*
     * s->cable, s->host, bus_resets and what the host last read from a gadget
     * belong to the outside world
     */
}

static void rg_usb_reset_exit(Object *obj, ResetType type)
{
    RgUsbState *s = RG_USB(obj);

    qemu_set_irq(s->irq, 0);
    rg_usb_host_port_update(s);
}

static void rg_usb_realize(DeviceState *dev, Error **errp)
{
    RgUsbState *s = RG_USB(dev);
    SysBusDevice *sbd = SYS_BUS_DEVICE(dev);

    memory_region_init_io(&s->musb_mr, OBJECT(s), &rg_musb_ops, s,
                          "rg34xxsp-musb", H616_MUSB_SIZE);
    sysbus_init_mmio(sbd, &s->musb_mr);
    memory_region_init_io(&s->phy_mr, OBJECT(s), &rg_phy_ops, s,
                          "rg34xxsp-usb-phy", H616_USBPHY_SIZE);
    sysbus_init_mmio(sbd, &s->phy_mr);
    for (int i = 0; i < RG_USB_NUM_PHYS; i++) {
        g_autofree char *name = g_strdup_printf("rg34xxsp-usb-pmu%d", i);

        memory_region_init_io(&s->pmu_mr[i], OBJECT(s), &rg_pmu_ops, s->pmu[i],
                              name, H616_PMU_SIZE);
        sysbus_init_mmio(sbd, &s->pmu_mr[i]);
    }
    sysbus_init_irq(sbd, &s->irq);
    qdev_init_gpio_in_named(dev, rg_usb_vbus_in, "vbus", 1);
    s->bus_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, rg_usb_bus_timer, s);
    s->host_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, rg_usb_host_step, s);
}

static int rg_usb_post_load(void *opaque, int version_id)
{
    rg_usb_irq_update(opaque);
    return 0;
}

static const VMStateDescription vmstate_rg_usb = {
    .name = TYPE_RG_USB,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = rg_usb_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(cable, RgUsbState),
        VMSTATE_BOOL(host, RgUsbState),
        VMSTATE_UINT32(bus_resets, RgUsbState),
        VMSTATE_UINT8_ARRAY(phy, RgUsbState, H616_USBPHY_SIZE),
        VMSTATE_UINT8_2DARRAY(pmu, RgUsbState, RG_USB_NUM_PHYS, H616_PMU_SIZE),
        VMSTATE_UINT8(power, RgUsbState),
        VMSTATE_UINT8(devctl, RgUsbState),
        VMSTATE_UINT8(index, RgUsbState),
        VMSTATE_UINT8(vend0, RgUsbState),
        VMSTATE_UINT8(intrusb, RgUsbState),
        VMSTATE_UINT8(intrusbe, RgUsbState),
        VMSTATE_UINT16(intrtx, RgUsbState),
        VMSTATE_UINT16(intrrx, RgUsbState),
        VMSTATE_UINT16(intrtxe, RgUsbState),
        VMSTATE_UINT16(intrrxe, RgUsbState),
        VMSTATE_UINT8_2DARRAY(ep, RgUsbState, RG_MUSB_EPS, 16),
        VMSTATE_UINT8_2DARRAY(fifocfg, RgUsbState, RG_MUSB_EPS, 8),
        VMSTATE_UINT8_2DARRAY(busctl, RgUsbState, RG_MUSB_EPS, 8),
        VMSTATE_UINT32(fifo_written, RgUsbState),
        VMSTATE_BOOL(link, RgUsbState),
        VMSTATE_BOOL(bus_active, RgUsbState),
        VMSTATE_BOOL(idle_pending, RgUsbState),
        VMSTATE_BOOL(vbus_was, RgUsbState),
        VMSTATE_BOOL(session_used, RgUsbState),
        VMSTATE_TIMER_PTR(bus_timer, RgUsbState),
        VMSTATE_UINT8(csr0, RgUsbState),
        VMSTATE_UINT8_ARRAY(ep0_rx, RgUsbState, 8),
        VMSTATE_UINT8(ep0_rx_len, RgUsbState),
        VMSTATE_UINT8(ep0_rx_pos, RgUsbState),
        VMSTATE_UINT8_ARRAY(ep0_tx, RgUsbState, MUSB_EP0_FIFOSIZE),
        VMSTATE_UINT8(ep0_tx_len, RgUsbState),
        VMSTATE_UINT8(host_step, RgUsbState),
        VMSTATE_UINT8_ARRAY(host_in, RgUsbState, MUSB_EP0_FIFOSIZE),
        VMSTATE_UINT8(host_in_len, RgUsbState),
        VMSTATE_UINT16(gadget_vid, RgUsbState),
        VMSTATE_UINT16(gadget_pid, RgUsbState),
        VMSTATE_UINT8(gadget_config, RgUsbState),
        VMSTATE_TIMER_PTR(host_timer, RgUsbState),
        VMSTATE_END_OF_LIST()
    }
};

static const Property rg_usb_props[] = {
    DEFINE_PROP_LINK("ehci", RgUsbState, ehci, TYPE_DEVICE, DeviceState *),
    DEFINE_PROP_BOOL("host-port-always", RgUsbState, host_port_always, false),
};

static void rg_usb_init(Object *obj)
{
    RgUsbState *s = RG_USB(obj);

    s->host = true;
    object_property_add_uint32_ptr(obj, "bus-resets", &s->bus_resets,
                                   OBJ_PROP_FLAG_READ);
    object_property_add_uint32_ptr(obj, "fifo-written", &s->fifo_written,
                                   OBJ_PROP_FLAG_READ);
}

static void rg_usb_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->realize = rg_usb_realize;
    dc->vmsd = &vmstate_rg_usb;
    rc->phases.hold = rg_usb_reset_hold;
    rc->phases.exit = rg_usb_reset_exit;
    device_class_set_props(dc, rg_usb_props);
    object_class_property_add_bool(klass, "host", rg_usb_get_host,
                                   rg_usb_set_host);
    object_class_property_set_description(klass, "host",
        "what a powered cable leads to: on = a USB host (resets the bus when "
        "the gadget connects and enumerates it), off = a charger");
    object_class_property_add_str(klass, "gadget", rg_usb_get_gadget, NULL);
    object_class_property_set_description(klass, "gadget",
        "read only: how far the model's host got with the gadget: none, reset, "
        "addressed, configured or failed, then idVendor:idProduct and the "
        "configuration value it read");
    object_class_property_set_description(klass, "host-port-always",
        "keep QEMU USB devices plugged into the EHCI/OHCI port whatever "
        "REG_PHY_OTGCTL routes PHY 0 to (not what the SoC does; for exercising "
        "the host controllers under a peripheral-only DT)");
}

/*
 * EHCI: Allwinner register offsets as QEMU's aw-h3-ehci-usb (hcd-ehci-
 * sysbus.c), one root port
 */
static void rg_ehci_class_init(ObjectClass *klass, const void *data)
{
    SysBusEHCIClass *sec = SYS_BUS_EHCI_CLASS(klass);

    sec->capsbase = 0x0;
    sec->opregbase = 0x10;
    sec->portnr = 1;
}

static const TypeInfo rg_usb_types[] = {
    {
        .name = TYPE_RG_USB,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(RgUsbState),
        .instance_init = rg_usb_init,
        .class_init = rg_usb_class_init,
    },
    {
        .name = TYPE_RG_EHCI,
        .parent = TYPE_SYS_BUS_EHCI,
        .class_init = rg_ehci_class_init,
    },
};

DEFINE_TYPES(rg_usb_types)

/* ---- board wiring, kept here so that the machine file needs one line ---- */

void rg34xxsp_usb_create(Object *machine, DeviceState *gic, DeviceState *pmic)
{
    DeviceState *ehci, *ohci, *usb;
    SysBusDevice *sbd;

    /*
     * EHCI0 with OHCI0 as its companion on the same root port:
     * hw/arm/allwinner-r40.c does the same
     */
    ehci = qdev_new(TYPE_RG_EHCI);
    object_property_add_child(machine, "ehci", OBJECT(ehci));
    qdev_prop_set_bit(ehci, "companion-enable", true);
    sysbus_realize_and_unref(SYS_BUS_DEVICE(ehci), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(ehci), 0, H616_EHCI0);
    sysbus_connect_irq(SYS_BUS_DEVICE(ehci), 0,
                       qdev_get_gpio_in(gic, H616_SPI_EHCI0));

    ohci = qdev_new(TYPE_SYSBUS_OHCI);
    object_property_add_child(machine, "ohci", OBJECT(ohci));
    qdev_prop_set_string(ohci, "masterbus",
                         QLIST_FIRST(&ehci->child_bus)->name);
    qdev_prop_set_uint32(ohci, "num-ports", 1);
    sysbus_realize_and_unref(SYS_BUS_DEVICE(ohci), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(ohci), 0, H616_OHCI0);
    sysbus_connect_irq(SYS_BUS_DEVICE(ohci), 0,
                       qdev_get_gpio_in(gic, H616_SPI_OHCI0));

    /* PHY control, the PMU groups of all four PHYs, MUSB */
    usb = qdev_new(TYPE_RG_USB);
    object_property_add_child(machine, "usb-otg", OBJECT(usb));
    object_property_set_link(OBJECT(usb), "ehci", OBJECT(ehci), &error_fatal);
    sbd = SYS_BUS_DEVICE(usb);
    sysbus_realize_and_unref(sbd, &error_fatal);
    sysbus_mmio_map(sbd, 0, H616_MUSB);
    sysbus_mmio_map(sbd, 1, H616_USBPHY);
    for (int i = 0; i < RG_USB_NUM_PHYS; i++) {
        sysbus_mmio_map(sbd, 2 + i, h616_pmu_base[i]);
    }
    sysbus_connect_irq(sbd, 0, qdev_get_gpio_in(gic, H616_SPI_MUSB));
    /*
     * 5 V on the socket is the PMIC's VBUS input: one state, kept in the AXP717
     * model
     */
    qdev_connect_gpio_out_named(pmic, "vbus", 0,
                                qdev_get_gpio_in_named(usb, "vbus", 0));
}
