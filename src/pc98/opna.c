#include "pc98/opna.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

/* ---- timers ---------------------------------------------------------
   Count master clocks. Rounding each step to microseconds speeds up PMD.

   Register 27h loads, enables and resets the two flags.  An overflow with
   its enable bit set raises the flag and requests IRQ 12 (fmport_a/_b), and
   clearing both load bits drops the request again (fmtimer_setreg's
   pic_resetirq).  The flags are what the FMP3 driver counts. */

#define TIMER_CTRL_LOAD_A   0x01u
#define TIMER_CTRL_LOAD_B   0x02u
#define TIMER_CTRL_ENABLE_A 0x04u
#define TIMER_CTRL_ENABLE_B 0x08u
#define TIMER_CTRL_RESET_A  0x10u
#define TIMER_CTRL_RESET_B  0x20u

#define OPNA_FM_CHANNELS     6u
#define OPNA_FM_SLOTS        4u

/* Register FFh reads the chip ID: 01h on a YM2608. */
#define OPNA_REG_CHIP_ID     0xFFu
#define OPNA_CHIP_ID_YM2608  0x01u

#define OPNA_TIMER_A_CLOCKS 144u
#define OPNA_TIMER_B_CLOCKS (16u * OPNA_TIMER_A_CLOCKS)

static u64 opna_timer_cycles(const PC98Opna *o, unsigned clocks, unsigned steps){
    double cycles = clocks * (double)steps * o->cpu_hz / PC98_OPNA_CLOCK;
    return cycles < 1.0 ? 1u : (u64)(cycles + 0.5);
}

static u64 opna_timer_a_cycles(const PC98Opna *o){
    return opna_timer_cycles(o, OPNA_TIMER_A_CLOCKS, 1024u - (o->timer_a_count & 0x3FFu));
}

static u64 opna_timer_b_cycles(const PC98Opna *o){
    return opna_timer_cycles(o, OPNA_TIMER_B_CLOCKS, 256u - o->timer_b_count);
}

int pc98_opna_irq_asserted(const PC98Opna *o){
    return o->irq_line != 0;
}

void pc98_opna_ack_irq(PC98Opna *o){
    o->irq_line = 0;
}

int pc98_opna_run_timers(PC98Opna *o, u64 cycle){
    /* fmport_a/fmport_b: raise the flag only if its enable bit is set, and
       re-arm from the overflow rather than from the moment we noticed it. */
    if(o->timer_a_running){
        while(cycle >= o->timer_a_next){
            o->timer_a_next += opna_timer_a_cycles(o);
            if(o->timer_ctrl & TIMER_CTRL_ENABLE_A){ o->status |= 0x01u; o->irq_line = 1; }
        }
    }
    if(o->timer_b_running){
        while(cycle >= o->timer_b_next){
            o->timer_b_next += opna_timer_b_cycles(o);
            if(o->timer_ctrl & TIMER_CTRL_ENABLE_B){ o->status |= 0x02u; o->irq_line = 1; }
        }
    }
    return o->irq_line != 0;
}

static void opna_write_timer_ctrl(PC98Opna *o, u8 value, u64 cycle){
    o->timer_ctrl = value;
    o->status &= (u8)~((value & (TIMER_CTRL_RESET_A|TIMER_CTRL_RESET_B)) >> 4);
    /* A load bit that is already running is left alone: the driver rewrites
       27h on every tick to clear the flag, and restarting the count there
       would stretch every period by the interrupt latency. */
    if(value & TIMER_CTRL_LOAD_A){
        if(!o->timer_a_running){
            o->timer_a_running = 1;
            o->timer_a_next = cycle + opna_timer_a_cycles(o);
        }
    } else {
        o->timer_a_running = 0;
    }
    if(value & TIMER_CTRL_LOAD_B){
        if(!o->timer_b_running){
            o->timer_b_running = 1;
            o->timer_b_next = cycle + opna_timer_b_cycles(o);
        }
    } else {
        o->timer_b_running = 0;
    }
    if(!(value & (TIMER_CTRL_LOAD_A|TIMER_CTRL_LOAD_B))) o->irq_line = 0;
}

/* ---- register writes ------------------------------------------------ */

void pc98_opna_write(PC98Opna *o, unsigned part, int is_data, u8 value, u64 cycle){
    part &= 1u;
    if(!is_data){ o->addr[part] = value; return; }
    u8 a = o->addr[part];
    o->reg[part][a] = value;

    if(part == 0){
        switch(a){
        case 0x24: o->timer_a_count = (u16)((o->timer_a_count & 0x03u) | ((u16)value << 2)); return;
        case 0x25: o->timer_a_count = (u16)((o->timer_a_count & 0x3FCu) | (value & 3u)); return;
        case 0x26: o->timer_b_count = value; return;
        case 0x27:
            opna_write_timer_ctrl(o, value, cycle);
            pc98_fm_write(o->fm, part, a, value);
            return;
        default: break;
        }
        if(a < 0x10u){ /* SSG */
            switch(a){
            case 0x00: case 0x02: case 0x04:
                o->ssg[a>>1].period = (u16)((o->ssg[a>>1].period & 0xF00u) | value); return;
            case 0x01: case 0x03: case 0x05:
                o->ssg[a>>1].period = (u16)((o->ssg[a>>1].period & 0x0FFu) | ((u16)(value & 0x0Fu) << 8)); return;
            case 0x0D:
                o->envelope_counter = 0;
                o->envelope_step = 31;
                o->envelope_attack = (value & 4u) ? 31 : 0;
                o->envelope_running = 1;
                return;
            case 0x06: o->ssg_noise_period = value & 0x1Fu; return;
            case 0x07: o->ssg_mixer = value; return;
            case 0x08: case 0x09: case 0x0A:
                o->ssg[a-0x08].volume = value & 0x0Fu;
                o->ssg[a-0x08].envelope_mode = (value & 0x10u) ? 1u : 0u;
                return;
            default: return;
            }
        }
    }

    if(part == 0u && ((a >= 0x10u && a <= 0x11u) ||
                      (a >= 0x18u && a <= 0x1Du))){
        rhythm_setreg(&o->rhythm, a, value);
        return;
    }

    if(part == 1u && a < 0x12u){
        adpcm_setreg(&o->adpcm, a, value);
        return;
    }

    pc98_fm_write(o->fm, part, a, value);
}

u8 pc98_opna_read(PC98Opna *o, unsigned part, int is_data, u64 cycle){
    pc98_opna_run_timers(o, cycle);
    if(!is_data){
        /* Status: timer flags in bits 0-1, never busy for this model.  188h
           returns them alone; 18Ch adds the ADPCM flags, as in board86.c's
           opna_i188/opna_i18c. */
        if(part & 1u){
            return (u8)((o->status & 0x03u) | adpcm_status(&o->adpcm));
        }
        return o->status;
    }
    if((part & 1u) && o->addr[1] == 0x08u){
        return adpcm_readsample(&o->adpcm);
    }
    if(!(part & 1u) && o->addr[0] == 0x0Eu){
        /* SSG port A: the joystick lines (idle high) and, in bits 6-7, the
           board's interrupt jumper: 00 INT0, 01 INT41, 10 INT6, 11 INT5.
           Drivers (NAX/MUAP98 among them) hook the vector this names, so it
           must name INT5, the IRQ 12 that pc98_try_deliver_fm_irq raises. */
        return 0xFFu;
    }
    if(!(part & 1u) && o->addr[0] == OPNA_REG_CHIP_ID){
        return OPNA_CHIP_ID_YM2608;
    }
    return o->reg[part & 1u][o->addr[part & 1u]];
}

/* PC98_SOUND_SOLO=fmC.S: operator S (1..4) of channel C. */
static void solo_carrier(PC98Fm *fm){
    const char *solo = getenv("PC98_SOUND_SOLO");
    unsigned channel;
    unsigned slot;

    if(!solo || sscanf(solo, "fm%u.%u", &channel, &slot) != 2){
        return;
    }
    if(channel < OPNA_FM_CHANNELS && slot >= 1 && slot <= OPNA_FM_SLOTS){
        pc98_fm_solo_carrier(fm, channel, slot - 1);
    }
}

void pc98_opna_reset(PC98Opna *o){
    PC98Fm *fm = o->fm;
    memset(o, 0, sizeof(*o));
    o->cpu_hz = 16000000.0;
    o->sample_rate = 44100;
    o->ssg_mixer = 0x3F;
    o->ssg_noise_shift = 1;
    o->fm = pc98_fm_reset(fm);
    pc98_fm_set_rate(o->fm, o->sample_rate);
    solo_carrier(o->fm);
    adpcm_initialize(o->sample_rate);
    adpcm_setvol(128u);
    adpcm_reset(&o->adpcm);
    rhythm_initialize(o->sample_rate);
    rhythm_reset(&o->rhythm);
}

void pc98_opna_destroy(PC98Opna *o){
    pc98_fm_free(o->fm);
    o->fm = NULL;
}

void pc98_opna_set_clocks(PC98Opna *o, double cpu_hz, unsigned sample_rate){
    if(cpu_hz > 0.0) o->cpu_hz = cpu_hz;
    if(!sample_rate || sample_rate == o->sample_rate){
        return;
    }

    o->sample_rate = sample_rate;
    pc98_fm_set_rate(o->fm, sample_rate);
    adpcm_initialize(sample_rate);
    adpcm_update(&o->adpcm);
    rhythm_initialize(sample_rate);
}

/* ---- rendering ------------------------------------------------------ */

/* One 32-step envelope shared by all three SSG channels. */
static void advance_envelope(PC98Opna *o){
    if(!o->envelope_running) return;

    const u8 *reg = o->reg[0];
    unsigned period = reg[11] | (reg[12] << 8);
    unsigned interval = period ? period : 1;
    enum { CONTINUE = 8, ALTERNATE = 2, HOLD = 1 };
    u8 shape = reg[13];
    if(++o->envelope_counter < interval){
        return;
    }
    o->envelope_counter = 0;
    if(o->envelope_step){
        o->envelope_step--;
        return;
    }
    if(!(shape & CONTINUE)){
        o->envelope_attack = 0;
        o->envelope_running = 0;
        return;
    }
    if(shape & ALTERNATE) o->envelope_attack ^= 31;
    if(shape & HOLD){
        o->envelope_running = 0;
        return;
    }
    o->envelope_step = 31;
}

/* Amplitudes of the 32 DAC steps, as ymfm measured them (1.5 dB each);
   fixed volume v is step 2v + 1.  The YM2608 boards mix the SSG, a unipolar
   0..V, at 25% of a full FM carrier (18180, fm.cpp): +-2272 once centred. */
enum { SSG_STEPS = 32, SSG_FULL = 2272, SSG_DAC_MAX = 16382 };

static s32 ssg_amplitude(unsigned step){
    static const u16 dac[SSG_STEPS] = {
        0, 32, 78, 141, 178, 222, 262, 306, 369, 441, 509, 585, 701, 836, 965, 1112,
        1334, 1595, 1853, 2146, 2576, 3081, 3576, 4135, 5000, 6006, 7023, 8155,
        9963, 11976, 14132, SSG_DAC_MAX
    };
    return (dac[step] * SSG_FULL + SSG_DAC_MAX / 2) / SSG_DAC_MAX;
}

/* One step of the SSG clock, fM / 32: a half wave lasts `period` of them. */
static s32 ssg_tick(PC98Opna *o, u32 heard){
    s32 mix = 0;

    for(unsigned i = 0; i < PC98_OPNA_SSG_CH; i++){
        PC98OpnaSsg *s = &o->ssg[i];
        if(++s->counter >= (s->period ? s->period : 1u)){
            s->counter = 0;
            s->level ^= 1u;
        }
        if(!((heard >> i) & 1u)){
            continue;
        }

        int tone_off = (o->ssg_mixer >> i) & 1u;
        int noise_off = (o->ssg_mixer >> (i + 3)) & 1u;
        int level = (tone_off | s->level) & (noise_off | o->ssg_noise_level);
        unsigned fixed = s->volume ? s->volume * 2u + 1u : 0u;
        s32 amp = ssg_amplitude(s->envelope_mode ? o->envelope_step ^ o->envelope_attack : fixed);
        mix += level ? amp : -amp;
    }
    advance_envelope(o);

    if(++o->ssg_noise_counter >= (o->ssg_noise_period ? o->ssg_noise_period * 2u : 2u)){
        o->ssg_noise_counter = 0;
        u32 bit = (o->ssg_noise_shift ^ (o->ssg_noise_shift >> 3)) & 1u;
        o->ssg_noise_shift = (o->ssg_noise_shift >> 1) | (bit << 16);
        o->ssg_noise_level = (u8)(o->ssg_noise_shift & 1u);
    }
    return mix;
}

/* The mean of the 5 or 6 SSG clocks in one 44.1 kHz sample: taking only the
   last one would fold the square wave's upper harmonics back as false tones. */
static s32 opna_ssg_sample(PC98Opna *o, u32 heard){
    s32 sum = 0;
    s32 count = 0;

    o->ssg_clock += (u32)(PC98_OPNA_CLOCK / 32.0);
    while(o->ssg_clock >= o->sample_rate){
        o->ssg_clock -= o->sample_rate;
        sum += ssg_tick(o, heard);
        count++;
    }
    if(count){
        o->ssg_mean = sum / count;
    }
    return o->ssg_mean;
}

/* PC98_SOUND_SOLO=SOURCE: only one source is heard, to record it alone:
   fm0..fm5 (fm2.1..fm2.4: one carrier), ssg0..ssg2, rhythm, adpcm, pcm86 (pc98_sound_solo). */
static u32 sound_solo(void){
    static const char *const names[SOUND_SOLO_SOURCES] = {
        "fm0", "fm1", "fm2", "fm3", "fm4", "fm5", "ssg0", "ssg1", "ssg2", "rhythm", "adpcm", "pcm86"
    };
    static int parsed;
    static u32 mask = ~0u;
    if(parsed){
        return mask;
    }
    parsed = 1;

    const char *solo = getenv("PC98_SOUND_SOLO");
    if(!solo){
        return mask;
    }
    for(unsigned i = 0; i < SOUND_SOLO_SOURCES; i++){
        size_t size = strlen(names[i]);
        if(strncmp(solo, names[i], size) == 0 && (solo[size] == '\0' || solo[size] == '.')){
            mask = 1u << i;
        }
    }
    return mask;
}

int pc98_sound_heard(unsigned source){
    return (sound_solo() >> source) & 1u;
}

void pc98_opna_mix(PC98Opna *o, s32 *mix, unsigned frames){
    u32 heard = sound_solo();
    pc98_fm_mix(o->fm, mix, frames, heard);
    if(heard & (1u << SOUND_SOLO_ADPCM)){
        adpcm_getpcm(&o->adpcm, mix, frames);
    }
    if(heard & (1u << SOUND_SOLO_RHYTHM)){
        rhythm_getpcm(&o->rhythm, mix, frames);
    }

    for(unsigned n = 0; n < frames; n++){
        s32 ssg = opna_ssg_sample(o, heard >> SOUND_SOLO_SSG0);
        mix[n * 2u] += ssg;
        mix[n * 2u + 1u] += ssg;
    }
}
