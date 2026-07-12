/**
 * Win32 Emulator - FPU Emulator Implementation (Simplified Stub)
 */

#include "fpu.h"
#include <string.h>

void fpu_init(CPUState* cpu) {
    /* Initialize FPU state */
    memset(cpu->regs.fpu, 0, sizeof(cpu->regs.fpu));
}

void fpu_execute(CPUState* cpu, u8 opcode, u8 modrm) {
    /* FPU instructions are not fully implemented yet */
    /* This is a stub that simply skips FPU instructions */
    UNUSED(cpu);
    UNUSED(opcode);
    UNUSED(modrm);
}
