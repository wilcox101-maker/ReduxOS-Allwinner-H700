/*
 * Anbernic RG34XX-SP: the Bluetooth half of the Realtek RTL8821CS combo chip, as UART1 sees it,
 * and the DesignWare APB UART registers of UART1 that lie past the 16550 core.
 *
 * The device tree (ReduxOS board DT, node serial@5000400/bluetooth) says:
 *   compatible "realtek,rtl8821cs-bt", "realtek,rtl8723bs-bt"; enable-gpios PG19, device-wake-gpios PG17,
 *   host-wake-gpios PG16, all active high; no supply and no clock in the node; the UART has
 *   uart-has-rtscts and is "allwinner,sun50i-h616-uart", "snps,dw-apb-uart".
 * The model answers what the ReduxOS kernel (torvalds/linux 97d73c8) does with that chip:
 *   drivers/bluetooth/hci_h5.c   three-wire UART link, Realtek open/setup sequence
 *   drivers/bluetooth/btrtl.c    chip identification, firmware download, baud rate change
 *   net/bluetooth/hci_sync.c     controller initialisation; replies sized as net/bluetooth/hci_event.c
 *                                (hci_cc_table) and include/net/bluetooth/hci.h (struct hci_rp_*) expect,
 *                                which are the Bluetooth Core Specification's (v4.2 Vol 2 Part E) fields
 *   drivers/tty/serial/8250/8250_dw.c, 8250_dwlib.c   the UART side
 *
 * What is modelled:
 *  - Power and reset from the enable pad: the chip is silent and deaf while the pad is low, loses all
 *    state on a low level, and needs "boot-ms" after the rising edge before it listens.
 *  - The UART line settings the chip expects (115200 8E1 after reset, the rate of vendor command 0xfc17
 *    after that); bytes sent or received with other settings are lost and counted.
 *  - Three-wire link: SLIP framing, header checksum, SYNC/CONFIG handshake, sequence and acknowledge
 *    numbers, sliding window, the optional CRC, WAKEUP/WOKEN.
 *  - HCI: the Realtek vendor commands of btrtl.c, the commands of the table rg_bt_cmds below, and
 *    "unknown HCI command" for everything else. There is no radio: inquiry ends empty, paging times
 *    out, LE scanning reports nothing, LE connection attempts stay pending until cancelled.
 *  - UART1's DW APB registers past the 16550 core that 8250_dw touches.
 *
 * What is not modelled:
 *  - Any radio, link, ACL/SCO/ISO data (counted and dropped), pairing, link keys, LE advertising on air.
 *  - Retransmission of unacknowledged three-wire packets (the emulated wire loses nothing while both
 *    ends agree on the line settings), the chip's own SYNC/CONFIG requests and its low-power SLEEP
 *    message, out-of-frame software flow control.
 *  - RTS/CTS: CTS towards the SoC stays asserted and the SoC's RTS is not looked at; QEMU's serial core
 *    already takes bytes only when its FIFO has room.
 *  - device-wake only records its level; host-wake stays low (hci_h5.c uses neither for data flow).
 *  - The firmware patch is counted, not executed or kept; only the version word the driver appends to
 *    it is read (see rg_bt_fw_end()).
 *  - The DW APB UART "busy" refusal of LCR writes (8250_dw.c dw8250_idle_enter() works around it on
 *    hardware; the 16550 core here never reports busy for longer than a register write).
 * No vendor or stock material: every constant is from the Linux files named beside it, the Bluetooth
 * Core Specification, or is made up here and marked "synthetic". Desk work: nothing here was compared
 * with the device.
 *
 * Copyright (c) 2026 The ReduxOS project
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "qemu/bitops.h"
#include "qemu/bswap.h"
#include "qemu/fifo8.h"
#include "chardev/char.h"
#include "chardev/char-serial.h"
#include "hw/core/qdev.h"
#include "hw/core/sysbus.h"
#include "hw/core/boards.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/char/serial.h"
#include "hw/char/serial-mm.h"
#include "hw/arm/rg34xxsp.h"
#include "migration/vmstate.h"
#include "system/address-spaces.h"
#include "system/system.h"

/* ================= UART1: DesignWare APB registers past the 16550 core ================= */

/*
 * serial_mm covers the eight 16550 registers (0x00..0x1f with reg-shift 2). Linux 8250_dw touches these
 * beyond them (8250_dwlib.h offsets, 8250_dw.c dw8250_idle_enter()/dw8250_handle_irq(),
 * 8250_dwlib.c dw8250_setup_port()):
 *   0x7c  USR    (DW_UART_USR 0x1f << reg-shift) read: bit 0 BUSY
 *   0xb4  RE_EN  written 1, read back, written 0: non-zero read-back selects hardware RS485
 *   0xc0  DLF    written ~0, read back: non-zero read-back selects the fractional divider
 *   0xf8  UCV    read (debug print only)     0xf4  CPR  read: 0 means "no parameter register", the port
 *                                                  is then autodetected and gets no DMA (dw8250_probe())
 *   0xa8  DMASA  written only with the RZ/N1 quirk, not on this SoC
 * inferred: RE_EN, DLF, UCV and CPR read 0 here, as they did while the region was unimplemented; that is
 * the configuration the mainline H616 boards run with (no RS485, integer divider, autodetected 16550A),
 * and it was not checked against the SoC manual or the device.
 */
#define DW_EXT_BASE     0x20
#define DW_EXT_SIZE     0x3e0
#define DW_USR          0x7c
#define DW_DMASA        0xa8
#define DW_RE_EN        0xb4
#define DW_DLF          0xc0
#define DW_CPR          0xf4
#define DW_UCV          0xf8
/*
 * USR bits: BUSY is the only one Linux names (8250_dwlib.h DW_UART_USR_BUSY). inferred: TFNF, TFE, RFNE
 * and RFF (bits 1..4) are the DW_apb_uart status bits as remembered from the public databook, not
 * re-read for this work; no driver at the ReduxOS pin reads them.
 */
#define DW_USR_BUSY     BIT(0)
#define DW_USR_TFNF     BIT(1)
#define DW_USR_TFE      BIT(2)
#define DW_USR_RFNE     BIT(3)
#define DW_USR_RFF      BIT(4)
/* 16550 LSR bits (hw/char/serial.c keeps its own copies private) */
#define LSR_DR          0x01
#define LSR_THRE        0x20
#define LSR_TEMT        0x40

#define TYPE_RG_DWUART_EXT "rg34xxsp-dwuart-ext"
OBJECT_DECLARE_SIMPLE_TYPE(RgDwUartExtState, RG_DWUART_EXT)

struct RgDwUartExtState {
    SysBusDevice parent_obj;
    MemoryRegion iomem;
    SerialMM *uart;            /* the 16550 core whose state USR reports */
};

static uint64_t rg_dwuart_ext_read(void *opaque, hwaddr offset, unsigned size)
{
    RgDwUartExtState *s = opaque;
    SerialState *ss = &s->uart->serial;
    uint32_t v = 0;

    switch (offset + DW_EXT_BASE) {
    case DW_USR:
        /* busy = a character is still in the transmit shift register (8250_dw.c waits for it to go) */
        v |= (ss->lsr & LSR_TEMT) ? 0 : DW_USR_BUSY;
        v |= fifo8_is_full(&ss->xmit_fifo) ? 0 : DW_USR_TFNF;
        v |= (ss->lsr & LSR_THRE) ? DW_USR_TFE : 0;
        v |= (ss->lsr & LSR_DR) ? DW_USR_RFNE : 0;
        v |= fifo8_is_full(&ss->recv_fifo) ? DW_USR_RFF : 0;
        break;
    case DW_RE_EN:
    case DW_DLF:
    case DW_CPR:
    case DW_UCV:
        break;
    default:
        qemu_log_mask(LOG_UNIMP, "%s: read of register 0x%03x\n", TYPE_RG_DWUART_EXT,
                      (unsigned)offset + DW_EXT_BASE);
        break;
    }
    return v;
}

static void rg_dwuart_ext_write(void *opaque, hwaddr offset, uint64_t val, unsigned size)
{
    switch (offset + DW_EXT_BASE) {
    case DW_RE_EN:
    case DW_DLF:
    case DW_DMASA:
        break;                  /* not present: the value does not stick */
    default:
        qemu_log_mask(LOG_UNIMP, "%s: write of register 0x%03x = 0x%08x\n", TYPE_RG_DWUART_EXT,
                      (unsigned)offset + DW_EXT_BASE, (unsigned)val);
        break;
    }
}

static const MemoryRegionOps rg_dwuart_ext_ops = {
    .read = rg_dwuart_ext_read,
    .write = rg_dwuart_ext_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
    .impl.min_access_size = 4,
};

static void rg_dwuart_ext_realize(DeviceState *dev, Error **errp)
{
    RgDwUartExtState *s = RG_DWUART_EXT(dev);

    if (!s->uart) {
        error_setg(errp, "%s: link property 'uart' is not set", TYPE_RG_DWUART_EXT);
        return;
    }
    memory_region_init_io(&s->iomem, OBJECT(s), &rg_dwuart_ext_ops, s, TYPE_RG_DWUART_EXT, DW_EXT_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->iomem);
}

static const Property rg_dwuart_ext_props[] = {
    DEFINE_PROP_LINK("uart", RgDwUartExtState, uart, TYPE_SERIAL_MM, SerialMM *),
};

static void rg_dwuart_ext_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->realize = rg_dwuart_ext_realize;
    device_class_set_props(dc, rg_dwuart_ext_props);
    /* no state of its own: every register is derived or reads 0 */
}

/* ================= the RTL8821CS Bluetooth controller ================= */

#define TYPE_RG_BT "rg34xxsp-bt"
OBJECT_DECLARE_SIMPLE_TYPE(RgBtState, RG_BT)

#define TYPE_RG_BT_CHARDEV "chardev-rg34xxsp-bt"
OBJECT_DECLARE_SIMPLE_TYPE(RgBtChardev, RG_BT_CHARDEV)

struct RgBtChardev {
    Chardev parent;
    RgBtState *bt;
};

/* hci_h5.c: H5_MAX_LEN = 4 byte header + 12-bit length + 2 bytes CRC */
#define H5_MAX_LEN          (4 + 0xfff + 2)
#define H5_PKT_ACK          0       /* hci_h5.c HCI_3WIRE_ACK_PKT */
#define H5_PKT_CMD          1       /* hci.h HCI_COMMAND_PKT */
#define H5_PKT_ACL          2
#define H5_PKT_SCO          3
#define H5_PKT_EVENT        4
#define H5_PKT_ISO          5
#define H5_PKT_LINK         15      /* hci_h5.c HCI_3WIRE_LINK_PKT */
#define SLIP_DELIMITER      0xc0    /* hci_h5.c SLIP_* */
#define SLIP_ESC            0xdb
#define SLIP_ESC_DELIM      0xdc
#define SLIP_ESC_ESC        0xdd
/* inferred: the largest window the chip offers is what hci_h5.c asks for (H5_TX_WIN_MAX 4) */
#define RG_BT_TX_WIN_MAX    4

enum { RG_BT_LINK_UNINIT, RG_BT_LINK_INIT, RG_BT_LINK_ACTIVE };

/*
 * What identifies an RTL8821CS to btrtl.c: ic_id_table entry "8821CS" matches lmp_subver
 * RTL_ROM_LMP_8821A (0x8821), hci_rev 0x000c, hci_ver 0x08 on HCI_UART. lmp_ver 0x08 goes with hci_ver
 * 0x08 (both mean Core 4.2). Manufacturer 0x005d is Realtek Semiconductor's Bluetooth SIG company
 * identifier (public assigned-numbers list).
 */
#define RTL_ROM_LMP_SUBVER  0x8821
#define RTL_ROM_HCI_REV     0x000c
#define RTL_HCI_VER         0x08
#define RTL_MANUFACTURER    0x005d
/* btrtl.c: RTL_CHIP_SUBVER, RTL_CHIP_REV, RTL_SEC_PROJ addresses of vendor command 0xfc61 */
#define RTL_REG_SUBVER      0x80280438u
#define RTL_REG_REV         0x8028043au
#define RTL_REG_SEC_PROJ    0xb000ada4u
#define RTL_CONFIG_MAGIC    0x8723ab55u     /* btrtl.c */
#define RTL_FRAG_LEN        252             /* btrtl.h */

/* Bluetooth Core Specification Vol 2 Part D error codes */
#define HCI_OK                  0x00
#define HCI_ERR_UNKNOWN_CMD     0x01
#define HCI_ERR_NO_CONNECTION   0x02
#define HCI_ERR_PAGE_TIMEOUT    0x04
#define HCI_ERR_CMD_DISALLOWED  0x0c
#define HCI_ERR_INVALID_PARAMS  0x12

/* hci.h event codes */
#define HCI_EV_INQUIRY_COMPLETE 0x01
#define HCI_EV_CONN_COMPLETE    0x03
#define HCI_EV_REMOTE_NAME      0x07
#define HCI_EV_CMD_COMPLETE     0x0e
#define HCI_EV_CMD_STATUS       0x0f
#define HCI_EV_LE_META          0x3e
#define HCI_EV_LE_CONN_COMPLETE 0x01

/*
 * synthetic: the device address. A made-up value with the "locally administered" bit set so that it can
 * never be taken for a Realtek-assigned or a real unit's address: 02:52:47:33:34:53 ("RG34S").
 * HCI carries it least significant byte first.
 */
static const uint8_t rg_bt_bdaddr[6] = { 0x53, 0x34, 0x33, 0x47, 0x52, 0x02 };
#define RG_BT_BDADDR_STR "02:52:47:33:34:53"
/* synthetic: the name a controller reports before the host writes one */
#define RG_BT_DEFAULT_NAME "RTL8821CS (ReduxOS model)"

/*
 * synthetic: LMP feature page 0. The real chip's mask was not read from a device; this is a plausible
 * Core 4.2 dual-mode set, written with the bit names of include/net/bluetooth/hci.h (LMP_*).
 */
static const uint8_t rg_bt_lmp_features[8] = {
    0x01 | 0x02 | 0x04 | 0x08 | 0x10 | 0x20 | 0x80, /* 3SLOT 5SLOT ENCRYPT SOFFSET TACCURACY RSWITCH SNIFF */
    0x02,                                           /* RSSI */
    0x04,                                           /* PCONTROL */
    0x02 | 0x04 | 0x40,                             /* EDR_2M EDR_3M RSSI_INQ */
    0x40 | 0x80,                                    /* LE EDR_3SLOT */
    0x01 | 0x04,                                    /* EDR_5SLOT PAUSE_ENC */
    0x01 | 0x02 | 0x08,                             /* EXT_INQ SIMUL_LE_BR SIMPLE_PAIR */
    0x01 | 0x02 | 0x80,                             /* LSTO INQ_TX_PWR EXTFEATURES */
};
/* synthetic: LE feature page: LE Encryption only (hci.h HCI_LE_ENCRYPTION) */
static const uint8_t rg_bt_le_features[8] = { 0x01 };
/* synthetic: LE supported states: all 42 combinations Core 4.2 defines (Vol 2 Part E 7.8.27) */
static const uint8_t rg_bt_le_states[8] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0x03 };
/* synthetic buffer sizes (struct hci_rp_read_buffer_size, hci_rp_le_read_buffer_size) */
#define RG_BT_ACL_MTU       1021
#define RG_BT_SCO_MTU       255
#define RG_BT_ACL_PKTS      8
#define RG_BT_SCO_PKTS      8
#define RG_BT_LE_MTU        27
#define RG_BT_LE_PKTS       8
#define RG_BT_ACCEPT_LIST   32

#define RG_BT_OUT_SIZE      16384   /* wire bytes waiting for room in the UART's receive FIFO */
#define RG_BT_EVQ_SIZE      8192    /* events waiting for the three-wire window */
#define RG_BT_TAIL_SIZE     512     /* see rg_bt_fw_end() */

enum { RG_BT_PAGE_NONE, RG_BT_PAGE_CONN, RG_BT_PAGE_NAME };

struct RgBtState {
    SysBusDevice parent_obj;
    Chardev *chr;               /* backend of UART1; the SoC's transmit data arrives in chr_write */
    qemu_irq host_wake;
    QEMUTimer *boot_timer;
    QEMUTimer *baud_timer;
    QEMUTimer *inquiry_timer;
    QEMUTimer *page_timer;

    /* properties */
    uint32_t boot_ms;
    uint32_t baud_switch_us;
    uint8_t rom_version;
    bool crc_capable;
    bool enable_stuck_low;

    /* pads; kept across reset, like every outside-world level of this machine */
    bool enable_pad;
    bool device_wake_pad;
    /* what the SoC's UART is set to (CHR_IOCTL_SERIAL_SET_PARAMS) */
    uint32_t uart_baud;
    uint8_t uart_parity;
    uint8_t uart_data_bits;

    /* chip state, lost whenever enable is low */
    bool powered;               /* enable is high */
    bool ready;                 /* boot time is over */
    uint32_t chip_baud;
    uint32_t next_baud;
    bool baud_after_reply;     /* 0xfc17 taken: the switch waits until its reply has left */
    /* three-wire link */
    uint8_t link;
    uint8_t tx_seq;             /* sequence number of the next reliable packet */
    uint8_t rx_seq;             /* sequence number expected next = acknowledge number to send */
    uint8_t peer_ack;           /* last acknowledge number received */
    uint8_t tx_win;
    bool crc_on;
    bool ack_due;
    bool rx_in_frame;
    bool rx_esc;
    uint32_t rx_len;
    uint8_t rx_buf[H5_MAX_LEN];
    uint32_t out_len;
    uint8_t out[RG_BT_OUT_SIZE];
    uint32_t evq_len;
    uint8_t evq[RG_BT_EVQ_SIZE];
    /* firmware download */
    bool fw_loading;
    bool fw_loaded;
    uint8_t fw_next_index;
    uint32_t fw_version;
    uint32_t tail_len;
    uint8_t tail[RG_BT_TAIL_SIZE];
    /* HCI controller state (Core 4.2 Vol 2 Part E 6.x configuration parameters) */
    uint8_t name[248];
    uint8_t eir[241];
    uint8_t cod[3];
    uint8_t iac_lap[3];
    uint8_t event_mask[8];
    uint8_t event_mask2[8];
    uint8_t le_event_mask[8];
    uint8_t le_random_addr[6];
    uint8_t page_bdaddr[6];
    uint8_t le_conn_peer[7];
    uint16_t voice;
    uint16_t page_timeout;
    uint16_t ca_timeout;
    uint16_t link_policy;
    uint16_t page_scan_interval, page_scan_window;
    uint16_t inq_scan_interval, inq_scan_window;
    uint8_t scan_enable, auth_enable, inquiry_mode, inq_scan_type, page_scan_type;
    uint8_t ssp_mode, le_host, le_simul;
    int8_t inq_tx_power;
    uint8_t le_scan_enable, le_adv_enable;
    uint8_t page_kind;
    bool inquiring;
    bool le_connecting;

    /* counters for a test; not hardware, kept across reset */
    uint32_t fw_fragments;
    uint32_t fw_bytes;
    uint32_t fw_seq_errors;
    uint32_t n_commands;
    uint32_t n_unknown;
    uint32_t n_data;
    uint32_t n_lost_rx;
    uint32_t n_lost_tx;
    uint32_t n_bad_frames;
    uint32_t n_power_ups;
    uint32_t last_opcode;
    uint32_t last_unknown;
};

static void rg_bt_pump(RgBtState *s);

/* ---- UART line ---- */

/*
 * hci_h5.c h5_btrtl_open(): "Devices always start with these fixed parameters": no flow control, even
 * parity, 115200. inferred: a 3 % rate tolerance, the usual limit for an asynchronous receiver; the SoC's
 * divisor gives 115384 for 115200 (24 MHz / 16 / 13).
 */
static bool rg_bt_line_ok(RgBtState *s)
{
    uint64_t diff = s->uart_baud > s->chip_baud ? s->uart_baud - s->chip_baud : s->chip_baud - s->uart_baud;

    return s->uart_parity == 'E' && s->uart_data_bits == 8 && diff * 100 <= (uint64_t)s->chip_baud * 3;
}

static void rg_bt_flush(RgBtState *s)
{
    while (s->out_len) {
        int room = qemu_chr_be_can_write(s->chr);
        uint32_t n = MIN((uint32_t)MAX(room, 0), s->out_len);
        uint8_t chunk[64];

        if (!rg_bt_line_ok(s)) {
            /* sent at a rate or parity the SoC's UART is not set to: garbage there, nothing here */
            s->n_lost_tx += s->out_len;
            s->out_len = 0;
            return;
        }
        if (!n) {
            return;             /* chr_accept_input calls back when the FIFO has room */
        }
        n = MIN(n, sizeof(chunk));
        memcpy(chunk, s->out, n);
        s->out_len -= n;
        memmove(s->out, s->out + n, s->out_len);
        qemu_chr_be_write(s->chr, chunk, n);
    }
    if (s->baud_after_reply && !s->evq_len) {
        /* the reply to 0xfc17 has left at the old rate: count the chip's switch time from here */
        s->baud_after_reply = false;
        timer_mod(s->baud_timer, qemu_clock_get_us(QEMU_CLOCK_VIRTUAL) + s->baud_switch_us);
    }
}

static void rg_bt_out_byte(RgBtState *s, uint8_t c)
{
    if (s->out_len < RG_BT_OUT_SIZE) {
        s->out[s->out_len++] = c;
    } else {
        s->n_lost_tx++;
    }
}

/* hci_h5.c h5_slip_one_byte() */
static void rg_bt_slip_byte(RgBtState *s, uint8_t c)
{
    if (c == SLIP_DELIMITER) {
        rg_bt_out_byte(s, SLIP_ESC);
        rg_bt_out_byte(s, SLIP_ESC_DELIM);
    } else if (c == SLIP_ESC) {
        rg_bt_out_byte(s, SLIP_ESC);
        rg_bt_out_byte(s, SLIP_ESC_ESC);
    } else {
        rg_bt_out_byte(s, c);
    }
}

/*
 * The data integrity check of hci_h5.c h5_rx_crc()/h5_prepare_pkt(): lib/crc-ccitt.c crc_ccitt() (the
 * bit-reflected polynomial 0x8408, here bit by bit) from 0xffff over header and payload, then
 * bitrev16(), sent high byte first.
 */
static uint16_t rg_bt_crc(const uint8_t *hdr, const uint8_t *data, unsigned len)
{
    uint16_t crc = 0xffff;
    unsigned i, b;

    for (i = 0; i < 4 + len; i++) {
        crc ^= i < 4 ? hdr[i] : data[i - 4];
        for (b = 0; b < 8; b++) {
            crc = (crc & 1) ? (crc >> 1) ^ 0x8408 : crc >> 1;
        }
    }
    return revbit16(crc);
}

/* One three-wire packet onto the wire: header as hci_h5.c h5_prepare_pkt() builds and H5_HDR_* reads it */
static void rg_bt_h5_send(RgBtState *s, uint8_t type, const uint8_t *data, unsigned len)
{
    bool reliable = type == H5_PKT_EVENT || type == H5_PKT_ACL;
    uint8_t hdr[4];
    unsigned i;

    hdr[0] = s->rx_seq << 3;
    s->ack_due = false;
    if (reliable) {
        hdr[0] |= 0x80 | (s->crc_on ? 0x40 : 0) | s->tx_seq;
        s->tx_seq = (s->tx_seq + 1) & 7;
    }
    hdr[1] = type | ((len & 0x0f) << 4);
    hdr[2] = len >> 4;
    hdr[3] = ~(hdr[0] + hdr[1] + hdr[2]);

    rg_bt_out_byte(s, SLIP_DELIMITER);
    for (i = 0; i < 4; i++) {
        rg_bt_slip_byte(s, hdr[i]);
    }
    for (i = 0; i < len; i++) {
        rg_bt_slip_byte(s, data[i]);
    }
    if (hdr[0] & 0x40) {
        uint16_t crc = rg_bt_crc(hdr, data, len);

        rg_bt_slip_byte(s, crc >> 8);
        rg_bt_slip_byte(s, crc & 0xff);
    }
    rg_bt_out_byte(s, SLIP_DELIMITER);
}

/* Send queued events while the window negotiated in CONFIG has room, then any acknowledgement still due */
static void rg_bt_pump(RgBtState *s)
{
    while (s->link == RG_BT_LINK_ACTIVE && s->evq_len >= 2 &&
           ((s->tx_seq - s->peer_ack) & 7) < s->tx_win) {
        unsigned len = lduw_le_p(s->evq);

        rg_bt_h5_send(s, H5_PKT_EVENT, s->evq + 2, len);
        s->evq_len -= 2 + len;
        memmove(s->evq, s->evq + 2 + len, s->evq_len);
    }
    if (s->ack_due) {
        rg_bt_h5_send(s, H5_PKT_ACK, NULL, 0);
    }
    rg_bt_flush(s);
}

/* ---- HCI events ---- */

/* Core 4.2 Vol 2 Part E 7.3.1: an event is only sent while its bit in the event mask is set */
static bool rg_bt_event_enabled(RgBtState *s, uint8_t evt)
{
    if (evt == HCI_EV_CMD_COMPLETE || evt == HCI_EV_CMD_STATUS) {
        return true;            /* not maskable */
    }
    return extract64(ldq_le_p(s->event_mask), evt - 1, 1);
}

static void rg_bt_event(RgBtState *s, uint8_t evt, const uint8_t *p, unsigned len)
{
    uint8_t *q = s->evq + s->evq_len;

    assert(len <= 255);
    if (!rg_bt_event_enabled(s, evt)) {
        return;
    }
    if (s->evq_len + 4 + len > RG_BT_EVQ_SIZE) {
        s->n_lost_tx += 2 + len;        /* the host stopped acknowledging */
        return;
    }
    stw_le_p(q, 2 + len);
    q[2] = evt;
    q[3] = len;
    if (len) {
        memcpy(q + 4, p, len);
    }
    s->evq_len += 4 + len;
}

/* Command Complete (7.7.14): Num_HCI_Command_Packets 1, the opcode, the return parameters */
static void rg_bt_cc(RgBtState *s, uint16_t op, const uint8_t *rp, unsigned len)
{
    uint8_t ev[255];

    assert(len <= sizeof(ev) - 3);
    ev[0] = 1;
    stw_le_p(ev + 1, op);
    if (len) {
        memcpy(ev + 3, rp, len);
    }
    rg_bt_event(s, HCI_EV_CMD_COMPLETE, ev, 3 + len);
}

static void rg_bt_cc_status(RgBtState *s, uint16_t op, uint8_t status)
{
    rg_bt_cc(s, op, &status, 1);
}

/* Command Status (7.7.15): status, Num_HCI_Command_Packets 1, the opcode */
static void rg_bt_cs(RgBtState *s, uint16_t op, uint8_t status)
{
    uint8_t ev[4] = { status, 1 };

    stw_le_p(ev + 2, op);
    rg_bt_event(s, HCI_EV_CMD_STATUS, ev, sizeof(ev));
}

/* ---- HCI controller ---- */

/* HCI_Reset (7.3.2): configuration parameters back to their defaults (the values 6.x names) */
static void rg_bt_hci_reset(RgBtState *s)
{
    static const uint8_t default_event_mask[8] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0x1f };    /* 7.3.1 */
    static const uint8_t default_le_event_mask[8] = { 0x1f };                              /* 7.8.1 */
    static const uint8_t giac[3] = { 0x33, 0x8b, 0x9e };                                   /* 0x9e8b33 */

    timer_del(s->inquiry_timer);
    timer_del(s->page_timer);
    memset(s->name, 0, sizeof(s->name));
    strcpy((char *)s->name, RG_BT_DEFAULT_NAME);
    memset(s->eir, 0, sizeof(s->eir));
    memset(s->cod, 0, sizeof(s->cod));
    memcpy(s->iac_lap, giac, 3);
    memcpy(s->event_mask, default_event_mask, 8);
    memset(s->event_mask2, 0, 8);
    memcpy(s->le_event_mask, default_le_event_mask, 8);
    memset(s->le_random_addr, 0, 6);
    s->voice = 0x0060;
    s->page_timeout = 0x2000;
    s->ca_timeout = 0x1f40;
    s->link_policy = 0;
    s->page_scan_interval = 0x0800;
    s->page_scan_window = 0x0012;
    s->inq_scan_interval = 0x1000;
    s->inq_scan_window = 0x0012;
    s->scan_enable = s->auth_enable = s->inquiry_mode = s->inq_scan_type = s->page_scan_type = 0;
    s->ssp_mode = s->le_host = s->le_simul = 0;
    s->inq_tx_power = 0;
    s->le_scan_enable = s->le_adv_enable = 0;
    s->page_kind = RG_BT_PAGE_NONE;
    s->inquiring = false;
    s->le_connecting = false;
}

/*
 * The commands the controller knows. "octet"/"bit" is the command's place in Supported Commands
 * (Core 4.2 Vol 2 Part E 6.27); Read Local Supported Commands is built from this table, so the
 * controller declares exactly what it answers. hci_sync.c tests several of these bits before it sends
 * the command (5.4, 6.5, 6.7, 8.0, 13.0, 22.2, 25.6, 26.6, 26.7); inferred: the other positions are
 * written from the specification's table as remembered and were not cross-checked against a second
 * source. "plen" is the shortest valid parameter block (struct hci_cp_* in hci.h).
 */
typedef struct RgBtCmd {
    uint16_t op;
    uint8_t plen;
    uint8_t octet, bit;
} RgBtCmd;

static const RgBtCmd rg_bt_cmds[] = {
    { 0x0401, 5, 0, 0 },    /* Inquiry */
    { 0x0402, 0, 0, 1 },    /* Inquiry Cancel */
    { 0x0405, 13, 0, 4 },   /* Create Connection */
    { 0x0408, 6, 0, 7 },    /* Create Connection Cancel */
    { 0x0419, 10, 2, 3 },   /* Remote Name Request */
    { 0x041a, 6, 2, 4 },    /* Remote Name Request Cancel */
    { 0x080e, 0, 5, 3 },    /* Read Default Link Policy Settings */
    { 0x080f, 2, 5, 4 },    /* Write Default Link Policy Settings */
    { 0x0c01, 8, 5, 6 },    /* Set Event Mask */
    { 0x0c03, 0, 5, 7 },    /* Reset */
    { 0x0c05, 1, 6, 0 },    /* Set Event Filter */
    { 0x0c0d, 7, 6, 5 },    /* Read Stored Link Key */
    { 0x0c12, 7, 6, 7 },    /* Delete Stored Link Key */
    { 0x0c13, 248, 7, 0 },  /* Write Local Name */
    { 0x0c14, 0, 7, 1 },    /* Read Local Name */
    { 0x0c15, 0, 7, 2 },    /* Read Connection Accept Timeout */
    { 0x0c16, 2, 7, 3 },    /* Write Connection Accept Timeout */
    { 0x0c17, 0, 7, 4 },    /* Read Page Timeout */
    { 0x0c18, 2, 7, 5 },    /* Write Page Timeout */
    { 0x0c19, 0, 7, 6 },    /* Read Scan Enable */
    { 0x0c1a, 1, 7, 7 },    /* Write Scan Enable */
    { 0x0c1b, 0, 8, 0 },    /* Read Page Scan Activity */
    { 0x0c1c, 4, 8, 1 },    /* Write Page Scan Activity */
    { 0x0c1d, 0, 8, 2 },    /* Read Inquiry Scan Activity */
    { 0x0c1e, 4, 8, 3 },    /* Write Inquiry Scan Activity */
    { 0x0c1f, 0, 8, 4 },    /* Read Authentication Enable */
    { 0x0c20, 1, 8, 5 },    /* Write Authentication Enable */
    { 0x0c23, 0, 9, 0 },    /* Read Class of Device */
    { 0x0c24, 3, 9, 1 },    /* Write Class of Device */
    { 0x0c25, 0, 9, 2 },    /* Read Voice Setting */
    { 0x0c26, 2, 9, 3 },    /* Write Voice Setting */
    { 0x0c33, 7, 10, 6 },   /* Host Buffer Size */
    { 0x0c38, 0, 11, 2 },   /* Read Number Of Supported IAC */
    { 0x0c39, 0, 11, 3 },   /* Read Current IAC LAP */
    { 0x0c3a, 4, 11, 4 },   /* Write Current IAC LAP */
    { 0x0c42, 0, 12, 4 },   /* Read Inquiry Scan Type */
    { 0x0c43, 1, 12, 5 },   /* Write Inquiry Scan Type */
    { 0x0c44, 0, 12, 6 },   /* Read Inquiry Mode */
    { 0x0c45, 1, 12, 7 },   /* Write Inquiry Mode */
    { 0x0c46, 0, 13, 0 },   /* Read Page Scan Type */
    { 0x0c47, 1, 13, 1 },   /* Write Page Scan Type */
    { 0x0c51, 0, 17, 0 },   /* Read Extended Inquiry Response */
    { 0x0c52, 241, 17, 1 }, /* Write Extended Inquiry Response */
    { 0x0c55, 0, 17, 5 },   /* Read Simple Pairing Mode */
    { 0x0c56, 1, 17, 6 },   /* Write Simple Pairing Mode */
    { 0x0c58, 0, 18, 0 },   /* Read Inquiry Response Transmit Power Level */
    { 0x0c59, 1, 18, 1 },   /* Write Inquiry Transmit Power Level */
    { 0x0c63, 8, 22, 2 },   /* Set Event Mask Page 2 */
    { 0x0c6c, 0, 24, 5 },   /* Read LE Host Support */
    { 0x0c6d, 2, 24, 6 },   /* Write LE Host Support */
    { 0x1001, 0, 14, 3 },   /* Read Local Version Information */
    { 0x1002, 0, 14, 4 },   /* Read Local Supported Commands */
    { 0x1003, 0, 14, 5 },   /* Read Local Supported Features */
    { 0x1004, 1, 14, 6 },   /* Read Local Extended Features */
    { 0x1005, 0, 14, 7 },   /* Read Buffer Size */
    { 0x1009, 0, 15, 1 },   /* Read BD_ADDR */
    { 0x2001, 8, 25, 0 },   /* LE Set Event Mask */
    { 0x2002, 0, 25, 1 },   /* LE Read Buffer Size */
    { 0x2003, 0, 25, 2 },   /* LE Read Local Supported Features */
    { 0x2005, 6, 25, 4 },   /* LE Set Random Address */
    { 0x2006, 15, 25, 5 },  /* LE Set Advertising Parameters */
    { 0x2007, 0, 25, 6 },   /* LE Read Advertising Channel Tx Power */
    { 0x2008, 32, 25, 7 },  /* LE Set Advertising Data */
    { 0x2009, 32, 26, 0 },  /* LE Set Scan Response Data */
    { 0x200a, 1, 26, 1 },   /* LE Set Advertise Enable */
    { 0x200b, 7, 26, 2 },   /* LE Set Scan Parameters */
    { 0x200c, 2, 26, 3 },   /* LE Set Scan Enable */
    { 0x200d, 25, 26, 4 },  /* LE Create Connection */
    { 0x200e, 0, 26, 5 },   /* LE Create Connection Cancel */
    { 0x200f, 0, 26, 6 },   /* LE Read White List Size */
    { 0x2010, 0, 26, 7 },   /* LE Clear White List */
    { 0x2011, 7, 27, 0 },   /* LE Add Device To White List */
    { 0x2012, 7, 27, 1 },   /* LE Remove Device From White List */
    { 0x201c, 0, 28, 3 },   /* LE Read Supported States */
};

static const RgBtCmd *rg_bt_find_cmd(uint16_t op)
{
    for (unsigned i = 0; i < ARRAY_SIZE(rg_bt_cmds); i++) {
        if (rg_bt_cmds[i].op == op) {
            return &rg_bt_cmds[i];
        }
    }
    return NULL;
}

/* btrtl.c btrtl_convert_baudrate(): the chip's rate word and the rate it stands for */
static uint32_t rg_bt_rtl_baud(uint32_t word)
{
    switch (word) {
    case 0x0252a00a: return 230400;
    case 0x05f75004: return 921600;
    case 0x00005004: return 1000000;
    case 0x04928002:
    case 0x01128002: return 1500000;
    case 0x00005002: return 2000000;
    case 0x0000b001: return 2500000;
    case 0x04928001: return 3000000;
    case 0x052a6001: return 3500000;
    case 0x00005001: return 4000000;
    case 0x0252c014:
    default:         return 115200;
    }
}

/*
 * End of a firmware download. btrtl.c rtlbt_parse_firmware() "write[s] the version at the end" of the
 * patch, btrtl_setup_rtl8723b() appends the config file (struct rtl_vendor_config: magic, length), and
 * rtl_download_firmware() then prints Read Local Version's hci_rev and lmp_subver as "fw version".
 * inferred from those three: a patched chip reports the version word's high half as hci_rev and its low
 * half as lmp_subver. Only the last RG_BT_TAIL_SIZE bytes of the stream are looked at, to find that word
 * in front of the config block (or at the very end when there is none); they are wiped afterwards.
 */
static void rg_bt_fw_end(RgBtState *s)
{
    uint32_t end = s->tail_len;

    for (int pos = (int)s->tail_len - 6; pos >= 4; pos--) {
        if (ldl_le_p(s->tail + pos) == RTL_CONFIG_MAGIC &&
            pos + 6 + lduw_le_p(s->tail + pos + 4) == s->tail_len) {
            end = pos;
            break;
        }
    }
    s->fw_version = end >= 4 ? ldl_le_p(s->tail + end - 4) : 0;
    s->fw_loading = false;
    s->fw_loaded = true;
    memset(s->tail, 0, sizeof(s->tail));
    s->tail_len = 0;
}

static void rg_bt_baud_timer(void *opaque)
{
    RgBtState *s = opaque;

    if (s->ready) {
        s->chip_baud = s->next_baud;
    }
}

/* The Realtek vendor commands btrtl.c and hci_h5.c send */
static bool rg_bt_vendor(RgBtState *s, uint16_t op, const uint8_t *p, unsigned len)
{
    uint8_t rp[3] = { HCI_OK };

    switch (op) {
    case 0xfc61:
        /*
         * btrtl_vendor_read_reg16(): parameters { 0x10, 32-bit address }, reply status + 16 bits.
         * RTL_CHIP_SUBVER and RTL_CHIP_REV are the ROM's identity (they are what tells an RTL8822B
         * family chip apart before any firmware runs); RTL_SEC_PROJ's first byte is the key id, 0 on a
         * chip without secure boot, which is what lets the driver load the config file.
         * inferred: other addresses answer "invalid parameters".
         */
        if (len < 5 || p[0] != 0x10) {
            rp[0] = HCI_ERR_INVALID_PARAMS;
        } else if (ldl_le_p(p + 1) == RTL_REG_SUBVER) {
            stw_le_p(rp + 1, RTL_ROM_LMP_SUBVER);
        } else if (ldl_le_p(p + 1) == RTL_REG_REV) {
            stw_le_p(rp + 1, RTL_ROM_HCI_REV);
        } else if (ldl_le_p(p + 1) == RTL_REG_SEC_PROJ) {
            stw_le_p(rp + 1, 0);
        } else {
            rp[0] = HCI_ERR_INVALID_PARAMS;
        }
        rg_bt_cc(s, op, rp, 3);
        return true;
    case 0xfc6d:
        /* rtl_read_rom_version(): struct rtl_rom_version_evt { status, version } */
        rp[1] = s->rom_version;
        rg_bt_cc(s, op, rp, 2);
        return true;
    case 0xfc17:
        /*
         * h5_btrtl_setup(): the rate word of the config file; the reply still comes at the old rate,
         * then the driver waits 10 to 20 ms ("Give the device some time to set up the new baudrate")
         * before it changes its own UART. inferred: the chip changes "baud-switch-us" after the reply,
         * late enough for the host's acknowledgement of that reply and inside the driver's wait.
         * The time counts from the reply's last byte, not from the command: when the SoC's receive
         * FIFO is full the reply waits in the chip, and a switch while it waits would cut it off
         * (seen on the desk: the driver's "command 0xfc17 tx timeout", one byte lost).
         */
        if (len < 4) {
            rg_bt_cc_status(s, op, HCI_ERR_INVALID_PARAMS);
            return true;
        }
        s->next_baud = rg_bt_rtl_baud(ldl_le_p(p));
        timer_del(s->baud_timer);
        rg_bt_cc_status(s, op, HCI_OK);
        s->baud_after_reply = true;     /* rg_bt_flush() arms the timer once the reply is out */
        return true;
    case 0xfc20: {
        /*
         * rtl_download_firmware(): struct rtl_download_cmd { index, data[up to 252] }; index counts
         * 0, 1 .. 0x7f, 1 .. 0x7f, ..., bit 7 marks the last fragment. Reply struct
         * rtl_download_response { status, index }. The data is counted and dropped.
         */
        uint8_t index;
        unsigned n;

        if (len < 1 || len > 1 + RTL_FRAG_LEN) {
            rp[0] = HCI_ERR_INVALID_PARAMS;
            rg_bt_cc(s, op, rp, 2);
            return true;
        }
        index = p[0];
        n = len - 1;
        if (!s->fw_loading) {
            s->fw_loading = true;
            s->fw_loaded = false;
            s->fw_next_index = 0;
            s->fw_fragments = s->fw_bytes = s->fw_seq_errors = 0;
            s->tail_len = 0;
        }
        if ((index & 0x7f) != s->fw_next_index) {
            s->fw_seq_errors++;
        }
        s->fw_next_index = (index & 0x7f) == 0x7f ? 1 : (index & 0x7f) + 1;
        s->fw_fragments++;
        s->fw_bytes += n;
        if (n >= RG_BT_TAIL_SIZE) {
            memcpy(s->tail, p + 1 + n - RG_BT_TAIL_SIZE, RG_BT_TAIL_SIZE);
            s->tail_len = RG_BT_TAIL_SIZE;
        } else {
            unsigned keep = MIN(s->tail_len, RG_BT_TAIL_SIZE - n);

            memmove(s->tail, s->tail + s->tail_len - keep, keep);
            memcpy(s->tail + keep, p + 1, n);
            s->tail_len = keep + n;
        }
        if (index & 0x80) {
            rg_bt_fw_end(s);
        }
        rp[1] = index;
        rg_bt_cc(s, op, rp, 2);
        return true;
    }
    case 0xfc66:
        /*
         * btrtl_initialize(): sent without waiting for a reply when the version read does not match
         * any known chip, to make a chip drop a firmware it kept across a warm boot.
         * inferred: the chip forgets its patch and answers like any command.
         */
        s->fw_loaded = false;
        s->fw_version = 0;
        rg_bt_cc_status(s, op, HCI_OK);
        return true;
    default:
        return false;
    }
}

static void rg_bt_page_timer(void *opaque)
{
    RgBtState *s = opaque;
    uint8_t ev[255] = { HCI_ERR_PAGE_TIMEOUT };

    if (s->page_kind == RG_BT_PAGE_CONN) {
        /* struct hci_ev_conn_complete: status, handle, bdaddr, link type 1 (ACL), encryption off */
        memcpy(ev + 3, s->page_bdaddr, 6);
        ev[9] = 1;
        rg_bt_event(s, HCI_EV_CONN_COMPLETE, ev, 11);
    } else if (s->page_kind == RG_BT_PAGE_NAME) {
        /* struct hci_ev_remote_name: status, bdaddr, name[248] */
        memcpy(ev + 1, s->page_bdaddr, 6);
        rg_bt_event(s, HCI_EV_REMOTE_NAME, ev, 255);
    }
    s->page_kind = RG_BT_PAGE_NONE;
    rg_bt_pump(s);
}

static void rg_bt_inquiry_timer(void *opaque)
{
    RgBtState *s = opaque;
    uint8_t status = HCI_OK;

    /* Inquiry Complete (7.7.1): nobody answered, which is not an error */
    s->inquiring = false;
    rg_bt_event(s, HCI_EV_INQUIRY_COMPLETE, &status, 1);
    rg_bt_pump(s);
}

/* LE Meta event, LE Connection Complete (7.7.65.1, struct hci_ev_le_conn_complete) with a failure status */
static void rg_bt_le_conn_failed(RgBtState *s, uint8_t status)
{
    uint8_t ev[19] = { HCI_EV_LE_CONN_COMPLETE, status };

    ev[5] = s->le_conn_peer[0];
    memcpy(ev + 6, s->le_conn_peer + 1, 6);
    if (ldq_le_p(s->le_event_mask) & 1) {
        rg_bt_event(s, HCI_EV_LE_META, ev, sizeof(ev));
    }
}

static void rg_bt_hci_command(RgBtState *s, const uint8_t *pkt, unsigned pktlen)
{
    uint8_t rp[255] = { HCI_OK };
    const RgBtCmd *c;
    const uint8_t *p = pkt + 3;
    unsigned len, n = 1;
    uint16_t op;
    int64_t now_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

    if (pktlen < 3 || pktlen != 3u + pkt[2]) {
        s->n_bad_frames++;
        return;
    }
    op = lduw_le_p(pkt);
    len = pkt[2];
    s->n_commands++;
    s->last_opcode = op;

    if ((op >> 10) == 0x3f && rg_bt_vendor(s, op, p, len)) {
        return;
    }
    c = rg_bt_find_cmd(op);
    if (!c) {
        /*
         * Core 4.2 Vol 2 Part E 4.4 / Part D 2.1: a command the controller does not know is answered,
         * with the Unknown HCI Command error; hci_event.c hci_cmd_status_evt() completes the request.
         */
        s->n_unknown++;
        s->last_unknown = op;
        rg_bt_cs(s, op, HCI_ERR_UNKNOWN_CMD);
        return;
    }
    if (len < c->plen) {
        rg_bt_cc_status(s, op, HCI_ERR_INVALID_PARAMS);
        return;
    }

    switch (op) {
    case 0x0401:    /* Inquiry: LAP[3], Inquiry_Length in 1.28 s units, Num_Responses */
        if (s->inquiring) {
            rg_bt_cs(s, op, HCI_ERR_CMD_DISALLOWED);
            return;
        }
        s->inquiring = true;
        timer_mod(s->inquiry_timer, now_ns + (int64_t)MAX(p[3], 1) * 1280 * SCALE_MS);
        rg_bt_cs(s, op, HCI_OK);
        return;
    case 0x0402:    /* Inquiry Cancel: only valid while an inquiry runs */
        if (!s->inquiring) {
            rp[0] = HCI_ERR_CMD_DISALLOWED;
        }
        s->inquiring = false;
        timer_del(s->inquiry_timer);
        break;
    case 0x0405:    /* Create Connection: nobody answers the page, so it ends after the page timeout */
    case 0x0419:    /* Remote Name Request: likewise */
        if (s->page_kind != RG_BT_PAGE_NONE) {
            rg_bt_cs(s, op, HCI_ERR_CMD_DISALLOWED);
            return;
        }
        s->page_kind = op == 0x0405 ? RG_BT_PAGE_CONN : RG_BT_PAGE_NAME;
        memcpy(s->page_bdaddr, p, 6);
        /* Page_Timeout counts 0.625 ms slots (6.6) */
        timer_mod(s->page_timer, now_ns + (int64_t)s->page_timeout * 625 * SCALE_US);
        rg_bt_cs(s, op, HCI_OK);
        return;
    case 0x0408:    /* Create Connection Cancel: status + BD_ADDR, then the failed completion event */
    case 0x041a:    /* Remote Name Request Cancel */
        memcpy(rp + 1, p, 6);
        n = 7;
        if (s->page_kind == (op == 0x0408 ? RG_BT_PAGE_CONN : RG_BT_PAGE_NAME) &&
            !memcmp(s->page_bdaddr, p, 6)) {
            uint8_t ev[255] = { HCI_ERR_NO_CONNECTION };

            rg_bt_cc(s, op, rp, n);
            timer_del(s->page_timer);
            if (op == 0x0408) {
                memcpy(ev + 3, p, 6);
                ev[9] = 1;
                rg_bt_event(s, HCI_EV_CONN_COMPLETE, ev, 11);
            } else {
                memcpy(ev + 1, p, 6);
                rg_bt_event(s, HCI_EV_REMOTE_NAME, ev, 255);
            }
            s->page_kind = RG_BT_PAGE_NONE;
            return;
        }
        rp[0] = HCI_ERR_NO_CONNECTION;
        break;
    case 0x080e:
        stw_le_p(rp + 1, s->link_policy);
        n = 3;
        break;
    case 0x080f:
        s->link_policy = lduw_le_p(p);
        break;
    case 0x0c01:
        memcpy(s->event_mask, p, 8);
        break;
    case 0x0c03:
        /*
         * Reset. The patch and the UART rate survive it: h5_btrtl_setup() downloads the firmware and
         * sets the rate, and only then "the hci-core sends it a reset" on the same link.
         */
        rg_bt_hci_reset(s);
        break;
    case 0x0c05:    /* Set Event Filter: there is nothing to filter */
    case 0x0c33:    /* Host Buffer Size: no data ever flows towards the host */
    case 0x2006:    /* LE Set Advertising Parameters */
    case 0x2008:    /* LE Set Advertising Data */
    case 0x2009:    /* LE Set Scan Response Data */
    case 0x200b:    /* LE Set Scan Parameters */
    case 0x2010:    /* LE Clear White List */
    case 0x2011:    /* LE Add Device To White List */
    case 0x2012:    /* LE Remove Device From White List */
        break;
    case 0x0c0d:    /* struct hci_rp_read_stored_link_key: status, max_keys, num_keys: none stored */
        n = 5;
        break;
    case 0x0c12:    /* struct hci_rp_delete_stored_link_key: status, num_keys deleted */
        n = 3;
        break;
    case 0x0c13:
        memcpy(s->name, p, 248);
        break;
    case 0x0c14:
        memcpy(rp + 1, s->name, 248);
        n = 249;
        break;
    case 0x0c15:
        stw_le_p(rp + 1, s->ca_timeout);
        n = 3;
        break;
    case 0x0c16:
        s->ca_timeout = lduw_le_p(p);
        break;
    case 0x0c17:
        stw_le_p(rp + 1, s->page_timeout);
        n = 3;
        break;
    case 0x0c18:
        if (!lduw_le_p(p)) {
            rp[0] = HCI_ERR_INVALID_PARAMS;     /* 7.3.16: 0 is not a valid Page_Timeout */
        } else {
            s->page_timeout = lduw_le_p(p);
        }
        break;
    case 0x0c19:
        rp[1] = s->scan_enable;
        n = 2;
        break;
    case 0x0c1a:
        s->scan_enable = p[0];
        break;
    case 0x0c1b:    /* struct hci_rp_read_page_scan_activity: status, interval, window */
        stw_le_p(rp + 1, s->page_scan_interval);
        stw_le_p(rp + 3, s->page_scan_window);
        n = 5;
        break;
    case 0x0c1c:
        s->page_scan_interval = lduw_le_p(p);
        s->page_scan_window = lduw_le_p(p + 2);
        break;
    case 0x0c1d:
        stw_le_p(rp + 1, s->inq_scan_interval);
        stw_le_p(rp + 3, s->inq_scan_window);
        n = 5;
        break;
    case 0x0c1e:
        s->inq_scan_interval = lduw_le_p(p);
        s->inq_scan_window = lduw_le_p(p + 2);
        break;
    case 0x0c1f:
        rp[1] = s->auth_enable;
        n = 2;
        break;
    case 0x0c20:
        s->auth_enable = p[0];
        break;
    case 0x0c23:
        memcpy(rp + 1, s->cod, 3);
        n = 4;
        break;
    case 0x0c24:
        memcpy(s->cod, p, 3);
        break;
    case 0x0c25:
        stw_le_p(rp + 1, s->voice);
        n = 3;
        break;
    case 0x0c26:
        s->voice = lduw_le_p(p);
        break;
    case 0x0c38:    /* one IAC at a time (synthetic) */
        rp[1] = 1;
        n = 2;
        break;
    case 0x0c39:    /* status, Num_Current_IAC, IAC_LAP[3] each */
        rp[1] = 1;
        memcpy(rp + 2, s->iac_lap, 3);
        n = 5;
        break;
    case 0x0c3a:    /* Num_Current_IAC, IAC_LAP[3] each: the first is kept (one is supported) */
        if (p[0] < 1 || len < 1u + 3 * p[0]) {
            rp[0] = HCI_ERR_INVALID_PARAMS;
        } else {
            memcpy(s->iac_lap, p + 1, 3);
        }
        break;
    case 0x0c42:
        rp[1] = s->inq_scan_type;
        n = 2;
        break;
    case 0x0c43:
        s->inq_scan_type = p[0];
        break;
    case 0x0c44:
        rp[1] = s->inquiry_mode;
        n = 2;
        break;
    case 0x0c45:
        s->inquiry_mode = p[0];
        break;
    case 0x0c46:
        rp[1] = s->page_scan_type;
        n = 2;
        break;
    case 0x0c47:
        s->page_scan_type = p[0];
        break;
    case 0x0c51:    /* status, FEC_Required, Extended_Inquiry_Response[240] */
        memcpy(rp + 1, s->eir, 241);
        n = 242;
        break;
    case 0x0c52:
        memcpy(s->eir, p, 241);
        break;
    case 0x0c55:
        rp[1] = s->ssp_mode;
        n = 2;
        break;
    case 0x0c56:
        s->ssp_mode = p[0];
        break;
    case 0x0c58:
        rp[1] = s->inq_tx_power;
        n = 2;
        break;
    case 0x0c59:
        s->inq_tx_power = p[0];
        break;
    case 0x0c63:
        memcpy(s->event_mask2, p, 8);
        break;
    case 0x0c6c:    /* status, LE_Supported_Host, Simultaneous_LE_Host */
        rp[1] = s->le_host;
        rp[2] = s->le_simul;
        n = 3;
        break;
    case 0x0c6d:
        s->le_host = p[0];
        s->le_simul = p[1];
        break;
    case 0x1001:
        /*
         * struct hci_rp_read_local_version. Before the download: the ROM's identity (see RTL_ROM_*);
         * after it: the downloaded firmware's version word (see rg_bt_fw_end()).
         */
        rp[1] = RTL_HCI_VER;
        stw_le_p(rp + 2, s->fw_loaded ? s->fw_version >> 16 : RTL_ROM_HCI_REV);
        rp[4] = RTL_HCI_VER;
        stw_le_p(rp + 5, RTL_MANUFACTURER);
        stw_le_p(rp + 7, s->fw_loaded ? s->fw_version & 0xffff : RTL_ROM_LMP_SUBVER);
        n = 9;
        break;
    case 0x1002:    /* status, Supported_Commands[64] */
        for (unsigned i = 0; i < ARRAY_SIZE(rg_bt_cmds); i++) {
            rp[1 + rg_bt_cmds[i].octet] |= 1 << rg_bt_cmds[i].bit;
        }
        n = 65;
        break;
    case 0x1003:
        memcpy(rp + 1, rg_bt_lmp_features, 8);
        n = 9;
        break;
    case 0x1004:
        /*
         * struct hci_rp_read_local_ext_features: status, page, max page, features. Page 1 is the
         * host's own support bits (Vol 2 Part C 3.3): SSP, LE, simultaneous LE and BR/EDR.
         */
        rp[1] = p[0];
        rp[2] = 1;
        if (p[0] == 0) {
            memcpy(rp + 3, rg_bt_lmp_features, 8);
        } else if (p[0] == 1) {
            rp[3] = (s->ssp_mode ? 0x01 : 0) | (s->le_host ? 0x02 : 0) | (s->le_simul ? 0x04 : 0);
        }
        n = 11;
        break;
    case 0x1005:    /* struct hci_rp_read_buffer_size */
        stw_le_p(rp + 1, RG_BT_ACL_MTU);
        rp[3] = RG_BT_SCO_MTU;
        stw_le_p(rp + 4, RG_BT_ACL_PKTS);
        stw_le_p(rp + 6, RG_BT_SCO_PKTS);
        n = 8;
        break;
    case 0x1009:
        memcpy(rp + 1, rg_bt_bdaddr, 6);
        n = 7;
        break;
    case 0x2001:
        memcpy(s->le_event_mask, p, 8);
        break;
    case 0x2002:    /* struct hci_rp_le_read_buffer_size */
        stw_le_p(rp + 1, RG_BT_LE_MTU);
        rp[3] = RG_BT_LE_PKTS;
        n = 4;
        break;
    case 0x2003:
        memcpy(rp + 1, rg_bt_le_features, 8);
        n = 9;
        break;
    case 0x2005:
        memcpy(s->le_random_addr, p, 6);
        break;
    case 0x2007:    /* status, power level in dBm: 0 (synthetic) */
        n = 2;
        break;
    case 0x200a:
        s->le_adv_enable = p[0];
        break;
    case 0x200c:    /* LE Set Scan Enable: scanning runs and hears nothing, so no report ever follows */
        s->le_scan_enable = p[0];
        break;
    case 0x200d:
        /*
         * LE Create Connection (7.8.12): there is no timeout in the controller; with no peer on air
         * the attempt stays pending until LE Create Connection Cancel.
         */
        if (s->le_connecting) {
            rg_bt_cs(s, op, HCI_ERR_CMD_DISALLOWED);
            return;
        }
        s->le_connecting = true;
        memcpy(s->le_conn_peer, p + 5, 7);      /* Peer_Address_Type, Peer_Address */
        rg_bt_cs(s, op, HCI_OK);
        return;
    case 0x200e:
        /* 7.8.13: Command Complete, then LE Connection Complete with "Unknown Connection Identifier" */
        if (!s->le_connecting) {
            rp[0] = HCI_ERR_CMD_DISALLOWED;
            break;
        }
        s->le_connecting = false;
        rg_bt_cc(s, op, rp, 1);
        rg_bt_le_conn_failed(s, HCI_ERR_NO_CONNECTION);
        return;
    case 0x200f:
        rp[1] = RG_BT_ACCEPT_LIST;
        n = 2;
        break;
    case 0x201c:
        memcpy(rp + 1, rg_bt_le_states, 8);
        n = 9;
        break;
    default:
        g_assert_not_reached();     /* every table entry has a case above */
    }
    rg_bt_cc(s, op, rp, n);
}

/* ---- three-wire link, receive side ---- */

static void rg_bt_link_reset(RgBtState *s)
{
    s->link = RG_BT_LINK_UNINIT;
    s->tx_seq = s->rx_seq = s->peer_ack = 0;
    s->tx_win = 1;
    s->crc_on = false;
    s->ack_due = false;
    s->evq_len = 0;
}

/*
 * Link control messages (Core 4.2 Vol 4 Part D 8; the byte values are hci_h5.c
 * h5_handle_internal_rx()'s sync_req, sync_rsp, conf_req, conf_rsp, wakeup_req, woken_req, sleep_req).
 * The chip is the passive side here: it answers the host's SYNC and CONFIG and sends none of its own,
 * so its state follows the host's requests. inferred: that a real chip's own requests are not needed
 * (hci_h5.c answers them but does not wait for them).
 */
static void rg_bt_link_control(RgBtState *s, const uint8_t *d, unsigned len)
{
    static const uint8_t sync_rsp[] = { 0x02, 0x7d };
    static const uint8_t woken[] = { 0x06, 0xf9 };
    uint8_t conf_rsp[3] = { 0x04, 0x7b };

    if (len < 2) {
        return;
    }
    if (d[0] == 0x01 && d[1] == 0x7e) {
        /* SYNC. In the active state it means the peer has reset (8.3): start over. */
        rg_bt_link_reset(s);
        s->link = RG_BT_LINK_INIT;
        rg_bt_h5_send(s, H5_PKT_LINK, sync_rsp, 2);
    } else if (d[0] == 0x03 && d[1] == 0xfc) {
        /* CONFIG is ignored in the uninitialized state (8.2) */
        if (s->link == RG_BT_LINK_UNINIT) {
            return;
        }
        /*
         * Configuration field (8.7): bits 0-2 sliding window size, bit 4 data integrity check.
         * hci_h5.c h5_cfg_field() asks for window 4 with CRC and takes both from the response
         * (h5_handle_internal_rx(): tx_win and H5_CRC from data[2]). The response carries what both
         * sides can do. inferred: the chip offers a window of 4 and, with property "crc", the CRC.
         */
        if (len >= 3) {
            if (s->link != RG_BT_LINK_ACTIVE) {
                s->tx_win = MAX(1, MIN(d[2] & 0x07, RG_BT_TX_WIN_MAX));
                s->crc_on = s->crc_capable && (d[2] & 0x10);
            }
            conf_rsp[2] = s->tx_win | (s->crc_on ? 0x10 : 0);
        }
        rg_bt_h5_send(s, H5_PKT_LINK, conf_rsp, len >= 3 ? 3 : 2);
        s->link = RG_BT_LINK_ACTIVE;
    } else if (d[0] == 0x05 && d[1] == 0xfa) {
        /* WAKEUP: the chip never sleeps here, so it is awake at once */
        rg_bt_h5_send(s, H5_PKT_LINK, woken, 2);
    }
    /* SYNC RESPONSE, CONFIG RESPONSE, WOKEN, SLEEP: nothing to do for a side that sent no request */
}

static void rg_bt_h5_packet(RgBtState *s)
{
    const uint8_t *hdr = s->rx_buf;
    unsigned type, plen, seq, ack;
    bool reliable, crc;

    if (s->rx_len < 4 || ((hdr[0] + hdr[1] + hdr[2] + hdr[3]) & 0xff) != 0xff) {
        s->n_bad_frames++;
        return;
    }
    seq = hdr[0] & 7;                   /* hci_h5.c H5_HDR_* */
    ack = (hdr[0] >> 3) & 7;
    crc = hdr[0] & 0x40;
    reliable = hdr[0] & 0x80;
    type = hdr[1] & 0x0f;
    plen = (hdr[1] >> 4) | (hdr[2] << 4);
    if (s->rx_len != 4 + plen + (crc ? 2 : 0)) {
        s->n_bad_frames++;
        return;
    }
    if (crc && rg_bt_crc(hdr, hdr + 4, plen) != lduw_be_p(hdr + 4 + plen)) {
        s->n_bad_frames++;
        return;
    }
    if (type == H5_PKT_LINK) {
        rg_bt_link_control(s, hdr + 4, plen);
        return;
    }
    if (s->link != RG_BT_LINK_ACTIVE) {
        s->n_bad_frames++;              /* nothing but link control before the link is active (8.2) */
        return;
    }
    if (reliable) {
        if (seq != s->rx_seq) {
            /* out of sequence (6.3): drop it and repeat the acknowledgement */
            s->n_bad_frames++;
            s->ack_due = true;
            return;
        }
        s->rx_seq = (s->rx_seq + 1) & 7;
        s->ack_due = true;
    }
    s->peer_ack = ack;
    switch (type) {
    case H5_PKT_CMD:
        rg_bt_hci_command(s, hdr + 4, plen);
        break;
    case H5_PKT_ACL:
    case H5_PKT_SCO:
    case H5_PKT_ISO:
        s->n_data++;                    /* no connection exists that it could belong to */
        break;
    default:
        break;                          /* acknowledgement only */
    }
}

/* Bytes the SoC transmits on UART1 */
static void rg_bt_uart_rx(RgBtState *s, const uint8_t *buf, int len)
{
    if (!s->ready || !rg_bt_line_ok(s)) {
        s->n_lost_rx += len;            /* chip off or still starting, or the bits do not line up */
        s->rx_in_frame = false;
        return;
    }
    for (int i = 0; i < len; i++) {
        uint8_t c = buf[i];

        if (c == SLIP_DELIMITER) {      /* hci_h5.c h5_rx_delimiter(), h5_rx_pkt_start() */
            if (s->rx_in_frame && s->rx_len) {
                rg_bt_h5_packet(s);
            }
            s->rx_in_frame = true;
            s->rx_esc = false;
            s->rx_len = 0;
            continue;
        }
        if (!s->rx_in_frame) {
            continue;
        }
        if (s->rx_esc) {                /* hci_h5.c h5_unslip_one_byte() */
            s->rx_esc = false;
            if (c == SLIP_ESC_DELIM) {
                c = SLIP_DELIMITER;
            } else if (c == SLIP_ESC_ESC) {
                c = SLIP_ESC;
            } else {
                s->n_bad_frames++;
                s->rx_in_frame = false;
                continue;
            }
        } else if (c == SLIP_ESC) {
            s->rx_esc = true;
            continue;
        }
        if (s->rx_len >= H5_MAX_LEN) {
            s->n_bad_frames++;
            s->rx_in_frame = false;
            continue;
        }
        s->rx_buf[s->rx_len++] = c;
    }
    rg_bt_pump(s);
}

/* ---- power, reset, pads ---- */

static void rg_bt_chip_off(RgBtState *s)
{
    timer_del(s->boot_timer);
    timer_del(s->baud_timer);
    s->baud_after_reply = false;
    s->powered = s->ready = false;
    s->chip_baud = s->next_baud = 115200;
    rg_bt_link_reset(s);
    s->rx_in_frame = s->rx_esc = false;
    s->rx_len = 0;
    s->out_len = 0;
    s->fw_loading = s->fw_loaded = false;
    s->fw_next_index = 0;
    s->fw_version = 0;
    s->tail_len = 0;
    memset(s->tail, 0, sizeof(s->tail));
    rg_bt_hci_reset(s);
}

static void rg_bt_boot_timer(void *opaque)
{
    RgBtState *s = opaque;

    s->ready = s->powered;
}

/*
 * The enable pad. hci_h5.c h5_btrtl_open(): "The controller needs reset to startup": enable low for
 * 100 ms, then high, then "The controller needs up to 500ms to wakeup" and the driver sleeps 500 ms
 * before the first SYNC; h5_btrtl_close() and h5_btrtl_suspend() pull it low again, and the comment
 * above h5_btrtl_suspend() says the chip then loses "its firmware and all state".
 * So: low = off and forgotten; a rising edge starts the chip, which listens after "boot-ms"
 * (default 500, the longest the driver allows for; inferred: the real figure is not in the driver).
 * "enable-stuck-low" cuts the pad from the chip, for the bench fault where enable never arrives.
 */
static void rg_bt_update_power(RgBtState *s)
{
    bool on = s->enable_pad && !s->enable_stuck_low;

    if (on == s->powered) {
        return;
    }
    rg_bt_chip_off(s);
    if (on) {
        s->powered = true;
        s->n_power_ups++;
        timer_mod(s->boot_timer, qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL) + s->boot_ms);
    }
}

static void rg_bt_set_enable(void *opaque, int n, int level)
{
    RgBtState *s = opaque;

    s->enable_pad = level;
    rg_bt_update_power(s);
}

static void rg_bt_set_device_wake(void *opaque, int n, int level)
{
    RgBtState *s = opaque;

    s->device_wake_pad = level;
}

/* ---- the character backend that is UART1's far end ---- */

static int rg_bt_chr_write(Chardev *chr, const uint8_t *buf, int len)
{
    rg_bt_uart_rx(RG_BT_CHARDEV(chr)->bt, buf, len);
    return len;
}

static int rg_bt_chr_ioctl(Chardev *chr, int cmd, void *arg)
{
    RgBtState *s = RG_BT_CHARDEV(chr)->bt;

    if (cmd == CHR_IOCTL_SERIAL_SET_PARAMS) {
        /* hw/char/serial.c serial_update_parameters(): baudbase / divisor, parity, word length */
        QEMUSerialSetParams *ssp = arg;

        s->uart_baud = ssp->speed;
        s->uart_parity = ssp->parity;
        s->uart_data_bits = ssp->data_bits;
        return 0;
    }
    /* no modem lines: serial.c then leaves CTS, DSR and DCD asserted (serial_update_msl()) */
    return -ENOTSUP;
}

static void rg_bt_chr_accept_input(Chardev *chr)
{
    rg_bt_flush(RG_BT_CHARDEV(chr)->bt);
}

static bool rg_bt_chr_open(Chardev *chr, ChardevBackend *backend, Error **errp)
{
    qemu_chr_be_event(chr, CHR_EVENT_OPENED);
    return true;
}

static void rg_bt_chardev_class_init(ObjectClass *oc, const void *data)
{
    ChardevClass *cc = CHARDEV_CLASS(oc);

    cc->internal = true;
    cc->chr_open = rg_bt_chr_open;
    cc->chr_write = rg_bt_chr_write;
    cc->chr_ioctl = rg_bt_chr_ioctl;
    cc->chr_accept_input = rg_bt_chr_accept_input;
}

/* ---- QOM ---- */

static void rg_bt_reset_hold(Object *obj, ResetType type)
{
    RgBtState *s = RG_BT(obj);

    /* A machine reset is a power cycle of the chip; the pad levels come back from the PIO model */
    rg_bt_chip_off(s);
    s->powered = false;
    rg_bt_update_power(s);
    qemu_set_irq(s->host_wake, 0);
}

static void rg_bt_realize(DeviceState *dev, Error **errp)
{
    RgBtState *s = RG_BT(dev);

    s->chr = qemu_chardev_new(NULL, TYPE_RG_BT_CHARDEV, NULL, NULL, errp);
    if (!s->chr) {
        return;
    }
    RG_BT_CHARDEV(s->chr)->bt = s;
    s->boot_timer = timer_new_ms(QEMU_CLOCK_VIRTUAL, rg_bt_boot_timer, s);
    s->baud_timer = timer_new_us(QEMU_CLOCK_VIRTUAL, rg_bt_baud_timer, s);
    s->inquiry_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, rg_bt_inquiry_timer, s);
    s->page_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, rg_bt_page_timer, s);
    qdev_init_gpio_in_named(dev, rg_bt_set_enable, "enable", 1);
    qdev_init_gpio_in_named(dev, rg_bt_set_device_wake, "device-wake", 1);
    qdev_init_gpio_out_named(dev, &s->host_wake, "host-wake", 1);
    s->chip_baud = s->next_baud = 115200;
}

static char *rg_bt_get_link_state(Object *obj, Error **errp)
{
    RgBtState *s = RG_BT(obj);
    static const char * const names[] = { "uninitialized", "initialized", "active" };

    return g_strdup(!s->powered ? "off" : !s->ready ? "starting" : names[s->link]);
}

static char *rg_bt_get_address(Object *obj, Error **errp)
{
    return g_strdup(RG_BT_BDADDR_STR);
}

static bool rg_bt_get_fw_loaded(Object *obj, Error **errp)
{
    return RG_BT(obj)->fw_loaded;
}

static bool rg_bt_get_enable(Object *obj, Error **errp)
{
    return RG_BT(obj)->enable_pad;
}

static bool rg_bt_get_device_wake(Object *obj, Error **errp)
{
    return RG_BT(obj)->device_wake_pad;
}

static bool rg_bt_get_stuck(Object *obj, Error **errp)
{
    return RG_BT(obj)->enable_stuck_low;
}

static void rg_bt_set_stuck(Object *obj, bool value, Error **errp)
{
    RgBtState *s = RG_BT(obj);

    s->enable_stuck_low = value;
    if (DEVICE(obj)->realized) {
        rg_bt_update_power(s);
    }
}

static void rg_bt_instance_init(Object *obj)
{
    RgBtState *s = RG_BT(obj);
    static const struct {
        const char *name;
        size_t offset;
    } counters[] = {
        { "firmware-fragments", offsetof(RgBtState, fw_fragments) },
        { "firmware-bytes", offsetof(RgBtState, fw_bytes) },
        { "firmware-sequence-errors", offsetof(RgBtState, fw_seq_errors) },
        { "firmware-version", offsetof(RgBtState, fw_version) },
        { "baud", offsetof(RgBtState, chip_baud) },
        { "uart-baud", offsetof(RgBtState, uart_baud) },
        { "commands", offsetof(RgBtState, n_commands) },
        { "unknown-commands", offsetof(RgBtState, n_unknown) },
        { "last-opcode", offsetof(RgBtState, last_opcode) },
        { "last-unknown-opcode", offsetof(RgBtState, last_unknown) },
        { "data-packets", offsetof(RgBtState, n_data) },
        { "lost-rx-bytes", offsetof(RgBtState, n_lost_rx) },
        { "lost-tx-bytes", offsetof(RgBtState, n_lost_tx) },
        { "bad-frames", offsetof(RgBtState, n_bad_frames) },
        { "power-ups", offsetof(RgBtState, n_power_ups) },
    };

    for (unsigned i = 0; i < ARRAY_SIZE(counters); i++) {
        object_property_add_uint32_ptr(obj, counters[i].name, (uint32_t *)((char *)s + counters[i].offset),
                                       OBJ_PROP_FLAG_READ);
    }
}

static const VMStateDescription vmstate_rg_bt = {
    .name = TYPE_RG_BT,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_TIMER_PTR(boot_timer, RgBtState),
        VMSTATE_TIMER_PTR(baud_timer, RgBtState),
        VMSTATE_TIMER_PTR(inquiry_timer, RgBtState),
        VMSTATE_TIMER_PTR(page_timer, RgBtState),
        VMSTATE_BOOL(enable_stuck_low, RgBtState),
        VMSTATE_BOOL(enable_pad, RgBtState),
        VMSTATE_BOOL(device_wake_pad, RgBtState),
        VMSTATE_UINT32(uart_baud, RgBtState),
        VMSTATE_UINT8(uart_parity, RgBtState),
        VMSTATE_UINT8(uart_data_bits, RgBtState),
        VMSTATE_BOOL(powered, RgBtState),
        VMSTATE_BOOL(ready, RgBtState),
        VMSTATE_UINT32(chip_baud, RgBtState),
        VMSTATE_UINT32(next_baud, RgBtState),
        VMSTATE_BOOL(baud_after_reply, RgBtState),
        VMSTATE_UINT8(link, RgBtState),
        VMSTATE_UINT8(tx_seq, RgBtState),
        VMSTATE_UINT8(rx_seq, RgBtState),
        VMSTATE_UINT8(peer_ack, RgBtState),
        VMSTATE_UINT8(tx_win, RgBtState),
        VMSTATE_BOOL(crc_on, RgBtState),
        VMSTATE_BOOL(ack_due, RgBtState),
        VMSTATE_BOOL(rx_in_frame, RgBtState),
        VMSTATE_BOOL(rx_esc, RgBtState),
        VMSTATE_UINT32(rx_len, RgBtState),
        VMSTATE_UINT8_ARRAY(rx_buf, RgBtState, H5_MAX_LEN),
        VMSTATE_UINT32(out_len, RgBtState),
        VMSTATE_UINT8_ARRAY(out, RgBtState, RG_BT_OUT_SIZE),
        VMSTATE_UINT32(evq_len, RgBtState),
        VMSTATE_UINT8_ARRAY(evq, RgBtState, RG_BT_EVQ_SIZE),
        VMSTATE_BOOL(fw_loading, RgBtState),
        VMSTATE_BOOL(fw_loaded, RgBtState),
        VMSTATE_UINT8(fw_next_index, RgBtState),
        VMSTATE_UINT32(fw_version, RgBtState),
        VMSTATE_UINT32(tail_len, RgBtState),
        VMSTATE_UINT8_ARRAY(tail, RgBtState, RG_BT_TAIL_SIZE),
        VMSTATE_UINT8_ARRAY(name, RgBtState, 248),
        VMSTATE_UINT8_ARRAY(eir, RgBtState, 241),
        VMSTATE_UINT8_ARRAY(cod, RgBtState, 3),
        VMSTATE_UINT8_ARRAY(iac_lap, RgBtState, 3),
        VMSTATE_UINT8_ARRAY(event_mask, RgBtState, 8),
        VMSTATE_UINT8_ARRAY(event_mask2, RgBtState, 8),
        VMSTATE_UINT8_ARRAY(le_event_mask, RgBtState, 8),
        VMSTATE_UINT8_ARRAY(le_random_addr, RgBtState, 6),
        VMSTATE_UINT8_ARRAY(page_bdaddr, RgBtState, 6),
        VMSTATE_UINT8_ARRAY(le_conn_peer, RgBtState, 7),
        VMSTATE_UINT16(voice, RgBtState),
        VMSTATE_UINT16(page_timeout, RgBtState),
        VMSTATE_UINT16(ca_timeout, RgBtState),
        VMSTATE_UINT16(link_policy, RgBtState),
        VMSTATE_UINT16(page_scan_interval, RgBtState),
        VMSTATE_UINT16(page_scan_window, RgBtState),
        VMSTATE_UINT16(inq_scan_interval, RgBtState),
        VMSTATE_UINT16(inq_scan_window, RgBtState),
        VMSTATE_UINT8(scan_enable, RgBtState),
        VMSTATE_UINT8(auth_enable, RgBtState),
        VMSTATE_UINT8(inquiry_mode, RgBtState),
        VMSTATE_UINT8(inq_scan_type, RgBtState),
        VMSTATE_UINT8(page_scan_type, RgBtState),
        VMSTATE_UINT8(ssp_mode, RgBtState),
        VMSTATE_UINT8(le_host, RgBtState),
        VMSTATE_UINT8(le_simul, RgBtState),
        VMSTATE_INT8(inq_tx_power, RgBtState),
        VMSTATE_UINT8(le_scan_enable, RgBtState),
        VMSTATE_UINT8(le_adv_enable, RgBtState),
        VMSTATE_UINT8(page_kind, RgBtState),
        VMSTATE_BOOL(inquiring, RgBtState),
        VMSTATE_BOOL(le_connecting, RgBtState),
        VMSTATE_UINT32(fw_fragments, RgBtState),
        VMSTATE_UINT32(fw_bytes, RgBtState),
        VMSTATE_UINT32(fw_seq_errors, RgBtState),
        VMSTATE_UINT32(n_commands, RgBtState),
        VMSTATE_UINT32(n_unknown, RgBtState),
        VMSTATE_UINT32(n_data, RgBtState),
        VMSTATE_UINT32(n_lost_rx, RgBtState),
        VMSTATE_UINT32(n_lost_tx, RgBtState),
        VMSTATE_UINT32(n_bad_frames, RgBtState),
        VMSTATE_UINT32(n_power_ups, RgBtState),
        VMSTATE_UINT32(last_opcode, RgBtState),
        VMSTATE_UINT32(last_unknown, RgBtState),
        VMSTATE_END_OF_LIST()
    },
};

static const Property rg_bt_props[] = {
    /* see rg_bt_update_power() */
    DEFINE_PROP_UINT32("boot-ms", RgBtState, boot_ms, 500),
    /* see rg_bt_vendor(), 0xfc17 */
    DEFINE_PROP_UINT32("baud-switch-us", RgBtState, baud_switch_us, 5000),
    /*
     * btrtl.c rtlbt_parse_firmware() picks the patch whose chip id is rom_version + 1.
     * inferred: 1, the value public RTL8821C boot logs show ("rom_version status=0 version=1"), written
     * from memory and not read from a device.
     */
    DEFINE_PROP_UINT8("rom-version", RgBtState, rom_version, 1),
    /* see rg_bt_link_control(), CONFIG */
    DEFINE_PROP_BOOL("crc", RgBtState, crc_capable, true),
};

static void rg_bt_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->realize = rg_bt_realize;
    dc->vmsd = &vmstate_rg_bt;
    rc->phases.hold = rg_bt_reset_hold;
    device_class_set_props(dc, rg_bt_props);
    object_class_property_add_str(klass, "link-state", rg_bt_get_link_state, NULL);
    object_class_property_add_str(klass, "address", rg_bt_get_address, NULL);
    object_class_property_add_bool(klass, "firmware-loaded", rg_bt_get_fw_loaded, NULL);
    object_class_property_add_bool(klass, "enable", rg_bt_get_enable, NULL);
    object_class_property_add_bool(klass, "device-wake", rg_bt_get_device_wake, NULL);
    object_class_property_add_bool(klass, "enable-stuck-low", rg_bt_get_stuck, rg_bt_set_stuck);
}

/* ---- the machine's side: include/hw/arm/rg34xxsp.h ---- */

static bool rg_bt_present = true;

static bool rg_bt_machine_get(Object *obj, Error **errp)
{
    return rg_bt_present;
}

static void rg_bt_machine_set(Object *obj, bool value, Error **errp)
{
    rg_bt_present = value;
}

void rg34xxsp_bt_class_props(ObjectClass *oc)
{
    object_class_property_add_bool(oc, "bluetooth", rg_bt_machine_get, rg_bt_machine_set);
    object_class_property_set_description(oc, "bluetooth",
        "on (default): the RTL8821CS Bluetooth controller model answers on UART1; "
        "off: the chip is not fitted and UART1 goes to the second -serial");
}

void rg34xxsp_bt_init(MachineState *machine, hwaddr uart_base, qemu_irq uart_irq, DeviceState *pio)
{
    Chardev *chr = serial_hd(1);
    DeviceState *bt = NULL, *ext;
    SerialMM *uart;

    if (rg_bt_present) {
        bt = qdev_new(TYPE_RG_BT);
        object_property_add_child(OBJECT(machine), "bt", OBJECT(bt));
        sysbus_realize_and_unref(SYS_BUS_DEVICE(bt), &error_fatal);
        chr = RG_BT(bt)->chr;
    }
    /*
     * Base baud 1500000: UART1's clock is APB2 at 24 MHz (the kernel prints "base_baud = 1500000"), so
     * the divisor the guest writes gives the rate it means, which the chip model compares with its own.
     */
    uart = serial_mm_init(get_system_memory(), uart_base, 2, uart_irq, 24000000 / 16, chr,
                          DEVICE_LITTLE_ENDIAN);
    ext = qdev_new(TYPE_RG_DWUART_EXT);
    object_property_add_child(OBJECT(machine), "uart1-dw", OBJECT(ext));
    object_property_set_link(OBJECT(ext), "uart", OBJECT(uart), &error_fatal);
    sysbus_realize_and_unref(SYS_BUS_DEVICE(ext), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(ext), 0, uart_base + DW_EXT_BASE);
    if (bt) {
        /* board DT: enable-gpios PG19, device-wake-gpios PG17, host-wake-gpios PG16 */
        qdev_connect_gpio_out_named(pio, "pad-out", RG_PIN(RG_PG, 19),
                                    qdev_get_gpio_in_named(bt, "enable", 0));
        qdev_connect_gpio_out_named(pio, "pad-out", RG_PIN(RG_PG, 17),
                                    qdev_get_gpio_in_named(bt, "device-wake", 0));
        qdev_connect_gpio_out_named(bt, "host-wake", 0,
                                    qdev_get_gpio_in_named(pio, "pad-in", RG_PIN(RG_PG, 16)));
    }
}

static const TypeInfo rg_bt_types[] = {
    {
        .name = TYPE_RG_DWUART_EXT,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(RgDwUartExtState),
        .class_init = rg_dwuart_ext_class_init,
    }, {
        .name = TYPE_RG_BT,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(RgBtState),
        .instance_init = rg_bt_instance_init,
        .class_init = rg_bt_class_init,
    }, {
        .name = TYPE_RG_BT_CHARDEV,
        .parent = TYPE_CHARDEV,
        .instance_size = sizeof(RgBtChardev),
        .class_init = rg_bt_chardev_class_init,
    },
};

DEFINE_TYPES(rg_bt_types)
