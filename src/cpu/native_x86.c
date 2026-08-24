/**
 * Native x86 execution backend — see native_x86.h.
 *
 * Model: the guest's flat 32-bit address space is a single mmap()'d buffer in
 * the low 4 GiB.  A 32-bit LDT code/data segment pair whose base == that
 * buffer lets the host CPU run guest code in compatibility mode: guest linear
 * address N maps to host byte base+N, exactly as the interpreter's flat model.
 *
 * Entry:  from 64-bit we load the compat data selector into DS/ES/SS and far
 * jump to an injected 32-bit stub (living in a hidden page just past guest
 * RAM, inside the segment limit).  The stub loads ESP, EFLAGS and the GPRs
 * from a parameter block and jumps to the guest EIP.
 *
 * Exit:   guest code runs until an instruction faults — port I/O, INT, HLT,
 * CLI/STI and PEGC MMIO are all privileged/illegal at CPL3 and raise #GP
 * (SIGSEGV); genuine bad accesses raise SIGSEGV/SIGBUS; #UD/#DE raise
 * SIGILL/SIGFPE; a watchdog timer raises SIGPROF.  The handler runs on a
 * sigaltstack (64-bit), copies the guest register file out of the signal's
 * mcontext, and siglongjmp()s back into native_x86_run().  There is no
 * voluntary return from guest code — a fault is the only way out.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "cpu/native_x86.h"

#include <stdint.h>
#include <string.h>
#include <stdlib.h>

#if defined(__x86_64__) && defined(__linux__)

#include <signal.h>
#include <setjmp.h>
#include <ucontext.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <asm/ldt.h>
#include <stdio.h>

static int g_dbg;                 /* PC98_NATIVE_DEBUG: trace init/traps       */
static unsigned long g_traps;     /* native burst count, for the trace         */

/* Extra bytes appended after guest RAM for the entry stub + parameter block.
 * Kept inside the segment limit but outside the guest-visible address space so
 * it can never collide with the program image or heap. */
#define TRAMP_PAGE 4096u
#define STUB_OFF   0u          /* offset of stub within the trampoline page   */
#define PARAM_OFF  256u        /* offset of parameter block within that page  */
#define FLAT_LIMIT_PAGES 0xFFFFFu

/* Parameter block field offsets (relative to the trampoline page base). */
enum {
    PB_ESP = PARAM_OFF + 0,  PB_EIP = PARAM_OFF + 4,  PB_EFL = PARAM_OFF + 8,
    PB_EAX = PARAM_OFF + 12, PB_ECX = PARAM_OFF + 16, PB_EDX = PARAM_OFF + 20,
    PB_EBX = PARAM_OFF + 24, PB_EBP = PARAM_OFF + 28, PB_ESI = PARAM_OFF + 32,
    PB_EDI = PARAM_OFF + 36
};

static int       g_probed;        /* native_init() has run                    */
static int       g_ok;            /* host can execute natively                */
static uint8_t  *g_base;          /* guest buffer base (== segment base)      */
static uint32_t  g_size;          /* guest RAM size (segment usable is +page) */
static uint8_t  *g_tramp;         /* g_base + g_size: stub + param page       */
static uint16_t  g_code_sel;      /* compat 32-bit code selector (RPL 3)      */
static uint16_t  g_data_sel;      /* compat 32-bit data selector (RPL 3)      */

/* Far pointer consumed by the entry ljmp: {offset32, selector16}. */
static struct __attribute__((packed)) { uint32_t off; uint16_t sel; } g_fptr;

static sigjmp_buf       g_ret;    /* landing pad for the trap escape          */
static volatile sig_atomic_t g_in_native;
static CPUState        *g_cpu;    /* burst target, for the signal handler     */
static sigset_t         g_native_mask; /* async signals blocked during a burst */
static unsigned long    g_host_fsbase;  /* host TLS base, restored in the handler */

/* Raw arch_prctl(2) that never touches errno/TLS — safe to call while the FS
 * base is clobbered.  A guest `mov fs,sel` can zero the FS base (AMD) mid-burst,
 * which would fault every TLS access (stack canary, errno, longjmp guard) in
 * the signal handler; we restore it before any such access. */
static inline unsigned long native_get_fsbase(void) {
    unsigned long b = 0;
    register long rax __asm__("rax") = 158;      /* SYS_arch_prctl */
    register long rdi __asm__("rdi") = 0x1003;   /* ARCH_GET_FS     */
    register long rsi __asm__("rsi") = (long)&b;
    __asm__ __volatile__("syscall" : "+r"(rax) : "r"(rdi), "r"(rsi)
                         : "rcx", "r11", "memory");
    return b;
}
static inline void native_set_fsbase(unsigned long b) {
    register long rax __asm__("rax") = 158;      /* SYS_arch_prctl */
    register long rdi __asm__("rdi") = 0x1002;   /* ARCH_SET_FS     */
    register long rsi __asm__("rsi") = (long)b;
    __asm__ __volatile__("syscall" : "+r"(rax) : "r"(rdi), "r"(rsi)
                         : "rcx", "r11", "memory");
}

/* x87 state shuttled across the native boundary (raw 512-byte FXSAVE areas). */
static uint8_t g_host_fpu[512] __attribute__((aligned(16)));  /* emulator's own */
static uint8_t g_guest_fpu[512] __attribute__((aligned(16))); /* guest's        */

/* ---- x87 <-> FXSAVE translation ------------------------------------------ */
/* CPUState stores physical x87 registers. FXSAVE stores logical ST(0..7), so
 * rotate values through TOP while preserving the physical abridged tags. */

enum {
    X87_REG_COUNT = 8,
    X87_TOP_SHIFT = 11,
    X87_VALUE_OFFSET = 32,
    X87_VALUE_STRIDE = 16,
};

static void fpu_to_fxsave(const X87State *x, uint8_t *buf) {
    memset(buf, 0, 512);
    *(uint16_t *)(buf + 0) = x->cw;
    *(uint16_t *)(buf + 2) = x->sw;
    uint8_t ftw = 0;                         /* FXSAVE uses 1 abridged bit/reg */
    for (int i = 0; i < X87_REG_COUNT; i++)
        if (((x->tw >> (2 * i)) & 3) != 3) ftw |= (uint8_t)(1u << i);
    buf[4] = ftw;
    *(uint32_t *)(buf + 24) = 0x1F80u;       /* default MXCSR                  */
    unsigned top = (x->sw >> X87_TOP_SHIFT) & (X87_REG_COUNT - 1);
    for (int i = 0; i < X87_REG_COUNT; i++) {
        unsigned physical = (top + (unsigned)i) & (X87_REG_COUNT - 1);
        memcpy(buf + X87_VALUE_OFFSET + X87_VALUE_STRIDE * i,
               &x->st[physical], 10);
    }
}

static void fxsave_to_fpu(const uint8_t *buf, X87State *x) {
    x->cw = *(const uint16_t *)(buf + 0);
    x->sw = *(const uint16_t *)(buf + 2);
    uint8_t ftw = buf[4];
    x->tw = 0;
    for (int i = 0; i < X87_REG_COUNT; i++)
        if (!(ftw & (1u << i))) x->tw |= (uint16_t)(3u << (2 * i)); /* empty=3 */
    memset(x->st, 0, sizeof(x->st));
    unsigned top = (x->sw >> X87_TOP_SHIFT) & (X87_REG_COUNT - 1);
    for (int i = 0; i < X87_REG_COUNT; i++) {
        unsigned physical = (top + (unsigned)i) & (X87_REG_COUNT - 1);
        memcpy(&x->st[physical],
               buf + X87_VALUE_OFFSET + X87_VALUE_STRIDE * i, 10);
    }
}

/* ---- signal trap --------------------------------------------------------- */

__attribute__((no_stack_protector))
static void native_signal(int sig, siginfo_t *si, void *ucv) {
    native_set_fsbase(g_host_fsbase);   /* MUST be first: TLS may be clobbered */
    (void)si;
    ucontext_t *uc = (ucontext_t *)ucv;
    greg_t *g = uc->uc_mcontext.gregs;
    /* The faulting CS — not g_in_native — is the authoritative "are we running
     * guest code?" test.  A watchdog SIGPROF (or any async signal) can land in
     * the brief host-mode window while g_in_native is already 1; there the
     * saved RIP is a host address, and mistaking it for a guest EIP corrupts
     * guest state.  Guest code always runs under the compat code selector. */
    if ((unsigned)(g[REG_CSGSFS] & 0xffff) != g_code_sel) {
        if (sig == SIGPROF) return;          /* watchdog tick in host code    */
        char b[160];
        int n = snprintf(b, sizeof(b),
                         "NATIVE FATAL sig=%d (host ctx) rip=%#llx addr=%p traps=%lu\n",
                         sig, (unsigned long long)g[REG_RIP],
                         si ? si->si_addr : NULL, g_traps);
        if (n > 0) { ssize_t w = write(2, b, (size_t)n); (void)w; }
        signal(sig, SIG_DFL);                /* real host fault: let it crash  */
        return;
    }
    /* A watchdog tick that lands in the entry stub (EIP in the trampoline
     * page, past guest RAM) is not at a real guest instruction boundary —
     * syncing that EIP would corrupt state.  Let the stub run on. */
    if (sig == SIGPROF && (uint32_t)g[REG_RIP] >= g_size) return;

    CPUState *c = g_cpu;
    c->regs.eax = (uint32_t)g[REG_RAX]; c->regs.ecx = (uint32_t)g[REG_RCX];
    c->regs.edx = (uint32_t)g[REG_RDX]; c->regs.ebx = (uint32_t)g[REG_RBX];
    c->regs.esp = (uint32_t)g[REG_RSP]; c->regs.ebp = (uint32_t)g[REG_RBP];
    c->regs.esi = (uint32_t)g[REG_RSI]; c->regs.edi = (uint32_t)g[REG_RDI];
    c->regs.eip = (uint32_t)g[REG_RIP]; c->regs.eflags = (uint32_t)g[REG_EFL];
    if (uc->uc_mcontext.fpregs)
        memcpy(g_guest_fpu, uc->uc_mcontext.fpregs, 512);
    g_in_native = 0;
    siglongjmp(g_ret, sig == SIGPROF ? NATIVE_GUARD : NATIVE_TRAP);
}

/* ---- one-time host setup ------------------------------------------------- */

static int ldt_set(int entry, unsigned base, unsigned limit_pages, int code) {
    struct user_desc d;
    memset(&d, 0, sizeof(d));
    d.entry_number    = (unsigned)entry;
    d.base_addr       = base;
    d.limit           = limit_pages;
    d.seg_32bit       = 1;
    d.contents        = code ? 2 : 0;   /* 2 = exec/read code, 0 = read/write data */
    d.read_exec_only  = 0;
    d.limit_in_pages  = 1;
    d.seg_not_present = 0;
    d.useable         = 1;
    return syscall(SYS_modify_ldt, 1, &d, sizeof(d)) == 0;
}

/* Hand-assembled 32-bit entry stub (see file header). */
static void build_stub(uint8_t *stub, uint32_t param_base) {
    int n = 0;
#define EMIT4(v) do { uint32_t _v = (uint32_t)(v);          \
        stub[n++] = (uint8_t)_v;         stub[n++] = (uint8_t)(_v >> 8); \
        stub[n++] = (uint8_t)(_v >> 16); stub[n++] = (uint8_t)(_v >> 24); } while (0)
    stub[n++] = 0x8B; stub[n++] = 0x25; EMIT4(param_base + 0);   /* mov esp,[esp_]   */
    stub[n++] = 0xFF; stub[n++] = 0x35; EMIT4(param_base + 8);   /* push dword [efl_]*/
    stub[n++] = 0x9D;                                            /* popfd            */
    stub[n++] = 0x8B; stub[n++] = 0x05; EMIT4(param_base + 12);  /* mov eax,[eax_]   */
    stub[n++] = 0x8B; stub[n++] = 0x0D; EMIT4(param_base + 16);  /* mov ecx,[ecx_]   */
    stub[n++] = 0x8B; stub[n++] = 0x15; EMIT4(param_base + 20);  /* mov edx,[edx_]   */
    stub[n++] = 0x8B; stub[n++] = 0x1D; EMIT4(param_base + 24);  /* mov ebx,[ebx_]   */
    stub[n++] = 0x8B; stub[n++] = 0x2D; EMIT4(param_base + 28);  /* mov ebp,[ebp_]   */
    stub[n++] = 0x8B; stub[n++] = 0x35; EMIT4(param_base + 32);  /* mov esi,[esi_]   */
    stub[n++] = 0x8B; stub[n++] = 0x3D; EMIT4(param_base + 36);  /* mov edi,[edi_]   */
    stub[n++] = 0xFF; stub[n++] = 0x25; EMIT4(param_base + 4);   /* jmp dword [eip_] */
#undef EMIT4
}

static int native_init(CPUState *cpu) {
    g_probed = 1;
    g_ok = 0;
    if (!g_base || cpu->memory != g_base) return 0;   /* buffer not ours       */
    uintptr_t base = (uintptr_t)g_base;
    uint64_t  end  = (uint64_t)base + g_size + TRAMP_PAGE;
    if (base == 0 || end > 0xFFFFFFFFull) return 0;    /* must fit a 32-bit base*/

    /* DJGPP probes DS with LSL before enabling near pointers. Keep its flat
     * 4 GiB contract; the mapped guest allocation remains the usable range. */
    if (!ldt_set(0, (unsigned)base, FLAT_LIMIT_PAGES, 1)) return 0;
    if (!ldt_set(1, (unsigned)base, FLAT_LIMIT_PAGES, 0)) return 0;
    g_code_sel = (uint16_t)((0u << 3) | 0x4u | 0x3u);  /* index 0, LDT, RPL 3   */
    g_data_sel = (uint16_t)((1u << 3) | 0x4u | 0x3u);  /* index 1, LDT, RPL 3   */

    g_tramp = g_base + g_size;
    build_stub(g_tramp + STUB_OFF, (uint32_t)(g_size + PARAM_OFF));
    g_fptr.off = (uint32_t)(g_size + STUB_OFF);
    g_fptr.sel = g_code_sel;

    /* 64 KiB sigaltstack so faults taken on the (32-bit) guest stack land on a
     * valid 64-bit stack instead of corrupting guest state. */
    static uint8_t altbuf[65536] __attribute__((aligned(16)));
    stack_t ss = { .ss_sp = altbuf, .ss_size = sizeof(altbuf), .ss_flags = 0 };
    if (sigaltstack(&ss, NULL) != 0) return 0;

    g_host_fsbase = native_get_fsbase();

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = native_signal;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_RESTART;
    sigemptyset(&sa.sa_mask);
    int sigs[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGPROF };
    for (unsigned i = 0; i < sizeof(sigs) / sizeof(sigs[0]); i++)
        if (sigaction(sigs[i], &sa, NULL) != 0) return 0;

    /* A burst runs in a 32-bit compat segment on the guest's stack.  An async
     * signal delivered there would make the kernel push its frame at the raw
     * (flat) guest ESP — an unmapped host address — and kill us.  Block every
     * async signal for the duration of a burst; our own fault handlers stay
     * enabled (they are SA_ONSTACK) so trapping instructions still escape.
     * siglongjmp() restores the caller's mask, so blocked signals are then
     * delivered in normal host context between bursts. */
    sigfillset(&g_native_mask);
    sigdelset(&g_native_mask, SIGSEGV); sigdelset(&g_native_mask, SIGBUS);
    sigdelset(&g_native_mask, SIGILL);  sigdelset(&g_native_mask, SIGFPE);
    sigdelset(&g_native_mask, SIGPROF); sigdelset(&g_native_mask, SIGTRAP);
    sigdelset(&g_native_mask, SIGABRT);

    /* Watchdog: bounds a pure-compute burst that never touches I/O. */
    if (!getenv("PC98_NATIVE_NOWD")) {
        struct itimerval it = { { 0, 20000 }, { 0, 20000 } };
        setitimer(ITIMER_PROF, &it, NULL);
    }

    g_dbg = getenv("PC98_NATIVE_DEBUG") != NULL;
    if (g_dbg) fprintf(stderr,
        "NATIVE init ok: base=%p size=%#x code_sel=%#x data_sel=%#x stub=%#x\n",
        (void *)g_base, g_size, g_code_sel, g_data_sel, g_fptr.off);
    g_ok = 1;
    return 1;
}

/* ---- public API ---------------------------------------------------------- */

void *native_x86_alloc(size_t size) {
    void *p = mmap(NULL, size + TRAMP_PAGE, PROT_READ | PROT_WRITE | PROT_EXEC,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
    if (p != MAP_FAILED) {
        g_base = (uint8_t *)p;
        g_size = (uint32_t)size;
        return p;                      /* already zeroed by the kernel         */
    }
    g_base = NULL;                      /* no native buffer — interpreter only  */
    return calloc(1, size);
}

void native_x86_free(void *p, size_t size) {
    if (p && p == g_base) munmap(p, size + TRAMP_PAGE);
    else free(p);
    g_base = NULL;
    g_probed = 0;
    g_ok = 0;
}

int native_x86_available(void) {
    return g_base != NULL;             /* full probe deferred to first run     */
}

static int eligible(CPUState *cpu) {
    return cpu->protected_mode && !cpu->real_mode && !cpu->paging_enabled
        && cpu->flat_mmio                       /* DJGPP flat (base-0) model   */
        && cpu->regs.eip < g_size;
}

int native_x86_run(CPUState *cpu) {
    if (!g_probed) native_init(cpu);
    if (!g_ok || !eligible(cpu)) return NATIVE_INELIGIBLE;

    g_cpu = cpu;

    /* Give the guest its FPU; stash the emulator's own so its C float env is
     * restored on the way out. */
    __asm__ __volatile__("fxsave %0" : "=m"(g_host_fpu));
    fpu_to_fxsave(&cpu->x87, g_guest_fpu);
    __asm__ __volatile__("fxrstor %0" : : "m"(g_guest_fpu));

    uint8_t *pb = g_base + g_size;
    *(uint32_t *)(pb + PB_ESP) = cpu->regs.esp;
    *(uint32_t *)(pb + PB_EIP) = cpu->regs.eip;
    *(uint32_t *)(pb + PB_EFL) = (cpu->regs.eflags & 0x0CD5u) | 0x2u; /* no TF/IF */
    *(uint32_t *)(pb + PB_EAX) = cpu->regs.eax;
    *(uint32_t *)(pb + PB_ECX) = cpu->regs.ecx;
    *(uint32_t *)(pb + PB_EDX) = cpu->regs.edx;
    *(uint32_t *)(pb + PB_EBX) = cpu->regs.ebx;
    *(uint32_t *)(pb + PB_EBP) = cpu->regs.ebp;
    *(uint32_t *)(pb + PB_ESI) = cpu->regs.esi;
    *(uint32_t *)(pb + PB_EDI) = cpu->regs.edi;

    int reason = sigsetjmp(g_ret, 1);
    if (reason == 0) {
        sigprocmask(SIG_SETMASK, &g_native_mask, NULL);  /* restored by siglongjmp */
        g_in_native = 1;
        __asm__ __volatile__(
            "movw %w1, %%ds\n\t"
            "movw %w1, %%es\n\t"
            "movw %w1, %%ss\n\t"
            "ljmp *(%0)\n\t"
            :
            : "r"(&g_fptr), "r"((unsigned)g_data_sel)
            : "memory");
        __builtin_unreachable();
    }

    /* Back from a trap: recover the guest FPU the kernel captured, then hand
     * the emulator its own FPU environment back. */
    fxsave_to_fpu(g_guest_fpu, &cpu->x87);
    __asm__ __volatile__("fxrstor %0" : : "m"(g_host_fpu));
    if (g_dbg)
        fprintf(stderr, "NATIVE trap#%lu reason=%d eip=%08x op=%02x %02x %02x\n",
                g_traps++, reason, cpu->regs.eip,
                cpu->memory[cpu->regs.eip & (g_size - 1)],
                cpu->memory[(cpu->regs.eip + 1) & (g_size - 1)],
                cpu->memory[(cpu->regs.eip + 2) & (g_size - 1)]);
    return reason;
}

#else  /* not x86-64 Linux: no native path, interpreter only */

void *native_x86_alloc(size_t size) { return calloc(1, size); }
void  native_x86_free(void *p, size_t size) { (void)size; free(p); }
int   native_x86_available(void) { return 0; }
int   native_x86_run(CPUState *cpu) { (void)cpu; return NATIVE_INELIGIBLE; }

#endif
