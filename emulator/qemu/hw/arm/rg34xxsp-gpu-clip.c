/*
 * Anbernic RG34XX-SP (Allwinner H700 / H616 family) machine:
 * Mali-G31 model, primitive clipping.
 *
 * What the vertex stage leaves. Mesa's vertex shader ends with the
 * viewport transform (src/compiler/nir/nir_lower_viewport_transform.c,
 * called from bifrost_compile.c): it stores x_w = x_c / w_c * scale_x +
 * offset_x, the same for y and z (window coordinates, OpenGL ES 3.0.6
 * section 2.13.1), and 1/w_c (clamped to +-MAX_W_RECIP_ABS) instead of w_c.
 * The sign of 1/w is kept on purpose ("used in depth clipping
 * computations", the comment there).
 *
 * The clip volume of "Primitive Clipping" (OpenGL ES 3.2 section 12.4; the
 * section of the same title in ES 3.0.6) is
 * -w_c <= x_c, y_c, z_c <= w_c. Each of its planes is linear in the clip
 * coordinates, and so is the vector H = (x_w * w_c, y_w * w_c, z_w * w_c,
 * w_c) = (x_c * scale_x + offset_x * w_c, ...), which the model rebuilds
 * from the stored values. Clipping H by the images of the planes is
 * therefore the same as clipping in clip space: a new vertex at parameter t
 * of an edge gets H and every varying as t * P1 + (1 - t) * P2 (the same
 * section: the t of the clipped position also interpolates the vertex's
 * associated data), and the
 * window position of the new vertex is H / w_c.
 *
 * The planes:
 *  - near and far: z_w >= min Z and z_w <= max Z of the "Viewport" (Mesa
 *    stores the depth range there, pan_cmdstream.c panfrost_emit_viewport();
 *    z_c = -w_c maps to one end and z_c = w_c to the other, whichever order
 *    the range has), each only when the "Primitive" asks for it: "Low Depth
 *    Cull" [16] / "High Depth Cull" [17] of word 0, which Mesa sets from
 *    gallium's depth_clip_near / depth_clip_far (pan_jm.c);
 *  - the four side planes, as a guard band. Mesa clamps its scissor to the
 *    viewport (panfrost_emit_viewport()), so for the visible pixels clipping
 *    at x_c = +-w_c is the same as clipping further out and scissoring;
 *    the model clips at |x_w|, |y_w| <= RG_CLIP_GUARD pixels, which keeps
 *    the rasteriser's fixed-point arithmetic in range, and needs w_c > 0;
 *  - w_c >= RG_CLIP_W_EPS, implied by the side planes, kept so that the
 *    division by w_c stays finite.
 * inferred: the real tiler's clipping method is not public (it may use a
 * guard band and per-fragment depth discard, the "near/far discard" bits
 * of the renderer state); the model computes the result the clipping section asks
 * for, which differs from a guard-band method only in rounding.
 *
 * Copyright (c) 2026 The ReduxOS project
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include <math.h>
#include "qemu/bitops.h"
#include "rg34xxsp-gpu-render.h"

#define RG_CLIP_GUARD           8192.0f
#define RG_CLIP_W_EPS           1e-6f

enum { P_W, P_XMIN, P_XMAX, P_YMIN, P_YMAX, P_NEAR, P_FAR, P_COUNT };

/* signed distance of a vertex to a plane: >= 0 inside */
static inline float rg_clip_dist(const RgClipVert *v, unsigned p, float minz, float maxz)
{
    const float *h = v->h;

    switch (p) {
    case P_W:
        return h[3] - RG_CLIP_W_EPS;
    case P_XMIN:
        return h[0] + RG_CLIP_GUARD * h[3];
    case P_XMAX:
        return RG_CLIP_GUARD * h[3] - h[0];
    case P_YMIN:
        return h[1] + RG_CLIP_GUARD * h[3];
    case P_YMAX:
        return RG_CLIP_GUARD * h[3] - h[1];
    case P_NEAR:
        return h[2] - minz * h[3];
    default:
        return maxz * h[3] - h[2];
    }
}

static void rg_clip_lerp(const RgClipVert *a, const RgClipVert *b, float t, unsigned nvary, RgClipVert *o)
{
    unsigned i, k;

    for (k = 0; k < 4; k++) {
        o->h[k] = a->h[k] + t * (b->h[k] - a->h[k]);
    }
    for (i = 0; i < nvary; i++) {
        for (k = 0; k < 4; k++) {
            o->v[i][k] = a->v[i][k] + t * (b->v[i][k] - a->v[i][k]);
        }
    }
}

unsigned rg_clip_triangle(const RgClipVert *in, unsigned nvary, unsigned planes, float minz, float maxz,
                          RgClipVert *out, bool *clipped)
{
    RgClipVert buf[2][RG_CLIP_MAX_VERTS];
    unsigned n = 3, p, i, k, all = 0, any = 0;
    RgClipVert *src = buf[0], *dst = buf[1];

    *clipped = false;
    /* quick classification: inside everything (the common case) or outside one plane */
    for (p = 0; p < P_COUNT; p++) {
        unsigned outside = 0;

        if ((p == P_NEAR && !(planes & RG_CLIP_NEAR)) || (p == P_FAR && !(planes & RG_CLIP_FAR))) {
            continue;
        }
        for (i = 0; i < 3; i++) {
            if (!(rg_clip_dist(&in[i], p, minz, maxz) >= 0.0f)) {     /* NaN counts as outside */
                outside++;
            }
        }
        if (outside == 3) {
            all = 1;
        }
        if (outside) {
            any |= 1u << p;
        }
    }
    if (all) {
        *clipped = true;
        return 0;
    }
    if (!any) {
        memcpy(out, in, 3 * sizeof(*in));
        return 3;
    }

    *clipped = true;
    memcpy(src, in, 3 * sizeof(*in));
    for (p = 0; p < P_COUNT && n; p++) {
        unsigned m = 0;

        if (!(any & (1u << p))) {
            continue;
        }
        /* Sutherland-Hodgman against one plane */
        for (i = 0; i < n; i++) {
            const RgClipVert *a = &src[i], *b = &src[(i + 1) % n];
            float da = rg_clip_dist(a, p, minz, maxz), db = rg_clip_dist(b, p, minz, maxz);
            bool ina = da >= 0.0f, inb = db >= 0.0f;

            if (ina && m < RG_CLIP_MAX_VERTS) {
                dst[m++] = *a;
            }
            if (ina != inb && isfinite(da) && isfinite(db) && m < RG_CLIP_MAX_VERTS) {
                /* the new vertex is computed from the inside end, so the result does not depend on the order */
                if (ina) {
                    rg_clip_lerp(a, b, da / (da - db), nvary, &dst[m]);
                } else {
                    rg_clip_lerp(b, a, db / (db - da), nvary, &dst[m]);
                }
                m++;
            }
        }
        n = m < 3 ? 0 : m;
        src = dst;
        dst = src == buf[0] ? buf[1] : buf[0];
    }
    for (k = 0; k < n; k++) {
        out[k] = src[k];
    }
    return n;
}
