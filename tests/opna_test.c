/* Unit checks for the YM2608 model: timer periods against the datasheet
   formulas, and that a keyed-on FM channel actually produces samples. */
#include "pc98/opna.h"
#include <stdio.h>
#include <stdlib.h>
#include <math.h>

static int failures = 0;

static void check(int cond, const char *what){
    if(!cond){ fprintf(stderr,"FAIL: %s\n", what); failures++; }
}

static void write_reg(PC98Opna *o, unsigned part, u8 addr, u8 value, u64 cycle){
    pc98_opna_write(o, part, 0, addr, cycle);
    pc98_opna_write(o, part, 1, value, cycle);
}

static void test_timers(void){
    PC98Opna o;
    pc98_opna_reset(&o);
    /* Pick a CPU clock equal to the OPNA's so a cycle is a master clock. */
    pc98_opna_set_clocks(&o, PC98_OPNA_CLOCK, 44100);

    /* Timer B, NB = 0xC0: 288us * (256 - 192) = 147456 cycles. */
    write_reg(&o, 0, 0x26, 0xC0, 0);
    write_reg(&o, 0, 0x27, 0x0A, 0);      /* load B, enable B */
    check(pc98_opna_run_timers(&o, 147000) == 0, "timer B fires early");
    check(pc98_opna_run_timers(&o, 147456) != 0, "timer B did not fire");
    check((pc98_opna_read(&o, 0, 0, 147456) & 0x02u) != 0, "timer B flag missing");

    /* The PIC acknowledgement drops the edge-triggered request. */
    pc98_opna_ack_irq(&o);
    check(pc98_opna_irq_asserted(&o) == 0, "timer B IRQ not acknowledged");
    write_reg(&o, 0, 0x27, 0x2A, 147456);
    check((pc98_opna_read(&o, 0, 0, 147456) & 0x02u) == 0, "timer B flag not reset");

    /* Timer A, NA = 0: 18us * 1024 = 147456 cycles. */
    write_reg(&o, 0, 0x27, 0x05, 100000);  /* load A, enable A */
    check(pc98_opna_run_timers(&o, 100000 + 147000) == 0, "timer A fires early");
    check(pc98_opna_run_timers(&o, 100000 + 147456) != 0, "timer A did not fire");

    /* Clearing the load bit stops the timer. */
    write_reg(&o, 0, 0x27, 0x30, 200000);
    check(pc98_opna_irq_asserted(&o) == 0, "flags survive a reset write");
    check(pc98_opna_run_timers(&o, 10000000) == 0, "stopped timer still fires");
}

static void test_fm_tone(void){
    PC98Opna o;
    pc98_opna_reset(&o);
    pc98_opna_set_clocks(&o, 16000000.0, 44100);

    /* Channel 1, algorithm 7 (all four operators straight to the output) so a
       single slot is enough to make sound. */
    write_reg(&o, 0, 0xB0, 0x07, 0);
    write_reg(&o, 0, 0xB4, 0xC0, 0);          /* both speakers */
    for(unsigned s=0;s<4;s++){
        write_reg(&o, 0, (u8)(0x30 + s*4), 0x01, 0);   /* DT 0, MUL 1 */
        write_reg(&o, 0, (u8)(0x40 + s*4), 0x00, 0);   /* TL 0 */
        write_reg(&o, 0, (u8)(0x50 + s*4), 0x1F, 0);   /* AR max */
        write_reg(&o, 0, (u8)(0x60 + s*4), 0x00, 0);   /* DR 0 */
        write_reg(&o, 0, (u8)(0x70 + s*4), 0x00, 0);   /* SR 0 */
        write_reg(&o, 0, (u8)(0x80 + s*4), 0x00, 0);   /* SL 0, RR 0 */
    }
    write_reg(&o, 0, 0xA4, 0x22, 0);          /* block 4, F-num high */
    write_reg(&o, 0, 0xA0, 0x69, 0);          /* F-num low */
    write_reg(&o, 0, 0x28, 0xF0, 0);          /* key on all slots, channel 1 */

    enum { FRAMES = 4410 };
    s16 *buf = (s16*)calloc(FRAMES * 2, sizeof(s16));
    pc98_opna_render(&o, buf, FRAMES);
    int peak = 0, zero_crossings = 0, prev = 0;
    for(unsigned i=0;i<FRAMES;i++){
        int v = buf[i*2];
        if(abs(v) > peak) peak = abs(v);
        if((v < 0) != (prev < 0)) zero_crossings++;
        prev = v;
    }
    check(peak > 1000, "keyed-on FM channel is silent");
    /* 0x226 9 at block 4 is a few hundred Hz; a tone must cross zero often. */
    check(zero_crossings > 20, "FM output is not oscillating");

    /* Key off, then let the envelope release; with RR 0 it stays audible, so
       just check the key-off path does not blow up. */
    write_reg(&o, 0, 0x28, 0x00, 0);
    pc98_opna_render(&o, buf, FRAMES);
    free(buf);
}

int main(void){
    test_timers();
    test_fm_tone();
    if(failures){ fprintf(stderr,"%d opna check(s) failed\n", failures); return 1; }
    printf("opna_test: ok\n");
    return 0;
}
