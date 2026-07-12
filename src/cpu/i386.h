/**
 * Win32 Emulator - i386 CPU Emulator Header
 * Based on tiny386 i386.c
 */

#ifndef I386_H
#define I386_H

#include "types.h"

/* CPU registers structure */
typedef struct {
    /* General purpose registers */
    u32 eax, ecx, edx, ebx;
    u32 esp, ebp, esi, edi;
    
    /* Segment registers */
    u16 cs, ds, es, fs, gs, ss;
    
    /* Instruction pointer and flags */
    u32 eip;
    u32 eflags;
    
    /* Control registers */
    u32 cr0, cr2, cr3, cr4;
    
    /* Debug registers */
    u32 dr[8];
    
    /* Floating point unit state */
    u8 fpu[512];  /* Simplified FPU state */
    
    /* MMX/XMM registers (simplified) */
    u8 mmx[64];
    u8 xmm[128];
} CPURegisters;

/* CPU flags */
#define EFLAGS_CF  0x0001  /* Carry Flag */
#define EFLAGS_PF  0x0004  /* Parity Flag */
#define EFLAGS_AF  0x0010  /* Auxiliary Carry Flag */
#define EFLAGS_ZF  0x0040  /* Zero Flag */
#define EFLAGS_SF  0x0080  /* Sign Flag */
#define EFLAGS_TF  0x0100  /* Trap Flag */
#define EFLAGS_IF  0x0200  /* Interrupt Enable Flag */
#define EFLAGS_DF  0x0400  /* Direction Flag */
#define EFLAGS_OF  0x0800  /* Overflow Flag */
#define EFLAGS_IOPL 0x3000 /* I/O Privilege Level */
#define EFLAGS_NT  0x4000  /* Nested Task Flag */
#define EFLAGS_RF  0x10000 /* Resume Flag */
#define EFLAGS_VM  0x20000 /* Virtual 8086 Mode */
#define EFLAGS_AC  0x40000 /* Alignment Check */
#define EFLAGS_VIF 0x80000 /* Virtual Interrupt Flag */
#define EFLAGS_VIP 0x100000 /* Virtual Interrupt Pending */
#define EFLAGS_ID  0x200000 /* ID Flag */

/* Protected-mode segment descriptor cache entry (HLE subset: base/limit/rights).
   Populated by the DPMI host; consulted by segment loads and LSL/LAR. */
typedef struct {
    u32 base;
    u32 limit;   /* byte-granular limit as reported to LSL */
    u16 ar;      /* access-rights word (for LAR) */
    u8  present;
} SegDescriptor;

/* x87 FPU state, backed by host long double (80-bit on x86-64) so that
   64-bit integer FILD/FISTP round-trips (used by Quake's fast blit) stay
   exact and single/double math matches real hardware closely. */
typedef struct {
    long double st[8];   /* physical registers; ST(i) = st[(top+i)&7] */
    u16 cw;              /* control word */
    u16 sw;              /* status word (TOP in bits 11-13, C0-C3 flags) */
    u16 tw;              /* tag word (2 bits/reg; 3 = empty) */
} X87State;

/* CPU state structure */
typedef struct CPUState {
    CPURegisters regs;

    /* Memory */
    u8* memory;
    u32 memory_size;

    /* Execution state */
    bool halted;
    bool interrupt_pending;
    u8 interrupt_vector;

    /* Operating mode */
    bool protected_mode;
    bool paging_enabled;
    bool real_mode;

    /* Cycle counting */
    u64 cycle_count;

    /* Callback for port I/O */
    u32 (*port_read)(u16 port, u32 size);
    void (*port_write)(u16 port, u32 value, u32 size);

    /* Callback for memory mapped I/O */
    u32 (*mmio_read)(u32 addr, u32 size);
    void (*mmio_write)(u32 addr, u32 value, u32 size);

    /* Callback for API trap handling (INT3 at stub) */
    BOOL (*api_trap_handler)(struct CPUState* cpu, u8* memory, u32 eip);

    /* Real-mode/HLE interrupt callback. Return TRUE when handled. */
    BOOL (*interrupt_handler)(struct CPUState* cpu, u8 vector);

    /* Protected-mode descriptor cache, indexed by selector>>3 (13 bits).
       Base defaults to 0 (identity-flat model); the DPMI host sets non-zero
       bases/limits for aliases it hands out. */
    SegDescriptor desc[8192];

    /* x87 FPU */
    X87State x87;

    /* When set (DJGPP flat-mode programs), the legacy PC-98 planar graphics
       MMIO windows (0xA8000-0xC0000, 0xE0000-0xE8000) are treated as plain
       flat RAM, since the program image and heap occupy that linear range.
       Only the PEGC control registers at 0xE0100/0xE0102 stay memory-mapped. */
    BOOL flat_mmio;
} CPUState;

/* CPU functions */
void i386_init(CPUState* cpu, u8* memory, u32 memory_size);
void i386_reset(CPUState* cpu);
void i386_execute(CPUState* cpu);
void i386_step(CPUState* cpu);
void i386_interrupt(CPUState* cpu, u8 vector);
void i386_set_registers(CPUState* cpu, const CPURegisters* regs);

/* Memory access */
u8 i386_read8(CPUState* cpu, u32 addr);
u16 i386_read16(CPUState* cpu, u32 addr);
u32 i386_read32(CPUState* cpu, u32 addr);
void i386_write8(CPUState* cpu, u32 addr, u8 value);
void i386_write16(CPUState* cpu, u32 addr, u16 value);
void i386_write32(CPUState* cpu, u32 addr, u32 value);

/* Stack operations */
void i386_push(CPUState* cpu, u32 value);
u32 i386_pop(CPUState* cpu);

/* Port I/O */
u8 i386_in8(CPUState* cpu, u16 port);
u16 i386_in16(CPUState* cpu, u16 port);
u32 i386_in32(CPUState* cpu, u16 port);
void i386_out8(CPUState* cpu, u16 port, u8 value);
void i386_out16(CPUState* cpu, u16 port, u16 value);
void i386_out32(CPUState* cpu, u16 port, u32 value);

/* Flag operations */
bool i386_get_cf(CPUState* cpu);
bool i386_get_zf(CPUState* cpu);
bool i386_get_sf(CPUState* cpu);
bool i386_get_of(CPUState* cpu);
bool i386_get_pf(CPUState* cpu);
void i386_set_cf(CPUState* cpu, bool value);
void i386_set_zf(CPUState* cpu, bool value);
void i386_set_sf(CPUState* cpu, bool value);
void i386_set_of(CPUState* cpu, bool value);
void i386_set_pf(CPUState* cpu, bool value);

#endif /* I386_H */
