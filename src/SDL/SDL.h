#ifndef LOCAL_SDL12_STUB_H
#define LOCAL_SDL12_STUB_H

/*
 * This tree carries a tiny local SDL 1.2-compatible stub so the emulator can
 * build in headless environments that do not have SDL development packages.
 *
 * When real SDL 1.2 is available, the Makefile does not define
 * USE_LOCAL_SDL_STUB and links against -lSDL. In that configuration this file
 * must not shadow the system SDL headers: SDL 1.2 exposes SDL_BlitSurface as a
 * header macro to SDL_UpperBlit, not necessarily as a linkable symbol. If this
 * stub header is used with the real library, calls can survive preprocessing
 * as SDL_BlitSurface and then fail at link time. Delegate to the next SDL.h in
 * the include path instead.
 */
#ifndef USE_LOCAL_SDL_STUB
#  if defined(__GNUC__) || defined(__clang__)
#    include_next <SDL/SDL.h>
#  else
#    include <SDL/SDL.h>
#  endif
#else

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef uint8_t Uint8;
typedef int8_t Sint8;
typedef uint16_t Uint16;
typedef int16_t Sint16;
typedef uint32_t Uint32;
typedef int32_t Sint32;
typedef int SDLKey;

typedef struct SDL_PixelFormat {
    Uint32 Rmask;
    Uint32 Gmask;
    Uint32 Bmask;
    Uint32 Amask;
    Uint8 BitsPerPixel;
    Uint8 BytesPerPixel;
} SDL_PixelFormat;

typedef struct SDL_Surface {
    Uint32 flags;
    SDL_PixelFormat* format;
    int w;
    int h;
    Uint16 pitch;
    void* pixels;
    int owns_pixels;
} SDL_Surface;

typedef struct SDL_Rect {
    Sint16 x;
    Sint16 y;
    Uint16 w;
    Uint16 h;
} SDL_Rect;

typedef struct SDL_Color {
    Uint8 r;
    Uint8 g;
    Uint8 b;
    Uint8 unused;
} SDL_Color;

typedef struct SDL_keysym {
    Uint8 scancode;
    Uint32 sym;
    Uint32 mod;
    Uint16 unicode;
} SDL_keysym;

typedef struct SDL_KeyboardEvent {
    Uint8 type;
    Uint8 which;
    Uint8 state;
    SDL_keysym keysym;
} SDL_KeyboardEvent;

typedef struct SDL_MouseMotionEvent {
    Uint8 type;
    Uint8 which;
    Uint8 state;
    Uint16 x;
    Uint16 y;
    Sint16 xrel;
    Sint16 yrel;
} SDL_MouseMotionEvent;

typedef struct SDL_MouseButtonEvent {
    Uint8 type;
    Uint8 which;
    Uint8 button;
    Uint8 state;
    Uint16 x;
    Uint16 y;
} SDL_MouseButtonEvent;

typedef struct SDL_QuitEvent {
    Uint8 type;
} SDL_QuitEvent;

typedef union SDL_Event {
    Uint8 type;
    SDL_KeyboardEvent key;
    SDL_MouseMotionEvent motion;
    SDL_MouseButtonEvent button;
    SDL_QuitEvent quit;
} SDL_Event;

typedef void (*SDL_AudioCallback)(void* userdata, Uint8* stream, int len);

typedef struct SDL_AudioSpec {
    int freq;
    Uint16 format;
    Uint8 channels;
    Uint8 silence;
    Uint16 samples;
    Uint32 size;
    SDL_AudioCallback callback;
    void* userdata;
} SDL_AudioSpec;

#define SDL_INIT_TIMER 0x00000001u
#define SDL_INIT_AUDIO 0x00000010u
#define SDL_INIT_VIDEO 0x00000020u

#define SDL_SWSURFACE 0x00000000u
#define SDL_FULLSCREEN 0x80000000u
#define SDL_LOGPAL 0x01u
#define SDL_PHYSPAL 0x02u

#define SDL_QUIT 0x12
#define SDL_KEYDOWN 0x02
#define SDL_KEYUP 0x03
#define SDL_MOUSEMOTION 0x04
#define SDL_MOUSEBUTTONDOWN 0x05
#define SDL_MOUSEBUTTONUP 0x06
#define SDL_VIDEOEXPOSE 0x11

#define SDL_BUTTON_LEFT 1
#define SDL_BUTTON_MIDDLE 2
#define SDL_BUTTON_RIGHT 3


#define SDLK_CLEAR 12
#define SDLK_PAUSE 19
#define SDLK_EXCLAIM 33
#define SDLK_QUOTEDBL 34
#define SDLK_HASH 35
#define SDLK_DOLLAR 36
#define SDLK_AMPERSAND 38
#define SDLK_QUOTE 39
#define SDLK_LEFTPAREN 40
#define SDLK_RIGHTPAREN 41
#define SDLK_ASTERISK 42
#define SDLK_PLUS 43
#define SDLK_COMMA 44
#define SDLK_MINUS 45
#define SDLK_PERIOD 46
#define SDLK_SLASH 47
#define SDLK_0 48
#define SDLK_1 49
#define SDLK_2 50
#define SDLK_3 51
#define SDLK_4 52
#define SDLK_5 53
#define SDLK_6 54
#define SDLK_7 55
#define SDLK_8 56
#define SDLK_9 57
#define SDLK_COLON 58
#define SDLK_SEMICOLON 59
#define SDLK_LESS 60
#define SDLK_EQUALS 61
#define SDLK_GREATER 62
#define SDLK_QUESTION 63
#define SDLK_AT 64
#define SDLK_LEFTBRACKET 91
#define SDLK_BACKSLASH 92
#define SDLK_RIGHTBRACKET 93
#define SDLK_CARET 94
#define SDLK_UNDERSCORE 95
#define SDLK_BACKQUOTE 96
#define SDLK_a 97
#define SDLK_b 98
#define SDLK_c 99
#define SDLK_d 100
#define SDLK_e 101
#define SDLK_f 102
#define SDLK_g 103
#define SDLK_h 104
#define SDLK_i 105
#define SDLK_j 106
#define SDLK_k 107
#define SDLK_l 108
#define SDLK_m 109
#define SDLK_n 110
#define SDLK_o 111
#define SDLK_p 112
#define SDLK_q 113
#define SDLK_r 114
#define SDLK_s 115
#define SDLK_t 116
#define SDLK_u 117
#define SDLK_v 118
#define SDLK_w 119
#define SDLK_x 120
#define SDLK_y 121
#define SDLK_z 122
#define SDLK_LSHIFT 304
#define SDLK_RSHIFT 303
#define SDLK_LCTRL 306
#define SDLK_RCTRL 305
#define SDLK_LALT 308
#define SDLK_RALT 307
#define SDLK_BACKSPACE 8
#define SDLK_TAB 9
#define SDLK_RETURN 13
#define SDLK_ESCAPE 27
#define SDLK_SPACE 32
#define SDLK_DELETE 127
/* SDL 1.2 keypad key symbols. */
#define SDLK_KP0 256
#define SDLK_KP1 257
#define SDLK_KP2 258
#define SDLK_KP3 259
#define SDLK_KP4 260
#define SDLK_KP5 261
#define SDLK_KP6 262
#define SDLK_KP7 263
#define SDLK_KP8 264
#define SDLK_KP9 265
#define SDLK_KP_PERIOD 266
#define SDLK_KP_DIVIDE 267
#define SDLK_KP_MULTIPLY 268
#define SDLK_KP_MINUS 269
#define SDLK_KP_PLUS 270
#define SDLK_KP_ENTER 271
#define SDLK_KP_EQUALS 272
#define SDLK_UP 273
#define SDLK_DOWN 274
#define SDLK_RIGHT 275
#define SDLK_LEFT 276
#define SDLK_INSERT 277
#define SDLK_HOME 278
#define SDLK_END 279
#define SDLK_PAGEUP 280
#define SDLK_PAGEDOWN 281
#define SDLK_F1 282
#define SDLK_F2 283
#define SDLK_F3 284
#define SDLK_F4 285
#define SDLK_F5 286
#define SDLK_F6 287
#define SDLK_F7 288
#define SDLK_F8 289
#define SDLK_F9 290
#define SDLK_F10 291
#define SDLK_F11 292
#define SDLK_F12 293
#define SDLK_CAPSLOCK 301
#define SDLK_SCROLLOCK 302
#define SDLK_LSUPER 311
#define SDLK_RSUPER 312
#define SDLK_PRINT 316

#define AUDIO_S16LSB 0x8010
#define AUDIO_S16 AUDIO_S16LSB
#define AUDIO_S16SYS AUDIO_S16LSB

int SDL_Init(Uint32 flags);
int SDL_InitSubSystem(Uint32 flags);
void SDL_QuitSubSystem(Uint32 flags);
void SDL_Quit(void);
const char* SDL_GetError(void);
Uint32 SDL_GetTicks(void);
void SDL_WM_SetCaption(const char* title, const char* icon);
SDL_Surface* SDL_SetVideoMode(int width, int height, int bpp, Uint32 flags);
SDL_Surface* SDL_CreateRGBSurface(Uint32 flags, int width, int height, int depth,
                                  Uint32 Rmask, Uint32 Gmask, Uint32 Bmask, Uint32 Amask);
void SDL_FreeSurface(SDL_Surface* surface);
int SDL_FillRect(SDL_Surface* dst, SDL_Rect* dstrect, Uint32 color);
Uint32 SDL_MapRGBA(SDL_PixelFormat* fmt, Uint8 r, Uint8 g, Uint8 b, Uint8 a);
#define SDL_MapRGB(fmt,r,g,b) SDL_MapRGBA((fmt),(r),(g),(b),255)
int SDL_LockSurface(SDL_Surface* surface);
void SDL_UnlockSurface(SDL_Surface* surface);
void SDL_UpdateRect(SDL_Surface* screen, Sint32 x, Sint32 y, Uint32 w, Uint32 h);
#define SDL_Flip(screen) (SDL_UpdateRect((screen),0,0,0,0),0)
void SDL_Delay(Uint32 ms);
int SDL_EnableUNICODE(int enable);
int SDL_SaveBMP(SDL_Surface* surface, const char* file);
int SDL_SetPalette(SDL_Surface* surface, int flags, SDL_Color* colors, int firstcolor, int ncolors);
int SDL_SoftStretch(SDL_Surface* src, SDL_Rect* srcrect, SDL_Surface* dst, SDL_Rect* dstrect);
int SDL_BlitSurface(SDL_Surface* src, SDL_Rect* srcrect, SDL_Surface* dst, SDL_Rect* dstrect);
int SDL_PollEvent(SDL_Event* event);
Uint8* SDL_GetKeyState(int* numkeys);
#ifdef USE_LOCAL_SDL_STUB
enum SDLStubKeyState {
    SDL_STUB_KEY_UP,
    SDL_STUB_KEY_DOWN,
};
void SDLStub_SetKey(unsigned key, enum SDLStubKeyState state);
#endif
int SDL_OpenAudio(SDL_AudioSpec* desired, SDL_AudioSpec* obtained);
void SDL_CloseAudio(void);
void SDL_PauseAudio(int pause_on);
void SDL_LockAudio(void);
void SDL_UnlockAudio(void);

#ifdef __cplusplus
}
#endif

#endif /* USE_LOCAL_SDL_STUB */
#endif /* LOCAL_SDL12_STUB_H */
