#include "pc98/pc98.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <ctype.h>

static const char DEFAULT_SF2[] = "General_User.sf2";



typedef struct PC98SnapshotHeader {
    char magic[8];
    u32 version;
    u32 pc98_size;
    u32 mem_size;
    s32 handle_file_index[16];
} PC98SnapshotHeader;

static int save_snapshot(const PC98 *m, const char *path){
    if(!m || !path || !*path) return 0;
    FILE *f=fopen(path,"wb");
    if(!f){ perror("snapshot save"); return 0; }
    PC98SnapshotHeader h;
    memset(&h,0,sizeof(h));
    memcpy(h.magic,"PC98ST1",7);
    h.version=1;
    h.pc98_size=(u32)sizeof(*m);
    h.mem_size=PC98_MEM_SIZE;
    for(unsigned i=0;i<16;i++){
        h.handle_file_index[i]=-1;
        if(m->dos_handles[i].used && m->dos_handles[i].file){
            ptrdiff_t idx=m->dos_handles[i].file - m->hdi.files;
            if(idx>=0 && idx<m->hdi.count) h.handle_file_index[i]=(s32)idx;
        }
    }
    int ok=fwrite(&h,1,sizeof(h),f)==sizeof(h) &&
           fwrite(m,1,sizeof(*m),f)==sizeof(*m) &&
           fwrite(m->mem,1,PC98_MEM_SIZE,f)==PC98_MEM_SIZE;
    fclose(f);
    fprintf(stderr,"SNAPSHOT save %s %s\n",path,ok?"OK":"FAILED");
    return ok;
}

static int load_snapshot(PC98 *m, const char *path){
    if(!m || !path || !*path) return 0;
    FILE *f=fopen(path,"rb");
    if(!f){ perror("snapshot load"); return 0; }
    PC98SnapshotHeader h;
    PC98 *saved=NULL;
    int ok=0;
    if(fread(&h,1,sizeof(h),f)!=sizeof(h) || memcmp(h.magic,"PC98ST1",7)!=0 ||
       h.version!=1 || h.pc98_size!=sizeof(*m) || h.mem_size!=PC98_MEM_SIZE) goto done;
    saved=(PC98*)malloc(sizeof(*saved));
    if(!saved || fread(saved,1,sizeof(*saved),f)!=sizeof(*saved)) goto done;
    u8 *mem=m->mem;
    SDL_Surface *screen=m->screen;
    int scale=m->scale;
    HDI live_hdi=m->hdi;
    int live_mounted=m->hdi_mounted;
    int live_from_host=m->hdi_from_host;
    if(fread(mem,1,PC98_MEM_SIZE,f)!=PC98_MEM_SIZE) goto done;
    *m=*saved;
    m->mem=mem;
    m->screen=screen;
    m->scale=scale;
    m->hdi=live_hdi;
    m->hdi_mounted=live_mounted;
    m->hdi_from_host=live_from_host;
    m->cpu.memory=mem;
    m->cpu.memory_size=PC98_MEM_SIZE;
    m->cpu.port_read=pc98_port_read;
    m->cpu.port_write=pc98_port_write;
    m->cpu.mmio_read=pc98_mmio_read;
    m->cpu.mmio_write=pc98_mmio_write;
    m->cpu.interrupt_handler=pc98_interrupt;
    for(unsigned i=0;i<16;i++){
        if(h.handle_file_index[i]>=0 && h.handle_file_index[i]<m->hdi.count)
            m->dos_handles[i].file=&m->hdi.files[h.handle_file_index[i]];
        else
            m->dos_handles[i].file=NULL;
    }
    ok=1;
done:
    free(saved);
    fclose(f);
    fprintf(stderr,"SNAPSHOT load %s %s\n",path,ok?"OK":"FAILED");
    return ok;
}

/* ---- audio output ---------------------------------------------------
   The OPNA is rendered a video frame at a time on the emulator thread and
   handed to SDL's callback through a ring buffer. */

/* Recording the same stream to a WAV makes the FM output checkable in the
   headless validation runs, where SDL's audio device is not open. */
static FILE *g_wav = NULL;
static unsigned long g_wav_pairs = 0;

#define AUDIO_RATE   44100
#define AUDIO_RING   32768   /* stereo sample pairs */

static s16 g_audio_ring[AUDIO_RING * 2];
static volatile unsigned g_audio_write;
static volatile unsigned g_audio_read;

static int sound_mode(const char *name){
    static const char *names[] = { "midi", "midi-pcm", "cd", "fm", "fm-pcm", "off" };
    for(unsigned i=0;i<sizeof(names)/sizeof(names[0]);i++){
        if(strcmp(name,names[i])==0) return (int)i;
    }
    if(strcmp(name,"saved")==0) return PC98_SOUND_MODE_SAVED;
    return -2;
}

static void audio_callback(void *userdata, Uint8 *stream, int len){
    (void)userdata;
    s16 *out = (s16*)stream;
    unsigned pairs = (unsigned)len / 4u;
    for(unsigned i=0;i<pairs;i++){
        if(g_audio_read == g_audio_write){ out[i*2]=0; out[i*2+1]=0; continue; }
        unsigned idx = g_audio_read % AUDIO_RING;
        out[i*2] = g_audio_ring[idx*2];
        out[i*2+1] = g_audio_ring[idx*2+1];
        g_audio_read++;
    }
}

static void audio_push_frame(PC98 *m, unsigned pairs, int to_device){
    static s16 scratch[AUDIO_RATE];   /* one video frame is far smaller */
    if(pairs > AUDIO_RATE/2u) pairs = AUDIO_RATE/2u;
    pc98_render_audio(m, scratch, pairs);
    if(g_wav){ fwrite(scratch,4,pairs,g_wav); g_wav_pairs += pairs; }
    if(!to_device) return;
    SDL_LockAudio();
    unsigned queued = g_audio_write - g_audio_read;
    if(queued + pairs > AUDIO_RING){ SDL_UnlockAudio(); return; }  /* drop rather than wrap */
    for(unsigned i=0;i<pairs;i++){
        unsigned idx = (g_audio_write + i) % AUDIO_RING;
        g_audio_ring[idx*2] = scratch[i*2];
        g_audio_ring[idx*2+1] = scratch[i*2+1];
    }
    g_audio_write += pairs;
    SDL_UnlockAudio();
}


static void wav_open(const char *path, unsigned rate){
    g_wav = fopen(path,"wb");
    if(!g_wav){ perror("wav"); return; }
    u8 hdr[44];
    memset(hdr,0,sizeof(hdr));
    memcpy(hdr,"RIFF",4); memcpy(hdr+8,"WAVEfmt ",8);
    hdr[16]=16; hdr[20]=1; hdr[22]=2;
    hdr[24]=(u8)rate; hdr[25]=(u8)(rate>>8); hdr[26]=(u8)(rate>>16); hdr[27]=(u8)(rate>>24);
    unsigned byterate=rate*4u;
    hdr[28]=(u8)byterate; hdr[29]=(u8)(byterate>>8); hdr[30]=(u8)(byterate>>16); hdr[31]=(u8)(byterate>>24);
    hdr[32]=4; hdr[34]=16;
    memcpy(hdr+36,"data",4);
    fwrite(hdr,1,sizeof(hdr),g_wav);
}

static void wav_close(void){
    if(!g_wav) return;
    unsigned long bytes = g_wav_pairs * 4u;
    unsigned long riff = bytes + 36u;
    fseek(g_wav,4,SEEK_SET); fwrite(&riff,4,1,g_wav);
    fseek(g_wav,40,SEEK_SET); fwrite(&bytes,4,1,g_wav);
    fclose(g_wav); g_wav=NULL;
}

typedef struct AutoKeyEvent {
    unsigned start;
    unsigned end;
    char name[16];
} AutoKeyEvent;

static void apply_autokey(PC98 *m, const char *name){
    if(strcmp(name,"RETURN")==0){ m->last_key_ascii='\r'; pc98_set_keycode(m,0x1c,PC98_KEY_DOWN); }
    else if(strcmp(name,"Z")==0){ pc98_set_keycode(m,0x29,PC98_KEY_DOWN); }
    else if(strcmp(name,"X")==0){ pc98_set_keycode(m,0x2a,PC98_KEY_DOWN); }
    else if(strcmp(name,"T")==0){ pc98_set_keycode(m,0x14,PC98_KEY_DOWN); }
    else if(strcmp(name,"F")==0){ pc98_set_keycode(m,0x20,PC98_KEY_DOWN); }
    else if(strcmp(name,"B")==0){ pc98_set_keycode(m,0x2d,PC98_KEY_DOWN); }
    else if(strcmp(name,"H")==0){ pc98_set_keycode(m,0x22,PC98_KEY_DOWN); }
    /* VG2's loaded control table maps player one to the numeric keypad. */
    else if(strcmp(name,"KP8")==0 || strcmp(name,"P1UP")==0){ pc98_set_keycode(m,0x43,PC98_KEY_DOWN); }
    else if(strcmp(name,"KP4")==0 || strcmp(name,"P1LEFT")==0){ pc98_set_keycode(m,0x46,PC98_KEY_DOWN); }
    else if(strcmp(name,"KP2")==0 || strcmp(name,"P1DOWN")==0){ pc98_set_keycode(m,0x4b,PC98_KEY_DOWN); }
    else if(strcmp(name,"KP6")==0 || strcmp(name,"P1RIGHT")==0){ pc98_set_keycode(m,0x48,PC98_KEY_DOWN); }
    else if(strcmp(name,"UP")==0){ pc98_set_keycode(m,0x3a,PC98_KEY_DOWN); }
    else if(strcmp(name,"DOWN")==0){ pc98_set_keycode(m,0x3d,PC98_KEY_DOWN); }
    else if(strcmp(name,"LEFT")==0){ pc98_set_keycode(m,0x3b,PC98_KEY_DOWN); }
    else if(strcmp(name,"RIGHT")==0){ pc98_set_keycode(m,0x3c,PC98_KEY_DOWN); }
    else { m->last_key_ascii=' '; pc98_set_keycode(m,0x34,PC98_KEY_DOWN); }
}

static unsigned parse_autokey_script(const char *spec, AutoKeyEvent *events, unsigned cap){
    if(!spec || !*spec || !events || !cap) return 0;
    char *copy=strdup(spec);
    if(!copy) return 0;
    unsigned count=0;
    for(char *save=NULL,*tok=strtok_r(copy,",;",&save); tok && count<cap; tok=strtok_r(NULL,",;",&save)){
        char *p1=strchr(tok,':');
        if(!p1) continue;
        *p1++=0;
        char *p2=strchr(p1,':');
        unsigned duration=4;
        if(p2){ *p2++=0; duration=(unsigned)strtoul(p2,NULL,0); if(!duration) duration=1; }
        unsigned start=(unsigned)strtoul(tok,NULL,0);
        while(*p1 && isspace((unsigned char)*p1)) p1++;
        size_t n=strlen(p1);
        while(n && isspace((unsigned char)p1[n-1])) n--;
        if(!n) continue;
        events[count].start=start;
        events[count].end=start+duration;
        if(events[count].end < start) events[count].end=0xffffffffu;
        if(n >= sizeof(events[count].name)) n=sizeof(events[count].name)-1;
        for(size_t i=0;i<n;i++) events[count].name[i]=(char)toupper((unsigned char)p1[i]);
        events[count].name[n]=0;
        count++;
    }
    free(copy);
    return count;
}

static int has_ext_ci(const char *p, const char *ext){
    const char *dot = strrchr(p, '.');
    if(!dot) return 0;
    while(*dot && *ext){
        unsigned char a=(unsigned char)*dot++, b=(unsigned char)*ext++;
        if(toupper(a)!=toupper(b)) return 0;
    }
    return *dot==0 && *ext==0;
}

int main(int argc, char **argv){
    const char *dump = NULL, *guest = NULL, *hdi = NULL, *wav_path = NULL;
    const char *sf2_path = DEFAULT_SF2;
    unsigned frames = 0, max_frames = 0xffffffff;
    /* PC-98 machines boot the GDC at either dot clock; the DIP switch tells
       the guest which one, and titles program their display pitch from it.
       Variable Geo 2 expects the 2.5MHz default. */
    enum PC98GdcClock gdc_clock = PC98_GDC_CLOCK_2_5MHZ;
    /* 16MHz is the slowest 386 PC-98 that runs VG2's opening without dropping
       VSync frames; beyond it the title is display-locked and plays the same. */
    double cpu_mhz = 16.0;
    int selected_sound_mode = PC98_SOUND_MODE_SAVED;
    /* Load VG2's real FMP3/MIMIC/PCM4DRV TSRs instead of stubbing INT D2h.
       The opening's scene timing comes out of FMP3's song clock, so this is
       on by default; --no-fm-driver falls back to the HLE stubs. */
    int fm_driver = 1;
    for(int i=1;i<argc;i++){
        if(strcmp(argv[i],"--dump-bmp")==0 && i+1<argc) dump = argv[++i];
        else if(strcmp(argv[i],"--hdi")==0 && i+1<argc) hdi = argv[++i];
        else if(strcmp(argv[i],"--frames")==0 && i+1<argc) max_frames = (unsigned)strtoul(argv[++i],0,0);
        else if(strcmp(argv[i],"--wav")==0 && i+1<argc) wav_path = argv[++i];
        else if(strcmp(argv[i],"--sf2")==0 && i+1<argc) sf2_path = argv[++i];
        else if(strcmp(argv[i],"--fm-driver")==0) fm_driver = 1;
        else if(strcmp(argv[i],"--no-fm-driver")==0) fm_driver = 0;
        else if(strcmp(argv[i],"--sound-mode")==0 && i+1<argc){
            selected_sound_mode = sound_mode(argv[++i]);
            if(selected_sound_mode < -1){
                fprintf(stderr,"--sound-mode expects fm, fm-pcm, midi, midi-pcm, cd, off, or saved\n");
                return 1;
            }
        }
        else if(strcmp(argv[i],"--cpu-mhz")==0 && i+1<argc){
            cpu_mhz = strtod(argv[++i],NULL);
            if(!(cpu_mhz > 0.0)){ fprintf(stderr,"--cpu-mhz expects a positive clock in MHz\n"); return 1; }
        }
        else if(strcmp(argv[i],"--gdc-clock")==0 && i+1<argc){
            const char *v = argv[++i];
            if(strcmp(v,"5")==0 || strcmp(v,"5.0")==0) gdc_clock = PC98_GDC_CLOCK_5MHZ;
            else if(strcmp(v,"2.5")==0) gdc_clock = PC98_GDC_CLOCK_2_5MHZ;
            else { fprintf(stderr,"--gdc-clock expects 2.5 or 5\n"); return 1; }
        }
        else if(!guest) guest = argv[i];
        else fprintf(stderr,"ignoring extra argument: %s\n", argv[i]);
    }
    if(!hdi && guest && (has_ext_ci(guest,".hdi") ||
                         has_ext_ci(guest,".fdi"))){
        hdi = guest;
        guest = NULL;
    }

    double cpu_hz = cpu_mhz * 1000000.0;

    PC98 m; if(!pc98_init(&m,1)) return 1; SDL_EnableUNICODE(1);
    if(!pc98_load_sf2(&m, sf2_path)){
        fprintf(stderr,"could not load SoundFont %s\n", sf2_path);
    }
    pc98_set_sound_mode(&m, selected_sound_mode);
    pc98_set_gdc_clock(&m, gdc_clock);
    pc98_set_cpu_hz(&m, cpu_hz);
    if(hdi){
        if(!pc98_mount_hdi(&m,hdi)){ fprintf(stderr,"could not mount HDI %s\n",hdi); return 1; }
        if(fm_driver) pc98_load_sound_drivers(&m);
        if(!pc98_boot_hdi(&m)){ fprintf(stderr,"could not boot disk executable\n"); return 1; }
    }
    else if(guest){ if(!pc98_load_program(&m,guest)){ fprintf(stderr,"could not load %s; using built-in demo\n",guest); pc98_load_builtin_text_demo(&m); } }
    else pc98_load_builtin_text_demo(&m);

    const char *load_state=getenv("PC98_LOAD_STATE");
    if(load_state && *load_state && !load_snapshot(&m,load_state)){
        fprintf(stderr,"could not load snapshot %s\n",load_state);
        pc98_destroy(&m);
        return 1;
    }

    const char *ak = getenv("PC98_AUTOKEY_FRAME");
    unsigned autokey_frame = ak ? (unsigned)strtoul(ak,0,0) : 0;
    const char *ake = getenv("PC98_AUTOKEY_END_FRAME");
    unsigned autokey_end_frame = ake ? (unsigned)strtoul(ake,0,0) : 0;
    const char *autokey_name = getenv("PC98_AUTOKEY_NAME");
    if(!autokey_name || !*autokey_name) autokey_name = "SPACE";
    AutoKeyEvent autokey_events[128];
    unsigned autokey_event_count = parse_autokey_script(getenv("PC98_AUTOKEY_SCRIPT"),
                                                         autokey_events, 128);
    /* One emulator frame is one PC-98 vertical period, so the cycles handed
       to the CPU per frame set the emulated machine's clock.  Games that pace
       themselves off VSync only look right when the CPU gets as many cycles
       between retraces as real hardware does; VG2's opening needs a 386-class
       machine before it stops dropping frames. */
    unsigned insn_budget = (unsigned)(cpu_hz / PC98_VSYNC_HZ);
    const char *ib = getenv("PC98_INSN_BUDGET");
    if(ib) insn_budget = (unsigned)strtoul(ib,0,0);
    if(!insn_budget) insn_budget = 1000u;
    int fast = getenv("PC98_FAST") != NULL;
    const char *re = getenv("PC98_RENDER_EVERY");
    unsigned render_every = re ? (unsigned)strtoul(re,0,0) : 1u;
    if(render_every == 0) render_every = 1;
    const char *rs = getenv("PC98_RENDER_START");
    unsigned render_start = rs ? (unsigned)strtoul(rs,0,0) : 0u;
    const char *di = getenv("PC98_DUMP_FRAME_INTERVAL");
    unsigned dump_interval = di ? (unsigned)strtoul(di,0,0) : 50u;
    if(dump_interval == 0) dump_interval = 50u;
    const char *pi = getenv("PC98_PROGRESS_INTERVAL");
    unsigned progress_interval = pi ? (unsigned)strtoul(pi,0,0) : 0u;
    const char *ds = getenv("PC98_DUMP_START");
    unsigned dump_start = ds ? (unsigned)strtoul(ds,0,0) : 0u;
    const char *de = getenv("PC98_DUMP_END");
    unsigned dump_end = de ? (unsigned)strtoul(de,0,0) : 0xffffffffu;
    const char *save_state=getenv("PC98_SAVE_STATE");
    const char *ssf=getenv("PC98_SAVE_STATE_FRAME");
    unsigned save_state_frame=ssf ? (unsigned)strtoul(ssf,0,0) : 0xffffffffu;
    int snapshot_saved=0;
    /* Sound only makes sense when frames are paced in real time. */
    int audio_open = 0;
    unsigned audio_pairs_per_frame = (unsigned)((double)AUDIO_RATE / PC98_VSYNC_HZ);
    if(wav_path && fm_driver){
        wav_open(wav_path, AUDIO_RATE);
        pc98_set_audio_rate(&m, AUDIO_RATE);
    }
    if(!fast && fm_driver){
        SDL_AudioSpec want, got;
        memset(&want,0,sizeof(want));
        want.freq = AUDIO_RATE;
        want.format = AUDIO_S16SYS;
        want.channels = 2;
        want.samples = 1024;
        want.callback = audio_callback;
        if(SDL_OpenAudio(&want,&got) == 0){
            audio_open = 1;
            audio_pairs_per_frame = (unsigned)((double)got.freq / PC98_VSYNC_HZ);
            pc98_set_audio_rate(&m, (unsigned)got.freq);
            SDL_PauseAudio(0);
        } else {
            fprintf(stderr,"SDL_OpenAudio: %s\n", SDL_GetError());
        }
    }
    /* Pace the loop against the PC-98 vertical rate.  The old fixed
       SDL_Delay(18) slept a whole frame period on top of however long the
       frame had just taken to emulate, so the opening ran at whatever
       1/(emulation + 18ms) came to - about half speed.  Sleep only the time
       that is actually left before the next retrace is due. */
    const double frame_ms = 1000.0 / PC98_VSYNC_HZ;
    double next_frame_at = (double)SDL_GetTicks();
    while(m.running && frames < max_frames){
        pc98_poll_input(&m);
        if(ak && frames >= autokey_frame && (!autokey_end_frame || frames < autokey_end_frame))
            apply_autokey(&m, autokey_name);
        for(unsigned ei=0; ei<autokey_event_count; ei++){
            if(frames >= autokey_events[ei].start && frames < autokey_events[ei].end)
                apply_autokey(&m, autokey_events[ei].name);
        }
        pc98_run_frame(&m,insn_budget);
        if(audio_open || g_wav) audio_push_frame(&m, audio_pairs_per_frame, audio_open);
        if(frames >= render_start && (frames % render_every) == 0) pc98_render(&m);
        const char *dd=getenv("PC98_DUMP_FRAMES_DIR");
        if(dd && frames >= dump_start && frames <= dump_end && (frames % dump_interval)==0){
            char fp[512];
            snprintf(fp,sizeof(fp),"%s/shot%04u.bmp",dd,frames);
            SDL_SaveBMP(m.screen,fp);
            fprintf(stderr,"DUMPFRAME %u page=%u latched=%u pitch=%u show=%d active=%ux%u vfp=%u vs=%u vbp=%u row=%u dbl=%u pram=",frames,m.display_page,m.display_page_latched,m.gdc_display_pitch,m.show_graphics,(unsigned)m.gdc_display_active_words,(unsigned)m.gdc_display_active_lines,(unsigned)m.gdc_display_vertical_front_porch,(unsigned)m.gdc_display_vertical_sync_width,(unsigned)m.gdc_display_vertical_back_porch,(unsigned)m.gdc_display_row_height,(unsigned)m.gdc_display_doublescan);
            for(int pidx=0;pidx<16;pidx++) fprintf(stderr,"%02X",m.gdc_display_param_ram[pidx]);
            fprintf(stderr,"\n");
            const char *sd=getenv("PC98_DUMP_STATE_DIR");
            if(sd){
                char sp[512];
                snprintf(sp,sizeof(sp),"%s/state%04u.bin",sd,frames);
                FILE *sf=fopen(sp,"wb");
                if(sf){
                    fwrite(&m.display_page_latched,1,1,sf);
                    fwrite(&m.gdc_display_pitch,1,2,sf);
                    fwrite(m.gdc_display_param_ram,1,16,sf);
                    fwrite(m.display_palette,1,48,sf);
                    fwrite(m.gfx_display_vram,1,sizeof(m.gfx_display_vram),sf);
                    fclose(sf);
                }
            }
        }
        if(progress_interval && (frames % progress_interval)==0){
            u32 csbase=((u32)m.cpu.regs.cs)<<4;
            u16 ip=(m.cpu.regs.eip>=csbase && m.cpu.regs.eip<csbase+0x10000u)?(u16)(m.cpu.regs.eip-csbase):(u16)m.cpu.regs.eip;
            fprintf(stderr,"PROGRESS frame=%u cycles=%llu cs:ip=%04X:%04X halted=%d running=%d page=%u pitch=%u\n",
                    frames,(unsigned long long)m.cpu.cycle_count,m.cpu.regs.cs,ip,m.cpu.halted,m.running,m.display_page_latched,m.gdc_display_pitch);
        }
        if(!snapshot_saved && save_state && *save_state && frames >= save_state_frame){
            snapshot_saved=save_snapshot(&m,save_state);
        }
        if(!fast){
            next_frame_at += frame_ms;
            double now = (double)SDL_GetTicks();
            double left = next_frame_at - now;
            if(left >= 1.0) SDL_Delay((u32)left);
            /* If emulation fell more than a few frames behind, drop the debt
               rather than sprinting to repay it. */
            else if(left < -4.0 * frame_ms) next_frame_at = now;
        }
        frames++;
        /* HLT is an interrupt wait state, not process termination.  The next
           enabled CRTV IRQ wakes the CPU in pc98_raise_irq_vector(). */
    }
    { u32 csbase=((u32)m.cpu.regs.cs)<<4; u16 ip=(m.cpu.regs.eip>=csbase && m.cpu.regs.eip<csbase+0x10000u)?(u16)(m.cpu.regs.eip-csbase):(u16)m.cpu.regs.eip; fprintf(stderr,"final cpu phys_eip=%08X cs:ip=%04X:%04X ds=%04X ss:sp=%04X:%04X ax=%04X bx=%04X cx=%04X dx=%04X halted=%d cycles=%llu crtv_armed=%u crtv_pending=%u\n",m.cpu.regs.eip,m.cpu.regs.cs,ip,m.cpu.regs.ds,m.cpu.regs.ss,(unsigned)(m.cpu.regs.esp&0xffff),(unsigned)(m.cpu.regs.eax&0xffff),(unsigned)(m.cpu.regs.ebx&0xffff),(unsigned)(m.cpu.regs.ecx&0xffff),(unsigned)(m.cpu.regs.edx&0xffff),m.cpu.halted,(unsigned long long)m.cpu.cycle_count,m.gdc_crtv_irq_armed,m.gdc_crtv_irq_pending); u32 ivt0a=0x0Au*4u; u16 int0a_off=(u16)(m.mem[ivt0a]|((u16)m.mem[ivt0a+1]<<8)); u16 int0a_seg=(u16)(m.mem[ivt0a+2]|((u16)m.mem[ivt0a+3]<<8)); fprintf(stderr,"final eflags=%08X int0A=%04X:%04X d6=%04X\n",m.cpu.regs.eflags,int0a_seg,int0a_off,m.d6_seg); }
    if(dump){ pc98_render(&m); SDL_SaveBMP(m.screen, dump); }
    const char *memdump = getenv("PC98_DUMP_MEM");
    if(memdump){ FILE *mf=fopen(memdump,"wb"); if(mf){ fwrite(m.mem,1,PC98_MEM_SIZE,mf); fclose(mf); } }
    const char *vramdump = getenv("PC98_DUMP_VRAM");
    if(vramdump){ FILE *vf=fopen(vramdump,"wb"); if(vf){ fwrite(m.gfx_vram,1,sizeof(m.gfx_vram),vf); fclose(vf); } }
    if(audio_open){ SDL_PauseAudio(1); SDL_CloseAudio(); }
    wav_close();
    pc98_destroy(&m); return 0;
}
