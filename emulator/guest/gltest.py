#!/usr/bin/env python3
# gltest.py [test ...]: draw known pictures through the image's own Mesa (EGL + GLES2 on the panfrost render node,
# reached with ctypes) and compare what glReadPixels returns with values computed here, independently of the GPU
# model: this file knows nothing of job descriptors or Bifrost. One "== gl-<test>: ok|FAIL ..." line per test.
# The reference rules are the OpenGL ES 2.0/3.0 specification's (rasterisation: pixel centres at half-integers,
# ES 3.0.6 section 3.6.1; nearest/linear texture filtering: 3.8.10; blending: 4.1.7; unorm conversion: 2.1.6.1).
# Tests: info flat fan strip edges smooth persp texnearest texlinear texrepeat blend scissor mediump tex4444
#        tex565 texla branch discard whole
#        depth depth24s8 depthmask stencil clip-nearfar clip-w clip-side cull polyoffset mipmap (added later)
#        flatvary fragcoord alu intattr texfetch (added with the 3D emulator core's instructions)
# SPDX-License-Identifier: GPL-2.0-only
import ctypes, glob, math, os, struct, sys
from ctypes import c_void_p, c_int, c_uint, c_float, c_char_p, byref, POINTER

W = H = 64

def find_node():
    for n in sorted(glob.glob('/dev/dri/renderD*')):
        try:
            link = os.readlink('/sys/class/drm/%s/device/driver' % os.path.basename(n))
        except OSError:
            continue
        if link.endswith('/panfrost'):
            return n
    return None

class GL:
    def __init__(self):
        node = find_node()
        if not node:
            raise SystemExit('== gl-info: none (panfrost not bound)')
        self.egl = egl = ctypes.CDLL('libEGL.so.1')
        self.gl = gl = ctypes.CDLL('libGLESv2.so.2')
        gbm = ctypes.CDLL('libgbm.so.1')
        gbm.gbm_create_device.restype = c_void_p
        egl.eglGetPlatformDisplay.restype = c_void_p
        egl.eglGetPlatformDisplay.argtypes = [c_uint, c_void_p, c_void_p]
        egl.eglCreateContext.restype = c_void_p
        egl.eglCreateContext.argtypes = [c_void_p, c_void_p, c_void_p, c_void_p]
        egl.eglInitialize.argtypes = [c_void_p, c_void_p, c_void_p]
        egl.eglMakeCurrent.argtypes = [c_void_p, c_void_p, c_void_p, c_void_p]
        gl.glGetString.restype = c_char_p
        self.fd = os.open(node, os.O_RDWR)
        dev = gbm.gbm_create_device(self.fd)
        dpy = egl.eglGetPlatformDisplay(0x31D7, dev, None)          # EGL_PLATFORM_GBM_KHR
        if not dpy or not egl.eglInitialize(dpy, None, None):
            raise SystemExit('== gl-info: FAIL eglInitialize error=0x%x' % egl.eglGetError())
        egl.eglBindAPI(0x30A0)                                      # EGL_OPENGL_ES_API
        attrs = (c_int * 3)(0x3098, 2, 0x3038)                      # EGL_CONTEXT_CLIENT_VERSION 2, EGL_NONE
        ctx = egl.eglCreateContext(dpy, None, None, attrs)          # EGL_KHR_no_config_context
        if not ctx or not egl.eglMakeCurrent(dpy, None, None, ctx):  # EGL_KHR_surfaceless_context
            raise SystemExit('== gl-info: FAIL context error=0x%x' % egl.eglGetError())
        self.node = node
        self.renderer = gl.glGetString(0x1F01).decode()
        self.version = gl.glGetString(0x1F02).decode()
        # framebuffer: a W x H RGBA8 texture
        t = c_uint(); gl.glGenTextures(1, byref(t)); gl.glBindTexture(0x0DE1, t)
        gl.glTexImage2D(0x0DE1, 0, 0x1908, W, H, 0, 0x1908, 0x1401, None)
        gl.glTexParameteri(0x0DE1, 0x2801, 0x2600); gl.glTexParameteri(0x0DE1, 0x2800, 0x2600)
        f = c_uint(); gl.glGenFramebuffers(1, byref(f)); gl.glBindFramebuffer(0x8D40, f)
        gl.glFramebufferTexture2D(0x8D40, 0x8CE0, 0x0DE1, t, 0)
        st = gl.glCheckFramebufferStatus(0x8D40)
        if st != 0x8CD5:
            raise SystemExit('== gl-info: FAIL framebuffer status 0x%x' % st)
        gl.glViewport(0, 0, W, H)
        self.progs = {}

    def program(self, vs, fs):
        gl = self.gl
        key = (vs, fs)
        if key in self.progs:
            gl.glUseProgram(self.progs[key]); return self.progs[key]
        p = gl.glCreateProgram()
        for typ, src in ((0x8B31, vs), (0x8B30, fs)):
            s = gl.glCreateShader(typ)
            b = c_char_p(src.encode())
            gl.glShaderSource(s, 1, byref(b), None); gl.glCompileShader(s)
            ok = c_int(); gl.glGetShaderiv(s, 0x8B81, byref(ok))
            if not ok.value:
                log = ctypes.create_string_buffer(1024); gl.glGetShaderInfoLog(s, 1024, None, log)
                raise RuntimeError('shader: ' + log.value.decode())
            gl.glAttachShader(p, s)
        for i, n in enumerate((b'a0', b'a1', b'a2')):
            gl.glBindAttribLocation(p, i, n)
        gl.glLinkProgram(p)
        ok = c_int(); gl.glGetProgramiv(p, 0x8B82, byref(ok))
        if not ok.value:
            raise RuntimeError('link failed')
        gl.glUseProgram(p)
        self.progs[key] = p
        return p

    def attribs(self, *arrays):
        # arrays: (components, [floats]); kept alive in self
        self.keep = []
        for i, (n, data) in enumerate(arrays):
            a = (c_float * len(data))(*data); self.keep.append(a)
            self.gl.glVertexAttribPointer(i, n, 0x1406, 0, 0, a); self.gl.glEnableVertexAttribArray(i)
        for i in range(len(arrays), 3):
            self.gl.glDisableVertexAttribArray(i)

    def clear(self, r, g, b, a):
        self.gl.glClearColor(c_float(r), c_float(g), c_float(b), c_float(a)); self.gl.glClear(0x4000)

    def read(self):
        buf = ctypes.create_string_buffer(W * H * 4)
        self.gl.glReadPixels(0, 0, W, H, 0x1908, 0x1401, buf)
        return buf.raw

def px(buf, x, y):
    return tuple(buf[4 * (y * W + x):4 * (y * W + x) + 4])

def unorm(c):
    return int(math.floor(min(max(c, 0.0), 1.0) * 255.0 + 0.5))

def to_win(v):          # clip (x, y, w) -> window coordinates
    return ((v[0] / v[2] + 1) * W / 2, (v[1] / v[2] + 1) * H / 2)

def bary(tri, x, y):    # barycentric coordinates of pixel centre (x + .5, y + .5), None outside or on an edge
    (x0, y0), (x1, y1), (x2, y2) = tri
    cx, cy = x + 0.5, y + 0.5
    d = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0)
    if d == 0:
        return None
    b1 = ((cx - x0) * (y2 - y0) - (x2 - x0) * (cy - y0)) / d
    b2 = ((x1 - x0) * (cy - y0) - (cx - x0) * (y1 - y0)) / d
    b0 = 1 - b1 - b2
    return (b0, b1, b2)

SNAP = 1.0 / 64         # see near()

def classify(b, eps=1e-9):
    if b is None or min(b) < -eps:
        return 'out'
    if min(b) <= eps:
        return 'edge'
    return 'in'

def near(tri, x, y):
    # 'in', 'out', or 'edge' when the pixel centre is within SNAP pixels of an edge line. The GPU works on
    # vertex positions rounded to its subpixel grid (OpenGL ES 3.0.6 section 3.6.1 allows that: at least 4
    # subpixel bits), so a centre closer to an edge than the rounding can move it has no single right answer.
    b = bary(tri, x, y)
    if b is None:
        return 'out'
    (x0, y0), (x1, y1), (x2, y2) = tri
    d = abs((x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0))
    opp = [math.hypot(x2 - x1, y2 - y1), math.hypot(x0 - x2, y0 - y2), math.hypot(x1 - x0, y1 - y0)]
    dist = [b[i] * d / opp[i] if opp[i] else 0.0 for i in range(3)]
    if min(dist) < -SNAP:
        return 'out'
    if min(dist) <= SNAP:
        return 'edge'
    return 'in'

VS_FLAT = 'attribute vec4 a0; void main() { gl_Position = a0; }'
FS_FLAT = 'precision highp float; uniform vec4 c; void main() { gl_FragColor = c; }'
FS_FLAT_M = 'precision mediump float; uniform vec4 c; void main() { gl_FragColor = c; }'
VS_COL = 'attribute vec4 a0; attribute vec4 a1; varying highp vec4 v; void main() { gl_Position = a0; v = a1; }'
FS_COL = 'precision highp float; varying highp vec4 v; void main() { gl_FragColor = v; }'
VS_TEX = 'attribute vec4 a0; attribute vec2 a1; varying highp vec2 t; void main() { gl_Position = a0; t = a1; }'
FS_TEX = 'precision highp float; varying highp vec2 t; uniform sampler2D s; void main() { gl_FragColor = texture2D(s, t); }'

def compare(buf, expect, tol=0):
    # expect(x, y) -> (r, g, b, a) or None for "do not care"; returns (checked, wrong, first wrong)
    n = bad = 0; first = None
    for y in range(H):
        for x in range(W):
            e = expect(x, y)
            if e is None:
                continue
            n += 1
            g = px(buf, x, y)
            if any(abs(g[i] - e[i]) > tol for i in range(4)):
                bad += 1
                if first is None:
                    first = (x, y, g, e)
    return n, bad, first

def report(name, n, bad, first, extra=''):
    print('== gl-%s: %s checked=%d wrong=%d%s%s' % (name, 'ok' if bad == 0 and n > 0 else 'FAIL', n, bad,
          (' first=%s' % (first,)) if first else '', (' ' + extra) if extra else ''))

def tri_expect(tris, col, bg):
    # pixels strictly inside one triangle -> col, strictly outside all -> bg, on an edge -> not checked
    def e(x, y):
        cls = [near(t, x, y) for t in tris]
        if 'in' in cls:
            return col
        if 'edge' in cls:
            return None
        return bg
    return e

def t_info(g):
    print('== gl-info: node=%s renderer="%s" version="%s"' % (g.node, g.renderer, g.version))

def draw_flat(g, verts, mode, col, fs=FS_FLAT):
    p = g.program(VS_FLAT, fs)
    g.gl.glUniform4f(g.gl.glGetUniformLocation(p, b'c'), *[c_float(c) for c in col])
    flat = []
    for v in verts:
        flat += [v[0], v[1], 0.0, 1.0]
    g.attribs((4, flat))
    g.gl.glDrawArrays(mode, 0, len(verts))

def t_flat(g, name='flat', fs=FS_FLAT):
    # one triangle whose edges pass through no pixel centre (coordinates off the half-pixel grid)
    verts = [(-0.71, -0.62), (0.83, -0.41), (-0.12, 0.77)]
    g.clear(0.2, 0.4, 0.6, 1.0)
    draw_flat(g, verts, 4, (1.0, 0.5, 0.25, 1.0), fs)
    buf = g.read()
    tri = [to_win((v[0], v[1], 1.0)) for v in verts]
    n, bad, first = compare(buf, tri_expect([tri], (255, 128, 64, 255), (51, 102, 153, 255)))
    inside = sum(1 for y in range(H) for x in range(W) if classify(bary(tri, x, y)) == 'in')
    report(name, n, bad, first, 'inside=%d' % inside)

def t_mediump(g):
    t_flat(g, 'mediump', FS_FLAT_M)

def t_fan(g):
    verts = [(0.03, 0.05), (-0.8, -0.7), (0.7, -0.75), (0.85, 0.6), (-0.6, 0.8)]
    g.clear(0, 0, 0, 1)
    draw_flat(g, verts, 6, (0.0, 1.0, 0.0, 1.0))
    w = [to_win((v[0], v[1], 1.0)) for v in verts]
    tris = [[w[0], w[i], w[i + 1]] for i in range(1, 4)]
    n, bad, first = compare(g.read(), tri_expect(tris, (0, 255, 0, 255), (0, 0, 0, 255)))
    report('fan', n, bad, first)

def t_strip(g):
    verts = [(-0.9, -0.8), (-0.85, 0.7), (-0.2, -0.75), (0.1, 0.8), (0.8, -0.6), (0.9, 0.9)]
    g.clear(0, 0, 0, 1)
    draw_flat(g, verts, 5, (0.0, 0.0, 1.0, 1.0))
    w = [to_win((v[0], v[1], 1.0)) for v in verts]
    tris = [[w[i], w[i + 1], w[i + 2]] for i in range(4)]
    n, bad, first = compare(g.read(), tri_expect(tris, (0, 0, 255, 255), (0, 0, 0, 255)))
    report('strip', n, bad, first)

def t_edges(g):
    # Two triangles sharing a diagonal, all edges through pixel centres or on pixel boundaries, drawn with additive
    # blending: section 3.6.1 demands that every pixel centre of the union is drawn exactly once, so a pixel is
    # (64,64,64) and never 0 or 128, whichever of the two triangles the rule gives a shared-edge pixel to.
    gl = g.gl
    g.clear(0, 0, 0, 0)
    gl.glEnable(0x0BE2); gl.glBlendFunc(1, 1)
    q = [(-0.5, -0.5), (0.5, -0.5), (0.5, 0.5), (-0.5, 0.5)]          # window 16..48: pixel boundaries
    draw_flat(g, [q[0], q[1], q[2], q[0], q[2], q[3]], 4, (0.25, 0.25, 0.25, 0.25))
    # and a second pair whose outer edges run through pixel centres (window 4.5 .. 12.5)
    a, b = 4.5 / 32 - 1, 12.5 / 32 - 1
    q2 = [(a, a), (b, a), (b, b), (a, b)]
    draw_flat(g, [q2[0], q2[1], q2[2], q2[0], q2[2], q2[3]], 4, (0.25, 0.25, 0.25, 0.25))
    gl.glDisable(0x0BE2)
    buf = g.read()
    def e(x, y):
        if 16 <= x < 48 and 16 <= y < 48:
            return (64, 64, 64, 64)
        if 3 <= x <= 13 and 3 <= y <= 13:
            return None             # the second quad: counted below
        return (0, 0, 0, 0)
    n, bad, first = compare(buf, e)
    # second quad: interior 5..11 must be single coverage; the centre-line rows/columns 4 and 12 are in or out as
    # a whole and never double: exactly 8 x 8 pixels in total, and no value other than 0 or 64
    vals = [px(buf, x, y)[0] for y in range(3, 14) for x in range(3, 14)]
    cnt = sum(1 for v in vals if v == 64)
    odd = sum(1 for v in vals if v not in (0, 64))
    inner = all(px(buf, x, y)[0] == 64 for y in range(5, 12) for x in range(5, 12))
    ok2 = cnt == 64 and odd == 0 and inner
    report('edges', n, bad + (0 if ok2 else 1), first, 'centre-edge-quad covered=%d (want 64) other-values=%d' % (cnt, odd))

def t_smooth(g):
    verts = [(-0.9, -0.9), (0.9, -0.8), (0.0, 0.9)]
    cols = [(1, 0, 0, 1), (0, 1, 0, 1), (0, 0, 1, 0.5)]
    g.clear(0, 0, 0, 0)
    g.program(VS_COL, FS_COL)
    flat = []; cf = []
    for v, c in zip(verts, cols):
        flat += [v[0], v[1], 0.0, 1.0]; cf += list(c)
    g.attribs((4, flat), (4, cf))
    g.gl.glDrawArrays(4, 0, 3)
    tri = [to_win((v[0], v[1], 1.0)) for v in verts]
    def e(x, y):
        b = bary(tri, x, y)
        c = classify(b)
        if c == 'edge':
            return None
        if c == 'out':
            return (0, 0, 0, 0)
        return tuple(unorm(sum(b[i] * cols[i][k] for i in range(3))) for k in range(4))
    n, bad, first = compare(g.read(), e, 1)
    report('smooth', n, bad, first, 'tolerance=1')

def t_persp(g):
    # a quad with w = 1 on the left and w = 4 on the right: the varying must follow section 3.6.1 equation 3.9
    ws = [1.0, 4.0, 4.0, 1.0]
    ndc = [(-0.8, -0.8), (0.8, -0.8), (0.8, 0.8), (-0.8, 0.8)]
    cols = [(0, 0, 0, 1), (1, 0, 0, 1), (1, 1, 0, 1), (0, 1, 0, 1)]
    g.clear(0, 0, 0, 0)
    g.program(VS_COL, FS_COL)
    order = [0, 1, 2, 0, 2, 3]
    flat = []; cf = []
    for i in order:
        flat += [ndc[i][0] * ws[i], ndc[i][1] * ws[i], 0.0, ws[i]]; cf += list(cols[i])
    g.attribs((4, flat), (4, cf))
    g.gl.glDrawArrays(4, 0, 6)
    win = [to_win((ndc[i][0], ndc[i][1], 1.0)) for i in range(4)]
    tris = [(0, 1, 2), (0, 2, 3)]
    def e(x, y):
        res = None
        for t in tris:
            b = bary([win[i] for i in t], x, y)
            c = classify(b)
            if c == 'edge':
                return None
            if c == 'in':
                q = [b[k] / ws[t[k]] for k in range(3)]
                s = sum(q)
                res = tuple(unorm(sum(q[k] * cols[t[k]][ch] for k in range(3)) / s) for ch in range(4))
        return res if res else (0, 0, 0, 0)
    buf = g.read()
    n, bad, first = compare(buf, e, 2)
    # the middle column would be 128 red with screen-linear interpolation; perspective makes it 51 (0.2)
    report('persp', n, bad, first, 'tolerance=2 centre=%s (perspective 51, linear 128)' % (px(buf, 32, 32),))

def make_tex(g, tw, th, filt, wrap, texel, fmt=0x1908, typ=0x1401):
    gl = g.gl
    data = bytearray()
    for y in range(th):
        for x in range(tw):
            data += bytes(texel(x, y))
    t = c_uint(); gl.glGenTextures(1, byref(t)); gl.glActiveTexture(0x84C0); gl.glBindTexture(0x0DE1, t)
    gl.glPixelStorei(0x0CF5, 1)
    gl.glTexImage2D(0x0DE1, 0, fmt, tw, th, 0, fmt, typ, bytes(data))
    gl.glTexParameteri(0x0DE1, 0x2801, filt); gl.glTexParameteri(0x0DE1, 0x2800, filt)
    gl.glTexParameteri(0x0DE1, 0x2802, wrap); gl.glTexParameteri(0x0DE1, 0x2803, wrap)
    return t

def texel_fn(x, y):
    return ((x * 37 + 11) & 255, (y * 53 + 7) & 255, ((x ^ y) * 29 + 3) & 255, 255 - ((x + y) * 9 & 255))

def draw_tex(g, tex, uv0, uv1):
    p = g.program(VS_TEX, FS_TEX)
    g.gl.glBindTexture(0x0DE1, tex)
    g.gl.glUniform1i(g.gl.glGetUniformLocation(p, b's'), 0)
    q = [(-1, -1), (1, -1), (1, 1), (-1, 1)]
    uv = [(uv0, uv0), (uv1, uv0), (uv1, uv1), (uv0, uv1)]
    flat = []; tf = []
    for i in [0, 1, 2, 0, 2, 3]:
        flat += [q[i][0], q[i][1], 0.0, 1.0]; tf += list(uv[i])
    g.attribs((4, flat), (2, tf))
    g.gl.glDrawArrays(4, 0, 6)

def t_texnearest(g):
    # 16x16 texture over the whole 64x64 target, nearest: pixel (x, y) shows texel (x // 4, y // 4)
    tex = make_tex(g, 16, 16, 0x2600, 0x812F, texel_fn)
    g.clear(0, 0, 0, 0)
    draw_tex(g, tex, 0.0, 1.0)
    n, bad, first = compare(g.read(), lambda x, y: texel_fn(x // 4, y // 4))
    report('texnearest', n, bad, first)

def bilinear(tw, th, u, v, wrap):
    # ES 3.0.6 3.8.10: i0 = floor(u - 1/2), weights frac(u - 1/2)
    def w(i, n):
        if wrap == 0x2901:
            return i % n
        return min(max(i, 0), n - 1)
    fu, fv = u - 0.5, v - 0.5
    i0, j0 = math.floor(fu), math.floor(fv)
    a, b = fu - i0, fv - j0
    out = []
    t00, t10 = texel_fn(w(i0, tw), w(j0, th)), texel_fn(w(i0 + 1, tw), w(j0, th))
    t01, t11 = texel_fn(w(i0, tw), w(j0 + 1, th)), texel_fn(w(i0 + 1, tw), w(j0 + 1, th))
    for k in range(4):
        out.append((1 - a) * (1 - b) * t00[k] + a * (1 - b) * t10[k] + (1 - a) * b * t01[k] + a * b * t11[k])
    return tuple(int(math.floor(c + 0.5)) for c in out)

def t_texlinear(g):
    # 16x16 texture magnified 4x with linear filtering and clamp to edge; +-2 allows for the filter's fixed-point
    # weights on real hardware and float rounding
    tex = make_tex(g, 16, 16, 0x2601, 0x812F, texel_fn)
    g.clear(0, 0, 0, 0)
    draw_tex(g, tex, 0.0, 1.0)
    n, bad, first = compare(g.read(), lambda x, y: bilinear(16, 16, (x + 0.5) / 4, (y + 0.5) / 4, 0x812F), 2)
    report('texlinear', n, bad, first, 'tolerance=2')

def t_texrepeat(g):
    # coordinates 0..2 with GL_REPEAT, nearest, 8x8 texture: pixel (x, y) shows texel ((x // 4) % 8, (y // 4) % 8)
    tex = make_tex(g, 8, 8, 0x2600, 0x2901, texel_fn)
    g.clear(0, 0, 0, 0)
    draw_tex(g, tex, 0.0, 2.0)
    n, bad, first = compare(g.read(), lambda x, y: texel_fn((x // 4) % 8, (y // 4) % 8))
    report('texrepeat', n, bad, first)

def t_tex4444(g):
    # GL_RGBA / GL_UNSIGNED_SHORT_4_4_4_4: red in the top nibble (OpenGL ES packed pixel type); 4-bit c -> c / 15
    def v(x, y):
        return ((x * 5 + y) & 15, (y * 3 + 1) & 15, (x ^ y) & 15, 15 - ((x + y) & 15))
    def raw(x, y):
        r, gr, b, a = v(x, y)
        return struct.pack('<H', r << 12 | gr << 8 | b << 4 | a)
    tex = make_tex(g, 16, 16, 0x2600, 0x812F, raw, 0x1908, 0x8033)
    g.clear(0, 0, 0, 0)
    draw_tex(g, tex, 0.0, 1.0)
    n, bad, first = compare(g.read(), lambda x, y: tuple(c * 17 for c in v(x // 4, y // 4)))
    report('tex4444', n, bad, first)

def t_tex565(g):
    # GL_RGB / GL_UNSIGNED_SHORT_5_6_5: red in the top five bits; alpha reads 1
    def v(x, y):
        return ((x * 3 + y) & 31, (y * 7 + x) & 63, (x ^ (y * 2)) & 31)
    def raw(x, y):
        r, gr, b = v(x, y)
        return struct.pack('<H', r << 11 | gr << 5 | b)
    tex = make_tex(g, 16, 16, 0x2600, 0x812F, raw, 0x1907, 0x8363)
    g.clear(0, 0, 0, 0)
    draw_tex(g, tex, 0.0, 1.0)
    def e(x, y):
        r, gr, b = v(x // 4, y // 4)
        return (unorm(r / 31.0), unorm(gr / 63.0), unorm(b / 31.0), 255)
    # +-1: Mesa gives the fragment output to the blender as 16-bit floats, which cannot hold n/31 exactly
    n, bad, first = compare(g.read(), e, 1)
    report('tex565', n, bad, first, 'tolerance=1')

def t_texla(g):
    # GL_LUMINANCE_ALPHA bytes read as (L, L, L, A) (OpenGL ES 2.0 unsized format)
    def v(x, y):
        return ((x * 41 + y * 3) & 255, (y * 59 + x) & 255)
    tex = make_tex(g, 16, 16, 0x2600, 0x812F, v, 0x190A, 0x1401)
    g.clear(0, 0, 0, 0)
    draw_tex(g, tex, 0.0, 1.0)
    def e(x, y):
        l, a = v(x // 4, y // 4)
        return (l, l, l, a)
    n, bad, first = compare(g.read(), e)
    report('texla', n, bad, first)

FS_BRANCH = ('precision highp float; varying highp vec2 t; uniform sampler2D s; uniform vec4 c; uniform float u; '
             'void main() { if (u > 0.5) { gl_FragColor = texture2D(s, t) * c; } else { gl_FragColor = c; } }')

def t_branch(g):
    # a shader with real control flow (a texture lookup on one side of an if on a uniform), drawn once each way:
    # left half takes the texture side, right half the other
    gl = g.gl
    tex = make_tex(g, 16, 16, 0x2600, 0x812F, texel_fn)
    g.clear(0, 0, 0, 0)
    p = g.program(VS_TEX, FS_BRANCH)
    gl.glUniform1i(gl.glGetUniformLocation(p, b's'), 0)
    c = (1.0, 0.5, 0.25, 1.0)
    gl.glUniform4f(gl.glGetUniformLocation(p, b'c'), *[c_float(k) for k in c])
    for u, x0, x1 in ((1.0, -1.0, 0.0), (0.0, 0.0, 1.0)):
        gl.glUniform1f(gl.glGetUniformLocation(p, b'u'), c_float(u))
        q = [(x0, -1), (x1, -1), (x1, 1), (x0, 1)]
        uv = [((a + 1) / 2, (b + 1) / 2) for a, b in q]
        flat = []; tf = []
        for i in [0, 1, 2, 0, 2, 3]:
            flat += [q[i][0], q[i][1], 0.0, 1.0]; tf += list(uv[i])
        g.attribs((4, flat), (2, tf))
        gl.glDrawArrays(4, 0, 6)
    def e(x, y):
        if x >= 32:
            return tuple(unorm(k) for k in c)
        tx = texel_fn(x // 4, y // 4)
        return tuple(unorm(tx[k] / 255.0 * c[k]) for k in range(4))
    n, bad, first = compare(g.read(), e, 1)
    report('branch', n, bad, first, 'tolerance=1')

FS_DISCARD = ('precision highp float; varying highp vec2 t; uniform vec4 c; '
              'void main() { if (t.x > 0.5) discard; gl_FragColor = c; }')

def t_discard(g):
    # discard on the right half: those pixels keep the clear colour
    gl = g.gl
    g.clear(0, 0, 1, 1)
    p = g.program(VS_TEX, FS_DISCARD)
    gl.glUniform4f(gl.glGetUniformLocation(p, b'c'), c_float(1.0), c_float(1.0), c_float(0.0), c_float(1.0))
    q = [(-1, -1), (1, -1), (1, 1), (-1, 1)]
    flat = []; tf = []
    for i in [0, 1, 2, 0, 2, 3]:
        flat += [q[i][0], q[i][1], 0.0, 1.0]; tf += [(q[i][0] + 1) / 2, (q[i][1] + 1) / 2]
    g.attribs((4, flat), (2, tf))
    gl.glDrawArrays(4, 0, 6)
    n, bad, first = compare(g.read(), lambda x, y: None if x in (31, 32) else
                            ((255, 255, 0, 255) if x < 32 else (0, 0, 255, 255)))
    report('discard', n, bad, first)

# GLSL ES 3.10 bitCount (section 8.8): Mesa 25.2.8 compiles it to POPCOUNT.i32, which the model does not have (sin, the
# instruction this test used before, is modelled since FSIN_TABLE/FCOS_TABLE: E27)
VS_WHOLE = '#version 310 es\nin vec4 a0; in vec2 a1; out highp vec2 t; void main() { gl_Position = a0; t = a1; }'
FS_WHOLE = ('#version 310 es\nprecision highp float; in highp vec2 t; out vec4 o; '
            'void main() { o = vec4(floor(t.x * 4.0) / 4.0, float(bitCount(uint(t.y * 64.0))) / 8.0, 0.0, 1.0); }')

def t_whole(g):
    # A shader with operations (floor, bitCount) an emulated GPU may not have. Two honest outcomes: the draw is right,
    # or it was dropped whole and every pixel still has the clear colour (the host counter says which
    # instruction). Anything in between (some pixels drawn, or drawn wrong) is a failure.
    gl = g.gl
    g.clear(0, 0, 1, 1)
    if not es3(g):
        print('== gl-whole: FAIL no ES 3 context (%s)' % g.version); return
    g.program(VS_WHOLE, FS_WHOLE)
    q = [(-1, -1), (1, -1), (1, 1), (-1, 1)]
    flat = []; tf = []
    for i in [0, 1, 2, 0, 2, 3]:
        flat += [q[i][0], q[i][1], 0.0, 1.0]; tf += [(q[i][0] + 1) / 2, (q[i][1] + 1) / 2]
    g.attribs((4, flat), (2, tf))
    gl.glDrawArrays(4, 0, 6)
    buf = g.read()
    def e(x, y):
        return (unorm(math.floor((x + 0.5) / 64 * 4) / 4), unorm(bin(y).count('1') / 8), 0, 255)
    n, bad, first = compare(buf, e, 2)
    n2, bad2, first2 = compare(buf, lambda x, y: (0, 0, 255, 255))
    if bad == 0:
        print('== gl-whole: ok drawn checked=%d wrong=0 tolerance=2' % n)
    elif bad2 == 0:
        print('== gl-whole: ok dropped-whole checked=%d untouched=%d' % (n2, n2))
    else:
        print('== gl-whole: FAIL partly drawn: wrong-as-drawn=%d wrong-as-untouched=%d first=%s' % (bad, bad2, first))

def t_blend(g):
    # opaque rectangle, then a half-transparent one over part of it: SRC_ALPHA, ONE_MINUS_SRC_ALPHA (4.1.7)
    gl = g.gl
    bg = (0.1, 0.2, 0.3, 1.0); ca = (0.9, 0.3, 0.1, 1.0); cb = (0.2, 0.8, 0.4, 0.6)
    g.clear(*bg)
    def rect(x0, y0, x1, y1):
        f = lambda v: v / 32.0 - 1
        q = [(f(x0), f(y0)), (f(x1), f(y0)), (f(x1), f(y1)), (f(x0), f(y1))]
        return [q[0], q[1], q[2], q[0], q[2], q[3]]
    draw_flat(g, rect(8, 8, 40, 40), 4, ca)
    gl.glEnable(0x0BE2); gl.glBlendFunc(0x0302, 0x0303)
    draw_flat(g, rect(24, 24, 56, 56), 4, cb)
    gl.glDisable(0x0BE2)
    def mix(d):
        # destination is what is stored: 8-bit values
        ds = [unorm(c) / 255.0 for c in d]
        return tuple(unorm(cb[k] * cb[3] + ds[k] * (1 - cb[3])) for k in range(4))
    def e(x, y):
        a = 8 <= x < 40 and 8 <= y < 40
        b = 24 <= x < 56 and 24 <= y < 56
        if b:
            return mix(ca if a else bg)
        return tuple(unorm(c) for c in (ca if a else bg))
    buf = g.read()
    n, bad, first = compare(buf, e, 1)
    report('blend', n, bad, first, 'tolerance=1 overlap=%s' % (px(buf, 30, 30),))

def t_scissor(g):
    gl = g.gl
    g.clear(0, 0, 0, 1)
    gl.glEnable(0x0C11); gl.glScissor(10, 20, 30, 17)
    draw_flat(g, [(-1, -1), (1, -1), (1, 1), (-1, -1), (1, 1), (-1, 1)], 4, (1.0, 1.0, 1.0, 1.0))
    gl.glDisable(0x0C11)
    n, bad, first = compare(g.read(), lambda x, y: (255, 255, 255, 255) if 10 <= x < 40 and 20 <= y < 37 else (0, 0, 0, 255))
    report('scissor', n, bad, first)

TESTS = [('info', t_info), ('flat', t_flat), ('fan', t_fan), ('strip', t_strip), ('edges', t_edges),
         ('smooth', t_smooth), ('persp', t_persp), ('texnearest', t_texnearest), ('texlinear', t_texlinear),
         ('texrepeat', t_texrepeat), ('blend', t_blend), ('scissor', t_scissor), ('mediump', t_mediump),
         ('tex4444', t_tex4444), ('tex565', t_tex565), ('texla', t_texla), ('branch', t_branch), ('discard', t_discard), ('whole', t_whole)]

# ---- 3D state (added for depth/stencil, clipping, culling, polygon offset, mipmaps) ----
# References: OpenGL ES 3.0.6 sections 2.13.1 (viewport and depth range: z_w = (f - n) / 2 * z_ndc + (n + f) / 2),
# "Primitive Clipping" (ES 3.2 section 12.4: the clip volume -w <= x, y, z <= w; clipped vertices and their
# varyings at the same t), 3.6.1 (face: sign of the window-space area; window z interpolated linearly), 3.6.2 (polygon
# offset: o = m * factor + r * units, m = max |dz/dx|, |dz/dy| allowed), 3.8.10 (level of detail, mipmap level
# selection), 4.1.4 (stencil), 4.1.5 (depth). Everything expected is computed here from those rules.

GL_DEPTH_TEST, GL_STENCIL_TEST, GL_CULL_FACE, GL_POLYGON_OFFSET_FILL = 0x0B71, 0x0B90, 0x0B44, 0x8037

def attach_zs(g, fmt):
    # a depth (or depth+stencil) renderbuffer on the test framebuffer: fmt 0x81A5 DEPTH_COMPONENT16,
    # 0x88F0 DEPTH24_STENCIL8 (OES_packed_depth_stencil / ES 3.0)
    gl = g.gl
    rb = c_uint(); gl.glGenRenderbuffers(1, byref(rb)); gl.glBindRenderbuffer(0x8D41, rb)
    gl.glRenderbufferStorage(0x8D41, fmt, W, H)
    gl.glFramebufferRenderbuffer(0x8D40, 0x8D00, 0x8D41, rb)
    if fmt == 0x88F0:
        gl.glFramebufferRenderbuffer(0x8D40, 0x8D20, 0x8D41, rb)
    st = gl.glCheckFramebufferStatus(0x8D40)
    g.zs_rb = rb
    return st == 0x8CD5

def detach_zs(g):
    gl = g.gl
    gl.glFramebufferRenderbuffer(0x8D40, 0x8D00, 0x8D41, 0)
    gl.glFramebufferRenderbuffer(0x8D40, 0x8D20, 0x8D41, 0)
    gl.glDeleteRenderbuffers(1, byref(g.zs_rb))
    for cap in (GL_DEPTH_TEST, GL_STENCIL_TEST, GL_CULL_FACE, GL_POLYGON_OFFSET_FILL):
        gl.glDisable(cap)
    gl.glDepthMask(1); gl.glColorMask(1, 1, 1, 1); gl.glStencilMask(0xff)

def clear_zs(g, col, depth=1.0, stencil=0):
    gl = g.gl
    gl.glClearColor(*[c_float(c) for c in col]); gl.glClearDepthf(c_float(depth)); gl.glClearStencil(stencil)
    gl.glClear(0x4000 | 0x0100 | 0x0400)

def draw_clip(g, verts, mode, col):
    # verts: clip coordinates (x, y, z, w), one flat colour
    p = g.program(VS_FLAT, FS_FLAT)
    g.gl.glUniform4f(g.gl.glGetUniformLocation(p, b'c'), *[c_float(c) for c in col])
    flat = []
    for v in verts:
        flat += list(v)
    g.attribs((4, flat))
    g.gl.glDrawArrays(mode, 0, len(verts))

def win_of(v):          # clip (x, y, z, w) -> window (x, y, z) with the default depth range [0, 1]
    return ((v[0] / v[3] + 1) * W / 2, (v[1] / v[3] + 1) * H / 2, (v[2] / v[3] + 1) / 2)

def zplane(tri3):
    # window z as an affine function of the pixel centre over a triangle given in window (x, y, z)
    (x0, y0, z0), (x1, y1, z1), (x2, y2, z2) = tri3
    d = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0)
    a = ((z1 - z0) * (y2 - y0) - (z2 - z0) * (y1 - y0)) / d
    b = ((x1 - x0) * (z2 - z0) - (x2 - x0) * (z1 - z0)) / d
    return lambda x, y: z0 + a * (x + 0.5 - x0) + b * (y + 0.5 - y0), a, b

def t_depth(g, name='depth', fmt=0x81A5):
    # two intersecting triangles (their planes cross inside the picture); LESS keeps the nearer one at each pixel
    gl = g.gl
    if not attach_zs(g, fmt):
        report(name, 0, 1, None, 'framebuffer incomplete'); return
    clear_zs(g, (0, 0, 0, 1), 1.0)
    gl.glEnable(GL_DEPTH_TEST); gl.glDepthFunc(0x0201)            # GL_LESS
    A = [(-0.9, -0.9, -0.6, 1), (0.9, -0.85, 0.7, 1), (0.0, 0.9, 0.1, 1)]
    B = [(-0.85, 0.8, 0.6, 1), (0.95, 0.75, -0.5, 1), (0.05, -0.95, 0.2, 1)]
    draw_clip(g, A, 4, (1, 0, 0, 1))
    draw_clip(g, B, 4, (0, 0, 1, 1))
    wa = [win_of(v) for v in A]; wb = [win_of(v) for v in B]
    za = zplane(wa)[0]; zb = zplane(wb)[0]
    ta = [(v[0], v[1]) for v in wa]; tb = [(v[0], v[1]) for v in wb]
    def e(x, y):
        ca, cb = near(ta, x, y), near(tb, x, y)
        if 'edge' in (ca, cb):
            return None
        if ca == 'in' and cb == 'in':
            if abs(za(x, y) - zb(x, y)) < 2.0 / 65535:
                return None
            return (255, 0, 0, 255) if za(x, y) < zb(x, y) else (0, 0, 255, 255)
        if ca == 'in':
            return (255, 0, 0, 255)
        if cb == 'in':
            return (0, 0, 255, 255)
        return (0, 0, 0, 255)
    buf = g.read()
    n, bad, first = compare(buf, e)
    both = sum(1 for y in range(H) for x in range(W) if near(ta, x, y) == 'in' and near(tb, x, y) == 'in')
    # depth write mask off: a third, farther triangle drawn after a masked one must still pass where only the
    # masked one was
    detach_zs(g)
    report(name, n, bad, first, 'overlap-pixels=%d' % both)

def t_depth24(g):
    t_depth(g, 'depth24s8', 0x88F0)

def t_depthmask(g):
    # GL_LEQUAL with depth writes off for the first (nearest) quad: a second quad farther away still covers it
    # (4.1.5: the buffer kept the clear value there); a third, farther than the second, is hidden by the second
    gl = g.gl
    if not attach_zs(g, 0x81A5):
        report('depthmask', 0, 1, None, 'framebuffer incomplete'); return
    clear_zs(g, (0, 0, 0, 1), 1.0)
    gl.glEnable(GL_DEPTH_TEST); gl.glDepthFunc(0x0203)            # GL_LEQUAL
    q = lambda x0, y0, x1, y1, z: [(x0, y0, z, 1), (x1, y0, z, 1), (x1, y1, z, 1), (x0, y0, z, 1), (x1, y1, z, 1), (x0, y1, z, 1)]
    gl.glDepthMask(0)
    draw_clip(g, q(-0.5, -0.5, 0.5, 0.5, -0.5), 4, (1, 0, 0, 1))        # near, not written
    gl.glDepthMask(1)
    draw_clip(g, q(-0.75, -0.75, 0.0, 0.0, -0.2), 4, (0, 1, 0, 1))      # farther than red, written
    draw_clip(g, q(-0.25, -0.25, 0.75, 0.75, 0.0), 4, (0, 0, 1, 1))     # farther still: hidden where green is
    def e(x, y):
        inr = 16 <= x < 48 and 16 <= y < 48
        ing = 8 <= x < 32 and 8 <= y < 32
        inb = 24 <= x < 56 and 24 <= y < 56
        if inb and not ing:
            return (0, 0, 255, 255)
        if ing:
            return (0, 255, 0, 255)
        if inr:
            return (255, 0, 0, 255)
        return (0, 0, 0, 255)
    n, bad, first = compare(g.read(), e)
    detach_zs(g)
    report('depthmask', n, bad, first)

def t_stencil(g):
    # 4.1.4: two overlapping triangles drawn with colour writes off and INCR, then a full-screen quad with
    # stencil EQUAL 2 (only the overlap), then one with EQUAL 1 and KEEP (the parts covered once)
    gl = g.gl
    if not attach_zs(g, 0x88F0):
        report('stencil', 0, 1, None, 'framebuffer incomplete'); return
    clear_zs(g, (0, 0, 0, 1), 1.0, 0)
    gl.glEnable(GL_STENCIL_TEST)
    gl.glColorMask(0, 0, 0, 0)
    gl.glStencilFunc(0x0207, 0, 0xff); gl.glStencilOp(0x1E00, 0x1E00, 0x1E02)       # ALWAYS; KEEP KEEP INCR
    A = [(-0.71, -0.62), (0.83, -0.41), (-0.12, 0.77)]
    B = [(-0.6, 0.6), (0.7, 0.81), (0.4, -0.85)]
    draw_flat(g, A, 4, (1, 1, 1, 1)); draw_flat(g, B, 4, (1, 1, 1, 1))
    gl.glColorMask(1, 1, 1, 1)
    gl.glStencilOp(0x1E00, 0x1E00, 0x1E00)
    full = [(-1, -1), (1, -1), (1, 1), (-1, -1), (1, 1), (-1, 1)]
    gl.glStencilFunc(0x0202, 2, 0xff); draw_flat(g, full, 4, (1, 1, 0, 1))          # EQUAL 2: yellow
    gl.glStencilFunc(0x0202, 1, 0xff); draw_flat(g, full, 4, (0, 1, 1, 1))          # EQUAL 1: cyan
    ta = [to_win((v[0], v[1], 1.0)) for v in A]; tb = [to_win((v[0], v[1], 1.0)) for v in B]
    def e(x, y):
        ca, cb = near(ta, x, y), near(tb, x, y)
        if 'edge' in (ca, cb):
            return None
        k = (ca == 'in') + (cb == 'in')
        return [(0, 0, 0, 255), (0, 255, 255, 255), (255, 255, 0, 255)][k]
    n, bad, first = compare(g.read(), e)
    detach_zs(g)
    report('stencil', n, bad, first)

def clip_poly(poly):
    # Sutherland-Hodgman in clip space against -w <= x, y, z <= w; vertices are (x, y, z, w, r, g, b, a)
    planes = [lambda v, i=i, s=s: v[3] + s * v[i] for i in range(3) for s in (1, -1)]
    for d in planes:
        out = []
        for i in range(len(poly)):
            a, b = poly[i], poly[(i + 1) % len(poly)]
            da, db = d(a), d(b)
            if da >= 0:
                out.append(a)
            if (da >= 0) != (db >= 0):
                t = da / (da - db)
                out.append(tuple(a[k] + t * (b[k] - a[k]) for k in range(len(a))))
        poly = out
        if not poly:
            break
    return poly

def poly_expect(poly, bg, tol_note=None):
    # expected picture of a clipped polygon with a colour varying: perspective-correct over its fan triangles
    win = [((v[0] / v[3] + 1) * W / 2, (v[1] / v[3] + 1) * H / 2) for v in poly]
    tris = [(0, i, i + 1) for i in range(1, len(poly) - 1)]
    def e(x, y):
        res = None; edge = False
        for t in tris:
            tw = [win[i] for i in t]
            c = near(tw, x, y)
            if c == 'edge':
                edge = True
            elif c == 'in':
                b = bary(tw, x, y)
                q = [b[k] / poly[t[k]][3] for k in range(3)]
                s = sum(q)
                res = tuple(unorm(sum(q[k] * poly[t[k]][4 + ch] for k in range(3)) / s) for ch in range(4))
        if res:
            return res
        return None if edge else bg
    return e, win

def draw_clip_col(g, verts):
    g.program(VS_COL, FS_COL)
    flat = []; cf = []
    for v in verts:
        flat += list(v[:4]); cf += list(v[4:])
    g.attribs((4, flat), (4, cf))
    g.gl.glDrawArrays(4, 0, 3)

def t_clip(g, name, tri):
    g.clear(0, 0, 0, 0)
    draw_clip_col(g, tri)
    poly = clip_poly(tri)
    e, win = poly_expect(poly, (0, 0, 0, 0))
    buf = g.read()
    n, bad, first = compare(buf, e, 2)
    inside = sum(1 for y in range(H) for x in range(W) if e(x, y) not in (None, (0, 0, 0, 0)))
    report(name, n, bad, first, 'tolerance=2 clipped-vertices=%d drawn-pixels=%d' % (len(poly), inside))

def t_clipz(g):
    # crosses the near plane (v0: z = -1.6 w) and the far plane (v1: z = 1.5 w), all w > 0
    t_clip(g, 'clip-nearfar', [(-0.9, -0.8, -1.6, 1.0, 1, 0, 0, 1), (1.8, -1.2, 3.0, 2.0, 0, 1, 0, 1),
                               (0.15, 1.35, 0.3, 1.5, 0, 0, 1, 1)])

def t_clipw(g):
    # one vertex behind the eye (w < 0) and one far left of the view volume: without clipping the projected
    # triangle would be inside out
    t_clip(g, 'clip-w', [(-3.0, 0.2, 0.0, 1.0, 1, 0, 0, 1), (0.6, -0.7, 0.1, 1.0, 0, 1, 0, 1),
                         (0.4, 0.8, 0.5, -0.6, 0, 0, 1, 1)])

def t_clipside(g):
    # a large triangle crossing all four side planes, varying w
    t_clip(g, 'clip-side', [(-4.0, -3.0, 0.0, 1.5, 1, 0, 0, 1), (5.0, -1.0, 0.2, 2.5, 0, 1, 0, 1),
                            (0.5, 6.0, -0.2, 2.0, 0, 0, 1, 1)])

def t_cull(g):
    # 3.6.1: CCW in window coordinates is front with glFrontFace(GL_CCW); cull GL_BACK, then GL_FRONT with GL_CW
    gl = g.gl
    ccw = [(-0.9, -0.9), (-0.1, -0.9), (-0.5, -0.1)]          # counter-clockwise (y up)
    cw = [(0.1, 0.1), (0.5, 0.9), (0.9, 0.1)]                 # clockwise
    res = []
    for front, cullface, want in ((0x0901, 0x0405, (True, False)), (0x0900, 0x0404, (True, False)),
                                  (0x0901, 0x0404, (False, True)), (0x0900, 0x0405, (False, True))):
        g.clear(0, 0, 0, 1)
        gl.glEnable(GL_CULL_FACE); gl.glFrontFace(front); gl.glCullFace(cullface)
        draw_flat(g, ccw, 4, (1, 1, 1, 1)); draw_flat(g, cw, 4, (1, 1, 1, 1))
        gl.glDisable(GL_CULL_FACE)
        buf = g.read()
        a = px(buf, 16, 12)[0] == 255; b = px(buf, 48, 44)[0] == 255
        # GL_CW front + cull GL_FRONT culls the clockwise one: (True, False); see the table above
        res.append((a, b) == want)
        if os.environ.get('GLTEST_DEBUG'):
            print(front, cullface, px(buf, 16, 12), px(buf, 48, 44))
    report('cull', 4, res.count(False), None, 'cases=%s' % res)

def t_polyoffset(g):
    # 3.6.2. A tilted quad, then the same quad again with GL_LESS: without offset it fails everywhere (equal z);
    # with factor -1 (o = -m, m = |dz/dx| = 0.4 / 64 per pixel here, far above r) it passes; with factor +1 it fails.
    # Then a flat quad (m = 0) with units -4: passes (o = -4 r); units +4: fails.
    gl = g.gl
    if not attach_zs(g, 0x88F0):
        report('polyoffset', 0, 1, None, 'framebuffer incomplete'); return
    gl.glEnable(GL_DEPTH_TEST); gl.glDepthFunc(0x0201)
    def quad(z0, z1):
        return [(-1, -1, z0, 1), (1, -1, z1, 1), (1, 1, z1, 1), (-1, -1, z0, 1), (1, 1, z1, 1), (-1, 1, z0, 1)]
    out = []
    for q, fac, units, want in ((quad(-0.4, 0.4), 0, 0, False), (quad(-0.4, 0.4), -1, 0, True),
                                (quad(-0.4, 0.4), 1, 0, False), (quad(0.1, 0.1), 0, -4, True),
                                (quad(0.1, 0.1), 0, 4, False)):
        clear_zs(g, (0, 0, 0, 1), 1.0)
        draw_clip(g, q, 4, (1, 0, 0, 1))
        gl.glEnable(GL_POLYGON_OFFSET_FILL); gl.glPolygonOffset(c_float(fac), c_float(units))
        draw_clip(g, q, 4, (0, 1, 0, 1))
        gl.glDisable(GL_POLYGON_OFFSET_FILL)
        buf = g.read()
        greens = sum(1 for y in range(2, H - 2) for x in range(2, W - 2) if px(buf, x, y)[1] == 255)
        total = (W - 4) * (H - 4)
        out.append((greens == total) if want else (greens == 0))
    detach_zs(g)
    report('polyoffset', 5, out.count(False), None, 'cases=%s' % out)

MIP_COLS = [(255, 0, 0, 255), (0, 255, 0, 255), (0, 0, 255, 255), (255, 255, 0, 255), (255, 0, 255, 255),
            (0, 255, 255, 255), (255, 255, 255, 255)]

def t_mipmap(g):
    # a 64 x 64 texture whose levels are solid colours (level l: MIP_COLS[l]); four 32 x 32 quadrants, each a
    # quad with texture coordinates spanning rho * 32 / 64, so that rho (3.8.10) is 0.75, 2, 4, 8 there:
    # NEAREST_MIPMAP_NEAREST gives levels 0 (magnified), 1, 2, 3. Then LINEAR_MIPMAP_LINEAR at rho = 2^1.5:
    # an even mix of levels 1 and 2. Then MAX_LOD 1 (ES 3.0 TEXTURE_MAX_LOD) at rho = 8: level 1.
    gl = g.gl
    t = c_uint(); gl.glGenTextures(1, byref(t)); gl.glActiveTexture(0x84C0); gl.glBindTexture(0x0DE1, t)
    gl.glPixelStorei(0x0CF5, 1)
    for lvl in range(7):
        sz = 64 >> lvl
        gl.glTexImage2D(0x0DE1, lvl, 0x1908, sz, sz, 0, 0x1908, 0x1401, bytes(MIP_COLS[lvl]) * (sz * sz))
    gl.glTexParameteri(0x0DE1, 0x2802, 0x2901); gl.glTexParameteri(0x0DE1, 0x2803, 0x2901)    # REPEAT
    gl.glTexParameteri(0x0DE1, 0x2800, 0x2600)                                                 # MAG NEAREST
    p = g.program(VS_TEX, FS_TEX)
    gl.glUniform1i(gl.glGetUniformLocation(p, b's'), 0)
    def draw_quads(rhos):
        flat = []; tc = []
        for i, rho in enumerate(rhos):
            x0 = -1 + (i % 2); y0 = -1 + (i // 2)
            span = rho * 32 / 64
            for (dx, dy) in ((0, 0), (1, 0), (1, 1), (0, 0), (1, 1), (0, 1)):
                flat += [x0 + dx, y0 + dy, 0.0, 1.0]; tc += [dx * span, dy * span]
        g.attribs((4, flat), (2, tc))
        gl.glDrawArrays(4, 0, 6 * len(rhos))
    res = []
    g.clear(0, 0, 0, 1)
    gl.glTexParameteri(0x0DE1, 0x2801, 0x2700)                      # NEAREST_MIPMAP_NEAREST
    draw_quads([0.75, 2, 4, 8])
    buf = g.read()
    want = [MIP_COLS[0], MIP_COLS[1], MIP_COLS[2], MIP_COLS[3]]
    n1, bad1, f1 = compare(buf, lambda x, y: want[(x >= 32) + 2 * (y >= 32)])
    g.clear(0, 0, 0, 1)
    gl.glTexParameteri(0x0DE1, 0x2801, 0x2703)                      # LINEAR_MIPMAP_LINEAR
    draw_quads([2 ** 1.5] * 4)
    mix = tuple(unorm((MIP_COLS[1][k] + MIP_COLS[2][k]) / 2 / 255.0) for k in range(4))
    n2, bad2, f2 = compare(g.read(), lambda x, y: mix, 2)
    g.clear(0, 0, 0, 1)
    gl.glTexParameteri(0x0DE1, 0x2801, 0x2700)
    gl.glTexParameterf(0x0DE1, 0x813B, c_float(1.0))                # TEXTURE_MAX_LOD
    draw_quads([8] * 4)
    gl.glTexParameterf(0x0DE1, 0x813B, c_float(1000.0))
    n3, bad3, f3 = compare(g.read(), lambda x, y: MIP_COLS[1])
    gl.glDeleteTextures(1, byref(t))
    report('mipmap', n1 + n2 + n3, bad1 + bad2 + bad3, f1 or f2 or f3,
           'nearest-wrong=%d trilinear-wrong=%d maxlod-wrong=%d mix=%s' % (bad1, bad2, bad3, mix))

# ---- shader features the 3D emulator core needed (added with the instruction work) ----
# GLSL ES 3.00 sources need an ES 3 context; Mesa returns one for version 2 requests when it can (checked by the
# version string). References: ES 3.0.6 section 2.18 (flat shading: the provoking vertex of independent triangle i
# is vertex 3i + 3, the last one), 3.9.2 (gl_FragCoord: window x, y of the pixel centre, z the fragment depth, w
# 1/w_c interpolated linearly in screen space), 2.9 (non-normalized integer attributes read as float become
# the integer value), GLSL ES 3.00 section 8 (built-in functions).

def es3(g):
    return g.version.startswith('OpenGL ES 3')

def t_flatvary(g):
    if not es3(g):
        print('== gl-flatvary: FAIL no ES 3 context (%s)' % g.version); return
    vs = ('#version 300 es\nin vec4 a0; in vec4 a1; flat out vec4 v;\n'
          'void main() { gl_Position = a0; v = a1; }')
    fs = '#version 300 es\nprecision highp float; flat in vec4 v; out vec4 o; void main() { o = v; }'
    g.program(vs, fs)
    verts = [(-0.71, -0.62), (0.83, -0.41), (-0.12, 0.77)]
    cols = [(1, 0, 0, 1), (0, 1, 0, 1), (0.25, 0.5, 1, 1)]
    pos = []; col = []
    for v, c in zip(verts, cols):
        pos += [v[0], v[1], 0.0, 1.0]; col += list(c)
    g.clear(0, 0, 0, 1)
    g.attribs((4, pos), (4, col))
    g.gl.glDrawArrays(4, 0, 3)
    tri = [to_win((v[0], v[1], 1.0)) for v in verts]
    n, bad, first = compare(g.read(), tri_expect([tri], (64, 128, 255, 255), (0, 0, 0, 255)))
    report('flatvary', n, bad, first, 'provoking=last')

def t_fragcoord(g):
    # a perspective triangle; the colour is (x/64, y/64, z, w_c-reciprocal scaled) from gl_FragCoord
    vs = 'attribute vec4 a0; void main() { gl_Position = a0; }'
    fs = ('precision highp float; void main() { gl_FragColor = vec4(gl_FragCoord.x / 64.0, gl_FragCoord.y / 64.0, '
          'gl_FragCoord.z, gl_FragCoord.w * 0.5); }')
    g.program(vs, fs)
    cv = [(-0.9, -0.8, 0.2, 1.0), (1.6, -1.2, 1.0, 2.0), (-0.3, 2.4, 1.9, 3.0)]
    pos = []
    for v in cv:
        pos += list(v)
    g.clear(0, 0, 0, 0)
    g.attribs((4, pos))
    g.gl.glDrawArrays(4, 0, 3)
    win = [win_of(v) for v in cv]
    tri = [(w[0], w[1]) for w in win]
    def e(x, y):
        cls = near(tri, x, y)
        if cls != 'in':
            return (0, 0, 0, 0) if cls == 'out' else None
        b = bary(tri, x, y)
        z = sum(b[i] * win[i][2] for i in range(3))                     # window z: linear in screen space
        q = sum(b[i] / cv[i][3] for i in range(3))                       # 1/w_c: linear in screen space
        return (unorm((x + 0.5) / 64), unorm((y + 0.5) / 64), unorm(z), unorm(q * 0.5))
    n, bad, first = compare(g.read(), e, tol=1)
    report('fragcoord', n, bad, first, 'tol=1')

def t_alu(g):
    # a full-window quad; per pixel t = (x + 0.5) / 64 from a varying; the shader computes values with floor, exp2,
    # log2, pow, integer xor/shift and mediump (16-bit) arithmetic; the expected values are computed here
    vs = 'attribute vec4 a0; varying highp float t; void main() { gl_Position = a0; t = a0.x * 0.5 + 0.5; }'
    fs = ('precision highp float; varying highp float t;\n'
          'void main() {\n'
          '  mediump float m = t * 0.75 + 0.125; mediump float mm = m * m - 0.0625 * m;\n'
          '  int i = int(floor(t * 16.0)); int k = (i * 3) - (i / 4);\n'
          '  gl_FragColor = vec4(exp2(t * 3.0) / 8.0, log2(1.0 + t * 15.0) / 4.0, pow(t, 2.2) * 0.5 + mm * 0.5,\n'
          '                      float(k) / 64.0);\n'
          '}')
    try:
        g.program(vs, fs)
    except RuntimeError as ex:
        print('== gl-alu: FAIL %s' % ex); return
    g.clear(0, 0, 0, 0)
    g.attribs((4, [-1, -1, 0, 1, 1, -1, 0, 1, 1, 1, 0, 1, -1, -1, 0, 1, 1, 1, 0, 1, -1, 1, 0, 1]))
    g.gl.glDrawArrays(4, 0, 6)
    def e(x, y):
        t = (x + 0.5) / 64
        m = t * 0.75 + 0.125; mm = m * m - 0.0625 * m
        i = int(math.floor(t * 16)); k = i * 3 - i // 4
        return (unorm(math.pow(2, t * 3) / 8), unorm(math.log2(1 + t * 15) / 4), unorm(t ** 2.2 * 0.5 + mm * 0.5),
                unorm(k / 64))
    n, bad, first = compare(g.read(), e, tol=2)
    report('alu', n, bad, first, 'tol=2 (mediump and transcendental precision)')

def t_intattr(g):
    # positions as non-normalized GL_BYTE attributes (ES 2.0/3.0 section 2.9: converted to float as they are)
    vs = 'attribute vec4 a0; void main() { gl_Position = vec4(a0.xy / 64.0, 0.0, 1.0); }'
    g.program(vs, FS_FLAT)
    gl = g.gl
    gl.glUniform4f(gl.glGetUniformLocation(g.progs[(vs, FS_FLAT)], b'c'), c_float(0.0), c_float(1.0),
                   c_float(0.5), c_float(1.0))
    data = (ctypes.c_int8 * 12)(-45, -40, 0, 0, 53, -26, 0, 0, -7, 49, 0, 0)
    g.keep = [data]
    g.clear(0, 0, 0, 1)
    gl.glVertexAttribPointer(0, 4, 0x1400, 0, 0, data); gl.glEnableVertexAttribArray(0)
    gl.glDisableVertexAttribArray(1); gl.glDisableVertexAttribArray(2)
    gl.glDrawArrays(4, 0, 3)
    verts = [(-45 / 64, -40 / 64), (53 / 64, -26 / 64), (-7 / 64, 49 / 64)]
    tri = [to_win((v[0], v[1], 1.0)) for v in verts]
    n, bad, first = compare(g.read(), tri_expect([tri], (0, 255, 128, 255), (0, 0, 0, 255)))
    report('intattr', n, bad, first)

def t_texfetch(g):
    # texelFetch (GLSL ES 3.00 section 8.8): pixel (x, y) shows texel (x / 4, y / 4) of level 0 of a 16x16 texture,
    # no filtering whatever the sampler says (here LINEAR)
    if not es3(g):
        print('== gl-texfetch: FAIL no ES 3 context (%s)' % g.version); return
    vs = '#version 300 es\nin vec4 a0; void main() { gl_Position = a0; }'
    fs = ('#version 300 es\nprecision highp float; uniform highp sampler2D s; out vec4 o;\n'
          'void main() { o = texelFetch(s, ivec2(gl_FragCoord.xy) / 4, 0); }')
    p = g.program(vs, fs)
    gl = g.gl
    tex = make_tex(g, 16, 16, 0x2601, 0x812F, texel_fn)
    gl.glUniform1i(gl.glGetUniformLocation(p, b's'), 0)
    g.clear(0, 0, 0, 0)
    g.attribs((4, [-1, -1, 0, 1, 1, -1, 0, 1, 1, 1, 0, 1, -1, -1, 0, 1, 1, 1, 0, 1, -1, 1, 0, 1]))
    gl.glDrawArrays(4, 0, 6)
    n, bad, first = compare(g.read(), lambda x, y: texel_fn(x // 4, y // 4))
    report('texfetch', n, bad, first)

def t_trig(g):
    # sin, cos (GLSL ES 1.00 section 8.1; Mesa 25.2.8 builds them from FSIN_TABLE/FCOS_TABLE and a Taylor step,
    # bi_lower_fsincos_32()), inversesqrt (8.2; FRSQ) and a mediump vec2 max (8.3; FMAX.v2f16 when Mesa packs it), all
    # over t = (x + 0.5) / 64 and (y + 0.5) / 64. The GLSL ES 3.00 table of precisions (4.5.1) gives sin and cos an
    # absolute error of 2^-11 on [-pi, pi]; tolerance 1 of 255 covers that and mediump's 10-bit mantissa.
    vs = 'attribute vec4 a0; varying highp vec2 t; void main() { gl_Position = a0; t = a0.xy * 0.5 + 0.5; }'
    fs = ('precision highp float; varying highp vec2 t;\n'
          'void main() {\n'
          '  float a = (t.x * 2.0 - 1.0) * 3.14159265;\n'
          '  mediump vec2 m = max(vec2(t.x, t.y), vec2(0.5, 0.25));\n'
          '  gl_FragColor = vec4(0.5 + 0.5 * sin(a), 0.5 + 0.5 * cos(a), inversesqrt(1.0 + t.y * 3.0), m.x * m.y);\n'
          '}')
    try:
        g.program(vs, fs)
    except RuntimeError as ex:
        print('== gl-trig: FAIL %s' % ex); return
    g.clear(0, 0, 0, 0)
    g.attribs((4, [-1, -1, 0, 1, 1, -1, 0, 1, 1, 1, 0, 1, -1, -1, 0, 1, 1, 1, 0, 1, -1, 1, 0, 1]))
    g.gl.glDrawArrays(4, 0, 6)
    def e(x, y):
        tx, ty = (x + 0.5) / 64, (y + 0.5) / 64
        a = (tx * 2 - 1) * 3.14159265
        return (unorm(0.5 + 0.5 * math.sin(a)), unorm(0.5 + 0.5 * math.cos(a)), unorm(1 / math.sqrt(1 + ty * 3)),
                unorm(max(tx, 0.5) * max(ty, 0.25)))
    n, bad, first = compare(g.read(), e, tol=1)
    report('trig', n, bad, first, 'tol=1')

TESTS3D = [('depth', t_depth), ('depth24s8', t_depth24), ('depthmask', t_depthmask), ('stencil', t_stencil),
           ('clip-nearfar', t_clipz), ('clip-w', t_clipw), ('clip-side', t_clipside), ('cull', t_cull),
           ('polyoffset', t_polyoffset), ('mipmap', t_mipmap), ('flatvary', t_flatvary), ('fragcoord', t_fragcoord),
           ('alu', t_alu), ('intattr', t_intattr), ('texfetch', t_texfetch), ('trig', t_trig)]

def main():
    want = sys.argv[1:]
    g = GL()
    for name, fn in TESTS + TESTS3D:
        if want and name not in want:
            continue
        try:
            fn(g)
        except Exception as e:
            print('== gl-%s: FAIL exception %s: %s' % (name, type(e).__name__, e))

main()
