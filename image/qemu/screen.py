#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# screen.py — the virtual RG34XX-SP screen in the QEMU smoke test (host side, Python standard library only).
#   screen.py grab QMP_SOCKET OUT.ppm        ask QEMU (QMP screendump) for the guest screen as a PPM
#   screen.py check IN.ppm OUT.png REPORT    write a PNG copy and a one-line report:
#                                            "screen=<W>x<H> colours=<N> lit=<P>%"  (lit = pixels not near-black)
#   screen.py diff A.png B.png [Y0]          per mille of pixels that differ at or below row Y0 (default 40,
#                                            under the menu's title bar and its clock); PNGs written by check
#   screen.py title A.png B.png              per mille (rounded up) of pixels that differ in the title bar, left of
#                                            its battery and clock: the menu writes the page's name there
# The screen is a virtio-gpu output sized like the RG34XX-SP panel (720x480, docs/hardware/panel.md); it is
# not the H700 display engine, TCON or panel: it proves what the software draws, not how the panel shows it.
import json, socket, struct, sys, zlib


def qmp(sock_path, cmd, args=None, timeout=30):
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    s.settimeout(timeout)
    s.connect(sock_path)
    f = s.makefile("rwb")

    def reply():
        while True:
            line = f.readline()
            if not line:
                raise RuntimeError("QMP closed")
            m = json.loads(line)
            if "return" in m or "error" in m:
                return m

    f.readline()  # greeting
    for c, a in (("qmp_capabilities", None), (cmd, args)):
        f.write(json.dumps({"execute": c, **({"arguments": a} if a else {})}).encode() + b"\n")
        f.flush()
        r = reply()
        if "error" in r:
            raise RuntimeError(f"{c}: {r['error']}")
    s.close()
    return r


def read_ppm(path):
    data = open(path, "rb").read()
    fields, pos = [], 0
    while len(fields) < 4:  # P6 W H MAX, comments allowed
        while data[pos:pos + 1].isspace():
            pos += 1
        if data[pos:pos + 1] == b"#":
            pos = data.index(b"\n", pos) + 1
            continue
        end = pos
        while not data[end:end + 1].isspace():
            end += 1
        fields.append(data[pos:end])
        pos = end
    pos += 1
    if fields[0] != b"P6" or fields[3] != b"255":
        raise ValueError("not an 8-bit P6 PPM")
    w, h = int(fields[1]), int(fields[2])
    px = data[pos:pos + w * h * 3]
    if len(px) != w * h * 3:
        raise ValueError("short PPM")
    return w, h, px


def write_png(path, w, h, px):
    raw = b"".join(b"\x00" + px[y * w * 3:(y + 1) * w * 3] for y in range(h))

    def chunk(t, d):
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def read_png(path):  # only the PNGs write_png makes: 8-bit RGB, one IDAT, filter 0 on every row
    d = open(path, "rb").read()
    w, h = struct.unpack(">II", d[16:24])
    pos, idat = 8, b""
    while pos < len(d):
        n, t = struct.unpack(">I4s", d[pos:pos + 8])
        if t == b"IDAT":
            idat += d[pos + 8:pos + 8 + n]
        pos += 12 + n
    raw = zlib.decompress(idat)
    stride = w * 3 + 1
    if any(raw[y * stride] for y in range(h)):
        raise ValueError("unsupported PNG filter")
    return w, h, b"".join(raw[y * stride + 1:(y + 1) * stride] for y in range(h))


def diff(a, b, y0=40):
    wa, ha, pa = read_png(a)
    wb, hb, pb = read_png(b)
    if (wa, ha) != (wb, hb):
        return 1000
    start = y0 * wa * 3
    n = sum(1 for i in range(start, len(pa), 3) if pa[i:i + 3] != pb[i:i + 3])
    return 1000 * n // max(1, wa * (ha - y0))


def title_diff(a, b, y1=40, x1=560):
    """Pixels that differ in the title bar, left of the battery and clock (rows < y1, columns < x1)."""
    wa, ha, pa = read_png(a)
    wb, hb, pb = read_png(b)
    if (wa, ha) != (wb, hb):
        return 1000
    y1, x1 = min(y1, ha), min(x1, wa)
    n = sum(1 for y in range(y1) for i in range(y * wa * 3, (y * wa + x1) * 3, 3) if pa[i:i + 3] != pb[i:i + 3])
    return (1000 * n + x1 * y1 - 1) // max(1, x1 * y1)


def stats(w, h, px):
    colours = len({px[i:i + 3] for i in range(0, len(px), 3)})
    lit = sum(1 for i in range(0, len(px), 3) if max(px[i], px[i + 1], px[i + 2]) > 24)
    return f"screen={w}x{h} colours={colours} lit={100 * lit // (w * h)}%"


if __name__ == "__main__":
    if len(sys.argv) == 4 and sys.argv[1] == "grab":
        qmp(sys.argv[2], "screendump", {"filename": sys.argv[3], "format": "ppm"})
    elif len(sys.argv) == 5 and sys.argv[1] == "check":
        w, h, px = read_ppm(sys.argv[2])
        write_png(sys.argv[3], w, h, px)
        line = stats(w, h, px)
        open(sys.argv[4], "w").write(line + "\n")
        print(line)
    elif len(sys.argv) == 4 and sys.argv[1] == "title":
        print(title_diff(sys.argv[2], sys.argv[3]))
    elif len(sys.argv) in (4, 5) and sys.argv[1] == "diff":
        print(diff(sys.argv[2], sys.argv[3], int(sys.argv[4]) if len(sys.argv) == 5 else 40))
    else:
        sys.exit(__doc__ or "usage: screen.py grab SOCK OUT.ppm | check IN.ppm OUT.png REPORT | diff A.png B.png [Y0]")
