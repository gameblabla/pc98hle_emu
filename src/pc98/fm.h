#ifndef PC98_FM_H
#define PC98_FM_H
#include "types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* YM2608 FM: six channels of ymfm (src/ymfm), resampled to the host rate. */
typedef struct PC98Fm PC98Fm;

/* Power-on state.  Pass NULL to allocate. */
PC98Fm *pc98_fm_reset(PC98Fm *fm);
void pc98_fm_free(PC98Fm *fm);
void pc98_fm_set_rate(PC98Fm *fm, unsigned sample_rate);
void pc98_fm_write(PC98Fm *fm, unsigned part, u8 addr, u8 value);
/* Silence the other carriers of a channel, each in tune by itself in
   channel 3's special mode.  slot 0..3 = operator 1..4. */
void pc98_fm_solo_carrier(PC98Fm *fm, unsigned channel, unsigned slot);
/* Add the channels in `heard` (bit 0 = channel 1) to interleaved stereo. */
void pc98_fm_mix(PC98Fm *fm, s32 *mix, unsigned frames, u32 heard);

#ifdef __cplusplus
}
#endif

#endif
