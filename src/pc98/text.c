#include "pc98/text.h"
#include "pc98/cgrom.h"
#include <string.h>

/* uPD7220 command opcodes used by the master (character) GDC. */
enum PC98TextGdcCmd {
    TEXT_GDC_RESET      = 0x00,
    TEXT_GDC_SYNC       = 0x0E,
    TEXT_GDC_BLANK      = 0x0C,   /* bit 0 = display enable */
    TEXT_GDC_PITCH      = 0x47,
    TEXT_GDC_CSRW       = 0x49,
    TEXT_GDC_CSRFORM    = 0x4B,
    TEXT_GDC_PRAM_LOAD  = 0x70,
};

#define TEXT_GDC_PRAM_MASK  0x0Fu
#define TEXT_CELL_WIDTH     8u
#define TEXT_ROW_RASTERS    16u

void pc98_text_reset(PC98Text *t){
    memset(t, 0, sizeof(*t));
    t->pitch = 80;
    t->active_lines = 400;
    t->row_height = TEXT_ROW_RASTERS;
    t->display_enable = 1;
    t->cursor_blink_rate = 0x40;
    t->row_blank_at = TEXT_ROW_RASTERS;
    t->row_scanline_end = TEXT_ROW_RASTERS - 1u;
    t->cursor_bottom = TEXT_ROW_RASTERS - 1u;
    /* One partition covering the whole screen, as the GDC powers up. */
    t->param_ram[2] = 0xF0;
    t->param_ram[3] = 0x3F;
}

/* CSRFORM P1: DC = display cursor, LR = rasters per character row - 1. */
static void text_take_csrform(PC98Text *t, unsigned bytes){
    if(bytes == 1){
        t->cursor_enable = (t->param_tmp[0] & 0x80u) != 0;
        t->row_height = (u8)((t->param_tmp[0] & 0x1Fu) + 1u);
    }
    if(bytes == 3){
        unsigned rate = ((t->param_tmp[1] >> 6) & 3u) | ((t->param_tmp[2] & 7u) << 2);
        if(!rate) rate = 0x20;
        t->cursor_blink_rate = (u16)(rate * 2u);
        t->cursor_blink = (t->param_tmp[1] & 0x20u) == 0;
        t->cursor_top = (u8)(t->param_tmp[1] & 0x1Fu);
        t->cursor_bottom = (u8)((t->param_tmp[2] >> 3) & 0x1Fu);
    }
}

/* CSRW P1..P3: the cursor's word address in text VRAM. */
static void text_take_csrw(PC98Text *t, unsigned bytes){
    if(bytes >= 1) t->cursor_addr = (t->cursor_addr & ~0xFFu) | t->param_tmp[0];
    if(bytes >= 2) t->cursor_addr = (t->cursor_addr & ~0xFF00u) | ((u32)t->param_tmp[1] << 8);
    if(bytes >= 3) t->cursor_addr = (t->cursor_addr & 0xFFFFu) | ((u32)(t->param_tmp[2] & 3u) << 16);
}

static void text_take_sync(PC98Text *t){
    u16 lines = (u16)(t->param_tmp[6] | ((u16)(t->param_tmp[7] & 3u) << 8));
    if(lines) t->active_lines = lines;
}

void pc98_text_write_cmd(PC98Text *t, u8 value){
    t->step = 0;
    t->cmd = value;
    if((value & 0xF0u) == TEXT_GDC_PRAM_LOAD){
        t->param_wptr = value & TEXT_GDC_PRAM_MASK;
        t->cmd = TEXT_GDC_PRAM_LOAD;
        return;
    }
    /* BLANK, SYNC and RESET all carry the display-enable flag in bit 0.
       RESET and SYNC additionally take an eight-byte parameter block. */
    if((value & 0xFEu) == TEXT_GDC_BLANK){
        t->display_enable = value & 1u;
        return;
    }
    if((value & 0xFEu) == TEXT_GDC_SYNC || (value & 0xFEu) == TEXT_GDC_RESET){
        t->cmd = (u8)(value & 0xFEu);
        t->display_enable = value & 1u;
    }
}

void pc98_text_write_param(PC98Text *t, u8 value){
    switch(t->cmd){
    case TEXT_GDC_RESET:
    case TEXT_GDC_SYNC:
        if(t->step < sizeof(t->param_tmp)) t->param_tmp[t->step] = value;
        t->step++;
        if(t->step == 8) text_take_sync(t);
        return;

    case TEXT_GDC_PITCH:
        t->pitch = value ? value : 0x100u;
        t->step++;
        return;

    case TEXT_GDC_CSRW:
        if(t->step < sizeof(t->param_tmp)) t->param_tmp[t->step++] = value;
        text_take_csrw(t, t->step);
        return;

    case TEXT_GDC_CSRFORM:
        if(t->step < sizeof(t->param_tmp)) t->param_tmp[t->step++] = value;
        text_take_csrform(t, t->step);
        return;

    case TEXT_GDC_PRAM_LOAD:
        t->param_ram[t->param_wptr] = value;
        t->param_wptr = (u8)((t->param_wptr + 1u) & TEXT_GDC_PRAM_MASK);
        return;

    default:
        t->step++;
        return;
    }
}

void pc98_text_write_crtc(PC98Text *t, u16 port, u8 value){
    switch(port & 0x0Eu){
    case 0x00: t->row_scanline_start = value & 0x1Fu; return;   /* 70h */
    case 0x02: t->row_scanline_end = value & 0x1Fu; return;     /* 72h */
    case 0x04: t->row_blank_at = value & 0x1Fu; return;         /* 74h */
    case 0x06: t->scroll_lines = value & 0x1Fu; return;         /* 76h */
    case 0x08: t->scroll_count_start = value & 0x1Fu; return;   /* 78h */
    case 0x0A: t->scroll_num_lines = value & 0x1Fu; return;     /* 7Ah */
    default: return;
    }
}

void pc98_text_next_frame(PC98Text *t){
    t->cursor_blink_count++;
    if(t->cursor_blink_rate && t->cursor_blink_count >= t->cursor_blink_rate)
        t->cursor_blink_count = 0;
}

/* Partition 0 start address; PC-98 text scrolling moves this word address. */
static u32 text_scan_base(const PC98Text *t){
    u32 sad = (u32)t->param_ram[0] | ((u32)t->param_ram[1] << 8);
    return sad & 0x1FFFu;
}

static int text_cursor_visible(const PC98Text *t){
    if(!t->cursor_enable) return 0;
    if(!t->cursor_blink) return 1;
    return (t->cursor_blink_count * 4u) / (t->cursor_blink_rate ? t->cursor_blink_rate : 1u) != 0;
}

/* Double-wide JIS cells repeat the same code in both halves; only the high
   byte being non-zero (outside the 08h-0Bh range) marks the left half. */
static int text_is_doublewide(u16 code){
    return (code & 0xFF00u) != 0 && (code & 0x7Cu) != 0x08u;
}

void pc98_text_draw_line(const PC98Text *t, const u8 *codes, const u8 *attrs,
                         unsigned y, u32 *dst, unsigned width,
                         const u32 palette[PC98_TEXT_COLORS]){
    if(!t->display_enable || y >= t->active_lines) return;

    unsigned row_height = t->row_height ? t->row_height : TEXT_ROW_RASTERS;
    unsigned row = y / row_height;
    unsigned raster = y % row_height;
    unsigned cell_width = t->col40 ? TEXT_CELL_WIDTH * 2u : TEXT_CELL_WIDTH;
    unsigned cells = width / cell_width;
    u32 base = text_scan_base(t) + row * (t->pitch ? t->pitch : PC98_TEXT_DEF_PITCH);
    int cursor_on = text_cursor_visible(t) &&
                    raster >= t->cursor_top && raster <= t->cursor_bottom;
    unsigned lineoverlay = 0;
    int doublewide_right = 0;

    for(unsigned cell = 0; cell < cells; cell++){
        u32 addr = (base + cell) & 0x1FFFu;
        u16 code = (u16)(codes[addr * 2u] | ((u16)codes[addr * 2u + 1u] << 8));
        u8 attr = attrs[addr * 2u];
        unsigned font = 0;

        lineoverlay <<= 8;

        if(t->attr4_graphic && (attr & PC98_TATTR_VERTLINE)){
            /* Attribute bit 4 redefined: the low byte is a 2x4 block bitmap
               in column order, each block pixel covering 4x4 dots. */
            if((code & 0xFF00u) == 0){
                unsigned bits = (code >> (raster >> 2)) & 0x11u;
                font = ((bits & 0x01u) ? 0xF0u : 0u) | ((bits & 0x10u) ? 0x0Fu : 0u);
            }
        } else if(raster < t->row_blank_at){
            font = pc98_cgrom_read_byte(code, (u8)raster, (u8)doublewide_right);
        }

        if(!(attr & PC98_TATTR_VISIBLE)) font = 0;
        if((attr & PC98_TATTR_BLINK) && t->cursor_blink_count * 4u < t->cursor_blink_rate) font = 0;
        if(attr & PC98_TATTR_REVERSE) font ^= 0xFFu;
        if(cursor_on && addr == (t->cursor_addr & 0x1FFFu)) font ^= 0xFFu;

        if(!t->attr4_graphic && (attr & PC98_TATTR_VERTLINE)) lineoverlay |= 1u << 7;
        if((attr & PC98_TATTR_UNDERLINE) && raster + 1u == row_height) lineoverlay |= 0xFFu;
        font |= (lineoverlay >> 4) & 0xFFu;

        u32 color = palette[(attr >> PC98_TATTR_COLOR_SHIFT) & 7u];
        for(unsigned n = 0; n < TEXT_CELL_WIDTH; n++){
            if(font & 0x80u){
                unsigned x = (cell * TEXT_CELL_WIDTH + n) * (t->col40 ? 2u : 1u);
                dst[x] = color;
                if(t->col40 && x + 1u < width) dst[x + 1u] = color;
            }
            font <<= 1;
        }

        doublewide_right = !doublewide_right && text_is_doublewide(code);
    }
}
