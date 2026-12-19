#include "host/session.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define WAV_HEADER_BYTES 44
#define WAV_PCM_FORMAT 1
#define WAV_CHANNELS 2
#define WAV_BITS 16

static int has_ext_ci(const char *path, const char *ext){
    const char *dot = strrchr(path,'.');
    if(!dot) return 0;
    while(*dot && *ext){
        if(toupper((unsigned char)*dot++) != toupper((unsigned char)*ext++)) return 0;
    }
    return *dot == 0 && *ext == 0;
}

int session_open(Session *s, const SessionConfig *cfg){
    if(!s || !cfg) return 0;
    memset(s,0,sizeof(*s));

    if(!pc98_init(&s->m,1)) return 0;
    s->opened = 1;

    if(cfg->sf2 && *cfg->sf2 && !pc98_load_sf2(&s->m,cfg->sf2)){
        fprintf(stderr,"could not load SoundFont %s\n",cfg->sf2);
    }
    pc98_set_gdc_clock(&s->m,cfg->gdc_clock);

    double cpu_hz = (cfg->cpu_mhz > 0.0 ? cfg->cpu_mhz : 16.0) * 1000000.0;
    pc98_set_cpu_hz(&s->m,cpu_hz);
    pc98_set_audio_rate(&s->m,SESSION_AUDIO_RATE);

    s->insn_budget = cfg->insn_budget ? cfg->insn_budget : (unsigned)(cpu_hz / PC98_VSYNC_HZ);
    if(!s->insn_budget) s->insn_budget = 1000u;

    if(cfg->disk_a){
        if(!pc98_mount_hdi(&s->m,cfg->disk_a)){
            fprintf(stderr,"could not mount %s\n",cfg->disk_a);
            session_close(s);
            return 0;
        }
        for(unsigned i=0;i<cfg->disk_b_count;i++){
            if(pc98_mount_hdi_b(&s->m,cfg->disk_b[i])) continue;
            fprintf(stderr,"could not mount drive B image %s\n",cfg->disk_b[i]);
            session_close(s);
            return 0;
        }
        if(!pc98_boot_hdi(&s->m)){
            fprintf(stderr,"could not boot disk executable\n");
            session_close(s);
            return 0;
        }
    } else if(cfg->program && *cfg->program){
        if(!pc98_load_program(&s->m,cfg->program)){
            fprintf(stderr,"could not load %s; using built-in demo\n",cfg->program);
            pc98_load_builtin_text_demo(&s->m);
        }
    } else {
        pc98_load_builtin_text_demo(&s->m);
    }

    s->width = (unsigned)(PC98_GFX_W * s->m.scale);
    s->height = (unsigned)(PC98_GFX_H * s->m.scale);
    s->rgb = (u32*)malloc((size_t)s->width * s->height * sizeof(u32));
    s->audio_frame_pairs = (unsigned)((double)SESSION_AUDIO_RATE / PC98_VSYNC_HZ);
    s->audio = (s16*)malloc((size_t)s->audio_frame_pairs * 2u * sizeof(s16));
    if(!s->rgb || !s->audio){
        session_close(s);
        return 0;
    }
    return 1;
}

void session_close(Session *s){
    if(!s || !s->opened) return;
    session_record_stop(s);
    session_wav_stop(s);
    free(s->rgb);
    free(s->audio);
    s->rgb = NULL;
    s->audio = NULL;
    pc98_destroy(&s->m);
    s->opened = 0;
}

/* The machine renders into an SDL-shaped surface; unpack it through the
   pixel masks so the capture path never assumes a channel order. */
const u32 *session_frame(Session *s){
    if(!s || !s->rgb || !s->m.screen) return NULL;
    pc98_render(&s->m);

    const SDL_PixelFormat *fmt = s->m.screen->format;
    unsigned rshift = 0, gshift = 0, bshift = 0;
    while(rshift < 32 && !((fmt->Rmask >> rshift) & 1u)) rshift++;
    while(gshift < 32 && !((fmt->Gmask >> gshift) & 1u)) gshift++;
    while(bshift < 32 && !((fmt->Bmask >> bshift) & 1u)) bshift++;

    const u32 *src = (const u32*)s->m.screen->pixels;
    unsigned pitch = (unsigned)(s->m.screen->pitch / 4);
    for(unsigned y=0;y<s->height;y++){
        for(unsigned x=0;x<s->width;x++){
            u32 p = src[y*pitch + x];
            u32 r = (p & fmt->Rmask) >> rshift;
            u32 g = (p & fmt->Gmask) >> gshift;
            u32 b = (p & fmt->Bmask) >> bshift;
            s->rgb[y*s->width + x] = (r<<16) | (g<<8) | b;
        }
    }
    return s->rgb;
}

int session_screenshot(Session *s, const char *path){
    const u32 *rgb = session_frame(s);
    if(!rgb || !path) return 0;
    return media_write_png(path,rgb,s->width,s->height);
}

/* ---- audio sinks ---- */

static void put_le32(FILE *f, u32 v){
    for(int i=0;i<4;i++) fputc((int)((v >> (i*8)) & 0xffu),f);
}
static void put_le16(FILE *f, u16 v){
    fputc(v & 0xff,f); fputc((v>>8) & 0xff,f);
}

int session_wav_start(Session *s, const char *path){
    if(!s || !path || !*path) return 0;
    session_wav_stop(s);
    s->wav = fopen(path,"wb");
    if(!s->wav) return 0;

    u32 byte_rate = SESSION_AUDIO_RATE * WAV_CHANNELS * (WAV_BITS/8);
    fwrite("RIFF",1,4,s->wav); put_le32(s->wav,0); fwrite("WAVE",1,4,s->wav);
    fwrite("fmt ",1,4,s->wav); put_le32(s->wav,16);
    put_le16(s->wav,WAV_PCM_FORMAT); put_le16(s->wav,WAV_CHANNELS);
    put_le32(s->wav,SESSION_AUDIO_RATE); put_le32(s->wav,byte_rate);
    put_le16(s->wav,WAV_CHANNELS * (WAV_BITS/8)); put_le16(s->wav,WAV_BITS);
    fwrite("data",1,4,s->wav); put_le32(s->wav,0);
    s->wav_pairs = 0;
    return 1;
}

void session_wav_stop(Session *s){
    if(!s || !s->wav) return;
    u32 data_bytes = (u32)(s->wav_pairs * WAV_CHANNELS * (WAV_BITS/8));
    fseek(s->wav,4,SEEK_SET);  put_le32(s->wav,data_bytes + WAV_HEADER_BYTES - 8u);
    fseek(s->wav,40,SEEK_SET); put_le32(s->wav,data_bytes);
    fclose(s->wav);
    s->wav = NULL;
}

int session_record_start(Session *s, const char *path, int with_audio){
    if(!s || !path || !*path) return 0;
    session_record_stop(s);
    s->rec = media_rec_open(path,s->width,s->height,
                            with_audio ? SESSION_AUDIO_RATE : 0u,
                            PC98_VSYNC_HZ);
    s->rec_audio = with_audio;
    return s->rec != NULL;
}

void session_record_stop(Session *s){
    if(!s || !s->rec) return;
    media_rec_close(s->rec);
    s->rec = NULL;
    s->rec_audio = 0;
}

static void pump_audio(Session *s){
    if(!s->wav && !(s->rec && s->rec_audio)) return;
    pc98_render_audio(&s->m,s->audio,s->audio_frame_pairs);
    if(s->wav){
        fwrite(s->audio,WAV_CHANNELS*(WAV_BITS/8),s->audio_frame_pairs,s->wav);
        s->wav_pairs += s->audio_frame_pairs;
    }
    if(s->rec && s->rec_audio) media_rec_audio(s->rec,s->audio,s->audio_frame_pairs);
}

void session_run(Session *s, unsigned frames){
    if(!s || !s->opened) return;
    for(unsigned i=0;i<frames && s->m.running;i++){
        pc98_run_frame(&s->m,s->insn_budget);
        pump_audio(s);
        if(s->rec){
            const u32 *rgb = session_frame(s);
            if(rgb) media_rec_video(s->rec,rgb);
        }
        s->frames++;
    }
}

void session_step(Session *s, unsigned insns){
    if(!s || !s->opened) return;
    for(unsigned i=0;i<insns && !s->m.cpu.halted;i++) i386_step(&s->m.cpu);
}

/* PC-98 keyboard scan codes for the names the automation scripts use. */
typedef struct { const char *name; u8 code; char ascii; } KeyName;

static const KeyName KEYS[] = {
    {"RETURN",0x1c,'\r'}, {"SPACE",0x34,' '},
    {"Z",0x29,'z'}, {"X",0x2a,'x'}, {"T",0x14,'t'}, {"F",0x20,'f'}, {"B",0x2d,'b'}, {"H",0x22,'h'},
    {"KP8",0x43,0}, {"P1UP",0x43,0},
    {"KP4",0x46,0}, {"P1LEFT",0x46,0},
    {"KP2",0x4b,0}, {"P1DOWN",0x4b,0},
    {"KP6",0x48,0}, {"P1RIGHT",0x48,0},
    {"UP",0x3a,0}, {"DOWN",0x3d,0}, {"LEFT",0x3b,0}, {"RIGHT",0x3c,0},
    {"ESC",0x00,0x1b}, {"TAB",0x0f,'\t'}, {"BS",0x0e,8}, {"SHIFT",0x70,0}, {"CTRL",0x74,0},
    {"F1",0x62,0}, {"F2",0x63,0}, {"F3",0x64,0}, {"F4",0x65,0}, {"F5",0x66,0},
    {"Y",0x15,'y'}, {"N",0x2e,'n'}, {"M",0x2f,'m'}, {"A",0x1d,'a'}, {"S",0x1e,'s'},
    {"1",0x01,'1'}, {"2",0x02,'2'}, {"3",0x03,'3'}, {"4",0x04,'4'}, {"5",0x05,'5'},
    {"6",0x06,'6'}, {"7",0x07,'7'}, {"8",0x08,'8'}, {"9",0x09,'9'}, {"0",0x0a,'0'},
};

/* A named key through the keyboard controller: scan code queued, IRQ raised,
   as a real key press or release would.  Returns 0 for an unknown name. */
int session_key_event(Session *s, const char *name, enum PC98KeyState state){
    if(!s || !s->opened || !name) return 0;
    for(size_t i=0;i<sizeof(KEYS)/sizeof(KEYS[0]);i++){
        if(strcasecmp(name,KEYS[i].name)) continue;
        /* DOS console input reads the character, not the scan code. */
        if(state == PC98_KEY_DOWN && KEYS[i].ascii) s->m.last_key_ascii = (u8)KEYS[i].ascii;
        pc98_key_event(&s->m,KEYS[i].code,state);
        return 1;
    }
    return 0;
}

void session_key(Session *s, const char *name){
    if(!s || !s->opened || !name) return;

    char upper[16];
    size_t n = 0;
    for(; name[n] && n+1 < sizeof(upper); n++) upper[n] = (char)toupper((unsigned char)name[n]);
    upper[n] = 0;

    for(size_t i=0;i<sizeof(KEYS)/sizeof(KEYS[0]);i++){
        if(strcmp(upper,KEYS[i].name)) continue;
        if(KEYS[i].ascii) s->m.last_key_ascii = (u8)KEYS[i].ascii;
        pc98_set_keycode(&s->m,KEYS[i].code,PC98_KEY_DOWN);
        return;
    }
    s->m.last_key_ascii = ' ';
    pc98_set_keycode(&s->m,0x34,PC98_KEY_DOWN);
}

int session_dump_mem(const Session *s, const char *path, u32 addr, u32 len){
    if(!s || !s->opened || !path || !*path) return 0;
    if(addr >= PC98_MEM_SIZE) return 0;
    if(!len || len > PC98_MEM_SIZE - addr) len = PC98_MEM_SIZE - addr;

    FILE *f = fopen(path,"wb");
    if(!f) return 0;
    int ok = fwrite(s->m.mem + addr,1,len,f) == len;
    fclose(f);
    return ok;
}

int session_dump_vram(const Session *s, const char *path){
    if(!s || !s->opened || !path || !*path) return 0;
    FILE *f = fopen(path,"wb");
    if(!f) return 0;
    int ok = fwrite(s->m.gfx_vram,1,sizeof(s->m.gfx_vram),f) == sizeof(s->m.gfx_vram);
    fclose(f);
    return ok;
}

u32 session_pc(const Session *s){ return s ? s->m.cpu.regs.eip : 0u; }

enum DbgBits session_bits(const Session *s){
    return (s && s->m.djgpp_mode) ? DBG_BITS_32 : DBG_BITS_16;
}

/* Kept out of the header: only session_open's caller-facing extension
   checks need it, and the front ends share the same rule. */
int session_path_is_disk(const char *path){
    return path && (has_ext_ci(path,".hdi") || has_ext_ci(path,".fdi") || has_ext_ci(path,".fdd"));
}
