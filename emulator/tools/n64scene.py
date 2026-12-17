#!/usr/bin/env python3
# n64scene.py OUT.z64: write a small Nintendo 64 test program (a "ROM" image) that draws a static 3D scene with the
# console's Reality Display Processor (RDP): depth-buffered, Gouraud-shaded triangles that intersect each other, on
# a cleared background, re-submitted every video frame into two alternating frame buffers.
#
# Written from scratch for the ReduxOS emulator tests; all code and data in the image are generated here. No
# Nintendo code is used: the boot area (0x40-0xfff, normally the vendor's IPL3) holds this program itself, which the
# emulator (mupen64plus, the libretro core in the image) runs from the RSP data memory after its high-level PIF boot;
# the same program is also placed at 0x1000 for an emulator that jumps to the header's entry point instead.
# Register and command formats: public N64 documentation (n64brew wiki: "Video Interface", "Peripheral Interface",
# "Reality Display Processor/Commands", "Reality Display Processor/Commands/Other modes"); the MIPS R4300 encodings
# are the MIPS III ones.
# Licence of this file and of the image it writes: GPL-2.0-or-later (the ReduxOS project).
# SPDX-License-Identifier: GPL-2.0-or-later
import struct, sys

ROM_SIZE = 0x101000
LIST_ROM = 0x8000                   # the two RDP command lists in the image
LIST_RAM = 0x00300000               # ... copied here (physical RDRAM address)
FB = [0x00100000, 0x00140000]       # two 320x240 16-bit colour images
ZB = 0x00200000                     # the depth image
W, H = 320, 240

# ---- MIPS assembler (the few instructions needed) ----
R = {'zero': 0, 'at': 1, 'v0': 2, 'v1': 3, 'a0': 4, 'a1': 5, 'a2': 6, 'a3': 7, 't0': 8, 't1': 9, 't2': 10, 't3': 11,
     't4': 12, 't5': 13, 't6': 14, 't7': 15, 's0': 16, 's1': 17, 's2': 18, 's3': 19, 's4': 20, 's5': 21, 's6': 22,
     's7': 23, 't8': 24, 't9': 25}

class Asm:
    def __init__(self):
        self.code = []; self.labels = {}; self.fix = []
    def label(self, n):
        self.labels[n] = len(self.code)
    def i(self, op, rs, rt, imm):
        self.code.append((op << 26) | (R[rs] << 21) | (R[rt] << 16) | (imm & 0xffff))
    def lui(self, rt, imm): self.i(0x0f, 'zero', rt, imm)
    def ori(self, rt, rs, imm): self.i(0x0d, rs, rt, imm)
    def andi(self, rt, rs, imm): self.i(0x0c, rs, rt, imm)
    def addiu(self, rt, rs, imm): self.i(0x09, rs, rt, imm)
    def sltiu(self, rt, rs, imm): self.i(0x0b, rs, rt, imm)
    def lw(self, rt, off, rs): self.i(0x23, rs, rt, off)
    def sw(self, rt, off, rs): self.i(0x2b, rs, rt, off)
    def nop(self): self.code.append(0)
    def li(self, rt, v):
        self.lui(rt, (v >> 16) & 0xffff); self.ori(rt, rt, v & 0xffff)
    def br(self, op, rs, rt, target):         # branch with a nop in the delay slot
        self.fix.append((len(self.code), target)); self.i(op, rs, rt, 0); self.nop()
    def beq(self, rs, rt, t): self.br(0x04, rs, rt, t)
    def bne(self, rs, rt, t): self.br(0x05, rs, rt, t)
    def b(self, t): self.beq('zero', 'zero', t)
    def words(self):
        for at, t in self.fix:
            off = self.labels[t] - (at + 1)
            self.code[at] = (self.code[at] & 0xffff0000) | (off & 0xffff)
        return self.code

# ---- RDP commands ----
def fx(v, frac):                     # signed fixed point, two's complement in 32 bits
    return int(round(v * (1 << frac))) & 0xffffffff

def set_other_modes(w):
    return [(0x2f << 56) | w]

def cmd_color_image(addr):           # RGBA, 16 bits per pixel, width W
    return (0x3f << 56) | (0 << 53) | (2 << 51) | ((W - 1) << 32) | addr

def cmd_fill_rect(x0, y0, x1, y1):   # fill mode: inclusive lower-right corner
    return (0x36 << 56) | ((x1 * 4) << 44) | ((y1 * 4) << 32) | ((x0 * 4) << 12) | (y0 * 4)

def tri_shade_z(v):
    """v: three (x, y, z, r, g, b, a), x/y in pixels, z in [0, 1], colours 0..255. Edge walking as the RDP
    documentation describes it: vertices sorted by y (high = top, middle, low), the major edge H from top to
    bottom, edge M from top to middle, edge L from middle to bottom; XH, XM start on the scanline floor(y_top),
    XL at the middle vertex; attributes given at (XH, floor(y_top)) with their x and y derivatives and the
    derivative along the major edge (DxDe = DxDy + DxDx * slope of H)."""
    v = sorted(v, key=lambda p: p[1])
    (x1, y1), (x2, y2), (x3, y3) = [(p[0], p[1]) for p in v]
    ish = (x3 - x1) / (y3 - y1) if y3 != y1 else 0.0
    ism = (x2 - x1) / (y2 - y1) if y2 != y1 else 0.0
    isl = (x3 - x2) / (y3 - y2) if y3 != y2 else 0.0
    lft = 1 if (x2 - x1) * (y3 - y1) - (x3 - x1) * (y2 - y1) > 0 else 0
    fy = int(y1) - y1                      # y1 >= 0 here, so int() is floor()
    xh = x1 + fy * ish; xm = x1 + fy * ism; xl = x2
    w0 = (0x0d << 56) | (lft << 55) | ((int(round(y3 * 4)) & 0x3fff) << 32) | \
         ((int(round(y2 * 4)) & 0x3fff) << 16) | (int(round(y1 * 4)) & 0x3fff)
    out = [w0, (fx(xl, 16) << 32) | fx(isl, 16), (fx(xh, 16) << 32) | fx(ish, 16), (fx(xm, 16) << 32) | fx(ism, 16)]
    mx, my, hx, hy = x2 - x1, y2 - y1, x3 - x1, y3 - y1
    det = mx * hy - my * hx
    def plane(k, scale):
        a1, a2, a3 = v[0][k] * scale, v[1][k] * scale, v[2][k] * scale
        dx = ((a2 - a1) * hy - (a3 - a1) * my) / det
        dy = ((a3 - a1) * mx - (a2 - a1) * hx) / det
        de = dy + dx * ish
        return a1 + fy * de, dx, de, dy
    sh = [plane(k, 1.0) for k in (3, 4, 5, 6)]
    vals = [[fx(p[j], 16) for p in sh] for j in range(4)]      # [base, dx, de, dy][r, g, b, a]
    hi = lambda a: [(x >> 16) & 0xffff for x in a]
    lo = lambda a: [x & 0xffff for x in a]
    pk = lambda a: (a[0] << 48) | (a[1] << 32) | (a[2] << 16) | a[3]
    out += [pk(hi(vals[0])), pk(hi(vals[1])), pk(lo(vals[0])), pk(lo(vals[1])),
            pk(hi(vals[2])), pk(hi(vals[3])), pk(lo(vals[2])), pk(lo(vals[3]))]
    z = plane(2, 0x7fff)
    out += [(fx(z[0], 16) << 32) | fx(z[1], 16), (fx(z[2], 16) << 32) | fx(z[3], 16)]
    return out

# other modes: cycle type [53:52]; blender m1a/m1b/m2a/m2b fields of both cycles [31:16]; z mode [11:10];
# image read [6], z update [5], z compare [4], z source [2] (0 = per pixel)
FILL_MODE = 3 << 52
BLEND_OPA = (0 << 30) | (0 << 28) | (3 << 26) | (3 << 24) | (0 << 22) | (0 << 20) | (2 << 18) | (2 << 16)
TRI_MODE = (0 << 52) | BLEND_OPA | (1 << 5) | (1 << 4)
# combiner (Set Combine Mode 0x3c): colour = shade, alpha = shade, both cycles ("D" input = shade (4); A, B, C zero)
COMBINE = (0x3c << 56) | (15 << 52) | (31 << 47) | (7 << 44) | (7 << 41) | (15 << 37) | (31 << 32) | \
          (15 << 28) | (15 << 24) | (7 << 21) | (7 << 18) | (4 << 15) | (7 << 12) | (4 << 9) | (4 << 6) | (7 << 3) | 4

def scene():
    """Intersecting shaded triangles (x, y in pixels of 320 x 240, z in [0, 1] with 0 near)."""
    T = []
    # a 'floor' tilting away: two triangles, near at the bottom
    T.append([(20, 230, 0.10, 40, 160, 40, 255), (300, 230, 0.10, 40, 200, 60, 255), (160, 120, 0.90, 10, 60, 10, 255)])
    # two big triangles crossing each other in depth
    T.append([(40, 40, 0.20, 255, 40, 40, 255), (280, 70, 0.80, 255, 200, 40, 255), (120, 200, 0.50, 200, 0, 80, 255)])
    T.append([(60, 180, 0.15, 40, 80, 255, 255), (260, 30, 0.30, 40, 220, 255, 255), (250, 210, 0.85, 120, 40, 200, 255)])
    # a small one in front of everything, and one behind everything
    T.append([(140, 90, 0.05, 255, 255, 255, 255), (190, 100, 0.05, 230, 230, 230, 255), (160, 150, 0.05, 200, 200, 200, 255)])
    T.append([(10, 10, 0.95, 90, 90, 90, 255), (310, 15, 0.95, 60, 60, 60, 255), (160, 110, 0.95, 30, 30, 30, 255)])
    return T

def rdp_list(fb):
    c = []
    c.append(0x27 << 56)                                            # sync pipe
    c.append((0x2d << 56) | ((W * 4) << 12) | (H * 4))              # scissor 0,0 - 320,240
    # clear the depth image: colour image = depth image, fill colour = 0xfffc (maximum depth) twice
    c += set_other_modes(FILL_MODE)
    c.append(cmd_color_image(ZB))
    c.append((0x37 << 56) | 0xfffcfffc)
    c.append(cmd_fill_rect(0, 0, W - 1, H - 1))
    c.append(0x27 << 56)
    # clear the colour image: dark blue (RGBA 5551: 0, 0, 12, 1)
    c.append(cmd_color_image(fb))
    px = (0 << 11) | (0 << 6) | (12 << 1) | 1
    c.append((0x37 << 56) | (px << 16) | px)
    c.append(cmd_fill_rect(0, 0, W - 1, H - 1))
    c.append(0x27 << 56)
    c.append((0x3e << 56) | ZB)                                     # z image
    c += set_other_modes(TRI_MODE)
    c.append(COMBINE)
    for t in scene():
        c += tri_shade_z(t)
    c.append(0x29 << 56)                                            # sync full
    return b''.join(struct.pack('>Q', w) for w in c)

def program(list_len):
    a = Asm()
    # video interface (base 0xa4400000), NTSC 320x240, 16 bits per pixel
    a.lui('t0', 0xa440)
    vi = [(0x00, 0x00003202), (0x04, FB[0]), (0x08, W), (0x0c, 0x200), (0x14, 0x03e52239), (0x18, 0x20d),
          (0x1c, 0xc15), (0x20, 0x0c150c15), (0x24, 0x006c02ec), (0x28, 0x002501ff), (0x2c, 0x000e0204),
          (0x30, 0x200), (0x34, 0x400)]
    for off, val in vi:
        a.li('t1', val); a.sw('t1', off, 't0')
    # peripheral interface DMA (base 0xa4600000): both lists from the cartridge to RDRAM
    a.lui('t2', 0xa460)
    a.li('t1', LIST_RAM); a.sw('t1', 0x00, 't2')
    a.li('t1', 0x10000000 + LIST_ROM); a.sw('t1', 0x04, 't2')
    a.li('t1', 2 * list_len - 1); a.sw('t1', 0x0c, 't2')
    a.label('pi'); a.lw('t1', 0x10, 't2'); a.andi('t1', 't1', 3); a.bne('t1', 'zero', 'pi')
    a.lui('t3', 0xa410)                                             # DP command registers
    a.label('frame')
    for k in range(2):
        # wait for the start of a new field: the current line goes above 0x100, then back below 0x10
        a.label('w1_%d' % k); a.lw('t1', 0x10, 't0'); a.sltiu('t4', 't1', 0x100); a.bne('t4', 'zero', 'w1_%d' % k)
        a.label('w2_%d' % k); a.lw('t1', 0x10, 't0'); a.sltiu('t4', 't1', 0x10); a.beq('t4', 'zero', 'w2_%d' % k)
        start = LIST_RAM + k * list_len
        a.li('t1', start); a.sw('t1', 0x00, 't3')
        a.li('t1', start + list_len); a.sw('t1', 0x04, 't3')
        a.li('t1', FB[k]); a.sw('t1', 0x04, 't0')                   # show it
    a.b('frame')
    return b''.join(struct.pack('>I', w) for w in a.words())

def main():
    lists = [rdp_list(fb) for fb in FB]
    assert len(lists[0]) == len(lists[1])
    code = program(len(lists[0]))
    assert len(code) <= 0x1000 - 0x40, len(code)
    rom = bytearray(ROM_SIZE)
    hdr = struct.pack('>IIII', 0x80371240, 0x0000000f, 0x80000400, 0x0000144c)
    rom[0:16] = hdr
    rom[0x20:0x34] = b'REDUXOS RDP 3D TEST '[:20]
    rom[0x3b:0x40] = b'NZZE\x00'
    rom[0x40:0x40 + len(code)] = code
    rom[0x1000:0x1000 + len(code)] = code
    rom[LIST_ROM:LIST_ROM + 2 * len(lists[0])] = lists[0] + lists[1]
    open(sys.argv[1], 'wb').write(rom)
    print('code %d bytes, list %d bytes x 2' % (len(code), len(lists[0])))

main()
