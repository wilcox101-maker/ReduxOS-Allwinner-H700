#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""ve-other-codec-probe.py [FOURCC ...]: queue one dummy picture for each stateless codec named (default
S264 S265 VP8F) on the cedrus decoder and report how the job ends. No real stream is decoded: the buffer holds
zeros and every codec control keeps its default. The point is the driver's path from trigger to interrupt:
a job must come back (here with the error flag, since the virtual engine has no decoder for these codecs)
well inside the driver's 2 s watchdog (cedrus_dec.c cedrus_device_run()).

Prints one line per codec: `codec S264 result error|ok|failed:<errno text> seconds 0.01`.
"""
import ctypes, fcntl, mmap, os, struct, sys, time
import importlib.util
spec = importlib.util.spec_from_file_location('client', os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                                                     've-mpeg2-client.py'))
c = importlib.util.module_from_spec(spec)
spec.loader.exec_module(c)


VIDIOC_QUERY_EXT_CTRL = (3 << 30) | (232 << 16) | (ord('V') << 8) | 103


def probe(code):
    vfd = os.open('/dev/video0', os.O_RDWR)
    mfd = os.open('/dev/media0', os.O_RDWR)

    def xioctl(fd, req, buf):
        b = bytearray(buf)
        fcntl.ioctl(fd, req, b, True)
        return bytes(b)
    for btype, fmt, size in ((c.BUF_OUTPUT, code, 65536), (c.BUF_CAPTURE, 'NV12', 0)):
        xioctl(vfd, c.VIDIOC_S_FMT, struct.pack('=I4xIIIIIIII', btype, 64, 64, c.fourcc(fmt), 0, 0, size, 0,
                                                 0).ljust(208, b'\0'))
    maps = []
    for btype in (c.BUF_OUTPUT, c.BUF_CAPTURE):
        xioctl(vfd, c.VIDIOC_REQBUFS, struct.pack('=IIII4x', 1, btype, c.MEMORY_MMAP, 0))
        f = struct.unpack(c.BUF_FMT, xioctl(vfd, c.VIDIOC_QUERYBUF, struct.pack(
            c.BUF_FMT, 0, btype, 0, 0, 0, 0, 0, 0, c.MEMORY_MMAP, 0, 0, 0, 0)))
        maps.append(mmap.mmap(vfd, f[10], mmap.MAP_SHARED, mmap.PROT_READ | mmap.PROT_WRITE, offset=f[9]))
    req_fd = struct.unpack('=i', xioctl(mfd, c.MEDIA_IOC_REQUEST_ALLOC, struct.pack('=i', 0)))[0]
    for t in (c.BUF_OUTPUT, c.BUF_CAPTURE):
        fcntl.ioctl(vfd, c.VIDIOC_STREAMON, struct.pack('=i', t))
    maps[0][:256] = b'\x80' + bytes(255)
    if code == 'S265':
        # cedrus_h265.c cedrus_h265_setup() refuses a slice whose data_byte_offset is 0 or whose last header
        # byte is 0, before it reaches the engine: give it offset 1 behind a byte 0x80, the rest default
        cid = c.CID_BASE + 402                      # V4L2_CID_STATELESS_HEVC_SLICE_PARAMS
        q = xioctl(vfd, VIDIOC_QUERY_EXT_CTRL, struct.pack('=I', cid).ljust(232, b'\0'))
        size = struct.unpack_from('=I', q, 76)[0]
        pl = ctypes.create_string_buffer(struct.pack('=II', 256 * 8, 1).ljust(size, b'\0'), size)
        ctrl = ctypes.create_string_buffer(struct.pack('=IIIQ', cid, size, 0, ctypes.addressof(pl)), 20)
        xioctl(vfd, c.VIDIOC_S_EXT_CTRLS, struct.pack('=IIIiI4xQ', c.CTRL_WHICH_REQUEST_VAL, 1, 0, req_fd, 0,
                                                      ctypes.addressof(ctrl)))
    t0 = time.time()
    xioctl(vfd, c.VIDIOC_QBUF, struct.pack(c.BUF_FMT, 0, c.BUF_CAPTURE, 0, 0, 0, 0, 0, 0, c.MEMORY_MMAP, 0, 0, 0, 0))
    xioctl(vfd, c.VIDIOC_QBUF, struct.pack(c.BUF_FMT, 0, c.BUF_OUTPUT, 256, c.BUF_FLAG_REQUEST_FD, 0, 0, 1, 0,
                                           c.MEMORY_MMAP, 0, 0, 0, req_fd))
    fcntl.ioctl(req_fd, c.MEDIA_REQUEST_IOC_QUEUE)
    flags = 0
    for btype in (c.BUF_OUTPUT, c.BUF_CAPTURE):
        flags |= struct.unpack(c.BUF_FMT, xioctl(vfd, c.VIDIOC_DQBUF, struct.pack(
            c.BUF_FMT, 0, btype, 0, 0, 0, 0, 0, 0, c.MEMORY_MMAP, 0, 0, 0, 0)))[3]
    dt = time.time() - t0
    for t in (c.BUF_OUTPUT, c.BUF_CAPTURE):
        fcntl.ioctl(vfd, c.VIDIOC_STREAMOFF, struct.pack('=i', t))
    for m in maps:
        m.close()
    os.close(req_fd)
    os.close(mfd)
    os.close(vfd)
    return 'error' if flags & c.BUF_FLAG_ERROR else 'ok', dt


for code in sys.argv[1:] or ['S264', 'S265', 'VP8F']:
    try:
        res, dt = probe(code)
    except OSError as e:
        res, dt = 'failed:' + e.strerror.replace(' ', '-'), 0.0
    print('codec %s result %s seconds %.2f' % (code, res, dt))
