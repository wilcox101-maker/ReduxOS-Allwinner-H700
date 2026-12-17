/*
 * Anbernic RG34XX-SP: the Wi-Fi half of the Realtek RTL8821CS combo chip, an SDIO card on SMHC1.
 *
 * Two QOM types:
 *   rg34xxsp-rtl8821cs       the chip: power pins, SDIO card state, register space, a stand-in for
 *                            what the firmware answers. Holds all state.
 *   rg34xxsp-rtl8821cs-sdio  its face on QEMU's SD bus (a child of the chip). QEMU's SD bus only takes
 *                            cards derived from hw/sd/sd.c's abstract "sdmmc-common" type, whose
 *                            instance struct is private to that file, so this type adds no state of
 *                            its own and forwards every SDCardClass method to the chip.
 *
 * Written from (Linux at the ReduxOS pin, torvalds/linux 97d73c8):
 *   drivers/mmc/core/sdio.c, sdio_ops.c, sdio_cis.c, sdio_io.c, sdio_irq.c   what a host asks of an
 *       SDIO card; include/linux/mmc/sdio.h for the CCCR / FBR / R4 / R5 layouts
 *   SD Specifications Part E1, SDIO Simplified Specification 3.00 (public, sdcard.org) for what Linux
 *       leaves open: CMD5/52/53 argument layouts, the CIS tuple codes, the interrupt on DAT1. Quoted by
 *       topic, not by section number: the text was not at hand while this was written.
 *   drivers/net/wireless/realtek/rtw88/{sdio.c,sdio.h,mac.c,fw.c,fw.h,efuse.c,phy.c,ps.c,tx.c,tx.h,
 *       rx.c,rx.h,reg.h,main.c,util.c,rtw8821c.c,rtw8821c.h,rtw8821cs.c}   every chip register below
 *   board device tree: mmc@4021000 (non-removable, mmc-pwrseq, vmmc = AXP717 cldo4 "vcc-wifi"),
 *       pwrseq reset-gpios = PG18 active low
 * No Realtek code, firmware or vendor table is used. The firmware image the guest downloads is
 * accepted and dropped; the e-fuse content and the access point below are SYNTHETIC (made up here).
 * Desk work: nothing was compared with a real chip. What only follows from how the driver uses a
 * register, not from a datasheet, is marked "inferred:".
 *
 * Copyright (c) 2026 The ReduxOS project
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/bswap.h"
#include "qemu/bitops.h"
#include "hw/core/qdev.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/core/boards.h"
#include "hw/sd/sd.h"
#include "hw/sd/allwinner-sdhost.h"
#include "hw/arm/rg34xxsp.h"
#include "migration/vmstate.h"

#define TYPE_RG_WIFI_SDIO   "rg34xxsp-rtl8821cs-sdio"
#define TYPE_SDMMC_COMMON_  "sdmmc-common"   /* hw/sd/sdmmc-internal.h TYPE_SDMMC_COMMON */

OBJECT_DECLARE_SIMPLE_TYPE(RgWifiState, RG_WIFI)

/* ---- SDIO card constants (include/linux/mmc/sdio.h, SDIO spec 3.00) ---- */

#define SDIO_OCR_3V3            0x00300000  /* 3.2-3.4 V, the vcc-wifi rail (cldo4, 3.3 V) */
#define R4_READY                BIT(31)     /* sdio_ops.c mmc_send_io_op_cond(): MMC_CARD_BUSY, set = ready */
#define R4_NUM_FUNCS(n)         ((n) << 28)
#define R5_ERROR                BIT(11)
#define R5_FUNCTION_NUMBER      BIT(9)
#define R5_OUT_OF_RANGE         BIT(8)
#define R5_STATE_CMD            (1 << 12)
#define R5_STATE_TRN            (2 << 12)

#define CCCR_REV                0x00
#define CCCR_SD_REV             0x01
#define CCCR_IOE                0x02
#define CCCR_IOR                0x03
#define CCCR_IEN                0x04
#define CCCR_INTP               0x05
#define CCCR_ABORT              0x06
#define CCCR_IF                 0x07
#define CCCR_CAPS               0x08
#define CCCR_CIS                0x09        /* 3 bytes */
#define CCCR_BLKSIZE            0x10        /* 2 bytes */
#define CCCR_POWER              0x12
#define CCCR_SPEED              0x13
#define FBR1                    0x100
#define FBR_STD_IF              0x00
#define FBR_CIS                 0x09        /* 3 bytes */
#define FBR_BLKSIZE             0x10        /* 2 bytes */
#define CIS0_BASE               0x1000
#define CIS1_BASE               0x1100

#define SDIO_VENDOR_REALTEK     0x024c      /* include/linux/mmc/sdio_ids.h SDIO_VENDOR_ID_REALTEK */
#define SDIO_DEVICE_RTW8821CS   0xc821      /* SDIO_DEVICE_ID_REALTEK_RTW8821CS, rtw8821cs.c id table */

/* Common CIS: CISTPL_MANFID, CISTPL_FUNCE type 0 (fn0 block size 512, 25 MHz), end */
static const uint8_t rg_wifi_cis0[] = {
    0x20, 0x04, SDIO_VENDOR_REALTEK & 0xff, SDIO_VENDOR_REALTEK >> 8,
                SDIO_DEVICE_RTW8821CS & 0xff, SDIO_DEVICE_RTW8821CS >> 8,
    0x21, 0x02, 0x0c, 0x00,
    0x22, 0x04, 0x00, 0x00, 0x02, 0x32,     /* sdio_cis.c cistpl_funce_common(): 0x32 = 25 x 1 Mbit/s */
    0xff,
};

/*
 * Function 1 CIS: CISTPL_FUNCE type 1, 42 bytes as SDIO 1.1 and later want it (sdio_cis.c
 * cistpl_funce_func()): max block size 512 at bytes 12-13, enable timeout 100 ms at bytes 28-29.
 * The other fields (power, OCR, timing) are left 0: Linux does not read them.
 */
static const uint8_t rg_wifi_cis1[] = {
    0x21, 0x02, 0x0c, 0x00,
    0x22, 0x2a,
    0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x0a, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0xff,
};

/* ---- rtw88 register addresses used below (reg.h, sdio.h, rtw8821c.h) ---- */

/* SDIO local registers: function 1, address bits 16:13 = 0 (sdio.c rtw_sdio_to_bus_offset()) */
#define SDIO_TX_CTRL            0x00
#define SDIO_HIMR               0x14
#define SDIO_HISR               0x18
#define SDIO_RX0_REQ_LEN        0x1c
#define SDIO_FREE_TXPG          0x20        /* 3 words on chips with the 3081 CPU */
#define SDIO_HCPWM1_V2          0x38
#define SDIO_INDIRECT_CFG       0x40
#define SDIO_INDIRECT_DATA      0x44
#define SDIO_HRPWM1             0x80
#define SDIO_HSUS_CTRL          0x86
#define HISR_RX_REQUEST         BIT(0)
#define HISR_CPWM1              BIT(18)

/* MAC / baseband / RF direct registers: function 1, address bit 16 set */
#define REG_SYS_FUNC_EN         0x0002
#define REG_SYS_PW_CTRL         0x0004
#define REG_EFUSE_CTRL          0x0030
#define REG_MCUFW_CTRL          0x0080
#define REG_SYS_CFG1            0x00f0
#define REG_CR                  0x0100
#define REG_C2HEVT              0x01a0
#define REG_HMETFR              0x01cc
#define REG_FIFOPAGE_CTRL_2     0x0204
#define REG_AUTO_LLT_V1         0x0208
#define REG_FIFOPAGE_INFO_1     0x0230
#define REG_SIPI_A              0x0c90      /* rtw8821c.c rf_sipi_addr[0] */
#define REG_DDMA_CH0CTRL        0x1208
#define REG_LTECOEX_CTRL        0x1700
#define REG_LTECOEX_WDATA       0x1704
#define REG_LTECOEX_RDATA       0x1708
#define REG_RF_A                0x2800      /* rtw8821c.c rf_base_addr[0]: RF register n at +4n */
#define RF_DTXLOK               0x08
#define RF_CFGCH                0x18
#define RF_T_METER              0x42

#define RG_WIFI_MAC_SIZE        0x10000
#define RG_WIFI_DATA_MAX        (512 * 512)
#define RG_WIFI_RX_SLOTS        16
#define RG_WIFI_RX_MAX          1024
#define RG_WIFI_EFUSE_PHYS      512         /* rtw8821c.c phy_efuse_size */
#define RG_WIFI_TX_DESC         48          /* rtw8821c.c tx_pkt_desc_sz */
#define RG_WIFI_RX_DESC         24          /* rtw8821c.c rx_pkt_desc_sz */

enum { RG_SD_IDLE, RG_SD_STANDBY, RG_SD_COMMAND };

struct RgWifiState {
    DeviceState parent_obj;

    DeviceState *card;
    uint8_t debug;

    /* pins */
    bool vcc;               /* AXP717 cldo4 is on */
    bool reset_n;           /* PG18, the pwrseq reset line: 1 = released */

    /* SDIO card */
    uint8_t sd_state;
    uint16_t rca;
    uint8_t ioe, ien, bus_if, power, speed;
    uint16_t blksize[2];

    /* CMD53 data phase */
    uint8_t xfer_dir;       /* 0 none, 1 card to host, 2 host to card */
    uint8_t xfer_fn;
    bool xfer_incr;
    uint32_t xfer_addr;
    uint32_t xfer_len;
    uint32_t xfer_pos;
    uint8_t *xfer;

    /* chip */
    uint8_t local[0x100];
    uint8_t *mac;
    uint32_t himr;
    uint32_t hisr;
    uint32_t ltecoex[0x40];
    uint8_t efuse[RG_WIFI_EFUSE_PHYS];
    bool fw_running;

    /* frames and C2H events waiting for the host: each slot is RX descriptor + payload */
    uint8_t rx[RG_WIFI_RX_SLOTS][RG_WIFI_RX_MAX];
    uint16_t rx_len[RG_WIFI_RX_SLOTS];
    uint8_t rx_head, rx_count;
    bool rx_started;
    uint8_t c2h_seq;

    /* counters for tests (QOM properties, read only) */
    uint32_t n_cmd5, n_fw_bytes, n_h2c, n_tx, n_rx, n_probe;
};

static bool rg_wifi_powered(RgWifiState *s)
{
    return s->vcc && s->reset_n;
}

/* ---- synthetic e-fuse ---- */

/*
 * SYNTHETIC logical e-fuse map: made up for this model, not read from any chip. Offsets are those of
 * struct rtw8821c_efuse (rtw8821c.h) as rtw8821c_read_efuse() reads them.
 *   0x10..0x63  TX power index tables of RF path A and B (2 x 42 bytes): a flat 0x20 for every base, 0 for
 *               every difference. Not calibrated values.
 *   0xb8 channel plan 0x7f (the value main.c substitutes for "not programmed"), 0xb9 crystal cap 0x20,
 *   0xba thermal meter 0x1a, 0xbc PA type 0, 0xbd/0xbf LNA types 0, 0xc1 board option 0 (no BT coexistence
 *   in this model: the Bluetooth half is a separate block), 0xc3 BT setting 0, 0xc6/0xc7 swing 0,
 *   0xca RFE option 0 (rtw8821c_rfe_defs[0]), 0xcb country code "00" left unprogrammed
 *   0x11a MAC address 02:52:47:34:58:01 (struct rtw8821cs_efuse; locally administered, made up)
 */
static void rg_wifi_logical_efuse(uint8_t *map)
{
    static const uint8_t mac_addr[6] = { 0x02, 0x52, 0x47, 0x34, 0x58, 0x01 };
    int path, i;

    memset(map, 0xff, 512);
    for (path = 0; path < 2; path++) {
        uint8_t *t = map + 0x10 + path * 42;
        for (i = 0; i < 42; i++) {
            /* struct rtw_txpwr_idx (main.h): 2G cck_base[6] bw40_base[5] diffs[4]; 5G bw40_base[14] ... */
            t[i] = (i < 11 || (i >= 15 && i < 29)) ? 0x20 : 0x00;
        }
    }
    map[0xb8] = 0x7f;
    map[0xb9] = 0x20;
    map[0xba] = 0x1a;
    map[0xbb] = 0x00;
    map[0xbc] = 0x00;
    map[0xbd] = map[0xbe] = map[0xbf] = map[0xc0] = 0x00;
    map[0xc1] = 0x00;
    map[0xc2] = 0x00;
    map[0xc3] = 0x00;
    map[0xc6] = map[0xc7] = 0x00;
    map[0xca] = 0x00;
    memcpy(map + 0x11a, mac_addr, 6);
}

/*
 * Pack a logical map into the physical e-fuse format that efuse.c rtw_dump_logical_efuse_map() unpacks:
 * per 8-byte block a header (1 byte: block << 4 | word_en; blocks above 14: 2 bytes, block[2:0] << 5 | 0x0f
 * then block[6:3] << 4 | word_en), word_en bit n = 0 when 16-bit word n follows. Unused fuses read 0xff.
 */
static void rg_wifi_pack_efuse(RgWifiState *s)
{
    uint8_t log[512];
    unsigned blk, w, pos = 0;

    rg_wifi_logical_efuse(log);
    memset(s->efuse, 0xff, sizeof(s->efuse));
    for (blk = 0; blk < 64; blk++) {
        uint8_t word_en = 0xf;
        for (w = 0; w < 4; w++) {
            if (log[blk * 8 + w * 2] != 0xff || log[blk * 8 + w * 2 + 1] != 0xff) {
                word_en &= ~(1 << w);
            }
        }
        if (word_en == 0xf) {
            continue;
        }
        if (blk < 15) {
            s->efuse[pos++] = (blk << 4) | word_en;
        } else {
            s->efuse[pos++] = ((blk & 7) << 5) | 0x0f;
            s->efuse[pos++] = ((blk >> 3) << 4) | word_en;
        }
        for (w = 0; w < 4; w++) {
            if (!(word_en & (1 << w))) {
                s->efuse[pos++] = log[blk * 8 + w * 2];
                s->efuse[pos++] = log[blk * 8 + w * 2 + 1];
            }
        }
    }
    /* 512 fuses less the 96 protected ones (rtw8821c.c ptct_efuse_size) */
    g_assert(pos <= RG_WIFI_EFUSE_PHYS - 96);
}

/* ---- interrupt ---- */

static uint32_t rg_wifi_hisr(RgWifiState *s)
{
    /* sdio.c rtw_sdio_rx_isr(): RX_REQUEST stands while the chip has something for the host */
    return s->hisr | (s->rx_count ? HISR_RX_REQUEST : 0);
}

/*
 * Function 1 has an interrupt pending (CCCR INT_PENDING bit 1). The card shows it on DAT1 when IEN1 and
 * the master enable IENM allow (rg_wifi_get_dat_lines()). Every cause in this model arises inside a
 * command, and the host model samples DAT1 when a command ends, so no separate interrupt wire exists.
 */
static bool rg_wifi_irq_pending(RgWifiState *s)
{
    return rg_wifi_powered(s) && s->sd_state == RG_SD_COMMAND && (s->ioe & 2) &&
           (rg_wifi_hisr(s) & s->himr);
}

/* ---- what the chip sends to the host ---- */

static uint8_t *rg_wifi_rx_alloc(RgWifiState *s, unsigned payload, bool c2h)
{
    uint8_t *p;
    unsigned slot;

    if (s->rx_count == RG_WIFI_RX_SLOTS || payload + RG_WIFI_RX_DESC > RG_WIFI_RX_MAX) {
        return NULL;
    }
    slot = (s->rx_head + s->rx_count) % RG_WIFI_RX_SLOTS;
    p = s->rx[slot];
    memset(p, 0, RG_WIFI_RX_MAX);
    /* rx.h: W0 PKT_LEN 13:0 (no driver info, no shift, no PHY status), W2 bit 28 = C2H packet */
    stl_le_p(p, payload);
    stl_le_p(p + 8, c2h ? BIT(28) : 0);
    s->rx_len[slot] = RG_WIFI_RX_DESC + payload;
    s->rx_count++;
    s->n_rx++;
    return p + RG_WIFI_RX_DESC;
}

/*
 * A C2H event from the firmware, delivered as an RX packet (sdio.c rtw_sdio_rx_skb(), fw.c
 * rtw_fw_c2h_cmd_rx_irqsafe()): struct rtw_c2h_cmd { id, seq, payload[] }.
 */
static void rg_wifi_c2h(RgWifiState *s, uint8_t id, const uint8_t *payload, unsigned len)
{
    uint8_t *p = rg_wifi_rx_alloc(s, 2 + len, true);

    if (!p) {
        return;
    }
    p[0] = id;
    p[1] = s->c2h_seq++;
    memcpy(p + 2, payload, len);
}

/*
 * SYNTHETIC access point, made up for this model: answers a probe request sent on 2.4 GHz channel 6
 * with one probe response. BSSID 02:51:45:4d:55:06 (locally administered), SSID "rg34xxsp-model-ap",
 * open, 1 Mbit/s. Nothing can associate with it.
 */
static void rg_wifi_probe_response(RgWifiState *s, const uint8_t *req, unsigned len)
{
    static const uint8_t bssid[6] = { 0x02, 0x51, 0x45, 0x4d, 0x55, 0x06 };
    static const char ssid[] = "rg34xxsp-model-ap";
    uint8_t f[128], *p = f;
    uint8_t *out;
    unsigned n;

    /* rtw8821c.c rtw8821c_set_channel_rf(): the channel number is RF register 0x18 bits 7:0 */
    if (len < 24 || s->mac[REG_RF_A + RF_CFGCH * 4] != 6) {
        return;
    }
    memset(f, 0, sizeof(f));
    p[0] = 0x50;                            /* management, probe response */
    memcpy(p + 4, req + 10, 6);             /* to the requester */
    memcpy(p + 10, bssid, 6);
    memcpy(p + 16, bssid, 6);
    p += 24;
    p += 8;                                 /* timestamp 0 */
    stw_le_p(p, 100); p += 2;               /* beacon interval, TU */
    stw_le_p(p, 0x0001); p += 2;            /* capability: ESS */
    *p++ = 0; *p++ = sizeof(ssid) - 1;
    memcpy(p, ssid, sizeof(ssid) - 1); p += sizeof(ssid) - 1;
    *p++ = 1; *p++ = 4; *p++ = 0x82; *p++ = 0x84; *p++ = 0x8b; *p++ = 0x96;
    *p++ = 3; *p++ = 1; *p++ = 6;           /* DS parameter set: channel 6 */
    n = p - f;
    out = rg_wifi_rx_alloc(s, n + 4, false);    /* + FCS: main.c sets RX_INCLUDES_FCS */
    if (out) {
        memcpy(out, f, n);
        s->n_probe++;
    }
}

/* ---- transmit FIFO ---- */

static void rg_wifi_h2c_packet(RgWifiState *s, const uint8_t *h2c, unsigned len)
{
    uint32_t w0;

    if (len < 8) {
        return;
    }
    s->n_h2c++;
    /* fw.h rtw_h2c_pkt_set_header(): category 6:0, command 15:8, sub command 31:16 */
    w0 = ldl_le_p(h2c);
    if ((w0 & 0x7f) == 0x01 && ((w0 >> 8) & 0xff) == 0xff && (w0 >> 16) == 0x0e) {
        /*
         * H2C_PKT_IQK. rtw8821c.c rtw8821c_do_iqk() then polls RF register RF_DTXLOK for 0xabcde, which
         * the firmware writes when its calibration is done, and reads REG_IQKFAILMSK (left 0: no failure).
         */
        stl_le_p(s->mac + REG_RF_A + RF_DTXLOK * 4, 0xabcde);
    }
}

static void rg_wifi_tx(RgWifiState *s, const uint8_t *buf, unsigned len)
{
    uint32_t w0, w1, w2, w6;
    unsigned size, offset, qsel;
    const uint8_t *frame;

    if (len < RG_WIFI_TX_DESC) {
        return;
    }
    /* tx.h: W0 TXPKTSIZE 15:0, OFFSET 23:16; W1 QSEL 12:8; W2 SPE_RPT bit 19; W6 SW_DEFINE 11:0 */
    w0 = ldl_le_p(buf);
    w1 = ldl_le_p(buf + 4);
    w2 = ldl_le_p(buf + 8);
    w6 = ldl_le_p(buf + 24);
    size = w0 & 0xffff;
    offset = (w0 >> 16) & 0xff;
    qsel = (w1 >> 8) & 0x1f;
    if (offset == 0) {
        /*
         * tx.c rtw_tx_write_data_h2c_get() leaves OFFSET 0 for H2C packets and puts the data right after
         * the descriptor. inferred: 0 stands for "no gap", as for the frames that say 48.
         */
        offset = RG_WIFI_TX_DESC;
    }
    if (offset < RG_WIFI_TX_DESC || offset + size > len) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: TX descriptor does not fit the transfer (offset %u size %u "
                      "in %u bytes)\n", TYPE_RG_WIFI, offset, size, len);
        return;
    }
    frame = buf + offset;
    s->n_tx++;

    switch (qsel) {
    case 0x10:      /* tx.h TX_DESC_QSEL_BEACON: a reserved page, or a slice of the firmware image */
        /*
         * fw.c rtw_fw_write_data_rsvd_page(): the driver clears BIT_BCN_VALID_V1 by writing it, sends the
         * page and waits for the bit. The data is dropped (no firmware runs here).
         */
        s->mac[REG_FIFOPAGE_CTRL_2 + 1] |= 0x80;
        if (!s->fw_running) {
            s->n_fw_bytes += size;
        }
        break;
    case 0x13:      /* TX_DESC_QSEL_H2C */
        rg_wifi_h2c_packet(s, frame, size);
        break;
    default:
        if ((w2 & BIT(19)) && s->fw_running) {
            /*
             * The driver asked for a TX report (tx.c rtw_tx_report_enqueue()): answer C2H_CCX_TX_RPT,
             * sequence number in payload[6] bits 7:2, status in payload[0] bits 7:6 (0 = sent), as
             * tx.c rtw_tx_report_handle() reads it (fw.h GET_CCX_REPORT_*_V0). inferred: the driver
             * also takes the C2H_HALMAC/C2H_CCX_RPT form; which one the firmware uses is not known here.
             */
            uint8_t rpt[8] = { 0 };
            rpt[6] = w6 & 0xfc;
            rg_wifi_c2h(s, 0x03, rpt, sizeof(rpt));
        }
        if (size >= 24 && (frame[0] & 0xfc) == 0x40) {
            rg_wifi_probe_response(s, frame, size);
        }
        break;
    }
}

/* ---- H2C mailbox (fw.c rtw_fw_send_h2c_command()) ---- */

static void rg_wifi_h2c_box(RgWifiState *s, unsigned box)
{
    /*
     * The command is in REG_HMEBOXn (id in byte 0) and REG_HMEBOXn_EX. Nothing the 8821C driver sends
     * this way is answered through a register it polls, so the command is only counted. REG_HMETFR
     * reads 0: every box is free again at once.
     */
    s->n_h2c++;
}

/* ---- MAC / BB / RF register space ---- */

static void rg_wifi_mac_power(RgWifiState *s, bool on)
{
    /*
     * mac.c rtw_mac_power_switch(): REG_CR reads 0xea while the MAC is off. inferred: turning it on
     * resets the MAC registers above the power block; the driver reprograms all it uses after power on.
     */
    if (on) {
        memset(s->mac + 0x100, 0, RG_WIFI_MAC_SIZE - 0x100);
        /* RF_T_METER bits 15:10: the thermal meter reads what the synthetic e-fuse holds (0x1a) */
        stl_le_p(s->mac + REG_RF_A + RF_T_METER * 4, 0x1a << 10);
    } else {
        s->mac[REG_CR] = 0xea;
        s->mac[REG_MCUFW_CTRL] = s->mac[REG_MCUFW_CTRL + 1] = 0;
    }
    s->fw_running = false;
}

static void rg_wifi_fw_start(RgWifiState *s)
{
    /*
     * inferred from mac.c download_firmware_end_flow() and download_firmware_validate(): with the image
     * marked downloaded (BIT_FW_DW_RDY, bit 14) and the CPU enabled, the firmware comes up and sets
     * BIT_FW_INIT_RDY (bit 15); the driver waits for REG_MCUFW_CTRL == 0xc078.
     */
    uint16_t ctrl = lduw_le_p(s->mac + REG_MCUFW_CTRL);

    if (s->fw_running || !(ctrl & BIT(14)) || (ctrl & BIT(0)) || !(s->mac[REG_SYS_FUNC_EN + 1] & BIT(2))) {
        return;
    }
    stw_le_p(s->mac + REG_MCUFW_CTRL, ctrl | BIT(15));
    s->fw_running = true;
    if (s->mac[REG_C2HEVT] == 0xfd) {
        /*
         * main.c rtw_chip_efuse_enable() writes C2H_HW_FEATURE_DUMP (0xfd) before the download and
         * rtw_dump_hw_feature() then expects C2H_HW_FEATURE_REPORT (0x19) with 13 bytes at +2.
         * SYNTHETIC report: second word (efuse.h GET_EFUSE_HW_CAP_*) = bandwidth 7 (80 MHz), NSS 1,
         * antennas 1, protocol 3 (VHT), HCI 0; every other byte 0.
         */
        memset(s->mac + REG_C2HEVT, 0, 16);
        s->mac[REG_C2HEVT] = 0x19;
        stl_le_p(s->mac + REG_C2HEVT + 2 + 4, (7 << 16) | (1 << 19) | (1 << 21) | (3 << 26));
    }
}

static uint8_t rg_wifi_mac_read(RgWifiState *s, uint32_t addr)
{
    uint8_t v = s->mac[addr];

    switch (addr) {
    case REG_SYS_PW_CTRL + 2:
        /* rtw8821c.c card enable flow polls 0x0006 bit 1 for 1 (power ready). inferred: always ready. */
        v |= BIT(1);
        break;
    case REG_HMETFR:
        v = 0;
        break;
    case REG_LTECOEX_CTRL + 3:
        /* util.c ltecoex_read_reg(): LTECOEX_READY (bit 29) before every access. inferred: always. */
        v |= BIT(5);
        break;
    }
    return v;
}

static void rg_wifi_mac_write(RgWifiState *s, uint32_t addr, uint8_t val)
{
    switch (addr) {
    case REG_SYS_PW_CTRL + 1:
        /*
         * rtw8821c.c trans_cardemu_to_act / trans_act_to_cardemu: the driver sets APFM_ONMAC (bit 0) or
         * APFM_OFFMAC (bit 1) and polls for the chip to clear it.
         */
        if (val & BIT(0)) {
            rg_wifi_mac_power(s, true);
        } else if (val & BIT(1)) {
            rg_wifi_mac_power(s, false);
        }
        s->mac[addr] = val & ~3;
        return;
    case REG_SYS_FUNC_EN + 1:
        s->mac[addr] = val;
        if (!(val & BIT(2))) {      /* BIT_FEN_CPUEN off: mac.c wlan_cpu_enable(false) */
            s->fw_running = false;
            s->mac[REG_MCUFW_CTRL + 1] &= ~BIT(7);
        } else {
            rg_wifi_fw_start(s);
        }
        return;
    case REG_EFUSE_CTRL + 3:
        /*
         * efuse.c rtw_dump_physical_efuse_map(): address in bits 17:8, write with BIT_EF_FLAG (31) clear,
         * poll for the flag, data in bits 7:0. The top byte is written last (sdio.c rtw_sdio_writel()).
         */
        s->mac[addr] = val;
        if (!(val & 0x80)) {
            unsigned a = (ldl_le_p(s->mac + REG_EFUSE_CTRL) >> 8) & 0x3ff;
            s->mac[REG_EFUSE_CTRL] = a < RG_WIFI_EFUSE_PHYS ? s->efuse[a] : 0xff;
            s->mac[addr] |= 0x80;
        }
        return;
    case REG_FIFOPAGE_CTRL_2 + 1:
        /* fw.c rtw_fw_write_data_rsvd_page(): BIT_BCN_VALID_V1 (bit 15) is cleared by writing 1 */
        s->mac[addr] = (val & 0x7f) | (val & 0x80 ? 0 : s->mac[addr] & 0x80);
        return;
    case REG_AUTO_LLT_V1:
        /* mac.c priority_queue_cfg(): BIT_AUTO_INIT_LLT_V1 (bit 0) clears itself when the table is built */
        s->mac[addr] = val & ~BIT(0);
        return;
    case REG_DDMA_CH0CTRL + 3:
        /*
         * mac.c iddma_enable() / check_fw_checksum(): BIT_DDMACH0_OWN (31) clears when the copy is done;
         * BIT_DDMACH0_CHKSUM_STS (27) set would mean a checksum error. The model copies nothing and
         * reports no error: the image is not checked.
         */
        s->mac[addr] = val & ~(BIT(7) | BIT(3));
        return;
    case REG_LTECOEX_CTRL + 3:
        /*
         * util.c ltecoex_read_reg() writes 0x800f0000 | offset, ltecoex_reg_write() 0xc00f0000 | offset.
         * inferred: bit 31 starts an access, bit 30 makes it a write, bits 15:0 are the offset.
         */
        s->mac[addr] = val;
        if (val & 0x80) {
            unsigned off = (lduw_le_p(s->mac + REG_LTECOEX_CTRL) / 4) % ARRAY_SIZE(s->ltecoex);
            if (val & 0x40) {
                s->ltecoex[off] = ldl_le_p(s->mac + REG_LTECOEX_WDATA);
            } else {
                stl_le_p(s->mac + REG_LTECOEX_RDATA, s->ltecoex[off]);
            }
        }
        return;
    case REG_SIPI_A + 3:
        /*
         * phy.c rtw_phy_write_rf_reg_sipi(): (register << 20) | 20 data bits; rtw_phy_read_rf() reads the
         * same RF register back at rf_base_addr + 4 * register.
         */
        s->mac[addr] = val;
        {
            uint32_t w = ldl_le_p(s->mac + REG_SIPI_A);
            stl_le_p(s->mac + REG_RF_A + ((w >> 20) & 0xff) * 4, w & 0xfffff);
        }
        return;
    case REG_MCUFW_CTRL + 1:
        s->mac[addr] = val;
        rg_wifi_fw_start(s);
        return;
    }
    s->mac[addr] = val;
    if (addr >= 0x1d0 && addr < 0x1e0 && (addr & 3) == 3) {
        rg_wifi_h2c_box(s, (addr - 0x1d0) / 4);
    }
}

/* ---- SDIO local registers ---- */

static uint32_t rg_wifi_free_txpg(RgWifiState *s, unsigned word)
{
    /*
     * sdio.c rtw_sdio_check_free_txpg(): word 0 = high 11:0, normal 27:16; word 1 = low 11:0, public 27:16;
     * word 2 = extra 11:0. Frames leave the model at once, so every queue is as free as the driver made it:
     * mac.c priority_queue_cfg() and download_firmware_reg_backup() write the page counts to
     * REG_FIFOPAGE_INFO_1..5 (high, low, normal, extra, public).
     */
    uint32_t hpq = lduw_le_p(s->mac + REG_FIFOPAGE_INFO_1) & 0xfff;
    uint32_t lpq = lduw_le_p(s->mac + REG_FIFOPAGE_INFO_1 + 4) & 0xfff;
    uint32_t npq = lduw_le_p(s->mac + REG_FIFOPAGE_INFO_1 + 8) & 0xfff;
    uint32_t exq = lduw_le_p(s->mac + REG_FIFOPAGE_INFO_1 + 12) & 0xfff;
    uint32_t pubq = lduw_le_p(s->mac + REG_FIFOPAGE_INFO_1 + 16) & 0xfff;

    switch (word) {
    case 0:
        return hpq | npq << 16;
    case 1:
        return lpq | pubq << 16;
    default:
        return exq;
    }
}

static void rg_wifi_rx_pop(RgWifiState *s)
{
    if (s->rx_started && s->rx_count) {
        s->rx_head = (s->rx_head + 1) % RG_WIFI_RX_SLOTS;
        s->rx_count--;
    }
    s->rx_started = false;
}

static uint8_t rg_wifi_local_read(RgWifiState *s, uint32_t addr)
{
    addr &= 0xff;
    switch (addr) {
    case SDIO_HIMR ... SDIO_HIMR + 3:
        return s->himr >> (8 * (addr - SDIO_HIMR));
    case SDIO_HISR ... SDIO_HISR + 3:
        return rg_wifi_hisr(s) >> (8 * (addr - SDIO_HISR));
    case SDIO_RX0_REQ_LEN:
        /*
         * sdio.c rtw_sdio_rx_isr() reads the length of the next packet, then that many bytes from the
         * RX FIFO, until the length reads 0. Reading the length again moves on to the next packet.
         */
        rg_wifi_rx_pop(s);
        /* fall through */
    case SDIO_RX0_REQ_LEN + 1 ... SDIO_RX0_REQ_LEN + 3:
        return (s->rx_count ? s->rx_len[s->rx_head] : 0) >> (8 * (addr - SDIO_RX0_REQ_LEN));
    case SDIO_FREE_TXPG ... SDIO_FREE_TXPG + 11:
        return rg_wifi_free_txpg(s, (addr - SDIO_FREE_TXPG) / 4) >> (8 * (addr & 3));
    case SDIO_HSUS_CTRL:
        /*
         * mac.c rtw_mac_pre_system_cfg() and the 8821C power sequences: BIT_HCI_RESUME_RDY (1) is polled
         * for 1 after BIT_HCI_SUS_REQ (0) is cleared and for 0 after it is set.
         */
        return (s->local[addr] & ~BIT(1)) | (s->local[addr] & BIT(0) ? 0 : BIT(1));
    }
    return s->local[addr];
}

static void rg_wifi_local_write(RgWifiState *s, uint32_t addr, uint8_t val)
{
    unsigned sh;

    addr &= 0xff;
    switch (addr) {
    case SDIO_HIMR ... SDIO_HIMR + 3:
        sh = 8 * (addr - SDIO_HIMR);
        s->himr = (s->himr & ~(0xffu << sh)) | (uint32_t)val << sh;
        return;
    case SDIO_HISR ... SDIO_HISR + 3:
        /* sdio.c rtw_sdio_handle_interrupt() writes the handled bits back to clear them */
        s->hisr &= ~((uint32_t)val << (8 * (addr - SDIO_HISR)));
        return;
    case SDIO_HRPWM1:
        /*
         * ps.c rtw_power_mode_change(): the driver toggles bit 7 of RPWM and waits for the firmware to
         * toggle bit 7 of CPWM. inferred: the CPWM1 interrupt (in sdio.c's irq_mask) comes with it.
         */
        if (s->fw_running && ((val ^ s->local[addr]) & 0x80)) {
            s->local[SDIO_HCPWM1_V2] ^= 0x80;
            s->hisr |= HISR_CPWM1;
        }
        break;
    case SDIO_INDIRECT_CFG + 2:
        /*
         * sdio.c rtw_sdio_indirect_reg_cfg(): MAC address in bits 15:0, bit 16 word, 17 dword, 18 write,
         * 19 read, 20 set by the driver and polled as "done" (bit 4 of byte 2). Only used on a UHS bus,
         * which this board does not have.
         */
        {
            uint32_t a = lduw_le_p(s->local + SDIO_INDIRECT_CFG);
            unsigned n = val & 2 ? 4 : val & 1 ? 2 : 1, i;
            for (i = 0; i < n; i++) {
                if (val & 4) {
                    rg_wifi_mac_write(s, (a + i) & 0xffff, s->local[SDIO_INDIRECT_DATA + i]);
                } else if (val & 8) {
                    s->local[SDIO_INDIRECT_DATA + i] = rg_wifi_mac_read(s, (a + i) & 0xffff);
                }
            }
        }
        val |= 0x10;
        break;
    }
    s->local[addr] = val;
}

/* ---- function 1 address space (sdio.h REG_SDIO_CMD_ADDR_*) ---- */

static uint8_t rg_wifi_fn1_read(RgWifiState *s, uint32_t addr)
{
    if (addr & 0x10000) {
        return rg_wifi_mac_read(s, addr & 0xffff);
    }
    if ((addr >> 13) == 0) {
        return rg_wifi_local_read(s, addr);
    }
    return 0;
}

static void rg_wifi_fn1_write(RgWifiState *s, uint32_t addr, uint8_t val)
{
    if (s->debug > 1) {
        qemu_log("rtl8821cs: w %05x = %02x\n", addr, val);
    }
    if (addr & 0x10000) {
        rg_wifi_mac_write(s, addr & 0xffff, val);
    } else if ((addr >> 13) == 0) {
        rg_wifi_local_write(s, addr, val);
    }
}

/* ---- function 0: CCCR, FBR, CIS ---- */

static void rg_wifi_sdio_reset(RgWifiState *s)
{
    s->sd_state = RG_SD_IDLE;
    s->rca = 0;
    s->ioe = s->ien = s->bus_if = s->power = s->speed = 0;
    s->blksize[0] = s->blksize[1] = 0;
    s->xfer_dir = 0;
}

static void rg_wifi_chip_reset(RgWifiState *s)
{
    rg_wifi_sdio_reset(s);
    memset(s->local, 0, sizeof(s->local));
    memset(s->mac, 0, RG_WIFI_MAC_SIZE);
    memset(s->ltecoex, 0, sizeof(s->ltecoex));
    s->himr = s->hisr = 0;
    s->rx_head = s->rx_count = 0;
    s->rx_started = false;
    s->c2h_seq = 0;
    /*
     * main.c rtw_chip_parameter_setup() reads REG_SYS_CFG1: BIT_RTL_ID (23) clear = production chip,
     * BIT_RF_TYPE_ID (27) clear = 1T1R, cut version in bits 15:12. The cut is a model choice (1, "B"):
     * the 8821C power sequences apply to every cut.
     */
    stl_le_p(s->mac + REG_SYS_CFG1, 1 << 12);
    rg_wifi_mac_power(s, false);
}

static uint8_t rg_wifi_fn0_read(RgWifiState *s, uint32_t addr)
{
    switch (addr) {
    case CCCR_REV:
        return 0x43;        /* SDIO 3.00 (bits 7:4 = 4), CCCR/FBR format 3.00 (bits 3:0 = 3) */
    case CCCR_SD_REV:
        return 0x03;        /* SD physical layer 3.0x */
    case CCCR_IOE:
        return s->ioe;
    case CCCR_IOR:
        return s->ioe;      /* a function is ready as soon as it is enabled */
    case CCCR_IEN:
        return s->ien;
    case CCCR_INTP:
        return rg_wifi_irq_pending(s) ? 2 : 0;
    case CCCR_IF:
        return s->bus_if;
    case CCCR_CAPS:
        return 0x13;        /* SDC (CMD52 during data), SMB (block mode), S4MI: sdio.h SDIO_CCCR_CAP_* */
    case CCCR_CIS:
        return CIS0_BASE & 0xff;
    case CCCR_CIS + 1:
        return (CIS0_BASE >> 8) & 0xff;
    case CCCR_BLKSIZE:
        return s->blksize[0] & 0xff;
    case CCCR_BLKSIZE + 1:
        return s->blksize[0] >> 8;
    case CCCR_POWER:
        return s->power & 2;    /* SMPC = 0: no master power control */
    case CCCR_SPEED:
        return 0x01 | (s->speed & 2);   /* SHS: high speed supported; EHS as the host set it */
    case FBR1 + FBR_STD_IF:
        return 0x07;        /* standard interface code 7: WLAN */
    case FBR1 + FBR_CIS:
        return CIS1_BASE & 0xff;
    case FBR1 + FBR_CIS + 1:
        return (CIS1_BASE >> 8) & 0xff;
    case FBR1 + FBR_BLKSIZE:
        return s->blksize[1] & 0xff;
    case FBR1 + FBR_BLKSIZE + 1:
        return s->blksize[1] >> 8;
    case CIS0_BASE ... CIS0_BASE + sizeof(rg_wifi_cis0) - 1:
        return rg_wifi_cis0[addr - CIS0_BASE];
    case CIS1_BASE ... CIS1_BASE + sizeof(rg_wifi_cis1) - 1:
        return rg_wifi_cis1[addr - CIS1_BASE];
    }
    return 0;
}

static void rg_wifi_fn0_write(RgWifiState *s, uint32_t addr, uint8_t val)
{
    switch (addr) {
    case CCCR_IOE:
        s->ioe = val & 2;
        break;
    case CCCR_IEN:
        s->ien = val & 3;
        break;
    case CCCR_ABORT:
        if (val & 8) {      /* RES: I/O card reset (sdio_ops.c sdio_reset()), the card stays selected */
            uint8_t state = s->sd_state;
            uint16_t rca = s->rca;
            rg_wifi_chip_reset(s);
            s->sd_state = state;
            s->rca = rca;
        }
        break;
    case CCCR_IF:
        s->bus_if = val;
        break;
    case CCCR_BLKSIZE:
        s->blksize[0] = (s->blksize[0] & 0xff00) | val;
        break;
    case CCCR_BLKSIZE + 1:
        s->blksize[0] = (s->blksize[0] & 0x00ff) | val << 8;
        break;
    case CCCR_POWER:
        s->power = val;
        break;
    case CCCR_SPEED:
        s->speed = val;
        break;
    case FBR1 + FBR_BLKSIZE:
        s->blksize[1] = (s->blksize[1] & 0xff00) | val;
        break;
    case FBR1 + FBR_BLKSIZE + 1:
        s->blksize[1] = (s->blksize[1] & 0x00ff) | val << 8;
        break;
    }
}

static uint8_t rg_wifi_io_read(RgWifiState *s, unsigned fn, uint32_t addr)
{
    return fn ? rg_wifi_fn1_read(s, addr) : rg_wifi_fn0_read(s, addr);
}

static void rg_wifi_io_write(RgWifiState *s, unsigned fn, uint32_t addr, uint8_t val)
{
    if (fn) {
        rg_wifi_fn1_write(s, addr, val);
    } else {
        rg_wifi_fn0_write(s, addr, val);
    }
}

/* Is this function 1 address one of the FIFOs (sdio.h: 4, 5, 6 = TX high, normal, low; 7 = TX extra / RX)? */
static bool rg_wifi_is_fifo(unsigned fn, uint32_t addr)
{
    return fn == 1 && !(addr & 0x10000) && (addr >> 13) >= 4;
}

/* ---- the SD bus face ---- */

static RgWifiState *rg_wifi_of(SDState *sd)
{
    return RG_WIFI(OBJECT(sd)->parent);
}

static size_t rg_wifi_response(uint8_t *resp, uint32_t r)
{
    stl_be_p(resp, r);
    return 4;
}

static void rg_wifi_xfer_done(RgWifiState *s)
{
    uint32_t i;

    if (s->xfer_dir == 2) {
        if (rg_wifi_is_fifo(s->xfer_fn, s->xfer_addr)) {
            rg_wifi_tx(s, s->xfer, s->xfer_len);
        } else {
            for (i = 0; i < s->xfer_len; i++) {
                rg_wifi_io_write(s, s->xfer_fn, (s->xfer_addr + (s->xfer_incr ? i : 0)) & 0x1ffff,
                                 s->xfer[i]);
            }
        }
    }
    s->xfer_dir = 0;
}

static size_t rg_wifi_do_command(SDState *sd, SDRequest *req, uint8_t *resp, size_t respsz)
{
    RgWifiState *s = rg_wifi_of(sd);
    uint32_t arg = req->arg, addr, count;
    unsigned fn;
    uint8_t v;

    /* The chip is held in reset, or has no supply: nothing drives the CMD line */
    if (!rg_wifi_powered(s) || respsz < 4) {
        return 0;
    }
    if (s->debug) {
        qemu_log("rtl8821cs: CMD%u arg %08x\n", req->cmd, arg);
    }
    s->xfer_dir = 0;

    switch (req->cmd) {
    case 0:
        /*
         * GO_IDLE_STATE has no response (mmc_ops.c mmc_go_idle(), MMC_RSP_NONE). inferred: it leaves an
         * I/O-only card's state alone; Linux resets the I/O part with CMD52 (sdio_reset()) instead.
         */
        return 0;

    case 5:     /* IO_SEND_OP_COND, R4 (sdio_ops.c mmc_send_io_op_cond()) */
        s->n_cmd5++;
        if (s->sd_state != RG_SD_IDLE) {
            return 0;
        }
        /* one I/O function, no memory, ready at once, 3.3 V window */
        return rg_wifi_response(resp, R4_READY | R4_NUM_FUNCS(1) | SDIO_OCR_3V3);

    case 3:     /* SEND_RELATIVE_ADDR, R6 */
        if (s->sd_state == RG_SD_COMMAND) {
            return 0;
        }
        s->rca = 0x0001;
        s->sd_state = RG_SD_STANDBY;
        return rg_wifi_response(resp, (uint32_t)s->rca << 16);

    case 7:     /* SELECT/DESELECT_CARD, R1b */
        if (s->sd_state == RG_SD_IDLE) {
            return 0;
        }
        if ((arg >> 16) != s->rca) {
            s->sd_state = RG_SD_STANDBY;
            return 0;
        }
        s->sd_state = RG_SD_COMMAND;
        return rg_wifi_response(resp, 0x00001e00);  /* CURRENT_STATE = 15: reserved for I/O mode */

    case 52:    /* IO_RW_DIRECT, R5 (sdio_ops.c mmc_io_rw_direct_host()) */
        if (s->sd_state != RG_SD_COMMAND) {
            /* sdio_ops.c sdio_reset() sends this before CMD5 and ignores the missing answer */
            return 0;
        }
        fn = (arg >> 28) & 7;
        addr = (arg >> 9) & 0x1ffff;
        if (fn > 1) {
            return rg_wifi_response(resp, R5_STATE_CMD | R5_FUNCTION_NUMBER);
        }
        if (arg & BIT(31)) {
            rg_wifi_io_write(s, fn, addr, arg & 0xff);
            v = (arg & BIT(27)) ? rg_wifi_io_read(s, fn, addr) : arg & 0xff;
        } else {
            v = rg_wifi_io_read(s, fn, addr);
        }
        return rg_wifi_response(resp, R5_STATE_CMD | v);

    case 53:    /* IO_RW_EXTENDED, R5 then data (sdio_ops.c mmc_io_rw_extended()) */
        if (s->sd_state != RG_SD_COMMAND) {
            return 0;
        }
        fn = (arg >> 28) & 7;
        addr = (arg >> 9) & 0x1ffff;
        count = arg & 0x1ff;
        if (fn > 1) {
            return rg_wifi_response(resp, R5_STATE_CMD | R5_FUNCTION_NUMBER);
        }
        if (arg & BIT(27)) {
            /* block mode; a count of 0 (until aborted) is not something Linux sends */
            count *= s->blksize[fn];
        } else if (count == 0) {
            count = 512;
        }
        if (count == 0 || count > RG_WIFI_DATA_MAX) {
            return rg_wifi_response(resp, R5_STATE_CMD | R5_ERROR | R5_OUT_OF_RANGE);
        }
        s->xfer_fn = fn;
        s->xfer_addr = addr;
        s->xfer_incr = arg & BIT(26);
        s->xfer_len = count;
        s->xfer_pos = 0;
        if (arg & BIT(31)) {
            s->xfer_dir = 2;
        } else {
            uint32_t i;
            s->xfer_dir = 1;
            if (rg_wifi_is_fifo(fn, addr)) {
                /* sdio.c rtw_sdio_read_port(): the packet whose length REG_SDIO_RX0_REQ_LEN gave */
                unsigned have = s->rx_count ? s->rx_len[s->rx_head] : 0;
                memset(s->xfer, 0, count);
                if (have) {
                    memcpy(s->xfer, s->rx[s->rx_head], MIN(have, count));
                    s->rx_started = true;
                }
            } else {
                for (i = 0; i < count; i++) {
                    s->xfer[i] = rg_wifi_io_read(s, fn, (addr + (s->xfer_incr ? i : 0)) & 0x1ffff);
                }
            }
        }
        return rg_wifi_response(resp, R5_STATE_TRN);

    default:
        /* memory-card commands (CMD8, ACMD41, CMD2, ...): an I/O-only card does not answer them */
        return 0;
    }
}

static size_t rg_wifi_write_data(SDState *sd, const void *buf, size_t len)
{
    RgWifiState *s = rg_wifi_of(sd);
    size_t n = len;

    if (s->xfer_dir == 2) {
        n = MIN(len, s->xfer_len - s->xfer_pos);
        memcpy(s->xfer + s->xfer_pos, buf, n);
        s->xfer_pos += n;
        if (s->xfer_pos == s->xfer_len) {
            rg_wifi_xfer_done(s);
        }
    }
    return n ? n : len;
}

static size_t rg_wifi_read_data(SDState *sd, void *buf, size_t len)
{
    RgWifiState *s = rg_wifi_of(sd);
    size_t n;

    if (s->xfer_dir != 1) {
        memset(buf, 0, len);
        return len;
    }
    n = MIN(len, s->xfer_len - s->xfer_pos);
    memcpy(buf, s->xfer + s->xfer_pos, n);
    s->xfer_pos += n;
    if (s->xfer_pos == s->xfer_len) {
        rg_wifi_xfer_done(s);
    }
    return n;
}

static bool rg_wifi_receive_ready(SDState *sd)
{
    return rg_wifi_of(sd)->xfer_dir == 2;
}

static bool rg_wifi_data_ready(SDState *sd)
{
    return rg_wifi_of(sd)->xfer_dir == 1;
}

static uint8_t rg_wifi_get_dat_lines(SDState *sd)
{
    RgWifiState *s = rg_wifi_of(sd);

    /* SDIO specification, "SDIO interrupts": the card signals an interrupt by holding DAT1 low */
    return rg_wifi_irq_pending(s) && (s->ien & 3) == 3 ? 0xd : 0xf;
}

static bool rg_wifi_get_cmd_line(SDState *sd)
{
    return true;
}

static void rg_wifi_set_voltage(SDState *sd, uint16_t millivolts)
{
}

static bool rg_wifi_get_inserted(SDState *sd)
{
    return true;    /* soldered down: "non-removable" in the device tree */
}

static bool rg_wifi_get_readonly(SDState *sd)
{
    return false;
}


/* ---- the chip device ---- */

static void rg_wifi_pins_changed(RgWifiState *s, bool was_powered)
{
    /*
     * inferred: losing the supply or asserting the reset pin (CHIP_EN on the module) puts the whole chip,
     * SDIO interface included, back to its power-on state. The pwrseq (mmc-pwrseq-simple) asserts PG18
     * before power-up and releases it afterwards.
     */
    if (was_powered && !rg_wifi_powered(s)) {
        rg_wifi_chip_reset(s);
    }
}

static void rg_wifi_set_vcc(void *opaque, int n, int level)
{
    RgWifiState *s = opaque;
    bool was = rg_wifi_powered(s);

    s->vcc = level;
    rg_wifi_pins_changed(s, was);
}

static void rg_wifi_set_reset_n(void *opaque, int n, int level)
{
    RgWifiState *s = opaque;
    bool was = rg_wifi_powered(s);

    s->reset_n = level;
    rg_wifi_pins_changed(s, was);
}

static void rg_wifi_reset(DeviceState *dev)
{
    RgWifiState *s = RG_WIFI(dev);

    /* the pin levels belong to the PMIC and the PIO, which publish them again on their own reset */
    rg_wifi_chip_reset(s);
    s->n_cmd5 = s->n_fw_bytes = s->n_h2c = s->n_tx = s->n_rx = s->n_probe = 0;
}

static bool rg_wifi_get_powered(Object *obj, Error **errp)
{
    return rg_wifi_powered(RG_WIFI(obj));
}

/* The chip sits on no bus of its own; its SD bus face is in the reset tree and resets the chip. */
static void rg_wifi_sdio_card_reset(DeviceState *dev)
{
    rg_wifi_reset(DEVICE(OBJECT(dev)->parent));
}

static void rg_wifi_sdio_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    SDCardClass *sc = (SDCardClass *)object_class_dynamic_cast_assert(klass, TYPE_SDMMC_COMMON_,
                                                                      __FILE__, __LINE__, __func__);

    dc->desc = "RTL8821CS SDIO interface";
    dc->vmsd = NULL;
    dc->user_creatable = false;
    device_class_set_legacy_reset(dc, rg_wifi_sdio_card_reset);
    sc->do_command = rg_wifi_do_command;
    sc->write_data = rg_wifi_write_data;
    sc->read_data = rg_wifi_read_data;
    sc->receive_ready = rg_wifi_receive_ready;
    sc->data_ready = rg_wifi_data_ready;
    sc->set_voltage = rg_wifi_set_voltage;
    sc->get_dat_lines = rg_wifi_get_dat_lines;
    sc->get_cmd_line = rg_wifi_get_cmd_line;
    sc->get_inserted = rg_wifi_get_inserted;
    sc->get_readonly = rg_wifi_get_readonly;
}

static void rg_wifi_init(Object *obj)
{
    RgWifiState *s = RG_WIFI(obj);
    DeviceState *dev = DEVICE(obj);

    s->mac = g_malloc0(RG_WIFI_MAC_SIZE);
    s->xfer = g_malloc0(RG_WIFI_DATA_MAX);
    s->card = qdev_new(TYPE_RG_WIFI_SDIO);
    object_property_add_child(obj, "sdio", OBJECT(s->card));
    qdev_init_gpio_in_named(dev, rg_wifi_set_vcc, "vcc", 1);
    qdev_init_gpio_in_named(dev, rg_wifi_set_reset_n, "reset-n", 1);
    object_property_add_bool(obj, "powered", rg_wifi_get_powered, NULL);
    object_property_add_uint32_ptr(obj, "cmd5-count", &s->n_cmd5, OBJ_PROP_FLAG_READ);
    object_property_add_uint32_ptr(obj, "firmware-bytes", &s->n_fw_bytes, OBJ_PROP_FLAG_READ);
    object_property_add_uint32_ptr(obj, "h2c-count", &s->n_h2c, OBJ_PROP_FLAG_READ);
    object_property_add_uint32_ptr(obj, "tx-count", &s->n_tx, OBJ_PROP_FLAG_READ);
    object_property_add_uint32_ptr(obj, "rx-count", &s->n_rx, OBJ_PROP_FLAG_READ);
    object_property_add_uint32_ptr(obj, "probe-responses", &s->n_probe, OBJ_PROP_FLAG_READ);
}

static void rg_wifi_finalize(Object *obj)
{
    RgWifiState *s = RG_WIFI(obj);

    g_free(s->mac);
    g_free(s->xfer);
}

static void rg_wifi_realize(DeviceState *dev, Error **errp)
{
    RgWifiState *s = RG_WIFI(dev);

    rg_wifi_pack_efuse(s);
    rg_wifi_chip_reset(s);
}

static const VMStateDescription rg_wifi_vmstate = {
    .name = TYPE_RG_WIFI,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(vcc, RgWifiState),
        VMSTATE_BOOL(reset_n, RgWifiState),
        VMSTATE_UINT8(sd_state, RgWifiState),
        VMSTATE_UINT16(rca, RgWifiState),
        VMSTATE_UINT8(ioe, RgWifiState),
        VMSTATE_UINT8(ien, RgWifiState),
        VMSTATE_UINT8(bus_if, RgWifiState),
        VMSTATE_UINT8(power, RgWifiState),
        VMSTATE_UINT8(speed, RgWifiState),
        VMSTATE_UINT16_ARRAY(blksize, RgWifiState, 2),
        VMSTATE_UINT8(xfer_dir, RgWifiState),
        VMSTATE_UINT8(xfer_fn, RgWifiState),
        VMSTATE_BOOL(xfer_incr, RgWifiState),
        VMSTATE_UINT32(xfer_addr, RgWifiState),
        VMSTATE_UINT32(xfer_len, RgWifiState),
        VMSTATE_UINT32(xfer_pos, RgWifiState),
        VMSTATE_BUFFER_POINTER_UNSAFE(xfer, RgWifiState, 0, RG_WIFI_DATA_MAX),
        VMSTATE_UINT8_ARRAY(local, RgWifiState, 0x100),
        VMSTATE_BUFFER_POINTER_UNSAFE(mac, RgWifiState, 0, RG_WIFI_MAC_SIZE),
        VMSTATE_UINT32(himr, RgWifiState),
        VMSTATE_UINT32(hisr, RgWifiState),
        VMSTATE_UINT32_ARRAY(ltecoex, RgWifiState, 0x40),
        VMSTATE_BOOL(fw_running, RgWifiState),
        VMSTATE_UINT8_2DARRAY(rx, RgWifiState, RG_WIFI_RX_SLOTS, RG_WIFI_RX_MAX),
        VMSTATE_UINT16_ARRAY(rx_len, RgWifiState, RG_WIFI_RX_SLOTS),
        VMSTATE_UINT8(rx_head, RgWifiState),
        VMSTATE_UINT8(rx_count, RgWifiState),
        VMSTATE_BOOL(rx_started, RgWifiState),
        VMSTATE_UINT8(c2h_seq, RgWifiState),
        VMSTATE_UINT32(n_cmd5, RgWifiState),
        VMSTATE_UINT32(n_fw_bytes, RgWifiState),
        VMSTATE_UINT32(n_h2c, RgWifiState),
        VMSTATE_UINT32(n_tx, RgWifiState),
        VMSTATE_UINT32(n_rx, RgWifiState),
        VMSTATE_UINT32(n_probe, RgWifiState),
        VMSTATE_END_OF_LIST()
    },
};

static const Property rg_wifi_props[] = {
    /* 1: log SDIO commands, 2: also every function 1 register write (qemu_log, -D file) */
    DEFINE_PROP_UINT8("debug", RgWifiState, debug, 0),
};

static void rg_wifi_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->desc = "Realtek RTL8821CS, Wi-Fi function (SDIO)";
    dc->realize = rg_wifi_realize;
    dc->vmsd = &rg_wifi_vmstate;
    dc->user_creatable = false;
    device_class_set_legacy_reset(dc, rg_wifi_reset);
    device_class_set_props(dc, rg_wifi_props);
}

static const TypeInfo rg_wifi_types[] = {
    {
        .name = TYPE_RG_WIFI,
        .parent = TYPE_DEVICE,
        .instance_size = sizeof(RgWifiState),
        .instance_init = rg_wifi_init,
        .instance_finalize = rg_wifi_finalize,
        .class_init = rg_wifi_class_init,
    },
    {
        .name = TYPE_RG_WIFI_SDIO,
        .parent = TYPE_SDMMC_COMMON_,
        .class_init = rg_wifi_sdio_class_init,
    },
};

DEFINE_TYPES(rg_wifi_types)

/* ---- board glue (declared in include/hw/arm/rg34xxsp.h) ---- */

static bool rg_wifi_enabled = true;

static bool rg_wifi_get_enabled(Object *obj, Error **errp)
{
    return rg_wifi_enabled;
}

static void rg_wifi_set_enabled(Object *obj, bool value, Error **errp)
{
    rg_wifi_enabled = value;
}

void rg34xxsp_wifi_class_init(ObjectClass *machine_class)
{
    object_class_property_add_bool(machine_class, "wifi", rg_wifi_get_enabled, rg_wifi_set_enabled);
    object_class_property_set_description(machine_class, "wifi",
        "RTL8821CS Wi-Fi chip on SMHC1 (default on; off leaves the SDIO bus empty)");
}

static int rg_wifi_find_host(Object *obj, void *opaque)
{
    Object **found = opaque;

    if (object_dynamic_cast(obj, TYPE_AW_SDHOST)) {
        MemoryRegion *mr = sysbus_mmio_get_region(SYS_BUS_DEVICE(obj), 0);
        if (mr && memory_region_is_mapped(mr) && mr->addr == 0x04021000) {  /* mmc@4021000 */
            *found = obj;
            return 1;
        }
    }
    return 0;
}

void rg34xxsp_wifi_create(MachineState *machine, DeviceState *pio, DeviceState *pmic)
{
    Object *host = NULL;
    DeviceState *dev;
    RgWifiState *s;

    if (!rg_wifi_enabled) {
        return;
    }
    object_child_foreach_recursive(object_get_root(), rg_wifi_find_host, &host);
    if (!host) {
        error_setg(&error_fatal, "rg34xxsp: no SD host at SMHC1 for the Wi-Fi chip");
        return;
    }
    dev = qdev_new(TYPE_RG_WIFI);
    s = RG_WIFI(dev);
    object_property_add_child(OBJECT(machine), "wlan", OBJECT(dev));
    qdev_realize_and_unref(dev, NULL, &error_fatal);
    qdev_realize_and_unref(s->card, qdev_get_child_bus(DEVICE(host), "sd-bus"), &error_fatal);
    /* vmmc-supply = cldo4 "vcc-wifi"; mmc-pwrseq reset-gpios = PG18, active low */
    qdev_connect_gpio_out_named(pmic, "cldo4", 0, qdev_get_gpio_in_named(dev, "vcc", 0));
    qdev_connect_gpio_out_named(pio, "pad-out", RG_PIN(RG_PG, 18),
                                qdev_get_gpio_in_named(dev, "reset-n", 0));
}
