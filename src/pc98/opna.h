#ifndef PC98_OPNA_H
#define PC98_OPNA_H
#include "types.h"
#include "pc98/fm.h"
#include <sound/adpcm.h>
#include <sound/rhythm.h>

/* YM2608 (OPNA) as fitted to the PC-9801-86 sound board.
 *
 *   +---------------------------------------------------------------+
 *   | 188h/18Ah  register address / data, bank 0 (FM 1-3, SSG, timers)|
 *   | 18Ch/18Eh  register address / data, bank 1 (FM 4-6, ADPCM)      |
 *   | reading 188h returns the status: bit 0 timer A, bit 1 timer B   |
 *   | a timer overflow with its enable set raises IRQ 12 (INT 14h)    |
 *   +---------------------------------------------------------------+
 *
 * VG2 drives this through the resident FMP3 driver, whose song clock is
 * counted in timer interrupts; the opening waits on that clock, so the
 * timers alone determine scene pacing.  The FM and SSG generators below
 * exist to make the same registers audible.
 */

#define PC98_OPNA_CLOCK   7987200.0   /* master clock of the -86 board */
#define PC98_OPNA_SSG_CH  3

typedef struct PC98OpnaSsg {
    u16 period;
    u8  volume;
    u8  envelope_mode;
    u32 counter;
    u8  level;          /* current square-wave level */
} PC98OpnaSsg;

typedef struct PC98Opna {
    u8  reg[2][256];
    u8  addr[2];
    u8  status;          /* bit 0 timer A, bit 1 timer B */
    u8  irq_line;        /* IRQ 12 requested and not yet acknowledged */
    u8  timer_ctrl;      /* register 27h */
    u16 timer_a_count;   /* NA, 10 bits */
    u8  timer_b_count;   /* NB, 8 bits */
    u64 timer_a_next;    /* CPU cycle of the next overflow */
    u64 timer_b_next;
    int timer_a_running;
    int timer_b_running;
    double cpu_hz;

    PC98Fm *fm;          /* kept across resets */
    _ADPCM adpcm;
    NP2Rhythm rhythm;
    PC98OpnaSsg ssg[PC98_OPNA_SSG_CH];
    u8  ssg_noise_period;
    u8  ssg_mixer;
    u32 ssg_noise_counter;
    u32 ssg_noise_shift;
    u8  ssg_noise_level;
    u32 ssg_clock;       /* fractions of an SSG clock due, * sample_rate */
    s32 ssg_mean;
    u64 envelope_counter;
    u8 envelope_step;
    u8 envelope_attack;
    u8 envelope_running;

    unsigned sample_rate;
} PC98Opna;

/* `o` must be zeroed before its first reset. */
void pc98_opna_reset(PC98Opna *o);
void pc98_opna_destroy(PC98Opna *o);
void pc98_opna_set_clocks(PC98Opna *o, double cpu_hz, unsigned sample_rate);
void pc98_opna_write(PC98Opna *o, unsigned part, int is_data, u8 value, u64 cycle);
u8   pc98_opna_read(PC98Opna *o, unsigned part, int is_data, u64 cycle);
/* Advance the timers to `cycle`; returns non-zero while IRQ 12 is requested. */
int  pc98_opna_run_timers(PC98Opna *o, u64 cycle);
int  pc98_opna_irq_asserted(const PC98Opna *o);
/* The PIC has taken the request; drop the line until the next overflow. */
void pc98_opna_ack_irq(PC98Opna *o);
/* Add interleaved stereo samples to `mix`, unclamped: the board's mixer
   clamps once, after the PCM. */
void pc98_opna_mix(PC98Opna *o, s32 *mix, unsigned frames);

/* Sound sources PC98_SOUND_SOLO can single out (opna.c). */
enum {
    SOUND_SOLO_FM0 = 0, SOUND_SOLO_SSG0 = 6, SOUND_SOLO_RHYTHM = 9,
    SOUND_SOLO_ADPCM = 10, SOUND_SOLO_PCM86 = 11, SOUND_SOLO_SOURCES = 12
};
int pc98_sound_heard(unsigned source);

#endif
