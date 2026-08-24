#ifndef NP2_RHYTHM_H
#define NP2_RHYTHM_H

#include <sound/sound.h>

enum { NP2_RHYTHM_VOICES = 6 };

typedef struct NP2RhythmVoice {
    UINT pos;
    UINT8 active;
    UINT8 pan;
    UINT8 level;
} NP2RhythmVoice;

typedef struct NP2Rhythm {
    NP2RhythmVoice voice[NP2_RHYTHM_VOICES];
    UINT8 total_level;
} NP2Rhythm;

void rhythm_initialize(UINT rate);
void rhythm_reset(NP2Rhythm *rhythm);
void rhythm_setreg(NP2Rhythm *rhythm, UINT reg, REG8 value);
void rhythm_getpcm(NP2Rhythm *rhythm, SINT32 *pcm, UINT count);

#endif
