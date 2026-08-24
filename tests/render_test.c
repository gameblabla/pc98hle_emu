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
    VIEW_WIDTH = 320,
    VIEW_HEIGHT = 200,
    SECOND_SAD = 0x2030,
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

static int test_centered_width(void){
    PC98 *m = new_machine();
    if(!m){
        return 1;
    }

    m->gdc_display_pitch = 40;
    m->gdc_display_param_ram[2] = 0x80;
    m->gdc_display_param_ram[3] = 0x0c;
    pc98_render(m);

    u32 *pixels = m->screen->pixels;
    u32 outside_left = pixels[VIEW_TOP * PC98_GFX_W + VIEW_LEFT - 1];
    u32 inside_left = pixels[VIEW_TOP * PC98_GFX_W + VIEW_LEFT];
    u32 inside_right = pixels[VIEW_TOP * PC98_GFX_W + VIEW_LEFT + VIEW_WIDTH - 1];
    u32 outside_right = pixels[VIEW_TOP * PC98_GFX_W + VIEW_LEFT + VIEW_WIDTH];
    u32 outside_top = pixels[(VIEW_TOP - 1) * PC98_GFX_W + VIEW_LEFT];
    u32 outside_bottom = pixels[(VIEW_TOP + VIEW_HEIGHT) * PC98_GFX_W + VIEW_LEFT];
    free(m);
    SDL_Quit();

    if(!outside_left && inside_left && inside_right && !outside_right &&
       !outside_top && !outside_bottom){
        return 0;
    }

    fprintf(stderr, "Centered scanout leaked outside its viewport\n");
    return 1;
}

static int test_centered_boundary(void){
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
    u32 actual = pixels[VIEW_TOP * PC98_GFX_W + VIEW_LEFT];
    u32 expected = SDL_MapRGB(m->screen->format, 0, 0xff, 0);
    free(m);
    SDL_Quit();

    if(actual == expected){
        return 0;
    }

    fprintf(stderr, "Centered partition left a one-raster sliver\n");
    return 1;
}

int main(void){
    if(test_full_width()){
        return 1;
    }

    if(test_mode1_rows()){
        return 1;
    }

    if(test_mode1_history()){
        return 1;
    }

    if(test_centered_width()){
        return 1;
    }

    return test_centered_boundary();
}
