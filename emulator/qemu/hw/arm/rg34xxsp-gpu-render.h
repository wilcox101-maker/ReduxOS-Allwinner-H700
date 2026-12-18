/*
 * Mali-G31 model for the virtual RG34XX-SP: draw-call execution (shared
 * declarations of rg34xxsp-gpu.c, -gpu-decode.c, -gpu-bifrost.c, -gpu-raster.c)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_ARM_RG34XXSP_GPU_RENDER_H
#define HW_ARM_RG34XXSP_GPU_RENDER_H

#include "qom/object.h"

/*
 * GPU-virtual memory access, supplied by rg34xxsp-gpu.c (rg_gpu_mem_rw()):
 * returns 0, or 1 after raising a page fault, or 2 for a dead address space.
 */
typedef int (*RgGpuMemFn)(void *opaque, unsigned as, uint64_t va, void *buf, size_t len, bool write);

/* results of the entry points below, beside the three RgGpuMemFn values */
#define RG_RENDER_OK            0
#define RG_RENDER_NONE          100     /* nothing was drawn or written: the caller's clear path applies */

typedef struct RgGpuRender RgGpuRender;

RgGpuRender *rg_gpu_render_new(void *opaque, RgGpuMemFn mem);
void rg_gpu_render_reset(RgGpuRender *r);
void rg_gpu_render_add_props(RgGpuRender *r, Object *obj);
/* a vertex, tiler or indexed-vertex job (rg34xxsp-gpu-decode.c) */
int rg_gpu_render_draw_job(RgGpuRender *r, unsigned as, uint64_t job, unsigned type);
/* a fragment job whose framebuffer has a tiler context (rg34xxsp-gpu-raster.c) */
int rg_gpu_render_frame(RgGpuRender *r, unsigned as, uint64_t job);

/* ---- internal to the three render files ---- */

/* why a draw call was dropped whole (QOM "draws-dropped-<reason>") */
enum {
    RG_DROP_OPCODE,             /* its shader holds an instruction the interpreter does not know */
    RG_DROP_SHADER,             /* clause format, header mode, blend shader, preload not modelled */
    RG_DROP_MODE,               /* draw mode, instancing, attribute buffer type */
    RG_DROP_FORMAT,             /* attribute, varying, texture or render target format */
    RG_DROP_STATE,              /* depth, stencil, multisampling, alpha to coverage, sRGB blend */
    RG_DROP_LIMIT,              /* a size above the model's fixed limits, or too many kept draws */
    RG_DROP_COUNT
};

/* Bifrost interpreter (rg34xxsp-gpu-bifrost.c) */

#define RG_BI_MAX_CLAUSES       128
#define RG_BI_MAX_STEPS         4096    /* clauses one thread may run */
#define RG_BI_MAX_FAU           128

/* register formats of the message instructions, ISA.xml "register_format" order */
enum { RG_BI_F16, RG_BI_F32, RG_BI_S32, RG_BI_U32, RG_BI_S16, RG_BI_U16, RG_BI_F64, RG_BI_I64, RG_BI_AUTO };

/* interpreter results */
#define RG_BI_OK                0
#define RG_BI_UNKNOWN           (-1)    /* unknown instruction: unit and bits are in the thread */
#define RG_BI_UNSUPPORTED       (-2)    /* known, but a mode or operand the model lacks */
/* positive: an RgGpuMemFn failure passed up from a callback */

typedef struct RgBiShader RgBiShader;
typedef struct RgBiThread RgBiThread;

struct RgBiThread {
    uint32_t r[64];
    const uint64_t *fau;        /* push uniforms ("FAU"), 64 bits each */
    unsigned nfau;
    uint64_t blend_desc[8];     /* "Internal Blend" words of the render targets */
    void *stage;                /* the vertex or fragment stage behind the callbacks */
    /* messages (NULL: the stage has none); each returns RG_BI_OK, RG_BI_UNSUPPORTED or a memory failure */
    int (*ld_attr)(RgBiThread *t, unsigned index, uint32_t vertex, uint32_t instance, unsigned regfmt,
                   unsigned ncomp, uint32_t *out);
    int (*lea_attr)(RgBiThread *t, unsigned index, uint32_t vertex, uint32_t instance, unsigned regfmt,
                    uint32_t *out);
    int (*st_cvt)(RgBiThread *t, uint64_t addr, uint32_t conv, unsigned ncomp, const uint32_t *in);
    int (*ld_var)(RgBiThread *t, unsigned index, unsigned regfmt, unsigned ncomp, uint32_t *out);
    int (*var_tex)(RgBiThread *t, unsigned varying, unsigned texture, bool zero_lod, unsigned regfmt, uint32_t *out);
    /* LD_VAR_SPECIAL: name 2 = gl_FragCoord.w, 3 = gl_FragCoord.z */
    int (*ld_special)(RgBiThread *t, unsigned name, unsigned regfmt, uint32_t *out);
    /*
     * TEXS_2D, TEXC TEX: texture and sampler index, coordinates; explicit:
     * level of detail "lod" (TEXS lod_mode, TEXC ZERO and EXPLICIT), else a
     * computed one plus the shader's bias "lod" (the model's computed level
     * of detail is 0: see rg_frag_tex2d()); result format
     */
    int (*tex2d)(RgBiThread *t, unsigned texture, unsigned sampler, float s, float tc, bool explicit, float lod,
                 unsigned regfmt, uint32_t *out);
    /* TEXC FETCH: texel (x, y) of a level of a texture */
    int (*texfetch)(RgBiThread *t, unsigned texture, int x, int y, unsigned level, unsigned regfmt, uint32_t *out);
    /* LD_VAR_FLAT_IMM: the provoking vertex's value of a varying */
    int (*ld_flat)(RgBiThread *t, unsigned index, unsigned regfmt, unsigned ncomp, uint32_t *out);
    int (*atest)(RgBiThread *t, uint32_t coverage, uint32_t alpha, uint32_t *out);
    int (*blend)(RgBiThread *t, uint32_t coverage, uint64_t desc, const uint32_t *rgba);
    uint64_t insns;             /* tuples' instructions executed (NOPs not counted) */
    uint64_t lane_approx;       /* CLPER_OLD executed without a quad (see bifrost.c) */
    bool discarded;             /* set by DISCARD; cleared when a thread starts */
    uint32_t cur_add;           /* ADD bits of the tuple running (RG_BI_UNSUPPORTED's report) */
    /* set with RG_BI_UNKNOWN */
    bool bad_add;
    uint32_t bad_bits;
};

/*
 * Unpack the shader at "va" (clauses up to the first one whose flow control
 * is "end" and that no earlier branch jumps past). Returns NULL and sets
 * *err to RG_BI_UNKNOWN / RG_BI_UNSUPPORTED / a memory failure.
 */
RgBiShader *rg_bi_shader_load(RgGpuRender *r, unsigned as, uint64_t va, int *err, RgBiThread *why);
void rg_bi_shader_free(RgBiShader *sh);
int rg_bi_run(const RgBiShader *sh, RgBiThread *t);

/* shared state of the renderer */

typedef struct RgGpuKeptDraw {
    unsigned as;
    uint32_t draw[32];          /* the fragment-side "Draw" descriptor, as it was at tiler time */
    uint32_t mode;              /* "Draw Mode" */
    uint32_t prim0;             /* "Primitive" word 0 (depth cull bits [17:16]) */
    uint32_t count;             /* vertices named by the primitive */
    uint32_t *index;            /* their numbers in the position buffer */
} RgGpuKeptDraw;

typedef struct RgGpuKeptCtx {
    bool used;
    unsigned as;
    uint64_t tiler;             /* address of the "Tiler Context" the jobs named */
    GArray *draws;              /* of RgGpuKeptDraw */
} RgGpuKeptCtx;

#define RG_RENDER_MAX_CTX       16
#define RG_RENDER_MIP_COUNTERS  4       /* samples at level 0, 1, 2, 3 or above */
#define RG_RENDER_MAX_UNKNOWN   64

struct RgGpuRender {
    void *opaque;
    RgGpuMemFn mem;
    int mem_err;                /* first failure of rg_render_rd()/_wr() since it was cleared */
    RgGpuKeptCtx ctx[RG_RENDER_MAX_CTX];

    /* counters, QOM (rg_gpu_render_add_props()) */
    uint32_t draws_executed, draws_dropped[RG_DROP_COUNT], draws_kept_lost;
    uint32_t vertices_shaded, triangles_in, triangles_culled, triangles_drawn;
    uint64_t insns, texels, pixels_shaded, pixels_written;
    uint64_t lane_approx;       /* CLPER_OLD without a quad */
    uint32_t frame_shaders_done, frame_shaders_unknown;
    uint32_t zs_cleared_only;   /* frames without draws whose depth/stencil target was cleared */    /* pre-frame shaders recognised / not */
    uint32_t frames_rendered, frames_fallback, frame_ms_last, frame_ms_max;
    uint32_t unknown_opcodes;   /* shader loads or runs that met one */
    uint32_t approx_lod, approx_tiebreak;
    uint32_t last_pos[4];       /* the last position a vertex shader stored (raw words) */
    /* depth/stencil, clipping, mipmaps (rg34xxsp-gpu-zs.c, -clip.c, -raster.c) */
    uint64_t depth_passed, depth_failed, stencil_passed, stencil_failed, zs_early_killed;
    uint32_t zs_written, zs_preloaded, zs_unsupported;
    uint32_t prims_clipped, prims_clip_rejected, clip_vertices_made;
    uint64_t mip_samples[RG_RENDER_MIP_COUNTERS];
    uint32_t mip_level_max;
    struct {
        bool add;
        uint32_t bits;
        uint32_t count;
    } unknown[RG_RENDER_MAX_UNKNOWN];
    char last_drop[160];
    char frame_max_what[96];    /* the slowest frame so far: size, draws, reloads */
};

/* rg34xxsp-gpu-decode.c */
void rg_render_rd(RgGpuRender *r, unsigned as, uint64_t va, void *buf, size_t len);
void rg_render_wr(RgGpuRender *r, unsigned as, uint64_t va, const void *buf, size_t len);
void rg_render_rd32(RgGpuRender *r, unsigned as, uint64_t va, uint32_t *w, unsigned nwords);
void rg_render_drop(RgGpuRender *r, unsigned reason, const char *fmt, ...) G_GNUC_PRINTF(3, 4);
void rg_render_unknown(RgGpuRender *r, const RgBiThread *t);
void rg_render_note_unknown(RgGpuRender *r, bool add, uint32_t bits);
int rg_render_bi_err(RgGpuRender *r, int err, const RgBiThread *t, const char *what);
/* decode "n" components of a vertex-buffer or varying element; false: format not modelled */
bool rg_render_fetch(uint32_t pixfmt, const uint8_t *src, float out[4]);
float rg_half_to_float(uint16_t h);
uint16_t rg_float_to_half(float f);
unsigned rg_render_format_bytes(uint32_t pixfmt);
bool rg_render_is_raw32(uint32_t pixfmt);

/* descriptor layouts, Mesa 25.2.8 src/panfrost/genxml/v7.xml (word = 32 bits, little endian) */
#define DRAW_W0                 0       /* front face CCW [5], cull front [6], cull back [7] */
#define DRAW_OFFSET_START       1
#define DRAW_POSITION           4       /* 64-bit addresses from here on */
#define DRAW_UBOS               6
#define DRAW_TEXTURES           8
#define DRAW_SAMPLERS           10
#define DRAW_PUSH               12
#define DRAW_STATE              14
#define DRAW_ATTR_BUFS          16
#define DRAW_ATTRS              18
#define DRAW_VARY_BUFS          20
#define DRAW_VARYS              22
#define DRAW_VIEWPORT           24
#define DRAW_WORDS              32

/* rg34xxsp-gpu-zs.c: the frame's depth/stencil buffer and a draw's state */
typedef struct RgZs {
    unsigned as, width, height;
    unsigned zbits;             /* tile precision: 16, 24, or 32 (float) */
    uint32_t *z;                /* quantised depth per pixel (rg_zs_quantize()) */
    uint8_t *s;
    bool z_write, s_write, z_ok, s_ok;
    unsigned z_fmt, z_block, z_msaa, s_fmt, s_block, s_msaa;
    uint64_t z_base, s_base;
    uint32_t z_stride, s_stride;
} RgZs;

typedef struct RgZsDraw {
    bool active;                /* anything to test or write */
    unsigned kill, update;      /* "Pixel Kill" values */
    float units, factor, clamp, minz, maxz;
    unsigned zfunc;
    bool zwrite, near_discard, far_discard, stencil, bias[2];
    uint8_t swmask[2];
    uint32_t st[2];             /* "Stencil" front, back */
} RgZsDraw;

uint32_t rg_zs_quantize(const RgZs *zs, float z);
void rg_zs_begin(RgGpuRender *r, RgZs *zs, unsigned as, unsigned width, unsigned height, const uint32_t *fb,
                 const uint32_t *ext, bool pre_z, bool pre_s);
void rg_zs_end(RgGpuRender *r, RgZs *zs, const uint8_t *want, unsigned bw);
void rg_zs_draw_setup(RgZsDraw *zd, const uint32_t *rs, const uint32_t *vp);
bool rg_zs_test(RgGpuRender *r, RgZs *zs, const RgZsDraw *zd, int x, int y, uint32_t zq, bool front);
float rg_zs_offset(const RgZs *zs, const RgZsDraw *zd, bool front, float dzdx, float dzdy, float zmax);

/* rg34xxsp-gpu-clip.c: a vertex in homogeneous window form, with its varyings */
#define RG_CLIP_MAX_VARY        16
#define RG_CLIP_MAX_VERTS       12

typedef struct RgClipVert {
    float h[4];                 /* x_w * w, y_w * w, z_w * w, w (w = 1 / the stored 1/w) */
    float v[RG_CLIP_MAX_VARY][4];
} RgClipVert;

/* planes to clip against (bits): */
#define RG_CLIP_NEAR            BIT(0)  /* z_w >= minimum z */
#define RG_CLIP_FAR             BIT(1)  /* z_w <= maximum z */

/*
 * Clip the triangle in[0..2] (nvary varyings each) against the view volume;
 * out receives the polygon (at most RG_CLIP_MAX_VERTS vertices). Returns its
 * vertex count (0: nothing left) and sets *clipped when a plane cut it.
 */
unsigned rg_clip_triangle(const RgClipVert *in, unsigned nvary, unsigned planes, float minz, float maxz,
                          RgClipVert *out, bool *clipped);

static inline uint64_t rg_w64(const uint32_t *w, unsigned i)
{
    return w[i] | (uint64_t)w[i + 1] << 32;
}

#endif
