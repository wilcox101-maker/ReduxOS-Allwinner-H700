/*
 * Anbernic RG34XX-SP (Allwinner H700 / H616 family) machine:
 * H.264 slice decoder of the video engine model: what its two source
 * files share (rg34xxsp-ve-h264.c: syntax; rg34xxsp-ve-h264-recon.c:
 * sample reconstruction).
 *
 * Copyright (c) 2026 The ReduxOS project
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_ARM_RG34XXSP_VE_H264_INT_H
#define HW_ARM_RG34XXSP_VE_H264_INT_H

#include "rg34xxsp-ve-h264.h"

#define MBF_INTRA       0x01
#define MBF_I16         0x02    /* Intra_16x16 */
#define MBF_INXN        0x04    /* I_NxN: Intra_4x4 or Intra_8x8 */
#define MBF_PCM         0x08
#define MBF_SKIP        0x10    /* P_Skip, B_Skip */
#define MBF_T8          0x20    /* transform_size_8x8_flag */
#define MBF_DIRECT      0x40    /* B_Skip, B_Direct_16x16 */

/*
 * What the decoder keeps of every macroblock of the current picture: the
 * neighbours' data for parsing (H.264 6.4.11, 9.2.1, 9.3.3.1.1), for
 * motion vector prediction (8.4.1.3) and for the deblocking filter (8.7),
 * which also looks across slice boundaries. Blocks are indexed in raster
 * order inside the macroblock (4 * y + x), 8x8 blocks 2 * y + x.
 */
typedef struct RgVeH264Mb {
    uint16_t slice;             /* slice number in the picture; 0: none */
    uint8_t flags;
    uint8_t qp;                 /* QPY; 0 for I_PCM (8.7.2) */
    uint8_t cbp;                /* luma 3:0, chroma 5:4 */
    uint8_t chroma_mode;        /* intra_chroma_pred_mode */
    uint8_t dc_cbf;             /* coded_block_flag: luma DC, Cb DC, Cr DC */
    uint8_t direct8;            /* 8x8 blocks predicted in direct mode */
    uint8_t dbk_idc;            /* disable_deblocking_filter_idc of its slice */
    int8_t dbk_a, dbk_b;        /* FilterOffsetA, FilterOffsetB */
    int8_t cqp_off[2];          /* chroma_qp_index_offset, second_... */
    uint16_t nz_luma;           /* 4x4 blocks with coefficients (8.7.2.1) */
    uint8_t nnz[24];            /* total_coeff: 16 luma, 4 Cb, 4 Cr */
    int8_t ipm[16];             /* Intra4x4PredMode / Intra8x8PredMode */
    int8_t ref[2][4];           /* refIdxLX per 8x8 block; -1: not used */
    int8_t refpic[2][4];        /* the same as frame-list index */
    int16_t mv[2][16][2];
    uint8_t mvd[2][16][2];      /* |mvd|, saturated, for 9.3.3.1.1.7 */
} RgVeH264Mb;

struct RgVeH264Ctx {
    unsigned mbw, mbh;
    RgVeH264Mb *mb;
    uint8_t *plane[3];
    uint16_t slice_num;
};

typedef struct RgVeH264Dec {
    RgVeH264Ctx *c;
    RgVeH264Slice *s;
    /* the slice as RBSP (emulation prevention bytes removed, 7.4.1.1) */
    uint8_t *rbsp;
    size_t pos, nbits;          /* bits */
    size_t stop;                /* position of rbsp_stop_one_bit */
    const char *error;
    /* CABAC (9.3) */
    uint32_t cab_range, cab_offset;
    uint8_t cab_state[460];     /* pStateIdx 5:0, valMPS bit 6 */
    /* LevelScale4x4 [list][qP % 6][raster], LevelScale8x8 (8.5.9) */
    int32_t ls4[6][6][16];
    int32_t ls8[2][6][64];
    int16_t implicit_w1[32][32];        /* 8.4.2.3.1: w1; w0 = 64 - w1 */
    /* the current macroblock */
    int mbx, mby;
    RgVeH264Mb *m, *mA, *mB, *mC, *mD;  /* NULL: not available (6.4.9) */
    int qp;                     /* QPY, also QPY,PRED of the next one */
    bool prev_dqp;              /* mb_qp_delta of the previous one != 0 */
    int i16_mode;
    int32_t dc[16];             /* Intra16x16DCLevel as a 4x4 matrix */
    int32_t luma[16][16];       /* levels: [block][raster position] */
    int32_t luma8[4][64];
    int32_t cdc[2][4];
    int32_t cac[2][4][16];
} RgVeH264Dec;

static inline int rg_clip3(int lo, int hi, int v)
{
    return v < lo ? lo : v > hi ? hi : v;
}

static inline uint8_t rg_clip1(int v)
{
    return v < 0 ? 0 : v > 255 ? 255 : v;
}

void rg_ve_h264_fail(RgVeH264Dec *d, const char *why);
void rg_ve_h264_init_scale(RgVeH264Dec *d);
void rg_ve_h264_recon_intra(RgVeH264Dec *d);
void rg_ve_h264_recon_inter(RgVeH264Dec *d);
void rg_ve_h264_deblock_mb(RgVeH264Dec *d, int mbx, int mby);

#endif
