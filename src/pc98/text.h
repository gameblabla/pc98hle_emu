#ifndef PC98_TEXT_H
#define PC98_TEXT_H
#include "types.h"

/* PC-98 text (character) layer.
 *
 *   +---------------------------------------------------------------+
 *   | master GDC, ports 60h/62h -> scan address, pitch, cursor, LR   |
 *   | CRTC, ports 70h-7Ah       -> visible scanline window in a row  |
 *   | text VRAM A0000h (codes) / A2000h (attributes)                 |
 *   | CG ROM (cgrom.c)          -> 8x16 and 16x16 glyph bitmaps      |
 *   +---------------------------------------------------------------+
 *
 * The layer is composited above the graphics planes: only set glyph pixels
 * are written, in the cell's digital GRB colour.  A reverse-video cell whose
 * colour is 0 therefore paints solid black and masks the graphics below it,
 * which is how PC-98 games window a scrolling picture (VG2's intro pans a
 * 320-pixel-wide image behind such a mask).
 */

#define PC98_TEXT_VRAM_CODE 0xA0000u
#define PC98_TEXT_VRAM_ATTR 0xA2000u
#define PC98_TEXT_SWITCHES 0xA3FE0u   /* memory switches follow the attributes */
#define PC98_TEXT_PRAM_SIZE 16u
#define PC98_TEXT_COLORS    8u
#define PC98_TEXT_DEF_PITCH 80u   /* cells per row in 80-column mode */

/* Attribute byte, as decoded by the character generator. */
enum PC98TextAttr {
    PC98_TATTR_VISIBLE     = 0x01, /* clear = the character is not displayed */
    PC98_TATTR_BLINK       = 0x02,
    PC98_TATTR_REVERSE     = 0x04,
    PC98_TATTR_UNDERLINE   = 0x08,
    PC98_TATTR_VERTLINE    = 0x10, /* or "simple graphic" when port 68h says so */
    PC98_TATTR_COLOR_SHIFT = 5,    /* bits 7:5 = GRB foreground colour */
};

/* White, visible, no blink: what the BIOS console writes for ordinary text. */
#define PC98_TEXT_ATTR_NORMAL 0xE1u

/* Whether port 68h redefined attribute bit 4 as a low-resolution bitmap. */
enum PC98TextAttr4 {
    PC98_TEXT_ATTR4_VERTLINE,
    PC98_TEXT_ATTR4_GRAPHIC,
};

typedef struct PC98Text {
    /* master GDC command decoder */
    u8  cmd;
    u8  step;
    u8  param_tmp[16];
    u8  param_ram[PC98_TEXT_PRAM_SIZE];
    u8  param_wptr;

    u16 pitch;             /* words (cells) per displayed row */
    u16 active_lines;      /* rasters of active display */
    u8  row_height;        /* CSRFORM LR: rasters per character row */
    u8  display_enable;

    /* cursor (CSRW / CSRFORM) */
    u32 cursor_addr;
    u8  cursor_enable;
    u8  cursor_blink;
    u8  cursor_top;
    u8  cursor_bottom;
    u16 cursor_blink_rate;
    u16 cursor_blink_count;

    /* CRTC ports 70h-7Ah */
    u8  row_scanline_start;
    u8  row_scanline_end;
    u8  row_blank_at;
    u8  scroll_lines;
    u8  scroll_count_start;
    u8  scroll_num_lines;

    /* port 68h display options */
    u8  attr4_graphic;
    u8  col40;
} PC98Text;

void pc98_text_reset(PC98Text *t);
void pc98_text_write_cmd(PC98Text *t, u8 value);
void pc98_text_write_param(PC98Text *t, u8 value);
void pc98_text_write_crtc(PC98Text *t, u16 port, u8 value);
void pc98_text_next_frame(PC98Text *t);

/* Overlay one raster of the text layer onto an already-rendered RGB row.
   `codes` and `attrs` point at the text VRAM planes; `palette` holds the
   eight digital text colours already converted to the surface format. */
void pc98_text_draw_line(const PC98Text *t, const u8 *codes, const u8 *attrs,
                         unsigned y, u32 *dst, unsigned width,
                         const u32 palette[PC98_TEXT_COLORS]);

#endif
