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

int main(void){
    if(test_cmc()){
        return 1;
    }

    if(test_into()){
        return 1;
    }

    if(test_x87_stack_order()){
        return 1;
    }

    return test_flat_data_limit();
}
