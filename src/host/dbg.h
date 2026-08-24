#ifndef PC98_HOST_DBG_H
#define PC98_HOST_DBG_H

/* Static analysis helpers for the headless front end: an x86 disassembler,
   a small assembler for patching, and an executed-byte coverage map.
   All addresses are linear (the CPU's phys eip), not seg:off pairs. */

#include "types.h"

#define DBG_INSN_TEXT_MAX 96

enum DbgBits {
    DBG_BITS_16,
    DBG_BITS_32,
};

typedef struct {
    u32 addr;
    u8 len;
    u8 bytes[16];
    char text[DBG_INSN_TEXT_MAX];
} DbgInsn;

/* Decodes one instruction and returns its length; never returns 0. */
unsigned dbg_disasm(const u8 *mem, u32 mem_size, u32 addr, enum DbgBits bits, DbgInsn *out);

/* Assembles one source line.  Returns the byte count, or 0 on error with
   `err` describing the failure. */
unsigned dbg_asm(const char *line, u32 addr, enum DbgBits bits,
                 u8 *out, size_t cap, char *err, size_t err_cap);

/* ---- executed-byte coverage ---- */

int  dbg_cov_enable(u32 mem_size);
void dbg_cov_disable(void);
int  dbg_cov_active(void);
void dbg_cov_mark(u32 addr, unsigned len);
u64  dbg_cov_bytes(void);
/* Raw bitmap, one bit per byte of guest memory, LSB first. */
int  dbg_cov_save(const char *path);

#endif
