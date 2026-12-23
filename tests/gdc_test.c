#include "pc98/pc98.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    GDC_PARAM_PORT = 0xA0,
    GDC_COMMAND_PORT = 0xA2,
    GDC_PRAM_LOAD_12 = 0x7C,
    GDC_PRAM_START = 12,
    GDC_PRAM_COUNT = 4,
    KAO_INT = 0x83,
    PIT_TEST_FRAMES = 56,
    PIT_TEST_FRAME_CYCLES = 285714,     /* 16 MHz / 56: one second in all */
    PIT_COUNT_OFF = 0x133,
    PIT_TICKS_MIN = 98,
    PIT_TICKS_MAX = 102,
    OPNA_ADDR_PORT = 0x188,
    OPNA_DATA_PORT = 0x18A,
    SSG_PORT_A = 0x0E,
    FM_JUMPER_MASK = 0xC0,
    FM_JUMPER_INT5 = 0xC0,
    CHILD_TICKS_SEG = 0x9000,
    CHILD_TEST_FRAMES = 56,             /* children run in real time: CHILD.COM busy-waits ~0.6 s */
    PCM86_ID_PORT = 0xA460,
    BOARD_ID_MASK = 0xF0,
    BOARD_ID_86 = 0x40,
    OPNA_EXTEND = 0x01,
    OPNA_BANK1_STATUS = 0x18C,
    DOS_INT = 0x21,
    DOS_GET_LISTS = 0x52,
    DOS_SET_PSP = 0x50,
    DOS_GET_PSP = 0x51,
    DOS_GET_VERSION = 0x30,
    DOS_VERSION_620 = 0x1406,
    DOS_VERSION_500 = 0x0005,
    DOS_GET_DBCS = 0x63,
    DOS_CREATE_PSP = 0x26,
    DOS_FIND_FIRST = 0x4E,
    DOS_RESIZE_BLOCK = 0x4A,
    DOS_FIRST_MCB_SEG = 0x0060,
    DOS_MEMORY_TOP = 0xA000,
    PSP_ENV_OFF = 0x2C,
    TEST_RESIDENT_TOP = 0x0A1D,
    TEST_ENV_PARAS = 0x0010,
    TEST_BLOCK_PARAS = 0x0943,
    CRT_IRQ_BIT = 0x04,
    MCB_OWNER_OFF = 0x01,
    MCB_SIZE_OFF = 0x03,
    CRT_INT = 0x0A,
    FILE_INT = 0xD3,
    OLD_PROGRAM_SEG = 0x1200,
    RESIDENT_HANDLER_SEG = 0x0800,
    HANDLER_OFF = 0x0100,
    STUB_SEG = 0xF000,
    TEST_HANDLER_SEG = 0x0100,
    TEST_HANDLER_OFF = 0x0123,
    TEST_CALLER_SEG = 0x0200,
    KEYBOARD_STATUS_PORT = 0x0043,
    MOUSE_DATA_PORT = 0x7FD9,
    KEYBOARD_READY = 0x05,
    MOUSE_BUTTONS_UP = 0xE0,
    KEYBOARD_DATA_PORT = 0x0041,
    KEYBOARD_RX_READY = 0x02,
    MOUSE_PORT_C = 0x7FDD,
    UP_KEY = 0x3A,
    KEY_RELEASE = 0x80,
    MOUSE_X_LOW = 0x62,
    MOUSE_X_HIGH = 0x61,
    MOUSE_Y_LOW = 0x6E,
    MOUSE_Y_HIGH = 0x6F,
    PC98_LEFT_BRACKET = 0x1B,
    PC98_KEYPAD_PLUS = 0x49,
    PC98_CAPS = 0x71,
    KEYBOARD_INT = 0x18,
    KEY_SENSE = 0x04,
    RETURN_GROUP = 3,
    RETURN_GROUP_BIT = 0x10,
    DPMI_INT = 0x31,
    EXTMEM_INT = 0x1F,
    EXTMEM_COPY = 0x90,
    DPMI_SIMULATE_INT = 0x0300,
    RMCS_ADDR = 0x1000,
    RMCS_EAX_OFF = 0x1C,
    SETUP_HEADER_SIZE = 32,
    EXTMEM_DESC = 0x0200,
    EXTMEM_SRC = 0x1200,
    EXTMEM_DST = 0x110000,
    TEST_NEW_PSP = 0x3000,
    GDC_STATUS_PORT = 0x60,
    GDC_HBLANK = 0x40,
    DISPLAY_LINES = 400,
};

static int add_disk_file(HDI *h, const char *path, const u8 *data,
                         unsigned size){
    HDIFile *file = &h->files[h->count++];
    snprintf(file->path, sizeof(file->path), "%s", path);
    file->size = size;
    file->data = malloc(size);
    if(!file->data){
        return 0;
    }

    memcpy(file->data, data, size);
    return 1;
}

static int test_fdi_boot_shell(void){
    static const u8 config[] = "files=5\r\nshell=setup.com\r\n";
    static const u8 setup[SETUP_HEADER_SIZE] = {
        0xFA, 0xEB, 0x1D, 0x90, 0x80, 0x32, 0x50, 0x55,
        0x59, 0x4F, 0x39, 0x38, 0x2D, 0x31,
        [16] = 0xB4, 0x30, 0xCD, 0x21, 0x3D, 0x05, 0x00, 0x74,
    };
    static const u8 game_launcher[] = { 0xCD, 0x20 };
    PC98 *m = malloc(sizeof(*m));
    if(!m || !pc98_init(m, 1)){
        free(m);
        return 1;
    }

    m->hdi_mounted = 1;
    int added = add_disk_file(&m->hdi, "CONFIG.SYS", config,
                              sizeof(config) - 1u) &&
        add_disk_file(&m->hdi, "SETUP.COM", setup, sizeof(setup)) &&
        add_disk_file(&m->hdi, "GAME\\START.EXE", game_launcher,
                      sizeof(game_launcher));
    int booted = added && pc98_boot_hdi(m);
    int failed = !booted || strcmp(m->program_path, "SETUP.COM") != 0 ||
        m->dos_version != DOS_VERSION_500;
    if(failed){
        fprintf(stderr, "FDI did not boot CONFIG.SYS shell\n");
    }

    hdi_unmount(&m->hdi);
    pc98_destroy(m);
    free(m);
    return failed;
}

static int test_dos_verify_flag(void){
    static const u8 program[] = {
        0xB8, 0x01, 0x2E,       /* mov ax,2E01h */
        0xCD, 0x21,             /* int 21h */
        0xEB, 0xFE,             /* loop forever */
    };
    PC98 *m = malloc(sizeof(*m));
    if(!m || !pc98_init(m, 1)){
        free(m);
        return 1;
    }
    if(!pc98_load_program_bytes(m,"VERIFY.COM",program,sizeof(program))){
        pc98_destroy(m);
        free(m);
        return 1;
    }

    pc98_run_frame(m,32);
    int failed = m->cpu.halted;
    if(failed){
        fprintf(stderr,"DOS verification flag halted the guest\n");
    }

    pc98_destroy(m);
    free(m);
    return failed;
}

static int test_dos_wildcard(void){
    static const u8 program[] = { 0xCD, 0x20 };
    static const char pattern[] = "DRIVER.???";
    PC98 *m=malloc(sizeof(*m));
    if(!m || !pc98_init(m,1)){
        free(m);
        return 1;
    }

    m->hdi_mounted=1;
    int added=add_disk_file(&m->hdi,"TOOLS\\DRIVER.COM",program,
                            sizeof(program));
    u32 address=(u32)TEST_CALLER_SEG<<4;
    memcpy(m->mem+address,pattern,sizeof(pattern));
    m->dta_seg=TEST_CALLER_SEG;
    m->dta_off=0x0100;
    m->cpu.regs.ds=TEST_CALLER_SEG;
    m->cpu.regs.edx=0;
    m->cpu.regs.eax=DOS_FIND_FIRST<<8;
    pc98_interrupt(&m->cpu,DOS_INT);
    int failed=!added || (m->cpu.regs.eflags&1u);
    if(failed){
        fprintf(stderr,"DOS question-mark wildcard failed\n");
    }

    hdi_unmount(&m->hdi);
    pc98_destroy(m);
    free(m);
    return failed;
}

static int test_input_reset(void){
    PC98 *m = malloc(sizeof(*m));
    if(!m){
        return 1;
    }
    if(!pc98_init(m, 1)){
        free(m);
        return 1;
    }

    u8 keyboard = (u8)pc98_port_read(KEYBOARD_STATUS_PORT, 1);
    u8 mouse = (u8)pc98_port_read(MOUSE_DATA_PORT, 1);
    int failed = keyboard != KEYBOARD_READY || mouse != MOUSE_BUTTONS_UP;
    if(failed){
        fprintf(stderr, "input devices did not reset\n");
    }

    pc98_destroy(m);
    free(m);
    return failed;
}

static int test_input_data(void){
    PC98 *m = malloc(sizeof(*m));
    if(!m){
        return 1;
    }
    if(!pc98_init(m, 1)){
        free(m);
        return 1;
    }

    pc98_key_event(m, UP_KEY, PC98_KEY_DOWN);
    u8 make_status = (u8)pc98_port_read(KEYBOARD_STATUS_PORT, 1);
    u8 make = (u8)pc98_port_read(KEYBOARD_DATA_PORT, 1);
    pc98_key_event(m, UP_KEY, PC98_KEY_UP);
    u8 release = (u8)pc98_port_read(KEYBOARD_DATA_PORT, 1);

    pc98_mouse_move(m, 18, -2);
    pc98_mouse_button(m, PC98_MOUSE_LEFT, PC98_KEY_DOWN);
    pc98_port_write(MOUSE_PORT_C, 0x00, 1);
    pc98_port_write(MOUSE_PORT_C, 0x80, 1);
    u8 x_low = (u8)pc98_port_read(MOUSE_DATA_PORT, 1);
    pc98_port_write(MOUSE_PORT_C, 0xA0, 1);
    u8 x_high = (u8)pc98_port_read(MOUSE_DATA_PORT, 1);
    pc98_port_write(MOUSE_PORT_C, 0xC0, 1);
    u8 y_low = (u8)pc98_port_read(MOUSE_DATA_PORT, 1);
    pc98_port_write(MOUSE_PORT_C, 0xE0, 1);
    u8 y_high = (u8)pc98_port_read(MOUSE_DATA_PORT, 1);

    int failed = !(make_status & KEYBOARD_RX_READY) || make != UP_KEY ||
        release != (UP_KEY | KEY_RELEASE) || x_low != MOUSE_X_LOW ||
        x_high != MOUSE_X_HIGH || y_low != MOUSE_Y_LOW ||
        y_high != MOUSE_Y_HIGH;
    if(failed){
        fprintf(stderr, "input data path is invalid\n");
    }

    pc98_destroy(m);
    free(m);
    return failed;
}

static int test_host_key_map(void){
    PC98 *m = malloc(sizeof(*m));
    if(!m){
        return 1;
    }
    if(!pc98_init(m, 1)){
        free(m);
        return 1;
    }

    SDLStub_SetKey(SDLK_LEFTBRACKET, SDL_STUB_KEY_DOWN);
    pc98_poll_input(m);
    u8 bracket = (u8)pc98_port_read(KEYBOARD_DATA_PORT, 1);
    SDLStub_SetKey(SDLK_LEFTBRACKET, SDL_STUB_KEY_UP);
    pc98_poll_input(m);
    pc98_port_read(KEYBOARD_DATA_PORT, 1);

    SDLStub_SetKey(SDLK_KP_PLUS, SDL_STUB_KEY_DOWN);
    pc98_poll_input(m);
    u8 keypad_plus = (u8)pc98_port_read(KEYBOARD_DATA_PORT, 1);
    SDLStub_SetKey(SDLK_KP_PLUS, SDL_STUB_KEY_UP);
    pc98_poll_input(m);
    pc98_port_read(KEYBOARD_DATA_PORT, 1);

    SDLStub_SetKey(SDLK_CAPSLOCK, SDL_STUB_KEY_DOWN);
    pc98_poll_input(m);
    u8 caps_on = (u8)pc98_port_read(KEYBOARD_DATA_PORT, 1);
    SDLStub_SetKey(SDLK_CAPSLOCK, SDL_STUB_KEY_UP);
    pc98_poll_input(m);
    u8 caps_release_status = (u8)pc98_port_read(KEYBOARD_STATUS_PORT, 1);
    SDLStub_SetKey(SDLK_CAPSLOCK, SDL_STUB_KEY_DOWN);
    pc98_poll_input(m);
    u8 caps_off = (u8)pc98_port_read(KEYBOARD_DATA_PORT, 1);
    SDLStub_SetKey(SDLK_CAPSLOCK, SDL_STUB_KEY_UP);

    int failed = bracket != PC98_LEFT_BRACKET ||
        keypad_plus != PC98_KEYPAD_PLUS || caps_on != PC98_CAPS ||
        (caps_release_status & KEYBOARD_RX_READY) ||
        caps_off != (PC98_CAPS | KEY_RELEASE);
    if(failed){
        fprintf(stderr, "host keyboard map is invalid\n");
    }

    pc98_destroy(m);
    free(m);
    return failed;
}

static int test_bios_key_group(void){
    PC98 *m = malloc(sizeof(*m));
    if(!m){
        return 1;
    }
    if(!pc98_init(m, 1)){
        free(m);
        return 1;
    }

    SDLStub_SetKey(SDLK_RETURN, SDL_STUB_KEY_DOWN);
    pc98_poll_input(m);
    m->cpu.regs.eax = (KEY_SENSE << 8) | RETURN_GROUP;
    pc98_interrupt(&m->cpu, KEYBOARD_INT);
    u8 group = (u8)(m->cpu.regs.eax >> 8);

    m->djgpp_mode = 1;
    m->mem[RMCS_ADDR + RMCS_EAX_OFF] = RETURN_GROUP;
    m->mem[RMCS_ADDR + RMCS_EAX_OFF + 1] = KEY_SENSE;
    m->cpu.regs.eax = DPMI_SIMULATE_INT;
    m->cpu.regs.ebx = KEYBOARD_INT;
    m->cpu.regs.edi = RMCS_ADDR;
    pc98_interrupt(&m->cpu, DPMI_INT);
    u8 dpmi_group = m->mem[RMCS_ADDR + RMCS_EAX_OFF + 1];
    SDLStub_SetKey(SDLK_RETURN, SDL_STUB_KEY_UP);

    int failed = group != RETURN_GROUP_BIT || dpmi_group != RETURN_GROUP_BIT;
    if(failed){
        fprintf(stderr, "BIOS Return group is invalid\n");
    }

    pc98_destroy(m);
    free(m);
    return failed;
}

static int test_exec_psp(void){
    static const u8 mz[32] = {
        'M', 'Z', 32, 0, 1, 0, 0, 0,
        2, 0,
    };
    static const char program[] = "TEST.EXE";
    PC98 *m = malloc(sizeof(*m));
    if(!m){
        return 1;
    }
    if(!pc98_init(m, 1)){
        free(m);
        return 1;
    }

    m->resident_top = TEST_RESIDENT_TOP;
    m->gdc_crtv_irq_armed = 1;
    m->gdc_crtv_irq_pending = 1;
    m->pic_irr[0] |= CRT_IRQ_BIT;
    u32 old_ivt = CRT_INT * 4u;
    m->mem[old_ivt] = HANDLER_OFF & 0xffu;
    m->mem[old_ivt + 1] = HANDLER_OFF >> 8;
    m->mem[old_ivt + 2] = OLD_PROGRAM_SEG & 0xffu;
    m->mem[old_ivt + 3] = OLD_PROGRAM_SEG >> 8;
    u32 resident_ivt = FILE_INT * 4u;
    m->mem[resident_ivt] = HANDLER_OFF & 0xffu;
    m->mem[resident_ivt + 1] = HANDLER_OFF >> 8;
    m->mem[resident_ivt + 2] = RESIDENT_HANDLER_SEG & 0xffu;
    m->mem[resident_ivt + 3] = RESIDENT_HANDLER_SEG >> 8;
    if(!pc98_load_program_bytes(m, program, mz, sizeof(mz))){
        pc98_destroy(m);
        free(m);
        return 1;
    }

    u32 psp = (u32)m->psp_seg << 4;
    u16 initial_end = m->mem[psp + 2] | ((u16)m->mem[psp + 3] << 8);
    u16 env_seg = m->mem[psp + PSP_ENV_OFF] |
        ((u16)m->mem[psp + PSP_ENV_OFF + 1] << 8);
    u32 env = (u32)env_seg << 4;
    u32 program_mcb = (u32)(m->psp_seg - 1) << 4;

    m->cpu.regs.eax = DOS_RESIZE_BLOCK << 8;
    m->cpu.regs.ebx = TEST_BLOCK_PARAS;
    m->cpu.regs.es = m->psp_seg;
    pc98_interrupt(&m->cpu, DOS_INT);

    u16 resized_end = m->mem[psp + 2] | ((u16)m->mem[psp + 3] << 8);
    u16 mcb_owner = m->mem[program_mcb + MCB_OWNER_OFF] |
        ((u16)m->mem[program_mcb + MCB_OWNER_OFF + 1] << 8);
    u16 mcb_size = m->mem[program_mcb + MCB_SIZE_OFF] |
        ((u16)m->mem[program_mcb + MCB_SIZE_OFF + 1] << 8);
    int failed = m->psp_seg != TEST_RESIDENT_TOP + TEST_ENV_PARAS + 2 ||
        initial_end != DOS_MEMORY_TOP ||
        resized_end != m->psp_seg + TEST_BLOCK_PARAS ||
        env_seg != TEST_RESIDENT_TOP + 1 || m->mem[env] != 0 || m->mem[env + 1] != 0 ||
        m->mem[env + 2] != 1 || m->mem[env + 3] != 0 ||
        strcmp((char *)m->mem + env + 4, program) ||
        mcb_owner != m->psp_seg || mcb_size != TEST_BLOCK_PARAS ||
        m->gdc_crtv_irq_armed || m->gdc_crtv_irq_pending ||
        (m->pic_irr[0] & CRT_IRQ_BIT) ||
        m->int_vec_seg[CRT_INT] != STUB_SEG ||
        m->mem[old_ivt + 2] != (STUB_SEG & 0xffu) ||
        m->mem[old_ivt + 3] != (STUB_SEG >> 8) ||
        m->int_vec_seg[FILE_INT] != RESIDENT_HANDLER_SEG;
    if(failed){
        fprintf(stderr, "EXEC PSP state is invalid\n");
    }

    pc98_destroy(m);
    free(m);
    return failed;
}

static int test_dos_info(void){
    PC98 *m = malloc(sizeof(*m));
    if(!m){
        return 1;
    }
    if(!pc98_init(m, 1)){
        free(m);
        return 1;
    }

    m->cpu.regs.eax = DOS_GET_VERSION << 8;
    pc98_interrupt(&m->cpu, DOS_INT);
    int version_failed = (u16)m->cpu.regs.eax != DOS_VERSION_620;

    m->cpu.regs.eax = DOS_GET_DBCS << 8;
    pc98_interrupt(&m->cpu, DOS_INT);
    u32 dbcs = ((u32)m->cpu.regs.ds << 4) + (u16)m->cpu.regs.esi;
    int dbcs_failed = m->cpu.halted || dbcs + 4 >= PC98_MEM_SIZE ||
        m->mem[dbcs] != 0x81 || m->mem[dbcs + 1] != 0x9F ||
        m->mem[dbcs + 2] != 0xE0 || m->mem[dbcs + 3] != 0xFC ||
        m->mem[dbcs + 4] != 0;
    m->cpu.halted = false;

    m->cpu.regs.eax = DOS_SET_PSP << 8;
    m->cpu.regs.ebx = TEST_CALLER_SEG;
    pc98_interrupt(&m->cpu, DOS_INT);
    m->cpu.regs.eax = DOS_GET_PSP << 8;
    m->cpu.regs.ebx = 0;
    pc98_interrupt(&m->cpu, DOS_INT);
    int psp_failed = (u16)m->cpu.regs.ebx != TEST_CALLER_SEG;

    m->cpu.regs.eax = DOS_GET_LISTS << 8;
    pc98_interrupt(&m->cpu, DOS_INT);

    u32 ptr = ((u32)m->cpu.regs.es << 4) + (u16)m->cpu.regs.ebx;
    u16 first_mcb = 0;
    if(ptr >= 2 && ptr < PC98_MEM_SIZE){
        first_mcb = m->mem[ptr - 2] |
            ((u16)m->mem[ptr - 1] << 8);
    }
    int failed = version_failed || dbcs_failed || psp_failed ||
        first_mcb != DOS_FIRST_MCB_SEG || m->cpu.halted;
    if(failed){
        fprintf(stderr, "DOS list of lists is missing\n");
    }

    pc98_destroy(m);
    free(m);
    return failed;
}

static int test_create_psp(void){
    PC98 *m = malloc(sizeof(*m));
    if(!m || !pc98_init(m, 1)){
        free(m);
        return 1;
    }

    m->dos_psp = TEST_CALLER_SEG;
    u32 parent = (u32)TEST_CALLER_SEG << 4;
    m->mem[parent + 2] = 0x00;
    m->mem[parent + 3] = 0x90;
    m->mem[parent + 0x80] = 1;
    m->mem[parent + 0x81] = 'X';
    m->cpu.regs.eax = DOS_CREATE_PSP << 8;
    m->cpu.regs.edx = TEST_NEW_PSP;

    pc98_interrupt(&m->cpu, DOS_INT);

    u32 child = (u32)TEST_NEW_PSP << 4;
    u16 child_parent = m->mem[child + 0x16] |
        ((u16)m->mem[child + 0x17] << 8);
    int failed = m->cpu.halted || m->mem[child] != 0xcd ||
        m->mem[child + 1] != 0x20 || child_parent != TEST_CALLER_SEG ||
        m->mem[child + 0x80] != 1 || m->mem[child + 0x81] != 'X' ||
        (u8)m->cpu.regs.eax != 0xf0;
    if(failed){
        fprintf(stderr, "DOS create PSP failed\n");
    }

    pc98_destroy(m);
    free(m);
    return failed;
}

static int test_guest_int(void){
    PC98 *m = malloc(sizeof(*m));
    if(!m){
        return 1;
    }
    if(!pc98_init(m, 1)){
        free(m);
        return 1;
    }

    u32 ivt = KAO_INT * 4u;
    m->mem[ivt] = TEST_HANDLER_OFF & 0xffu;
    m->mem[ivt + 1] = TEST_HANDLER_OFF >> 8;
    m->mem[ivt + 2] = TEST_HANDLER_SEG & 0xffu;
    m->mem[ivt + 3] = TEST_HANDLER_SEG >> 8;
    m->cpu.regs.cs = TEST_CALLER_SEG;
    m->cpu.regs.eip = TEST_CALLER_SEG << 4;
    m->dos_depth = 1;

    pc98_interrupt(&m->cpu, KAO_INT);

    u32 expected_eip = ((u32)TEST_HANDLER_SEG << 4) + TEST_HANDLER_OFF;
    int failed = m->cpu.regs.cs != TEST_HANDLER_SEG ||
        m->cpu.regs.eip != expected_eip;
    if(failed){
        fprintf(stderr, "DOS child INT 83 did not enter its guest handler\n");
    }

    pc98_destroy(m);
    free(m);
    return failed;
}

static int test_extmem_copy(void){
    PC98 *m = malloc(sizeof(*m));
    if(!m || !pc98_init(m, 1)){
        free(m);
        return 1;
    }

    static const u8 expected[] = { 0x12, 0x34, 0x56, 0x78 };
    memcpy(m->mem + EXTMEM_SRC, expected, sizeof(expected));
    m->mem[EXTMEM_DESC + 0x12] = EXTMEM_SRC & 0xffu;
    m->mem[EXTMEM_DESC + 0x13] = (EXTMEM_SRC >> 8) & 0xffu;
    m->mem[EXTMEM_DESC + 0x14] = (EXTMEM_SRC >> 16) & 0xffu;
    m->mem[EXTMEM_DESC + 0x17] = EXTMEM_SRC >> 24;
    m->mem[EXTMEM_DESC + 0x1a] = EXTMEM_DST & 0xffu;
    m->mem[EXTMEM_DESC + 0x1b] = (EXTMEM_DST >> 8) & 0xffu;
    m->mem[EXTMEM_DESC + 0x1c] = (EXTMEM_DST >> 16) & 0xffu;
    m->mem[EXTMEM_DESC + 0x1f] = EXTMEM_DST >> 24;
    m->cpu.regs.eax = EXTMEM_COPY << 8;
    m->cpu.regs.ebx = EXTMEM_DESC;
    m->cpu.regs.ecx = sizeof(expected);
    m->cpu.regs.eflags |= EFLAGS_CF;

    pc98_interrupt(&m->cpu, EXTMEM_INT);

    int failed = m->cpu.halted || (m->cpu.regs.eflags & EFLAGS_CF) ||
        memcmp(m->mem + EXTMEM_DST, expected, sizeof(expected));
    if(failed){
        fprintf(stderr, "INT 1Fh extended-memory copy failed\n");
    }

    pc98_destroy(m);
    free(m);
    return failed;
}

static int test_pram_upper_half(void){
    static const u8 expected[GDC_PRAM_COUNT] = {
        0x34, 0x12, 0x80, 0x0C,
    };
    PC98 *m = malloc(sizeof(*m));
    if(!m){
        return 1;
    }
    if(!pc98_init(m, 1)){
        free(m);
        return 1;
    }

    pc98_port_write(GDC_COMMAND_PORT, GDC_PRAM_LOAD_12, 1);
    for(unsigned i = 0; i < GDC_PRAM_COUNT; i++){
        pc98_port_write(GDC_PARAM_PORT, expected[i], 1);
    }

    int failed = 0;
    for(unsigned i = 0; i < GDC_PRAM_COUNT; i++){
        unsigned index = GDC_PRAM_START + i;
        unsigned pattern_index = index - 8u;
        if(m->gdc_param_ram[index] == expected[i] &&
           m->gdc_tx[pattern_index] == expected[i]){
            continue;
        }

        fprintf(stderr, "PRAM/pattern[%u]: expected %02x, got %02x/%02x\n",
                index, expected[i], m->gdc_param_ram[index],
                m->gdc_tx[pattern_index]);
        failed = 1;
    }

    pc98_destroy(m);
    free(m);
    return failed;
}

/* Turbo C's PC-98 delay() counts lines by polling the master GDC's HBLANK
   flag: it must pulse once per raster. */
static int test_hblank_pulses(void){
    PC98 *m = malloc(sizeof(*m));
    if(!m){
        return 1;
    }
    if(!pc98_init(m, 1)){
        free(m);
        return 1;
    }

    u64 start = m->gdc_frame_start_cycle;
    u32 span = m->gdc_frame_cycles;
    unsigned pulses = 0;
    u8 last = GDC_HBLANK;
    for(u32 c = 0; c < span; c++){
        m->cpu.cycle_count = start + c;
        u8 now = (u8)pc98_port_read(GDC_STATUS_PORT, 1) & GDC_HBLANK;
        if(now && !last){
            pulses++;
        }
        last = now;
    }

    int failed = pulses < DISPLAY_LINES;
    if(failed){
        fprintf(stderr, "HBLANK: %u pulses in a frame of %u cycles\n", pulses, span);
    }
    pc98_destroy(m);
    free(m);
    return failed;
}

/* A guest that counts IRQ 0 ticks with the PIT at 100 Hz (pit.asm):
   channel 0 mode 3, count 6000h of the 2.4576 MHz clock, idling in HLT. */
static const u8 pit_program[] = {
    0xfa, 0x31, 0xc0, 0x8e, 0xc0, 0x26, 0xc7, 0x06, 0x20, 0x00, 0x27, 0x01,
    0x26, 0x8c, 0x0e, 0x22, 0x00, 0xb0, 0x36, 0xe6, 0x77, 0xb0, 0x00, 0xe6,
    0x71, 0xb0, 0x60, 0xe6, 0x71, 0xe4, 0x02, 0x24, 0xfe, 0xe6, 0x02, 0xfb,
    0xf4, 0xeb, 0xfd, 0x2e, 0xff, 0x06, 0x33, 0x01, 0x50, 0xb0, 0x20, 0xe6,
    0x00, 0x58, 0xcf, 0x00, 0x00,
};

static int test_pit_irq(void){
    PC98 *m = malloc(sizeof(*m));
    if(!m || !pc98_init(m, 1)){
        free(m);
        return 1;
    }
    if(!pc98_load_program_bytes(m, "PIT.COM", pit_program, sizeof(pit_program))){
        pc98_destroy(m);
        free(m);
        return 1;
    }

    for(unsigned f = 0; f < PIT_TEST_FRAMES; f++){
        pc98_run_frame(m, PIT_TEST_FRAME_CYCLES);
    }
    u32 count_at = ((u32)m->load_seg << 4) + PIT_COUNT_OFF;
    unsigned ticks = m->mem[count_at] | ((unsigned)m->mem[count_at + 1] << 8);

    int failed = ticks < PIT_TICKS_MIN || ticks > PIT_TICKS_MAX;
    if(failed){
        fprintf(stderr, "PIT: %u IRQ 0 ticks in one second, expected 100\n", ticks);
    }
    pc98_destroy(m);
    free(m);
    return failed;
}

/* A TSR installer runs to completion inside EXEC, yet PMD's waittest
   counts IRQ 0 ticks across a busy loop and spins forever on none.
   CHILD.COM (child_pit.asm) does the same and stores its count at
   9000:0000; the parent only EXECs it. */
static const u8 child_pit_program[] = {
    0xfa, 0x31, 0xc0, 0x8e, 0xc0, 0x26, 0xc7, 0x06, 0x20, 0x00, 0x3f, 0x01,
    0x26, 0x8c, 0x0e, 0x22, 0x00, 0xb0, 0x36, 0xe6, 0x77, 0xb0, 0x00, 0xe6,
    0x71, 0xb0, 0x10, 0xe6, 0x71, 0xe4, 0x02, 0x24, 0xfe, 0xe6, 0x02, 0xfb,
    0xba, 0x14, 0x00, 0xe2, 0xfe, 0x4a, 0x75, 0xfb, 0xfa, 0xb8, 0x00, 0x90,
    0x8e, 0xc0, 0x2e, 0xa1, 0x4b, 0x01, 0x26, 0xa3, 0x00, 0x00, 0xb8, 0x00,
    0x4c, 0xcd, 0x21, 0x2e, 0xff, 0x06, 0x4b, 0x01, 0x50, 0xb0, 0x20, 0xe6,
    0x00, 0x58, 0xcf, 0x00, 0x00,
};

static const u8 exec_child_program[] = {
    0x8c, 0xc8, 0x8e, 0xd8, 0x8e, 0xc0, 0x8c, 0x0e, 0x27, 0x01, 0xba, 0x17,
    0x01, 0xbb, 0x23, 0x01, 0xb8, 0x00, 0x4b, 0xcd, 0x21, 0xeb, 0xfe, 0x43,
    0x48, 0x49, 0x4c, 0x44, 0x2e, 0x43, 0x4f, 0x4d, 0x00, 0x00, 0x0d, 0x00,
    0x00, 0x21, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00,
};

static int test_child_pit_irq(void){
    PC98 *m = malloc(sizeof(*m));
    if(!m || !pc98_init(m, 1)){
        free(m);
        return 1;
    }

    m->hdi_mounted = 1;
    int ready = add_disk_file(&m->hdi, "CHILD.COM", child_pit_program,
                              sizeof(child_pit_program)) &&
        pc98_load_program_bytes(m, "PARENT.COM", exec_child_program,
                                sizeof(exec_child_program));
    for(unsigned f = 0; ready && f < CHILD_TEST_FRAMES; f++){
        pc98_run_frame(m, PIT_TEST_FRAME_CYCLES);
    }

    u32 at = (u32)CHILD_TICKS_SEG << 4;
    unsigned ticks = m->mem[at] | ((unsigned)m->mem[at + 1] << 8);
    int failed = !ready || ticks == 0;
    if(failed){
        fprintf(stderr, "DOS child saw %u IRQ 0 ticks\n", ticks);
    }
    hdi_unmount(&m->hdi);
    pc98_destroy(m);
    free(m);
    return failed;
}

/* INT 18h AH=42h, CH bits 7-6: 10 the lower 200 lines, 01 the upper
   (SAD 200 * 40 words), 11 all 400.  A half repeats each VRAM line on two
   rasters (LR 2) and sets the 200-line flip-flop; CH bit 4 is the page. */
static int test_graphics_area(void){
    enum { CRT_INT = 0x18, AREA = 0x42, LOWER = 0x80, UPPER = 0x40, ALL = 0xC0,
           PAGE1 = 0x10, UPPER_SAD = 200 * 40, LINE200 = 0x10 };
    PC98 *m = malloc(sizeof(*m));
    if(!m || !pc98_init(m, 1)){
        free(m);
        return 1;
    }

    m->cpu.regs.eax = AREA << 8;
    m->cpu.regs.ecx = (LOWER | PAGE1) << 8;
    pc98_interrupt(&m->cpu, CRT_INT);
    unsigned lower_sad = m->gdc_param_ram[0] | (m->gdc_param_ram[1] << 8);
    int lower_ok = m->gdc_row_height == 2 && (m->gdc_mode1 & LINE200) &&
        lower_sad == 0 && m->display_page == 1;

    m->cpu.regs.ecx = UPPER << 8;
    pc98_interrupt(&m->cpu, CRT_INT);
    unsigned upper_sad = m->gdc_param_ram[0] | (m->gdc_param_ram[1] << 8);
    int upper_ok = m->gdc_row_height == 2 && upper_sad == UPPER_SAD && m->display_page == 0;

    m->cpu.regs.ecx = ALL << 8;
    pc98_interrupt(&m->cpu, CRT_INT);
    int all_ok = m->gdc_row_height == 1 && !(m->gdc_mode1 & LINE200) &&
        (m->gdc_param_ram[0] | m->gdc_param_ram[1]) == 0;

    int failed = !lower_ok || !upper_ok || !all_ok;
    if(failed){
        fprintf(stderr, "INT 18h AH=42h area: lower %d upper %d all %d\n", lower_ok, upper_ok, all_ok);
    }

    pc98_destroy(m);
    free(m);
    return failed;
}

/* INT 18h AH=16h fills text VRAM: DL every code, DH every attribute, up
   to the memory switches at A3FE2h.  DH=0 hides the whole text layer. */
static int test_text_fill(void){
    enum { CRT_INT = 0x18, TEXT_FILL = 0x16, CODE = 0xA0000, ATTR = 0xA2000,
           ATTR_END = 0xA3FE0, SWITCH = 0xA3FE2, FILL_CHAR = 0x20, FILL_ATTR = 0x00 };
    PC98 *m = malloc(sizeof(*m));
    if(!m || !pc98_init(m, 1)){
        free(m);
        return 1;
    }

    m->mem[CODE + 2] = 'A';
    m->mem[ATTR + 2] = 0xE1;
    m->mem[ATTR_END - 2] = 0xE1;
    m->mem[SWITCH] = 0x5A;
    m->cpu.regs.eax = TEXT_FILL << 8;
    m->cpu.regs.edx = FILL_ATTR << 8 | FILL_CHAR;
    pc98_interrupt(&m->cpu, CRT_INT);

    int failed = m->mem[CODE + 2] != FILL_CHAR || m->mem[ATTR + 2] != FILL_ATTR ||
        m->mem[ATTR_END - 2] != FILL_ATTR || m->mem[SWITCH] != 0x5A;
    if(failed){
        fprintf(stderr, "INT 18h AH=16h did not fill text VRAM\n");
    }

    pc98_destroy(m);
    free(m);
    return failed;
}

/* INT 1Ch AH=00h reads the calendar: BCD year, month << 4 | weekday,
   day, hour, minute, second.  Fixed, as DOS AH=2Ah, so runs repeat. */
static int test_calendar_read(void){
    static const u8 expected[] = { 0x25, 0x55, 0x30, 0x12, 0x00, 0x00 };
    enum { CALENDAR_INT = 0x1C, BUF_SEG = 0x0200, BUF_OFF = 0x0010 };
    PC98 *m = malloc(sizeof(*m));
    if(!m || !pc98_init(m, 1)){
        free(m);
        return 1;
    }

    m->cpu.regs.eax = 0;
    m->cpu.regs.es = BUF_SEG;
    m->cpu.regs.ebx = BUF_OFF;
    BOOL handled = pc98_interrupt(&m->cpu, CALENDAR_INT);

    int failed = !handled || memcmp(m->mem + ((u32)BUF_SEG << 4) + BUF_OFF, expected, sizeof(expected));
    if(failed){
        fprintf(stderr, "INT 1Ch AH=00h did not read the calendar\n");
    }

    pc98_destroy(m);
    free(m);
    return failed;
}

/* EXEC returns to the caller: CHILD.COM exits with code 7, PARENT.COM
   resumes after its INT 21h and reads the code back with AH=4Dh. */
enum { RESUME_RESULT_OFF = 0x0138, RESUME_CHILD_CODE = 7 };

static const u8 resume_parent_program[] = {
    0x8C, 0xC8, 0x8E, 0xD8, 0x8E, 0xC0,     /* ds = es = cs */
    0x8C, 0x0E, 0x2C, 0x01,                 /* mov [params+4],cs */
    0xBA, 0x1E, 0x01,                       /* mov dx,name */
    0xBB, 0x28, 0x01,                       /* mov bx,params */
    0xB8, 0x00, 0x4B, 0xCD, 0x21,           /* EXEC */
    0xB4, 0x4D, 0xCD, 0x21,                 /* child's exit code */
    0xA3, 0x38, 0x01,                       /* mov [result],ax */
    0xEB, 0xFE,
    'C', 'H', 'I', 'L', 'D', '.', 'C', 'O', 'M', 0,
    0x00, 0x00, 0x36, 0x01, 0x00, 0x00,     /* env, tail */
    0, 0, 0, 0, 0, 0, 0, 0,                 /* FCBs */
    0x00, 0x0D,                             /* empty tail */
    0xFF, 0xFF,                             /* result */
};

static const u8 resume_child_program[] = {
    0xB8, RESUME_CHILD_CODE, 0x4C, 0xCD, 0x21,
};

static int test_exec_resume(void){
    PC98 *m = malloc(sizeof(*m));
    if(!m || !pc98_init(m, 1)){
        free(m);
        return 1;
    }

    m->hdi_mounted = 1;
    int ready = add_disk_file(&m->hdi, "CHILD.COM", resume_child_program,
                              sizeof(resume_child_program)) &&
        pc98_load_program_bytes(m, "PARENT.COM", resume_parent_program,
                                sizeof(resume_parent_program));
    u16 parent = m->load_seg;
    for(unsigned f = 0; ready && f < CHILD_TEST_FRAMES; f++){
        pc98_run_frame(m, PIT_TEST_FRAME_CYCLES);
    }

    u32 at = ((u32)parent << 4) + RESUME_RESULT_OFF;
    unsigned result = m->mem[at] | ((unsigned)m->mem[at + 1] << 8);
    int failed = !ready || result != RESUME_CHILD_CODE || m->dos_depth != 0;
    if(failed){
        fprintf(stderr, "EXEC did not resume the parent: AH=4Dh gave %04X\n", result);
    }
    hdi_unmount(&m->hdi);
    pc98_destroy(m);
    free(m);
    return failed;
}

/* The 86 board reports its interrupt jumper in SSG port A, bits 6-7.
   It must name INT5, the line the board's IRQ is raised on. */
static int test_fm_int_jumper(void){
    PC98 *m = malloc(sizeof(*m));
    if(!m || !pc98_init(m, 1)){
        free(m);
        return 1;
    }
    pc98_port_write(OPNA_ADDR_PORT, SSG_PORT_A, 1);
    u8 v = (u8)pc98_port_read(OPNA_DATA_PORT, 1);
    int failed = (v & FM_JUMPER_MASK) != FM_JUMPER_INT5;
    if(failed){
        fprintf(stderr, "FM board reports interrupt jumper %02X\n", v & FM_JUMPER_MASK);
    }
    pc98_destroy(m);
    free(m);
    return failed;
}

/* PMD86 looks for the board's ID at A460h before it drives the OPNA. */
static int test_pcm86_board_id(void){
    PC98 *m = malloc(sizeof(*m));
    if(!m || !pc98_init(m, 1)){
        free(m);
        return 1;
    }
    u8 id = (u8)pc98_port_read(PCM86_ID_PORT, 1);
    int failed = (id & BOARD_ID_MASK) != BOARD_ID_86 || !(id & OPNA_EXTEND);
    if(failed){
        fprintf(stderr, "A460h reads %02X, not an 86 board in OPNA mode\n", id);
    }

    /* PMD86 turns OPNA mode off and expects bank 1 to vanish: that is how
       it tells 188h from 288h. */
    pc98_port_write(PCM86_ID_PORT, BOARD_ID_86, 1);
    u8 masked = (u8)pc98_port_read(OPNA_BANK1_STATUS, 1);
    pc98_port_write(PCM86_ID_PORT, BOARD_ID_86 | OPNA_EXTEND, 1);
    u8 unmasked = (u8)pc98_port_read(OPNA_BANK1_STATUS, 1);
    if(masked != 0xFF || unmasked == 0xFF){
        fprintf(stderr, "OPNA bank 1 reads %02X masked, %02X unmasked\n",
                masked, unmasked);
        failed = 1;
    }
    pc98_destroy(m);
    free(m);
    return failed;
}

/* FM and PCM meet in the 86 board's analog mixer, which does not clip.
   Two full FM carriers plus half-scale PCM must reach the output whole:
   below the 16-bit rails, and above what a 16-bit FM pre-clamp leaves. */
enum {
    PCM86_FIFO_PORT = 0xA468,
    PCM86_DAC_PORT = 0xA46A,
    PCM86_DATA_PORT = 0xA46C,
    PCM86_PLAY_44K = 0x80,
    PCM86_8BIT_STEREO = 0x70,
    PCM_HALF_SCALE = 0x40,          /* +16384 once widened to 16 bits */
    MIX_TEST_FRAMES = 2048,
    MIX_DRAIN_CYCLES = 800000,      /* > 2048 samples at 44.1 kHz, 16 MHz */
    FM_CLAMP_PLUS_PCM = 24576,      /* (32767 + 16384) / 2 */
    S16_MAX = 32767,
};

static void fm_write(u8 reg, u8 value){
    pc98_port_write(OPNA_ADDR_PORT, reg, 1);
    pc98_port_write(OPNA_DATA_PORT, value, 1);
}

static int test_board_mix_headroom(void){
    PC98 *m = malloc(sizeof(*m));
    if(!m || !pc98_init(m, 1)){
        free(m);
        return 1;
    }
    m->sound_enabled = 1;

    /* Channel 1, algorithm 7: slots 1 and 2 at TL 0, slots 3 and 4 off. */
    fm_write(0xB0, 0x07);
    fm_write(0xB4, 0xC0);
    for(unsigned s = 0; s < 4; s++){
        fm_write((u8)(0x30 + s * 4), 0x01);
        fm_write((u8)(0x40 + s * 4), s < 2 ? 0x00 : 0x7F);
        fm_write((u8)(0x50 + s * 4), 0x1F);
        fm_write((u8)(0x60 + s * 4), 0x00);
        fm_write((u8)(0x70 + s * 4), 0x00);
        fm_write((u8)(0x80 + s * 4), 0x00);
    }
    fm_write(0xA4, 0x22);
    fm_write(0xA0, 0x69);
    fm_write(0x28, 0xF0);

    /* Constant half-scale PCM, drained into the DAC queue. */
    pc98_port_write(PCM86_DAC_PORT, PCM86_8BIT_STEREO, 1);
    for(unsigned i = 0; i < MIX_TEST_FRAMES * 2; i++){
        pc98_port_write(PCM86_DATA_PORT, PCM_HALF_SCALE, 1);
    }
    pc98_port_write(PCM86_FIFO_PORT, PCM86_PLAY_44K, 1);
    m->cpu.cycle_count += MIX_DRAIN_CYCLES;
    pc98_port_read(PCM86_FIFO_PORT, 1);

    s16 *out = calloc(MIX_TEST_FRAMES * 2, sizeof(s16));
    pc98_render_audio(m, out, MIX_TEST_FRAMES);
    int peak = 0;
    for(unsigned i = 0; out && i < MIX_TEST_FRAMES * 2; i++){
        peak = abs(out[i]) > peak ? abs(out[i]) : peak;
    }

    int failed = peak >= S16_MAX || peak <= FM_CLAMP_PLUS_PCM;
    if(failed){
        fprintf(stderr, "FM+PCM mix peak %d, want %d..%d\n",
                peak, FM_CLAMP_PLUS_PCM + 1, S16_MAX - 1);
    }
    free(out);
    pc98_destroy(m);
    free(m);
    return failed;
}


/* PMD and other drivers write the OPNA mid-frame on timer IRQs.  A key-on
   halfway through a frame must sound from the middle of that frame's
   audio, not from its start: otherwise every note snaps to the 56 Hz
   video grid and rhythms jitter by up to 17.7 ms. */
enum {
    TIMING_PAIRS = 800,             /* audio pairs per video frame */
    TIMING_FRAME_CYCLES = 280000,   /* CPU cycles per video frame */
    TIMING_SILENT = 16,             /* |sample| at most this is silence */
    TIMING_SLACK = 8,               /* pairs of tolerance at the key-on */
};

static int test_opna_midframe_keyon(void){
    PC98 *m = malloc(sizeof(*m));
    if(!m || !pc98_init(m, 1)){
        free(m);
        return 1;
    }
    m->sound_enabled = 1;
    s16 *out = calloc(TIMING_PAIRS * 2, sizeof(s16));
    pc98_render_audio(m, out, TIMING_PAIRS);

    /* Channel 1, algorithm 7, all slots audible, key off. */
    m->gdc_frame_start_cycle = m->cpu.cycle_count;
    m->gdc_frame_cycles = TIMING_FRAME_CYCLES;
    fm_write(0xB0, 0x07);
    fm_write(0xB4, 0xC0);
    for(unsigned s = 0; s < 4; s++){
        fm_write((u8)(0x30 + s * 4), 0x01);
        fm_write((u8)(0x40 + s * 4), 0x00);
        fm_write((u8)(0x50 + s * 4), 0x1F);
        fm_write((u8)(0x60 + s * 4), 0x00);
        fm_write((u8)(0x70 + s * 4), 0x00);
        fm_write((u8)(0x80 + s * 4), 0x00);
    }
    fm_write(0xA4, 0x22);
    fm_write(0xA0, 0x69);

    /* Key on at the middle of the frame, render the frame at its end. */
    m->cpu.cycle_count += TIMING_FRAME_CYCLES / 2;
    fm_write(0x28, 0xF0);
    m->cpu.cycle_count += TIMING_FRAME_CYCLES / 2;
    pc98_render_audio(m, out, TIMING_PAIRS);

    unsigned first = TIMING_PAIRS;
    for(unsigned i = 0; out && i < TIMING_PAIRS; i++){
        if(abs(out[i * 2]) > TIMING_SILENT){
            first = i;
            break;
        }
    }

    unsigned want = TIMING_PAIRS / 2;
    int failed = first + TIMING_SLACK < want || first > want + TIMING_SLACK;
    if(failed){
        fprintf(stderr, "mid-frame key-on sounds at pair %u, want %u\n", first, want);
    }
    free(out);
    pc98_destroy(m);
    free(m);
    return failed;
}

/* CHDIR to a missing directory fails with "path not found" and keeps the
   current one: a batch file may try "CD \\GAME" from inside another folder. */
static int test_dos_chdir(void){
    enum { DOS_CHDIR = 0x3B, PATH_NOT_FOUND = 3 };
    static const struct { const char *path; int found; const char *cwd; } steps[] = {
        { "\\NS", 1, "\\NS" },
        { "\\MELODY\\NS", 0, "\\NS" },
        { "SUB", 1, "\\NS\\SUB" },
        { "..", 1, "\\NS" },
        { "\\NS\\GAME.COM", 0, "\\NS" },
        { "\\", 1, "\\" },
    };
    static const u8 data[] = { 0xCD, 0x20 };
    PC98 *m = malloc(sizeof(*m));
    if(!m || !pc98_init(m, 1)){
        free(m);
        return 1;
    }

    m->hdi_mounted = 1;
    int failed = !add_disk_file(&m->hdi, "NS\\GAME.COM", data, sizeof(data)) ||
        !add_disk_file(&m->hdi, "NS\\SUB\\DATA.BIN", data, sizeof(data));
    for(unsigned i = 0; !failed && i < sizeof(steps) / sizeof(steps[0]); i++){
        strcpy((char *)m->mem + ((u32)TEST_CALLER_SEG << 4), steps[i].path);
        m->cpu.regs.ds = TEST_CALLER_SEG;
        m->cpu.regs.edx = 0;
        m->cpu.regs.eax = DOS_CHDIR << 8;
        pc98_interrupt(&m->cpu, DOS_INT);

        int found = !(m->cpu.regs.eflags & 1u);
        int code_ok = found || (m->cpu.regs.eax & 0xFFFFu) == PATH_NOT_FOUND;
        failed = found != steps[i].found || !code_ok || strcmp(m->cwd, steps[i].cwd) != 0;
        if(failed){
            fprintf(stderr, "CHDIR %s: found=%d cwd=%s\n", steps[i].path, found, m->cwd);
        }
    }

    hdi_unmount(&m->hdi);
    pc98_destroy(m);
    free(m);
    return failed;
}

/* AH=59h explains the last failure, as COMMAND.COM asks after a failed CD.
   AH=5Dh (network print control) is refused without halting the guest. */
static int test_dos_extended_error(void){
    enum { DOS_CHDIR = 0x3B, DOS_EXT_ERROR = 0x59, DOS_NET_CONTROL = 0x5D, PATH_NOT_FOUND = 3 };
    PC98 *m = malloc(sizeof(*m));
    if(!m || !pc98_init(m, 1)){
        free(m);
        return 1;
    }

    m->hdi_mounted = 1;
    strcpy((char *)m->mem + ((u32)TEST_CALLER_SEG << 4), "\\NONE");
    m->cpu.regs.ds = TEST_CALLER_SEG;
    m->cpu.regs.edx = 0;
    m->cpu.regs.eax = DOS_CHDIR << 8;
    pc98_interrupt(&m->cpu, DOS_INT);
    m->cpu.regs.eax = DOS_EXT_ERROR << 8;
    pc98_interrupt(&m->cpu, DOS_INT);
    int failed = m->cpu.halted || (m->cpu.regs.eax & 0xFFFFu) != PATH_NOT_FOUND;

    m->cpu.regs.eax = DOS_NET_CONTROL << 8 | 9;
    pc98_interrupt(&m->cpu, DOS_INT);
    failed |= m->cpu.halted || !(m->cpu.regs.eflags & 1u);
    if(failed){
        fprintf(stderr, "INT 21h AH=59h/5Dh failed\n");
    }

    pc98_destroy(m);
    free(m);
    return failed;
}

/* A program that shrinks its own block after allocating another one gives
   the paragraphs back.  COMMAND.COM keeps 13Ch this way and games then
   find their 600 KB. */
static int test_dos_shrink_after_alloc(void){
    enum { DOS_ALLOC = 0x48, BIG = 0x0D7D, SMALL = 0x013C, ENV = 0x000C, ALL = 0xFFFF };
    static const u8 program[] = { 0xEB, 0xFE };
    PC98 *m = malloc(sizeof(*m));
    if(!m || !pc98_init(m, 1) ||
       !pc98_load_program_bytes(m, "SHELL.COM", program, sizeof(program))){
        free(m);
        return 1;
    }

    static const u16 calls[][2] = { { DOS_RESIZE_BLOCK, BIG }, { DOS_ALLOC, ENV },
                                    { DOS_RESIZE_BLOCK, SMALL }, { DOS_ALLOC, ENV } };
    for(unsigned i = 0; i < sizeof(calls) / sizeof(calls[0]); i++){
        m->cpu.regs.es = m->psp_seg;
        m->cpu.regs.eax = (u32)calls[i][0] << 8;
        m->cpu.regs.ebx = calls[i][1];
        pc98_interrupt(&m->cpu, DOS_INT);
    }
    int failed = (m->cpu.regs.eax & 0xFFFFu) != m->psp_seg + SMALL + 1u;
    if(failed){
        fprintf(stderr, "shrinking the program block freed nothing\n");
    }

    pc98_destroy(m);
    free(m);
    return failed;
}

/* The DOS console draws a Shift-JIS pair as one two-cell kanji, stored in
   text VRAM as (JIS high - 20h, JIS low) in both cells.  Half-width kana
   stay single-cell, and a kanji never straddles the right margin. */
static int test_console_sjis(void){
    enum { CODE = 0xA0000, ROW = 160, LAST_COL = 79 };
    /* "A", SJIS 8Ch BEh (JIS 3840h), kana B1h, "B" */
    static const u8 text[] = { 'A', 0x8C, 0xBE, 0xB1, 'B' };
    static const u8 expected[] = { 'A', 0x00, 0x18, 0x40, 0x18, 0x40, 0xB1, 0x00, 'B', 0x00 };
    PC98 *m = malloc(sizeof(*m));
    if(!m || !pc98_init(m, 1)){
        free(m);
        return 1;
    }

    for(unsigned i = 0; i < sizeof(text); i++){
        pc98_text_putc(m, text[i]);
    }
    int failed = memcmp(m->mem + CODE, expected, sizeof(expected)) != 0;

    m->cursor_x = LAST_COL;
    pc98_text_putc(m, 0x8C);
    pc98_text_putc(m, 0xBE);
    failed |= memcmp(m->mem + CODE + ROW, expected + 2, 4) != 0;
    if(failed){
        fprintf(stderr, "console did not draw Shift-JIS as kanji\n");
    }

    pc98_destroy(m);
    free(m);
    return failed;
}

/* IRQ 2 (vertical sync) stays pending while port 02h masks it. */
static int test_vsync_irq_mask(void){
    enum { VSYNC_VECTOR = 0x0A, IRQ2 = 0x04, IF_FLAG = 0x200, HANDLER = 0x0200, FRAMES = 2,
           PIC_DATA_PORT = 0x02, VSYNC_ARM_PORT = 0x64, FRAME_BUDGET = 1000 };
    /* handler: INC WORD [CS:0300h]; IRET */
    static const u8 handler[] = { 0x2E, 0xFF, 0x06, 0x00, 0x03, 0xCF };
    static const u8 idle[] = { 0xEB, 0xFE };
    PC98 *m = malloc(sizeof(*m));
    if(!m || !pc98_init(m, 1)){
        free(m);
        return 1;
    }

    u32 base = (u32)TEST_CALLER_SEG << 4;
    memcpy(m->mem + base, idle, sizeof(idle));
    memcpy(m->mem + base + HANDLER, handler, sizeof(handler));
    m->mem[VSYNC_VECTOR * 4u] = HANDLER & 0xffu;
    m->mem[VSYNC_VECTOR * 4u + 1u] = HANDLER >> 8;
    m->mem[VSYNC_VECTOR * 4u + 2u] = TEST_CALLER_SEG & 0xffu;
    m->mem[VSYNC_VECTOR * 4u + 3u] = TEST_CALLER_SEG >> 8;
    m->cpu.regs.cs = TEST_CALLER_SEG;
    m->cpu.regs.eip = base;
    m->cpu.regs.ss = TEST_CALLER_SEG;
    m->cpu.regs.esp = 0x1000;
    m->cpu.regs.eflags |= IF_FLAG;
    m->cpu.halted = false;
    m->running = 1;

    pc98_port_write(PIC_DATA_PORT, IRQ2, 1);
    pc98_port_write(VSYNC_ARM_PORT, 0, 1);
    for(int i = 0; i < FRAMES; i++) pc98_run_frame(m, FRAME_BUDGET);
    unsigned masked = m->mem[base + 0x300];
    pc98_port_write(PIC_DATA_PORT, 0, 1);
    pc98_run_frame(m, FRAME_BUDGET);
    unsigned unmasked = m->mem[base + 0x300];

    pc98_destroy(m);
    free(m);
    if(masked == 0 && unmasked == 1) return 0;

    fprintf(stderr, "vsync IRQ: %u while masked, %u after\n", masked, unmasked);
    return 1;
}

/* A driver claims extended memory by clearing the BIOS size byte at 0:0401h.
   Starting the next program must not give it back. */
static int test_extmem_claim(void){
    enum { BIOS_EXTMEM_SIZE = 0x0401 };
    PC98 *m = malloc(sizeof(*m));
    if(!m || !pc98_init(m, 1)){
        free(m);
        return 1;
    }

    m->hdi_mounted = 1;
    int ready = add_disk_file(&m->hdi, "CHILD.COM", child_pit_program,
                              sizeof(child_pit_program)) &&
        pc98_load_program_bytes(m, "PARENT.COM", exec_child_program,
                                sizeof(exec_child_program));
    unsigned before = m->mem[BIOS_EXTMEM_SIZE];
    m->mem[BIOS_EXTMEM_SIZE] = 0;
    for(unsigned f = 0; ready && f < CHILD_TEST_FRAMES; f++){
        pc98_run_frame(m, PIT_TEST_FRAME_CYCLES);
    }
    unsigned after = m->mem[BIOS_EXTMEM_SIZE];

    hdi_unmount(&m->hdi);
    pc98_destroy(m);
    free(m);
    if(ready && before && !after) return 0;

    fprintf(stderr, "extended memory: %u units, %u once claimed\n", before, after);
    return 1;
}

/* A sound handler that chains to the BIOS default gets its EOI there
   (USMD): two IRQ 12 in a row must both reach it. */
static int test_slave_irq_chain(void){
    enum { FM_VECTOR = 0x14, IF_FLAG = 0x200, HANDLER = 0x0200, COUNT = 0x0300, OLD = 0x0310, FRAMES = 4,
           ADDR_PORT = 0x188, DATA_PORT = 0x18A, REG_TIMER_B = 0x26, REG_CTRL = 0x27, CTRL_B = 0x2A,
           FRAME_BUDGET = 100000, TICKS_MIN = 2 };
    /* INC WORD [CS:0300h]; PUSH AX; PUSH DX; MOV DX,188h; MOV AL,27h; OUT DX,AL; MOV DX,18Ah; MOV AL,2Ah;
       OUT DX,AL; POP DX; POP AX; PUSHF; CALL FAR [CS:0310h]; IRET */
    static const u8 handler[] = { 0x2E, 0xFF, 0x06, 0x00, 0x03, 0x50, 0x52, 0xBA, 0x88, 0x01, 0xB0, 0x27, 0xEE,
                                  0xBA, 0x8A, 0x01, 0xB0, 0x2A, 0xEE, 0x5A, 0x58, 0x9C,
                                  0x2E, 0xFF, 0x1E, 0x10, 0x03, 0xCF };
    static const u8 idle[] = { 0xEB, 0xFE };
    PC98 *m = malloc(sizeof(*m));
    if(!m || !pc98_init(m, 1)){
        free(m);
        return 1;
    }

    u32 base = (u32)TEST_CALLER_SEG << 4;
    memcpy(m->mem + base, idle, sizeof(idle));
    memcpy(m->mem + base + HANDLER, handler, sizeof(handler));
    memcpy(m->mem + base + OLD, m->mem + FM_VECTOR * 4u, 4);
    m->mem[FM_VECTOR * 4u] = HANDLER & 0xffu;
    m->mem[FM_VECTOR * 4u + 1u] = HANDLER >> 8;
    m->mem[FM_VECTOR * 4u + 2u] = TEST_CALLER_SEG & 0xffu;
    m->mem[FM_VECTOR * 4u + 3u] = TEST_CALLER_SEG >> 8;
    m->cpu.regs.cs = TEST_CALLER_SEG;
    m->cpu.regs.eip = base;
    m->cpu.regs.ss = TEST_CALLER_SEG;
    m->cpu.regs.esp = 0x1000;
    m->cpu.regs.eflags |= IF_FLAG;
    m->cpu.halted = false;
    m->running = 1;
    m->sound_enabled = 1;

    pc98_port_write(ADDR_PORT, REG_TIMER_B, 1);
    pc98_port_write(DATA_PORT, 0xFF, 1);
    pc98_port_write(ADDR_PORT, REG_CTRL, 1);
    pc98_port_write(DATA_PORT, CTRL_B, 1);
    for(int i = 0; i < FRAMES; i++) pc98_run_frame(m, FRAME_BUDGET);
    unsigned ticks = m->mem[base + COUNT];

    pc98_destroy(m);
    free(m);
    if(ticks >= TICKS_MIN) return 0;

    fprintf(stderr, "chained IRQ 12: %u ticks\n", ticks);
    return 1;
}

/* CONFIG.SYS may put blanks around "=": "shell = boot.com". */
static int test_config_shell(void){
    static const char config[] = "BUFFERS=8\r\nshell = boot.com\r\n";
    static const u8 program[] = { 0xF4 };
    PC98 *m = malloc(sizeof(*m));
    if(!m || !pc98_init(m, 1)){
        free(m);
        return 1;
    }

    HDIFile *f = hdi_create(&m->hdi, "CONFIG.SYS");
    hdi_write_file(&m->hdi, f, 0, (const u8 *)config, sizeof(config) - 1u);
    f = hdi_create(&m->hdi, "COMMAND.COM");
    hdi_write_file(&m->hdi, f, 0, program, sizeof(program));
    f = hdi_create(&m->hdi, "BOOT.COM");
    hdi_write_file(&m->hdi, f, 0, program, sizeof(program));
    m->hdi_mounted = 1;

    int failed = !pc98_boot_hdi(m) || strcmp(m->program_path, "BOOT.COM") != 0;
    if(failed){
        fprintf(stderr, "CONFIG.SYS shell ignored: %s\n", m->program_path);
    }

    pc98_destroy(m);
    free(m);
    return failed;
}

/* ESC [>1h erases the function-key labels from row 25. */
static int test_hide_key_line(void){
    static const char hide[] = "\x1B[>1h";
    enum { DOS_INT = 0x21, DOS_PUTC = 0x02,
           LABEL = PC98_TEXT_VRAM_CODE + (PC98_TEXT_ROWS - 1) * PC98_TEXT_COLS * 2 };
    PC98 *m = malloc(sizeof(*m));
    if(!m || !pc98_init(m, 1)){
        free(m);
        return 1;
    }

    m->mem[LABEL] = 'F';
    for(const char *p = hide; *p; p++){
        m->cpu.regs.eax = DOS_PUTC << 8;
        m->cpu.regs.edx = (u8)*p;
        pc98_interrupt(&m->cpu, DOS_INT);
    }

    int failed = m->mem[LABEL] == 'F';
    if(failed){
        fprintf(stderr, "Hidden function-key line kept its labels\n");
    }

    pc98_destroy(m);
    free(m);
    return failed;
}

/* ESC * clears the screen, as ESC [2J does. */
static int test_console_clear(void){
    static const char clear[] = "\x1B*";
    enum { DOS_INT = 0x21, DOS_PUTC = 0x02 };
    PC98 *m = malloc(sizeof(*m));
    if(!m || !pc98_init(m, 1)){
        free(m);
        return 1;
    }

    m->mem[PC98_TEXT_VRAM_CODE] = 'A';
    for(const char *p = clear; *p; p++){
        m->cpu.regs.eax = DOS_PUTC << 8;
        m->cpu.regs.edx = (u8)*p;
        pc98_interrupt(&m->cpu, DOS_INT);
    }

    int failed = m->mem[PC98_TEXT_VRAM_CODE] == 'A';
    if(failed){
        fprintf(stderr, "ESC * left the text on screen\n");
    }

    pc98_destroy(m);
    free(m);
    return failed;
}

int main(void){
    int failures = test_config_shell() + test_hide_key_line() + test_console_clear();
    if(failures){
        return 1;
    }

    if(test_slave_irq_chain()){
        return 1;
    }
    if(test_extmem_claim()){
        return 1;
    }
    if(test_vsync_irq_mask()){
        return 1;
    }
    if(test_dos_chdir()){
        return 1;
    }
    if(test_dos_extended_error()){
        return 1;
    }
    if(test_dos_shrink_after_alloc()){
        return 1;
    }
    if(test_console_sjis()){
        return 1;
    }
    if(test_opna_midframe_keyon()){
        return 1;
    }
    if(test_board_mix_headroom()){
        return 1;
    }
    if(test_pit_irq()){
        return 1;
    }
    if(test_fm_int_jumper()){
        return 1;
    }
    if(test_child_pit_irq()){
        return 1;
    }
    if(test_pcm86_board_id()){
        return 1;
    }
    if(test_hblank_pulses()){
        return 1;
    }

    if(test_fdi_boot_shell()){
        return 1;
    }
    if(test_dos_verify_flag()){
        return 1;
    }
    if(test_dos_wildcard()){
        return 1;
    }

    if(test_input_reset()){
        return 1;
    }
    if(test_input_data()){
        return 1;
    }
    if(test_host_key_map()){
        return 1;
    }
    if(test_bios_key_group()){
        return 1;
    }

    if(test_exec_psp()){
        return 1;
    }

    if(test_dos_info()){
        return 1;
    }

    if(test_create_psp()){
        return 1;
    }

    if(test_graphics_area()){
        return 1;
    }

    if(test_text_fill()){
        return 1;
    }

    if(test_calendar_read()){
        return 1;
    }

    if(test_exec_resume()){
        return 1;
    }

    if(test_guest_int()){
        return 1;
    }

    if(test_extmem_copy()){
        return 1;
    }

    return test_pram_upper_half();
}
