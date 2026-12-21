#include "pc98/fm.h"
/* The OPN engine templates are only defined inside this source file. */
#include "ymfm/ymfm_opn.cpp"
#include <cmath>
#include <cstring>

/*  registers --> ymfm engine --> history ring --> windowed sinc --> mix
                  55467 Hz (fM / 144)              host rate              */

namespace {

using Engine = ymfm::fm_engine_base<ymfm::opna_registers>;

constexpr double FM_CLOCK = 7987200.0;
constexpr double FM_RATE = FM_CLOCK / 144.0;
constexpr int OUTPUT_MAX = 32767;

/* A full carrier is 4084 in ymfm's output; the board mixer (pc98.c) and
   the rhythm and ADPCM levels are built around 18180. */
constexpr double FM_GAIN = 18180.0 / 4084.0;

constexpr unsigned TAPS = 16;        /* power of two; delays by 0.13 ms */
constexpr unsigned PHASES = 256;
constexpr double PASSBAND = 0.92;    /* of the lower Nyquist */

constexpr u8 REG_LFO = 0x22;
constexpr u8 REG_MODE = 0x27;
constexpr u8 REG_KEYON = 0x28;
constexpr u8 MODE_CH3 = 0xC0;

}

struct PC98Fm {
    ymfm::ymfm_interface host;
    Engine engine{host};
    float filter[PHASES][TAPS];
    float ring[2][TAPS];
    unsigned head;
    double phase;                    /* FM samples due, in [0, 1) after a step */
    double step;                     /* FM samples per host sample */
    u8 released[8];                  /* slots keyed off since the last clock */
    u8 keyed[8];
    u32 heard;
};

static void build_filter(PC98Fm *fm, unsigned sample_rate){
    double cutoff = PASSBAND * std::fmin(1.0, sample_rate / FM_RATE);

    for(unsigned p = 0; p < PHASES; p++){
        double sum = 0.0;

        for(unsigned t = 0; t < TAPS; t++){
            double x = (double)t - (TAPS / 2 - 1) - (double)p / PHASES;
            double sinc = x == 0.0 ? cutoff : std::sin(M_PI * cutoff * x) / (M_PI * x);
            double window = 0.5 + 0.5 * std::cos(2.0 * M_PI * x / (TAPS + 1));
            fm->filter[p][t] = (float)(sinc * window);
            sum += fm->filter[p][t];
        }
        for(unsigned t = 0; t < TAPS; t++){
            fm->filter[p][t] = (float)(fm->filter[p][t] * FM_GAIN / sum);
        }
    }
}

static void clock_engine(PC98Fm *fm){
    Engine::output_data out;

    fm->engine.clock(Engine::ALL_CHANNELS);
    fm->engine.output(out.clear(), 1, OUTPUT_MAX, fm->heard & Engine::ALL_CHANNELS);
    std::memset(fm->released, 0, sizeof(fm->released));

    fm->head = (fm->head + 1) & (TAPS - 1);
    fm->ring[0][fm->head] = (float)out.data[0];
    fm->ring[1][fm->head] = (float)out.data[1];
}

PC98Fm *pc98_fm_reset(PC98Fm *fm){
    if(!fm){
        fm = new PC98Fm();
    }
    fm->engine.reset();
    std::memset(fm->ring, 0, sizeof(fm->ring));
    std::memset(fm->released, 0, sizeof(fm->released));
    std::memset(fm->keyed, 0, sizeof(fm->keyed));
    fm->head = 0;
    fm->phase = 0.0;
    fm->heard = Engine::ALL_CHANNELS;

    return fm;
}

void pc98_fm_free(PC98Fm *fm){
    delete fm;
}

void pc98_fm_set_rate(PC98Fm *fm, unsigned sample_rate){
    fm->step = FM_RATE / sample_rate;
    build_filter(fm, sample_rate);
}

/* The chip samples key-on once per FM clock.  A real CPU is too slow to
   key off and on within one; this one is not, so clock between them. */
static void write_keyon(PC98Fm *fm, u8 value){
    unsigned channel = value & 7u;
    u8 slots = value >> 4;

    if(slots & fm->released[channel]){
        clock_engine(fm);
    }
    fm->released[channel] |= fm->keyed[channel] & (u8)~slots;
    fm->keyed[channel] = slots;
    fm->engine.write(REG_KEYON, value);
}

void pc98_fm_write(PC98Fm *fm, unsigned part, u8 addr, u8 value){
    if(part == 0 && addr == REG_KEYON){
        write_keyon(fm, value);
        return;
    }
    if(part == 0 && addr == REG_MODE){
        fm->engine.write(REG_MODE, value & MODE_CH3);   /* opna.c has the timers */
        return;
    }
    if((part == 0 && addr == REG_LFO) || (addr >= 0x30 && addr < 0xB8)){
        fm->engine.write((u16)(part << 8 | addr), value);
    }
}

void pc98_fm_mix(PC98Fm *fm, s32 *mix, unsigned frames, u32 heard){
    fm->heard = heard;

    for(unsigned n = 0; n < frames; n++){
        fm->phase += fm->step;
        while(fm->phase >= 1.0){
            fm->phase -= 1.0;
            clock_engine(fm);
        }

        const float *taps = fm->filter[(unsigned)(fm->phase * PHASES)];
        float left = 0.0f;
        float right = 0.0f;
        for(unsigned t = 0; t < TAPS; t++){
            unsigned at = (fm->head + 1u + t) & (TAPS - 1);
            left += fm->ring[0][at] * taps[t];
            right += fm->ring[1][at] * taps[t];
        }
        mix[n * 2u] += (s32)std::lrintf(left);
        mix[n * 2u + 1u] += (s32)std::lrintf(right);
    }
}
