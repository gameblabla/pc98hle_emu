/* NP2Kai-compatible YM2608 rhythm register and PCM mixer.
 * Built-in generated waves replace NP2Kai's external 2608_*.wav files. */
#include <compiler.h>
#include <math.h>
#include <sound/rhythm.h>

enum {
    RHYTHM_MAX_FRAMES = 24576,
    RHYTHM_LEVELS = 96,
    RHYTHM_VOLUME = 128
};

static SINT16 rhythm_pcm[NP2_RHYTHM_VOICES][RHYTHM_MAX_FRAMES];
static UINT rhythm_len[NP2_RHYTHM_VOICES];
static UINT rhythm_gain[RHYTHM_LEVELS];

static UINT noise_step(UINT *state)
{
    UINT bit = ((*state >> 0) ^ (*state >> 2) ^
                (*state >> 3) ^ (*state >> 5)) & 1u;
    *state = (*state >> 1) | (bit << 15);

    return *state;
}

static double tone(double time, double duration, double high, double low)
{
    double phase = high * time + (low - high) * time * time /
                   (2.0 * duration);

    return sin(phase * 2.0 * M_PI);
}

static void build_voice(UINT voice, UINT rate, UINT ms)
{
    UINT frames = rate * ms / 1000u;
    UINT noise = 0xACE1u + voice * 0x1111u;
    double duration;

    if(frames > RHYTHM_MAX_FRAMES){
        frames = RHYTHM_MAX_FRAMES;
    }
    rhythm_len[voice] = frames;
    duration = (double)frames / rate;

    for(UINT i = 0; i < frames; i++){
        double time = (double)i / rate;
        double env = exp(-time * (voice == 0u ? 9.0 : 18.0));
        double random = ((double)(noise_step(&noise) & 0xFFFFu) / 32768.0) - 1.0;
        double sample;

        switch(voice){
        case 0:
            sample = tone(time, duration, 115.0, 42.0) * env;
            break;
        case 1:
            sample = (random * 0.75 + sin(time * 2.0 * M_PI * 185.0) * 0.25) * env;
            break;
        case 2:
            sample = random * exp(-time * 55.0);
            break;
        case 3:
            sample = random * exp(-time * 32.0);
            break;
        case 4:
            sample = tone(time, duration, 190.0, 95.0) * env;
            break;
        default:
            sample = (random * 0.35 + sin(time * 2.0 * M_PI * 1250.0) * 0.65) *
                     exp(-time * 45.0);
            break;
        }

        rhythm_pcm[voice][i] = (SINT16)(sample * 28000.0);
    }
}

void rhythm_initialize(UINT rate)
{
    static const UINT lengths_ms[NP2_RHYTHM_VOICES] = {
        450u, 320u, 70u, 170u, 360u, 100u
    };

    for(UINT i = 0; i < RHYTHM_LEVELS; i++){
        rhythm_gain[i] = (UINT)(32768.0 * pow(2.0, (double)i * -3.0 / 40.0));
    }
    for(UINT voice = 0; voice < NP2_RHYTHM_VOICES; voice++){
        build_voice(voice, rate, lengths_ms[voice]);
    }
}

void rhythm_reset(NP2Rhythm *rhythm)
{
    memset(rhythm, 0, sizeof(*rhythm));
}

void rhythm_setreg(NP2Rhythm *rhythm, UINT reg, REG8 value)
{
    if(reg == 0x10u){
        for(UINT voice = 0, bit = 1u; voice < NP2_RHYTHM_VOICES; voice++, bit <<= 1){
            if(!(value & bit)){
                continue;
            }
            if(value & 0x80u){
                rhythm->voice[voice].active = 0;
                continue;
            }

            rhythm->voice[voice].pos = 0;
            rhythm->voice[voice].active = 1;
        }
        return;
    }
    if(reg == 0x11u){
        rhythm->total_level = (UINT8)(~value & 0x3Fu);
        return;
    }
    if(reg < 0x18u || reg >= 0x1Eu){
        return;
    }

    NP2RhythmVoice *voice = &rhythm->voice[reg - 0x18u];
    voice->pan = (UINT8)(((value & 0x80u) >> 7) + ((value & 0x40u) >> 5));
    voice->level = (UINT8)(~value & 0x1Fu);
}

void rhythm_getpcm(NP2Rhythm *rhythm, SINT32 *pcm, UINT count)
{
    for(UINT voice = 0; voice < NP2_RHYTHM_VOICES; voice++){
        NP2RhythmVoice *state = &rhythm->voice[voice];
        UINT level = rhythm->total_level + state->level;

        if(!state->active){
            continue;
        }
        if(level >= RHYTHM_LEVELS){
            level = RHYTHM_LEVELS - 1u;
        }

        SINT32 gain = (SINT32)(rhythm_gain[level] * RHYTHM_VOLUME >> 10);
        for(UINT frame = 0; frame < count; frame++){
            if(state->pos >= rhythm_len[voice]){
                state->active = 0;
                break;
            }

            SINT32 sample = rhythm_pcm[voice][state->pos++] * gain >> 12;
            if(state->pan & 1u){
                pcm[frame * 2u] += sample;
            }
            if(state->pan & 2u){
                pcm[frame * 2u + 1u] += sample;
            }
        }
    }
}
