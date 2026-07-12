#ifndef PC98_H
#define PC98_H
#include "types.h"
#include "cpu/i386.h"
#include <SDL/SDL.h>
#include "pc98/hdi.h"

#define PC98_MEM_SIZE (1024u * 1024u)
#define PC98_TEXT_COLS 80
#define PC98_TEXT_ROWS 25
#define PC98_GFX_W 640
#define PC98_GFX_H 400
#define PC98_GFX_PLANE_BYTES ((PC98_GFX_W/8) * PC98_GFX_H)
#define PC98_GFX_PLANE_STRIDE 0x8000u
#define PC98_DOS_MEM_BLOCKS 128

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
    int cursor_visible;
    int system_line_visible;
    int text_layer_visible;
    int analog_16;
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
    u16 d6_seg;
    char d7_exec_path[HDI_MAX_PATH];
    u16 psp_seg;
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
    u8 key_groups[10];
    u8 last_key_ascii;
    HDI hdi;
    int hdi_mounted;
    int hdi_from_host;
    char cwd[HDI_MAX_PATH];
    struct { HDIFile *file; u32 pos; int used; } dos_handles[16];
    u16 dos_alloc_next;
    u16 dos_mem_limit;
    unsigned dos_mem_block_count;
    struct { u16 seg; u16 paras; u8 used; } dos_mem_blocks[PC98_DOS_MEM_BLOCKS];
    u16 dta_seg, dta_off;
    int find_index;
    u16 int_vec_off[256];

    /* Minimal uPD7220/GDC graphics-state subset for the PC-98 graphics GDC. */
    u8 gdc_cmd;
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
    u8 pic_ocw3[2];
    u8 pic_priority[2];

    /* Per-raster scanout buffer.  This is the HLE analogue of DOSBox-X's
       render-on-demand model: before visible state or VRAM changes, the
       emulator renders all raster lines that would already have left the
       CRT beam.  Later lines then see the new page/PRAM/palette/VRAM state. */
    u32 scanout_rgb[PC98_GFX_H][PC98_GFX_W];
    u16 scanout_lines_done;
    u8 scanout_valid;
    u8 scanout_active;
    u16 int_vec_seg[256];
} PC98;

int pc98_init(PC98 *m, int scale);
void pc98_destroy(PC98 *m);
int pc98_mount_hdi(PC98 *m, const char *path);
int pc98_boot_hdi(PC98 *m);
int pc98_load_program(PC98 *m, const char *path);
int pc98_load_program_bytes(PC98 *m, const char *name, const u8 *buf, u32 len);
int pc98_load_com(PC98 *m, const char *path);
int pc98_load_mz_exe(PC98 *m, const char *path);
void pc98_load_builtin_text_demo(PC98 *m);
void pc98_boot_game_title(PC98 *m);
int pc98_load_zx0_picture(PC98 *m, const char *name);
void pc98_run_frame(PC98 *m, unsigned insn_budget);
void pc98_poll_input(PC98 *m);
void pc98_set_keycode(PC98 *m, u8 keycode, int down);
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
