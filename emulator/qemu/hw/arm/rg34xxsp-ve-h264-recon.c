/*
 * Anbernic RG34XX-SP (Allwinner H700 / H616 family) machine:
 * H.264 slice decoder used by the video engine model: the samples.
 *
 * ITU-T H.264 clauses: intra prediction 8.3, inter prediction 8.4.2
 * (fractional sample interpolation 8.4.2.2, weighted prediction 8.4.2.3),
 * scaling and transforms 8.5 (specified exactly, in integers: every
 * conforming decoder gives the same samples), deblocking filter 8.7.
 * Tables 8-15 (QPc), 8-16 (alpha, beta) and 8-17 (tC0) and the normAdjust
 * values of 8.5.9 are the standard's; out/h264-tablecheck.py compares
 * them with an independent open implementation.
 *
 * Written for clarity, not speed: the interpolation works sample by
 * sample from the standard's formulas.
 *
 * Copyright (c) 2026 The ReduxOS project
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "rg34xxsp-ve-h264-int.h"

static const uint8_t blk_raster[16] = {
    0, 1, 4, 5, 2, 3, 6, 7, 8, 9, 12, 13, 10, 11, 14, 15
};

/* Table 8-15: QPc as a function of qPI, for qPI 30 to 51 */
static const uint8_t chroma_qp_tab[22] = {
    29, 30, 31, 32, 32, 33, 34, 34, 35, 35, 36, 36, 37, 37, 37, 38,
    38, 38, 39, 39, 39, 39
};

static int chroma_qp(int qp, int offset)
{
    int qpi = rg_clip3(0, 51, qp + offset);

    return qpi < 30 ? qpi : chroma_qp_tab[qpi - 30];
}

/* ------------------------------------------------------------------------ */
/* Scaling and transforms (8.5)                                             */
/* ------------------------------------------------------------------------ */

/* 8.5.9: normAdjust4x4 (matrix v), by position class */
static const uint8_t norm_adjust4[6][3] = {
    { 10, 16, 13 }, { 11, 18, 14 }, { 13, 20, 16 },
    { 14, 23, 18 }, { 16, 25, 20 }, { 18, 29, 23 }
};

/* 8.5.9: normAdjust8x8 */
static const uint8_t norm_adjust8[6][6] = {
    { 20, 18, 32, 19, 25, 24 }, { 22, 19, 35, 21, 28, 26 },
    { 26, 23, 42, 24, 33, 31 }, { 28, 25, 45, 26, 35, 33 },
    { 32, 28, 51, 30, 40, 38 }, { 36, 32, 58, 34, 46, 43 }
};

/*
 * LevelScale4x4 and LevelScale8x8. VE_H264_SHS_QP_SCALING_MATRIX_DEFAULT
 * is set by the driver when the PPS flag "scaling matrix present" is
 * clear; inferred: the engine then uses Flat_4x4_16 and Flat_8x8_16
 * (7.4.2.1.1), the only lists a stream without matrices may use.
 */
void rg_ve_h264_init_scale(RgVeH264Dec *d)
{
    RgVeH264Slice *s = d->s;
    int l, q, i, j;

    for (q = 0; q < 6; q++) {
        for (i = 0; i < 4; i++) {
            for (j = 0; j < 4; j++) {
                int cls = (!(i & 1) && !(j & 1)) ? 0 : ((i & 1) && (j & 1)) ?
                          1 : 2;

                for (l = 0; l < 6; l++) {
                    int w = s->scaling_default ? 16 : s->scaling4[l][i * 4 + j];

                    d->ls4[l][q][i * 4 + j] = w * norm_adjust4[q][cls];
                }
            }
        }
        for (i = 0; i < 8; i++) {
            for (j = 0; j < 8; j++) {
                int cls;

                if (!(i & 3) && !(j & 3)) {
                    cls = 0;
                } else if ((i & 1) && (j & 1)) {
                    cls = 1;
                } else if ((i & 3) == 2 && (j & 3) == 2) {
                    cls = 2;
                } else if ((!(i & 3) && (j & 1)) || ((i & 1) && !(j & 3))) {
                    cls = 3;
                } else if ((!(i & 3) && (j & 3) == 2) ||
                           ((i & 3) == 2 && !(j & 3))) {
                    cls = 4;
                } else {
                    cls = 5;
                }
                for (l = 0; l < 2; l++) {
                    int w = s->scaling_default ? 16 : s->scaling8[l][i * 8 + j];

                    d->ls8[l][q][i * 8 + j] = w * norm_adjust8[q][cls];
                }
            }
        }
    }
}

/*
 * A scaled coefficient. 8.5.12.1 and 8.5.13.1 require of a bitstream that
 * none leaves the range -2^15 .. 2^15 - 1 (8 bit video); one that does is
 * an error here, which also keeps the transforms inside 32 bits.
 */
static int32_t coef_range(RgVeH264Dec *d, int64_t v)
{
    if (v < -32768 || v > 32767) {
        rg_ve_h264_fail(d, "scaled transform coefficient out of range");
        return 0;
    }
    return v;
}

/* 8.5.12.1: scaling of a 4x4 block; first: 1 keeps element 0 (a DC) */
static bool scale4(RgVeH264Dec *d, const int32_t *lev, const int32_t *ls,
                   int qp, int first, int32_t *out)
{
    bool any = first && out[0];
    int i, sh = qp / 6;

    for (i = first; i < 16; i++) {
        int64_t v = (int64_t)lev[i] * ls[i];

        if (!lev[i]) {
            out[i] = 0;
        } else if (qp >= 24) {
            out[i] = coef_range(d, v * (1 << (sh - 4)));
            any = true;
        } else {
            out[i] = coef_range(d, (v + (1 << (3 - sh))) >> (4 - sh));
            any = true;
        }
    }
    return any && !d->error;
}

/*
 * 8.5.12.2 and 8.5.13.2 also require that no intermediate value of the
 * inverse transforms leaves -2^15 .. 2^15 - 1. Streams that break this
 * exist (an encoder does not check it), and decoders then differ: one
 * with 16 bit arithmetic wraps, this one computes in 32 bits and so gives
 * the mathematical result. What the hardware does is not known. Such a
 * block is not an error here; it is counted (RG_VE_H264_TOOL_T_WIDE) so
 * that a difference from another decoder can be explained.
 */
static inline void wide_check(int v, bool *wide)
{
    if (v < -32768 || v > 32767) {
        *wide = true;
    }
}

/* 8.5.12.2: 4x4 inverse transform, rows then columns, added to the picture */
static void idct4_add(RgVeH264Dec *d, uint8_t *dst, int stride,
                      const int32_t *in)
{
    int32_t t[16];
    bool wide = false;
    int i;

    for (i = 0; i < 4; i++) {
        const int32_t *r = in + i * 4;
        int e0 = r[0] + r[2], e1 = r[0] - r[2];
        int e2 = (r[1] >> 1) - r[3], e3 = r[1] + (r[3] >> 1);

        t[i * 4 + 0] = e0 + e3;
        t[i * 4 + 1] = e1 + e2;
        t[i * 4 + 2] = e1 - e2;
        t[i * 4 + 3] = e0 - e3;
        wide_check(e0, &wide);
        wide_check(e1, &wide);
        wide_check(e2, &wide);
        wide_check(e3, &wide);
    }
    for (i = 0; i < 16; i++) {
        wide_check(t[i], &wide);
    }
    for (i = 0; i < 4; i++) {
        int g0 = t[i] + t[8 + i], g1 = t[i] - t[8 + i];
        int g2 = (t[4 + i] >> 1) - t[12 + i], g3 = t[4 + i] + (t[12 + i] >> 1);

        dst[i] = rg_clip1(dst[i] + ((g0 + g3 + 32) >> 6));
        dst[stride + i] = rg_clip1(dst[stride + i] + ((g1 + g2 + 32) >> 6));
        dst[2 * stride + i] = rg_clip1(dst[2 * stride + i] +
                                       ((g1 - g2 + 32) >> 6));
        dst[3 * stride + i] = rg_clip1(dst[3 * stride + i] +
                                       ((g0 - g3 + 32) >> 6));
        wide_check(g0, &wide);
        wide_check(g1, &wide);
        wide_check(g2, &wide);
        wide_check(g3, &wide);
        wide_check(g0 + g3, &wide);
        wide_check(g1 + g2, &wide);
        wide_check(g1 - g2, &wide);
        wide_check(g0 - g3, &wide);
    }
    if (wide) {
        d->s->tools[RG_VE_H264_TOOL_T_WIDE]++;
    }
}

/* 8.5.13.2: one-dimensional 8x8 inverse transform */
static void idct8_1d(const int32_t *in, int step, int32_t *out, int ostep,
                     bool *wide)
{
    int k;

#define I(k) in[(k) * step]
    int a0 = I(0) + I(4), a4 = I(0) - I(4);
    int a2 = (I(2) >> 1) - I(6), a6 = I(2) + (I(6) >> 1);
    int b0 = a0 + a6, b2 = a4 + a2, b4 = a4 - a2, b6 = a0 - a6;
    int a1 = -I(3) + I(5) - I(7) - (I(7) >> 1);
    int a3 = I(1) + I(7) - I(3) - (I(3) >> 1);
    int a5 = -I(1) + I(7) + I(5) + (I(5) >> 1);
    int a7 = I(3) + I(5) + I(1) + (I(1) >> 1);
    int b1 = a1 + (a7 >> 2), b7 = -(a1 >> 2) + a7;
    int b3 = a3 + (a5 >> 2), b5 = (a3 >> 2) - a5;
#undef I

    out[0] = b0 + b7;
    out[ostep] = b2 + b5;
    out[2 * ostep] = b4 + b3;
    out[3 * ostep] = b6 + b1;
    out[4 * ostep] = b6 - b1;
    out[5 * ostep] = b4 - b3;
    out[6 * ostep] = b2 - b5;
    out[7 * ostep] = b0 - b7;
    wide_check(b0, wide);
    wide_check(b1, wide);
    wide_check(b2, wide);
    wide_check(b3, wide);
    wide_check(b4, wide);
    wide_check(b5, wide);
    wide_check(b6, wide);
    wide_check(b7, wide);
    for (k = 0; k < 8; k++) {
        wide_check(out[k * ostep], wide);
    }
}

/* 8.5.13: scaling and transform of an 8x8 luma block */
static void resid8_add(RgVeH264Dec *d, uint8_t *dst, int stride,
                       const int32_t *lev, int list)
{
    const int32_t *ls = d->ls8[list][d->m->qp % 6];
    int32_t c[64], t[64], o[8];
    int i, j, sh = d->m->qp / 6;
    bool any = false, wide = false;

    for (i = 0; i < 64; i++) {
        int64_t v = (int64_t)lev[i] * ls[i];

        if (!lev[i]) {
            c[i] = 0;
        } else if (d->m->qp >= 36) {
            c[i] = coef_range(d, v * (1 << (sh - 6)));
            any = true;
        } else {
            c[i] = coef_range(d, (v + (1 << (5 - sh))) >> (6 - sh));
            any = true;
        }
    }
    if (!any || d->error) {
        return;
    }
    for (i = 0; i < 8; i++) {
        idct8_1d(c + i * 8, 1, t + i * 8, 1, &wide);
    }
    for (j = 0; j < 8; j++) {
        idct8_1d(t + j, 8, o, 1, &wide);
        for (i = 0; i < 8; i++) {
            dst[i * stride + j] = rg_clip1(dst[i * stride + j] +
                                           ((o[i] + 32) >> 6));
        }
    }
    if (wide) {
        d->s->tools[RG_VE_H264_TOOL_T_WIDE]++;
    }
}

static uint8_t *luma_at(RgVeH264Dec *d, int x, int y)
{
    return d->c->plane[0] + (size_t)(d->mby * 16 + y) * (d->c->mbw * 16) +
           d->mbx * 16 + x;
}

static uint8_t *chroma_at(RgVeH264Dec *d, int p, int x, int y)
{
    return d->c->plane[p] + (size_t)(d->mby * 8 + y) * (d->c->mbw * 8) +
           d->mbx * 8 + x;
}

/* luma residual of the whole macroblock, except Intra_NxN (done per block) */
static void luma_resid_block(RgVeH264Dec *d, int blk, int list)
{
    int32_t c[16];

    c[0] = d->dc[blk];
    if (scale4(d, d->luma[blk], d->ls4[list][d->m->qp % 6], d->m->qp,
               (d->m->flags & MBF_I16) ? 1 : 0, c)) {
        idct4_add(d, luma_at(d, (blk & 3) * 4, (blk >> 2) * 4),
                  d->c->mbw * 16, c);
    }
}

/* 8.5.11: chroma DC (2x2) and AC of both components */
static void chroma_resid(RgVeH264Dec *d)
{
    RgVeH264Mb *m = d->m;
    int list0 = (m->flags & MBF_INTRA) ? 1 : 4, p, i;

    if (!(m->cbp & 0x30)) {
        return;
    }
    for (p = 0; p < 2; p++) {
        int qpc = chroma_qp(m->qp, m->cqp_off[p]);
        const int32_t *ls = d->ls4[list0 + p][qpc % 6];
        const int32_t *c = d->cdc[p];
        int32_t f[4], blk[16];

        f[0] = c[0] + c[1] + c[2] + c[3];
        f[1] = c[0] - c[1] + c[2] - c[3];
        f[2] = c[0] + c[1] - c[2] - c[3];
        f[3] = c[0] - c[1] - c[2] + c[3];
        for (i = 0; i < 4; i++) {
            blk[0] = coef_range(d, (((int64_t)f[i] * ls[0]) *
                                    (1 << (qpc / 6))) >> 5);
            if (scale4(d, d->cac[p][i], ls, qpc, 1, blk)) {
                idct4_add(d, chroma_at(d, 1 + p, (i & 1) * 4, (i >> 1) * 4),
                          d->c->mbw * 8, blk);
            }
        }
    }
}

/* 8.5.10: Intra16x16 luma DC transform and scaling, into d->dc[] */
static void luma_dc(RgVeH264Dec *d)
{
    int32_t t[16], *c = d->dc;
    int ls = d->ls4[0][d->m->qp % 6][0], sh = d->m->qp / 6, i;

    for (i = 0; i < 4; i++) {
        int *r = c + i * 4;
        int a = r[0] + r[1], b = r[0] - r[1], e = r[2] + r[3], f = r[2] - r[3];

        t[i * 4 + 0] = a + e;
        t[i * 4 + 1] = a - e;
        t[i * 4 + 2] = b - f;
        t[i * 4 + 3] = b + f;
    }
    for (i = 0; i < 4; i++) {
        int a = t[i] + t[4 + i], b = t[i] - t[4 + i];
        int e = t[8 + i] + t[12 + i], f = t[8 + i] - t[12 + i];

        c[i] = a + e;
        c[4 + i] = a - e;
        c[8 + i] = b - f;
        c[12 + i] = b + f;
    }
    for (i = 0; i < 16; i++) {
        int64_t v = (int64_t)c[i] * ls;

        if (d->m->qp >= 36) {
            c[i] = coef_range(d, v * (1 << (sh - 6)));
        } else {
            c[i] = coef_range(d, (v + (1 << (5 - sh))) >> (6 - sh));
        }
    }
}

/* ------------------------------------------------------------------------ */
/* Intra prediction (8.3)                                                   */
/* ------------------------------------------------------------------------ */

/* 8.3.1.2: may samples of macroblock m be used for intra prediction? */
static bool iavail(RgVeH264Dec *d, const RgVeH264Mb *m)
{
    return m && (!d->s->constrained_intra_pred || (m->flags & MBF_INTRA));
}

/*
 * The nine prediction modes of 8.3.1.2 (N = 4) and 8.3.2.2 (N = 8), which
 * have the same formulas. e[] holds the neighbouring samples:
 * e[N] = p[-1, -1], e[N + 1 + x] = p[x, -1] for x < 2N,
 * e[N - 1 - y] = p[-1, y].
 */
static bool pred_nxn(RgVeH264Dec *d, uint8_t *dst, int stride, int n,
                     int mode, const int *e, bool left, bool top, bool tl)
{
#define T(x) e[n + 1 + (x)]
#define L(y) e[n - 1 - (y)]
    int x, y, v, i, sum = 0;
    bool need_top = mode == 0 || (mode >= 3 && mode <= 7);
    bool need_left = mode == 1 || mode == 4 || mode == 5 || mode == 6 ||
                     mode == 8;
    bool need_tl = mode >= 4 && mode <= 6;

    if (mode > 8 || (need_top && !top) || (need_left && !left) ||
        (need_tl && !tl)) {
        rg_ve_h264_fail(d, "intra prediction mode needs samples that are "
                        "not available");
        return false;
    }
    if (mode == 2) {
        if (top) {
            for (i = 0; i < n; i++) {
                sum += T(i);
            }
        }
        if (left) {
            for (i = 0; i < n; i++) {
                sum += L(i);
            }
        }
        if (top && left) {
            sum = (sum + n) / (2 * n);
        } else if (top || left) {
            sum = (sum + n / 2) / n;
        } else {
            sum = 128;
        }
    }
    for (y = 0; y < n; y++) {
        for (x = 0; x < n; x++) {
            int z;

            switch (mode) {
            case 0:
                v = T(x);
                break;
            case 1:
                v = L(y);
                break;
            case 2:
                v = sum;
                break;
            case 3:     /* diagonal down left */
                if (x == n - 1 && y == n - 1) {
                    v = (T(2 * n - 2) + 3 * T(2 * n - 1) + 2) >> 2;
                } else {
                    v = (T(x + y) + 2 * T(x + y + 1) + T(x + y + 2) + 2) >> 2;
                }
                break;
            case 4:     /* diagonal down right */
                z = n + x - y;
                v = (e[z - 1] + 2 * e[z] + e[z + 1] + 2) >> 2;
                break;
            case 5:     /* vertical right */
                z = 2 * x - y;
                i = x - (y >> 1);
                if (z >= 0 && !(z & 1)) {
                    v = (T(i - 1) + T(i) + 1) >> 1;
                } else if (z >= 0) {
                    v = (T(i - 2) + 2 * T(i - 1) + T(i) + 2) >> 2;
                } else if (z == -1) {
                    v = (L(0) + 2 * T(-1) + T(0) + 2) >> 2;
                } else {
                    i = y - 2 * x;
                    v = (L(i - 1) + 2 * L(i - 2) + L(i - 3) + 2) >> 2;
                }
                break;
            case 6:     /* horizontal down */
                z = 2 * y - x;
                i = y - (x >> 1);
                if (z >= 0 && !(z & 1)) {
                    v = (L(i - 1) + L(i) + 1) >> 1;
                } else if (z >= 0) {
                    v = (L(i - 2) + 2 * L(i - 1) + L(i) + 2) >> 2;
                } else if (z == -1) {
                    v = (L(0) + 2 * T(-1) + T(0) + 2) >> 2;
                } else {
                    i = x - 2 * y;
                    v = (T(i - 1) + 2 * T(i - 2) + T(i - 3) + 2) >> 2;
                }
                break;
            case 7:     /* vertical left */
                i = x + (y >> 1);
                if (!(y & 1)) {
                    v = (T(i) + T(i + 1) + 1) >> 1;
                } else {
                    v = (T(i) + 2 * T(i + 1) + T(i + 2) + 2) >> 2;
                }
                break;
            default:    /* 8: horizontal up */
                z = x + 2 * y;
                i = y + (x >> 1);
                if (z > 2 * n - 3) {
                    v = L(n - 1);
                } else if (z == 2 * n - 3) {
                    v = (L(n - 2) + 3 * L(n - 1) + 2) >> 2;
                } else if (!(z & 1)) {
                    v = (L(i) + L(i + 1) + 1) >> 1;
                } else {
                    v = (L(i) + 2 * L(i + 1) + L(i + 2) + 2) >> 2;
                }
                break;
            }
            dst[y * stride + x] = v;
        }
    }
    return true;
#undef T
#undef L
}

/* 8.3.1: one Intra_4x4 block, raster index blk */
static void intra4(RgVeH264Dec *d, int blk)
{
    int x4 = blk & 3, y4 = blk >> 2, stride = d->c->mbw * 16, i;
    uint8_t *dst = luma_at(d, x4 * 4, y4 * 4);
    bool left = x4 > 0 || iavail(d, d->mA);
    bool top = y4 > 0 || iavail(d, d->mB);
    bool tl = (x4 > 0 && y4 > 0) || (x4 > 0 ? iavail(d, d->mB) :
              y4 > 0 ? iavail(d, d->mA) : iavail(d, d->mD));
    bool tr;
    int e[13];
    int32_t c[16];

    if (y4 == 0) {
        tr = x4 < 3 ? iavail(d, d->mB) : iavail(d, d->mC);
    } else {
        /* to the right, or later in decoding order: not available */
        tr = x4 < 3 && blk_raster[blk - 4 + 1] < blk_raster[blk];
    }
    memset(e, 0, sizeof(e));
    if (tl) {
        e[4] = dst[-stride - 1];
    }
    if (top) {
        for (i = 0; i < 8; i++) {
            e[5 + i] = dst[-stride + ((i < 4 || tr) ? i : 3)];
        }
    }
    if (left) {
        for (i = 0; i < 4; i++) {
            e[3 - i] = dst[i * stride - 1];
        }
    }
    if (!pred_nxn(d, dst, stride, 4, d->m->ipm[blk], e, left, top, tl)) {
        return;
    }
    if (scale4(d, d->luma[blk], d->ls4[0][d->m->qp % 6], d->m->qp, 0, c)) {
        idct4_add(d, dst, stride, c);
    }
}

/* 8.3.2: one Intra_8x8 block, with the filtering of 8.3.2.2.1 */
static void intra8(RgVeH264Dec *d, int b8)
{
    int stride = d->c->mbw * 16, i;
    uint8_t *dst = luma_at(d, (b8 & 1) * 8, (b8 >> 1) * 8);
    bool left = (b8 & 1) || iavail(d, d->mA);
    bool top = (b8 & 2) || iavail(d, d->mB);
    bool tl = b8 == 0 ? iavail(d, d->mD) : b8 == 1 ? iavail(d, d->mB) :
              b8 == 2 ? iavail(d, d->mA) : true;
    bool tr = b8 == 0 ? iavail(d, d->mB) : b8 == 1 ? iavail(d, d->mC) :
              b8 == 2;
    int p[25], e[25];
#define T(x) p[9 + (x)]
#define L(y) p[7 - (y)]

    memset(p, 0, sizeof(p));
    memset(e, 0, sizeof(e));
    if (tl) {
        p[8] = dst[-stride - 1];
    }
    if (top) {
        for (i = 0; i < 16; i++) {
            T(i) = dst[-stride + ((i < 8 || tr) ? i : 7)];
        }
        e[9] = tl ? (p[8] + 2 * T(0) + T(1) + 2) >> 2 :
               (3 * T(0) + T(1) + 2) >> 2;
        for (i = 1; i < 15; i++) {
            e[9 + i] = (T(i - 1) + 2 * T(i) + T(i + 1) + 2) >> 2;
        }
        e[9 + 15] = (T(14) + 3 * T(15) + 2) >> 2;
    }
    if (left) {
        for (i = 0; i < 8; i++) {
            L(i) = dst[i * stride - 1];
        }
        e[7] = tl ? (p[8] + 2 * L(0) + L(1) + 2) >> 2 :
               (3 * L(0) + L(1) + 2) >> 2;
        for (i = 1; i < 7; i++) {
            e[7 - i] = (L(i - 1) + 2 * L(i) + L(i + 1) + 2) >> 2;
        }
        e[0] = (L(6) + 3 * L(7) + 2) >> 2;
    }
    if (tl) {
        if (top && left) {
            e[8] = (T(0) + 2 * p[8] + L(0) + 2) >> 2;
        } else if (top) {
            e[8] = (3 * p[8] + T(0) + 2) >> 2;
        } else if (left) {
            e[8] = (3 * p[8] + L(0) + 2) >> 2;
        } else {
            e[8] = p[8];
        }
    }
#undef T
#undef L
    if (!pred_nxn(d, dst, stride, 8, d->m->ipm[(b8 >> 1) * 8 + (b8 & 1) * 2],
                  e, left, top, tl)) {
        return;
    }
    resid8_add(d, dst, stride, d->luma8[b8], 0);
}

/*
 * 8.3.3 Intra_16x16 (n = 16) and 8.3.4 chroma (n = 8) prediction, which
 * share V, H, DC-for-luma and plane. mode: 0 V, 1 H, 2 DC, 3 plane.
 */
static bool pred_mb(RgVeH264Dec *d, uint8_t *dst, int stride, int n,
                    int mode, bool chroma_dc)
{
    bool left = iavail(d, d->mA), top = iavail(d, d->mB);
    bool tl = iavail(d, d->mD);
    int x, y, i;

    if ((mode == 0 && !top) || (mode == 1 && !left) ||
        (mode == 3 && !(top && left && tl))) {
        rg_ve_h264_fail(d, "intra prediction mode needs samples that are "
                        "not available");
        return false;
    }
    if (mode == 0) {
        for (y = 0; y < n; y++) {
            memcpy(dst + y * stride, dst - stride, n);
        }
    } else if (mode == 1) {
        for (y = 0; y < n; y++) {
            memset(dst + y * stride, dst[y * stride - 1], n);
        }
    } else if (mode == 3) {
        int h = 0, v = 0, a, b, c, half = n / 2;

        for (i = 0; i < half; i++) {
            h += (i + 1) * (dst[-stride + half + i] -
                            dst[-stride + half - 2 - i]);
            v += (i + 1) * (dst[(half + i) * stride - 1] -
                            dst[(half - 2 - i) * stride - 1]);
        }
        a = 16 * (dst[(n - 1) * stride - 1] + dst[-stride + n - 1]);
        if (n == 16) {
            b = (5 * h + 32) >> 6;
            c = (5 * v + 32) >> 6;
        } else {
            b = (34 * h + 32) >> 6;
            c = (34 * v + 32) >> 6;
        }
        for (y = 0; y < n; y++) {
            for (x = 0; x < n; x++) {
                int sum = a + b * (x - (half - 1)) + c * (y - (half - 1));

                dst[y * stride + x] = rg_clip1((sum + 16) >> 5);
            }
        }
    } else if (!chroma_dc) {
        int sum = 0;

        for (i = 0; i < 16; i++) {
            sum += (top ? dst[-stride + i] : 0) +
                   (left ? dst[i * stride - 1] : 0);
        }
        sum = (top && left) ? (sum + 16) >> 5 : (top || left) ?
              (sum + 8) >> 4 : 128;
        for (y = 0; y < 16; y++) {
            memset(dst + y * stride, sum, 16);
        }
    } else {
        /* 8.3.4: DC per 4x4 chroma block */
        for (i = 0; i < 4; i++) {
            int bx = (i & 1) * 4, by = (i >> 1) * 4, st = 0, sl = 0, v;

            for (x = 0; x < 4; x++) {
                st += top ? dst[-stride + bx + x] : 0;
                sl += left ? dst[(by + x) * stride - 1] : 0;
            }
            if (i == 1 || i == 2) {
                /* (4, 0) prefers the top, (0, 4) the left neighbours */
                bool use_top = i == 1 ? top : !left && top;
                bool use_left = i == 2 ? left : !top && left;

                v = use_top ? (st + 2) >> 2 : use_left ? (sl + 2) >> 2 : 128;
            } else if (top && left) {
                v = (st + sl + 4) >> 3;
            } else {
                v = top ? (st + 2) >> 2 : left ? (sl + 2) >> 2 : 128;
            }
            for (y = 0; y < 4; y++) {
                memset(dst + (by + y) * stride + bx, v, 4);
            }
        }
    }
    return true;
}

void rg_ve_h264_recon_intra(RgVeH264Dec *d)
{
    /* intra_chroma_pred_mode (Table 7-16): DC, H, V, plane */
    static const uint8_t chroma_mode[4] = { 2, 1, 0, 3 };
    RgVeH264Mb *m = d->m;
    int i;

    d->s->tools[(m->flags & MBF_I16) ? RG_VE_H264_TOOL_I16 :
                (m->flags & MBF_T8) ? RG_VE_H264_TOOL_I8 :
                RG_VE_H264_TOOL_I4]++;
    if (m->flags & MBF_I16) {
        if (!pred_mb(d, luma_at(d, 0, 0), d->c->mbw * 16, 16, d->i16_mode,
                     false)) {
            return;
        }
        luma_dc(d);
        for (i = 0; i < 16; i++) {
            luma_resid_block(d, i, 0);
        }
    } else if (m->flags & MBF_T8) {
        for (i = 0; i < 4 && !d->error; i++) {
            intra8(d, i);
        }
    } else {
        for (i = 0; i < 16 && !d->error; i++) {
            intra4(d, blk_raster[i]);
        }
    }
    for (i = 1; i < 3 && !d->error; i++) {
        pred_mb(d, chroma_at(d, i, 0, 0), d->c->mbw * 8, 8,
                chroma_mode[m->chroma_mode], true);
    }
    if (!d->error) {
        chroma_resid(d);
    }
}

/* ------------------------------------------------------------------------ */
/* Inter prediction (8.4.2)                                                 */
/* ------------------------------------------------------------------------ */

static int tap6(int a, int b, int c, int e, int f, int g)
{
    return a - 5 * b + 20 * c + 20 * e - 5 * f + g;
}

/*
 * 8.4.2.2.1 luma sample interpolation for a w x h block whose top left
 * sample is at (xq, yq) in quarter samples. Positions outside the
 * reference picture repeat its border (8.4.2.2.1, Clip3 of the indices).
 */
static void mc_luma(const uint8_t *ref, int pw, int ph, int xq, int yq,
                    int w, int h, int *dst)
{
    int g[13][13], b1[13][13], h1[13][13];
    int xi = xq >> 2, yi = yq >> 2, fx = xq & 3, fy = yq & 3, x, y;

    /* integer samples G(x, y) for x, y in -2 .. w + 2 */
    for (y = 0; y < h + 5; y++) {
        const uint8_t *row = ref + (size_t)rg_clip3(0, ph - 1, yi + y - 2) * pw;

        for (x = 0; x < w + 5; x++) {
            g[y][x] = row[rg_clip3(0, pw - 1, xi + x - 2)];
        }
    }
#define G(x, y) g[(y) + 2][(x) + 2]
    /* b1: horizontal half sample to the right of G; h1: vertical, below */
    for (y = 0; y < h + 5; y++) {
        for (x = 0; x < w; x++) {
            b1[y][x] = tap6(g[y][x], g[y][x + 1], g[y][x + 2], g[y][x + 3],
                            g[y][x + 4], g[y][x + 5]);
        }
    }
    for (y = 0; y < h; y++) {
        for (x = 0; x < w + 5; x++) {
            h1[y][x] = tap6(g[y][x], g[y + 1][x], g[y + 2][x], g[y + 3][x],
                            g[y + 4][x], g[y + 5][x]);
        }
    }
#define BH(x, y) rg_clip1((b1[(y) + 2][(x)] + 16) >> 5)     /* b at (x, y) */
#define HV(x, y) rg_clip1((h1[(y)][(x) + 2] + 16) >> 5)     /* h at (x, y) */
    for (y = 0; y < h; y++) {
        for (x = 0; x < w; x++) {
            int j = 0, v;

            if (fx == 2 && fy) {
                /* j from the vertical filter over b1 */
                j = rg_clip1((tap6(b1[y][x], b1[y + 1][x], b1[y + 2][x],
                                   b1[y + 3][x], b1[y + 4][x], b1[y + 5][x]) +
                              512) >> 10);
            } else if (fy == 2 && fx) {
                j = rg_clip1((tap6(h1[y][x], h1[y][x + 1], h1[y][x + 2],
                                   h1[y][x + 3], h1[y][x + 4], h1[y][x + 5]) +
                              512) >> 10);
            }
            switch (fy * 4 + fx) {
            case 0:
                v = G(x, y);
                break;
            case 1:     /* a */
                v = (G(x, y) + BH(x, y) + 1) >> 1;
                break;
            case 2:     /* b */
                v = BH(x, y);
                break;
            case 3:     /* c */
                v = (G(x + 1, y) + BH(x, y) + 1) >> 1;
                break;
            case 4:     /* d */
                v = (G(x, y) + HV(x, y) + 1) >> 1;
                break;
            case 5:     /* e */
                v = (BH(x, y) + HV(x, y) + 1) >> 1;
                break;
            case 6:     /* f */
                v = (BH(x, y) + j + 1) >> 1;
                break;
            case 7:     /* g */
                v = (BH(x, y) + HV(x + 1, y) + 1) >> 1;
                break;
            case 8:     /* h */
                v = HV(x, y);
                break;
            case 9:     /* i */
                v = (HV(x, y) + j + 1) >> 1;
                break;
            case 10:    /* j */
                v = j;
                break;
            case 11:    /* k */
                v = (j + HV(x + 1, y) + 1) >> 1;
                break;
            case 12:    /* n */
                v = (G(x, y + 1) + HV(x, y) + 1) >> 1;
                break;
            case 13:    /* p */
                v = (HV(x, y) + BH(x, y + 1) + 1) >> 1;
                break;
            case 14:    /* q */
                v = (j + BH(x, y + 1) + 1) >> 1;
                break;
            default:    /* r */
                v = (HV(x + 1, y) + BH(x, y + 1) + 1) >> 1;
                break;
            }
            dst[y * w + x] = v;
        }
    }
#undef G
#undef BH
#undef HV
}

/* 8.4.2.2.2 chroma sample interpolation; (xe, ye) in eighth samples */
static void mc_chroma(const uint8_t *ref, int pw, int ph, int xe, int ye,
                      int w, int h, int *dst)
{
    int xi = xe >> 3, yi = ye >> 3, fx = xe & 7, fy = ye & 7, x, y;

    for (y = 0; y < h; y++) {
        const uint8_t *r0 = ref + (size_t)rg_clip3(0, ph - 1, yi + y) * pw;
        const uint8_t *r1 = ref + (size_t)rg_clip3(0, ph - 1, yi + y + 1) * pw;

        for (x = 0; x < w; x++) {
            int x0 = rg_clip3(0, pw - 1, xi + x);
            int x1 = rg_clip3(0, pw - 1, xi + x + 1);

            dst[y * w + x] = ((8 - fx) * (8 - fy) * r0[x0] +
                              fx * (8 - fy) * r0[x1] + (8 - fx) * fy * r1[x0] +
                              fx * fy * r1[x1] + 32) >> 6;
        }
    }
}

/*
 * Prediction of the n4 x n4 (in 4x4 blocks) square at (x4, y4), whose
 * vectors are those of block (x4, y4): 8.4.2.2, then 8.4.2.3 weighted
 * sample prediction (default, explicit or implicit).
 */
static void mc_square(RgVeH264Dec *d, int x4, int y4, int n4)
{
    RgVeH264Slice *s = d->s;
    RgVeH264Mb *m = d->m;
    int b8 = (y4 >> 1) * 2 + (x4 >> 1), blk = y4 * 4 + x4;
    int pw = d->c->mbw * 16, ph = d->c->mbh * 16;
    int pred[2][3][64], ref[2], l, p, i;
    bool bslice = s->slice_type == RG_VE_H264_SLICE_B;
    bool explicit = bslice ? s->weighted_bipred_idc == 1 : s->weighted_pred;

    for (l = 0; l < 2; l++) {
        const RgVeH264Frame *f;
        int mvx, mvy;

        ref[l] = m->ref[l][b8];
        if (ref[l] < 0) {
            continue;
        }
        f = &s->frame[s->ref_list[l][ref[l]]];
        if (!f->plane[0]) {
            rg_ve_h264_fail(d, "a reference picture is not in the frame "
                            "list");
            return;
        }
        mvx = m->mv[l][blk][0];
        mvy = m->mv[l][blk][1];
        mc_luma(f->plane[0], pw, ph, (d->mbx * 16 + x4 * 4) * 4 + mvx,
                (d->mby * 16 + y4 * 4) * 4 + mvy, n4 * 4, n4 * 4, pred[l][0]);
        for (p = 1; p < 3; p++) {
            mc_chroma(f->plane[p], pw / 2, ph / 2,
                      (d->mbx * 8 + x4 * 2) * 8 + mvx,
                      (d->mby * 8 + y4 * 2) * 8 + mvy, n4 * 2, n4 * 2,
                      pred[l][p]);
        }
    }
    if (ref[0] < 0 && ref[1] < 0) {
        rg_ve_h264_fail(d, "inter macroblock without a reference");
        return;
    }
    if (ref[0] >= 0 && ref[1] >= 0) {
        s->tools[RG_VE_H264_TOOL_BIPRED]++;
        if (bslice && s->weighted_bipred_idc == 2 &&
            d->implicit_w1[ref[0]][ref[1]] != 32) {
            s->tools[RG_VE_H264_TOOL_WP_IMPLICIT]++;
        }
    }
    if (explicit) {
        s->tools[RG_VE_H264_TOOL_WP_EXPLICIT]++;
    }
    for (p = 0; p < 3; p++) {
        int w = p ? n4 * 2 : n4 * 4, stride = p ? pw / 2 : pw;
        uint8_t *dst = p ? chroma_at(d, p, x4 * 2, y4 * 2) :
                       luma_at(d, x4 * 4, y4 * 4);
        int logwd = p ? s->chroma_log2_denom : s->luma_log2_denom;
        int wt[2] = { 1, 1 }, off[2] = { 0, 0 };
        bool weighted = explicit;

        for (l = 0; l < 2 && explicit; l++) {
            if (ref[l] >= 0) {
                wt[l] = p ? s->chroma_weight[l][ref[l]][p - 1] :
                        s->luma_weight[l][ref[l]];
                off[l] = p ? s->chroma_offset[l][ref[l]][p - 1] :
                         s->luma_offset[l][ref[l]];
            }
        }
        if (bslice && s->weighted_bipred_idc == 2 && ref[0] >= 0 &&
            ref[1] >= 0) {
            weighted = true;
            logwd = 5;
            wt[1] = d->implicit_w1[ref[0]][ref[1]];
            wt[0] = 64 - wt[1];
        }
        for (i = 0; i < w * w; i++) {
            int v;

            if (ref[0] >= 0 && ref[1] >= 0) {
                int a = pred[0][p][i], b = pred[1][p][i];

                if (weighted) {
                    v = ((a * wt[0] + b * wt[1] + (1 << logwd)) >>
                         (logwd + 1)) + ((off[0] + off[1] + 1) >> 1);
                } else {
                    v = (a + b + 1) >> 1;
                }
            } else {
                l = ref[0] >= 0 ? 0 : 1;
                v = pred[l][p][i];
                if (weighted && logwd >= 1) {
                    v = ((v * wt[l] + (1 << (logwd - 1))) >> logwd) + off[l];
                } else if (weighted) {
                    v = v * wt[l] + off[l];
                }
            }
            dst[(i / w) * stride + i % w] = rg_clip1(v);
        }
    }
}

void rg_ve_h264_recon_inter(RgVeH264Dec *d)
{
    RgVeH264Mb *m = d->m;
    int b8, i, l;

    for (b8 = 0; b8 < 4 && !d->error; b8++) {
        int x4 = (b8 & 1) * 2, y4 = (b8 >> 1) * 2, blk = y4 * 4 + x4;
        bool same = true;

        for (l = 0; l < 2; l++) {
            if (m->ref[l][b8] < 0) {
                continue;
            }
            for (i = 1; i < 4; i++) {
                int o = blk + (i >> 1) * 4 + (i & 1);

                if (m->mv[l][o][0] != m->mv[l][blk][0] ||
                    m->mv[l][o][1] != m->mv[l][blk][1]) {
                    same = false;
                }
            }
        }
        if (same) {
            mc_square(d, x4, y4, 2);
        } else {
            for (i = 0; i < 4 && !d->error; i++) {
                mc_square(d, x4 + (i & 1), y4 + (i >> 1), 1);
            }
        }
    }
    if (d->error) {
        return;
    }
    if (m->flags & MBF_T8) {
        d->s->tools[RG_VE_H264_TOOL_T8_INTER]++;
        for (b8 = 0; b8 < 4; b8++) {
            if (m->cbp & (1 << b8)) {
                resid8_add(d, luma_at(d, (b8 & 1) * 8, (b8 >> 1) * 8),
                           d->c->mbw * 16, d->luma8[b8], 1);
            }
        }
    } else if (m->cbp & 15) {
        for (i = 0; i < 16; i++) {
            luma_resid_block(d, i, 3);
        }
    }
    chroma_resid(d);
}

/* ------------------------------------------------------------------------ */
/* Deblocking filter (8.7)                                                  */
/* ------------------------------------------------------------------------ */

/* Table 8-16: alpha' and beta' by indexA, indexB */
static const uint8_t alpha_tab[52] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    4, 4, 5, 6, 7, 8, 9, 10, 12, 13, 15, 17, 20, 22, 25, 28,
    32, 36, 40, 45, 50, 56, 63, 71, 80, 90, 101, 113, 127, 144, 162, 182,
    203, 226, 255, 255
};

static const uint8_t beta_tab[52] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 6, 6, 7, 7, 8, 8,
    9, 9, 10, 10, 11, 11, 12, 12, 13, 13, 14, 14, 15, 15, 16, 16,
    17, 17, 18, 18
};

/* Table 8-17: tC0' by indexA and bS 1 to 3 */
static const uint8_t tc0_tab[52][3] = {
    { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 },
    { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 },
    { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 },
    { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 1 }, { 0, 0, 1 }, { 0, 0, 1 },
    { 0, 0, 1 }, { 0, 1, 1 }, { 0, 1, 1 }, { 1, 1, 1 }, { 1, 1, 1 },
    { 1, 1, 1 }, { 1, 1, 1 }, { 1, 1, 2 }, { 1, 1, 2 }, { 1, 1, 2 },
    { 1, 1, 2 }, { 1, 2, 3 }, { 1, 2, 3 }, { 2, 2, 3 }, { 2, 2, 4 },
    { 2, 3, 4 }, { 2, 3, 4 }, { 3, 3, 5 }, { 3, 4, 6 }, { 3, 4, 6 },
    { 4, 5, 7 }, { 4, 5, 8 }, { 4, 6, 9 }, { 5, 7, 10 }, { 6, 8, 11 },
    { 6, 8, 13 }, { 7, 10, 14 }, { 8, 11, 16 }, { 9, 12, 18 },
    { 10, 13, 20 }, { 11, 15, 23 }, { 13, 17, 25 }
};

static bool mv_far(const int16_t a[2], const int16_t b[2])
{
    return abs(a[0] - b[0]) >= 4 || abs(a[1] - b[1]) >= 4;
}

/*
 * 8.7.2.1, the bS < 2 part for two blocks of frame macroblocks: different
 * reference pictures, a different number of vectors, or vectors apart by
 * a sample or more.
 */
static bool mv_differ(const RgVeH264Mb *mp, int pi, const RgVeH264Mb *mq,
                      int qi)
{
    int pb = ((pi >> 3) << 1) | ((pi >> 1) & 1);
    int qb = ((qi >> 3) << 1) | ((qi >> 1) & 1);
    int a0 = mp->refpic[0][pb], a1 = mp->refpic[1][pb];
    int b0 = mq->refpic[0][qb], b1 = mq->refpic[1][qb];
    int np = (a0 >= 0) + (a1 >= 0), nq = (b0 >= 0) + (b1 >= 0);

    if (np != nq) {
        return true;
    }
    if (np == 1) {
        int lp = a0 >= 0 ? 0 : 1, lq = b0 >= 0 ? 0 : 1;

        if (mp->refpic[lp][pb] != mq->refpic[lq][qb]) {
            return true;
        }
        return mv_far(mp->mv[lp][pi], mq->mv[lq][qi]);
    }
    if (!((a0 == b0 && a1 == b1) || (a0 == b1 && a1 == b0))) {
        return true;
    }
    if (a0 != a1) {
        if (a0 == b0) {
            return mv_far(mp->mv[0][pi], mq->mv[0][qi]) ||
                   mv_far(mp->mv[1][pi], mq->mv[1][qi]);
        }
        return mv_far(mp->mv[0][pi], mq->mv[1][qi]) ||
               mv_far(mp->mv[1][pi], mq->mv[0][qi]);
    }
    return (mv_far(mp->mv[0][pi], mq->mv[0][qi]) ||
            mv_far(mp->mv[1][pi], mq->mv[1][qi])) &&
           (mv_far(mp->mv[0][pi], mq->mv[1][qi]) ||
            mv_far(mp->mv[1][pi], mq->mv[0][qi]));
}

/*
 * 8.7.2.2 to 8.7.2.4: one line of samples across an edge. q points at q0,
 * step leads from p to q.
 */
static void filter_line(uint8_t *q, int step, int bs, int index_a, int alpha,
                        int beta, bool chroma)
{
    int p0 = q[-step], p1 = q[-2 * step], q0 = q[0], q1 = q[step];

    if (abs(p0 - q0) >= alpha || abs(p1 - p0) >= beta ||
        abs(q1 - q0) >= beta) {
        return;
    }
    if (chroma) {
        if (bs < 4) {
            int tc = tc0_tab[index_a][bs - 1] + 1;
            int delta = rg_clip3(-tc, tc, (((q0 - p0) * 4) + (p1 - q1) + 4) >>
                                 3);

            q[-step] = rg_clip1(p0 + delta);
            q[0] = rg_clip1(q0 - delta);
        } else {
            q[-step] = (2 * p1 + p0 + q1 + 2) >> 2;
            q[0] = (2 * q1 + q0 + p1 + 2) >> 2;
        }
    } else {
        int p2 = q[-3 * step], q2 = q[2 * step];
        bool ap = abs(p2 - p0) < beta, aq = abs(q2 - q0) < beta;

        if (bs < 4) {
            int tc0 = tc0_tab[index_a][bs - 1], tc = tc0 + ap + aq;
            int delta = rg_clip3(-tc, tc, (((q0 - p0) * 4) + (p1 - q1) + 4) >>
                                 3);

            q[-step] = rg_clip1(p0 + delta);
            q[0] = rg_clip1(q0 - delta);
            if (ap) {
                q[-2 * step] = p1 + rg_clip3(-tc0, tc0, (p2 + ((p0 + q0 + 1) >>
                                             1) - 2 * p1) >> 1);
            }
            if (aq) {
                q[step] = q1 + rg_clip3(-tc0, tc0, (q2 + ((p0 + q0 + 1) >> 1) -
                                        2 * q1) >> 1);
            }
        } else {
            bool strong = abs(p0 - q0) < ((alpha >> 2) + 2);

            if (ap && strong) {
                int p3 = q[-4 * step];

                q[-step] = (p2 + 2 * p1 + 2 * p0 + 2 * q0 + q1 + 4) >> 3;
                q[-2 * step] = (p2 + p1 + p0 + q0 + 2) >> 2;
                q[-3 * step] = (2 * p3 + 3 * p2 + p1 + p0 + q0 + 4) >> 3;
            } else {
                q[-step] = (2 * p1 + p0 + q1 + 2) >> 2;
            }
            if (aq && strong) {
                int q3 = q[3 * step];

                q[0] = (p1 + 2 * p0 + 2 * q0 + 2 * q1 + q2 + 4) >> 3;
                q[step] = (p0 + q0 + q1 + q2 + 2) >> 2;
                q[2 * step] = (2 * q3 + 3 * q2 + q1 + q0 + p0 + 4) >> 3;
            } else {
                q[0] = (2 * q1 + q0 + p1 + 2) >> 2;
            }
        }
    }
}

/*
 * 8.7.1 for one macroblock: its left and top edge (when filterLeftMbEdge
 * and filterTopMbEdge allow) and its inner edges, luma then chroma. Called
 * in macroblock order once a slice is complete; the neighbours' data are
 * kept across the slices of the picture.
 */
void rg_ve_h264_deblock_mb(RgVeH264Dec *d, int mbx, int mby)
{
    RgVeH264Ctx *c = d->c;
    RgVeH264Mb *mq = &c->mb[mby * c->mbw + mbx];
    int dir, edge, k, i, p;

    for (dir = 0; dir < 2; dir++) {
        RgVeH264Mb *nb = NULL;

        if (dir == 0 ? mbx > 0 : mby > 0) {
            nb = dir == 0 ? mq - 1 : mq - c->mbw;
            if (!nb->slice || (mq->dbk_idc == 2 && nb->slice != mq->slice)) {
                nb = NULL;
            }
        }
        for (edge = 0; edge < 4; edge++) {
            RgVeH264Mb *mp = edge ? mq : nb;
            int bs[4], qpav, index_a, index_b, alpha, beta;

            if (!mp) {
                continue;
            }
            for (k = 0; k < 4; k++) {
                int qi = dir == 0 ? k * 4 + edge : edge * 4 + k;
                int pi = dir == 0 ? k * 4 + ((edge + 3) & 3) :
                         ((edge + 3) & 3) * 4 + k;

                if ((mp->flags | mq->flags) & MBF_INTRA) {
                    bs[k] = edge ? 3 : 4;
                } else if (((mq->nz_luma >> qi) | (mp->nz_luma >> pi)) & 1) {
                    bs[k] = 2;
                } else {
                    bs[k] = mv_differ(mp, pi, mq, qi);
                }
            }
            if (!(bs[0] | bs[1] | bs[2] | bs[3])) {
                continue;
            }
            /* luma: not the inner edges of 8x8 transform blocks */
            if (!((edge & 1) && (mq->flags & MBF_T8))) {
                int stride = c->mbw * 16;
                uint8_t *base = c->plane[0] + (size_t)mby * 16 * stride +
                                mbx * 16;

                qpav = (mp->qp + mq->qp + 1) >> 1;
                index_a = rg_clip3(0, 51, qpav + mq->dbk_a);
                index_b = rg_clip3(0, 51, qpav + mq->dbk_b);
                alpha = alpha_tab[index_a];
                beta = beta_tab[index_b];
                for (i = 0; i < 16; i++) {
                    if (!bs[i >> 2]) {
                        continue;
                    }
                    if (dir == 0) {
                        filter_line(base + i * stride + edge * 4, 1,
                                    bs[i >> 2], index_a, alpha, beta, false);
                    } else {
                        filter_line(base + edge * 4 * stride + i, stride,
                                    bs[i >> 2], index_a, alpha, beta, false);
                    }
                }
            }
            /* chroma: the edges 8 luma samples apart */
            if (edge & 1) {
                continue;
            }
            for (p = 1; p < 3; p++) {
                int stride = c->mbw * 8;
                uint8_t *base = c->plane[p] + (size_t)mby * 8 * stride +
                                mbx * 8;

                qpav = (chroma_qp(mp->qp, mp->cqp_off[p - 1]) +
                        chroma_qp(mq->qp, mq->cqp_off[p - 1]) + 1) >> 1;
                index_a = rg_clip3(0, 51, qpav + mq->dbk_a);
                index_b = rg_clip3(0, 51, qpav + mq->dbk_b);
                alpha = alpha_tab[index_a];
                beta = beta_tab[index_b];
                for (i = 0; i < 8; i++) {
                    if (!bs[i >> 1]) {
                        continue;
                    }
                    if (dir == 0) {
                        filter_line(base + i * stride + edge * 2, 1,
                                    bs[i >> 1], index_a, alpha, beta, true);
                    } else {
                        filter_line(base + edge * 2 * stride + i, stride,
                                    bs[i >> 1], index_a, alpha, beta, true);
                    }
                }
            }
        }
    }
}
