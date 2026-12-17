/*
 * Anbernic RG34XX-SP (Allwinner H700 / H616 family) machine:
 * Mali-G31 model, the fragment half of a draw call: triangle rasteriser,
 * fragment stage (varying interpolation, textures, shader run, blending)
 * and the write of the finished colour buffer to the render target.
 *
 * Runs at fragment-job time over the primitives rg34xxsp-gpu-decode.c kept
 * for the frame's tiler context. The whole frame is rendered into a host
 * buffer in the tile buffer's internal format (R8G8B8A8) and then written to
 * guest memory once; hardware does the same 16x16 pixels at a time, which
 * no guest can observe because the job completes only afterwards.
 *
 * Sources: Mesa (MIT) 25.2.8 src/panfrost/genxml/v7.xml for every
 * descriptor (named at each use), src/panfrost/lib/pan_desc.c, pan_blend.c
 * and gallium pan_cmdstream.c for how Mesa fills them,
 * src/panfrost/shared/pan_tiling.c for the u-interleaved layout,
 * src/panfrost/compiler/bifrost_compile.c and bi_opt_message_preload.c for
 * the fragment shader's register conventions; the OpenGL ES 3.0.6
 * specification for what the pipeline has to compute (sections named below).
 * No Mesa text or table is copied.
 *
 * Modelled: triangles (lists, strips, fans) with the top-left fill rule and
 * 8 bits of sub-pixel position, face culling, scissor, perspective-correct
 * varyings, 2D textures (level 0; nearest and linear; repeat, clamp to edge,
 * mirrored repeat; linear and u-interleaved layout; 8/16-bit normalised and
 * float formats, RGB565, RGB5A1, RGBA4, R8A8, A8; component orders RGBA,
 * BGRA, ARGB, ABGR, their alpha-is-one forms and the single-channel ones),
 * the fixed-function blend equation with the colour in f32 or f16
 * registers, one colour target of the 8-bit RGBA family.
 * Not modelled (a draw that needs it is dropped whole and counted): depth
 * and stencil tests, multisampling, alpha to coverage, blend shaders, sRGB
 * targets, more than one render target, mipmap selection (level 0 is used
 * and "approx-lod" counts it), anisotropy, border colours, cube/3D/array
 * textures, pre-frame shaders (Mesa's reload of an uncleared target; the
 * existing counter "frames-preload-dropped" counts them), near/far plane
 * clipping (a triangle with a vertex at 1/w <= 0 is rejected and counted in
 * "triangles-culled").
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

#define RG_FRAG_MAX_VARY        16
#define RG_FRAG_MAX_TEX         4
#define RG_FRAG_TEX_CACHE       32
#define RG_FRAG_MAX_TEX_DIM     4096

/* "Wrap Mode" */
#define WRAP_REPEAT             8
#define WRAP_CLAMP_TO_EDGE      9
#define WRAP_MIRRORED_REPEAT    12

/* one level-0 surface copied from guest memory, shared by the draws of a frame */
typedef struct RgTexData {
    uint64_t base;
    uint32_t w, h, pixfmt, layout, stride, bpp;
    uint8_t *data;
} RgTexData;

typedef struct RgTexUnit {
    const RgTexData *d;
    uint32_t swizzle;
    unsigned wrap_s, wrap_t;
    bool min_nearest, mag_nearest, normalized, cutoff_half, srgb;
} RgTexUnit;

typedef struct RgVarying {
    uint64_t base;              /* buffer pointer + record offset */
    uint32_t stride, pixfmt, bytes;
} RgVarying;

typedef struct RgFrag {
    RgGpuRender *r;
    unsigned as;

    /* frame */
    unsigned width, height;
    uint8_t *color;             /* width * height * 4: R, G, B, A */
    uint8_t *touched;           /* one byte per 16x16 block */
    unsigned bw, bh;
    unsigned tile;              /* "Effective Tile Size" in pixels */
    int clip_x0, clip_y0, clip_x1, clip_y1;     /* the job's bounds, inclusive */
    RgTexData texdata[RG_FRAG_TEX_CACHE];
    unsigned ntexdata;

    /* draw */
    RgBiShader *sh;
    uint64_t fau[RG_BI_MAX_FAU];
    uint32_t preload, msg[2];
    bool blend_f16;
    uint32_t blend0, equation;
    uint64_t blend_desc;
    unsigned nvary, ntex;
    RgVarying vary[RG_FRAG_MAX_VARY];
    RgTexUnit tex[RG_FRAG_MAX_TEX];
    int sc_x0, sc_y0, sc_x1, sc_y1;             /* scissor ∩ job bounds, inclusive */
    bool blend_unsupported;

    /* triangle */
    float pos[3][4];
    float vv[RG_FRAG_MAX_VARY][3][4];
    float grad[RG_FRAG_MAX_VARY][4];            /* ds/dx, dt/dx, ds/dy, dt/dy of components 0 and 1 */
    bool grad_valid[RG_FRAG_MAX_VARY];

    /* pixel */
    int px, py;
    float l[3];                 /* perspective-correct weights of the three vertices */
    uint32_t written;
} RgFrag;

static uint8_t rg_u_order[16][16];

/*
 * pan_tiling.c: inside a 16x16 block the pixel (x, y) is stored at the
 * position whose bits are, from the top, y3, x3^y3, y2, x2^y2, y1, x1^y1,
 * y0, x0^y0.
 */
static void rg_u_order_init(void)
{
    unsigned x, y, i;

    if (rg_u_order[0][1]) {
        return;
    }
    for (y = 0; y < 16; y++) {
        for (x = 0; x < 16; x++) {
            unsigned v = 0;

            for (i = 0; i < 4; i++) {
                unsigned xb = (x >> i) & 1, yb = (y >> i) & 1;

                v |= (xb ^ yb) << (2 * i) | yb << (2 * i + 1);
            }
            rg_u_order[y][x] = v;
        }
    }
}

/* ---- textures ---- */

/* OpenGL ES 3.0.6 section 3.8.16, sRGB texture colour conversion */
static float rg_srgb_to_linear(float c)
{
    return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f);
}

/*
 * A texel as R, G, B, A floats before the descriptor's swizzle.
 * inferred: the packed 16-bit formats hold their first component in the
 * least significant bits (RGB565: R bits 0-4, G 5-10, B 11-15; RGB5 A1:
 * 5, 5, 5, 1; RGBA4: four nibbles), as the names in v7.xml list them from
 * the low end for the byte formats.
 */
static bool rg_texel_decode(uint32_t pixfmt, const uint8_t *p, float out[4])
{
    unsigned fmt = extract32(pixfmt, 12, 8), order = pixfmt & 0xfff;
    float c[4] = { 0, 0, 0, 1 };
    uint16_t v;

    switch (fmt) {
    case 64:                    /* RGB565 */
        v = lduw_le_p(p);
        c[0] = extract32(v, 0, 5) / 31.0f;
        c[1] = extract32(v, 5, 6) / 63.0f;
        c[2] = extract32(v, 11, 5) / 31.0f;
        break;
    case 65:                    /* RGB5 A1 UNORM */
        v = lduw_le_p(p);
        c[0] = extract32(v, 0, 5) / 31.0f;
        c[1] = extract32(v, 5, 5) / 31.0f;
        c[2] = extract32(v, 10, 5) / 31.0f;
        c[3] = extract32(v, 15, 1);
        break;
    case 186:                   /* RGBA4 UNORM */
        v = lduw_le_p(p);
        c[0] = extract32(v, 0, 4) / 15.0f;
        c[1] = extract32(v, 4, 4) / 15.0f;
        c[2] = extract32(v, 8, 4) / 15.0f;
        c[3] = extract32(v, 12, 4) / 15.0f;
        break;
    case 24:                    /* R8A8 UNORM: pan_format.c uses it, order RRRA, for luminance-alpha */
        c[0] = p[0] / 255.0f;
        c[3] = p[1] / 255.0f;
        break;
    case 26:                    /* A8 UNORM */
        c[3] = p[0] / 255.0f;
        break;
    default:
        if (!rg_render_fetch(pixfmt & ~0xfffu, p, c)) {
            return false;
        }
        break;
    }
    /*
     * v7.xml "RGB Component Order". pan_format.c gives the meaning: gallium's
     * B8G8R8A8 (first stored component blue) is "BGRA", A4B4G4R4 is "ABGR",
     * A4R4G4B4 is "ARGB": the name lists what the stored components are, in
     * storage order. Bit 4 (RGB1, BGR1, 1RGB, 1BGR) reads alpha as one.
     */
    switch (order & ~16u) {
    case 0:                     /* RGBA */
        out[0] = c[0];
        out[1] = c[1];
        out[2] = c[2];
        out[3] = c[3];
        break;
    case 4:                     /* BGRA */
        out[0] = c[2];
        out[1] = c[1];
        out[2] = c[0];
        out[3] = c[3];
        break;
    case 8:                     /* ARGB */
        out[0] = c[1];
        out[1] = c[2];
        out[2] = c[3];
        out[3] = c[0];
        break;
    case 12:                    /* ABGR */
        out[0] = c[3];
        out[1] = c[2];
        out[2] = c[1];
        out[3] = c[0];
        break;
    default:
        /* the single-channel orders: RRRR 226, RRR1 227, RRRA 228, 000A 229, 0001 230, 0000 231 */
        if (order < 226 || order > 231) {
            return false;
        }
        out[0] = out[1] = out[2] = order <= 228 ? c[0] : 0.0f;
        out[3] = order == 226 ? c[0] : order == 227 || order == 230 ? 1.0f : order == 231 ? 0.0f : c[3];
        return true;
    }
    if (order & 16) {
        out[3] = 1.0f;
    }
    return true;
}

static unsigned rg_texel_bytes(uint32_t pixfmt)
{
    unsigned fmt = extract32(pixfmt, 12, 8);

    if (fmt == 64 || fmt == 65 || fmt == 186 || fmt == 24) {
        return 2;
    }
    if (fmt == 26) {
        return 1;
    }
    return fmt == 94 ? 0 : rg_render_format_bytes(pixfmt);
}

static inline void rg_texel(RgFrag *f, const RgTexUnit *u, int x, int y, float out[4])
{
    const RgTexData *d = u->d;
    const uint8_t *p;

    if (d->layout == 1) {
        p = d->data + (size_t)(y >> 4) * d->stride + ((size_t)(x >> 4) * 256 + rg_u_order[y & 15][x & 15]) * d->bpp;
    } else {
        p = d->data + (size_t)y * d->stride + (size_t)x * d->bpp;
    }
    f->r->texels++;
    if (extract32(d->pixfmt, 0, 20) == (187 << 12)) {  /* RGBA8 UNORM, order RGBA: the common case */
        out[0] = p[0] / 255.0f;
        out[1] = p[1] / 255.0f;
        out[2] = p[2] / 255.0f;
        out[3] = p[3] / 255.0f;
    } else {
        rg_texel_decode(d->pixfmt, p, out);    /* the format was checked when the texture was loaded */
    }
    if (u->srgb) {
        out[0] = rg_srgb_to_linear(out[0]);
        out[1] = rg_srgb_to_linear(out[1]);
        out[2] = rg_srgb_to_linear(out[2]);
    }
}

/* OpenGL ES 3.0.6 section 3.8.7, table 3.19: wrap a texel index */
static inline int rg_wrap(int i, int n, unsigned mode)
{
    switch (mode) {
    case WRAP_REPEAT:
        i %= n;
        return i < 0 ? i + n : i;
    case WRAP_MIRRORED_REPEAT:
        i %= 2 * n;
        if (i < 0) {
            i += 2 * n;
        }
        return i < n ? i : 2 * n - 1 - i;
    default:
        return i < 0 ? 0 : i >= n ? n - 1 : i;
    }
}

/*
 * Sample level 0 at (s, t). OpenGL ES 3.0.6 section 3.8.10: nearest takes
 * the texel i = floor(u), linear the texels floor(u - 1/2) and the next with
 * weights frac(u - 1/2), where u = s * width; section 3.8.11 for
 * magnification. The texture's swizzle (v7.xml "Texture": three bits per
 * output channel, "Channel" values R G B A 0 1) is applied last.
 */
static void rg_sample(RgFrag *f, const RgTexUnit *u, float s, float t, bool minify, uint32_t *out)
{
    const RgTexData *d = u->d;
    bool nearest = minify ? u->min_nearest : u->mag_nearest;
    float c[6], px[4];
    unsigned k;

    if (u->normalized) {
        s *= d->w;
        t *= d->h;
    }
    if (!isfinite(s) || !isfinite(t)) {
        s = t = 0;
    }
    if (nearest) {
        rg_texel(f, u, rg_wrap((int)floorf(s), d->w, u->wrap_s), rg_wrap((int)floorf(t), d->h, u->wrap_t), c);
    } else {
        float fs = s - 0.5f, ft = t - 0.5f, a, b, c00[4], c10[4], c01[4], c11[4];
        int i0 = (int)floorf(fs), j0 = (int)floorf(ft);
        int x0 = rg_wrap(i0, d->w, u->wrap_s), x1 = rg_wrap(i0 + 1, d->w, u->wrap_s);
        int y0 = rg_wrap(j0, d->h, u->wrap_t), y1 = rg_wrap(j0 + 1, d->h, u->wrap_t);

        a = fs - i0;
        b = ft - j0;
        rg_texel(f, u, x0, y0, c00);
        rg_texel(f, u, x1, y0, c10);
        rg_texel(f, u, x0, y1, c01);
        rg_texel(f, u, x1, y1, c11);
        for (k = 0; k < 4; k++) {
            c[k] = (1 - a) * (1 - b) * c00[k] + a * (1 - b) * c10[k] + (1 - a) * b * c01[k] + a * b * c11[k];
        }
    }
    c[4] = 0.0f;
    c[5] = 1.0f;
    for (k = 0; k < 4; k++) {
        unsigned ch = (u->swizzle >> (3 * k)) & 7;

        px[k] = ch < 6 ? c[ch] : 0.0f;
    }
    memcpy(out, px, 16);
}

/*
 * Fetch (once per frame) the level-0 surface of a "Texture" (v7.xml, 32
 * bytes): dimension [5:4] and pixel format [31:10] of word 0, width - 1 /
 * height - 1 in word 1, swizzle [11:0], texel ordering [15:12], levels - 1
 * [20:16] of word 2, sample count [15:13] of word 3, address of the surface
 * array in words 4-5, array size - 1 in word 6; "Surface With Stride" (16
 * bytes): pointer, row stride. pan_texture.c puts level 0 first.
 * Row stride of the u-interleaved layout: bytes per row of 16x16 blocks.
 */
static const RgTexData *rg_tex_load(RgFrag *f, const uint32_t *tex, const char **why)
{
    RgGpuRender *r = f->r;
    uint32_t surf[4], pixfmt = extract32(tex[0], 10, 22);
    unsigned w = extract32(tex[1], 0, 16) + 1, h = extract32(tex[1], 16, 16) + 1;
    unsigned layout = extract32(tex[2], 12, 4), bpp = rg_texel_bytes(pixfmt), i;
    float probe[4];
    uint8_t zero[16] = {};
    RgTexData *d;
    size_t size;

    if (extract32(tex[0], 4, 2) != 2 || extract32(tex[3], 13, 3) || extract32(tex[6], 0, 16) ||
        (layout != 1 && layout != 2)) {
        *why = "texture is not a plain 2D one (cube, 3D, array, multisampled or AFBC)";
        return NULL;
    }
    if (!bpp || !rg_texel_decode(pixfmt, zero, probe)) {
        *why = "texture format";
        return NULL;
    }
    if (w > RG_FRAG_MAX_TEX_DIM || h > RG_FRAG_MAX_TEX_DIM) {
        *why = "texture larger than the model's limit";
        return NULL;
    }
    rg_render_rd32(r, f->as, rg_w64(tex, 4), surf, 4);
    for (i = 0; i < f->ntexdata; i++) {
        d = &f->texdata[i];
        if (d->base == rg_w64(surf, 0) && d->w == w && d->h == h && d->pixfmt == pixfmt && d->layout == layout &&
            d->stride == surf[2]) {
            return d;
        }
    }
    if (f->ntexdata == RG_FRAG_TEX_CACHE) {
        *why = "more distinct textures in one frame than the model keeps";
        return NULL;
    }
    d = &f->texdata[f->ntexdata];
    d->base = rg_w64(surf, 0);
    d->w = w;
    d->h = h;
    d->pixfmt = pixfmt;
    d->layout = layout;
    d->stride = surf[2];
    d->bpp = bpp;
    if (layout == 1) {
        if (d->stride < DIV_ROUND_UP(w, 16) * 256 * bpp) {
            *why = "texture row stride";
            return NULL;
        }
        size = (size_t)DIV_ROUND_UP(h, 16) * d->stride;
    } else {
        if (d->stride < w * bpp) {
            *why = "texture row stride";
            return NULL;
        }
        size = (size_t)h * d->stride;
    }
    d->data = g_malloc(size);
    rg_render_rd(r, f->as, d->base, d->data, size);
    f->ntexdata++;
    return d;
}

/* ---- fragment thread callbacks ---- */

static inline void rg_interp(const RgFrag *f, unsigned vi, unsigned n, float *out)
{
    unsigned k;

    for (k = 0; k < n; k++) {
        out[k] = f->l[0] * f->vv[vi][0][k] + f->l[1] * f->vv[vi][1][k] + f->l[2] * f->vv[vi][2][k];
    }
}

/*
 * A float vector into registers: f32, one component per register, or f16,
 * two per register with the lower-numbered component in the low half
 * (bifrost_compile.c bi_emit_load_vary()/bi_emit_split_i32() take 16-bit
 * components apart in that order).
 */
static int rg_frag_pack(unsigned regfmt, const float *v, unsigned ncomp, uint32_t *out)
{
    unsigned k;

    if (regfmt == RG_BI_F32) {
        memcpy(out, v, 4 * ncomp);
    } else if (regfmt == RG_BI_F16) {
        for (k = 0; k < ncomp; k++) {
            if (!(k & 1)) {
                out[k / 2] = 0;
            }
            out[k / 2] |= (uint32_t)rg_float_to_half(v[k]) << (16 * (k & 1));
        }
    } else {
        return RG_BI_UNSUPPORTED;
    }
    return RG_BI_OK;
}

static int rg_frag_ld_var(RgBiThread *t, unsigned index, unsigned regfmt, unsigned ncomp, uint32_t *out)
{
    RgFrag *f = t->stage;
    float v[4];

    if (index >= f->nvary) {
        return RG_BI_UNSUPPORTED;
    }
    rg_interp(f, index, ncomp, v);
    return rg_frag_pack(regfmt, v, ncomp, out);
}

/*
 * Is the texture minified here? Only asked when the sampler's two filters
 * differ. inferred/approximation: the level of detail comes from the screen
 * gradients of the coordinate over the triangle, taken as affine (no
 * perspective term, one value per triangle), OpenGL ES 3.0.6 section 3.8.10
 * equations 3.21 and 3.22; minified when lambda is above the sampler's
 * magnify cutoff (v7.xml "Magnify cutoff": 0.5 when set, else 0).
 */
static bool rg_frag_minify(RgFrag *f, unsigned vi, const RgTexUnit *u)
{
    float sx, sy, rho;

    if (u->min_nearest == u->mag_nearest) {
        return false;
    }
    if (!f->grad_valid[vi]) {
        float x0 = f->pos[0][0], y0 = f->pos[0][1];
        float x1 = f->pos[1][0] - x0, y1 = f->pos[1][1] - y0, x2 = f->pos[2][0] - x0, y2 = f->pos[2][1] - y0;
        float det = x1 * y2 - x2 * y1;
        unsigned k;

        for (k = 0; k < 2; k++) {
            float a1 = f->vv[vi][1][k] - f->vv[vi][0][k], a2 = f->vv[vi][2][k] - f->vv[vi][0][k];

            f->grad[vi][k] = det ? (a1 * y2 - a2 * y1) / det : 0;
            f->grad[vi][2 + k] = det ? (a2 * x1 - a1 * x2) / det : 0;
        }
        f->grad_valid[vi] = true;
    }
    sx = u->normalized ? u->d->w : 1;
    sy = u->normalized ? u->d->h : 1;
    rho = MAX(hypotf(f->grad[vi][0] * sx, f->grad[vi][1] * sy), hypotf(f->grad[vi][2] * sx, f->grad[vi][3] * sy));
    return rho > (u->cutoff_half ? 1.41421356f : 1.0f);
}

static int rg_frag_var_tex(RgBiThread *t, unsigned varying, unsigned texture, bool zero_lod, unsigned regfmt,
                           uint32_t *out)
{
    RgFrag *f = t->stage;
    float st[2], rgba[4];
    uint32_t bits[4];

    if (varying >= f->nvary || texture >= f->ntex) {
        return RG_BI_UNSUPPORTED;
    }
    rg_interp(f, varying, 2, st);
    rg_sample(f, &f->tex[texture], st[0], st[1], rg_frag_minify(f, varying, &f->tex[texture]), bits);
    memcpy(rgba, bits, 16);
    return rg_frag_pack(regfmt, rgba, 4, out);
}

/*
 * ATEST. bifrost_compile.c (bi_emit_atest(), bi_skip_atest()) gives its
 * purpose: it is where alpha-to-coverage is applied and where a late
 * depth/stencil update is triggered; a shader may leave it out when early Z
 * is forced, alpha to coverage is off and the shader does not write
 * coverage. The model drops draws with alpha to coverage, depth or stencil
 * before a thread runs, so what is left of ATEST is to hand the coverage
 * through.
 */
static int rg_frag_atest(RgBiThread *t, uint32_t coverage, uint32_t alpha, uint32_t *out)
{
    *out = coverage;
    return RG_BI_OK;
}

/*
 * BLEND with the fixed-function unit. v7.xml:
 *   "Internal Blend" (the 64-bit descriptor the shader passes): mode [1:0]
 *   (0 shader, 1 opaque, 2 fixed-function, 3 off), render target [19:16],
 *   "Internal Conversion" in the high word (memory format [21:0], register
 *   format [26:24]);
 *   "Blend": enable [9], blend constant [31:16] of word 0, "Blend Equation"
 *   in word 1: RGB function [11:0], alpha function [23:12], colour mask
 *   [31:28]; "Blend Function": result = A + B * C with A [1:0] (1 zero,
 *   2 source, 3 destination), negate A [3], B [5:4] (0 source minus
 *   destination, 1 source plus destination, 2 source, 3 destination), negate
 *   B [7], C [10:8] (1 zero, 2 source, 3 destination, 4 twice source,
 *   5 source alpha, 6 destination alpha, 7 constant), invert C [11].
 * The arithmetic follows OpenGL ES 3.0.6 section 4.1.7: source and
 * destination are clamped to [0, 1] for a normalised target, the result is
 * clamped and converted with section 2.1.6.1 (round to nearest).
 * inferred: "opaque" is the same equation without the destination read
 * (Mesa sets it when the equation is "source"), so the equation is used for
 * both modes; the blend constant is a 16-bit normalised value.
 */
static int rg_frag_blend(RgBiThread *t, uint32_t coverage, uint64_t desc, const uint32_t *rgba)
{
    RgFrag *f = t->stage;
    uint8_t *dp = f->color + 4 * ((size_t)f->py * f->width + f->px);
    float src[4], dst[4], cst = extract32(f->blend0, 16, 16) / 65535.0f;
    unsigned k;

    if (desc != f->blend_desc || f->blend_unsupported) {
        return RG_BI_UNSUPPORTED;       /* another render target's descriptor, or see rg_frag_setup() */
    }
    if (!coverage || (desc & 3) == 3 || !(f->blend0 & BIT(9))) {
        return RG_BI_OK;
    }
    if (f->blend_f16) {                 /* four f16 in two registers, component 0 in the low half */
        for (k = 0; k < 4; k++) {
            src[k] = rg_half_to_float(rgba[k / 2] >> (16 * (k & 1)));
        }
    } else {
        memcpy(src, rgba, 16);
    }
    for (k = 0; k < 4; k++) {
        src[k] = src[k] > 0.0f ? (src[k] < 1.0f ? src[k] : 1.0f) : 0.0f;       /* a NaN becomes 0 */
        dst[k] = dp[k] / 255.0f;
    }
    for (k = 0; k < 4; k++) {
        unsigned fn = extract32(f->equation, k == 3 ? 12 : 0, 12);
        float a, b, c, res;

        if (!(f->equation & BIT(28 + k))) {
            continue;
        }
        a = (fn & 3) == 2 ? src[k] : (fn & 3) == 3 ? dst[k] : 0.0f;
        if (fn & BIT(3)) {
            a = -a;
        }
        switch (extract32(fn, 4, 2)) {
        case 0:
            b = src[k] - dst[k];
            break;
        case 1:
            b = src[k] + dst[k];
            break;
        case 2:
            b = src[k];
            break;
        default:
            b = dst[k];
            break;
        }
        if (fn & BIT(7)) {
            b = -b;
        }
        switch (extract32(fn, 8, 3)) {
        case 2:
            c = src[k];
            break;
        case 3:
            c = dst[k];
            break;
        case 4:
            c = 2.0f * src[k];
            break;
        case 5:
            c = src[3];
            break;
        case 6:
            c = dst[3];
            break;
        case 7:
            c = cst;
            break;
        default:
            c = 0.0f;
            break;
        }
        if (fn & BIT(11)) {
            c = 1.0f - c;
        }
        res = a + b * c;
        res = res > 0.0f ? (res < 1.0f ? res : 1.0f) : 0.0f;
        dp[k] = (uint8_t)(res * 255.0f + 0.5f);
    }
    f->written++;
    return RG_BI_OK;
}

/* ---- draw setup ---- */

/*
 * Read everything a draw's fragment threads need, so that no thread touches
 * guest memory. Returns false when the draw is dropped (counted here).
 * "Renderer State" (v7.xml, 64 bytes, followed by one 16-byte "Blend" per
 * render target, pan_cmdstream.c): shader in words 0-1, sampler / texture
 * count in word 2, varying count [31:16] of word 3, "Multisample, Misc" in
 * word 8 (depth function [26:24], 7 = always), "Stencil Mask, Misc" in word
 * 9 (stencil enable [16], alpha to coverage [17]), "Preload" in word 12
 * (fragment: coverage [7], primitive id [9], primitive flags [10], fragment
 * position [11], sample mask/id [13]; uniform count [21:15]), the two
 * "Message Preload" halves in word 15.
 */
static bool rg_frag_setup(RgFrag *f, const RgGpuKeptDraw *d)
{
    RgGpuRender *r = f->r;
    RgBiThread why = {};
    uint32_t rs[20], vp[8];
    unsigned i, nsmp;
    int e;

    f->as = d->as;
    f->sh = NULL;
    rg_render_rd32(r, f->as, rg_w64(d->draw, DRAW_STATE), rs, 20);
    rg_render_rd32(r, f->as, rg_w64(d->draw, DRAW_VIEWPORT), vp, 8);
    if (r->mem_err) {
        return false;
    }
    nsmp = extract32(rs[2], 0, 16);
    f->ntex = extract32(rs[2], 16, 16);
    f->nvary = extract32(rs[3], 16, 16);
    f->preload = rs[12];
    f->msg[0] = extract32(rs[15], 0, 16);
    f->msg[1] = extract32(rs[15], 16, 16);
    f->blend0 = rs[16];
    f->equation = rs[17];
    f->blend_desc = rg_w64(rs, 18);

    if (extract32(rs[8], 24, 3) != 7 || (rs[9] & (BIT(16) | BIT(17)))) {
        rg_render_drop(r, RG_DROP_STATE, "depth function %u, stencil %u, alpha to coverage %u",
                       extract32(rs[8], 24, 3), extract32(rs[9], 16, 1), extract32(rs[9], 17, 1));
        return false;
    }
    if (rs[16] & (BIT(8) | BIT(10))) {
        rg_render_drop(r, RG_DROP_STATE, "alpha to one or sRGB blending (blend word 0x%08x)", rs[16]);
        return false;
    }
    /*
     * A blend shader (mode 0) would be called by BLEND; a conversion other
     * than float registers to the 8-bit tile buffer (format 237 "RGBA8 TB")
     * is not modelled. Either is only an error if the shader reaches BLEND
     * with a live sample, and then every thread of the draw fails alike.
     */
    f->blend_unsupported = (rs[18] & 3) == 0 || extract32(rs[18], 16, 4) != 0 ||
                           ((rs[18] & 3) != 3 && (extract32(rs[19], 12, 8) != 237 || extract32(rs[19], 24, 3) > 1));
    f->blend_f16 = extract32(rs[19], 24, 3) == 0;      /* v7.xml "Register File Format": F16 0, F32 1 */
    if (f->blend_unsupported) {
        rg_render_drop(r, RG_DROP_SHADER, "blend shader or blend conversion (internal blend 0x%08x 0x%08x)", rs[18],
                       rs[19]);
        return false;
    }
    if (f->preload & (BIT(9) | BIT(10) | BIT(11) | BIT(13))) {
        rg_render_drop(r, RG_DROP_SHADER, "fragment preload 0x%08x (primitive id/flags, position, sample)",
                       f->preload);
        return false;
    }
    if (f->nvary > RG_FRAG_MAX_VARY || f->ntex > RG_FRAG_MAX_TEX || nsmp > RG_FRAG_MAX_TEX) {
        rg_render_drop(r, RG_DROP_LIMIT, "%u varyings, %u textures, %u samplers", f->nvary, f->ntex, nsmp);
        return false;
    }
    for (i = 0; i < 2; i++) {
        unsigned type = f->msg[i] & 0xf;

        /* "LD_VAR Preload": register format [10:9] (0 = F32, 1 = F16); "VAR_TEX Preload": the same field */
        if (type > 2 || (type && extract32(f->msg[i], 9, 2) > 1)) {
            rg_render_drop(r, RG_DROP_SHADER, "message preload 0x%04x", f->msg[i]);
            return false;
        }
    }

    /* "Attribute" / "Attribute Buffer" records of the varyings (layout: rg34xxsp-gpu-decode.c) */
    for (i = 0; i < f->nvary; i++) {
        uint32_t a[2], b[4];

        rg_render_rd32(r, f->as, rg_w64(d->draw, DRAW_VARYS) + 8 * i, a, 2);
        rg_render_rd32(r, f->as, rg_w64(d->draw, DRAW_VARY_BUFS) + 16 * extract32(a[0], 0, 9), b, 4);
        f->vary[i].pixfmt = extract32(a[0], 10, 22);
        f->vary[i].bytes = rg_render_format_bytes(f->vary[i].pixfmt);
        f->vary[i].base = (rg_w64(b, 0) & 0x00ffffffffffffc0ULL) + (int64_t)(int32_t)a[1];
        f->vary[i].stride = b[2];
        if (r->mem_err) {
            return false;
        }
        if ((b[0] & 0x3f) != 1 || !f->vary[i].bytes || f->vary[i].bytes > 16 ||
            extract32(f->vary[i].pixfmt, 12, 8) == 94) {
            rg_render_drop(r, RG_DROP_FORMAT, "varying %u: buffer type %u, format 0x%06x (special varyings such as "
                           "the fragment or point coordinate are not modelled)", i, b[0] & 0x3f, f->vary[i].pixfmt);
            return false;
        }
    }

    /* "Texture" and "Sampler" (v7.xml); texture i is used with sampler i */
    for (i = 0; i < f->ntex; i++) {
        uint32_t tex[8], smp[4];
        const char *why_tex = NULL;
        RgTexUnit *u = &f->tex[i];

        rg_render_rd32(r, f->as, rg_w64(d->draw, DRAW_TEXTURES) + 32 * i, tex, 8);
        rg_render_rd32(r, f->as, rg_w64(d->draw, DRAW_SAMPLERS) + 32 * MIN(i, nsmp ? nsmp - 1 : 0), smp, 4);
        if (r->mem_err) {
            return false;
        }
        u->d = nsmp ? rg_tex_load(f, tex, &why_tex) : NULL;
        if (r->mem_err) {
            return false;
        }
        /* "Sampler" word 0: wrap T [15:12], wrap S [19:16], sRGB override [22], normalised coordinates
         * [25], minify nearest [27], magnify nearest [28], magnify cutoff [29], mipmap mode [31:30] */
        u->wrap_t = extract32(smp[0], 12, 4);
        u->wrap_s = extract32(smp[0], 16, 4);
        u->normalized = smp[0] & BIT(25);
        u->min_nearest = smp[0] & BIT(27);
        u->mag_nearest = smp[0] & BIT(28);
        u->cutoff_half = smp[0] & BIT(29);
        u->swizzle = extract32(tex[2], 0, 12);
        u->srgb = (extract32(tex[0], 10, 22) & BIT(20)) && !(smp[0] & BIT(22));
        if (!u->d) {
            rg_render_drop(r, RG_DROP_FORMAT, "texture %u: %s (words 0x%08x 0x%08x 0x%08x)", i,
                           why_tex ? why_tex : "no sampler", tex[0], tex[1], tex[2]);
            return false;
        }
        if ((u->wrap_s != WRAP_REPEAT && u->wrap_s != WRAP_CLAMP_TO_EDGE && u->wrap_s != WRAP_MIRRORED_REPEAT) ||
            (u->wrap_t != WRAP_REPEAT && u->wrap_t != WRAP_CLAMP_TO_EDGE && u->wrap_t != WRAP_MIRRORED_REPEAT)) {
            rg_render_drop(r, RG_DROP_STATE, "texture %u: wrap modes %u/%u", i, u->wrap_s, u->wrap_t);
            return false;
        }
        if (extract32(tex[2], 16, 5) && extract32(smp[0], 30, 2) != 1) {
            /* a mipmapped texture with a mipmapping sampler: level 0 is used */
            if (!r->approx_lod++) {
                qemu_log_mask(LOG_UNIMP, "rg34xxsp-gpu: mipmap selection not modelled, level 0 used\n");
            }
        }
    }
    for (i = 0; i < 2; i++) {
        unsigned vi = (f->msg[i] & 0xf) == 2 ? extract32(f->msg[i], 4, 3) : extract32(f->msg[i], 4, 5);

        if ((f->msg[i] & 0xf) && (vi >= f->nvary ||
                                  ((f->msg[i] & 0xf) == 2 && extract32(f->msg[i], 7, 2) >= f->ntex))) {
            rg_render_drop(r, RG_DROP_SHADER, "message preload 0x%04x names a missing varying or texture", f->msg[i]);
            return false;
        }
    }

    /* push uniforms */
    i = extract32(f->preload, 15, 7);
    rg_render_rd(r, f->as, rg_w64(d->draw, DRAW_PUSH), f->fau, 8 * i);
    while (i--) {
        f->fau[i] = le64_to_cpu(f->fau[i]);
    }

    /* "Viewport": scissor minimum x [15:0], y [31:16] of word 6, maximum (inclusive) in word 7 */
    f->sc_x0 = MAX(f->clip_x0, (int)extract32(vp[6], 0, 16));
    f->sc_y0 = MAX(f->clip_y0, (int)extract32(vp[6], 16, 16));
    f->sc_x1 = MIN(f->clip_x1, (int)extract32(vp[7], 0, 16));
    f->sc_y1 = MIN(f->clip_y1, (int)extract32(vp[7], 16, 16));

    f->sh = rg_bi_shader_load(r, f->as, rg_w64(rs, 0) & ~0xfULL, &e, &why);
    if (!f->sh) {
        if (e > 0) {
            r->mem_err = e;
        } else {
            rg_render_bi_err(r, e, &why, "fragment shader");
        }
        return false;
    }
    return !r->mem_err;
}

/* ---- rasteriser ---- */

/*
 * One triangle. Positions are what the vertex shader stored: x, y in
 * framebuffer pixels (row 0 is the first row in memory), z, and 1/w.
 *
 * OpenGL ES 3.0.6 section 3.6.1: a fragment is produced when its centre
 * (x + 1/2, y + 1/2) is inside the polygon; for centres exactly on an edge
 * the rule must give the fragment to exactly one of two triangles sharing
 * the edge. The rule used is top-left: an edge owns its points when the
 * interior is below it (horizontal edge) or to its right.
 * inferred: that this is what the framebuffer's "Tie-Break Rule" value
 * MINUS_180_IN_0_OUT (the one Mesa sets, pan_desc.c) selects; other values
 * are counted in "tie-break-other" and drawn with the same rule.
 * Section 3.6.1 also defines the face: the sign of the area, with the
 * descriptor's "front face CCW" (Draw word 0 bit 5, pan_jm.c: gallium's
 * front_ccw, which is expressed in framebuffer coordinates).
 * Varyings: section 3.6.1 equation 3.9, f = sum(a_i f_i / w_i) /
 * sum(a_i / w_i) with a_i the screen-space barycentric coordinates.
 * Sub-pixel precision: 8 bits (section 3.6.1 requires at least 4, see
 * SUBPIXEL_BITS; the position format's 1/256 snap is where 8 comes from).
 */
static int rg_frag_triangle(RgFrag *f, const RgGpuKeptDraw *d, RgBiThread *t, const uint32_t idx[3])
{
    RgGpuRender *r = f->r;
    uint64_t pos_base = rg_w64(d->draw, DRAW_POSITION);
    int64_t X[3], Y[3], area, E0[3], dx[3], dy[3];
    int bias[3], x0, x1, y0, y1, x, y;
    unsigned o[3] = { 0, 1, 2 }, i, k;
    uint8_t raw[16];
    bool front, shaded = false;
    double inv_area;

    r->triangles_in++;
    for (i = 0; i < 3; i++) {
        uint32_t p[4];

        rg_render_rd32(r, f->as, pos_base + 16ULL * idx[i], p, 4);
        memcpy(f->pos[i], p, 16);
        if (!isfinite(f->pos[i][0]) || !isfinite(f->pos[i][1]) || !isfinite(f->pos[i][3]) || f->pos[i][3] <= 0 ||
            fabsf(f->pos[i][0]) > 1e6f || fabsf(f->pos[i][1]) > 1e6f) {
            r->triangles_culled++;
            return 0;
        }
        X[i] = lrintf(f->pos[i][0] * 256.0f);
        Y[i] = lrintf(f->pos[i][1] * 256.0f);
    }
    if (r->mem_err) {
        return 0;
    }
    area = (X[1] - X[0]) * (Y[2] - Y[0]) - (X[2] - X[0]) * (Y[1] - Y[0]);
    front = (area > 0) == !!(d->draw[DRAW_W0] & BIT(5));
    if (area == 0 || (d->draw[DRAW_W0] & (front ? BIT(6) : BIT(7)))) {
        r->triangles_culled++;
        return 0;
    }
    if (area < 0) {
        o[1] = 2;
        o[2] = 1;
        area = -area;
    }
    inv_area = 1.0 / (double)area;

    x0 = MAX(f->sc_x0, (int)((MIN(MIN(X[0], X[1]), X[2]) - 128 + 255) >> 8));
    x1 = MIN(f->sc_x1, (int)((MAX(MAX(X[0], X[1]), X[2]) - 128) >> 8));
    y0 = MAX(f->sc_y0, (int)((MIN(MIN(Y[0], Y[1]), Y[2]) - 128 + 255) >> 8));
    y1 = MIN(f->sc_y1, (int)((MAX(MAX(Y[0], Y[1]), Y[2]) - 128) >> 8));
    if (x0 > x1 || y0 > y1) {
        r->triangles_culled++;
        return 0;
    }

    /* the varyings of the three vertices */
    for (k = 0; k < f->nvary; k++) {
        for (i = 0; i < 3; i++) {
            rg_render_rd(r, f->as, f->vary[k].base + (uint64_t)f->vary[k].stride * idx[i], raw, f->vary[k].bytes);
            rg_render_fetch(f->vary[k].pixfmt, raw, f->vv[k][i]);
        }
        f->grad_valid[k] = false;
    }
    if (r->mem_err) {
        return 0;
    }

    /* edge i runs from vertex o[i] to o[i+1]; its function is the weight of vertex o[i+2] */
    for (i = 0; i < 3; i++) {
        unsigned a = o[i], b = o[(i + 1) % 3];
        int64_t px = ((int64_t)x0 << 8) + 128, py = ((int64_t)y0 << 8) + 128;

        dx[i] = X[b] - X[a];
        dy[i] = Y[b] - Y[a];
        bias[i] = (dy[i] < 0 || (dy[i] == 0 && dx[i] > 0)) ? 0 : -1;
        E0[i] = dx[i] * (py - Y[a]) - dy[i] * (px - X[a]);
    }

    for (y = y0; y <= y1; y++) {
        int64_t e0 = E0[0], e1 = E0[1], e2 = E0[2];

        for (x = x0; x <= x1; x++, e0 -= dy[0] << 8, e1 -= dy[1] << 8, e2 -= dy[2] << 8) {
            double q[3], sum;
            int err;

            if (((e0 + bias[0]) | (e1 + bias[1]) | (e2 + bias[2])) < 0) {
                continue;
            }
            /* screen-space weights of o[2], o[0], o[1], times 1/w, normalised */
            q[o[2]] = (double)e0 * inv_area * f->pos[o[2]][3];
            q[o[0]] = (double)e1 * inv_area * f->pos[o[0]][3];
            q[o[1]] = (double)e2 * inv_area * f->pos[o[1]][3];
            sum = q[0] + q[1] + q[2];
            f->l[0] = q[0] / sum;
            f->l[1] = q[1] / sum;
            f->l[2] = q[2] / sum;
            f->px = x;
            f->py = y;

            /*
             * Registers at the start of a fragment thread: the two message
             * preloads in r0-r3 and r4-r7 (bi_opt_message_preload.c: preload
             * n fills registers 4n..4n+3), the coverage mask in r60
             * (bifrost_compile.c bi_coverage()). inferred: one sample, so
             * the mask of a covered pixel is 1.
             */
            memset(t->r, 0, sizeof(t->r));
            for (i = 0; i < 2; i++) {
                uint32_t m = f->msg[i];
                unsigned fmt = extract32(m, 9, 2) ? RG_BI_F16 : RG_BI_F32;

                if ((m & 0xf) == 1) {
                    rg_frag_ld_var(t, extract32(m, 4, 5), fmt, extract32(m, 11, 2) + 1, &t->r[4 * i]);
                } else if ((m & 0xf) == 2) {
                    rg_frag_var_tex(t, extract32(m, 4, 3), extract32(m, 7, 2), m & BIT(15), fmt, &t->r[4 * i]);
                }
            }
            t->r[60] = 1;
            err = rg_bi_run(f->sh, t);
            r->pixels_shaded++;
            if (err) {
                /* the same for every thread of the draw, and before any BLEND: nothing was written */
                return err;
            }
            shaded = true;
        }
        for (i = 0; i < 3; i++) {
            E0[i] += dx[i] << 8;
        }
    }
    if (shaded) {
        unsigned ts = f->tile, bx, by;
        unsigned tx0 = x0 / ts * ts / 16, tx1 = MIN((x1 / ts + 1) * ts - 1, f->width - 1) / 16;
        unsigned ty0 = y0 / ts * ts / 16, ty1 = MIN((y1 / ts + 1) * ts - 1, f->height - 1) / 16;

        for (by = ty0; by <= ty1; by++) {
            for (bx = tx0; bx <= tx1; bx++) {
                f->touched[by * f->bw + bx] = 1;
            }
        }
        r->triangles_drawn++;
    } else {
        r->triangles_culled++;
    }
    return 0;
}

static void rg_frag_draw(RgFrag *f, const RgGpuKeptDraw *d)
{
    RgGpuRender *r = f->r;
    RgBiThread t = {
        .stage = f,
        .fau = f->fau,
        .ld_var = rg_frag_ld_var,
        .var_tex = rg_frag_var_tex,
        .atest = rg_frag_atest,
        .blend = rg_frag_blend,
    };
    uint32_t i, n;
    int e = 0;

    if (!rg_frag_setup(f, d)) {
        return;
    }
    t.nfau = extract32(f->preload, 15, 7);
    t.blend_desc[0] = f->blend_desc;
    f->written = 0;

    /* OpenGL ES 3.0.6 section 2.9.1: how lists, strips and fans form triangles */
    n = d->mode == 8 ? d->count / 3 : d->count < 3 ? 0 : d->count - 2;
    for (i = 0; i < n && !e && !r->mem_err; i++) {
        uint32_t idx[3];

        if (d->mode == 8) {
            idx[0] = d->index[3 * i];
            idx[1] = d->index[3 * i + 1];
            idx[2] = d->index[3 * i + 2];
        } else if (d->mode == 10) {
            idx[0] = d->index[i + (i & 1)];
            idx[1] = d->index[i + 1 - (i & 1)];
            idx[2] = d->index[i + 2];
        } else {
            idx[0] = d->index[0];
            idx[1] = d->index[i + 1];
            idx[2] = d->index[i + 2];
        }
        e = rg_frag_triangle(f, d, &t, idx);
    }
    r->insns += t.insns;
    r->pixels_written += f->written;
    if (e) {
        rg_render_bi_err(r, e, &t, "fragment thread");
    } else if (!r->mem_err) {
        r->draws_executed++;
    }
    rg_bi_shader_free(f->sh);
    f->sh = NULL;
}

/* ---- the frame ---- */

/*
 * v7.xml "Fragment Job Payload" (+32: bounds in 16-pixel units, inclusive,
 * 12 bits each; framebuffer pointer with a 6-bit tag), "Framebuffer
 * Parameters" (width - 1 / height - 1 in word 8, sample count [2:0],
 * tie-break rule [8:6], effective tile size [12:9] (log2), render target
 * count - 1 [22:19] of word 11, "has ZS/CRC extension" [21] of word 12,
 * tiler context in words 14-15), "RGB Render Target" (64 bytes: YUV enable
 * [24], internal format [31:26] of word 0; write enable [0], writeback
 * format [7:3], block format [11:8], MSAA [13:12], swizzle [27:16], clean
 * pixel write enable [31] of word 1; base in words 8-9, row stride in word
 * 10, clear colour in word 12).
 * The supported target is the one the clear path of rg34xxsp-gpu.c supports
 * (see rg_gpu_fragment_job() there for the swizzle and the two layouts).
 * Tiles: a tile no primitive touches is written only with "clean pixel
 * write enable" (pan_desc.c). inferred: "touched" is taken from the
 * bounding box of each drawn triangle, rounded out to the effective tile
 * size, as a binning tiler would do; the tile buffer of a touched tile
 * starts from the clear colour.
 */
int rg_gpu_render_frame(RgGpuRender *r, unsigned as, uint64_t job)
{
    int64_t t_start = g_get_monotonic_time();
    uint32_t pl[4], fb[16], rt[16];
    RgGpuKeptCtx *c = NULL;
    RgFrag *f;
    uint64_t fbd, base;
    unsigned i, x, y, k, swz, block, ms;
    uint8_t clear[4];
    bool clean;

    r->mem_err = 0;
    rg_render_rd32(r, as, job + 32, pl, 4);
    fbd = rg_w64(pl, 2) & ~0x3fULL;
    rg_render_rd32(r, as, fbd, fb, 16);
    if (r->mem_err) {
        return r->mem_err;
    }
    for (i = 0; i < RG_RENDER_MAX_CTX; i++) {
        if (r->ctx[i].used && r->ctx[i].as == as && r->ctx[i].tiler == rg_w64(fb, 14)) {
            c = &r->ctx[i];
            break;
        }
    }
    if (!c) {
        return RG_RENDER_NONE;
    }
    rg_render_rd32(r, as, fbd + 0x80 + ((fb[12] & BIT(21)) ? 0x40 : 0), rt, 16);
    if (r->mem_err) {
        return r->mem_err;      /* the kept primitives stay for the retry */
    }
    block = extract32(rt[1], 8, 4);
    if (extract32(fb[11], 19, 4) != 0 || extract32(fb[11], 0, 3) != 0 || (rt[0] & BIT(24)) ||
        extract32(rt[0], 26, 6) != 1 || extract32(rt[1], 3, 5) != 19 || (block != 1 && block != 2) ||
        extract32(rt[1], 12, 2) > 1 || (rt[1] & BIT(14)) || !(rt[1] & BIT(0))) {
        for (i = 0; i < c->draws->len; i++) {
            rg_render_drop(r, RG_DROP_FORMAT, "render target: fb word11 0x%08x, rt words 0x%08x 0x%08x", fb[11],
                           rt[0], rt[1]);
        }
        r->frames_fallback++;
        goto none;
    }
    if (extract32(fb[11], 6, 3) != 2) {
        r->approx_tiebreak++;
    }

    rg_u_order_init();
    f = g_new0(RgFrag, 1);
    f->r = r;
    f->as = as;
    f->width = extract32(fb[8], 0, 16) + 1;
    f->height = extract32(fb[8], 16, 16) + 1;
    f->tile = 1u << MAX(extract32(fb[11], 9, 4), 4);
    f->bw = DIV_ROUND_UP(f->width, 16);
    f->bh = DIV_ROUND_UP(f->height, 16);
    f->clip_x0 = extract32(pl[0], 0, 12) * 16;
    f->clip_y0 = extract32(pl[0], 16, 12) * 16;
    f->clip_x1 = MIN((extract32(pl[1], 0, 12) + 1) * 16, f->width) - 1;
    f->clip_y1 = MIN((extract32(pl[1], 16, 12) + 1) * 16, f->height) - 1;
    f->color = g_malloc((size_t)f->width * f->height * 4);
    f->touched = g_malloc0(f->bw * f->bh);
    stl_le_p(clear, rt[12]);
    for (i = 0; i < f->width * f->height; i++) {
        memcpy(f->color + 4 * i, clear, 4);
    }

    for (i = 0; i < c->draws->len && !r->mem_err; i++) {
        rg_frag_draw(f, &g_array_index(c->draws, RgGpuKeptDraw, i));
    }

    /* write back */
    clean = rt[1] & BIT(31);
    swz = extract32(rt[1], 16, 12);
    base = rg_w64(rt, 8);
    ms = rt[10];
    for (y = 0; y < f->bh && !r->mem_err; y++) {
        for (x = 0; x < f->bw && !r->mem_err; x++) {
            uint8_t out[1024];
            unsigned bx = x * 16, by = y * 16, cols, rows, yy, xx;

            if ((int)bx > f->clip_x1 || (int)by > f->clip_y1 || (int)bx + 15 < f->clip_x0 ||
                (int)by + 15 < f->clip_y0 || !(clean || f->touched[y * f->bw + x])) {
                continue;
            }
            cols = MIN(16, f->width - bx);
            rows = MIN(16, f->height - by);
            if (block == 1) {
                memset(out, 0, sizeof(out));
            }
            for (yy = 0; yy < rows; yy++) {
                for (xx = 0; xx < cols; xx++) {
                    const uint8_t *p = f->color + 4 * ((size_t)(by + yy) * f->width + bx + xx);
                    uint8_t ch[8] = { p[0], p[1], p[2], p[3], 0, 0xff, 0, 0 };
                    uint8_t *q = block == 1 ? out + 4 * rg_u_order[yy][xx] : out + 4 * xx;

                    for (k = 0; k < 4; k++) {
                        q[k] = ch[(swz >> (3 * k)) & 7];
                    }
                }
                if (block == 2) {
                    rg_render_wr(r, as, base + (uint64_t)(by + yy) * ms + 4 * bx, out, 4 * cols);
                }
            }
            if (block == 1) {
                rg_render_wr(r, as, base + (uint64_t)y * ms + 1024ULL * x, out, 1024);
            }
        }
    }

    for (i = 0; i < f->ntexdata; i++) {
        g_free(f->texdata[i].data);
    }
    g_free(f->color);
    g_free(f->touched);
    g_free(f);
    if (r->mem_err) {
        return r->mem_err;      /* a page fault: the job is run again from the start, primitives kept */
    }
    r->frames_rendered++;
    r->frame_ms_last = (g_get_monotonic_time() - t_start) / 1000;
    r->frame_ms_max = MAX(r->frame_ms_max, r->frame_ms_last);
    for (i = 0; i < c->draws->len; i++) {
        g_free(g_array_index(c->draws, RgGpuKeptDraw, i).index);
    }
    g_array_free(c->draws, true);
    memset(c, 0, sizeof(*c));
    return RG_RENDER_OK;

none:
    for (i = 0; i < c->draws->len; i++) {
        g_free(g_array_index(c->draws, RgGpuKeptDraw, i).index);
    }
    g_array_free(c->draws, true);
    memset(c, 0, sizeof(*c));
    return RG_RENDER_NONE;
}
