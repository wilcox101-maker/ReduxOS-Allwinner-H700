#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""h264parse.py: what a stateless H.264 decoder's client has to do itself (ITU-T H.264; clause numbers are that
Recommendation's): split an Annex B byte stream into NAL units, parse sequence and picture parameter sets
(7.3.2.1, 7.3.2.2) and slice headers (7.3.3), compute the picture order count (8.2.1), build the reference
picture lists with their modifications (8.2.4) and do the reference picture marking (8.2.5).

Python 3 standard library only. Used by the guest client (ve-h264-client.py) and by the host test of the model's
decoder (h264-hosttest.py), so both feed the decoder from the same parser.

Limits: frame pictures only (field_pic_flag = 0), pic_order_cnt_type 0 and 2, no slice groups, at most 16
reference frames; gaps in frame_num are not handled.

parse_stream(es) returns a list of pictures in decoding order; see its docstring.
"""

# Tables 7-3 and 7-4, in the zig-zag order the standard lists them in
DEFAULT_4X4_INTRA = [6, 13, 13, 20, 20, 20, 28, 28, 28, 28, 32, 32, 32, 37, 37, 42]
DEFAULT_4X4_INTER = [10, 14, 14, 20, 20, 20, 24, 24, 24, 24, 27, 27, 27, 30, 30, 34]
DEFAULT_8X8_INTRA = [6, 10, 10, 13, 11, 13, 16, 16, 16, 16, 18, 18, 18, 18, 18, 23, 23, 23, 23, 23, 23, 25, 25, 25,
                     25, 25, 25, 25, 27, 27, 27, 27, 27, 27, 27, 27, 29, 29, 29, 29, 29, 29, 29, 31, 31, 31, 31, 31,
                     31, 33, 33, 33, 33, 33, 36, 36, 36, 36, 38, 38, 38, 40, 40, 42]
DEFAULT_8X8_INTER = [9, 13, 13, 15, 13, 15, 17, 17, 17, 17, 19, 19, 19, 19, 19, 21, 21, 21, 21, 21, 21, 22, 22, 22,
                     22, 22, 22, 22, 24, 24, 24, 24, 24, 24, 24, 24, 25, 25, 25, 25, 25, 25, 25, 27, 27, 27, 27, 27,
                     27, 28, 28, 28, 28, 28, 30, 30, 30, 30, 32, 32, 32, 33, 33, 35]
# zig-zag scans for frame macroblocks (Figure 8-6/8-8): scan index -> raster position
ZIGZAG4 = [0, 1, 4, 8, 5, 2, 3, 6, 9, 12, 13, 10, 7, 11, 14, 15]
ZIGZAG8 = [0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6,
           7, 14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31,
           39, 46, 53, 60, 61, 54, 47, 55, 62, 63]

SLICE_P, SLICE_B, SLICE_I, SLICE_SP, SLICE_SI = range(5)


class Bits:
    def __init__(self, data):
        self.d, self.p = data, 0

    def u(self, n):
        v = 0
        for _ in range(n):
            byte = self.d[self.p >> 3] if (self.p >> 3) < len(self.d) else 0
            v = (v << 1) | ((byte >> (7 - (self.p & 7))) & 1)
            self.p += 1
        return v

    def ue(self):
        z = 0
        while self.u(1) == 0:
            z += 1
            if z > 32:
                raise ValueError('Exp-Golomb code too long')
        return (1 << z) - 1 + self.u(z)

    def se(self):
        k = self.ue()
        return (k + 1) // 2 if k & 1 else -(k // 2)


def nal_units(es):
    """NAL units of an Annex B byte stream (B.1), each from its header byte, trailing zero bytes removed."""
    out, i = [], es.find(b'\x00\x00\x01')
    while i >= 0:
        j = es.find(b'\x00\x00\x01', i + 3)
        nal = es[i + 3:j if j >= 0 else len(es)].rstrip(b'\x00')
        if nal:
            out.append(nal)
        i = j
    return out


def unescape(nal):
    """7.4.1.1: remove emulation_prevention_three_byte"""
    out, zeros = bytearray(), 0
    for b in nal:
        if zeros >= 2 and b == 3:
            zeros = 0
            continue
        zeros = zeros + 1 if b == 0 else 0
        out.append(b)
    return bytes(out)


def scaling_list(b, size):
    """7.3.2.1.1.1; returns (list in scan order, useDefaultScalingMatrixFlag)"""
    lst, last, nxt = [0] * size, 8, 8
    for j in range(size):
        if nxt != 0:
            nxt = (last + b.se() + 256) % 256
            if j == 0 and nxt == 0:
                return None, True
        lst[j] = last if nxt == 0 else nxt
        last = lst[j]
    return lst, False


def scaling_matrix(b, count, fallback):
    """The lists of one parameter set in scan order; fallback(i, lists so far) gives list i when it is absent
    (Table 7-2)."""
    defaults = [DEFAULT_4X4_INTRA] * 3 + [DEFAULT_4X4_INTER] * 3 + [DEFAULT_8X8_INTRA, DEFAULT_8X8_INTER]
    lists = []
    for i in range(8):
        if i < count and b.u(1):
            lst, use_default = scaling_list(b, 16 if i < 6 else 64)
            lists.append(list(defaults[i]) if use_default else lst)
        else:
            lists.append(list(fallback(i, lists)))
    return lists


def parse_sps(nal):
    b = Bits(unescape(nal)[1:])
    s = {'profile_idc': b.u(8), 'constraint_set_flags': b.u(8) >> 2, 'level_idc': b.u(8),
         'seq_parameter_set_id': b.ue(), 'chroma_format_idc': 1, 'separate_colour_plane': 0,
         'bit_depth_luma_minus8': 0, 'bit_depth_chroma_minus8': 0, 'qpprime_y_zero_transform_bypass': 0,
         'scaling': None}
    if s['profile_idc'] in (100, 110, 122, 244, 44, 83, 86, 118, 128, 138, 139, 134, 135):
        s['chroma_format_idc'] = b.ue()
        if s['chroma_format_idc'] == 3:
            s['separate_colour_plane'] = b.u(1)
        s['bit_depth_luma_minus8'] = b.ue()
        s['bit_depth_chroma_minus8'] = b.ue()
        s['qpprime_y_zero_transform_bypass'] = b.u(1)
        if b.u(1):      # seq_scaling_matrix_present_flag; fall-back rule set A
            dflt = [DEFAULT_4X4_INTRA, None, None, DEFAULT_4X4_INTER, None, None, DEFAULT_8X8_INTRA,
                    DEFAULT_8X8_INTER]
            s['scaling'] = scaling_matrix(b, 8 if s['chroma_format_idc'] != 3 else 12,
                                          lambda i, l: dflt[i] if dflt[i] else l[i - 1])
    s['log2_max_frame_num_minus4'] = b.ue()
    s['pic_order_cnt_type'] = b.ue()
    s['log2_max_pic_order_cnt_lsb_minus4'] = 0
    s['delta_pic_order_always_zero'] = 0
    s['offset_for_non_ref_pic'] = s['offset_for_top_to_bottom_field'] = 0
    s['offset_for_ref_frame'] = []
    if s['pic_order_cnt_type'] == 0:
        s['log2_max_pic_order_cnt_lsb_minus4'] = b.ue()
    elif s['pic_order_cnt_type'] == 1:
        s['delta_pic_order_always_zero'] = b.u(1)
        s['offset_for_non_ref_pic'] = b.se()
        s['offset_for_top_to_bottom_field'] = b.se()
        s['offset_for_ref_frame'] = [b.se() for _ in range(b.ue())]
    s['max_num_ref_frames'] = b.ue()
    s['gaps_in_frame_num_value_allowed'] = b.u(1)
    s['pic_width_in_mbs_minus1'] = b.ue()
    s['pic_height_in_map_units_minus1'] = b.ue()
    s['frame_mbs_only'] = b.u(1)
    s['mb_adaptive_frame_field'] = b.u(1) if not s['frame_mbs_only'] else 0
    s['pos_direct_8x8_inference'] = b.p     # bit positions (pos_*) are for h264-rewrite.py
    s['direct_8x8_inference'] = b.u(1)
    s['crop'] = (0, 0, 0, 0)
    if b.u(1):          # frame_cropping_flag: left, right, top, bottom in units of 2 samples for 4:2:0 frames
        s['crop'] = (b.ue(), b.ue(), b.ue(), b.ue())
    s['width'] = (s['pic_width_in_mbs_minus1'] + 1) * 16
    s['height'] = (s['pic_height_in_map_units_minus1'] + 1) * 16 * (2 - s['frame_mbs_only'])
    return s


def parse_pps(nal, spss):
    rbsp = unescape(nal)[1:]
    b = Bits(rbsp)
    p = {'pic_parameter_set_id': b.ue(), 'seq_parameter_set_id': b.ue(), 'entropy_coding_mode': b.u(1),
         'bottom_field_pic_order_in_frame_present': b.u(1), 'num_slice_groups_minus1': b.ue()}
    if p['num_slice_groups_minus1']:
        raise ValueError('slice groups (FMO) are not supported')
    p['num_ref_idx_l0_default_active_minus1'] = b.ue()
    p['num_ref_idx_l1_default_active_minus1'] = b.ue()
    p['pos_weighted_pred'] = b.p
    p['weighted_pred'] = b.u(1)
    p['weighted_bipred_idc'] = b.u(2)
    p['pic_init_qp_minus26'] = b.se()
    p['pic_init_qs_minus26'] = b.se()
    p['chroma_qp_index_offset'] = b.se()
    p['deblocking_filter_control_present'] = b.u(1)
    p['constrained_intra_pred'] = b.u(1)
    p['redundant_pic_cnt_present'] = b.u(1)
    p['transform_8x8_mode'] = 0
    p['second_chroma_qp_index_offset'] = p['chroma_qp_index_offset']
    sps = spss[p['seq_parameter_set_id']]
    lists = sps['scaling']
    # more_rbsp_data(): anything before the stop bit
    last = len(rbsp) * 8 - 1
    while last >= 0 and not (rbsp[last >> 3] >> (7 - (last & 7))) & 1:
        last -= 1
    if b.p < last:
        p['transform_8x8_mode'] = b.u(1)
        if b.u(1):      # pic_scaling_matrix_present_flag; fall-back rule set B (rule set A without SPS lists)
            seq = sps['scaling'] or ([DEFAULT_4X4_INTRA] * 3 + [DEFAULT_4X4_INTER] * 3 +
                                     [DEFAULT_8X8_INTRA, DEFAULT_8X8_INTER])
            lists = scaling_matrix(b, 6 + 2 * p['transform_8x8_mode'],
                                   lambda i, l: seq[i] if i in (0, 3, 6, 7) else l[i - 1])
        p['second_chroma_qp_index_offset'] = b.se()
    # in raster order, as the V4L2 control wants them; None: Flat_4x4_16 / Flat_8x8_16
    p['scaling4'] = p['scaling8'] = None
    if lists:
        p['scaling4'] = [[lst[ZIGZAG4.index(r)] for r in range(16)] for lst in lists[:6]]
        p['scaling8'] = [[lst[ZIGZAG8.index(r)] for r in range(64)] for lst in lists[6:8]]
    return p


def parse_slice_header(nal, spss, ppss):
    """7.3.3. header_bit_size counts from the NAL unit's first bit, emulation prevention bytes not counted."""
    b = Bits(unescape(nal)[1:])
    h = {'nal_ref_idc': (nal[0] >> 5) & 3, 'nal_unit_type': nal[0] & 31, 'idr': (nal[0] & 31) == 5}
    h['first_mb_in_slice'] = b.ue()
    h['slice_type'] = b.ue() % 5
    h['pic_parameter_set_id'] = b.ue()
    pps = ppss[h['pic_parameter_set_id']]
    sps = spss[pps['seq_parameter_set_id']]
    h['pps'], h['sps'] = pps, sps
    if sps['separate_colour_plane']:
        raise ValueError('separate colour planes are not supported')
    h['frame_num'] = b.u(sps['log2_max_frame_num_minus4'] + 4)
    h['field_pic'] = h['bottom_field'] = 0
    if not sps['frame_mbs_only']:
        h['field_pic'] = b.u(1)
        if h['field_pic']:
            h['bottom_field'] = b.u(1)
    h['idr_pic_id'] = b.ue() if h['idr'] else 0
    h['pic_order_cnt_lsb'] = h['delta_pic_order_cnt_bottom'] = 0
    h['delta_pic_order_cnt'] = [0, 0]
    start = b.p
    if sps['pic_order_cnt_type'] == 0:
        h['pic_order_cnt_lsb'] = b.u(sps['log2_max_pic_order_cnt_lsb_minus4'] + 4)
        if pps['bottom_field_pic_order_in_frame_present'] and not h['field_pic']:
            h['delta_pic_order_cnt_bottom'] = b.se()
    elif sps['pic_order_cnt_type'] == 1 and not sps['delta_pic_order_always_zero']:
        h['delta_pic_order_cnt'][0] = b.se()
        if pps['bottom_field_pic_order_in_frame_present'] and not h['field_pic']:
            h['delta_pic_order_cnt'][1] = b.se()
    h['pic_order_cnt_bit_size'] = b.p - start
    h['redundant_pic_cnt'] = b.ue() if pps['redundant_pic_cnt_present'] else 0
    t = h['slice_type']
    h['direct_spatial_mv_pred'] = b.u(1) if t == SLICE_B else 0
    h['num_ref_idx_active'] = [pps['num_ref_idx_l0_default_active_minus1'] + 1,
                               pps['num_ref_idx_l1_default_active_minus1'] + 1]
    if t in (SLICE_P, SLICE_SP, SLICE_B):
        if b.u(1):      # num_ref_idx_active_override_flag
            h['num_ref_idx_active'][0] = b.ue() + 1
            if t == SLICE_B:
                h['num_ref_idx_active'][1] = b.ue() + 1
    # ref_pic_list_modification(), 7.3.3.1
    h['modification'] = [[], []]
    for lx in range(0 if t in (SLICE_I, SLICE_SI) else 1 if t != SLICE_B else 2):
        if b.u(1):
            while True:
                idc = b.ue()
                if idc == 3:
                    break
                if idc > 3:
                    raise ValueError('modification_of_pic_nums_idc out of range')
                h['modification'][lx].append((idc, b.ue()))
    # pred_weight_table(), 7.3.3.2; values not sent are the inferred ones (7.4.3.2)
    h['weights'] = None
    h['pos_pred_weight_table'] = b.p
    if (pps['weighted_pred'] and t in (SLICE_P, SLICE_SP)) or (pps['weighted_bipred_idc'] == 1 and t == SLICE_B):
        w = {'luma_log2_weight_denom': b.ue(), 'chroma_log2_weight_denom': 0, 'l': []}
        if sps['chroma_format_idc']:
            w['chroma_log2_weight_denom'] = b.ue()
        for lx in range(2 if t == SLICE_B else 1):
            lw = {'luma_weight': [], 'luma_offset': [], 'chroma_weight': [], 'chroma_offset': []}
            for _ in range(h['num_ref_idx_active'][lx]):
                lw_, lo_ = 1 << w['luma_log2_weight_denom'], 0
                if b.u(1):
                    lw_, lo_ = b.se(), b.se()
                cw, co = [1 << w['chroma_log2_weight_denom']] * 2, [0, 0]
                if sps['chroma_format_idc'] and b.u(1):
                    for j in range(2):
                        cw[j], co[j] = b.se(), b.se()
                lw['luma_weight'].append(lw_)
                lw['luma_offset'].append(lo_)
                lw['chroma_weight'].append(cw)
                lw['chroma_offset'].append(co)
            w['l'].append(lw)
        h['weights'] = w
    # dec_ref_pic_marking(), 7.3.3.3
    h['mmco'], h['long_term_reference_flag'], h['adaptive_marking'] = [], 0, 0
    start = b.p
    if h['nal_ref_idc']:
        if h['idr']:
            b.u(1)      # no_output_of_prior_pics_flag
            h['long_term_reference_flag'] = b.u(1)
        else:
            h['adaptive_marking'] = b.u(1)
            if h['adaptive_marking']:
                while True:
                    op = b.ue()
                    if op == 0:
                        break
                    args = [b.ue()] if op in (1, 2, 4, 6) else [b.ue(), b.ue()] if op == 3 else []
                    h['mmco'].append((op, args))
    h['dec_ref_pic_marking_bit_size'] = b.p - start
    h['cabac_init_idc'] = b.ue() if pps['entropy_coding_mode'] and t not in (SLICE_I, SLICE_SI) else 0
    h['slice_qp_delta'] = b.se()
    h['slice_qs_delta'] = 0
    if t in (SLICE_SP, SLICE_SI):
        if t == SLICE_SP:
            b.u(1)
        h['slice_qs_delta'] = b.se()
    h['disable_deblocking_filter_idc'] = h['slice_alpha_c0_offset_div2'] = h['slice_beta_offset_div2'] = 0
    h['pos_deblocking'] = b.p
    if pps['deblocking_filter_control_present']:
        h['disable_deblocking_filter_idc'] = b.ue()
        if h['disable_deblocking_filter_idc'] != 1:
            h['slice_alpha_c0_offset_div2'] = b.se()
            h['slice_beta_offset_div2'] = b.se()
    h['header_bit_size'] = 8 + b.p
    return h


class Dpb:
    """Reference pictures (frames) with their marking, 8.2.4 and 8.2.5."""

    def __init__(self):
        self.refs = []          # dicts: frame_num, poc, top, bot, lt (LongTermFrameIdx or None), ts, key
        self.prev_ref = None    # for 8.2.1.1 and 8.2.1.3
        self.max_lt_idx = None

    def poc(self, h, sps):
        """8.2.1: (TopFieldOrderCnt, BottomFieldOrderCnt) of a frame"""
        prev = self.prev_ref
        if sps['pic_order_cnt_type'] == 0:
            max_lsb = 1 << (sps['log2_max_pic_order_cnt_lsb_minus4'] + 4)
            if h['idr'] or prev is None:
                prev_msb, prev_lsb = 0, 0
            elif prev.get('mmco5'):
                prev_msb, prev_lsb = 0, prev['top_after_mmco5']
            else:
                prev_msb, prev_lsb = prev['poc_msb'], prev['poc_lsb']
            lsb = h['pic_order_cnt_lsb']
            if lsb < prev_lsb and prev_lsb - lsb >= max_lsb // 2:
                msb = prev_msb + max_lsb
            elif lsb > prev_lsb and lsb - prev_lsb > max_lsb // 2:
                msb = prev_msb - max_lsb
            else:
                msb = prev_msb
            h['poc_msb'], h['poc_lsb'] = msb, lsb
            top = msb + lsb
            return top, top + h['delta_pic_order_cnt_bottom']
        if sps['pic_order_cnt_type'] == 2:
            max_fn = 1 << (sps['log2_max_frame_num_minus4'] + 4)
            last = self.last_pic
            if h['idr'] or last is None:
                off = 0
            elif last['frame_num'] > h['frame_num']:
                off = last['frame_num_offset'] + max_fn
            else:
                off = last['frame_num_offset']
            if last is not None and last.get('mmco5') and not h['idr']:
                off = 0
            h['frame_num_offset'] = off
            v = 2 * (off + h['frame_num']) - (0 if h['nal_ref_idc'] else 1)
            return v, v
        raise ValueError('pic_order_cnt_type 1 is not supported by this parser')

    last_pic = None

    def pic_nums(self, h, sps):
        """8.2.4.1 for frames: PicNum of short-term, LongTermPicNum of long-term references"""
        max_fn = 1 << (sps['log2_max_frame_num_minus4'] + 4)
        for r in self.refs:
            if r['lt'] is None:
                wrap = r['frame_num'] - max_fn if r['frame_num'] > h['frame_num'] else r['frame_num']
                r['pic_num'] = wrap
            else:
                r['pic_num'] = r['lt']

    def ref_lists(self, h, sps, cur_poc):
        """8.2.4.2 initialisation and 8.2.4.3 modification; lists of entries of self.refs (None: no picture)"""
        self.pic_nums(h, sps)
        st = [r for r in self.refs if r['lt'] is None]
        lt = sorted([r for r in self.refs if r['lt'] is not None], key=lambda r: r['pic_num'])
        t = h['slice_type']
        if t in (SLICE_I, SLICE_SI):
            return [], []
        if t in (SLICE_P, SLICE_SP):
            init = [sorted(st, key=lambda r: -r['pic_num']) + lt]
        else:
            before = sorted([r for r in st if r['poc'] < cur_poc], key=lambda r: -r['poc'])
            after = sorted([r for r in st if r['poc'] > cur_poc], key=lambda r: r['poc'])
            l0, l1 = before + after + lt, after + before + lt
            if len(l1) > 1 and l1 == l0:
                l1 = [l1[1], l1[0]] + l1[2:]
            init = [l0, l1]
        max_pic_num = 1 << (sps['log2_max_frame_num_minus4'] + 4)
        out = []
        for lx, lst in enumerate(init):
            n = h['num_ref_idx_active'][lx]
            lst = (lst + [None] * n)[:n]
            pred, idx = h['frame_num'], 0       # CurrPicNum = frame_num for a frame
            for idc, val in h['modification'][lx]:
                if idc in (0, 1):
                    diff = val + 1
                    if idc == 0:
                        pred = pred - diff + (max_pic_num if pred - diff < 0 else 0)
                    else:
                        pred = pred + diff - (max_pic_num if pred + diff >= max_pic_num else 0)
                    num = pred - max_pic_num if pred > h['frame_num'] else pred
                    pic = next((r for r in st if r['pic_num'] == num), None)
                else:
                    pic = next((r for r in lt if r['pic_num'] == val), None)
                if pic is None:
                    raise ValueError('reference list modification names a picture that is not a reference')
                lst = lst[:idx] + [pic] + [r for r in lst[idx:] if r is not pic]
                lst = (lst + [None] * n)[:n]
                idx += 1
            out.append(lst)
        return (out + [[]])[:2] if len(out) == 2 else (out[0], [])

    def mark(self, pic, h, sps):
        """8.2.5: after the picture is decoded"""
        self.last_pic = pic
        if not h['nal_ref_idc']:
            return
        self.pic_nums(h, sps)
        if h['idr']:
            self.refs = []
            pic['lt'] = 0 if h['long_term_reference_flag'] else None
            self.max_lt_idx = 0 if h['long_term_reference_flag'] else None
        elif h['adaptive_marking']:
            cur = h['frame_num']
            for op, a in h['mmco']:
                if op == 1:
                    self.refs = [r for r in self.refs if not (r['lt'] is None and r['pic_num'] == cur - (a[0] + 1))]
                elif op == 2:
                    self.refs = [r for r in self.refs if not (r['lt'] is not None and r['pic_num'] == a[0])]
                elif op == 3:
                    self.refs = [r for r in self.refs if r['lt'] != a[1]]
                    for r in self.refs:
                        if r['lt'] is None and r['pic_num'] == cur - (a[0] + 1):
                            r['lt'] = a[1]
                elif op == 4:
                    self.max_lt_idx = a[0] - 1 if a[0] else None
                    self.refs = [r for r in self.refs if r['lt'] is None or
                                 (self.max_lt_idx is not None and r['lt'] <= self.max_lt_idx)]
                elif op == 5:
                    self.refs = []
                    self.max_lt_idx = None
                    pic['mmco5'] = True
                    pic['top_after_mmco5'] = pic['top'] - min(pic['top'], pic['bot'])
                    pic['frame_num'] = 0
                    pic['frame_num_offset'] = 0
                elif op == 6:
                    self.refs = [r for r in self.refs if r['lt'] != a[0]]
                    pic['lt'] = a[0]
        else:
            # 8.2.5.3 sliding window
            st = [r for r in self.refs if r['lt'] is None]
            if len(self.refs) >= max(sps['max_num_ref_frames'], 1) and st:
                oldest = min(st, key=lambda r: r['pic_num'])
                self.refs = [r for r in self.refs if r is not oldest]
        self.refs.append(pic)
        self.prev_ref = pic


def parse_stream(es):
    """Pictures in decoding order. Each is a dict:
      sps, pps          the active parameter sets (dicts as parse_sps/parse_pps return)
      slices            slice headers (dicts of parse_slice_header) with 'nal' (the NAL unit, no start code) and
                        'ref_lists' ([list0, list1], entries are indices into 'dpb' or None)
      dpb               the reference pictures before this one is decoded: dicts with key (index of the picture in
                        this list's order of decoding), frame_num, pic_num, top, bot, lt
      key, top, bot, poc, idr, nal_ref_idc, frame_num
      idr_seq           count of IDR pictures up to this one; (idr_seq, poc) sorts into output order
    """
    spss, ppss, dpb, pics, cur, idr_seq = {}, {}, Dpb(), [], None, 0

    def finish():
        if cur is not None:
            dpb.mark(cur['rec'], cur['slices'][0], cur['sps'])

    for nal in nal_units(es):
        t = nal[0] & 31
        if t == 7:
            s = parse_sps(nal)
            spss[s['seq_parameter_set_id']] = s
        elif t == 8:
            p = parse_pps(nal, spss)
            ppss[p['pic_parameter_set_id']] = p
        elif t in (1, 5):
            h = parse_slice_header(nal, spss, ppss)
            if h['field_pic']:
                raise ValueError('field pictures are not supported by this parser')
            h['nal'] = nal
            first = cur is None or h['first_mb_in_slice'] == 0 or any(
                h[k] != cur['slices'][0][k] for k in ('frame_num', 'pic_parameter_set_id', 'idr', 'idr_pic_id',
                                                      'pic_order_cnt_lsb')) or \
                (h['nal_ref_idc'] == 0) != (cur['slices'][0]['nal_ref_idc'] == 0)
            if first:
                finish()
                if h['idr']:
                    idr_seq += 1
                    dpb.refs = []
                top, bot = dpb.poc(h, h['sps'])
                rec = {'key': len(pics), 'frame_num': h['frame_num'], 'top': top, 'bot': bot, 'poc': min(top, bot),
                       'lt': None, 'poc_msb': h.get('poc_msb', 0), 'poc_lsb': h.get('poc_lsb', 0),
                       'frame_num_offset': h.get('frame_num_offset', 0)}
                dpb.pic_nums(h, h['sps'])
                cur = {'sps': h['sps'], 'pps': h['pps'], 'slices': [], 'rec': rec, 'key': rec['key'],
                       'dpb': [dict(r) for r in dpb.refs], 'top': top, 'bot': bot, 'poc': rec['poc'],
                       'idr': h['idr'], 'nal_ref_idc': h['nal_ref_idc'], 'frame_num': h['frame_num'],
                       'idr_seq': idr_seq}
                pics.append(cur)
            l0, l1 = dpb.ref_lists(h, h['sps'], cur['poc'])
            keys = [r['key'] for r in cur['dpb']]
            h['ref_lists'] = [[keys.index(r['key']) if r is not None else None for r in lst] for lst in (l0, l1)]
            cur['slices'].append(h)
    finish()
    return pics


if __name__ == '__main__':
    import sys
    for pic in parse_stream(open(sys.argv[1], 'rb').read()):
        print('pic %3d poc %4d %s ref_idc %d frame_num %2d dpb %s' % (
            pic['key'], pic['poc'], 'IDR' if pic['idr'] else '   ', pic['nal_ref_idc'], pic['frame_num'],
            [r['key'] for r in pic['dpb']]))
        for s in pic['slices']:
            print('    slice type %s first_mb %4d hdr_bits %3d qp_delta %3d lists %s %s%s' % (
                'PBI'[s['slice_type']], s['first_mb_in_slice'], s['header_bit_size'], s['slice_qp_delta'],
                s['ref_lists'][0], s['ref_lists'][1], ' weights' if s['weights'] else ''))
