/*
 * Anbernic RG34XX-SP (Allwinner H700 / H616 family) machine:
 * Mali-G31 model, the geometry half of a draw call: job and descriptor
 * decode, the vertex stage (attribute fetch, shader run, position and
 * varying store) and the list of primitives kept for the fragment job.
 *
 * Descriptor layouts: Mesa (MIT) 25.2.8 src/panfrost/genxml/v7.xml, named
 * beside each use; how Mesa fills them: src/gallium/drivers/panfrost/
 * pan_jm.c (jm_launch_draw(), jm_emit_tiler_job(), jm_emit_vertex_draw()),
 * pan_cmdstream.c (panfrost_emit_vertex_data(), panfrost_emit_varying_
 * descriptor()), src/panfrost/lib/pan_shader.h (renderer state, preload).
 * No Mesa text or table is copied.
 *
 * What a draw call is here. On this GPU generation Mesa submits one
 * "indexed vertex" job per draw (IDVS): the job carries a vertex-side "Draw"
 * (attributes, the position shader and, as "secondary shader", the varying
 * shader) and a fragment-side "Draw" plus the "Primitive" and the address of
 * the "Tiler Context". The model
 *   1. runs the position shader once per vertex; its ST_CVT writes x, y, z
 *      and 1/w (already in framebuffer coordinates: Mesa's shader does the
 *      viewport transform) to the position buffer in guest memory;
 *   2. runs the varying shader once per vertex; its ST_CVT writes the
 *      varying buffers in guest memory;
 *   3. keeps the primitive (vertex numbers, a copy of the fragment "Draw")
 *      in a host-side list keyed by the tiler context's address.
 * Step 3 is a deliberate difference from hardware: the real tiler writes a
 * polygon list into the tiler heap. Its format is internal to the hardware,
 * Mesa never reads it and no open source describes it, so the model does not
 * invent one: the heap and the "Polygon List" stay untouched and the
 * primitives live in the model until the fragment job with the same tiler
 * context arrives (rg34xxsp-gpu-raster.c). They are not migrated.
 * The older pair "vertex job" + "tiler job" is handled the same way.
 *
 * Not modelled (the draw is dropped whole and counted with a reason):
 * instancing and attribute divisors, attribute buffer types other than "1D",
 * integer and packed vertex formats, points and lines, primitive restart,
 * compute and geometry jobs, transform feedback.
 *
 * Copyright (c) 2026 The ReduxOS project
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include <math.h>
#include "qemu/bitops.h"
#include "qemu/bswap.h"
#include "qemu/log.h"
#include "qapi/error.h"
#include "qapi/visitor.h"
#include "rg34xxsp-gpu-render.h"

/* "Job Type" */
#define JOB_VERTEX              5
#define JOB_TILER               7
#define JOB_INDEXED_VERTEX      10

/* "Draw Mode" */
#define MODE_TRIANGLES          8
#define MODE_TRIANGLE_STRIP     10
#define MODE_TRIANGLE_FAN       12

#define RG_RENDER_MAX_VERTICES  (1u << 20)
#define RG_RENDER_MAX_DRAWS     65536

/* ---- memory, bookkeeping ---- */

void rg_render_rd(RgGpuRender *r, unsigned as, uint64_t va, void *buf, size_t len)
{
    int e;

    if (r->mem_err) {
        memset(buf, 0, len);
        return;
    }
    e = r->mem(r->opaque, as, va, buf, len, false);
    if (e) {
        r->mem_err = e;
        memset(buf, 0, len);
    }
}

void rg_render_wr(RgGpuRender *r, unsigned as, uint64_t va, const void *buf, size_t len)
{
    if (!r->mem_err) {
        r->mem_err = r->mem(r->opaque, as, va, (void *)buf, len, true);
    }
}

void rg_render_rd32(RgGpuRender *r, unsigned as, uint64_t va, uint32_t *w, unsigned nwords)
{
    unsigned i;

    rg_render_rd(r, as, va, w, 4 * nwords);
    for (i = 0; i < nwords; i++) {
        w[i] = le32_to_cpu(w[i]);
    }
}

static const char *const rg_drop_name[RG_DROP_COUNT] = {
    "opcode", "shader", "mode", "format", "state", "limit",
};

void rg_render_drop(RgGpuRender *r, unsigned reason, const char *fmt, ...)
{
    va_list ap;

    r->draws_dropped[reason]++;
    va_start(ap, fmt);
    g_vsnprintf(r->last_drop, sizeof(r->last_drop), fmt, ap);
    va_end(ap);
    /* one line per distinct text would need a table; the first of each reason and every 1024th are logged */
    if (r->draws_dropped[reason] % 1024 == 1) {
        qemu_log_mask(LOG_UNIMP, "rg34xxsp-gpu: draw dropped (%s, %u so far): %s\n", rg_drop_name[reason],
                      r->draws_dropped[reason], r->last_drop);
    }
}

/*
 * An instruction the interpreter does not know (rg34xxsp-gpu-bifrost.c
 * reports each one of a shader it fails to load): logged once per distinct
 * opcode and counted per occurrence in "unknown-opcode-list". "Distinct"
 * ignores the three source fields of the usual layout (bits 0-8), which is
 * the closest thing to an opcode an unknown word has.
 */
void rg_render_note_unknown(RgGpuRender *r, bool add, uint32_t bits)
{
    uint32_t key = bits & ~0x1ffu;
    unsigned i;

    for (i = 0; i < RG_RENDER_MAX_UNKNOWN; i++) {
        if (r->unknown[i].count && r->unknown[i].add == add && r->unknown[i].bits == key) {
            r->unknown[i].count++;
            return;
        }
        if (!r->unknown[i].count) {
            r->unknown[i].add = add;
            r->unknown[i].bits = key;
            r->unknown[i].count = 1;
            qemu_log_mask(LOG_UNIMP, "rg34xxsp-gpu: Bifrost instruction not modelled: %s 0x%06x (first seen as "
                          "0x%06x)\n", add ? "ADD" : "FMA", key, bits);
            return;
        }
    }
    r->unknown[RG_RENDER_MAX_UNKNOWN - 1].count++;      /* table full: the last entry collects the rest */
}

/* a shader load or run that met an unknown instruction ("unknown-opcodes") */
void rg_render_unknown(RgGpuRender *r, const RgBiThread *t)
{
    r->unknown_opcodes++;
}

/* An interpreter failure: 0 = the draw is dropped (and counted), else a memory failure for the job */
int rg_render_bi_err(RgGpuRender *r, int err, const RgBiThread *t, const char *what)
{
    if (err == RG_BI_UNKNOWN) {
        rg_render_unknown(r, t);
        rg_render_drop(r, RG_DROP_OPCODE, "%s: %s instruction 0x%06x", what, t->bad_add ? "ADD" : "FMA", t->bad_bits);
        return 0;
    }
    if (err == RG_BI_UNSUPPORTED) {
        rg_render_drop(r, RG_DROP_SHADER, "%s: clause or message mode not modelled (ADD 0x%05x)", what,
                       t ? t->cur_add : 0);
        return 0;
    }
    return err;
}

/* ---- element formats ---- */

/*
 * "Pixel Format" (22 bits) on this architecture: bits 0-11 "RGB Component
 * Order", bits 12-19 "Format", bit 20 sRGB (src/panfrost/lib/pan_format.h
 * MALI_PIXEL_FORMAT for PAN_ARCH 7).
 * The regular part of the "Format" list is four blocks of 32 (SNORM from 99,
 * UI from 131, UNORM from 163, I from 195); inside a block +0/1/2 = one
 * component of 8/16/32 bits, +8/9/10 two, +16/17/18 three, +24/25/26 four,
 * and +4/12/20/28 are the float formats (32-bit in the UNORM block, 16-bit
 * in the I block). Returns false for everything else.
 */
static bool rg_format_info(uint32_t pixfmt, unsigned *comps, unsigned *bits, char *kind)
{
    unsigned fmt = extract32(pixfmt, 12, 8), block, o;

    if (fmt < 99 || fmt > 226) {
        return false;
    }
    block = (fmt - 99) / 32;
    o = (fmt - 99) % 32;
    *comps = o / 8 + 1;
    switch (o % 8) {
    case 0:
    case 1:
    case 2:
        *bits = 8 << (o % 8);
        *kind = "suni"[block];
        return true;
    case 4:
        if (block == 2) {
            *bits = 32;
        } else if (block == 3) {
            *bits = 16;
        } else {
            return false;
        }
        *kind = 'f';
        return true;
    default:
        return false;
    }
}

/*
 * A 32-bit integer format (R32UI ... RGBA32I) in order RGBA or RGB1: Mesa stores
 * 32-bit varyings with register format "auto" (bifrost_compile.c
 * bi_emit_store_vary(): "force .u32 for flat varyings"), so these hold the
 * registers' bits unchanged and are read back flat.
 */
bool rg_render_is_raw32(uint32_t pixfmt)
{
    unsigned comps, bits;
    char kind;

    return rg_format_info(pixfmt, &comps, &bits, &kind) && bits == 32 && (kind == 'u' || kind == 'i') &&
           ((pixfmt & 0xfff) == 0 || (pixfmt & 0xfff) == 16);
}

unsigned rg_render_format_bytes(uint32_t pixfmt)
{
    unsigned comps, bits;
    char kind;

    if (extract32(pixfmt, 12, 8) == 94) {       /* "Snap 4": four floats */
        return 16;
    }
    return rg_format_info(pixfmt, &comps, &bits, &kind) ? comps * bits / 8 : 0;
}

float rg_half_to_float(uint16_t h)
{
    unsigned e = extract32(h, 10, 5), m = h & 0x3ff;
    float f;

    if (e == 0) {
        f = ldexpf(m, -24);
    } else if (e == 31) {
        f = m ? NAN : INFINITY;
    } else {
        f = ldexpf(m | 0x400, (int)e - 25);
    }
    return (h & 0x8000) ? -f : f;
}

/* IEEE 754 binary32 to binary16, round to nearest even; overflow gives infinity */
uint16_t rg_float_to_half(float f)
{
    uint32_t u, m;
    uint16_t sign;
    int e;

    memcpy(&u, &f, 4);
    sign = (u >> 16) & 0x8000;
    e = (int)extract32(u, 23, 8) - 127;
    m = u & 0x7fffff;
    if (e == 128) {
        return sign | 0x7c00 | (m ? 0x200 : 0);         /* infinity, NaN */
    }
    if (e > 15) {
        return sign | 0x7c00;
    }
    if (e >= -14) {                                     /* normal: 10 of the 23 fraction bits */
        uint32_t h = (uint32_t)(e + 15) << 10 | m >> 13, rest = m & 0x1fff;

        if (rest > 0x1000 || (rest == 0x1000 && (h & 1))) {
            h++;                                        /* a carry into the exponent is the right result */
        }
        return sign | h;
    }
    if (e >= -25) {                                     /* subnormal half */
        unsigned shift = -e - 1;                        /* 14 to 24: (1.m) * 2^e in units of 2^-24 */
        uint32_t full = m | 0x800000, h = full >> shift, rest = full & ((1u << shift) - 1), half = 1u << (shift - 1);

        if (rest > half || (rest == half && (h & 1))) {
            h++;
        }
        return sign | h;
    }
    return sign;
}

/*
 * One element as four floats. Float and normalised formats only; missing
 * components read 0, 0, 0, 1. "RGB Component Order": RGBA (0), BGRA (4),
 * RGB1 (16) and BGR1 (20) are modelled.
 * Conversions: OpenGL ES 3.0.6 section 2.1.6.1 (unsigned and signed
 * normalised fixed point to float: c / (2^b - 1), max(c / (2^(b-1) - 1), -1)).
 */
bool rg_render_fetch(uint32_t pixfmt, const uint8_t *src, float out[4])
{
    unsigned comps, bits, order = pixfmt & 0xfff, i;
    float c[4] = { 0, 0, 0, 1 };
    char kind;

    if (!rg_format_info(pixfmt, &comps, &bits, &kind) || kind == 'u' || kind == 'i' ||
        (bits == 32 && kind != 'f')) {
        return false;
    }
    for (i = 0; i < comps; i++) {
        if (kind == 'f') {
            if (bits == 32) {
                uint32_t u = ldl_le_p(src + 4 * i);

                memcpy(&c[i], &u, 4);
            } else {
                c[i] = rg_half_to_float(lduw_le_p(src + 2 * i));
            }
        } else if (kind == 'n') {
            c[i] = bits == 8 ? src[i] / 255.0f : lduw_le_p(src + 2 * i) / 65535.0f;
        } else {
            c[i] = bits == 8 ? MAX((int8_t)src[i] / 127.0f, -1.0f)
                             : MAX((int16_t)lduw_le_p(src + 2 * i) / 32767.0f, -1.0f);
        }
    }
    switch (order) {
    case 0:                     /* RGBA */
    case 16:                    /* RGB1 */
        out[0] = c[0];
        out[1] = c[1];
        out[2] = c[2];
        break;
    case 4:                     /* BGRA */
    case 20:                    /* BGR1 */
        out[0] = c[2];
        out[1] = c[1];
        out[2] = c[0];
        break;
    default:
        return false;
    }
    out[3] = (order & 16) ? 1.0f : c[3];
    return true;
}

/* ---- vertex stage ---- */

typedef struct RgVtx {
    RgGpuRender *r;
    unsigned as;
    const uint32_t *draw;       /* vertex-side "Draw" */
    unsigned nattr, nvary;      /* "Shader": attribute count, varying count */
    bool unsupported_format;
    char bad_what;              /* the failing message: 'a' LD_ATTR, 'l' LEA_ATTR, 's' ST_CVT */
    uint32_t bad_fmt, bad_reg;  /* its format word and register format */
} RgVtx;

/*
 * The address of element "vertex" of record "index" in an "Attribute" table
 * with its "Attribute Buffer" table (v7.xml):
 *   "Attribute" (8 bytes): buffer index [8:0], offset enable [9], format
 *   [31:10], offset (signed) in word 1;
 *   "Attribute Buffer" (16 bytes): type [5:0], pointer [55:6] (a multiple
 *   of 64), stride in word 2, size in word 3.
 * Type "1D" only: address = pointer + offset + stride * element.
 * inferred: with "offset enable" the element number is the vertex number
 * plus the Draw's "offset start" (the name; Mesa sets offset start to the
 * first vertex of glDrawArrays and feeds the shader a vertex id from 0, so
 * something must add it back for attributes; for varyings Mesa clears the
 * bit on this architecture).
 */
static int rg_vtx_element(RgVtx *v, bool varying, unsigned index, uint32_t vertex, uint64_t *addr, uint32_t *pixfmt)
{
    RgGpuRender *r = v->r;
    uint64_t recs = rg_w64(v->draw, varying ? DRAW_VARYS : DRAW_ATTRS);
    uint64_t bufs = rg_w64(v->draw, varying ? DRAW_VARY_BUFS : DRAW_ATTR_BUFS);
    uint32_t a[2], b[4];
    uint64_t elem = vertex;

    if (index >= (varying ? v->nvary : v->nattr)) {
        return RG_BI_UNSUPPORTED;
    }
    rg_render_rd32(r, v->as, recs + 8 * index, a, 2);
    rg_render_rd32(r, v->as, bufs + 16 * extract32(a[0], 0, 9), b, 4);
    if (r->mem_err) {
        return r->mem_err;
    }
    if ((b[0] & 0x3f) != 1) {
        return RG_BI_UNSUPPORTED;       /* divisor, modulus, 3D or special buffer types */
    }
    if (a[0] & BIT(9)) {
        elem += (int32_t)v->draw[DRAW_OFFSET_START];
    }
    *pixfmt = extract32(a[0], 10, 22);
    *addr = (rg_w64(b, 0) & 0x00ffffffffffffc0ULL) + (int64_t)(int32_t)a[1] + (uint64_t)b[2] * elem;
    return RG_BI_OK;
}

/*
 * Integer attribute formats (v7.xml "...UI", "...I", order RGBA): to s32/u32
 * registers as they are (sign or zero extended); to f32 registers converted
 * to float, as OpenGL ES 3.0.6 section 2.9 does for a non-normalized
 * integer array read by a float attribute (glVertexAttribPointer with
 * normalized false; Mesa then picks the integer format and an f32 register
 * format, inferred from the formats seen). Missing components are 0, 0, 0, 1.
 * false: not an integer format of this kind.
 */
static bool rg_vtx_int_attr(uint32_t pixfmt, const uint8_t *raw, unsigned regfmt, unsigned ncomp, uint32_t *out)
{
    unsigned comps, bits, i;
    int64_t c[4] = { 0, 0, 0, 1 };
    char kind;

    if (!rg_format_info(pixfmt, &comps, &bits, &kind) || (kind != 'i' && kind != 'u') ||
        ((pixfmt & 0xfff) != 0 && (pixfmt & 0xfff) != 16) || regfmt == RG_BI_AUTO) {
        return false;
    }
    for (i = 0; i < comps; i++) {
        if (bits == 8) {
            c[i] = kind == 'i' ? (int8_t)raw[i] : raw[i];
        } else if (bits == 16) {
            c[i] = kind == 'i' ? (int16_t)lduw_le_p(raw + 2 * i) : lduw_le_p(raw + 2 * i);
        } else {
            c[i] = kind == 'i' ? (int32_t)ldl_le_p(raw + 4 * i) : ldl_le_p(raw + 4 * i);
        }
    }
    if ((pixfmt & 0xfff) == 16) {
        c[3] = 1;
    }
    for (i = 0; i < ncomp; i++) {
        if (regfmt == RG_BI_F32) {
            float fv = (float)c[i];

            memcpy(&out[i], &fv, 4);
        } else {
            out[i] = (uint32_t)c[i];
        }
    }
    return true;
}

static int rg_vtx_ld_attr(RgBiThread *t, unsigned index, uint32_t vertex, uint32_t instance, unsigned regfmt,
                          unsigned ncomp, uint32_t *out)
{
    RgVtx *v = t->stage;
    uint8_t raw[16];
    uint64_t addr;
    uint32_t pixfmt;
    unsigned bytes, i;
    float f[4];
    int e = rg_vtx_element(v, false, index, vertex, &addr, &pixfmt);

    if (e) {
        return e;
    }
    bytes = rg_render_format_bytes(pixfmt);
    /* 32-bit registers only: 16-bit registers are not modelled */
    if (!bytes || bytes > 16 || (regfmt != RG_BI_F32 && regfmt != RG_BI_AUTO && regfmt != RG_BI_S32 &&
                                 regfmt != RG_BI_U32)) {
        v->unsupported_format = true;
        v->bad_what = 'a', v->bad_fmt = pixfmt, v->bad_reg = regfmt;
        return RG_BI_UNSUPPORTED;
    }
    rg_render_rd(v->r, v->as, addr, raw, bytes);
    if (v->r->mem_err) {
        return v->r->mem_err;
    }
    if (rg_vtx_int_attr(pixfmt, raw, regfmt, ncomp, out)) {
        return RG_BI_OK;
    }
    if (regfmt == RG_BI_S32 || regfmt == RG_BI_U32 || !rg_render_fetch(pixfmt, raw, f)) {
        v->unsupported_format = true;
        v->bad_what = 'a', v->bad_fmt = pixfmt, v->bad_reg = regfmt;
        return RG_BI_UNSUPPORTED;
    }
    for (i = 0; i < ncomp; i++) {
        memcpy(&out[i], &f[i], 4);
    }
    return RG_BI_OK;
}

/*
 * LEA_ATTR_IMM in a vertex shader addresses the varying tables (the
 * "Varyings" and "Varying buffers" of the vertex-side Draw): Mesa's shader
 * follows it with ST_CVT to store the varying. Result: address low, high,
 * and a conversion word for ST_CVT.
 * inferred: the third word is laid out like v7.xml "Internal Conversion"
 * (memory format [21:0], register format [26:24]), because that is the
 * constant Mesa's position shader hands to ST_CVT directly
 * (0x0105e000 = F32 registers, format "Snap 4"). For the "auto" register
 * format the model writes F32, the only register type it stores from.
 */
static int rg_vtx_lea_attr(RgBiThread *t, unsigned index, uint32_t vertex, uint32_t instance, unsigned regfmt,
                           uint32_t *out)
{
    RgVtx *v = t->stage;
    uint64_t addr;
    uint32_t pixfmt;
    int e = rg_vtx_element(v, true, index, vertex, &addr, &pixfmt);

    if (e) {
        return e;
    }
    if (regfmt != RG_BI_F32 && regfmt != RG_BI_AUTO) {
        v->unsupported_format = true;
        v->bad_what = 'l', v->bad_fmt = pixfmt, v->bad_reg = regfmt;
        return RG_BI_UNSUPPORTED;
    }
    out[0] = addr;
    out[1] = addr >> 32;
    /* "auto" with a 32-bit integer format: u32 registers, stored as they are (see rg_render_is_raw32()) */
    out[2] = pixfmt | (regfmt == RG_BI_AUTO && rg_render_is_raw32(pixfmt) ? RG_BI_U32 : RG_BI_F32) << 24;
    return RG_BI_OK;
}

/*
 * ST_CVT: store staging registers through a conversion word. Memory formats
 * modelled: the 32-bit float formats (one to four components, order RGBA or
 * RGB1) and "Snap 4" (the position format: v7.xml says "RGBA32F + snap to
 * 2^-8, used for vertex writes").
 * inferred: "snap" rounds x and y to a multiple of 1/256 pixel and leaves z
 * and 1/w alone; the granularity is the comment's, which components it
 * touches is the model's reading (a snapped depth or 1/w would be useless).
 * Components the shader does not supply are stored as 0, 0, 0, 1.
 */
static int rg_vtx_st_cvt(RgBiThread *t, uint64_t addr, uint32_t conv, unsigned ncomp, const uint32_t *in)
{
    RgVtx *v = t->stage;
    unsigned fmt = extract32(conv, 12, 8), comps, bits, i;
    uint32_t outw[4];
    float f[4] = { 0, 0, 0, 1 };
    char kind;

    if (extract32(conv, 24, 3) == RG_BI_U32 && !(conv & BIT(22)) && rg_render_is_raw32(conv) &&
        ncomp * 4 <= rg_render_format_bytes(conv)) {
        for (i = 0; i < ncomp; i++) {
            outw[i] = cpu_to_le32(in[i]);
        }
        rg_render_wr(v->r, v->as, addr, outw, 4 * ncomp);
        return v->r->mem_err;
    }
    if (extract32(conv, 24, 3) != 1 || (conv & BIT(22))) {      /* register format F32, not "raw" */
        v->unsupported_format = true;
        v->bad_what = 's', v->bad_fmt = conv, v->bad_reg = extract32(conv, 24, 3);
        return RG_BI_UNSUPPORTED;
    }
    for (i = 0; i < ncomp; i++) {
        memcpy(&f[i], &in[i], 4);
    }
    if (fmt == 94) {
        comps = 4;
        f[0] = rintf(f[0] * 256.0f) / 256.0f;
        f[1] = rintf(f[1] * 256.0f) / 256.0f;
    } else if (!rg_format_info(conv, &comps, &bits, &kind) || kind != 'f' || bits != 32 ||
               ((conv & 0xfff) != 0 && (conv & 0xfff) != 16)) {
        v->unsupported_format = true;
        v->bad_what = 's', v->bad_fmt = conv, v->bad_reg = extract32(conv, 24, 3);
        return RG_BI_UNSUPPORTED;
    }
    for (i = 0; i < comps; i++) {
        uint32_t u;

        memcpy(&u, &f[i], 4);
        outw[i] = cpu_to_le32(u);
    }
    rg_render_wr(v->r, v->as, addr, outw, 4 * comps);
    if (fmt == 94) {
        for (i = 0; i < 4; i++) {
            v->r->last_pos[i] = le32_to_cpu(outw[i]);
        }
    }
    return v->r->mem_err;
}

/*
 * Run the vertex shaders of one draw for "count" vertices.
 * "Renderer State" (v7.xml): shader address in words 0-1 (the low four bits
 * are not part of it), attribute / varying count in word 3, "Preload" in
 * word 12 and "Secondary preload" in word 13 (uniform count [21:15]),
 * "Secondary shader" in word 14.
 * Preloaded registers of a vertex shader ("Vertex Preload"; the register
 * numbers are the compiler's ABI, bifrost_compile.c bi_vertex_id(),
 * bi_instance_id() and the IDVS position store): r58/r59 address of this
 * vertex's position (16 bytes per vertex from the fragment-side Draw's
 * "Position", which is where Mesa points the position buffer), r61 vertex
 * id, r62 instance id (always 0 here: instancing is not modelled).
 * Returns 0 with *dropped set when the draw has to be dropped, else a
 * memory failure.
 */
static int rg_render_vertices(RgGpuRender *r, unsigned as, const uint32_t *draw, uint64_t pos_base, uint32_t count,
                              bool secondary, bool *dropped)
{
    RgVtx v = { .r = r, .as = as, .draw = draw };
    RgBiThread t = {
        .stage = &v,
        .ld_attr = rg_vtx_ld_attr,
        .lea_attr = rg_vtx_lea_attr,
        .st_cvt = rg_vtx_st_cvt,
    };
    g_autofree uint64_t *fau = NULL;
    uint32_t rs[16];
    unsigned pass, i;
    uint32_t vtx;
    int e = 0;

    *dropped = true;
    rg_render_rd32(r, as, rg_w64(draw, DRAW_STATE), rs, 16);
    if (r->mem_err) {
        return r->mem_err;
    }
    v.nattr = extract32(rs[3], 0, 16);
    v.nvary = extract32(rs[3], 16, 16);

    for (pass = 0; pass < (secondary ? 2 : 1); pass++) {
        uint64_t code = pass ? rg_w64(rs, 14) : rg_w64(rs, 0) & ~0xfULL;
        RgBiShader *sh = rg_bi_shader_load(r, as, code, &e, &t);

        if (!sh) {
            return rg_render_bi_err(r, e, &t, pass ? "varying shader" : "position shader");
        }
        t.nfau = extract32(rs[12 + pass], 15, 7);
        g_free(fau);
        fau = g_new0(uint64_t, t.nfau + 1);
        rg_render_rd(r, as, rg_w64(draw, DRAW_PUSH), fau, 8 * t.nfau);
        for (i = 0; i < t.nfau; i++) {
            fau[i] = le64_to_cpu(fau[i]);
        }
        t.fau = fau;
        for (vtx = 0; vtx < count && !r->mem_err; vtx++) {
            uint64_t pos = pos_base + 16ULL * vtx;

            memset(t.r, 0, sizeof(t.r));
            t.r[58] = pos;
            t.r[59] = pos >> 32;
            t.r[61] = vtx;
            e = rg_bi_run(sh, &t);
            if (e) {
                break;
            }
        }
        r->insns += t.insns;
        t.insns = 0;
        rg_bi_shader_free(sh);
        if (r->mem_err) {
            return r->mem_err;
        }
        if (e > 0) {
            return e;
        }
        if (e) {
            if (v.unsupported_format) {
                rg_render_drop(r, RG_DROP_FORMAT, "vertex stage: %s format 0x%x, register format %u not modelled",
                               v.bad_what == 'a' ? "attribute" : v.bad_what == 'l' ? "varying" : "store",
                               v.bad_fmt, v.bad_reg);
            } else {
                rg_render_drop(r, RG_DROP_MODE, "vertex stage: attribute buffer type or message not modelled");
            }
            return 0;
        }
    }
    r->vertices_shaded += count;
    *dropped = false;
    return 0;
}

/* ---- kept primitives ---- */

static void rg_render_ctx_clear(RgGpuKeptCtx *c)
{
    unsigned i;

    if (c->draws) {
        for (i = 0; i < c->draws->len; i++) {
            g_free(g_array_index(c->draws, RgGpuKeptDraw, i).index);
        }
        g_array_free(c->draws, true);
    }
    memset(c, 0, sizeof(*c));
}

static RgGpuKeptCtx *rg_render_ctx_get(RgGpuRender *r, unsigned as, uint64_t tiler)
{
    RgGpuKeptCtx *c, *free_c = NULL;
    unsigned i;

    for (i = 0; i < RG_RENDER_MAX_CTX; i++) {
        c = &r->ctx[i];
        if (c->used && c->as == as && c->tiler == tiler) {
            return c;
        }
        if (!c->used && !free_c) {
            free_c = c;
        }
    }
    if (!free_c) {
        /*
         * More frames in preparation than the model keeps: the oldest
         * (slot 0) loses its primitives. Counted, never silent.
         */
        r->draws_kept_lost += r->ctx[0].draws ? r->ctx[0].draws->len : 0;
        rg_render_ctx_clear(&r->ctx[0]);
        memmove(&r->ctx[0], &r->ctx[1], (RG_RENDER_MAX_CTX - 1) * sizeof(r->ctx[0]));
        free_c = &r->ctx[RG_RENDER_MAX_CTX - 1];
        memset(free_c, 0, sizeof(*free_c));
    }
    free_c->used = true;
    free_c->as = as;
    free_c->tiler = tiler;
    free_c->draws = g_array_new(false, true, sizeof(RgGpuKeptDraw));
    return free_c;
}

/*
 * Keep one primitive. "Primitive" (v7.xml, six words): draw mode [7:0] and
 * index type [10:8], primitive restart [20:19] of word 0, base vertex offset
 * in word 1, index count - 1 in word 3, index buffer address in words 4-5.
 * The vertex number of an index is index + base vertex offset (pan_jm.c
 * jm_emit_primitive(): "index_bias - offset_start").
 */
static int rg_render_keep(RgGpuRender *r, unsigned as, const uint32_t *prim, uint64_t tiler, const uint32_t *draw,
                          uint32_t nvertices)
{
    unsigned mode = extract32(prim[0], 0, 8), itype = extract32(prim[0], 8, 3);
    uint32_t count = prim[3] + 1, i;
    RgGpuKeptCtx *c;
    RgGpuKeptDraw d = { .as = as, .mode = mode, .count = count, .prim0 = prim[0] };
    g_autofree uint8_t *raw = NULL;

    if (mode != MODE_TRIANGLES && mode != MODE_TRIANGLE_STRIP && mode != MODE_TRIANGLE_FAN) {
        rg_render_drop(r, RG_DROP_MODE, "draw mode %u (points and lines are not modelled)", mode);
        return 0;
    }
    if (extract32(prim[0], 19, 2) || itype > 3) {
        rg_render_drop(r, RG_DROP_MODE, "primitive restart or index type (word 0x%08x)", prim[0]);
        return 0;
    }
    if (count > RG_RENDER_MAX_VERTICES || !tiler) {
        rg_render_drop(r, RG_DROP_LIMIT, "%u indices, tiler context 0x%" PRIx64, count, tiler);
        return 0;
    }
    c = rg_render_ctx_get(r, as, tiler);
    if (c->draws->len >= RG_RENDER_MAX_DRAWS) {
        rg_render_drop(r, RG_DROP_LIMIT, "more than %u draws in one frame", RG_RENDER_MAX_DRAWS);
        return 0;
    }
    d.index = g_new(uint32_t, count);
    if (itype) {
        unsigned size = 1 << (itype - 1);

        raw = g_malloc(count * size);
        rg_render_rd(r, as, rg_w64(prim, 4), raw, count * size);
        if (r->mem_err) {
            g_free(d.index);
            return r->mem_err;
        }
        for (i = 0; i < count; i++) {
            uint32_t ix = size == 1 ? raw[i] : size == 2 ? lduw_le_p(raw + 2 * i) : ldl_le_p(raw + 4 * i);

            d.index[i] = ix + prim[1];
        }
    } else {
        for (i = 0; i < count; i++) {
            d.index[i] = i;
        }
    }
    /* a vertex number beyond what the vertex stage wrote would read stale memory: refuse the draw */
    if (nvertices) {
        for (i = 0; i < count; i++) {
            if (d.index[i] >= nvertices) {
                g_free(d.index);
                rg_render_drop(r, RG_DROP_LIMIT, "index %u of %u vertices", d.index[i], nvertices);
                return 0;
            }
        }
    }
    memcpy(d.draw, draw, sizeof(d.draw));
    g_array_append_val(c->draws, d);
    return 0;
}

/*
 * "Invocation" (v7.xml): word 0 packs the counts minus one in bit fields
 * whose positions word 1 gives. A plain draw (pan_jm.c jm_launch_draw()
 * with instance_count 1) has every shift 0 except "workgroups Z shift" = 32,
 * and word 0 is then the vertex count minus one. Anything else is an
 * instanced draw.
 */
static bool rg_render_invocations(const uint32_t *inv, uint32_t *count)
{
    if ((inv[1] & 0x0fffffff) != (32u << 22)) {
        return false;
    }
    *count = inv[0] + 1;
    return *count <= RG_RENDER_MAX_VERTICES;
}

/*
 * A vertex (5), tiler (7) or indexed-vertex (10) job. v7.xml aggregates:
 *   "Compute Job" (vertex): Invocation +32, Draw +64;
 *   "Tiler Job": Invocation +32, Primitive +40, Tiler pointer +72, Draw +128;
 *   "Indexed Vertex Job": the same plus the vertex-side Draw at +256;
 *   "Primitive" word 0 bit 18: a secondary (varying) shader is to run.
 */
int rg_gpu_render_draw_job(RgGpuRender *r, unsigned as, uint64_t job, unsigned type)
{
    uint32_t w[96];
    uint32_t count = 0;
    bool dropped = false;
    int e;

    r->mem_err = 0;
    rg_render_rd32(r, as, job, w, type == JOB_INDEXED_VERTEX ? 96 : type == JOB_TILER ? 64 : 48);
    if (r->mem_err) {
        return r->mem_err;
    }
    if (type == JOB_VERTEX) {
        if (!rg_render_invocations(&w[8], &count)) {
            rg_render_drop(r, RG_DROP_MODE, "vertex job: instanced invocation 0x%08x 0x%08x", w[8], w[9]);
            return 0;
        }
        /* the position goes through LEA_ATTR + ST_CVT like any varying; no preloaded address */
        return rg_render_vertices(r, as, &w[16], 0, count, false, &dropped);
    }
    if (type == JOB_INDEXED_VERTEX) {
        if (!rg_render_invocations(&w[8], &count)) {
            rg_render_drop(r, RG_DROP_MODE, "instanced invocation 0x%08x 0x%08x", w[8], w[9]);
            return 0;
        }
        e = rg_render_vertices(r, as, &w[64], rg_w64(&w[32], DRAW_POSITION), count, w[10] & BIT(18), &dropped);
        if (e || dropped) {
            return e;
        }
    }
    /*
     * A separate tiler job cannot know whether its vertex job was dropped;
     * Mesa uses the combined job on this GPU, so the case was not seen.
     */
    return rg_render_keep(r, as, &w[10], rg_w64(w, 18), &w[32], count);
}

void rg_gpu_render_reset(RgGpuRender *r)
{
    unsigned i;

    for (i = 0; i < RG_RENDER_MAX_CTX; i++) {
        rg_render_ctx_clear(&r->ctx[i]);
    }
    r->mem_err = 0;
}

RgGpuRender *rg_gpu_render_new(void *opaque, RgGpuMemFn mem)
{
    RgGpuRender *r = g_new0(RgGpuRender, 1);

    r->opaque = opaque;
    r->mem = mem;
    return r;
}

/* ---- QOM ---- */

static void rg_render_get_str(Object *obj, Visitor *v, const char *name, void *opaque, Error **errp)
{
    RgGpuRender *r = opaque;
    g_autoptr(GString) g = g_string_new(NULL);
    char *str;
    unsigned i;

    if (!strcmp(name, "unknown-opcode-list")) {
        for (i = 0; i < RG_RENDER_MAX_UNKNOWN && r->unknown[i].count; i++) {
            g_string_append_printf(g, "%s%s:0x%06x x%u", i ? " " : "", r->unknown[i].add ? "ADD" : "FMA",
                                   r->unknown[i].bits, r->unknown[i].count);
        }
    } else if (!strcmp(name, "last-drop")) {
        g_string_append(g, r->last_drop);
    } else if (!strcmp(name, "frame-ms-max-what")) {
        g_string_append(g, r->frame_max_what);
    } else {
        g_string_append_printf(g, "%08x %08x %08x %08x", r->last_pos[0], r->last_pos[1], r->last_pos[2],
                               r->last_pos[3]);
    }
    str = g->str;
    visit_type_str(v, name, &str, errp);
}

void rg_gpu_render_add_props(RgGpuRender *r, Object *obj)
{
    unsigned i;

    object_property_add_uint32_ptr(obj, "draws-kept-lost", &r->draws_kept_lost, OBJ_PROP_FLAG_READ);
    object_property_add_uint32_ptr(obj, "draws-executed", &r->draws_executed, OBJ_PROP_FLAG_READ);
    for (i = 0; i < RG_DROP_COUNT; i++) {
        g_autofree char *name = g_strdup_printf("draws-dropped-%s", rg_drop_name[i]);

        object_property_add_uint32_ptr(obj, name, &r->draws_dropped[i], OBJ_PROP_FLAG_READ);
    }
    object_property_add_uint32_ptr(obj, "vertices-shaded", &r->vertices_shaded, OBJ_PROP_FLAG_READ);
    object_property_add_uint32_ptr(obj, "triangles-in", &r->triangles_in, OBJ_PROP_FLAG_READ);
    object_property_add_uint32_ptr(obj, "triangles-culled", &r->triangles_culled, OBJ_PROP_FLAG_READ);
    object_property_add_uint32_ptr(obj, "triangles-drawn", &r->triangles_drawn, OBJ_PROP_FLAG_READ);
    object_property_add_uint64_ptr(obj, "instructions-executed", &r->insns, OBJ_PROP_FLAG_READ);
    object_property_add_uint64_ptr(obj, "texels-fetched", &r->texels, OBJ_PROP_FLAG_READ);
    object_property_add_uint64_ptr(obj, "pixels-shaded", &r->pixels_shaded, OBJ_PROP_FLAG_READ);
    object_property_add_uint64_ptr(obj, "pixels-written", &r->pixels_written, OBJ_PROP_FLAG_READ);
    object_property_add_uint32_ptr(obj, "frames-rendered", &r->frames_rendered, OBJ_PROP_FLAG_READ);
    object_property_add_uint32_ptr(obj, "frames-render-fallback", &r->frames_fallback, OBJ_PROP_FLAG_READ);
    object_property_add_uint32_ptr(obj, "frame-ms-last", &r->frame_ms_last, OBJ_PROP_FLAG_READ);
    object_property_add_uint32_ptr(obj, "frame-ms-max", &r->frame_ms_max, OBJ_PROP_FLAG_READ);
    object_property_add_uint32_ptr(obj, "unknown-opcodes", &r->unknown_opcodes, OBJ_PROP_FLAG_READ);
    object_property_add_uint32_ptr(obj, "approx-lod", &r->approx_lod, OBJ_PROP_FLAG_READ);
    object_property_add_uint64_ptr(obj, "lane-ops-approx", &r->lane_approx, OBJ_PROP_FLAG_READ);
    object_property_add_uint32_ptr(obj, "frame-shaders-recognised", &r->frame_shaders_done, OBJ_PROP_FLAG_READ);
    object_property_add_uint32_ptr(obj, "frame-shaders-unknown", &r->frame_shaders_unknown, OBJ_PROP_FLAG_READ);
    object_property_add_uint32_ptr(obj, "zs-cleared-without-draws", &r->zs_cleared_only, OBJ_PROP_FLAG_READ);
    object_property_add_uint32_ptr(obj, "tie-break-other", &r->approx_tiebreak, OBJ_PROP_FLAG_READ);
    object_property_add_uint64_ptr(obj, "depth-tests-passed", &r->depth_passed, OBJ_PROP_FLAG_READ);
    object_property_add_uint64_ptr(obj, "depth-tests-failed", &r->depth_failed, OBJ_PROP_FLAG_READ);
    object_property_add_uint64_ptr(obj, "stencil-tests-passed", &r->stencil_passed, OBJ_PROP_FLAG_READ);
    object_property_add_uint64_ptr(obj, "stencil-tests-failed", &r->stencil_failed, OBJ_PROP_FLAG_READ);
    object_property_add_uint64_ptr(obj, "zs-early-killed", &r->zs_early_killed, OBJ_PROP_FLAG_READ);
    object_property_add_uint32_ptr(obj, "zs-frames-written", &r->zs_written, OBJ_PROP_FLAG_READ);
    object_property_add_uint32_ptr(obj, "zs-frames-preloaded", &r->zs_preloaded, OBJ_PROP_FLAG_READ);
    object_property_add_uint32_ptr(obj, "zs-unsupported", &r->zs_unsupported, OBJ_PROP_FLAG_READ);
    object_property_add_uint32_ptr(obj, "primitives-clipped", &r->prims_clipped, OBJ_PROP_FLAG_READ);
    object_property_add_uint32_ptr(obj, "primitives-clipped-away", &r->prims_clip_rejected, OBJ_PROP_FLAG_READ);
    object_property_add_uint32_ptr(obj, "clip-vertices", &r->clip_vertices_made, OBJ_PROP_FLAG_READ);
    for (i = 0; i < RG_RENDER_MIP_COUNTERS; i++) {
        g_autofree char *name = g_strdup_printf("mip-samples-level%u%s", i,
                                                i == RG_RENDER_MIP_COUNTERS - 1 ? "-up" : "");

        object_property_add_uint64_ptr(obj, name, &r->mip_samples[i], OBJ_PROP_FLAG_READ);
    }
    object_property_add_uint32_ptr(obj, "mip-level-max", &r->mip_level_max, OBJ_PROP_FLAG_READ);
    object_property_add(obj, "unknown-opcode-list", "str", rg_render_get_str, NULL, NULL, r);
    object_property_add(obj, "last-drop", "str", rg_render_get_str, NULL, NULL, r);
    object_property_add(obj, "frame-ms-max-what", "str", rg_render_get_str, NULL, NULL, r);
    object_property_add(obj, "last-position", "str", rg_render_get_str, NULL, NULL, r);
}
