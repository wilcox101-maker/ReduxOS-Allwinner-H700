#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# gputest.py [test ...]: a small panfrost DRM client for the virtual RG34XX-SP's GPU model (runs in the guest).
# It talks to the kernel's panfrost driver through its ioctls only (include/uapi/drm/panfrost_drm.h), builds job
# descriptors by hand (layouts: Mesa src/panfrost/genxml/v7.xml) and prints one "== gpu-<test>: ..." line each.
# Tests: params null write-value frag-linear frag-tiled frag-partial frag-noclean frag-unsupported queue heap
#        (these leave no error line in dmesg)   fault badtype hang (these make panfrost report an error, on purpose)
# SPDX-License-Identifier: GPL-2.0-only
import ctypes, fcntl, glob, mmap, os, struct, sys, time

def ioc(d, nr, size, typ=0x64):
    return (d << 30) | (size << 16) | (typ << 8) | nr

BASE = 0x40
SUBMIT = ioc(1, BASE + 0, 48)
CREATE_BO = ioc(3, BASE + 2, 24)
MMAP_BO = ioc(3, BASE + 3, 16)
GET_PARAM = ioc(3, BASE + 4, 16)
SYNCOBJ_CREATE = ioc(3, 0xBF, 8)
SYNCOBJ_WAIT = ioc(3, 0xC3, 40)
SYNCOBJ_RESET = ioc(3, 0xC4, 16)
BO_NOEXEC, BO_HEAP = 1, 2
REQ_FS, REQ_CYCLE_COUNT = 1, 2

def find_node():
    for n in sorted(glob.glob('/dev/dri/renderD*')) + sorted(glob.glob('/dev/dri/card*')):
        try:
            link = os.readlink('/sys/class/drm/%s/device/driver' % os.path.basename(n))
        except OSError:
            continue
        if link.endswith('/panfrost'):
            return n
    return None

class Gpu:
    def __init__(self):
        node = find_node()
        if not node:
            raise SystemExit('== gpu-node: none (panfrost not bound)')
        self.node = node
        self.fd = os.open(node, os.O_RDWR)
        self.bos = []

    def ioctl(self, req, data):
        b = bytearray(data)
        fcntl.ioctl(self.fd, req, b, True)
        return bytes(b)

    def param(self, n):
        return struct.unpack('<IIQ', self.ioctl(GET_PARAM, struct.pack('<IIQ', n, 0, 0)))[2]

    def bo(self, size, flags=BO_NOEXEC, map_it=True):
        size_, flags_, handle, _, va = struct.unpack('<IIIIQ', self.ioctl(CREATE_BO, struct.pack('<IIIIQ', size, flags, 0, 0, 0)))
        m = None
        if map_it:
            off = struct.unpack('<IIQ', self.ioctl(MMAP_BO, struct.pack('<IIQ', handle, 0, 0)))[2]
            m = mmap.mmap(self.fd, size, mmap.MAP_SHARED, mmap.PROT_READ | mmap.PROT_WRITE, offset=off)
        self.bos.append(handle)
        return handle, va, m

    def syncobj(self):
        return struct.unpack('<II', self.ioctl(SYNCOBJ_CREATE, struct.pack('<II', 0, 0)))[0]

    def submit(self, jc, handles, req=0, sync=None):
        if sync is None:
            sync = self.syncobj()
        arr = (ctypes.c_uint32 * len(handles))(*handles)
        self.ioctl(SUBMIT, struct.pack('<QQIIQIIII', jc, 0, 0, sync, ctypes.addressof(arr), len(handles), req, 0, 0))
        return sync

    def wait(self, sync, seconds=10.0):
        h = (ctypes.c_uint32 * 1)(sync)
        t0 = time.monotonic()
        try:
            self.ioctl(SYNCOBJ_WAIT, struct.pack('<QqIIIIQ', ctypes.addressof(h), time.monotonic_ns() + int(seconds * 1e9), 1, 0, 0, 0, 0))
        except OSError as e:
            return None
        return time.monotonic() - t0

def header(jtype, nxt=0, index=1):
    # "Job Header": exception status, first incomplete task, fault pointer, flags (64-bit, type, index), deps, next
    return struct.pack('<IIQIIQ', 0, 0, 0, 1 | (jtype << 1) | (index << 16), 0, nxt)

def exc(m, off):
    return struct.unpack_from('<I', m, off)[0]

SWZ_RGBA, SWZ_BGRA = 0x688, 0x60a

def fragment(m, off, va, w, h, rt_va, stride, block, clear, swz=SWZ_BGRA, clean=True, fmt=19, internal=1, tiles=None):
    """fragment job at m[off], framebuffer descriptor at off+0x80, one render target at off+0x100"""
    fbd, rt = off + 0x80, off + 0x100
    tx1, ty1 = (w - 1) >> 4, (h - 1) >> 4
    tx0 = ty0 = 0
    if tiles:
        tx0, ty0, tx1, ty1 = tiles
    m[off:off + 32] = header(9)
    struct.pack_into('<IIQ', m, off + 32, tx0 | (ty0 << 16), tx1 | (ty1 << 16), (va + fbd) | 1)
    m[fbd:fbd + 0xc0] = bytes(0xc0)
    struct.pack_into('<IIII', m, fbd + 0x20, (w - 1) | ((h - 1) << 16), 0, (w - 1) | ((h - 1) << 16),
                     (4 << 9) | (0 << 19) | (1 << 24))
    struct.pack_into('<II', m, rt, internal << 26,
                     1 | (fmt << 3) | (block << 8) | (swz << 16) | ((1 << 31) if clean else 0))
    struct.pack_into('<QII', m, rt + 0x20, rt_va, stride, 0)
    struct.pack_into('<IIII', m, rt + 0x30, clear, clear, clear, clear)

def t_params(g):
    names = ['prod_id', 'revision', 'shader_present', 'tiler_present', 'l2_present', 'stack_present', 'as_present',
             'js_present', 'l2_features', 'core_features', 'tiler_features', 'mem_features', 'mmu_features',
             'thread_features', 'max_threads', 'max_workgroup', 'max_barrier', 'coherency_features', 'texture0']
    v = ['%s=0x%x' % (n, g.param(i)) for i, n in enumerate(names)]
    for n, i in (('js_features0', 22), ('js_features1', 23), ('js_features2', 24), ('afbc_features', 40)):
        try:
            v.append('%s=0x%x' % (n, g.param(i)))
        except OSError:
            v.append('%s=?' % n)
    return 'node=%s %s' % (g.node, ' '.join(v))

def t_null(g):
    h, va, m = g.bo(4096)
    m[0:32] = header(1, va + 64, 1)
    m[64:96] = header(1, va + 128, 2)
    m[128:160] = header(1, 0, 3)
    t = g.wait(g.submit(va, [h]))
    st = [exc(m, o) for o in (0, 64, 128)]
    return '%s status=%s waited=%s' % ('ok' if t is not None and st == [1, 1, 1] else 'FAIL', st, t is not None)

def t_write_value(g):
    h, va, m = g.bo(4096)
    # "Write Value Job Payload": address, type, immediate
    m[0:32] = header(2, va + 64, 1)
    struct.pack_into('<QQQ', m, 32, va + 0x800, 6, 0x1234abcd9988)        # Immediate 32
    m[64:96] = header(2, va + 128, 2)
    struct.pack_into('<QQQ', m, 96, va + 0x808, 7, 0x0123456789abcdef)   # Immediate 64
    m[128:160] = header(2, 0, 3)
    struct.pack_into('<QQQ', m, 160, va + 0x810, 1, 0)                   # Cycle counter
    m[0x800:0x820] = b'\x55' * 0x20
    t = g.wait(g.submit(va, [h], REQ_CYCLE_COUNT))
    a, b, c, d = struct.unpack_from('<QQQQ', m, 0x800)
    ok = t is not None and a == 0x55555555abcd9988 and b == 0x0123456789abcdef and c not in (0, 0x5555555555555555) and d == 0x5555555555555555
    return '%s imm32=0x%x imm64=0x%x cycles=%d' % ('ok' if ok else 'FAIL', a, b, c)

def frag_case(g, block, w=80, h=48, clean=True, fmt=19, internal=1, tiles=None, swz=SWZ_BGRA):
    h1, va, m = g.bo(4096)
    size = 0x10000
    h2, rva, r = g.bo(size)
    r[:] = b'\x11' * size
    stride = w * 4 if block == 2 else ((w + 15) // 16) * 16 * 16 * 4
    fragment(m, 0, va, w, h, rva, stride, block, 0x80c04020, swz, clean, fmt, internal, tiles)
    t = g.wait(g.submit(va, [h1, h2], REQ_FS))
    return m, r, stride, t

def t_frag_linear(g):
    m, r, stride, t = frag_case(g, 2)
    first, last, after = r[0:4].hex(), r[47 * stride + 79 * 4:47 * stride + 80 * 4].hex(), r[48 * stride:48 * stride + 4].hex()
    n = r[:].count(bytes.fromhex('c0402080'))
    ok = t is not None and exc(m, 0) == 1 and first == last == 'c0402080' and after == '11111111' and n == 80 * 48
    return '%s first=%s last=%s after=%s pixels=%d' % ('ok' if ok else 'FAIL', first, last, after, n)

def t_frag_rgba(g):
    m, r, stride, t = frag_case(g, 2, swz=SWZ_RGBA)
    ok = t is not None and r[0:4].hex() == '2040c080'
    return '%s first=%s' % ('ok' if ok else 'FAIL', r[0:4].hex())

def t_frag_tiled(g):
    m, r, stride, t = frag_case(g, 1)
    n = r[:].count(bytes.fromhex('c0402080'))
    after = r[3 * stride:3 * stride + 4].hex()
    ok = t is not None and exc(m, 0) == 1 and n == 5 * 3 * 256 and after == '11111111'
    return '%s pixels=%d (5x3 blocks of 256) after=%s' % ('ok' if ok else 'FAIL', n, after)

def t_frag_partial(g):
    # tiles (1,1)..(2,1) only: 32x16 pixels at x 16..47, y 16..31
    m, r, stride, t = frag_case(g, 2, tiles=(1, 1, 2, 1))
    n = r[:].count(bytes.fromhex('c0402080'))
    inside, left, above = r[16 * stride + 16 * 4:16 * stride + 17 * 4].hex(), r[16 * stride + 15 * 4:16 * stride + 16 * 4].hex(), r[15 * stride + 16 * 4:15 * stride + 17 * 4].hex()
    ok = t is not None and n == 32 * 16 and inside == 'c0402080' and left == above == '11111111'
    return '%s pixels=%d inside=%s left=%s above=%s' % ('ok' if ok else 'FAIL', n, inside, left, above)

def t_frag_noclean(g):
    m, r, stride, t = frag_case(g, 2, clean=False)
    ok = t is not None and exc(m, 0) == 1 and r[:] == b'\x11' * len(r)
    return '%s target untouched=%s' % ('ok' if ok else 'FAIL', r[:] == b'\x11' * len(r))

def t_frag_unsupported(g):
    m, r, stride, t = frag_case(g, 2, fmt=21, internal=5)      # R5G6B5: not modelled, must not be written
    ok = t is not None and exc(m, 0) == 1 and r[:] == b'\x11' * len(r)
    return '%s target untouched=%s' % ('ok' if ok else 'FAIL', r[:] == b'\x11' * len(r))

def t_queue(g):
    h, va, m = g.bo(4096)
    syncs = []
    for i in range(12):
        m[i * 64:i * 64 + 32] = header(1)
        syncs.append(g.submit(va + i * 64, [h], REQ_FS if i & 1 else 0))
    waits = [g.wait(s) for s in syncs]
    st = [exc(m, i * 64) for i in range(12)]
    ok = all(w is not None for w in waits) and st == [1] * 12
    return '%s chains=12 done=%d' % ('ok' if ok else 'FAIL', st.count(1))

def t_heap(g):
    # a growable heap object has no pages until the GPU faults on it (panfrost_mmu_map_fault_addr())
    h1, va, m = g.bo(4096)
    h2, rva, _ = g.bo(2 << 20, BO_NOEXEC | BO_HEAP, map_it=False)
    fragment(m, 0, va, 64, 32, rva, 256, 2, 0xff0000ff)
    t = g.wait(g.submit(va, [h1, h2], REQ_FS))
    ok = t is not None and exc(m, 0) == 1
    return '%s status=%d' % ('ok' if ok else 'FAIL', exc(m, 0))

def t_fault(g):
    h, va, m = g.bo(4096)
    m[0:32] = header(1, 0x7f000000, 1)     # second job at an address nothing is mapped at
    t = g.wait(g.submit(va, [h]))
    return '%s first-job-status=%d waited=%s (dmesg must show the page fault and a js fault)' % (
        'ok' if t is not None and exc(m, 0) == 1 else 'FAIL', exc(m, 0), t is not None)

def t_badtype(g):
    h, va, m = g.bo(4096)
    m[0:32] = header(0x55)
    t = g.wait(g.submit(va, [h]))
    return '%s waited=%s (dmesg must show js fault JOB_CONFIG_FAULT)' % ('ok' if t is not None else 'FAIL', t is not None)

def t_hang(g):
    # the host must have set /machine/mali hang-jobs to 1 first. The chain never finishes; the driver's 500 ms
    # timeout (JOB_TIMEOUT_MS) soft-stops it, resets the GPU and cancels the job (drm_sched_increase_karma()),
    # so the wait ends after about half a second and the job's status word stays 0.
    h, va, m = g.bo(4096)
    m[0:32] = header(1)
    t = g.wait(g.submit(va, [h]), 20)
    return '%s seconds=%.2f status=%d (dmesg must show "gpu sched timeout")' % (
        'ok' if t is not None and 0.4 < t < 10 and exc(m, 0) == 0 else 'FAIL', t or -1, exc(m, 0))

TESTS = {'params': t_params, 'null': t_null, 'write-value': t_write_value, 'frag-linear': t_frag_linear,
         'frag-rgba': t_frag_rgba, 'frag-tiled': t_frag_tiled, 'frag-partial': t_frag_partial,
         'frag-noclean': t_frag_noclean, 'frag-unsupported': t_frag_unsupported, 'queue': t_queue, 'heap': t_heap,
         'fault': t_fault, 'badtype': t_badtype, 'hang': t_hang}
SAFE = ['params', 'null', 'write-value', 'frag-linear', 'frag-rgba', 'frag-tiled', 'frag-partial', 'frag-noclean',
        'frag-unsupported', 'queue', 'heap']

if __name__ == '__main__':
    g = Gpu()
    for name in (sys.argv[1:] or SAFE):
        try:
            print('== gpu-%s: %s' % (name, TESTS[name](g)), flush=True)
        except Exception as e:
            print('== gpu-%s: FAIL %s: %s' % (name, type(e).__name__, e), flush=True)
