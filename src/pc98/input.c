#include "pc98/pc98.h"
#include <string.h>

/* PC-98 BIOS keyboard state lives at physical 052Ah.  The ROM keyboard
   IRQ handler indexes it by scan-code bits 6:3 and uses bits 2:0 as the
   mask.  VG2 reads this bitmap directly instead of using INT 18h AH=04h. */
#define PC98_BIOS_KEY_BITMAP 0x052Au
#define PC98_BIOS_KEY_BYTES  16u

void pc98_set_keycode(PC98 *m, u8 keycode, int down){
    u32 index = (u32)((keycode >> 3) & 0x0f);
    u8 mask = (u8)(1u << (keycode & 7));
    u32 addr = PC98_BIOS_KEY_BITMAP + index;
    if(addr >= PC98_MEM_SIZE) return;
    if(down) m->mem[addr] |= mask;
    else m->mem[addr] &= (u8)~mask;
}

void pc98_poll_input(PC98 *m){
    SDL_Event e;
    memset(m->key_groups, 0, sizeof(m->key_groups));
    memset(m->mem + PC98_BIOS_KEY_BITMAP, 0, PC98_BIOS_KEY_BYTES);
    Uint8 *keys = SDL_GetKeyState(NULL);
    if(!keys){ /* keyboard state not yet available (e.g. headless/dummy) */
        while(SDL_PollEvent(&e)) if(e.type == SDL_QUIT) m->running = 0;
        return;
    }

    if(keys[SDLK_ESCAPE]){ m->key_groups[0] |= 0x01; pc98_set_keycode(m,0x00,1); }
    if(keys[SDLK_1])     { m->key_groups[0] |= 0x02; pc98_set_keycode(m,0x01,1); }
    if(keys[SDLK_2])     { m->key_groups[0] |= 0x04; pc98_set_keycode(m,0x02,1); }
    if(keys[SDLK_3])     { m->key_groups[0] |= 0x08; pc98_set_keycode(m,0x03,1); }
    if(keys[SDLK_0])     { m->key_groups[1] |= 0x01; pc98_set_keycode(m,0x0a,1); }
    if(keys[SDLK_w])     { m->key_groups[2] |= 0x01; pc98_set_keycode(m,0x11,1); }
    if(keys[SDLK_RETURN]){ m->key_groups[3] |= 0x01; pc98_set_keycode(m,0x1c,1); }
    if(keys[SDLK_s])     { m->key_groups[3] |= 0x02; pc98_set_keycode(m,0x1e,1); }
    if(keys[SDLK_a])     { m->key_groups[3] |= 0x04; pc98_set_keycode(m,0x1d,1); }
    if(keys[SDLK_d])     { m->key_groups[3] |= 0x08; pc98_set_keycode(m,0x1f,1); }
    /* Native VG/VG2 player-one keyboard layout.  These must be represented
       in the BIOS bitmap because the game scans 052Ah directly. */
    if(keys[SDLK_t])     { pc98_set_keycode(m,0x14,1); }
    if(keys[SDLK_f])     { pc98_set_keycode(m,0x20,1); }
    if(keys[SDLK_h])     { pc98_set_keycode(m,0x22,1); }
    if(keys[SDLK_b])     { pc98_set_keycode(m,0x2d,1); }
    if(keys[SDLK_z])     { pc98_set_keycode(m,0x29,1); }
    if(keys[SDLK_x])     { pc98_set_keycode(m,0x2a,1); }
    if(keys[SDLK_KP8])   { pc98_set_keycode(m,0x43,1); }
    if(keys[SDLK_KP4])   { pc98_set_keycode(m,0x46,1); }
    if(keys[SDLK_KP2])   { pc98_set_keycode(m,0x4b,1); }
    if(keys[SDLK_KP6])   { pc98_set_keycode(m,0x48,1); }
    if(keys[SDLK_SPACE]) { m->key_groups[6] |= 0x01; pc98_set_keycode(m,0x34,1); }
    if(keys[SDLK_DOWN])  { m->key_groups[7] |= 0x01; pc98_set_keycode(m,0x3d,1); }
    if(keys[SDLK_UP])    { m->key_groups[7] |= 0x02; pc98_set_keycode(m,0x3a,1); }
    if(keys[SDLK_LEFT])  { m->key_groups[7] |= 0x04; pc98_set_keycode(m,0x3b,1); }
    if(keys[SDLK_RIGHT]) { m->key_groups[7] |= 0x08; pc98_set_keycode(m,0x3c,1); }

    while(SDL_PollEvent(&e)){
        if(e.type == SDL_QUIT) m->running = 0;
        if(e.type == SDL_KEYDOWN){
            if(e.key.keysym.sym == SDLK_ESCAPE) m->running = 0;
            if(e.key.keysym.unicode) m->last_key_ascii = (u8)e.key.keysym.unicode;
            else if(e.key.keysym.sym == SDLK_RETURN) m->last_key_ascii = '\r';
        }
    }
}
