#include "pc98/pcm86.h"
#include <string.h>

enum {
    PORT_ID = 0xA460,
    PORT_STATUS = 0xA466,
    PORT_FIFO = 0xA468,
    PORT_DAC = 0xA46A,
    PORT_DATA = 0xA46C,

    BOARD_ID_86 = 0x40,         /* 86 board at 188h */
    EXTEND_BIT = 0x01,

    CTRL_PLAY = 0x80,
    CTRL_IRQ_ENABLE = 0x20,
    CTRL_IRQ_FLAG = 0x10,
    CTRL_RESET = 0x08,
    CTRL_RATE = 0x07,

    DAC_8BIT = 0x40,
    DAC_LEFT = 0x20,
    DAC_RIGHT = 0x10,

    VOLUME_SELECT = 0xE0,
    VOLUME_PCM = 0xA0,
    VOLUME_MAX = 15,

    STATUS_FULL = 0x80,
    STATUS_EMPTY = 0x40,

    THRESHOLD_UNIT = 128,
    THRESHOLD_MAX = 0x7FFC,     /* register value FFh */
};

/* DAC rates: 44.1 kHz times 1, 3/4, 1/2, 3/8, 1/4, 3/16, 1/8, 3/32. */
static const double rate_hz[8] = {
    44100.0, 33075.0, 22050.0, 16537.5, 11025.0, 8268.75, 5512.5, 4134.375
};

/* Mixer latency: drained frames wait for 1/50 s of audio before the mixer
   starts taking them, so a mix right after a video frame does not run dry. */
#define PREFILL_SECONDS 0.02

void pc98_pcm86_reset(PC98Pcm86 *p){
    memset(p, 0, sizeof(*p));
    p->threshold = THRESHOLD_UNIT;
    p->extend = EXTEND_BIT;     /* the board BIOS leaves OPNA mode on */
    p->volume = VOLUME_MAX;
}

int pc98_pcm86_opna_extended(const PC98Pcm86 *p){
    return p->extend != 0;
}

void pc98_pcm86_set_clocks(PC98Pcm86 *p, double cpu_hz, unsigned sample_rate){
    p->cpu_hz = cpu_hz;
    p->sample_rate = sample_rate;
}

static double dac_rate(const PC98Pcm86 *p){
    return rate_hz[p->ctrl & CTRL_RATE];
}

/* 1 or 2 channels of 1 or 2 bytes.  No channel bit still clocks one. */
static unsigned frame_bytes(const PC98Pcm86 *p){
    unsigned width = (p->dac & DAC_8BIT) ? 1u : 2u;
    unsigned stereo = (p->dac & DAC_LEFT) && (p->dac & DAC_RIGHT);
    return width * (stereo ? 2u : 1u);
}

static u8 fifo_pop(PC98Pcm86 *p){
    u8 v = p->fifo[p->fifo_read];
    p->fifo_read = (p->fifo_read + 1u) & (PC98_PCM86_FIFO_SIZE - 1u);
    p->fifo_count--;
    return v;
}

static s16 pop_sample(PC98Pcm86 *p){
    if(p->dac & DAC_8BIT){
        return (s16)((s8)fifo_pop(p) * 256);
    }
    u8 hi = fifo_pop(p);
    u8 lo = fifo_pop(p);
    return (s16)((hi << 8) | lo);
}

static void out_push(PC98Pcm86 *p, s16 left, s16 right){
    if(p->out_count == PC98_PCM86_OUT_SIZE){
        p->out_read = (p->out_read + 1u) & (PC98_PCM86_OUT_SIZE - 1u);
        p->out_count--;
    }
    u32 at = (p->out_read + p->out_count) & (PC98_PCM86_OUT_SIZE - 1u);
    p->out[at][0] = left;
    p->out[at][1] = right;
    p->out_count++;
}

/* One DAC clock: a frame from the FIFO, or silence once it is empty.
   A mono stream plays on the side its channel bit names. */
static void clock_dac(PC98Pcm86 *p){
    if(p->fifo_count < frame_bytes(p)){
        out_push(p, 0, 0);
        return;
    }

    int left_on = (p->dac & DAC_LEFT) != 0;
    int right_on = (p->dac & DAC_RIGHT) != 0;
    if(left_on && right_on){
        s16 l = pop_sample(p);
        s16 r = pop_sample(p);
        out_push(p, l, r);
        return;
    }

    s16 s = pop_sample(p);
    out_push(p, left_on ? s : 0, right_on ? s : 0);
}

static void check_irq(PC98Pcm86 *p){
    if(!(p->ctrl & CTRL_PLAY) || !(p->ctrl & CTRL_IRQ_ENABLE)){
        return;
    }
    if(!p->irq_armed || p->irq_flag || p->fifo_count > p->threshold){
        return;
    }
    p->irq_flag = 1;
    p->irq_line = 1;
    p->irq_armed = 0;
}

int pc98_pcm86_run(PC98Pcm86 *p, u64 cycle){
    if(cycle <= p->last_cycle){
        return p->irq_line;
    }
    u64 elapsed = cycle - p->last_cycle;
    p->last_cycle = cycle;
    if(!(p->ctrl & CTRL_PLAY) || p->cpu_hz <= 0.0){
        return p->irq_line;
    }

    /* Clock the DAC once per elapsed sample period.  The threshold is
       checked after each clock so the IRQ lands on the exact sample. */
    p->phase += (double)elapsed * dac_rate(p) / p->cpu_hz;
    u64 clocks = (u64)p->phase;
    p->phase -= (double)clocks;
    if(clocks > PC98_PCM86_OUT_SIZE){
        clocks = PC98_PCM86_OUT_SIZE;
    }
    for(u64 i = 0; i < clocks; i++){
        clock_dac(p);
        check_irq(p);
    }
    p->lr_clock += (u32)clocks;
    return p->irq_line;
}

void pc98_pcm86_ack_irq(PC98Pcm86 *p){
    p->irq_line = 0;
}

static void reset_fifo(PC98Pcm86 *p){
    p->fifo_read = 0;
    p->fifo_count = 0;
}

static void write_ctrl(PC98Pcm86 *p, u8 v, u64 cycle){
    u8 rising = (u8)(~p->ctrl & v);
    if(v & CTRL_RESET){
        reset_fifo(p);
    }
    if(!(v & CTRL_IRQ_FLAG)){
        p->irq_flag = 0;
    }
    if(rising & CTRL_PLAY){
        p->last_cycle = cycle;
        p->phase = 0.0;
    }
    if(rising & (CTRL_PLAY | CTRL_IRQ_ENABLE)){
        p->irq_armed = 1;
    }
    p->ctrl = (u8)(v & ~CTRL_IRQ_FLAG);
}

static void write_dac(PC98Pcm86 *p, u8 v){
    if(!(p->ctrl & CTRL_IRQ_ENABLE)){
        p->dac = v;
        return;
    }
    p->threshold = v == 0xFF ? THRESHOLD_MAX : ((u32)v + 1u) * THRESHOLD_UNIT;
}

/* Only the PCM selector is modelled; the others set the FM levels. */
static void write_volume(PC98Pcm86 *p, u8 v){
    if((v & VOLUME_SELECT) != VOLUME_PCM){
        return;
    }
    p->volume = (u8)(VOLUME_MAX - (v & VOLUME_MAX));
}

static void write_data(PC98Pcm86 *p, u8 v){
    p->irq_armed = 1;
    if(p->fifo_count == PC98_PCM86_FIFO_SIZE){
        return;
    }
    u32 at = (p->fifo_read + p->fifo_count) & (PC98_PCM86_FIFO_SIZE - 1u);
    p->fifo[at] = v;
    p->fifo_count++;
}

void pc98_pcm86_write(PC98Pcm86 *p, u16 port, u8 value, u64 cycle){
    pc98_pcm86_run(p, cycle);
    switch(port){
    case PORT_ID: p->extend = value & EXTEND_BIT; break;
    case PORT_FIFO: write_ctrl(p, value, cycle); break;
    case PORT_DAC: write_dac(p, value); break;
    case PORT_DATA: write_data(p, value); break;
    case PORT_STATUS: write_volume(p, value); break;
    default: break;
    }
    check_irq(p);
}

u8 pc98_pcm86_read(PC98Pcm86 *p, u16 port, u64 cycle){
    pc98_pcm86_run(p, cycle);
    switch(port){
    case PORT_ID: return (u8)(BOARD_ID_86 | p->extend);
    case PORT_STATUS: {
        u8 v = (u8)(p->lr_clock & 1u);
        if(p->fifo_count >= PC98_PCM86_FIFO_SIZE){
            v |= STATUS_FULL;
        }
        if(p->fifo_count == 0){
            v |= STATUS_EMPTY;
        }
        return v;
    }
    case PORT_FIFO: return (u8)(p->ctrl | (p->irq_flag ? CTRL_IRQ_FLAG : 0));
    case PORT_DAC: return p->dac;
    default: return 0xFF;
    }
}

static s16 clamp16(int v){
    if(v > 32767){
        return 32767;
    }
    if(v < -32768){
        return -32768;
    }
    return (s16)v;
}

/* Linear resampling from the DAC rate to the mixer rate. */
void pc98_pcm86_render(PC98Pcm86 *p, s16 *out, unsigned frames){
    if(!p->sample_rate){
        return;
    }
    double step = dac_rate(p) / (double)p->sample_rate;
    u32 prefill = (u32)(dac_rate(p) * PREFILL_SECONDS);
    if(p->out_count < prefill && !(p->ctrl & CTRL_PLAY)){
        prefill = 1;    /* stopped: flush what is left */
    }
    if(p->out_count < prefill){
        return;
    }

    const u32 mask = PC98_PCM86_OUT_SIZE - 1u;
    for(unsigned i = 0; i < frames && p->out_count; i++){
        const s16 *a = p->out[p->out_read];
        const s16 *b = p->out_count > 1 ? p->out[(p->out_read + 1u) & mask] : a;
        double t = p->out_phase;
        for(unsigned c = 0; c < 2; c++){
            int s = (int)((a[c] + (b[c] - a[c]) * t) * p->volume / VOLUME_MAX);
            out[i * 2 + c] = clamp16(out[i * 2 + c] + s);
        }

        p->out_phase += step;
        while(p->out_phase >= 1.0 && p->out_count){
            p->out_phase -= 1.0;
            p->out_read = (p->out_read + 1u) & mask;
            p->out_count--;
        }
    }
}
