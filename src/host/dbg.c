#include "host/dbg.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ================= disassembler =================
   Intel syntax, 16- and 32-bit modes.  Coverage is the integer/control
   subset the emulator's interpreter implements; anything else decodes as
   "(bad)" with a length of one so callers can keep walking. */

static const char *R8[8]  = {"al","cl","dl","bl","ah","ch","dh","bh"};
static const char *R16[8] = {"ax","cx","dx","bx","sp","bp","si","di"};
static const char *R32[8] = {"eax","ecx","edx","ebx","esp","ebp","esi","edi"};
static const char *SREG[8]= {"es","cs","ss","ds","fs","gs","?6","?7"};
static const char *MEM16[8]={"bx+si","bx+di","bp+si","bp+di","si","di","bp","bx"};

enum OpKind {
    A_NONE=0,
    A_Eb, A_Ev, A_Ew, A_Gb, A_Gv, A_Sw, A_M,
    A_Ib, A_Ibs, A_Iz, A_Iv, A_Iw,
    A_Jb, A_Jz, A_Ob, A_Ov, A_Ap,
    A_AL, A_eAX, A_CL, A_DX, A_ONE,
    A_RB, A_RV,          /* register taken from the low 3 opcode bits */
    A_Cd, A_Rd,
};

typedef struct { const char *name; u8 a, b, c; } OpEntry;

static const OpEntry ONE_BYTE[256] = {
/*00*/ {"add",A_Eb,A_Gb,0},{"add",A_Ev,A_Gv,0},{"add",A_Gb,A_Eb,0},{"add",A_Gv,A_Ev,0},
       {"add",A_AL,A_Ib,0},{"add",A_eAX,A_Iz,0},{"push",A_NONE,0,0},{"pop",A_NONE,0,0},
/*08*/ {"or",A_Eb,A_Gb,0},{"or",A_Ev,A_Gv,0},{"or",A_Gb,A_Eb,0},{"or",A_Gv,A_Ev,0},
       {"or",A_AL,A_Ib,0},{"or",A_eAX,A_Iz,0},{"push",A_NONE,0,0},{"(0f)",A_NONE,0,0},
/*10*/ {"adc",A_Eb,A_Gb,0},{"adc",A_Ev,A_Gv,0},{"adc",A_Gb,A_Eb,0},{"adc",A_Gv,A_Ev,0},
       {"adc",A_AL,A_Ib,0},{"adc",A_eAX,A_Iz,0},{"push",A_NONE,0,0},{"pop",A_NONE,0,0},
/*18*/ {"sbb",A_Eb,A_Gb,0},{"sbb",A_Ev,A_Gv,0},{"sbb",A_Gb,A_Eb,0},{"sbb",A_Gv,A_Ev,0},
       {"sbb",A_AL,A_Ib,0},{"sbb",A_eAX,A_Iz,0},{"push",A_NONE,0,0},{"pop",A_NONE,0,0},
/*20*/ {"and",A_Eb,A_Gb,0},{"and",A_Ev,A_Gv,0},{"and",A_Gb,A_Eb,0},{"and",A_Gv,A_Ev,0},
       {"and",A_AL,A_Ib,0},{"and",A_eAX,A_Iz,0},{NULL,0,0,0},{"daa",A_NONE,0,0},
/*28*/ {"sub",A_Eb,A_Gb,0},{"sub",A_Ev,A_Gv,0},{"sub",A_Gb,A_Eb,0},{"sub",A_Gv,A_Ev,0},
       {"sub",A_AL,A_Ib,0},{"sub",A_eAX,A_Iz,0},{NULL,0,0,0},{"das",A_NONE,0,0},
/*30*/ {"xor",A_Eb,A_Gb,0},{"xor",A_Ev,A_Gv,0},{"xor",A_Gb,A_Eb,0},{"xor",A_Gv,A_Ev,0},
       {"xor",A_AL,A_Ib,0},{"xor",A_eAX,A_Iz,0},{NULL,0,0,0},{"aaa",A_NONE,0,0},
/*38*/ {"cmp",A_Eb,A_Gb,0},{"cmp",A_Ev,A_Gv,0},{"cmp",A_Gb,A_Eb,0},{"cmp",A_Gv,A_Ev,0},
       {"cmp",A_AL,A_Ib,0},{"cmp",A_eAX,A_Iz,0},{NULL,0,0,0},{"aas",A_NONE,0,0},
/*40*/ {"inc",A_RV,0,0},{"inc",A_RV,0,0},{"inc",A_RV,0,0},{"inc",A_RV,0,0},
       {"inc",A_RV,0,0},{"inc",A_RV,0,0},{"inc",A_RV,0,0},{"inc",A_RV,0,0},
/*48*/ {"dec",A_RV,0,0},{"dec",A_RV,0,0},{"dec",A_RV,0,0},{"dec",A_RV,0,0},
       {"dec",A_RV,0,0},{"dec",A_RV,0,0},{"dec",A_RV,0,0},{"dec",A_RV,0,0},
/*50*/ {"push",A_RV,0,0},{"push",A_RV,0,0},{"push",A_RV,0,0},{"push",A_RV,0,0},
       {"push",A_RV,0,0},{"push",A_RV,0,0},{"push",A_RV,0,0},{"push",A_RV,0,0},
/*58*/ {"pop",A_RV,0,0},{"pop",A_RV,0,0},{"pop",A_RV,0,0},{"pop",A_RV,0,0},
       {"pop",A_RV,0,0},{"pop",A_RV,0,0},{"pop",A_RV,0,0},{"pop",A_RV,0,0},
/*60*/ {"pusha",A_NONE,0,0},{"popa",A_NONE,0,0},{"bound",A_Gv,A_M,0},{"arpl",A_Ew,A_Gv,0},
       {NULL,0,0,0},{NULL,0,0,0},{NULL,0,0,0},{NULL,0,0,0},
/*68*/ {"push",A_Iz,0,0},{"imul",A_Gv,A_Ev,A_Iz},{"push",A_Ibs,0,0},{"imul",A_Gv,A_Ev,A_Ibs},
       {"insb",A_NONE,0,0},{"insd",A_NONE,0,0},{"outsb",A_NONE,0,0},{"outsd",A_NONE,0,0},
/*70*/ {"jo",A_Jb,0,0},{"jno",A_Jb,0,0},{"jb",A_Jb,0,0},{"jae",A_Jb,0,0},
       {"je",A_Jb,0,0},{"jne",A_Jb,0,0},{"jbe",A_Jb,0,0},{"ja",A_Jb,0,0},
/*78*/ {"js",A_Jb,0,0},{"jns",A_Jb,0,0},{"jp",A_Jb,0,0},{"jnp",A_Jb,0,0},
       {"jl",A_Jb,0,0},{"jge",A_Jb,0,0},{"jle",A_Jb,0,0},{"jg",A_Jb,0,0},
/*80*/ {"(g1)",A_Eb,A_Ib,0},{"(g1)",A_Ev,A_Iz,0},{"(g1)",A_Eb,A_Ib,0},{"(g1)",A_Ev,A_Ibs,0},
       {"test",A_Eb,A_Gb,0},{"test",A_Ev,A_Gv,0},{"xchg",A_Eb,A_Gb,0},{"xchg",A_Ev,A_Gv,0},
/*88*/ {"mov",A_Eb,A_Gb,0},{"mov",A_Ev,A_Gv,0},{"mov",A_Gb,A_Eb,0},{"mov",A_Gv,A_Ev,0},
       {"mov",A_Ew,A_Sw,0},{"lea",A_Gv,A_M,0},{"mov",A_Sw,A_Ew,0},{"pop",A_Ev,0,0},
/*90*/ {"nop",A_NONE,0,0},{"xchg",A_eAX,A_RV,0},{"xchg",A_eAX,A_RV,0},{"xchg",A_eAX,A_RV,0},
       {"xchg",A_eAX,A_RV,0},{"xchg",A_eAX,A_RV,0},{"xchg",A_eAX,A_RV,0},{"xchg",A_eAX,A_RV,0},
/*98*/ {"cwde",A_NONE,0,0},{"cdq",A_NONE,0,0},{"call",A_Ap,0,0},{"wait",A_NONE,0,0},
       {"pushf",A_NONE,0,0},{"popf",A_NONE,0,0},{"sahf",A_NONE,0,0},{"lahf",A_NONE,0,0},
/*a0*/ {"mov",A_AL,A_Ob,0},{"mov",A_eAX,A_Ov,0},{"mov",A_Ob,A_AL,0},{"mov",A_Ov,A_eAX,0},
       {"movsb",A_NONE,0,0},{"movsd",A_NONE,0,0},{"cmpsb",A_NONE,0,0},{"cmpsd",A_NONE,0,0},
/*a8*/ {"test",A_AL,A_Ib,0},{"test",A_eAX,A_Iz,0},{"stosb",A_NONE,0,0},{"stosd",A_NONE,0,0},
       {"lodsb",A_NONE,0,0},{"lodsd",A_NONE,0,0},{"scasb",A_NONE,0,0},{"scasd",A_NONE,0,0},
/*b0*/ {"mov",A_RB,A_Ib,0},{"mov",A_RB,A_Ib,0},{"mov",A_RB,A_Ib,0},{"mov",A_RB,A_Ib,0},
       {"mov",A_RB,A_Ib,0},{"mov",A_RB,A_Ib,0},{"mov",A_RB,A_Ib,0},{"mov",A_RB,A_Ib,0},
/*b8*/ {"mov",A_RV,A_Iv,0},{"mov",A_RV,A_Iv,0},{"mov",A_RV,A_Iv,0},{"mov",A_RV,A_Iv,0},
       {"mov",A_RV,A_Iv,0},{"mov",A_RV,A_Iv,0},{"mov",A_RV,A_Iv,0},{"mov",A_RV,A_Iv,0},
/*c0*/ {"(g2)",A_Eb,A_Ib,0},{"(g2)",A_Ev,A_Ib,0},{"ret",A_Iw,0,0},{"ret",A_NONE,0,0},
       {"les",A_Gv,A_M,0},{"lds",A_Gv,A_M,0},{"mov",A_Eb,A_Ib,0},{"mov",A_Ev,A_Iz,0},
/*c8*/ {"enter",A_Iw,A_Ib,0},{"leave",A_NONE,0,0},{"retf",A_Iw,0,0},{"retf",A_NONE,0,0},
       {"int3",A_NONE,0,0},{"int",A_Ib,0,0},{"into",A_NONE,0,0},{"iret",A_NONE,0,0},
/*d0*/ {"(g2)",A_Eb,A_ONE,0},{"(g2)",A_Ev,A_ONE,0},{"(g2)",A_Eb,A_CL,0},{"(g2)",A_Ev,A_CL,0},
       {"aam",A_Ib,0,0},{"aad",A_Ib,0,0},{NULL,0,0,0},{"xlat",A_NONE,0,0},
/*d8*/ {"esc",A_Ev,0,0},{"esc",A_Ev,0,0},{"esc",A_Ev,0,0},{"esc",A_Ev,0,0},
       {"esc",A_Ev,0,0},{"esc",A_Ev,0,0},{"esc",A_Ev,0,0},{"esc",A_Ev,0,0},
/*e0*/ {"loopne",A_Jb,0,0},{"loope",A_Jb,0,0},{"loop",A_Jb,0,0},{"jcxz",A_Jb,0,0},
       {"in",A_AL,A_Ib,0},{"in",A_eAX,A_Ib,0},{"out",A_Ib,A_AL,0},{"out",A_Ib,A_eAX,0},
/*e8*/ {"call",A_Jz,0,0},{"jmp",A_Jz,0,0},{"jmp",A_Ap,0,0},{"jmp",A_Jb,0,0},
       {"in",A_AL,A_DX,0},{"in",A_eAX,A_DX,0},{"out",A_DX,A_AL,0},{"out",A_DX,A_eAX,0},
/*f0*/ {NULL,0,0,0},{"icebp",A_NONE,0,0},{NULL,0,0,0},{NULL,0,0,0},
       {"hlt",A_NONE,0,0},{"cmc",A_NONE,0,0},{"(g3)",A_Eb,0,0},{"(g3)",A_Ev,0,0},
/*f8*/ {"clc",A_NONE,0,0},{"stc",A_NONE,0,0},{"cli",A_NONE,0,0},{"sti",A_NONE,0,0},
       {"cld",A_NONE,0,0},{"std",A_NONE,0,0},{"(g4)",A_Eb,0,0},{"(g5)",A_Ev,0,0},
};

static const char *G1[8] = {"add","or","adc","sbb","and","sub","xor","cmp"};
static const char *G2[8] = {"rol","ror","rcl","rcr","shl","shr","sal","sar"};
static const char *G3[8] = {"test","test","not","neg","mul","imul","div","idiv"};
static const char *G4[8] = {"inc","dec","?","?","?","?","?","?"};
static const char *G5[8] = {"inc","dec","call","callf","jmp","jmpf","push","?"};
static const char *CC[16]= {"o","no","b","ae","e","ne","be","a","s","ns","p","np","l","ge","le","g"};

/* Segment-override and push/pop-sreg opcodes share the 0x06/0x0E/... slots;
   naming them from the table would need per-entry register text, so they are
   special-cased in the decoder instead. */
static const char *push_pop_sreg(u8 op){
    switch(op){
        case 0x06: return "es"; case 0x07: return "es";
        case 0x0E: return "cs";
        case 0x16: return "ss"; case 0x17: return "ss";
        case 0x1E: return "ds"; case 0x1F: return "ds";
        default: return NULL;
    }
}

typedef struct {
    const u8 *mem;
    u32 size;
    u32 addr;
    u32 pos;
    int op32;             /* operand size is 32 bit */
    int ad32;             /* address size is 32 bit */
    const char *seg;      /* active segment override, or NULL */
    u8 modrm;
    int have_modrm;
    u8 rm_mod, rm_rm;
    char rm_text[64];
} Ctx;

static u8 fetch8(Ctx *c){
    u32 a = (c->addr + c->pos) % (c->size ? c->size : 1u);
    c->pos++;
    return c->mem[a];
}
static u16 fetch16(Ctx *c){ u16 v = fetch8(c); return (u16)(v | ((u16)fetch8(c)<<8)); }
static u32 fetch32(Ctx *c){ u32 v = fetch16(c); return v | ((u32)fetch16(c)<<16); }

static const char **reg_table(const Ctx *c){ return c->op32 ? R32 : R16; }

static void append(char *dst, size_t cap, const char *src){
    size_t n = strlen(dst);
    snprintf(dst+n, cap-n, "%s", src);
}

static void hexnum(char *out, size_t cap, u32 v){
    if(v < 10) snprintf(out,cap,"%u",v);
    else snprintf(out,cap,"0x%x",v);
}

/* Builds the r/m operand text into c->rm_text and consumes displacement. */
static void decode_modrm(Ctx *c, int byte_op){
    if(c->have_modrm) return;
    c->modrm = fetch8(c);
    c->have_modrm = 1;

    unsigned mod = c->modrm >> 6, rm = c->modrm & 7;
    c->rm_mod = (u8)mod;
    c->rm_rm = (u8)rm;
    if(mod == 3){
        const char **t = byte_op ? R8 : reg_table(c);
        snprintf(c->rm_text,sizeof(c->rm_text),"%s",t[rm]);
        return;
    }

    char base[48] = "";
    i32 disp = 0;
    int have_disp = 0;

    if(!c->ad32){
        if(mod == 0 && rm == 6){
            snprintf(base,sizeof(base),"0x%x",fetch16(c));
        } else {
            snprintf(base,sizeof(base),"%s",MEM16[rm]);
            if(mod == 1){ disp = (i8)fetch8(c); have_disp = 1; }
            else if(mod == 2){ disp = (i16)fetch16(c); have_disp = 1; }
        }
    } else {
        if(rm == 4){
            u8 sib = fetch8(c);
            unsigned scale = 1u << (sib >> 6), idx = (sib>>3)&7, b = sib & 7;
            if(b == 5 && mod == 0) snprintf(base,sizeof(base),"0x%x",fetch32(c));
            else snprintf(base,sizeof(base),"%s",R32[b]);
            if(idx != 4){
                char tmp[32];
                snprintf(tmp,sizeof(tmp),"+%s*%u",R32[idx],scale);
                append(base,sizeof(base),tmp);
            }
        } else if(mod == 0 && rm == 5){
            snprintf(base,sizeof(base),"0x%x",fetch32(c));
        } else {
            snprintf(base,sizeof(base),"%s",R32[rm]);
        }
        if(mod == 1){ disp = (i8)fetch8(c); have_disp = 1; }
        else if(mod == 2){ disp = (i32)fetch32(c); have_disp = 1; }
    }

    char disp_text[24] = "";
    if(have_disp && disp){
        if(disp < 0) snprintf(disp_text,sizeof(disp_text),"-0x%x",(unsigned)(-disp));
        else snprintf(disp_text,sizeof(disp_text),"+0x%x",(unsigned)disp);
    }

    snprintf(c->rm_text,sizeof(c->rm_text),"%s[%s%s]",
             c->seg ? c->seg : "", base, disp_text);
    if(c->seg){
        char tmp[64];
        snprintf(tmp,sizeof(tmp),"%s:[%s%s]",c->seg,base,disp_text);
        snprintf(c->rm_text,sizeof(c->rm_text),"%s",tmp);
    }
}

static void operand(Ctx *c, enum OpKind kind, u8 opcode, char *out, size_t cap){
    out[0] = 0;
    unsigned reg = c->have_modrm ? (unsigned)((c->modrm >> 3) & 7) : 0;

    switch(kind){
        case A_Eb: case A_Ev: case A_Ew: case A_M: {
            decode_modrm(c, kind == A_Eb);
            /* A register r/m is named by the operand's own width, not by
               whichever operand happened to decode the modrm byte first
               (movzx eax, bl reaches here after Gv already decoded it). */
            if(c->rm_mod == 3){
                const char **t = kind == A_Eb ? R8 : (kind == A_Ew ? R16 : reg_table(c));
                snprintf(out,cap,"%s",t[c->rm_rm]);
                break;
            }
            snprintf(out,cap,"%s",c->rm_text);
            break;
        }
        case A_Gb: decode_modrm(c,1); reg=(c->modrm>>3)&7; snprintf(out,cap,"%s",R8[reg]); break;
        case A_Gv: decode_modrm(c,0); reg=(c->modrm>>3)&7; snprintf(out,cap,"%s",reg_table(c)[reg]); break;
        case A_Sw: decode_modrm(c,0); reg=(c->modrm>>3)&7; snprintf(out,cap,"%s",SREG[reg]); break;
        case A_Cd: decode_modrm(c,0); reg=(c->modrm>>3)&7; snprintf(out,cap,"cr%u",reg); break;
        case A_Rd: decode_modrm(c,0); snprintf(out,cap,"%s",R32[c->modrm & 7]); break;
        case A_Ib: hexnum(out,cap,fetch8(c)); break;
        case A_Ibs: {
            i32 v = (i8)fetch8(c);
            if(v < 0) snprintf(out,cap,"-0x%x",(unsigned)(-v));
            else hexnum(out,cap,(u32)v);
            break;
        }
        case A_Iw: hexnum(out,cap,fetch16(c)); break;
        case A_Iz: hexnum(out,cap,c->op32 ? fetch32(c) : fetch16(c)); break;
        case A_Iv: hexnum(out,cap,c->op32 ? fetch32(c) : fetch16(c)); break;
        case A_Jb: {
            i32 rel = (i8)fetch8(c);
            snprintf(out,cap,"0x%x",(unsigned)(c->addr + c->pos + rel));
            break;
        }
        case A_Jz: {
            i32 rel = c->op32 ? (i32)fetch32(c) : (i16)fetch16(c);
            snprintf(out,cap,"0x%x",(unsigned)(c->addr + c->pos + rel));
            break;
        }
        case A_Ob: case A_Ov: {
            u32 off = c->ad32 ? fetch32(c) : fetch16(c);
            snprintf(out,cap,"%s[0x%x]",c->seg?"":"",off);
            if(c->seg) snprintf(out,cap,"%s:[0x%x]",c->seg,off);
            break;
        }
        case A_Ap: {
            u32 off = c->op32 ? fetch32(c) : fetch16(c);
            u16 seg = fetch16(c);
            snprintf(out,cap,"0x%x:0x%x",seg,off);
            break;
        }
        case A_AL: snprintf(out,cap,"al"); break;
        case A_eAX: snprintf(out,cap,"%s",reg_table(c)[0]); break;
        case A_CL: snprintf(out,cap,"cl"); break;
        case A_DX: snprintf(out,cap,"dx"); break;
        case A_ONE: snprintf(out,cap,"1"); break;
        case A_RB: snprintf(out,cap,"%s",R8[opcode & 7]); break;
        case A_RV: snprintf(out,cap,"%s",reg_table(c)[opcode & 7]); break;
        default: break;
    }
}

static void disasm_0f(Ctx *c, char *text, size_t cap){
    u8 op = fetch8(c);
    char a[64], b[64];

    if(op >= 0x80 && op <= 0x8f){
        operand(c,A_Jz,op,a,sizeof(a));
        snprintf(text,cap,"j%s %s",CC[op & 15],a);
        return;
    }
    if(op >= 0x90 && op <= 0x9f){
        operand(c,A_Eb,op,a,sizeof(a));
        snprintf(text,cap,"set%s %s",CC[op & 15],a);
        return;
    }
    if(op >= 0x40 && op <= 0x4f){
        operand(c,A_Gv,op,a,sizeof(a)); operand(c,A_Ev,op,b,sizeof(b));
        snprintf(text,cap,"cmov%s %s, %s",CC[op & 15],a,b);
        return;
    }

    switch(op){
        case 0x20: operand(c,A_Rd,op,a,sizeof(a)); operand(c,A_Cd,op,b,sizeof(b));
                   snprintf(text,cap,"mov %s, %s",a,b); return;
        case 0x22: operand(c,A_Rd,op,a,sizeof(a)); operand(c,A_Cd,op,b,sizeof(b));
                   snprintf(text,cap,"mov %s, %s",b,a); return;
        case 0xA2: snprintf(text,cap,"cpuid"); return;
        case 0x31: snprintf(text,cap,"rdtsc"); return;
        case 0x0B: snprintf(text,cap,"ud2"); return;
        case 0xA0: snprintf(text,cap,"push fs"); return;
        case 0xA1: snprintf(text,cap,"pop fs"); return;
        case 0xA8: snprintf(text,cap,"push gs"); return;
        case 0xA9: snprintf(text,cap,"pop gs"); return;
        case 0xC8: case 0xC9: case 0xCA: case 0xCB:
        case 0xCC: case 0xCD: case 0xCE: case 0xCF:
            snprintf(text,cap,"bswap %s",R32[op & 7]); return;
    }

    static const struct { u8 op; const char *name; u8 a, b; } TWO[] = {
        {0x00,"(g6)",A_Ew,0},   {0x01,"(g7)",A_M,0},
        {0x02,"lar",A_Gv,A_Ew}, {0x03,"lsl",A_Gv,A_Ew},
        {0xA3,"bt",A_Ev,A_Gv},  {0xAB,"bts",A_Ev,A_Gv},
        {0xB3,"btr",A_Ev,A_Gv}, {0xBB,"btc",A_Ev,A_Gv},
        {0xBC,"bsf",A_Gv,A_Ev}, {0xBD,"bsr",A_Gv,A_Ev},
        {0xAF,"imul",A_Gv,A_Ev},
        {0xB6,"movzx",A_Gv,A_Eb},{0xB7,"movzx",A_Gv,A_Ew},
        {0xBE,"movsx",A_Gv,A_Eb},{0xBF,"movsx",A_Gv,A_Ew},
        {0xA4,"shld",A_Ev,A_Gv},{0xAC,"shrd",A_Ev,A_Gv},
        {0xA5,"shld",A_Ev,A_Gv},{0xAD,"shrd",A_Ev,A_Gv},
        {0xB2,"lss",A_Gv,A_M},  {0xB4,"lfs",A_Gv,A_M}, {0xB5,"lgs",A_Gv,A_M},
        {0xC0,"xadd",A_Eb,A_Gb},{0xC1,"xadd",A_Ev,A_Gv},
        {0xB0,"cmpxchg",A_Eb,A_Gb},{0xB1,"cmpxchg",A_Ev,A_Gv},
    };
    for(size_t i=0;i<sizeof(TWO)/sizeof(TWO[0]);i++){
        if(TWO[i].op != op) continue;
        operand(c,TWO[i].a,op,a,sizeof(a));
        operand(c,TWO[i].b,op,b,sizeof(b));
        if(b[0]) snprintf(text,cap,"%s %s, %s",TWO[i].name,a,b);
        else snprintf(text,cap,"%s %s",TWO[i].name,a);
        /* shld/shrd with an immediate count take one more byte. */
        if(op == 0xA4 || op == 0xAC){
            char imm[24];
            operand(c,A_Ib,op,imm,sizeof(imm));
            size_t n = strlen(text);
            snprintf(text+n,cap-n,", %s",imm);
        } else if(op == 0xA5 || op == 0xAD){
            size_t n = strlen(text);
            snprintf(text+n,cap-n,", cl");
        }
        return;
    }

    snprintf(text,cap,"(bad 0f %02x)",op);
}

unsigned dbg_disasm(const u8 *mem, u32 mem_size, u32 addr, enum DbgBits bits, DbgInsn *out){
    if(!mem || !out || !mem_size) return 1;

    Ctx c;
    memset(&c,0,sizeof(c));
    c.mem = mem; c.size = mem_size; c.addr = addr;
    c.op32 = c.ad32 = (bits == DBG_BITS_32);

    char text[DBG_INSN_TEXT_MAX] = "";
    const char *rep = NULL;
    int lock = 0;

    /* Prefixes. */
    for(;;){
        u8 p = mem[(addr + c.pos) % mem_size];
        if(p == 0x66){ c.op32 = !c.op32; c.pos++; continue; }
        if(p == 0x67){ c.ad32 = !c.ad32; c.pos++; continue; }
        if(p == 0xF0){ lock = 1; c.pos++; continue; }
        if(p == 0xF2){ rep = "repne "; c.pos++; continue; }
        if(p == 0xF3){ rep = "rep "; c.pos++; continue; }
        if(p == 0x2E){ c.seg = "cs"; c.pos++; continue; }
        if(p == 0x36){ c.seg = "ss"; c.pos++; continue; }
        if(p == 0x3E){ c.seg = "ds"; c.pos++; continue; }
        if(p == 0x26){ c.seg = "es"; c.pos++; continue; }
        if(p == 0x64){ c.seg = "fs"; c.pos++; continue; }
        if(p == 0x65){ c.seg = "gs"; c.pos++; continue; }
        break;
    }

    u8 op = fetch8(&c);
    if(op == 0x0F){
        disasm_0f(&c,text,sizeof(text));
    } else {
        const char *sreg = push_pop_sreg(op);
        const OpEntry *e = &ONE_BYTE[op];

        if(sreg){
            snprintf(text,sizeof(text),"%s %s",(op & 1) ? "pop" : "push",sreg);
        } else if(!e->name){
            snprintf(text,sizeof(text),"(bad %02x)",op);
        } else {
            const char *name = e->name;
            char a[64]="", b[64]="", d[64]="";

            /* Opcode groups take their mnemonic from the modrm reg field. */
            if(name[0] == '('){
                decode_modrm(&c, op==0x80||op==0x82||op==0xC0||op==0xD0||op==0xD2||op==0xF6||op==0xFE);
                unsigned reg = (c.modrm >> 3) & 7;
                switch(name[2]){
                    case '1': name = G1[reg]; break;
                    case '2': name = G2[reg]; break;
                    case '3': name = G3[reg]; break;
                    case '4': name = G4[reg]; break;
                    case '5': name = G5[reg]; break;
                    default: break;
                }
                /* F6/F7 /0 and /1 are test with an immediate; /2../7 take none. */
                if((op == 0xF6 || op == 0xF7) && reg >= 2){
                    operand(&c,e->a,op,a,sizeof(a));
                    snprintf(text,sizeof(text),"%s %s",name,a);
                    goto emit;
                }
                if(op == 0xF6){ operand(&c,A_Eb,op,a,sizeof(a)); operand(&c,A_Ib,op,b,sizeof(b));
                                snprintf(text,sizeof(text),"%s %s, %s",name,a,b); goto emit; }
                if(op == 0xF7){ operand(&c,A_Ev,op,a,sizeof(a)); operand(&c,A_Iz,op,b,sizeof(b));
                                snprintf(text,sizeof(text),"%s %s, %s",name,a,b); goto emit; }
            }

            operand(&c,e->a,op,a,sizeof(a));
            operand(&c,e->b,op,b,sizeof(b));
            operand(&c,e->c,op,d,sizeof(d));
            if(d[0]) snprintf(text,sizeof(text),"%s %s, %s, %s",name,a,b,d);
            else if(b[0]) snprintf(text,sizeof(text),"%s %s, %s",name,a,b);
            else if(a[0]) snprintf(text,sizeof(text),"%s %s",name,a);
            else snprintf(text,sizeof(text),"%s",name);
        }
    }

emit:
    out->addr = addr;
    out->len = (u8)(c.pos > 15 ? 15 : c.pos);
    for(unsigned i=0;i<out->len;i++) out->bytes[i] = mem[(addr+i) % mem_size];
    snprintf(out->text,sizeof(out->text),"%s%s%s",lock?"lock ":"",rep?rep:"",text);
    return out->len ? out->len : 1u;
}

/* ================= assembler =================
   A patching aid, not a full assembler: it covers the forms that come up
   when hand-editing guest code (flag/no-operand ops, int, near jumps and
   calls, push/pop, and reg/immediate ALU and mov). */

static void asm_err(char *err, size_t cap, const char *fmt, const char *arg){
    if(err && cap) snprintf(err,cap,fmt,arg);
}

static int reg_index(const char *s, const char **table){
    for(int i=0;i<8;i++) if(strcmp(s,table[i]) == 0) return i;
    return -1;
}

static int parse_num(const char *s, u32 *out){
    if(!s || !*s) return 0;
    char *end = NULL;
    int neg = *s == '-';
    if(neg) s++;
    unsigned long v = strtoul(s, &end, 0);
    if(end == s || (end && *end)) return 0;
    *out = neg ? (u32)(-(long)v) : (u32)v;
    return 1;
}

typedef struct { const char *name; u8 byte; } SimpleOp;

static const SimpleOp SIMPLE[] = {
    {"nop",0x90},{"ret",0xC3},{"retf",0xCB},{"leave",0xC9},{"iret",0xCF},
    {"cli",0xFA},{"sti",0xFB},{"clc",0xF8},{"stc",0xF9},{"cld",0xFC},{"std",0xFD},
    {"cmc",0xF5},{"hlt",0xF4},{"pushf",0x9C},{"popf",0x9D},{"sahf",0x9E},{"lahf",0x9F},
    {"cbw",0x98},{"cwde",0x98},{"cwd",0x99},{"cdq",0x99},{"int3",0xCC},{"into",0xCE},
    {"pusha",0x60},{"popa",0x61},{"xlat",0xD7},{"daa",0x27},{"das",0x2F},
    {"aaa",0x37},{"aas",0x3F},{"movsb",0xA4},{"stosb",0xAA},{"lodsb",0xAC},
    {"cmpsb",0xA6},{"scasb",0xAE},{"wait",0x9B},
};

static const char *ALU[8] = {"add","or","adc","sbb","and","sub","xor","cmp"};
static const char *JCC[16]= {"jo","jno","jb","jae","je","jne","jbe","ja",
                             "js","jns","jp","jnp","jl","jge","jle","jg"};

unsigned dbg_asm(const char *line, u32 addr, enum DbgBits bits,
                 u8 *out, size_t cap, char *err, size_t err_cap){
    if(!line || !out || cap < 1){ asm_err(err,err_cap,"%s","empty assembler request"); return 0; }

    char buf[256];
    snprintf(buf,sizeof(buf),"%s",line);
    for(char *p=buf; *p; p++){
        if(*p == ';' || *p == '\n'){ *p = 0; break; }
        *p = (char)tolower((unsigned char)*p);
    }

    char *save = NULL;
    char *mnem = strtok_r(buf," \t",&save);
    if(!mnem){ asm_err(err,err_cap,"%s","empty line"); return 0; }

    char *rest = save ? save : (char*)"";
    char rest_copy[256];
    snprintf(rest_copy,sizeof(rest_copy),"%s",rest);
    char *op1 = strtok_r(rest,",",&save);
    char *op2 = strtok_r(NULL,",",&save);
    char trimmed1[64] = "", trimmed2[64] = "";
    if(op1){ while(*op1==' '||*op1=='\t') op1++; snprintf(trimmed1,sizeof(trimmed1),"%s",op1);
             for(int i=(int)strlen(trimmed1)-1;i>=0 && (trimmed1[i]==' '||trimmed1[i]=='\t');i--) trimmed1[i]=0; }
    if(op2){ while(*op2==' '||*op2=='\t') op2++; snprintf(trimmed2,sizeof(trimmed2),"%s",op2);
             for(int i=(int)strlen(trimmed2)-1;i>=0 && (trimmed2[i]==' '||trimmed2[i]=='\t');i--) trimmed2[i]=0; }

    int wide32 = (bits == DBG_BITS_32);
    unsigned n = 0;
    u32 imm = 0;

    /* db 0x90, 0xcc, ... */
    if(strcmp(mnem,"db") == 0){
        char *dsave = NULL;
        for(char *tok = strtok_r(rest_copy,", \t",&dsave); tok; tok = strtok_r(NULL,", \t",&dsave)){
            u32 v;
            if(!parse_num(tok,&v)){ asm_err(err,err_cap,"bad db operand: %s",tok); return 0; }
            if(n >= cap){ asm_err(err,err_cap,"%s","output buffer too small"); return 0; }
            out[n++] = (u8)v;
        }
        if(!n){ asm_err(err,err_cap,"%s","db needs at least one byte"); return 0; }
        return n;
    }

    for(size_t i=0;i<sizeof(SIMPLE)/sizeof(SIMPLE[0]);i++){
        if(strcmp(mnem,SIMPLE[i].name)) continue;
        if(cap < 1){ asm_err(err,err_cap,"%s","output buffer too small"); return 0; }
        out[0] = SIMPLE[i].byte;
        return 1;
    }

    if(strcmp(mnem,"int") == 0){
        if(!parse_num(trimmed1,&imm) || imm > 0xff){ asm_err(err,err_cap,"%s","int needs an 8-bit vector"); return 0; }
        if(imm == 3){ out[0] = 0xCC; return 1; }
        out[0] = 0xCD; out[1] = (u8)imm;
        return 2;
    }

    if(strcmp(mnem,"push") == 0 || strcmp(mnem,"pop") == 0){
        int r = reg_index(trimmed1, wide32 ? R32 : R16);
        if(r >= 0){ out[0] = (u8)((strcmp(mnem,"push")==0 ? 0x50 : 0x58) + r); return 1; }
        if(strcmp(mnem,"push")==0 && parse_num(trimmed1,&imm)){
            out[0] = 0x68;
            out[1] = (u8)imm; out[2] = (u8)(imm>>8);
            if(!wide32) return 3;
            out[3] = (u8)(imm>>16); out[4] = (u8)(imm>>24);
            return 5;
        }
        asm_err(err,err_cap,"unsupported operand: %s",trimmed1);
        return 0;
    }

    if(strcmp(mnem,"inc") == 0 || strcmp(mnem,"dec") == 0){
        int r = reg_index(trimmed1, wide32 ? R32 : R16);
        if(r < 0){ asm_err(err,err_cap,"unsupported operand: %s",trimmed1); return 0; }
        out[0] = (u8)((strcmp(mnem,"inc")==0 ? 0x40 : 0x48) + r);
        return 1;
    }

    /* Near relative branches; the target is an absolute linear address. */
    if(strcmp(mnem,"jmp") == 0 || strcmp(mnem,"call") == 0){
        if(!parse_num(trimmed1,&imm)){ asm_err(err,err_cap,"bad branch target: %s",trimmed1); return 0; }
        unsigned size = wide32 ? 5u : 3u;
        i32 rel = (i32)(imm - (addr + size));
        out[0] = strcmp(mnem,"jmp")==0 ? 0xE9 : 0xE8;
        out[1] = (u8)rel; out[2] = (u8)(rel>>8);
        if(wide32){ out[3] = (u8)(rel>>16); out[4] = (u8)(rel>>24); }
        return size;
    }

    for(int i=0;i<16;i++){
        if(strcmp(mnem,JCC[i])) continue;
        if(!parse_num(trimmed1,&imm)){ asm_err(err,err_cap,"bad branch target: %s",trimmed1); return 0; }
        i32 rel8 = (i32)(imm - (addr + 2u));
        if(rel8 >= -128 && rel8 <= 127){
            out[0] = (u8)(0x70 + i); out[1] = (u8)rel8;
            return 2;
        }
        unsigned size = wide32 ? 6u : 4u;
        i32 rel = (i32)(imm - (addr + size));
        out[0] = 0x0F; out[1] = (u8)(0x80 + i);
        out[2] = (u8)rel; out[3] = (u8)(rel>>8);
        if(wide32){ out[4] = (u8)(rel>>16); out[5] = (u8)(rel>>24); }
        return size;
    }

    if(strcmp(mnem,"mov") == 0){
        int d8 = reg_index(trimmed1,R8), s8 = reg_index(trimmed2,R8);
        int dv = reg_index(trimmed1, wide32 ? R32 : R16);
        int sv = reg_index(trimmed2, wide32 ? R32 : R16);
        if(d8 >= 0 && s8 >= 0){ out[0]=0x88; out[1]=(u8)(0xC0 | (s8<<3) | d8); return 2; }
        if(dv >= 0 && sv >= 0){ out[0]=0x89; out[1]=(u8)(0xC0 | (sv<<3) | dv); return 2; }
        if(d8 >= 0 && parse_num(trimmed2,&imm)){ out[0]=(u8)(0xB0+d8); out[1]=(u8)imm; return 2; }
        if(dv >= 0 && parse_num(trimmed2,&imm)){
            out[0]=(u8)(0xB8+dv); out[1]=(u8)imm; out[2]=(u8)(imm>>8);
            if(!wide32) return 3;
            out[3]=(u8)(imm>>16); out[4]=(u8)(imm>>24);
            return 5;
        }
        asm_err(err,err_cap,"unsupported mov form: %s",line);
        return 0;
    }

    for(int i=0;i<8;i++){
        if(strcmp(mnem,ALU[i])) continue;
        int d8 = reg_index(trimmed1,R8), s8 = reg_index(trimmed2,R8);
        int dv = reg_index(trimmed1, wide32 ? R32 : R16);
        int sv = reg_index(trimmed2, wide32 ? R32 : R16);
        if(d8 >= 0 && s8 >= 0){ out[0]=(u8)(i*8); out[1]=(u8)(0xC0|(s8<<3)|d8); return 2; }
        if(dv >= 0 && sv >= 0){ out[0]=(u8)(i*8+1); out[1]=(u8)(0xC0|(sv<<3)|dv); return 2; }
        if(d8 >= 0 && parse_num(trimmed2,&imm)){ out[0]=0x80; out[1]=(u8)(0xC0|(i<<3)|d8); out[2]=(u8)imm; return 3; }
        if(dv >= 0 && parse_num(trimmed2,&imm)){
            if((i32)imm >= -128 && (i32)imm <= 127){
                out[0]=0x83; out[1]=(u8)(0xC0|(i<<3)|dv); out[2]=(u8)imm;
                return 3;
            }
            out[0]=0x81; out[1]=(u8)(0xC0|(i<<3)|dv); out[2]=(u8)imm; out[3]=(u8)(imm>>8);
            if(!wide32) return 4;
            out[4]=(u8)(imm>>16); out[5]=(u8)(imm>>24);
            return 6;
        }
        asm_err(err,err_cap,"unsupported operand form: %s",line);
        return 0;
    }

    asm_err(err,err_cap,"unknown mnemonic: %s",mnem);
    return 0;
}

/* ================= coverage ================= */

static u8 *g_cov;
static u32 g_cov_size;
static u64 g_cov_bytes;

int dbg_cov_enable(u32 mem_size){
    dbg_cov_disable();
    if(!mem_size) return 0;
    g_cov = (u8*)calloc((mem_size + 7u) / 8u, 1);
    if(!g_cov) return 0;
    g_cov_size = mem_size;
    g_cov_bytes = 0;
    return 1;
}

void dbg_cov_disable(void){
    free(g_cov);
    g_cov = NULL;
    g_cov_size = 0;
    g_cov_bytes = 0;
}

int dbg_cov_active(void){ return g_cov != NULL; }
u64 dbg_cov_bytes(void){ return g_cov_bytes; }

void dbg_cov_mark(u32 addr, unsigned len){
    if(!g_cov) return;
    for(unsigned i=0;i<len;i++){
        u32 a = addr + i;
        if(a >= g_cov_size) return;
        u8 bit = (u8)(1u << (a & 7u));
        if(g_cov[a >> 3] & bit) continue;
        g_cov[a >> 3] |= bit;
        g_cov_bytes++;
    }
}

int dbg_cov_save(const char *path){
    if(!g_cov || !path || !*path) return 0;
    FILE *f = fopen(path,"wb");
    if(!f) return 0;
    size_t n = (g_cov_size + 7u) / 8u;
    int ok = fwrite(g_cov,1,n,f) == n;
    fclose(f);
    return ok;
}
