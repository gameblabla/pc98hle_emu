#include "pc98/pc98.h"
#include <string.h>
#include <stdlib.h>

static const char *glyph5x7(unsigned ch){
    switch(ch){
    case 'A': return "01110""10001""10001""11111""10001""10001""10001";
    case 'B': return "11110""10001""10001""11110""10001""10001""11110";
    case 'C': return "01111""10000""10000""10000""10000""10000""01111";
    case 'D': return "11110""10001""10001""10001""10001""10001""11110";
    case 'E': return "11111""10000""10000""11110""10000""10000""11111";
    case 'F': return "11111""10000""10000""11110""10000""10000""10000";
    case 'G': return "01111""10000""10000""10011""10001""10001""01111";
    case 'H': return "10001""10001""10001""11111""10001""10001""10001";
    case 'I': return "11111""00100""00100""00100""00100""00100""11111";
    case 'J': return "00111""00010""00010""00010""00010""10010""01100";
    case 'K': return "10001""10010""10100""11000""10100""10010""10001";
    case 'L': return "10000""10000""10000""10000""10000""10000""11111";
    case 'M': return "10001""11011""10101""10101""10001""10001""10001";
    case 'N': return "10001""11001""10101""10011""10001""10001""10001";
    case 'O': return "01110""10001""10001""10001""10001""10001""01110";
    case 'P': return "11110""10001""10001""11110""10000""10000""10000";
    case 'Q': return "01110""10001""10001""10001""10101""10010""01101";
    case 'R': return "11110""10001""10001""11110""10100""10010""10001";
    case 'S': return "01111""10000""10000""01110""00001""00001""11110";
    case 'T': return "11111""00100""00100""00100""00100""00100""00100";
    case 'U': return "10001""10001""10001""10001""10001""10001""01110";
    case 'V': return "10001""10001""10001""10001""10001""01010""00100";
    case 'W': return "10001""10001""10001""10101""10101""10101""01010";
    case 'X': return "10001""10001""01010""00100""01010""10001""10001";
    case 'Y': return "10001""10001""01010""00100""00100""00100""00100";
    case 'Z': return "11111""00001""00010""00100""01000""10000""11111";
    case '0': return "01110""10001""10011""10101""11001""10001""01110";
    case '1': return "00100""01100""00100""00100""00100""00100""01110";
    case '2': return "01110""10001""00001""00010""00100""01000""11111";
    case '3': return "11110""00001""00001""01110""00001""00001""11110";
    case '4': return "00010""00110""01010""10010""11111""00010""00010";
    case '5': return "11111""10000""10000""11110""00001""00001""11110";
    case '6': return "01110""10000""10000""11110""10001""10001""01110";
    case '7': return "11111""00001""00010""00100""01000""01000""01000";
    case '8': return "01110""10001""10001""01110""10001""10001""01110";
    case '9': return "01110""10001""10001""01111""00001""00001""01110";
    case '-': return "00000""00000""00000""11111""00000""00000""00000";
    case ':': return "00000""00100""00100""00000""00100""00100""00000";
    case '.': return "00000""00000""00000""00000""00000""01100""01100";
    case '/': return "00001""00010""00010""00100""01000""01000""10000";
    default: return "00000""00000""00000""00000""00000""00000""00000";
    }
}

static u32 rgb32(SDL_Surface *s, u8 r4,u8 g4,u8 b4){ return SDL_MapRGB(s->format,(r4<<4)|r4,(g4<<4)|g4,(b4<<4)|b4); }
static void putpx(PC98 *m,int x,int y,u32 c){ if(x<0||y<0||x>=PC98_GFX_W*m->scale||y>=PC98_GFX_H*m->scale)return; ((u32*)m->screen->pixels)[y*(m->screen->pitch/4)+x]=c; }
static void rect(PC98*m,int x,int y,int w,int h,u32 c){ for(int yy=0;yy<h;yy++) for(int xx=0;xx<w;xx++) putpx(m,x+xx,y+yy,c); }

static unsigned graphics_partition_start(PC98 *m, unsigned part){
    unsigned base = (part & 3u) * 4u;
    unsigned sad = (unsigned)m->gdc_display_param_ram[base + 0]
                 | ((unsigned)m->gdc_display_param_ram[base + 1] << 8)
                 | (((unsigned)m->gdc_display_param_ram[base + 2] & 0x03u) << 16);
    return sad & 0x3fffu;
}

static unsigned graphics_partition_lines(PC98 *m, unsigned part){
    unsigned base = (part & 3u) * 4u;
    unsigned n = ((unsigned)m->gdc_display_param_ram[base + 2] >> 4)
               | (((unsigned)m->gdc_display_param_ram[base + 3] & 0x3fu) << 4);
    return n ? n : 0x400u;
}

static unsigned graphics_partition_step(PC98 *m, unsigned part){
    unsigned pitch = m->gdc_display_pitch ? m->gdc_display_pitch : 40u;
    unsigned base = (part & 3u) * 4u;
    int im = (m->gdc_display_param_ram[base + 3] & 0x40u) != 0;
    /* NP2Kai makegrph.c converts SAD from words to bytes, then advances by
       PITCH bytes when IM=1 and by PITCH*2 bytes when IM=0.  This renderer
       keeps SAD in words, so the equivalent increments are PITCH/2 and
       PITCH words respectively.  Do not force pitch 80 to IM=1 semantics. */
    unsigned step = im ? (pitch >> 1u) : pitch;
    return step ? step : 1u;
}

static int graphics_pram_active(PC98 *m){
    for(unsigned i=0;i<16;i++) if(m->gdc_display_param_ram[i]) return 1;
    return 0;
}

static int graphics_pram_full_width_window(PC98 *m){
    /* A canonical 640x400 GDC setup is identified by its display geometry,
       not by PITCH.  PITCH is measured in words: VG_MENU legitimately uses
       PITCH=40 (80 bytes per raster), while the attract renderer often uses
       PITCH=80 for page/partition effects.  The old pitch>=80 test therefore
       misclassified the title menu as a centred 320x200 image and displayed
       only the left half of every raster. */
    return graphics_partition_start(m, 0) == 0u && graphics_partition_lines(m, 0) >= 400u;
}

static int graphics_looks_320x200(PC98 *m){
    /* CSRFORM LR>1 is the PC-98 200-line/double-scan graphics mode.  NP2Kai
       still scans a 640-pixel line and advances the source address only once
       per LR output rasters.  It is not VG2's native centred 320x200 CG mode,
       even when SCROLL RAM contains multiple partitions. */
    if(m->gdc_display_doublescan || m->gdc_display_row_height > 1u) return 0;
    if(graphics_pram_active(m)) return !graphics_pram_full_width_window(m);
    /* With no programmed partitions, the reset/canonical scanout is full
       width.  VG2's centred CG path always installs non-canonical partitions. */
    return 0;
}

static unsigned graphics_centered_raster_phase(PC98 *m){
    /* The HLE composes the slave-GDC 320x200 active window at y=96 because it
       does not yet emulate the master/slave GDC viewport relationship.  When
       the first partition ends at raster 97, direct mapping would expose its
       final raster as a one-line sliver above the new image.  Snap only this
       one-raster boundary case to the viewport edge.  Other boundaries (96,
       296, etc.) are already aligned and must not receive the old unconditional
       +1 offset, which caused the frame-2900 bottom overrun. */
    return graphics_partition_lines(m, 0) == 97u ? 1u : 0u;
}

static void render_graphics(PC98*m){
    u8 (*page)[PC98_GFX_PLANE_STRIDE] = m->gfx_display_vram[m->display_page_latched & 1u];
    unsigned pitch_words = m->gdc_display_pitch ? m->gdc_display_pitch : 40u;
    int centered_320x200 = graphics_looks_320x200(m);
    /* VG2 alternates between 640x400 title/text graphics and 320x200 CG
       images.  The CG frames are not hardware-doubled; reference capture shows
       them as a native 320x200 image centered in the 640x400 PC-98 frame.
       Earlier code doubled those buffers to 640x400, which made the girls fill
       the screen and also forced broad heuristics that clipped interstitial
       text.  For the 320x200 case, consume the first 40 source bytes of each
       80-byte scanline and place them at (160,96) without scaling. */
    /* Match the DOSBox-X/uPD7220 scanout model more closely: display
       partition RAM is honored even in VG2's centered 320x200 CG mode.
       The previous centered path forced SAD=0, which displayed final CGs
       acceptably but dropped or corrupted transition frames whose PRAM
       scrolls between source addresses. */
    int use_pram = graphics_pram_active(m);
    /* The uPD7220 active-display value is in 16-pixel words, while each
       planar VRAM byte carries 8 pixels.  Convert words to bytes for scanout.
       Treating the register as a byte count truncated normal 640-pixel modes
       to 320 pixels whenever software programmed the canonical value 40. */
    unsigned active_words = m->gdc_display_active_words ? m->gdc_display_active_words : 40u;
    unsigned active_bytes = active_words * 2u;
    if(active_bytes > 80u) active_bytes = 80u;
    unsigned blocks = centered_320x200 ? 40u : active_bytes;
    unsigned x_origin = centered_320x200 ? ((PC98_GFX_W - 320u) / 2u) : 0u;
    unsigned y_origin = centered_320x200 ? 96u : 0u;
    unsigned part = 0, part_line = 0;
    unsigned sad = use_pram ? graphics_partition_start(m, part) : 0;
    unsigned lines = use_pram ? graphics_partition_lines(m, part) : 0x400u;
    unsigned step_words = use_pram ? graphics_partition_step(m, part)
                                   : (centered_320x200 ? 40u : pitch_words);

    for(int y=0;y<PC98_GFX_H;y++){
        if(centered_320x200 && ((unsigned)y < y_origin || (unsigned)y >= y_origin + 200u))
            continue;
        /* GDC partition lengths are counted directly in output rasters.
           Do not add a synthetic one-line phase for centered VG2 windows:
           it crosses the partition boundary one raster early and exposes the
           first line beyond a 200-line source image at the bottom edge. */
        unsigned gdc_y = use_pram
                       ? (unsigned)y + (centered_320x200 ? graphics_centered_raster_phase(m) : 0u)
                       : (centered_320x200 ? (unsigned)y - y_origin : (unsigned)y);
        while(use_pram && gdc_y >= part_line + lines){
            part_line += lines;
            part = (part + 1u) & 3u;
            sad = graphics_partition_start(m, part);
            lines = graphics_partition_lines(m, part);
            step_words = graphics_partition_step(m, part);
            if(!lines) lines = 0x400u;
        }
        unsigned local_line = gdc_y - part_line;
        unsigned row_height = m->gdc_display_row_height ? m->gdc_display_row_height : 1u;
        unsigned source_line = local_line / row_height;
        unsigned scan_sad = sad;
        if(centered_320x200){
            unsigned pw = step_words ? step_words : 40u;
            scan_sad -= scan_sad % pw;
        }
        for(unsigned xb=0; xb<blocks; xb++){
            unsigned idx = (((scan_sad + source_line * step_words) << 1) + xb) & (PC98_GFX_PLANE_STRIDE - 1u);
            /* PC-9801 graphics VRAM is planar: blue, red, green, intensity. */
            u8 p0=page[0][idx];
            u8 p1=page[1][idx];
            u8 p2=page[2][idx];
            u8 p3=page[3][idx];
            for(int b=0;b<8;b++){
                int bit=7-b;
                u8 ci=((p0>>bit)&1)|(((p1>>bit)&1)<<1)|(((p2>>bit)&1)<<2)|(((p3>>bit)&1)<<3);
                u32 c=rgb32(m->screen,m->display_palette[ci][0],m->display_palette[ci][1],m->display_palette[ci][2]);
                unsigned x = x_origin + xb*8u + (unsigned)b;
                rect(m,(int)(x*m->scale),y*m->scale,m->scale,m->scale,c);
            }
        }
    }
}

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

static int graphics_looks_320x200_from(const u8 pram[16], unsigned pitch,
                                           unsigned row_height){
    (void)pitch;
    if(row_height > 1u) return 0;
    if(graphics_pram_active_from(pram)) return !graphics_pram_full_width_window_from(pram,pitch);
    return 0;
}

static unsigned graphics_centered_raster_phase_from(const u8 pram[16]){
    return graphics_partition_lines_from(pram, 0) == 97u ? 1u : 0u;
}

static void render_graphics_line_state(PC98 *m, int y, u32 *dst,
                                       const u8 pram[16], unsigned pitch,
                                       unsigned active_words,
                                       unsigned row_height,
                                       u8 page_no,
                                       u8 vram[2][4][PC98_GFX_PLANE_STRIDE],
                                       u8 pal[16][3]){
    for(unsigned x=0;x<PC98_GFX_W;x++) dst[x]=rgb32(m->screen,0,0,0);
    if(!m->show_graphics) return;
    u8 (*page)[PC98_GFX_PLANE_STRIDE] = vram[page_no & 1u];
    if(row_height == 0u) row_height = 1u;
    int centered_320x200 = graphics_looks_320x200_from(pram,pitch,row_height);
    int use_pram = graphics_pram_active_from(pram);
    if(active_words == 0) active_words = 40u;
    unsigned active_bytes = active_words * 2u;
    if(active_bytes > 80u) active_bytes = 80u;
    unsigned blocks = centered_320x200 ? 40u : active_bytes;
    unsigned x_origin = centered_320x200 ? ((PC98_GFX_W - 320u) / 2u) : 0u;
    unsigned y_origin = centered_320x200 ? 96u : 0u;
    if(centered_320x200 && ((unsigned)y < y_origin || (unsigned)y >= y_origin + 200u)) return;

    unsigned gdc_y = use_pram
                   ? (unsigned)y + (centered_320x200 ? graphics_centered_raster_phase_from(pram) : 0u)
                   : (centered_320x200 ? (unsigned)y - y_origin : (unsigned)y);
    unsigned part = 0, part_line = 0;
    unsigned sad = use_pram ? graphics_partition_start_from(pram, part) : 0u;
    unsigned lines = use_pram ? graphics_partition_lines_from(pram, part) : 0x400u;
    unsigned step_words = use_pram ? graphics_partition_step_from(pram, pitch, part)
                                   : (centered_320x200 ? 40u : (pitch ? pitch : 40u));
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
    unsigned scan_sad = sad;
    if(centered_320x200){
        unsigned pw = step_words ? step_words : 40u;
        scan_sad -= scan_sad % pw;
    }
    for(unsigned xb=0; xb<blocks; xb++){
        unsigned idx = (((scan_sad + source_line * step_words) << 1) + xb) & (PC98_GFX_PLANE_STRIDE - 1u);
        u8 p0=page[0][idx], p1=page[1][idx], p2=page[2][idx], p3=page[3][idx];
        for(int b=0;b<8;b++){
            int bit=7-b;
            u8 ci=((p0>>bit)&1)|(((p1>>bit)&1)<<1)|(((p2>>bit)&1)<<2)|(((p3>>bit)&1)<<3);
            unsigned x = x_origin + xb*8u + (unsigned)b;
            if(x < PC98_GFX_W) dst[x]=rgb32(m->screen,pal[ci][0],pal[ci][1],pal[ci][2]);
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
                                   m->gdc_row_height ? m->gdc_row_height : 1u,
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
                                   m->gdc_row_height ? m->gdc_row_height : 1u,
                                   m->display_page & 1u, m->gfx_vram, m->palette);
        m->scanout_lines_done++;
    }
    m->scanout_valid = 1;
}

static void render_text(PC98*m){
    if(!m->text_layer_visible) return;
    u32 fg=rgb32(m->screen,15,15,15), shadow=rgb32(m->screen,0,0,0), cur=rgb32(m->screen,15,15,0);
    int rows = m->system_line_visible ? PC98_TEXT_ROWS : (PC98_TEXT_ROWS - 1);
    for(int y=0;y<rows;y++) for(int x=0;x<PC98_TEXT_COLS;x++){
        u32 cell = 0xA0000u + (u32)(y * PC98_TEXT_COLS + x) * 2u;
        unsigned ch = m->mem ? m->mem[cell] : m->text_ch[y][x];
        if(ch == 0) ch = ' ';
        if(ch>='a'&&ch<='z') ch-=32; const char *g=glyph5x7(ch);
        for(int row=0;row<7;row++) for(int col=0;col<5;col++) if(g[row*5+col]=='1'){
            int px=x*8+col+1, py=y*16+row*2+1; rect(m,(px+1)*m->scale,(py+1)*m->scale,m->scale,2*m->scale,shadow); rect(m,px*m->scale,py*m->scale,m->scale,2*m->scale,fg);
        }
    }
    /* The text cursor belongs to the text display.  VG2 leaves the text
       layer state mostly idle while the graphics GDC is presenting the intro
       images; drawing our synthetic cursor over graphics produces the stray
       yellow dash visible on title/text cards. */
    if(!m->show_graphics && m->cursor_visible && m->cursor_y >= 0 && m->cursor_y < rows)
        rect(m,m->cursor_x*8*m->scale,(m->cursor_y*16+14)*m->scale,8*m->scale,2*m->scale,cur);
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
    SDL_LockSurface(m->screen);
    memset(m->screen->pixels,0,m->screen->h*m->screen->pitch);
    if(m->show_graphics){
        if(m->scanout_valid){
            for(int y=0;y<PC98_GFX_H;y++){
                for(int x=0;x<PC98_GFX_W;x++){
                    u32 c=m->scanout_rgb[y][x];
                    rect(m,x*m->scale,y*m->scale,m->scale,m->scale,c);
                }
            }
        } else render_graphics(m);
    }
    render_text(m);
    SDL_UnlockSurface(m->screen);
    SDL_Flip(m->screen);
}
