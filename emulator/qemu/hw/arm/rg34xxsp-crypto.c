/*
 * Anbernic RG34XX-SP (Allwinner H700 / H616 family) machine:
 * the crypto engine (CE).
 *
 *   TYPE_RG_CE   crypto@1904000, compatible allwinner,sun50i-h616-crypto, as
 *                Linux drivers/crypto/allwinner/sun8i-ce/ drives it with
 *                ce_h616_variant (sun8i-ce-core.c).
 *
 * What that variant uses, and so what is here:
 *   - task descriptors (struct ce_task, sun8i-ce.h) whose address fields
 *     hold the bus address divided by 4 (needs_word_addresses);
 *   - CE_TDQ, CE_ICR, CE_ISR, CE_TLR, CE_ESR and the die ID in CE_CTR;
 *   - AES, DES and 3DES in ECB and CBC, length in bytes;
 *   - MD5, SHA-1, SHA-224, SHA-256, SHA-384 and SHA-512 over data the
 *     driver has already padded, length in bits;
 *   - the TRNG of method 0x1c (CE_ALG_TRNG_V2), length in bytes.
 * At the pinned kernel the driver has no PRNG part (there is no
 * sun8i-ce-prng.c), so no PRNG method is modelled.
 *
 * The mathematics is QEMU's: crypto/cipher.h, crypto/hash.h and the random
 * source behind qemu/guest-random.h (crypto/random.h). A QEMU built without
 * a crypto library has no cipher behind crypto/cipher.h and no SHA-224
 * behind crypto/hash.h. AES then falls back on QEMU's own AES core
 * (crypto/aes.h); anything else that is missing ends the task with
 * CE_ERR_ALGO_NOTSUP in CE_ESR, which the driver reports and turns into
 * -EFAULT. A missing algorithm never produces data.
 *
 * Written from the driver at torvalds/linux 97d73c8; comments name the
 * driver function each behaviour follows. "inferred" marks behaviour the
 * driver does not state. Desk work: nothing here was compared with real
 * hardware.
 *
 * Copyright (c) 2026 The ReduxOS project
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "qemu/bitops.h"
#include "qemu/bswap.h"
#include "qemu/guest-random.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/units.h"
#include "crypto/aes.h"
#include "crypto/cipher.h"
#include "crypto/hash.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/resettable.h"
#include "hw/core/sysbus.h"
#include "migration/vmstate.h"
#include "system/dma.h"
#include "hw/arm/rg34xxsp.h"

OBJECT_DECLARE_SIMPLE_TYPE(RgCeState, RG_CE)

/* ---- registers: sun8i-ce.h "CE Registers" ---- */

#define RG_CE_MMIO_SIZE         0x800   /* reg = <0x1904000 0x800> */

#define CE_TDQ                  0x00    /* task descriptor address */
#define CE_CTR                  0x04    /* die ID: sun8i_ce_probe() */
#define CE_ICR                  0x08    /* interrupt enable, a bit per flow */
#define CE_ISR                  0x0c    /* interrupt status, a bit per flow */
#define CE_TLR                  0x10    /* task load */
#define CE_ESR                  0x18    /* error status */
/*
 * sun8i-ce.h also names CE_TSR 0x14, CE_CSSGR 0x1c, CE_CDSGR 0x20,
 * CE_CSAR 0x24, CE_CDAR 0x28 and CE_TPR 0x2c; the driver never touches
 * them, so they are not modelled and an access is logged (-d unimp).
 */

#define CE_NFLOW                4       /* MAXFLOW */
#define CE_FLOW_MASK            (BIT(CE_NFLOW) - 1)
#define CE_CTR_DIE_ID_SHIFT     16      /* CE_DIE_ID_SHIFT */
#define CE_CTR_DIE_ID_MASK      0x07    /* CE_DIE_ID_MASK */
#define CE_TLR_START            BIT(0)  /* sun8i_ce_run_task() */

/* CE_ESR, variant .esr = ESR_H6: 8 bits per flow (sun8i_ce_run_task()) */
#define CE_ESR_FLOW_SHIFT       8
#define CE_ERR_ALGO_NOTSUP      BIT(0)
#define CE_ERR_DATALEN          BIT(1)
#define CE_ERR_ADDR_INVALID     BIT(5)
/* CE_ERR_KEYSRAM BIT(2) and CE_ERR_KEYLADDER BIT(6) are never raised here */

/*
 * The die ID the driver prints at probe ("CryptoEngine Die ID %x"). No open
 * source gives the H616's value: 0 is SYNTHETIC.
 */
#define RG_CE_DIE_ID            0

/* ---- task descriptor: struct ce_task, sun8i-ce.h ---- */

#define CE_MAX_SG               8       /* MAX_SG */
enum {
    T_ID,               /* flow number: cet->t_id = cpu_to_le32(flow) */
    T_COMMON_CTL,
    T_SYM_CTL,
    T_ASYM_CTL,
    T_KEY,
    T_IV,
    T_CTR,
    T_DLEN,
    T_SRC,                              /* MAX_SG x { addr, len } */
    T_DST = T_SRC + 2 * CE_MAX_SG,
    T_NEXT = T_DST + 2 * CE_MAX_SG,
    T_WORDS = T_NEXT + 4,               /* next + reserved[3]: 176 bytes */
};

/* t_common_ctl */
#define CE_COMM_METHOD          0x7f    /* what sun8i_ce_run_task() copies */
#define CE_COMM_DECRYPTION      BIT(8)  /* CE_DECRYPTION */
#define CE_COMM_INT             BIT(31)
#define CE_ALG_AES              0
#define CE_ALG_DES              1
#define CE_ALG_3DES             2
#define CE_ALG_MD5              16
#define CE_ALG_SHA1             17
#define CE_ALG_SHA224           18
#define CE_ALG_SHA256           19
#define CE_ALG_SHA384           20
#define CE_ALG_SHA512           21
#define CE_ALG_TRNG_V2          0x1c

/* t_sym_ctl */
#define CE_SYM_KEYSIZE          0x3     /* CE_AES_128BITS, _192BITS, _256BITS */
#define CE_SYM_OP_CBC           BIT(8)  /* CE_OP_CBC; CE_OP_ECB is 0 */

/*
 * The model's own bound on one task, so that a wild descriptor cannot make
 * QEMU allocate without limit. It is not a hardware figure: the largest
 * task the driver can build is 8 scatterlist entries.
 */
#define RG_CE_MAX_BYTES         (64 * MiB)

/* Main CCU, drivers/clk/sunxi-ng/ccu-sun50i-h616.c */
#define CCU_CE_BGR              0x68c
#define CCU_CE_BGR_GATE         BIT(0)  /* bus_ce_clk */
#define CCU_CE_BGR_RST          BIT(16) /* [RST_BUS_CE] */

struct RgCeState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    qemu_irq irq;
    MemoryRegion *dma_mr;
    AddressSpace dma_as;

    uint32_t tdq;
    uint32_t icr;
    uint32_t isr;
    uint32_t esr;

    /* counters for a test, not hardware (read-only QOM properties) */
    uint32_t stat_tasks;        /* tasks started */
    uint32_t stat_errors;       /* tasks that ended with an error in CE_ESR */
    uint32_t stat_cipher;       /* by kind, completed without error */
    uint32_t stat_hash;
    uint32_t stat_trng;
};

static void rg_ce_update_irq(RgCeState *s)
{
    /* ce_irq_handler(): one line for all flows; CE_ICR gates each flow */
    qemu_set_irq(s->irq, (s->isr & s->icr & CE_FLOW_MASK) != 0);
}

static void rg_ce_reset_regs(RgCeState *s)
{
    s->tdq = 0;
    s->icr = 0;
    s->isr = 0;
    s->esr = 0;
    rg_ce_update_irq(s);
}

/*
 * The block's bus clock gate and reset line are in the main clock unit.
 * sun8i_ce_pm_resume() turns the clocks on and releases the reset before
 * the driver touches a register; sun8i_ce_pm_suspend() asserts the reset.
 *
 * inferred: while the reset is asserted the registers hold their reset
 * values, and without the bus clock they cannot be reached. From how every
 * sunxi block behaves and from the driver setting its CE_ICR bit again for
 * every task (sun8i_ce_run_task()). The model looks at the clock unit when a
 * register is accessed, not when the clock unit is written.
 */
static bool rg_ce_alive(RgCeState *s, hwaddr addr, bool write)
{
    uint32_t bgr = rg34xxsp_ccu_peek(CCU_CE_BGR);

    if (!(bgr & CCU_CE_BGR_RST)) {
        rg_ce_reset_regs(s);
    }
    if ((bgr & (CCU_CE_BGR_RST | CCU_CE_BGR_GATE)) ==
        (CCU_CE_BGR_RST | CCU_CE_BGR_GATE)) {
        return true;
    }
    qemu_log_mask(LOG_GUEST_ERROR, "rg34xxsp-ce: %s of register 0x%"
                  HWADDR_PRIx " while the block is %s\n",
                  write ? "write" : "read", addr,
                  bgr & CCU_CE_BGR_RST ? "not clocked" : "in reset");
    return false;
}

/* ---- guest memory ---- */

/* needs_word_addresses, desc_addr_val(): the field holds address / 4 */
static hwaddr rg_ce_addr(uint32_t field)
{
    return (hwaddr)field << 2;
}

static bool rg_ce_mem_read(RgCeState *s, uint32_t field, void *buf, size_t len)
{
    return dma_memory_read(&s->dma_as, rg_ce_addr(field), buf, len,
                           MEMTXATTRS_UNSPECIFIED) == MEMTX_OK;
}

/*
 * Scatter lists (struct sginfo: address / 4, length in 32-bit words; see
 * sun8i_ce_cipher_prepare()). The entries are used in order until the
 * task's length is covered.
 * inferred: the task length (t_dlen) is the amount of data and a list that
 * cannot cover it is a data length error. The driver always makes the two
 * agree.
 * Returns 0 or the CE_ERR_ bit.
 */
static uint32_t rg_ce_sg_rw(RgCeState *s, const uint32_t *sg, uint8_t *buf,
                            size_t len, bool write)
{
    unsigned i;

    for (i = 0; i < CE_MAX_SG && len; i++) {
        hwaddr addr = rg_ce_addr(sg[2 * i]);
        size_t n = MIN(len, (size_t)sg[2 * i + 1] * 4);
        MemTxResult res;

        if (!n) {
            continue;
        }
        if (write) {
            res = dma_memory_write(&s->dma_as, addr, buf, n,
                                   MEMTXATTRS_UNSPECIFIED);
        } else {
            res = dma_memory_read(&s->dma_as, addr, buf, n,
                                  MEMTXATTRS_UNSPECIFIED);
        }
        if (res != MEMTX_OK) {
            qemu_log_mask(LOG_GUEST_ERROR, "rg34xxsp-ce: bad %s address 0x%"
                          HWADDR_PRIx " (%zu bytes)\n",
                          write ? "destination" : "source", addr, n);
            return CE_ERR_ADDR_INVALID;
        }
        buf += n;
        len -= n;
    }
    if (len) {
        qemu_log_mask(LOG_GUEST_ERROR, "rg34xxsp-ce: %s list is %zu bytes "
                      "short of the task length\n",
                      write ? "destination" : "source", len);
        return CE_ERR_DATALEN;
    }
    return 0;
}

/* A failure in QEMU's crypto code: log why; the guest gets "not supported" */
static uint32_t rg_ce_qcrypto_failed(const char *what, Error *err)
{
    qemu_log_mask(LOG_UNIMP, "rg34xxsp-ce: %s: %s\n", what,
                  err ? error_get_pretty(err) : "failed");
    error_free(err);
    return CE_ERR_ALGO_NOTSUP;
}

/* ---- ciphers: sun8i-ce-cipher.c, sun8i_ce_cipher_prepare() ---- */

/* ECB or CBC with QEMU's own AES core, for a QEMU built without a library */
static void rg_ce_aes_builtin(const uint8_t *key, unsigned klen,
                              const uint8_t *iv, bool cbc, bool decrypt,
                              const uint8_t *in, uint8_t *out, size_t len)
{
    AES_KEY k;
    uint8_t chain[AES_BLOCK_SIZE];
    uint8_t blk[AES_BLOCK_SIZE];
    size_t off;
    unsigned i;

    if (decrypt) {
        AES_set_decrypt_key(key, klen * 8, &k);
    } else {
        AES_set_encrypt_key(key, klen * 8, &k);
    }
    if (cbc) {
        memcpy(chain, iv, AES_BLOCK_SIZE);
    }
    for (off = 0; off < len; off += AES_BLOCK_SIZE) {
        if (!cbc) {
            if (decrypt) {
                AES_decrypt(in + off, out + off, &k);
            } else {
                AES_encrypt(in + off, out + off, &k);
            }
        } else if (decrypt) {
            AES_decrypt(in + off, blk, &k);
            for (i = 0; i < AES_BLOCK_SIZE; i++) {
                out[off + i] = blk[i] ^ chain[i];
            }
            memcpy(chain, in + off, AES_BLOCK_SIZE);
        } else {
            for (i = 0; i < AES_BLOCK_SIZE; i++) {
                blk[i] = in[off + i] ^ chain[i];
            }
            AES_encrypt(blk, out + off, &k);
            memcpy(chain, out + off, AES_BLOCK_SIZE);
        }
    }
}

static uint32_t rg_ce_cipher(RgCeState *s, const uint32_t *t, unsigned method)
{
    static const QCryptoCipherAlgo aes_alg[] = {
        QCRYPTO_CIPHER_ALGO_AES_128,    /* CE_AES_128BITS */
        QCRYPTO_CIPHER_ALGO_AES_192,    /* CE_AES_192BITS */
        QCRYPTO_CIPHER_ALGO_AES_256,    /* CE_AES_256BITS */
    };
    bool decrypt = t[T_COMMON_CTL] & CE_COMM_DECRYPTION;
    bool cbc = t[T_SYM_CTL] & CE_SYM_OP_CBC;
    QCryptoCipherMode mode = cbc ? QCRYPTO_CIPHER_MODE_CBC
                                 : QCRYPTO_CIPHER_MODE_ECB;
    size_t len = t[T_DLEN];             /* cipher_t_dlen_in_bytes */
    unsigned ksel = t[T_SYM_CTL] & CE_SYM_KEYSIZE;
    QCryptoCipherAlgo alg;
    g_autofree uint8_t *in = NULL;
    g_autofree uint8_t *out = NULL;
    uint8_t key[32], iv[AES_BLOCK_SIZE];
    unsigned klen, blk;
    uint32_t err;

    /*
     * The driver sets only the key size and CE_OP_CBC in t_sym_ctl, and
     * nothing in t_asym_ctl. Any other bit asks for something the driver
     * does not describe: not modelled.
     */
    if (t[T_SYM_CTL] & ~(CE_SYM_KEYSIZE | CE_SYM_OP_CBC) || t[T_ASYM_CTL]) {
        qemu_log_mask(LOG_UNIMP, "rg34xxsp-ce: cipher control bits that are "
                      "not modelled: sym 0x%08x asym 0x%08x\n",
                      t[T_SYM_CTL], t[T_ASYM_CTL]);
        return CE_ERR_ALGO_NOTSUP;
    }
    switch (method) {
    case CE_ALG_AES:
        if (ksel >= ARRAY_SIZE(aes_alg)) {
            return CE_ERR_ALGO_NOTSUP;
        }
        alg = aes_alg[ksel];
        klen = 16 + 8 * ksel;
        blk = AES_BLOCK_SIZE;
        break;
    case CE_ALG_DES:
        /* in the variant's alg_cipher[], though ce_algs[] has no DES entry */
        alg = QCRYPTO_CIPHER_ALGO_DES;
        klen = 8;
        blk = 8;
        break;
    default: /* CE_ALG_3DES: K1, K2, K3 as sun8i_ce_des3_setkey() keeps them */
        alg = QCRYPTO_CIPHER_ALGO_3DES;
        klen = 24;
        blk = 8;
        break;
    }
    /*
     * inferred: only whole blocks. The driver sends nothing else: it uses
     * its software fallback unless the length is a multiple of 16
     * (sun8i_ce_cipher_need_fallback()).
     */
    if (!len || len % blk || len > RG_CE_MAX_BYTES) {
        qemu_log_mask(LOG_GUEST_ERROR, "rg34xxsp-ce: cipher length %zu\n",
                      len);
        return CE_ERR_DATALEN;
    }
    if (!rg_ce_mem_read(s, t[T_KEY], key, klen) ||
        (cbc && !rg_ce_mem_read(s, t[T_IV], iv, blk))) {
        qemu_log_mask(LOG_GUEST_ERROR, "rg34xxsp-ce: bad key or IV address\n");
        return CE_ERR_ADDR_INVALID;
    }
    in = g_malloc(len);
    out = g_malloc(len);
    err = rg_ce_sg_rw(s, &t[T_SRC], in, len, false);
    if (err) {
        return err;
    }

    if (qcrypto_cipher_supports(alg, mode)) {
        Error *local_err = NULL;
        g_autoptr(QCryptoCipher) cipher =
            qcrypto_cipher_new(alg, mode, key, klen, &local_err);
        int ret = cipher ? 0 : -1;

        if (!ret && cbc) {
            ret = qcrypto_cipher_setiv(cipher, iv, blk, &local_err);
        }
        if (!ret) {
            ret = decrypt
                ? qcrypto_cipher_decrypt(cipher, in, out, len, &local_err)
                : qcrypto_cipher_encrypt(cipher, in, out, len, &local_err);
        }
        if (ret) {
            return rg_ce_qcrypto_failed("cipher", local_err);
        }
    } else if (method == CE_ALG_AES) {
        rg_ce_aes_builtin(key, klen, iv, cbc, decrypt, in, out, len);
    } else {
        qemu_log_mask(LOG_UNIMP, "rg34xxsp-ce: %s is not in this build of "
                      "QEMU (no crypto library)\n",
                      method == CE_ALG_DES ? "DES" : "3DES");
        return CE_ERR_ALGO_NOTSUP;
    }
    /*
     * The next IV is not written back: for CBC the driver takes it from the
     * last ciphertext block itself (sun8i_ce_cipher_unprepare()).
     */
    return rg_ce_sg_rw(s, &t[T_DST], out, len, true);
}

/* ---- hashes: sun8i-ce-hash.c, sun8i_ce_hash_prepare() ---- */

/*
 * The driver hands over whole blocks: the message followed by the padding
 * hash_pad() built (0x80, zeroes, the bit count), and the engine runs the
 * compression function over them. QEMU's hash API takes a message and pads
 * it itself, so the model takes the message length from the padding, checks
 * that the padding is exactly the standard one for that length (then both
 * ways give the same digest) and hashes the message.
 * Returns false when the data does not end in standard padding.
 */
static bool rg_ce_hash_unpad(const uint8_t *buf, size_t len, unsigned bs,
                             bool le, size_t *msg_len)
{
    unsigned cnt = bs / 8;      /* 8-byte bit count, 16 for 128-byte blocks */
    uint64_t bits, hi = 0;
    size_t n, i;

    if (!len || len % bs) {
        return false;
    }
    if (le) {
        bits = ldq_le_p(buf + len - 8);                 /* MD5 */
    } else {
        bits = ldq_be_p(buf + len - 8);
        if (cnt == 16) {
            hi = ldq_be_p(buf + len - 16);              /* SHA-384, SHA-512 */
        }
    }
    n = bits / 8;
    if (hi || bits % 8 || n > len - cnt - 1) {
        return false;
    }
    /* the padding is the shortest that fits: it ends in the next block */
    if (ROUND_UP(n + 1 + cnt, bs) != len || buf[n] != 0x80) {
        return false;
    }
    for (i = n + 1; i < len - cnt; i++) {
        if (buf[i]) {
            return false;
        }
    }
    *msg_len = n;
    return true;
}

static uint32_t rg_ce_hash(RgCeState *s, const uint32_t *t, unsigned method)
{
    static const struct RgCeHash {
        QCryptoHashAlgo alg;
        unsigned bs;            /* block size */
        bool le;                /* bit count stored little-endian */
        const char *name;
    } hashes[] = {
        [CE_ALG_MD5 - CE_ALG_MD5]    = { QCRYPTO_HASH_ALGO_MD5, 64, true,
                                         "MD5" },
        [CE_ALG_SHA1 - CE_ALG_MD5]   = { QCRYPTO_HASH_ALGO_SHA1, 64, false,
                                         "SHA-1" },
        [CE_ALG_SHA224 - CE_ALG_MD5] = { QCRYPTO_HASH_ALGO_SHA224, 64, false,
                                         "SHA-224" },
        [CE_ALG_SHA256 - CE_ALG_MD5] = { QCRYPTO_HASH_ALGO_SHA256, 64, false,
                                         "SHA-256" },
        [CE_ALG_SHA384 - CE_ALG_MD5] = { QCRYPTO_HASH_ALGO_SHA384, 128, false,
                                         "SHA-384" },
        [CE_ALG_SHA512 - CE_ALG_MD5] = { QCRYPTO_HASH_ALGO_SHA512, 128, false,
                                         "SHA-512" },
    };
    const struct RgCeHash *h = &hashes[method - CE_ALG_MD5];
    size_t len = t[T_DLEN] / 8;         /* hash_t_dlen_in_bits */
    g_autofree uint8_t *buf = NULL;
    g_autofree uint8_t *digest = NULL;
    size_t digest_len = 0, msg_len, out_len;
    Error *local_err = NULL;
    uint32_t err;

    if (t[T_SYM_CTL] || t[T_ASYM_CTL]) {
        /* the driver writes 0 to both */
        qemu_log_mask(LOG_UNIMP, "rg34xxsp-ce: hash control bits that are "
                      "not modelled: sym 0x%08x asym 0x%08x\n",
                      t[T_SYM_CTL], t[T_ASYM_CTL]);
        return CE_ERR_ALGO_NOTSUP;
    }
    if (!qcrypto_hash_supports(h->alg)) {
        qemu_log_mask(LOG_UNIMP, "rg34xxsp-ce: %s is not in this build of "
                      "QEMU (no crypto library)\n", h->name);
        return CE_ERR_ALGO_NOTSUP;
    }
    /* inferred: whole blocks only, as the compression function needs */
    if (t[T_DLEN] % 8 || !len || len % h->bs || len > RG_CE_MAX_BYTES) {
        qemu_log_mask(LOG_GUEST_ERROR, "rg34xxsp-ce: hash length %u bits\n",
                      t[T_DLEN]);
        return CE_ERR_DATALEN;
    }
    buf = g_malloc(len);
    err = rg_ce_sg_rw(s, &t[T_SRC], buf, len, false);
    if (err) {
        return err;
    }
    if (!rg_ce_hash_unpad(buf, len, h->bs, h->le, &msg_len)) {
        /*
         * Blocks that are not one padded message: the engine would still
         * give the chaining value, QEMU's hash API cannot. Not modelled.
         */
        qemu_log_mask(LOG_UNIMP, "rg34xxsp-ce: %s over data without "
                      "standard padding is not modelled\n", h->name);
        return CE_ERR_ALGO_NOTSUP;
    }
    if (qcrypto_hash_bytes(h->alg, buf, msg_len, &digest, &digest_len,
                           &local_err) < 0) {
        return rg_ce_qcrypto_failed(h->name, local_err);
    }
    /*
     * The result goes to t_dst[0]. The driver gives room for the whole
     * state (32 bytes for SHA-224, 64 for SHA-384) and copies the digest
     * from its start (sun8i_ce_hash_run()). The model writes the digest
     * only: the state words past it, which the driver never reads, are not
     * produced and that part of the buffer is left as it was.
     */
    out_len = MIN(digest_len, (size_t)t[T_DST + 1] * 4);
    if (dma_memory_write(&s->dma_as, rg_ce_addr(t[T_DST]), digest, out_len,
                         MEMTXATTRS_UNSPECIFIED) != MEMTX_OK) {
        qemu_log_mask(LOG_GUEST_ERROR, "rg34xxsp-ce: bad result address\n");
        return CE_ERR_ADDR_INVALID;
    }
    return 0;
}

/* ---- TRNG: sun8i-ce-trng.c, sun8i_ce_trng_read() ---- */

static uint32_t rg_ce_trng(RgCeState *s, const uint32_t *t)
{
    size_t len = t[T_DLEN];             /* trng_t_dlen_in_bytes */
    g_autofree uint8_t *buf = NULL;
    Error *local_err = NULL;

    /* the driver asks for a multiple of 32 bytes; inferred: any length */
    if (!len || len > RG_CE_MAX_BYTES) {
        qemu_log_mask(LOG_GUEST_ERROR, "rg34xxsp-ce: TRNG length %zu\n", len);
        return CE_ERR_DATALEN;
    }
    buf = g_malloc(len);
    /* the host's random source (crypto/random.h), or -seed's sequence */
    if (qemu_guest_getrandom(buf, len, &local_err) < 0) {
        return rg_ce_qcrypto_failed("random source", local_err);
    }
    return rg_ce_sg_rw(s, &t[T_DST], buf, len, true);
}

/* ---- running a task: sun8i_ce_run_task() ---- */

static void rg_ce_run_task(RgCeState *s)
{
    uint32_t t[T_WORDS];
    unsigned i, flow, method;
    uint32_t err;

    s->stat_tasks++;
    if (!rg_ce_mem_read(s, s->tdq, t, sizeof(t))) {
        /*
         * No descriptor, so no flow to report on. inferred: nothing
         * happens; the driver then gives up after CE_DMA_TIMEOUT_MS.
         */
        qemu_log_mask(LOG_GUEST_ERROR, "rg34xxsp-ce: cannot read the task "
                      "descriptor at 0x%" HWADDR_PRIx "\n",
                      rg_ce_addr(s->tdq));
        s->stat_errors++;
        return;
    }
    for (i = 0; i < T_WORDS; i++) {
        t[i] = le32_to_cpu(t[i]);
    }
    /*
     * inferred: t_id selects the flow whose CE_ISR bit and CE_ESR byte the
     * task reports in. The driver puts the flow number there and waits on
     * that flow's bit.
     */
    flow = t[T_ID] % CE_NFLOW;
    method = t[T_COMMON_CTL] & CE_COMM_METHOD;

    if (t[T_COMMON_CTL] &
        ~(CE_COMM_METHOD | CE_COMM_DECRYPTION | CE_COMM_INT)) {
        /* bits the driver never sets */
        qemu_log_mask(LOG_UNIMP, "rg34xxsp-ce: common control bits that are "
                      "not modelled: 0x%08x\n", t[T_COMMON_CTL]);
        err = CE_ERR_ALGO_NOTSUP;
    } else {
        switch (method) {
        case CE_ALG_AES:
        case CE_ALG_DES:
        case CE_ALG_3DES:
            err = rg_ce_cipher(s, t, method);
            s->stat_cipher += !err;
            break;
        case CE_ALG_MD5 ... CE_ALG_SHA512:
            err = rg_ce_hash(s, t, method);
            s->stat_hash += !err;
            break;
        case CE_ALG_TRNG_V2:
            err = rg_ce_trng(s, t);
            s->stat_trng += !err;
            break;
        default:
            /* not in ce_h616_variant: public key, PRNG, the old TRNG (48) */
            qemu_log_mask(LOG_UNIMP, "rg34xxsp-ce: method %u is not "
                          "modelled\n", method);
            err = CE_ERR_ALGO_NOTSUP;
            break;
        }
    }
    if (t[T_NEXT]) {
        /* the driver never chains descriptors (next stays 0) */
        qemu_log_mask(LOG_UNIMP, "rg34xxsp-ce: chained task descriptor "
                      "(next 0x%08x) not followed\n", t[T_NEXT]);
    }

    /*
     * inferred: a flow's CE_ESR byte shows how that flow's last task ended.
     * The driver reads it after every task and never writes it, so an error
     * that stayed would fail every later task on the flow.
     */
    s->esr &= ~(0xffu << (flow * CE_ESR_FLOW_SHIFT));
    s->esr |= err << (flow * CE_ESR_FLOW_SHIFT);
    s->stat_errors += !!err;

    /*
     * The task is done before the write to CE_TLR returns, where the engine
     * takes time in proportion to the data. The driver takes its interrupt
     * either way: it arms the completion before it writes CE_TDQ.
     * inferred: a task that ends in an error raises its interrupt too. The
     * driver looks at CE_ESR whether the interrupt came or not.
     */
    if (t[T_COMMON_CTL] & CE_COMM_INT) {
        s->isr |= BIT(flow);
        rg_ce_update_irq(s);
    }
}

/* ---- registers ---- */

static uint64_t rg_ce_read(void *opaque, hwaddr addr, unsigned size)
{
    RgCeState *s = opaque;

    if (!rg_ce_alive(s, addr, false)) {
        return 0;
    }
    switch (addr) {
    case CE_TDQ:
        return s->tdq;          /* inferred: reads back */
    case CE_CTR:
        /* sun8i_ce_probe(): (v >> CE_DIE_ID_SHIFT) & CE_DIE_ID_MASK */
        return (RG_CE_DIE_ID & CE_CTR_DIE_ID_MASK) << CE_CTR_DIE_ID_SHIFT;
    case CE_ICR:
        return s->icr;          /* sun8i_ce_run_task(): read, set a bit */
    case CE_ISR:
        return s->isr;          /* ce_irq_handler() */
    case CE_TLR:
        return 0;               /* inferred: the start bit clears itself */
    case CE_ESR:
        return s->esr;          /* sun8i_ce_run_task() */
    default:
        qemu_log_mask(LOG_UNIMP, "rg34xxsp-ce: read of unknown register 0x%"
                      HWADDR_PRIx "\n", addr);
        return 0;
    }
}

static void rg_ce_write(void *opaque, hwaddr addr, uint64_t val,
                        unsigned size)
{
    RgCeState *s = opaque;

    if (!rg_ce_alive(s, addr, true)) {
        return;
    }
    switch (addr) {
    case CE_TDQ:
        /* sun8i_ce_run_task(): desc_addr_val(ce, t_phy), so address / 4 */
        s->tdq = val;
        break;
    case CE_CTR:
        break;                  /* the driver only reads the die ID */
    case CE_ICR:
        s->icr = val & CE_FLOW_MASK;
        rg_ce_update_irq(s);
        break;
    case CE_ISR:
        /* ce_irq_handler() writes BIT(flow): write 1 to clear */
        s->isr &= ~val;
        rg_ce_update_irq(s);
        break;
    case CE_TLR:
        /*
         * sun8i_ce_run_task() writes 1 | (method << 8). "Only H6 needs" the
         * method here, it says; the descriptor has it too and the model
         * reads it there.
         */
        if (val & CE_TLR_START) {
            rg_ce_run_task(s);
        }
        break;
    case CE_ESR:
        break;                  /* never written by the driver; see above */
    default:
        qemu_log_mask(LOG_UNIMP, "rg34xxsp-ce: write of unknown register 0x%"
                      HWADDR_PRIx " = 0x%08x\n", addr, (uint32_t)val);
        break;
    }
}

static const MemoryRegionOps rg_ce_ops = {
    .read = rg_ce_read,
    .write = rg_ce_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
    .impl = { .min_access_size = 4, .max_access_size = 4 },
};

static void rg_ce_reset_hold(Object *obj, ResetType type)
{
    RgCeState *s = RG_CE(obj);

    rg_ce_reset_regs(s);
    s->stat_tasks = 0;
    s->stat_errors = 0;
    s->stat_cipher = 0;
    s->stat_hash = 0;
    s->stat_trng = 0;
}

static int rg_ce_post_load(void *opaque, int version_id)
{
    rg_ce_update_irq(opaque);
    return 0;
}

static const VMStateDescription vmstate_rg_ce = {
    .name = TYPE_RG_CE,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = rg_ce_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(tdq, RgCeState),
        VMSTATE_UINT32(icr, RgCeState),
        VMSTATE_UINT32(isr, RgCeState),
        VMSTATE_UINT32(esr, RgCeState),
        VMSTATE_UINT32(stat_tasks, RgCeState),
        VMSTATE_UINT32(stat_errors, RgCeState),
        VMSTATE_UINT32(stat_cipher, RgCeState),
        VMSTATE_UINT32(stat_hash, RgCeState),
        VMSTATE_UINT32(stat_trng, RgCeState),
        VMSTATE_END_OF_LIST()
    },
};

static void rg_ce_realize(DeviceState *dev, Error **errp)
{
    RgCeState *s = RG_CE(dev);

    if (!s->dma_mr) {
        error_setg(errp, TYPE_RG_CE " 'dma-memory' link not set");
        return;
    }
    /*
     * crypto@1904000 has no iommus property in the board device tree, so
     * the addresses in a task are plain bus addresses: no IOMMU lookup.
     */
    address_space_init(&s->dma_as, s->dma_mr, "rg34xxsp-ce");
}

/*
 * QOM property "unavailable" (read only, for a test, not hardware): the
 * algorithms of the variant that this build of QEMU cannot compute, which
 * therefore end with CE_ERR_ALGO_NOTSUP. Empty when there are none.
 */
static char *rg_ce_get_unavailable(Object *obj, Error **errp)
{
    static const struct {
        QCryptoHashAlgo alg;
        const char *name;
    } hashes[] = {
        { QCRYPTO_HASH_ALGO_MD5, "md5" },
        { QCRYPTO_HASH_ALGO_SHA1, "sha1" },
        { QCRYPTO_HASH_ALGO_SHA224, "sha224" },
        { QCRYPTO_HASH_ALGO_SHA256, "sha256" },
        { QCRYPTO_HASH_ALGO_SHA384, "sha384" },
        { QCRYPTO_HASH_ALGO_SHA512, "sha512" },
    };
    GString *list = g_string_new(NULL);
    unsigned i;

    /* AES is always there: rg_ce_aes_builtin() */
    if (!qcrypto_cipher_supports(QCRYPTO_CIPHER_ALGO_DES,
                                 QCRYPTO_CIPHER_MODE_ECB) ||
        !qcrypto_cipher_supports(QCRYPTO_CIPHER_ALGO_DES,
                                 QCRYPTO_CIPHER_MODE_CBC)) {
        g_string_append(list, "des,");
    }
    if (!qcrypto_cipher_supports(QCRYPTO_CIPHER_ALGO_3DES,
                                 QCRYPTO_CIPHER_MODE_ECB) ||
        !qcrypto_cipher_supports(QCRYPTO_CIPHER_ALGO_3DES,
                                 QCRYPTO_CIPHER_MODE_CBC)) {
        g_string_append(list, "des3_ede,");
    }
    for (i = 0; i < ARRAY_SIZE(hashes); i++) {
        if (!qcrypto_hash_supports(hashes[i].alg)) {
            g_string_append_printf(list, "%s,", hashes[i].name);
        }
    }
    if (list->len) {
        g_string_truncate(list, list->len - 1);
    }
    return g_string_free(list, false);
}

static void rg_ce_init(Object *obj)
{
    RgCeState *s = RG_CE(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);

    memory_region_init_io(&s->iomem, obj, &rg_ce_ops, s, TYPE_RG_CE,
                          RG_CE_MMIO_SIZE);
    sysbus_init_mmio(sbd, &s->iomem);
    sysbus_init_irq(sbd, &s->irq);
    object_property_add_uint32_ptr(obj, "tasks", &s->stat_tasks,
                                   OBJ_PROP_FLAG_READ);
    object_property_add_uint32_ptr(obj, "errors", &s->stat_errors,
                                   OBJ_PROP_FLAG_READ);
    object_property_add_uint32_ptr(obj, "cipher-tasks", &s->stat_cipher,
                                   OBJ_PROP_FLAG_READ);
    object_property_add_uint32_ptr(obj, "hash-tasks", &s->stat_hash,
                                   OBJ_PROP_FLAG_READ);
    object_property_add_uint32_ptr(obj, "trng-tasks", &s->stat_trng,
                                   OBJ_PROP_FLAG_READ);
    object_property_add_str(obj, "unavailable", rg_ce_get_unavailable, NULL);
}

static const Property rg_ce_props[] = {
    DEFINE_PROP_LINK("dma-memory", RgCeState, dma_mr, TYPE_MEMORY_REGION,
                     MemoryRegion *),
};

static void rg_ce_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->realize = rg_ce_realize;
    dc->vmsd = &vmstate_rg_ce;
    rc->phases.hold = rg_ce_reset_hold;
    device_class_set_props(dc, rg_ce_props);
}

static const TypeInfo rg_ce_types[] = {
    {
        .name = TYPE_RG_CE,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(RgCeState),
        .instance_init = rg_ce_init,
        .class_init = rg_ce_class_init,
    },
};

DEFINE_TYPES(rg_ce_types)
