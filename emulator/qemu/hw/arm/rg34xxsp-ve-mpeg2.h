/*
 * Anbernic RG34XX-SP (Allwinner H700 / H616 family) machine:
 * MPEG-2 picture decoder used by the video engine model (rg34xxsp-ve.c).
 *
 * The decoder knows nothing about QEMU or the engine's registers: it takes
 * one picture's parameters, its slice data and planar reference pictures
 * and writes a planar picture. That keeps it testable on its own.
 *
 * Copyright (c) 2026 The ReduxOS project
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_ARM_RG34XXSP_VE_MPEG2_H
#define HW_ARM_RG34XXSP_VE_MPEG2_H

/* picture_coding_type, ISO/IEC 13818-2 Table 6-12 */
#define RG_VE_MPEG2_TYPE_I      1
#define RG_VE_MPEG2_TYPE_P      2
#define RG_VE_MPEG2_TYPE_B      3

/* picture_structure, ISO/IEC 13818-2 Table 6-14 */
#define RG_VE_MPEG2_STRUCT_FRAME 3

/* results of rg_ve_mpeg2_decode() */
#define RG_VE_MPEG2_OK          0
#define RG_VE_MPEG2_ERROR       (-1)    /* the stream or a parameter is bad */
#define RG_VE_MPEG2_INCOMPLETE  (-2)    /* data ended before every macroblock */

typedef struct RgVeMpeg2Pic {
    /* ---- in: picture coding parameters ---- */
    uint8_t coding_type;
    uint8_t picture_structure;
    uint8_t intra_dc_precision;
    uint8_t f_code[2][2];           /* [forward, backward][horiz., vert.] */
    uint8_t top_field_first;
    uint8_t frame_pred_frame_dct;
    uint8_t concealment_motion_vectors;
    uint8_t q_scale_type;
    uint8_t intra_vlc_format;
    uint8_t alternate_scan;
    uint16_t mb_width;              /* picture size in macroblocks */
    uint16_t mb_height;
    /* quantiser matrices in zig-zag order, as the bitstream carries them */
    uint8_t intra_matrix[64];
    uint8_t non_intra_matrix[64];

    /* ---- in: slice data, any number of slices with their start codes ---- */
    const uint8_t *data;
    size_t data_len;                /* bytes */

    /*
     * ---- pictures: planar Y, Cb, Cr; luma stride mb_width * 16, chroma
     * stride mb_width * 8; mb_height * 16 and mb_height * 8 rows.
     * fwd/bwd may be NULL when the picture type does not use them.
     */
    uint8_t *cur[3];
    const uint8_t *fwd[3];
    const uint8_t *bwd[3];

    /* ---- out ---- */
    uint32_t mbs_decoded;           /* distinct macroblocks written */
    uint32_t slices;                /* slice start codes decoded */
    size_t bytes_consumed;          /* up to the end of the last slice read */
    const char *error;              /* static text, NULL without an error */
} RgVeMpeg2Pic;

/* Build the decoding tables; call once before the first decode. */
void rg_ve_mpeg2_init(void);
int rg_ve_mpeg2_decode(RgVeMpeg2Pic *pic);

#endif
