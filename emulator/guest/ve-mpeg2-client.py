#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""ve-mpeg2-client.py: decode an MPEG-2 video elementary stream through the V4L2 stateless decoder API
(the cedrus driver) and write the pictures as raw frames in display order.

  ve-mpeg2-client.py IN.m2v OUT.raw [--fourcc NV12|NV21|YU12|YV12|ST12] [--video /dev/video0] [--media /dev/media0]
                     [--corrupt N]   flip bits in the slice data of picture N (coding order) to test errors
                     [--truncate N]  send only the first half of picture N's slices
                     [--reference REF.nv12]  compare each picture with a reference decode (NV12, display order;
                                     capture format NV12 or ST12 only) and print a COMPARE line

Python 3 standard library only (fcntl, mmap, struct). It parses the stream's headers itself (ISO/IEC 13818-2
6.2: sequence header, sequence extension, quant matrix extension, GOP header, picture header, picture coding
extension), sends each picture's slice data in one OUTPUT buffer with the MPEG-2 sequence, picture and
quantisation controls in a media request (Documentation/userspace-api/media/v4l/dev-stateless-decoder.rst,
ext-ctrls-codec-stateless.rst), and takes the decoded picture from the CAPTURE queue.

Prints one line per picture and a summary line `RESULT pictures=N ok=N errors=N size=WxH ...`.
The parser part (parse_es) is also used on the host by the model's own test.
"""
import os, struct, sys

# ---------------------------------------------------------------- stream parser (ISO/IEC 13818-2 6.2)

# default matrices: 13818-2 6.3.11, in zig-zag order as the V4L2 control wants them
DEFAULT_INTRA_ZZ = [8, 16, 16, 19, 16, 19, 22, 22, 22, 22, 22, 22, 26, 24, 26, 27, 27, 27, 26, 26, 26, 26, 27, 27,
                    27, 29, 29, 29, 34, 34, 34, 29, 29, 29, 27, 27, 29, 29, 32, 32, 34, 34, 37, 38, 37, 35, 35, 34,
                    35, 38, 38, 40, 40, 40, 48, 48, 46, 46, 56, 56, 58, 69, 69, 83]
DEFAULT_NON_INTRA_ZZ = [16] * 64


class Bits:
    def __init__(self, data):
        self.d, self.p = data, 0

    def get(self, n):
        v = 0
        for _ in range(n):
            byte = self.d[self.p >> 3] if (self.p >> 3) < len(self.d) else 0
            v = (v << 1) | ((byte >> (7 - (self.p & 7))) & 1)
            self.p += 1
        return v


def start_codes(es):
    """yield (offset of the 00 00 01 prefix, code)"""
    i = 0
    while True:
        i = es.find(b'\x00\x00\x01', i)
        if i < 0 or i + 3 >= len(es):
            return
        yield i, es[i + 3]
        i += 3


def parse_es(es):
    """Return a list of pictures in coding order. Each is a dict with the header fields the V4L2 controls
    need, 'data' (all slices of the picture, from its first slice start code) and 'display' (its place in
    display order, from the GOP count and temporal_reference)."""
    seq = {}
    intra, non_intra = list(DEFAULT_INTRA_ZZ), list(DEFAULT_NON_INTRA_ZZ)
    pics, cur = [], None
    gop_base, gop_max = 0, -1
    codes = list(start_codes(es)) + [(len(es), 0x100)]
    for k, (off, code) in enumerate(codes[:-1]):
        nxt = codes[k + 1][0]
        b = Bits(es[off + 4:nxt])
        if 0x01 <= code <= 0xaf:                      # slice
            if cur is not None:
                if 'first' not in cur:
                    cur['first'] = off
                cur['last'] = nxt
            continue
        if cur is not None and 'first' in cur:        # a picture's slices are over
            cur['data'] = es[cur.pop('first'):cur.pop('last')]
            pics.append(cur)
            cur = None
        if code == 0xb3:                              # sequence_header
            seq['width'], seq['height'] = b.get(12), b.get(12)
            b.get(4 + 4)
            bit_rate = b.get(18)
            b.get(1)
            seq['vbv'] = b.get(10)
            b.get(1)
            intra, non_intra = list(DEFAULT_INTRA_ZZ), list(DEFAULT_NON_INTRA_ZZ)
            if b.get(1):
                intra = [b.get(8) for _ in range(64)]
            if b.get(1):
                non_intra = [b.get(8) for _ in range(64)]
            seq.setdefault('profile_level', 0)
            seq.setdefault('progressive', 0)
            seq.setdefault('chroma_format', 1)
            seq['bit_rate'] = bit_rate
        elif code == 0xb5:                            # extension_start_code
            ext = b.get(4)
            if ext == 1:                              # sequence_extension
                seq['profile_level'] = b.get(8)
                seq['progressive'] = b.get(1)
                seq['chroma_format'] = b.get(2)
                seq['width'] |= b.get(2) << 12
                seq['height'] |= b.get(2) << 12
                b.get(12 + 1)
                seq['vbv'] |= b.get(8) << 10
            elif ext == 3:                            # quant_matrix_extension
                if b.get(1):
                    intra = [b.get(8) for _ in range(64)]
                if b.get(1):
                    non_intra = [b.get(8) for _ in range(64)]
            elif ext == 8 and cur is not None:        # picture_coding_extension
                cur['f_code'] = [[b.get(4), b.get(4)], [b.get(4), b.get(4)]]
                cur['intra_dc_precision'] = b.get(2)
                cur['picture_structure'] = b.get(2)
                for name in ('top_field_first', 'frame_pred_frame_dct', 'concealment_motion_vectors',
                             'q_scale_type', 'intra_vlc_format', 'alternate_scan', 'repeat_first_field',
                             'chroma_420_type', 'progressive_frame'):
                    cur[name] = b.get(1)
        elif code == 0xb8:                            # group_start_code
            gop_base += gop_max + 1
            gop_max = -1
        elif code == 0x00:                            # picture_start_code
            tref = b.get(10)
            cur = {'temporal_reference': tref, 'coding_type': b.get(3), 'display': gop_base + tref,
                   'seq': dict(seq), 'intra': list(intra), 'non_intra': list(non_intra)}
            gop_max = max(gop_max, tref)
    if cur is not None and 'first' in cur:
        cur['data'] = es[cur.pop('first'):cur.pop('last')]
        pics.append(cur)
    for p in pics:
        p['seq'] = dict(seq, **p['seq'])
        p['intra'], p['non_intra'] = p['intra'], p['non_intra']
    return pics


# ---------------------------------------------------------------- V4L2 (include/uapi/linux/videodev2.h, media.h)

def _ioc(d, t, nr, size):
    return (d << 30) | (size << 16) | (ord(t) << 8) | nr


VIDIOC_S_FMT = _ioc(3, 'V', 5, 208)
VIDIOC_REQBUFS = _ioc(3, 'V', 8, 20)
VIDIOC_QUERYBUF = _ioc(3, 'V', 9, 88)
VIDIOC_QBUF = _ioc(3, 'V', 15, 88)
VIDIOC_DQBUF = _ioc(3, 'V', 17, 88)
VIDIOC_STREAMON = _ioc(1, 'V', 18, 4)
VIDIOC_STREAMOFF = _ioc(1, 'V', 19, 4)
VIDIOC_S_EXT_CTRLS = _ioc(3, 'V', 72, 32)
MEDIA_IOC_REQUEST_ALLOC = _ioc(2, '|', 5, 4)
MEDIA_REQUEST_IOC_QUEUE = _ioc(0, '|', 0x80, 0)
MEDIA_REQUEST_IOC_REINIT = _ioc(0, '|', 0x81, 0)

BUF_CAPTURE, BUF_OUTPUT, MEMORY_MMAP = 1, 2, 1
BUF_FLAG_ERROR, BUF_FLAG_REQUEST_FD = 0x40, 0x00800000
CTRL_WHICH_REQUEST_VAL = 0x0f010000
CID_BASE = 0x00a40000 | 0x900
CID_MPEG2_SEQUENCE, CID_MPEG2_PICTURE, CID_MPEG2_QUANTISATION = CID_BASE + 220, CID_BASE + 221, CID_BASE + 222
PIC_FLAGS = (('top_field_first', 0x01), ('frame_pred_frame_dct', 0x02), ('concealment_motion_vectors', 0x04),
             ('q_scale_type', 0x08), ('intra_vlc_format', 0x10), ('alternate_scan', 0x20),
             ('repeat_first_field', 0x40), ('progressive_frame', 0x80))
BUF_FMT = '=IIIII4xqq16xIIQII i4x'.replace(' ', '')   # struct v4l2_buffer, 88 bytes on a 64-bit kernel


def fourcc(s):
    return struct.unpack('<I', s.encode())[0]


def main():
    import fcntl, mmap, ctypes, hashlib
    args = sys.argv[1:]
    opt = {'--fourcc': 'NV12', '--video': '/dev/video0', '--media': '/dev/media0', '--corrupt': '-1', '--truncate': '-1', '--reference': ''}
    pos = []
    while args:
        a = args.pop(0)
        if a in opt:
            opt[a] = args.pop(0)
        else:
            pos.append(a)
    if len(pos) != 2:
        sys.exit(__doc__)
    es = open(pos[0], 'rb').read()
    pics = parse_es(es)
    if not pics:
        sys.exit('no pictures in ' + pos[0])
    seq = pics[0]['seq']
    width, height = seq['width'], seq['height']
    corrupt = int(opt['--corrupt'])
    truncate = int(opt['--truncate'])

    vfd = os.open(opt['--video'], os.O_RDWR)
    mfd = os.open(opt['--media'], os.O_RDWR)

    def xioctl(fd, req, buf):
        b = bytearray(buf)
        fcntl.ioctl(fd, req, b, True)
        return bytes(b)

    def set_fmt(btype, pixfmt, sizeimage):
        f = struct.pack('=I4xIIIIIIII', btype, width, height, pixfmt, 0, 0, sizeimage, 0, 0).ljust(208, b'\0')
        r = struct.unpack_from('=I4xIIIIIIII', xioctl(vfd, VIDIOC_S_FMT, f))
        return {'width': r[1], 'height': r[2], 'pixelformat': r[3], 'bytesperline': r[5], 'sizeimage': r[6]}

    # dev-stateless-decoder.rst "Initialization": OUTPUT format first, then CAPTURE
    max_slice = max(len(p['data']) for p in pics)
    set_fmt(BUF_OUTPUT, fourcc('MG2S'), max(max_slice + 4096, 65536))
    cap = set_fmt(BUF_CAPTURE, fourcc(opt['--fourcc']), 0)
    if cap['pixelformat'] != fourcc(opt['--fourcc']):
        sys.exit('driver did not take capture format ' + opt['--fourcc'])

    def reqbufs(btype, count):
        r = xioctl(vfd, VIDIOC_REQBUFS, struct.pack('=IIII4x', count, btype, MEMORY_MMAP, 0))
        maps = []
        for i in range(struct.unpack_from('=I', r)[0]):
            q = xioctl(vfd, VIDIOC_QUERYBUF, struct.pack(BUF_FMT, i, btype, 0, 0, 0, 0, 0, 0, MEMORY_MMAP, 0, 0, 0, 0))
            f = struct.unpack(BUF_FMT, q)
            maps.append(mmap.mmap(vfd, f[10], mmap.MAP_SHARED, mmap.PROT_READ | mmap.PROT_WRITE, offset=f[9]))
        return maps

    out_bufs = reqbufs(BUF_OUTPUT, 1)
    cap_bufs = reqbufs(BUF_CAPTURE, 6)
    req_fd = struct.unpack('=i', xioctl(mfd, MEDIA_IOC_REQUEST_ALLOC, struct.pack('=i', 0)))[0]
    for t in (BUF_OUTPUT, BUF_CAPTURE):
        fcntl.ioctl(vfd, VIDIOC_STREAMON, struct.pack('=i', t))

    stride, cap_h = cap['bytesperline'], cap['height']
    frame_bytes = width * height * 3 // 2
    out = open(pos[1], 'w+b')
    free = list(range(len(cap_bufs)))
    refs = []                       # (capture index, timestamp in ns) of the last two I/P pictures, oldest first
    n_ok = n_err = 0
    ref = open(opt['--reference'], 'rb').read() if opt['--reference'] else None
    cmp_max = {'I': 0, 'PB': 0}
    cmp_sum = cmp_sq = cmp_n = 0
    digest = hashlib.md5()

    def crop(buf):
        """the visible picture out of a capture buffer: luma rows, then the chroma plane(s)"""
        base = stride * cap_h
        if opt['--fourcc'] == 'ST12':
            # V4L2_PIX_FMT_NV12_32L32: 32x32 tiles one after another, row of tiles by row of tiles
            tiles = stride // 32

            def rows(start, n):
                return b''.join(b''.join(buf[start + ((r >> 5) * tiles + t) * 1024 + (r & 31) * 32:][:32]
                                         for t in range(tiles))[:width] for r in range(n))
            return rows(0, height) + rows(base, height // 2)
        y = b''.join(buf[r * stride:r * stride + width] for r in range(height))
        if opt['--fourcc'] in ('NV12', 'NV21'):
            c = b''.join(buf[base + r * stride:base + r * stride + width] for r in range(height // 2))
        else:
            cs, ch = stride // 2, cap_h // 2
            c = b''.join(buf[base + pl * cs * ch + r * cs:base + pl * cs * ch + r * cs + width // 2]
                         for pl in range(2) for r in range(height // 2))
        return y + c

    for n, p in enumerate(pics):
        ts_usec = n + 1
        ts_ns = ts_usec * 1000      # v4l2_timeval_to_ns() of the OUTPUT buffer's timestamp
        fwd = bwd = 0
        if p['coding_type'] == 2 and refs:
            fwd = refs[-1][1]
        elif p['coding_type'] == 3 and len(refs) >= 2:
            fwd, bwd = refs[-2][1], refs[-1][1]
        s = p['seq']
        c_seq = struct.pack('=HHIHBB', s['width'], s['height'], s['vbv'] * 16 * 1024, s['profile_level'],
                            s['chroma_format'], 1 if s['progressive'] else 0)
        flags = sum(bit for name, bit in PIC_FLAGS if p.get(name))
        fc = p['f_code']
        c_pic = struct.pack('=QQI4BBBB5x', bwd, fwd, flags, fc[0][0], fc[0][1], fc[1][0], fc[1][1],
                            p['coding_type'], p['picture_structure'], p['intra_dc_precision'])
        c_q = bytes(p['intra']) + bytes(p['non_intra']) + bytes(p['intra']) + bytes(p['non_intra'])
        payloads = [ctypes.create_string_buffer(x, len(x)) for x in (c_seq, c_pic, c_q)]
        ctrls = b''.join(struct.pack('=III', cid, len(pl), 0) + struct.pack('=Q', ctypes.addressof(pl))
                         for cid, pl in zip((CID_MPEG2_SEQUENCE, CID_MPEG2_PICTURE, CID_MPEG2_QUANTISATION),
                                            payloads))
        ctrl_arr = ctypes.create_string_buffer(ctrls, len(ctrls))
        fcntl.ioctl(req_fd, MEDIA_REQUEST_IOC_REINIT)
        xioctl(vfd, VIDIOC_S_EXT_CTRLS, struct.pack('=IIIiI4xQ', CTRL_WHICH_REQUEST_VAL, 3, 0, req_fd, 0,
                                                    ctypes.addressof(ctrl_arr)))
        data = bytearray(p['data'])
        if n == corrupt:
            for k in range(len(data) // 3, len(data) // 3 + 24):
                data[k] ^= 0xff
        if n == truncate:
            # keep the slices of the upper half of the picture only
            cuts = [o for o, _ in start_codes(bytes(data))]
            data = data[:cuts[len(cuts) // 2]]
        out_bufs[0][:len(data)] = data
        ci = free.pop(0)
        xioctl(vfd, VIDIOC_QBUF, struct.pack(BUF_FMT, ci, BUF_CAPTURE, 0, 0, 0, 0, 0, 0, MEMORY_MMAP, 0, 0, 0, 0))
        xioctl(vfd, VIDIOC_QBUF, struct.pack(BUF_FMT, 0, BUF_OUTPUT, len(data), BUF_FLAG_REQUEST_FD, 0, 0, ts_usec,
                                             0, MEMORY_MMAP, 0, 0, 0, req_fd))
        fcntl.ioctl(req_fd, MEDIA_REQUEST_IOC_QUEUE)
        o = struct.unpack(BUF_FMT, xioctl(vfd, VIDIOC_DQBUF, struct.pack(BUF_FMT, 0, BUF_OUTPUT, 0, 0, 0, 0, 0, 0,
                                                                        MEMORY_MMAP, 0, 0, 0, 0)))
        c = struct.unpack(BUF_FMT, xioctl(vfd, VIDIOC_DQBUF, struct.pack(BUF_FMT, 0, BUF_CAPTURE, 0, 0, 0, 0, 0, 0,
                                                                        MEMORY_MMAP, 0, 0, 0, 0)))
        err = bool((o[3] | c[3]) & BUF_FLAG_ERROR)
        if c[0] != ci:
            sys.exit('capture buffer %d came back, %d expected' % (c[0], ci))
        frame = crop(cap_bufs[ci])
        out.seek(p['display'] * frame_bytes)
        out.write(frame)
        digest.update(frame)
        if ref is not None and not err:
            want = ref[p['display'] * frame_bytes:(p['display'] + 1) * frame_bytes]
            hist = [0] * 256
            for a, b in zip(frame, want):
                hist[abs(a - b)] += 1
            key = 'I' if p['coding_type'] == 1 else 'PB'
            cmp_max[key] = max(cmp_max[key], max(d for d in range(256) if hist[d]), 255 * (len(want) != frame_bytes))
            cmp_sum += sum(d * c for d, c in enumerate(hist))
            cmp_sq += sum(d * d * c for d, c in enumerate(hist))
            cmp_n += frame_bytes
        n_ok += not err
        n_err += err
        print('picture %d type %s display %d bytes %d %s md5 %s' % (
            n, ' IPB'[p['coding_type']], p['display'], len(data), 'ERROR' if err else 'ok',
            hashlib.md5(frame).hexdigest()[:12]))
        if p['coding_type'] == 3:
            free.append(ci)
        else:
            refs.append((ci, ts_ns))
            if len(refs) > 2:
                free.append(refs.pop(0)[0])
    for t in (BUF_OUTPUT, BUF_CAPTURE):
        fcntl.ioctl(vfd, VIDIOC_STREAMOFF, struct.pack('=i', t))
    out.close()
    print('RESULT pictures=%d ok=%d errors=%d size=%dx%d capture=%s stride=%d md5=%s' % (
        len(pics), n_ok, n_err, width, height, opt['--fourcc'], stride, digest.hexdigest()))
    if ref is not None and cmp_n:
        import math
        mse = cmp_sq / cmp_n
        print('COMPARE pictures=%d max-i=%d max-pb=%d mean=%.4f psnr=%.2f' % (
            cmp_n // frame_bytes, cmp_max['I'], cmp_max['PB'], cmp_sum / cmp_n,
            99.99 if mse == 0 else 10 * math.log10(255 * 255 / mse)))


if __name__ == '__main__':
    main()
