#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""ve-h264-client.py: decode an H.264 Annex B elementary stream through the V4L2 stateless decoder API (the
cedrus driver) and write the pictures as raw frames in output order.

  ve-h264-client.py IN.h264 OUT.raw [--fourcc NV12|NV21|YU12|YV12|ST12] [--video /dev/video0] [--media /dev/media0]
                    [--reference REF.nv12]  compare every picture byte by byte with a reference decode
                                    (NV12, output order, visible size) and print a COMPARE line
                    [--corrupt N]   flip bytes in the slice data of picture N (decoding order)
                    [--truncate N]  send only the first half of each slice of picture N
                    [--limit N]     decode only the first N pictures

Python 3 standard library only (fcntl, mmap, struct, ctypes). h264parse.py (next to this file) parses SPS, PPS and
slice headers, computes the picture order counts, keeps the decoded picture buffer and builds the reference
lists. This file fills the controls of Documentation/userspace-api/media/v4l/ext-ctrls-codec-stateless.rst
(V4L2_CID_STATELESS_H264_SPS, _PPS, _SCALING_MATRIX, _PRED_WEIGHTS, _SLICE_PARAMS, _DECODE_PARAMS) and follows
dev-stateless-decoder.rst: one request per slice (cedrus is slice based, without start codes), the slice NAL unit
in the OUTPUT buffer, every slice of a picture with the same timestamp and V4L2_BUF_FLAG_M2M_HOLD_CAPTURE_BUF on
all but the last, DPB entries named by the timestamp of the picture's OUTPUT buffers, a CAPTURE buffer kept away
from the queue for as long as its picture is a reference.

Prints one line per picture and `RESULT pictures=N ok=N errors=N slices=N size=WxH capture=F md5=...`.
"""
import os, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import h264parse as hp


def _ioc(d, t, nr, size):
    return (d << 30) | (size << 16) | (ord(t) << 8) | nr


# include/uapi/linux/videodev2.h, media.h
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
BUF_FLAG_ERROR, BUF_FLAG_HOLD_CAPTURE, BUF_FLAG_REQUEST_FD = 0x40, 0x200, 0x00800000
CTRL_WHICH_REQUEST_VAL = 0x0f010000
CID_BASE = 0x00a40000 | 0x900       # V4L2_CID_CODEC_STATELESS_BASE
CID_SPS, CID_PPS, CID_SCALING, CID_WEIGHTS, CID_SLICE, CID_DECODE = (CID_BASE + i for i in range(2, 8))
BUF_FMT = '=IIIII4xqq16xIIQII i4x'.replace(' ', '')   # struct v4l2_buffer, 88 bytes on a 64-bit kernel
DPB_VALID, DPB_ACTIVE, DPB_LONG_TERM = 1, 2, 4
FRAME_REF = 3


def fourcc(s):
    return struct.unpack('<I', s.encode())[0]


def ts_of(key):
    """timestamp of a picture's OUTPUT buffers: (tv_usec, nanoseconds as v4l2_timeval_to_ns() gives them)"""
    return key + 1, (key + 1) * 1000


# ---------------------------------------------------------------- the controls

def ctrl_sps(s):
    cs = sum(1 << i for i in range(6) if (s['constraint_set_flags'] >> (5 - i)) & 1)
    flags = (0x01 * s['separate_colour_plane'] | 0x02 * s['qpprime_y_zero_transform_bypass'] |
             0x04 * s['delta_pic_order_always_zero'] | 0x08 * s['gaps_in_frame_num_value_allowed'] |
             0x10 * s['frame_mbs_only'] | 0x20 * s['mb_adaptive_frame_field'] | 0x40 * s['direct_8x8_inference'])
    off = (s['offset_for_ref_frame'] + [0] * 255)[:255]
    return struct.pack('=12B255iiiHHI', s['profile_idc'], cs, s['level_idc'], s['seq_parameter_set_id'],
                       s['chroma_format_idc'], s['bit_depth_luma_minus8'], s['bit_depth_chroma_minus8'],
                       s['log2_max_frame_num_minus4'], s['pic_order_cnt_type'],
                       s['log2_max_pic_order_cnt_lsb_minus4'], s['max_num_ref_frames'],
                       len(s['offset_for_ref_frame']), *off, s['offset_for_non_ref_pic'],
                       s['offset_for_top_to_bottom_field'], s['pic_width_in_mbs_minus1'],
                       s['pic_height_in_map_units_minus1'], flags)


def ctrl_pps(p):
    flags = (0x01 * p['entropy_coding_mode'] | 0x02 * p['bottom_field_pic_order_in_frame_present'] |
             0x04 * p['weighted_pred'] | 0x08 * p['deblocking_filter_control_present'] |
             0x10 * p['constrained_intra_pred'] | 0x20 * p['redundant_pic_cnt_present'] |
             0x40 * p['transform_8x8_mode'] | (0x80 if p['scaling4'] else 0))
    return struct.pack('=6B4bH', p['pic_parameter_set_id'], p['seq_parameter_set_id'], p['num_slice_groups_minus1'],
                       p['num_ref_idx_l0_default_active_minus1'], p['num_ref_idx_l1_default_active_minus1'],
                       p['weighted_bipred_idc'], p['pic_init_qp_minus26'], p['pic_init_qs_minus26'],
                       p['chroma_qp_index_offset'], p['second_chroma_qp_index_offset'], flags)


def ctrl_scaling(p):
    """raster order; 8x8 lists: Intra Y, Inter Y, then the same two for Cb and Cr (only 4:4:4 has its own)"""
    return bytes(sum(p['scaling4'], [])) + bytes(sum(p['scaling8'], [])) * 3


def ctrl_weights(w):
    out = struct.pack('=HH', w['luma_log2_weight_denom'], w['chroma_log2_weight_denom'])
    for lx in range(2):
        lw = w['l'][lx] if lx < len(w['l']) else {'luma_weight': [], 'luma_offset': [], 'chroma_weight': [],
                                                  'chroma_offset': []}
        n = len(lw['luma_weight'])
        out += struct.pack('=32h', *(lw['luma_weight'] + [0] * (32 - n)))
        out += struct.pack('=32h', *(lw['luma_offset'] + [0] * (32 - n)))
        out += struct.pack('=64h', *(sum(lw['chroma_weight'], []) + [0] * (64 - 2 * n)))
        out += struct.pack('=64h', *(sum(lw['chroma_offset'], []) + [0] * (64 - 2 * n)))
    return out


def ctrl_slice(h):
    lists = b''
    for lx in range(2):
        entries = [(FRAME_REF, i) if i is not None else (0, 0xff) for i in h['ref_lists'][lx]]
        entries = (entries + [(0, 0xff)] * 32)[:32]
        lists += b''.join(struct.pack('=BB', f, i) for f, i in entries)
    return struct.pack('=IIBBBBbbBbbBBB', h['header_bit_size'], h['first_mb_in_slice'], h['slice_type'], 0,
                       h['redundant_pic_cnt'], h['cabac_init_idc'], h['slice_qp_delta'], h['slice_qs_delta'],
                       h['disable_deblocking_filter_idc'], h['slice_alpha_c0_offset_div2'],
                       h['slice_beta_offset_div2'], h['num_ref_idx_active'][0] - 1, h['num_ref_idx_active'][1] - 1,
                       0) + lists + struct.pack('=I', h['direct_spatial_mv_pred'])


def ctrl_decode(pic):
    h = pic['slices'][0]
    out = b''
    for r in (pic['dpb'] + [None] * 16)[:16]:
        if r is None:
            out += bytes(32)
        else:
            out += struct.pack('=QIHB5xiiI', ts_of(r['key'])[1], r['pic_num'] & 0xffffffff, r['frame_num'], FRAME_REF,
                               r['top'], r['bot'],
                               DPB_VALID | DPB_ACTIVE | (DPB_LONG_TERM if r['lt'] is not None else 0))
    flags = (1 if pic['idr'] else 0) | (0x08 if h['slice_type'] == hp.SLICE_P else 0) | \
        (0x10 if h['slice_type'] == hp.SLICE_B else 0)
    return out + struct.pack('=HHiiHHiiiIIIII', pic['nal_ref_idc'], pic['frame_num'], pic['top'], pic['bot'],
                             h['idr_pic_id'], h['pic_order_cnt_lsb'], h['delta_pic_order_cnt_bottom'],
                             h['delta_pic_order_cnt'][0], h['delta_pic_order_cnt'][1],
                             h['dec_ref_pic_marking_bit_size'], h['pic_order_cnt_bit_size'], 0, 0, flags)


# ---------------------------------------------------------------- V4L2

def main():
    import fcntl, mmap, ctypes, hashlib, time
    args = sys.argv[1:]
    opt = {'--fourcc': 'NV12', '--video': '/dev/video0', '--media': '/dev/media0', '--corrupt': '-1',
           '--truncate': '-1', '--reference': '', '--limit': '0'}
    pos = []
    while args:
        a = args.pop(0)
        if a in opt:
            opt[a] = args.pop(0)
        else:
            pos.append(a)
    if len(pos) != 2:
        sys.exit(__doc__)
    pics = hp.parse_stream(open(pos[0], 'rb').read())
    if int(opt['--limit']):
        pics = pics[:int(opt['--limit'])]
    if not pics:
        sys.exit('no pictures in ' + pos[0])
    sps = pics[0]['sps']
    width, height = sps['width'], sps['height']         # coded size, whole macroblocks
    cl, cr, ct, cb = sps['crop']
    vis_w, vis_h = width - 2 * (cl + cr), height - 2 * (ct + cb)
    corrupt, truncate = int(opt['--corrupt']), int(opt['--truncate'])
    # output order: by IDR period, then by picture order count (C.4.5.3 "bumping" gives the same for whole streams)
    order = sorted(range(len(pics)), key=lambda i: (pics[i]['idr_seq'], pics[i]['poc']))
    display = {dec: disp for disp, dec in enumerate(order)}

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

    def set_ctrls(ctrls, req_fd=None):
        payloads = [ctypes.create_string_buffer(x, len(x)) for _, x in ctrls]
        arr = b''.join(struct.pack('=III', cid, len(pl), 0) + struct.pack('=Q', ctypes.addressof(pl))
                       for (cid, _), pl in zip(ctrls, payloads))
        arr = ctypes.create_string_buffer(arr, len(arr))
        if req_fd is None:
            xioctl(vfd, VIDIOC_S_EXT_CTRLS, struct.pack('=IIIiI4xQ', 0, len(ctrls), 0, 0, 0, ctypes.addressof(arr)))
        else:
            xioctl(vfd, VIDIOC_S_EXT_CTRLS, struct.pack('=IIIiI4xQ', CTRL_WHICH_REQUEST_VAL, len(ctrls), 0, req_fd,
                                                        0, ctypes.addressof(arr)))

    # dev-stateless-decoder.rst "Initialization": OUTPUT format, the stream's parameters (the SPS), then CAPTURE
    max_slice = max(len(s['nal']) for p in pics for s in p['slices'])
    set_fmt(BUF_OUTPUT, fourcc('S264'), max(max_slice + 4096, 65536))
    set_ctrls([(CID_SPS, ctrl_sps(sps))])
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
    # one CAPTURE buffer per reference frame the stream may hold, one for the picture being decoded, one spare
    cap_bufs = reqbufs(BUF_CAPTURE, min(max(sps['max_num_ref_frames'], 1) + 2, 18))
    req_fd = struct.unpack('=i', xioctl(mfd, MEDIA_IOC_REQUEST_ALLOC, struct.pack('=i', 0)))[0]
    for t in (BUF_OUTPUT, BUF_CAPTURE):
        fcntl.ioctl(vfd, VIDIOC_STREAMON, struct.pack('=i', t))

    stride, cap_h = cap['bytesperline'], cap['height']
    frame_bytes = vis_w * vis_h * 3 // 2
    out = open(pos[1], 'w+b')
    free = list(range(len(cap_bufs)))
    held = {}                       # picture key -> capture buffer index, while the picture is a reference
    n_ok = n_err = n_slices = n_same = n_cmp = 0
    slowest = 0.0
    ref = open(opt['--reference'], 'rb').read() if opt['--reference'] else None
    digest = hashlib.md5()

    def crop(buf):
        """the visible picture out of a capture buffer, as NV12"""
        base = stride * cap_h
        x0, y0 = 2 * cl, 2 * ct
        if opt['--fourcc'] == 'ST12':
            # V4L2_PIX_FMT_NV12_32L32: 32x32 tiles one after another, row of tiles by row of tiles
            tiles = stride // 32

            def rows(start, first, n):
                return b''.join(b''.join(buf[start + ((r >> 5) * tiles + t) * 1024 + (r & 31) * 32:][:32]
                                         for t in range(tiles))[x0:x0 + vis_w] for r in range(first, first + n))
            return rows(0, y0, vis_h) + rows(base, y0 // 2, vis_h // 2)
        y = b''.join(buf[r * stride + x0:r * stride + x0 + vis_w] for r in range(y0, y0 + vis_h))
        if opt['--fourcc'] in ('NV12', 'NV21'):
            c = b''.join(buf[base + r * stride + x0:base + r * stride + x0 + vis_w]
                         for r in range(y0 // 2, (y0 + vis_h) // 2))
        else:
            cs, ch = stride // 2, cap_h // 2
            c = b''.join(buf[base + pl * cs * ch + r * cs + x0 // 2:base + pl * cs * ch + r * cs + (x0 + vis_w) // 2]
                         for pl in range(2) for r in range(y0 // 2, (y0 + vis_h) // 2))
        # every layout is turned into NV12 (U, V interleaved) so that one reference and one checksum serve all
        fc, half = opt['--fourcc'], vis_w * vis_h // 4
        if fc == 'NV21':
            sw = bytearray(len(c))
            sw[0::2], sw[1::2] = c[1::2], c[0::2]
            c = bytes(sw)
        elif fc in ('YU12', 'YV12'):
            sw = bytearray(len(c))
            sw[0::2], sw[1::2] = (c[:half], c[half:]) if fc == 'YU12' else (c[half:], c[:half])
            c = bytes(sw)
        return y + c

    for n, pic in enumerate(pics):
        ts_usec, _ = ts_of(pic['key'])
        if not free:
            sys.exit('no free CAPTURE buffer: the stream holds more references than max_num_ref_frames says')
        ci = free.pop(0)
        xioctl(vfd, VIDIOC_QBUF, struct.pack(BUF_FMT, ci, BUF_CAPTURE, 0, 0, 0, 0, 0, 0, MEMORY_MMAP, 0, 0, 0, 0))
        err, sent = False, 0
        for k, sl in enumerate(pic['slices']):
            last = k == len(pic['slices']) - 1
            pps = sl['pps']
            ctrls = [(CID_SPS, ctrl_sps(sl['sps'])), (CID_PPS, ctrl_pps(pps)), (CID_SLICE, ctrl_slice(sl)),
                     (CID_DECODE, ctrl_decode(pic))]
            if pps['scaling4']:
                ctrls.append((CID_SCALING, ctrl_scaling(pps)))
            if sl['weights']:
                ctrls.append((CID_WEIGHTS, ctrl_weights(sl['weights'])))
            fcntl.ioctl(req_fd, MEDIA_REQUEST_IOC_REINIT)
            set_ctrls(ctrls, req_fd)
            data = bytearray(sl['nal'])
            first_data = (sl['header_bit_size'] + 7) // 8 + 2
            if n == corrupt:
                for i in range(first_data, min(first_data + 24, len(data))):
                    data[i] ^= 0xff
            if n == truncate:
                data = data[:max(first_data, len(data) // 2)]
            out_bufs[0][:len(data)] = data
            sent += len(data)
            t0 = time.monotonic()
            xioctl(vfd, VIDIOC_QBUF, struct.pack(BUF_FMT, 0, BUF_OUTPUT, len(data),
                                                 BUF_FLAG_REQUEST_FD | (0 if last else BUF_FLAG_HOLD_CAPTURE), 0, 0,
                                                 ts_usec, 0, MEMORY_MMAP, 0, 0, 0, req_fd))
            fcntl.ioctl(req_fd, MEDIA_REQUEST_IOC_QUEUE)
            o = struct.unpack(BUF_FMT, xioctl(vfd, VIDIOC_DQBUF, struct.pack(BUF_FMT, 0, BUF_OUTPUT, 0, 0, 0, 0, 0,
                                                                            0, MEMORY_MMAP, 0, 0, 0, 0)))
            slowest = max(slowest, time.monotonic() - t0)
            err = err or bool(o[3] & BUF_FLAG_ERROR)
            n_slices += 1
        c = struct.unpack(BUF_FMT, xioctl(vfd, VIDIOC_DQBUF, struct.pack(BUF_FMT, 0, BUF_CAPTURE, 0, 0, 0, 0, 0, 0,
                                                                        MEMORY_MMAP, 0, 0, 0, 0)))
        err = err or bool(c[3] & BUF_FLAG_ERROR)
        if c[0] != ci:
            sys.exit('capture buffer %d came back, %d expected' % (c[0], ci))
        frame = crop(cap_bufs[ci])
        disp = display[n]
        out.seek(disp * frame_bytes)
        out.write(frame)
        digest.update(frame)
        same = ''
        if ref is not None:
            n_cmp += 1
            ok = frame == ref[disp * frame_bytes:(disp + 1) * frame_bytes]
            n_same += ok
            same = ' identical' if ok else ' DIFFERENT'
        n_ok += not err
        n_err += err
        print('picture %d type %s output %d slices %d bytes %d %s md5 %s%s' % (
            n, 'PBI'[pic['slices'][0]['slice_type']], disp, len(pic['slices']), sent, 'ERROR' if err else 'ok',
            hashlib.md5(frame).hexdigest()[:12], same))
        # the buffer of a picture stays out of the queue while later pictures may refer to it
        held[pic['key']] = ci
        keep = set(r['key'] for r in pics[n + 1]['dpb']) if n + 1 < len(pics) else set()
        for key in [k for k in held if k not in keep]:
            free.append(held.pop(key))
    for t in (BUF_OUTPUT, BUF_CAPTURE):
        fcntl.ioctl(vfd, VIDIOC_STREAMOFF, struct.pack('=i', t))
    out.close()
    print('RESULT pictures=%d ok=%d errors=%d slices=%d size=%dx%d visible=%dx%d capture=%s stride=%d '
          'slowest-slice-ms=%d md5=%s' % (len(pics), n_ok, n_err, n_slices, width, height, vis_w, vis_h,
                                          opt['--fourcc'], stride, int(slowest * 1000), digest.hexdigest()))
    if ref is not None:
        print('COMPARE pictures=%d identical=%d different=%d reference-pictures=%d' % (
            n_cmp, n_same, n_cmp - n_same, len(ref) // frame_bytes))


if __name__ == '__main__':
    main()
