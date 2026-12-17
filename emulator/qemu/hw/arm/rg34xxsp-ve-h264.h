/*
 * Anbernic RG34XX-SP (Allwinner H700 / H616 family) machine:
 * H.264 slice decoder used by the video engine model (rg34xxsp-ve.c).
 *
 * Like the MPEG-2 decoder next to it, this one knows nothing about QEMU
 * or bus memory: it takes one slice as the cedrus driver programs it
 * (parameter registers and the engine's table memory, unpacked by
 * rg_ve_h264_unpack()), the slice data, planar reference pictures and the
 * co-located data of one reference, and decodes into a planar picture it
 * keeps between the slices of one picture. That keeps it testable on its
 * own (the host harness links these files without QEMU).
 *
 * Copyright (c) 2026 The ReduxOS project
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_ARM_RG34XXSP_VE_H264_H
#define HW_ARM_RG34XXSP_VE_H264_H

#define RG_VE_H264_NFRAMES      18      /* CEDRUS_H264_FRAME_NUM */
#define RG_VE_H264_REG_BASE     0x200   /* VE_ENGINE_DEC_H264 */
#define RG_VE_H264_REG_WORDS    0x40
#define RG_VE_H264_SRAM_WORDS   0x400

/* slice_type modulo 5, ITU-T H.264 Table 7-6 (V4L2_H264_SLICE_TYPE_*) */
#define RG_VE_H264_SLICE_P      0
#define RG_VE_H264_SLICE_B      1
#define RG_VE_H264_SLICE_I      2

/* results of rg_ve_h264_decode_slice() */
#define RG_VE_H264_OK           0
#define RG_VE_H264_ERROR        (-1)    /* the stream or a parameter is bad */
#define RG_VE_H264_UNSUPPORTED  (-2)    /* a feature the model does not have */

/* macroblock counters */
enum {
    RG_VE_H264_MB_I, RG_VE_H264_MB_P, RG_VE_H264_MB_B, RG_VE_H264_MB_SKIP,
    RG_VE_H264_MB_PCM, RG_VE_H264_MB_NTYPES
};

/*
 * Counters of the coding tools a slice used, so that a test can tell what
 * a stream exercised: macroblocks (I4, I8, I16, T8_INTER, SUB8) or 8x8
 * blocks and smaller (the others).
 */
enum {
    RG_VE_H264_TOOL_I4, RG_VE_H264_TOOL_I8, RG_VE_H264_TOOL_I16,
    RG_VE_H264_TOOL_T8_INTER,           /* inter, 8x8 transform */
    RG_VE_H264_TOOL_SUB8,               /* partitions below 8x8 */
    RG_VE_H264_TOOL_REF_GT0,            /* refIdx > 0 */
    RG_VE_H264_TOOL_BIPRED,
    RG_VE_H264_TOOL_DIRECT_SPATIAL, RG_VE_H264_TOOL_DIRECT_TEMPORAL,
    RG_VE_H264_TOOL_WP_EXPLICIT,
    RG_VE_H264_TOOL_WP_IMPLICIT,        /* implicit weights other than 32:32 */
    RG_VE_H264_TOOL_T_WIDE,             /* transform block beyond 16 bits */
    RG_VE_H264_TOOL_N
};

/*
 * Words per macroblock in the model's own co-located data: one per 8x8
 * block with direct_8x8_inference_flag, one per 4x4 block without. The
 * driver gives each picture 32 or 64 bytes per macroblock for it
 * (cedrus_h264.c cedrus_write_frame_list(): field_size * 2).
 */
#define RG_VE_H264_COL_WORDS(inference)     ((inference) ? 4 : 16)

typedef struct RgVeH264Frame {
    /* ---- from the frame list (struct cedrus_h264_sram_ref_pic) ---- */
    int32_t poc[2];             /* top, bottom field order count */
    uint32_t luma, chroma;      /* bus addresses; 0: entry not filled */
    uint32_t col;               /* mv_col_top_ptr */
    /* ---- from the caller ---- */
    uint8_t *plane[3];          /* needed for every entry a list refers to */
    uint32_t *col_data;         /* needed for ref_list[1][0] of a B slice */
} RgVeH264Frame;

typedef struct RgVeH264Slice {
    /* ---- VE_H264_SPS ---- */
    uint16_t mb_width, mb_height;
    uint8_t chroma_format_idc;
    bool frame_mbs_only, mbaff, direct_8x8_inference;
    /* ---- VE_H264_PPS ---- */
    bool cabac, weighted_pred, constrained_intra_pred, transform_8x8_mode;
    uint8_t weighted_bipred_idc;
    /* ---- VE_H264_SHS ---- */
    uint8_t first_mb_x, first_mb_y;
    uint8_t slice_type;
    uint8_t cabac_init_idc;
    bool nal_ref, first_slice_in_pic, field_pic, bottom_field;
    bool direct_spatial_mv_pred;
    /* ---- VE_H264_SHS2 ---- */
    uint8_t num_ref[2];         /* num_ref_idx_lX_active_minus1 + 1 */
    uint8_t disable_deblocking_filter_idc;
    int8_t alpha_c0_offset_div2, beta_offset_div2;
    /* ---- VE_H264_SHS_QP ---- */
    uint8_t qp;                 /* 26 + pic_init_qp_minus26 + slice_qp_delta */
    int8_t chroma_qp_offset[2];
    bool scaling_default;
    /* ---- VE_H264_SHS_WP and the table memory ---- */
    uint8_t luma_log2_denom, chroma_log2_denom;
    int16_t luma_weight[2][32], luma_offset[2][32];
    int16_t chroma_weight[2][32][2], chroma_offset[2][32][2];
    uint8_t ref_list[2][32];    /* frame-list index */
    uint8_t scaling4[6][16];    /* raster order */
    uint8_t scaling8[2][64];    /* intra Y, inter Y */
    uint8_t cur;                /* VE_H264_OUTPUT_FRAME_IDX */
    RgVeH264Frame frame[RG_VE_H264_NFRAMES];

    /* ---- in: the slice NAL unit, from its header byte ---- */
    const uint8_t *data;
    size_t data_len;            /* bytes */
    uint32_t header_bits;       /* flushed before the decode trigger */

    /* ---- out ---- */
    uint32_t first_mb, num_mbs; /* macroblocks decoded: addresses */
    uint32_t mbs[RG_VE_H264_MB_NTYPES];
    uint32_t tools[RG_VE_H264_TOOL_N];
    const char *error;          /* static text, NULL without an error */
} RgVeH264Slice;

typedef struct RgVeH264Ctx RgVeH264Ctx;

RgVeH264Ctx *rg_ve_h264_new(void);
void rg_ve_h264_free(RgVeH264Ctx *c);
/* the picture being decoded: planar Y, Cb, Cr, mb_width * 16 wide */
uint8_t *const *rg_ve_h264_picture(RgVeH264Ctx *c);

/*
 * regs: the words at 0x200 to 0x2fc; sram: the table memory, word index =
 * the driver's enum cedrus_h264_sram_off.
 */
void rg_ve_h264_unpack(RgVeH264Slice *s, const uint32_t *regs,
                       const uint32_t *sram);
int rg_ve_h264_decode_slice(RgVeH264Ctx *c, RgVeH264Slice *s);

/* ITU-T H.264 Tables 9-12 to 9-23, rg34xxsp-ve-h264-cabac.c */
extern const int8_t rg_ve_h264_cabac_init[4][460][2];

#endif
