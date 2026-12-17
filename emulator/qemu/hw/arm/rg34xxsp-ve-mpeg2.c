/*
 * Anbernic RG34XX-SP (Allwinner H700 / H616 family) machine:
 * MPEG-2 picture decoder used by the video engine model (rg34xxsp-ve.c).
 *
 * This is the decoding process of ISO/IEC 13818-2 (ITU-T H.262) for
 * 4:2:0 frame pictures of the Main profile: slice and macroblock layers
 * (6.2.4, 6.2.5), variable length decoding (7.2), inverse scan (7.3),
 * inverse quantisation with saturation and mismatch control (7.4), the
 * inverse DCT (Annex A) and motion compensation with half-sample
 * interpolation (7.6): frame, field and dual-prime prediction in frame
 * pictures. Clause, table and figure numbers in the comments are the
 * standard's.
 *
 * The code tables below (Tables B-1 to B-4, B-9, B-10, B-12 to B-15, the
 * scans of Figures 7-2 and 7-3 and the non-linear quantiser scale of
 * Table 7-6) are facts of the standard, written here as its own lists of
 * code words. No code and no table layout comes from another decoder.
 * After writing, the tables were compared by script, entry by entry, with
 * the same tables in FFmpeg n6.1.1 (libavcodec/mpeg12data.c,
 * mpegvideodata.c); see the block's report.
 *
 * Not decoded: field pictures (picture_structure 1 and 2), 4:2:2 and
 * 4:4:4 chroma, MPEG-1 streams, the scalable extensions. A picture that
 * needs one of them ends with an error and writes nothing.
 *
 * The inverse DCT is the separable 64-bit floating point transform with
 * rounding to the nearest integer and saturation to [-256, 255], the
 * reference Annex A measures every other IDCT against, so its own
 * error against that reference is zero.
 *
 * Copyright (c) 2026 The ReduxOS project
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include <math.h>
#include "rg34xxsp-ve-mpeg2.h"

/* ------------------------------------------------------------------------ */
/* Tables of the standard                                                   */
/* ------------------------------------------------------------------------ */

typedef struct RgVlcDef {
    const char *code;
    uint16_t val;
} RgVlcDef;

/* one entry per possible prefix of `bits` bits: code length and value */
typedef struct RgVlcEnt {
    uint8_t len;        /* 0: not a code word */
    uint8_t pad;
    uint16_t val;
} RgVlcEnt;

typedef struct RgVlc {
    int bits;
    RgVlcEnt *tab;
} RgVlc;

/* Table B-1: macroblock_address_increment */
#define MBA_ESCAPE      34
static const RgVlcDef rg_b1_mba[] = {
    { "1", 1 }, { "011", 2 }, { "010", 3 }, { "0011", 4 }, { "0010", 5 },
    { "00011", 6 }, { "00010", 7 }, { "0000111", 8 }, { "0000110", 9 },
    { "00001011", 10 }, { "00001010", 11 }, { "00001001", 12 },
    { "00001000", 13 }, { "00000111", 14 }, { "00000110", 15 },
    { "0000010111", 16 }, { "0000010110", 17 }, { "0000010101", 18 },
    { "0000010100", 19 }, { "0000010011", 20 }, { "0000010010", 21 },
    { "00000100011", 22 }, { "00000100010", 23 }, { "00000100001", 24 },
    { "00000100000", 25 }, { "00000011111", 26 }, { "00000011110", 27 },
    { "00000011101", 28 }, { "00000011100", 29 }, { "00000011011", 30 },
    { "00000011010", 31 }, { "00000011001", 32 }, { "00000011000", 33 },
    { "00000001000", MBA_ESCAPE },
};

/* macroblock_type flags: the columns of Tables B-2, B-3 and B-4 */
#define MB_QUANT        0x10
#define MB_FWD          0x08
#define MB_BWD          0x04
#define MB_PATTERN      0x02
#define MB_INTRA        0x01

/* Table B-2: macroblock_type in I-pictures */
static const RgVlcDef rg_b2_mbtype_i[] = {
    { "1", MB_INTRA }, { "01", MB_QUANT | MB_INTRA },
};

/* Table B-3: macroblock_type in P-pictures */
static const RgVlcDef rg_b3_mbtype_p[] = {
    { "1", MB_FWD | MB_PATTERN },
    { "01", MB_PATTERN },
    { "001", MB_FWD },
    { "00011", MB_INTRA },
    { "00010", MB_QUANT | MB_FWD | MB_PATTERN },
    { "00001", MB_QUANT | MB_PATTERN },
    { "000001", MB_QUANT | MB_INTRA },
};

/* Table B-4: macroblock_type in B-pictures */
static const RgVlcDef rg_b4_mbtype_b[] = {
    { "10", MB_FWD | MB_BWD },
    { "11", MB_FWD | MB_BWD | MB_PATTERN },
    { "010", MB_BWD },
    { "011", MB_BWD | MB_PATTERN },
    { "0010", MB_FWD },
    { "0011", MB_FWD | MB_PATTERN },
    { "00011", MB_INTRA },
    { "00010", MB_QUANT | MB_FWD | MB_BWD | MB_PATTERN },
    { "000011", MB_QUANT | MB_FWD | MB_PATTERN },
    { "000010", MB_QUANT | MB_BWD | MB_PATTERN },
    { "000001", MB_QUANT | MB_INTRA },
};

/* Table B-9: coded_block_pattern (value 0 is not used with 4:2:0) */
static const RgVlcDef rg_b9_cbp[] = {
    { "111", 60 }, { "1101", 4 }, { "1100", 8 }, { "1011", 16 },
    { "1010", 32 }, { "10011", 12 }, { "10010", 48 }, { "10001", 20 },
    { "10000", 40 }, { "01111", 28 }, { "01110", 44 }, { "01101", 52 },
    { "01100", 56 }, { "01011", 1 }, { "01010", 61 }, { "01001", 2 },
    { "01000", 62 }, { "001111", 24 }, { "001110", 36 }, { "001101", 3 },
    { "001100", 63 }, { "0010111", 5 }, { "0010110", 9 }, { "0010101", 17 },
    { "0010100", 33 }, { "0010011", 6 }, { "0010010", 10 },
    { "0010001", 18 }, { "0010000", 34 }, { "00011111", 7 },
    { "00011110", 11 }, { "00011101", 19 }, { "00011100", 35 },
    { "00011011", 13 }, { "00011010", 49 }, { "00011001", 21 },
    { "00011000", 41 }, { "00010111", 14 }, { "00010110", 50 },
    { "00010101", 22 }, { "00010100", 42 }, { "00010011", 15 },
    { "00010010", 51 }, { "00010001", 23 }, { "00010000", 43 },
    { "00001111", 25 }, { "00001110", 37 }, { "00001101", 26 },
    { "00001100", 38 }, { "00001011", 29 }, { "00001010", 45 },
    { "00001001", 53 }, { "00001000", 57 }, { "00000111", 30 },
    { "00000110", 46 }, { "00000101", 54 }, { "00000100", 58 },
    { "000000111", 31 }, { "000000110", 47 }, { "000000101", 55 },
    { "000000100", 59 }, { "000000011", 27 }, { "000000010", 39 },
    { "000000001", 0 },
};

/* Table B-10: motion_code, magnitude only; a sign bit follows a non-zero */
static const RgVlcDef rg_b10_motion[] = {
    { "1", 0 }, { "01", 1 }, { "001", 2 }, { "0001", 3 }, { "000011", 4 },
    { "0000101", 5 }, { "0000100", 6 }, { "0000011", 7 },
    { "000001011", 8 }, { "000001010", 9 }, { "000001001", 10 },
    { "0000010001", 11 }, { "0000010000", 12 }, { "0000001111", 13 },
    { "0000001110", 14 }, { "0000001101", 15 }, { "0000001100", 16 },
};

/* Table B-12: dct_dc_size_luminance */
static const RgVlcDef rg_b12_dc_luma[] = {
    { "100", 0 }, { "00", 1 }, { "01", 2 }, { "101", 3 }, { "110", 4 },
    { "1110", 5 }, { "11110", 6 }, { "111110", 7 }, { "1111110", 8 },
    { "11111110", 9 }, { "111111110", 10 }, { "111111111", 11 },
};

/* Table B-13: dct_dc_size_chrominance */
static const RgVlcDef rg_b13_dc_chroma[] = {
    { "00", 0 }, { "01", 1 }, { "10", 2 }, { "110", 3 }, { "1110", 4 },
    { "11110", 5 }, { "111110", 6 }, { "1111110", 7 }, { "11111110", 8 },
    { "111111110", 9 }, { "1111111110", 10 }, { "1111111111", 11 },
};

/* DCT coefficient value: run in bits 13:8, level in bits 7:0 */
#define RL(run, level)  (((run) << 8) | (level))
#define RL_EOB          RL(62, 0)
#define RL_ESCAPE       RL(63, 0)

/* the code words Tables B-14 and B-15 have in common, without the sign bit */
static const RgVlcDef rg_b14_b15_common[] = {
    { "000000011100", RL(3, 3) }, { "000000010010", RL(4, 3) },
    { "000000011110", RL(6, 2) }, { "000000010101", RL(7, 2) },
    { "000000010001", RL(8, 2) }, { "000000011111", RL(17, 1) },
    { "000000011010", RL(18, 1) }, { "000000011001", RL(19, 1) },
    { "000000010111", RL(20, 1) }, { "000000010110", RL(21, 1) },
    { "0000000010110", RL(1, 6) }, { "0000000010101", RL(1, 7) },
    { "0000000010100", RL(2, 5) }, { "0000000010011", RL(3, 4) },
    { "0000000010010", RL(5, 3) }, { "0000000010001", RL(9, 2) },
    { "0000000010000", RL(10, 2) }, { "0000000011111", RL(22, 1) },
    { "0000000011110", RL(23, 1) }, { "0000000011101", RL(24, 1) },
    { "0000000011100", RL(25, 1) }, { "0000000011011", RL(26, 1) },
    { "00000000011111", RL(0, 16) }, { "00000000011110", RL(0, 17) },
    { "00000000011101", RL(0, 18) }, { "00000000011100", RL(0, 19) },
    { "00000000011011", RL(0, 20) }, { "00000000011010", RL(0, 21) },
    { "00000000011001", RL(0, 22) }, { "00000000011000", RL(0, 23) },
    { "00000000010111", RL(0, 24) }, { "00000000010110", RL(0, 25) },
    { "00000000010101", RL(0, 26) }, { "00000000010100", RL(0, 27) },
    { "00000000010011", RL(0, 28) }, { "00000000010010", RL(0, 29) },
    { "00000000010001", RL(0, 30) }, { "00000000010000", RL(0, 31) },
    { "000000000011000", RL(0, 32) }, { "000000000010111", RL(0, 33) },
    { "000000000010110", RL(0, 34) }, { "000000000010101", RL(0, 35) },
    { "000000000010100", RL(0, 36) }, { "000000000010011", RL(0, 37) },
    { "000000000010010", RL(0, 38) }, { "000000000010001", RL(0, 39) },
    { "000000000010000", RL(0, 40) }, { "000000000011111", RL(1, 8) },
    { "000000000011110", RL(1, 9) }, { "000000000011101", RL(1, 10) },
    { "000000000011100", RL(1, 11) }, { "000000000011011", RL(1, 12) },
    { "000000000011010", RL(1, 13) }, { "000000000011001", RL(1, 14) },
    { "0000000000010011", RL(1, 15) }, { "0000000000010010", RL(1, 16) },
    { "0000000000010001", RL(1, 17) }, { "0000000000010000", RL(1, 18) },
    { "0000000000010100", RL(6, 3) }, { "0000000000011010", RL(11, 2) },
    { "0000000000011001", RL(12, 2) }, { "0000000000011000", RL(13, 2) },
    { "0000000000010111", RL(14, 2) }, { "0000000000010110", RL(15, 2) },
    { "0000000000010101", RL(16, 2) }, { "0000000000011111", RL(27, 1) },
    { "0000000000011110", RL(28, 1) }, { "0000000000011101", RL(29, 1) },
    { "0000000000011100", RL(30, 1) }, { "0000000000011011", RL(31, 1) },
};

/*
 * Table B-14: DCT coefficients table zero, the code words it does not
 * share with Table B-15, without the sign bit. Run 0
 * level 1 is "11" here; as the first coefficient of a non-intra block it
 * is "1" (note 2 and 3 of the table), which the block decoder handles.
 */
static const RgVlcDef rg_b14_dct[] = {
    { "10", RL_EOB }, { "11", RL(0, 1) }, { "011", RL(1, 1) },
    { "0100", RL(0, 2) }, { "0101", RL(2, 1) }, { "00101", RL(0, 3) },
    { "00111", RL(3, 1) }, { "00110", RL(4, 1) }, { "000110", RL(1, 2) },
    { "000111", RL(5, 1) }, { "000101", RL(6, 1) }, { "000100", RL(7, 1) },
    { "0000110", RL(0, 4) }, { "0000100", RL(2, 2) },
    { "0000111", RL(8, 1) }, { "0000101", RL(9, 1) },
    { "000001", RL_ESCAPE },
    { "00100110", RL(0, 5) }, { "00100001", RL(0, 6) },
    { "00100101", RL(1, 3) }, { "00100100", RL(3, 2) },
    { "00100111", RL(10, 1) }, { "00100011", RL(11, 1) },
    { "00100010", RL(12, 1) }, { "00100000", RL(13, 1) },
    { "0000001010", RL(0, 7) }, { "0000001100", RL(1, 4) },
    { "0000001011", RL(2, 3) }, { "0000001111", RL(4, 2) },
    { "0000001001", RL(5, 2) }, { "0000001110", RL(14, 1) },
    { "0000001101", RL(15, 1) }, { "0000001000", RL(16, 1) },
    { "000000011101", RL(0, 8) }, { "000000011000", RL(0, 9) },
    { "000000010011", RL(0, 10) }, { "000000010000", RL(0, 11) },
    { "000000011011", RL(1, 5) }, { "000000010100", RL(2, 4) },
    { "0000000011010", RL(0, 12) }, { "0000000011001", RL(0, 13) },
    { "0000000011000", RL(0, 14) }, { "0000000010111", RL(0, 15) },
};

/* Table B-15: DCT coefficients table one, its own code words */
static const RgVlcDef rg_b15_dct[] = {
    { "0110", RL_EOB }, { "10", RL(0, 1) }, { "010", RL(1, 1) },
    { "110", RL(0, 2) }, { "00101", RL(2, 1) }, { "0111", RL(0, 3) },
    { "00111", RL(3, 1) }, { "000110", RL(4, 1) }, { "00110", RL(1, 2) },
    { "000111", RL(5, 1) }, { "0000110", RL(6, 1) },
    { "0000100", RL(7, 1) }, { "11100", RL(0, 4) },
    { "0000111", RL(2, 2) }, { "0000101", RL(8, 1) },
    { "1111000", RL(9, 1) },
    { "000001", RL_ESCAPE },
    { "11101", RL(0, 5) }, { "000101", RL(0, 6) },
    { "1111001", RL(1, 3) }, { "00100110", RL(3, 2) },
    { "1111010", RL(10, 1) }, { "00100001", RL(11, 1) },
    { "00100101", RL(12, 1) }, { "00100100", RL(13, 1) },
    { "000100", RL(0, 7) }, { "00100111", RL(1, 4) },
    { "11111100", RL(2, 3) }, { "11111101", RL(4, 2) },
    { "000000100", RL(5, 2) }, { "000000101", RL(14, 1) },
    { "000000111", RL(15, 1) }, { "0000001101", RL(16, 1) },
    { "1111011", RL(0, 8) }, { "1111100", RL(0, 9) },
    { "00100011", RL(0, 10) }, { "00100010", RL(0, 11) },
    { "00100000", RL(1, 5) }, { "0000001100", RL(2, 4) },
    { "11111010", RL(0, 12) }, { "11111011", RL(0, 13) },
    { "11111110", RL(0, 14) }, { "11111111", RL(0, 15) },
};

/* Figure 7-2: zig-zag scan, scan position -> raster index (v * 8 + u) */
static const uint8_t rg_scan_zigzag[64] = {
     0,  1,  8, 16,  9,  2,  3, 10, 17, 24, 32, 25, 18, 11,  4,  5,
    12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13,  6,  7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63,
};

/* Figure 7-3: alternate scan */
static const uint8_t rg_scan_alternate[64] = {
     0,  8, 16, 24,  1,  9,  2, 10, 17, 25, 32, 40, 48, 56, 57, 49,
    41, 33, 26, 18,  3, 11,  4, 12, 19, 27, 34, 42, 50, 58, 35, 43,
    51, 59, 20, 28,  5, 13,  6, 14, 21, 29, 36, 44, 52, 60, 37, 45,
    53, 61, 22, 30,  7, 15, 23, 31, 38, 46, 54, 62, 39, 47, 55, 63,
};

/* Table 7-6: quantiser_scale for q_scale_type 1, by quantiser_scale_code */
static const uint8_t rg_qscale_nonlinear[32] = {
     0,  1,  2,  3,  4,  5,  6,  7,  8, 10, 12, 14, 16, 18, 20, 22,
    24, 28, 32, 36, 40, 44, 48, 52, 56, 64, 72, 80, 88, 96, 104, 112,
};

static RgVlc rg_vlc_mba, rg_vlc_mbtype[4], rg_vlc_cbp, rg_vlc_motion;
static RgVlc rg_vlc_dc[2], rg_vlc_dct[2];
/* [x][u] = C(u)/2 * cos((2x+1)u pi/16) */
static double rg_idct_basis[8][8];
static bool rg_tables_ready;

static void rg_vlc_add(RgVlc *vlc, const RgVlcDef *defs, size_t n)
{
    size_t i;

    for (i = 0; i < n; i++) {
        uint32_t len = strlen(defs[i].code);
        uint32_t code = 0, first, count, j;

        g_assert(len >= 1 && len <= (uint32_t)vlc->bits);
        for (j = 0; j < len; j++) {
            code = (code << 1) | (defs[i].code[j] == '1');
        }
        first = code << (vlc->bits - len);
        count = 1u << (vlc->bits - len);
        for (j = 0; j < count; j++) {
            /* a prefix code: no two code words may claim one prefix */
            g_assert(vlc->tab[first + j].len == 0);
            vlc->tab[first + j].len = len;
            vlc->tab[first + j].val = defs[i].val;
        }
    }
}

static void rg_vlc_build(RgVlc *vlc, const RgVlcDef *defs, size_t n, int bits)
{
    vlc->bits = bits;
    vlc->tab = g_new0(RgVlcEnt, (size_t)1 << bits);
    rg_vlc_add(vlc, defs, n);
}

void rg_ve_mpeg2_init(void)
{
    int x, u;

    if (rg_tables_ready) {
        return;
    }
    rg_vlc_build(&rg_vlc_mba, rg_b1_mba, G_N_ELEMENTS(rg_b1_mba), 11);
    rg_vlc_build(&rg_vlc_mbtype[RG_VE_MPEG2_TYPE_I], rg_b2_mbtype_i,
                 G_N_ELEMENTS(rg_b2_mbtype_i), 6);
    rg_vlc_build(&rg_vlc_mbtype[RG_VE_MPEG2_TYPE_P], rg_b3_mbtype_p,
                 G_N_ELEMENTS(rg_b3_mbtype_p), 6);
    rg_vlc_build(&rg_vlc_mbtype[RG_VE_MPEG2_TYPE_B], rg_b4_mbtype_b,
                 G_N_ELEMENTS(rg_b4_mbtype_b), 6);
    rg_vlc_build(&rg_vlc_cbp, rg_b9_cbp, G_N_ELEMENTS(rg_b9_cbp), 9);
    rg_vlc_build(&rg_vlc_motion, rg_b10_motion,
                 G_N_ELEMENTS(rg_b10_motion), 10);
    rg_vlc_build(&rg_vlc_dc[0], rg_b12_dc_luma,
                 G_N_ELEMENTS(rg_b12_dc_luma), 10);
    rg_vlc_build(&rg_vlc_dc[1], rg_b13_dc_chroma,
                 G_N_ELEMENTS(rg_b13_dc_chroma), 10);
    rg_vlc_build(&rg_vlc_dct[0], rg_b14_dct, G_N_ELEMENTS(rg_b14_dct), 16);
    rg_vlc_build(&rg_vlc_dct[1], rg_b15_dct, G_N_ELEMENTS(rg_b15_dct), 16);
    rg_vlc_add(&rg_vlc_dct[0], rg_b14_b15_common,
               G_N_ELEMENTS(rg_b14_b15_common));
    rg_vlc_add(&rg_vlc_dct[1], rg_b14_b15_common,
               G_N_ELEMENTS(rg_b14_b15_common));

    /* Annex A: f(x,y) = 2/N sum sum C(u)C(v)F(u,v)cos()cos(), N = 8 */
    for (x = 0; x < 8; x++) {
        for (u = 0; u < 8; u++) {
            rg_idct_basis[x][u] = (u ? 0.5 : sqrt(0.125)) *
                                  cos((2 * x + 1) * u * M_PI / 16.0);
        }
    }
    rg_tables_ready = true;
}

/* ------------------------------------------------------------------------ */
/* Bit reader                                                               */
/* ------------------------------------------------------------------------ */

typedef struct RgBits {
    const uint8_t *buf;
    size_t len;         /* bytes */
    size_t pos;         /* bits */
} RgBits;

/* the next n bits (1..32) without consuming them; zeros past the end */
static uint32_t rg_show(const RgBits *b, int n)
{
    size_t byte = b->pos >> 3;
    uint64_t v = 0;
    int i;

    for (i = 0; i < 8; i++) {
        v <<= 8;
        if (byte + i < b->len) {
            v |= b->buf[byte + i];
        }
    }
    v <<= b->pos & 7;
    return v >> (64 - n);
}

static void rg_skip(RgBits *b, int n)
{
    b->pos += n;
}

static uint32_t rg_get(RgBits *b, int n)
{
    uint32_t v = rg_show(b, n);

    b->pos += n;
    return v;
}

/* one code word of a table; -1 when the bits are not a code word */
static int rg_vlc_get(RgBits *b, const RgVlc *vlc)
{
    const RgVlcEnt *e = &vlc->tab[rg_show(b, vlc->bits)];

    if (!e->len) {
        return -1;
    }
    b->pos += e->len;
    return e->val;
}

/* ------------------------------------------------------------------------ */
/* Decoder state                                                            */
/* ------------------------------------------------------------------------ */

/* frame_motion_type, Table 6-17 */
#define MOTION_FIELD    1
#define MOTION_FRAME    2
#define MOTION_DMV      3

typedef struct RgDec {
    RgVeMpeg2Pic *p;
    RgBits b;
    int width, height;              /* luma samples, whole macroblocks */
    const uint8_t *scan;
    uint16_t w_intra[64], w_inter[64];   /* raster order */
    uint8_t *mb_done;

    /* slice state */
    int qscale;
    int dc_pred[3];
    int pmv[2][2][2];               /* PMV[r][s][t], 7.6.3 */

    /* the macroblock being decoded */
    int motion_type;
    int mv[2][2][2];                /* vector[r][s][t] */
    int field_select[2][2];         /* motion_vertical_field_select[r][s] */
    int dmvector[2];
    bool prev_fwd, prev_bwd, prev_intra;
} RgDec;

static bool rg_fail(RgDec *d, const char *why)
{
    if (!d->p->error) {
        d->p->error = why;
    }
    return false;
}

/* ------------------------------------------------------------------------ */
/* 7.2 to 7.5: one block                                                    */
/* ------------------------------------------------------------------------ */

/* Annex A: the reference inverse DCT, then saturation (7.5.1) */
static void rg_idct(const int16_t *blk, int16_t *out)
{
    double tmp[64];
    int x, y, u, v;

    for (v = 0; v < 8; v++) {
        for (x = 0; x < 8; x++) {
            double acc = 0;

            for (u = 0; u < 8; u++) {
                acc += rg_idct_basis[x][u] * blk[v * 8 + u];
            }
            tmp[v * 8 + x] = acc;
        }
    }
    for (x = 0; x < 8; x++) {
        for (y = 0; y < 8; y++) {
            double acc = 0;
            int val;

            for (v = 0; v < 8; v++) {
                acc += rg_idct_basis[y][v] * tmp[v * 8 + x];
            }
            val = (int)floor(acc + 0.5);
            out[y * 8 + x] = CLAMP(val, -256, 255);
        }
    }
}

/*
 * 7.2.1 (intra DC), 7.2.2 (other coefficients), 7.3 (inverse scan), 7.4
 * (inverse quantisation: 7.4.1 DC, 7.4.2.3 arithmetic, 7.4.3 saturation,
 * 7.4.4 mismatch control). cc: 0 luma, 1 Cb, 2 Cr.
 */
static bool rg_block(RgDec *d, int cc, bool intra, int16_t *blk)
{
    RgVeMpeg2Pic *p = d->p;
    const RgVlc *vlc = &rg_vlc_dct[intra && p->intra_vlc_format];
    const uint16_t *w = intra ? d->w_intra : d->w_inter;
    RgBits *b = &d->b;
    int n, sum;

    memset(blk, 0, 64 * sizeof(blk[0]));
    if (intra) {
        int size = rg_vlc_get(b, &rg_vlc_dc[cc != 0]);
        int diff = 0;

        if (size < 0) {
            return rg_fail(d, "bad dct_dc_size code");
        }
        if (size) {
            diff = rg_get(b, size);
            if (diff < (1 << (size - 1))) {
                diff -= (1 << size) - 1;
            }
        }
        d->dc_pred[cc] += diff;
        if (d->dc_pred[cc] < 0 ||
            d->dc_pred[cc] >= (1 << (8 + p->intra_dc_precision))) {
            return rg_fail(d, "intra DC out of range");
        }
        /* intra_dc_mult, Table 7-4: 8, 4, 2, 1 */
        blk[0] = d->dc_pred[cc] << (3 - p->intra_dc_precision);
        sum = blk[0];
        n = 0;
    } else {
        sum = 0;
        n = -1;
    }

    for (;;) {
        int run, level, val, j;
        bool neg;

        if (n == -1 && rg_show(b, 1)) {
            /* Table B-14 note 2: "1s" as the first coefficient */
            rg_skip(b, 1);
            run = 0;
            level = 1;
            neg = rg_get(b, 1);
        } else {
            int rl = rg_vlc_get(b, vlc);

            if (rl < 0) {
                return rg_fail(d, "bad DCT coefficient code");
            }
            if (rl == RL_EOB) {
                if (n == -1) {
                    return rg_fail(d, "end of block as first coefficient");
                }
                break;
            }
            if (rl == RL_ESCAPE) {
                /* 7.2.2.3: 6-bit run, 12-bit two's complement level */
                run = rg_get(b, 6);
                level = rg_get(b, 12);
                if ((level & 0x7ff) == 0) {
                    return rg_fail(d, "forbidden escape level");
                }
                neg = level & 0x800;
                if (neg) {
                    level = 0x1000 - level;
                }
            } else {
                run = rl >> 8;
                level = rl & 0xff;
                neg = rg_get(b, 1);
            }
        }
        n += run + 1;
        if (n > 63) {
            return rg_fail(d, "DCT coefficient past position 63");
        }
        j = d->scan[n];
        if (intra) {
            val = (level * d->qscale * w[j]) >> 4;     /* (2 QF W q) / 32 */
        } else {
            val = ((2 * level + 1) * d->qscale * w[j]) >> 5;
        }
        val = MIN(val, neg ? 2048 : 2047);
        blk[j] = neg ? -val : val;
        sum += blk[j];
    }
    if (!(sum & 1)) {
        blk[63] ^= 1;
    }
    return true;
}

/* ------------------------------------------------------------------------ */
/* 7.6: motion vectors and prediction                                       */
/* ------------------------------------------------------------------------ */

/* 7.6.3.1: one vector component from its predictor */
static bool rg_mv_component(RgDec *d, int f_code, int pred, int *out)
{
    RgBits *b = &d->b;
    int code = rg_vlc_get(b, &rg_vlc_motion);
    int r_size, delta, range, v;

    if (code < 0) {
        return rg_fail(d, "bad motion_code");
    }
    if (f_code < 1 || f_code > 9) {
        return rg_fail(d, "f_code not usable for a coded vector");
    }
    r_size = f_code - 1;
    if (code == 0) {
        delta = 0;
    } else {
        bool neg = rg_get(b, 1);

        delta = ((code - 1) << r_size) + 1;
        if (r_size) {
            delta += rg_get(b, r_size);
        }
        if (neg) {
            delta = -delta;
        }
    }
    range = 16 << r_size;
    v = pred + delta;
    if (v < -range) {
        v += 2 * range;
    } else if (v >= range) {
        v -= 2 * range;
    }
    *out = v;
    return true;
}

/* Table B-11: dmvector */
static int rg_dmvector(RgBits *b)
{
    if (!rg_get(b, 1)) {
        return 0;
    }
    return rg_get(b, 1) ? -1 : 1;
}

/* 6.2.5.2 motion_vectors(s) and 7.6.3 for a frame picture */
static bool rg_motion_vectors(RgDec *d, int s)
{
    const uint8_t *fc = d->p->f_code[s];
    RgBits *b = &d->b;
    int r, h, v;

    switch (d->motion_type) {
    case MOTION_FRAME:
        if (!rg_mv_component(d, fc[0], d->pmv[0][s][0], &h) ||
            !rg_mv_component(d, fc[1], d->pmv[0][s][1], &v)) {
            return false;
        }
        d->pmv[0][s][0] = d->pmv[1][s][0] = h;
        d->pmv[0][s][1] = d->pmv[1][s][1] = v;
        d->mv[0][s][0] = h;
        d->mv[0][s][1] = v;
        return true;
    case MOTION_FIELD:
        for (r = 0; r < 2; r++) {
            d->field_select[r][s] = rg_get(b, 1);
            /* 7.6.3.1: a field vector's vertical predictor is PMV DIV 2 */
            if (!rg_mv_component(d, fc[0], d->pmv[r][s][0], &h) ||
                !rg_mv_component(d, fc[1], d->pmv[r][s][1] >> 1, &v)) {
                return false;
            }
            d->pmv[r][s][0] = h;
            d->pmv[r][s][1] = v * 2;
            d->mv[r][s][0] = h;
            d->mv[r][s][1] = v;
        }
        return true;
    case MOTION_DMV:
        if (!rg_mv_component(d, fc[0], d->pmv[0][s][0], &h)) {
            return false;
        }
        d->dmvector[0] = rg_dmvector(b);
        if (!rg_mv_component(d, fc[1], d->pmv[0][s][1] >> 1, &v)) {
            return false;
        }
        d->dmvector[1] = rg_dmvector(b);
        d->pmv[0][s][0] = d->pmv[1][s][0] = h;
        d->pmv[0][s][1] = d->pmv[1][s][1] = v * 2;
        d->mv[0][s][0] = h;
        d->mv[0][s][1] = v;
        return true;
    default:
        return rg_fail(d, "reserved frame_motion_type");
    }
}

/*
 * 7.6.4: a w x h prediction from `ref` at (px, py) in half samples, with
 * the four rounding cases of the half-sample filter in one expression
 * ((a + b + c + d + 2) >> 2 equals (a + b + 1) >> 1 when two of the taps
 * coincide and a when all four do). 7.6.7.1: with `avg` the result is
 * combined with what is already in dst, (p0 + p1 + 1) >> 1.
 * A vector that points outside the reference is not allowed by 7.6.3.8;
 * the model clamps the sample position instead of reading elsewhere.
 */
static void rg_predict(const uint8_t *ref, int rstride, int rw, int rh,
                       int px, int py, uint8_t *dst, int dstride,
                       int w, int h, bool avg)
{
    int x0 = px >> 1, y0 = py >> 1, hx = px & 1, hy = py & 1;
    int i, j;

    for (j = 0; j < h; j++) {
        const uint8_t *ra = ref + CLAMP(y0 + j, 0, rh - 1) * rstride;
        const uint8_t *rb = ref + CLAMP(y0 + j + hy, 0, rh - 1) * rstride;
        uint8_t *o = dst + j * dstride;

        for (i = 0; i < w; i++) {
            int xa = CLAMP(x0 + i, 0, rw - 1);
            int xb = CLAMP(x0 + i + hx, 0, rw - 1);
            int v = (ra[xa] + ra[xb] + rb[xa] + rb[xb] + 2) >> 2;

            o[i] = avg ? (o[i] + v + 1) >> 1 : v;
        }
    }
}

/* 7.6.3.7: chrominance vectors of 4:2:0, "/" truncates towards zero */
static int rg_chroma_mv(int v)
{
    return v / 2;
}

/* frame prediction of one macroblock from one reference frame */
static void rg_pred_frame(RgDec *d, const uint8_t *const ref[3], int mbx,
                          int mby, const int mv[2], bool avg)
{
    RgVeMpeg2Pic *p = d->p;
    int w = d->width, h = d->height, cw = w / 2, ch = h / 2;
    int cx = rg_chroma_mv(mv[0]), cy = rg_chroma_mv(mv[1]);
    int c;

    rg_predict(ref[0], w, w, h, mbx * 32 + mv[0], mby * 32 + mv[1],
               p->cur[0] + mby * 16 * w + mbx * 16, w, 16, 16, avg);
    for (c = 1; c < 3; c++) {
        rg_predict(ref[c], cw, cw, ch, mbx * 16 + cx, mby * 16 + cy,
                   p->cur[c] + mby * 8 * cw + mbx * 8, cw, 8, 8, avg);
    }
}

/*
 * field prediction in a frame picture (7.6.2.1): the lines of field
 * `dst_field` of the macroblock from field `ref_field` of the reference
 */
static void rg_pred_field(RgDec *d, const uint8_t *const ref[3], int mbx,
                          int mby, int dst_field, int ref_field,
                          const int mv[2], bool avg)
{
    RgVeMpeg2Pic *p = d->p;
    int w = d->width, h = d->height, cw = w / 2, ch = h / 2;
    int cx = rg_chroma_mv(mv[0]), cy = rg_chroma_mv(mv[1]);
    int c;

    rg_predict(ref[0] + ref_field * w, w * 2, w, h / 2,
               mbx * 32 + mv[0], mby * 16 + mv[1],
               p->cur[0] + (mby * 16 + dst_field) * w + mbx * 16, w * 2,
               16, 8, avg);
    for (c = 1; c < 3; c++) {
        rg_predict(ref[c] + ref_field * cw, cw * 2, cw, ch / 2,
                   mbx * 16 + cx, mby * 8 + cy,
                   p->cur[c] + (mby * 8 + dst_field) * cw + mbx * 8, cw * 2,
                   8, 4, avg);
    }
}

/* "//" of 7.6.3.6: divide by two, rounding half away from zero */
static int rg_rdiv2(int v)
{
    return (v + (v > 0)) >> 1;
}

/* 7.6: the prediction of one macroblock, direction flags as macroblock_type */
static void rg_form_prediction(RgDec *d, int mbx, int mby, bool fwd, bool bwd)
{
    RgVeMpeg2Pic *p = d->p;
    bool avg = false;
    int s, f;

    for (s = 0; s < 2; s++) {
        const uint8_t *const *ref = s ? p->bwd : p->fwd;

        if (!(s ? bwd : fwd)) {
            continue;
        }
        switch (d->motion_type) {
        case MOTION_FIELD:
            for (f = 0; f < 2; f++) {
                rg_pred_field(d, ref, mbx, mby, f, d->field_select[f][s],
                              d->mv[f][s], avg);
            }
            break;
        case MOTION_DMV:
            /*
             * 7.6.3.6 and Table 7-11/7-12 for a frame picture: each field
             * from the field of the same parity with the coded vector and
             * from the opposite parity with a derived one. m is 1 or 3 by
             * the distance in fields, e is the vertical correction.
             */
            for (f = 0; f < 2; f++) {
                int m = (p->top_field_first ? f : !f) ? 3 : 1;
                int e = f ? 1 : -1;
                int dmv[2];

                dmv[0] = rg_rdiv2(d->mv[0][s][0] * m) + d->dmvector[0];
                dmv[1] = rg_rdiv2(d->mv[0][s][1] * m) + e + d->dmvector[1];
                rg_pred_field(d, ref, mbx, mby, f, f, d->mv[0][s], false);
                rg_pred_field(d, ref, mbx, mby, f, !f, dmv, true);
            }
            break;
        default:
            rg_pred_frame(d, ref, mbx, mby, d->mv[0][s], avg);
            break;
        }
        avg = true;
    }
}

/* ------------------------------------------------------------------------ */
/* 6.2.5: macroblock, 6.2.4: slice                                          */
/* ------------------------------------------------------------------------ */

static void rg_reset_dc(RgDec *d)
{
    /* 7.2.1: reset value by intra_dc_precision, Table 7-2 */
    d->dc_pred[0] = d->dc_pred[1] = d->dc_pred[2] =
        1 << (d->p->intra_dc_precision + 7);
}

static void rg_reset_pmv(RgDec *d)
{
    memset(d->pmv, 0, sizeof(d->pmv));
}

static void rg_mark(RgDec *d, int mbx, int mby)
{
    uint8_t *m = &d->mb_done[mby * d->p->mb_width + mbx];

    if (!*m) {
        *m = 1;
        d->p->mbs_decoded++;
    }
}

/* 7.6.6: a skipped macroblock */
static bool rg_skipped_mb(RgDec *d, int mbx, int mby)
{
    RgVeMpeg2Pic *p = d->p;

    rg_reset_dc(d);
    d->motion_type = MOTION_FRAME;
    if (p->coding_type == RG_VE_MPEG2_TYPE_P) {
        /* 7.6.6.1: zero vector, predictors reset */
        rg_reset_pmv(d);
        memset(d->mv, 0, sizeof(d->mv));
        rg_form_prediction(d, mbx, mby, true, false);
    } else if (p->coding_type == RG_VE_MPEG2_TYPE_B) {
        /* 7.6.6.2: direction and vectors of the previous macroblock */
        if (d->prev_intra || !(d->prev_fwd || d->prev_bwd)) {
            return rg_fail(d, "skipped macroblock after an intra one");
        }
        memcpy(d->mv[0], d->pmv[0], sizeof(d->mv[0]));
        rg_form_prediction(d, mbx, mby, d->prev_fwd, d->prev_bwd);
    } else {
        return rg_fail(d, "skipped macroblock in an I-picture");
    }
    rg_mark(d, mbx, mby);
    return true;
}

static bool rg_macroblock(RgDec *d, int mbx, int mby)
{
    RgVeMpeg2Pic *p = d->p;
    RgBits *b = &d->b;
    int w = d->width, cw = w / 2;
    int type = rg_vlc_get(b, &rg_vlc_mbtype[p->coding_type]);
    bool intra, fwd, bwd, dct_field = false;
    int16_t blk[64], res[64];
    int cbp, i, x, y;

    if (type < 0) {
        return rg_fail(d, "bad macroblock_type code");
    }
    intra = type & MB_INTRA;
    fwd = type & MB_FWD;
    bwd = type & MB_BWD;

    /* 6.2.5.1 macroblock_modes() */
    d->motion_type = MOTION_FRAME;
    if ((fwd || bwd) && !p->frame_pred_frame_dct) {
        d->motion_type = rg_get(b, 2);
        if (d->motion_type == 0) {
            return rg_fail(d, "reserved frame_motion_type");
        }
        if (d->motion_type == MOTION_DMV &&
            p->coding_type != RG_VE_MPEG2_TYPE_P) {
            return rg_fail(d, "dual-prime outside a P-picture");
        }
    }
    if (!p->frame_pred_frame_dct && (type & (MB_INTRA | MB_PATTERN))) {
        dct_field = rg_get(b, 1);
    }
    if (type & MB_QUANT) {
        int code = rg_get(b, 5);

        if (!code) {
            return rg_fail(d, "quantiser_scale_code 0");
        }
        d->qscale = p->q_scale_type ? rg_qscale_nonlinear[code] : code * 2;
    }

    if (intra) {
        if (p->concealment_motion_vectors) {
            /* 7.6.3.9: one frame vector, kept only as a predictor here */
            if (!rg_motion_vectors(d, 0)) {
                return false;
            }
            if (!rg_get(b, 1)) {
                return rg_fail(d, "marker bit after concealment vector");
            }
        } else {
            rg_reset_pmv(d);            /* 7.6.3.4 */
        }
        cbp = 63;
    } else {
        rg_reset_dc(d);
        if (fwd) {
            if (!rg_motion_vectors(d, 0)) {
                return false;
            }
        } else if (p->coding_type == RG_VE_MPEG2_TYPE_P) {
            /* 7.6.3.5: no vector in a P-picture means the zero vector */
            rg_reset_pmv(d);
            memset(d->mv, 0, sizeof(d->mv));
            fwd = true;
        }
        if (bwd && !rg_motion_vectors(d, 1)) {
            return false;
        }
        cbp = 0;
        if (type & MB_PATTERN) {
            cbp = rg_vlc_get(b, &rg_vlc_cbp);
            if (cbp <= 0) {
                return rg_fail(d, "bad coded_block_pattern");
            }
        }
        rg_form_prediction(d, mbx, mby, fwd, bwd);
    }

    /* 6.2.6 blocks: 0..3 luma, 4 Cb, 5 Cr (Figure 6-8), then 7.6.8 */
    for (i = 0; i < 6; i++) {
        uint8_t *dst;
        int stride;

        if (!(cbp & (32 >> i))) {
            continue;
        }
        if (!rg_block(d, i < 4 ? 0 : i - 3, intra, blk)) {
            return false;
        }
        rg_idct(blk, res);
        if (i < 4) {
            /* 6.1.3, Figures 6-13 and 6-14: frame or field DCT luma */
            if (dct_field) {
                dst = p->cur[0] + (mby * 16 + (i >> 1)) * w + mbx * 16 +
                      (i & 1) * 8;
                stride = w * 2;
            } else {
                dst = p->cur[0] + (mby * 16 + (i >> 1) * 8) * w + mbx * 16 +
                      (i & 1) * 8;
                stride = w;
            }
        } else {
            dst = p->cur[i - 3] + mby * 8 * cw + mbx * 8;
            stride = cw;
        }
        for (y = 0; y < 8; y++) {
            for (x = 0; x < 8; x++) {
                int v = res[y * 8 + x];

                if (!intra) {
                    v += dst[y * stride + x];
                }
                dst[y * stride + x] = CLAMP(v, 0, 255);
            }
        }
    }
    if (b->pos > b->len * 8) {
        return rg_fail(d, "data ends inside a macroblock");
    }
    d->prev_intra = intra;
    d->prev_fwd = type & MB_FWD;
    d->prev_bwd = bwd;
    rg_mark(d, mbx, mby);
    return true;
}

/* 6.2.4: one slice; the reader stands behind the slice start code */
static bool rg_slice(RgDec *d, int row)
{
    RgVeMpeg2Pic *p = d->p;
    RgBits *b = &d->b;
    int mbx = -1, code;
    bool first = true;

    if (row >= p->mb_height) {
        return rg_fail(d, "slice row outside the picture");
    }
    code = rg_get(b, 5);
    if (!code) {
        return rg_fail(d, "quantiser_scale_code 0");
    }
    d->qscale = p->q_scale_type ? rg_qscale_nonlinear[code] : code * 2;
    /* intra_slice_flag and extra_information_slice, all skipped */
    while (rg_get(b, 1)) {
        rg_skip(b, 8);
        if (b->pos > b->len * 8) {
            return rg_fail(d, "data ends inside a slice header");
        }
    }
    rg_reset_dc(d);
    rg_reset_pmv(d);
    d->prev_intra = d->prev_fwd = d->prev_bwd = false;

    do {
        int inc = 0, v;

        for (;;) {
            v = rg_vlc_get(b, &rg_vlc_mba);
            if (v < 0) {
                return rg_fail(d, "bad macroblock_address_increment");
            }
            if (v != MBA_ESCAPE) {
                break;
            }
            inc += 33;
        }
        inc += v;
        if (first) {
            /* 6.3.16: the first increment gives the column, nothing skipped */
            mbx = inc - 1;
            first = false;
        } else {
            while (--inc) {
                if (++mbx >= p->mb_width) {
                    return rg_fail(d, "macroblock past the end of the row");
                }
                if (!rg_skipped_mb(d, mbx, row)) {
                    return false;
                }
            }
            mbx++;
        }
        if (mbx >= p->mb_width) {
            return rg_fail(d, "macroblock past the end of the row");
        }
        if (!rg_macroblock(d, mbx, row)) {
            return false;
        }
        /* the slice ends where 23 zero bits follow (next start code) */
    } while (rg_show(b, 23) != 0);
    return true;
}

int rg_ve_mpeg2_decode(RgVeMpeg2Pic *p)
{
    RgDec dec = { .p = p }, *d = &dec;
    size_t pos = 0;
    uint32_t total;
    int i, ret;

    g_assert(rg_tables_ready);
    p->mbs_decoded = 0;
    p->slices = 0;
    p->bytes_consumed = 0;
    p->error = NULL;

    if (p->coding_type < RG_VE_MPEG2_TYPE_I ||
        p->coding_type > RG_VE_MPEG2_TYPE_B) {
        p->error = "picture_coding_type is not I, P or B";
        return RG_VE_MPEG2_ERROR;
    }
    if (p->picture_structure != RG_VE_MPEG2_STRUCT_FRAME) {
        p->error = "field pictures are not decoded by this model";
        return RG_VE_MPEG2_ERROR;
    }
    if (!p->mb_width || !p->mb_height) {
        p->error = "picture size is zero";
        return RG_VE_MPEG2_ERROR;
    }
    if ((p->coding_type != RG_VE_MPEG2_TYPE_I && !p->fwd[0]) ||
        (p->coding_type == RG_VE_MPEG2_TYPE_B && !p->bwd[0])) {
        p->error = "reference picture missing";
        return RG_VE_MPEG2_ERROR;
    }
    d->width = p->mb_width * 16;
    d->height = p->mb_height * 16;
    d->scan = p->alternate_scan ? rg_scan_alternate : rg_scan_zigzag;
    for (i = 0; i < 64; i++) {
        /* 7.3.1: the matrices are always transmitted in zig-zag order */
        d->w_intra[rg_scan_zigzag[i]] = p->intra_matrix[i];
        d->w_inter[rg_scan_zigzag[i]] = p->non_intra_matrix[i];
    }
    total = (uint32_t)p->mb_width * p->mb_height;
    d->mb_done = g_malloc0(total);
    d->b.buf = p->data;
    d->b.len = p->data_len;

    ret = RG_VE_MPEG2_OK;
    while (pos + 4 <= p->data_len) {
        const uint8_t *q = p->data + pos;

        /* 6.2.1: start code prefix 0x000001, then the code */
        if (q[0] || q[1] || q[2] != 1) {
            pos++;
            continue;
        }
        pos += 4;
        if (q[3] < 0x01 || q[3] > 0xaf) {
            continue;               /* not a slice_start_code */
        }
        d->b.pos = pos * 8;
        if (!rg_slice(d, q[3] - 1)) {
            ret = RG_VE_MPEG2_ERROR;
            break;
        }
        p->slices++;
        pos = MIN((d->b.pos + 7) / 8, p->data_len);
        p->bytes_consumed = pos;
    }
    if (ret == RG_VE_MPEG2_OK && p->mbs_decoded < total) {
        p->error = p->slices ? "data ended before the last macroblock"
                             : "no slice start code in the data";
        ret = RG_VE_MPEG2_INCOMPLETE;
    }
    g_free(d->mb_done);
    return ret;
}
