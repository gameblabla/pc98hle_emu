#include "pc98/pc98.h"
#include <string.h>
#include <stdlib.h>

enum GraphicsColorMode {
    GRAPHICS_DIGITAL,
    GRAPHICS_ANALOG,
};

static u32 rgb32(SDL_Surface *s, u8 r4,u8 g4,u8 b4){ return SDL_MapRGB(s->format,(r4<<4)|r4,(g4<<4)|g4,(b4<<4)|b4); }
static void putpx(PC98 *m,int x,int y,u32 c){ if(x<0||y<0||x>=PC98_GFX_W*m->scale||y>=PC98_GFX_H*m->scale)return; ((u32*)m->screen->pixels)[y*(m->screen->pitch/4)+x]=c; }
static void rect(PC98*m,int x,int y,int w,int h,u32 c){ for(int yy=0;yy<h;yy++) for(int xx=0;xx<w;xx++) putpx(m,x+xx,y+yy,c); }

static void render_graphics_line_state(PC98 *m, int y, u32 *dst,
                                       const u8 pram[16], unsigned pitch,
                                       unsigned active_words,
                                       unsigned active_lines,
                                       unsigned row_height,
                                       enum GraphicsColorMode color_mode,
                                       u8 page_no,
                                       u8 vram[2][4][PC98_GFX_PLANE_STRIDE],
                                       u8 pal[16][3]);

static unsigned graphics_partition_start_from(const u8 pram[16], unsigned part){
    unsigned base = (part & 3u) * 4u;
    unsigned sad = (unsigned)pram[base + 0]
                 | ((unsigned)pram[base + 1] << 8)
                 | (((unsigned)pram[base + 2] & 0x03u) << 16);
    return sad & 0x3fffu;
}

static unsigned graphics_partition_lines_from(const u8 pram[16], unsigned part){
    unsigned base = (part & 3u) * 4u;
    unsigned n = ((unsigned)pram[base + 2] >> 4)
               | (((unsigned)pram[base + 3] & 0x3fu) << 4);
    return n ? n : 0x400u;
}

static unsigned graphics_partition_step_from(const u8 pram[16], unsigned pitch, unsigned part){
    pitch = pitch ? pitch : 40u;
    unsigned base = (part & 3u) * 4u;
    int im = (pram[base + 3] & 0x40u) != 0;
    unsigned step = im ? (pitch >> 1u) : pitch;
    return step ? step : 1u;
}

static int graphics_pram_active_from(const u8 pram[16]){
    for(unsigned i=0;i<16;i++) if(pram[i]) return 1;
    return 0;
}

static int graphics_pram_full_width_window_from(const u8 pram[16], unsigned pitch){
    (void)pitch;
    return graphics_partition_start_from(pram,0) == 0u && graphics_partition_lines_from(pram,0) >= 400u;
}

static void render_graphics_line_state(PC98 *m, int y, u32 *dst,
                                       const u8 pram[16], unsigned pitch,
                                       unsigned active_words,
                                       unsigned active_lines,
                                       unsigned row_height,
                                       enum GraphicsColorMode color_mode,
                                       u8 page_no,
                                       u8 vram[2][4][PC98_GFX_PLANE_STRIDE],
                                       u8 pal[16][3]){
    /* One SDL_MapRGB per palette entry, not per pixel: this runs for every
       one of the 400 rasters of every frame. */
    u32 lut[16];
    for(unsigned i=0;i<16;i++) lut[i]=rgb32(m->screen,pal[i][0],pal[i][1],pal[i][2]);
    u32 black = rgb32(m->screen,0,0,0);
    for(unsigned x=0;x<PC98_GFX_W;x++) dst[x]=black;
    if(!m->show_graphics) return;
    if(!active_lines){
        active_lines = PC98_GFX_H;
    }
    if((unsigned)y >= active_lines){
        return;
    }
    u8 (*page)[PC98_GFX_PLANE_STRIDE] = vram[page_no & 1u];
    if(row_height == 0u) row_height = 1u;
    int use_pram = graphics_pram_active_from(pram);
    if(active_words == 0) active_words = 40u;
    unsigned active_bytes = active_words * 2u;
    if(active_bytes > 80u) active_bytes = 80u;

    unsigned gdc_y = (unsigned)y;
    unsigned part = 0, part_line = 0;
    unsigned sad = use_pram ? graphics_partition_start_from(pram, part) : 0u;
    unsigned lines = use_pram ? graphics_partition_lines_from(pram, part) : 0x400u;
    unsigned step_words = use_pram ? graphics_partition_step_from(pram, pitch, part)
                                   : (pitch ? pitch : 40u);
    while(use_pram && gdc_y >= part_line + lines){
        part_line += lines;
        part = (part + 1u) & 3u;
        sad = graphics_partition_start_from(pram, part);
        lines = graphics_partition_lines_from(pram, part);
        step_words = graphics_partition_step_from(pram, pitch, part);
        if(!lines) lines = 0x400u;
    }
    unsigned local_line = gdc_y - part_line;
    unsigned source_line = local_line / row_height;
    for(unsigned xb=0; xb<active_bytes; xb++){
        unsigned idx = (((sad + source_line * step_words) << 1) + xb) & (PC98_GFX_PLANE_STRIDE - 1u);
        u8 p0=page[0][idx], p1=page[1][idx], p2=page[2][idx];
        u8 p3=color_mode == GRAPHICS_ANALOG ? page[3][idx] : 0u;
        for(int b=0;b<8;b++){
            int bit=7-b;
            u8 ci=((p0>>bit)&1)|(((p1>>bit)&1)<<1)|(((p2>>bit)&1)<<2)|(((p3>>bit)&1)<<3);
            unsigned x = xb*8u + (unsigned)b;
            if(x < PC98_GFX_W) dst[x]=lut[ci];
        }
    }
}

static int graphics_needs_raster_history(const PC98 *m){
    /* NP2Kai renders graphics from the completed GDC state at the display/
       vsync event.  Keep lightweight raster history only for VG2's 1:1
       partition transitions, where it is needed for wipes and split CGs.

       Do not use the approximate per-raster clock in LR/double-scan modes.
       VG_VS changes the scroll SAD and display page at vertical blank.  The
       approximation can otherwise place that latch between the two output
       rasters belonging to one source row, producing a single odd scanline
       from the next page/scroll position.  Frame-latching the completed state
       also matches NP2Kai's makegrph path, whose LR counter advances VRAM only
       after the whole repeated-raster group has been emitted. */
    unsigned row_height = m->gdc_row_height ? m->gdc_row_height : 1u;
    if(row_height > 1u || m->gdc_doublescan) return 0;
    if(!graphics_pram_active_from(m->gdc_param_ram)) return 0;
    return !graphics_pram_full_width_window_from(m->gdc_param_ram,
                                                  m->gdc_pitch ? m->gdc_pitch : 40u);
}

void pc98_scanout_begin_frame(PC98 *m){
    m->scanout_lines_done = 0;
    m->scanout_valid = 0;
    /* Preserve per-raster state only for partitioned/scrolling displays.
       Canonical 640x400 screens use the frame-latched renderer, matching
       NP2Kai's event-based completed-frame presentation and eliminating the
       false top-line tear seen in VG_MENU. */
    m->scanout_active = (u8)graphics_needs_raster_history(m);
}

static unsigned pc98_scanout_current_line(PC98 *m){
    if(!m->gdc_frame_cycles) return 0;
    u64 rel = m->cpu.cycle_count - m->gdc_frame_start_cycle;
    u32 active = m->gdc_display_active_lines ? m->gdc_display_active_lines : 400u;
    u32 vfp = m->gdc_display_vertical_front_porch;
    u32 vs = m->gdc_display_vertical_sync_width ? m->gdc_display_vertical_sync_width : 8u;
    u32 vbp = m->gdc_display_vertical_back_porch ? m->gdc_display_vertical_back_porch : 25u;
    u32 total = active + vfp + vs + vbp;
    if(total < active + 1u) total = active + 40u;
    u32 raster = (u32)((rel * (u64)total) / m->gdc_frame_cycles);
    if(raster >= active) return PC98_GFX_H;
    if(raster > PC98_GFX_H) return PC98_GFX_H;
    return raster;
}

void pc98_scanout_render_to_current(PC98 *m){
    if(!m->scanout_active) return;
    unsigned target = pc98_scanout_current_line(m);
    if(target > PC98_GFX_H) target = PC98_GFX_H;
    while(m->scanout_lines_done < target){
        render_graphics_line_state(m, m->scanout_lines_done, m->scanout_rgb[m->scanout_lines_done],
                                   m->gdc_param_ram, m->gdc_pitch ? m->gdc_pitch : 40u,
                                   m->gdc_active_display_words ? m->gdc_active_display_words : 80u,
                                   m->gdc_active_display_lines,
                                   m->gdc_row_height ? m->gdc_row_height : 1u,
                                   m->analog_16 ? GRAPHICS_ANALOG
                                                : GRAPHICS_DIGITAL,
                                   m->display_page & 1u, m->gfx_vram, m->palette);
        m->scanout_lines_done++;
    }
}

void pc98_scanout_finish_frame(PC98 *m){
    if(!m->scanout_active){ m->scanout_valid = 0; return; }
    while(m->scanout_lines_done < PC98_GFX_H){
        render_graphics_line_state(m, m->scanout_lines_done, m->scanout_rgb[m->scanout_lines_done],
                                   m->gdc_param_ram, m->gdc_pitch ? m->gdc_pitch : 40u,
                                   m->gdc_active_display_words ? m->gdc_active_display_words : 80u,
                                   m->gdc_active_display_lines,
                                   m->gdc_row_height ? m->gdc_row_height : 1u,
                                   m->analog_16 ? GRAPHICS_ANALOG
                                                : GRAPHICS_DIGITAL,
                                   m->display_page & 1u, m->gfx_vram, m->palette);
        m->scanout_lines_done++;
    }
    m->scanout_valid = 1;
}

/* The eight PC-98 digital text colours are GRB coded in the attribute byte. */
static void text_palette(PC98 *m, u32 out[PC98_TEXT_COLORS]){
    for(unsigned i=0;i<PC98_TEXT_COLORS;i++){
        out[i] = rgb32(m->screen, (i & 2u) ? 15u : 0u, (i & 4u) ? 15u : 0u,
                       (i & 1u) ? 15u : 0u);
    }
}

/* Compose one display line: the graphics planes first, then the character
   layer on top.  The text layer writes every set glyph pixel, so a
   reverse-video cell in colour 0 paints black and masks the graphics
   underneath - the effect VG2 relies on to window its intro CGs. */
static void render_compose_line(PC98 *m, unsigned y, u32 *row,
                                const u32 text_pal[PC98_TEXT_COLORS]){
    if(!m->show_graphics){
        memset(row, 0, sizeof(u32) * PC98_GFX_W);
    } else if(m->scanout_valid){
        memcpy(row, m->scanout_rgb[y], sizeof(u32) * PC98_GFX_W);
    } else {
        render_graphics_line_state(m, (int)y, row, m->gdc_display_param_ram,
                                   m->gdc_display_pitch,
                                   m->gdc_display_active_words,
                                   m->gdc_display_active_lines,
                                   m->gdc_display_row_height,
                                   m->display_analog_16 ? GRAPHICS_ANALOG
                                                        : GRAPHICS_DIGITAL,
                                   m->display_page_latched,
                                   m->gfx_display_vram,
                                   m->display_palette);
    }

    unsigned text_rows = m->system_line_visible ? PC98_GFX_H
                                                : PC98_GFX_H - PC98_TEXT_ROW_HEIGHT;
    if(!m->text_layer_visible || !m->mem || y >= text_rows) return;
    pc98_text_draw_line(&m->text, m->mem + PC98_TEXT_VRAM_CODE,
                        m->mem + PC98_TEXT_VRAM_ATTR, y, row, PC98_GFX_W, text_pal);
}

/* PC-9821 PEGC 256-colour packed-pixel path is active once the DJGPP client
   has switched to 256-colour analog mode and enabled the linear framebuffer. */
int pc98_pegc_active(PC98*m){
    return m->djgpp_mode && (m->pegc_analog & 0x02u) != 0;
}

void pc98_render_pegc(PC98*m){
    SDL_LockSurface(m->screen);
    memset(m->screen->pixels,0,m->screen->h*m->screen->pitch);
    const u8 *fb = m->mem + PEGC_LFB_PHYS;   /* linear 8bpp framebuffer */
    int h = m->pegc_31khz ? 480 : 400;
    if(h > PC98_GFX_H) h = PC98_GFX_H;
    for(int y=0;y<h;y++){
        for(int x=0;x<PC98_GFX_W;x++){
            u8 idx = fb[(u32)y*PC98_GFX_W + (u32)x];
            u32 c = SDL_MapRGB(m->screen->format,
                               m->pegc_pal[idx][0], m->pegc_pal[idx][1], m->pegc_pal[idx][2]);
            if(m->scale==1) putpx(m,x,y,c); else rect(m,x*m->scale,y*m->scale,m->scale,m->scale,c);
        }
    }
    SDL_UnlockSurface(m->screen);
    SDL_Flip(m->screen);
}

void pc98_render(PC98*m){
    if(pc98_pegc_active(m)){ pc98_render_pegc(m); return; }
    u32 text_pal[PC98_TEXT_COLORS];
    u32 row[PC98_GFX_W];
    text_palette(m, text_pal);
    SDL_LockSurface(m->screen);
    unsigned stride = (unsigned)m->screen->pitch / 4u;
    for(unsigned y=0; y<PC98_GFX_H; y++){
        render_compose_line(m, y, row, text_pal);
        if(m->scale == 1){
            /* Unscaled output is one composed line per surface line. */
            memcpy((u32*)m->screen->pixels + (size_t)y*stride, row, sizeof(row));
        } else {
            for(unsigned x=0; x<PC98_GFX_W; x++){
                rect(m,(int)x*m->scale,(int)y*m->scale,m->scale,m->scale,row[x]);
            }
        }
    }
    SDL_UnlockSurface(m->screen);
    SDL_Flip(m->screen);
}
