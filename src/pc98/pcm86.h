#ifndef PC98_PCM86_H
#define PC98_PCM86_H
#include "types.h"

/* PC-9801-86 PCM: a 32 KiB FIFO drained by a DAC at one of eight rates.
 *
 *   +--------+--------------------------------------------------------+
 *   | A460h  | read: board ID (4xh = 86 board at 188h); bit 0 OPNA     |
 *   |        | extended mode, writable; clear masks 18Ch/18Eh          |
 *   | A466h  | read: bit 7 FIFO full, bit 6 FIFO empty, bit 0 LR clock |
 *   |        | write: bits 7-5 select, 3-0 attenuation; A0h = PCM      |
 *   | A468h  | bit 7 play, bit 5 IRQ enable, bit 4 IRQ flag (write 0   |
 *   |        | to clear), bit 3 FIFO reset, bits 2-0 rate             |
 *   |        | (44.1k, 33.075k, 22.05k, 16.5375k, 11.025k, ... )      |
 *   | A46Ah  | IRQ enable set: threshold, (n + 1) * 128 bytes          |
 *   |        | otherwise DAC mode: bit 6 8-bit, bit 5 left, bit 4 right|
 *   | A46Ch  | FIFO data; 16-bit samples big-endian, left first       |
 *   +--------+--------------------------------------------------------+
 *
 * The FIFO drains in CPU cycles, so the threshold interrupt (shared with
 * the OPNA on INT5, IRQ 12) comes when the hardware would raise it.
 * Drained samples queue at the DAC rate until the mixer resamples them.
 */

#define PC98_PCM86_FIFO_SIZE 0x8000u
#define PC98_PCM86_OUT_SIZE  0x10000u   /* queued stereo frames, power of 2 */

typedef struct PC98Pcm86 {
    u8  fifo[PC98_PCM86_FIFO_SIZE];
    u32 fifo_read;
    u32 fifo_count;
    u8  ctrl;            /* A468h */
    u8  dac;             /* A46Ah DAC mode */
    u8  extend;          /* A460h bit 0 */
    u8  volume;          /* 15 - PCM attenuation (A466h selector 5) */
    u32 threshold;       /* bytes */
    u8  irq_flag;        /* A468h bit 4 */
    u8  irq_armed;       /* FIFO rose above the threshold since the last IRQ */
    u8  irq_line;        /* requested and not yet taken by the PIC */

    double cpu_hz;
    u64 last_cycle;
    double phase;        /* fraction of a DAC sample already elapsed */
    u32 lr_clock;

    s16 out[PC98_PCM86_OUT_SIZE][2];
    u32 out_read;
    u32 out_count;
    double out_phase;    /* resampler position between queued frames */
    unsigned sample_rate;
} PC98Pcm86;

void pc98_pcm86_reset(PC98Pcm86 *p);
void pc98_pcm86_set_clocks(PC98Pcm86 *p, double cpu_hz, unsigned sample_rate);
void pc98_pcm86_write(PC98Pcm86 *p, u16 port, u8 value, u64 cycle);
u8   pc98_pcm86_read(PC98Pcm86 *p, u16 port, u64 cycle);
/* Drain the FIFO up to `cycle`; returns non-zero while the IRQ is requested. */
int  pc98_pcm86_run(PC98Pcm86 *p, u64 cycle);
/* A460h bit 0: OPNA bank 1 (18Ch/18Eh) answers only while set. */
int  pc98_pcm86_opna_extended(const PC98Pcm86 *p);
/* The PIC has taken the request. */
void pc98_pcm86_ack_irq(PC98Pcm86 *p);
/* Add the drained samples to interleaved stereo `mix`, unclamped. */
void pc98_pcm86_mix(PC98Pcm86 *p, s32 *mix, unsigned frames);

#endif
