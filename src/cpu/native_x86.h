/**
 * Native x86 execution backend.
 *
 * Runs 32-bit *flat* protected-mode guest code (the DJGPP/go32 model used by
 * qslow.exe) directly on the host CPU via a compatibility-mode LDT segment,
 * instead of interpreting it.  Anything the host cannot run in-process —
 * 16-bit real-mode code (no vm86 in long mode), non-flat or paged models, or
 * a host that is not x86-64 Linux — is reported as ineligible so the caller
 * falls back to the interpreter.
 *
 * Instructions that must be virtualised (port I/O, INT, HLT, CLI/STI, PEGC
 * MMIO) fault with #GP at CPL3; the backend catches the fault, syncs guest
 * state back into CPUState, and returns NATIVE_TRAP so the caller can service
 * that single instruction with the interpreter before resuming native.
 */
#ifndef NATIVE_X86_H
#define NATIVE_X86_H

#include "cpu/i386.h"
#include <stddef.h>

/* Allocate `size` bytes of guest RAM suitable for native execution.  On
 * x86-64 Linux this maps the buffer in the low 4 GiB with an extra hidden
 * trampoline page so a 32-bit LDT segment can address it; elsewhere (or on
 * mmap failure) it falls back to calloc() and native execution stays
 * unavailable.  Returns a zero-filled buffer, or NULL on OOM. */
void *native_x86_alloc(size_t size);
void  native_x86_free(void *p, size_t size);

/* Nonzero once the host has been probed and can execute guest code natively.
 * Only meaningful after native_x86_alloc() has provided the guest buffer. */
int native_x86_available(void);

/* Result of native_x86_run(). */
enum {
    NATIVE_INELIGIBLE = -1, /* state not runnable natively; use interpreter   */
    NATIVE_TRAP       =  1, /* faulted; interpreter must service EIP's insn   */
    NATIVE_GUARD      =  2   /* watchdog fired mid-burst; just resume          */
};

/* Execute one native burst from cpu's current CS:EIP.  Returns one of the
 * codes above.  On TRAP/GUARD the guest GPRs, EFLAGS and x87 state have been
 * written back into `cpu`. */
int native_x86_run(CPUState *cpu);

#endif /* NATIVE_X86_H */
