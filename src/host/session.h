#ifndef PC98_HOST_SESSION_H
#define PC98_HOST_SESSION_H

/* Emulator session: owns the machine and everything the headless front end
   and the MCP server need to drive it.  Both talk to the machine through
   here rather than reaching into PC98 directly. */

#include "pc98/pc98.h"
#include "host/dbg.h"
#include "host/media.h"

#define SESSION_AUDIO_RATE 44100u

typedef struct {
    const char *disk_a;
    const char *disk_b[PC98_DISK_B_MAX];   /* drive B changer, first inserted */
    unsigned disk_b_count;
    const char *program;
    const char *sf2;
    double cpu_mhz;
    enum PC98GdcClock gdc_clock;
    unsigned insn_budget;      /* 0 derives it from cpu_mhz */
} SessionConfig;

typedef struct {
    PC98 m;
    unsigned frames;
    unsigned insn_budget;
    unsigned width, height;
    u32 *rgb;                  /* width*height capture scratch */
    s16 *audio;                /* one frame of interleaved stereo */
    unsigned audio_frame_pairs;
    MediaRecorder *rec;
    int rec_audio;
    FILE *wav;
    unsigned long wav_pairs;
    int opened;
} Session;

int  session_open(Session *s, const SessionConfig *cfg);
void session_close(Session *s);

/* Advances whole video frames, feeding any open capture sinks. */
void session_run(Session *s, unsigned frames);
/* Advances single instructions; ignores device timing between them. */
void session_step(Session *s, unsigned insns);

/* Refreshes the capture buffer from the current machine state. */
const u32 *session_frame(Session *s);
int  session_screenshot(Session *s, const char *path);

int  session_record_start(Session *s, const char *path, int with_audio);
void session_record_stop(Session *s);
int  session_wav_start(Session *s, const char *path);
void session_wav_stop(Session *s);

/* Presses one named key (RETURN, Z, KP8, P1LEFT, ...) for the next frame. */
void session_key(Session *s, const char *name);
int  session_key_event(Session *s, const char *name, enum PC98KeyState state);

int  session_dump_mem(const Session *s, const char *path, u32 addr, u32 len);
int  session_dump_vram(const Session *s, const char *path);

/* True for a floppy/hard-disk image rather than a bare executable. */
int  session_path_is_disk(const char *path);

/* Current linear program counter and the default decode width. */
u32  session_pc(const Session *s);
enum DbgBits session_bits(const Session *s);

#endif
