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
 * JUMP, BRANCHZ.i16, DISCARD.f32 (and others added since, each named at its
 * decode below, e.g. FMAX.v2f16, FSIN_TABLE.u6, FCOS_TABLE.u6 for RetroArch's
 * shader presets) and the messages LD_ATTR_IMM, LEA_ATTR_IMM,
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

enum { F_NOP, F_FMA, F_FADD, F_MOV, F_V2F16, F_FCMP, F_LSHIFT_OR, F_F16_TO_F32, F_MKVEC, F_FROUND, F_FROUND_V2F16,
       F_FMA_V2F16, F_FADD_V2F16, F_FCMP_V2F16, F_CSEL, F_LSHIFT_OR_V2I16, F_LSHIFT_XOR, F_RSHIFT_OR, F_FMA_RSCALE,
       F_FADD_LSCALE, F_FREXPE, F_IMUL };
enum { A_NOP, A_MOV, A_FADD, A_FMAX, A_FMIN, A_FRCP, A_FRSQ, A_ATEST, A_BLEND, A_LD_ATTR_IMM, A_LEA_ATTR_IMM,
       A_ST_CVT, A_LD_VAR_IMM, A_V2F16, A_F16_TO_F32, A_MKVEC, A_VAR_TEX, A_JUMP, A_BRANCHZ_I16, A_DISCARD,
       A_FROUND, A_FROUND_V2F16, A_U16_TO_F32, A_LD_VAR_SPECIAL, A_FADD_V2F16, A_FMIN_V2F16, A_FCMP_F32,
       A_FCMP_V2F16, A_ICMP, A_MUX, A_MUX_V2I16, A_SWZ, A_F32_TO_S32, A_S32_TO_F32, A_U32_TO_F32, A_TEXS_2D,
       A_CLPER_OLD, A_FRCP_F16, A_FLOGD, A_FEXP, A_LD_VAR_FLAT, A_ISUB, A_IABS, A_FREXPE, A_TEXC,
       A_FMAX_V2F16, A_FSIN_TABLE, A_FCOS_TABLE };

enum { FAU_CONST, FAU_UNIFORM, FAU_BLEND, FAU_PC_HI, FAU_BAD };
/*
 * Source fields each instruction reads (ISA.xml "src" start bits: 0, 3, 6,
 * 9 in that order; BRANCHZ reads bits 0 and 6, JUMP bit 6), so that a
 * constant of a kind the model lacks is only refused where it is read.
 */
static const uint8_t rg_bi_fma_srcs[] = {
    [F_NOP] = 0, [F_FMA] = 3, [F_FADD] = 2, [F_MOV] = 1, [F_V2F16] = 2, [F_FCMP] = 2, [F_LSHIFT_OR] = 3,
    [F_F16_TO_F32] = 1, [F_MKVEC] = 2, [F_FROUND] = 1, [F_FROUND_V2F16] = 1, [F_FMA_V2F16] = 3,
    [F_FADD_V2F16] = 2, [F_FCMP_V2F16] = 2, [F_CSEL] = 4, [F_LSHIFT_OR_V2I16] = 3, [F_LSHIFT_XOR] = 3,
    [F_RSHIFT_OR] = 3, [F_FMA_RSCALE] = 4, [F_FADD_LSCALE] = 2, [F_FREXPE] = 1, [F_IMUL] = 2,
};
static const uint8_t rg_bi_add_srcs[] = {
    [A_NOP] = 0, [A_MOV] = 1, [A_FADD] = 2, [A_FMAX] = 2, [A_FMIN] = 2, [A_FRCP] = 1, [A_FRSQ] = 1, [A_ATEST] = 2,
    [A_BLEND] = 3, [A_LD_ATTR_IMM] = 2, [A_LEA_ATTR_IMM] = 2, [A_ST_CVT] = 3, [A_LD_VAR_IMM] = 1, [A_V2F16] = 2,
    [A_F16_TO_F32] = 1, [A_MKVEC] = 2, [A_VAR_TEX] = 0, [A_JUMP] = 3, [A_BRANCHZ_I16] = 3, [A_DISCARD] = 2,
    [A_FROUND] = 1, [A_FROUND_V2F16] = 1, [A_U16_TO_F32] = 1, [A_LD_VAR_SPECIAL] = 1, [A_FADD_V2F16] = 2,
    [A_FMIN_V2F16] = 2, [A_FCMP_F32] = 2, [A_FCMP_V2F16] = 2, [A_ICMP] = 2, [A_MUX] = 3, [A_MUX_V2I16] = 3,
    [A_SWZ] = 1, [A_F32_TO_S32] = 1, [A_S32_TO_F32] = 1, [A_U32_TO_F32] = 1, [A_TEXS_2D] = 2, [A_CLPER_OLD] = 2,
    [A_FRCP_F16] = 1, [A_FLOGD] = 1, [A_FEXP] = 2, [A_LD_VAR_FLAT] = 0, [A_ISUB] = 2, [A_IABS] = 1, [A_FREXPE] = 1,
    [A_TEXC] = 3, [A_FMAX_V2F16] = 2, [A_FSIN_TABLE] = 1, [A_FCOS_TABLE] = 1,
};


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

/* does the tuple read source selector "sel" (4: FAU low word, 5: high word; "mask" 6 matches both) */
static bool rg_bi_reads(const RgBiTuple *tp, unsigned sel, unsigned mask)
{
    unsigned j;

    for (j = 0; j < rg_bi_fma_srcs[tp->fop]; j++) {
        if ((extract32(tp->fma, 3 * j, 3) & mask) == sel) {
            return true;
        }
    }
    for (j = 0; j < rg_bi_add_srcs[tp->aop]; j++) {
        if ((extract32(tp->add, 3 * j, 3) & mask) == sel) {
            return true;
        }
    }
    return false;
}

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
    } else if ((b & 0x7f3800) == 0x313000) {            /* LSHIFT_OR.i32 */
        tp->fop = F_LSHIFT_OR;
    } else if ((b & 0x7ffff0) == 0x700d10) {            /* F16_TO_F32 */
        tp->fop = F_F16_TO_F32;
    } else if ((b & 0x7fff00) == 0x70f000) {            /* MKVEC.v2i16 */
        tp->fop = F_MKVEC;
    } else if ((b & 0x7ff860) == 0x70c020 || (b & 0x7ffe60) == 0x707620) {     /* FROUND.f32 */
        if (extract32(b, 3, 2) == 0) {                  /* "widen0": reserved value */
            return false;
        }
        tp->fop = F_FROUND;
    } else if ((b & 0x7ff860) == 0x70c000 || (b & 0x7ffe60) == 0x707600) {     /* FROUND.v2f16 */
        tp->fop = F_FROUND_V2F16;
    } else if ((b & 0x600000) == 0x400000) {            /* FMA.v2f16 */
        if (extract32(b, 13, 2)) {                      /* explicit rounding mode */
            return false;
        }
        tp->fop = F_FMA_V2F16;
    } else if ((b & 0x7e0000) == 0x6c0000) {            /* FADD.v2f16 */
        if (extract32(b, 13, 2)) {
            return false;
        }
        tp->fop = F_FADD_V2F16;
    } else if ((b & 0x7c0000) == 0x640000) {            /* FCMP.v2f16 */
        if (extract32(b, 13, 3) == 7 || extract32(b, 16, 2) == 3) {    /* "total" ordering, reserved type */
            return false;
        }
        tp->fop = F_FCMP_V2F16;
    } else if ((b & 0x7f8000) == 0x2e0000 || (b & 0x7f8000) == 0x6e0000) {     /* CSEL.i32, CSEL.v2i16 */
        if (extract32(b, 12, 3) != 3 && (b & 0x7fe000) != 0x2e4000) {   /* only "eq" and CSEL.s32 */
            return false;
        }
        tp->fop = F_CSEL;
    } else if ((b & 0x7f3800) == 0x312800 || ((b & 0x7f3800) == 0x313800 && extract32(b, 9, 2))) {   /* LSHIFT_OR.v2i16 */
        tp->fop = F_LSHIFT_OR_V2I16;                    /* both "lanes2" encodings; bits 9-10 = 0: v4i8 */
    } else if ((b & 0x7fd800) == 0x325000) {            /* LSHIFT_XOR.i32 */
        tp->fop = F_LSHIFT_XOR;
    } else if ((b & 0x7f3800) == 0x303000) {            /* RSHIFT_OR.i32 */
        tp->fop = F_RSHIFT_OR;
    } else if ((b & 0x7c0000) == 0x280000) {            /* FMA_RSCALE.f32 */
        if (extract32(b, 12, 3) >= 5) {                 /* "special" n with rtz, scale16, left: not modelled */
            return false;
        }
        tp->fop = F_FMA_RSCALE;
    } else if ((b & 0x7ffc00) == 0x70f400) {            /* FADD_LSCALE.f32 */
        tp->fop = F_FADD_LSCALE;
    } else if ((b & 0x7ffea0) == 0x701c20 || (b & 0x7fffe0) == 0x701e20) {     /* FREXPE.f32 */
        if (extract32(b, 3, 2) == 0 || ((b & 0x7ffea0) == 0x701c20 && (b & BIT(8)))) {  /* reserved, sqrt */
            return false;
        }
        tp->fop = F_FREXPE;
    } else if ((b & 0x7fffc0) == 0x73c0c0) {            /* IMUL.i32 */
        tp->fop = F_IMUL;
    } else if ((b & 0x7c0000) == 0x240000) {            /* FCMP.f32 */
        /* bits 9-11: 16-bit operand widening; "total" ordering and a reserved result type: not modelled */
        if (extract32(b, 9, 3) || extract32(b, 13, 3) == 7 || extract32(b, 16, 2) == 3) {
            return false;
        }
        tp->fop = F_FCMP;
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
    } else if ((b & 0xfffa0) == 0x66100) {              /* FRSQ.f32 */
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
    } else if ((b & 0x7f800) == 0x53800 || (b & 0xffc00) == 0xcf800) {  /* LD_VAR_FLAT_IMM (typed, auto) */
        /* "function" bits 0-2: only 3 ("none"); typed: bit 10 set = integer register formats, not modelled */
        if (extract32(b, 0, 3) != 3 || ((b & 0x7f800) == 0x53800 && (b & BIT(10)))) {
            return false;
        }
        tp->aop = A_LD_VAR_FLAT;
    } else if ((b & 0x7c3e0) == 0x500a0) {              /* LD_VAR_SPECIAL, typed f32/f16 */
        unsigned mode = extract32(b, 10, 4);

        /* varying name bits 3-4: 2 frag_w, 3 frag_z (point coordinates, 0, are not modelled); sample/update as below */
        if (extract32(b, 3, 2) < 2 || (mode != 0 && mode != 8 && mode != 10)) {
            return false;
        }
        tp->aop = A_LD_VAR_SPECIAL;
    } else if ((b & 0xff860) == 0x3e820) {              /* FROUND.f32 */
        if (extract32(b, 3, 2) == 0) {
            return false;
        }
        tp->aop = A_FROUND;
    } else if ((b & 0xff860) == 0x3e800) {              /* FROUND.v2f16 */
        tp->aop = A_FROUND_V2F16;
    } else if ((b & 0xfffe8) == 0x3cce8) {              /* U16_TO_F32 */
        tp->aop = A_U16_TO_F32;
    } else if ((b & 0xf8000) == 0x90000) {              /* FMIN.v2f16 */
        if (extract32(b, 13, 2) > 1) {                  /* "sem" c and inverse_c: not modelled */
            return false;
        }
        tp->aop = A_FMIN_V2F16;
    } else if ((b & 0xf8000) == 0x80000) {              /* FMAX.v2f16: the fields of FMIN.v2f16 */
        if (extract32(b, 13, 2) > 1) {
            return false;
        }
        tp->aop = A_FMAX_V2F16;
    } else if ((b & 0xfffe8) == 0x67a80 || (b & 0xfffe8) == 0x67a88) {  /* FSIN_TABLE.u6, FCOS_TABLE.u6 */
        if (b & BIT(4)) {                               /* "offset": Mesa 25.2.8 never sets it */
            return false;
        }
        tp->aop = (b & BIT(3)) ? A_FCOS_TABLE : A_FSIN_TABLE;
    } else if ((b & 0xffb80) == 0x7b300 || (b & 0xffb80) == 0x7b200 || (b & 0xffb80) == 0x7b280) {
        /* ICMP.i32, ICMP.s32, ICMP.u32 */
        tp->aop = A_ICMP;
    } else if ((b & 0xff800) == 0x74000) {              /* MUX.i32 */
        tp->aop = A_MUX;
    } else if ((b & 0xfc000) == 0x70000) {              /* MUX.v2i16 */
        tp->aop = A_MUX_V2I16;
    } else if ((b & 0xfffc8) == 0x3d948) {              /* SWZ.v2i16 */
        if (extract32(b, 4, 2) == 2) {                  /* reserved */
            return false;
        }
        tp->aop = A_SWZ;
    } else if ((b & 0xfffc8) == 0x3c980 || (b & 0xffff8) == 0x3cca0) {  /* F32_TO_S32 */
        tp->aop = A_F32_TO_S32;
    } else if ((b & 0xfffc8) == 0x3cbc0 || (b & 0xfffc8) == 0x3cbc8) {  /* S32_TO_F32, U32_TO_F32 */
        if (extract32(b, 4, 2)) {                       /* rounding other than to nearest even: not modelled */
            return false;
        }
        tp->aop = (b & BIT(3)) ? A_U32_TO_F32 : A_S32_TO_F32;
    } else if ((b & 0xfc000) == 0x58000 || (b & 0xfc000) == 0xd8000) {  /* TEXS_2D.f32, TEXS_2D.f16 */
        tp->aop = A_TEXS_2D;
    } else if ((b & 0xffc00) == 0xd7000) {              /* TEXC */
        tp->aop = A_TEXC;
    } else if ((b & 0xfffc0) == 0x3f0c0) {              /* CLPER_OLD.i32 */
        tp->aop = A_CLPER_OLD;
    } else if ((b & 0xffec0) == 0x67080) {              /* FRCP.f16 */
        tp->aop = A_FRCP_F16;
    } else if ((b & 0xffff8) == 0x66340) {              /* FLOGD.f32 */
        tp->aop = A_FLOGD;
    } else if ((b & 0xfffc0) == 0x66ac0) {              /* FEXP.f32 */
        tp->aop = A_FEXP;
    } else if ((b & 0xffec0) == 0xbd600) {              /* ISUB.s32, no lane selection */
        tp->aop = A_ISUB;
    } else if ((b & 0xffff8) == 0x3dea0) {              /* IABS.s32 */
        tp->aop = A_IABS;
    } else if ((b & 0xffea0) == 0x3dc20 || (b & 0xfffe0) == 0x3de20) {  /* FREXPE.f32 */
        if (extract32(b, 3, 2) == 0 || ((b & 0xffea0) == 0x3dc20 && (b & BIT(8)))) {
            return false;
        }
        tp->aop = A_FREXPE;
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
    } else if ((b & 0xf0000) == 0xa0000) {              /* FADD.v2f16 */
        if (extract32(b, 13, 2)) {
            return false;
        }
        tp->aop = A_FADD_V2F16;
    } else if ((b & 0xf0000) == 0x30000) {              /* FCMP.f32 */
        if (extract32(b, 6, 3) == 7 || extract32(b, 14, 2) == 3) {
            return false;
        }
        tp->aop = A_FCMP_F32;
    } else if ((b & 0xf0000) == 0xb0000) {              /* FCMP.v2f16 */
        if (extract32(b, 6, 3) == 7 || extract32(b, 14, 2) == 3) {
            return false;
        }
        tp->aop = A_FCMP_V2F16;
    } else {
        return false;
    }
    return true;
}

/* ---- unpacking ---- */

/*
 * decode_M() with M1_table and M2_table, restated: which of a pair of
 * constants are relative to the clause's address. Only "PC_HI" (the high
 * 32 bits are a distance, the form bi_pack.c bi_assign_branch_offset()
 * writes) is modelled; every other relative form is marked so that an
 * instruction reading it is refused. M1 = 7 selects M2_table, whose first
 * entry is always PC_LO_HI and whose second is none (0), PC_HI (1, 3) or
 * PC_LO_HI (2).
 */
static void rg_bi_const_mod(unsigned m1, unsigned m2, uint8_t *first, uint8_t *second)
{
    uint8_t a = MOD_NONE, b = MOD_NONE;

    if (m1 == 4) {
        a = MOD_PC_HI;
    } else if (m1 == 5) {
        a = b = MOD_PC_HI;
    } else if (m1 == 1 || m1 == 6) {
        a = MOD_PC_OTHER;
    } else if (m1 == 7) {
        a = MOD_PC_OTHER;
        b = m2 == 0 ? MOD_NONE : (m2 == 1 || m2 == 3) ? MOD_PC_HI : MOD_PC_OTHER;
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
    bool bad = false;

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
                rg_bi_const_mod(bf(w[2], 4, 8), 0, &const_mod[0], NULL);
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
            /* M1 = (A1 - B1) mod 16, M2 = (A2 - B2) mod 16 */
            rg_bi_const_mod((16 + bf(w[2], 0, 4) - bf(w[3], 28, 32)) & 0xf,
                            (16 + bf(w[1], 0, 4) - bf(w[2], 28, 32)) & 0xf, &const_mod[ci], &const_mod[ci + 1]);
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
            rg_render_note_unknown(r, false, why->bad_bits);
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

        /*
         * An unknown instruction fails the load, but the rest of the clause
         * is still decoded so that "unknown-opcode-list" names every unknown
         * instruction of the shader, not only the first.
         */
        if (!rg_bi_decode_fma(tp)) {
            rg_render_note_unknown(r, false, tp->fma);
            if (!bad) {
                why->bad_add = false;
                why->bad_bits = tp->fma;
            }
            bad = true;
        }
        if (!rg_bi_decode_add(tp)) {
            rg_render_note_unknown(r, true, tp->add);
            if (!bad) {
                why->bad_add = true;
                why->bad_bits = tp->add;
            }
            bad = true;
        }
        if (bad) {
            continue;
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
                rg_render_note_unknown(r, true, why->bad_bits);
                *err = RG_BI_UNKNOWN;
                return 0;
            }
            tp->target = dist / 16;
            tp->fau_kind = FAU_CONST;   /* the low word is an ordinary constant */
            tp->fau_hi = 0;
        } else if (tp->fau_kind == FAU_PC_HI) {
            /*
             * dump_pc_imm(): with PC_HI the low word is an ordinary constant
             * (the scheduler packs a branch offset into the high word of a
             * pair whose low word another tuple uses); only a read of the
             * high word (source 5) is refused.
             */
            bool hi = rg_bi_reads(tp, 5, 7);

            if (hi) {
                tp->fau_kind = FAU_BAD;
            } else {
                tp->fau_kind = FAU_CONST;
                tp->fau_hi = 0;
            }
        }
        /* an instruction that reads the FAU port of a kind the model lacks */
        if (tp->fau_kind == FAU_BAD) {
            bool reads = rg_bi_reads(tp, 4, 6);

            if (reads) {
                why->bad_add = false;
                why->bad_bits = 0x900000 | fau;
                rg_render_note_unknown(r, false, why->bad_bits);
                *err = RG_BI_UNKNOWN;
                return 0;
            }
            tp->fau_kind = FAU_CONST;
            tp->fau_lo = tp->fau_hi = 0;
        }
    }
    if (bad) {
        *err = RG_BI_UNKNOWN;
        return 0;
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

/*
 * ISA.xml "round": none (to nearest, ties to even), rtp (towards +inf), rtn
 * (towards -inf), rtz (towards zero), rtna (to nearest, ties away from zero).
 * FROUND rounds to an integral value with it (bi_emit_alu() uses it for
 * floor, ceil, trunc and roundEven).
 */
static inline float rg_bi_round(float x, unsigned mode)
{
    switch (mode) {
    case 1:
        return ceilf(x);
    case 2:
        return floorf(x);
    case 3:
        return truncf(x);
    case 4:
        return roundf(x);
    default:
        return rintf(x);        /* the host's default mode is round to nearest even */
    }
}

/*
 * A 16-bit lane of a register under a two-lane swizzle (ISA.xml "swz": h00,
 * h10, h01, h11 = which half feeds lane 0 and lane 1; h01 is the identity).
 */
static inline uint16_t rg_bi_lane(uint32_t v, unsigned swz, unsigned lane)
{
    unsigned half = lane ? (swz == 2 || swz == 3) : (swz == 1 || swz == 3);

    return v >> (16 * half);
}

/*
 * FROUND.v2f16 (both units): source 0 bits 0-2, swz0 bits 3-4, abs0 bit 7,
 * neg0 bit 8; "round" in bits 9-10 or, for rtna, the second encoding.
 */
static inline uint32_t rg_bi_fround_v2f16(uint32_t b, const uint32_t *v, unsigned mode)
{
    uint32_t out = 0;
    unsigned l;

    for (l = 0; l < 2; l++) {
        uint16_t h = rg_bi_lane(v[b & 7], extract32(b, 3, 2), l);

        if (b & BIT(7)) {
            h &= 0x7fff;
        }
        if (b & BIT(8)) {
            h ^= 0x8000;
        }
        out |= (uint32_t)rg_float_to_half(rg_bi_round(rg_half_to_float(h), mode)) << (16 * l);
    }
    return out;
}

/* ---- helpers of the 16-bit and integer instructions ---- */

/*
 * The abs modifiers that ISA.xml derives from bit 6 and the "ordering" of
 * the two source fields (bi_packer.c.py: "gt" is src0 > src1, the packer
 * swaps commutative sources to reach the encoding it needs): with
 * src0 > src1, abs0 is set and bit 6 gives abs1; otherwise bit 6 gives
 * abs0 and abs1 is clear.
 */
static inline void rg_bi_ord_abs(uint32_t b, bool *abs0, bool *abs1)
{
    if ((b & 7) > ((b >> 3) & 7)) {
        *abs0 = true;
        *abs1 = b & BIT(6);
    } else {
        *abs0 = b & BIT(6);
        *abs1 = false;
    }
}

/* lane "lane" of source "v" under swizzle "swz", with abs and neg, as a float */
static inline float rg_bi_hval(uint32_t v, unsigned swz, unsigned lane, bool abs, bool neg)
{
    uint16_t h = rg_bi_lane(v, swz, lane);

    if (abs) {
        h &= 0x7fff;
    }
    if (neg) {
        h ^= 0x8000;
    }
    return rg_half_to_float(h);
}

/* ISA.xml "cmpf": eq, gt, ge, ne, lt, le, gtlt. inferred: IEEE comparisons, as for FCMP.f32 */
static inline bool rg_bi_fcmpf(float x, float y, unsigned cmpf)
{
    switch (cmpf) {
    case 0:
        return x == y;
    case 1:
        return x > y;
    case 2:
        return x >= y;
    case 3:
        return x != y;
    case 4:
        return x < y;
    case 5:
        return x <= y;
    default:
        return x < y || x > y;
    }
}

/* ISA.xml "result_type" i1 (1), f1 (1.0), m1 (all ones), for a 32-bit or a 16-bit result */
static inline uint32_t rg_bi_res32(bool res, unsigned type)
{
    return !res ? 0 : type == 0 ? 1 : type == 1 ? 0x3f800000 : 0xffffffff;
}

static inline uint16_t rg_bi_res16(bool res, unsigned type)
{
    return !res ? 0 : type == 0 ? 1 : type == 1 ? 0x3c00 : 0xffff;
}

/*
 * FREXPE.f32 (both units): the exponent of the source as an integer.
 * Plain: frexp() (mantissa in [0.5, 1)). "log": the mantissa is taken in
 * [0.75, 1.5) instead (valhall/ISA.xml: "adjusted ... for logarithm";
 * bifrost_compile.c bi_flog2_32() adds this exponent to log2 of the
 * mantissa). inferred: 0, infinities and NaN give 0.
 */
static inline int32_t rg_bi_frexpe(float x, bool log)
{
    int e;
    float m;

    if (!isfinite(x) || x == 0.0f) {
        return 0;
    }
    m = frexpf(fabsf(x), &e);
    if (log && m < 0.75f) {
        e--;
    }
    return e;
}

/*
 * The mantissa of FREXPE.log (in [0.75, 1.5)). FADD_LSCALE and FLOGD use it:
 * bi_flog2_32() computes log2(x) = FLOGD(x) * FADD_LSCALE(-1, x) + e.
 * inferred (no ISA text gives more): FADD_LSCALE(a, x) = a + mantissa(x)
 * and FLOGD(x) = log2(m) / (m - 1), so that the product is log2(m). For
 * x that is not positive and finite the three are defined so that the
 * sequence gives C's log2f(x): FREXPE 0, FADD_LSCALE 1.0, FLOGD log2f(x).
 */
static inline bool rg_bi_logm(float x, float *m)
{
    if (!(x > 0.0f) || !isfinite(x)) {
        return false;
    }
    *m = ldexpf(x, -rg_bi_frexpe(x, true));
    return true;
}

/* rounding a float to an integer value for F32_TO_S32 ("round": none, rtp, rtn, rtz, rtna); inferred: NaN gives 0 */
static inline uint32_t rg_bi_f2s(float x, unsigned mode)
{
    double d = rg_bi_round(x, mode);

    if (isnan(x)) {
        return 0;
    }
    if (d >= 2147483647.0) {
        return 0x7fffffff;
    }
    if (d <= -2147483648.0) {
        return 0x80000000;
    }
    return (uint32_t)(int32_t)d;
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

            t->cur_add = tp->add;       /* named when the run fails (rg_render_bi_err()) */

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
            case F_FROUND: {
                /* FROUND.f32: widen0 bits 3-4, abs0 bit 7, neg0 bit 8, round bits 9-10 or the rtna encoding */
                unsigned mode = (b & 0x7ffe60) == 0x707620 ? 4 : extract32(b, 9, 2);
                uint32_t x = rg_bi_widen(v[b & 7], extract32(b, 3, 2));

                f = f2u(rg_bi_round(rg_bi_absneg(x, b & BIT(7), b & BIT(8)), mode));
                t->insns++;
                break;
            }
            case F_FROUND_V2F16:
                f = rg_bi_fround_v2f16(b, v, (b & 0x7ffe60) == 0x707600 ? 4 : extract32(b, 9, 2));
                t->insns++;
                break;
            case F_FMA_V2F16: {
                /*
                 * FMA.v2f16: per 16-bit lane a * b + c; swizzles bits 9-10,
                 * 11-12, 19-20; product negated bit 17 (ISA.xml derives it
                 * from neg0 != neg1), neg2 bit 18, clamp bits 15-16.
                 * inferred: computed in f32 and rounded once to f16.
                 */
                unsigned l;

                f = 0;
                for (l = 0; l < 2; l++) {
                    float x = rg_bi_hval(v[b & 7], extract32(b, 9, 2), l, false, b & BIT(17));
                    float y = rg_bi_hval(v[(b >> 3) & 7], extract32(b, 11, 2), l, false, false);
                    float z = rg_bi_hval(v[(b >> 6) & 7], extract32(b, 19, 2), l, false, b & BIT(18));

                    f |= (uint32_t)rg_float_to_half(rg_bi_clamp(fmaf(x, y, z), extract32(b, 15, 2))) << (16 * l);
                }
                t->insns++;
                break;
            }
            case F_FADD_V2F16: {
                /* FADD.v2f16 (FMA unit): abs by bit 6 and ordering, neg0 bit 7, neg1 bit 8, swizzles 9-10, 11-12,
                 * clamp 15-16 */
                bool a0, a1;
                unsigned l;

                rg_bi_ord_abs(b, &a0, &a1);
                f = 0;
                for (l = 0; l < 2; l++) {
                    float x = rg_bi_hval(v[b & 7], extract32(b, 9, 2), l, a0, b & BIT(7));
                    float y = rg_bi_hval(v[(b >> 3) & 7], extract32(b, 11, 2), l, a1, b & BIT(8));

                    f |= (uint32_t)rg_float_to_half(rg_bi_clamp(x + y, extract32(b, 15, 2))) << (16 * l);
                }
                t->insns++;
                break;
            }
            case F_FCMP_V2F16: {
                /* FCMP.v2f16 (FMA unit): as FADD.v2f16 for the sources; cmpf bits 13-15, result bits 16-17 */
                bool a0, a1;
                unsigned l;

                rg_bi_ord_abs(b, &a0, &a1);
                f = 0;
                for (l = 0; l < 2; l++) {
                    float x = rg_bi_hval(v[b & 7], extract32(b, 9, 2), l, a0, b & BIT(7));
                    float y = rg_bi_hval(v[(b >> 3) & 7], extract32(b, 11, 2), l, a1, b & BIT(8));

                    f |= (uint32_t)rg_bi_res16(rg_bi_fcmpf(x, y, extract32(b, 13, 3)), extract32(b, 16, 2)) << (16 * l);
                }
                t->insns++;
                break;
            }
            case F_CSEL: {
                /*
                 * CSEL: source 2 if source 0 "cmpf" source 1, else source 3
                 * (valhall/ISA.xml CSEL). Encoded here: CSEL.i32 and
                 * CSEL.v2i16 with "eq" (bits 12-14 = 3), CSEL.s32 with bit
                 * 12: 0 gt, 1 ge (the other conditions are reached by
                 * swapping sources).
                 */
                uint32_t x = v[b & 7], y = v[(b >> 3) & 7], p = v[(b >> 6) & 7], q = v[(b >> 9) & 7];

                if ((b & 0x7fe000) == 0x2e4000) {
                    f = ((b & BIT(12)) ? (int32_t)x >= (int32_t)y : (int32_t)x > (int32_t)y) ? p : q;
                } else if ((b & 0x7f8000) == 0x6e0000) {
                    f = (((x ^ y) & 0xffff) ? q : p) & 0xffff;
                    f |= (((x ^ y) >> 16) ? q : p) & 0xffff0000;
                } else {
                    f = x == y ? p : q;
                }
                t->insns++;
                break;
            }
            case F_LSHIFT_OR_V2I16: {
                /*
                 * LSHIFT_OR.v2i16: per 16-bit lane (source 0 << amount) |
                 * source 1, the amounts are the bytes of source 2 named by
                 * "lanes2" (bits 9-10 of the two encodings: b00, b11, b22,
                 * b33 or -, b01, b23, b02); not1 (bit 14 clear) and
                 * not_result (bit 15) as in LSHIFT_OR.i32. inferred: the
                 * amount is taken modulo 16.
                 */
                static const uint8_t lanes[2][4][2] = {
                    { { 0, 0 }, { 1, 1 }, { 2, 2 }, { 3, 3 } }, { { 0, 0 }, { 0, 1 }, { 2, 3 }, { 0, 2 } },
                };
                const uint8_t *ln = lanes[(b & 0x7f3800) == 0x313800][extract32(b, 9, 2)];
                uint32_t y = (b & BIT(14)) ? v[(b >> 3) & 7] : ~v[(b >> 3) & 7];
                unsigned l;

                f = 0;
                for (l = 0; l < 2; l++) {
                    unsigned amt = (v[(b >> 6) & 7] >> (8 * ln[l])) & 15;
                    uint16_t h = (uint16_t)(v[b & 7] >> (16 * l)) << amt;

                    f |= (uint32_t)(uint16_t)(h | (y >> (16 * l))) << (16 * l);
                }
                if (b & BIT(15)) {
                    f = ~f;
                }
                t->insns++;
                break;
            }
            case F_LSHIFT_XOR:
            case F_RSHIFT_OR: {
                /*
                 * LSHIFT_XOR.i32: (source 0 << amount) ^ source 1,
                 * not_result bit 13. RSHIFT_OR.i32: (source 0 >> amount,
                 * logical) | source 1, not1 bit 14 clear, not_result bit 15.
                 * The amount is byte "lane2" (bits 9-10) of source 2.
                 * inferred: taken modulo 32.
                 */
                unsigned amt = (v[(b >> 6) & 7] >> (8 * extract32(b, 9, 2))) & 31;
                uint32_t y = v[(b >> 3) & 7];

                if (tp->fop == F_LSHIFT_XOR) {
                    f = (v[b & 7] << amt) ^ y;
                    if (b & BIT(13)) {
                        f = ~f;
                    }
                } else {
                    f = (v[b & 7] >> amt) | ((b & BIT(14)) ? y : ~y);
                    if (b & BIT(15)) {
                        f = ~f;
                    }
                }
                t->insns++;
                break;
            }
            case F_FMA_RSCALE: {
                /*
                 * FMA_RSCALE.f32: (a * b + c) * 2^d, d an integer in source 3
                 * (valhall/ISA.xml: "FMA.f32 back-to-back with LDEXP.f32").
                 * abs0 bit 15, product negated bit 16, neg2 bit 17; bits
                 * 12-14: 0-3 clamp modes, 4 special "n". inferred: "n" only
                 * changes special-case results, which are not modelled.
                 */
                float x = rg_bi_absneg(v[b & 7], b & BIT(15), b & BIT(16));
                float y = u2f(v[(b >> 3) & 7]);
                float z = rg_bi_absneg(v[(b >> 6) & 7], false, b & BIT(17));
                int32_t d = v[(b >> 9) & 7];
                unsigned mode = extract32(b, 12, 3);

                d = MAX(MIN(d, 1000), -1000);
                f = f2u(rg_bi_clamp(ldexpf(fmaf(x, y, z), d), mode < 4 ? mode : 0));
                t->insns++;
                break;
            }
            case F_FADD_LSCALE: {
                /* FADD_LSCALE.f32: abs0 bit 6, neg0 bit 7, abs1 bit 8, neg1 bit 9; see rg_bi_logm() */
                float x = rg_bi_absneg(v[b & 7], b & BIT(6), b & BIT(7));
                float y = rg_bi_absneg(v[(b >> 3) & 7], b & BIT(8), b & BIT(9)), m;

                f = f2u(rg_bi_logm(y, &m) ? x + m : 1.0f);
                t->insns++;
                break;
            }
            case F_FREXPE: {
                /* FREXPE.f32 (FMA unit): widen0 bits 3-4; neg0 (bit 6 of the plain encoding) leaves the exponent */
                float x = u2f(rg_bi_widen(v[b & 7], extract32(b, 3, 2)));

                f = rg_bi_frexpe(x, (b & 0x7fffe0) == 0x701e20);
                t->insns++;
                break;
            }
            case F_IMUL:
                /* IMUL.i32: the low 32 bits of the product */
                f = v[b & 7] * v[(b >> 3) & 7];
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
            case A_FROUND:
                a = f2u(rg_bi_round(rg_bi_absneg(rg_bi_widen(v[b & 7], extract32(b, 3, 2)), b & BIT(7), b & BIT(8)),
                                    extract32(b, 9, 2)));
                break;
            case A_FROUND_V2F16:
                a = rg_bi_fround_v2f16(b, v, extract32(b, 9, 2));
                break;
            case A_U16_TO_F32:
                /* U16_TO_F32: the unsigned 16-bit half "lane0" (bit 4) of source 0 */
                a = f2u((float)(uint16_t)(v[b & 7] >> ((b & BIT(4)) ? 16 : 0)));
                break;
            case A_LD_VAR_SPECIAL: {
                /*
                 * LD_VAR_SPECIAL: one register; bits 3-4 name the value (2
                 * frag_w, 3 frag_z: bifrost_compile.c
                 * bi_emit_load_frag_coord_zw_pan(), gl_FragCoord.w and .z);
                 * bit 19: f16 register, else f32.
                 */
                if (c->sr + 1 > 64 || !t->ld_special) {
                    return RG_BI_UNSUPPORTED;
                }
                e = t->ld_special(t, extract32(b, 3, 2), (b & BIT(19)) ? RG_BI_F16 : RG_BI_F32, &t->r[c->sr]);
                if (e) {
                    return e;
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
            case A_FADD_V2F16: {
                /* FADD.v2f16 (ADD unit): abs1 bit 6, neg0 bit 7, neg1 bit 8, swizzles 9-10, 11-12, abs0 bit 15 */
                unsigned l;

                for (l = 0; l < 2; l++) {
                    float x = rg_bi_hval(v[b & 7], extract32(b, 9, 2), l, b & BIT(15), b & BIT(7));
                    float y = rg_bi_hval(v[(b >> 3) & 7], extract32(b, 11, 2), l, b & BIT(6), b & BIT(8));

                    a |= (uint32_t)rg_float_to_half(x + y) << (16 * l);
                }
                break;
            }
            case A_FMIN_V2F16:
            case A_FMAX_V2F16: {
                /*
                 * FMIN.v2f16, FMAX.v2f16: abs by bit 6 and ordering, neg0
                 * bit 7, neg1 bit 8, swizzles 9-10, 11-12; "sem" bits
                 * 13-14: nan_suppress (a NaN loses, fminf()/fmaxf()) or
                 * nan_propagate.
                 */
                bool a0, a1;
                unsigned l;

                rg_bi_ord_abs(b, &a0, &a1);
                for (l = 0; l < 2; l++) {
                    float x = rg_bi_hval(v[b & 7], extract32(b, 9, 2), l, a0, b & BIT(7));
                    float y = rg_bi_hval(v[(b >> 3) & 7], extract32(b, 11, 2), l, a1, b & BIT(8));
                    float m = (extract32(b, 13, 2) && (isnan(x) || isnan(y))) ? NAN
                              : tp->aop == A_FMAX_V2F16 ? fmaxf(x, y) : fminf(x, y);

                    a |= (uint32_t)rg_float_to_half(m) << (16 * l);
                }
                break;
            }
            case A_FCMP_F32: {
                /*
                 * FCMP.f32 (ADD unit): cmpf bits 6-8; bits 9-10 widen the
                 * sources (none/none, none/h0, none/h1, h0/h0); abs0 bit
                 * 11, abs1 bit 12; bit 13 neg0; result bits 14-15.
                 */
                static const uint8_t wid[4][2] = { { 1, 1 }, { 1, 2 }, { 1, 3 }, { 2, 2 } };
                const uint8_t *w = wid[extract32(b, 9, 2)];
                float x = rg_bi_absneg(rg_bi_widen(v[b & 7], w[0]), b & BIT(11), b & BIT(13));
                float y = rg_bi_absneg(rg_bi_widen(v[(b >> 3) & 7], w[1]), b & BIT(12), false);

                a = rg_bi_res32(rg_bi_fcmpf(x, y, extract32(b, 6, 3)), extract32(b, 14, 2));
                break;
            }
            case A_FCMP_V2F16: {
                /* FCMP.v2f16 (ADD unit): cmpf bits 6-8, swizzles 9-10, 11-12, bit 13 neg0, result bits 14-15 */
                unsigned l;

                for (l = 0; l < 2; l++) {
                    float x = rg_bi_hval(v[b & 7], extract32(b, 9, 2), l, false, b & BIT(13));
                    float y = rg_bi_hval(v[(b >> 3) & 7], extract32(b, 11, 2), l, false, false);

                    a |= (uint32_t)rg_bi_res16(rg_bi_fcmpf(x, y, extract32(b, 6, 3)), extract32(b, 14, 2)) << (16 * l);
                }
                break;
            }
            case A_ICMP: {
                /*
                 * ICMP.i32 (bit 6: eq, ne), ICMP.s32 and ICMP.u32 (bit 6: gt,
                 * ge; lt and le are packed as swapped sources); result bit
                 * 10: i1 or m1
                 */
                uint32_t x = v[b & 7], y = v[(b >> 3) & 7];
                bool res;

                if ((b & 0xffb80) == 0x7b300) {
                    res = (b & BIT(6)) ? x != y : x == y;
                } else if ((b & 0xffb80) == 0x7b280) {
                    res = (b & BIT(6)) ? x >= y : x > y;
                } else {
                    res = (b & BIT(6)) ? (int32_t)x >= (int32_t)y : (int32_t)x > (int32_t)y;
                }
                a = rg_bi_res32(res, (b & BIT(10)) ? 2 : 0);
                break;
            }
            case A_MUX:
            case A_MUX_V2I16: {
                /*
                 * MUX (valhall/ISA.xml): A (source 0) where the condition on
                 * the mask (source 2) holds, else B (source 1). "mux" bits
                 * 9-10: neg (mask negative), int_zero (mask 0), fp_zero
                 * (mask +-0.0), bit (bitwise select). bifrost_compile.c
                 * emits bcsel(c, x, y) as MUX(y, x, c, int_zero).
                 * MUX.v2i16 works on 16-bit lanes; swap bits 13, 12, 11
                 * exchange the halves of sources 0, 1, 2.
                 */
                uint32_t x = v[b & 7], y = v[(b >> 3) & 7], m = v[(b >> 6) & 7];
                unsigned mode = extract32(b, 9, 2), l;

                if (tp->aop == A_MUX_V2I16) {
                    x = (b & BIT(13)) ? ror32(x, 16) : x;
                    y = (b & BIT(12)) ? ror32(y, 16) : y;
                    m = (b & BIT(11)) ? ror32(m, 16) : m;
                }
                if (mode == 3) {
                    a = (x & m) | (y & ~m);
                } else if (tp->aop == A_MUX) {
                    bool cond = mode == 0 ? (int32_t)m < 0 : mode == 1 ? m == 0 : (m & 0x7fffffff) == 0;

                    a = cond ? x : y;
                } else {
                    for (l = 0; l < 2; l++) {
                        uint16_t h = m >> (16 * l);
                        bool cond = mode == 0 ? (h & 0x8000) : mode == 1 ? h == 0 : (h & 0x7fff) == 0;

                        a |= ((cond ? x : y) >> (16 * l) & 0xffff) << (16 * l);
                    }
                }
                break;
            }
            case A_SWZ:
                /* SWZ.v2i16: the halves of source 0 under swizzle bits 4-5 (h00, h10, -, h11) */
                a = rg_bi_lane(v[b & 7], extract32(b, 4, 2), 0) | (uint32_t)rg_bi_lane(v[b & 7], extract32(b, 4, 2), 1) << 16;
                break;
            case A_F32_TO_S32:
                /* F32_TO_S32: round bits 4-5 or the rtna encoding; inferred: saturating */
                a = rg_bi_f2s(u2f(v[b & 7]), (b & 0xffff8) == 0x3cca0 ? 4 : extract32(b, 4, 2));
                break;
            case A_S32_TO_F32:
                a = f2u((float)(int32_t)v[b & 7]);
                break;
            case A_U32_TO_F32:
                a = f2u((float)v[b & 7]);
                break;
            case A_TEXS_2D: {
                /*
                 * TEXS_2D: sample a 2D texture at (source 0, source 1);
                 * texture index bits 6-8, sampler index bits 10-12,
                 * lod_mode bit 13 (1: level 0); f16 (encoding 0xd8000)
                 * results in two staging registers, f32 in four. "skip"
                 * (bit 9) concerns helper threads only.
                 */
                bool f16 = (b & 0xfc000) == 0xd8000;

                if (c->sr + (f16 ? 2 : 4) > 64 || !t->tex2d) {
                    return RG_BI_UNSUPPORTED;
                }
                e = t->tex2d(t, extract32(b, 6, 3), extract32(b, 10, 3), u2f(v[b & 7]), u2f(v[(b >> 3) & 7]),
                             b & BIT(13), 0.0f, f16 ? RG_BI_F16 : RG_BI_F32, &t->r[c->sr]);
                if (e) {
                    return e;
                }
                break;
            }
            case A_TEXC: {
                /*
                 * TEXC: sources 0 and 1 the coordinates, source 2 the
                 * "texture operation" descriptor (bifrost.h struct
                 * bifrost_texture_operation: sampler index [3:0], index
                 * [10:4], immediate indices [11], op [14:12], offset/bias
                 * [15], shadow [16], array [17], dimension [19:18], LOD or
                 * fetch mode [22:20], format [27:24], mask [31:28]).
                 * Modelled: op 6 FETCH (texelFetch) of mode 1 TEXEL, a 2D
                 * texture named by immediate index, no offset, shadow or
                 * array, result format F16 (0) or F32 (4), all four
                 * components; the staging register holds the level in its
                 * low 16 bits ("LOD level / face index packed 16:16").
                 * inferred: integer coordinates in sources 0 and 1.
                 * Also op 7 TEX (texture2D/texture with a computed
                 * coordinate) of the same 2D kind with immediate texture and
                 * sampler indices, LOD mode 6 ZERO, 7 COMPUTE, 5 BIAS or 4
                 * EXPLICIT; the last two read the staging register's low 16
                 * bits as 8:8 fixed point (bifrost.h; Mesa
                 * bi_emit_texc_lod_88(), which leaves the upper half, a lower
                 * bound, 0: not applied here). Mesa bi_emit_texc() puts the
                 * LOD first among the staging registers when there is no Z,
                 * array or offset register, which this case refuses.
                 * Everything else is refused (the draw is dropped).
                 */
                uint32_t d = v[(b >> 6) & 7];
                unsigned fmt = extract32(d, 24, 4), mode = extract32(d, 20, 3);

                if (extract32(d, 12, 3) == 7) {
                    float lod = 0.0f;

                    if (!(d & BIT(11)) || (d & (BIT(15) | BIT(16) | BIT(17))) || extract32(d, 18, 2) != 2 ||
                        mode < 4 || (fmt != 0 && fmt != 4) || extract32(d, 28, 4) != 15 || !t->tex2d ||
                        c->sr + (fmt ? 4 : 2) > 64) {
                        return RG_BI_UNSUPPORTED;
                    }
                    if (mode == 4 || mode == 5) {
                        lod = (int16_t)(t->r[c->sr] & 0xffff) / 256.0f;
                    }
                    e = t->tex2d(t, extract32(d, 4, 7), extract32(d, 0, 4), u2f(v[b & 7]), u2f(v[(b >> 3) & 7]),
                                 mode == 4 || mode == 6, lod, fmt ? RG_BI_F32 : RG_BI_F16, &t->r[c->sr]);
                    if (e) {
                        return e;
                    }
                    break;
                }
                if (extract32(d, 12, 3) != 6 || !(d & BIT(11)) || (d & (BIT(15) | BIT(16) | BIT(17))) ||
                    extract32(d, 18, 2) != 2 || extract32(d, 20, 3) != 1 || (fmt != 0 && fmt != 4) ||
                    extract32(d, 28, 4) != 15 || !t->texfetch || c->sr + (fmt ? 4 : 2) > 64) {
                    return RG_BI_UNSUPPORTED;
                }
                e = t->texfetch(t, extract32(d, 4, 7), (int32_t)v[b & 7], (int32_t)v[(b >> 3) & 7],
                                t->r[c->sr] & 0xffff, fmt ? RG_BI_F32 : RG_BI_F16, &t->r[c->sr]);
                if (e) {
                    return e;
                }
                break;
            }
            case A_CLPER_OLD:
                /*
                 * CLPER_OLD.i32: source 0 as seen in the lane of the subgroup
                 * named by source 1 (valhall/ISA.xml CLPER; bifrost_compile.c
                 * uses it for dFdx/dFdy). APPROXIMATION: the model runs one
                 * thread at a time, without its 2x2 quad, and returns the
                 * thread's own value, so derivatives come out 0; counted.
                 */
                a = v[b & 7];
                t->lane_approx++;
                break;
            case A_FRCP_F16: {
                /*
                 * FRCP.f16: neg0 bit 3, abs0 bit 4, lane bit 8. inferred:
                 * exact 1/x, the f16 result in both halves (the readers
                 * select a half by swizzle).
                 */
                uint16_t h = v[b & 7] >> ((b & BIT(8)) ? 16 : 0);

                h = rg_float_to_half(1.0f / rg_bi_hval(h, 0, 0, b & BIT(4), b & BIT(3)));
                a = h | (uint32_t)h << 16;
                break;
            }
            case A_FLOGD: {
                /* FLOGD.f32: see rg_bi_logm() */
                float x = u2f(v[b & 7]), m;

                if (!rg_bi_logm(x, &m)) {
                    a = f2u(log2f(x));
                } else {
                    a = f2u(m == 1.0f ? (float)M_LOG2E : log2f(m) / (m - 1.0f));
                }
                break;
            }
            case A_FEXP: {
                /*
                 * FEXP.f32: 2^x for x given as 8:24 fixed point in source 0;
                 * source 1 is the same argument as a float scaled by 2^24,
                 * "for correct handling of special cases"
                 * (valhall/ISA.xml; bifrost_compile.c bi_fexp_32()).
                 * inferred: the float is used where the fixed-point value
                 * saturated or is NaN.
                 */
                float sc = u2f(v[(b >> 3) & 7]);

                if (isnan(sc) || fabsf(sc) >= 2147483648.0f) {
                    a = f2u(exp2f(ldexpf(sc, -24)));
                } else {
                    a = f2u(exp2f((float)ldexp((double)(int32_t)v[b & 7], -24)));
                }
                break;
            }
            case A_LD_VAR_FLAT: {
                /*
                 * LD_VAR_FLAT_IMM: a flat varying (index bits 3-7, vecsize
                 * bits 8-9); typed encoding bit 19: f16, else f32; "auto"
                 * gives the varying's own format, which is a float format
                 * for every varying the model accepts, so f32.
                 */
                unsigned n = extract32(b, 8, 2) + 1;
                unsigned fmt = (b & 0xffc00) == 0xcf800 ? RG_BI_F32 : (b & BIT(19)) ? RG_BI_F16 : RG_BI_F32;

                if (c->sr + n > 64 || !t->ld_flat) {
                    return RG_BI_UNSUPPORTED;
                }
                e = t->ld_flat(t, extract32(b, 3, 5), fmt, n, &t->r[c->sr]);
                if (e) {
                    return e;
                }
                break;
            }
            case A_ISUB: {
                /* ISUB.s32: source 0 - source 1; bit 8 saturates */
                int64_t d = (int64_t)(int32_t)v[b & 7] - (int32_t)v[(b >> 3) & 7];

                if (b & BIT(8)) {
                    d = MAX(MIN(d, INT32_MAX), INT32_MIN);
                }
                a = (uint32_t)d;
                break;
            }
            case A_IABS:
                a = (int32_t)v[b & 7] < 0 ? -v[b & 7] : v[b & 7];
                break;
            case A_FSIN_TABLE:
            case A_FCOS_TABLE: {
                /*
                 * FSIN_TABLE.u6, FCOS_TABLE.u6: sin or cos of the source's
                 * bottom six bits times pi/32 (Mesa's comment above
                 * bi_lower_fsincos_32(), which builds sin and cos from them:
                 * the index comes from x * 2/pi + 1.5 * 2^19, whose float
                 * keeps sixteenths of a quarter turn in its low bits).
                 * inferred: exact sinf()/cosf() of the angle, where ISA.xml
                 * marks the instructions table="true" (the hardware's values
                 * may be coarser).
                 */
                float ang = (float)(v[b & 7] & 63) * (float)(M_PI / 32.0);

                a = f2u(tp->aop == A_FCOS_TABLE ? cosf(ang) : sinf(ang));
                break;
            }
            case A_FREXPE:
                /* FREXPE.f32 (ADD unit), the same fields as in the FMA unit */
                a = rg_bi_frexpe(u2f(rg_bi_widen(v[b & 7], extract32(b, 3, 2))), (b & 0xfffe0) == 0x3de20);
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
