/**
 * Win32 Emulator - FPU Emulator Header (Simplified)
 */

#ifndef FPU_H
#define FPU_H

#include "types.h"
#include "cpu/i386.h"

/* FPU state structure (simplified) */
typedef struct {
    u8 valid;
    u64 st[8];  /* 8 x 80-bit registers (simplified as 64-bit) */
    u16 status_word;
    u16 control_word;
    u16 tag_word;
    u32 instruction_pointer;
    u32 data_pointer;
    u16 opcode;
} FPUState;

/* FPU functions (stubs for now) */
void fpu_init(CPUState* cpu);
void fpu_execute(CPUState* cpu, u8 opcode, u8 modrm);

#endif /* FPU_H */
