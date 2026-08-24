#include "pc98/pc98.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    TEST_COLOR = 1,
    TEST_RED = 15,
};

static int test_scroll_width(void){
    PC98 *m = calloc(1, sizeof(*m));
    if(!m){
        return 1;
    }

    m->scale = 1;
    m->show_graphics = 1;
    m->gdc_mode1 = PC98_GDC_MODE1_BIOS;
    m->gdc_display_pitch = 80;
    m->gdc_display_active_words = 40;
    m->gdc_display_param_ram[0] = 0x76;
    m->gdc_display_param_ram[1] = 0x2f;
    m->gdc_display_param_ram[2] = 0x10;
    m->gdc_display_param_ram[3] = 0x46;
    m->display_palette[TEST_COLOR][0] = TEST_RED;
    memset(m->gfx_display_vram[0][0], 0xff,
           sizeof(m->gfx_display_vram[0][0]));
    m->screen = SDL_SetVideoMode(PC98_GFX_W, PC98_GFX_H, 32,
                                 SDL_SWSURFACE);
    if(!m->screen){
        free(m);
        return 1;
    }

    pc98_render(m);

    u32 *pixels = m->screen->pixels;
    u32 left = pixels[0];
    u32 right = pixels[PC98_GFX_W - 1];
    u32 skipped = pixels[PC98_GFX_W];
    free(m);
    SDL_Quit();

    if(left && right && !skipped){
        return 0;
    }

    fprintf(stderr,
            "SCROLL scanout mismatch: left=%08x right=%08x skipped=%08x\n",
            left, right, skipped);
    return 1;
}

int main(void){
    return test_scroll_width();
}
