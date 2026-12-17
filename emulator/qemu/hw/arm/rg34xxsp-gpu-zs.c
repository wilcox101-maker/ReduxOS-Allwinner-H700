/*
 * Anbernic RG34XX-SP (Allwinner H700 / H616 family) machine:
 * Mali-G31 model, depth and stencil: the frame's depth/stencil tile
 * buffer, the per-fragment stencil and depth tests and their updates,
 * polygon offset, and the write of the buffer to the ZS target.
 *
 * Descriptors: Mesa (MIT) 25.2.8 src/panfrost/genxml/v7.xml ("Framebuffer
 * Parameters", "ZS CRC Extension", "ZS Target", "S Target", "Renderer
 * State", "Multisample, Misc", "Stencil Mask, Misc", "Stencil", enums
 * "Func", "Stencil Op", "ZS Format", "S Format", "Z Internal Format",
 * "Pixel Kill"); how Mesa fills them: src/panfrost/lib/pan_desc.c
 * (GENX(pan_emit_fbd)(), pan_emit_zs_crc_ext(), the *_zs_attachment() and
 * *_s_attachment() emitters, translate_zs_format()), gallium
 * pan_cmdstream.c (panfrost_create_depth_stencil_state(),
 * panfrost_prepare_fs_state(), panfrost_z_depth_offset()), pan_earlyzs.c
 * (when the test and the update happen early or late).
 * Behaviour: OpenGL ES 3.0.6 specification, section 3.6.2 (polygon offset),
 * 4.1.4 (stencil test), 4.1.5 (depth buffer test), 2.13.1 (depth range and
 * the fixed-point representation of window z).
 * No Mesa text or table is copied.
 *
 * The buffer lives in the model for the length of one fragment job, like
 * the hardware's tile buffer. It starts from the framebuffer's clear values
 * ("Z Clear", "S Clear"), or from the ZS target when "Z Preload Enable" /
 * "S Preload Enable" is set, and is written to the ZS target at the end
 * when "Z Write Enable" / "S Write Enable" is set. Layouts written and read:
 * linear and 16x16 u-interleaved (the two the colour path has); formats D16,
 * D24X8, D24S8, D32 and D32_S8X24 with a separate S8 target (the five
 * translate_zs_format() produces). Anything else (AFBC, which the model
 * never offers, MSAA, other formats) is counted in "zs-unsupported" and not
 * written; the tests still run on the internal buffer.
 *
 * Copyright (c) 2026 The ReduxOS project
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include <math.h>
#include "qemu/bitops.h"
#include "qemu/bswap.h"
#include "qemu/log.h"
#include "rg34xxsp-gpu-render.h"

/* "ZS Format" */
#define ZS_D16                  1
#define ZS_D24X8                4
#define ZS_D24S8                5
#define ZS_D32                  14
#define ZS_D32_S8X24            15
/* "S Format" */
#define S_S8                    1
/* "Block Format" */
#define BLOCK_TILED_U           1
#define BLOCK_LINEAR            2

/* same order as the colour path, rg34xxsp-gpu-raster.c (pan_tiling.c) */
static unsigned rg_zs_u_index(unsigned x, unsigned y)
{
    unsigned v = 0, i;

    for (i = 0; i < 4; i++) {
        unsigned xb = (x >> i) & 1, yb = (y >> i) & 1;

        v |= (xb ^ yb) << (2 * i) | yb << (2 * i + 1);
    }
    return v;
}

/*
 * OpenGL ES 3.0.6 section 2.13.1: a window z in [0, 1] held in an m-bit
 * fixed-point buffer is round(z * (2^m - 1)). "Z Internal Format" (fb word
 * 12 [17:16]: D16 0, D24 1, D32 2) is the precision of the tile buffer the
 * test compares in. D32 is a float buffer: the value is kept as it is.
 */
uint32_t rg_zs_quantize(const RgZs *zs, float z)
{
    z = z > 0.0f ? (z < 1.0f ? z : 1.0f) : 0.0f;       /* a NaN becomes 0 */
    if (zs->zbits == 32) {
        uint32_t u;

        memcpy(&u, &z, 4);
        return u;
    }
    return (uint32_t)lrint((double)z * (double)((1u << zs->zbits) - 1));
}

static float rg_zs_value(const RgZs *zs, uint32_t q)
{
    float z;

    if (zs->zbits == 32) {
        memcpy(&z, &q, 4);
        return z;
    }
    return (float)((double)q / (double)((1u << zs->zbits) - 1));
}

/* bytes per pixel of a "ZS Format" the model writes, 0 for the others */
static unsigned rg_zs_fmt_bytes(unsigned fmt)
{
    switch (fmt) {
    case ZS_D16:
        return 2;
    case ZS_D24X8:
    case ZS_D24S8:
    case ZS_D32:
    case ZS_D32_S8X24:
        return 4;
    default:
        return 0;
    }
}

static uint64_t rg_zs_addr(uint64_t base, uint32_t stride, unsigned block, unsigned bpp, unsigned x, unsigned y)
{
    if (block == BLOCK_TILED_U) {
        return base + (uint64_t)(y >> 4) * stride + ((uint64_t)(x >> 4) * 256 + rg_zs_u_index(x & 15, y & 15)) * bpp;
    }
    return base + (uint64_t)y * stride + (uint64_t)x * bpp;
}

/*
 * One 16x16 block of a Z or S target to or from "buf" (row-major, 16
 * pixels a row, bpp bytes each). A whole block moves in one transfer for
 * the interleaved layout (a block is 256 consecutive pixels) and one per
 * row for the linear one; a block cut by the image edge goes pixel by
 * pixel, so that nothing outside the image is written.
 */
static void rg_zs_block_io(RgGpuRender *r, unsigned as, uint64_t base, uint32_t stride, unsigned block, unsigned bpp,
                           unsigned bx, unsigned by, unsigned cols, unsigned rows, uint8_t *buf, bool write)
{
    uint8_t tmp[16 * 16 * 4];
    unsigned x, y;

    if (cols == 16 && rows == 16 && block == BLOCK_TILED_U) {
        uint64_t a = base + (uint64_t)by * stride + (uint64_t)bx * 256 * bpp;

        if (!write) {
            rg_render_rd(r, as, a, tmp, 256 * bpp);
        }
        for (y = 0; y < 16; y++) {
            for (x = 0; x < 16; x++) {
                uint8_t *t = tmp + rg_zs_u_index(x, y) * bpp, *b = buf + (y * 16 + x) * bpp;

                if (write) {
                    memcpy(t, b, bpp);
                } else {
                    memcpy(b, t, bpp);
                }
            }
        }
        if (write) {
            rg_render_wr(r, as, a, tmp, 256 * bpp);
        }
    } else if (cols == 16 && block != BLOCK_TILED_U) {
        for (y = 0; y < rows; y++) {
            uint64_t a = base + (uint64_t)(by * 16 + y) * stride + (uint64_t)bx * 16 * bpp;

            if (write) {
                rg_render_wr(r, as, a, buf + y * 16 * bpp, 16 * bpp);
            } else {
                rg_render_rd(r, as, a, buf + y * 16 * bpp, 16 * bpp);
            }
        }
    } else {
        for (y = 0; y < rows; y++) {
            for (x = 0; x < cols; x++) {
                uint64_t a = rg_zs_addr(base, stride, block, bpp, bx * 16 + x, by * 16 + y);

                if (write) {
                    rg_render_wr(r, as, a, buf + (y * 16 + x) * bpp, bpp);
                } else {
                    rg_render_rd(r, as, a, buf + (y * 16 + x) * bpp, bpp);
                }
            }
        }
    }
}

/*
 * The depth part of a ZS pixel as stored, and back.
 * inferred: the formats are laid out as gallium's pipe formats that
 * translate_zs_format() maps to them: Z16_UNORM (16-bit depth),
 * Z24X8_UNORM / Z24_UNORM_S8_UINT (depth in bits 0-23, stencil in bits
 * 24-31), Z32_FLOAT (float); the hardware enum names list the components
 * the same way. Depth is converted between the tile precision and the
 * stored precision through its [0, 1] value (section 2.13.1).
 */
static void rg_zs_pack(const RgZs *zs, unsigned fmt, uint32_t q, uint8_t s, uint8_t *p)
{
    float z = rg_zs_value(zs, q);
    uint32_t v;

    switch (fmt) {
    case ZS_D16:
        stw_le_p(p, (uint16_t)lrint((double)z * 65535.0));
        break;
    case ZS_D24X8:
    case ZS_D24S8:
        v = (uint32_t)lrint((double)z * 16777215.0);
        if (fmt == ZS_D24S8) {
            v |= (uint32_t)s << 24;
        }
        stl_le_p(p, v);
        break;
    default:                    /* D32, D32_S8X24 (depth plane) */
        memcpy(&v, &z, 4);
        stl_le_p(p, v);
        break;
    }
}

static void rg_zs_unpack(const RgZs *zs, unsigned fmt, const uint8_t *p, uint32_t *q, uint8_t *s)
{
    uint32_t v;
    float z;

    switch (fmt) {
    case ZS_D16:
        z = lduw_le_p(p) / 65535.0f;
        break;
    case ZS_D24X8:
    case ZS_D24S8:
        v = ldl_le_p(p);
        z = (float)((v & 0xffffff) / 16777215.0);
        if (fmt == ZS_D24S8) {
            *s = v >> 24;
        }
        break;
    default:
        v = ldl_le_p(p);
        memcpy(&z, &v, 4);
        break;
    }
    *q = rg_zs_quantize(zs, z);
}

/*
 * Set up the frame's buffer. "fb" is the "Framebuffer Parameters" (16
 * words), "ext" the "ZS CRC Extension" (16 words, all zero when there is
 * none):
 *   fb word 12: S Clear [7:0], S Write Enable [8], S Preload Enable [9],
 *   Z Internal Format [17:16], Z Write Enable [18], Z Preload Enable [19],
 *   has ZS/CRC extension [21]; fb word 13: Z Clear (float);
 *   ext word 3: ZS write format [3:0], ZS block format [7:4], ZS MSAA [9:8],
 *   S write format [19:16], S block format [23:20], S MSAA [25:24];
 *   ZS base words 4-5, row stride word 6; S base words 8-9, row stride 10.
 */
void rg_zs_begin(RgGpuRender *r, RgZs *zs, unsigned as, unsigned width, unsigned height, const uint32_t *fb,
                 const uint32_t *ext, bool pre_z, bool pre_s)
{
    unsigned zi = extract32(fb[12], 16, 2), i, x, y, bx, by;
    bool has_ext = fb[12] & BIT(21);
    uint32_t zq;
    float zc;

    memset(zs, 0, sizeof(*zs));
    zs->as = as;
    zs->width = width;
    zs->height = height;
    zs->zbits = zi == 0 ? 16 : zi == 1 ? 24 : 32;
    memcpy(&zc, &fb[13], 4);
    zq = rg_zs_quantize(zs, zc);
    zs->z = g_new(uint32_t, (size_t)width * height);
    zs->s = g_malloc((size_t)width * height);
    for (i = 0; i < width * height; i++) {
        zs->z[i] = zq;
    }
    memset(zs->s, extract32(fb[12], 0, 8), (size_t)width * height);

    zs->z_write = (fb[12] & BIT(18)) && has_ext;
    zs->s_write = (fb[12] & BIT(8)) && has_ext;
    zs->z_fmt = extract32(ext[3], 0, 4);
    zs->z_block = extract32(ext[3], 4, 4);
    zs->z_msaa = extract32(ext[3], 8, 2);
    zs->z_base = rg_w64(ext, 4);
    zs->z_stride = ext[6];
    zs->s_fmt = extract32(ext[3], 16, 4);
    zs->s_block = extract32(ext[3], 20, 4);
    zs->s_msaa = extract32(ext[3], 24, 2);
    zs->s_base = rg_w64(ext, 8);
    zs->s_stride = ext[10];
    zs->z_ok = has_ext && rg_zs_fmt_bytes(zs->z_fmt) && !zs->z_msaa &&
               (zs->z_block == BLOCK_LINEAR || zs->z_block == BLOCK_TILED_U);
    zs->s_ok = has_ext && zs->s_fmt == S_S8 && !zs->s_msaa &&
               (zs->s_block == BLOCK_LINEAR || zs->s_block == BLOCK_TILED_U);
    if ((zs->z_write && !zs->z_ok) || (zs->s_write && zs->z_fmt != ZS_D24S8 && !zs->s_ok)) {
        r->zs_unsupported++;
        qemu_log_mask(LOG_UNIMP, "rg34xxsp-gpu: depth/stencil target not written (ext word 3 0x%08x)\n", ext[3]);
    }

    /*
     * Preload from the targets: the descriptor's own "Z/S Preload Enable"
     * bits, or (pre_z, pre_s) Mesa's pre-frame shader for Z/S, which on v7
     * is how Mesa reloads an uncleared depth/stencil buffer (see
     * rg_frag_frame_shaders() in rg34xxsp-gpu-raster.c). With a combined
     * D24S8 target only the named part is taken over, the other keeps its
     * clear value (pan_fb_preload.c pan_preload_emit_rsd(): depth write only
     * when Z is reloaded, stencil only when S is).
     */
    pre_z = ((fb[12] & BIT(19)) || pre_z) && zs->z_ok;
    pre_s = ((fb[12] & BIT(9)) || pre_s) && (zs->z_fmt == ZS_D24S8 ? zs->z_ok : zs->s_ok);
    for (by = 0; by < DIV_ROUND_UP(height, 16) && (pre_z || pre_s) && !r->mem_err; by++) {
        for (bx = 0; bx < DIV_ROUND_UP(width, 16) && !r->mem_err; bx++) {
            unsigned bpp = rg_zs_fmt_bytes(zs->z_fmt), cols = MIN(16, width - bx * 16);
            unsigned rows = MIN(16, height - by * 16);
            uint8_t buf[16 * 16 * 4];

            if (pre_z || (pre_s && zs->z_fmt == ZS_D24S8)) {
                rg_zs_block_io(r, as, zs->z_base, zs->z_stride, zs->z_block, bpp, bx, by, cols, rows, buf, false);
                for (y = 0; y < rows; y++) {
                    for (x = 0; x < cols; x++) {
                        size_t pi = (size_t)(by * 16 + y) * width + bx * 16 + x;
                        uint32_t zv = zs->z[pi];
                        uint8_t sv = zs->s[pi];

                        rg_zs_unpack(zs, zs->z_fmt, buf + (y * 16 + x) * bpp, &zv, &sv);
                        if (pre_z) {
                            zs->z[pi] = zv;
                        }
                        if (pre_s && zs->z_fmt == ZS_D24S8) {
                            zs->s[pi] = sv;
                        }
                    }
                }
            }
            if (pre_s && zs->z_fmt != ZS_D24S8) {
                rg_zs_block_io(r, as, zs->s_base, zs->s_stride, zs->s_block, 1, bx, by, cols, rows, buf, false);
                for (y = 0; y < rows; y++) {
                    memcpy(&zs->s[(size_t)(by * 16 + y) * width + bx * 16], buf + y * 16, cols);
                }
            }
        }
    }
    if (pre_z || (pre_s && zs->z_fmt == ZS_D24S8)) {
        r->zs_preloaded++;
    }
}

/* Write the buffer back for the 16x16 blocks "want" names (same rule as the colour target) */
void rg_zs_end(RgGpuRender *r, RgZs *zs, const uint8_t *want, unsigned bw)
{
    unsigned bpp = rg_zs_fmt_bytes(zs->z_fmt), bx, by, x, y;
    bool zw = zs->z_write && zs->z_ok, sw = zs->s_write && zs->s_ok && zs->z_fmt != ZS_D24S8;

    if (zw || sw) {
        for (by = 0; by < DIV_ROUND_UP(zs->height, 16) && !r->mem_err; by++) {
            for (bx = 0; bx < bw && !r->mem_err; bx++) {
                unsigned cols = MIN(16, zs->width - bx * 16), rows = MIN(16, zs->height - by * 16);
                uint8_t zb[16 * 16 * 4], sb[16 * 16];

                if (!want[by * bw + bx]) {
                    continue;
                }

                for (y = 0; y < rows; y++) {
                    for (x = 0; x < cols; x++) {
                        size_t i = (size_t)(by * 16 + y) * zs->width + bx * 16 + x;

                        rg_zs_pack(zs, zs->z_fmt, zs->z[i], zs->s[i], zb + (y * 16 + x) * bpp);
                        sb[y * 16 + x] = zs->s[i];
                    }
                }
                if (zw) {
                    rg_zs_block_io(r, zs->as, zs->z_base, zs->z_stride, zs->z_block, bpp, bx, by, cols, rows, zb,
                                   true);
                }
                if (sw) {
                    rg_zs_block_io(r, zs->as, zs->s_base, zs->s_stride, zs->s_block, 1, bx, by, cols, rows, sb, true);
                }
            }
        }
        if (!r->mem_err) {
            r->zs_written++;
        }
    }
    g_free(zs->z);
    g_free(zs->s);
    zs->z = NULL;
    zs->s = NULL;
}

/*
 * The draw's depth/stencil state from the "Renderer State" (words 0-11):
 *   word 4 "Renderer Properties": pixel kill operation [22:21], ZS update
 *   operation [24:23] ("Pixel Kill": 0 force early, 1 strong early, 2 weak
 *   early, 3 force late);
 *   words 5-7: depth units, depth factor, depth bias clamp (floats);
 *   word 8 "Multisample, Misc": depth function [26:24], depth write mask
 *   [27], fixed-function near discard [28], far discard [29];
 *   word 9 "Stencil Mask, Misc": stencil write mask front [7:0], back
 *   [15:8], stencil enable [16], front-facing depth bias [28], back-facing
 *   depth bias [29];
 *   words 10/11 "Stencil" front/back: reference [7:0], mask [15:8],
 *   compare function [18:16], stencil fail [21:19], depth fail [24:22],
 *   depth pass [27:25].
 * "vp" is the "Viewport" (minimum Z word 4, maximum Z word 5).
 */
void rg_zs_draw_setup(RgZsDraw *zd, const uint32_t *rs, const uint32_t *vp)
{
    memset(zd, 0, sizeof(*zd));
    zd->kill = extract32(rs[4], 21, 2);
    zd->update = extract32(rs[4], 23, 2);
    memcpy(&zd->units, &rs[5], 4);
    memcpy(&zd->factor, &rs[6], 4);
    memcpy(&zd->clamp, &rs[7], 4);
    zd->zfunc = extract32(rs[8], 24, 3);
    zd->zwrite = rs[8] & BIT(27);
    zd->near_discard = rs[8] & BIT(28);
    zd->far_discard = rs[8] & BIT(29);
    zd->stencil = rs[9] & BIT(16);
    zd->swmask[0] = extract32(rs[9], 0, 8);
    zd->swmask[1] = extract32(rs[9], 8, 8);
    zd->bias[0] = rs[9] & BIT(28);
    zd->bias[1] = rs[9] & BIT(29);
    zd->st[0] = rs[10];
    zd->st[1] = rs[11];
    memcpy(&zd->minz, &vp[4], 4);
    memcpy(&zd->maxz, &vp[5], 4);
    zd->active = zd->zfunc != 7 || zd->zwrite || zd->stencil;
}

/* "Func": never, less, equal, lequal, greater, not equal, gequal, always */
static bool rg_zs_func(unsigned func, uint32_t a, uint32_t b, bool flt)
{
    int c;

    if (flt) {
        float fa, fb;

        memcpy(&fa, &a, 4);
        memcpy(&fb, &b, 4);
        c = fa < fb ? -1 : fa > fb ? 1 : 0;
    } else {
        c = a < b ? -1 : a > b ? 1 : 0;
    }
    switch (func) {
    case 0:
        return false;
    case 1:
        return c < 0;
    case 2:
        return c == 0;
    case 3:
        return c <= 0;
    case 4:
        return c > 0;
    case 5:
        return c != 0;
    case 6:
        return c >= 0;
    default:
        return true;
    }
}

/*
 * Section 4.1.4, table 4.1. "Stencil Op": keep 0, replace 1, zero 2,
 * invert 3, increment with wrap 4, decrement with wrap 5, increment with
 * saturation 6, decrement with saturation 7 (v7.xml "Incr Sat", "Decr Sat").
 */
static uint8_t rg_zs_sop(unsigned op, uint8_t s, uint8_t ref)
{
    switch (op) {
    case 1:
        return ref;
    case 2:
        return 0;
    case 3:
        return ~s;
    case 4:
        return s + 1;
    case 5:
        return s - 1;
    case 6:
        return s == 0xff ? s : s + 1;
    case 7:
        return s ? s - 1 : 0;
    default:
        return s;
    }
}

/*
 * Stencil test, then depth test (sections 4.1.4, 4.1.5) for the fragment at
 * (x, y) with window depth "zq" (already quantised, rg_zs_quantize()), and
 * the buffer updates. Returns true when the fragment passes both.
 */
bool rg_zs_test(RgGpuRender *r, RgZs *zs, const RgZsDraw *zd, int x, int y, uint32_t zq, bool front)
{
    size_t i = (size_t)y * zs->width + x;
    unsigned face = front ? 0 : 1;
    uint32_t st = zd->st[face];
    uint8_t ref = extract32(st, 0, 8), mask = extract32(st, 8, 8), s = zs->s[i], ns;
    unsigned op;
    bool pass;

    if (zd->stencil) {
        if (!rg_zs_func(extract32(st, 16, 3), ref & mask, s & mask, false)) {
            r->stencil_failed++;
            op = extract32(st, 19, 3);
            goto stencil_out;
        }
        r->stencil_passed++;
    }
    pass = rg_zs_func(zd->zfunc, zq, zs->z[i], zs->zbits == 32);
    if (zd->zfunc != 7) {
        if (pass) {
            r->depth_passed++;
        } else {
            r->depth_failed++;
        }
    }
    if (pass && zd->zwrite) {
        zs->z[i] = zq;
    }
    if (!zd->stencil) {
        return pass;
    }
    op = extract32(st, pass ? 25 : 22, 3);
    ns = rg_zs_sop(op, s, ref);
    zs->s[i] = (s & ~zd->swmask[face]) | (ns & zd->swmask[face]);
    return pass;

stencil_out:
    ns = rg_zs_sop(op, s, ref);
    zs->s[i] = (s & ~zd->swmask[face]) | (ns & zd->swmask[face]);
    return false;
}

/*
 * Polygon offset, section 3.6.2: o = m * factor + r * units, with m the
 * maximum depth slope of the triangle (the spec allows max(|dz/dx|,
 * |dz/dy|), used here) and r the minimum resolvable difference; the
 * result is clamped by the bias clamp when that is non-zero (EXT_polygon_
 * offset_clamp, which gallium's offset_clamp carries).
 * inferred: panfrost_z_depth_offset() hands the hardware 2 * units for a
 * fixed-point buffer and units unchanged for a float one ("hw will do this
 * at run time"), so the hardware's unit is taken as 2^-(n+1) for an n-bit
 * buffer, which makes the result units * 2^-n, the r of section 3.6.2 for a
 * fixed-point buffer; for the float buffer r = 2^(e - 23) with e the
 * largest exponent of the triangle's depths (section 3.6.2).
 */
float rg_zs_offset(const RgZs *zs, const RgZsDraw *zd, bool front, float dzdx, float dzdy, float zmax)
{
    float m, rr, o;
    int e;

    if (!zd->bias[front ? 0 : 1] || (!zd->units && !zd->factor)) {
        return 0.0f;
    }
    m = MAX(fabsf(dzdx), fabsf(dzdy));
    if (zs->zbits == 32) {
        frexpf(zmax, &e);
        rr = ldexpf(1.0f, e - 1 - 23);
    } else {
        rr = ldexpf(1.0f, -(int)zs->zbits - 1);
    }
    o = m * zd->factor + rr * zd->units;
    if (zd->clamp > 0.0f) {
        o = MIN(o, zd->clamp);
    } else if (zd->clamp < 0.0f) {
        o = MAX(o, zd->clamp);
    }
    return o;
}
