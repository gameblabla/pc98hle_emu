#include "cpu/native_x86.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

enum {
    TEST_MEM_SIZE = 64 * 1024,
    TEST_STACK = TEST_MEM_SIZE / 2,
    TEST_INT_OVERFLOW = 4,
    X87_REG_COUNT = 8,
    X87_TOP_SHIFT = 11,
    X87_TWO_PUSH_TAGS = 0x0fff,
};

static int seen_int = -1;

static BOOL capture_int(CPUState *cpu, u8 vector){
    (void)cpu;
    seen_int = vector;

    return TRUE;
}

static int test_cmc(void){
    unsigned char memory[TEST_MEM_SIZE] = { 0xf5 };
    CPUState cpu;
    i386_init(&cpu,memory,sizeof(memory));

    cpu.regs.eflags |= EFLAGS_CF;
    i386_step(&cpu);
    int failed = cpu.halted || (cpu.regs.eflags & EFLAGS_CF);
    if(failed){
        fprintf(stderr,"CMC did not complement carry\n");
    }

    return failed;
}

static int test_into(void){
    unsigned char memory[TEST_MEM_SIZE] = { 0xce };
    CPUState cpu;
    i386_init(&cpu, memory, sizeof(memory));
    cpu.interrupt_handler = capture_int;
    cpu.regs.eflags |= EFLAGS_OF;

    seen_int = -1;
    i386_step(&cpu);

    if(seen_int == TEST_INT_OVERFLOW && !cpu.halted){
        return 0;
    }

    fprintf(stderr, "INTO did not raise INT 4\n");
    return 1;
}

static int test_xchg16(void){
    enum { DATA_ADDR = 0x100 };
    static const unsigned char code[] = {
        0x87, 0x06, DATA_ADDR & 0xff, DATA_ADDR >> 8,
    };
    unsigned char memory[TEST_MEM_SIZE] = { 0 };
    CPUState cpu;
    memcpy(memory, code, sizeof(code));
    memory[DATA_ADDR] = 0x78;
    memory[DATA_ADDR + 1] = 0x56;
    memory[DATA_ADDR + 2] = 0xbc;
    memory[DATA_ADDR + 3] = 0x9a;
    i386_init(&cpu, memory, sizeof(memory));
    cpu.regs.eax = 0xaabb1234;

    i386_step(&cpu);

    int failed = cpu.regs.eax != 0xaabb5678 ||
        memory[DATA_ADDR] != 0x34 || memory[DATA_ADDR + 1] != 0x12 ||
        memory[DATA_ADDR + 2] != 0xbc || memory[DATA_ADDR + 3] != 0x9a;
    if(failed){
        fprintf(stderr, "16-bit XCHG changed adjacent data\n");
    }

    return failed;
}

static int test_smsw(void){
    static const unsigned char code[] = {
        0x0f, 0x01, 0xe0, /* SMSW AX */
    };
    unsigned char memory[TEST_MEM_SIZE] = { 0 };
    CPUState cpu;
    memcpy(memory, code, sizeof(code));
    i386_init(&cpu, memory, sizeof(memory));
    cpu.regs.eax = 0xaabbccdd;
    cpu.regs.cr0 = 0x80000011;

    i386_step(&cpu);

    int failed = cpu.halted || cpu.regs.eax != 0xaabb0011;
    if(failed){
        fprintf(stderr, "SMSW did not return CR0 status\n");
    }

    return failed;
}

static int test_lmsw(void){
    static const unsigned char code[] = {
        0x0f, 0x01, 0xf0, /* LMSW AX */
    };
    unsigned char memory[TEST_MEM_SIZE] = { 0 };
    CPUState cpu;
    memcpy(memory, code, sizeof(code));
    i386_init(&cpu, memory, sizeof(memory));
    cpu.regs.eax = 0x0005;
    cpu.regs.cr0 = 0x80000000;

    i386_step(&cpu);

    int failed = cpu.halted || cpu.regs.cr0 != 0x80000005 ||
        !cpu.protected_mode || cpu.real_mode;
    if(failed){
        fprintf(stderr, "LMSW did not update CR0 status\n");
    }

    return failed;
}

static int test_sbb16(void){
    enum { DATA_ADDR = 0x100 };
    static const unsigned char code[] = {
        0x19, 0x16, DATA_ADDR & 0xff, DATA_ADDR >> 8,
        0x1b, 0xd0,
    };
    unsigned char memory[TEST_MEM_SIZE] = { 0 };
    CPUState cpu;
    memcpy(memory, code, sizeof(code));
    memory[DATA_ADDR] = 5;
    memory[DATA_ADDR + 2] = 0xbc;
    memory[DATA_ADDR + 3] = 0x9a;
    i386_init(&cpu, memory, sizeof(memory));
    cpu.regs.eax = 1;
    cpu.regs.edx = 0xaabb0001;

    i386_step(&cpu);
    int memory_failed = memory[DATA_ADDR] != 4 ||
        memory[DATA_ADDR + 2] != 0xbc || memory[DATA_ADDR + 3] != 0x9a;

    cpu.regs.edx = 0xaabb0005;
    i386_step(&cpu);
    int register_failed = cpu.regs.edx != 0xaabb0004;
    if(memory_failed || register_failed){
        fprintf(stderr, "16-bit SBB changed adjacent data\n");
    }

    return memory_failed || register_failed;
}

static long double st(const X87State *x87, unsigned index){
    unsigned top = (x87->sw >> X87_TOP_SHIFT) & (X87_REG_COUNT - 1);

    return x87->st[(top + index) & (X87_REG_COUNT - 1)];
}

static int test_x87_stack_order(void){
    static const unsigned char code[] = {
        0xd9, 0xe8, /* FLD1 */
        0xd9, 0xeb, /* FLDPI */
        0xf4,       /* HLT */
    };
    unsigned char *memory = native_x86_alloc(TEST_MEM_SIZE);
    if(!memory){
        return 1;
    }

    memcpy(memory, code, sizeof(code));

    CPUState cpu;
    i386_init(&cpu, memory, TEST_MEM_SIZE);
    cpu.protected_mode = true;
    cpu.real_mode = false;
    cpu.flat_mmio = true;
    cpu.regs.esp = TEST_STACK;

    int result = native_x86_run(&cpu);
    int failed = result != NATIVE_TRAP ||
        cpu.x87.tw != X87_TWO_PUSH_TAGS ||
        fabsl(st(&cpu.x87, 0) - acosl(-1.0L)) > 1e-18L ||
        fabsl(st(&cpu.x87, 1) - 1.0L) > 1e-18L;
    if(failed){
        fprintf(stderr, "Native x87 stack order differs from i386\n");
    }

    native_x86_free(memory, TEST_MEM_SIZE);
    return failed;
}

static int test_flat_data_limit(void){
    static const unsigned char code[] = {
        0x31, 0xc0,       /* XOR EAX,EAX */
        0x8c, 0xd8,       /* MOV AX,DS */
        0x0f, 0x03, 0xc0, /* LSL EAX,EAX */
        0xf4,             /* HLT */
    };
    unsigned char *memory = native_x86_alloc(TEST_MEM_SIZE);
    if(!memory){
        return 1;
    }

    memcpy(memory, code, sizeof(code));

    CPUState cpu;
    i386_init(&cpu, memory, TEST_MEM_SIZE);
    cpu.protected_mode = true;
    cpu.real_mode = false;
    cpu.flat_mmio = true;
    cpu.regs.esp = TEST_STACK;

    int result = native_x86_run(&cpu);
    int failed = result != NATIVE_TRAP || cpu.regs.eax != UINT32_MAX;
    if(failed){
        fprintf(stderr, "Native flat DS limit is %08x\n", cpu.regs.eax);
    }

    native_x86_free(memory, TEST_MEM_SIZE);
    return failed;
}

/* C0 /4 ib: the count follows the displacement.  "shl byte [bp-1], 4" is
   C0 66 FF 04; reading the count first shifted [bp+4] by 31 instead. */
static int test_shl8_imm_disp(void){
    enum { FRAME = 0x101 };
    static const unsigned char code[] = { 0xc0, 0x66, 0xff, 0x04 };
    unsigned char memory[TEST_MEM_SIZE] = { 0 };
    CPUState cpu;
    memcpy(memory, code, sizeof(code));
    memory[FRAME - 1] = 0x37;
    memory[FRAME + 4] = 0x24;
    i386_init(&cpu, memory, sizeof(memory));
    cpu.regs.ebp = FRAME;

    i386_step(&cpu);

    int failed = memory[FRAME - 1] != 0x70 || memory[FRAME + 4] != 0x24 ||
        cpu.regs.eip != sizeof(code);
    if(failed){
        fprintf(stderr, "SHL r/m8, imm8 read its count before the displacement\n");
    }

    return failed;
}

/* Real mode IP wraps within CS: "jmp +B285h" at 0100h:0100h goes to
   0100h:B388h, not 4D78h below the instruction. */
enum { WRAP_CS = 0x0100, WRAP_IP = 0x0100, WRAP_TARGET = 0xB388 };

static int test_branch_wrap(unsigned char opcode, const char *name){
    unsigned char memory[TEST_MEM_SIZE] = { 0 };
    CPUState cpu;
    u32 base = (u32)WRAP_CS << 4;
    memory[base + WRAP_IP] = opcode;
    memory[base + WRAP_IP + 1] = 0x85;
    memory[base + WRAP_IP + 2] = 0xB2;
    i386_init(&cpu, memory, sizeof(memory));
    cpu.regs.cs = WRAP_CS;
    cpu.regs.eip = base + WRAP_IP;
    cpu.regs.esp = TEST_STACK;

    i386_step(&cpu);

    int failed = cpu.regs.eip != base + WRAP_TARGET;
    if(failed){
        fprintf(stderr, "%s rel16 left CS: eip=%05X\n", name, (unsigned)cpu.regs.eip);
    }

    return failed;
}

/* Near Jcc in 16-bit code has a two-byte displacement, taken or not. */
static int test_near_jcc16(void){
    enum { LENGTH = 4, REL = 0x20, FLAG_SETS = 2 };
    static const u32 flags[FLAG_SETS] = { 0, EFLAGS_CF | EFLAGS_ZF | EFLAGS_SF | EFLAGS_PF };

    for(unsigned test = 0; test < 16u * FLAG_SETS; test++){
        unsigned char memory[TEST_MEM_SIZE] = { 0x0f, (unsigned char)(0x80u | (test & 15u)), REL, 0, 0x90, 0x90 };
        CPUState near_cpu;
        CPUState short_cpu;
        i386_init(&near_cpu, memory, sizeof(memory));
        near_cpu.regs.eflags |= flags[test >> 4];
        i386_step(&near_cpu);

        memory[0] = (unsigned char)(0x70u | (test & 15u));
        memory[1] = REL;
        i386_init(&short_cpu, memory, sizeof(memory));
        short_cpu.regs.eflags |= flags[test >> 4];
        i386_step(&short_cpu);

        u32 expected = short_cpu.regs.eip == 2u ? LENGTH : LENGTH + REL;
        if(near_cpu.regs.eip == expected && !near_cpu.halted) continue;

        fprintf(stderr, "near Jcc 0F %02X: eip=%X, expected %X\n", 0x80u | (test & 15u),
                (unsigned)near_cpu.regs.eip, (unsigned)expected);
        return 1;
    }

    return 0;
}

static unsigned port_log[8];
static unsigned port_count;

static void log_port(u16 port, u32 value, u32 size){
    if(port_count < 8u){
        port_log[port_count++] = (unsigned)port << 16 | (unsigned)size << 12 | (value & 0xfffu);
    }
}

static u32 count_port(u16 port, u32 size){
    (void)port;
    (void)size;
    return ++port_count;
}

/* String port I/O: CS OUTSB takes its byte through the override, REP OUTSW
   sends CX words, REP INSB fills ES:DI. */
static int test_string_io(void){
    enum { DATA = 0x100, DEST = 0x200, PORT = 0xA5 };
    static const unsigned char code[] = {
        0x2e, 0x6e,       /* CS OUTSB */
        0xf3, 0x6f,       /* REP OUTSW */
        0xf3, 0x6c,       /* REP INSB */
    };
    static const unsigned expected[] = {
        PORT << 16 | 1 << 12 | 0x20, PORT << 16 | 2 << 12 | 0x201, PORT << 16 | 2 << 12 | 0x403,
    };
    unsigned char memory[TEST_MEM_SIZE] = { 0 };
    static const unsigned char data[] = { 0x20, 0x01, 0x02, 0x03, 0x04 };
    CPUState cpu;
    memcpy(memory, code, sizeof(code));
    memcpy(memory + DATA, data, sizeof(data));
    i386_init(&cpu, memory, sizeof(memory));
    cpu.port_write = log_port;
    cpu.port_read = count_port;
    cpu.regs.edx = PORT;
    cpu.regs.esi = DATA;
    cpu.regs.edi = DEST;
    cpu.regs.ds = 0x40;    /* only the override reaches DATA */

    port_count = 0;
    i386_step(&cpu);
    cpu.regs.ds = 0;
    cpu.regs.ecx = 2;
    i386_step(&cpu);
    int failed = port_count != 3 || memcmp(port_log, expected, sizeof(expected)) != 0 ||
        cpu.regs.esi != DATA + 5 || cpu.regs.ecx != 0;

    port_count = 0;
    cpu.regs.ecx = 3;
    i386_step(&cpu);
    failed |= memcmp(memory + DEST, "\1\2\3", 4) != 0 || cpu.regs.edi != DEST + 3 || cpu.regs.ecx != 0;
    if(failed){
        fprintf(stderr, "INS/OUTS did not transfer\n");
    }

    return failed;
}

int main(void){
    if(test_near_jcc16()){
        return 1;
    }
    if(test_string_io()){
        return 1;
    }
    if(test_branch_wrap(0xE9, "JMP") || test_branch_wrap(0xE8, "CALL")){
        return 1;
    }
    if(test_cmc()){
        return 1;
    }

    if(test_into()){
        return 1;
    }

    if(test_xchg16()){
        return 1;
    }

    if(test_smsw()){
        return 1;
    }

    if(test_lmsw()){
        return 1;
    }

    if(test_sbb16()){
        return 1;
    }

    if(test_shl8_imm_disp()){
        return 1;
    }

    if(test_x87_stack_order()){
        return 1;
    }

    return test_flat_data_limit();
}
