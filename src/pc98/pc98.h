#ifndef PC98_H
#define PC98_H
#include "types.h"

/* PC-98 640x400 analogue timing: 24.83kHz horizontal over 440 rasters. */
#define PC98_VSYNC_HZ 56.42

#include "cpu/i386.h"
#include <SDL/SDL.h>
#include "pc98/hdi.h"
#include "pc98/text.h"
#include "pc98/opna.h"
#include "pc98/pcm86.h"
#include "pc98/midi.h"

/* 32 MiB flat address space.  The original PC-98 real-mode games only touch
   the low 1 MiB, but DJGPP/go32 protected-mode programs (e.g. the PC-9821
   Quake port qslow.exe) run flat and reach the PEGC linear framebuffer at
   physical 0x00F00000.  Must stay a power of two for the CPU address mask. */
#define PC98_MEM_SIZE (32u * 1024u * 1024u)
/* PC-9821 PEGC 256-colour packed-pixel linear framebuffer. */
#define PEGC_LFB_PHYS   0x00F00000u
#define PEGC_LFB_SIZE   0x00080000u
#define PC98_TEXT_COLS 80
#define PC98_TEXT_ROWS 25
#define PC98_TEXT_ROW_HEIGHT 16
#define PC98_GFX_W 640
#define PC98_GFX_H 400
#define PC98_GFX_PLANE_BYTES ((PC98_GFX_W/8) * PC98_GFX_H)
#define PC98_GFX_PLANE_STRIDE 0x8000u
#define PC98_DOS_MEM_BLOCKS 128
#define PC98_KEY_GROUP_COUNT 15

enum PC98GdcMode1 {
    PC98_GDC_MODE1_GFX_BITS = 0x15,
    PC98_GDC_MODE1_200LINE = 0x10,
    PC98_GDC_MODE1_GRAPHICS = 0x80,
    PC98_GDC_MODE1_BIOS = 0x98,
};

enum { PC98_DISK_B_MAX = 16, HDI_IMAGE_PATH = 512 };

#define PC98_AUDIO_AHEAD_MAX 4096u   /* stereo pairs */

typedef struct { HDIFile *file; u32 pos; int used; } PC98DosHandle;
typedef struct { u16 seg; u16 paras; u8 used; } PC98DosBlock;

enum { PC98_DOS_EXEC_DEPTH = 8, PC98_DOS_HANDLES = 16 };

/* A program suspended by INT 21h AH=4Bh, resumed when its child exits. */
typedef struct {
    CPURegisters regs;
    u16 psp_seg, dos_psp, load_seg, dta_seg, dta_off;
    u16 resident_top;
    u16 child_base;                /* first paragraph handed to the child */
    PC98DosHandle handles[PC98_DOS_HANDLES];
    u16 alloc_next, mem_limit;
    unsigned block_count;
    PC98DosBlock blocks[PC98_DOS_MEM_BLOCKS];
    int find_index;
    u8 ivt[0x400];
    char program_path[512];
} PC98DosParent;

typedef struct {
    CPUState cpu;
    u8 *mem;
    SDL_Surface *screen;
    int scale;
    int running;
    int show_graphics;
    int hle_title_active;
    int cursor_x, cursor_y;
    int esc_state;
    char esc_buf[32];
    int esc_len;
    u16 dos_last_error; /* AX of the last failed INT 21h, for AH=59h */
    u8 sjis_lead;       /* first byte of a console kanji, 0 when none */
    int cursor_visible;
    int system_line_visible;
    u8 text_screen_mode;
    /* resident_top is the first paragraph above resident DOS children. */
    /* PC-9801-86 sound board.  cpu_hz lets the OPNA convert its master-clock
       timer periods into the emulator's CPU cycle base. */
    PC98Opna opna;
    PC98Pcm86 pcm86;
    PC98Midi *midi;
    double cpu_hz;
    int sound_enabled;
    int fm_irq_in_service;
    u16 resident_top;
    PC98DosParent dos_parents[PC98_DOS_EXEC_DEPTH];
    int dos_depth;
    u16 dos_exit_code;         /* INT 21h AH=4Dh: AH how it ended, AL its code */
    int text_layer_visible;
    int analog_16;
    int display_analog_16;
    u8 vramop;
    u8 grcg_mode;
    u8 grcg_tile_counter;
    u8 grcg_tiles[4][2];
    int egc_gate;
    u16 egc_raw[8];
    u8 egc_access;
    u8 egc_fgc;
    u8 egc_lead_plane;
    u8 egc_compare_lead;
    u8 egc_lightsource;
    u8 egc_shiftinput;
    u8 egc_regload;
    u8 egc_rop;
    u8 egc_foreground_color;
    u8 egc_background_color;
    u16 egc_mask;
    u16 egc_srcmask;
    u16 egc_maskef;
    int egc_shift_descend;
    u8 egc_shift_destbit;
    u8 egc_shift_srcbit;
    u16 egc_shift_length;
    u16 egc_shift_remaining;
    u16 egc_src[4];
    u16 egc_last_vram[4];
    u16 egc_data[4];
    u16 egc_fgcm[4];
    u16 egc_bgcm[4];
    /* EGC bit shifter state. This mirrors the observable uPD7220/EGC
       stream behavior used by DOSBox-X: input and output positions advance
       independently, so shifted block transfers continue across consecutive
       byte/word VRAM accesses instead of re-shifting each word in isolation. */
    u8 egc_shift_buffer[512];
    u16 egc_shift_bufi;
    u16 egc_shift_bufo;
    u16 egc_shift_srcbit_cur;
    u16 egc_shift_dstbit_cur;
    u16 egc_shift_srcbit_orig;
    u16 egc_shift_dstbit_orig;
    u8 egc_shift_load;
    u8 egc_shift_right;
    u8 egc_shift_left;
    u16 dos_mem_top;
    u16 psp_seg;
    u16 dos_psp;
    u16 dos_version;
    u16 dos_codepage;
    u16 load_seg;
    char program_path[512];
    char asset_dir[512];
    u8 text_ch[PC98_TEXT_ROWS][PC98_TEXT_COLS];
    u8 text_attr[PC98_TEXT_ROWS][PC98_TEXT_COLS];
    u8 gfx_planes[4][PC98_GFX_PLANE_BYTES];
    u8 gfx_vram[2][4][PC98_GFX_PLANE_STRIDE];
    u8 gfx_display_vram[2][4][PC98_GFX_PLANE_STRIDE];
    u8 display_page;
    u8 access_page;
    u8 palette[16][3];
    u8 display_palette[16][3];
    u8 pal_index;
    /* PC-98 CGROM ports A1h/A3h/A5h/A9h.  A5 bit 5 selects the left
       (set) or right (clear) byte of a 16x16 character row. */
    u16 cgrom_code;
    u8 cgrom_line;
    u8 cgrom_right_half;
    u8 key_groups[PC98_KEY_GROUP_COUNT];
    u8 last_key_ascii;
    u8 bios_key_scan;      /* scan code of the last key pressed, for INT 18h */
    u8 bios_key_ready;     /* a key press INT 18h AH=00h has not returned yet */
    u8 key_uart_data;
    u8 key_uart_mode;
    u8 key_uart_cmd;
    u8 key_uart_ready;
    u8 key_uart_mode_pending;
    u8 key_queue[32];
    u8 key_queue_read;
    u8 key_queue_write;
    u8 host_caps_down;
    u8 host_kana_down;
    i32 mouse_x;
    i32 mouse_y;
    i8 mouse_latch_x;
    i8 mouse_latch_y;
    u8 mouse_buttons;
    u8 mouse_port_a;
    u8 mouse_port_b;
    u8 mouse_port_c;
    u8 mouse_mode;
    u8 mouse_rate;
    u64 mouse_next_irq_cycle;
    HDI hdi;
    int hdi_mounted;
    /* Second floppy drive (B:).  Multi-disk titles look for their overlays
       there once the boot disk has started them. */
    HDI hdib;
    int hdib_mounted;
    /* Drive B: disk changer: every image given for B:, the one inserted. */
    char hdib_paths[PC98_DISK_B_MAX][HDI_IMAGE_PATH];
    int hdib_count;
    int hdib_cur;
    int hdi_from_host;
    char cwd[HDI_MAX_PATH];
    PC98DosHandle dos_handles[PC98_DOS_HANDLES];
    u16 dos_alloc_next;
    u8 dos_alloc_strategy;     /* INT 21h AX=5801h: 0 first, 1 best, 2 last fit */
    u16 dos_mem_limit;
    unsigned dos_mem_block_count;
    PC98DosBlock dos_mem_blocks[PC98_DOS_MEM_BLOCKS];
    u16 dta_seg, dta_off;
    int find_index;
    char find_pat[HDI_MAX_PATH];   /* the FindFirst pattern FindNext continues */
    u16 int_vec_off[256];

    /* PC-98 text (character) layer and its master GDC. */
    PC98Text text;

    /* uPD7220 dot clock.  The DIP switch reported through port 31h decides
       how the guest programs the graphics GDC: at 2.5MHz one pitch unit is
       two VRAM bytes, at 5MHz it is one. */
    u8 gdc_5mhz;
    u8 gdc_clock_bits;     /* port 6Ah commands 82h/83h and 84h/85h */

    /* Minimal uPD7220/GDC graphics-state subset for the PC-98 graphics GDC. */
    u8 gdc_cmd;
    u8 gdc_mode1;
    u8 gdc_step;
    u8 gdc_param_tmp[16];
    u8 gdc_param_ram[16];
    u8 gdc_display_param_ram[16];
    u16 gdc_display_pitch;
    u16 gdc_active_display_lines;
    u16 gdc_active_display_words;
    u16 gdc_vertical_front_porch;
    u16 gdc_vertical_sync_width;
    u16 gdc_vertical_back_porch;
    u8 gdc_row_height;
    u8 gdc_doublescan;
    u16 gdc_display_active_lines;
    u16 gdc_display_active_words;
    u16 gdc_display_vertical_front_porch;
    u16 gdc_display_vertical_sync_width;
    u16 gdc_display_vertical_back_porch;
    u8 gdc_display_row_height;
    u8 gdc_display_doublescan;
    u8 display_page_latched;
    u8 gdc_param_wptr;
    u16 gdc_pitch;
    u8 gdc_zoom;
    u8 gdc_mode;
    u8 gdc_ope;
    u8 gdc_dir;
    u8 gdc_dad;
    u32 gdc_ead;
    u16 gdc_dc, gdc_d, gdc_d2, gdc_d1, gdc_dm;
    u8 gdc_tx[8];
    u64 gdc_frame_start_cycle;
    u32 gdc_frame_cycles;
    /* Master GDC CRT/VSync interrupt state.  Port 64h arms the next CRTV
       interrupt in NP2kai/PC-98 terms; when the vertical-sync event occurs it
       becomes pending until the CPU can accept IRQ vector 0Ah. */
    u8 gdc_crtv_irq_armed;
    u8 gdc_crtv_irq_pending;

    /* Minimal pair of PC-98 8259A PICs.  VG2's CRTV handler selects ISR
       reads with OCW3=0Bh and sends non-specific EOI=20h. */
    u8 pic_irr[2];
    u8 pic_isr[2];
    u8 pic_imr[2];

    /* 8253 channel 0, the interval timer on IRQ 0.  Music drivers (NAX)
       pace themselves on it.  period is in CPU cycles, 0 when stopped. */
    u8 pit0_mode;
    u8 pit0_access;
    u8 pit0_msb_next;
    u8 pit0_lsb;
    u64 pit0_period;
    u64 pit0_next;
    u8 pic_ocw3[2];
    u8 pic_priority[2];

    /* Per-raster scanout buffer.  This is the HLE analogue of DOSBox-X's
       render-on-demand model: before visible state or VRAM changes, the
       emulator renders all raster lines that would already have left the
       CRT beam.  Later lines then see the new page/PRAM/palette/VRAM state. */
    u32 scanout_rgb[PC98_GFX_H][PC98_GFX_W];
    u16 scanout_lines_done;
    u8 scanout_valid;

    /* OPNA audio rendered on demand, like the scanout: before a register
       write, the frame's audio up to that cycle is mixed into opna_ahead,
       so notes start where the CPU played them, not at the frame start. */
    s32 opna_ahead[PC98_AUDIO_AHEAD_MAX * 2];
    u32 opna_ahead_pairs;
    u32 audio_frame_pairs;      /* pairs per frame, from the last render */
    u8 scanout_active;
    u16 int_vec_seg[256];

    /* ---- PC-9821 PEGC 256-colour packed-pixel graphics ---- */
    u8 pegc_mode2;        /* GDC mode2 latch (port 6Ah command state) */
    u8 pegc_analog;       /* bit0=16col, bit1=256col, bit2=256col-extended */
    u8 pegc_pixelmode;    /* MMIO E0100h bit0: 0=packed, 1=plane */
    u8 pegc_fb_enable;    /* MMIO E0102h bit0: linear framebuffer enabled */
    u8 pegc_9a0_index;    /* latched status index for port 9A0h */
    u8 pegc_31khz;        /* port 9A8h: 0=24kHz(640x400), 1=31kHz(640x480) */
    u16 pegc_palnum;      /* 256-colour DAC write index (0..255) */
    u8 pegc_pal[256][3];  /* 256-colour palette, RGB888 */

    /* ---- DJGPP/go32 protected-mode HLE (qslow.exe / Quake PC-9821) ---- */
    int djgpp_mode;               /* running a flat 32-bit DJGPP program */
    void *djgpp_files[32];        /* host FILE* per DJGPP DOS handle */
    u32 dpmi_conv_next;           /* bump allocator for DPMI conventional mem (linear) */
    u32 dpmi_lin_next;            /* bump allocator for DPMI 0501 linear blocks */
    u32 djgpp_brk;                /* current program break (sbrk) */
} PC98;

enum PC98GdcClock {
    PC98_GDC_CLOCK_2_5MHZ,
    PC98_GDC_CLOCK_5MHZ,
};

enum PC98KeyState {
    PC98_KEY_UP,
    PC98_KEY_DOWN,
};

enum PC98MouseButton {
    PC98_MOUSE_LEFT,
    PC98_MOUSE_MIDDLE,
    PC98_MOUSE_RIGHT,
};

/* Called with the CPU state before every emulated instruction.  The headless
   front end uses it for execution coverage; NULL disables it. */
typedef void (*PC98ExecHook)(CPUState *cpu);
void pc98_set_exec_hook(PC98ExecHook hook);

int pc98_init(PC98 *m, int scale);
void pc98_set_gdc_clock(PC98 *m, enum PC98GdcClock clock);
void pc98_destroy(PC98 *m);
int pc98_mount_hdi(PC98 *m, const char *path);
int pc98_mount_hdi_b(PC98 *m, const char *path);
int pc98_swap_disk_b(PC98 *m);
int pc98_boot_hdi(PC98 *m);
void pc98_set_cpu_hz(PC98 *m, double hz);
int pc98_load_sf2(PC98 *m, const char *path);
void pc98_set_audio_rate(PC98 *m, unsigned rate);
/* Fill `frames` interleaved stereo samples from the sound devices. */
void pc98_render_audio(PC98 *m, s16 *out, unsigned frames);
int pc98_load_program(PC98 *m, const char *path);
int pc98_load_djgpp(PC98 *m, const char *path);
BOOL djgpp_pm_interrupt(PC98 *m, CPUState *cpu, u8 vector);
int pc98_pegc_active(PC98 *m);
void pc98_render_pegc(PC98 *m);
int pc98_load_program_bytes(PC98 *m, const char *name, const u8 *buf, u32 len);
int pc98_load_com(PC98 *m, const char *path);
int pc98_load_mz_exe(PC98 *m, const char *path);
void pc98_load_builtin_text_demo(PC98 *m);
void pc98_boot_game_title(PC98 *m);
int pc98_load_zx0_picture(PC98 *m, const char *name);
void pc98_run_frame(PC98 *m, unsigned insn_budget);
void pc98_poll_input(PC98 *m);
void pc98_set_keycode(PC98 *m, u8 keycode, enum PC98KeyState state);
void pc98_key_event(PC98 *m, u8 keycode, enum PC98KeyState state);
void pc98_mouse_move(PC98 *m, int x, int y);
void pc98_mouse_button(PC98 *m, enum PC98MouseButton button,
                       enum PC98KeyState state);
void pc98_input_reset(PC98 *m);
int pc98_input_port_read(PC98 *m, u16 port, u8 *value);
int pc98_input_port_write(PC98 *m, u16 port, u8 value);
void pc98_render(PC98 *m);
void pc98_scanout_begin_frame(PC98 *m);
void pc98_scanout_render_to_current(PC98 *m);
void pc98_scanout_finish_frame(PC98 *m);
void pc98_text_putc(PC98 *m, unsigned char ch);
BOOL pc98_interrupt(CPUState *cpu, u8 vector);
u32 pc98_port_read(u16 port, u32 size);
void pc98_port_write(u16 port, u32 value, u32 size);
u32 pc98_mmio_read(u32 addr, u32 size);
void pc98_mmio_write(u32 addr, u32 value, u32 size);

#endif
