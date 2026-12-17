/*
 * Anbernic RG34XX-SP (Allwinner H700 / H616 family) machine:
 * H.264 slice decoder used by the video engine model: unpacking of what
 * the cedrus driver programs, and the slice data syntax.
 *
 * The decoding process is ITU-T H.264 (clause numbers below are that
 * Recommendation's). This file has slice data and macroblock layer
 * (7.3.4, 7.3.5), CAVLC (9.2), CABAC (9.3), the derivation of motion
 * vectors and reference indices (8.4.1) and of intra prediction modes
 * (8.3.1.1, 8.3.2.1); rg34xxsp-ve-h264-recon.c has the samples.
 *
 * What the engine is given per slice, and so all this decoder may use, is
 * in Linux drivers/staging/media/sunxi/cedrus/cedrus_h264.c
 * (cedrus_set_params(), cedrus_write_frame_list(),
 * _cedrus_write_ref_list(), cedrus_write_scaling_lists(),
 * cedrus_write_pred_weight_table()): see rg_ve_h264_unpack().
 *
 * Limits (each ends the slice with an error, never with a wrong picture):
 * frame pictures of frame_mbs_only streams only (no field pictures, no
 * MBAFF), 4:2:0, 8 bit, slice types P, B and I (no SP/SI), slices in
 * macroblock order (no FMO/ASO, which the driver cannot describe either).
 * The frame list carries no long-term marking, so every reference is
 * taken as a short-term one (8.4.1.2.3, 8.4.2.3.1 treat long-term
 * references differently).
 *
 * The standard's code tables here (Tables 9-4, 9-5, 9-7 to 9-10, 9-43,
 * 9-44, 9-45, the scans of Figures 8-6 and 8-8) were written down as the
 * standard's values and compared mechanically with an independent open
 * implementation (out/h264-tablecheck.py against FFmpeg n6.1.1, read
 * only; no code or table was copied from it).
 *
 * Desk work: nothing here was compared with real hardware.
 *
 * Copyright (c) 2026 The ReduxOS project
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "rg34xxsp-ve-h264-int.h"

/* luma4x4BlkIdx <-> raster index 4 * y + x (Figure 6-10); self-inverse */
static const uint8_t blk_raster[16] = {
    0, 1, 4, 5, 2, 3, 6, 7, 8, 9, 12, 13, 10, 11, 14, 15
};

/* Figure 8-6/Table 8-12: zig-zag scan, index -> raster position */
static const uint8_t zigzag4[16] = {
    0, 1, 4, 8, 5, 2, 3, 6, 9, 12, 13, 10, 7, 11, 14, 15
};

/* Figure 8-8/Table 8-13: 8x8 zig-zag scan */
static const uint8_t zigzag8[64] = {
    0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5,
    12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63
};

void rg_ve_h264_fail(RgVeH264Dec *d, const char *why)
{
    if (!d->error) {
        d->error = why;
    }
}

/* ------------------------------------------------------------------------ */
/* What the driver programs                                                 */
/* ------------------------------------------------------------------------ */

static int sext(uint32_t v, int bits)
{
    v &= (1u << bits) - 1;
    return (v & (1u << (bits - 1))) ? (int)v - (1 << bits) : (int)v;
}

#define REG(addr)       regs[((addr) - RG_VE_H264_REG_BASE) / 4]

void rg_ve_h264_unpack(RgVeH264Slice *s, const uint32_t *regs,
                       const uint32_t *sram)
{
    uint32_t v;
    int i, j, l;

    /* cedrus_set_params(): "sequence parameters", VE_H264_SPS (0x200) */
    v = REG(0x200);
    s->chroma_format_idc = (v >> 19) & 7;
    s->frame_mbs_only = (v >> 18) & 1;          /* VE_H264_SPS_MBS_ONLY */
    s->mbaff = (v >> 17) & 1;
    s->direct_8x8_inference = (v >> 16) & 1;
    s->mb_width = ((v >> 8) & 0xff) + 1;
    s->mb_height = (v & 0xff) + 1;              /* map units */
    /* "picture parameters", VE_H264_PPS (0x204) */
    v = REG(0x204);
    s->cabac = (v >> 15) & 1;
    s->weighted_pred = (v >> 4) & 1;
    s->weighted_bipred_idc = (v >> 2) & 3;
    s->constrained_intra_pred = (v >> 1) & 1;
    s->transform_8x8_mode = v & 1;
    /* "slice parameters", VE_H264_SHS (0x208) */
    v = REG(0x208);
    s->first_mb_x = (v >> 24) & 0xff;
    s->first_mb_y = (v >> 16) & 0xff;
    s->nal_ref = (v >> 12) & 1;
    s->slice_type = (v >> 8) & 0xf;
    s->first_slice_in_pic = (v >> 5) & 1;
    s->field_pic = (v >> 4) & 1;
    s->bottom_field = (v >> 3) & 1;
    s->direct_spatial_mv_pred = (v >> 2) & 1;
    s->cabac_init_idc = v & 3;
    /* VE_H264_SHS2 (0x20c): the driver always sets ..._ACTIVE_OVRD */
    v = REG(0x20c);
    s->num_ref[0] = ((v >> 24) & 0x1f) + 1;
    s->num_ref[1] = ((v >> 16) & 0x1f) + 1;
    s->disable_deblocking_filter_idc = (v >> 8) & 3;
    s->alpha_c0_offset_div2 = sext(v >> 4, 4);
    s->beta_offset_div2 = sext(v, 4);
    /* VE_H264_SHS_QP (0x21c) */
    v = REG(0x21c);
    s->scaling_default = (v >> 24) & 1;
    s->chroma_qp_offset[1] = sext(v >> 16, 6);
    s->chroma_qp_offset[0] = sext(v >> 8, 6);
    s->qp = v & 0x3f;
    /* cedrus_write_pred_weight_table(): VE_H264_SHS_WP (0x210) and SRAM 0 */
    v = REG(0x210);
    s->chroma_log2_denom = (v >> 4) & 7;
    s->luma_log2_denom = v & 7;
    for (l = 0; l < 2; l++) {
        const uint32_t *t = sram + l * 96;

        for (i = 0; i < 32; i++) {
            s->luma_weight[l][i] = sext(t[i], 9);
            s->luma_offset[l][i] = sext(t[i] >> 16, 9);
            for (j = 0; j < 2; j++) {
                s->chroma_weight[l][i][j] = sext(t[32 + i * 2 + j], 9);
                s->chroma_offset[l][i][j] = sext(t[32 + i * 2 + j] >> 16, 9);
            }
        }
    }
    /* cedrus_write_frame_list(): 18 x struct cedrus_h264_sram_ref_pic */
    for (i = 0; i < RG_VE_H264_NFRAMES; i++) {
        const uint32_t *t = sram + 0x100 + i * 8;

        s->frame[i].poc[0] = (int32_t)t[0];
        s->frame[i].poc[1] = (int32_t)t[1];
        s->frame[i].luma = t[3];
        s->frame[i].chroma = t[4];
        s->frame[i].col = t[5];
    }
    s->cur = REG(0x24c) & 0x1f;                 /* VE_H264_OUTPUT_FRAME_IDX */
    /* _cedrus_write_ref_list(): a byte per entry, position << 1 | bottom */
    for (i = 0; i < 32; i++) {
        s->ref_list[0][i] = (sram[0x190 + i / 4] >> (8 * (i % 4)) & 0xff) >> 1;
        s->ref_list[1][i] = (sram[0x199 + i / 4] >> (8 * (i % 4)) & 0xff) >> 1;
    }
    /* cedrus_write_scaling_lists(): the V4L2 control's bytes, raster order */
    for (i = 0; i < 64; i++) {
        s->scaling8[0][i] = sram[0x200 + i / 4] >> (8 * (i % 4));
        s->scaling8[1][i] = sram[0x210 + i / 4] >> (8 * (i % 4));
    }
    for (i = 0; i < 96; i++) {
        s->scaling4[i / 16][i % 16] = sram[0x220 + i / 4] >> (8 * (i % 4));
    }
}

/* ------------------------------------------------------------------------ */
/* Bits (7.2, 9.1)                                                          */
/* ------------------------------------------------------------------------ */

static unsigned get_bit(RgVeH264Dec *d)
{
    unsigned b;

    if (d->pos >= d->nbits) {
        rg_ve_h264_fail(d, "slice data ends before the slice does");
        return 0;
    }
    b = (d->rbsp[d->pos >> 3] >> (7 - (d->pos & 7))) & 1;
    d->pos++;
    return b;
}

static uint32_t get_bits(RgVeH264Dec *d, int n)
{
    uint32_t v = 0;

    while (n-- > 0) {
        v = (v << 1) | get_bit(d);
    }
    return v;
}

static uint32_t get_ue(RgVeH264Dec *d)
{
    int zeros = 0;

    while (!get_bit(d)) {
        if (++zeros > 31 || d->error) {
            rg_ve_h264_fail(d, "Exp-Golomb code too long");
            return 0;
        }
    }
    return (1u << zeros) - 1 + get_bits(d, zeros);
}

static int get_se(RgVeH264Dec *d)
{
    uint32_t k = get_ue(d);

    return (k & 1) ? (int)((k + 1) / 2) : -(int)(k / 2);
}

/* ------------------------------------------------------------------------ */
/* CAVLC residual blocks (9.2)                                              */
/* ------------------------------------------------------------------------ */

/*
 * Table 9-5, coeff_token: code length and code for [TotalCoeff][TrailingOnes]
 * in the columns 0 <= nC < 2, 2 <= nC < 4, 4 <= nC < 8 and nC == -1.
 * (8 <= nC is a 6 bit fixed-length code.)
 */
static const uint8_t coeff_token_len[4][17 * 4] = {
    {
        1, 0, 0, 0, 6, 2, 0, 0, 8, 6, 3, 0, 9, 8, 7, 5, 10, 9, 8, 6,
        11, 10, 9, 7, 13, 11, 10, 8, 13, 13, 11, 9, 13, 13, 13, 10,
        14, 14, 13, 11, 14, 14, 14, 13, 15, 15, 14, 14, 15, 15, 15, 14,
        16, 15, 15, 15, 16, 16, 16, 15, 16, 16, 16, 16, 16, 16, 16, 16,
    }, {
        2, 0, 0, 0, 6, 2, 0, 0, 6, 5, 3, 0, 7, 6, 6, 4, 8, 6, 6, 4,
        8, 7, 7, 5, 9, 8, 8, 6, 11, 9, 9, 6, 11, 11, 11, 7,
        12, 11, 11, 9, 12, 12, 12, 11, 12, 12, 12, 11, 13, 13, 13, 12,
        13, 13, 13, 13, 13, 14, 13, 13, 14, 14, 14, 13, 14, 14, 14, 14,
    }, {
        4, 0, 0, 0, 6, 4, 0, 0, 6, 5, 4, 0, 6, 5, 5, 4, 7, 5, 5, 4,
        7, 5, 5, 4, 7, 6, 6, 4, 7, 6, 6, 4, 8, 7, 7, 5,
        8, 8, 7, 6, 9, 8, 8, 7, 9, 9, 8, 8, 9, 9, 9, 8,
        10, 9, 9, 9, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10,
    }, {
        2, 0, 0, 0, 6, 1, 0, 0, 6, 6, 3, 0, 6, 7, 7, 6, 6, 8, 8, 7,
    }
};

static const uint8_t coeff_token_bits[4][17 * 4] = {
    {
        1, 0, 0, 0, 5, 1, 0, 0, 7, 4, 1, 0, 7, 6, 5, 3, 7, 6, 5, 3,
        7, 6, 5, 4, 15, 6, 5, 4, 11, 14, 5, 4, 8, 10, 13, 4,
        15, 14, 9, 4, 11, 10, 13, 12, 15, 14, 9, 12, 11, 10, 13, 8,
        15, 1, 9, 12, 11, 14, 13, 8, 7, 10, 9, 12, 4, 6, 5, 8,
    }, {
        3, 0, 0, 0, 11, 2, 0, 0, 7, 7, 3, 0, 7, 10, 9, 5, 7, 6, 5, 4,
        4, 6, 5, 6, 7, 6, 5, 8, 15, 6, 5, 4, 11, 14, 13, 4,
        15, 10, 9, 4, 11, 14, 13, 12, 8, 10, 9, 8, 15, 14, 13, 12,
        11, 10, 9, 12, 7, 11, 6, 8, 9, 8, 10, 1, 7, 6, 5, 4,
    }, {
        15, 0, 0, 0, 15, 14, 0, 0, 11, 15, 13, 0, 8, 12, 14, 12,
        15, 10, 11, 11, 11, 8, 9, 10, 9, 14, 13, 9, 8, 10, 9, 8,
        15, 14, 13, 13, 11, 14, 10, 12, 15, 10, 13, 12, 11, 14, 9, 12,
        8, 10, 13, 8, 13, 7, 9, 12, 9, 12, 11, 10, 5, 8, 7, 6, 1, 4, 3, 2,
    }, {
        1, 0, 0, 0, 7, 1, 0, 0, 4, 6, 1, 0, 3, 3, 2, 5, 2, 3, 2, 0,
    }
};

/* Table 9-7: total_zeros for 4x4 blocks, [tzVlcIndex - 1][total_zeros] */
static const uint8_t total_zeros_len[15][16] = {
    { 1, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 9 },
    { 3, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 6, 6, 6, 6 },
    { 4, 3, 3, 3, 4, 4, 3, 3, 4, 5, 5, 6, 5, 6 },
    { 5, 3, 4, 4, 3, 3, 3, 4, 3, 4, 5, 5, 5 },
    { 4, 4, 4, 3, 3, 3, 3, 3, 4, 5, 4, 5 },
    { 6, 5, 3, 3, 3, 3, 3, 3, 4, 3, 6 },
    { 6, 5, 3, 3, 3, 2, 3, 4, 3, 6 },
    { 6, 4, 5, 3, 2, 2, 3, 3, 6 },
    { 6, 6, 4, 2, 2, 3, 2, 5 },
    { 5, 5, 3, 2, 2, 2, 4 },
    { 4, 4, 3, 3, 1, 3 },
    { 4, 4, 2, 1, 3 },
    { 3, 3, 1, 2 },
    { 2, 2, 1 },
    { 1, 1 },
};

static const uint8_t total_zeros_bits[15][16] = {
    { 1, 3, 2, 3, 2, 3, 2, 3, 2, 3, 2, 3, 2, 3, 2, 1 },
    { 7, 6, 5, 4, 3, 5, 4, 3, 2, 3, 2, 3, 2, 1, 0 },
    { 5, 7, 6, 5, 4, 3, 4, 3, 2, 3, 2, 1, 1, 0 },
    { 3, 7, 5, 4, 6, 5, 4, 3, 3, 2, 2, 1, 0 },
    { 5, 4, 3, 7, 6, 5, 4, 3, 2, 1, 1, 0 },
    { 1, 1, 7, 6, 5, 4, 3, 2, 1, 1, 0 },
    { 1, 1, 5, 4, 3, 3, 2, 1, 1, 0 },
    { 1, 1, 1, 3, 3, 2, 2, 1, 0 },
    { 1, 0, 1, 3, 2, 1, 1, 1 },
    { 1, 0, 1, 3, 2, 1, 1 },
    { 0, 1, 1, 2, 1, 3 },
    { 0, 1, 1, 1, 1 },
    { 0, 1, 1, 1 },
    { 0, 1, 1 },
    { 0, 1 },
};

/* Table 9-9 (a): total_zeros for chroma DC 2x2 blocks */
static const uint8_t chroma_dc_zeros_len[3][4] = {
    { 1, 2, 3, 3 }, { 1, 2, 2 }, { 1, 1 }
};

static const uint8_t chroma_dc_zeros_bits[3][4] = {
    { 1, 1, 1, 0 }, { 1, 1, 0 }, { 1, 0 }
};

/* Table 9-10: run_before, [Min(zerosLeft, 7) - 1][run_before] */
static const uint8_t run_before_len[7][16] = {
    { 1, 1 },
    { 1, 2, 2 },
    { 2, 2, 2, 2 },
    { 2, 2, 2, 3, 3 },
    { 2, 2, 3, 3, 3, 3 },
    { 2, 3, 3, 3, 3, 3, 3 },
    { 3, 3, 3, 3, 3, 3, 3, 4, 5, 6, 7, 8, 9, 10, 11 },
};

static const uint8_t run_before_bits[7][16] = {
    { 1, 0 },
    { 1, 1, 0 },
    { 3, 2, 1, 0 },
    { 3, 2, 1, 1, 0 },
    { 3, 2, 3, 2, 1, 0 },
    { 3, 0, 1, 3, 2, 5, 4 },
    { 7, 6, 5, 4, 3, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1 },
};

/* Read one code of a table given as lengths and codes; -1: no such code. */
static int get_vlc(RgVeH264Dec *d, const uint8_t *len, const uint8_t *bits,
                   int n)
{
    unsigned code = 0;
    int l, i;

    for (l = 1; l <= 16; l++) {
        code = (code << 1) | get_bit(d);
        for (i = 0; i < n; i++) {
            if (len[i] == l && bits[i] == code) {
                return i;
            }
        }
    }
    rg_ve_h264_fail(d, "code not in a CAVLC table");
    return -1;
}

/*
 * 9.2.1 to 9.2.4: one residual block. lev[] receives max levels in scan
 * order; the result is TotalCoeff.
 */
static int resid_cavlc(RgVeH264Dec *d, int nc, int max, int32_t *lev)
{
    int level[16], run[16];
    int total, t1, i, suffix_len, zeros_left, pos;

    memset(lev, 0, max * sizeof(*lev));
    if (nc >= 8) {
        /* Table 9-5, 8 <= nC: xxxxyy = TotalCoeff - 1, TrailingOnes */
        unsigned code = get_bits(d, 6);

        if (code == 3) {
            total = t1 = 0;
        } else {
            total = (code >> 2) + 1;
            t1 = code & 3;
        }
    } else {
        int tab = nc < 0 ? 3 : nc < 2 ? 0 : nc < 4 ? 1 : 2;

        i = get_vlc(d, coeff_token_len[tab], coeff_token_bits[tab],
                    nc < 0 ? 20 : 68);
        if (i < 0) {
            return 0;
        }
        total = i >> 2;
        t1 = i & 3;
    }
    if (total > max || t1 > total) {
        rg_ve_h264_fail(d, "coeff_token outside the block");
        return 0;
    }
    if (!total) {
        return 0;
    }
    /* 9.2.2 level information */
    suffix_len = (total > 10 && t1 < 3) ? 1 : 0;
    for (i = 0; i < total; i++) {
        if (i < t1) {
            level[i] = 1 - 2 * (int)get_bit(d);
        } else {
            int prefix = 0, code, size;

            while (!get_bit(d)) {
                if (++prefix > 25 || d->error) {
                    rg_ve_h264_fail(d, "level_prefix too long");
                    return 0;
                }
            }
            code = MIN(15, prefix) << suffix_len;
            if (prefix == 14 && suffix_len == 0) {
                size = 4;
            } else if (prefix >= 15) {
                size = prefix - 3;
            } else {
                size = suffix_len;
            }
            if (size) {
                code += get_bits(d, size);
            }
            if (prefix >= 15 && suffix_len == 0) {
                code += 15;
            }
            if (prefix >= 16) {
                code += (1 << (prefix - 3)) - 4096;
            }
            if (i == t1 && t1 < 3) {
                code += 2;
            }
            level[i] = (code & 1) ? (-code - 1) >> 1 : (code + 2) >> 1;
            if (level[i] < -32768 || level[i] > 32767) {
                rg_ve_h264_fail(d, "coefficient level out of range");
                return 0;
            }
            if (suffix_len == 0) {
                suffix_len = 1;
            }
            if (abs(level[i]) > (3 << (suffix_len - 1)) && suffix_len < 6) {
                suffix_len++;
            }
        }
    }
    /* 9.2.3 run information */
    zeros_left = 0;
    if (total < max) {
        if (max == 4) {
            zeros_left = get_vlc(d, chroma_dc_zeros_len[total - 1],
                                 chroma_dc_zeros_bits[total - 1], 4);
        } else {
            zeros_left = get_vlc(d, total_zeros_len[total - 1],
                                 total_zeros_bits[total - 1], 16);
        }
        if (zeros_left < 0 || total + zeros_left > max) {
            rg_ve_h264_fail(d, "total_zeros outside the block");
            return 0;
        }
    }
    for (i = 0; i < total - 1; i++) {
        run[i] = 0;
        if (zeros_left > 0) {
            int t = MIN(zeros_left, 7) - 1;

            run[i] = get_vlc(d, run_before_len[t], run_before_bits[t], 16);
            if (run[i] < 0 || run[i] > zeros_left) {
                rg_ve_h264_fail(d, "run_before larger than zerosLeft");
                return 0;
            }
            zeros_left -= run[i];
        }
    }
    run[total - 1] = zeros_left;
    /* 9.2.4 combining level and run information */
    pos = -1;
    for (i = total - 1; i >= 0; i--) {
        pos += run[i] + 1;
        lev[pos] = level[i];
    }
    return total;
}

/* ------------------------------------------------------------------------ */
/* CABAC (9.3)                                                              */
/* ------------------------------------------------------------------------ */

/* Table 9-44: rangeTabLPS[pStateIdx][qCodIRangeIdx] */
static const uint8_t range_lps[64][4] = {
    { 128, 176, 208, 240 }, { 128, 167, 197, 227 }, { 128, 158, 187, 216 },
    { 123, 150, 178, 205 }, { 116, 142, 169, 195 }, { 111, 135, 160, 185 },
    { 105, 128, 152, 175 }, { 100, 122, 144, 166 }, { 95, 116, 137, 158 },
    { 90, 110, 130, 150 }, { 85, 104, 123, 142 }, { 81, 99, 117, 135 },
    { 77, 94, 111, 128 }, { 73, 89, 105, 122 }, { 69, 85, 100, 116 },
    { 66, 80, 95, 110 }, { 62, 76, 90, 104 }, { 59, 72, 86, 99 },
    { 56, 69, 81, 94 }, { 53, 65, 77, 89 }, { 51, 62, 73, 85 },
    { 48, 59, 69, 80 }, { 46, 56, 66, 76 }, { 43, 53, 63, 72 },
    { 41, 50, 59, 69 }, { 39, 48, 56, 65 }, { 37, 45, 54, 62 },
    { 35, 43, 51, 59 }, { 33, 41, 48, 56 }, { 32, 39, 46, 53 },
    { 30, 37, 43, 50 }, { 29, 35, 41, 48 }, { 27, 33, 39, 45 },
    { 26, 31, 37, 43 }, { 24, 30, 35, 41 }, { 23, 28, 33, 39 },
    { 22, 27, 32, 37 }, { 21, 26, 30, 35 }, { 20, 24, 29, 33 },
    { 19, 23, 27, 31 }, { 18, 22, 26, 30 }, { 17, 21, 25, 28 },
    { 16, 20, 23, 27 }, { 15, 19, 22, 25 }, { 14, 18, 21, 24 },
    { 14, 17, 20, 23 }, { 13, 16, 19, 22 }, { 12, 15, 18, 21 },
    { 12, 14, 17, 20 }, { 11, 14, 16, 19 }, { 11, 13, 15, 18 },
    { 10, 12, 15, 17 }, { 10, 12, 14, 16 }, { 9, 11, 13, 15 },
    { 9, 11, 12, 14 }, { 8, 10, 12, 14 }, { 8, 9, 11, 13 },
    { 7, 9, 11, 12 }, { 7, 9, 10, 12 }, { 7, 8, 10, 11 },
    { 6, 8, 9, 11 }, { 6, 7, 9, 10 }, { 6, 7, 8, 9 }, { 2, 2, 2, 2 },
};

/* Table 9-45: transIdxLPS (transIdxMPS is Min(pStateIdx + 1, 62)) */
static const uint8_t trans_lps[64] = {
    0, 0, 1, 2, 2, 4, 4, 5, 6, 7, 8, 9, 9, 11, 11, 12,
    13, 13, 15, 15, 16, 16, 18, 18, 19, 19, 21, 21, 22, 22, 23, 24,
    24, 25, 26, 26, 27, 27, 28, 29, 29, 30, 30, 30, 31, 32, 32, 33,
    33, 33, 34, 34, 35, 35, 35, 36, 36, 36, 37, 37, 37, 38, 38, 63
};

/* Table 9-43, frame coded blocks, ctxBlockCat 5: ctxIdxInc by levelListIdx */
static const uint8_t sig_inc_8x8[63] = {
    0, 1, 2, 3, 4, 5, 5, 4, 4, 3, 3, 4, 4, 4, 5, 5,
    4, 4, 4, 4, 3, 3, 6, 7, 7, 7, 8, 9, 10, 9, 8, 7,
    7, 6, 11, 12, 13, 11, 6, 7, 8, 9, 14, 10, 9, 8, 6, 11,
    12, 13, 11, 6, 9, 14, 10, 9, 11, 12, 13, 11, 14, 10, 12
};

static const uint8_t last_inc_8x8[63] = {
    0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2,
    3, 3, 3, 3, 3, 3, 3, 3, 4, 4, 4, 4, 4, 4, 4, 4,
    5, 5, 5, 5, 6, 6, 6, 6, 7, 7, 7, 7, 8, 8, 8
};

/* 9.3.1.2 */
static void cabac_start(RgVeH264Dec *d)
{
    d->cab_range = 510;
    d->cab_offset = get_bits(d, 9);
}

/* 9.3.1.1 */
static void cabac_init_contexts(RgVeH264Dec *d)
{
    int idc = d->s->slice_type == RG_VE_H264_SLICE_I ? 3 : d->s->cabac_init_idc;
    int i;

    for (i = 0; i < 460; i++) {
        int m = rg_ve_h264_cabac_init[idc][i][0];
        int n = rg_ve_h264_cabac_init[idc][i][1];
        int pre = rg_clip3(1, 126, ((m * rg_clip3(0, 51, d->s->qp)) >> 4) + n);

        d->cab_state[i] = pre <= 63 ? 63 - pre : (pre - 64) | 0x40;
    }
}

/* 9.3.3.2.1 DecodeDecision, 9.3.3.2.2 RenormD */
static unsigned cabac_bin(RgVeH264Dec *d, int ctx)
{
    uint8_t *st = &d->cab_state[ctx];
    unsigned state = *st & 0x3f, mps = *st >> 6, bin;
    uint32_t lps = range_lps[state][(d->cab_range >> 6) & 3];

    d->cab_range -= lps;
    if (d->cab_offset >= d->cab_range) {
        bin = !mps;
        d->cab_offset -= d->cab_range;
        d->cab_range = lps;
        if (state == 0) {
            mps = !mps;
        }
        state = trans_lps[state];
    } else {
        bin = mps;
        state = MIN(state + 1, 62);
    }
    *st = state | (mps << 6);
    while (d->cab_range < 256) {
        d->cab_range <<= 1;
        d->cab_offset = (d->cab_offset << 1) | get_bit(d);
    }
    return bin;
}

/* 9.3.3.2.3 DecodeBypass */
static unsigned cabac_bypass(RgVeH264Dec *d)
{
    d->cab_offset = (d->cab_offset << 1) | get_bit(d);
    if (d->cab_offset >= d->cab_range) {
        d->cab_offset -= d->cab_range;
        return 1;
    }
    return 0;
}

/* 9.3.3.2.2.? DecodeTerminate (9.3.3.2.4 in later editions) */
static unsigned cabac_term(RgVeH264Dec *d)
{
    d->cab_range -= 2;
    if (d->cab_offset >= d->cab_range) {
        return 1;
    }
    while (d->cab_range < 256) {
        d->cab_range <<= 1;
        d->cab_offset = (d->cab_offset << 1) | get_bit(d);
    }
    return 0;
}

/*
 * 7.3.5.3.3 residual_block_cabac(): coded_block_flag (9.3.3.1.1.9),
 * significance map (9.3.3.1.3), levels in reverse scan order
 * (9.3.2.7 binarisation: prefix TU with cMax 14, suffix Exp-Golomb 0).
 * cat is ctxBlockCat (Table 9-42). The result is the number of levels.
 */
static int resid_cabac(RgVeH264Dec *d, int cat, int cbf_inc, int max,
                       int32_t *lev)
{
    /* Table 9-40: ctxBlockCatOffset */
    static const uint8_t cbf_off[5] = { 0, 4, 8, 12, 16 };
    static const uint8_t sig_off[5] = { 0, 15, 29, 44, 47 };
    static const uint8_t abs_off[5] = { 0, 10, 20, 30, 39 };
    int sig_base = cat == 5 ? 402 : 105 + sig_off[cat];
    int last_base = cat == 5 ? 417 : 166 + sig_off[cat];
    int abs_base = cat == 5 ? 426 : 227 + abs_off[cat];
    int idx[64], n = 0, i, k, eq1 = 0, gt1 = 0;

    memset(lev, 0, max * sizeof(*lev));
    if (cat != 5 && !cabac_bin(d, 85 + cbf_off[cat] + cbf_inc)) {
        return 0;
    }
    for (i = 0; i < max - 1; i++) {
        int inc = cat == 5 ? sig_inc_8x8[i] : cat == 3 ? MIN(i, 2) : i;

        if (cabac_bin(d, sig_base + inc)) {
            idx[n++] = i;
            inc = cat == 5 ? last_inc_8x8[i] : cat == 3 ? MIN(i, 2) : i;
            if (cabac_bin(d, last_base + inc)) {
                break;
            }
        }
    }
    if (i == max - 1) {
        idx[n++] = max - 1;     /* the last one is inferred significant */
    }
    for (k = n - 1; k >= 0 && !d->error; k--) {
        int v;

        if (!cabac_bin(d, abs_base + (gt1 ? 0 : MIN(4, 1 + eq1)))) {
            v = 1;
            eq1++;
        } else {
            int ctx = abs_base + 5 + MIN(4 - (cat == 3), gt1);

            v = 2;
            while (v < 15 && cabac_bin(d, ctx)) {
                v++;
            }
            if (v >= 15) {
                int e = 0;

                while (cabac_bypass(d)) {
                    v += 1 << e;
                    if (++e > 15 || d->error) {
                        rg_ve_h264_fail(d, "coefficient level too large");
                        return 0;
                    }
                }
                while (e--) {
                    v += cabac_bypass(d) << e;
                }
            }
            gt1++;
        }
        lev[idx[k]] = cabac_bypass(d) ? -v : v;
    }
    return n;
}

/* ------------------------------------------------------------------------ */
/* Neighbours (6.4.9 to 6.4.11)                                             */
/* ------------------------------------------------------------------------ */

/* a macroblock of this slice, or NULL: 6.4.9 availability */
static RgVeH264Mb *mb_at(RgVeH264Dec *d, int x, int y)
{
    RgVeH264Mb *m;

    if (x < 0 || y < 0 || x >= (int)d->c->mbw || y >= (int)d->c->mbh) {
        return NULL;
    }
    m = &d->c->mb[y * d->c->mbw + x];
    return m->slice == d->c->slice_num ? m : NULL;
}

/*
 * The macroblock holding the 4x4 luma block at (x4, y4), in units of 4
 * samples relative to the current macroblock, -1 to 4; *idx is the block's
 * raster index there. NULL: outside the slice or to the right (6.4.12).
 */
static RgVeH264Mb *nb_blk(RgVeH264Dec *d, int x4, int y4, int *idx)
{
    RgVeH264Mb *m;

    if (y4 < 0) {
        m = x4 < 0 ? d->mD : x4 > 3 ? d->mC : d->mB;
    } else if (x4 < 0) {
        m = d->mA;
    } else if (x4 > 3) {
        return NULL;
    } else {
        m = d->m;
    }
    *idx = (y4 & 3) * 4 + (x4 & 3);
    return m;
}

#define B8(idx)         ((((idx) >> 3) << 1) | (((idx) >> 1) & 1))

/* total_coeff of a neighbouring block for nC (9.2.1); -1: not available */
static int nnz_luma(RgVeH264Dec *d, int x4, int y4)
{
    int idx;
    RgVeH264Mb *m = nb_blk(d, x4, y4, &idx);

    return m ? m->nnz[idx] : -1;
}

/* chroma blocks: x2, y2 in -1..1; c is 0 for Cb, 1 for Cr */
static int nnz_chroma(RgVeH264Dec *d, int c, int x2, int y2)
{
    RgVeH264Mb *m = y2 < 0 ? d->mB : x2 < 0 ? d->mA : d->m;

    return m ? m->nnz[16 + c * 4 + (y2 & 1) * 2 + (x2 & 1)] : -1;
}

static int cavlc_nc(int na, int nb)
{
    if (na >= 0 && nb >= 0) {
        return (na + nb + 1) >> 1;
    }
    return na >= 0 ? na : nb >= 0 ? nb : 0;
}

/* 9.3.3.1.1.9: ctxIdxInc of coded_block_flag from the two neighbours */
static int cbf_inc(RgVeH264Dec *d, int na, int nb)
{
    int unavail = (d->m->flags & MBF_INTRA) ? 1 : 0;

    return (na < 0 ? unavail : na != 0) + 2 * (nb < 0 ? unavail : nb != 0);
}

/*
 * One residual block of either entropy coder. cat: ctxBlockCat; blk: luma
 * raster index, or 4 * component + chroma block. Stores total_coeff for
 * the neighbours to come.
 */
static int resid_block(RgVeH264Dec *d, int cat, int blk, int max,
                       int32_t *lev)
{
    RgVeH264Mb *m = d->m;
    int na, nb, n;

    switch (cat) {
    case 0:     /* Intra16x16DCLevel */
        if (d->s->cabac) {
            na = d->mA ? d->mA->dc_cbf & 1 : -1;
            nb = d->mB ? d->mB->dc_cbf & 1 : -1;
            n = resid_cabac(d, cat, cbf_inc(d, na, nb), max, lev);
            m->dc_cbf |= n ? 1 : 0;
        } else {
            n = resid_cavlc(d, cavlc_nc(nnz_luma(d, -1, 0),
                                        nnz_luma(d, 0, -1)), max, lev);
        }
        return n;
    case 1:     /* Intra16x16ACLevel */
    case 2:     /* LumaLevel4x4 */
        na = nnz_luma(d, (blk & 3) - 1, blk >> 2);
        nb = nnz_luma(d, blk & 3, (blk >> 2) - 1);
        if (d->s->cabac) {
            n = resid_cabac(d, cat, cbf_inc(d, na, nb), max, lev);
        } else {
            n = resid_cavlc(d, cavlc_nc(na, nb), max, lev);
        }
        m->nnz[blk] = n;
        return n;
    case 3:     /* ChromaDCLevel */
        if (d->s->cabac) {
            int bit = 2 << blk;

            na = d->mA ? !!(d->mA->dc_cbf & bit) : -1;
            nb = d->mB ? !!(d->mB->dc_cbf & bit) : -1;
            n = resid_cabac(d, cat, cbf_inc(d, na, nb), max, lev);
            m->dc_cbf |= n ? bit : 0;
        } else {
            n = resid_cavlc(d, -1, max, lev);
        }
        return n;
    default:    /* 4: ChromaACLevel */
        na = nnz_chroma(d, blk >> 2, (blk & 1) - 1, (blk >> 1) & 1);
        nb = nnz_chroma(d, blk >> 2, blk & 1, ((blk >> 1) & 1) - 1);
        if (d->s->cabac) {
            n = resid_cabac(d, cat, cbf_inc(d, na, nb), max, lev);
        } else {
            n = resid_cavlc(d, cavlc_nc(na, nb), max, lev);
        }
        m->nnz[16 + blk] = n;
        return n;
    }
}

/* ------------------------------------------------------------------------ */
/* Motion vector prediction (8.4.1)                                         */
/* ------------------------------------------------------------------------ */

/*
 * refIdxLX and mvLX of the partition covering the 4x4 block (x4, y4)
 * (6.4.11.7). Result -2: not available (outside the slice, or later in
 * decoding order than the block cur_blk of this macroblock); -1:
 * available without a vector of this list (intra included).
 */
static int nb_mv(RgVeH264Dec *d, int list, int x4, int y4, int cur_blk,
                 int16_t mv[2])
{
    int idx, ref;
    RgVeH264Mb *m = nb_blk(d, x4, y4, &idx);

    mv[0] = mv[1] = 0;
    if (!m || (m == d->m && blk_raster[idx] >= cur_blk)) {
        return -2;
    }
    ref = m->ref[list][B8(idx)];
    if (ref < 0) {
        return -1;
    }
    mv[0] = m->mv[list][idx][0];
    mv[1] = m->mv[list][idx][1];
    return ref;
}

/* neighbours A, B and C (D in place of an unavailable C), 8.4.1.3.2 */
static void nb3(RgVeH264Dec *d, int list, int x4, int y4, int w4,
                int ref[3], int16_t mv[3][2])
{
    int cur = blk_raster[y4 * 4 + x4];

    ref[0] = nb_mv(d, list, x4 - 1, y4, cur, mv[0]);
    ref[1] = nb_mv(d, list, x4, y4 - 1, cur, mv[1]);
    ref[2] = nb_mv(d, list, x4 + w4, y4 - 1, cur, mv[2]);
    if (ref[2] == -2) {
        ref[2] = nb_mv(d, list, x4 - 1, y4 - 1, cur, mv[2]);
    }
}

static int median3(int a, int b, int c)
{
    return a + b + c - MIN(a, MIN(b, c)) - MAX(a, MAX(b, c));
}

/* 8.4.1.3.1 median luma motion vector prediction */
static void mv_median(const int ref[3], int16_t mv[3][2], int r,
                      int16_t out[2])
{
    int n = (ref[0] == r) + (ref[1] == r) + (ref[2] == r);

    if (ref[1] == -2 && ref[2] == -2 && ref[0] != -2) {
        out[0] = mv[0][0];
        out[1] = mv[0][1];
    } else if (n == 1) {
        int i = ref[0] == r ? 0 : ref[1] == r ? 1 : 2;

        out[0] = mv[i][0];
        out[1] = mv[i][1];
    } else {
        out[0] = median3(mv[0][0], mv[1][0], mv[2][0]);
        out[1] = median3(mv[0][1], mv[1][1], mv[2][1]);
    }
}

/*
 * 8.4.1.3: shape 1 is a 16x8 partition, 2 an 8x16 one (directional
 * prediction first), 0 anything else.
 */
static void mv_pred(RgVeH264Dec *d, int list, int r, int x4, int y4, int w4,
                    int shape, int16_t out[2])
{
    int ref[3], i = -1;
    int16_t mv[3][2];

    nb3(d, list, x4, y4, w4, ref, mv);
    if (shape == 1) {
        i = y4 == 0 ? 1 : 0;
    } else if (shape == 2) {
        i = x4 == 0 ? 0 : 2;
    }
    if (i >= 0 && ref[i] == r) {
        out[0] = mv[i][0];
        out[1] = mv[i][1];
        return;
    }
    mv_median(ref, mv, r, out);
}

static void set_mv(RgVeH264Mb *m, int list, int x4, int y4, int w4, int h4,
                   const int16_t mv[2], int mvdx, int mvdy)
{
    int x, y;

    for (y = y4; y < y4 + h4; y++) {
        for (x = x4; x < x4 + w4; x++) {
            m->mv[list][y * 4 + x][0] = mv[0];
            m->mv[list][y * 4 + x][1] = mv[1];
            m->mvd[list][y * 4 + x][0] = MIN(abs(mvdx), 255);
            m->mvd[list][y * 4 + x][1] = MIN(abs(mvdy), 255);
        }
    }
}

/* 8.4.1.1 P_Skip */
static void pskip_pred(RgVeH264Dec *d)
{
    RgVeH264Mb *m = d->m;
    int ref[3];
    int16_t mv[3][2], out[2] = { 0, 0 };

    nb3(d, 0, 0, 0, 4, ref, mv);
    if (ref[0] != -2 && ref[1] != -2 &&
        !(ref[0] == 0 && mv[0][0] == 0 && mv[0][1] == 0) &&
        !(ref[1] == 0 && mv[1][0] == 0 && mv[1][1] == 0)) {
        mv_median(ref, mv, 0, out);
    }
    memset(m->ref[0], 0, 4);
    set_mv(m, 0, 0, 0, 4, 4, out, 0, 0);
}

/*
 * The model's own co-located data, one word per stored block:
 *   13:0 mvCol[0], 25:14 mvCol[1], 30:26 the frame-list index of the
 *   picture the vector refers to (31: intra, no vector), 31 refIdxCol == 0.
 * The hardware's layout of these buffers is not known and not imitated;
 * only this model reads them back.
 */
#define COL_INTRA       31u

static uint32_t col_word(const RgVeH264Mb *m, int idx)
{
    int b8 = B8(idx), list = m->ref[0][b8] >= 0 ? 0 : 1;

    if (m->ref[list][b8] < 0) {
        return COL_INTRA << 26;
    }
    return ((uint32_t)m->mv[list][idx][0] & 0x3fff) |
           (((uint32_t)m->mv[list][idx][1] & 0xfff) << 14) |
           (((uint32_t)m->refpic[list][b8] & 31) << 26) |
           (m->ref[list][b8] == 0 ? 1u << 31 : 0);
}

static void col_store(RgVeH264Dec *d)
{
    static const uint8_t corner[4] = { 0, 3, 12, 15 };  /* 8.4.1.2.1 */
    RgVeH264Slice *s = d->s;
    uint32_t *col = s->frame[s->cur].col_data;
    int n = RG_VE_H264_COL_WORDS(s->direct_8x8_inference), i;

    if (!col) {
        return;
    }
    col += (size_t)(d->mby * d->c->mbw + d->mbx) * n;
    for (i = 0; i < n; i++) {
        col[i] = col_word(d->m, n == 4 ? corner[i] : i);
    }
}

static int frame_poc(const RgVeH264Frame *f)
{
    return MIN(f->poc[0], f->poc[1]);   /* 8.2.1 PicOrderCnt() of a frame */
}

/* 8.4.1.2.3: DistScaleFactor for POC distances tb and td (td != 0) */
static int dist_scale(int tb, int td)
{
    int tx = (16384 + abs(td / 2)) / td;

    return rg_clip3(-1024, 1023, (tb * tx + 32) >> 6);
}

/*
 * 8.4.1.2: B_Skip, B_Direct_16x16 and B_Direct_8x8 for the 8x8 blocks in
 * mask. Spatial: 8.4.1.2.2; temporal: 8.4.1.2.3.
 */
static void direct_pred(RgVeH264Dec *d, unsigned mask)
{
    RgVeH264Slice *s = d->s;
    RgVeH264Mb *m = d->m;
    const RgVeH264Frame *f1 = &s->frame[s->ref_list[1][0]];
    int words = RG_VE_H264_COL_WORDS(s->direct_8x8_inference);
    const uint32_t *col;
    int ref[2] = { -1, -1 }, b8, i, l;
    int16_t mvp[2][2] = { { 0, 0 }, { 0, 0 } };
    bool zero = false;

    if (!f1->col_data) {
        rg_ve_h264_fail(d, "no co-located data for the first entry of "
                        "list 1");
        return;
    }
    col = f1->col_data + (size_t)(d->mby * d->c->mbw + d->mbx) * words;

    if (s->direct_spatial_mv_pred) {
        for (l = 0; l < 2; l++) {
            int r3[3];
            int16_t mv3[3][2];

            nb3(d, l, 0, 0, 4, r3, mv3);
            /* MinPositive(refIdxLXA, MinPositive(refIdxLXB, refIdxLXC)) */
            for (i = 0; i < 3; i++) {
                if (r3[i] >= 0 && (ref[l] < 0 || r3[i] < ref[l])) {
                    ref[l] = r3[i];
                }
            }
            if (ref[l] >= 0) {
                mv_median(r3, mv3, ref[l], mvp[l]);
            }
        }
        if (ref[0] < 0 && ref[1] < 0) {
            ref[0] = ref[1] = 0;        /* directZeroPredictionFlag */
            zero = true;
        }
    }
    for (b8 = 0; b8 < 4; b8++) {
        if (!(mask & (1 << b8))) {
            continue;
        }
        m->direct8 |= 1 << b8;
        s->tools[s->direct_spatial_mv_pred ? RG_VE_H264_TOOL_DIRECT_SPATIAL :
                 RG_VE_H264_TOOL_DIRECT_TEMPORAL]++;
        for (i = 0; i < 4; i++) {
            int x4 = (b8 & 1) * 2 + (i & 1), y4 = (b8 >> 1) * 2 + (i >> 1);
            uint32_t cw = col[words == 4 ? b8 : y4 * 4 + x4];
            int cx = sext(cw, 14), cy = sext(cw >> 14, 12);
            int16_t mv[2][2] = { { 0, 0 }, { 0, 0 } };

            if (s->direct_spatial_mv_pred) {
                /* colZeroFlag; every reference counts as short-term */
                bool col_zero = (cw >> 31) && cx >= -1 && cx <= 1 &&
                                cy >= -1 && cy <= 1;

                for (l = 0; l < 2; l++) {
                    if (ref[l] >= 0 && !zero && !(ref[l] == 0 && col_zero)) {
                        mv[l][0] = mvp[l][0];
                        mv[l][1] = mvp[l][1];
                    }
                    m->ref[l][b8] = ref[l];
                }
            } else {
                unsigned pos = (cw >> 26) & 31;
                int r0 = 0, tb, td;

                if (pos == COL_INTRA) {
                    cx = cy = 0;
                } else {
                    for (r0 = 0; r0 < s->num_ref[0]; r0++) {
                        if (s->ref_list[0][r0] == pos) {
                            break;
                        }
                    }
                    if (r0 == s->num_ref[0]) {
                        rg_ve_h264_fail(d, "temporal direct: the co-located "
                                        "block's reference is not in list 0");
                        return;
                    }
                }
                tb = rg_clip3(-128, 127, frame_poc(&s->frame[s->cur]) -
                              frame_poc(&s->frame[s->ref_list[0][r0]]));
                td = rg_clip3(-128, 127, frame_poc(f1) -
                              frame_poc(&s->frame[s->ref_list[0][r0]]));
                if (td == 0) {
                    mv[0][0] = cx;
                    mv[0][1] = cy;
                } else {
                    int dsf = dist_scale(tb, td);

                    mv[0][0] = (dsf * cx + 128) >> 8;
                    mv[0][1] = (dsf * cy + 128) >> 8;
                    mv[1][0] = mv[0][0] - cx;
                    mv[1][1] = mv[0][1] - cy;
                }
                m->ref[0][b8] = r0;
                m->ref[1][b8] = 0;
            }
            set_mv(m, 0, x4, y4, 1, 1, mv[0], 0, 0);
            set_mv(m, 1, x4, y4, 1, 1, mv[1], 0, 0);
        }
    }
}

/* ------------------------------------------------------------------------ */
/* Syntax elements of the macroblock layer, CAVLC or CABAC                  */
/* ------------------------------------------------------------------------ */

/* Table 9-4, chroma_format_idc 1 or 2: coded_block_pattern by codeNum */
static const uint8_t cbp_intra[48] = {
    47, 31, 15, 0, 23, 27, 29, 30, 7, 11, 13, 14, 39, 43, 45, 46,
    16, 3, 5, 10, 12, 19, 21, 26, 28, 35, 37, 42, 44, 1, 2, 4,
    8, 17, 18, 20, 24, 6, 9, 22, 25, 32, 33, 34, 36, 40, 38, 41
};

static const uint8_t cbp_inter[48] = {
    0, 16, 1, 2, 4, 8, 32, 3, 5, 10, 12, 15, 47, 7, 11, 13,
    14, 6, 9, 31, 35, 37, 42, 44, 33, 34, 36, 40, 39, 43, 45, 46,
    17, 18, 20, 24, 19, 21, 26, 28, 23, 27, 29, 30, 22, 25, 38, 41
};

/* I macroblock types 0 to 25 (Table 7-11); 9.3.2.5 binarisation */
static int cabac_intra_type(RgVeH264Dec *d, int base, bool islice)
{
    int t;

    if (islice) {
        int inc = (d->mA && !(d->mA->flags & MBF_INXN)) +
                  (d->mB && !(d->mB->flags & MBF_INXN));

        if (!cabac_bin(d, base + inc)) {
            return 0;
        }
        base += 2;
    } else if (!cabac_bin(d, base)) {
        return 0;
    }
    if (cabac_term(d)) {
        return 25;
    }
    t = 1 + 12 * cabac_bin(d, base + 1);
    if (cabac_bin(d, base + 2)) {
        t += 4 + 4 * cabac_bin(d, base + 2 + islice);
    }
    t += 2 * cabac_bin(d, base + 3 + islice);
    t += cabac_bin(d, base + 3 + 2 * islice);
    return t;
}

/*
 * mb_type: the result is the inter type of the slice type's table
 * (Tables 7-13, 7-14), or 100 + the I type.
 */
static int read_mb_type(RgVeH264Dec *d)
{
    RgVeH264Slice *s = d->s;
    int inter = s->slice_type == RG_VE_H264_SLICE_P ? 5 :
                s->slice_type == RG_VE_H264_SLICE_B ? 23 : 0;
    int t;

    if (!s->cabac) {
        t = get_ue(d);
        if (t > inter + 25) {
            rg_ve_h264_fail(d, "mb_type out of range");
            return 100;
        }
        return t < inter ? t : 100 + t - inter;
    }
    if (s->slice_type == RG_VE_H264_SLICE_I) {
        return 100 + cabac_intra_type(d, 3, true);
    }
    if (s->slice_type == RG_VE_H264_SLICE_P) {
        if (cabac_bin(d, 14)) {
            return 100 + cabac_intra_type(d, 17, false);
        }
        if (!cabac_bin(d, 15)) {
            return 3 * cabac_bin(d, 16);
        }
        return 2 - cabac_bin(d, 17);
    }
    t = (d->mA && !(d->mA->flags & MBF_DIRECT)) +
        (d->mB && !(d->mB->flags & MBF_DIRECT));
    if (!cabac_bin(d, 27 + t)) {
        return 0;
    }
    if (!cabac_bin(d, 27 + 3)) {
        return 1 + cabac_bin(d, 27 + 5);
    }
    t = cabac_bin(d, 27 + 4) << 3;
    t |= cabac_bin(d, 27 + 5) << 2;
    t |= cabac_bin(d, 27 + 5) << 1;
    t |= cabac_bin(d, 27 + 5);
    if (t < 8) {
        return t + 3;
    } else if (t == 13) {
        return 100 + cabac_intra_type(d, 32, false);
    } else if (t == 14) {
        return 11;
    } else if (t == 15) {
        return 22;
    }
    t = (t << 1) | cabac_bin(d, 27 + 5);
    return t - 4;
}

/* sub_mb_type (Tables 7-17, 7-18) */
static int read_sub_type(RgVeH264Dec *d)
{
    int t;

    if (!d->s->cabac) {
        t = get_ue(d);
        if (t > (d->s->slice_type == RG_VE_H264_SLICE_B ? 12 : 3)) {
            rg_ve_h264_fail(d, "sub_mb_type out of range");
            return 0;
        }
        return t;
    }
    if (d->s->slice_type == RG_VE_H264_SLICE_P) {
        if (cabac_bin(d, 21)) {
            return 0;
        }
        if (!cabac_bin(d, 22)) {
            return 1;
        }
        return cabac_bin(d, 23) ? 2 : 3;
    }
    if (!cabac_bin(d, 36)) {
        return 0;
    }
    if (!cabac_bin(d, 37)) {
        return 1 + cabac_bin(d, 39);
    }
    t = 3;
    if (cabac_bin(d, 38)) {
        if (cabac_bin(d, 39)) {
            return 11 + cabac_bin(d, 39);
        }
        t += 4;
    }
    t += 2 * cabac_bin(d, 39);
    t += cabac_bin(d, 39);
    return t;
}

/* ref_idx_lX for the partition whose first block is (x4, y4) */
static int read_ref(RgVeH264Dec *d, int list, int x4, int y4)
{
    int n = d->s->num_ref[list], ref = 0, inc = 0, idx, i;

    if (n == 1) {
        return 0;
    }
    if (!d->s->cabac) {
        /* te(v), 9.1.1: one inverted bit when the range is 0..1 */
        ref = n == 2 ? !get_bit(d) : (int)get_ue(d);
    } else {
        /* 9.3.3.1.1.6 */
        for (i = 0; i < 2; i++) {
            RgVeH264Mb *m = nb_blk(d, x4 - (i == 0), y4 - (i == 1), &idx);

            if (m && !(m->direct8 & (1 << B8(idx))) &&
                m->ref[list][B8(idx)] > 0) {
                inc += 1 + i;
            }
        }
        while (cabac_bin(d, 54 + inc)) {
            inc = (inc >> 2) + 4;
            if (++ref >= 32) {
                break;
            }
        }
    }
    if (ref >= n) {
        rg_ve_h264_fail(d, "ref_idx beyond the active reference count");
        return 0;
    }
    return ref;
}

/* mvd_lX[compIdx] (9.3.2.3 UEG3 with uCoff 9, 9.3.3.1.1.7) */
static int read_mvd(RgVeH264Dec *d, int list, int x4, int y4, int comp)
{
    int base = comp ? 47 : 40, sum = 0, idx, v, i;

    if (!d->s->cabac) {
        return get_se(d);
    }
    for (i = 0; i < 2; i++) {
        RgVeH264Mb *m = nb_blk(d, x4 - (i == 0), y4 - (i == 1), &idx);

        sum += m ? m->mvd[list][idx][comp] : 0;
    }
    if (!cabac_bin(d, base + (sum < 3 ? 0 : sum > 32 ? 2 : 1))) {
        return 0;
    }
    v = 1;
    base += 3;
    while (v < 9 && cabac_bin(d, base)) {
        if (v < 4) {
            base++;
        }
        v++;
    }
    if (v >= 9) {
        int k = 3;

        while (cabac_bypass(d)) {
            v += 1 << k;
            if (++k > 20 || d->error) {
                rg_ve_h264_fail(d, "mvd too large");
                return 0;
            }
        }
        while (k--) {
            v += cabac_bypass(d) << k;
        }
    }
    return cabac_bypass(d) ? -v : v;
}

/* coded_block_pattern (9.3.2.6, 9.3.3.1.1.4) */
static int read_cbp(RgVeH264Dec *d, bool intra)
{
    RgVeH264Mb *a = d->mA, *b = d->mB;
    int cbp = 0, b8, inc;

    if (!d->s->cabac) {
        unsigned k = get_ue(d);

        if (k > 47) {
            rg_ve_h264_fail(d, "coded_block_pattern out of range");
            return 0;
        }
        return intra ? cbp_intra[k] : cbp_inter[k];
    }
    for (b8 = 0; b8 < 4; b8++) {
        int ca, cb;

        if (b8 & 1) {
            ca = !(cbp & (1 << (b8 - 1)));
        } else {
            ca = a && !(a->cbp & (1 << (b8 + 1)));
        }
        if (b8 & 2) {
            cb = !(cbp & (1 << (b8 - 2)));
        } else {
            cb = b && !(b->cbp & (1 << (b8 + 2)));
        }
        cbp |= cabac_bin(d, 73 + ca + 2 * cb) << b8;
    }
    inc = (a && (a->cbp >> 4)) + 2 * (b && (b->cbp >> 4));
    if (cabac_bin(d, 77 + inc)) {
        inc = (a && (a->cbp >> 4) == 2) + 2 * (b && (b->cbp >> 4) == 2);
        cbp |= cabac_bin(d, 77 + 4 + inc) ? 0x20 : 0x10;
    }
    return cbp;
}

/* mb_qp_delta (9.3.2.7, 9.3.3.1.1.5) and the new QPY (7.4.5) */
static void read_qp_delta(RgVeH264Dec *d)
{
    int dqp;

    if (!d->s->cabac) {
        dqp = get_se(d);
    } else {
        int ctx = d->prev_dqp ? 1 : 0, v = 0;

        while (cabac_bin(d, 60 + ctx)) {
            ctx = 2 + (ctx >> 1);
            if (++v > 104) {
                break;
            }
        }
        dqp = (v & 1) ? (v + 1) >> 1 : -((v + 1) >> 1);
    }
    if (dqp < -26 || dqp > 25) {
        rg_ve_h264_fail(d, "mb_qp_delta out of range");
        return;
    }
    d->prev_dqp = dqp != 0;
    d->qp = (d->qp + dqp + 52) % 52;
    d->m->qp = d->qp;
}

static bool read_t8(RgVeH264Dec *d)
{
    if (!d->s->cabac) {
        return get_bit(d);
    }
    return cabac_bin(d, 399 + (d->mA && (d->mA->flags & MBF_T8)) +
                     (d->mB && (d->mB->flags & MBF_T8)));
}

/* Intra4x4PredMode / Intra8x8PredMode of a neighbour; -1: 8.3.1.1 "DC" */
static int nb_ipm(RgVeH264Dec *d, int x4, int y4)
{
    int idx;
    RgVeH264Mb *m = nb_blk(d, x4, y4, &idx);

    if (!m || (d->s->constrained_intra_pred && !(m->flags & MBF_INTRA))) {
        return -1;
    }
    return (m->flags & MBF_INXN) ? m->ipm[idx] : 2;
}

/* 7.3.5.1 mb_pred() for I_NxN, 8.3.1.1 and 8.3.2.1 */
static void read_intra_modes(RgVeH264Dec *d, bool t8)
{
    RgVeH264Mb *m = d->m;
    int n = t8 ? 4 : 16, i;

    for (i = 0; i < n && !d->error; i++) {
        int blk = t8 ? (i >> 1) * 8 + (i & 1) * 2 : blk_raster[i];
        int x4 = blk & 3, y4 = blk >> 2;
        int a = nb_ipm(d, x4 - 1, y4), b = nb_ipm(d, x4, y4 - 1);
        int pred = (a < 0 || b < 0) ? 2 : MIN(a, b), mode;

        if (d->s->cabac ? cabac_bin(d, 68) : get_bit(d)) {
            mode = pred;
        } else {
            if (d->s->cabac) {
                mode = cabac_bin(d, 69);
                mode |= cabac_bin(d, 69) << 1;
                mode |= cabac_bin(d, 69) << 2;
            } else {
                mode = get_bits(d, 3);
            }
            mode += mode >= pred;
        }
        m->ipm[blk] = mode;
        if (t8) {
            m->ipm[blk + 1] = m->ipm[blk + 4] = m->ipm[blk + 5] = mode;
        }
    }
}

static int read_chroma_mode(RgVeH264Dec *d)
{
    unsigned v;

    if (!d->s->cabac) {
        v = get_ue(d);
        if (v > 3) {
            rg_ve_h264_fail(d, "intra_chroma_pred_mode out of range");
            return 0;
        }
        return v;
    }
    /* 9.3.3.1.1.8 */
    v = (d->mA && d->mA->chroma_mode) + (d->mB && d->mB->chroma_mode);
    if (!cabac_bin(d, 64 + v)) {
        return 0;
    }
    if (!cabac_bin(d, 64 + 3)) {
        return 1;
    }
    return 2 + cabac_bin(d, 64 + 3);
}

/* ------------------------------------------------------------------------ */
/* Macroblock layer (7.3.5)                                                 */
/* ------------------------------------------------------------------------ */

/* 7.3.5.3 residual() */
static void read_residual(RgVeH264Dec *d)
{
    RgVeH264Mb *m = d->m;
    int32_t lev[64];
    int b8, i, k, c;

    if (m->flags & MBF_I16) {
        resid_block(d, 0, 0, 16, lev);
        for (k = 0; k < 16; k++) {
            d->dc[zigzag4[k]] = lev[k];
        }
    }
    for (b8 = 0; b8 < 4; b8++) {
        if (!(m->cbp & (1 << b8))) {
            continue;
        }
        if ((m->flags & MBF_T8) && d->s->cabac) {
            int n = resid_cabac(d, 5, 0, 64, lev);

            for (k = 0; k < 64; k++) {
                d->luma8[b8][zigzag8[k]] = lev[k];
            }
            for (i = 0; i < 4; i++) {
                m->nnz[(b8 >> 1) * 8 + (b8 & 1) * 2 + (i >> 1) * 4 + (i & 1)] =
                    n;
            }
            if (n) {
                m->nz_luma |= 0x33 << ((b8 >> 1) * 8 + (b8 & 1) * 2);
            }
            continue;
        }
        for (i = 0; i < 4; i++) {
            int blk = (b8 >> 1) * 8 + (b8 & 1) * 2 + (i >> 1) * 4 + (i & 1);
            int n;

            if (m->flags & MBF_I16) {
                n = resid_block(d, 1, blk, 15, lev);
                for (k = 0; k < 15; k++) {
                    d->luma[blk][zigzag4[k + 1]] = lev[k];
                }
            } else {
                n = resid_block(d, 2, blk, 16, lev);
                if (m->flags & MBF_T8) {
                    /* 7.3.5.3.1: CAVLC splits an 8x8 block in four */
                    for (k = 0; k < 16; k++) {
                        d->luma8[b8][zigzag8[4 * k + i]] = lev[k];
                    }
                    if (n) {
                        m->nz_luma |= 0x33 << ((b8 >> 1) * 8 + (b8 & 1) * 2);
                    }
                } else {
                    for (k = 0; k < 16; k++) {
                        d->luma[blk][zigzag4[k]] = lev[k];
                    }
                }
            }
            if (n) {
                m->nz_luma |= 1 << blk;
            }
        }
    }
    if (m->cbp & 0x30) {
        for (c = 0; c < 2; c++) {
            resid_block(d, 3, c, 4, lev);
            for (k = 0; k < 4; k++) {
                d->cdc[c][k] = lev[k];  /* 8.5.11.1: c = [0 1; 2 3] */
            }
        }
    }
    if (m->cbp & 0x20) {
        for (c = 0; c < 2; c++) {
            for (i = 0; i < 4; i++) {
                resid_block(d, 4, c * 4 + i, 15, lev);
                for (k = 0; k < 15; k++) {
                    d->cac[c][i][zigzag4[k + 1]] = lev[k];
                }
            }
        }
    }
}

/* 7.3.5 I_PCM: pcm_alignment_zero_bit, 384 samples; 9.3.1.2 afterwards */
static void read_pcm(RgVeH264Dec *d)
{
    RgVeH264Ctx *c = d->c;
    RgVeH264Mb *m = d->m;
    int x, y, p;

    d->pos = (d->pos + 7) & ~(size_t)7;
    for (p = 0; p < 3; p++) {
        int n = p ? 8 : 16, stride = c->mbw * n;
        uint8_t *dst = c->plane[p] + (size_t)d->mby * n * stride + d->mbx * n;

        for (y = 0; y < n; y++) {
            for (x = 0; x < n; x++) {
                dst[y * stride + x] = get_bits(d, 8);
            }
        }
    }
    m->flags = MBF_INTRA | MBF_PCM;
    m->qp = 0;
    m->cbp = 0x2f;
    m->dc_cbf = 7;
    m->nz_luma = 0xffff;
    memset(m->nnz, 16, sizeof(m->nnz));
    d->prev_dqp = false;
    if (d->s->cabac) {
        cabac_start(d);
    }
}

static void read_intra_mb(RgVeH264Dec *d, int type)
{
    RgVeH264Slice *s = d->s;
    RgVeH264Mb *m = d->m;

    if (type == 25) {
        s->mbs[RG_VE_H264_MB_PCM]++;
        read_pcm(d);
        return;
    }
    s->mbs[RG_VE_H264_MB_I]++;
    m->flags = MBF_INTRA;
    if (type == 0) {
        m->flags |= MBF_INXN;
        if (s->transform_8x8_mode && read_t8(d)) {
            m->flags |= MBF_T8;
        }
        read_intra_modes(d, m->flags & MBF_T8);
    } else {
        /* Table 7-11: prediction mode, chroma and luma pattern */
        m->flags |= MBF_I16;
        d->i16_mode = (type - 1) & 3;
        m->cbp = ((((type - 1) >> 2) % 3) << 4) | (type >= 13 ? 15 : 0);
    }
    m->chroma_mode = read_chroma_mode(d);
    if (type == 0) {
        m->cbp = read_cbp(d, true);
    }
    if (m->cbp || type != 0) {
        read_qp_delta(d);
        read_residual(d);
    } else {
        d->prev_dqp = false;
    }
    if (!d->error) {
        rg_ve_h264_recon_intra(d);
    }
}

/* Table 7-14: prediction of the two partitions of B types 4 to 21 */
static const uint8_t b_part_pred[9][2] = {
    { 1, 1 }, { 2, 2 }, { 1, 2 }, { 2, 1 }, { 1, 3 }, { 2, 3 },
    { 3, 1 }, { 3, 2 }, { 3, 3 }
};

/* Table 7-18: prediction and shape of B sub-macroblock types 1 to 12 */
static const uint8_t b_sub_pred[13] = { 0, 1, 2, 3, 1, 1, 2, 2, 3, 3, 1, 2, 3 };
static const uint8_t b_sub_shape[13] = {
    0, 0, 0, 0, 1, 2, 1, 2, 1, 2, 3, 3, 3
};

static void read_inter_mb(RgVeH264Dec *d, int type)
{
    RgVeH264Slice *s = d->s;
    RgVeH264Mb *m = d->m;
    bool bslice = s->slice_type == RG_VE_H264_SLICE_B;
    bool no_sub8 = true;        /* noSubMbPartSizeLessThan8x8Flag */
    bool direct16 = bslice && type == 0;
    int shape, pred[4], sub_shape[4] = { 0, 0, 0, 0 };
    int l, p, b8;

    s->mbs[bslice ? RG_VE_H264_MB_B : RG_VE_H264_MB_P]++;
    /* shape: 0 16x16, 1 16x8, 2 8x16, 3 8x8; pred: 1 L0, 2 L1, 3 Bi */
    if (!bslice) {
        shape = type >= 3 ? 3 : type;
        pred[0] = pred[1] = pred[2] = pred[3] = 1;
    } else if (type == 0) {
        shape = 0;
        m->flags |= MBF_DIRECT;
    } else if (type <= 3) {
        shape = 0;
        pred[0] = type;
    } else if (type == 22) {
        shape = 3;
    } else {
        shape = 1 + (type & 1);
        pred[0] = b_part_pred[(type - 4) >> 1][0];
        pred[1] = b_part_pred[(type - 4) >> 1][1];
    }

    if (direct16) {
        direct_pred(d, 0xf);
        no_sub8 = s->direct_8x8_inference;
    } else if (shape == 3) {
        unsigned direct = 0;

        for (b8 = 0; b8 < 4; b8++) {
            int t = read_sub_type(d);

            if (!bslice) {
                sub_shape[b8] = t;
            } else if (t == 0) {
                direct |= 1 << b8;
                pred[b8] = 0;
                if (!s->direct_8x8_inference) {
                    no_sub8 = false;
                }
            } else {
                pred[b8] = b_sub_pred[t];
                sub_shape[b8] = b_sub_shape[t];
            }
            if (sub_shape[b8]) {
                no_sub8 = false;
            }
        }
        if (sub_shape[0] | sub_shape[1] | sub_shape[2] | sub_shape[3]) {
            s->tools[RG_VE_H264_TOOL_SUB8]++;
        }
        if (direct && !d->error) {
            direct_pred(d, direct);
        }
        for (l = 0; l < 2; l++) {
            for (b8 = 0; b8 < 4; b8++) {
                if (pred[b8] & (1 << l)) {
                    m->ref[l][b8] = (!bslice && type == 4) ? 0 :
                        read_ref(d, l, (b8 & 1) * 2, (b8 >> 1) * 2);
                }
            }
        }
        for (l = 0; l < 2; l++) {
            for (b8 = 0; b8 < 4 && !d->error; b8++) {
                int sh = sub_shape[b8], n = sh == 0 ? 1 : sh == 3 ? 4 : 2;
                int w4 = (sh == 0 || sh == 1) ? 2 : 1;
                int h4 = (sh == 0 || sh == 2) ? 2 : 1;

                if (!(pred[b8] & (1 << l))) {
                    continue;
                }
                for (p = 0; p < n; p++) {
                    int x4 = (b8 & 1) * 2, y4 = (b8 >> 1) * 2, dx, dy;
                    int16_t mv[2];

                    if (sh == 1) {
                        y4 += p;
                    } else if (sh == 2) {
                        x4 += p;
                    } else if (sh == 3) {
                        x4 += p & 1;
                        y4 += p >> 1;
                    }
                    mv_pred(d, l, m->ref[l][b8], x4, y4, w4, 0, mv);
                    dx = read_mvd(d, l, x4, y4, 0);
                    dy = read_mvd(d, l, x4, y4, 1);
                    mv[0] += dx;
                    mv[1] += dy;
                    set_mv(m, l, x4, y4, w4, h4, mv, dx, dy);
                }
            }
        }
    } else {
        int n = shape == 0 ? 1 : 2;
        int w4 = shape == 2 ? 2 : 4, h4 = shape == 1 ? 2 : 4;

        for (l = 0; l < 2; l++) {
            for (p = 0; p < n; p++) {
                int x4 = shape == 2 ? p * 2 : 0, y4 = shape == 1 ? p * 2 : 0;
                int r, x, y;

                if (!(pred[p] & (1 << l))) {
                    continue;
                }
                r = read_ref(d, l, x4, y4);
                for (y = y4 / 2; y < (y4 + h4) / 2; y++) {
                    for (x = x4 / 2; x < (x4 + w4) / 2; x++) {
                        m->ref[l][y * 2 + x] = r;
                    }
                }
            }
        }
        for (l = 0; l < 2; l++) {
            for (p = 0; p < n && !d->error; p++) {
                int x4 = shape == 2 ? p * 2 : 0, y4 = shape == 1 ? p * 2 : 0;
                int dx, dy;
                int16_t mv[2];

                if (!(pred[p] & (1 << l))) {
                    continue;
                }
                mv_pred(d, l, m->ref[l][B8(y4 * 4 + x4)], x4, y4, w4, shape,
                        mv);
                dx = read_mvd(d, l, x4, y4, 0);
                dy = read_mvd(d, l, x4, y4, 1);
                mv[0] += dx;
                mv[1] += dy;
                set_mv(m, l, x4, y4, w4, h4, mv, dx, dy);
            }
        }
    }

    m->cbp = read_cbp(d, false);
    if ((m->cbp & 15) && s->transform_8x8_mode && no_sub8 && read_t8(d)) {
        m->flags |= MBF_T8;
    }
    if (m->cbp) {
        read_qp_delta(d);
        read_residual(d);
    } else {
        d->prev_dqp = false;
    }
}

/* One macroblock: 7.3.4 (skipped) or 7.3.5, then its samples. */
static void decode_mb(RgVeH264Dec *d, int addr, bool skip)
{
    RgVeH264Slice *s = d->s;
    RgVeH264Ctx *c = d->c;
    RgVeH264Mb *m = &c->mb[addr];
    bool bslice = s->slice_type == RG_VE_H264_SLICE_B;
    int type, l, b8;

    d->mbx = addr % c->mbw;
    d->mby = addr / c->mbw;
    d->m = m;
    memset(m, 0, sizeof(*m));
    memset(m->ref, -1, sizeof(m->ref));
    memset(m->refpic, -1, sizeof(m->refpic));
    memset(m->ipm, 2, sizeof(m->ipm));
    m->slice = c->slice_num;
    m->qp = d->qp;
    m->dbk_idc = s->disable_deblocking_filter_idc;
    m->dbk_a = s->alpha_c0_offset_div2 * 2;
    m->dbk_b = s->beta_offset_div2 * 2;
    m->cqp_off[0] = s->chroma_qp_offset[0];
    m->cqp_off[1] = s->chroma_qp_offset[1];
    d->mA = mb_at(d, d->mbx - 1, d->mby);
    d->mB = mb_at(d, d->mbx, d->mby - 1);
    d->mC = mb_at(d, d->mbx + 1, d->mby - 1);
    d->mD = mb_at(d, d->mbx - 1, d->mby - 1);
    memset(d->dc, 0, sizeof(d->dc));
    memset(d->luma, 0, sizeof(d->luma));
    memset(d->luma8, 0, sizeof(d->luma8));
    memset(d->cdc, 0, sizeof(d->cdc));
    memset(d->cac, 0, sizeof(d->cac));

    if (skip) {
        s->mbs[RG_VE_H264_MB_SKIP]++;
        m->flags = MBF_SKIP;
        d->prev_dqp = false;
        if (bslice) {
            m->flags |= MBF_DIRECT;
            direct_pred(d, 0xf);
        } else {
            pskip_pred(d);
        }
    } else {
        type = read_mb_type(d);
        if (type >= 100) {
            read_intra_mb(d, type - 100);
        } else {
            read_inter_mb(d, type);
        }
    }
    if (d->error) {
        return;
    }
    if (!(m->flags & MBF_INTRA)) {
        for (l = 0; l < 2; l++) {
            for (b8 = 0; b8 < 4; b8++) {
                if (m->ref[l][b8] >= s->num_ref[l]) {
                    rg_ve_h264_fail(d, "reference index beyond the list");
                    return;
                }
                if (m->ref[l][b8] >= 0) {
                    m->refpic[l][b8] = s->ref_list[l][m->ref[l][b8]];
                }
                if (m->ref[l][b8] > 0) {
                    s->tools[RG_VE_H264_TOOL_REF_GT0]++;
                }
            }
        }
        rg_ve_h264_recon_inter(d);
    }
    col_store(d);
}

/* ------------------------------------------------------------------------ */
/* Slice                                                                    */
/* ------------------------------------------------------------------------ */

RgVeH264Ctx *rg_ve_h264_new(void)
{
    return g_new0(RgVeH264Ctx, 1);
}

void rg_ve_h264_free(RgVeH264Ctx *c)
{
    if (c) {
        g_free(c->mb);
        g_free(c->plane[0]);
        g_free(c->plane[1]);
        g_free(c->plane[2]);
        g_free(c);
    }
}

uint8_t *const *rg_ve_h264_picture(RgVeH264Ctx *c)
{
    return c->plane;
}

/* 8.4.2.3.1: implicit weights for every pair of references */
static void implicit_weights(RgVeH264Dec *d)
{
    RgVeH264Slice *s = d->s;
    int cur = frame_poc(&s->frame[s->cur]), i, j;

    for (i = 0; i < s->num_ref[0]; i++) {
        for (j = 0; j < s->num_ref[1]; j++) {
            int poc0 = frame_poc(&s->frame[s->ref_list[0][i]]);
            int poc1 = frame_poc(&s->frame[s->ref_list[1][j]]);
            int tb = rg_clip3(-128, 127, cur - poc0);
            int td = rg_clip3(-128, 127, poc1 - poc0);
            int w1 = 32;

            if (td != 0) {
                int dsf = dist_scale(tb, td) >> 2;

                if (dsf >= -64 && dsf <= 128) {
                    w1 = dsf;
                }
            }
            d->implicit_w1[i][j] = w1;
        }
    }
}

static const char *check_slice(RgVeH264Dec *d, bool *unsupported)
{
    RgVeH264Slice *s = d->s;
    int l, i;

    *unsupported = true;
    if (s->chroma_format_idc != 1) {
        return "unsupported: chroma_format_idc is not 1 (4:2:0)";
    }
    if (s->field_pic) {
        return "unsupported: field picture";
    }
    if (!s->frame_mbs_only) {
        return s->mbaff ? "unsupported: MBAFF frame" :
               "unsupported: frame picture of a stream with field coding";
    }
    if (s->slice_type > RG_VE_H264_SLICE_I) {
        return "unsupported: SP or SI slice";
    }
    *unsupported = false;
    if (s->first_mb_x >= s->mb_width || s->first_mb_y >= s->mb_height) {
        return "first macroblock outside the picture";
    }
    if (s->cur >= RG_VE_H264_NFRAMES) {
        return "output frame index outside the frame list";
    }
    if (s->qp > 51) {
        return "slice QP above 51";
    }
    for (l = 0; l < (s->slice_type == RG_VE_H264_SLICE_I ? 0 :
                     s->slice_type == RG_VE_H264_SLICE_P ? 1 : 2); l++) {
        for (i = 0; i < s->num_ref[l]; i++) {
            if (s->ref_list[l][i] >= RG_VE_H264_NFRAMES) {
                return "reference list entry outside the frame list";
            }
        }
    }
    return NULL;
}

int rg_ve_h264_decode_slice(RgVeH264Ctx *c, RgVeH264Slice *s)
{
    RgVeH264Dec *d;
    bool unsupported;
    size_t i, n, total;
    int addr, zeros, ret = RG_VE_H264_OK;

    s->error = NULL;
    s->num_mbs = 0;
    memset(s->mbs, 0, sizeof(s->mbs));
    memset(s->tools, 0, sizeof(s->tools));
    d = g_new0(RgVeH264Dec, 1);
    d->c = c;
    d->s = s;
    s->error = check_slice(d, &unsupported);
    if (s->error) {
        g_free(d);
        return unsupported ? RG_VE_H264_UNSUPPORTED : RG_VE_H264_ERROR;
    }

    /*
     * A new picture (VE_H264_SHS_FIRST_SLICE_IN_PIC, which the driver sets
     * from v4l2_m2m's new_frame) starts with nothing decoded. inferred:
     * a later slice arriving without a first one is treated the same way.
     */
    total = (size_t)s->mb_width * s->mb_height;
    if (s->first_slice_in_pic || !c->mb || c->mbw != s->mb_width ||
        c->mbh != s->mb_height) {
        if (c->mbw != s->mb_width || c->mbh != s->mb_height || !c->mb) {
            g_free(c->mb);
            g_free(c->plane[0]);
            g_free(c->plane[1]);
            g_free(c->plane[2]);
            c->mbw = s->mb_width;
            c->mbh = s->mb_height;
            c->mb = g_new0(RgVeH264Mb, total);
            c->plane[0] = g_malloc0(total * 256);
            c->plane[1] = g_malloc0(total * 64);
            c->plane[2] = g_malloc0(total * 64);
        }
        memset(c->mb, 0, total * sizeof(*c->mb));
        memset(c->plane[0], 0, total * 256);
        memset(c->plane[1], 128, total * 64);
        memset(c->plane[2], 128, total * 64);
        c->slice_num = 0;
    }
    if (++c->slice_num == 0) {
        rg_ve_h264_fail(d, "too many slices in one picture");
    }

    /* 7.4.1.1: drop emulation_prevention_three_byte, find the stop bit */
    d->rbsp = g_malloc(s->data_len + 1);
    for (i = 0, n = 0, zeros = 0; i < s->data_len; i++) {
        if (zeros >= 2 && s->data[i] == 3) {
            zeros = 0;
            continue;
        }
        zeros = s->data[i] ? 0 : zeros + 1;
        d->rbsp[n++] = s->data[i];
    }
    while (n && !d->rbsp[n - 1]) {
        n--;
    }
    d->nbits = n * 8;
    d->pos = s->header_bits;
    if (!n) {
        rg_ve_h264_fail(d, "no slice data");
    } else {
        d->stop = n * 8 - 1;
        while (!(d->rbsp[d->stop >> 3] & (0x80 >> (d->stop & 7)))) {
            d->stop--;
        }
        if (d->pos >= d->stop && !s->cabac) {
            rg_ve_h264_fail(d, "the slice header covers all the data");
        }
    }

    d->qp = s->qp;
    rg_ve_h264_init_scale(d);
    if (s->slice_type == RG_VE_H264_SLICE_B) {
        implicit_weights(d);
    }
    addr = s->first_mb_y * s->mb_width + s->first_mb_x;
    s->first_mb = addr;
    if (s->cabac && !d->error) {
        /* 7.3.4: cabac_alignment_one_bit */
        d->pos = (d->pos + 7) & ~(size_t)7;
        cabac_init_contexts(d);
        cabac_start(d);
        while (!d->error) {
            bool skip = false;

            if (addr >= (int)total) {
                rg_ve_h264_fail(d, "more macroblocks than the picture has");
                break;
            }
            if (s->slice_type != RG_VE_H264_SLICE_I) {
                /* 9.3.3.1.1.1 */
                RgVeH264Mb *a, *b;
                int inc;

                d->mbx = addr % c->mbw;
                d->mby = addr / c->mbw;
                a = mb_at(d, d->mbx - 1, d->mby);
                b = mb_at(d, d->mbx, d->mby - 1);
                inc = (a && !(a->flags & MBF_SKIP)) +
                      (b && !(b->flags & MBF_SKIP));
                skip = cabac_bin(d, (s->slice_type == RG_VE_H264_SLICE_P ?
                                     11 : 24) + inc);
            }
            decode_mb(d, addr++, skip);
            if (d->error || cabac_term(d)) {    /* end_of_slice_flag */
                break;
            }
        }
    } else {
        while (!d->error) {
            if (s->slice_type != RG_VE_H264_SLICE_I) {
                uint32_t run = get_ue(d);       /* mb_skip_run */

                if (run > total - addr) {
                    rg_ve_h264_fail(d, "mb_skip_run past the picture");
                    break;
                }
                while (run-- && !d->error) {
                    decode_mb(d, addr++, true);
                }
                if (d->error || d->pos >= d->stop) {    /* more_rbsp_data() */
                    break;
                }
            }
            if (addr >= (int)total) {
                rg_ve_h264_fail(d, "more macroblocks than the picture has");
                break;
            }
            decode_mb(d, addr++, false);
            if (d->pos >= d->stop) {
                break;
            }
        }
    }
    if (!d->error && d->pos > d->stop && !s->cabac) {
        rg_ve_h264_fail(d, "macroblock data runs past the stop bit");
    }
    if (d->error) {
        /* the macroblocks of a broken slice count as not decoded */
        for (i = s->first_mb; i < total; i++) {
            if (c->mb[i].slice == c->slice_num) {
                c->mb[i].slice = 0;
            }
        }
        s->error = d->error;
        ret = RG_VE_H264_ERROR;
    } else {
        s->num_mbs = addr - s->first_mb;
        /* 8.7: after the slice is complete, in macroblock order */
        for (i = s->first_mb; i < (size_t)addr; i++) {
            if (c->mb[i].dbk_idc != 1) {
                rg_ve_h264_deblock_mb(d, i % c->mbw, i / c->mbw);
            }
        }
    }
    g_free(d->rbsp);
    g_free(d);
    return ret;
}
