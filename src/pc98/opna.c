#include "pc98/opna.h"
#include <string.h>
#include <math.h>

/* ---- timers ---------------------------------------------------------
   This follows NP2/DOSBox-X's fmtimer.c, which is the reference the game's
   pacing is judged against.  Timer A expires 18us*(1024-NA) after it is
   loaded and timer B 288us*(256-NB); the YM2608 counts both in FM sample
   periods, fM/(6*24) = 55.47kHz on the -86's 7.987200MHz clock, so one
   timer-A step is 144 master clocks (18.03us) and a timer-B step sixteen of
   those.  This file previously used half those periods, which ran FMP3's
   song clock at twice NP2's rate.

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

#define OPNA_TIMER_A_US   18.0
#define OPNA_TIMER_B_US  288.0

static u64 opna_timer_cycles(const PC98Opna *o, double us, unsigned steps){
    double cycles = us * (double)steps * o->cpu_hz / 1000000.0;
    return cycles < 1.0 ? 1u : (u64)cycles;
}

static u64 opna_timer_a_cycles(const PC98Opna *o){
    return opna_timer_cycles(o, OPNA_TIMER_A_US, 1024u - (o->timer_a_count & 0x3FFu));
}

static u64 opna_timer_b_cycles(const PC98Opna *o){
    return opna_timer_cycles(o, OPNA_TIMER_B_US, 256u - o->timer_b_count);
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

/* ---- FM operator tables ---------------------------------------------
   The usual OPN pair: a quarter-wave log-sine table and a 2^x table, so an
   operator's output is a single lookup once phase and envelope are summed
   in the logarithmic domain. */

static int opna_tables_ready = 0;
static u16 opna_logsin[256];   /* -log2(sin) in 1/256 units */
static u16 opna_pow2[256];     /* (2^-x - 1) mantissa */

static void opna_build_tables(void){
    if(opna_tables_ready) return;
    for(unsigned i=0;i<256;i++){
        double s = sin(((double)i + 0.5) * M_PI / 512.0);
        double v = -log(s) / log(2.0) * 256.0;
        if(v > 8191.0) v = 8191.0;
        opna_logsin[i] = (u16)(v + 0.5);
        opna_pow2[i] = (u16)((pow(2.0, -((double)i)/256.0) * 2048.0) + 0.5);
    }
    opna_tables_ready = 1;
}

/* attenuation (1/8 dB steps, 0..1023 scaled by 4 here) -> linear sample */
static s32 opna_attenuation_to_linear(int att){
    if(att >= 0x1000) return 0;
    if(att < 0) att = 0;
    int frac = att & 0xFF;
    int shift = att >> 8;
    s32 v = opna_pow2[frac];
    return v >> shift;
}

/* ---- envelope generator ---------------------------------------------
   OPN's envelope counts in 1/8 dB units from 0 (full volume) to 1023
   (silence).  The rate tables below are the standard ones: a rate under 48
   advances the counter every 2^(11-(rate/4)) envelope ticks, and the amount
   it advances cycles through a fixed eight-step pattern. */

static const u8 opna_eg_inc[19][8] = {
    {0,1,0,1,0,1,0,1}, {0,1,0,1,1,1,0,1}, {0,1,1,1,0,1,1,1}, {0,1,1,1,1,1,1,1},
    {1,1,1,1,1,1,1,1}, {1,1,1,2,1,1,1,2}, {1,2,1,2,1,2,1,2}, {1,2,2,2,1,2,2,2},
    {2,2,2,2,2,2,2,2}, {2,2,2,4,2,2,2,4}, {2,4,2,4,2,4,2,4}, {2,4,4,4,2,4,4,4},
    {4,4,4,4,4,4,4,4}, {4,4,4,8,4,4,4,8}, {4,8,4,8,4,8,4,8}, {4,8,8,8,4,8,8,8},
    {8,8,8,8,8,8,8,8}, {16,16,16,16,16,16,16,16}, {0,0,0,0,0,0,0,0},
};

static unsigned opna_eg_shift(unsigned rate){
    return rate < 48u ? 11u - (rate >> 2) : 0u;
}

static unsigned opna_eg_select(unsigned rate){
    if(rate < 48u) return rate & 3u;
    if(rate < 60u) return 4u + (rate - 48u);
    return 17u;
}

/* Effective rate: 2*R + key-scale, clamped, with R==0 meaning "never". */
static unsigned opna_effective_rate(unsigned r, unsigned ksr){
    unsigned rate;
    if(!r) return 0;
    rate = r * 2u + ksr;
    return rate > 63u ? 63u : rate;
}

static unsigned opna_keycode(const PC98OpnaChannel *ch){
    unsigned f11 = (ch->fnum >> 10) & 1u;
    unsigned f10 = (ch->fnum >> 9) & 1u;
    unsigned f9  = (ch->fnum >> 8) & 1u;
    unsigned f8  = (ch->fnum >> 7) & 1u;
    unsigned n3  = f11 & (f10 | f9 | f8);
    unsigned n4  = f11 ? ((f10 & f9 & f8) ? 1u : 0u) : 0u;
    (void)n4;
    return (ch->block << 2) | (f11 << 1) | n3;
}

static void opna_advance_eg(PC98Opna *o, unsigned eg_counter){
    for(unsigned c=0;c<PC98_OPNA_FM_CH;c++){
        PC98OpnaChannel *ch=&o->fm[c];
        unsigned kc = opna_keycode(ch);
        for(unsigned s=0;s<4;s++){
            PC98OpnaSlot *sl=&ch->slot[s];
            unsigned ksr = sl->ks ? (kc >> (3u - sl->ks)) : 0u;
            unsigned r, rate, shift, sel, inc;
            switch(sl->eg_state){
            case 0: r = sl->ar; break;
            case 1: r = sl->dr; break;
            case 2: r = sl->sr; break;
            case 3: r = sl->rr * 2u + 1u; break;
            default: continue;
            }
            rate = opna_effective_rate(r, ksr);
            if(!rate) continue;
            shift = opna_eg_shift(rate);
            if(eg_counter & ((1u << shift) - 1u)) continue;
            sel = opna_eg_select(rate);
            inc = opna_eg_inc[sel][(eg_counter >> shift) & 7u];
            if(!inc) continue;
            if(sl->eg_state == 0){
                if(rate >= 62u){ sl->eg_level = 0; }
                else sl->eg_level += (int)((~sl->eg_level * (int)inc) >> 4);
                if(sl->eg_level <= 0){ sl->eg_level = 0; sl->eg_state = 1; }
            } else {
                sl->eg_level += (int)inc;
                if(sl->eg_state == 1 && sl->eg_level >= (int)(sl->sl * 32u)){
                    sl->eg_state = 2;
                }
                if(sl->eg_level >= 1023){ sl->eg_level = 1023; if(sl->eg_state==3) sl->eg_state=4; }
            }
        }
    }
}

/* ---- register writes ------------------------------------------------ */

static const u8 opna_detune[4][32] = {
    {0},
    {0,0,0,0,0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,2,3,3,3,4,4,4,5,5,6,6,7},
    {1,1,1,1,2,2,2,2,2,3,3,3,4,4,4,5,5,6,6,7,8,8,9,10,11,12,13,14,16,16,16,16},
    {2,2,2,2,4,4,4,4,4,6,6,6,8,8,8,10,10,12,12,14,16,16,18,20,22,24,26,28,32,32,32,32},
};

static void opna_slot_keyon(PC98OpnaSlot *sl){
    sl->phase = 0;
    sl->eg_state = 0;
    if(sl->ar >= 31u) sl->eg_level = 0;
    sl->out1 = sl->out2 = 0;
}

static void opna_slot_keyoff(PC98OpnaSlot *sl){
    if(sl->eg_state < 3) sl->eg_state = 3;
}

static void opna_update_phase_inc(PC98Opna *o, PC98OpnaChannel *ch){
    unsigned kc = opna_keycode(ch);
    for(unsigned s=0;s<4;s++){
        PC98OpnaSlot *sl=&ch->slot[s];
        /* F-number to output frequency: fnum * fM / (144 * 2^(20-block)). */
        double base = (double)ch->fnum * (PC98_OPNA_CLOCK / 144.0);
        double freq = base * pow(2.0, (double)ch->block) / 1048576.0;
        double mul = sl->mul ? (double)sl->mul : 0.5;
        double dt = (double)opna_detune[sl->dt & 3u][kc & 31u] * (PC98_OPNA_CLOCK / 144.0) / 1048576.0;
        if(sl->dt & 4u) dt = -dt;
        double hz = (freq + dt) * mul;
        double inc = hz * 4294967296.0 / (double)(o->sample_rate ? o->sample_rate : 44100u);
        if(inc < 0.0) inc = 0.0;
        sl->phase_inc = (u32)inc;
    }
}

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
        case 0x27: opna_write_timer_ctrl(o, value, cycle); return;
        case 0x28: { /* key on/off: bits 7-4 slots, bits 2-0 channel */
            unsigned c = value & 3u;
            if(c == 3u) return;
            if(value & 0x04u) c += 3u;
            if(c >= PC98_OPNA_FM_CH) return;
            PC98OpnaChannel *ch=&o->fm[c];
            for(unsigned s=0;s<4;s++){
                if(value & (0x10u << s)) opna_slot_keyon(&ch->slot[s]);
                else opna_slot_keyoff(&ch->slot[s]);
            }
            ch->keyon = (u8)(value >> 4);
            return;
        }
        default: break;
        }
        if(a < 0x10u){ /* SSG */
            switch(a){
            case 0x00: case 0x02: case 0x04:
                o->ssg[a>>1].period = (u16)((o->ssg[a>>1].period & 0xF00u) | value); return;
            case 0x01: case 0x03: case 0x05:
                o->ssg[a>>1].period = (u16)((o->ssg[a>>1].period & 0x0FFu) | ((u16)(value & 0x0Fu) << 8)); return;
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

    /* Bank 1 register 10h is the ADPCM flag control; the -86 reports the
       surviving flags back through the 18Ch status (board86.c). */
    if(part == 1u && a == 0x10u){
        if(!(value & 0x80u)) o->adpcm_mask = (u8)~(value & 0x1Cu);
        return;
    }

    /* FM channel registers repeat every three channels per part. */
    unsigned c = a & 3u;
    if(c == 3u) return;
    unsigned chi = c + part * 3u;
    if(chi >= PC98_OPNA_FM_CH) return;
    PC98OpnaChannel *ch = &o->fm[chi];
    unsigned slot = (a >> 2) & 3u;
    /* operator order in the register map is 1,3,2,4 */
    static const u8 slot_map[4] = {0,2,1,3};
    PC98OpnaSlot *sl = &ch->slot[slot_map[slot]];

    if(a >= 0x30u && a < 0x40u){ sl->dt = (value >> 4) & 7u; sl->mul = value & 0x0Fu; opna_update_phase_inc(o,ch); return; }
    if(a >= 0x40u && a < 0x50u){ sl->tl = value & 0x7Fu; return; }
    if(a >= 0x50u && a < 0x60u){ sl->ks = (value >> 6) & 3u; sl->ar = value & 0x1Fu; return; }
    if(a >= 0x60u && a < 0x70u){ sl->dr = value & 0x1Fu; return; }
    if(a >= 0x70u && a < 0x80u){ sl->sr = value & 0x1Fu; return; }
    if(a >= 0x80u && a < 0x90u){ sl->sl = (value >> 4) & 0x0Fu; sl->rr = value & 0x0Fu; return; }
    if(a >= 0x90u && a < 0xA0u){ sl->ssg_eg = value & 0x0Fu; return; }
    if(a >= 0xA0u && a < 0xA4u){
        ch->fnum = (u16)((ch->fnum & 0x700u) | value);
        opna_update_phase_inc(o,ch);
        return;
    }
    if(a >= 0xA4u && a < 0xA8u){
        ch->fnum = (u16)((ch->fnum & 0x0FFu) | ((u16)(value & 7u) << 8));
        ch->block = (value >> 3) & 7u;
        opna_update_phase_inc(o,ch);
        return;
    }
    if(a >= 0xB0u && a < 0xB4u){ ch->feedback = (value >> 3) & 7u; ch->algorithm = value & 7u; return; }
    if(a >= 0xB4u && a < 0xB8u){ ch->pan = value & 0xC0u; return; }
}

u8 pc98_opna_read(PC98Opna *o, unsigned part, int is_data, u64 cycle){
    pc98_opna_run_timers(o, cycle);
    if(!is_data){
        /* Status: timer flags in bits 0-1, never busy for this model.  188h
           returns them alone; 18Ch adds the ADPCM flags, as in board86.c's
           opna_i188/opna_i18c. */
        if(part & 1u) return (u8)((o->status & 0x03u) | (o->adpcm_mask & 0x08u));
        return o->status;
    }
    return o->reg[part & 1u][o->addr[part & 1u]];
}

void pc98_opna_reset(PC98Opna *o){
    memset(o, 0, sizeof(*o));
    opna_build_tables();
    o->cpu_hz = 16000000.0;
    o->sample_rate = 44100;
    o->ssg_mixer = 0x3F;
    o->ssg_noise_shift = 1;
    for(unsigned c=0;c<PC98_OPNA_FM_CH;c++){
        o->fm[c].pan = 0xC0u;
        for(unsigned s=0;s<4;s++){
            o->fm[c].slot[s].eg_state = 4;
            o->fm[c].slot[s].eg_level = 1023;
        }
    }
}

void pc98_opna_set_clocks(PC98Opna *o, double cpu_hz, unsigned sample_rate){
    if(cpu_hz > 0.0) o->cpu_hz = cpu_hz;
    if(sample_rate) o->sample_rate = sample_rate;
    for(unsigned c=0;c<PC98_OPNA_FM_CH;c++) opna_update_phase_inc(o,&o->fm[c]);
}

/* ---- rendering ------------------------------------------------------ */

static s32 opna_operator(PC98OpnaSlot *sl, u32 modulation){
    int att = (sl->eg_level + (int)sl->tl * 8) * 4;
    if(att >= 0x1000) { sl->out2 = sl->out1; sl->out1 = 0; return 0; }
    u32 phase = ((sl->phase >> 22) + modulation) & 0x3FFu;
    unsigned quadrant = (phase >> 8) & 3u;
    unsigned index = (quadrant & 1u) ? (255u - (phase & 0xFFu)) : (phase & 0xFFu);
    int total = (int)opna_logsin[index] + att;
    s32 mag = opna_attenuation_to_linear(total);
    return (quadrant & 2u) ? -mag : mag;
}

static s32 opna_channel(PC98Opna *o, PC98OpnaChannel *ch){
    (void)o;
    PC98OpnaSlot *s1=&ch->slot[0], *s2=&ch->slot[1], *s3=&ch->slot[2], *s4=&ch->slot[3];
    s32 fb = 0;
    if(ch->feedback) fb = ((s1->out1 + s1->out2) << ch->feedback) >> 9;
    s32 o1 = opna_operator(s1, (u32)(fb & 0x3FF));
    s1->out2 = s1->out1; s1->out1 = o1;
    s32 out = 0, o2, o3;
    switch(ch->algorithm){
    case 0:
        o2 = opna_operator(s2, (u32)((o1 >> 1) & 0x3FF));
        o3 = opna_operator(s3, (u32)((o2 >> 1) & 0x3FF));
        out = opna_operator(s4, (u32)((o3 >> 1) & 0x3FF));
        break;
    case 1:
        o2 = opna_operator(s2, 0);
        o3 = opna_operator(s3, (u32)(((o1 + o2) >> 1) & 0x3FF));
        out = opna_operator(s4, (u32)((o3 >> 1) & 0x3FF));
        break;
    case 2:
        o2 = opna_operator(s2, 0);
        o3 = opna_operator(s3, (u32)((o2 >> 1) & 0x3FF));
        out = opna_operator(s4, (u32)(((o1 + o3) >> 1) & 0x3FF));
        break;
    case 3:
        o2 = opna_operator(s2, (u32)((o1 >> 1) & 0x3FF));
        o3 = opna_operator(s3, 0);
        out = opna_operator(s4, (u32)(((o2 + o3) >> 1) & 0x3FF));
        break;
    case 4:
        o2 = opna_operator(s2, (u32)((o1 >> 1) & 0x3FF));
        o3 = opna_operator(s3, 0);
        out = o2 + opna_operator(s4, (u32)((o3 >> 1) & 0x3FF));
        break;
    case 5:
        o2 = opna_operator(s2, (u32)((o1 >> 1) & 0x3FF));
        o3 = opna_operator(s3, (u32)((o1 >> 1) & 0x3FF));
        out = o2 + o3 + opna_operator(s4, (u32)((o1 >> 1) & 0x3FF));
        break;
    case 6:
        o2 = opna_operator(s2, (u32)((o1 >> 1) & 0x3FF));
        out = o2 + opna_operator(s3, 0) + opna_operator(s4, 0);
        break;
    default:
        out = o1 + opna_operator(s2, 0) + opna_operator(s3, 0) + opna_operator(s4, 0);
        break;
    }
    return out;
}

static void opna_step_phases(PC98Opna *o){
    for(unsigned c=0;c<PC98_OPNA_FM_CH;c++)
        for(unsigned s=0;s<4;s++)
            o->fm[c].slot[s].phase += o->fm[c].slot[s].phase_inc;
}

static s32 opna_ssg_sample(PC98Opna *o){
    static const u16 ssg_vol[16] = {
        0, 40, 60, 86, 124, 186, 264, 440, 518, 840, 1196, 1526, 2016, 2602, 3300, 4096
    };
    s32 mix = 0;
    /* The SSG clock is fM/32; step the tone counters at that rate. */
    unsigned steps = (unsigned)((PC98_OPNA_CLOCK / 32.0) / (double)(o->sample_rate ? o->sample_rate : 44100u));
    if(!steps) steps = 1;
    for(unsigned i=0;i<PC98_OPNA_SSG_CH;i++){
        PC98OpnaSsg *s=&o->ssg[i];
        u16 period = s->period ? s->period : 1u;
        s->counter += steps;
        while(s->counter >= period){ s->counter -= period; s->level ^= 1u; }
        int tone_off = (o->ssg_mixer >> i) & 1u;
        int noise_off = (o->ssg_mixer >> (i+3)) & 1u;
        int level = (tone_off ? 1 : s->level) & (noise_off ? 1 : o->ssg_noise_level);
        if(level) mix += ssg_vol[s->volume & 0x0Fu];
        else mix -= ssg_vol[s->volume & 0x0Fu];
    }
    u16 np = o->ssg_noise_period ? (u16)(o->ssg_noise_period * 2u) : 2u;
    o->ssg_noise_counter += steps;
    while(o->ssg_noise_counter >= np){
        o->ssg_noise_counter -= np;
        u32 bit = ((o->ssg_noise_shift >> 0) ^ (o->ssg_noise_shift >> 3)) & 1u;
        o->ssg_noise_shift = (o->ssg_noise_shift >> 1) | (bit << 16);
        o->ssg_noise_level = (u8)(o->ssg_noise_shift & 1u);
    }
    return mix;
}

void pc98_opna_render(PC98Opna *o, s16 *out, unsigned frames){
    static unsigned eg_counter = 0;
    static unsigned eg_accum = 0;
    unsigned rate = o->sample_rate ? o->sample_rate : 44100u;
    /* The envelope generator ticks at fM/(144*3). */
    unsigned eg_per_sample_num = (unsigned)(PC98_OPNA_CLOCK / 432.0);
    for(unsigned n=0;n<frames;n++){
        eg_accum += eg_per_sample_num;
        while(eg_accum >= rate){ eg_accum -= rate; opna_advance_eg(o, ++eg_counter); }

        s32 left = 0, right = 0;
        for(unsigned c=0;c<PC98_OPNA_FM_CH;c++){
            s32 v = opna_channel(o, &o->fm[c]);
            if(o->fm[c].pan & 0x80u) left += v;
            if(o->fm[c].pan & 0x40u) right += v;
        }
        opna_step_phases(o);
        s32 ssg = opna_ssg_sample(o);
        left += ssg; right += ssg;
        left >>= 1; right >>= 1;
        if(left > 32767) left = 32767; else if(left < -32768) left = -32768;
        if(right > 32767) right = 32767; else if(right < -32768) right = -32768;
        out[n*2u] = (s16)left;
        out[n*2u+1u] = (s16)right;
    }
}
