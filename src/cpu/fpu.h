/**
 * x87 FPU emulation (long double backed).
 */

#ifndef FPU_H
#define FPU_H

#include "types.h"
#include "cpu/i386.h"

/* Reset FPU to power-on / FNINIT state. */
void fpu_reset(CPUState* cpu);

/* Execute one x87 escape instruction (opcodes 0xD8-0xDF).
 *   op    = the escape opcode byte (0xD8..0xDF)
 *   modrm = the ModR/M byte
 *   addr  = effective linear address of the memory operand (valid if is_mem)
 *   is_mem= 1 if the ModR/M encodes a memory operand, 0 if a register (mod==3)
 */
void fpu_op(CPUState* cpu, u8 op, u8 modrm, u32 addr, int is_mem);

#endif /* FPU_H */
