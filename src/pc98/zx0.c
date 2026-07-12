#include "pc98/pc98.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const u8 *src;
    size_t size;
    size_t pos;
    int bit_mask;
    int bit_value;
    int backtrack;
    int last_byte;
} ZX0Reader;

static int zx0_read_byte(ZX0Reader *r){
    if(r->pos >= r->size) return -1;
    r->last_byte = r->src[r->pos++];
    return r->last_byte;
}

static int zx0_read_bit(ZX0Reader *r){
    if(r->backtrack){ r->backtrack = 0; return r->last_byte & 1; }
    r->bit_mask >>= 1;
    if(r->bit_mask == 0){
        r->bit_mask = 128;
        r->bit_value = zx0_read_byte(r);
        if(r->bit_value < 0) return -1;
    }
    return (r->bit_value & r->bit_mask) ? 1 : 0;
}

static int zx0_elias(ZX0Reader *r, int inverted){
    int value = 1;
    int b;
    while((b = zx0_read_bit(r)) == 0){
        int data = zx0_read_bit(r);
        if(data < 0) return -1;
        value = (value << 1) | (data ^ inverted);
        if(value > 1<<24) return -1;
    }
    return b < 0 ? -1 : value;
}

static int zx0_copy_from(u8 *out, size_t out_len, size_t *op, int offset, int length){
    if(offset <= 0 || (size_t)offset > *op) return 0;
    while(length-- > 0){
        if(*op >= out_len) return 0;
        out[*op] = out[*op - (size_t)offset];
        (*op)++;
    }
    return 1;
}

static int zx0_decompress(const u8 *src, size_t src_len, u8 *out, size_t out_len, size_t *actual){
    ZX0Reader r;
    memset(&r, 0, sizeof(r));
    r.src = src; r.size = src_len;
    int last_offset = 1;
    size_t op = 0;
    enum { COPY_LITERALS, COPY_LAST, COPY_NEW } state = COPY_LITERALS;

    for(;;){
        if(state == COPY_LITERALS){
            int length = zx0_elias(&r, 0);
            if(length < 0) return 0;
            for(int i=0;i<length;i++){
                int v = zx0_read_byte(&r);
                if(v < 0 || op >= out_len) return 0;
                out[op++] = (u8)v;
            }
            int bit = zx0_read_bit(&r);
            if(bit < 0) return 0;
            state = bit ? COPY_NEW : COPY_LAST;
        } else if(state == COPY_LAST){
            int length = zx0_elias(&r, 0);
            if(length < 0 || !zx0_copy_from(out, out_len, &op, last_offset, length)) return 0;
            int bit = zx0_read_bit(&r);
            if(bit < 0) return 0;
            state = bit ? COPY_NEW : COPY_LITERALS;
        } else {
            last_offset = zx0_elias(&r, 1); /* v2/default ZX0; not classic v1 */
            if(last_offset < 0) return 0;
            if(last_offset == 256){ *actual = op; return 1; }
            int lb = zx0_read_byte(&r);
            if(lb < 0) return 0;
            last_offset = last_offset * 128 - (lb >> 1);
            r.backtrack = 1;
            int length = zx0_elias(&r, 0);
            if(length < 0 || !zx0_copy_from(out, out_len, &op, last_offset, length + 1)) return 0;
            int bit = zx0_read_bit(&r);
            if(bit < 0) return 0;
            state = bit ? COPY_NEW : COPY_LITERALS;
        }
    }
}

static void set_pc98_default_palette(PC98 *m){
    static const u8 pal[16][3] = {
        {0,0,0},{0,0,10},{10,0,0},{10,0,10},{0,10,0},{0,10,10},{10,5,0},{10,10,10},
        {5,5,5},{5,5,15},{15,5,5},{15,5,15},{5,15,5},{5,15,15},{15,15,5},{15,15,15}
    };
    memcpy(m->palette, pal, sizeof(pal));
}


static void blit_640x400_1bpp_planar(PC98 *m, const u8 *raw){
    /* Several project assets, including TITLE.ZX0 and BPF.ZX0, decompress to
       one native 640x400 PC-98 bitplane: 640/8*400 = 32000 bytes.  For the
       host preview, mirror that bitplane into all four colour planes so the
       picture appears as white line art instead of a single low-intensity
       palette bit. */
    for(int p=0;p<4;p++) memcpy(m->gfx_planes[p], raw, PC98_GFX_PLANE_BYTES);
}

static void blit_640x400_planar(PC98 *m, const u8 *raw){
    /* PC-9801 16-colour graphics VRAM is four bitplanes.  A native
       640x400 image is 640/8*400 = 32000 bytes per plane, 128000 total.
       The previous version treated TITLE.ZX0 as 320x200 and scaled it,
       which corrupts native PC-98 title art. */
    memcpy(m->gfx_planes[0], raw + PC98_GFX_PLANE_BYTES * 0, PC98_GFX_PLANE_BYTES);
    memcpy(m->gfx_planes[1], raw + PC98_GFX_PLANE_BYTES * 1, PC98_GFX_PLANE_BYTES);
    memcpy(m->gfx_planes[2], raw + PC98_GFX_PLANE_BYTES * 2, PC98_GFX_PLANE_BYTES);
    memcpy(m->gfx_planes[3], raw + PC98_GFX_PLANE_BYTES * 3, PC98_GFX_PLANE_BYTES);
}

int pc98_load_zx0_picture(PC98 *m, const char *name){
    char path[1024];
    snprintf(path, sizeof(path), "%s/%s", m->asset_dir[0] ? m->asset_dir : ".", name);
    FILE *f = fopen(path, "rb");
    if(!f){
        snprintf(path, sizeof(path), "%s", name);
        f = fopen(path, "rb");
    }
    if(!f) return 0;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if(sz <= 0){ fclose(f); return 0; }
    u8 *packed = (u8*)malloc((size_t)sz);
    u8 *raw = (u8*)calloc(1, PC98_GFX_PLANE_BYTES * 4);
    if(!packed || !raw){ fclose(f); free(packed); free(raw); return 0; }
    size_t got = fread(packed, 1, (size_t)sz, f);
    fclose(f);
    size_t out_len = 0;
    int dec_ok = (got == (size_t)sz) && zx0_decompress(packed, got, raw, PC98_GFX_PLANE_BYTES * 4, &out_len);
    int ok = 0;
    if(dec_ok && out_len == PC98_GFX_PLANE_BYTES * 4){
        set_pc98_default_palette(m);
        blit_640x400_planar(m, raw);
        fprintf(stderr, "loaded %s as native 640x400 4-plane PC-98 image (%zu bytes)\n", name, out_len);
        ok = 1;
    } else if(dec_ok && out_len == PC98_GFX_PLANE_BYTES){
        set_pc98_default_palette(m);
        blit_640x400_1bpp_planar(m, raw);
        fprintf(stderr, "loaded %s as native 640x400 1-plane PC-98 image (%zu bytes)\n", name, out_len);
        ok = 1;
    } else {
        fprintf(stderr, "failed to load %s as native 640x400 PC-98 image (decompressed %zu bytes)\n", name, out_len);
    }
    free(packed); free(raw);
    return ok;
}
