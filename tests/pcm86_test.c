/* Unit checks for the PC-9801-86 PCM: board ID, FIFO threshold interrupt
   timing and that FIFO data reaches the output. */
#include "pc98/pcm86.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    PORT_ID = 0xA460,
    PORT_STATUS = 0xA466,
    PORT_FIFO = 0xA468,
    PORT_DAC = 0xA46A,
    PORT_DATA = 0xA46C,

    FIFO_START = 0x80,
    FIFO_IRQ_ENABLE = 0x20,
    FIFO_IRQ_FLAG = 0x10,
    FIFO_RESET = 0x08,
    RATE_44K = 0,

    DAC_16BIT_STEREO = 0x30,
    PCM_VOLUME = 0xA0,          /* A466h selector 5: PCM attenuation */
    ATTENUATION = 8,
    STATUS_FULL = 0x80,
    STATUS_EMPTY = 0x40,

    BOARD_ID_MASK = 0xF0,
    BOARD_ID_86 = 0x40,

    FILL_BYTES = 4096,
    THRESHOLD_REG = 7,          /* (7 + 1) * 128 = 1024 bytes */
    SAMPLE = 0x1234,
};

#define CPU_HZ 8000000.0

static int failures = 0;

static void check(int cond, const char *what){
    if(!cond){
        fprintf(stderr, "FAIL: %s\n", what);
        failures++;
    }
}

/* 16-bit stereo at 44.1 kHz, FILL_BYTES of one big-endian sample value,
   threshold interrupt enabled, playing from cycle 0. */
static void start_stream(PC98Pcm86 *p){
    pc98_pcm86_reset(p);
    pc98_pcm86_set_clocks(p, CPU_HZ, 44100);
    pc98_pcm86_write(p, PORT_FIFO, FIFO_RESET | RATE_44K, 0);
    pc98_pcm86_write(p, PORT_FIFO, RATE_44K, 0);
    pc98_pcm86_write(p, PORT_DAC, DAC_16BIT_STEREO, 0);
    for(unsigned i = 0; i < FILL_BYTES; i += 2){
        pc98_pcm86_write(p, PORT_DATA, SAMPLE >> 8, 0);
        pc98_pcm86_write(p, PORT_DATA, SAMPLE & 0xFF, 0);
    }
    pc98_pcm86_write(p, PORT_FIFO, FIFO_IRQ_ENABLE | RATE_44K, 0);
    pc98_pcm86_write(p, PORT_DAC, THRESHOLD_REG, 0);
    pc98_pcm86_write(p, PORT_FIFO, FIFO_START | FIFO_IRQ_ENABLE | RATE_44K, 0);
}

static void test_board_id(void){
    PC98Pcm86 p;
    pc98_pcm86_reset(&p);
    u8 id = pc98_pcm86_read(&p, PORT_ID, 0);
    check((id & BOARD_ID_MASK) == BOARD_ID_86, "A460 does not report an 86 board");
}

/* 3072 bytes must drain to reach the 1024-byte threshold: 768 stereo
   samples, 768 / 44100 s = 139320 cycles at 8 MHz. */
static void test_threshold_irq(void){
    PC98Pcm86 p;
    start_stream(&p);

    check(pc98_pcm86_run(&p, 130000) == 0, "PCM IRQ fires early");
    check((pc98_pcm86_read(&p, PORT_FIFO, 130000) & FIFO_IRQ_FLAG) == 0, "IRQ flag set early");
    check(pc98_pcm86_run(&p, 140000) != 0, "PCM IRQ did not fire");
    check((pc98_pcm86_read(&p, PORT_FIFO, 140000) & FIFO_IRQ_FLAG) != 0, "IRQ flag missing");
    check((pc98_pcm86_read(&p, PORT_STATUS, 140000) & (STATUS_EMPTY | STATUS_FULL)) == 0,
          "FIFO reported empty or full mid-stream");

    /* The PIC took it; the handler clears the flag by writing bit 4 low. */
    pc98_pcm86_ack_irq(&p);
    check(pc98_pcm86_run(&p, 141000) == 0, "PCM IRQ repeats before refill");
    pc98_pcm86_write(&p, PORT_FIFO, FIFO_START | FIFO_IRQ_ENABLE | RATE_44K, 141000);
    check((pc98_pcm86_read(&p, PORT_FIFO, 141000) & FIFO_IRQ_FLAG) == 0, "IRQ flag not cleared");

    /* Everything drains after 1024 samples. */
    check((pc98_pcm86_read(&p, PORT_STATUS, 200000) & STATUS_EMPTY) != 0, "FIFO not empty");
}

static void test_output(void){
    PC98Pcm86 p;
    start_stream(&p);
    pc98_pcm86_run(&p, 200000);

    enum { FRAMES = 256 };
    s16 out[FRAMES * 2];
    memset(out, 0, sizeof(out));
    pc98_pcm86_render(&p, out, FRAMES);

    int seen = 0;
    for(unsigned i = 0; i < FRAMES * 2; i++){
        seen += out[i] == (s16)SAMPLE;
    }
    check(seen > FRAMES, "FIFO samples missing from output");
}

/* Attenuation n leaves (15 - n) / 15 of the level. */
static void test_volume(void){
    PC98Pcm86 p;
    start_stream(&p);
    pc98_pcm86_write(&p, PORT_STATUS, PCM_VOLUME | ATTENUATION, 0);
    pc98_pcm86_run(&p, 200000);

    s16 out[2] = { 0, 0 };
    pc98_pcm86_render(&p, out, 1);
    s16 expect = (s16)(SAMPLE * (15 - ATTENUATION) / 15);
    check(out[0] >= expect - 1 && out[0] <= expect + 1, "PCM volume ignored");
}

int main(void){
    test_board_id();
    test_threshold_irq();
    test_output();
    test_volume();
    if(failures){
        return 1;
    }
    puts("pcm86_test: ok");
    return 0;
}
