#include <SDL/SDL.h>

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>

static char g_sdl_error[256];
static struct timeval g_start_time;
static int g_started;
static SDL_Surface* g_screen;
static Uint8 g_keys[512];

static void set_error(const char* msg) {
    snprintf(g_sdl_error, sizeof(g_sdl_error), "%s", msg ? msg : "SDL stub error");
}

static int mask_shift(Uint32 mask) {
    if (!mask) return 0;
    int shift = 0;
    while (((mask >> shift) & 1u) == 0u && shift < 32) shift++;
    return shift;
}

static int bytes_per_pixel(int depth) {
    if (depth <= 8) return 1;
    if (depth <= 16) return 2;
    if (depth <= 24) return 3;
    return 4;
}

int SDL_Init(Uint32 flags) {
    (void)flags;
    if (!g_started) {
        gettimeofday(&g_start_time, NULL);
        g_started = 1;
    }
    return 0;
}

int SDL_InitSubSystem(Uint32 flags) {
    return SDL_Init(flags);
}

void SDL_QuitSubSystem(Uint32 flags) {
    (void)flags;
}

void SDL_Quit(void) {
    if (g_screen) {
        SDL_FreeSurface(g_screen);
        g_screen = NULL;
    }
}

const char* SDL_GetError(void) {
    return g_sdl_error[0] ? g_sdl_error : "";
}

Uint32 SDL_GetTicks(void) {
    static int scale_initialized = 0;
    static unsigned long scale_num = 1;
    if (!g_started) SDL_Init(0);
    if (!scale_initialized) {
        const char* env = getenv("WIN32_TIME_SCALE");
        if (env && *env) {
            unsigned long parsed = strtoul(env, NULL, 0);
            if (parsed > 0 && parsed <= 1000) scale_num = parsed;
        }
        scale_initialized = 1;
    }
    struct timeval now;
    gettimeofday(&now, NULL);
    uint64_t sec = (uint64_t)(now.tv_sec - g_start_time.tv_sec) * 1000ull;
    int64_t usec = now.tv_usec - g_start_time.tv_usec;
    uint64_t elapsed = sec + (uint64_t)(usec / 1000);
    return (Uint32)(elapsed * scale_num);
}

void SDL_WM_SetCaption(const char* title, const char* icon) {
    (void)title;
    (void)icon;
}

SDL_Surface* SDL_CreateRGBSurface(Uint32 flags, int width, int height, int depth,
                                  Uint32 Rmask, Uint32 Gmask, Uint32 Bmask, Uint32 Amask) {
    if (width <= 0 || height <= 0 || depth <= 0) {
        set_error("invalid surface dimensions");
        return NULL;
    }

    SDL_Surface* s = (SDL_Surface*)calloc(1, sizeof(SDL_Surface));
    SDL_PixelFormat* f = (SDL_PixelFormat*)calloc(1, sizeof(SDL_PixelFormat));
    if (!s || !f) {
        free(s);
        free(f);
        set_error("out of memory");
        return NULL;
    }

    int bpp = bytes_per_pixel(depth);
    size_t pitch = (size_t)width * (size_t)bpp;
    void* pixels = calloc((size_t)height, pitch);
    if (!pixels) {
        free(f);
        free(s);
        set_error("out of memory");
        return NULL;
    }

    s->flags = flags;
    s->format = f;
    s->w = width;
    s->h = height;
    s->pitch = (Uint16)pitch;
    s->pixels = pixels;
    s->owns_pixels = 1;
    f->BitsPerPixel = (Uint8)depth;
    f->BytesPerPixel = (Uint8)bpp;
    f->Rmask = Rmask ? Rmask : 0x000000FFu;
    f->Gmask = Gmask ? Gmask : 0x0000FF00u;
    f->Bmask = Bmask ? Bmask : 0x00FF0000u;
    f->Amask = Amask;
    return s;
}

SDL_Surface* SDL_SetVideoMode(int width, int height, int bpp, Uint32 flags) {
    if (g_screen) {
        SDL_FreeSurface(g_screen);
        g_screen = NULL;
    }
    g_screen = SDL_CreateRGBSurface(flags, width, height, bpp,
                                    0x000000FFu, 0x0000FF00u, 0x00FF0000u, 0x00000000u);
    return g_screen;
}

void SDL_FreeSurface(SDL_Surface* surface) {
    if (!surface) return;
    if (surface->owns_pixels) free(surface->pixels);
    free(surface->format);
    free(surface);
}

int SDL_FillRect(SDL_Surface* dst, SDL_Rect* dstrect, Uint32 color) {
    if (!dst || !dst->pixels) return -1;
    int x0 = dstrect ? dstrect->x : 0;
    int y0 = dstrect ? dstrect->y : 0;
    int w = dstrect ? dstrect->w : dst->w;
    int h = dstrect ? dstrect->h : dst->h;
    if (x0 < 0) { w += x0; x0 = 0; }
    if (y0 < 0) { h += y0; y0 = 0; }
    if (x0 + w > dst->w) w = dst->w - x0;
    if (y0 + h > dst->h) h = dst->h - y0;
    if (w <= 0 || h <= 0) return 0;

    int bpp = dst->format->BytesPerPixel;
    for (int y = 0; y < h; y++) {
        Uint8* row = (Uint8*)dst->pixels + (y0 + y) * dst->pitch + x0 * bpp;
        if (bpp == 4) {
            Uint32* p = (Uint32*)row;
            for (int x = 0; x < w; x++) p[x] = color;
        } else {
            for (int x = 0; x < w; x++) memcpy(row + x * bpp, &color, (size_t)bpp);
        }
    }
    return 0;
}

Uint32 SDL_MapRGBA(SDL_PixelFormat* fmt, Uint8 r, Uint8 g, Uint8 b, Uint8 a) {
    if (!fmt) return ((Uint32)a << 24) | ((Uint32)b << 16) | ((Uint32)g << 8) | r;
    Uint32 v = 0;
    v |= ((Uint32)r << mask_shift(fmt->Rmask)) & fmt->Rmask;
    v |= ((Uint32)g << mask_shift(fmt->Gmask)) & fmt->Gmask;
    v |= ((Uint32)b << mask_shift(fmt->Bmask)) & fmt->Bmask;
    v |= ((Uint32)a << mask_shift(fmt->Amask)) & fmt->Amask;
    return v;
}

int SDL_LockSurface(SDL_Surface* surface) {
    return surface ? 0 : -1;
}

void SDL_UnlockSurface(SDL_Surface* surface) {
    (void)surface;
}

void SDL_UpdateRect(SDL_Surface* screen, Sint32 x, Sint32 y, Uint32 w, Uint32 h) {
    (void)screen; (void)x; (void)y; (void)w; (void)h;
}

static void write_le16(FILE* f, Uint16 v) {
    fputc(v & 0xFF, f);
    fputc((v >> 8) & 0xFF, f);
}

static void write_le32(FILE* f, Uint32 v) {
    fputc(v & 0xFF, f);
    fputc((v >> 8) & 0xFF, f);
    fputc((v >> 16) & 0xFF, f);
    fputc((v >> 24) & 0xFF, f);
}

int SDL_SaveBMP(SDL_Surface* surface, const char* file) {
    if (!surface || !surface->pixels || !file) return -1;
    FILE* f = fopen(file, "wb");
    if (!f) {
        snprintf(g_sdl_error, sizeof(g_sdl_error), "fopen: %s", strerror(errno));
        return -1;
    }

    const int out_bpp = 24;
    int stride = ((surface->w * 3) + 3) & ~3;
    Uint32 pixel_data = (Uint32)(stride * surface->h);
    Uint32 file_size = 14 + 40 + pixel_data;

    fputc('B', f); fputc('M', f);
    write_le32(f, file_size);
    write_le16(f, 0); write_le16(f, 0);
    write_le32(f, 14 + 40);
    write_le32(f, 40);
    write_le32(f, (Uint32)surface->w);
    write_le32(f, (Uint32)surface->h);
    write_le16(f, 1);
    write_le16(f, out_bpp);
    write_le32(f, 0);
    write_le32(f, pixel_data);
    write_le32(f, 2835);
    write_le32(f, 2835);
    write_le32(f, 0);
    write_le32(f, 0);

    Uint8 pad[3] = {0, 0, 0};
    for (int y = surface->h - 1; y >= 0; y--) {
        Uint8* row = (Uint8*)surface->pixels + y * surface->pitch;
        for (int x = 0; x < surface->w; x++) {
            Uint32 p = 0;
            memcpy(&p, row + x * surface->format->BytesPerPixel, surface->format->BytesPerPixel);
            Uint8 r = (Uint8)((p & surface->format->Rmask) >> mask_shift(surface->format->Rmask));
            Uint8 g = (Uint8)((p & surface->format->Gmask) >> mask_shift(surface->format->Gmask));
            Uint8 b = (Uint8)((p & surface->format->Bmask) >> mask_shift(surface->format->Bmask));
            fputc(b, f); fputc(g, f); fputc(r, f);
        }
        fwrite(pad, 1, (size_t)(stride - surface->w * 3), f);
    }
    fclose(f);
    return 0;
}

int SDL_SetPalette(SDL_Surface* surface, int flags, SDL_Color* colors, int firstcolor, int ncolors) {
    (void)surface; (void)flags; (void)colors; (void)firstcolor; (void)ncolors;
    return 1;
}

int SDL_SoftStretch(SDL_Surface* src, SDL_Rect* srcrect, SDL_Surface* dst, SDL_Rect* dstrect) {
    if (!src || !dst || !src->pixels || !dst->pixels) return -1;
    SDL_Rect s = srcrect ? *srcrect : (SDL_Rect){0, 0, (Uint16)src->w, (Uint16)src->h};
    SDL_Rect d = dstrect ? *dstrect : (SDL_Rect){0, 0, (Uint16)dst->w, (Uint16)dst->h};
    if (s.w == 0 || s.h == 0 || d.w == 0 || d.h == 0) return 0;
    for (int yy = 0; yy < (int)d.h; yy++) {
        int dy = d.y + yy;
        if (dy < 0 || dy >= dst->h) continue;
        int sy = s.y + (yy * s.h) / d.h;
        if (sy < 0 || sy >= src->h) continue;
        for (int xx = 0; xx < (int)d.w; xx++) {
            int dx = d.x + xx;
            if (dx < 0 || dx >= dst->w) continue;
            int sx = s.x + (xx * s.w) / d.w;
            if (sx < 0 || sx >= src->w) continue;
            Uint8* sp = (Uint8*)src->pixels + sy * src->pitch + sx * src->format->BytesPerPixel;
            Uint8* dp = (Uint8*)dst->pixels + dy * dst->pitch + dx * dst->format->BytesPerPixel;
            Uint32 p = 0;
            memcpy(&p, sp, src->format->BytesPerPixel);
            memcpy(dp, &p, dst->format->BytesPerPixel < src->format->BytesPerPixel ? dst->format->BytesPerPixel : src->format->BytesPerPixel);
        }
    }
    return 0;
}


int SDL_BlitSurface(SDL_Surface* src, SDL_Rect* srcrect, SDL_Surface* dst, SDL_Rect* dstrect) {
    if (!src || !dst || !src->pixels || !dst->pixels) return -1;

    SDL_Rect s = srcrect ? *srcrect : (SDL_Rect){0, 0, (Uint16)src->w, (Uint16)src->h};
    SDL_Rect d = dstrect ? *dstrect : (SDL_Rect){0, 0, s.w, s.h};

    if (s.x < 0) { d.x = (Sint16)(d.x - s.x); s.w = (Uint16)(s.w + s.x); s.x = 0; }
    if (s.y < 0) { d.y = (Sint16)(d.y - s.y); s.h = (Uint16)(s.h + s.y); s.y = 0; }
    if (d.x < 0) { s.x = (Sint16)(s.x - d.x); s.w = (Uint16)(s.w + d.x); d.x = 0; }
    if (d.y < 0) { s.y = (Sint16)(s.y - d.y); s.h = (Uint16)(s.h + d.y); d.y = 0; }
    if (s.x + s.w > src->w) s.w = (Uint16)(src->w - s.x);
    if (s.y + s.h > src->h) s.h = (Uint16)(src->h - s.y);
    if (d.x + s.w > dst->w) s.w = (Uint16)(dst->w - d.x);
    if (d.y + s.h > dst->h) s.h = (Uint16)(dst->h - d.y);
    if ((Sint16)s.w <= 0 || (Sint16)s.h <= 0) return 0;

    if (src->format->BitsPerPixel == dst->format->BitsPerPixel &&
        src->format->BytesPerPixel == dst->format->BytesPerPixel &&
        src->format->Rmask == dst->format->Rmask &&
        src->format->Gmask == dst->format->Gmask &&
        src->format->Bmask == dst->format->Bmask &&
        src->format->Amask == dst->format->Amask) {
        size_t row_bytes = (size_t)s.w * src->format->BytesPerPixel;
        for (int y = 0; y < (int)s.h; y++) {
            Uint8* sp = (Uint8*)src->pixels + (s.y + y) * src->pitch + s.x * src->format->BytesPerPixel;
            Uint8* dp = (Uint8*)dst->pixels + (d.y + y) * dst->pitch + d.x * dst->format->BytesPerPixel;
            memcpy(dp, sp, row_bytes);
        }
        return 0;
    }

    for (int y = 0; y < (int)s.h; y++) {
        for (int x = 0; x < (int)s.w; x++) {
            Uint8* sp = (Uint8*)src->pixels + (s.y + y) * src->pitch + (s.x + x) * src->format->BytesPerPixel;
            Uint32 p = 0;
            memcpy(&p, sp, src->format->BytesPerPixel);

            Uint8 r = (Uint8)((p & src->format->Rmask) >> mask_shift(src->format->Rmask));
            Uint8 g = (Uint8)((p & src->format->Gmask) >> mask_shift(src->format->Gmask));
            Uint8 b = (Uint8)((p & src->format->Bmask) >> mask_shift(src->format->Bmask));
            Uint32 out = SDL_MapRGBA(dst->format, r, g, b, 0xFF);

            Uint8* dp = (Uint8*)dst->pixels + (d.y + y) * dst->pitch + (d.x + x) * dst->format->BytesPerPixel;
            memcpy(dp, &out, dst->format->BytesPerPixel);
        }
    }
    return 0;
}

int SDL_PollEvent(SDL_Event* event) {
    (void)event;
    return 0;
}

Uint8* SDL_GetKeyState(int* numkeys) {
    if (numkeys) *numkeys = (int)sizeof(g_keys);
    return g_keys;
}

void SDLStub_SetKey(unsigned key, enum SDLStubKeyState state) {
    if (key >= sizeof(g_keys)) {
        return;
    }

    g_keys[key] = state == SDL_STUB_KEY_DOWN;
}

int SDL_OpenAudio(SDL_AudioSpec* desired, SDL_AudioSpec* obtained) {
    if (desired && obtained) *obtained = *desired;
    return 0;
}

void SDL_CloseAudio(void) {}
void SDL_PauseAudio(int pause_on) { (void)pause_on; }
void SDL_LockAudio(void) {}
void SDL_UnlockAudio(void) {}

void SDL_Delay(Uint32 ms) { (void)ms; }
int SDL_EnableUNICODE(int enable) { (void)enable; return 1; }
