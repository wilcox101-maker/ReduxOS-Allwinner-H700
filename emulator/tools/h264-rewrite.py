#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""h264-rewrite.py IN OUT [--explicit-weights SEED] [--deblock-idc N] [--direct8x8-inference N]

Rewrites headers of an H.264 Annex B stream to reach decoder paths that libx264 never produces. The macroblock
data is kept bit for bit, so the result is a valid stream whose pictures are not the encoder's any more; it is
only useful to compare two decoders with each other.

  --explicit-weights SEED     sets weighted_pred_flag = 1 and weighted_bipred_idc = 1 in every PPS (7.3.2.2) and
                              puts a pred_weight_table() (7.3.3.2) with pseudo-random weights, offsets and
                              denominators into every P and B slice header. The source must have both off.
  --deblock-idc N             replaces disable_deblocking_filter_idc (7.3.3) where it is not 1
  --direct8x8-inference N     sets direct_8x8_inference_flag in every SPS (7.3.2.1.1). Only safe for streams
                              without the 8x8 transform (7.3.5: transform_size_8x8_flag of direct macroblocks
                              depends on it).
"""
import os, random, sys
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "guest"))
import h264parse as hp


def bits_of(data):
    return ''.join('{:08b}'.format(x) for x in data)


def ue(v):
    b = bin(v + 1)[2:]
    return '0' * (len(b) - 1) + b


def se(v):
    return ue(2 * v - 1 if v > 0 else -2 * v)


def read_ue(bits, p):
    z = 0
    while bits[p + z] == '0':
        z += 1
    return int(bits[p + z:p + 2 * z + 1], 2) - 1, 2 * z + 1


def escape(rbsp):
    """7.4.1.1: emulation_prevention_three_byte before 00 00 0x with x <= 3"""
    out, zeros = bytearray(), 0
    for b in rbsp:
        if zeros >= 2 and b <= 3:
            out.append(3)
            zeros = 0
        zeros = zeros + 1 if b == 0 else 0
        out.append(b)
    return bytes(out)


def to_bytes(bits):
    assert len(bits) % 8 == 0
    return bytes(int(bits[i:i + 8], 2) for i in range(0, len(bits), 8))


def weight_table(rng, h):
    ld, cd = rng.randint(0, 7), rng.randint(0, 7)
    out = ue(ld) + ue(cd)
    def w(d):
        return max(-60, min(60, (1 << d) + rng.randint(-(1 << d) // 2 - 1, (1 << d) // 2 + 1)))
    # 7.4.3.2: weights are -128..127 and for bi-prediction the sum of both is -128..127 (128 unless logWD = 7).
    # Sent weights stay within +-60 and the inferred weight 2^logWD is only left in place up to logWD = 6, so
    # that no pair breaks the rule. (A first version broke it; the host reference then differed between its C and
    # its SIMD code, see REPORT.md.)
    for lx in range(2 if h['slice_type'] == hp.SLICE_B else 1):
        for _ in range(h['num_ref_idx_active'][lx]):
            if ld == 7 or rng.random() < 0.8:
                out += '1' + se(w(ld)) + se(rng.randint(-20, 20))
            else:
                out += '0'
            if cd == 7 or rng.random() < 0.8:
                out += '1' + ''.join(se(w(cd)) + se(rng.randint(-20, 20)) for _ in range(2))
            else:
                out += '0'
    return out


def main():
    a = sys.argv[1:]
    src, dst, opt = a[0], a[1], dict(zip(a[2::2], a[3::2]))
    rng = random.Random(int(opt.get('--explicit-weights', 0)))
    spss, ppss, out, n = {}, {}, bytearray(), 0
    for nal in hp.nal_units(open(src, 'rb').read()):
        t = nal[0] & 31
        rbsp = hp.unescape(nal)[1:]
        bits = bits_of(rbsp)
        if t == 7:
            s = hp.parse_sps(nal)
            spss[s['seq_parameter_set_id']] = s
            if '--direct8x8-inference' in opt:
                p = s['pos_direct_8x8_inference']
                bits = bits[:p] + opt['--direct8x8-inference'] + bits[p + 1:]
        elif t == 8:
            pp = hp.parse_pps(nal, spss)
            ppss[pp['pic_parameter_set_id']] = pp
            if '--explicit-weights' in opt:
                if pp['weighted_pred'] or pp['weighted_bipred_idc']:
                    sys.exit('the source already uses weighted prediction')
                p = pp['pos_weighted_pred']
                bits = bits[:p] + '101' + bits[p + 3:]
        elif t in (1, 5):
            h = hp.parse_slice_header(nal, spss, ppss)
            end = h['header_bit_size'] - 8
            head, tail = bits[:end], bits[end:]
            # later position first, so that the earlier one stays valid
            if '--deblock-idc' in opt and h['pps']['deblocking_filter_control_present'] and \
               h['disable_deblocking_filter_idc'] != 1:
                p = h['pos_deblocking']
                old, ln = read_ue(head, p)
                assert old == h['disable_deblocking_filter_idc']
                head = head[:p] + ue(int(opt['--deblock-idc'])) + head[p + ln:]
            if '--explicit-weights' in opt and h['slice_type'] in (hp.SLICE_P, hp.SLICE_B):
                p = h['pos_pred_weight_table']
                head = head[:p] + weight_table(rng, h) + head[p:]
            if h['pps']['entropy_coding_mode']:
                # 7.3.4: cabac_alignment_one_bit up to the byte boundary, then the arithmetic coded bytes
                tail = tail[(-end) % 8:]
                assert len(tail) % 8 == 0
                bits = head + '1' * ((-len(head)) % 8) + tail
            else:
                # the slice data follows bit by bit; 7.3.2.11 rbsp_trailing_bits() ends it
                tail = tail[:tail.rindex('1') + 1]
                bits = head + tail
                bits += '0' * ((-len(bits)) % 8)
            n += 1
        out += b'\x00\x00\x00\x01' + nal[:1] + escape(to_bytes(bits))
    open(dst, 'wb').write(out)
    print('rewrote %s -> %s (%d slices)' % (src, dst, n))


main()
