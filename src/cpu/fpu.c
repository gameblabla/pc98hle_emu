/**
 * x87 FPU emulation, backed by host `long double` (80-bit extended on x86-64).
 *
 * This is sufficient for the PC-9821 DJGPP Quake port: single/double math for
 * the software renderer, FLDCW/FSTCW/FSTSW control flow, and exact 64-bit
 * integer FILD/FISTP round-trips (used by the fast framebuffer blit).
 */

#include "fpu.h"
#include <string.h>
#include <math.h>

/* Status-word condition-code bits. */
#define SW_C0 0x0100
#define SW_C1 0x0200
#define SW_C2 0x0400
#define SW_C3 0x4000

#define FTOP(cpu)      (((cpu)->x87.sw >> 11) & 7u)
#define SET_TOP(cpu,t) ((cpu)->x87.sw = (u16)(((cpu)->x87.sw & ~0x3800u) | (((t) & 7u) << 11)))
#define ST(cpu,i)      ((cpu)->x87.st[(FTOP(cpu) + (unsigned)(i)) & 7u])
#define TAG(cpu,i)     tag_get(cpu, (FTOP(cpu) + (unsigned)(i)) & 7u)

static void tag_set(CPUState* cpu, unsigned phys, unsigned val) {
    phys &= 7u; val &= 3u;
    cpu->x87.tw = (u16)((cpu->x87.tw & ~(3u << (phys * 2))) | (val << (phys * 2)));
}
static unsigned tag_get(CPUState* cpu, unsigned phys) {
    return (cpu->x87.tw >> ((phys & 7u) * 2)) & 3u;
}

void fpu_reset(CPUState* cpu) {
    memset(&cpu->x87, 0, sizeof(cpu->x87));
    cpu->x87.cw = 0x037F;
    cpu->x87.sw = 0;
    cpu->x87.tw = 0xFFFF; /* all empty */
}

static void fpu_push(CPUState* cpu, long double v) {
    unsigned top = (FTOP(cpu) - 1u) & 7u;
    SET_TOP(cpu, top);
    cpu->x87.st[top] = v;
    tag_set(cpu, top, 0u);
}
static void fpu_pop(CPUState* cpu) {
    tag_set(cpu, FTOP(cpu), 3u); /* empty */
    SET_TOP(cpu, (FTOP(cpu) + 1u) & 7u);
}
static void fpu_setst(CPUState* cpu, int i, long double v) {
    ST(cpu, i) = v;
    tag_set(cpu, (FTOP(cpu) + (unsigned)i) & 7u, 0u);
}

/* ---- memory operand helpers ---- */
static long double ld_f32(CPUState* cpu, u32 a) {
    u32 b = i386_read32(cpu, a); float f; memcpy(&f, &b, 4); return (long double)f;
}
static long double ld_f64(CPUState* cpu, u32 a) {
    u64 lo = i386_read32(cpu, a), hi = i386_read32(cpu, a + 4);
    u64 b = lo | (hi << 32); double d; memcpy(&d, &b, 8); return (long double)d;
}
static long double ld_f80(CPUState* cpu, u32 a) {
    u8 buf[16]; memset(buf, 0, sizeof(buf));
    for (int i = 0; i < 10; i++) buf[i] = i386_read8(cpu, a + (u32)i);
    long double v; memcpy(&v, buf, sizeof(v)); return v;
}
static void st_f32(CPUState* cpu, u32 a, long double v) {
    float f = (float)v; u32 b; memcpy(&b, &f, 4); i386_write32(cpu, a, b);
}
static void st_f64(CPUState* cpu, u32 a, long double v) {
    double d = (double)v; u64 b; memcpy(&b, &d, 8);
    i386_write32(cpu, a, (u32)b); i386_write32(cpu, a + 4, (u32)(b >> 32));
}
static void st_f80(CPUState* cpu, u32 a, long double v) {
    u8 buf[16]; memcpy(buf, &v, sizeof(v));
    for (int i = 0; i < 10; i++) i386_write8(cpu, a + (u32)i, buf[i]);
}

/* Round long double to integer per the control word's rounding-control field. */
static long double fpu_round_int(CPUState* cpu, long double v) {
    switch ((cpu->x87.cw >> 10) & 3u) {
        case 0: return rintl(v);   /* nearest (assumes host FE_TONEAREST) */
        case 1: return floorl(v);  /* down */
        case 2: return ceill(v);   /* up */
        default: return truncl(v); /* toward zero */
    }
}
static s64 fpu_to_i64(CPUState* cpu, long double v) { return (s64)fpu_round_int(cpu, v); }

/* FCOM/FUCOM: set C3/C2/C0 from comparing ST(0) against src. */
static void fpu_compare(CPUState* cpu, long double a, long double b) {
    cpu->x87.sw &= ~(SW_C0 | SW_C2 | SW_C3);
    if (isnan((double)a) || isnan((double)b)) {
        cpu->x87.sw |= SW_C0 | SW_C2 | SW_C3;
    } else if (a > b) {
        /* all clear */
    } else if (a < b) {
        cpu->x87.sw |= SW_C0;
    } else {
        cpu->x87.sw |= SW_C3;
    }
}

/* Round a result to the control word's precision-control field, exactly as
   real x87 hardware does after each arithmetic op.  David Gay's dtoa (used by
   DJGPP printf %f) sets 53-bit precision and its convergence test only
   terminates if intermediate results really are rounded to double. */
static long double fpu_prec(CPUState* cpu, long double v) {
    switch ((cpu->x87.cw >> 8) & 3u) {
        case 0: return (float)v;    /* 24-bit single */
        case 2: return (double)v;   /* 53-bit double */
        default: return v;          /* 64-bit extended */
    }
}

/* Core arithmetic. op: 0=ADD 1=MUL 4=SUB 5=SUBR 6=DIV 7=DIVR. */
static long double fpu_arith(CPUState* cpu, int op, long double a, long double b) {
    long double r;
    switch (op) {
        case 0: r = a + b; break;
        case 1: r = a * b; break;
        case 4: r = a - b; break;
        case 5: r = b - a; break;
        case 6: r = a / b; break;
        case 7: r = b / a; break;
        default: return a;
    }
    return fpu_prec(cpu, r);
}

/* x87 encoding quirk: for the DC and DE register-form escapes, the reg field's
   FSUB/FSUBR and FDIV/FDIVR meanings are swapped versus the memory form, because
   the destination is ST(i) rather than ST(0).  Map reg 4<->5 and 6<->7 (ADD/MUL,
   being commutative, are unaffected). */
static inline int fpu_dcde_op(unsigned reg) { return (reg >= 4u) ? (int)(reg ^ 1u) : (int)reg; }

void fpu_op(CPUState* cpu, u8 op, u8 modrm, u32 addr, int is_mem) {
    unsigned reg = (modrm >> 3) & 7u;
    unsigned rm  = modrm & 7u;
    switch (op) {
    case 0xD8: /* arithmetic with m32real or ST(i), result in ST(0) */
        {
            long double b = is_mem ? ld_f32(cpu, addr) : ST(cpu, rm);
            if (reg == 2) { fpu_compare(cpu, ST(cpu, 0), b); }
            else if (reg == 3) { fpu_compare(cpu, ST(cpu, 0), b); fpu_pop(cpu); }
            else fpu_setst(cpu, 0, fpu_arith(cpu, (int)reg, ST(cpu, 0), b));
        }
        break;

    case 0xD9:
        if (is_mem) {
            switch (reg) {
                case 0: fpu_push(cpu, ld_f32(cpu, addr)); break;      /* FLD m32 */
                case 2: st_f32(cpu, addr, ST(cpu, 0)); break;         /* FST m32 */
                case 3: st_f32(cpu, addr, ST(cpu, 0)); fpu_pop(cpu); break; /* FSTP m32 */
                case 5: cpu->x87.cw = i386_read16(cpu, addr); break;  /* FLDCW */
                case 7: i386_write16(cpu, addr, cpu->x87.cw); break;  /* FNSTCW */
                case 4: break; /* FLDENV: ignore */
                case 6: /* FNSTENV: minimal */
                    i386_write16(cpu, addr, cpu->x87.cw);
                    i386_write16(cpu, addr + 4, cpu->x87.sw);
                    i386_write16(cpu, addr + 8, cpu->x87.tw);
                    break;
            }
        } else {
            if (modrm >= 0xC0 && modrm <= 0xC7) { fpu_push(cpu, ST(cpu, rm)); } /* FLD ST(i) */
            else if (modrm >= 0xC8 && modrm <= 0xCF) { long double t = ST(cpu, 0); fpu_setst(cpu, 0, ST(cpu, rm)); fpu_setst(cpu, (int)rm, t); } /* FXCH */
            else switch (modrm) {
                case 0xD0: break; /* FNOP */
                case 0xE0: fpu_setst(cpu, 0, -ST(cpu, 0)); break; /* FCHS */
                case 0xE1: fpu_setst(cpu, 0, fabsl(ST(cpu, 0))); break; /* FABS */
                case 0xE4: fpu_compare(cpu, ST(cpu, 0), 0.0L); break;   /* FTST */
                case 0xE5: { /* FXAM */
                    long double v = ST(cpu, 0);
                    cpu->x87.sw &= ~(SW_C0 | SW_C1 | SW_C2 | SW_C3);
                    if (TAG(cpu, 0) == 3u) cpu->x87.sw |= SW_C3 | SW_C0;
                    else if (isnan((double)v)) cpu->x87.sw |= SW_C0;
                    else if (isinf((double)v)) cpu->x87.sw |= SW_C2 | SW_C0;
                    else if (v == 0.0L) cpu->x87.sw |= SW_C3;
                    else cpu->x87.sw |= SW_C2;
                    if (signbit((double)v)) cpu->x87.sw |= SW_C1;
                    break;
                }
                case 0xE8: fpu_push(cpu, 1.0L); break; /* FLD1 */
                case 0xE9: fpu_push(cpu, 3.32192809488736234787L); break; /* FLDL2T */
                case 0xEA: fpu_push(cpu, 1.44269504088896340736L); break; /* FLDL2E */
                case 0xEB: fpu_push(cpu, 3.14159265358979323846L); break; /* FLDPI */
                case 0xEC: fpu_push(cpu, 0.30102999566398119521L); break; /* FLDLG2 */
                case 0xED: fpu_push(cpu, 0.69314718055994530942L); break; /* FLDLN2 */
                case 0xEE: fpu_push(cpu, 0.0L); break; /* FLDZ */
                case 0xF0: fpu_setst(cpu, 0, powl(2.0L, ST(cpu, 0)) - 1.0L); break; /* F2XM1 */
                case 0xF1: { long double y = ST(cpu, 1); fpu_setst(cpu, 1, y * log2l(ST(cpu, 0))); fpu_pop(cpu); break; } /* FYL2X */
                case 0xF2: { long double t = tanl(ST(cpu, 0)); fpu_setst(cpu, 0, t); fpu_push(cpu, 1.0L); break; } /* FPTAN */
                case 0xF3: { long double r = atan2l(ST(cpu, 1), ST(cpu, 0)); fpu_pop(cpu); fpu_setst(cpu, 0, r); break; } /* FPATAN */
                case 0xF4: { long double v = ST(cpu, 0); long double e = floorl(log2l(fabsl(v))); long double mant = v / powl(2.0L, e); fpu_setst(cpu, 0, e); fpu_push(cpu, mant); break; } /* FXTRACT */
                case 0xF5: case 0xF8: { long double r = fmodl(ST(cpu, 0), ST(cpu, 1)); cpu->x87.sw &= ~SW_C2; fpu_setst(cpu, 0, r); break; } /* FPREM1/FPREM */
                case 0xF6: SET_TOP(cpu, (FTOP(cpu) - 1u) & 7u); break; /* FDECSTP */
                case 0xF7: SET_TOP(cpu, (FTOP(cpu) + 1u) & 7u); break; /* FINCSTP */
                case 0xF9: { long double y = ST(cpu, 1); fpu_setst(cpu, 1, y * log2l(ST(cpu, 0) + 1.0L)); fpu_pop(cpu); break; } /* FYL2XP1 */
                case 0xFA: fpu_setst(cpu, 0, fpu_prec(cpu, sqrtl(ST(cpu, 0)))); break; /* FSQRT */
                case 0xFB: { long double s = sinl(ST(cpu, 0)), c = cosl(ST(cpu, 0)); fpu_setst(cpu, 0, s); fpu_push(cpu, c); break; } /* FSINCOS */
                case 0xFC: fpu_setst(cpu, 0, fpu_round_int(cpu, ST(cpu, 0))); break; /* FRNDINT */
                case 0xFD: { long double r = ST(cpu, 0) * powl(2.0L, truncl(ST(cpu, 1))); fpu_setst(cpu, 0, r); break; } /* FSCALE */
                case 0xFE: fpu_setst(cpu, 0, sinl(ST(cpu, 0))); break; /* FSIN */
                case 0xFF: fpu_setst(cpu, 0, cosl(ST(cpu, 0))); break; /* FCOS */
                default: break;
            }
        }
        break;

    case 0xDA:
        if (is_mem) {
            long double b = (long double)(s32)i386_read32(cpu, addr); /* m32int */
            if (reg == 2) { fpu_compare(cpu, ST(cpu, 0), b); }
            else if (reg == 3) { fpu_compare(cpu, ST(cpu, 0), b); fpu_pop(cpu); }
            else fpu_setst(cpu, 0, fpu_arith(cpu, (int)reg, ST(cpu, 0), b));
        } else if (modrm == 0xE9) { /* FUCOMPP */
            fpu_compare(cpu, ST(cpu, 0), ST(cpu, 1)); fpu_pop(cpu); fpu_pop(cpu);
        } /* FCMOVcc: ignored */
        break;

    case 0xDB:
        if (is_mem) {
            switch (reg) {
                case 0: fpu_push(cpu, (long double)(s32)i386_read32(cpu, addr)); break; /* FILD m32 */
                case 1: i386_write32(cpu, addr, (u32)(s32)fpu_to_i64(cpu, ST(cpu, 0))); fpu_pop(cpu); break; /* FISTTP m32 */
                case 2: i386_write32(cpu, addr, (u32)(s32)fpu_to_i64(cpu, ST(cpu, 0))); break; /* FIST m32 */
                case 3: i386_write32(cpu, addr, (u32)(s32)fpu_to_i64(cpu, ST(cpu, 0))); fpu_pop(cpu); break; /* FISTP m32 */
                case 5: fpu_push(cpu, ld_f80(cpu, addr)); break; /* FLD m80 */
                case 7: st_f80(cpu, addr, ST(cpu, 0)); fpu_pop(cpu); break; /* FSTP m80 */
            }
        } else switch (modrm) {
            case 0xE2: cpu->x87.sw &= ~0xFFu; break; /* FNCLEX */
            case 0xE3: fpu_reset(cpu); break;        /* FNINIT */
            case 0xE0: case 0xE1: case 0xE4: break;   /* FNENI/FNDISI/FNSETPM */
            default:
                if (modrm >= 0xF0) { fpu_compare(cpu, ST(cpu, 0), ST(cpu, rm)); } /* FCOMI (flags to sw) */
                break;
        }
        break;

    case 0xDC:
        if (is_mem) {
            long double b = ld_f64(cpu, addr);
            if (reg == 2) { fpu_compare(cpu, ST(cpu, 0), b); }
            else if (reg == 3) { fpu_compare(cpu, ST(cpu, 0), b); fpu_pop(cpu); }
            else fpu_setst(cpu, 0, fpu_arith(cpu, (int)reg, ST(cpu, 0), b));
        } else {
            long double a = ST(cpu, rm), b = ST(cpu, 0);
            if (reg == 2 || reg == 3) { fpu_compare(cpu, ST(cpu, 0), ST(cpu, rm)); if (reg == 3) fpu_pop(cpu); }
            else fpu_setst(cpu, (int)rm, fpu_arith(cpu, fpu_dcde_op(reg), a, b));
        }
        break;

    case 0xDD:
        if (is_mem) {
            switch (reg) {
                case 0: fpu_push(cpu, ld_f64(cpu, addr)); break;      /* FLD m64 */
                case 1: st_f64(cpu, addr, (long double)fpu_to_i64(cpu, ST(cpu, 0))); fpu_pop(cpu); break; /* FISTTP m64 */
                case 2: st_f64(cpu, addr, ST(cpu, 0)); break;         /* FST m64 */
                case 3: st_f64(cpu, addr, ST(cpu, 0)); fpu_pop(cpu); break; /* FSTP m64 */
                case 7: i386_write16(cpu, addr, cpu->x87.sw); break;  /* FNSTSW m16 */
                case 4: case 6: break; /* FRSTOR/FNSAVE: ignore */
            }
        } else {
            if (modrm >= 0xC0 && modrm <= 0xC7) tag_set(cpu, (FTOP(cpu) + rm) & 7u, 3u); /* FFREE */
            else if (modrm >= 0xD0 && modrm <= 0xD7) fpu_setst(cpu, (int)rm, ST(cpu, 0)); /* FST ST(i) */
            else if (modrm >= 0xD8 && modrm <= 0xDF) { fpu_setst(cpu, (int)rm, ST(cpu, 0)); fpu_pop(cpu); } /* FSTP ST(i) */
            else if (modrm >= 0xE0 && modrm <= 0xE7) fpu_compare(cpu, ST(cpu, 0), ST(cpu, rm)); /* FUCOM */
            else if (modrm >= 0xE8 && modrm <= 0xEF) { fpu_compare(cpu, ST(cpu, 0), ST(cpu, rm)); fpu_pop(cpu); } /* FUCOMP */
        }
        break;

    case 0xDE:
        if (is_mem) {
            long double b = (long double)(s16)i386_read16(cpu, addr); /* m16int */
            if (reg == 2) { fpu_compare(cpu, ST(cpu, 0), b); }
            else if (reg == 3) { fpu_compare(cpu, ST(cpu, 0), b); fpu_pop(cpu); }
            else fpu_setst(cpu, 0, fpu_arith(cpu, (int)reg, ST(cpu, 0), b));
        } else {
            if (modrm == 0xD9) { fpu_compare(cpu, ST(cpu, 0), ST(cpu, 1)); fpu_pop(cpu); fpu_pop(cpu); } /* FCOMPP */
            else {
                long double a = ST(cpu, rm), b = ST(cpu, 0);
                fpu_setst(cpu, (int)rm, fpu_arith(cpu, fpu_dcde_op(reg), a, b));
                fpu_pop(cpu);
            }
        }
        break;

    case 0xDF:
        if (is_mem) {
            switch (reg) {
                case 0: fpu_push(cpu, (long double)(s16)i386_read16(cpu, addr)); break; /* FILD m16 */
                case 2: i386_write16(cpu, addr, (u16)(s16)fpu_to_i64(cpu, ST(cpu, 0))); break; /* FIST m16 */
                case 3: i386_write16(cpu, addr, (u16)(s16)fpu_to_i64(cpu, ST(cpu, 0))); fpu_pop(cpu); break; /* FISTP m16 */
                case 5: fpu_push(cpu, (long double)(s64)((u64)i386_read32(cpu, addr) | ((u64)i386_read32(cpu, addr + 4) << 32))); break; /* FILD m64 */
                case 7: { s64 v = fpu_to_i64(cpu, ST(cpu, 0)); i386_write32(cpu, addr, (u32)v); i386_write32(cpu, addr + 4, (u32)((u64)v >> 32)); fpu_pop(cpu); break; } /* FISTP m64 */
            }
        } else if (modrm == 0xE0) { /* FNSTSW AX */
            cpu->regs.eax = (cpu->regs.eax & 0xFFFF0000u) | cpu->x87.sw;
        } else if (modrm >= 0xE8) { /* FUCOMIP/FCOMIP */
            fpu_compare(cpu, ST(cpu, 0), ST(cpu, rm)); fpu_pop(cpu);
        }
        break;
    }
}
