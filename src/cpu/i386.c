/**
 * Win32 Emulator - i386 CPU Emulator Implementation
 * Improved implementation with proper ModR/M decoding
 */

#include "i386.h"
#include "cpu/fpu.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The WIN32_TRACE_* switches below are tested once per emulated instruction.
   getenv() walks the whole environment on every call, which by itself cost
   more than decoding the instruction did, so each switch is looked up once
   and remembered. */
static BOOL env_switch(const char *name, int *cache) {
    if (*cache < 0) *cache = getenv(name) != NULL;
    return *cache ? TRUE : FALSE;
}
#define ENV_SWITCH(name) (({ static int env_switch_cache = -1; env_switch((name), &env_switch_cache); }))

/* Internal macros for flag operations */
#define GET_CF(cpu) (((cpu)->regs.eflags & EFLAGS_CF) != 0)
#define GET_ZF(cpu) (((cpu)->regs.eflags & EFLAGS_ZF) != 0)
#define GET_SF(cpu) (((cpu)->regs.eflags & EFLAGS_SF) != 0)
#define GET_OF(cpu) (((cpu)->regs.eflags & EFLAGS_OF) != 0)
#define GET_PF(cpu) (((cpu)->regs.eflags & EFLAGS_PF) != 0)
#define GET_DF(cpu) (((cpu)->regs.eflags & EFLAGS_DF) != 0)
#define GET_AF(cpu) (((cpu)->regs.eflags & EFLAGS_AF) != 0)

enum {
    INT_OVERFLOW_VECTOR = 4,
};

#define SET_CF(cpu, v) do { (cpu)->regs.eflags = ((cpu)->regs.eflags & ~EFLAGS_CF) | ((v) ? EFLAGS_CF : 0); } while(0)
#define SET_ZF(cpu, v) do { (cpu)->regs.eflags = ((cpu)->regs.eflags & ~EFLAGS_ZF) | ((v) ? EFLAGS_ZF : 0); } while(0)
#define SET_SF(cpu, v) do { (cpu)->regs.eflags = ((cpu)->regs.eflags & ~EFLAGS_SF) | ((v) ? EFLAGS_SF : 0); } while(0)
#define SET_OF(cpu, v) do { (cpu)->regs.eflags = ((cpu)->regs.eflags & ~EFLAGS_OF) | ((v) ? EFLAGS_OF : 0); } while(0)
#define SET_AF(cpu, v) do { (cpu)->regs.eflags = ((cpu)->regs.eflags & ~EFLAGS_AF) | ((v) ? EFLAGS_AF : 0); } while(0)
#define SET_PF(cpu, v) do { \
    u8 b = (u8)((v) & 0xFF); \
    b ^= b >> 4; b ^= b >> 2; b ^= b >> 1; \
    (cpu)->regs.eflags = ((cpu)->regs.eflags & ~EFLAGS_PF) | (((~b) & 1) ? EFLAGS_PF : 0); \
} while(0)

/* Get register by index (0=EAX,1=ECX,2=EDX,3=EBX,4=ESP,5=EBP,6=ESI,7=EDI) */
static inline u32* get_reg32(CPUState* cpu, u8 n) {
    switch (n) {
        case 0: return &cpu->regs.eax;
        case 1: return &cpu->regs.ecx;
        case 2: return &cpu->regs.edx;
        case 3: return &cpu->regs.ebx;
        case 4: return &cpu->regs.esp;
        case 5: return &cpu->regs.ebp;
        case 6: return &cpu->regs.esi;
        case 7: return &cpu->regs.edi;
        default: return &cpu->regs.eax;
    }
}

static inline u8* get_reg8(CPUState* cpu, u8 n) {
    switch (n) {
        case 0: return (u8*)&cpu->regs.eax;
        case 1: return (u8*)&cpu->regs.ecx;
        case 2: return (u8*)&cpu->regs.edx;
        case 3: return (u8*)&cpu->regs.ebx;
        case 4: return ((u8*)&cpu->regs.eax) + 1;  /* AH */
        case 5: return ((u8*)&cpu->regs.ecx) + 1;  /* CH */
        case 6: return ((u8*)&cpu->regs.edx) + 1;  /* DH */
        case 7: return ((u8*)&cpu->regs.ebx) + 1;  /* BH */
        default: return (u8*)&cpu->regs.eax;
    }
}


/* Optional debug-only histogram of guest writes to a watched address range.
   Syntax: WIN32_TRACE_DIB_WRITES=<hex_addr>,<hex_size> */
typedef struct { u32 eip; u32 count; } DbgWriteBucket;
static DbgWriteBucket g_dbg_dib_write_buckets[512];
static u32 g_dbg_dib_start, g_dbg_dib_end;
static int g_dbg_dib_inited;
static void dbg_dib_write_report(void) {
    if (!g_dbg_dib_inited || !g_dbg_dib_start) return;
    fprintf(stderr, "DIBWRITE histogram for %08X-%08X\n", g_dbg_dib_start, g_dbg_dib_end);
    for (int out = 0; out < 40; out++) {
        int best = -1;
        for (int i = 0; i < 512; i++) if (g_dbg_dib_write_buckets[i].count && (best < 0 || g_dbg_dib_write_buckets[i].count > g_dbg_dib_write_buckets[best].count)) best = i;
        if (best < 0) break;
        fprintf(stderr, "DIBWRITE eip=%08X count=%u\n", g_dbg_dib_write_buckets[best].eip, g_dbg_dib_write_buckets[best].count);
        g_dbg_dib_write_buckets[best].count = 0;
    }
}
static inline void dbg_dib_write(CPUState* cpu, u32 addr) {
    if (!g_dbg_dib_inited) {
        const char* spec = getenv("WIN32_TRACE_DIB_WRITES");
        g_dbg_dib_inited = 1;
        if (spec && *spec) {
            char* endp = NULL;
            g_dbg_dib_start = (u32)strtoul(spec, &endp, 0);
            if (endp && (*endp == ',' || *endp == ':')) {
                u32 sz = (u32)strtoul(endp + 1, NULL, 0);
                g_dbg_dib_end = g_dbg_dib_start + sz;
            }
            atexit(dbg_dib_write_report);
        }
    }
    if (!g_dbg_dib_start || addr < g_dbg_dib_start || addr >= g_dbg_dib_end) return;
    u32 eip = cpu->regs.eip;
    for (int i = 0; i < 512; i++) {
        if (g_dbg_dib_write_buckets[i].count && g_dbg_dib_write_buckets[i].eip == eip) { g_dbg_dib_write_buckets[i].count++; return; }
        if (!g_dbg_dib_write_buckets[i].count) { g_dbg_dib_write_buckets[i].eip = eip; g_dbg_dib_write_buckets[i].count = 1; return; }
    }
}

/* Memory access */
static inline BOOL is_pc98_graphics_mmio(CPUState* cpu, u32 addr) {
    if (!cpu->mmio_read && !cpu->mmio_write) return FALSE;
    addr &= (cpu->memory_size - 1);
    if (cpu->flat_mmio) {
        /* Flat DJGPP program: legacy planar VRAM is flat RAM (program code
           lives there); only the PEGC control registers remain mapped. */
        return (addr >= 0xE0100u && addr < 0xE0104u);
    }
    return ((addr >= 0xA8000u && addr < 0xC0000u) ||
            (addr >= 0xE0000u && addr < 0xE8000u));
}

static inline u8 read8(CPUState* cpu, u32 addr) {
    u32 a = addr & (cpu->memory_size - 1);
    if (cpu->mmio_read && is_pc98_graphics_mmio(cpu, a))
        return (u8)cpu->mmio_read(a, 1);
    return cpu->memory[a];
}

static inline u16 read16(CPUState* cpu, u32 addr) {
    u32 a = addr & (cpu->memory_size - 1);
    if (cpu->mmio_read && is_pc98_graphics_mmio(cpu, a) && !(a & 1))
        return (u16)cpu->mmio_read(a, 2);
    return read8(cpu, addr) | (read8(cpu, addr + 1) << 8);
}

static inline u32 read32(CPUState* cpu, u32 addr) {
    return (u32)read16(cpu, addr) | ((u32)read16(cpu, addr + 2) << 16);
}

static inline void write8(CPUState* cpu, u32 addr, u8 val) {
    dbg_dib_write(cpu, addr);
    u32 a = addr & (cpu->memory_size - 1);
    if (cpu->mmio_write && is_pc98_graphics_mmio(cpu, a)) {
        cpu->mmio_write(a, val, 1);
        return;
    }
    cpu->memory[a] = val;
}

static inline void write16(CPUState* cpu, u32 addr, u16 val) {
    dbg_dib_write(cpu, addr);
    u32 a = addr & (cpu->memory_size - 1);
    if (cpu->mmio_write && is_pc98_graphics_mmio(cpu, a) && !(a & 1)) {
        cpu->mmio_write(a, val, 2);
        return;
    }
    write8(cpu, addr, val & 0xFF);
    write8(cpu, addr + 1, (val >> 8) & 0xFF);
}

static inline void write32(CPUState* cpu, u32 addr, u32 val) {
    write16(cpu, addr, val & 0xFFFF);
    write16(cpu, addr + 2, (val >> 16) & 0xFFFF);
}

/* Stack operations */
static inline u32 stack_addr(CPUState* cpu) {
    return cpu->real_mode ? ((((u32)cpu->regs.ss) << 4) + (cpu->regs.esp & 0xFFFFu)) : cpu->regs.esp;
}

static inline void push16(CPUState* cpu, u16 val) {
    if (cpu->real_mode) {
        cpu->regs.esp = (cpu->regs.esp & 0xFFFF0000u) | ((cpu->regs.esp - 2u) & 0xFFFFu);
        write16(cpu, stack_addr(cpu), val);
    } else {
        cpu->regs.esp -= 2;
        write16(cpu, cpu->regs.esp, val);
    }
}

static inline u16 pop16(CPUState* cpu) {
    u16 val = read16(cpu, stack_addr(cpu));
    if (cpu->real_mode) cpu->regs.esp = (cpu->regs.esp & 0xFFFF0000u) | ((cpu->regs.esp + 2u) & 0xFFFFu);
    else cpu->regs.esp += 2;
    return val;
}

static inline void push32(CPUState* cpu, u32 val) {
    if (cpu->real_mode) {
        cpu->regs.esp = (cpu->regs.esp & 0xFFFF0000u) | ((cpu->regs.esp - 4u) & 0xFFFFu);
        write32(cpu, stack_addr(cpu), val);
    } else {
        cpu->regs.esp -= 4;
        write32(cpu, cpu->regs.esp, val);
    }
}

static inline u32 pop32(CPUState* cpu) {
    u32 val = read32(cpu, stack_addr(cpu));
    if (cpu->real_mode) cpu->regs.esp = (cpu->regs.esp & 0xFFFF0000u) | ((cpu->regs.esp + 4u) & 0xFFFFu);
    else cpu->regs.esp += 4;
    return val;
}

u8 i386_read8(CPUState* cpu, u32 addr) { return read8(cpu, addr); }
u16 i386_read16(CPUState* cpu, u32 addr) { return read16(cpu, addr); }
u32 i386_read32(CPUState* cpu, u32 addr) { return read32(cpu, addr); }
void i386_write8(CPUState* cpu, u32 addr, u8 val) { write8(cpu, addr, val); }
void i386_write16(CPUState* cpu, u32 addr, u16 val) { write16(cpu, addr, val); }
void i386_write32(CPUState* cpu, u32 addr, u32 val) { write32(cpu, addr, val); }

void i386_push(CPUState* cpu, u32 val) { push32(cpu, val); }
u32 i386_pop(CPUState* cpu) { return pop32(cpu); }

/* ModR/M decoding */
typedef struct {
    u32 addr;       /* Linear address for memory operands */
    u32 offset;     /* Effective offset before segment-base addition (for LEA) */
    u32* reg;       /* Pointer to register for register operands */
    u8 is_reg;      /* 1 if register operand, 0 if memory */
    u8 reg_num;     /* Register number (0-7) */
} ModRMResult;

static inline u8 read_rm8(CPUState* cpu, const ModRMResult* m, u8 modrm) {
    if (m->is_reg) {
        return *get_reg8(cpu, modrm & 0x07);
    }
    return read8(cpu, m->addr);
}

static inline void write_rm8(CPUState* cpu, const ModRMResult* m, u8 modrm, u8 val) {
    if (m->is_reg) {
        *get_reg8(cpu, modrm & 0x07) = val;
    } else {
        write8(cpu, m->addr, val);
    }
}

static inline u16 get_reg16(CPUState* cpu, u8 n) {
    return (u16)(*get_reg32(cpu, n) & 0xFFFFu);
}

static inline void set_reg16(CPUState* cpu, u8 n, u16 val) {
    u32* r = get_reg32(cpu, n);
    *r = (*r & 0xFFFF0000u) | (u32)val;
}

static inline u16 read_rm16(CPUState* cpu, const ModRMResult* m) {
    return m->is_reg ? (u16)(*m->reg & 0xFFFFu) : read16(cpu, m->addr);
}

static inline void write_rm16(CPUState* cpu, const ModRMResult* m, u16 val) {
    if (m->is_reg) {
        *m->reg = (*m->reg & 0xFFFF0000u) | (u32)val;
    } else {
        write16(cpu, m->addr, val);
    }
}

static inline void set_logic16_flags(CPUState* cpu, u16 res) {
    SET_CF(cpu, 0);
    SET_OF(cpu, 0);
    SET_ZF(cpu, res == 0);
    SET_SF(cpu, (res & 0x8000u) != 0);
    SET_PF(cpu, res);
}

static inline void set_sub16_flags(CPUState* cpu, u16 dst, u16 src, u16 res) {
    SET_CF(cpu, dst < src);
    SET_ZF(cpu, res == 0);
    SET_SF(cpu, (res & 0x8000u) != 0);
    SET_OF(cpu, ((dst ^ src) & (dst ^ res) & 0x8000u) != 0);
    SET_PF(cpu, res);
}

static inline void set_add16_flags(CPUState* cpu, u16 dst, u16 src, u16 res) {
    SET_CF(cpu, (u32)dst + (u32)src > 0xFFFFu);
    SET_ZF(cpu, res == 0);
    SET_SF(cpu, (res & 0x8000u) != 0);
    SET_OF(cpu, ((~(dst ^ src) & (dst ^ res) & 0x8000u) != 0));
    SET_PF(cpu, res);
}


static inline void set_logic8_flags(CPUState* cpu, u8 res) {
    SET_CF(cpu, 0); SET_OF(cpu, 0);
    SET_ZF(cpu, res == 0); SET_SF(cpu, (res & 0x80u) != 0); SET_PF(cpu, res);
}

static inline void set_logic32_flags(CPUState* cpu, u32 res) {
    SET_CF(cpu, 0); SET_OF(cpu, 0);
    SET_ZF(cpu, res == 0); SET_SF(cpu, (res & 0x80000000u) != 0); SET_PF(cpu, res);
}

static inline void set_add8_flags(CPUState* cpu, u8 dst, u8 src, u8 res) {
    SET_CF(cpu, (u16)dst + (u16)src > 0xFFu);
    SET_ZF(cpu, res == 0); SET_SF(cpu, (res & 0x80u) != 0);
    SET_OF(cpu, ((~(dst ^ src) & (dst ^ res) & 0x80u) != 0)); SET_PF(cpu, res);
}

static inline void set_add32_flags(CPUState* cpu, u32 dst, u32 src, u32 res) {
    SET_CF(cpu, ((u64)dst + (u64)src) > 0xFFFFFFFFull);
    SET_ZF(cpu, res == 0); SET_SF(cpu, (res & 0x80000000u) != 0);
    SET_OF(cpu, ((~(dst ^ src) & (dst ^ res) & 0x80000000u) != 0)); SET_PF(cpu, res);
}

static inline void set_adc8_flags(CPUState* cpu, u8 dst, u8 src, u8 carry, u8 res) {
    u16 sum = (u16)dst + (u16)src + (u16)carry;
    SET_CF(cpu, sum > 0xFFu);
    SET_ZF(cpu, res == 0); SET_SF(cpu, (res & 0x80u) != 0);
    SET_OF(cpu, ((~(dst ^ src) & (dst ^ res) & 0x80u) != 0)); SET_PF(cpu, res);
}

static inline void set_adc16_flags(CPUState* cpu, u16 dst, u16 src, u16 carry, u16 res) {
    u32 sum = (u32)dst + (u32)src + (u32)carry;
    SET_CF(cpu, sum > 0xFFFFu);
    SET_ZF(cpu, res == 0); SET_SF(cpu, (res & 0x8000u) != 0);
    SET_OF(cpu, ((~(dst ^ src) & (dst ^ res) & 0x8000u) != 0)); SET_PF(cpu, res);
}

static inline void set_adc32_flags(CPUState* cpu, u32 dst, u32 src, u32 carry, u32 res) {
    u64 sum = (u64)dst + (u64)src + (u64)carry;
    SET_CF(cpu, sum > 0xFFFFFFFFull);
    SET_ZF(cpu, res == 0); SET_SF(cpu, (res & 0x80000000u) != 0);
    SET_OF(cpu, ((~(dst ^ src) & (dst ^ res) & 0x80000000u) != 0)); SET_PF(cpu, res);
}

static inline void set_sbb8_flags(CPUState* cpu, u8 dst, u8 src, u8 carry, u8 res) {
    u16 sub = (u16)src + (u16)carry;
    SET_CF(cpu, (u16)dst < sub);
    SET_ZF(cpu, res == 0); SET_SF(cpu, (res & 0x80u) != 0);
    SET_OF(cpu, (((dst ^ src) & (dst ^ res) & 0x80u) != 0)); SET_PF(cpu, res);
}

static inline void set_sbb16_flags(CPUState* cpu, u16 dst, u16 src, u16 carry, u16 res) {
    u32 sub = (u32)src + (u32)carry;
    SET_CF(cpu, (u32)dst < sub);
    SET_ZF(cpu, res == 0); SET_SF(cpu, (res & 0x8000u) != 0);
    SET_OF(cpu, (((dst ^ src) & (dst ^ res) & 0x8000u) != 0)); SET_PF(cpu, res);
}

static inline void set_sub8_flags(CPUState* cpu, u8 dst, u8 src, u8 res) {
    SET_CF(cpu, dst < src);
    SET_ZF(cpu, res == 0); SET_SF(cpu, (res & 0x80u) != 0);
    SET_OF(cpu, (((dst ^ src) & (dst ^ res) & 0x80u) != 0)); SET_PF(cpu, res);
}

static inline void set_sub32_flags(CPUState* cpu, u32 dst, u32 src, u32 res) {
    SET_CF(cpu, dst < src);
    SET_ZF(cpu, res == 0); SET_SF(cpu, (res & 0x80000000u) != 0);
    SET_OF(cpu, (((dst ^ src) & (dst ^ res) & 0x80000000u) != 0)); SET_PF(cpu, res);
}

static inline void set_sbb32_flags(CPUState* cpu, u32 dst, u32 src, u32 carry, u32 res) {
    u64 sub = (u64)src + (u64)carry;
    SET_CF(cpu, (u64)dst < sub);
    SET_ZF(cpu, res == 0); SET_SF(cpu, (res & 0x80000000u) != 0);
    SET_OF(cpu, (((dst ^ src) & (dst ^ res) & 0x80000000u) != 0)); SET_PF(cpu, res);
}

static inline void set_inc32_flags(CPUState* cpu, u32 old, u32 res) {
    SET_ZF(cpu, res == 0); SET_SF(cpu, (res & 0x80000000u) != 0);
    SET_OF(cpu, old == 0x7FFFFFFFu); SET_PF(cpu, res);
}

static inline void set_dec32_flags(CPUState* cpu, u32 old, u32 res) {
    SET_ZF(cpu, res == 0); SET_SF(cpu, (res & 0x80000000u) != 0);
    SET_OF(cpu, old == 0x80000000u); SET_PF(cpu, res);
}

static inline u8 get_al(CPUState* cpu) { return (u8)(cpu->regs.eax & 0xFFu); }
static inline void set_al(CPUState* cpu, u8 v) { cpu->regs.eax = (cpu->regs.eax & 0xFFFFFF00u) | (u32)v; }
static inline u8 get_dl(CPUState* cpu) { return (u8)(cpu->regs.edx & 0xFFu); }
static inline void set_dl(CPUState* cpu, u8 v) { cpu->regs.edx = (cpu->regs.edx & 0xFFFFFF00u) | (u32)v; }

/* Fast-path the Crinkler 2.0 depacker used by worship.exe.
 *
 * The depacker lives in the overlapped PE header (0x0040000c..0x00400106) and
 * is instruction-count heavy enough to make the generic decoder appear hung
 * before any Win32 graphics code runs.  This is not a semantic shortcut: it is
 * a tight interpreter for that exact byte sequence, including its stack-frame
 * PUSHA/POPA tricks, arithmetic-model updates, and PEB/import transition. */
static BOOL try_fast_crinkler20_worship(CPUState* cpu) {
    u32 eip = cpu->regs.eip;
    if (eip < 0x0040000cu || eip > 0x00400106u) return FALSE;
    if (ENV_SWITCH("WIN32_DISABLE_CRINKLER_HLE")) return FALSE;
    if (read32(cpu, 0x0040005cu) != 0xBBED3153u ||
        read32(cpu, 0x00400065u) != 0x400108BEu ||
        read32(cpu, 0x0040008au) != 0xF801AD60u ||
        read32(cpu, 0x004000a5u) != 0xC288AC60u) return FALSE;

    static u64 budget = 0;
    if (!budget) {
        const char* b = getenv("WIN32_CRINKLER_HLE_BUDGET");
        budget = 20000000ull;
        if (b && *b) {
            budget = strtoull(b, NULL, 0);
            if (budget < 1000ull) budget = 1000ull;
        }
    }

    for (u64 ops = 0; ops < budget && !cpu->halted; ops++) {
        switch (cpu->regs.eip) {
            case 0x0040000cu: { u32 old = cpu->regs.ebx, res = old + old; cpu->regs.ebx = res; set_add32_flags(cpu, old, old, res); cpu->regs.eip = 0x0040000e; break; }
            case 0x0040000eu: { cpu->regs.edi = pop32(cpu); cpu->regs.esi = pop32(cpu); cpu->regs.ebp = pop32(cpu); pop32(cpu); cpu->regs.ebx = pop32(cpu); cpu->regs.edx = pop32(cpu); cpu->regs.ecx = pop32(cpu); cpu->regs.eax = pop32(cpu); cpu->regs.eip = 0x0040000f; break; }
            case 0x0040000fu: { cpu->regs.eip = (!GET_ZF(cpu) && (GET_SF(cpu) == GET_OF(cpu))) ? 0x00400021u : 0x00400011u; break; }
            case 0x00400011u: { u8 old = read8(cpu, cpu->regs.edi); u8 old_cf = GET_CF(cpu) ? 1u : 0u; u8 res = (u8)((old << 1) | old_cf); write8(cpu, cpu->regs.edi, res); SET_CF(cpu, (old & 0x80u) != 0); SET_OF(cpu, (((res >> 7) & 1u) ^ (GET_CF(cpu) ? 1u : 0u)) != 0); cpu->regs.eip = 0x00400013; break; }
            case 0x00400013u: { cpu->regs.eip = !GET_CF(cpu) ? 0x0040008au : 0x00400015u; break; }
            case 0x00400015u: { u32 old = cpu->regs.edi; cpu->regs.edi++; set_inc32_flags(cpu, old, cpu->regs.edi); cpu->regs.eip = 0x00400016; break; }
            case 0x00400016u: { cpu->regs.eip = 0x00400011u; break; }
            case 0x0040001eu: { u32 old = cpu->regs.ecx, carry = GET_CF(cpu) ? 1u : 0u, res = old + old + carry; cpu->regs.ecx = res; set_adc32_flags(cpu, old, old, carry, res); cpu->regs.eip = 0x00400020; break; }
            case 0x00400020u: { u32 old = cpu->regs.ebp; cpu->regs.ebp++; set_inc32_flags(cpu, old, cpu->regs.ebp); cpu->regs.eip = 0x00400021; break; }
            case 0x00400021u: { set_logic32_flags(cpu, cpu->regs.eax); cpu->regs.eip = 0x00400023; break; }
            case 0x00400023u: { cpu->regs.eip = !GET_SF(cpu) ? 0x00400044u : 0x00400025u; break; }
            case 0x00400025u: { u32 a = cpu->regs.ebx, b2 = cpu->regs.edx, r = a + b2; cpu->regs.ebx = r; set_add32_flags(cpu, a, b2, r); cpu->regs.eip = 0x00400027; break; }
            case 0x00400027u: { push32(cpu, cpu->regs.eax); cpu->regs.eip = 0x00400028; break; }
            case 0x00400028u: { u64 p = (u64)cpu->regs.eax * (u64)cpu->regs.edx; cpu->regs.eax = (u32)p; cpu->regs.edx = (u32)(p >> 32); SET_CF(cpu, cpu->regs.edx != 0); SET_OF(cpu, cpu->regs.edx != 0); cpu->regs.eip = 0x0040002a; break; }
            case 0x0040002au: { cpu->regs.eip = 0x0040002b; break; }
            case 0x0040002bu: { u32 old = cpu->regs.eax, imm = 0x5cu, res = old - imm; set_sub32_flags(cpu, old, imm, res); cpu->regs.eip = 0x00400030; break; }
            case 0x00400030u: { u32 d = cpu->regs.ebx; if (!d) { cpu->halted = true; break; } u64 n = ((u64)cpu->regs.edx << 32) | cpu->regs.eax; u64 q = n / d; if (q > 0xFFFFFFFFull) { cpu->halted = true; break; } cpu->regs.eax = (u32)q; cpu->regs.edx = (u32)(n % d); cpu->regs.eip = 0x00400032; break; }
            case 0x00400032u: { u32 old = cpu->regs.ecx, src = cpu->regs.eax, res = old - src; set_sub32_flags(cpu, old, src, res); cpu->regs.eip = 0x00400034; break; }
            case 0x00400034u: { u32 old = cpu->regs.ebx, src = cpu->regs.ebx, c = GET_CF(cpu) ? 1u : 0u, res = old - src - c; cpu->regs.ebx = res; set_sbb32_flags(cpu, old, src, c, res); cpu->regs.eip = 0x00400036; break; }
            case 0x00400036u: { cpu->regs.eip = 0x00400080u; break; }
            case 0x00400044u: { u32 bit = cpu->regs.ebp; u32 addr = 0x0040013fu + ((bit >> 5) << 2); u32 v = read32(cpu, addr); SET_CF(cpu, (v >> (bit & 31u)) & 1u); cpu->regs.eip = 0x0040004b; break; }
            case 0x0040004bu: { cpu->regs.eax = cpu->regs.eax + cpu->regs.eax; cpu->regs.eip = 0x0040004e; break; }
            case 0x0040004eu: { cpu->regs.eip = 0x0040001eu; break; }
            case 0x00400054u: { cpu->regs.eip = 0x0040000cu; break; }
            case 0x0040005cu: { push32(cpu, cpu->regs.ebx); cpu->regs.eip = 0x0040005d; break; }
            case 0x0040005du: { cpu->regs.ebp = 0; set_logic32_flags(cpu, 0); cpu->regs.eip = 0x0040005f; break; }
            case 0x0040005fu: { cpu->regs.ebx = 2; cpu->regs.eip = 0x00400064; break; }
            case 0x00400064u: { cpu->regs.eip = 0x00400065; break; }
            case 0x00400065u: { cpu->regs.esi = 0x00400108u; cpu->regs.eip = 0x0040006a; break; }
            case 0x0040006au: { push32(cpu, 1); cpu->regs.eip = 0x0040006c; break; }
            case 0x0040006cu: { cpu->regs.eax = pop32(cpu); cpu->regs.eip = 0x0040006d; break; }
            case 0x0040006du: { cpu->regs.edi = 0x00420000u; cpu->regs.eip = 0x00400072; break; }
            case 0x00400072u: { cpu->regs.ecx &= 0xFFFFFF00u; cpu->regs.eip = 0x00400074; break; }
            case 0x00400074u: { push32(cpu, cpu->regs.edi); cpu->regs.eip = 0x00400075; break; }
            case 0x00400075u: { push32(cpu, cpu->regs.edi); cpu->regs.eip = 0x00400076; break; }
            case 0x00400076u: { cpu->regs.eip = 0x0040008au; break; }
            case 0x00400080u: { cpu->regs.edx = pop32(cpu); cpu->regs.eip = 0x00400081; break; }
            case 0x00400081u: { cpu->regs.eip = GET_CF(cpu) ? 0x0040008au : 0x00400083u; break; }
            case 0x00400083u: { u32 t = cpu->regs.edx; cpu->regs.edx = cpu->regs.eax; cpu->regs.eax = t; cpu->regs.eip = 0x00400084; break; }
            case 0x00400084u: { u32 old = cpu->regs.ecx, src = cpu->regs.edx, res = old - src; cpu->regs.ecx = res; set_sub32_flags(cpu, old, src, res); cpu->regs.eip = 0x00400086; break; }
            case 0x00400086u: { u8 old = get_al(cpu), res = old; set_add8_flags(cpu, old, 0, res); cpu->regs.eip = 0x00400088; break; }
            case 0x00400088u: { u32 old = cpu->regs.eax, src = cpu->regs.edx, res = old - src; cpu->regs.eax = res; set_sub32_flags(cpu, old, src, res); cpu->regs.eip = 0x0040008a; break; }
            case 0x0040008au: { u32 esp_temp = cpu->regs.esp; push32(cpu, cpu->regs.eax); push32(cpu, cpu->regs.ecx); push32(cpu, cpu->regs.edx); push32(cpu, cpu->regs.ebx); push32(cpu, esp_temp); push32(cpu, cpu->regs.ebp); push32(cpu, cpu->regs.esi); push32(cpu, cpu->regs.edi); cpu->regs.eip = 0x0040008b; break; }
            case 0x0040008bu: { cpu->regs.eax = read32(cpu, cpu->regs.esi); cpu->regs.esi += 4; cpu->regs.eip = 0x0040008c; break; }
            case 0x0040008cu: { u32 old = cpu->regs.eax, src = cpu->regs.edi, res = old + src; cpu->regs.eax = res; set_add32_flags(cpu, old, src, res); cpu->regs.eip = 0x0040008e; break; }
            case 0x0040008eu: { cpu->regs.eip = GET_ZF(cpu) ? 0x004000bcu : 0x00400090u; break; }
            case 0x00400090u: { push32(cpu, 10); cpu->regs.eip = 0x00400092; break; }
            case 0x00400092u: { cpu->regs.edx = pop32(cpu); cpu->regs.eip = 0x00400093; break; }
            case 0x00400093u: { write32(cpu, cpu->regs.esp + cpu->regs.edx * 2u, cpu->regs.edx); cpu->regs.eip = 0x00400096; break; }
            case 0x00400096u: { write32(cpu, cpu->regs.esp + 0x10u, cpu->regs.edx); cpu->regs.eip = 0x0040009a; break; }
            case 0x0040009au: { cpu->regs.eax = read32(cpu, cpu->regs.esi); cpu->regs.esi += 4; cpu->regs.eip = 0x0040009b; break; }
            case 0x0040009bu: { cpu->regs.ebp = 0; set_logic32_flags(cpu, 0); cpu->regs.eip = 0x0040009d; break; }
            case 0x0040009du: { u32 old = cpu->regs.ebp; cpu->regs.ebp--; set_dec32_flags(cpu, old, cpu->regs.ebp); cpu->regs.eip = 0x0040009e; break; }
            case 0x0040009eu: { u32 old = cpu->regs.ebp; cpu->regs.ebp++; set_inc32_flags(cpu, old, cpu->regs.ebp); cpu->regs.eip = 0x0040009f; break; }
            case 0x0040009fu: { u32 old = cpu->regs.eax, res = old + old; cpu->regs.eax = res; set_add32_flags(cpu, old, old, res); cpu->regs.eip = 0x004000a1; break; }
            case 0x004000a1u: { cpu->regs.eip = GET_CF(cpu) ? 0x0040009eu : 0x004000a3u; break; }
            case 0x004000a3u: { cpu->regs.eip = GET_ZF(cpu) ? 0x00400054u : 0x004000a5u; break; }
            case 0x004000a5u: { u32 esp_temp = cpu->regs.esp; push32(cpu, cpu->regs.eax); push32(cpu, cpu->regs.ecx); push32(cpu, cpu->regs.edx); push32(cpu, cpu->regs.ebx); push32(cpu, esp_temp); push32(cpu, cpu->regs.ebp); push32(cpu, cpu->regs.esi); push32(cpu, cpu->regs.edi); cpu->regs.eip = 0x004000a6; break; }
            case 0x004000a6u: { u8 v = read8(cpu, cpu->regs.esi); cpu->regs.esi++; set_al(cpu, v); cpu->regs.eip = 0x004000a7; break; }
            case 0x004000a7u: { set_dl(cpu, get_al(cpu)); cpu->regs.eip = 0x004000a9; break; }
            case 0x004000a9u: { set_al(cpu, (u8)(get_al(cpu) ^ read8(cpu, cpu->regs.edi))); set_logic8_flags(cpu, get_al(cpu)); cpu->regs.eip = 0x004000ab; break; }
            case 0x004000abu: { cpu->regs.eax = (u32)((u64)cpu->regs.eax * 0x6full); cpu->regs.eip = 0x004000ae; break; }
            case 0x004000aeu: { u8 old = get_al(cpu), src = read8(cpu, cpu->regs.edi), res = (u8)(old + src); set_al(cpu, res); set_add8_flags(cpu, old, src, res); cpu->regs.eip = 0x004000b4; break; }
            case 0x004000b4u: { cpu->regs.eax--; cpu->regs.eip = 0x004000b5; break; }
            case 0x004000b5u: { cpu->regs.edi--; cpu->regs.eip = 0x004000b6; break; }
            case 0x004000b6u: { u8 old = get_dl(cpu), res = (u8)(old + old); set_dl(cpu, res); set_add8_flags(cpu, old, old, res); cpu->regs.eip = 0x004000b8; break; }
            case 0x004000b8u: { cpu->regs.eip = GET_CF(cpu) ? 0x004000a9u : 0x004000bau; break; }
            case 0x004000bau: { cpu->regs.eip = !GET_ZF(cpu) ? 0x004000b5u : 0x004000bcu; break; }
            case 0x004000bcu: { cpu->regs.edi = 0x0042b427u; cpu->regs.eip = 0x004000c1; break; }
            case 0x004000c1u: { cpu->regs.ecx = 0x0fffde65u; cpu->regs.eip = 0x004000c6; break; }
            case 0x004000c6u: { cpu->regs.eip = !GET_CF(cpu) ? 0x004000d4u : 0x004000c8u; break; }
            case 0x004000c8u: { u32 count = cpu->regs.ecx; u32 edi = cpu->regs.edi; u16 ax = (u16)(cpu->regs.eax & 0xFFFFu); u64 bytes = (u64)count * 2ull; if (!GET_DF(cpu) && edi < cpu->memory_size && bytes <= (u64)(cpu->memory_size - edi)) { if (ax == 0) { memset(cpu->memory + edi, 0, (size_t)bytes); } else { for (u32 i = 0; i < count; i++) write16(cpu, edi + i * 2u, ax); } cpu->regs.edi = edi + count * 2u; cpu->regs.ecx = 0; } else { while (cpu->regs.ecx) { write16(cpu, cpu->regs.edi, ax); cpu->regs.edi += GET_DF(cpu) ? (u32)-2 : 2; cpu->regs.ecx--; } } cpu->regs.eip = 0x004000cb; break; }
            case 0x004000cbu: { u8 old = get_al(cpu), src = read8(cpu, cpu->regs.esi), res = (u8)(old | src); set_al(cpu, res); set_logic8_flags(cpu, res); cpu->regs.eip = 0x004000cd; break; }
            case 0x004000cdu: { cpu->regs.edi = pop32(cpu); cpu->regs.esi = pop32(cpu); cpu->regs.ebp = pop32(cpu); pop32(cpu); cpu->regs.ebx = pop32(cpu); cpu->regs.edx = pop32(cpu); cpu->regs.ecx = pop32(cpu); cpu->regs.eax = pop32(cpu); cpu->regs.eip = 0x004000ce; break; }
            case 0x004000ceu: { cpu->regs.esi += 0x1du; cpu->regs.eip = 0x004000d1; break; }
            case 0x004000d1u: { cpu->regs.eip = !GET_PF(cpu) ? 0x0040008au : 0x004000d3u; break; }
            case 0x004000d3u: { cpu->regs.eip = pop32(cpu); goto done; }
            case 0x004000d4u: { u32 d = cpu->regs.ecx; if (!d) { cpu->halted = true; break; } u64 n = ((u64)cpu->regs.edx << 32) | cpu->regs.eax; u64 q = n / d; if (q > 0xFFFFFFFFull) { cpu->halted = true; break; } cpu->regs.eax = (u32)q; cpu->regs.edx = (u32)(n % d); cpu->regs.eip = 0x004000d6; break; }
            case 0x004000d6u: { cpu->regs.edi = cpu->regs.edi + cpu->regs.edx * 2u; cpu->regs.eip = 0x004000d9; break; }
            case 0x004000d9u: { cpu->regs.ecx = cpu->regs.ebp; cpu->regs.eip = 0x004000db; break; }
            case 0x004000dbu: { cpu->regs.eax = 0; set_logic32_flags(cpu, 0); cpu->regs.eip = 0x004000dd; break; }
            case 0x004000ddu: { u8 src = read8(cpu, cpu->regs.edi); u8 res = (u8)(get_al(cpu) - src); set_sub8_flags(cpu, get_al(cpu), src, res); cpu->regs.edi += GET_DF(cpu) ? (u32)-1 : 1; cpu->regs.eip = 0x004000de; break; }
            case 0x004000deu: { cpu->regs.eip = GET_ZF(cpu) ? 0x004000e4u : 0x004000e0u; break; }
            case 0x004000e0u: { u8 old = read8(cpu, cpu->regs.edi), src = get_al(cpu), res = (u8)(old + src); write8(cpu, cpu->regs.edi, res); set_add8_flags(cpu, old, src, res); cpu->regs.eip = 0x004000e2; break; }
            case 0x004000e2u: { cpu->regs.eip = !GET_ZF(cpu) ? 0x004000e6u : 0x004000e4u; break; }
            case 0x004000e4u: { u32 old = cpu->regs.ecx; cpu->regs.ecx++; set_inc32_flags(cpu, old, cpu->regs.ecx); cpu->regs.eip = 0x004000e5; break; }
            case 0x004000e5u: { u32 old = cpu->regs.ecx; cpu->regs.ecx++; set_inc32_flags(cpu, old, cpu->regs.ecx); cpu->regs.eip = 0x004000e6; break; }
            case 0x004000e6u: { cpu->regs.edx = read8(cpu, cpu->regs.edi + cpu->regs.eax); cpu->regs.eip = 0x004000ea; break; }
            case 0x004000eau: { u8 c = (u8)(cpu->regs.ecx & 0x1fu); if (c) { u32 old = cpu->regs.edx; u32 res = old << c; cpu->regs.edx = res; SET_CF(cpu, (old >> (32 - c)) & 1u); SET_ZF(cpu, res == 0); SET_SF(cpu, (res & 0x80000000u) != 0); SET_PF(cpu, res); if (c == 1) SET_OF(cpu, ((res ^ old) & 0x80000000u) != 0); } cpu->regs.eip = 0x004000ec; break; }
            case 0x004000ecu: { u32 addr = cpu->regs.esp + cpu->regs.eax * 4u + 0x34u; u32 old = read32(cpu, addr), src = cpu->regs.edx, res = old + src; write32(cpu, addr, res); set_add32_flags(cpu, old, src, res); cpu->regs.eip = 0x004000f0; break; }
            case 0x004000f0u: { u32 old = cpu->regs.eax; cpu->regs.eax--; set_dec32_flags(cpu, old, cpu->regs.eax); cpu->regs.eip = 0x004000f1; break; }
            case 0x004000f1u: { cpu->regs.eip = GET_PF(cpu) ? 0x004000e6u : 0x004000f3u; break; }
            case 0x004000f3u: { set_logic32_flags(cpu, cpu->regs.ebx); cpu->regs.eip = 0x004000f5; break; }
            case 0x004000f5u: { cpu->regs.eip = (!GET_ZF(cpu) && (GET_SF(cpu) == GET_OF(cpu))) ? 0x00400104u : 0x004000f7u; break; }
            case 0x004000f7u: { u32 addr = cpu->regs.edi + cpu->regs.ebx; u8 old = read8(cpu, addr); u8 res = (u8)(old >> 1); write8(cpu, addr, res); SET_CF(cpu, old & 1u); SET_OF(cpu, old & 0x80u); SET_ZF(cpu, res == 0); SET_SF(cpu, (res & 0x80u) != 0); SET_PF(cpu, res); cpu->regs.eip = 0x004000fa; break; }
            case 0x004000fau: { cpu->regs.eip = !GET_ZF(cpu) ? 0x004000ffu : 0x004000fcu; break; }
            case 0x004000fcu: { u32 addr = cpu->regs.edi + cpu->regs.ebx; u8 old = read8(cpu, addr); u8 cf = GET_CF(cpu) ? 1u : 0u; u8 res = (u8)((old << 1) | cf); write8(cpu, addr, res); SET_CF(cpu, old & 0x80u); SET_OF(cpu, (((res >> 7) & 1u) ^ (GET_CF(cpu) ? 1u : 0u)) != 0); cpu->regs.eip = 0x004000ff; break; }
            case 0x004000ffu: { cpu->regs.ebx = ~cpu->regs.ebx; cpu->regs.eip = 0x00400101; break; }
            case 0x00400101u: { u32 addr = cpu->regs.edi + cpu->regs.ebx; u8 old = read8(cpu, addr), res = (u8)(old + 1u); write8(cpu, addr, res); set_add8_flags(cpu, old, 1, res); cpu->regs.eip = 0x00400104; break; }
            case 0x00400104u: { cpu->regs.edi = pop32(cpu); cpu->regs.esi = pop32(cpu); cpu->regs.ebp = pop32(cpu); pop32(cpu); cpu->regs.ebx = pop32(cpu); cpu->regs.edx = pop32(cpu); cpu->regs.ecx = pop32(cpu); cpu->regs.eax = pop32(cpu); cpu->regs.eip = 0x00400105; break; }
            case 0x00400105u: { u32 old = cpu->regs.esi; cpu->regs.esi++; set_inc32_flags(cpu, old, cpu->regs.esi); cpu->regs.eip = 0x00400106; break; }
            case 0x00400106u: { cpu->regs.eip = 0x0040009du; break; }
            default: goto done;
        }
        if (cpu->regs.eip < 0x0040000cu || cpu->regs.eip > 0x00400106u) goto done;
    }

done:
    cpu->cycle_count++;
    if (ENV_SWITCH("WIN32_TRACE_CRINKLER_HLE")) {
        fprintf(stderr, "CRINKLER_HLE chunk eip=%08X eax=%08X ebx=%08X ecx=%08X edx=%08X esi=%08X edi=%08X esp=%08X flags=%08X\n",
                cpu->regs.eip, cpu->regs.eax, cpu->regs.ebx, cpu->regs.ecx, cpu->regs.edx, cpu->regs.esi, cpu->regs.edi, cpu->regs.esp, cpu->regs.eflags);
    }
    return TRUE;
}

static inline BOOL trace_cpu_progress_enabled(void) {
    static int initialized = 0;
    static BOOL enabled = FALSE;
    if (!initialized) {
        enabled = getenv("WIN32_TRACE_CPU") != NULL;
        initialized = 1;
    }
    return enabled;
}


static inline void trace_instruction_if_enabled(CPUState* cpu, u32 eip, u8 opcode) {
    static int initialized = 0;
    static unsigned long long limit = 0;
    static unsigned long long start_cycle = 0;
    static unsigned long long count = 0;
    if (!initialized) {
        const char* env = getenv("WIN32_TRACE_INSN_LIMIT");
        const char* start = getenv("WIN32_TRACE_CYCLE_START");
        if (env && *env) limit = strtoull(env, NULL, 0);
        if (start && *start) start_cycle = strtoull(start, NULL, 0);
        initialized = 1;
    }
    if (limit && cpu->cycle_count >= start_cycle && count < limit) {
        fprintf(stderr, "INSN %llu CYC=%llu EIP=%08X OP=%02X EAX=%08X EBX=%08X ECX=%08X EDX=%08X ESI=%08X EDI=%08X ESP=%08X EBP=%08X EFLAGS=%08X\n",
                count, (unsigned long long)cpu->cycle_count, eip, opcode,
                cpu->regs.eax, cpu->regs.ebx, cpu->regs.ecx, cpu->regs.edx,
                cpu->regs.esi, cpu->regs.edi, cpu->regs.esp, cpu->regs.ebp, cpu->regs.eflags);
        count++;
    }
}

static void trace_dump_on_unpacked_entry(CPUState* cpu) {
    static int initialized = 0;
    static BOOL enabled = FALSE;
    static BOOL halt_on_dump = FALSE;
    static const char* dump_path = NULL;
    static int dumped = 0;
    if (!initialized) {
        dump_path = getenv("WIN32_DUMP_ON_UNPACK");
        enabled = dump_path && *dump_path;
        halt_on_dump = getenv("WIN32_HALT_ON_UNPACK") != NULL;
        initialized = 1;
    }
    if (dumped || !enabled) return;
    if (cpu->regs.eip < 0x00420000 || cpu->regs.eip >= 0x00440000) return;
    dumped = 1;
    const char* path = dump_path;
    if (!path || !*path) path = "/tmp/win32_unpacked.bin";
    FILE* f = fopen(path, "wb");
    if (f) {
        u32 base = 0x00400000;
        u32 size = 0x01000000;
        if (base + size <= cpu->memory_size) {
            fwrite(cpu->memory + base, 1, size, f);
        }
        fclose(f);
        fprintf(stderr, "Dumped unpacked image window to %s at EIP=%08X\n", path, cpu->regs.eip);
    }
    if (halt_on_dump) {
        cpu->halted = true;
    }
}


static void trace_export_hash(CPUState* cpu) {
    static int initialized = 0;
    static BOOL enabled = FALSE;
    if (!initialized) {
        enabled = getenv("WIN32_TRACE_EXPORT_HASH") != NULL;
        initialized = 1;
    }
    if (!enabled || cpu->regs.eip != 0x00420C98) return;
    u32 end = cpu->regs.esi;
    u32 start = end;
    while (start > 0 && end - start < 128 && cpu->memory[start - 1] != 0) start--;
    const char* name = (start < cpu->memory_size) ? (const char*)(cpu->memory + start) : "?";
    u32 slot = 0x00459800u + ((cpu->regs.eax >> 20) * 4u);
    if (slot == 0x0045BAA8u || strstr(name, "Heap") || strstr(name, "GetProcessHeap") || strstr(name, "CreateWindow") || strstr(name, "GetDC")) {
        fprintf(stderr, "EXPORT_HASH base=%08X name=%s eax=%08X slot=%08X target=%08X\n",
                cpu->regs.ebp, name, cpu->regs.eax, slot, cpu->regs.edx);
    }
}

static void trace_import_entry(CPUState* cpu) {
    static int initialized = 0;
    static BOOL enabled = FALSE;
    static int printed = 0;
    if (!initialized) {
        enabled = getenv("WIN32_TRACE_IMPORT_ENTRY") != NULL;
        initialized = 1;
    }
    if (!enabled || printed || cpu->regs.eip != 0x00420C49) return;
    printed = 1;
    fprintf(stderr, "IMPORT_ENTRY esp=%08X stack=%08X,%08X,%08X,%08X ebx=%08X ebp=%08X\n",
            cpu->regs.esp, read32(cpu, cpu->regs.esp), read32(cpu, cpu->regs.esp + 4),
            read32(cpu, cpu->regs.esp + 8), read32(cpu, cpu->regs.esp + 12),
            cpu->regs.ebx, cpu->regs.ebp);
}

static u32 g_current_seg_base = 0;
static BOOL g_current_addr_size_16 = FALSE;
static BOOL g_current_seg_override = FALSE;
static u32 g_current_ss_base = 0;

static ModRMResult decode_modrm32(CPUState* cpu, u8 modrm) {
    ModRMResult result = {0};
    u8 mod = modrm >> 6;
    u8 reg = (modrm >> 3) & 0x07;
    u8 rm = modrm & 0x07;
    
    result.reg_num = reg;
    
    if (mod == 3) {
        /* Register mode */
        result.is_reg = 1;
        result.reg = get_reg32(cpu, rm);
        return result;
    }
    
    /* Memory mode */
    result.is_reg = 0;

    if (g_current_addr_size_16) {
        /* 16-bit effective-address form, selected by 0x67 in a 32-bit code
         * segment. This is common in Borland/Delphi-era Win32 startup code for
         * TEB/SEH access such as `64 67 8B 16 04 00` = mov edx, fs:[0004].
         * The offset is 16-bit and zero-extended before adding the segment base. */
        u32 bx = cpu->regs.ebx & 0xFFFFu;
        u32 bp = cpu->regs.ebp & 0xFFFFu;
        u32 si = cpu->regs.esi & 0xFFFFu;
        u32 di = cpu->regs.edi & 0xFFFFu;
        u32 off = 0;
        switch (rm) {
            case 0: off = bx + si; break;
            case 1: off = bx + di; break;
            case 2: off = bp + si; break;
            case 3: off = bp + di; break;
            case 4: off = si; break;
            case 5: off = di; break;
            case 6:
                if (mod == 0) {
                    off = read16(cpu, cpu->regs.eip);
                    cpu->regs.eip += 2;
                } else {
                    off = bp;
                }
                break;
            case 7: off = bx; break;
        }
        if (mod == 1) {
            off = (off + (i8)read8(cpu, cpu->regs.eip++)) & 0xFFFFu;
        } else if (mod == 2) {
            off = (off + read16(cpu, cpu->regs.eip)) & 0xFFFFu;
            cpu->regs.eip += 2;
        } else {
            off &= 0xFFFFu;
        }
        u32 base = g_current_seg_base;
        if (!g_current_seg_override && (rm == 2 || rm == 3 || (rm == 6 && mod != 0))) base = g_current_ss_base;
        result.offset = off & 0xFFFFu;
        result.addr = base + result.offset;
        return result;
    }

    u32 base = 0, index = 0, scale = 1, disp = 0;
    
    if (rm == 4) {
        /* SIB byte */
        u8 sib = read8(cpu, cpu->regs.eip++);
        u8 ss = (sib >> 6) & 0x03;
        u8 index_reg = (sib >> 3) & 0x07;
        u8 base_reg = sib & 0x07;
        
        scale = 1 << ss;
        if (index_reg != 4) {
            index = *get_reg32(cpu, index_reg);
        }
        if (base_reg != 5) {
            base = *get_reg32(cpu, base_reg);
        } else if (mod == 0) {
            /* No base, just disp32 */
        } else {
            base = *get_reg32(cpu, 5);  /* EBP */
        }
        
        if (mod == 0 && base_reg == 5) {
            /* disp32 only */
            disp = read32(cpu, cpu->regs.eip);
            cpu->regs.eip += 4;
        } else if (mod == 1) {
            disp = (i8)read8(cpu, cpu->regs.eip++);
        } else if (mod == 2) {
            disp = read32(cpu, cpu->regs.eip);
            cpu->regs.eip += 4;
        }
    } else {
        /* No SIB */
        static const u8 base_regs[8] = {0, 1, 2, 3, 4, 5, 6, 7};  /* EAX,ECX,EDX,EBX,ESP,EBP,ESI,EDI */
        
        if (rm == 5 && mod == 0) {
            /* Direct disp32 */
            disp = read32(cpu, cpu->regs.eip);
            cpu->regs.eip += 4;
        } else {
            base = *get_reg32(cpu, base_regs[rm]);
            if (mod == 1) {
                disp = (i8)read8(cpu, cpu->regs.eip++);
            } else if (mod == 2) {
                disp = read32(cpu, cpu->regs.eip);
                cpu->regs.eip += 4;
            }
        }
    }
    
    result.offset = base + (index * scale) + disp;
    result.addr = result.offset + g_current_seg_base;
    return result;
}

/* Initialize CPU state */
void i386_init(CPUState* cpu, u8* memory, u32 memory_size) {
    memset(cpu, 0, sizeof(CPUState));
    cpu->memory = memory;
    cpu->memory_size = memory_size;
    cpu->protected_mode = false;
    cpu->real_mode = true;
    
    /* Reset registers */
    cpu->regs.eax = 0;
    cpu->regs.ecx = 0;
    cpu->regs.edx = 0;
    cpu->regs.ebx = 0;
    cpu->regs.esp = memory_size;
    cpu->regs.ebp = 0;
    cpu->regs.esi = 0;
    cpu->regs.edi = 0;
    cpu->regs.cs = 0;
    cpu->regs.ds = 0;
    cpu->regs.es = 0;
    cpu->regs.fs = 0;
    cpu->regs.gs = 0;
    cpu->regs.ss = 0;
    cpu->regs.eip = 0;
    cpu->regs.eflags = 0x00000002;
    cpu->halted = false;
    cpu->interrupt_pending = false;
    cpu->cycle_count = 0;
    fpu_reset(cpu);
}

/* Protected-mode segment base lookup.  Identity-flat by default (base 0); the
   DPMI host installs non-zero bases for the aliases it hands to DJGPP code. */
static inline u32 seg_base_for(CPUState* cpu, u16 sel) {
    if (cpu->real_mode) return (u32)sel << 4;
    return cpu->desc[(sel >> 3) & 0x1FFFu].base;
}

/* Relative branch.  Real mode IP wraps within CS: "jmp +B285h" at 0103h
   lands at B388h, whichever way the signed displacement points. */
static inline void branch_rel(CPUState* cpu, i32 rel) {
    if (!cpu->real_mode) {
        cpu->regs.eip += (u32)rel;
        return;
    }

    u32 base = ((u32)cpu->regs.cs) << 4;
    cpu->regs.eip = base + ((cpu->regs.eip - base + (u32)rel) & 0xFFFFu);
}

/* Displacement of a near branch: the operand size selects rel16 or rel32. */
static i32 fetch_near_rel(CPUState* cpu, BOOL operand_size_16) {
    if (operand_size_16) {
        i16 rel = (i16)read16(cpu, cpu->regs.eip);
        cpu->regs.eip += 2;
        return rel;
    }

    i32 rel = (i32)read32(cpu, cpu->regs.eip);
    cpu->regs.eip += 4;
    return rel;
}

void i386_reset(CPUState* cpu) {
    cpu->regs.eip = 0;
    cpu->halted = false;
}

void i386_interrupt(CPUState* cpu, u8 vector) {
    UNUSED(vector);
}

void i386_set_registers(CPUState* cpu, const CPURegisters* regs) {
    cpu->regs = *regs;
}

bool i386_get_cf(CPUState* cpu) { return GET_CF(cpu); }
bool i386_get_zf(CPUState* cpu) { return GET_ZF(cpu); }
bool i386_get_sf(CPUState* cpu) { return GET_SF(cpu); }
bool i386_get_of(CPUState* cpu) { return GET_OF(cpu); }
bool i386_get_pf(CPUState* cpu) { return GET_PF(cpu); }


/* 80386 weighted cycle model.
   This is not a bus-accurate implementation of every addressing form, but it is
   a complete opcode table for all primary and 0F opcodes so frame pacing is no
   longer determined by raw instruction count.  Values are chosen from the 80386
   register-form timing class where implemented, with heavier costs for memory,
   control transfer, interrupts, port I/O, and repeated string operations. */
static const u8 i386_cycles_386_base[256] = {
    [0 ... 255] = 2,
    [0x00]=7,[0x01]=7,[0x02]=6,[0x03]=6,[0x04]=2,[0x05]=2,
    [0x08]=7,[0x09]=7,[0x0A]=6,[0x0B]=6,[0x0C]=2,[0x0D]=2,
    [0x10]=7,[0x11]=7,[0x12]=6,[0x13]=6,[0x14]=2,[0x15]=2,
    [0x18]=7,[0x19]=7,[0x1A]=6,[0x1B]=6,[0x1C]=2,[0x1D]=2,
    [0x20]=7,[0x21]=7,[0x22]=6,[0x23]=6,[0x24]=2,[0x25]=2,
    [0x28]=7,[0x29]=7,[0x2A]=6,[0x2B]=6,[0x2C]=2,[0x2D]=2,
    [0x30]=7,[0x31]=7,[0x32]=6,[0x33]=6,[0x34]=2,[0x35]=2,
    [0x38]=6,[0x39]=6,[0x3A]=6,[0x3B]=6,[0x3C]=2,[0x3D]=2,
    [0x06]=2,[0x07]=4,[0x0E]=2,[0x16]=2,[0x17]=4,[0x1E]=2,[0x1F]=4,
    [0x26]=0,[0x2E]=0,[0x36]=0,[0x3E]=0,[0x64]=0,[0x65]=0,[0x66]=0,[0x67]=0,[0xF0]=0,[0xF2]=0,[0xF3]=0,
    [0x27]=4,[0x2F]=4,[0x37]=4,[0x3F]=4,
    [0x40]=2,[0x41]=2,[0x42]=2,[0x43]=2,[0x44]=2,[0x45]=2,[0x46]=2,[0x47]=2,
    [0x48]=2,[0x49]=2,[0x4A]=2,[0x4B]=2,[0x4C]=2,[0x4D]=2,[0x4E]=2,[0x4F]=2,
    [0x50]=2,[0x51]=2,[0x52]=2,[0x53]=2,[0x54]=2,[0x55]=2,[0x56]=2,[0x57]=2,
    [0x58]=4,[0x59]=4,[0x5A]=4,[0x5B]=4,[0x5C]=4,[0x5D]=4,[0x5E]=4,[0x5F]=4,
    [0x60]=18,[0x61]=24,[0x62]=13,[0x63]=3,[0x68]=2,[0x69]=9,[0x6A]=2,[0x6B]=9,
    [0x6C]=12,[0x6D]=12,[0x6E]=10,[0x6F]=10,
    [0x70]=7,[0x71]=7,[0x72]=7,[0x73]=7,[0x74]=7,[0x75]=7,[0x76]=7,[0x77]=7,
    [0x78]=7,[0x79]=7,[0x7A]=7,[0x7B]=7,[0x7C]=7,[0x7D]=7,[0x7E]=7,[0x7F]=7,
    [0x80]=7,[0x81]=7,[0x82]=7,[0x83]=7,[0x84]=6,[0x85]=6,[0x86]=6,[0x87]=6,
    [0x88]=4,[0x89]=4,[0x8A]=4,[0x8B]=4,[0x8C]=2,[0x8D]=2,[0x8E]=2,[0x8F]=5,
    [0x90]=3,[0x91]=3,[0x92]=3,[0x93]=3,[0x94]=3,[0x95]=3,[0x96]=3,[0x97]=3,
    [0x98]=3,[0x99]=2,[0x9A]=17,[0x9B]=1,[0x9C]=4,[0x9D]=4,[0x9E]=3,[0x9F]=4,
    [0xA0]=4,[0xA1]=4,[0xA2]=2,[0xA3]=2,[0xA4]=7,[0xA5]=7,[0xA6]=10,[0xA7]=10,
    [0xA8]=2,[0xA9]=2,[0xAA]=4,[0xAB]=4,[0xAC]=5,[0xAD]=5,[0xAE]=7,[0xAF]=7,
    [0xB0]=2,[0xB1]=2,[0xB2]=2,[0xB3]=2,[0xB4]=2,[0xB5]=2,[0xB6]=2,[0xB7]=2,
    [0xB8]=2,[0xB9]=2,[0xBA]=2,[0xBB]=2,[0xBC]=2,[0xBD]=2,[0xBE]=2,[0xBF]=2,
    [0xC0]=3,[0xC1]=3,[0xC2]=10,[0xC3]=10,[0xC4]=13,[0xC5]=13,[0xC6]=4,[0xC7]=4,
    [0xC8]=10,[0xC9]=6,[0xCA]=18,[0xCB]=18,[0xCC]=33,[0xCD]=37,[0xCE]=33,[0xCF]=22,
    [0xD0]=3,[0xD1]=3,[0xD2]=3,[0xD3]=3,[0xD4]=17,[0xD5]=19,[0xD6]=2,[0xD7]=4,
    [0xD8]=8,[0xD9]=8,[0xDA]=8,[0xDB]=8,[0xDC]=8,[0xDD]=8,[0xDE]=8,[0xDF]=8,
    [0xE0]=11,[0xE1]=11,[0xE2]=11,[0xE3]=9,[0xE4]=12,[0xE5]=12,[0xE6]=10,[0xE7]=10,
    [0xE8]=7,[0xE9]=7,[0xEA]=12,[0xEB]=7,[0xEC]=13,[0xED]=13,[0xEE]=11,[0xEF]=11,
    [0xF1]=3,[0xF4]=5,[0xF5]=3,[0xF6]=13,[0xF7]=21,[0xF8]=2,[0xF9]=2,[0xFA]=3,[0xFB]=3,[0xFC]=2,[0xFD]=2,[0xFE]=3,[0xFF]=7
};

static const u8 i386_cycles_386_0f[256] = {
    [0 ... 255] = 6,
    [0x00]=10,[0x01]=10,[0x02]=12,[0x03]=12,[0x06]=10,
    [0x20]=6,[0x21]=6,[0x22]=6,[0x23]=6,[0x24]=6,[0x26]=6,
    [0x30]=12,[0x31]=12,[0x32]=12,[0x33]=12,
    [0x40]=6,[0x41]=6,[0x42]=6,[0x43]=6,[0x44]=6,[0x45]=6,[0x46]=6,[0x47]=6,
    [0x48]=6,[0x49]=6,[0x4A]=6,[0x4B]=6,[0x4C]=6,[0x4D]=6,[0x4E]=6,[0x4F]=6,
    [0x80]=7,[0x81]=7,[0x82]=7,[0x83]=7,[0x84]=7,[0x85]=7,[0x86]=7,[0x87]=7,
    [0x88]=7,[0x89]=7,[0x8A]=7,[0x8B]=7,[0x8C]=7,[0x8D]=7,[0x8E]=7,[0x8F]=7,
    [0x90]=4,[0x91]=4,[0x92]=4,[0x93]=4,[0x94]=4,[0x95]=4,[0x96]=4,[0x97]=4,
    [0x98]=4,[0x99]=4,[0x9A]=4,[0x9B]=4,[0x9C]=4,[0x9D]=4,[0x9E]=4,[0x9F]=4,
    [0xA0]=5,[0xA1]=5,[0xA2]=7,[0xA3]=6,[0xA4]=7,[0xA5]=7,[0xA8]=5,[0xA9]=5,[0xAB]=6,[0xAC]=7,[0xAD]=7,[0xAF]=9,
    [0xB0]=6,[0xB1]=6,[0xB2]=6,[0xB3]=6,[0xB4]=6,[0xB5]=6,[0xB6]=3,[0xB7]=3,[0xBA]=7,[0xBB]=6,[0xBC]=10,[0xBD]=10,[0xBE]=3,[0xBF]=3,
    [0xC0]=6,[0xC1]=6,[0xC8]=6,[0xC9]=6,[0xCA]=6,[0xCB]=6,[0xCC]=6,[0xCD]=6,[0xCE]=6,[0xCF]=6
};

static inline u32 i386_rep_iterations(u8 opcode, u8 repeat_prefix, u32 ecx_before, u32 ecx_after) {
    if(!(repeat_prefix == 0xF2 || repeat_prefix == 0xF3)) return 1u;
    switch(opcode){
        case 0x6C: case 0x6D: case 0x6E: case 0x6F:
        case 0xA4: case 0xA5: case 0xA6: case 0xA7:
        case 0xAA: case 0xAB: case 0xAC: case 0xAD:
        case 0xAE: case 0xAF:
            return ecx_before >= ecx_after ? (ecx_before - ecx_after) : ecx_before;
        default: return 1u;
    }
}

static inline u32 i386_estimate_386_cycles(CPUState* cpu, u8 opcode, u8 repeat_prefix, u32 ecx_before, u32 instr_eip) {
    u32 c = i386_cycles_386_base[opcode];
    if(opcode == 0x0F){
        u8 op2 = read8(cpu, instr_eip + 1u);
        c = i386_cycles_386_0f[op2];
    }
    if((repeat_prefix == 0xF2 || repeat_prefix == 0xF3) &&
       ((opcode >= 0x6C && opcode <= 0x6F) ||
        opcode == 0xA4 || opcode == 0xA5 || opcode == 0xA6 || opcode == 0xA7 ||
        opcode == 0xAA || opcode == 0xAB || opcode == 0xAC || opcode == 0xAD ||
        opcode == 0xAE || opcode == 0xAF)){
        u32 n = i386_rep_iterations(opcode, repeat_prefix, ecx_before, cpu->regs.ecx);
        if(n == 0) return 2;
        return 5u + c * n;
    }
    return c ? c : 1u;
}

/* Main instruction decoder */
static void execute_instruction(CPUState* cpu) {
    if (try_fast_crinkler20_worship(cpu)) {
        return;
    }
    trace_dump_on_unpacked_entry(cpu);
    trace_import_entry(cpu);
    trace_export_hash(cpu);
    u8 opcode;
    u8 repeat_prefix = 0;
    BOOL operand_size_16 = cpu->real_mode ? TRUE : FALSE;
    BOOL address_size_16 = cpu->real_mode ? TRUE : FALSE;
    u32 seg_base = seg_base_for(cpu, cpu->regs.ds);
    BOOL seg_override = FALSE;

    /* Handle common prefixes */
    for (;;) {
        opcode = read8(cpu, cpu->regs.eip++);
        if (!(opcode == 0x2E || opcode == 0x36 || opcode == 0x3E ||
              opcode == 0x26 || opcode == 0x64 || opcode == 0x65 ||
              opcode == 0x66 || opcode == 0x67 || opcode == 0xF0 ||
              opcode == 0xF2 || opcode == 0xF3)) {
            break;
        }
        if (opcode == 0xF2 || opcode == 0xF3) {
            repeat_prefix = opcode;
        } else if (opcode == 0x66) {
            operand_size_16 = !operand_size_16;
        } else if (opcode == 0x67) {
            address_size_16 = !address_size_16;
        } else if (opcode == 0x26) {
            seg_base = seg_base_for(cpu, cpu->regs.es); seg_override = TRUE;
        } else if (opcode == 0x2E) {
            seg_base = seg_base_for(cpu, cpu->regs.cs); seg_override = TRUE;
        } else if (opcode == 0x36) {
            seg_base = seg_base_for(cpu, cpu->regs.ss); seg_override = TRUE;
        } else if (opcode == 0x3E) {
            seg_base = seg_base_for(cpu, cpu->regs.ds); seg_override = TRUE;
        } else if (opcode == 0x64) {
            seg_base = seg_base_for(cpu, cpu->regs.fs); seg_override = TRUE;
        } else if (opcode == 0x65) {
            seg_base = seg_base_for(cpu, cpu->regs.gs); seg_override = TRUE;
        }
    }

    g_current_seg_base = seg_base;
    g_current_addr_size_16 = address_size_16;
    g_current_seg_override = seg_override;
    g_current_ss_base = seg_base_for(cpu, cpu->regs.ss);
    /* ES base for string-instruction destinations (real: es<<4; PM: descriptor). */
    u32 es_base = seg_base_for(cpu, cpu->regs.es);
    u32 dbg_eip0 = cpu->regs.eip - 1;
    u8 dbg_opcode = opcode;
    u32 cycle_ecx_before = cpu->regs.ecx;
    BOOL dbg_range = ENV_SWITCH("WIN32_TRACE_RANGE") && ((dbg_eip0 >= 0x10010AB0u && dbg_eip0 <= 0x10010B70u) || (dbg_eip0 >= 0x10010D78u && dbg_eip0 <= 0x10010D88u));
    if (dbg_range) {
        fprintf(stderr, "RANGE before EIP=%08X OP=%02X ESP=%08X EBP=%08X EAX=%08X EBX=%08X ECX=%08X EDX=%08X bytes=%02X %02X %02X %02X\n",
                dbg_eip0, dbg_opcode, cpu->regs.esp, cpu->regs.ebp, cpu->regs.eax, cpu->regs.ebx, cpu->regs.ecx, cpu->regs.edx,
                read8(cpu, dbg_eip0), read8(cpu, dbg_eip0+1), read8(cpu, dbg_eip0+2), read8(cpu, dbg_eip0+3));
    }
    if (ENV_SWITCH("WIN32_TRACE_BADFLOW")) {
        u32 eip0 = cpu->regs.eip - 1;
        static int badflow_count = 0;
        static u32 last_eip = 0, last_op = 0, last_esp = 0, last_eax = 0, last_ebx = 0, last_ecx = 0, last_edx = 0, last_esi = 0, last_edi = 0, last_ebp = 0, last_eflags = 0;
        if (last_esp >= 0x00100000u && cpu->regs.esp < 0x00100000u) {
            fprintf(stderr, "BADFLOW_TRANSITION prevEIP=%08X prevOP=%02X prevESP=%08X prevEAX=%08X prevEBX=%08X prevECX=%08X prevEDX=%08X prevESI=%08X prevEDI=%08X prevEBP=%08X prevFLAGS=%08X nowEIP=%08X nowOP=%02X nowESP=%08X bytes=%02X %02X %02X %02X %02X %02X %02X %02X\n",
                    last_eip, last_op, last_esp, last_eax, last_ebx, last_ecx, last_edx, last_esi, last_edi, last_ebp, last_eflags, eip0, opcode, cpu->regs.esp,
                    read8(cpu, last_eip - 3), read8(cpu, last_eip - 2), read8(cpu, last_eip - 1), read8(cpu, last_eip), read8(cpu, last_eip + 1), read8(cpu, last_eip + 2), read8(cpu, last_eip + 3), read8(cpu, last_eip + 4));
        }
        if (!(last_eip >= 0x00430000u && last_eip < 0x10000000u) && (eip0 >= 0x00430000u && eip0 < 0x10000000u)) {
            fprintf(stderr, "BADFLOW_MID_EIP prevEIP=%08X prevOP=%02X prevESP=%08X prevEAX=%08X prevEBX=%08X prevECX=%08X prevEDX=%08X prevESI=%08X prevEDI=%08X prevEBP=%08X prevFLAGS=%08X nowEIP=%08X nowOP=%02X nowESP=%08X stack=%08X,%08X,%08X,%08X bytes=%02X %02X %02X %02X %02X %02X\n",
                    last_eip, last_op, last_esp, last_eax, last_ebx, last_ecx, last_edx, last_esi, last_edi, last_ebp, last_eflags,
                    eip0, opcode, cpu->regs.esp, read32(cpu, cpu->regs.esp), read32(cpu, cpu->regs.esp+4), read32(cpu, cpu->regs.esp+8), read32(cpu, cpu->regs.esp+12),
                    read8(cpu, last_eip), read8(cpu,last_eip+1), read8(cpu,last_eip+2), read8(cpu,last_eip+3), read8(cpu,last_eip+4), read8(cpu,last_eip+5));
        }
        if (!((last_eip >= 0x00F00000u && last_eip < 0x01000000u)) && (eip0 >= 0x00F00000u && eip0 < 0x01000000u)) {
            fprintf(stderr, "BADFLOW_EIP_TRANSITION prevEIP=%08X prevOP=%02X prevESP=%08X prevEAX=%08X prevEBX=%08X prevECX=%08X prevEDX=%08X prevESI=%08X prevEDI=%08X prevEBP=%08X prevFLAGS=%08X nowEIP=%08X nowOP=%02X nowESP=%08X stack=%08X,%08X,%08X,%08X\n",
                    last_eip, last_op, last_esp, last_eax, last_ebx, last_ecx, last_edx, last_esi, last_edi, last_ebp, last_eflags, eip0, opcode, cpu->regs.esp,
                    read32(cpu, cpu->regs.esp), read32(cpu, cpu->regs.esp+4), read32(cpu, cpu->regs.esp+8), read32(cpu, cpu->regs.esp+12));
        }
        if (last_eip >= 0x00400000u && eip0 < 0x00400000u) {
            fprintf(stderr, "BADFLOW_LOW_EIP prevEIP=%08X prevOP=%02X prevESP=%08X prevEAX=%08X prevEBX=%08X prevECX=%08X prevEDX=%08X prevESI=%08X prevEDI=%08X prevEBP=%08X prevFLAGS=%08X nowEIP=%08X nowOP=%02X nowESP=%08X stack=%08X,%08X,%08X,%08X\n",
                    last_eip, last_op, last_esp, last_eax, last_ebx, last_ecx, last_edx, last_esi, last_edi, last_ebp, last_eflags, eip0, opcode, cpu->regs.esp,
                    read32(cpu, cpu->regs.esp), read32(cpu, cpu->regs.esp+4), read32(cpu, cpu->regs.esp+8), read32(cpu, cpu->regs.esp+12));
        }
        if (last_eip < 0x20000000u && eip0 >= 0x20000000u) {
            fprintf(stderr, "BADFLOW_HIGH_EIP prevEIP=%08X prevOP=%02X prevESP=%08X prevEAX=%08X prevEBX=%08X prevECX=%08X prevEDX=%08X prevESI=%08X prevEDI=%08X prevEBP=%08X prevFLAGS=%08X nowEIP=%08X nowOP=%02X nowESP=%08X stack=%08X,%08X,%08X,%08X bytes=%02X %02X %02X %02X %02X %02X\n",
                    last_eip, last_op, last_esp, last_eax, last_ebx, last_ecx, last_edx, last_esi, last_edi, last_ebp, last_eflags,
                    eip0, opcode, cpu->regs.esp, read32(cpu, cpu->regs.esp), read32(cpu, cpu->regs.esp+4), read32(cpu, cpu->regs.esp+8), read32(cpu, cpu->regs.esp+12),
                    read8(cpu, last_eip), read8(cpu, last_eip+1), read8(cpu, last_eip+2), read8(cpu, last_eip+3), read8(cpu, last_eip+4), read8(cpu, last_eip+5));
        }
        if ((cpu->regs.esp < 0x00100000u || (eip0 >= 0x00F00000u && eip0 < 0x01000000u)) && badflow_count < 1000) {
            fprintf(stderr, "BADFLOW %d EIP=%08X OP=%02X EAX=%08X EBX=%08X ECX=%08X EDX=%08X ESI=%08X EDI=%08X ESP=%08X EBP=%08X EFLAGS=%08X STK=%08X,%08X,%08X,%08X\n",
                    badflow_count, eip0, opcode, cpu->regs.eax, cpu->regs.ebx, cpu->regs.ecx, cpu->regs.edx, cpu->regs.esi, cpu->regs.edi, cpu->regs.esp, cpu->regs.ebp, cpu->regs.eflags,
                    read32(cpu, cpu->regs.esp), read32(cpu, cpu->regs.esp + 4), read32(cpu, cpu->regs.esp + 8), read32(cpu, cpu->regs.esp + 12));
            badflow_count++;
        }
        last_eip = eip0; last_op = opcode; last_esp = cpu->regs.esp;
        last_eax = cpu->regs.eax; last_ebx = cpu->regs.ebx; last_ecx = cpu->regs.ecx; last_edx = cpu->regs.edx;
        last_esi = cpu->regs.esi; last_edi = cpu->regs.edi; last_ebp = cpu->regs.ebp; last_eflags = cpu->regs.eflags;
    }
    trace_instruction_if_enabled(cpu, cpu->regs.eip - 1, opcode);
    if (ENV_SWITCH("WIN32_TRACE_DIRTYFLAG")) {
        u32 eip0 = cpu->regs.eip - 1;
        static unsigned df_count = 0;
        switch (eip0) {
            case 0x0041A39Au: case 0x0041A3EDu: case 0x0041AF3Bu: case 0x0041AF8Du:
            case 0x0041B241u: case 0x0041B407u: case 0x0041BA26u: case 0x0041CC97u:
            case 0x0041D47Au: case 0x0041D56Bu: case 0x00421CBDu: case 0x00421D84u:
            case 0x00421DC7u: case 0x00421E02u:
                if (df_count < 1000) {
                    u32 s = cpu->regs.esi;
                    u32 a = cpu->regs.eax;
                    u32 d = cpu->regs.edx;
                    fprintf(stderr, "DFLAG %u EIP=%08X ESI=%08X EAX=%08X EDX=%08X fn66s=%08X fn6as=%08X bBCs=%02X fn66a=%08X fn6aa=%08X bBCa=%02X fn66d=%08X fn6ad=%08X bBCd=%02X\n",
                        df_count++, eip0, s, a, d, read32(cpu,s+0x66), read32(cpu,s+0x6a), read8(cpu,s+0xbc), read32(cpu,a+0x66), read32(cpu,a+0x6a), read8(cpu,a+0xbc), read32(cpu,d+0x66), read32(cpu,d+0x6a), read8(cpu,d+0xbc));
                }
                break;
            default: break;
        }
    }

    if (ENV_SWITCH("WIN32_TRACE_OBJDISPATCH")) {
        u32 eip0 = cpu->regs.eip - 1;
        static unsigned od_count = 0;
        if (eip0 >= 0x00418F00u && eip0 <= 0x00419020u && od_count < 2000) {
            u32 s = cpu->regs.esi;
            fprintf(stderr, "OD %u EIP=%08X OP=%02X EAX=%08X AX=%04X EBX=%08X ECX=%08X EDX=%08X ESI=%08X EDI=%08X ESP=%08X EBP=%08X FLAGS=%08X obj0=%08X obj6=%08X objA=%08X fn66=%08X fn6A=%08X bBC=%02X w5C=%04X w92=%04X STK=%08X,%08X,%08X,%08X\n",
                    od_count++, eip0, opcode, cpu->regs.eax, cpu->regs.eax & 0xffffu, cpu->regs.ebx, cpu->regs.ecx, cpu->regs.edx, cpu->regs.esi, cpu->regs.edi, cpu->regs.esp, cpu->regs.ebp, cpu->regs.eflags,
                    read32(cpu,s), read32(cpu,s+6), read32(cpu,s+10), read32(cpu,s+0x66), read32(cpu,s+0x6a), read8(cpu,s+0xbc), read16(cpu,s+0x5c), read16(cpu,s+0x92),
                    read32(cpu,cpu->regs.esp), read32(cpu,cpu->regs.esp+4), read32(cpu,cpu->regs.esp+8), read32(cpu,cpu->regs.esp+12));
        }
    }

    if (ENV_SWITCH("WIN32_TRACE_CURSORFLOW")) {
        u32 eip0 = cpu->regs.eip - 1;
        static unsigned cflow_count = 0;
        if (((eip0 >= 0x0040AF70u && eip0 <= 0x0040B030u) || (eip0 >= 0x00427A80u && eip0 <= 0x00427AE0u) || (eip0 >= 0x00418700u && eip0 <= 0x00418820u)) && cflow_count < 2000) {
            fprintf(stderr, "CFLOW %u EIP=%08X OP=%02X EAX=%08X EBX=%08X ECX=%08X EDX=%08X ESI=%08X EDI=%08X ESP=%08X EBP=%08X FLAGS=%08X STK=%08X,%08X,%08X,%08X\n",
                    cflow_count++, eip0, opcode, cpu->regs.eax, cpu->regs.ebx, cpu->regs.ecx, cpu->regs.edx, cpu->regs.esi, cpu->regs.edi, cpu->regs.esp, cpu->regs.ebp, cpu->regs.eflags,
                    read32(cpu, cpu->regs.esp), read32(cpu, cpu->regs.esp + 4), read32(cpu, cpu->regs.esp + 8), read32(cpu, cpu->regs.esp + 12));
        }
    }

    if (ENV_SWITCH("WIN32_TRACE_CNCSBLIT")) {
        u32 eip0 = cpu->regs.eip - 1;
        static unsigned blt_count = 0;
        if (blt_count < 3000 && (eip0 == 0x10015A01u || eip0 == 0x100159E7u || eip0 == 0x100159DCu || eip0 == 0x100159BEu || eip0 == 0x10015958u || eip0 == 0x1001591Fu)) {
            if (eip0 == 0x10015A01u && cpu->regs.ecx != cpu->regs.edx) {
                /* only log row starts for the tight 24bpp fill loop */
            } else {
                fprintf(stderr, "CNCSBLIT %u EIP=%08X OP=%02X EAX=%08X EBX=%08X ECX=%08X EDX=%08X ESI=%08X EDI=%08X ESP=%08X EBP=%08X FL=%08X B24=%08X B28=%08X B34=%08X B40=%08X B50=%08X B70=%08X B74=%08X B78=%08X\n",
                        blt_count++, eip0, opcode, cpu->regs.eax, cpu->regs.ebx, cpu->regs.ecx, cpu->regs.edx, cpu->regs.esi, cpu->regs.edi, cpu->regs.esp, cpu->regs.ebp, cpu->regs.eflags,
                        read32(cpu,cpu->regs.ebp+0x24), read32(cpu,cpu->regs.ebp+0x28), read32(cpu,cpu->regs.ebp+0x34),
                        read32(cpu,cpu->regs.ebp+0x40), read32(cpu,cpu->regs.ebp+0x50), read32(cpu,cpu->regs.ebp+0x70), read32(cpu,cpu->regs.ebp+0x74), read32(cpu,cpu->regs.ebp+0x78));
            }
        }
    }

    if (ENV_SWITCH("WIN32_TRACE_RLE")) {
        static unsigned rle_count = 0;
        u32 eip0 = cpu->regs.eip - 1;
        if ((eip0 == 0x100126b7u || eip0 == 0x100126bdu || eip0 == 0x100126c0u || eip0 == 0x100126c2u || eip0 == 0x100126c6u || eip0 == 0x10012800u || eip0 == 0x10012802u || eip0 == 0x10012829u) && rle_count < 5000) {
            fprintf(stderr, "RLE %u EIP=%08X EAX=%08X EBX=%08X ECX=%08X EDX=%08X ESI=%08X EDI=%08X ESP=%08X FLAGS=%08X SRC=%02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X\n",
                    rle_count++, eip0, cpu->regs.eax, cpu->regs.ebx, cpu->regs.ecx, cpu->regs.edx,
                    cpu->regs.esi, cpu->regs.edi, cpu->regs.esp, cpu->regs.eflags,
                    read8(cpu, cpu->regs.esi), read8(cpu, cpu->regs.esi+1), read8(cpu, cpu->regs.esi+2), read8(cpu, cpu->regs.esi+3),
                    read8(cpu, cpu->regs.esi+4), read8(cpu, cpu->regs.esi+5), read8(cpu, cpu->regs.esi+6), read8(cpu, cpu->regs.esi+7),
                    read8(cpu, cpu->regs.esi+8), read8(cpu, cpu->regs.esi+9), read8(cpu, cpu->regs.esi+10), read8(cpu, cpu->regs.esi+11),
                    read8(cpu, cpu->regs.esi+12), read8(cpu, cpu->regs.esi+13), read8(cpu, cpu->regs.esi+14), read8(cpu, cpu->regs.esi+15),
                    read8(cpu, cpu->regs.esi+16), read8(cpu, cpu->regs.esi+17), read8(cpu, cpu->regs.esi+18), read8(cpu, cpu->regs.esi+19),
                    read8(cpu, cpu->regs.esi+20), read8(cpu, cpu->regs.esi+21), read8(cpu, cpu->regs.esi+22), read8(cpu, cpu->regs.esi+23),
                    read8(cpu, cpu->regs.esi+24), read8(cpu, cpu->regs.esi+25), read8(cpu, cpu->regs.esi+26), read8(cpu, cpu->regs.esi+27),
                    read8(cpu, cpu->regs.esi+28), read8(cpu, cpu->regs.esi+29), read8(cpu, cpu->regs.esi+30), read8(cpu, cpu->regs.esi+31));
        }
    }

    /* CNCS32 RLE mask expander.
     *
     * Click & Create / CNCS32 uses an image format whose 1bpp mask rows are
     * expanded by the tiny routine at CNCS32!0x10012800.  Some assets contain
     * overlong run-count pairs (for example 0x77,0x77 for a 121-pixel row); the
     * native routine appears to rely on the surrounding decoder never consuming
     * more than the current scanline.  Running the literal guest loop makes EBX
     * wrap below zero and it never returns.  HLE the routine with scanline
     * clipping: it preserves the same bit packing and ESI advancement, but caps
     * every run at the remaining pixel width so the row terminates cleanly. */
    if (dbg_eip0 == 0x10012800u && !ENV_SWITCH("WIN32_DISABLE_CNCS_RLE_HLE")) {
        u32 remaining = cpu->regs.ebx;
        u32 esi = cpu->regs.esi;
        u32 edi = cpu->regs.edi;
        u8 dl = 1;
        u16 last_ax = (u16)(cpu->regs.eax & 0xFFFFu);

        while (remaining != 0) {
            last_ax = read16(cpu, esi);
            esi += 2;
            u32 zero_count = last_ax & 0xFFu;
            if (zero_count > remaining) zero_count = remaining;
            remaining -= zero_count;
            while (zero_count--) {
                u8 carry = (dl & 0x80u) ? 1u : 0u;
                dl = (u8)(dl << 1);
                if (carry) {
                    write8(cpu, edi++, dl);
                    dl = 1;
                }
            }
            if (remaining == 0) break;

            u32 one_count = (last_ax >> 8) & 0xFFu;
            if (one_count > remaining) one_count = remaining;
            remaining -= one_count;
            while (one_count--) {
                u8 carry = (dl & 0x80u) ? 1u : 0u;
                dl = (u8)((dl << 1) | 1u);
                if (carry) {
                    write8(cpu, edi++, dl);
                    dl = 1;
                }
            }
        }

        if (dl != 1) {
            do {
                u8 carry = (dl & 0x80u) ? 1u : 0u;
                dl = (u8)(dl << 1);
                if (carry) {
                    write8(cpu, edi++, dl);
                    break;
                }
            } while (1);
        }

        cpu->regs.eax = (cpu->regs.eax & 0xFFFF0000u) | last_ax;
        cpu->regs.ebx = 0;
        cpu->regs.ecx = 0;
        cpu->regs.edx = (cpu->regs.edx & 0xFFFFFF00u) | dl;
        cpu->regs.esi = esi;
        cpu->regs.edi = edi;
        cpu->regs.eip = pop32(cpu);
        cpu->cycle_count++;
        g_current_seg_base = 0;
        return;
    }

    u32 instr_cycles = 0;

    switch (opcode) {
        /* x87 FPU escapes (0xD8-0xDF).  decode_modrm32 advances EIP over the
           ModR/M + displacement and yields the effective address; fpu_op then
           executes the instruction against the long-double register stack. */
        case 0xD8: case 0xD9: case 0xDA: case 0xDB:
        case 0xDC: case 0xDD: case 0xDE: case 0xDF: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            ModRMResult mm = decode_modrm32(cpu, modrm);
            fpu_op(cpu, opcode, modrm, mm.addr, mm.is_reg ? 0 : 1);
            break;
        }

        /* PUSH/POP */
        case 0x50: case 0x51: case 0x52: case 0x53:
        case 0x54: case 0x55: case 0x56: case 0x57: {
            u8 reg = opcode - 0x50;
            u32 val = *get_reg32(cpu, reg);
            if (operand_size_16) push16(cpu, (u16)val);
            else push32(cpu, val);
            break;
        }
        case 0x58: case 0x59: case 0x5A: case 0x5B:
        case 0x5C: case 0x5D: case 0x5E: case 0x5F: {
            u8 reg = opcode - 0x58;
            if (operand_size_16) set_reg16(cpu, reg, pop16(cpu));
            else *get_reg32(cpu, reg) = pop32(cpu);
            break;
        }
        
        /* Segment pushes */
        case 0x06: if(cpu->real_mode||operand_size_16) push16(cpu, cpu->regs.es); else push32(cpu, cpu->regs.es & 0xFFFF); break;
        case 0x07: cpu->regs.es = (cpu->real_mode||operand_size_16) ? pop16(cpu) : (pop32(cpu) & 0xFFFF); break;
        case 0x0E: if(cpu->real_mode||operand_size_16) push16(cpu, cpu->regs.cs); else push32(cpu, cpu->regs.cs & 0xFFFF); break;
        case 0x16: if(cpu->real_mode||operand_size_16) push16(cpu, cpu->regs.ss); else push32(cpu, cpu->regs.ss & 0xFFFF); break;
        case 0x17: cpu->regs.ss = (cpu->real_mode||operand_size_16) ? pop16(cpu) : (pop32(cpu) & 0xFFFF); break;
        case 0x1E: if(cpu->real_mode||operand_size_16) push16(cpu, cpu->regs.ds); else push32(cpu, cpu->regs.ds & 0xFFFF); break;
        case 0x1F: cpu->regs.ds = (cpu->real_mode||operand_size_16) ? pop16(cpu) : (pop32(cpu) & 0xFFFF); break;
        
        /* PUSH imm */
        case 0x68:
            if (operand_size_16) { push16(cpu, read16(cpu, cpu->regs.eip)); cpu->regs.eip += 2; }
            else { push32(cpu, read32(cpu, cpu->regs.eip)); cpu->regs.eip += 4; }
            break;
        case 0x6A:
            if (operand_size_16) push16(cpu, (u16)(i8)read8(cpu, cpu->regs.eip++));
            else push32(cpu, (u32)(i32)(i8)read8(cpu, cpu->regs.eip++));
            break;
        
        /* INC/DEC r16/r32. 0x66 prefixes these opcodes to 16-bit operands;
         * preserving the high half is required by old Visual C++ code that uses
         * `dec si` loop counters while keeping pointer state in ESI. */
        case 0x40: case 0x41: case 0x42: case 0x43:
        case 0x44: case 0x45: case 0x46: case 0x47: {
            u8 reg = opcode - 0x40;
            if (operand_size_16) {
                u16 old = get_reg16(cpu, reg);
                u16 res = (u16)(old + 1);
                set_reg16(cpu, reg, res);
                SET_ZF(cpu, res == 0);
                SET_SF(cpu, (res & 0x8000u) != 0);
                SET_OF(cpu, old == 0x7FFFu);
                SET_PF(cpu, res);
            } else {
                u32 old = *get_reg32(cpu, reg);
                u32 res = old + 1;
                *get_reg32(cpu, reg) = res;
                SET_ZF(cpu, res == 0);
                SET_SF(cpu, (res & 0x80000000u) != 0);
                SET_OF(cpu, old == 0x7FFFFFFFu);
                SET_PF(cpu, res);
            }
            break;
        }
        case 0x48: case 0x49: case 0x4A: case 0x4B:
        case 0x4C: case 0x4D: case 0x4E: case 0x4F: {
            u8 reg = opcode - 0x48;
            if (operand_size_16) {
                u16 old = get_reg16(cpu, reg);
                u16 res = (u16)(old - 1);
                set_reg16(cpu, reg, res);
                SET_ZF(cpu, res == 0);
                SET_SF(cpu, (res & 0x8000u) != 0);
                SET_OF(cpu, old == 0x8000u);
                SET_PF(cpu, res);
            } else {
                u32 old = *get_reg32(cpu, reg);
                u32 res = old - 1;
                *get_reg32(cpu, reg) = res;
                SET_ZF(cpu, res == 0);
                SET_SF(cpu, (res & 0x80000000u) != 0);
                SET_OF(cpu, old == 0x80000000u);
                SET_PF(cpu, res);
            }
            break;
        }        
        /* MOV reg16/32, imm16/32 */
        case 0xB8: case 0xB9: case 0xBA: case 0xBB:
        case 0xBC: case 0xBD: case 0xBE: case 0xBF: {
            u8 reg = opcode - 0xB8;
            if (operand_size_16) {
                u16 v = read16(cpu, cpu->regs.eip);
                cpu->regs.eip += 2;
                set_reg16(cpu, reg, v);
            } else {
                u32 v = read32(cpu, cpu->regs.eip);
                cpu->regs.eip += 4;
                *get_reg32(cpu, reg) = v;
            }
            break;
        }
        
        /* MOV reg8, imm8 */
        case 0xB0: cpu->regs.eax = (cpu->regs.eax & 0xFFFFFF00) | read8(cpu, cpu->regs.eip++); break;
        case 0xB1: cpu->regs.ecx = (cpu->regs.ecx & 0xFFFFFF00) | read8(cpu, cpu->regs.eip++); break;
        case 0xB2: cpu->regs.edx = (cpu->regs.edx & 0xFFFFFF00) | read8(cpu, cpu->regs.eip++); break;
        case 0xB3: cpu->regs.ebx = (cpu->regs.ebx & 0xFFFFFF00) | read8(cpu, cpu->regs.eip++); break;
        case 0xB4: cpu->regs.eax = (cpu->regs.eax & 0xFFFF00FF) | (read8(cpu, cpu->regs.eip++) << 8); break;
        case 0xB5: cpu->regs.ecx = (cpu->regs.ecx & 0xFFFF00FF) | (read8(cpu, cpu->regs.eip++) << 8); break;
        case 0xB6: cpu->regs.edx = (cpu->regs.edx & 0xFFFF00FF) | (read8(cpu, cpu->regs.eip++) << 8); break;
        case 0xB7: cpu->regs.ebx = (cpu->regs.ebx & 0xFFFF00FF) | (read8(cpu, cpu->regs.eip++) << 8); break;

        /* MOV AL, moffs8 */
        case 0xA0: {
            u32 off = address_size_16 ? read16(cpu, cpu->regs.eip) : read32(cpu, cpu->regs.eip);
            cpu->regs.eip += address_size_16 ? 2 : 4;
            u32 addr = seg_base + off;
            cpu->regs.eax = (cpu->regs.eax & 0xFFFFFF00) | read8(cpu, addr);
            break;
        }
        /* MOV AX/EAX, moffs16/32 */
        case 0xA1: {
            u32 off = address_size_16 ? read16(cpu, cpu->regs.eip) : read32(cpu, cpu->regs.eip);
            cpu->regs.eip += address_size_16 ? 2 : 4;
            u32 addr = seg_base + off;
            if (operand_size_16) set_reg16(cpu, 0, read16(cpu, addr));
            else cpu->regs.eax = read32(cpu, addr);
            break;
        }
        /* MOV moffs8, AL */
        case 0xA2: {
            u32 off = address_size_16 ? read16(cpu, cpu->regs.eip) : read32(cpu, cpu->regs.eip);
            cpu->regs.eip += address_size_16 ? 2 : 4;
            u32 addr = seg_base + off;
            write8(cpu, addr, cpu->regs.eax & 0xFF);
            break;
        }
        /* MOV moffs16/32, AX/EAX */
        case 0xA3: {
            u32 off = address_size_16 ? read16(cpu, cpu->regs.eip) : read32(cpu, cpu->regs.eip);
            cpu->regs.eip += address_size_16 ? 2 : 4;
            u32 addr = seg_base + off;
            if (operand_size_16) write16(cpu, addr, get_reg16(cpu, 0));
            else write32(cpu, addr, cpu->regs.eax);
            break;
        }

        /* LES/LDS: m16:16 in 16-bit operand size, m16:32 in 32-bit operand size. */
        case 0xC4:
        case 0xC5: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            ModRMResult m = decode_modrm32(cpu, modrm);
            if (m.is_reg) { break; }
            u32 offset = operand_size_16 ? (u32)read16(cpu, m.addr) : read32(cpu, m.addr);
            u16 seg = read16(cpu, m.addr + (operand_size_16 ? 2u : 4u));
            u8 reg = (modrm >> 3) & 0x07;
            if (operand_size_16) set_reg16(cpu, reg, (u16)offset);
            else *get_reg32(cpu, reg) = offset;
            if (opcode == 0xC4) cpu->regs.es = seg;
            else cpu->regs.ds = seg;
            break;
        }

        /* String instructions.
           In real mode the address-size attribute controls SI/DI/CX width:
           a 16-bit string operation wraps the low word while preserving the
           upper half of the 32-bit register.  Segment overrides apply to the
           source operand only; the destination is always ES.  F2 and F3 both
           repeat MOVS/STOS/LODS (their distinction matters only to CMPS/SCAS). */
#define STR_GET_INDEX(reg) (address_size_16 ? ((reg) & 0xFFFFu) : (reg))
#define STR_SET_INDEX(reg, value) do { \
            if (address_size_16) (reg) = ((reg) & 0xFFFF0000u) | ((value) & 0xFFFFu); \
            else (reg) = (value); \
        } while (0)
#define STR_ADVANCE(reg, amount) do { \
            u32 _v = STR_GET_INDEX(reg); \
            _v = GET_DF(cpu) ? (_v - (u32)(amount)) : (_v + (u32)(amount)); \
            STR_SET_INDEX(reg, _v); \
        } while (0)
#define STR_GET_COUNT() (address_size_16 ? (cpu->regs.ecx & 0xFFFFu) : cpu->regs.ecx)
#define STR_SET_COUNT(value) do { \
            if (address_size_16) cpu->regs.ecx = (cpu->regs.ecx & 0xFFFF0000u) | ((value) & 0xFFFFu); \
            else cpu->regs.ecx = (value); \
        } while (0)
#define STR_HAS_REP() (repeat_prefix == 0xF2 || repeat_prefix == 0xF3)

        case 0xA4: { /* MOVSB */
            u32 count = STR_HAS_REP() ? STR_GET_COUNT() : 1u;
            while (count != 0u) {
                u32 src = seg_base + STR_GET_INDEX(cpu->regs.esi);
                u32 dst = es_base + STR_GET_INDEX(cpu->regs.edi);
                write8(cpu, dst, read8(cpu, src));
                STR_ADVANCE(cpu->regs.esi, 1u);
                STR_ADVANCE(cpu->regs.edi, 1u);
                count--;
                if (STR_HAS_REP()) STR_SET_COUNT(count);
            }
            break;
        }
        case 0xA5: { /* MOVSW/MOVSD */
            u32 width = operand_size_16 ? 2u : 4u;
            u32 count = STR_HAS_REP() ? STR_GET_COUNT() : 1u;
            while (count != 0u) {
                u32 src = seg_base + STR_GET_INDEX(cpu->regs.esi);
                u32 dst = es_base + STR_GET_INDEX(cpu->regs.edi);
                if (operand_size_16) write16(cpu, dst, read16(cpu, src));
                else write32(cpu, dst, read32(cpu, src));
                STR_ADVANCE(cpu->regs.esi, width);
                STR_ADVANCE(cpu->regs.edi, width);
                count--;
                if (STR_HAS_REP()) STR_SET_COUNT(count);
            }
            break;
        }
        case 0xAC: { /* LODSB */
            u32 count = STR_HAS_REP() ? STR_GET_COUNT() : 1u;
            while (count != 0u) {
                u32 src = seg_base + STR_GET_INDEX(cpu->regs.esi);
                *get_reg8(cpu, 0) = read8(cpu, src);
                STR_ADVANCE(cpu->regs.esi, 1u);
                count--;
                if (STR_HAS_REP()) STR_SET_COUNT(count);
            }
            break;
        }
        case 0xAD: { /* LODSW/LODSD */
            u32 width = operand_size_16 ? 2u : 4u;
            u32 count = STR_HAS_REP() ? STR_GET_COUNT() : 1u;
            while (count != 0u) {
                u32 src = seg_base + STR_GET_INDEX(cpu->regs.esi);
                if (operand_size_16) set_reg16(cpu, 0, read16(cpu, src));
                else cpu->regs.eax = read32(cpu, src);
                STR_ADVANCE(cpu->regs.esi, width);
                count--;
                if (STR_HAS_REP()) STR_SET_COUNT(count);
            }
            break;
        }
        case 0xA6: { /* CMPSB */
            u32 count = STR_HAS_REP() ? STR_GET_COUNT() : 1u;
            while (count != 0u) {
                u8 left = read8(cpu, seg_base + STR_GET_INDEX(cpu->regs.esi));
                u8 right = read8(cpu, es_base + STR_GET_INDEX(cpu->regs.edi));
                u8 res = (u8)(left - right);
                SET_CF(cpu, left < right);
                SET_ZF(cpu, res == 0);
                SET_SF(cpu, (res & 0x80u) != 0);
                SET_OF(cpu, ((left ^ right) & (left ^ res) & 0x80u) != 0);
                SET_PF(cpu, res);
                STR_ADVANCE(cpu->regs.esi, 1u);
                STR_ADVANCE(cpu->regs.edi, 1u);
                count--;
                if (STR_HAS_REP()) {
                    STR_SET_COUNT(count);
                    if ((repeat_prefix == 0xF3 && !GET_ZF(cpu)) ||
                        (repeat_prefix == 0xF2 && GET_ZF(cpu))) break;
                }
            }
            break;
        }
        case 0xA7: { /* CMPSW/CMPSD */
            u32 width = operand_size_16 ? 2u : 4u;
            u32 count = STR_HAS_REP() ? STR_GET_COUNT() : 1u;
            while (count != 0u) {
                u32 src = seg_base + STR_GET_INDEX(cpu->regs.esi);
                u32 dst = es_base + STR_GET_INDEX(cpu->regs.edi);
                if (operand_size_16) {
                    u16 left = read16(cpu, src), right = read16(cpu, dst);
                    u16 res = (u16)(left - right);
                    SET_CF(cpu, left < right);
                    SET_ZF(cpu, res == 0);
                    SET_SF(cpu, (res & 0x8000u) != 0);
                    SET_OF(cpu, ((left ^ right) & (left ^ res) & 0x8000u) != 0);
                    SET_PF(cpu, res);
                } else {
                    u32 left = read32(cpu, src), right = read32(cpu, dst);
                    u32 res = left - right;
                    SET_CF(cpu, left < right);
                    SET_ZF(cpu, res == 0);
                    SET_SF(cpu, (res & 0x80000000u) != 0);
                    SET_OF(cpu, ((left ^ right) & (left ^ res) & 0x80000000u) != 0);
                    SET_PF(cpu, res);
                }
                STR_ADVANCE(cpu->regs.esi, width);
                STR_ADVANCE(cpu->regs.edi, width);
                count--;
                if (STR_HAS_REP()) {
                    STR_SET_COUNT(count);
                    if ((repeat_prefix == 0xF3 && !GET_ZF(cpu)) ||
                        (repeat_prefix == 0xF2 && GET_ZF(cpu))) break;
                }
            }
            break;
        }
        case 0xAA: { /* STOSB */
            u32 count = STR_HAS_REP() ? STR_GET_COUNT() : 1u;
            while (count != 0u) {
                u32 dst = es_base + STR_GET_INDEX(cpu->regs.edi);
                write8(cpu, dst, (u8)cpu->regs.eax);
                STR_ADVANCE(cpu->regs.edi, 1u);
                count--;
                if (STR_HAS_REP()) STR_SET_COUNT(count);
            }
            break;
        }
        case 0xAB: { /* STOSW/STOSD */
            u32 width = operand_size_16 ? 2u : 4u;
            u32 count = STR_HAS_REP() ? STR_GET_COUNT() : 1u;
            while (count != 0u) {
                u32 dst = es_base + STR_GET_INDEX(cpu->regs.edi);
                if (operand_size_16) write16(cpu, dst, get_reg16(cpu, 0));
                else write32(cpu, dst, cpu->regs.eax);
                STR_ADVANCE(cpu->regs.edi, width);
                count--;
                if (STR_HAS_REP()) STR_SET_COUNT(count);
            }
            break;
        }
        case 0xAE: { /* SCASB */
            u32 count = STR_HAS_REP() ? STR_GET_COUNT() : 1u;
            while (count != 0u) {
                u8 left = (u8)cpu->regs.eax;
                u8 right = read8(cpu, es_base + STR_GET_INDEX(cpu->regs.edi));
                u8 res = (u8)(left - right);
                SET_CF(cpu, left < right);
                SET_ZF(cpu, res == 0);
                SET_SF(cpu, (res & 0x80u) != 0);
                SET_OF(cpu, ((left ^ right) & (left ^ res) & 0x80u) != 0);
                SET_PF(cpu, res);
                STR_ADVANCE(cpu->regs.edi, 1u);
                count--;
                if (STR_HAS_REP()) {
                    STR_SET_COUNT(count);
                    if ((repeat_prefix == 0xF3 && !GET_ZF(cpu)) ||
                        (repeat_prefix == 0xF2 && GET_ZF(cpu))) break;
                }
            }
            break;
        }
        case 0xAF: { /* SCASW/SCASD */
            u32 width = operand_size_16 ? 2u : 4u;
            u32 count = STR_HAS_REP() ? STR_GET_COUNT() : 1u;
            while (count != 0u) {
                u32 dst = es_base + STR_GET_INDEX(cpu->regs.edi);
                if (operand_size_16) {
                    u16 left = get_reg16(cpu, 0), right = read16(cpu, dst);
                    u16 res = (u16)(left - right);
                    SET_CF(cpu, left < right);
                    SET_ZF(cpu, res == 0);
                    SET_SF(cpu, (res & 0x8000u) != 0);
                    SET_OF(cpu, ((left ^ right) & (left ^ res) & 0x8000u) != 0);
                    SET_PF(cpu, res);
                } else {
                    u32 left = cpu->regs.eax, right = read32(cpu, dst);
                    u32 res = left - right;
                    SET_CF(cpu, left < right);
                    SET_ZF(cpu, res == 0);
                    SET_SF(cpu, (res & 0x80000000u) != 0);
                    SET_OF(cpu, ((left ^ right) & (left ^ res) & 0x80000000u) != 0);
                    SET_PF(cpu, res);
                }
                STR_ADVANCE(cpu->regs.edi, width);
                count--;
                if (STR_HAS_REP()) {
                    STR_SET_COUNT(count);
                    if ((repeat_prefix == 0xF3 && !GET_ZF(cpu)) ||
                        (repeat_prefix == 0xF2 && GET_ZF(cpu))) break;
                }
            }
            break;
        }

        /* String port I/O.  INS writes ES:DI; OUTS reads DS:SI, where a
           segment override applies: "CS OUTSB" sends CS:SI to port DX. */
        case 0x6C:  /* INSB */
        case 0x6D: { /* INSW/INSD */
            u32 width = opcode == 0x6C ? 1u : operand_size_16 ? 2u : 4u;
            u16 port = (u16)cpu->regs.edx;
            u32 count = STR_HAS_REP() ? STR_GET_COUNT() : 1u;
            while (count != 0u) {
                u32 dst = es_base + STR_GET_INDEX(cpu->regs.edi);
                if (width == 1u) write8(cpu, dst, i386_in8(cpu, port));
                else if (width == 2u) write16(cpu, dst, i386_in16(cpu, port));
                else write32(cpu, dst, i386_in32(cpu, port));
                STR_ADVANCE(cpu->regs.edi, width);
                count--;
                if (STR_HAS_REP()) STR_SET_COUNT(count);
            }
            break;
        }
        case 0x6E:  /* OUTSB */
        case 0x6F: { /* OUTSW/OUTSD */
            u32 width = opcode == 0x6E ? 1u : operand_size_16 ? 2u : 4u;
            u16 port = (u16)cpu->regs.edx;
            u32 count = STR_HAS_REP() ? STR_GET_COUNT() : 1u;
            while (count != 0u) {
                u32 src = seg_base + STR_GET_INDEX(cpu->regs.esi);
                if (width == 1u) i386_out8(cpu, port, read8(cpu, src));
                else if (width == 2u) i386_out16(cpu, port, read16(cpu, src));
                else i386_out32(cpu, port, read32(cpu, src));
                STR_ADVANCE(cpu->regs.esi, width);
                count--;
                if (STR_HAS_REP()) STR_SET_COUNT(count);
            }
            break;
        }

#undef STR_HAS_REP
#undef STR_SET_COUNT
#undef STR_GET_COUNT
#undef STR_ADVANCE
#undef STR_SET_INDEX
#undef STR_GET_INDEX

        case 0x08: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            ModRMResult m = decode_modrm32(cpu, modrm);
            u8 reg = (modrm >> 3) & 0x07;
            u8 src = *get_reg8(cpu, reg) & 0xFF;
            u8 val = read_rm8(cpu, &m, modrm);
            u8 res = val | src;
            write_rm8(cpu, &m, modrm, res);
            SET_CF(cpu, 0); SET_OF(cpu, 0);
            SET_ZF(cpu, res == 0);
            SET_SF(cpu, (res & 0x80));
            SET_PF(cpu, res);
            break;
        }
        case 0x09: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            ModRMResult m = decode_modrm32(cpu, modrm);
            u8 reg = (modrm >> 3) & 0x07;
            if (operand_size_16) {
                u16 res = (u16)(read_rm16(cpu, &m) | get_reg16(cpu, reg));
                write_rm16(cpu, &m, res);
                set_logic16_flags(cpu, res);
            } else {
                u32 src = *get_reg32(cpu, reg);
                u32 val = m.is_reg ? *m.reg : read32(cpu, m.addr);
                u32 res = val | src;
                if (m.is_reg) { *m.reg = res; } else { write32(cpu, m.addr, res); }
                SET_CF(cpu, 0); SET_OF(cpu, 0);
                SET_ZF(cpu, res == 0);
                SET_SF(cpu, (res & 0x80000000));
                SET_PF(cpu, res);
            }
            break;
        }
        case 0x0A: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            ModRMResult m = decode_modrm32(cpu, modrm);
            u8 reg = (modrm >> 3) & 0x07;
            u8 src = read_rm8(cpu, &m, modrm);
            u8* dst = get_reg8(cpu, reg);
            u8 res = (*dst & 0xFF) | src;
            *dst = res;
            SET_CF(cpu, 0); SET_OF(cpu, 0);
            SET_ZF(cpu, res == 0);
            SET_SF(cpu, (res & 0x80));
            SET_PF(cpu, res);
            break;
        }
        case 0x0B: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            ModRMResult m = decode_modrm32(cpu, modrm);
            u8 reg = (modrm >> 3) & 0x07;
            if (operand_size_16) {
                u16 src = read_rm16(cpu, &m);
                u16 res = (u16)(get_reg16(cpu, reg) | src);
                set_reg16(cpu, reg, res);
                set_logic16_flags(cpu, res);
            } else {
                u32 src = m.is_reg ? *m.reg : read32(cpu, m.addr);
                u32* dst = get_reg32(cpu, reg);
                u32 res = *dst | src;
                *dst = res;
                SET_CF(cpu, 0); SET_OF(cpu, 0);
                SET_ZF(cpu, res == 0);
                SET_SF(cpu, (res & 0x80000000));
                SET_PF(cpu, res);
            }
            break;
        }
        /* AND AL, imm8 */
        case 0x24: {
            u8 imm = read8(cpu, cpu->regs.eip++);
            u8 al = cpu->regs.eax & 0xFF;
            u8 res = al & imm;
            cpu->regs.eax = (cpu->regs.eax & 0xFFFFFF00) | res;
            SET_CF(cpu, 0); SET_OF(cpu, 0);
            SET_ZF(cpu, res == 0);
            SET_SF(cpu, (res & 0x80));
            SET_PF(cpu, res);
            break;
        }
        /* OR AL, imm8 */
        case 0x0C: {
            u8 imm = read8(cpu, cpu->regs.eip++);
            u8 al = cpu->regs.eax & 0xFF;
            u8 res = al | imm;
            cpu->regs.eax = (cpu->regs.eax & 0xFFFFFF00) | res;
            SET_CF(cpu, 0); SET_OF(cpu, 0);
            SET_ZF(cpu, res == 0);
            SET_SF(cpu, (res & 0x80));
            SET_PF(cpu, res);
            break;
        }
        case 0x0D: {
            if (operand_size_16) {
                u16 imm = read16(cpu, cpu->regs.eip);
                cpu->regs.eip += 2;
                u16 res = (u16)(get_reg16(cpu, 0) | imm);
                set_reg16(cpu, 0, res);
                set_logic16_flags(cpu, res);
            } else {
                u32 imm = read32(cpu, cpu->regs.eip);
                cpu->regs.eip += 4;
                u32 res = cpu->regs.eax | imm;
                cpu->regs.eax = res;
                SET_CF(cpu, 0); SET_OF(cpu, 0);
                SET_ZF(cpu, res == 0);
                SET_SF(cpu, (res & 0x80000000));
                SET_PF(cpu, res);
            }
            break;
        }
        case 0x89: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            ModRMResult m = decode_modrm32(cpu, modrm);
            u8 reg = (modrm >> 3) & 0x07;
            if (operand_size_16) {
                write_rm16(cpu, &m, get_reg16(cpu, reg));
            } else {
                u32 val = *get_reg32(cpu, reg);
                if (m.is_reg) { *m.reg = val; } else { write32(cpu, m.addr, val); }
            }
            break;
        }
        case 0x8B: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            ModRMResult m = decode_modrm32(cpu, modrm);
            u8 reg = (modrm >> 3) & 0x07;
            if (operand_size_16) {
                set_reg16(cpu, reg, read_rm16(cpu, &m));
            } else {
                u32 val = m.is_reg ? *m.reg : read32(cpu, m.addr);
                *get_reg32(cpu, reg) = val;
            }
            break;
        }
        
        /* MOV r/m8, r8 and MOV r8, r/m8 */
        case 0x88: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            ModRMResult m = decode_modrm32(cpu, modrm);
            u8 reg = (modrm >> 3) & 0x07;
            u8 val = *get_reg8(cpu, reg);
            write_rm8(cpu, &m, modrm, val);
            break;
        }
        case 0x8A: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            ModRMResult m = decode_modrm32(cpu, modrm);
            u8 reg = (modrm >> 3) & 0x07;
            u8 val = read_rm8(cpu, &m, modrm);
            *get_reg8(cpu, reg) = val;
            break;
        }
        
        /* MOV r/m16/32, imm16/32 */
        case 0xC7: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            u8 subop = (modrm >> 3) & 0x07;
            if (subop == 0) {
                ModRMResult m = decode_modrm32(cpu, modrm);
                if (operand_size_16) {
                    u16 val = read16(cpu, cpu->regs.eip);
                    cpu->regs.eip += 2;
                    write_rm16(cpu, &m, val);
                } else {
                    u32 val = read32(cpu, cpu->regs.eip);
                    cpu->regs.eip += 4;
                    if (m.is_reg) { *m.reg = val; } else { write32(cpu, m.addr, val); }
                }
            }
            break;
        }
        
        /* MOV r/m8, imm8 */
        case 0xC6: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            u8 subop = (modrm >> 3) & 0x07;
            if (subop == 0) {
                ModRMResult m = decode_modrm32(cpu, modrm);
                u8 val = read8(cpu, cpu->regs.eip++);
                if (m.is_reg) { *m.reg = (*m.reg & 0xFFFFFF00) | val; } else { write8(cpu, m.addr, val); }
            }
            break;
        }
        
        /* LEA */
        case 0x8D: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            ModRMResult m = decode_modrm32(cpu, modrm);
            u8 reg = (modrm >> 3) & 0x07;
            if (operand_size_16) set_reg16(cpu, reg, (u16)m.offset);
            else *get_reg32(cpu, reg) = m.offset;
            break;
        }
        case 0x8F: {  /* POP r/m16/r/m32 */
            u8 modrm = read8(cpu, cpu->regs.eip++);
            u8 subop = (modrm >> 3) & 0x07;
            ModRMResult m = decode_modrm32(cpu, modrm);
            if (subop == 0) {
                if (operand_size_16) {
                    write_rm16(cpu, &m, pop16(cpu));
                } else {
                    u32 val = pop32(cpu);
                    if (m.is_reg) *m.reg = val;
                    else write32(cpu, m.addr, val);
                }
            }
            break;
        }

        /* CALL */
        case 0xE8: {
            if (operand_size_16) { i16 rel = (i16)read16(cpu, cpu->regs.eip); cpu->regs.eip += 2; push16(cpu, (u16)(cpu->regs.eip - (((u32)cpu->regs.cs)<<4))); branch_rel(cpu, rel); }
            else { i32 rel = (i32)read32(cpu, cpu->regs.eip); cpu->regs.eip += 4; push32(cpu, cpu->regs.eip); branch_rel(cpu, rel); }
            break;
        }

        /* JMP */
        case 0xE9: {
            if (operand_size_16) { i16 rel = (i16)read16(cpu, cpu->regs.eip); cpu->regs.eip += 2; branch_rel(cpu, rel); }
            else { i32 rel = (i32)read32(cpu, cpu->regs.eip); cpu->regs.eip += 4; branch_rel(cpu, rel); }
            break;
        }
        case 0xEB: {
            i8 rel = (i8)read8(cpu, cpu->regs.eip++);
            branch_rel(cpu, rel);
            break;
        }
        case 0xEA: { /* JMP ptr16:16 / ptr16:32 */
            if (operand_size_16) { u16 off = read16(cpu,cpu->regs.eip); u16 seg = read16(cpu,cpu->regs.eip+2); cpu->regs.cs=seg; cpu->regs.eip=(((u32)seg)<<4)+off; }
            else { u32 off = read32(cpu,cpu->regs.eip); u16 seg = read16(cpu,cpu->regs.eip+4); cpu->regs.cs=seg; cpu->regs.eip=off; }
            break;
        }
        case 0x9A: { /* CALL ptr16:16 / ptr16:32 */
            if (operand_size_16) { u16 off=read16(cpu,cpu->regs.eip); u16 seg=read16(cpu,cpu->regs.eip+2); u16 ret=(u16)(cpu->regs.eip+4-(((u32)cpu->regs.cs)<<4)); push16(cpu,cpu->regs.cs); push16(cpu,ret); cpu->regs.cs=seg; cpu->regs.eip=(((u32)seg)<<4)+off; }
            else { u32 off=read32(cpu,cpu->regs.eip); u16 seg=read16(cpu,cpu->regs.eip+4); push32(cpu,cpu->regs.cs); push32(cpu,cpu->regs.eip+6); cpu->regs.cs=seg; cpu->regs.eip=off; }
            break;
        }
        case 0xE3: {  /* JCXZ/JECXZ rel8: address size selects CX or ECX. */
            i8 rel = (i8)read8(cpu, cpu->regs.eip++);
            u32 count = address_size_16 ? (cpu->regs.ecx & 0xffffu) : cpu->regs.ecx;
            if (count == 0)
                branch_rel(cpu, rel);
            break;
        }
        
        /* ENTER / RET / LEAVE */
        case 0xC8: { u16 sz=read16(cpu,cpu->regs.eip); cpu->regs.eip+=2; u8 nest=read8(cpu,cpu->regs.eip++); (void)nest; if(operand_size_16){ push16(cpu,(u16)cpu->regs.ebp); set_reg16(cpu,5,(u16)cpu->regs.esp); cpu->regs.esp=(cpu->regs.esp-sz)&0xFFFFFFFFu; } else { push32(cpu,cpu->regs.ebp); cpu->regs.ebp=cpu->regs.esp; cpu->regs.esp-=sz; } break; }
        case 0xC9:
            cpu->regs.esp = cpu->regs.ebp;
            if (operand_size_16) set_reg16(cpu, 5, pop16(cpu)); else cpu->regs.ebp = pop32(cpu);
            break;
        case 0xC3: cpu->regs.eip = operand_size_16 ? ((((u32)cpu->regs.cs)<<4) + pop16(cpu)) : pop32(cpu); break;
        case 0xC2: {
            u16 imm = read16(cpu, cpu->regs.eip);
            cpu->regs.eip += 2;
            cpu->regs.eip = operand_size_16 ? ((((u32)cpu->regs.cs)<<4) + pop16(cpu)) : pop32(cpu);
            cpu->regs.esp += imm;
            break;
        }
        case 0xCB: { u16 off = pop16(cpu); u16 seg = pop16(cpu); cpu->regs.cs = seg; cpu->regs.eip = (((u32)seg)<<4) + off; break; }
        case 0xCA: { u16 imm = read16(cpu, cpu->regs.eip); cpu->regs.eip += 2; u16 off = pop16(cpu); u16 seg = pop16(cpu); cpu->regs.cs = seg; cpu->regs.eip = (((u32)seg)<<4) + off; cpu->regs.esp += imm; break; }
        case 0xCF: { /* IRET */ u16 ip=pop16(cpu); u16 cs=pop16(cpu); u16 fl=pop16(cpu); cpu->regs.cs=cs; cpu->regs.eip=(((u32)cs)<<4)+ip; cpu->regs.eflags=(cpu->regs.eflags&0xffff0000u)|fl; break; }
        
        /* ASCII adjust instructions used by 16-bit DOS code */
        case 0xD4: { /* AAM imm8 */
            u8 base = read8(cpu, cpu->regs.eip++);
            if (!base) { cpu->halted = true; break; }
            u8 alv = get_al(cpu);
            cpu->regs.eax = (cpu->regs.eax & 0xFFFF0000u) | (((u16)(alv / base)) << 8) | (u8)(alv % base);
            SET_ZF(cpu, get_al(cpu) == 0); SET_SF(cpu, (get_al(cpu) & 0x80u) != 0); SET_PF(cpu, get_al(cpu));
            break;
        }
        case 0xD5: { /* AAD imm8 */
            u8 base = read8(cpu, cpu->regs.eip++);
            u8 alv = (u8)((((cpu->regs.eax >> 8) & 0xffu) * base + (cpu->regs.eax & 0xffu)) & 0xffu);
            cpu->regs.eax = (cpu->regs.eax & 0xFFFF0000u) | alv;
            SET_ZF(cpu, alv == 0); SET_SF(cpu, (alv & 0x80u) != 0); SET_PF(cpu, alv);
            break;
        }

        case 0x37: { /* AAA */
            if ((get_al(cpu) & 0x0Fu) > 9 || GET_AF(cpu)) {
                set_al(cpu, (u8)(get_al(cpu) + 6));
                cpu->regs.eax = (cpu->regs.eax & 0xFFFF00FFu) | ((u32)(u8)(((cpu->regs.eax >> 8) & 0xFFu) + 1) << 8);
                SET_AF(cpu, 1); SET_CF(cpu, 1);
            } else {
                SET_AF(cpu, 0); SET_CF(cpu, 0);
            }
            set_al(cpu, (u8)(get_al(cpu) & 0x0Fu));
            SET_ZF(cpu, get_al(cpu) == 0); SET_SF(cpu, (get_al(cpu) & 0x80u) != 0); SET_PF(cpu, get_al(cpu));
            break;
        }
        case 0x3F: { /* AAS */
            if ((get_al(cpu) & 0x0Fu) > 9 || GET_AF(cpu)) {
                set_al(cpu, (u8)(get_al(cpu) - 6));
                cpu->regs.eax = (cpu->regs.eax & 0xFFFF00FFu) | ((u32)(u8)(((cpu->regs.eax >> 8) & 0xFFu) - 1) << 8);
                SET_AF(cpu, 1); SET_CF(cpu, 1);
            } else {
                SET_AF(cpu, 0); SET_CF(cpu, 0);
            }
            set_al(cpu, (u8)(get_al(cpu) & 0x0Fu));
            SET_ZF(cpu, get_al(cpu) == 0); SET_SF(cpu, (get_al(cpu) & 0x80u) != 0); SET_PF(cpu, get_al(cpu));
            break;
        }
        case 0x27: { /* DAA */
            u8 old_al = get_al(cpu);
            bool old_cf = GET_CF(cpu);
            SET_CF(cpu, 0);
            if ((old_al & 0x0Fu) > 9 || GET_AF(cpu)) {
                set_al(cpu, (u8)(old_al + 6));
                SET_CF(cpu, old_cf || (old_al + 6) > 0xFF);
                SET_AF(cpu, 1);
            } else {
                SET_AF(cpu, 0);
            }
            if (old_al > 0x99u || old_cf) {
                set_al(cpu, (u8)(get_al(cpu) + 0x60u));
                SET_CF(cpu, 1);
            }
            SET_ZF(cpu, get_al(cpu) == 0); SET_SF(cpu, (get_al(cpu) & 0x80u) != 0); SET_PF(cpu, get_al(cpu));
            break;
        }
        case 0x2F: { /* DAS */
            u8 old_al = get_al(cpu);
            bool old_cf = GET_CF(cpu);
            SET_CF(cpu, 0);
            if ((old_al & 0x0Fu) > 9 || GET_AF(cpu)) {
                set_al(cpu, (u8)(old_al - 6));
                SET_CF(cpu, old_cf || old_al < 6);
                SET_AF(cpu, 1);
            } else {
                SET_AF(cpu, 0);
            }
            if (old_al > 0x99u || old_cf) {
                set_al(cpu, (u8)(get_al(cpu) - 0x60u));
                SET_CF(cpu, 1);
            }
            SET_ZF(cpu, get_al(cpu) == 0); SET_SF(cpu, (get_al(cpu) & 0x80u) != 0); SET_PF(cpu, get_al(cpu));
            break;
        }

        case 0xD7: { /* XLAT/XLATB: AL = [seg:(E)BX + AL] */
            u32 idx = address_size_16 ? ((cpu->regs.ebx + get_al(cpu)) & 0xFFFFu)
                                      : (cpu->regs.ebx + get_al(cpu));
            u8 v = read8(cpu, seg_base + idx);
            cpu->regs.eax = (cpu->regs.eax & 0xFFFFFF00u) | v;
            break;
        }

        /* NOP */
        case 0x90: break;
        case 0xF5: SET_CF(cpu, !GET_CF(cpu)); break;  /* CMC */
        case 0xF8: SET_CF(cpu, 0); break;  /* CLC */
        case 0xF9: SET_CF(cpu, 1); break;  /* STC */
        case 0xFC: cpu->regs.eflags &= ~EFLAGS_DF; break;  /* CLD */
        case 0xFD: cpu->regs.eflags |= EFLAGS_DF; break;   /* STD */
        
        /* XCHG r/m, r */
        case 0x86: {  /* XCHG r/m8, r8 */
            u8 modrm = read8(cpu, cpu->regs.eip++);
            ModRMResult m = decode_modrm32(cpu, modrm);
            u8 reg = (modrm >> 3) & 0x07;
            u8* rp = get_reg8(cpu, reg);
            u8 rv = *rp & 0xFF;
            u8 mv = read_rm8(cpu, &m, modrm);
            write_rm8(cpu, &m, modrm, rv);
            *rp = mv;
            break;
        }
        case 0x87: {  /* XCHG r/m16/32, r16/32 */
            u8 modrm = read8(cpu, cpu->regs.eip++);
            ModRMResult m = decode_modrm32(cpu, modrm);
            u8 reg = (modrm >> 3) & 0x07;
            if(operand_size_16){
                u16 rv = get_reg16(cpu, reg);
                u16 mv = read_rm16(cpu, &m);
                write_rm16(cpu, &m, rv);
                set_reg16(cpu, reg, mv);
                break;
            }

            u32* rp = get_reg32(cpu, reg);
            u32 rv = *rp;
            u32 mv = m.is_reg ? *m.reg : read32(cpu, m.addr);
            if (m.is_reg) *m.reg = rv; else write32(cpu, m.addr, rv);
            *rp = mv;
            break;
        }

        case 0x8C: {  /* MOV r/m16, Sreg */
            u8 modrm = read8(cpu, cpu->regs.eip++);
            ModRMResult m = decode_modrm32(cpu, modrm);
            u8 sreg = (modrm >> 3) & 7;
            u16 val = 0;
            switch(sreg){ case 0: val=cpu->regs.es; break; case 1: val=cpu->regs.cs; break; case 2: val=cpu->regs.ss; break; case 3: val=cpu->regs.ds; break; case 4: val=cpu->regs.fs; break; case 5: val=cpu->regs.gs; break; }
            write_rm16(cpu,&m,val);
            break;
        }
        case 0x8E: {  /* MOV Sreg, r/m16 */
            u8 modrm = read8(cpu, cpu->regs.eip++);
            ModRMResult m = decode_modrm32(cpu, modrm);
            u8 sreg = (modrm >> 3) & 7;
            u16 val = read_rm16(cpu,&m);
            switch(sreg){ case 0: cpu->regs.es=val; break; case 1: cpu->regs.cs=val; break; case 2: cpu->regs.ss=val; break; case 3: cpu->regs.ds=val; break; case 4: cpu->regs.fs=val; break; case 5: cpu->regs.gs=val; break; }
            break;
        }

        /* XCHG EAX, r32 */
        case 0x91: { u32 t = cpu->regs.eax; cpu->regs.eax = cpu->regs.ecx; cpu->regs.ecx = t; break; }
        case 0x92: { u32 t = cpu->regs.eax; cpu->regs.eax = cpu->regs.edx; cpu->regs.edx = t; break; }
        case 0x93: { u32 t = cpu->regs.eax; cpu->regs.eax = cpu->regs.ebx; cpu->regs.ebx = t; break; }
        case 0x94: { u32 t = cpu->regs.eax; cpu->regs.eax = cpu->regs.esp; cpu->regs.esp = t; break; }
        case 0x95: { u32 t = cpu->regs.eax; cpu->regs.eax = cpu->regs.ebp; cpu->regs.ebp = t; break; }
        case 0x96: { u32 t = cpu->regs.eax; cpu->regs.eax = cpu->regs.esi; cpu->regs.esi = t; break; }
        case 0x97: { u32 t = cpu->regs.eax; cpu->regs.eax = cpu->regs.edi; cpu->regs.edi = t; break; }
        
        /* CBW/CWDE */
        case 0x98:
            if (operand_size_16) {
                set_reg16(cpu, 0, (u16)(i16)(i8)(cpu->regs.eax & 0xFFu));
            } else {
                cpu->regs.eax = (u32)(i32)(i16)(cpu->regs.eax & 0xFFFFu);
            }
            break;
        
        /* CWD/CDQ */
        case 0x99:
            if (operand_size_16) {
                set_reg16(cpu, 2, (get_reg16(cpu, 0) & 0x8000u) ? 0xFFFFu : 0x0000u);
            } else {
                cpu->regs.edx = (cpu->regs.eax & 0x80000000u) ? 0xFFFFFFFFu : 0u;
            }
            break;
        
        /* PUSHFD/POPFD */
        case 0x9C:
            if (operand_size_16) push16(cpu, (u16)cpu->regs.eflags);
            else push32(cpu, cpu->regs.eflags);
            break;
        case 0x9D:
            if (operand_size_16) cpu->regs.eflags = (cpu->regs.eflags & 0xFFFF0000u) | pop16(cpu) | 2;
            else cpu->regs.eflags = pop32(cpu) | 2;
            break;
        
        /* SAHF/LAHF */
        case 0x9E: {
            u8 ah = (cpu->regs.eax >> 8) & 0xFF;
            cpu->regs.eflags = (cpu->regs.eflags & ~(EFLAGS_CF | EFLAGS_PF | EFLAGS_AF | EFLAGS_ZF | EFLAGS_SF)) |
                (ah & (EFLAGS_CF | EFLAGS_PF | EFLAGS_AF | EFLAGS_ZF | EFLAGS_SF)) | 2u;
            break;
        }
        case 0x9F: {
            u8 ah = 0x02u | (GET_CF(cpu) ? 0x01u : 0u) | (GET_PF(cpu) ? 0x04u : 0u) |
                ((cpu->regs.eflags & EFLAGS_AF) ? 0x10u : 0u) |
                (GET_ZF(cpu) ? 0x40u : 0u) | (GET_SF(cpu) ? 0x80u : 0u);
            cpu->regs.eax = (cpu->regs.eax & 0xFFFF00FFu) | ((u32)ah << 8);
            break;
        }
        case 0xA9: {
            if (operand_size_16) {
                u16 imm = read16(cpu, cpu->regs.eip);
                cpu->regs.eip += 2;
                u16 res = (u16)(get_reg16(cpu, 0) & imm);
                set_logic16_flags(cpu, res);
            } else {
                u32 imm = read32(cpu, cpu->regs.eip);
                cpu->regs.eip += 4;
                u32 res = cpu->regs.eax & imm;
                SET_CF(cpu, 0); SET_OF(cpu, 0);
                SET_ZF(cpu, res == 0);
                SET_SF(cpu, (res & 0x80000000));
                SET_PF(cpu, res);
            }
            break;
        }

        /* MOVZX/MOVSX would go here */
        
        /* ADD */
        case 0x03: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            ModRMResult m = decode_modrm32(cpu, modrm);
            u8 reg = (modrm >> 3) & 0x07;
            if (operand_size_16) {
                u16 src = read_rm16(cpu, &m);
                u16 dst = get_reg16(cpu, reg);
                u16 res = (u16)(dst + src);
                set_reg16(cpu, reg, res);
                set_add16_flags(cpu, dst, src, res);
            } else {
                u32 src = m.is_reg ? *m.reg : read32(cpu, m.addr);
                u32 dst = *get_reg32(cpu, reg);
                u32 res = dst + src;
                *get_reg32(cpu, reg) = res;
                SET_CF(cpu, (res < dst));
                SET_ZF(cpu, res == 0);
                SET_SF(cpu, (res & 0x80000000));
                SET_OF(cpu, ((dst ^ res) & (src ^ res) & 0x80000000));
                SET_PF(cpu, res);
            }
            break;
        }
        case 0x05: {
            if (operand_size_16) {
                u16 imm = read16(cpu, cpu->regs.eip);
                cpu->regs.eip += 2;
                u16 src = get_reg16(cpu, 0);
                u16 res = (u16)(src + imm);
                set_reg16(cpu, 0, res);
                set_add16_flags(cpu, src, imm, res);
            } else {
                u32 imm = read32(cpu, cpu->regs.eip);
                cpu->regs.eip += 4;
                u32 src = cpu->regs.eax;
                u32 res = src + imm;
                cpu->regs.eax = res;
                SET_CF(cpu, (res < src));
                SET_ZF(cpu, res == 0);
                SET_SF(cpu, (res & 0x80000000));
                SET_OF(cpu, ((src ^ res) & (imm ^ res) & 0x80000000));
                SET_PF(cpu, res);
            }
            break;
        }

        /* GRP1 - ADD/ADC/OR/SBB/AND/SUB/XOR/CMP r/m16/32, imm16/32 */
        case 0x81: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            u8 subop = (modrm >> 3) & 0x07;
            ModRMResult m = decode_modrm32(cpu, modrm);

            if (operand_size_16) {
                u16 imm = read16(cpu, cpu->regs.eip);
                cpu->regs.eip += 2;
                u16 val = read_rm16(cpu, &m);
                u16 res = val;
                u16 carry = GET_CF(cpu) ? 1u : 0u;
                switch (subop) {
                    case 0: res = (u16)(val + imm); set_add16_flags(cpu, val, imm, res); break;
                    case 1: res = (u16)(val | imm); set_logic16_flags(cpu, res); break;
                    case 2: res = (u16)(val + imm + carry); set_adc16_flags(cpu, val, imm, carry, res); break;
                    case 3: res = (u16)(val - imm - carry); set_sbb16_flags(cpu, val, imm, carry, res); break;
                    case 4: res = (u16)(val & imm); set_logic16_flags(cpu, res); break;
                    case 5: res = (u16)(val - imm); set_sub16_flags(cpu, val, imm, res); break;
                    case 6: res = (u16)(val ^ imm); set_logic16_flags(cpu, res); break;
                    case 7: res = (u16)(val - imm); set_sub16_flags(cpu, val, imm, res); break;
                }
                if (subop != 7) write_rm16(cpu, &m, res);
            } else {
                u32 imm = read32(cpu, cpu->regs.eip);
                cpu->regs.eip += 4;
                u32 val = m.is_reg ? *m.reg : read32(cpu, m.addr);
                u32 res = val;
                u32 carry = GET_CF(cpu) ? 1u : 0u;
                switch (subop) {
                    case 0: res = val + imm; set_add32_flags(cpu, val, imm, res); break;
                    case 1: res = val | imm; set_logic32_flags(cpu, res); break;
                    case 2: res = val + imm + carry; set_adc32_flags(cpu, val, imm, carry, res); break;
                    case 3: res = val - imm - carry; set_sbb32_flags(cpu, val, imm, carry, res); break;
                    case 4: res = val & imm; set_logic32_flags(cpu, res); break;
                    case 5: res = val - imm; set_sub32_flags(cpu, val, imm, res); break;
                    case 6: res = val ^ imm; set_logic32_flags(cpu, res); break;
                    case 7: res = val - imm; set_sub32_flags(cpu, val, imm, res); break;
                }
                if (subop != 7) {
                    if (m.is_reg) *m.reg = res; else write32(cpu, m.addr, res);
                }
            }
            break;
        }

        /* GRP1 - ADD/ADC/OR/SBB/AND/SUB/XOR/CMP with sign-extended imm8 */
        case 0x83: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            u8 subop = (modrm >> 3) & 0x07;
            ModRMResult m = decode_modrm32(cpu, modrm);
            i8 imm8 = (i8)read8(cpu, cpu->regs.eip++);

            if (operand_size_16) {
                u16 src = (u16)(i16)imm8;
                u16 val = read_rm16(cpu, &m);
                u16 res = val;
                u16 carry = GET_CF(cpu) ? 1u : 0u;
                switch (subop) {
                    case 0: res = (u16)(val + src); set_add16_flags(cpu, val, src, res); break;
                    case 1: res = (u16)(val | src); set_logic16_flags(cpu, res); break;
                    case 2: res = (u16)(val + src + carry); set_adc16_flags(cpu, val, src, carry, res); break;
                    case 3: res = (u16)(val - src - carry); set_sbb16_flags(cpu, val, src, carry, res); break;
                    case 4: res = (u16)(val & src); set_logic16_flags(cpu, res); break;
                    case 5: res = (u16)(val - src); set_sub16_flags(cpu, val, src, res); break;
                    case 6: res = (u16)(val ^ src); set_logic16_flags(cpu, res); break;
                    case 7: res = (u16)(val - src); set_sub16_flags(cpu, val, src, res); break;
                }
                if (subop != 7) write_rm16(cpu, &m, res);
            } else {
                u32 src = (u32)(i32)imm8;
                u32 val = m.is_reg ? *m.reg : read32(cpu, m.addr);
                u32 res = val;
                u32 carry = GET_CF(cpu) ? 1u : 0u;
                switch (subop) {
                    case 0: res = val + src; set_add32_flags(cpu, val, src, res); break;
                    case 1: res = val | src; set_logic32_flags(cpu, res); break;
                    case 2: res = val + src + carry; set_adc32_flags(cpu, val, src, carry, res); break;
                    case 3: res = val - src - carry; set_sbb32_flags(cpu, val, src, carry, res); break;
                    case 4: res = val & src; set_logic32_flags(cpu, res); break;
                    case 5: res = val - src; set_sub32_flags(cpu, val, src, res); break;
                    case 6: res = val ^ src; set_logic32_flags(cpu, res); break;
                    case 7: res = val - src; set_sub32_flags(cpu, val, src, res); break;
                }
                if (subop != 7) {
                    if (m.is_reg) *m.reg = res; else write32(cpu, m.addr, res);
                }
            }
            break;
        }
        
        /* SUB */
        case 0x2A: {  /* SUB r8, r/m8 */
            u8 modrm = read8(cpu, cpu->regs.eip++);
            ModRMResult m = decode_modrm32(cpu, modrm);
            u8 reg = (modrm >> 3) & 0x07;
            u8 src = read_rm8(cpu, &m, modrm);
            u8* dstp = get_reg8(cpu, reg);
            u8 dst = *dstp & 0xFF;
            u8 res = (u8)(dst - src);
            *dstp = res;
            SET_CF(cpu, dst < src);
            SET_OF(cpu, ((dst ^ src) & (dst ^ res) & 0x80));
            SET_ZF(cpu, res == 0);
            SET_SF(cpu, (res & 0x80));
            SET_PF(cpu, res);
            break;
        }
        case 0x29: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            ModRMResult m = decode_modrm32(cpu, modrm);
            u8 reg = (modrm >> 3) & 0x07;
            if (operand_size_16) {
                u16 src = get_reg16(cpu, reg);
                u16 val = read_rm16(cpu, &m);
                u16 res = (u16)(val - src);
                write_rm16(cpu, &m, res);
                set_sub16_flags(cpu, val, src, res);
            } else {
                u32 src = *get_reg32(cpu, reg);
                u32 val = m.is_reg ? *m.reg : read32(cpu, m.addr);
                u32 res = val - src;
                if (m.is_reg) { *m.reg = res; } else { write32(cpu, m.addr, res); }
                SET_CF(cpu, (val < src));
                SET_ZF(cpu, res == 0);
                SET_SF(cpu, (res & 0x80000000));
                SET_OF(cpu, ((val ^ src) & (val ^ res) & 0x80000000));
                SET_PF(cpu, res);
            }
            break;
        }
        case 0x2B: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            ModRMResult m = decode_modrm32(cpu, modrm);
            u8 reg = (modrm >> 3) & 0x07;
            if (operand_size_16) {
                u16 src = read_rm16(cpu, &m);
                u16 dst = get_reg16(cpu, reg);
                u16 res = (u16)(dst - src);
                set_reg16(cpu, reg, res);
                set_sub16_flags(cpu, dst, src, res);
            } else {
                u32 src = m.is_reg ? *m.reg : read32(cpu, m.addr);
                u32 dst = *get_reg32(cpu, reg);
                u32 res = dst - src;
                *get_reg32(cpu, reg) = res;
                SET_CF(cpu, (dst < src));
                SET_ZF(cpu, res == 0);
                SET_SF(cpu, (res & 0x80000000));
                SET_OF(cpu, ((dst ^ src) & (dst ^ res) & 0x80000000));
                SET_PF(cpu, res);
            }
            break;
        }
        case 0x2D: {
            if (operand_size_16) {
                u16 imm = read16(cpu, cpu->regs.eip);
                cpu->regs.eip += 2;
                u16 src = get_reg16(cpu, 0);
                u16 res = (u16)(src - imm);
                set_reg16(cpu, 0, res);
                set_sub16_flags(cpu, src, imm, res);
            } else {
                u32 imm = read32(cpu, cpu->regs.eip);
                cpu->regs.eip += 4;
                u32 src = cpu->regs.eax;
                u32 res = src - imm;
                cpu->regs.eax = res;
                SET_CF(cpu, (src < imm));
                SET_ZF(cpu, res == 0);
                SET_SF(cpu, (res & 0x80000000));
                SET_OF(cpu, ((src ^ imm) & (src ^ res) & 0x80000000));
                SET_PF(cpu, res);
            }
            break;
        }

        /* SUB AL, imm8 */
        case 0x2C: {
            u8 imm = read8(cpu, cpu->regs.eip++);
            u8 src = cpu->regs.eax & 0xFF;
            u8 res = src - imm;
            cpu->regs.eax = (cpu->regs.eax & 0xFFFFFF00) | res;
            SET_CF(cpu, (src < imm));
            SET_ZF(cpu, res == 0);
            SET_SF(cpu, res & 0x80);
            SET_OF(cpu, ((src ^ imm) & (src ^ res) & 0x80));
            SET_PF(cpu, res);
            break;
        }

        /* CMP */
        case 0x38: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            ModRMResult m = decode_modrm32(cpu, modrm);
            u8 reg = (modrm >> 3) & 0x07;
            u8 src = *get_reg8(cpu, reg) & 0xFF;
            u8 dst = read_rm8(cpu, &m, modrm);
            u8 res = dst - src;
            SET_CF(cpu, dst < src);
            SET_ZF(cpu, res == 0);
            SET_SF(cpu, res & 0x80);
            SET_OF(cpu, ((dst ^ src) & (dst ^ res) & 0x80));
            SET_PF(cpu, res);
            break;
        }
        case 0x39: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            ModRMResult m = decode_modrm32(cpu, modrm);
            u8 reg = (modrm >> 3) & 0x07;
            if (operand_size_16) {
                u16 src = get_reg16(cpu, reg);
                u16 dst = read_rm16(cpu, &m);
                u16 res = (u16)(dst - src);
                set_sub16_flags(cpu, dst, src, res);
            } else {
                u32 src = *get_reg32(cpu, reg);
                u32 dst = m.is_reg ? *m.reg : read32(cpu, m.addr);
                u32 res = dst - src;
                SET_CF(cpu, dst < src);
                SET_ZF(cpu, res == 0);
                SET_SF(cpu, res & 0x80000000);
                SET_OF(cpu, ((dst ^ src) & (dst ^ res) & 0x80000000));
                SET_PF(cpu, res);
            }
            break;
        }
        case 0x3A: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            ModRMResult m = decode_modrm32(cpu, modrm);
            u8 reg = (modrm >> 3) & 0x07;
            u8 src = read_rm8(cpu, &m, modrm);
            u8 dst = *get_reg8(cpu, reg) & 0xFF;
            u8 res = dst - src;
            SET_CF(cpu, dst < src);
            SET_ZF(cpu, res == 0);
            SET_SF(cpu, res & 0x80);
            SET_OF(cpu, ((dst ^ src) & (dst ^ res) & 0x80));
            SET_PF(cpu, res);
            break;
        }
        case 0x3B: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            ModRMResult m = decode_modrm32(cpu, modrm);
            u8 reg = (modrm >> 3) & 0x07;
            if (operand_size_16) {
                u16 src = read_rm16(cpu, &m);
                u16 dst = get_reg16(cpu, reg);
                u16 res = (u16)(dst - src);
                set_sub16_flags(cpu, dst, src, res);
            } else {
                u32 src = m.is_reg ? *m.reg : read32(cpu, m.addr);
                u32 dst = *get_reg32(cpu, reg);
                u32 res = dst - src;
                SET_CF(cpu, (dst < src));
                SET_ZF(cpu, res == 0);
                SET_SF(cpu, (res & 0x80000000));
                SET_OF(cpu, ((dst ^ src) & (dst ^ res) & 0x80000000));
                SET_PF(cpu, res);
            }
            break;
        }
        case 0x3C: {
            u8 imm = read8(cpu, cpu->regs.eip++);
            u8 src = cpu->regs.eax & 0xFF;  /* AL */
            u8 res = src - imm;
            SET_CF(cpu, src < imm);
            SET_ZF(cpu, res == 0);
            SET_SF(cpu, res & 0x80);
            SET_OF(cpu, ((src ^ imm) & (src ^ res) & 0x80));
            SET_PF(cpu, res);
            break;
        }
        case 0x3D: {
            if (operand_size_16) {
                u16 imm = read16(cpu, cpu->regs.eip);
                cpu->regs.eip += 2;
                u16 src = get_reg16(cpu, 0);
                u16 res = (u16)(src - imm);
                set_sub16_flags(cpu, src, imm, res);
            } else {
                u32 imm = read32(cpu, cpu->regs.eip);
                cpu->regs.eip += 4;
                u32 src = cpu->regs.eax;
                u32 res = src - imm;
                SET_CF(cpu, (src < imm));
                SET_ZF(cpu, res == 0);
                SET_SF(cpu, (res & 0x80000000));
                SET_OF(cpu, ((src ^ imm) & (src ^ res) & 0x80000000));
                SET_PF(cpu, res);
            }
            break;
        }
        
        /* XOR */
        case 0x30: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            u8 reg = (modrm >> 3) & 0x07;
            ModRMResult m = decode_modrm32(cpu, modrm);
            u8 src = *get_reg8(cpu, reg) & 0xFF;
            u8 val = read_rm8(cpu, &m, modrm);
            u8 res = val ^ src;
            write_rm8(cpu, &m, modrm, res);
            SET_CF(cpu, 0);
            SET_OF(cpu, 0);
            SET_ZF(cpu, res == 0);
            SET_SF(cpu, (res & 0x80));
            SET_PF(cpu, res);
            break;
        }
        case 0x31: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            u8 reg = (modrm >> 3) & 0x07;
            ModRMResult m = decode_modrm32(cpu, modrm);
            if (operand_size_16) {
                u16 res = (u16)(read_rm16(cpu, &m) ^ get_reg16(cpu, reg));
                write_rm16(cpu, &m, res);
                set_logic16_flags(cpu, res);
            } else {
                u32 src = *get_reg32(cpu, reg);
                u32 dst = m.is_reg ? *m.reg : read32(cpu, m.addr);
                u32 res = dst ^ src;
                if (m.is_reg) { *m.reg = res; } else { write32(cpu, m.addr, res); }
                SET_CF(cpu, 0);
                SET_OF(cpu, 0);
                SET_ZF(cpu, res == 0);
                SET_SF(cpu, (res & 0x80000000));
                SET_PF(cpu, res);
            }
            break;
        }
        case 0x32: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            ModRMResult m = decode_modrm32(cpu, modrm);
            u8 reg = (modrm >> 3) & 0x07;
            u8 src = read_rm8(cpu, &m, modrm);
            u8* dst = get_reg8(cpu, reg);
            u8 res = (*dst & 0xFF) ^ src;
            *dst = res;
            SET_CF(cpu, 0);
            SET_OF(cpu, 0);
            SET_ZF(cpu, res == 0);
            SET_SF(cpu, (res & 0x80));
            SET_PF(cpu, res);
            break;
        }
        case 0x33: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            ModRMResult m = decode_modrm32(cpu, modrm);
            u8 reg = (modrm >> 3) & 0x07;
            if (operand_size_16) {
                u16 src = read_rm16(cpu, &m);
                u16 res = (u16)(get_reg16(cpu, reg) ^ src);
                set_reg16(cpu, reg, res);
                set_logic16_flags(cpu, res);
            } else {
                u32 src = m.is_reg ? *m.reg : read32(cpu, m.addr);
                u32* dst = get_reg32(cpu, reg);
                u32 res = *dst ^ src;
                *dst = res;
                SET_CF(cpu, 0);
                SET_OF(cpu, 0);
                SET_ZF(cpu, res == 0);
                SET_SF(cpu, (res & 0x80000000));
                SET_PF(cpu, res);
            }
            break;
        }
        case 0x34: {
            u8 imm = read8(cpu, cpu->regs.eip++);
            u8 res = (cpu->regs.eax & 0xFF) ^ imm;
            cpu->regs.eax = (cpu->regs.eax & 0xFFFFFF00) | res;
            SET_CF(cpu, 0);
            SET_OF(cpu, 0);
            SET_ZF(cpu, res == 0);
            SET_SF(cpu, (res & 0x80));
            SET_PF(cpu, res);
            break;
        }
        case 0x35: {
            if (operand_size_16) {
                u16 imm = read16(cpu, cpu->regs.eip);
                cpu->regs.eip += 2;
                u16 res = (u16)(get_reg16(cpu, 0) ^ imm);
                set_reg16(cpu, 0, res);
                set_logic16_flags(cpu, res);
            } else {
                u32 imm = read32(cpu, cpu->regs.eip);
                cpu->regs.eip += 4;
                u32 res = cpu->regs.eax ^ imm;
                cpu->regs.eax = res;
                SET_CF(cpu, 0);
                SET_OF(cpu, 0);
                SET_ZF(cpu, res == 0);
                SET_SF(cpu, (res & 0x80000000));
                SET_PF(cpu, res);
            }
            break;
        }
        
        /* AND */
        case 0x23: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            ModRMResult m = decode_modrm32(cpu, modrm);
            u8 reg = (modrm >> 3) & 0x07;
            if (operand_size_16) {
                u16 res = (u16)(get_reg16(cpu, reg) & read_rm16(cpu, &m));
                set_reg16(cpu, reg, res);
                set_logic16_flags(cpu, res);
            } else {
                u32 src = m.is_reg ? *m.reg : read32(cpu, m.addr);
                u32* dst = get_reg32(cpu, reg);
                u32 res = *dst & src;
                *dst = res;
                SET_CF(cpu, 0);
                SET_OF(cpu, 0);
                SET_ZF(cpu, res == 0);
                SET_SF(cpu, (res & 0x80000000));
                SET_PF(cpu, res);
            }
            break;
        }
        case 0x25: {
            if (operand_size_16) {
                u16 imm = read16(cpu, cpu->regs.eip);
                cpu->regs.eip += 2;
                u16 res = (u16)(get_reg16(cpu, 0) & imm);
                set_reg16(cpu, 0, res);
                set_logic16_flags(cpu, res);
            } else {
                u32 imm = read32(cpu, cpu->regs.eip);
                cpu->regs.eip += 4;
                u32 res = cpu->regs.eax & imm;
                cpu->regs.eax = res;
                SET_CF(cpu, 0);
                SET_OF(cpu, 0);
                SET_ZF(cpu, res == 0);
                SET_SF(cpu, (res & 0x80000000));
                SET_PF(cpu, res);
            }
            break;
        }
        
        /* TEST AL, imm8 */
        case 0xA8: {
            u8 imm = read8(cpu, cpu->regs.eip++);
            u8 res = (u8)(cpu->regs.eax & imm);
            SET_CF(cpu, 0);
            SET_OF(cpu, 0);
            SET_ZF(cpu, res == 0);
            SET_SF(cpu, res & 0x80);
            SET_PF(cpu, res);
            break;
        }

        /* TEST */
        case 0x84: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            ModRMResult m = decode_modrm32(cpu, modrm);
            u8 reg = (modrm >> 3) & 0x07;
            u8 src = *get_reg8(cpu, reg) & 0xFF;
            u8 val = read_rm8(cpu, &m, modrm);
            u8 res = val & src;
            SET_CF(cpu, 0);
            SET_OF(cpu, 0);
            SET_ZF(cpu, res == 0);
            SET_SF(cpu, res & 0x80);
            SET_PF(cpu, res);
            break;
        }
        case 0x85: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            ModRMResult m = decode_modrm32(cpu, modrm);
            u8 reg = (modrm >> 3) & 0x07;
            if (operand_size_16) {
                u16 src = read_rm16(cpu, &m);
                u16 res = (u16)(get_reg16(cpu, reg) & src);
                set_logic16_flags(cpu, res);
            } else {
                u32 src = m.is_reg ? *m.reg : read32(cpu, m.addr);
                u32 res = *get_reg32(cpu, reg) & src;
                SET_CF(cpu, 0);
                SET_OF(cpu, 0);
                SET_ZF(cpu, res == 0);
                SET_SF(cpu, (res & 0x80000000));
                SET_PF(cpu, res);
            }
            break;
        }
        
        /* Group 2: ROL/ROR/RCL/RCR/SHL/SHR/SAR r/m16|32, imm8 */
        case 0xC1: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            u8 subop = (modrm >> 3) & 0x07;
            ModRMResult m = decode_modrm32(cpu, modrm);
            u8 count = read8(cpu, cpu->regs.eip++) & 0x1F;

            if (operand_size_16) {
                u16 val = read_rm16(cpu, &m);
                u16 res = val;

                if (count != 0) {
                    if (subop == 0) {  /* ROL */
                        u8 rot = count % 16;
                        if (rot != 0) {
                            res = (u16)((val << rot) | (val >> (16 - rot)));
                            SET_CF(cpu, res & 1u);
                            if (count == 1) SET_OF(cpu, (((res >> 15) ^ (res & 1u)) & 1u));
                        }
                        write_rm16(cpu, &m, res);
                    } else if (subop == 1) {  /* ROR */
                        u8 rot = count % 16;
                        if (rot != 0) {
                            res = (u16)((val >> rot) | (val << (16 - rot)));
                            SET_CF(cpu, (res >> 15) & 1u);
                            if (count == 1) SET_OF(cpu, (((res >> 15) ^ ((res >> 14) & 1u)) & 1u));
                        }
                        write_rm16(cpu, &m, res);
                    } else if (subop == 2) {  /* RCL */
                        u8 rot = count % 17;
                        if (rot != 0) {
                            u32 wide = ((GET_CF(cpu) ? 1u : 0u) << 16) | val;
                            while (rot--) wide = ((wide << 1) | ((wide >> 16) & 1u)) & 0x1FFFFu;
                            res = (u16)wide;
                            SET_CF(cpu, (wide >> 16) & 1u);
                            if (count == 1) SET_OF(cpu, (((res >> 15) ^ (GET_CF(cpu) ? 1u : 0u)) & 1u));
                        }
                        write_rm16(cpu, &m, res);
                    } else if (subop == 3) {  /* RCR */
                        u8 rot = count % 17;
                        if (rot != 0) {
                            u32 wide = ((GET_CF(cpu) ? 1u : 0u) << 16) | val;
                            while (rot--) wide = ((wide >> 1) | ((wide & 1u) << 16)) & 0x1FFFFu;
                            res = (u16)wide;
                            SET_CF(cpu, (wide >> 16) & 1u);
                            if (count == 1) SET_OF(cpu, (((res >> 15) ^ ((res >> 14) & 1u)) & 1u));
                        }
                        write_rm16(cpu, &m, res);
                    } else if (subop == 4) {  /* SHL */
                        if (count < 16) {
                            res = (u16)(val << count);
                            SET_CF(cpu, (val >> (16 - count)) & 1u);
                        } else {
                            res = 0;
                            SET_CF(cpu, count == 16 ? (val & 1u) : 0);
                        }
                        write_rm16(cpu, &m, res);
                        if (count == 1) SET_OF(cpu, (((res >> 15) ^ (GET_CF(cpu) ? 1u : 0u)) & 1u));
                        SET_ZF(cpu, res == 0);
                        SET_SF(cpu, (res & 0x8000u) != 0);
                        SET_PF(cpu, res);
                    } else if (subop == 5) {  /* SHR */
                        if (count < 16) {
                            res = (u16)(val >> count);
                            SET_CF(cpu, (val >> (count - 1)) & 1u);
                        } else {
                            res = 0;
                            SET_CF(cpu, count == 16 ? ((val >> 15) & 1u) : 0);
                        }
                        write_rm16(cpu, &m, res);
                        if (count == 1) SET_OF(cpu, (val >> 15) & 1u);
                        SET_ZF(cpu, res == 0);
                        SET_SF(cpu, (res & 0x8000u) != 0);
                        SET_PF(cpu, res);
                    } else if (subop == 7) {  /* SAR */
                        if (count < 16) {
                            res = (u16)((i16)val >> count);
                            SET_CF(cpu, (val >> (count - 1)) & 1u);
                        } else {
                            res = (val & 0x8000u) ? 0xFFFFu : 0u;
                            SET_CF(cpu, (val & 0x8000u) != 0);
                        }
                        write_rm16(cpu, &m, res);
                        if (count == 1) SET_OF(cpu, 0);
                        SET_ZF(cpu, res == 0);
                        SET_SF(cpu, (res & 0x8000u) != 0);
                        SET_PF(cpu, res);
                    }
                }
            } else {
                u32 val = m.is_reg ? *m.reg : read32(cpu, m.addr);
                u32 res = val;

                if (count != 0) {
                    if (subop == 0) {  /* ROL */
                        res = (val << count) | (val >> (32 - count));
                        SET_CF(cpu, res & 1u);
                        if (count == 1) SET_OF(cpu, (((res >> 31) ^ (res & 1u)) & 1u));
                        if (m.is_reg) { *m.reg = res; } else { write32(cpu, m.addr, res); }
                    } else if (subop == 1) {  /* ROR */
                        res = (val >> count) | (val << (32 - count));
                        SET_CF(cpu, (res >> 31) & 1u);
                        if (count == 1) SET_OF(cpu, (((res >> 31) ^ ((res >> 30) & 1u)) & 1u));
                        if (m.is_reg) { *m.reg = res; } else { write32(cpu, m.addr, res); }
                    } else if (subop == 2) {  /* RCL */
                        u8 rot = count;
                        u64 wide = ((u64)(GET_CF(cpu) ? 1u : 0u) << 32) | val;
                        while (rot--) wide = ((wide << 1) | ((wide >> 32) & 1u)) & 0x1FFFFFFFFull;
                        res = (u32)wide;
                        SET_CF(cpu, (wide >> 32) & 1u);
                        if (count == 1) SET_OF(cpu, (((res >> 31) ^ (GET_CF(cpu) ? 1u : 0u)) & 1u));
                        if (m.is_reg) { *m.reg = res; } else { write32(cpu, m.addr, res); }
                    } else if (subop == 3) {  /* RCR */
                        u8 rot = count;
                        u64 wide = ((u64)(GET_CF(cpu) ? 1u : 0u) << 32) | val;
                        while (rot--) wide = ((wide >> 1) | ((wide & 1u) << 32)) & 0x1FFFFFFFFull;
                        res = (u32)wide;
                        SET_CF(cpu, (wide >> 32) & 1u);
                        if (count == 1) SET_OF(cpu, (((res >> 31) ^ ((res >> 30) & 1u)) & 1u));
                        if (m.is_reg) { *m.reg = res; } else { write32(cpu, m.addr, res); }
                    } else if (subop == 4) {  /* SHL */
                        res = val << count;
                        SET_CF(cpu, (val >> (32 - count)) & 1u);
                        if (m.is_reg) { *m.reg = res; } else { write32(cpu, m.addr, res); }
                        if (count == 1) SET_OF(cpu, (((res >> 31) ^ (GET_CF(cpu) ? 1u : 0u)) & 1u));
                        SET_ZF(cpu, res == 0);
                        SET_SF(cpu, (res & 0x80000000u) != 0);
                        SET_PF(cpu, res);
                    } else if (subop == 5) {  /* SHR */
                        res = val >> count;
                        SET_CF(cpu, (val >> (count - 1)) & 1u);
                        if (m.is_reg) { *m.reg = res; } else { write32(cpu, m.addr, res); }
                        if (count == 1) SET_OF(cpu, (val >> 31) & 1u);
                        SET_ZF(cpu, res == 0);
                        SET_SF(cpu, (res & 0x80000000u) != 0);
                        SET_PF(cpu, res);
                    } else if (subop == 7) {  /* SAR */
                        res = (u32)((i32)val >> count);
                        SET_CF(cpu, (val >> (count - 1)) & 1u);
                        if (m.is_reg) { *m.reg = res; } else { write32(cpu, m.addr, res); }
                        if (count == 1) SET_OF(cpu, 0);
                        SET_ZF(cpu, res == 0);
                        SET_SF(cpu, (res & 0x80000000u) != 0);
                        SET_PF(cpu, res);
                    }
                }
            }
            break;
        }
        case 0xD1: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            u8 subop = (modrm >> 3) & 0x07;
            ModRMResult m = decode_modrm32(cpu, modrm);
            if (operand_size_16) {
                u16 val = read_rm16(cpu, &m);
                u16 res = val;
                if (subop == 0) {  /* ROL */
                    res = (u16)((val << 1) | (val >> 15));
                    SET_CF(cpu, res & 1u);
                    SET_OF(cpu, (((res >> 15) ^ (res & 1u)) & 1u));
                } else if (subop == 1) {  /* ROR */
                    res = (u16)((val >> 1) | (val << 15));
                    SET_CF(cpu, (res >> 15) & 1u);
                    SET_OF(cpu, (((res >> 15) ^ ((res >> 14) & 1u)) & 1u));
                } else if (subop == 2) {  /* RCL */
                    u32 wide = ((GET_CF(cpu) ? 1u : 0u) << 16) | val;
                    wide = ((wide << 1) | ((wide >> 16) & 1u)) & 0x1FFFFu;
                    res = (u16)wide;
                    SET_CF(cpu, (wide >> 16) & 1u);
                    SET_OF(cpu, (((res >> 15) ^ (GET_CF(cpu) ? 1u : 0u)) & 1u));
                } else if (subop == 3) {  /* RCR */
                    u32 wide = ((GET_CF(cpu) ? 1u : 0u) << 16) | val;
                    wide = ((wide >> 1) | ((wide & 1u) << 16)) & 0x1FFFFu;
                    res = (u16)wide;
                    SET_CF(cpu, (wide >> 16) & 1u);
                    SET_OF(cpu, (((res >> 15) ^ ((res >> 14) & 1u)) & 1u));
                } else if (subop == 4) {  /* SHL */
                    res = (u16)(val << 1);
                    SET_CF(cpu, (val >> 15) & 1u);
                    SET_OF(cpu, (((res >> 15) ^ (GET_CF(cpu) ? 1u : 0u)) & 1u));
                } else if (subop == 5) {  /* SHR */
                    res = (u16)(val >> 1);
                    SET_CF(cpu, val & 1u);
                    SET_OF(cpu, (val >> 15) & 1u);
                } else if (subop == 7) {  /* SAR */
                    res = (u16)((i16)val >> 1);
                    SET_CF(cpu, val & 1u);
                    SET_OF(cpu, 0);
                }
                write_rm16(cpu, &m, res);
                if (subop == 4 || subop == 5 || subop == 7) {
                    SET_ZF(cpu, res == 0);
                    SET_SF(cpu, (res & 0x8000u) != 0);
                    SET_PF(cpu, res);
                }
            } else {
                u32 val = m.is_reg ? *m.reg : read32(cpu, m.addr);
                u32 res = val;
                if (subop == 0) {  /* ROL */
                    res = (val << 1) | (val >> 31);
                    SET_CF(cpu, res & 1u);
                    SET_OF(cpu, (((res >> 31) ^ (res & 1u)) & 1u));
                } else if (subop == 1) {  /* ROR */
                    res = (val >> 1) | (val << 31);
                    SET_CF(cpu, (res >> 31) & 1u);
                    SET_OF(cpu, (((res >> 31) ^ ((res >> 30) & 1u)) & 1u));
                } else if (subop == 2) {  /* RCL */
                    u64 wide = ((u64)(GET_CF(cpu) ? 1u : 0u) << 32) | val;
                    wide = ((wide << 1) | ((wide >> 32) & 1u)) & 0x1FFFFFFFFull;
                    res = (u32)wide;
                    SET_CF(cpu, (wide >> 32) & 1u);
                    SET_OF(cpu, (((res >> 31) ^ (GET_CF(cpu) ? 1u : 0u)) & 1u));
                } else if (subop == 3) {  /* RCR */
                    u64 wide = ((u64)(GET_CF(cpu) ? 1u : 0u) << 32) | val;
                    wide = ((wide >> 1) | ((wide & 1u) << 32)) & 0x1FFFFFFFFull;
                    res = (u32)wide;
                    SET_CF(cpu, (wide >> 32) & 1u);
                    SET_OF(cpu, (((res >> 31) ^ ((res >> 30) & 1u)) & 1u));
                } else if (subop == 4) {  /* SHL */
                    res = val << 1;
                    SET_CF(cpu, (val >> 31) & 1u);
                    SET_OF(cpu, (((res >> 31) ^ (GET_CF(cpu) ? 1u : 0u)) & 1u));
                } else if (subop == 5) {  /* SHR */
                    res = val >> 1;
                    SET_CF(cpu, val & 1u);
                    SET_OF(cpu, (val >> 31) & 1u);
                } else if (subop == 7) {  /* SAR */
                    res = (u32)((i32)val >> 1);
                    SET_CF(cpu, val & 1u);
                    SET_OF(cpu, 0);
                }
                if (m.is_reg) { *m.reg = res; } else { write32(cpu, m.addr, res); }
                if (subop == 4 || subop == 5 || subop == 7) {
                    SET_ZF(cpu, res == 0);
                    SET_SF(cpu, (res & 0x80000000u) != 0);
                    SET_PF(cpu, res);
                }
            }
            break;
        }
        case 0xD2: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            u8 subop = (modrm >> 3) & 0x07;
            ModRMResult m = decode_modrm32(cpu, modrm);
            u8 count = cpu->regs.ecx & 0x1F;
            u8 val = read_rm8(cpu, &m, modrm);
            u8 res = val;

            if (count != 0) {
                if (subop == 0) {  /* ROL */
                    count &= 7;
                    if (count != 0) {
                        res = (u8)((val << count) | (val >> (8 - count)));
                        SET_CF(cpu, res & 1);
                        if (count == 1) {
                            SET_OF(cpu, ((res >> 7) ^ (res & 1)) & 1);
                        }
                    }
                } else if (subop == 1) {  /* ROR */
                    count &= 7;
                    if (count != 0) {
                        res = (u8)((val >> count) | (val << (8 - count)));
                        SET_CF(cpu, (res >> 7) & 1);
                        if (count == 1) {
                            SET_OF(cpu, ((res >> 7) ^ ((res >> 6) & 1)) & 1);
                        }
                    }
                } else if (subop == 2) {  /* RCL */
                    count %= 9;
                    if (count != 0) {
                        u16 wide = ((GET_CF(cpu) ? 1 : 0) << 8) | val;
                        while (count--) {
                            wide = ((wide << 1) | ((wide >> 8) & 1)) & 0x1FF;
                        }
                        res = wide & 0xFF;
                        SET_CF(cpu, (wide >> 8) & 1);
                        if ((cpu->regs.ecx & 0x1F) == 1) {
                            SET_OF(cpu, ((res >> 7) ^ (GET_CF(cpu) ? 1 : 0)) & 1);
                        }
                    }
                } else if (subop == 4) {  /* SHL */
                    if (count < 8) {
                        res = (u8)(val << count);
                        SET_CF(cpu, (val >> (8 - count)) & 1);
                    } else {
                        res = 0;
                        SET_CF(cpu, count == 8 ? (val & 1) : 0);
                    }
                    if (count == 1) {
                        SET_OF(cpu, ((res >> 7) ^ (GET_CF(cpu) ? 1 : 0)) & 1);
                    }
                } else if (subop == 5) {  /* SHR */
                    if (count < 8) {
                        res = (u8)(val >> count);
                        SET_CF(cpu, (val >> (count - 1)) & 1);
                    } else {
                        res = 0;
                        SET_CF(cpu, count == 8 ? ((val >> 7) & 1) : 0);
                    }
                    if (count == 1) {
                        SET_OF(cpu, (val >> 7) & 1);
                    }
                } else if (subop == 7) {  /* SAR */
                    if (count < 8) {
                        res = (u8)((i8)val >> count);
                        SET_CF(cpu, (val >> (count - 1)) & 1);
                    } else {
                        res = (val & 0x80u) ? 0xFFu : 0u;
                        SET_CF(cpu, (val & 0x80u) != 0);
                    }
                    if (count == 1) {
                        SET_OF(cpu, 0);
                    }
                }
                write_rm8(cpu, &m, modrm, res);
                if (subop == 4 || subop == 5 || subop == 7) {
                    SET_ZF(cpu, res == 0);
                    SET_SF(cpu, res & 0x80);
                    SET_PF(cpu, res);
                }
            }
            break;
        }
        case 0xD0: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            u8 subop = (modrm >> 3) & 0x07;
            ModRMResult m = decode_modrm32(cpu, modrm);
            u8 val = read_rm8(cpu, &m, modrm);
            u8 res = val;

            if (subop == 0) {  /* ROL */
                res = (u8)((val << 1) | (val >> 7));
                SET_CF(cpu, res & 1);
                SET_OF(cpu, ((res >> 7) ^ (res & 1)) & 1);
            } else if (subop == 1) {  /* ROR */
                res = (u8)((val >> 1) | (val << 7));
                SET_CF(cpu, (res >> 7) & 1);
                SET_OF(cpu, ((res >> 7) ^ ((res >> 6) & 1)) & 1);
            } else if (subop == 2) {  /* RCL */
                u16 wide = ((GET_CF(cpu) ? 1 : 0) << 8) | val;
                wide = ((wide << 1) | ((wide >> 8) & 1)) & 0x1FF;
                res = wide & 0xFF;
                SET_CF(cpu, (wide >> 8) & 1);
                SET_OF(cpu, ((res >> 7) ^ (GET_CF(cpu) ? 1 : 0)) & 1);
            } else if (subop == 4) {  /* SHL */
                res = val << 1;
                SET_CF(cpu, (val >> 7) & 1);
                SET_OF(cpu, ((res >> 7) ^ (GET_CF(cpu) ? 1 : 0)) & 1);
                SET_ZF(cpu, res == 0);
                SET_SF(cpu, res & 0x80);
                SET_PF(cpu, res);
            } else if (subop == 5) {  /* SHR */
                res = val >> 1;
                SET_CF(cpu, val & 1);
                SET_OF(cpu, (val >> 7) & 1);
                SET_ZF(cpu, res == 0);
                SET_SF(cpu, res & 0x80);
                SET_PF(cpu, res);
            } else if (subop == 7) {  /* SAR */
                res = (u8)((i8)val >> 1);
                SET_CF(cpu, val & 1);
                SET_OF(cpu, 0);
                SET_ZF(cpu, res == 0);
                SET_SF(cpu, res & 0x80);
                SET_PF(cpu, res);
            }
            write_rm8(cpu, &m, modrm, res);
            break;
        }
        case 0xD3: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            u8 subop = (modrm >> 3) & 0x07;
            ModRMResult m = decode_modrm32(cpu, modrm);
            u8 count = cpu->regs.ecx & 0x1F;

            if (operand_size_16) {
                u16 val = read_rm16(cpu, &m);
                u16 res = val;
                if (count != 0) {
                    if (subop == 0) {  /* ROL */
                        u8 rot = count % 16;
                        if (rot != 0) {
                            res = (u16)((val << rot) | (val >> (16 - rot)));
                            SET_CF(cpu, res & 1u);
                            if (count == 1) SET_OF(cpu, (((res >> 15) ^ (res & 1u)) & 1u));
                        }
                        write_rm16(cpu, &m, res);
                    } else if (subop == 1) {  /* ROR */
                        u8 rot = count % 16;
                        if (rot != 0) {
                            res = (u16)((val >> rot) | (val << (16 - rot)));
                            SET_CF(cpu, (res >> 15) & 1u);
                            if (count == 1) SET_OF(cpu, (((res >> 15) ^ ((res >> 14) & 1u)) & 1u));
                        }
                        write_rm16(cpu, &m, res);
                    } else if (subop == 2) {  /* RCL */
                        u8 rot = count % 17;
                        if (rot != 0) {
                            u32 wide = ((GET_CF(cpu) ? 1u : 0u) << 16) | val;
                            while (rot--) wide = ((wide << 1) | ((wide >> 16) & 1u)) & 0x1FFFFu;
                            res = (u16)wide;
                            SET_CF(cpu, (wide >> 16) & 1u);
                            if (count == 1) SET_OF(cpu, (((res >> 15) ^ (GET_CF(cpu) ? 1u : 0u)) & 1u));
                        }
                        write_rm16(cpu, &m, res);
                    } else if (subop == 3) {  /* RCR */
                        u8 rot = count % 17;
                        if (rot != 0) {
                            u32 wide = ((GET_CF(cpu) ? 1u : 0u) << 16) | val;
                            while (rot--) wide = ((wide >> 1) | ((wide & 1u) << 16)) & 0x1FFFFu;
                            res = (u16)wide;
                            SET_CF(cpu, (wide >> 16) & 1u);
                            if (count == 1) SET_OF(cpu, (((res >> 15) ^ ((res >> 14) & 1u)) & 1u));
                        }
                        write_rm16(cpu, &m, res);
                    } else if (subop == 4) {  /* SHL */
                        if (count < 16) { res = (u16)(val << count); SET_CF(cpu, (val >> (16 - count)) & 1u); }
                        else { res = 0; SET_CF(cpu, count == 16 ? (val & 1u) : 0); }
                        write_rm16(cpu, &m, res);
                        if (count == 1) SET_OF(cpu, (((res >> 15) ^ (GET_CF(cpu) ? 1u : 0u)) & 1u));
                        SET_ZF(cpu, res == 0); SET_SF(cpu, (res & 0x8000u) != 0); SET_PF(cpu, res);
                    } else if (subop == 5) {  /* SHR */
                        if (count < 16) { res = (u16)(val >> count); SET_CF(cpu, (val >> (count - 1)) & 1u); }
                        else { res = 0; SET_CF(cpu, count == 16 ? ((val >> 15) & 1u) : 0); }
                        write_rm16(cpu, &m, res);
                        if (count == 1) SET_OF(cpu, (val >> 15) & 1u);
                        SET_ZF(cpu, res == 0); SET_SF(cpu, (res & 0x8000u) != 0); SET_PF(cpu, res);
                    } else if (subop == 7) {  /* SAR */
                        if (count < 16) { res = (u16)((i16)val >> count); SET_CF(cpu, (val >> (count - 1)) & 1u); }
                        else { res = (val & 0x8000u) ? 0xFFFFu : 0u; SET_CF(cpu, (val & 0x8000u) != 0); }
                        write_rm16(cpu, &m, res);
                        if (count == 1) SET_OF(cpu, 0);
                        SET_ZF(cpu, res == 0); SET_SF(cpu, (res & 0x8000u) != 0); SET_PF(cpu, res);
                    }
                }
            } else {
                u32 val = m.is_reg ? *m.reg : read32(cpu, m.addr);
                u32 res = val;
                if (count != 0) {
                    if (subop == 0) {  /* ROL */
                        res = (val << count) | (val >> (32 - count));
                        SET_CF(cpu, res & 1u);
                        if (count == 1) SET_OF(cpu, (((res >> 31) ^ (res & 1u)) & 1u));
                        if (m.is_reg) { *m.reg = res; } else { write32(cpu, m.addr, res); }
                    } else if (subop == 1) {  /* ROR */
                        res = (val >> count) | (val << (32 - count));
                        SET_CF(cpu, (res >> 31) & 1u);
                        if (count == 1) SET_OF(cpu, (((res >> 31) ^ ((res >> 30) & 1u)) & 1u));
                        if (m.is_reg) { *m.reg = res; } else { write32(cpu, m.addr, res); }
                    } else if (subop == 2) {  /* RCL */
                        u8 rot = count;
                        u64 wide = ((u64)(GET_CF(cpu) ? 1u : 0u) << 32) | val;
                        while (rot--) wide = ((wide << 1) | ((wide >> 32) & 1u)) & 0x1FFFFFFFFull;
                        res = (u32)wide;
                        SET_CF(cpu, (wide >> 32) & 1u);
                        if (count == 1) SET_OF(cpu, (((res >> 31) ^ (GET_CF(cpu) ? 1u : 0u)) & 1u));
                        if (m.is_reg) { *m.reg = res; } else { write32(cpu, m.addr, res); }
                    } else if (subop == 3) {  /* RCR */
                        u8 rot = count;
                        u64 wide = ((u64)(GET_CF(cpu) ? 1u : 0u) << 32) | val;
                        while (rot--) wide = ((wide >> 1) | ((wide & 1u) << 32)) & 0x1FFFFFFFFull;
                        res = (u32)wide;
                        SET_CF(cpu, (wide >> 32) & 1u);
                        if (count == 1) SET_OF(cpu, (((res >> 31) ^ ((res >> 30) & 1u)) & 1u));
                        if (m.is_reg) { *m.reg = res; } else { write32(cpu, m.addr, res); }
                    } else if (subop == 4) {  /* SHL */
                        res = val << count;
                        SET_CF(cpu, (val >> (32 - count)) & 1u);
                        if (m.is_reg) { *m.reg = res; } else { write32(cpu, m.addr, res); }
                        if (count == 1) SET_OF(cpu, (((res >> 31) ^ (GET_CF(cpu) ? 1u : 0u)) & 1u));
                        SET_ZF(cpu, res == 0); SET_SF(cpu, (res & 0x80000000u) != 0); SET_PF(cpu, res);
                    } else if (subop == 5) {  /* SHR */
                        res = val >> count;
                        SET_CF(cpu, (val >> (count - 1)) & 1u);
                        if (m.is_reg) { *m.reg = res; } else { write32(cpu, m.addr, res); }
                        if (count == 1) SET_OF(cpu, (val >> 31) & 1u);
                        SET_ZF(cpu, res == 0); SET_SF(cpu, (res & 0x80000000u) != 0); SET_PF(cpu, res);
                    } else if (subop == 7) {  /* SAR */
                        res = (u32)((i32)val >> count);
                        SET_CF(cpu, (val >> (count - 1)) & 1u);
                        if (m.is_reg) { *m.reg = res; } else { write32(cpu, m.addr, res); }
                        if (count == 1) SET_OF(cpu, 0);
                        SET_ZF(cpu, res == 0); SET_SF(cpu, (res & 0x80000000u) != 0); SET_PF(cpu, res);
                    }
                }
            }
            break;
        }
        /* INT3 */
        case 0xCC:
            if (cpu->api_trap_handler) {
                u32 trap_eip = cpu->regs.eip - 1;
                if (cpu->api_trap_handler(cpu, cpu->memory, trap_eip)) {
                    break;
                }
            }
            break;

        /* INTO */
        case 0xCE:
            if(!GET_OF(cpu)){
                break;
            }
            if(cpu->interrupt_handler &&
               cpu->interrupt_handler(cpu, INT_OVERFLOW_VECTOR)){
                break;
            }
            fprintf(stderr, "Unhandled INTO at EIP=0x%08X\n",
                    cpu->regs.eip - 1);
            cpu->halted = true;
            break;

        /* INT imm8 */
        case 0xCD: {
            u8 vec = read8(cpu, cpu->regs.eip++);
            if (cpu->interrupt_handler && cpu->interrupt_handler(cpu, vec)) {
                break;
            }
            fprintf(stderr, "Unhandled INT 0x%02X at EIP=0x%08X\n", vec, cpu->regs.eip - 2);
            cpu->halted = true;
            break;
        }

        /* LOOP / LOOPcc */
        case 0xE0: {  /* LOOPNE/LOOPNZ */
            i8 rel = (i8)read8(cpu, cpu->regs.eip++);
            u32 count;
            if(address_size_16){
                count = ((cpu->regs.ecx & 0xffffu) - 1u) & 0xffffu;
                cpu->regs.ecx = (cpu->regs.ecx & 0xffff0000u) | count;
            } else count = --cpu->regs.ecx;
            if (count != 0 && !GET_ZF(cpu))
                branch_rel(cpu, rel);
            break;
        }
        case 0xE1: {  /* LOOPE/LOOPZ */
            i8 rel = (i8)read8(cpu, cpu->regs.eip++);
            u32 count;
            if(address_size_16){
                count = ((cpu->regs.ecx & 0xffffu) - 1u) & 0xffffu;
                cpu->regs.ecx = (cpu->regs.ecx & 0xffff0000u) | count;
            } else count = --cpu->regs.ecx;
            if (count != 0 && GET_ZF(cpu))
                branch_rel(cpu, rel);
            break;
        }
        case 0xE2: {  /* LOOP */
            i8 rel = (i8)read8(cpu, cpu->regs.eip++);
            u32 count;
            if(address_size_16){
                count = ((cpu->regs.ecx & 0xffffu) - 1u) & 0xffffu;
                cpu->regs.ecx = (cpu->regs.ecx & 0xffff0000u) | count;
            } else count = --cpu->regs.ecx;
            if (count != 0)
                branch_rel(cpu, rel);
            break;
        }
        
        /* Conditional jumps (short) */
        case 0x70: { i8 rel = (i8)read8(cpu, cpu->regs.eip++); if (GET_OF(cpu)) branch_rel(cpu, rel); break; }  /* JO */
        case 0x71: { i8 rel = (i8)read8(cpu, cpu->regs.eip++); if (!GET_OF(cpu)) branch_rel(cpu, rel); break; } /* JNO */
        case 0x72: { i8 rel = (i8)read8(cpu, cpu->regs.eip++); if (GET_CF(cpu)) branch_rel(cpu, rel); break; }  /* JB */
        case 0x73: { i8 rel = (i8)read8(cpu, cpu->regs.eip++); if (!GET_CF(cpu)) branch_rel(cpu, rel); break; } /* JNB */
        case 0x74: { i8 rel = (i8)read8(cpu, cpu->regs.eip++); if (GET_ZF(cpu)) branch_rel(cpu, rel); break; }  /* JZ */
        case 0x75: { i8 rel = (i8)read8(cpu, cpu->regs.eip++); if (!GET_ZF(cpu)) branch_rel(cpu, rel); break; } /* JNZ */
        case 0x76: { i8 rel = (i8)read8(cpu, cpu->regs.eip++); if (GET_CF(cpu) || GET_ZF(cpu)) branch_rel(cpu, rel); break; } /* JBE */
        case 0x77: { i8 rel = (i8)read8(cpu, cpu->regs.eip++); if (!GET_CF(cpu) && !GET_ZF(cpu)) branch_rel(cpu, rel); break; } /* JA */
        case 0x78: { i8 rel = (i8)read8(cpu, cpu->regs.eip++); if (GET_SF(cpu)) branch_rel(cpu, rel); break; }  /* JS */
        case 0x79: { i8 rel = (i8)read8(cpu, cpu->regs.eip++); if (!GET_SF(cpu)) branch_rel(cpu, rel); break; } /* JNS */
        case 0x7A: { i8 rel = (i8)read8(cpu, cpu->regs.eip++); if (GET_PF(cpu)) branch_rel(cpu, rel); break; }  /* JP */
        case 0x7B: { i8 rel = (i8)read8(cpu, cpu->regs.eip++); if (!GET_PF(cpu)) branch_rel(cpu, rel); break; } /* JNP */
        case 0x7C: { i8 rel = (i8)read8(cpu, cpu->regs.eip++); if (GET_SF(cpu) != GET_OF(cpu)) branch_rel(cpu, rel); break; } /* JL */
        case 0x7D: { i8 rel = (i8)read8(cpu, cpu->regs.eip++); if (GET_SF(cpu) == GET_OF(cpu)) branch_rel(cpu, rel); break; } /* JGE */
        case 0x7E: { i8 rel = (i8)read8(cpu, cpu->regs.eip++); if (GET_ZF(cpu) || GET_SF(cpu) != GET_OF(cpu)) branch_rel(cpu, rel); break; } /* JLE */
        case 0x7F: { i8 rel = (i8)read8(cpu, cpu->regs.eip++); if (!GET_ZF(cpu) && GET_SF(cpu) == GET_OF(cpu)) branch_rel(cpu, rel); break; } /* JG */
        
        /* INC/DEC r/m32, CALL/JMP/PUSH */
        case 0xFF: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            u8 subop = (modrm >> 3) & 0x07;
            ModRMResult m = decode_modrm32(cpu, modrm);

            if (operand_size_16 && (subop == 0 || subop == 1)) {
                u16 val = read_rm16(cpu, &m);
                u16 res;
                if (subop == 0) {  /* INC r/m16; CF unchanged */
                    res = (u16)(val + 1);
                    SET_OF(cpu, val == 0x7FFFu);
                } else {           /* DEC r/m16; CF unchanged */
                    res = (u16)(val - 1);
                    SET_OF(cpu, val == 0x8000u);
                }
                write_rm16(cpu, &m, res);
                SET_ZF(cpu, res == 0);
                SET_SF(cpu, (res & 0x8000u) != 0);
                SET_PF(cpu, res);
            } else {
                u32 val = m.is_reg ? *m.reg : read32(cpu, m.addr);
                u32 res;

                if (subop == 0) {  /* INC */
                    res = val + 1;
                    SET_OF(cpu, (val == 0x7FFFFFFF));
                    if (m.is_reg) { *m.reg = res; } else { write32(cpu, m.addr, res); }
                    SET_ZF(cpu, res == 0);
                    SET_SF(cpu, (res & 0x80000000u) != 0);
                    SET_PF(cpu, res);
                } else if (subop == 1) {  /* DEC */
                    res = val - 1;
                    SET_OF(cpu, (val == 0x80000000u));
                    if (m.is_reg) { *m.reg = res; } else { write32(cpu, m.addr, res); }
                    SET_ZF(cpu, res == 0);
                    SET_SF(cpu, (res & 0x80000000u) != 0);
                    SET_PF(cpu, res);
                } else if (subop == 2) {  /* CALL near absolute */
                    if (operand_size_16) {
                        u16 target = m.is_reg ? (u16)(*m.reg) : read_rm16(cpu, &m);
                        push16(cpu, (u16)(cpu->regs.eip - (((u32)cpu->regs.cs) << 4)));
                        cpu->regs.eip = (((u32)cpu->regs.cs) << 4) + target;
                    } else if ((val == 0 || val == 0xFFFFFFFFu) && ENV_SWITCH("WIN32_NULL_CALL_RETURNS")) {
                        /* Optional callback slot: emulate a one-argument stdcall no-op. */
                        cpu->regs.esp += 4;
                    } else {
                        push32(cpu, cpu->regs.eip);
                        cpu->regs.eip = val;
                    }
                } else if (subop == 3) {  /* CALL far m16:16 / m16:32 */
                    if (!m.is_reg) {
                        if (operand_size_16) {
                            u16 off = read16(cpu, m.addr);
                            u16 seg = read16(cpu, m.addr + 2);
                            push16(cpu, cpu->regs.cs);
                            push16(cpu, (u16)(cpu->regs.eip - (((u32)cpu->regs.cs) << 4)));
                            cpu->regs.cs = seg;
                            cpu->regs.eip = (((u32)seg) << 4) + off;
                        } else {
                            u32 off = read32(cpu, m.addr);
                            u16 seg = read16(cpu, m.addr + 4);
                            push32(cpu, cpu->regs.cs);
                            push32(cpu, cpu->regs.eip);
                            cpu->regs.cs = seg;
                            cpu->regs.eip = off;
                        }
                    }
                } else if (subop == 4) {  /* JMP near absolute */
                    if (operand_size_16) {
                        u16 target = m.is_reg ? (u16)(*m.reg) : read_rm16(cpu, &m);
                        cpu->regs.eip = (((u32)cpu->regs.cs) << 4) + target;
                    } else cpu->regs.eip = val;
                } else if (subop == 5) {  /* JMP far m16:16 / m16:32 */
                    if (!m.is_reg) {
                        if (operand_size_16) {
                            u16 off = read16(cpu, m.addr);
                            u16 seg = read16(cpu, m.addr + 2);
                            cpu->regs.cs = seg;
                            cpu->regs.eip = (((u32)seg) << 4) + off;
                        } else {
                            u32 off = read32(cpu, m.addr);
                            u16 seg = read16(cpu, m.addr + 4);
                            cpu->regs.cs = seg;
                            cpu->regs.eip = off;
                        }
                    }
                } else if (subop == 6) {  /* PUSH r/m16/r/m32 */
                    if (operand_size_16) push16(cpu, (u16)read_rm16(cpu, &m));
                    else push32(cpu, val);
                }
            }
            break;
        }
        case 0xFE: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            u8 subop = (modrm >> 3) & 0x07;
            ModRMResult m = decode_modrm32(cpu, modrm);
            u8 val = read_rm8(cpu, &m, modrm);
            u8 res;
            
            if (subop == 0) {  /* INC r/m8 */
                res = val + 1;
                write_rm8(cpu, &m, modrm, res);
                SET_ZF(cpu, res == 0);
                SET_SF(cpu, res & 0x80);
                SET_OF(cpu, val == 0x7F);
                SET_PF(cpu, res);
            } else if (subop == 1) {  /* DEC r/m8 */
                res = val - 1;
                write_rm8(cpu, &m, modrm, res);
                SET_ZF(cpu, res == 0);
                SET_SF(cpu, res & 0x80);
                SET_OF(cpu, val == 0x80);
                SET_PF(cpu, res);
            }
            break;
        }

        /* TEST/NOT/NEG/MUL r/m8 */
        case 0xF6: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            u8 subop = (modrm >> 3) & 0x07;
            ModRMResult m = decode_modrm32(cpu, modrm);
            switch (subop) {
                case 0: {  /* TEST */
                    u8 imm = read8(cpu, cpu->regs.eip++);
                    u8 val = read_rm8(cpu, &m, modrm);
                    u8 res = (u8)(val & imm);
                    SET_CF(cpu, 0); SET_OF(cpu, 0);
                    SET_ZF(cpu, res == 0);
                    SET_SF(cpu, (res & 0x80u) != 0);
                    SET_PF(cpu, res);
                    break;
                }
                case 2: {  /* NOT */
                    u8 val = (u8)~read_rm8(cpu, &m, modrm);
                    write_rm8(cpu, &m, modrm, val);
                    break;
                }
                case 3: {  /* NEG */
                    u8 val = read_rm8(cpu, &m, modrm);
                    u8 res = (u8)(0u - val);
                    write_rm8(cpu, &m, modrm, res);
                    SET_CF(cpu, val != 0);
                    SET_ZF(cpu, res == 0);
                    SET_SF(cpu, (res & 0x80u) != 0);
                    SET_OF(cpu, val == 0x80u);
                    SET_PF(cpu, res);
                    break;
                }
                case 4: {  /* MUL AL, r/m8 -> AX */
                    u16 res = (u16)((cpu->regs.eax & 0xFFu) * read_rm8(cpu, &m, modrm));
                    set_reg16(cpu, 0, res);
                    SET_CF(cpu, (res & 0xFF00u) != 0);
                    SET_OF(cpu, (res & 0xFF00u) != 0);
                    break;
                }
                case 5: {  /* IMUL AL, r/m8 -> AX */
                    i16 res = (i16)((i8)(cpu->regs.eax & 0xFFu) * (i8)read_rm8(cpu, &m, modrm));
                    set_reg16(cpu, 0, (u16)res);
                    i8 low = (i8)(res & 0xFF);
                    BOOL overflow = (res != (i16)low);
                    SET_CF(cpu, overflow);
                    SET_OF(cpu, overflow);
                    break;
                }
                case 6: {  /* DIV AX by r/m8 -> AL quotient, AH remainder */
                    u8 divisor = read_rm8(cpu, &m, modrm);
                    if (divisor == 0) { cpu->halted = true; break; }
                    u16 dividend = get_reg16(cpu, 0);
                    u16 q = dividend / divisor;
                    u8 r = (u8)(dividend % divisor);
                    if (q > 0xFFu) { cpu->halted = true; break; }
                    cpu->regs.eax = (cpu->regs.eax & 0xFFFF0000u) | ((u32)r << 8) | (u32)(u8)q;
                    break;
                }
                case 7: {  /* IDIV AX by r/m8 -> AL quotient, AH remainder */
                    i8 divisor = (i8)read_rm8(cpu, &m, modrm);
                    if (divisor == 0) { cpu->halted = true; break; }
                    i16 dividend = (i16)get_reg16(cpu, 0);
                    i16 q = (i16)(dividend / divisor);
                    i8 r = (i8)(dividend % divisor);
                    if (q < -128 || q > 127) { cpu->halted = true; break; }
                    cpu->regs.eax = (cpu->regs.eax & 0xFFFF0000u) | ((u32)(u8)r << 8) | (u32)(u8)q;
                    break;
                }
                default:
                    break;
            }
            break;
        }
        
        /* TEST/NOT/NEG/MUL r/m16/r/m32 */
        case 0xF7: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            u8 subop = (modrm >> 3) & 0x07;
            ModRMResult m = decode_modrm32(cpu, modrm);
            switch (subop) {
                case 0: {  /* TEST */
                    if (operand_size_16) {
                        u16 imm = read16(cpu, cpu->regs.eip);
                        cpu->regs.eip += 2;
                        u16 res = (u16)(read_rm16(cpu, &m) & imm);
                        set_logic16_flags(cpu, res);
                    } else {
                        u32 imm = read32(cpu, cpu->regs.eip);
                        cpu->regs.eip += 4;
                        u32 val = m.is_reg ? *m.reg : read32(cpu, m.addr);
                        u32 res = val & imm;
                        SET_CF(cpu, 0); SET_OF(cpu, 0);
                        SET_ZF(cpu, res == 0);
                        SET_SF(cpu, (res & 0x80000000));
                        SET_PF(cpu, res);
                    }
                    break;
                }
                case 2: {  /* NOT */
                    if (operand_size_16) {
                        u16 val = (u16)~read_rm16(cpu, &m);
                        write_rm16(cpu, &m, val);
                    } else {
                        u32 val = m.is_reg ? *m.reg : read32(cpu, m.addr);
                        val = ~val;
                        if (m.is_reg) { *m.reg = val; } else { write32(cpu, m.addr, val); }
                    }
                    break;
                }
                case 3: {  /* NEG */
                    if (operand_size_16) {
                        u16 val = read_rm16(cpu, &m);
                        u16 res = (u16)(0 - val);
                        write_rm16(cpu, &m, res);
                        SET_CF(cpu, val != 0);
                        SET_ZF(cpu, res == 0);
                        SET_SF(cpu, (res & 0x8000u) != 0);
                        SET_OF(cpu, val == 0x8000u);
                        SET_PF(cpu, res);
                    } else {
                        u32 val = m.is_reg ? *m.reg : read32(cpu, m.addr);
                        u32 res = -val;
                        if (m.is_reg) { *m.reg = res; } else { write32(cpu, m.addr, res); }
                        SET_CF(cpu, val != 0);
                        SET_ZF(cpu, res == 0);
                        SET_SF(cpu, (res & 0x80000000));
                        SET_OF(cpu, val == 0x80000000);
                        SET_PF(cpu, res);
                    }
                    break;
                }
                case 4: {  /* MUL */
                    if (operand_size_16) {
                        u16 val = read_rm16(cpu, &m);
                        u32 res = (u32)get_reg16(cpu, 0) * (u32)val;
                        set_reg16(cpu, 0, (u16)res);
                        set_reg16(cpu, 2, (u16)(res >> 16));
                        SET_CF(cpu, (res >> 16) != 0);
                        SET_OF(cpu, (res >> 16) != 0);
                    } else {
                        u32 val = m.is_reg ? *m.reg : read32(cpu, m.addr);
                        u64 res = (u64)cpu->regs.eax * (u64)val;
                        cpu->regs.eax = (u32)res;
                        cpu->regs.edx = (u32)(res >> 32);
                        SET_CF(cpu, cpu->regs.edx != 0);
                        SET_OF(cpu, cpu->regs.edx != 0);
                    }
                    break;
                }
                case 5: {  /* IMUL */
                    if (operand_size_16) {
                        i16 val = (i16)read_rm16(cpu, &m);
                        i32 res = (i32)(i16)get_reg16(cpu, 0) * (i32)val;
                        set_reg16(cpu, 0, (u16)res);
                        set_reg16(cpu, 2, (u16)((u32)res >> 16));
                        SET_CF(cpu, res < -32768 || res > 32767);
                        SET_OF(cpu, res < -32768 || res > 32767);
                    } else {
                        u32 val = m.is_reg ? *m.reg : read32(cpu, m.addr);
                        i64 res = (i64)(i32)cpu->regs.eax * (i64)(i32)val;
                        cpu->regs.eax = (u32)res;
                        cpu->regs.edx = (u32)(res >> 32);
                        SET_CF(cpu, res < (i64)INT32_MIN || res > (i64)INT32_MAX);
                        SET_OF(cpu, res < (i64)INT32_MIN || res > (i64)INT32_MAX);
                    }
                    break;
                }
                case 6: {  /* DIV */
                    if (operand_size_16) {
                        u16 divisor = read_rm16(cpu, &m);
                        if (divisor == 0) { cpu->halted = true; break; }
                        u32 dividend = ((u32)get_reg16(cpu, 2) << 16) | get_reg16(cpu, 0);
                        u32 q = dividend / divisor;
                        u32 r = dividend % divisor;
                        if (q > 0xFFFFu) { cpu->halted = true; break; }
                        set_reg16(cpu, 0, (u16)q);
                        set_reg16(cpu, 2, (u16)r);
                    } else {
                        u32 divisor = m.is_reg ? *m.reg : read32(cpu, m.addr);
                        if (divisor == 0) { cpu->halted = true; break; }
                        u64 dividend = ((u64)cpu->regs.edx << 32) | cpu->regs.eax;
                        u64 q = dividend / divisor;
                        if (q > 0xFFFFFFFFull) { cpu->halted = true; break; }
                        cpu->regs.eax = (u32)q;
                        cpu->regs.edx = (u32)(dividend % divisor);
                    }
                    break;
                }
                case 7: {  /* IDIV */
                    if (operand_size_16) {
                        i16 divisor = (i16)read_rm16(cpu, &m);
                        if (divisor == 0) { cpu->halted = true; break; }
                        i32 dividend = ((i32)(i16)get_reg16(cpu, 2) << 16) | get_reg16(cpu, 0);
                        i32 q = dividend / divisor;
                        i32 r = dividend % divisor;
                        if (q < -32768 || q > 32767) { cpu->halted = true; break; }
                        set_reg16(cpu, 0, (u16)q);
                        set_reg16(cpu, 2, (u16)r);
                    } else {
                        i32 divisor = (i32)(m.is_reg ? *m.reg : read32(cpu, m.addr));
                        if (divisor == 0) { cpu->halted = true; break; }
                        i64 dividend = ((i64)(i32)cpu->regs.edx << 32) | (u32)cpu->regs.eax;
                        i64 q = dividend / divisor;
                        i64 r = dividend % divisor;
                        if (q < (i64)INT32_MIN || q > (i64)INT32_MAX) { cpu->halted = true; break; }
                        cpu->regs.eax = (u32)q;
                        cpu->regs.edx = (u32)r;
                    }
                    break;
                }
                default:
                    break;
            }
            break;
        }

        /* ADD Eb, Gb and ADD Ev, Gv */
        case 0x00: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            ModRMResult m = decode_modrm32(cpu, modrm);
            u8 reg = (modrm >> 3) & 0x07;
            u8 src = *get_reg8(cpu, reg) & 0xFF;
            u8 val = read_rm8(cpu, &m, modrm);
            u8 res = val + src;
            write_rm8(cpu, &m, modrm, res);
            SET_CF(cpu, (res < val));
            SET_ZF(cpu, res == 0);
            SET_SF(cpu, (res & 0x80));
            SET_OF(cpu, ((val ^ res) & (src ^ res) & 0x80));
            SET_PF(cpu, res);
            break;
        }
        case 0x02: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            ModRMResult m = decode_modrm32(cpu, modrm);
            u8 reg = (modrm >> 3) & 0x07;
            u8 src = read_rm8(cpu, &m, modrm);
            u8* dst = get_reg8(cpu, reg);
            u8 old = *dst & 0xFF;
            u8 res = old + src;
            *dst = res;
            SET_CF(cpu, (res < old));
            SET_ZF(cpu, res == 0);
            SET_SF(cpu, (res & 0x80));
            SET_OF(cpu, ((old ^ res) & (src ^ res) & 0x80));
            SET_PF(cpu, res);
            break;
        }
        case 0x01: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            ModRMResult m = decode_modrm32(cpu, modrm);
            u8 reg = (modrm >> 3) & 0x07;
            if (operand_size_16) {
                u16 src = get_reg16(cpu, reg);
                u16 val = read_rm16(cpu, &m);
                u16 res = (u16)(val + src);
                write_rm16(cpu, &m, res);
                set_add16_flags(cpu, val, src, res);
            } else {
                u32 src = *get_reg32(cpu, reg);
                u32 val = m.is_reg ? *m.reg : read32(cpu, m.addr);
                u32 res = val + src;
                if (m.is_reg) { *m.reg = res; } else { write32(cpu, m.addr, res); }
                SET_CF(cpu, (res < val));
                SET_ZF(cpu, res == 0);
                SET_SF(cpu, (res & 0x80000000));
                SET_OF(cpu, ((val ^ res) & (src ^ res) & 0x80000000));
                SET_PF(cpu, res);
            }
            break;
        }
        
        /* ADD Eb, Ib */
        case 0x04: {
            u8 imm = read8(cpu, cpu->regs.eip++);
            u8 al = cpu->regs.eax & 0xFF;
            u8 res = al + imm;
            cpu->regs.eax = (cpu->regs.eax & 0xFFFFFF00) | res;
            SET_CF(cpu, (res < al));
            SET_ZF(cpu, res == 0);
            SET_SF(cpu, (res & 0x80));
            SET_OF(cpu, ((al ^ res) & (imm ^ res) & 0x80));
            SET_PF(cpu, res);
            break;
        }
        /* ADC Eb, Gb */
        case 0x10: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            ModRMResult m = decode_modrm32(cpu, modrm);
            u8 reg = (modrm >> 3) & 0x07;
            u8 src = *get_reg8(cpu, reg) & 0xFF;
            u8 val = read_rm8(cpu, &m, modrm);
            u8 cf = GET_CF(cpu) ? 1 : 0;
            u8 res = val + src + cf;
            write_rm8(cpu, &m, modrm, res);
            SET_CF(cpu, (res < val) || (cf && res == val));
            SET_ZF(cpu, res == 0);
            SET_SF(cpu, (res & 0x80));
            SET_OF(cpu, ((val ^ res) & (src ^ res) & 0x80));
            SET_PF(cpu, res);
            break;
        }
        /* ADC Ev, Gv */
        case 0x11: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            ModRMResult m = decode_modrm32(cpu, modrm);
            u8 reg = (modrm >> 3) & 0x07;
            u32 cf = GET_CF(cpu) ? 1u : 0u;
            if (operand_size_16) {
                u16 src = get_reg16(cpu, reg);
                u16 val = read_rm16(cpu, &m);
                u32 full = (u32)val + (u32)src + cf;
                u16 res = (u16)full;
                write_rm16(cpu, &m, res);
                SET_CF(cpu, full > 0xFFFFu);
                SET_ZF(cpu, res == 0);
                SET_SF(cpu, (res & 0x8000u) != 0);
                SET_OF(cpu, ((~(val ^ src) & (val ^ res) & 0x8000u) != 0));
                SET_PF(cpu, res);
            } else {
                u32 src = *get_reg32(cpu, reg);
                u32 val = m.is_reg ? *m.reg : read32(cpu, m.addr);
                u32 res = val + src + cf;
                if (m.is_reg) { *m.reg = res; } else { write32(cpu, m.addr, res); }
                SET_CF(cpu, (res < val) || (cf && res == val));
                SET_ZF(cpu, res == 0);
                SET_SF(cpu, res & 0x80000000u);
                SET_OF(cpu, ((~(val ^ src) & (val ^ res) & 0x80000000u) != 0));
                SET_PF(cpu, res);
            }
            break;
        }
        /* ADC Gb, Eb */
        case 0x12: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            ModRMResult m = decode_modrm32(cpu, modrm);
            u8 reg = (modrm >> 3) & 0x07;
            u8 src = read_rm8(cpu, &m, modrm);
            u8* dst = get_reg8(cpu, reg);
            u8 val = *dst & 0xFF;
            u8 cf = GET_CF(cpu) ? 1 : 0;
            u8 res = val + src + cf;
            *dst = res;
            SET_CF(cpu, (res < val) || (cf && res == val));
            SET_ZF(cpu, res == 0);
            SET_SF(cpu, (res & 0x80));
            SET_OF(cpu, ((val ^ res) & (src ^ res) & 0x80));
            SET_PF(cpu, res);
            break;
        }
        /* ADC Gv, Ev */
        case 0x13: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            ModRMResult m = decode_modrm32(cpu, modrm);
            u8 reg = (modrm >> 3) & 0x07;
            u32 cf = GET_CF(cpu) ? 1u : 0u;
            if (operand_size_16) {
                u16 src = read_rm16(cpu, &m);
                u16 val = get_reg16(cpu, reg);
                u32 full = (u32)val + (u32)src + cf;
                u16 res = (u16)full;
                set_reg16(cpu, reg, res);
                SET_CF(cpu, full > 0xFFFFu);
                SET_ZF(cpu, res == 0);
                SET_SF(cpu, (res & 0x8000u) != 0);
                SET_OF(cpu, ((~(val ^ src) & (val ^ res) & 0x8000u) != 0));
                SET_PF(cpu, res);
            } else {
                u32 src = m.is_reg ? *m.reg : read32(cpu, m.addr);
                u32* dst = get_reg32(cpu, reg);
                u32 val = *dst;
                u32 res = val + src + cf;
                *dst = res;
                SET_CF(cpu, (res < val) || (cf && res == val));
                SET_ZF(cpu, res == 0);
                SET_SF(cpu, res & 0x80000000u);
                SET_OF(cpu, ((~(val ^ src) & (val ^ res) & 0x80000000u) != 0));
                SET_PF(cpu, res);
            }
            break;
        }
        /* ADC AL, imm8 */
        case 0x14: {
            u8 imm = read8(cpu, cpu->regs.eip++);
            u8 cf = GET_CF(cpu) ? 1 : 0;
            u8 dst = (u8)(cpu->regs.eax & 0xFF);
            u16 full = (u16)dst + (u16)imm + cf;
            u8 res = (u8)full;
            cpu->regs.eax = (cpu->regs.eax & 0xFFFFFF00u) | res;
            SET_CF(cpu, full > 0xFF);
            SET_ZF(cpu, res == 0);
            SET_SF(cpu, res & 0x80);
            SET_OF(cpu, (~(dst ^ imm) & (dst ^ res) & 0x80));
            SET_PF(cpu, res);
            break;
        }
        /* ADC EAX, imm32 */
        case 0x15: {
            u32 cf = GET_CF(cpu) ? 1 : 0;
            if (operand_size_16) {
                u16 imm = read16(cpu, cpu->regs.eip);
                cpu->regs.eip += 2;
                u16 src = get_reg16(cpu, 0);
                u32 full = (u32)src + (u32)imm + cf;
                u16 res = (u16)full;
                set_reg16(cpu, 0, res);
                SET_CF(cpu, full > 0xFFFFu);
                SET_ZF(cpu, res == 0);
                SET_SF(cpu, (res & 0x8000u) != 0);
                SET_OF(cpu, ((~(src ^ imm) & (src ^ res) & 0x8000u) != 0));
                SET_PF(cpu, res);
            } else {
                u32 imm = read32(cpu, cpu->regs.eip);
                cpu->regs.eip += 4;
                u32 src = cpu->regs.eax;
                u32 res = src + imm + cf;
                SET_CF(cpu, (res < src) || (cf && res == src));
                cpu->regs.eax = res;
                SET_ZF(cpu, res == 0);
                SET_SF(cpu, (res & 0x80000000));
                SET_OF(cpu, ((~(src ^ imm) & (src ^ res) & 0x80000000) != 0));
                SET_PF(cpu, res);
            }
            break;
        }
        /* SBB Eb, Gb */
        case 0x18: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            ModRMResult m = decode_modrm32(cpu, modrm);
            u8 reg = (modrm >> 3) & 0x07;
            u8 src = *get_reg8(cpu, reg) & 0xFF;
            u8 val = read_rm8(cpu, &m, modrm);
            u8 cf = GET_CF(cpu) ? 1 : 0;
            u8 sub = src + cf;
            u8 res = val - sub;
            write_rm8(cpu, &m, modrm, res);
            SET_CF(cpu, (val < src) || (cf && val <= src));
            SET_ZF(cpu, res == 0);
            SET_SF(cpu, res & 0x80);
            SET_OF(cpu, ((val ^ sub) & (val ^ res) & 0x80));
            SET_PF(cpu, res);
            break;
        }
        /* SBB Ev, Gv */
        case 0x19: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            ModRMResult m = decode_modrm32(cpu, modrm);
            u8 reg = (modrm >> 3) & 0x07;
            u32 carry = GET_CF(cpu) ? 1u : 0u;
            if (operand_size_16) {
                u16 src = get_reg16(cpu, reg);
                u16 val = read_rm16(cpu, &m);
                u16 res = (u16)(val - src - carry);
                write_rm16(cpu, &m, res);
                set_sbb16_flags(cpu, val, src, (u16)carry, res);
            } else {
                u32 src = *get_reg32(cpu, reg);
                u32 val = m.is_reg ? *m.reg : read32(cpu, m.addr);
                u32 sub = src + carry;
                u32 res = val - sub;
                if (m.is_reg) { *m.reg = res; } else { write32(cpu, m.addr, res); }
                SET_CF(cpu, (val < src) || (carry && val <= src));
                SET_ZF(cpu, res == 0);
                SET_SF(cpu, (res & 0x80000000));
                SET_OF(cpu, ((val ^ sub) & (val ^ res) & 0x80000000));
                SET_PF(cpu, res);
            }
            break;
        }
        /* SBB Gv, Ev */
        case 0x1B: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            ModRMResult m = decode_modrm32(cpu, modrm);
            u8 reg = (modrm >> 3) & 0x07;
            u32 carry = GET_CF(cpu) ? 1u : 0u;
            if (operand_size_16) {
                u16 src = read_rm16(cpu, &m);
                u16 dst = get_reg16(cpu, reg);
                u16 res = (u16)(dst - src - carry);
                set_reg16(cpu, reg, res);
                set_sbb16_flags(cpu, dst, src, (u16)carry, res);
            } else {
                u32 src = m.is_reg ? *m.reg : read32(cpu, m.addr);
                u32 dst = *get_reg32(cpu, reg);
                u32 sub = src + carry;
                u32 res = dst - sub;
                *get_reg32(cpu, reg) = res;
                SET_CF(cpu, (dst < src) || (carry && dst <= src));
                SET_ZF(cpu, res == 0);
                SET_SF(cpu, (res & 0x80000000));
                SET_OF(cpu, ((dst ^ sub) & (dst ^ res) & 0x80000000));
                SET_PF(cpu, res);
            }
            break;
        }
        /* SBB Gb, Eb */
        case 0x1A: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            ModRMResult m = decode_modrm32(cpu, modrm);
            u8 reg = (modrm >> 3) & 0x07;
            u8 src = read_rm8(cpu, &m, modrm);
            u8* dst_reg = get_reg8(cpu, reg);
            u8 dst = *dst_reg & 0xFF;
            u8 cf = GET_CF(cpu) ? 1 : 0;
            u8 sub = src + cf;
            u8 res = dst - sub;
            *dst_reg = res;
            SET_CF(cpu, (dst < src) || (cf && dst <= src));
            SET_ZF(cpu, res == 0);
            SET_SF(cpu, res & 0x80);
            SET_OF(cpu, ((dst ^ sub) & (dst ^ res) & 0x80));
            SET_PF(cpu, res);
            break;
        }
        /* SBB AL, imm8 */
        case 0x1C: {
            u8 imm = read8(cpu, cpu->regs.eip++);
            u8 dst = (u8)(cpu->regs.eax & 0xFF);
            u8 cf = GET_CF(cpu) ? 1 : 0;
            u8 sub = (u8)(imm + cf);
            u8 res = (u8)(dst - sub);
            cpu->regs.eax = (cpu->regs.eax & 0xFFFFFF00u) | res;
            SET_CF(cpu, (dst < imm) || (cf && dst <= imm));
            SET_ZF(cpu, res == 0);
            SET_SF(cpu, res & 0x80);
            SET_OF(cpu, ((dst ^ sub) & (dst ^ res) & 0x80));
            SET_PF(cpu, res);
            break;
        }

        /* SBB EAX, imm32 */
        case 0x1D: {
            u32 cf = GET_CF(cpu) ? 1 : 0;
            if (operand_size_16) {
                u16 imm = read16(cpu, cpu->regs.eip);
                cpu->regs.eip += 2;
                u16 src = get_reg16(cpu, 0);
                u16 res = (u16)(src - imm - cf);
                set_reg16(cpu, 0, res);
                SET_CF(cpu, ((u32)src < (u32)imm + cf));
                SET_ZF(cpu, res == 0);
                SET_SF(cpu, (res & 0x8000u) != 0);
                SET_OF(cpu, (((src ^ imm) & (src ^ res) & 0x8000u) != 0));
                SET_PF(cpu, res);
            } else {
                u32 imm = read32(cpu, cpu->regs.eip);
                cpu->regs.eip += 4;
                u32 src = cpu->regs.eax;
                u32 res = src - imm - cf;
                SET_CF(cpu, (src < imm) || (cf && src <= imm));
                cpu->regs.eax = res;
                SET_ZF(cpu, res == 0);
                SET_SF(cpu, (res & 0x80000000));
                SET_OF(cpu, ((src ^ imm) & (src ^ res) & 0x80000000));
                SET_PF(cpu, res);
            }
            break;
        }

        /* AND Eb, Gb */
        case 0x20: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            ModRMResult m = decode_modrm32(cpu, modrm);
            u8 reg = (modrm >> 3) & 0x07;
            u8 src = *get_reg8(cpu, reg) & 0xFF;
            u8 val = read_rm8(cpu, &m, modrm);
            u8 res = val & src;
            write_rm8(cpu, &m, modrm, res);
            SET_CF(cpu, 0); SET_OF(cpu, 0);
            SET_ZF(cpu, res == 0);
            SET_SF(cpu, res & 0x80);
            SET_PF(cpu, res);
            break;
        }

        /* AND Ev, Gv */
        case 0x21: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            ModRMResult m = decode_modrm32(cpu, modrm);
            u8 reg = (modrm >> 3) & 0x07;
            if (operand_size_16) {
                u16 res = (u16)(read_rm16(cpu, &m) & get_reg16(cpu, reg));
                write_rm16(cpu, &m, res);
                set_logic16_flags(cpu, res);
            } else {
                u32 src = *get_reg32(cpu, reg);
                u32 val = m.is_reg ? *m.reg : read32(cpu, m.addr);
                u32 res = val & src;
                if (m.is_reg) { *m.reg = res; } else { write32(cpu, m.addr, res); }
                SET_CF(cpu, 0); SET_OF(cpu, 0);
                SET_ZF(cpu, res == 0);
                SET_SF(cpu, res & 0x80000000);
                SET_PF(cpu, res);
            }
            break;
        }

        /* AND Gb, Eb */
        case 0x22: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            ModRMResult m = decode_modrm32(cpu, modrm);
            u8 reg = (modrm >> 3) & 0x07;
            u8 src = read_rm8(cpu, &m, modrm);
            u8* dst = get_reg8(cpu, reg);
            u8 res = (*dst & 0xFF) & src;
            *dst = res;
            SET_CF(cpu, 0); SET_OF(cpu, 0);
            SET_ZF(cpu, res == 0);
            SET_SF(cpu, res & 0x80);
            SET_PF(cpu, res);
            break;
        }

        /* MOV Gv, Ev - already defined */

        /* SUB r/m8, r8 */
        case 0x28: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            ModRMResult m = decode_modrm32(cpu, modrm);
            u8 reg = (modrm >> 3) & 0x07;
            u8 src = *get_reg8(cpu, reg) & 0xFF;
            u8 val = read_rm8(cpu, &m, modrm);
            u8 res = val - src;
            SET_CF(cpu, (val < src));
            SET_OF(cpu, ((val ^ src) & (val ^ res) & 0x80));
            SET_ZF(cpu, res == 0);
            SET_SF(cpu, (res & 0x80));
            SET_PF(cpu, res);
            write_rm8(cpu, &m, modrm, res);
            break;
        }
        
        /* ROL/ROR r/m8, imm8 */
        case 0xC0: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            u8 subop = (modrm >> 3) & 0x07;
            ModRMResult m = decode_modrm32(cpu, modrm);     /* the count follows the displacement */
            u8 count = read8(cpu, cpu->regs.eip++) & 0x1F;
            u8 orig_count = count;
            u8 val = read_rm8(cpu, &m, modrm);
            u8 res = val;

            if (count != 0) {
                if (subop == 0) {  /* ROL */
                    count &= 7;
                    if (count != 0) {
                        res = (u8)((val << count) | (val >> (8 - count)));
                        SET_CF(cpu, res & 1);
                        if (count == 1) {
                            SET_OF(cpu, ((res >> 7) ^ (res & 1)) & 1);
                        }
                    }
                } else if (subop == 1) {  /* ROR */
                    count &= 7;
                    if (count != 0) {
                        res = (u8)((val >> count) | (val << (8 - count)));
                        SET_CF(cpu, (res >> 7) & 1);
                        if (count == 1) {
                            SET_OF(cpu, ((res >> 7) ^ ((res >> 6) & 1)) & 1);
                        }
                    }
                } else if (subop == 2) {  /* RCL */
                    count %= 9;
                    if (count != 0) {
                        u16 wide = ((GET_CF(cpu) ? 1 : 0) << 8) | val;
                        while (count--) {
                            wide = ((wide << 1) | ((wide >> 8) & 1)) & 0x1FF;
                        }
                        res = wide & 0xFF;
                        SET_CF(cpu, (wide >> 8) & 1);
                        if (orig_count == 1) {
                            SET_OF(cpu, ((res >> 7) ^ (GET_CF(cpu) ? 1 : 0)) & 1);
                        }
                    }
                } else if (subop == 4) {  /* SHL */
                    if (count < 8) {
                        res = (u8)(val << count);
                        SET_CF(cpu, (val >> (8 - count)) & 1);
                    } else {
                        res = 0;
                        SET_CF(cpu, count == 8 ? (val & 1) : 0);
                    }
                    if (count == 1) {
                        SET_OF(cpu, ((res >> 7) ^ (GET_CF(cpu) ? 1 : 0)) & 1);
                    }
                    SET_ZF(cpu, res == 0);
                    SET_SF(cpu, res & 0x80);
                    SET_PF(cpu, res);
                } else if (subop == 5) {  /* SHR */
                    if (count < 8) {
                        res = (u8)(val >> count);
                        SET_CF(cpu, (val >> (count - 1)) & 1);
                    } else {
                        res = 0;
                        SET_CF(cpu, count == 8 ? ((val >> 7) & 1) : 0);
                    }
                    if (count == 1) {
                        SET_OF(cpu, (val >> 7) & 1);
                    }
                    SET_ZF(cpu, res == 0);
                    SET_SF(cpu, res & 0x80);
                    SET_PF(cpu, res);
                } else if (subop == 7) {  /* SAR */
                    if (count < 8) {
                        res = (u8)((i8)val >> count);
                        SET_CF(cpu, (val >> (count - 1)) & 1);
                    } else {
                        res = (val & 0x80u) ? 0xFFu : 0u;
                        SET_CF(cpu, (val & 0x80u) != 0);
                    }
                    if (count == 1) {
                        SET_OF(cpu, 0);
                    }
                    SET_ZF(cpu, res == 0);
                    SET_SF(cpu, res & 0x80);
                    SET_PF(cpu, res);
                }
                write_rm8(cpu, &m, modrm, res);
            }
            break;
        }
        
        /* GRP1 - ADD/ADC/OR/SBB/AND/SUB/XOR/CMP r/m8, imm8 */
        case 0x80:
        case 0x82: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            u8 subop = (modrm >> 3) & 0x07;
            ModRMResult m = decode_modrm32(cpu, modrm);
            u8 imm = read8(cpu, cpu->regs.eip++);
            u8 val = read_rm8(cpu, &m, modrm);
            u8 res = val;
            u8 carry = GET_CF(cpu) ? 1u : 0u;
            switch (subop) {
                case 0: res = (u8)(val + imm); set_add8_flags(cpu, val, imm, res); break;
                case 1: res = (u8)(val | imm); set_logic8_flags(cpu, res); break;
                case 2: res = (u8)(val + imm + carry); set_adc8_flags(cpu, val, imm, carry, res); break;
                case 3: res = (u8)(val - imm - carry); set_sbb8_flags(cpu, val, imm, carry, res); break;
                case 4: res = (u8)(val & imm); set_logic8_flags(cpu, res); break;
                case 5: res = (u8)(val - imm); set_sub8_flags(cpu, val, imm, res); break;
                case 6: res = (u8)(val ^ imm); set_logic8_flags(cpu, res); break;
                case 7: res = (u8)(val - imm); set_sub8_flags(cpu, val, imm, res); break;
            }
            if (subop != 7) write_rm8(cpu, &m, modrm, res);
            break;
        }
        
        /* PUSHA/PUSHAD */
        case 0x60: {
            u32 sp_temp = cpu->regs.esp;
            if (operand_size_16) {
                push16(cpu, get_reg16(cpu, 0)); push16(cpu, get_reg16(cpu, 1));
                push16(cpu, get_reg16(cpu, 2)); push16(cpu, get_reg16(cpu, 3));
                push16(cpu, (u16)sp_temp); push16(cpu, get_reg16(cpu, 5));
                push16(cpu, get_reg16(cpu, 6)); push16(cpu, get_reg16(cpu, 7));
            } else {
                push32(cpu, cpu->regs.eax); push32(cpu, cpu->regs.ecx);
                push32(cpu, cpu->regs.edx); push32(cpu, cpu->regs.ebx);
                push32(cpu, sp_temp); push32(cpu, cpu->regs.ebp);
                push32(cpu, cpu->regs.esi); push32(cpu, cpu->regs.edi);
            }
            break;
        }
        /* POPA/POPAD */
        case 0x61: {
            if (operand_size_16) {
                set_reg16(cpu, 7, pop16(cpu)); set_reg16(cpu, 6, pop16(cpu));
                set_reg16(cpu, 5, pop16(cpu)); pop16(cpu);
                set_reg16(cpu, 3, pop16(cpu)); set_reg16(cpu, 2, pop16(cpu));
                set_reg16(cpu, 1, pop16(cpu)); set_reg16(cpu, 0, pop16(cpu));
            } else {
                cpu->regs.edi = pop32(cpu); cpu->regs.esi = pop32(cpu);
                cpu->regs.ebp = pop32(cpu); pop32(cpu);
                cpu->regs.ebx = pop32(cpu); cpu->regs.edx = pop32(cpu);
                cpu->regs.ecx = pop32(cpu); cpu->regs.eax = pop32(cpu);
            }
            break;
        }

        /* FWAIT/WAIT. The emulator runs with a non-exceptioning stub x87 unit,
         * so there is no pending x87 exception to serialize here. */
        case 0x9B:
            break;

        /* 0x0F two-byte escape */
        case 0x0F: {
            u8 opcode2 = read8(cpu, cpu->regs.eip++);
            switch (opcode2) {
                case 0x01: { /* System instructions. */
                    u8 modrm = read8(cpu, cpu->regs.eip++);
                    u8 subop = (modrm >> 3) & 0x07;
                    ModRMResult m = decode_modrm32(cpu, modrm);
                    if(subop == 4){ /* SMSW r/m16 */
                        write_rm16(cpu, &m, (u16)cpu->regs.cr0);
                        break;
                    }
                    if(subop == 6){ /* LMSW r/m16 */
                        u32 old_pe = cpu->regs.cr0 & 1u;
                        cpu->regs.cr0 = (cpu->regs.cr0 & ~0x0fu) |
                            (read_rm16(cpu, &m) & 0x0fu) | old_pe;
                        cpu->protected_mode = (cpu->regs.cr0 & 1u) != 0;
                        cpu->real_mode = !cpu->protected_mode;
                        break;
                    }

                    fprintf(stderr, "Unknown 0x0F01 subop: %u at EIP=0x%08X\n",
                            subop, cpu->regs.eip - 2);
                    cpu->halted = true;
                    break;
                }
                /* SHLD / SHRD (double-precision shift) */
                case 0xA4: case 0xA5: case 0xAC: case 0xAD: {
                    u8 modrm = read8(cpu, cpu->regs.eip++);
                    ModRMResult m = decode_modrm32(cpu, modrm);
                    u8 rnum = (modrm >> 3) & 7;
                    int is_left = (opcode2 == 0xA4 || opcode2 == 0xA5);
                    u8 cnt = (opcode2 == 0xA4 || opcode2 == 0xAC) ? read8(cpu, cpu->regs.eip++) : (u8)cpu->regs.ecx;
                    if (operand_size_16) {
                        cnt &= 31;
                        u16 dst = read_rm16(cpu, &m), src = get_reg16(cpu, rnum);
                        if (cnt == 0) break;
                        u16 res; u8 cf;
                        if (cnt > 16) { u32 d = ((u32)dst) | ((u32)src << 16); if (is_left) d = (d << cnt) | (dst >> (32 - cnt)); res = (u16)d; cf = 0; }
                        else if (is_left) { res = (u16)((dst << cnt) | (src >> (16 - cnt))); cf = (dst >> (16 - cnt)) & 1; }
                        else { res = (u16)((dst >> cnt) | (src << (16 - cnt))); cf = (dst >> (cnt - 1)) & 1; }
                        write_rm16(cpu, &m, res);
                        set_logic16_flags(cpu, res); SET_CF(cpu, cf);
                    } else {
                        cnt &= 31;
                        u32 dst = m.is_reg ? *m.reg : read32(cpu, m.addr);
                        u32 src = *get_reg32(cpu, rnum);
                        if (cnt == 0) break;
                        u32 res; u8 cf;
                        if (is_left) { res = (dst << cnt) | (src >> (32 - cnt)); cf = (dst >> (32 - cnt)) & 1; }
                        else { res = (dst >> cnt) | (src << (32 - cnt)); cf = (dst >> (cnt - 1)) & 1; }
                        if (m.is_reg) *m.reg = res; else write32(cpu, m.addr, res);
                        set_logic32_flags(cpu, res); SET_CF(cpu, cf);
                    }
                    break;
                }
                /* PUSH/POP FS and GS */
                case 0xA0: if(operand_size_16) push16(cpu, cpu->regs.fs); else push32(cpu, cpu->regs.fs); break;
                case 0xA1: if(operand_size_16) cpu->regs.fs = pop16(cpu); else cpu->regs.fs = (u16)pop32(cpu); break;
                case 0xA8: if(operand_size_16) push16(cpu, cpu->regs.gs); else push32(cpu, cpu->regs.gs); break;
                case 0xA9: if(operand_size_16) cpu->regs.gs = pop16(cpu); else cpu->regs.gs = (u16)pop32(cpu); break;
                /* LAR / LSL - load access rights / segment limit from the
                   descriptor cache.  DJGPP crt0 uses LSL to confirm its flat
                   4GB alias.  ZF set on a present descriptor, cleared otherwise. */
                case 0x02: case 0x03: {
                    u8 modrm = read8(cpu, cpu->regs.eip++);
                    ModRMResult m = decode_modrm32(cpu, modrm);
                    u16 sel = m.is_reg ? (u16)(*m.reg & 0xFFFFu) : read16(cpu, m.addr);
                    u32 idx = (sel >> 3) & 0x1FFFu;
                    u32* dst = get_reg32(cpu, (modrm >> 3) & 7);
                    if ((sel & 0xFFFCu) != 0 && cpu->desc[idx].present) {
                        u32 val = (opcode2 == 0x03) ? cpu->desc[idx].limit
                                                    : ((u32)cpu->desc[idx].ar & 0xFF00u);
                        if (operand_size_16) *dst = (*dst & 0xFFFF0000u) | (val & 0xFFFFu);
                        else *dst = val;
                        cpu->regs.eflags |= EFLAGS_ZF;
                    } else {
                        cpu->regs.eflags &= ~EFLAGS_ZF;
                    }
                    break;
                }
                /* Conditional jumps (long) */
                case 0x84: { i32 rel = fetch_near_rel(cpu, operand_size_16); if (GET_ZF(cpu)) branch_rel(cpu, rel); break; }  /* JZ */
                case 0x85: { i32 rel = fetch_near_rel(cpu, operand_size_16); if (!GET_ZF(cpu)) branch_rel(cpu, rel); break; } /* JNZ */
                case 0x8C: { i32 rel = fetch_near_rel(cpu, operand_size_16); if (GET_SF(cpu) != GET_OF(cpu)) branch_rel(cpu, rel); break; } /* JL */
                case 0x8D: { i32 rel = fetch_near_rel(cpu, operand_size_16); if (GET_SF(cpu) == GET_OF(cpu)) branch_rel(cpu, rel); break; } /* JGE */
                case 0x8E: { i32 rel = fetch_near_rel(cpu, operand_size_16); if (GET_ZF(cpu) || GET_SF(cpu) != GET_OF(cpu)) branch_rel(cpu, rel); break; } /* JLE */
                case 0x8F: { i32 rel = fetch_near_rel(cpu, operand_size_16); if (!GET_ZF(cpu) && GET_SF(cpu) == GET_OF(cpu)) branch_rel(cpu, rel); break; } /* JG */
                case 0x80: { i32 rel = fetch_near_rel(cpu, operand_size_16); if (GET_OF(cpu)) branch_rel(cpu, rel); break; }  /* JO */
                case 0x81: { i32 rel = fetch_near_rel(cpu, operand_size_16); if (!GET_OF(cpu)) branch_rel(cpu, rel); break; } /* JNO */
                case 0x82: { i32 rel = fetch_near_rel(cpu, operand_size_16); if (GET_CF(cpu)) branch_rel(cpu, rel); break; }  /* JB/JC */
                case 0x83: { i32 rel = fetch_near_rel(cpu, operand_size_16); if (!GET_CF(cpu)) branch_rel(cpu, rel); break; } /* JNB/JAE */
                case 0x86: { i32 rel = fetch_near_rel(cpu, operand_size_16); if (GET_CF(cpu) || GET_ZF(cpu)) branch_rel(cpu, rel); break; } /* JBE */
                case 0x87: { i32 rel = fetch_near_rel(cpu, operand_size_16); if (!GET_CF(cpu) && !GET_ZF(cpu)) branch_rel(cpu, rel); break; } /* JA */
                case 0x88: { i32 rel = fetch_near_rel(cpu, operand_size_16); if (GET_SF(cpu)) branch_rel(cpu, rel); break; } /* JS */
                case 0x89: { i32 rel = fetch_near_rel(cpu, operand_size_16); if (!GET_SF(cpu)) branch_rel(cpu, rel); break; } /* JNS */
                case 0x8A: { i32 rel = fetch_near_rel(cpu, operand_size_16); if (GET_PF(cpu)) branch_rel(cpu, rel); break; } /* JP */
                case 0x8B: { i32 rel = fetch_near_rel(cpu, operand_size_16); if (!GET_PF(cpu)) branch_rel(cpu, rel); break; } /* JNP */
                
                /* SETcc r/m8 */
                case 0x90: case 0x91: case 0x92: case 0x93:
                case 0x94: case 0x95: case 0x96: case 0x97:
                case 0x98: case 0x99: case 0x9A: case 0x9B:
                case 0x9C: case 0x9D: case 0x9E: case 0x9F: {
                    u8 modrm = read8(cpu, cpu->regs.eip++);
                    ModRMResult m = decode_modrm32(cpu, modrm);
                    BOOL cond = FALSE;
                    switch (opcode2 & 0x0F) {
                        case 0x0: cond = GET_OF(cpu); break;                         /* O */
                        case 0x1: cond = !GET_OF(cpu); break;                        /* NO */
                        case 0x2: cond = GET_CF(cpu); break;                         /* B/C */
                        case 0x3: cond = !GET_CF(cpu); break;                        /* AE/NC */
                        case 0x4: cond = GET_ZF(cpu); break;                         /* Z */
                        case 0x5: cond = !GET_ZF(cpu); break;                        /* NZ */
                        case 0x6: cond = GET_CF(cpu) || GET_ZF(cpu); break;           /* BE */
                        case 0x7: cond = !GET_CF(cpu) && !GET_ZF(cpu); break;         /* A */
                        case 0x8: cond = GET_SF(cpu); break;                         /* S */
                        case 0x9: cond = !GET_SF(cpu); break;                        /* NS */
                        case 0xA: cond = GET_PF(cpu); break;                         /* P */
                        case 0xB: cond = !GET_PF(cpu); break;                        /* NP */
                        case 0xC: cond = GET_SF(cpu) != GET_OF(cpu); break;           /* L */
                        case 0xD: cond = GET_SF(cpu) == GET_OF(cpu); break;           /* GE */
                        case 0xE: cond = GET_ZF(cpu) || (GET_SF(cpu) != GET_OF(cpu)); break; /* LE */
                        case 0xF: cond = !GET_ZF(cpu) && (GET_SF(cpu) == GET_OF(cpu)); break; /* G */
                    }
                    write_rm8(cpu, &m, modrm, cond ? 1 : 0);
                    break;
                }

                /* MOVZX */
                case 0xB6: {  /* MOVZX r16/r32, r/m8 */
                    u8 modrm = read8(cpu, cpu->regs.eip++);
                    ModRMResult m = decode_modrm32(cpu, modrm);
                    u8 reg = (modrm >> 3) & 0x07;
                    u8 val = read_rm8(cpu, &m, modrm);
                    if (operand_size_16) set_reg16(cpu, reg, val);
                    else *get_reg32(cpu, reg) = val;
                    break;
                }
                case 0xB7: {  /* MOVZX r16/r32, r/m16 */
                    u8 modrm = read8(cpu, cpu->regs.eip++);
                    ModRMResult m = decode_modrm32(cpu, modrm);
                    u8 reg = (modrm >> 3) & 0x07;
                    u16 val = read_rm16(cpu, &m);
                    if (operand_size_16) set_reg16(cpu, reg, val);
                    else *get_reg32(cpu, reg) = val;
                    break;
                }
                
                /* MOVSX */
                case 0xBE: {  /* MOVSX r16/r32, r/m8 */
                    u8 modrm = read8(cpu, cpu->regs.eip++);
                    ModRMResult m = decode_modrm32(cpu, modrm);
                    u8 reg = (modrm >> 3) & 0x07;
                    i8 val = (i8)read_rm8(cpu, &m, modrm);
                    if (operand_size_16) set_reg16(cpu, reg, (u16)(i16)val);
                    else *get_reg32(cpu, reg) = (u32)(i32)val;
                    break;
                }
                case 0xBF: {  /* MOVSX r16/r32, r/m16 */
                    u8 modrm = read8(cpu, cpu->regs.eip++);
                    ModRMResult m = decode_modrm32(cpu, modrm);
                    u8 reg = (modrm >> 3) & 0x07;
                    i16 val = (i16)read_rm16(cpu, &m);
                    if (operand_size_16) set_reg16(cpu, reg, (u16)val);
                    else *get_reg32(cpu, reg) = (u32)(i32)val;
                    break;
                }
                
                /* CMOVcc */
                case 0x42: {  /* CMOVB/CMOVC */
                    u8 modrm = read8(cpu, cpu->regs.eip++);
                    ModRMResult m = decode_modrm32(cpu, modrm);
                    if (GET_CF(cpu)) {
                        u8 reg = (modrm >> 3) & 0x07;
                        u32 val = m.is_reg ? *m.reg : read32(cpu, m.addr);
                        *get_reg32(cpu, reg) = val;
                    }
                    break;
                }
                case 0x43: {  /* CMOVNB/CMOVAE */
                    u8 modrm = read8(cpu, cpu->regs.eip++);
                    ModRMResult m = decode_modrm32(cpu, modrm);
                    if (!GET_CF(cpu)) {
                        u8 reg = (modrm >> 3) & 0x07;
                        u32 val = m.is_reg ? *m.reg : read32(cpu, m.addr);
                        *get_reg32(cpu, reg) = val;
                    }
                    break;
                }
                case 0x44: {  /* CMOVZ */
                    u8 modrm = read8(cpu, cpu->regs.eip++);
                    ModRMResult m = decode_modrm32(cpu, modrm);
                    if (GET_ZF(cpu)) {
                        u8 reg = (modrm >> 3) & 0x07;
                        u32 val = m.is_reg ? *m.reg : read32(cpu, m.addr);
                        *get_reg32(cpu, reg) = val;
                    }
                    break;
                }
                case 0x45: {  /* CMOVNZ */
                    u8 modrm = read8(cpu, cpu->regs.eip++);
                    ModRMResult m = decode_modrm32(cpu, modrm);
                    if (!GET_ZF(cpu)) {
                        u8 reg = (modrm >> 3) & 0x07;
                        u32 val = m.is_reg ? *m.reg : read32(cpu, m.addr);
                        *get_reg32(cpu, reg) = val;
                    }
                    break;
                }
                case 0x46: {  /* CMOVBE */
                    u8 modrm = read8(cpu, cpu->regs.eip++);
                    ModRMResult m = decode_modrm32(cpu, modrm);
                    if (GET_CF(cpu) || GET_ZF(cpu)) {
                        u8 reg = (modrm >> 3) & 0x07;
                        u32 val = m.is_reg ? *m.reg : read32(cpu, m.addr);
                        *get_reg32(cpu, reg) = val;
                    }
                    break;
                }
                case 0x47: {  /* CMOVA */
                    u8 modrm = read8(cpu, cpu->regs.eip++);
                    ModRMResult m = decode_modrm32(cpu, modrm);
                    if (!GET_CF(cpu) && !GET_ZF(cpu)) {
                        u8 reg = (modrm >> 3) & 0x07;
                        u32 val = m.is_reg ? *m.reg : read32(cpu, m.addr);
                        *get_reg32(cpu, reg) = val;
                    }
                    break;
                }
                case 0x48: {  /* CMOVS */
                    u8 modrm = read8(cpu, cpu->regs.eip++);
                    ModRMResult m = decode_modrm32(cpu, modrm);
                    if (GET_SF(cpu)) {
                        u8 reg = (modrm >> 3) & 0x07;
                        u32 val = m.is_reg ? *m.reg : read32(cpu, m.addr);
                        *get_reg32(cpu, reg) = val;
                    }
                    break;
                }
                case 0x49: {  /* CMOVNS */
                    u8 modrm = read8(cpu, cpu->regs.eip++);
                    ModRMResult m = decode_modrm32(cpu, modrm);
                    if (!GET_SF(cpu)) {
                        u8 reg = (modrm >> 3) & 0x07;
                        u32 val = m.is_reg ? *m.reg : read32(cpu, m.addr);
                        *get_reg32(cpu, reg) = val;
                    }
                    break;
                }
                case 0x4C: {  /* CMOVL */
                    u8 modrm = read8(cpu, cpu->regs.eip++);
                    ModRMResult m = decode_modrm32(cpu, modrm);
                    if (GET_SF(cpu) != GET_OF(cpu)) {
                        u8 reg = (modrm >> 3) & 0x07;
                        u32 val = m.is_reg ? *m.reg : read32(cpu, m.addr);
                        *get_reg32(cpu, reg) = val;
                    }
                    break;
                }
                case 0x4D: {  /* CMOVGE */
                    u8 modrm = read8(cpu, cpu->regs.eip++);
                    ModRMResult m = decode_modrm32(cpu, modrm);
                    if (GET_SF(cpu) == GET_OF(cpu)) {
                        u8 reg = (modrm >> 3) & 0x07;
                        u32 val = m.is_reg ? *m.reg : read32(cpu, m.addr);
                        *get_reg32(cpu, reg) = val;
                    }
                    break;
                }
                case 0x4E: {  /* CMOVLE */
                    u8 modrm = read8(cpu, cpu->regs.eip++);
                    ModRMResult m = decode_modrm32(cpu, modrm);
                    if (GET_ZF(cpu) || GET_SF(cpu) != GET_OF(cpu)) {
                        u8 reg = (modrm >> 3) & 0x07;
                        u32 val = m.is_reg ? *m.reg : read32(cpu, m.addr);
                        *get_reg32(cpu, reg) = val;
                    }
                    break;
                }
                case 0x4F: {  /* CMOVG */
                    u8 modrm = read8(cpu, cpu->regs.eip++);
                    ModRMResult m = decode_modrm32(cpu, modrm);
                    if (!GET_ZF(cpu) && GET_SF(cpu) == GET_OF(cpu)) {
                        u8 reg = (modrm >> 3) & 0x07;
                        u32 val = m.is_reg ? *m.reg : read32(cpu, m.addr);
                        *get_reg32(cpu, reg) = val;
                    }
                    break;
                }
                case 0xAF: {  /* IMUL Gv, Ev */
                    u8 modrm = read8(cpu, cpu->regs.eip++);
                    ModRMResult m = decode_modrm32(cpu, modrm);
                    u8 reg = (modrm >> 3) & 0x07;
                    if (operand_size_16) {
                        i16 src = (i16)read_rm16(cpu, &m);
                        i16 dst = (i16)get_reg16(cpu, reg);
                        i32 full = (i32)dst * (i32)src;
                        u16 res = (u16)full;
                        set_reg16(cpu, reg, res);
                        SET_CF(cpu, full != (i32)(i16)res);
                        SET_OF(cpu, full != (i32)(i16)res);
                    } else {
                        i32 src = m.is_reg ? (i32)*m.reg : (i32)read32(cpu, m.addr);
                        i32 dst = (i32)*get_reg32(cpu, reg);
                        i64 full = (i64)dst * (i64)src;
                        i32 res = (i32)full;
                        *get_reg32(cpu, reg) = (u32)res;
                        SET_CF(cpu, full != (i64)res);
                        SET_OF(cpu, full != (i64)res);
                    }
                    break;
                }
                case 0xA3:  /* BT r/m16/32, r16/32 */
                case 0xAB:  /* BTS r/m16/32, r16/32 */
                case 0xB3:  /* BTR r/m16/32, r16/32 */
                case 0xBB: { /* BTC r/m16/32, r16/32 */
                    u8 modrm = read8(cpu, cpu->regs.eip++);
                    ModRMResult m = decode_modrm32(cpu, modrm);
                    u8 reg = (modrm >> 3) & 0x07;
                    u32 bit_index = operand_size_16 ? (u32)get_reg16(cpu, reg) : *get_reg32(cpu, reg);
                    u32 op = opcode2;

                    if (operand_size_16) {
                        u32 bit = bit_index & 15u;
                        u16 mask = (u16)(1u << bit);
                        u16 value;
                        u32 addr = m.addr;
                        if (m.is_reg) {
                            value = (u16)(*m.reg & 0xFFFFu);
                        } else {
                            addr = m.addr + (((i32)bit_index >> 4) * 2);
                            value = read16(cpu, addr);
                        }
                        SET_CF(cpu, (value & mask) != 0);
                        if (op == 0xAB) value |= mask;
                        else if (op == 0xB3) value &= (u16)~mask;
                        else if (op == 0xBB) value ^= mask;
                        if (op != 0xA3) {
                            if (m.is_reg) set_reg16(cpu, m.reg_num, value);
                            else write16(cpu, addr, value);
                        }
                    } else {
                        u32 bit = bit_index & 31u;
                        u32 mask = 1u << bit;
                        u32 value;
                        u32 addr = m.addr;
                        if (m.is_reg) {
                            value = *m.reg;
                        } else {
                            addr = m.addr + (((i32)bit_index >> 5) * 4);
                            value = read32(cpu, addr);
                        }
                        SET_CF(cpu, (value & mask) != 0);
                        if (op == 0xAB) value |= mask;
                        else if (op == 0xB3) value &= ~mask;
                        else if (op == 0xBB) value ^= mask;
                        if (op != 0xA3) {
                            if (m.is_reg) *m.reg = value;
                            else write32(cpu, addr, value);
                        }
                    }
                    break;
                }
                case 0xBA: {  /* Group 8: BT/BTS/BTR/BTC r/m16/32, imm8 */
                    u8 modrm = read8(cpu, cpu->regs.eip++);
                    u8 subop = (modrm >> 3) & 0x07;
                    ModRMResult m = decode_modrm32(cpu, modrm);
                    u8 imm = read8(cpu, cpu->regs.eip++);
                    if (subop >= 4 && subop <= 7) {
                        if (operand_size_16) {
                            u32 bit_index = imm & 15;
                            u16 mask = (u16)(1u << bit_index);
                            u16 value = read_rm16(cpu, &m);
                            SET_CF(cpu, (value & mask) != 0);
                            if (subop == 5) value |= mask;       /* BTS */
                            else if (subop == 6) value &= (u16)~mask; /* BTR */
                            else if (subop == 7) value ^= mask;  /* BTC */
                            if (subop != 4) write_rm16(cpu, &m, value);
                        } else {
                            u32 bit_index = imm & 31;
                            u32 mask = 1u << bit_index;
                            u32 value = m.is_reg ? *m.reg : read32(cpu, m.addr);
                            SET_CF(cpu, (value & mask) != 0);
                            if (subop == 5) value |= mask;       /* BTS */
                            else if (subop == 6) value &= ~mask; /* BTR */
                            else if (subop == 7) value ^= mask;  /* BTC */
                            if (subop != 4) {
                                if (m.is_reg) *m.reg = value;
                                else write32(cpu, m.addr, value);
                            }
                        }
                    } else {
                        fprintf(stderr, "Unhandled 0x0F 0xBA subop %u at EIP=0x%08X\n", subop, cpu->regs.eip - 1);
                        cpu->halted = true;
                    }
                    break;
                }
                
                default:
                    fprintf(stderr, "Unknown 0x0F opcode: 0x%02X at EIP=0x%08X\n", opcode2, cpu->regs.eip - 1);
                    cpu->halted = true;
                    break;
            }
            break;
        }

        /* BOUND instruction - stub (just skip) */
        case 0x62: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            /* Skip modrm and bounds - just ignore for now */
            ModRMResult m = decode_modrm32(cpu, modrm);
            if (!m.is_reg) {
                /* Skip displacement/immediate */
                cpu->regs.eip += 4;
            }
            break;
        }

        /* ARPL - Align RPL (in 32-bit mode, often used as NOP or skip) */
        case 0x63: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            /* Skip this instruction - not used in 32-bit protected mode */
            ModRMResult m = decode_modrm32(cpu, modrm);
            if (!m.is_reg) {
                /* Skip any displacement */
                u8 mod = (modrm >> 6) & 0x03;
                if (mod == 1) cpu->regs.eip += 1;
                else if (mod == 2) cpu->regs.eip += 4;
            }
            break;
        }

        /* IMUL Gv, Ev, Iz */
        case 0x69: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            ModRMResult m = decode_modrm32(cpu, modrm);
            u8 reg = (modrm >> 3) & 0x07;
            if (operand_size_16) {
                i16 imm = (i16)read16(cpu, cpu->regs.eip);
                cpu->regs.eip += 2;
                i16 src = (i16)read_rm16(cpu, &m);
                i32 full = (i32)src * (i32)imm;
                u16 res = (u16)full;
                set_reg16(cpu, reg, res);
                SET_CF(cpu, full != (i32)(i16)res);
                SET_OF(cpu, full != (i32)(i16)res);
            } else {
                i32 imm = (i32)read32(cpu, cpu->regs.eip);
                cpu->regs.eip += 4;
                i32 src = m.is_reg ? (i32)*m.reg : (i32)read32(cpu, m.addr);
                i64 full = (i64)src * (i64)imm;
                i32 res = (i32)full;
                *get_reg32(cpu, reg) = (u32)res;
                SET_CF(cpu, full != (i64)res);
                SET_OF(cpu, full != (i64)res);
            }
            break;
        }

        /* IMUL Gv, Ev, Ib */
        case 0x6B: {
            u8 modrm = read8(cpu, cpu->regs.eip++);
            ModRMResult m = decode_modrm32(cpu, modrm);
            i8 imm = (i8)read8(cpu, cpu->regs.eip++);
            u8 reg = (modrm >> 3) & 0x07;
            if (operand_size_16) {
                i16 src = (i16)read_rm16(cpu, &m);
                i32 full = (i32)src * (i32)(i16)imm;
                u16 res = (u16)full;
                set_reg16(cpu, reg, res);
                SET_CF(cpu, full != (i32)(i16)res);
                SET_OF(cpu, full != (i32)(i16)res);
            } else {
                i32 src = m.is_reg ? (i32)*m.reg : (i32)read32(cpu, m.addr);
                i64 full = (i64)src * (i64)imm;
                i32 res = (i32)full;
                *get_reg32(cpu, reg) = (u32)res;
                SET_CF(cpu, full != (i64)res);
                SET_OF(cpu, full != (i64)res);
            }
            break;
        }

        /* Port I/O instructions - stub implementations */
        case 0xE4:  /* IN AL, imm8 */
            cpu->regs.eax = (cpu->regs.eax & 0xFFFFFF00) | i386_in8(cpu, read8(cpu, cpu->regs.eip++));
            break;
        case 0xE5:  /* IN EAX, imm8 */
            cpu->regs.eax = i386_in32(cpu, read8(cpu, cpu->regs.eip++));
            break;
        case 0xE6:  /* OUT imm8, AL */
            i386_out8(cpu, read8(cpu, cpu->regs.eip++), cpu->regs.eax & 0xFF);
            break;
        case 0xE7:  /* OUT imm8, EAX */
            i386_out32(cpu, read8(cpu, cpu->regs.eip++), cpu->regs.eax);
            break;
        case 0xEC:  /* IN AL, DX */
            cpu->regs.eax = (cpu->regs.eax & 0xFFFFFF00) | i386_in8(cpu, cpu->regs.edx);
            break;
        case 0xED:  /* IN EAX, DX */
            cpu->regs.eax = i386_in32(cpu, cpu->regs.edx);
            break;
        case 0xEE:  /* OUT DX, AL */
            i386_out8(cpu, cpu->regs.edx, cpu->regs.eax & 0xFF);
            break;
        case 0xEF:  /* OUT DX, EAX */
            i386_out32(cpu, cpu->regs.edx, cpu->regs.eax);
            break;

        case 0xF4: /* HLT */
            cpu->halted = true;
            break;
        case 0xFA: /* CLI */
            cpu->regs.eflags &= ~0x200u;
            break;
        case 0xFB: /* STI */
            cpu->regs.eflags |= 0x200u;
            break;

        /* INT1 / ICEBP - treat as NOP for now */
        case 0xF1:
            break;

        /* Prefixes are consumed before decode. */
        case 0x66: case 0x67: case 0xF0: case 0xF2: case 0xF3:
            break;
            
        default:
            /* Unknown opcode - halt */
            fprintf(stderr, "Unknown opcode: 0x%02X at EIP=0x%08X\n", opcode, cpu->regs.eip - 1);
            fprintf(stderr, "Bytes:");
            for (int i = 0; i < 12; i++) {
                fprintf(stderr, " %02X", read8(cpu, (cpu->regs.eip - 1) + i));
            }
            fprintf(stderr, "\n");
            cpu->halted = true;
            break;
    }
    
    if (dbg_range) {
        fprintf(stderr, "RANGE after  EIP=%08X OP=%02X -> next=%08X ESP=%08X EBP=%08X EAX=%08X EBX=%08X ECX=%08X EDX=%08X halted=%d\n",
                dbg_eip0, dbg_opcode, cpu->regs.eip, cpu->regs.esp, cpu->regs.ebp, cpu->regs.eax, cpu->regs.ebx, cpu->regs.ecx, cpu->regs.edx, cpu->halted);
    }
    g_current_seg_base = 0;
    g_current_addr_size_16 = FALSE;
    instr_cycles = i386_estimate_386_cycles(cpu, opcode, repeat_prefix, cycle_ecx_before, dbg_eip0);
    cpu->cycle_count += instr_cycles;
    if (trace_cpu_progress_enabled() && (cpu->cycle_count % 50000000ULL) == 0) {
        fprintf(stderr,
                "CPU cycles=%llu EIP=%08X EAX=%08X EBX=%08X ECX=%08X EDX=%08X ESI=%08X EDI=%08X ESP=%08X EFLAGS=%08X\n",
                (unsigned long long)cpu->cycle_count,
                cpu->regs.eip, cpu->regs.eax, cpu->regs.ebx, cpu->regs.ecx,
                cpu->regs.edx, cpu->regs.esi, cpu->regs.edi, cpu->regs.esp,
                cpu->regs.eflags);
    }
}

void i386_step(CPUState* cpu) {
    if (!cpu->halted) {
        execute_instruction(cpu);
    }
}

void i386_execute(CPUState* cpu) {
    while (!cpu->halted && !cpu->interrupt_pending) {
        execute_instruction(cpu);
    }
    if (cpu->interrupt_pending) {
        i386_interrupt(cpu, cpu->interrupt_vector);
        cpu->interrupt_pending = false;
    }
}

u8 i386_in8(CPUState* cpu, u16 port) {
    if (cpu->port_read) return (u8)cpu->port_read(port, 1);
    return 0xFF;
}

u16 i386_in16(CPUState* cpu, u16 port) {
    if (cpu->port_read) return (u16)cpu->port_read(port, 2);
    return 0xFFFF;
}

u32 i386_in32(CPUState* cpu, u16 port) {
    if (cpu->port_read) return cpu->port_read(port, 4);
    return 0xFFFFFFFF;
}

void i386_out8(CPUState* cpu, u16 port, u8 val) {
    if (cpu->port_write) cpu->port_write(port, val, 1);
}

void i386_out16(CPUState* cpu, u16 port, u16 val) {
    if (cpu->port_write) cpu->port_write(port, val, 2);
}

void i386_out32(CPUState* cpu, u16 port, u32 val) {
    if (cpu->port_write) cpu->port_write(port, val, 4);
}
