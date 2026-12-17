/*
 * Anbernic RG34XX-SP (Allwinner H700 / H616 family) machine:
 * Mali-G31 model, the Bifrost shader interpreter.
 *
 * A Bifrost shader is a sequence of clauses. A clause is one to eight
 * "tuples" packed into 128-bit words together with a 45-bit header and up
 * to six 64-bit constants; a tuple is one instruction for the FMA unit, one
 * for the ADD unit and a 35-bit register word. There is no public
 * specification. Everything here is written from the only open description,
 * Mesa (MIT), release 25.2.8 (the version in the image):
 *   src/panfrost/compiler/bifrost/disassemble.c  dump_clause(): how tuples,
 *       header and constants are spread over the 128-bit words; DecodeRegCtrl(),
 *       get_reg0(), get_reg1(), dump_src(), dump_fau_src(): the register word;
 *   src/panfrost/compiler/bifrost.h  struct bifrost_header, struct
 *       bifrost_regs, bifrost_reg_ctrl_lut;
 *   src/panfrost/compiler/bifrost/ISA.xml  the instruction encodings (mask,
 *       exact value, field positions), named beside each one below;
 *   src/panfrost/compiler/bifrost_compile.c  what the compiler emits each
 *       instruction for (the only statement of its meaning).
 * No Mesa text is copied. The clause unpacking necessarily follows
 * dump_clause() step by step, because that function is the format's
 * definition; the register-control table restates bifrost_reg_ctrl_lut.
 *
 * Scope: the instructions of the shaders the image's programs (the Redux
 * menu, RetroArch's menu) and the guest tests were seen to submit, nothing
 * speculative: NOP, MOV.i32, FMA.f32, FADD.f32, FMAX.f32, FMIN.f32, FRCP.f32,
 * FRSQ.f32, FCMP.f32, LSHIFT_OR.i32, V2F32_TO_V2F16, F16_TO_F32, MKVEC.v2i16,
 * JUMP, BRANCHZ.i16, DISCARD.f32 and the messages LD_ATTR_IMM, LEA_ATTR_IMM,
 * ST_CVT, LD_VAR_IMM, VAR_TEX, ATEST, BLEND. A shader is unpacked whole
 * before a thread runs; an instruction, modifier, register mode, header mode
 * or constant kind outside the list makes the load fail with the offending
 * bits, and the caller drops the draw call and counts it. Nothing is skipped
 * silently.
 *
 * Known differences from hardware (all "inferred:" where behaviour is
 * assumed): arithmetic is the host's IEEE single precision (fmaf() for FMA);
 * FRCP is an exact division where the hardware uses a table-based
 * approximation (ISA.xml marks it table="true"); threads run one at a time,
 * so there are no quads, derivatives or helper invocations; writes to one
 * 16-bit half of a register are not modelled (a control value that asks for
 * one fails the load).
 *
 * Copyright (c) 2026 The ReduxOS project
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include <math.h>
#include "qemu/bitops.h"
#include "rg34xxsp-gpu-render.h"

enum { F_NOP, F_FMA, F_FADD, F_MOV, F_V2F16, F_FCMP, F_LSHIFT_OR, F_F16_TO_F32, F_MKVEC };
enum { A_NOP, A_MOV, A_FADD, A_FMAX, A_FMIN, A_FRCP, A_FRSQ, A_ATEST, A_BLEND, A_LD_ATTR_IMM, A_LEA_ATTR_IMM,
       A_ST_CVT, A_LD_VAR_IMM, A_V2F16, A_F16_TO_F32, A_MKVEC, A_VAR_TEX, A_JUMP, A_BRANCHZ_I16, A_DISCARD };

enum { FAU_CONST, FAU_UNIFORM, FAU_BLEND, FAU_PC_HI, FAU_BAD };
enum { MOD_NONE, MOD_PC_OTHER, MOD_PC_HI };
enum { SLOT_IDLE, SLOT_READ, SLOT_WRITE, SLOT_WRITE_LO, SLOT_WRITE_HI };

typedef struct RgBiTuple {
    uint32_t fma, add;          /* 23 and 20 instruction bits */
    uint64_t regs;              /* 35 bits, struct bifrost_regs */
    uint8_t fop, aop;
    uint8_t port[3];            /* registers on read ports 0 to 2 */
    int8_t dst_fma, dst_add;    /* register taking this tuple's results, -1 none */
    uint8_t fau_kind;
    uint8_t fau_index;
    uint32_t fau_lo, fau_hi;    /* FAU_CONST */
    int32_t target;             /* a branch: first the distance in quadwords, then the clause index */
} RgBiTuple;

typedef struct RgBiClause {
    unsigned ntuples;
    unsigned sr;                /* first staging register of the clause's message instruction */
    unsigned qoff;              /* position in the shader, in 16-byte quadwords */
    bool end;
    bool td;                    /* header "terminate_discarded_threads" */
    RgBiTuple t[8];
} RgBiClause;

struct RgBiShader {
    unsigned n;
    RgBiClause c[];
};

static inline float u2f(uint32_t u)
{
    float f;

    memcpy(&f, &u, 4);
    return f;
}

static inline uint32_t f2u(float f)
{
    uint32_t u;

    memcpy(&u, &f, 4);
    return u;
}

/* disassemble.c bits(): bits lo .. hi - 1 of a word */
static inline uint64_t bf(uint32_t w, unsigned lo, unsigned hi)
{
    return extract32(w, lo, hi - lo);
}

/*
 * bifrost_reg_ctrl_lut, restated: what register ports 2 and 3 do for each
 * control value, and whether port 3 carries the FMA or the ADD result.
 * 0xff = reserved.
 */
static const uint8_t rg_bi_ctrl[32][3] = {
    [1]  = { SLOT_READ,     SLOT_WRITE_LO, 1 }, [2]  = { SLOT_READ,     SLOT_WRITE_HI, 1 },
    [3]  = { SLOT_READ,     SLOT_WRITE,    1 }, [4]  = { SLOT_READ,     SLOT_WRITE_LO, 0 },
    [5]  = { SLOT_READ,     SLOT_WRITE_HI, 0 }, [6]  = { SLOT_READ,     SLOT_WRITE,    0 },
    [7]  = { SLOT_WRITE_LO, SLOT_WRITE_LO, 0 }, [8]  = { SLOT_WRITE_LO, SLOT_WRITE_HI, 0 },
    [9]  = { SLOT_WRITE_LO, SLOT_WRITE,    0 }, [10] = { SLOT_WRITE_HI, SLOT_WRITE_LO, 0 },
    [11] = { SLOT_WRITE_HI, SLOT_WRITE_HI, 0 }, [12] = { SLOT_WRITE_HI, SLOT_WRITE,    0 },
    [13] = { SLOT_WRITE,    SLOT_WRITE_LO, 0 }, [14] = { SLOT_WRITE,    SLOT_WRITE_HI, 0 },
    [15] = { SLOT_WRITE,    SLOT_WRITE,    0 }, [16] = { SLOT_IDLE,     SLOT_IDLE,     1 },
    [17] = { SLOT_IDLE,     SLOT_WRITE,    1 }, [18] = { SLOT_IDLE,     SLOT_WRITE_LO, 1 },
    [19] = { SLOT_IDLE,     SLOT_WRITE_HI, 1 }, [20] = { SLOT_READ,     SLOT_IDLE,     0 },
    [21] = { SLOT_IDLE,     SLOT_WRITE,    0 }, [22] = { SLOT_IDLE,     SLOT_WRITE_LO, 0 },
    [23] = { SLOT_IDLE,     SLOT_WRITE_HI, 0 }, [24] = { SLOT_WRITE_LO, SLOT_WRITE_HI, 0 },
    [26] = { SLOT_WRITE_HI, SLOT_WRITE_LO, 0 }, [27] = { SLOT_IDLE,     SLOT_IDLE,     1 },
    [0]  = { 0xff, 0xff, 0 }, [25] = { 0xff, 0xff, 0 }, [28] = { 0xff, 0xff, 0 }, [29] = { 0xff, 0xff, 0 },
    [30] = { 0xff, 0xff, 0 }, [31] = { 0xff, 0xff, 0 },
};

/* struct bifrost_regs: fau_idx 8, reg3 6, reg2 6, reg0 5, reg1 6, ctrl 4 (from bit 0 up) */
#define REGS_FAU(x)     extract64(x, 0, 8)
#define REGS_REG3(x)    extract64(x, 8, 6)
#define REGS_REG2(x)    extract64(x, 14, 6)
#define REGS_REG0(x)    extract64(x, 20, 5)
#define REGS_REG1(x)    extract64(x, 25, 6)
#define REGS_CTRL(x)    extract64(x, 31, 4)

/* DecodeRegCtrl(): the control value of a register word; "first" = it is the clause's first tuple */
static unsigned rg_bi_regs_ctrl(uint64_t regs, bool first)
{
    unsigned ctrl = REGS_CTRL(regs) ? REGS_CTRL(regs) : REGS_REG1(regs) >> 2;

    if (first) {
        ctrl = (ctrl & 7) | ((ctrl & 8) << 1);
    } else if (REGS_REG2(regs) == REGS_REG3(regs)) {
        ctrl += 16;
    }
    return ctrl & 31;
}

/* ---- instruction recognition (ISA.xml: mask, exact) ---- */

/* false: not an instruction (or modifier) of the model */
static bool rg_bi_decode_fma(RgBiTuple *tp)
{
    uint32_t b = tp->fma;

    if (b == 0x701963) {                                /* NOP */
        tp->fop = F_NOP;
    } else if ((b & 0x7ffff8) == 0x701968) {            /* MOV.i32 */
        tp->fop = F_MOV;
    } else if ((b & 0x600000) == 0) {                   /* FMA.f32 */
        /* bits 9-11: 16-bit operand widening, bits 13-14: explicit rounding mode: not modelled */
        if (extract32(b, 9, 3) || extract32(b, 13, 2)) {
            return false;
        }
        tp->fop = F_FMA;
    } else if ((b & 0x7e0000) == 0x2c0000) {            /* FADD.f32 */
        if (extract32(b, 9, 3) || extract32(b, 13, 2)) {
            return false;
        }
        tp->fop = F_FADD;
    } else if ((b & 0x7fe000) == 0x6e8000) {            /* V2F32_TO_V2F16 */
        if (extract32(b, 10, 3)) {                      /* explicit rounding mode */
            return false;
        }
        tp->fop = F_V2F16;
    } else if ((b & 0x7c0000) == 0x240000) {            /* FCMP.f32 */
        /* bits 9-11: 16-bit operand widening; "total" ordering and a reserved result type: not modelled */
        if (extract32(b, 9, 3) || extract32(b, 13, 3) == 7 || extract32(b, 16, 2) == 3) {
            return false;
        }
        tp->fop = F_FCMP;
    } else if ((b & 0x7f3800) == 0x313000) {            /* LSHIFT_OR.i32 */
        tp->fop = F_LSHIFT_OR;
    } else if ((b & 0x7ffff0) == 0x700d10) {            /* F16_TO_F32 */
        tp->fop = F_F16_TO_F32;
    } else if ((b & 0x7fff00) == 0x70f000) {            /* MKVEC.v2i16 */
        tp->fop = F_MKVEC;
    } else {
        return false;
    }
    return true;
}

static bool rg_bi_decode_add(RgBiTuple *tp)
{
    uint32_t b = tp->add;

    if (b == 0x3d964) {                                 /* NOP */
        tp->aop = A_NOP;
    } else if ((b & 0xffff8) == 0x3d968) {              /* MOV.i32 */
        tp->aop = A_MOV;
    } else if ((b & 0xf0000) == 0x20000) {              /* FADD.f32 */
        if (extract32(b, 9, 2) || extract32(b, 13, 2)) {        /* widening, rounding mode */
            return false;
        }
        tp->aop = A_FADD;
    } else if ((b & 0xf0600) == 0x00000 || (b & 0xf0600) == 0x10000) {  /* FMAX.f32, FMIN.f32 */
        if (extract32(b, 13, 2)) {                      /* "sem" other than nan_suppress */
            return false;
        }
        tp->aop = (b & 0x10000) ? A_FMIN : A_FMAX;
    } else if ((b & 0xfffa0) == 0x66000) {              /* FRCP.f32 */
        tp->aop = A_FRCP;
    } else if ((b & 0xfffa0) == 0x66020) {              /* FRSQ.f32 */
        tp->aop = A_FRSQ;
    } else if ((b & 0xfff00) == 0xc8f00) {              /* ATEST */
        if (extract32(b, 6, 2) == 0) {                  /* "widen1": reserved value */
            return false;
        }
        tp->aop = A_ATEST;
    } else if ((b & 0xfe000) == 0x76000) {              /* V2F32_TO_V2F16 */
        if (extract32(b, 10, 3)) {
            return false;
        }
        tp->aop = A_V2F16;
    } else if ((b & 0xffff0) == 0x3cd10) {              /* F16_TO_F32 */
        tp->aop = A_F16_TO_F32;
    } else if ((b & 0xfff00) == 0x75300) {              /* MKVEC.v2i16 */
        tp->aop = A_MKVEC;
    } else if ((b & 0xffc00) == 0xca000) {              /* VAR_TEX.f32 (bit 8 clear), VAR_TEX.f16 */
        if (extract32(b, 5, 2)) {                       /* "retrieve" (no sample point), reserved */
            return false;
        }
        tp->aop = A_VAR_TEX;
    } else if ((b & 0xff800) == 0xc8800) {              /* DISCARD.f32 */
        if (extract32(b, 8, 3) > 4) {                   /* reserved operand widths */
            return false;
        }
        tp->aop = A_DISCARD;
    } else if ((b & 0xffe3f) == 0x6fe34) {              /* JUMP */
        tp->aop = A_JUMP;
    } else if ((b & 0xffe00) == 0x6f800) {              /* BRANCHZ.i16 */
        if (extract32(b, 4, 2) == 0 || extract32(b, 4, 2) == 3) {       /* reserved operand widths */
            return false;
        }
        tp->aop = A_BRANCHZ_I16;
    } else if ((b & 0xffe00) == 0xca800) {              /* BLEND */
        tp->aop = A_BLEND;
    } else if ((b & 0xf0400) == 0x40000 || (b & 0xfe400) == 0xc4000) {  /* LD_ATTR_IMM (typed, auto) */
        tp->aop = A_LD_ATTR_IMM;
    } else if ((b & 0xfc400) == 0xc0000 || (b & 0xffc00) == 0xc8000) {  /* LEA_ATTR_IMM (typed, auto) */
        tp->aop = A_LEA_ATTR_IMM;
    } else if ((b & 0xff800) == 0xc9800) {              /* ST_CVT */
        tp->aop = A_ST_CVT;
    } else if ((b & 0x7c3e0) == 0x500a0) {              /* LD_VAR_SPECIAL: not modelled */
        return false;
    } else if ((b & 0x7c000) == 0x50000) {              /* LD_VAR_IMM, typed f32/f16 */
        unsigned mode = extract32(b, 10, 4);

        /*
         * bits 10-13 combine the sample position and the "update" mode. The
         * model has one sample at the pixel centre and keeps no derivative
         * state, so "center" with store (0), conditional (8) or clobber (10)
         * mean the same here; everything else is refused.
         */
        if (mode != 0 && mode != 8 && mode != 10) {
            return false;
        }
        tp->aop = A_LD_VAR_IMM;
    } else {
        return false;
    }
    return true;
}

/* ---- unpacking ---- */

/*
 * decode_M() with M1_table, restated: which of a pair of constants are
 * relative to the clause's address. Only "PC_HI" (the high 32 bits are a
 * distance, the form bi_pack.c bi_assign_branch_offset() writes) is
 * modelled; every other relative form is marked so that an instruction
 * reading it is refused.
 */
static void rg_bi_const_mod(unsigned m1, uint8_t *first, uint8_t *second)
{
    uint8_t a = MOD_NONE, b = MOD_NONE;

    if (m1 == 4) {
        a = MOD_PC_HI;
    } else if (m1 == 5) {
        a = b = MOD_PC_HI;
    } else if (m1 == 1 || m1 == 6) {
        a = MOD_PC_OTHER;
    } else if (m1 >= 1 && m1 < 8) {
        a = b = MOD_PC_OTHER;
    }
    *first = a;
    if (second) {
        *second = b;
    }
}

typedef struct RgBiRaw {
    uint32_t fma, add;
    uint64_t regs;
} RgBiRaw;

/*
 * One clause, from 128-bit words read on demand. Follows dump_clause():
 * the low byte of each word is a tag that says which tuple positions the
 * word carries; bit 6 of the tag ends the clause.
 * Returns the number of 128-bit words, 0 on failure (*err set).
 */
static unsigned rg_bi_unpack_clause(RgGpuRender *r, unsigned as, uint64_t va, RgBiClause *c, bool *end, int *err,
                                    RgBiThread *why)
{
    static const uint8_t const_pos[15][2] = {
        { 0, 1 }, { 0, 2 }, { 0, 4 }, { 1, 3 }, { 1, 5 }, { 2, 4 }, { 0, 7 }, { 1, 6 },
        { 3, 5 }, { 1, 8 }, { 2, 7 }, { 3, 6 }, { 3, 8 }, { 4, 7 }, { 5, 6 },
    };
    RgBiRaw in[8] = {};
    uint64_t consts[8] = {};
    uint8_t const_mod[8] = {};
    uint64_t header = 0;
    unsigned n_i = 0, i, k;

    for (i = 0; ; i++) {
        uint32_t w[4];
        RgBiRaw m;
        uint64_t const0, const1;
        unsigned tag, hi, lo;
        bool stop, done = false;

        if (i >= 16) {
            *err = RG_BI_UNSUPPORTED;
            return 0;
        }
        rg_render_rd32(r, as, va + 16 * i, w, 4);
        if (r->mem_err) {
            *err = r->mem_err;
            return 0;
        }
        tag = w[0] & 0xff;
        m.add = bf(w[2], 2, 19);
        m.fma = bf(w[1], 11, 32) | bf(w[2], 0, 2) << 21;
        m.regs = bf(w[1], 0, 11) << 24 | bf(w[0], 8, 32);
        const0 = bf(w[0], 8, 32) << 4 | (uint64_t)w[1] << 28 | bf(w[2], 0, 4) << 60;
        const1 = bf(w[2], 4, 32) << 4 | (uint64_t)w[3] << 32;
        stop = tag & 0x40;
        hi = (tag >> 3) & 7;
        lo = tag & 7;

        if (tag & 0x80) {                               /* formats 5 and 10 */
            unsigned idx = stop ? 5 : 2;

            m.add |= hi << 17;
            in[idx + 1] = m;
            in[idx].add = bf(w[3], 0, 17) | lo << 17;
            in[idx].fma |= bf(w[2], 19, 32) << 10;
            consts[0] = bf(w[3], 17, 32) << 4;
        } else if (hi == 0) {
            switch (lo) {
            case 3:                                     /* format 1 */
                m.add |= bf(w[3], 29, 32) << 17;
                in[1] = m;
                n_i = 2;
                done = stop;
                break;
            case 4:                                     /* format 3 */
            case 6:                                     /* format 8 */
                k = lo == 4 ? 2 : 5;
                in[k].add = bf(w[3], 0, 17) | bf(w[3], 29, 32) << 17;
                in[k].fma |= bf(w[2], 19, 32) << 10;
                consts[0] = const0;
                rg_bi_const_mod(bf(w[2], 4, 8), &const_mod[0], NULL);
                n_i = k + 1;
                done = stop;
                break;
            case 1:                                     /* format 4 */
            case 5:
                in[2].add = bf(w[3], 0, 17) | bf(w[3], 29, 32) << 17;
                in[2].fma |= bf(w[2], 19, 32) << 10;
                m.add |= bf(w[3], 26, 29) << 17;
                in[3] = m;
                if (lo == 5) {
                    n_i = 4;
                    done = stop;
                }
                break;
            case 7:                                     /* format 9 */
                in[5].add = bf(w[3], 0, 17) | bf(w[3], 29, 32) << 17;
                in[5].fma |= bf(w[2], 19, 32) << 10;
                m.add |= bf(w[3], 26, 29) << 17;
                in[6] = m;
                n_i = 7;
                done = stop;
                break;
            default:
                *err = RG_BI_UNSUPPORTED;
                return 0;
            }
        } else if (hi == 2 || hi == 3) {                /* formats 6 and 11 */
            unsigned idx = hi == 2 ? 4 : 7;

            m.add |= lo << 17;
            in[idx] = m;
            consts[0] |= (bf(w[2], 19, 32) | (uint64_t)w[3] << 13) << 19;
            n_i = idx + 1;
            done = stop;
        } else if (hi == 4) {                           /* format 2 */
            unsigned idx = stop ? 4 : 1;

            m.add |= lo << 17;
            in[idx] = m;
            in[idx + 1].fma |= bf(w[3], 22, 32);
            in[idx + 1].regs = bf(w[2], 19, 32) | bf(w[3], 0, 22) << 13;
        } else if (hi == 1 || hi == 5) {                /* format 0: the header */
            if (hi == 1) {
                n_i = 1;
                done = stop;
            }
            header = bf(w[2], 19, 32) | (uint64_t)w[3] << 13;
            m.add |= lo << 17;
            in[0] = m;
        } else {                                        /* format 12: two constants */
            unsigned pos = tag & 0xf, ci;

            if (pos == 15 || const_pos[pos][1] != n_i) {
                *err = RG_BI_UNSUPPORTED;
                return 0;
            }
            ci = const_pos[pos][0];
            consts[ci] = const0;
            consts[ci + 1] = const1;
            /* M1 = (A1 - B1) mod 16 */
            rg_bi_const_mod((16 + bf(w[2], 0, 4) - bf(w[3], 28, 32)) & 0xf, &const_mod[ci], &const_mod[ci + 1]);
            done = stop;
        }
        if (done) {
            break;
        }
    }

    /*
     * struct bifrost_header. Bits 5-10 (flush to zero, infinity and NaN
     * suppression, float exception mode) change arithmetic and must be 0,
     * the value Mesa uses for GL; bits 11-13 flow control (0 = the shader
     * ends here; the other values tell the hardware how the threads of a
     * warp reconverge, which a model running one thread at a time does not
     * need: control goes where JUMP/BRANCHZ send it, else to the next clause); bits 18-23 first staging register.
     */
    if (extract64(header, 5, 6)) {
        *err = RG_BI_UNSUPPORTED;
        return 0;
    }
    *end = c->end = extract64(header, 11, 3) == 0;
    c->td = extract64(header, 15, 1);
    c->sr = extract64(header, 18, 6);
    c->ntuples = n_i;

    for (k = 0; k < n_i; k++) {
        RgBiTuple *tp = &c->t[k];
        uint64_t regs = in[k].regs, next = in[(k + 1) % n_i].regs;
        unsigned ctrl = rg_bi_regs_ctrl(next, k + 1 == n_i);
        unsigned slot2 = rg_bi_ctrl[ctrl][0], slot3 = rg_bi_ctrl[ctrl][1], fau = REGS_FAU(regs);
        bool slot3_fma = rg_bi_ctrl[ctrl][2];

        tp->fma = in[k].fma;
        tp->add = in[k].add;
        tp->regs = regs;
        /* get_reg0(), get_reg1() */
        if (REGS_CTRL(regs) == 0) {
            tp->port[0] = REGS_REG0(regs) | (REGS_REG1(regs) & 1) << 5;
        } else {
            tp->port[0] = REGS_REG0(regs) <= REGS_REG1(regs) ? REGS_REG0(regs) : 63 - REGS_REG0(regs);
        }
        tp->port[1] = REGS_REG0(regs) <= REGS_REG1(regs) ? REGS_REG1(regs) : 63 - REGS_REG1(regs);
        tp->port[2] = REGS_REG2(regs);

        /* bi_disasm_dest_fma(), bi_disasm_dest_add(): where this tuple's results go */
        tp->dst_fma = tp->dst_add = -1;
        if (slot2 == 0xff || slot2 == SLOT_WRITE_LO || slot2 == SLOT_WRITE_HI ||
            slot3 == SLOT_WRITE_LO || slot3 == SLOT_WRITE_HI) {
            /* reserved control value, or a write to a 16-bit half */
            why->bad_add = false;
            why->bad_bits = 0x800000 | ctrl;
            *err = RG_BI_UNKNOWN;
            return 0;
        }
        if (slot2 == SLOT_WRITE) {
            tp->dst_fma = REGS_REG2(next);
        } else if (slot3 == SLOT_WRITE && slot3_fma) {
            tp->dst_fma = REGS_REG3(next);
        }
        if (slot3 == SLOT_WRITE && !slot3_fma) {
            tp->dst_add = REGS_REG3(next);
        }

        /* dump_fau_src() */
        if (fau & 0x80) {
            tp->fau_kind = FAU_UNIFORM;
            tp->fau_index = fau & 0x7f;
        } else if (fau >= 0x20) {
            static const uint8_t map[8] = { 0, 0, 4, 5, 0, 1, 2, 3 };
            unsigned ci = map[fau >> 4];
            uint64_t v = consts[ci] | (fau & 0xf);

            tp->fau_kind = const_mod[ci] == MOD_NONE ? FAU_CONST : const_mod[ci] == MOD_PC_HI ? FAU_PC_HI : FAU_BAD;
            tp->fau_lo = v;
            tp->fau_hi = v >> 32;
        } else if (fau == 0) {
            tp->fau_kind = FAU_CONST;
            tp->fau_lo = tp->fau_hi = 0;
        } else if (fau >= 8 && fau < 16) {
            tp->fau_kind = FAU_BLEND;
            tp->fau_index = fau - 8;
        } else if (fau == 5) {
            /*
             * "atest_datum": the hidden third source of ATEST. The model's
             * ATEST does not read it (see the fragment stage), so it is a
             * plain zero.
             */
            tp->fau_kind = FAU_CONST;
            tp->fau_lo = tp->fau_hi = 0;
        } else {
            tp->fau_kind = FAU_BAD;     /* lane/warp/core id, framebuffer size, sample positions */
        }

        if (!rg_bi_decode_fma(tp)) {
            why->bad_add = false;
            why->bad_bits = tp->fma;
            *err = RG_BI_UNKNOWN;
            return 0;
        }
        if (!rg_bi_decode_add(tp)) {
            why->bad_add = true;
            why->bad_bits = tp->add;
            *err = RG_BI_UNKNOWN;
            return 0;
        }
        /*
         * JUMP and BRANCHZ: the target (source at bits 6-8) must be the high
         * word of a clause-relative constant: a signed 28-bit distance in
         * bytes from this clause's start (dump_pc_imm(), bi_layout.c
         * bi_block_offset()). A jump through a register (the return from a
         * blend shader) is not modelled.
         */
        if (tp->aop == A_JUMP || tp->aop == A_BRANCHZ_I16) {
            int32_t dist = sextract32(tp->fau_hi, 0, 28);

            if (tp->fau_kind != FAU_PC_HI || extract32(tp->add, 6, 3) != 5 || (dist & 15) || k + 1 != n_i) {
                why->bad_add = true;
                why->bad_bits = tp->add;
                *err = RG_BI_UNKNOWN;
                return 0;
            }
            tp->target = dist / 16;
            tp->fau_kind = FAU_CONST;   /* the low word is an ordinary constant */
            tp->fau_hi = 0;
        } else if (tp->fau_kind == FAU_PC_HI) {
            tp->fau_kind = FAU_BAD;
        }
        /* an instruction that reads the FAU port of a kind the model lacks */
        if (tp->fau_kind == FAU_BAD) {
            bool reads = false;
            unsigned j;

            for (j = 0; j < 3; j++) {
                if (tp->fop != F_NOP && (j < 2 || tp->fop == F_FMA) && (extract32(tp->fma, 3 * j, 3) & 6) == 4) {
                    reads = true;
                }
                if (tp->aop != A_NOP && (extract32(tp->add, 3 * j, 3) & 6) == 4) {
                    reads = true;       /* conservative: fields that are not sources may match too */
                }
            }
            if (reads) {
                why->bad_add = false;
                why->bad_bits = 0x900000 | fau;
                *err = RG_BI_UNKNOWN;
                return 0;
            }
            tp->fau_kind = FAU_CONST;
            tp->fau_lo = tp->fau_hi = 0;
        }
    }
    return i + 1;
}

RgBiShader *rg_bi_shader_load(RgGpuRender *r, unsigned as, uint64_t va, int *err, RgBiThread *why)
{
    RgBiShader *sh = g_malloc0(sizeof(*sh) + RG_BI_MAX_CLAUSES * sizeof(RgBiClause));
    bool end = false;
    unsigned qoff = 0, i, j;

    *err = RG_BI_OK;
    while (!end) {
        unsigned n;

        if (sh->n == RG_BI_MAX_CLAUSES) {
            *err = RG_BI_UNSUPPORTED;
            break;
        }
        sh->c[sh->n].qoff = qoff;
        n = rg_bi_unpack_clause(r, as, va, &sh->c[sh->n], &end, err, why);
        if (!n) {
            break;
        }
        va += 16 * n;
        qoff += n;
        sh->n++;
    }
    /* branch distances become clause indices; a target that is not the start of a clause is refused */
    for (i = 0; *err == RG_BI_OK && i < sh->n; i++) {
        RgBiTuple *tp = &sh->c[i].t[sh->c[i].ntuples - 1];

        if (tp->aop == A_JUMP || tp->aop == A_BRANCHZ_I16) {
            for (j = 0; j < sh->n; j++) {
                if ((int64_t)sh->c[j].qoff == (int64_t)sh->c[i].qoff + tp->target) {
                    break;
                }
            }
            if (j == sh->n) {
                *err = RG_BI_UNSUPPORTED;
            }
            tp->target = j;
        }
    }
    if (*err != RG_BI_OK) {
        g_free(sh);
        return NULL;
    }
    return g_realloc(sh, sizeof(*sh) + sh->n * sizeof(RgBiClause));
}

void rg_bi_shader_free(RgBiShader *sh)
{
    g_free(sh);
}

/* ---- execution ---- */

/* ISA.xml "clamp": none, clamp_0_inf, clamp_m1_1, clamp_0_1. inferred: a NaN becomes the lower bound */
static inline float rg_bi_clamp(float x, unsigned mode)
{
    switch (mode) {
    case 1:
        return fmaxf(x, 0.0f);
    case 2:
        return fminf(fmaxf(x, -1.0f), 1.0f);
    case 3:
        return fminf(fmaxf(x, 0.0f), 1.0f);
    default:
        return x;
    }
}

static inline float rg_bi_absneg(uint32_t v, bool abs, bool neg)
{
    if (abs) {
        v &= 0x7fffffff;
    }
    if (neg) {
        v ^= 0x80000000;
    }
    return u2f(v);
}

/*
 * V2F32_TO_V2F16 (same fields in both units): two f32 sources become the two
 * 16-bit halves of one register, source 0 in the low half (bi_emit_collect
 * builds vectors from it with component 0 first). abs of both bit 6, neg of
 * both bit 7, clamp bits 8-9; rounding "none" = to nearest even.
 */
static inline uint32_t rg_bi_v2f16(uint32_t b, const uint32_t *v)
{
    float x = rg_bi_clamp(rg_bi_absneg(v[b & 7], b & BIT(6), b & BIT(7)), extract32(b, 8, 2));
    float y = rg_bi_clamp(rg_bi_absneg(v[(b >> 3) & 7], b & BIT(6), b & BIT(7)), extract32(b, 8, 2));

    return rg_float_to_half(x) | (uint32_t)rg_float_to_half(y) << 16;
}

/* MKVEC.v2i16 (both units): halves "lane0" (bit 6) of source 0 and "lane1" (bit 7) of source 1, low half first */
static inline uint32_t rg_bi_mkvec(uint32_t b, const uint32_t *v)
{
    uint32_t lo = v[b & 7] >> ((b & BIT(6)) ? 16 : 0), hi = v[(b >> 3) & 7] >> ((b & BIT(7)) ? 16 : 0);

    return (lo & 0xffff) | hi << 16;
}

/* ISA.xml "widen": 1 none (the f32 as it is), 2 "h0" and 3 "h1": the low or high f16 half, widened */
static inline uint32_t rg_bi_widen(uint32_t v, unsigned mode)
{
    return mode == 1 ? v : f2u(rg_half_to_float(mode == 2 ? v : v >> 16));
}

int rg_bi_run(const RgBiShader *sh, RgBiThread *t)
{
    unsigned ci = 0, k, steps = 0;
    int e;

    t->discarded = false;
    while (ci < sh->n) {
        const RgBiClause *c = &sh->c[ci];
        uint32_t t0 = 0, t1 = 0;
        unsigned next = ci + 1;

        /* inferred limit: a shader that runs this many clauses is taken to be looping without end */
        if (++steps > RG_BI_MAX_STEPS) {
            return RG_BI_UNSUPPORTED;
        }
        if (t->discarded && c->td) {
            break;
        }

        for (k = 0; k < c->ntuples; k++) {
            const RgBiTuple *tp = &c->t[k];
            uint32_t v[8], f = 0, a = 0, b;

            /* dump_src(): 0-2 register ports, 3 zero (FMA) or this tuple's FMA result (ADD),
             * 4/5 FAU low/high word, 6/7 the previous tuple's FMA/ADD result */
            v[0] = t->r[tp->port[0]];
            v[1] = t->r[tp->port[1]];
            v[2] = t->r[tp->port[2]];
            v[3] = 0;
            switch (tp->fau_kind) {
            case FAU_UNIFORM:
                if (tp->fau_index < t->nfau) {
                    v[4] = t->fau[tp->fau_index];
                    v[5] = t->fau[tp->fau_index] >> 32;
                } else {
                    v[4] = v[5] = 0;    /* beyond the descriptor's uniform count */
                }
                break;
            case FAU_BLEND:
                v[4] = t->blend_desc[tp->fau_index];
                v[5] = t->blend_desc[tp->fau_index] >> 32;
                break;
            default:
                v[4] = tp->fau_lo;
                v[5] = tp->fau_hi;
                break;
            }
            v[6] = t0;
            v[7] = t1;

            b = tp->fma;
            switch (tp->fop) {
            case F_NOP:
                break;
            case F_MOV:
                f = v[b & 7];
                t->insns++;
                break;
            case F_FMA: {
                /*
                 * FMA.f32: sources at bits 0, 3, 6; abs0 bit 12, abs1 bit 19,
                 * product negated bit 17, neg2 bit 18, abs2 bit 20, clamp
                 * bits 15-16. bifrost_compile.c emits it for a * b + c.
                 */
                float x = rg_bi_absneg(v[b & 7], b & BIT(12), b & BIT(17));
                float y = rg_bi_absneg(v[(b >> 3) & 7], b & BIT(19), false);
                float z = rg_bi_absneg(v[(b >> 6) & 7], b & BIT(20), b & BIT(18));

                f = f2u(rg_bi_clamp(fmaf(x, y, z), extract32(b, 15, 2)));
                t->insns++;
                break;
            }
            case F_FADD: {
                /* FADD.f32 (FMA unit): abs1 bit 6, neg0 bit 7, neg1 bit 8, abs0 bit 12, clamp 15-16 */
                float x = rg_bi_absneg(v[b & 7], b & BIT(12), b & BIT(7));
                float y = rg_bi_absneg(v[(b >> 3) & 7], b & BIT(6), b & BIT(8));

                f = f2u(rg_bi_clamp(x + y, extract32(b, 15, 2)));
                t->insns++;
                break;
            }
            case F_V2F16:
                f = rg_bi_v2f16(b, v);
                t->insns++;
                break;
            case F_FCMP: {
                /*
                 * FCMP.f32: abs1 bit 6, neg0 bit 7, neg1 bit 8, abs0 bit 12,
                 * cmpf bits 13-15 (eq, gt, ge, ne, lt, le, gtlt), result
                 * bits 16-17: integer 1, float 1.0 or an all-ones mask.
                 * inferred: IEEE comparisons, so "ne" is true for a NaN and
                 * "gtlt" is not.
                 */
                float x = rg_bi_absneg(v[b & 7], b & BIT(12), b & BIT(7));
                float y = rg_bi_absneg(v[(b >> 3) & 7], b & BIT(6), b & BIT(8));
                bool res;

                switch (extract32(b, 13, 3)) {
                case 0:
                    res = x == y;
                    break;
                case 1:
                    res = x > y;
                    break;
                case 2:
                    res = x >= y;
                    break;
                case 3:
                    res = x != y;
                    break;
                case 4:
                    res = x < y;
                    break;
                case 5:
                    res = x <= y;
                    break;
                default:
                    res = x < y || x > y;
                    break;
                }
                f = !res ? 0 : extract32(b, 16, 2) == 0 ? 1 : extract32(b, 16, 2) == 1 ? f2u(1.0f) : 0xffffffff;
                t->insns++;
                break;
            }
            case F_LSHIFT_OR: {
                /*
                 * LSHIFT_OR.i32: (source 0 << amount) | source 1; the amount
                 * is byte "lane2" (bits 9-10) of source 2; bit 14 CLEAR
                 * inverts source 1 (ISA.xml lists "not" first), bit 15
                 * inverts the result. inferred: the amount is taken modulo 32.
                 */
                uint32_t sh_amt = (v[(b >> 6) & 7] >> (8 * extract32(b, 9, 2))) & 31;
                uint32_t y = v[(b >> 3) & 7];

                f = (v[b & 7] << sh_amt) | ((b & BIT(14)) ? y : ~y);
                if (b & BIT(15)) {
                    f = ~f;
                }
                t->insns++;
                break;
            }
            case F_F16_TO_F32:
                /* F16_TO_F32: bit 3 picks the half */
                f = f2u(rg_half_to_float(v[b & 7] >> ((b & BIT(3)) ? 16 : 0)));
                t->insns++;
                break;
            case F_MKVEC:
                f = rg_bi_mkvec(b, v);
                t->insns++;
                break;
            default:
                g_assert_not_reached();
            }

            v[3] = f;
            b = tp->add;
            if (tp->aop != A_NOP) {
                t->insns++;
            }
            switch (tp->aop) {
            case A_NOP:
                break;
            case A_MOV:
                a = v[b & 7];
                break;
            case A_FADD: {
                /* FADD.f32 (ADD unit): abs1 bit 6, neg0 bit 7, neg1 bit 8, clamp 11-12, abs0 bit 15 */
                float x = rg_bi_absneg(v[b & 7], b & BIT(15), b & BIT(7));
                float y = rg_bi_absneg(v[(b >> 3) & 7], b & BIT(6), b & BIT(8));

                a = f2u(rg_bi_clamp(x + y, extract32(b, 11, 2)));
                break;
            }
            case A_FMAX:
            case A_FMIN: {
                /*
                 * FMAX.f32/FMIN.f32, same fields as FADD; "sem" 0 =
                 * nan_suppress: a NaN operand loses, which is what C's
                 * fmaxf()/fminf() do.
                 */
                float x = rg_bi_absneg(v[b & 7], b & BIT(15), b & BIT(7));
                float y = rg_bi_absneg(v[(b >> 3) & 7], b & BIT(6), b & BIT(8));

                a = f2u(rg_bi_clamp(tp->aop == A_FMAX ? fmaxf(x, y) : fminf(x, y), extract32(b, 11, 2)));
                break;
            }
            case A_FRCP:
                /* FRCP.f32: neg0 bit 3, abs0 bit 4. inferred: exact 1/x (hardware: table-based) */
                a = f2u(1.0f / rg_bi_absneg(v[b & 7], b & BIT(4), b & BIT(3)));
                break;
            case A_FRSQ:
                /* FRSQ.f32, same fields. inferred: exact 1/sqrt(x) */
                a = f2u(1.0f / sqrtf(rg_bi_absneg(v[b & 7], b & BIT(4), b & BIT(3))));
                break;
            case A_LD_ATTR_IMM: {
                /*
                 * LD_ATTR_IMM: vertex id, instance id, attribute_index bits
                 * 6-9, vecsize bits 11-12, register format bits 13-15 (the
                 * "auto" encoding 0xc4000 has none); result in the staging
                 * registers.
                 */
                unsigned regfmt = (b & 0xfe400) == 0xc4000 ? RG_BI_AUTO : extract32(b, 13, 3);
                unsigned n = extract32(b, 11, 2) + 1;

                if (c->sr + n > 64) {
                    return RG_BI_UNSUPPORTED;
                }
                if (!t->ld_attr) {
                    return RG_BI_UNSUPPORTED;      /* a message this stage does not have */
                }
                e = t->ld_attr(t, extract32(b, 6, 4), v[b & 7], v[(b >> 3) & 7], regfmt, n, &t->r[c->sr]);
                if (e) {
                    return e;
                }
                break;
            }
            case A_LEA_ATTR_IMM: {
                /* LEA_ATTR_IMM: same sources and index; register format bits 11-13 or "auto" (0xc8000) */
                unsigned regfmt = (b & 0xffc00) == 0xc8000 ? RG_BI_AUTO : extract32(b, 11, 3);

                if (c->sr + 3 > 64) {
                    return RG_BI_UNSUPPORTED;
                }
                if (!t->lea_attr) {
                    return RG_BI_UNSUPPORTED;      /* a message this stage does not have */
                }
                e = t->lea_attr(t, extract32(b, 6, 4), v[b & 7], v[(b >> 3) & 7], regfmt, &t->r[c->sr]);
                if (e) {
                    return e;
                }
                break;
            }
            case A_ST_CVT: {
                /* ST_CVT: address low, high, conversion descriptor; vecsize bits 9-10; data = staging */
                unsigned n = extract32(b, 9, 2) + 1;

                if (c->sr + n > 64) {
                    return RG_BI_UNSUPPORTED;
                }
                if (!t->st_cvt) {
                    return RG_BI_UNSUPPORTED;      /* a message this stage does not have */
                }
                e = t->st_cvt(t, v[b & 7] | (uint64_t)v[(b >> 3) & 7] << 32, v[(b >> 6) & 7], n, &t->r[c->sr]);
                if (e) {
                    return e;
                }
                break;
            }
            case A_LD_VAR_IMM: {
                /* LD_VAR_IMM: varying index bits 3-7, vecsize bits 8-9; bit 19: f16 registers, else f32 */
                unsigned n = extract32(b, 8, 2) + 1;

                if (c->sr + n > 64) {
                    return RG_BI_UNSUPPORTED;
                }
                if (!t->ld_var) {
                    return RG_BI_UNSUPPORTED;      /* a message this stage does not have */
                }
                e = t->ld_var(t, extract32(b, 3, 5), (b & BIT(19)) ? RG_BI_F16 : RG_BI_F32, n, &t->r[c->sr]);
                if (e) {
                    return e;
                }
                break;
            }
            case A_ATEST:
                /*
                 * ATEST: coverage, alpha (and the hidden datum). The new
                 * coverage is the instruction's ordinary result: the shaders
                 * seen route it to r60 through the register word, and name
                 * r60 as the clause's staging register as well.
                 */
                if (!t->atest) {
                    return RG_BI_UNSUPPORTED;      /* a message this stage does not have */
                }
                e = t->atest(t, v[b & 7], rg_bi_widen(v[(b >> 3) & 7], extract32(b, 6, 2)), &a);
                if (e) {
                    return e;
                }
                break;
            case A_V2F16:
                a = rg_bi_v2f16(b, v);
                break;
            case A_F16_TO_F32:
                a = f2u(rg_half_to_float(v[b & 7] >> ((b & BIT(3)) ? 16 : 0)));
                break;
            case A_MKVEC:
                a = rg_bi_mkvec(b, v);
                break;
            case A_VAR_TEX: {
                /*
                 * VAR_TEX: sample texture (bits 3-4) at varying (bits 0-2);
                 * bit 9: level 0 instead of a computed level; bit 8: f16
                 * result in two staging registers, else f32 in four. Bit 7
                 * ("skip": helper threads need no result) changes nothing
                 * for single threads.
                 */
                bool f16 = b & BIT(8);

                if (c->sr + (f16 ? 2 : 4) > 64) {
                    return RG_BI_UNSUPPORTED;
                }
                if (!t->var_tex) {
                    return RG_BI_UNSUPPORTED;      /* a message this stage does not have */
                }
                e = t->var_tex(t, extract32(b, 0, 3), extract32(b, 3, 2), b & BIT(9), f16 ? RG_BI_F16 : RG_BI_F32,
                               &t->r[c->sr]);
                if (e) {
                    return e;
                }
                break;
            }
            case A_DISCARD: {
                /*
                 * DISCARD.f32: flags the thread when source 0 "cmpf" source 1
                 * holds; bits 6-7: eq, ne, lt, le; bits 8-10: which f16
                 * halves the operands are (4 = both plain f32).
                 * bifrost_compile.c bifrost_preprocess_nir(): the flagged
                 * thread ends at the next clause whose header has
                 * "terminate_discarded_threads" (see the top of the loop).
                 */
                static const uint8_t wide[5][2] = { { 2, 2 }, { 3, 2 }, { 2, 3 }, { 3, 3 }, { 1, 1 } };
                float x = u2f(rg_bi_widen(v[b & 7], wide[extract32(b, 8, 3)][0]));
                float y = u2f(rg_bi_widen(v[(b >> 3) & 7], wide[extract32(b, 8, 3)][1]));
                unsigned cmp = extract32(b, 6, 2);

                if (cmp == 0 ? x == y : cmp == 1 ? x != y : cmp == 2 ? x < y : x <= y) {
                    t->discarded = true;
                }
                break;
            }
            case A_JUMP:
                next = tp->target;
                break;
            case A_BRANCHZ_I16: {
                /*
                 * BRANCHZ.i16: taken when a 16-bit half of source 0 (bits
                 * 4-5: 1 the high half, 2 the low half) is zero (bit 3 set,
                 * "eq") or is not zero (bit 3 clear, "ne").
                 * bifrost_compile.c emit_if() branches to the else block
                 * with "eq" on the condition.
                 */
                uint16_t half = v[b & 7] >> (extract32(b, 4, 2) == 1 ? 16 : 0);

                if ((half == 0) == !!(b & BIT(3))) {
                    next = tp->target;
                }
                break;
            }
            case A_BLEND:
                /*
                 * BLEND: coverage, blend descriptor low and high word; the
                 * colour is in four staging registers (bi_emit_blend_op()).
                 * Its result register (r48, the return address for a blend
                 * shader) receives 0: no blend shader runs here.
                 */
                if (c->sr + 4 > 64) {
                    return RG_BI_UNSUPPORTED;
                }
                if (t->discarded) {
                    break;              /* inferred: a discarded thread that gets this far writes nothing */
                }
                if (!t->blend) {
                    return RG_BI_UNSUPPORTED;      /* a message this stage does not have */
                }
                e = t->blend(t, v[b & 7], v[(b >> 3) & 7] | (uint64_t)v[(b >> 6) & 7] << 32, &t->r[c->sr]);
                if (e) {
                    return e;
                }
                break;
            default:
                g_assert_not_reached();
            }

            if (tp->dst_fma >= 0) {
                t->r[tp->dst_fma] = f;
            }
            if (tp->dst_add >= 0) {
                t->r[tp->dst_add] = a;
            }
            t0 = f;
            t1 = a;
        }
        if (c->end) {
            break;
        }
        ci = next;
    }
    return RG_BI_OK;
}
