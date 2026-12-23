#include "pc98/pc98.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    TEST_COLOR = 1,
    TEST_COLOR_2 = 2,
    TEST_RED = 15,
    TEST_GREEN = 15,
    VIEW_LEFT = 160,
    VIEW_TOP = 96,
    SECOND_SAD = 0x2030,
    TEXT_CELL_DOTS = 8,
};

static PC98 *new_machine(void){
    PC98 *m = calloc(1, sizeof(*m));
    if(!m){
        return NULL;
    }

    m->scale = 1;
    m->show_graphics = 1;
    m->gdc_mode1 = PC98_GDC_MODE1_BIOS;
    m->gdc_display_active_words = 40;
    m->display_palette[TEST_COLOR][0] = TEST_RED;
    memset(m->gfx_display_vram[0][0], 0xff,
           sizeof(m->gfx_display_vram[0][0]));
    m->screen = SDL_SetVideoMode(PC98_GFX_W, PC98_GFX_H, 32,
                                 SDL_SWSURFACE);
    if(!m->screen){
        free(m);
        return NULL;
    }

    return m;
}

static int test_full_width(void){
    PC98 *m = new_machine();
    if(!m){
        return 1;
    }

    m->gdc_display_pitch = 80;
    pc98_render(m);

    u32 *pixels = m->screen->pixels;
    u32 left = pixels[0];
    u32 right = pixels[PC98_GFX_W - 1];
    free(m);
    SDL_Quit();

    if(left && right){
        return 0;
    }

    fprintf(stderr, "Full scanout mismatch: left=%08x right=%08x\n",
            left, right);
    return 1;
}

static int test_mode1_rows(void){
    PC98 *m = new_machine();
    if(!m){
        return 1;
    }

    m->gdc_display_pitch = 80;
    pc98_render(m);

    u32 *pixels = m->screen->pixels;
    u32 first = pixels[0];
    u32 second = pixels[PC98_GFX_W];
    free(m);
    SDL_Quit();

    if(first && second){
        return 0;
    }

    fprintf(stderr, "Mode-1 scanout inserted a black raster\n");
    return 1;
}

static int test_mode1_history(void){
    PC98 *m = new_machine();
    if(!m){
        return 1;
    }

    m->gdc_pitch = 40;
    m->gdc_active_display_words = 40;
    m->gdc_param_ram[2] = 0x80;
    m->gdc_param_ram[3] = 0x0c;
    m->palette[TEST_COLOR][0] = TEST_RED;
    memset(m->gfx_vram[0][0], 0xff, sizeof(m->gfx_vram[0][0]));
    m->scanout_active = 1;
    pc98_scanout_finish_frame(m);
    pc98_render(m);

    u32 *pixels = m->screen->pixels;
    u32 second = pixels[(VIEW_TOP + 1) * PC98_GFX_W + VIEW_LEFT];
    free(m);
    SDL_Quit();

    if(second){
        return 0;
    }

    fprintf(stderr, "Mode-1 history inserted a black raster\n");
    return 1;
}

static int test_partition_width(void){
    PC98 *m = new_machine();
    if(!m){
        return 1;
    }

    m->gdc_display_pitch = 40;
    m->gdc_display_param_ram[2] = 0x80;
    m->gdc_display_param_ram[3] = 0x0c;
    pc98_render(m);

    u32 *pixels = m->screen->pixels;
    u32 top_left = pixels[0];
    u32 top_right = pixels[PC98_GFX_W - 1];
    free(m);
    SDL_Quit();

    if(top_left && top_right){
        return 0;
    }

    fprintf(stderr, "Partition scanout was cropped to a viewport\n");
    return 1;
}

static int test_active_lines(void){
    PC98 *m = new_machine();
    if(!m){
        return 1;
    }

    m->gdc_display_pitch = 80;
    m->gdc_display_active_lines = 200;
    pc98_render(m);

    u32 *pixels = m->screen->pixels;
    u32 last_active = pixels[199 * PC98_GFX_W];
    u32 first_blank = pixels[200 * PC98_GFX_W];
    free(m);
    SDL_Quit();

    if(last_active && !first_blank){
        return 0;
    }

    fprintf(stderr, "Graphics exceeded active display lines\n");
    return 1;
}

static int test_digital_planes(void){
    PC98 *m = new_machine();
    if(!m){
        return 1;
    }

    memset(m->gfx_display_vram[0][0], 0,
           sizeof(m->gfx_display_vram[0][0]));
    memset(m->gfx_display_vram[0][3], 0xff,
           sizeof(m->gfx_display_vram[0][3]));
    m->display_palette[8][0] = TEST_RED;
    pc98_render(m);

    u32 pixel = ((u32 *)m->screen->pixels)[0];
    free(m);
    SDL_Quit();

    if(!pixel){
        return 0;
    }

    fprintf(stderr, "Digital mode rendered the intensity plane\n");
    return 1;
}

static int test_partition_boundary(void){
    PC98 *m = new_machine();
    if(!m){
        return 1;
    }

    m->gdc_display_pitch = 80;
    m->gdc_display_param_ram[2] = 0x10;
    m->gdc_display_param_ram[3] = 0x06;
    m->gdc_display_param_ram[4] = (u8)SECOND_SAD;
    m->gdc_display_param_ram[5] = (u8)(SECOND_SAD >> 8);
    m->gdc_display_param_ram[6] = 0xf0;
    m->gdc_display_param_ram[7] = 0x12;
    m->display_palette[TEST_COLOR_2][1] = TEST_GREEN;
    memset(m->gfx_display_vram[0][0], 0,
           sizeof(m->gfx_display_vram[0][0]));
    memset(m->gfx_display_vram[0][1] + SECOND_SAD * 2u, 0xff,
           PC98_GFX_PLANE_STRIDE - SECOND_SAD * 2u);
    pc98_render(m);

    u32 *pixels = m->screen->pixels;
    u32 before = pixels[96 * PC98_GFX_W];
    u32 actual = pixels[97 * PC98_GFX_W];
    u32 expected = SDL_MapRGB(m->screen->format, 0, 0xff, 0);
    free(m);
    SDL_Quit();

    if(!before && actual == expected){
        return 0;
    }

    fprintf(stderr, "Partition boundary moved from raster 97\n");
    return 1;
}

/* A reverse-video cell in colour 0 must paint the whole cell black, masking
   the graphics layer underneath.  VG2's intro windows its CGs that way. */
static int test_text_reverse_mask(void){
    PC98 *m = new_machine();
    if(!m){
        return 1;
    }

    m->gdc_display_pitch = 80;
    m->text_layer_visible = 1;
    pc98_text_reset(&m->text);
    m->mem = calloc(1, PC98_MEM_SIZE);
    if(!m->mem){
        free(m);
        return 1;
    }
    m->mem[PC98_TEXT_VRAM_CODE] = ' ';
    m->mem[PC98_TEXT_VRAM_ATTR] = PC98_TATTR_VISIBLE | PC98_TATTR_REVERSE;

    pc98_render(m);

    u32 *pixels = m->screen->pixels;
    u32 masked = pixels[0];
    u32 uncovered = pixels[TEXT_CELL_DOTS];
    free(m->mem);
    free(m);
    SDL_Quit();

    if(!masked && uncovered){
        return 0;
    }

    fprintf(stderr, "Reverse-video mask failed: masked=%08x next=%08x\n",
            masked, uncovered);
    return 1;
}

/* Row 25 belongs to the program once the function keys are hidden: Rusty
   masks the picture there with black cells. */
static int test_bottom_row_mask(void){
    enum { BOTTOM_CELL = (PC98_TEXT_ROWS - 1) * PC98_TEXT_COLS * 2 };
    PC98 *m = new_machine();
    if(!m){
        return 1;
    }

    m->gdc_display_pitch = 80;
    m->text_layer_visible = 1;
    pc98_text_reset(&m->text);
    m->mem = calloc(1, PC98_MEM_SIZE);
    if(!m->mem){
        free(m);
        return 1;
    }
    m->mem[PC98_TEXT_VRAM_CODE + BOTTOM_CELL] = ' ';
    m->mem[PC98_TEXT_VRAM_ATTR + BOTTOM_CELL] = PC98_TATTR_VISIBLE | PC98_TATTR_REVERSE;

    pc98_render(m);

    u32 *line = (u32 *)m->screen->pixels + (PC98_GFX_H - 1) * PC98_GFX_W;
    u32 masked = line[0];
    u32 uncovered = line[TEXT_CELL_DOTS];
    free(m->mem);
    free(m);
    SDL_Quit();

    if(!masked && uncovered){
        return 0;
    }

    fprintf(stderr, "Bottom row mask failed: masked=%08x next=%08x\n",
            masked, uncovered);
    return 1;
}

int main(void){
    if(test_bottom_row_mask()){
        return 1;
    }

    if(test_full_width()){
        return 1;
    }

    if(test_mode1_rows()){
        return 1;
    }

    if(test_mode1_history()){
        return 1;
    }

    if(test_partition_width()){
        return 1;
    }

    if(test_active_lines()){
        return 1;
    }

    if(test_digital_planes()){
        return 1;
    }

    if(test_text_reverse_mask()){
        return 1;
    }

    return test_partition_boundary();
}
