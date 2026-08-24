#ifndef PC98_OPNA_H
#define PC98_OPNA_H
#include "types.h"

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
#define PC98_OPNA_FM_CH   6
#define PC98_OPNA_SSG_CH  3

typedef struct PC98OpnaSlot {
    u8  dt, mul, tl, ks, ar, dr, sr, sl, rr, ssg_eg;
    u32 phase;
    u32 phase_inc;
    int eg_state;       /* 0 attack, 1 decay, 2 sustain, 3 release, 4 off */
    int eg_level;       /* 0 (loud) .. 1023 (silent), in 1/8 dB units */
    s32 out1, out2;     /* feedback history for operator 1 */
} PC98OpnaSlot;

typedef struct PC98OpnaChannel {
    PC98OpnaSlot slot[4];
    u16 fnum;
    u8  block;
    u8  algorithm;
    u8  feedback;
    u8  pan;            /* bit 7 left, bit 6 right */
    u8  keyon;
} PC98OpnaChannel;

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
    u8  adpcm_mask;      /* bank 1 register 10h, as read back through 18Ch */
    u8  timer_ctrl;      /* register 27h */
    u16 timer_a_count;   /* NA, 10 bits */
    u8  timer_b_count;   /* NB, 8 bits */
    u64 timer_a_next;    /* CPU cycle of the next overflow */
    u64 timer_b_next;
    int timer_a_running;
    int timer_b_running;
    double cpu_hz;

    PC98OpnaChannel fm[PC98_OPNA_FM_CH];
    PC98OpnaSsg ssg[PC98_OPNA_SSG_CH];
    u8  ssg_noise_period;
    u8  ssg_mixer;
    u32 ssg_noise_counter;
    u32 ssg_noise_shift;
    u8  ssg_noise_level;

    unsigned sample_rate;
    double fm_step;      /* OPNA FM sample steps per output sample */
    double fm_frac;
    double ssg_step;
    double ssg_frac;
} PC98Opna;

void pc98_opna_reset(PC98Opna *o);
void pc98_opna_set_clocks(PC98Opna *o, double cpu_hz, unsigned sample_rate);
void pc98_opna_write(PC98Opna *o, unsigned part, int is_data, u8 value, u64 cycle);
u8   pc98_opna_read(PC98Opna *o, unsigned part, int is_data, u64 cycle);
/* Advance the timers to `cycle`; returns non-zero while IRQ 12 is requested. */
int  pc98_opna_run_timers(PC98Opna *o, u64 cycle);
int  pc98_opna_irq_asserted(const PC98Opna *o);
/* The PIC has taken the request; drop the line until the next overflow. */
void pc98_opna_ack_irq(PC98Opna *o);
/* Render interleaved stereo samples. */
void pc98_opna_render(PC98Opna *o, s16 *out, unsigned frames);

#endif
