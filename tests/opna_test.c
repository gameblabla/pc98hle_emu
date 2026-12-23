/* Unit checks for the YM2608 model: timer periods against the datasheet
   formulas, and that a keyed-on FM channel actually produces samples. */
#include "pc98/opna.h"
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>

static int failures = 0;

static void check(int cond, const char *what){
    if(!cond){ fprintf(stderr,"FAIL: %s\n", what); failures++; }
}

static void write_reg(PC98Opna *o, unsigned part, u8 addr, u8 value, u64 cycle){
    pc98_opna_write(o, part, 0, addr, cycle);
    pc98_opna_write(o, part, 1, value, cycle);
}

static void test_timers(void){
    PC98Opna o = {0};
    pc98_opna_reset(&o);
    /* Pick a CPU clock equal to the OPNA's so a cycle is a master clock. */
    pc98_opna_set_clocks(&o, PC98_OPNA_CLOCK, 44100);

    /* Timer B, NB = 0xC0: 2304 clocks * (256 - 192) = 147456 cycles. */
    write_reg(&o, 0, 0x26, 0xC0, 0);
    write_reg(&o, 0, 0x27, 0x0A, 0);      /* load B, enable B */
    check(pc98_opna_run_timers(&o, 147455) == 0, "timer B fires early");
    check(pc98_opna_run_timers(&o, 147456) != 0, "timer B did not fire");
    check((pc98_opna_read(&o, 0, 0, 147456) & 0x02u) != 0, "timer B flag missing");

    /* The PIC acknowledgement drops the edge-triggered request. */
    pc98_opna_ack_irq(&o);
    check(pc98_opna_irq_asserted(&o) == 0, "timer B IRQ not acknowledged");
    write_reg(&o, 0, 0x27, 0x2A, 147456);
    check((pc98_opna_read(&o, 0, 0, 147456) & 0x02u) == 0, "timer B flag not reset");

    /* Timer A, NA = 0: 144 clocks * 1024 = 147456 cycles. */
    write_reg(&o, 0, 0x27, 0x05, 100000);  /* load A, enable A */
    check(pc98_opna_run_timers(&o, 100000 + 147455) == 0, "timer A fires early");
    check(pc98_opna_run_timers(&o, 100000 + 147456) != 0, "timer A did not fire");

    /* Clearing the load bit stops the timer. */
    write_reg(&o, 0, 0x27, 0x30, 200000);
    check(pc98_opna_irq_asserted(&o) == 0, "flags survive a reset write");
    check(pc98_opna_run_timers(&o, 10000000) == 0, "stopped timer still fires");
}

static void test_fm_tone(void){
    PC98Opna o = {0};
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
    s32 *buf = (s32*)calloc(FRAMES * 2, sizeof(s32));
    pc98_opna_mix(&o, buf, FRAMES);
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
    pc98_opna_mix(&o, buf, FRAMES);
    free(buf);
}

/* Key-on code 4 is the first channel of the second bank (PMD part D):
   codes 0-2 and 4-6 name the six channels, 3 and 7 none. */
static void test_fm_bank1_keyon(void){
    static const u8 codes[3] = { 4, 5, 6 };
    for(unsigned c = 0; c < 3; c++){
        PC98Opna o = {0};
        pc98_opna_reset(&o);
        pc98_opna_set_clocks(&o, 16000000.0, 44100);

        write_reg(&o, 1, (u8)(0xB0 + c), 0x07, 0);
        write_reg(&o, 1, (u8)(0xB4 + c), 0xC0, 0);
        for(unsigned s = 0; s < 4; s++){
            write_reg(&o, 1, (u8)(0x30 + s * 4 + c), 0x01, 0);
            write_reg(&o, 1, (u8)(0x40 + s * 4 + c), 0x00, 0);
            write_reg(&o, 1, (u8)(0x50 + s * 4 + c), 0x1F, 0);
        }
        write_reg(&o, 1, (u8)(0xA4 + c), 0x22, 0);
        write_reg(&o, 1, (u8)(0xA0 + c), 0x69, 0);
        write_reg(&o, 0, 0x28, (u8)(0xF0 | codes[c]), 0);

        enum { FRAMES = 2205 };
        s32 buf[FRAMES * 2] = { 0 };
        pc98_opna_mix(&o, buf, FRAMES);
        int peak = 0;
        for(unsigned i = 0; i < FRAMES; i++){
            if(abs(buf[i * 2]) > peak){
                peak = abs(buf[i * 2]);
            }
        }
        char what[64];
        snprintf(what, sizeof what, "key-on code %u is silent", codes[c]);
        check(peak > 1000, what);
    }
}

/* SSG tone A at period 284 is fM / (64 * 284) = 439.4 Hz on the -86's
   7.9872 MHz clock; at 44.1 kHz the tone counter must not lose the
   fraction of fM / 32 per sample (5.66 steps, not 5). */
static void test_ssg_pitch(void){
    PC98Opna o = {0};
    pc98_opna_reset(&o);
    pc98_opna_set_clocks(&o, 16000000.0, 44100);
    write_reg(&o, 0, 0x00, 284 & 0xFF, 0);
    write_reg(&o, 0, 0x01, 284 >> 8, 0);
    write_reg(&o, 0, 0x07, 0x3E, 0);          /* tone A only */
    write_reg(&o, 0, 0x08, 0x0F, 0);

    enum { FRAMES = 44100 };
    s32 *buf = (s32*)calloc(FRAMES * 2, sizeof(s32));
    pc98_opna_mix(&o, buf, FRAMES);
    int rises = 0;
    for(unsigned i = 1; i < FRAMES; i++){
        if(buf[i * 2] > 0 && buf[(i - 1) * 2] <= 0){
            rises++;
        }
    }
    free(buf);
    char what[64];
    snprintf(what, sizeof what, "SSG period 284 plays %d Hz, not 439", rises);
    check(abs(rises - 439) <= 2, what);
}

static void setup_latch_tone(PC98Opna *o){
    pc98_opna_reset(o);
    pc98_opna_set_clocks(o, 16000000.0, 44100);
    write_reg(o, 0, 0xB0, 0x07, 0);
    write_reg(o, 0, 0xB4, 0xC0, 0);
    for(unsigned slot = 0; slot < 4; slot++){
        write_reg(o, 0, (u8)(0x30 + slot * 4), 0x01, 0);
        write_reg(o, 0, (u8)(0x40 + slot * 4), 0x00, 0);
        write_reg(o, 0, (u8)(0x50 + slot * 4), 0x1F, 0);
    }
    write_reg(o, 0, 0xA4, 0x22, 0);
    write_reg(o, 0, 0xA0, 0x69, 0);
    write_reg(o, 0, 0x28, 0xF0, 0);
}

static void test_fnum_latch(void){
    PC98Opna base = {0};
    PC98Opna changed = {0};
    enum { TEST_FRAMES = 64 };
    s32 base_buf[TEST_FRAMES * 2] = {0};
    s32 changed_buf[TEST_FRAMES * 2] = {0};

    setup_latch_tone(&base);
    setup_latch_tone(&changed);

    /* A4h is a latch. Pitch changes only when A0h commits both bytes. */
    write_reg(&changed, 0, 0xA4, 0x3F, 0);
    pc98_opna_mix(&base, base_buf, TEST_FRAMES);
    pc98_opna_mix(&changed, changed_buf, TEST_FRAMES);

    check(memcmp(base_buf, changed_buf, sizeof(base_buf)) == 0,
          "FM high frequency latch changes pitch early");
}

static int sample_peak(const s32 *buf, unsigned frames){
    int peak = 0;

    for(unsigned i = 0; i < frames * 2u; i++){
        int value = abs(buf[i]);
        if(value > peak){
            peak = value;
        }
    }

    return peak;
}

static void test_adpcm(void){
    PC98Opna o = {0};
    enum { TEST_FRAMES = 2048 };
    s32 buf[TEST_FRAMES * 2];
    static const u8 data[] = {0x77, 0x77, 0x77, 0xFF};

    pc98_opna_reset(&o);
    write_reg(&o, 1, 0x01, 0xC0, 0);
    write_reg(&o, 1, 0x02, 0x00, 0);
    write_reg(&o, 1, 0x03, 0x00, 0);
    write_reg(&o, 1, 0x04, 0x00, 0);
    write_reg(&o, 1, 0x05, 0x00, 0);
    write_reg(&o, 1, 0x09, 0xFF, 0);
    write_reg(&o, 1, 0x0A, 0xFF, 0);
    write_reg(&o, 1, 0x0B, 0xFF, 0);
    write_reg(&o, 1, 0x00, 0x60, 0);
    for(unsigned i = 0; i < sizeof(data); i++){
        write_reg(&o, 1, 0x08, data[i], 0);
    }
    write_reg(&o, 1, 0x00, 0x80, 0);
    memset(buf, 0, sizeof(buf));
    pc98_opna_mix(&o, buf, TEST_FRAMES);

    check(sample_peak(buf, TEST_FRAMES) > 100,
          "ADPCM-B playback is silent");
}

static void test_rhythm(void){
    PC98Opna o = {0};
    enum { TEST_FRAMES = 2048 };
    s32 buf[TEST_FRAMES * 2];

    pc98_opna_reset(&o);
    write_reg(&o, 0, 0x11, 0x00, 0);
    write_reg(&o, 0, 0x18, 0xC0, 0);
    write_reg(&o, 0, 0x10, 0x01, 0);
    memset(buf, 0, sizeof(buf));
    pc98_opna_mix(&o, buf, TEST_FRAMES);

    check(sample_peak(buf, TEST_FRAMES) > 100,
          "OPNA rhythm playback is silent");
}

/* Register FFh holds the chip ID: 01h on a YM2608.  PMD86 reads it to
   find the board. */
static void test_chip_id(void){
    PC98Opna o = {0};
    pc98_opna_reset(&o);
    pc98_opna_write(&o, 0, 0, 0xFF, 0);
    check(pc98_opna_read(&o, 0, 1, 0) == 0x01, "YM2608 ID missing");
}

static void test_ssg_envelope(void){
    PC98Opna o = {0};
    s32 buf[512] = {0};
    pc98_opna_reset(&o);
    write_reg(&o, 0, 10, 16, 0);
    write_reg(&o, 0, 11, 32, 0);
    write_reg(&o, 0, 13, 0, 0);
    pc98_opna_mix(&o, buf, 256);
    check(buf[0] > 0 && buf[160] > 0 && buf[160] < buf[0] && !buf[510],
          "SSG envelope must decay to silence");
    write_reg(&o, 0, 13, 0, 0);
    pc98_opna_mix(&o, buf + 510, 1);
    check(buf[510] > 0, "SSG envelope did not restart");
}

/* Peak of SSG tone A at a fixed volume. */
static int ssg_peak(u8 volume){
    enum { TEST_FRAMES = 2205 };
    PC98Opna o = {0};
    s32 buf[TEST_FRAMES * 2] = {0};

    pc98_opna_reset(&o);
    write_reg(&o, 0, 0x00, 0x00, 0);
    write_reg(&o, 0, 0x01, 0x04, 0);          /* 122 Hz */
    write_reg(&o, 0, 0x07, 0x3E, 0);          /* tone A only */
    write_reg(&o, 0, 0x08, volume, 0);
    pc98_opna_mix(&o, buf, TEST_FRAMES);

    return sample_peak(buf, TEST_FRAMES);
}

/* Peak of one full-scale FM carrier: algorithm 7, slot 1 only. */
static int fm_carrier_peak(void){
    enum { TEST_FRAMES = 4410 };
    PC98Opna o = {0};
    s32 *buf = (s32 *)calloc(TEST_FRAMES * 2, sizeof(s32));

    setup_latch_tone(&o);
    for(unsigned slot = 1; slot < 4; slot++){
        write_reg(&o, 0, (u8)(0x40 + slot * 4), 0x7F, 0);
    }
    pc98_opna_mix(&o, buf, TEST_FRAMES);
    int peak = sample_peak(buf, TEST_FRAMES);
    free(buf);

    return peak;
}

/* On YM2608 boards an SSG square (0..V, here centred as +-V/2) spans
   25% of a full FM carrier's peak, and the
   SSG DAC falls 3 dB a step: volume 13 is half of volume 15. */
static void test_ssg_level(void){
    double ratio = 2.0 * ssg_peak(15) / fm_carrier_peak();
    double step = (double)ssg_peak(13) / ssg_peak(15);
    char what[80];

    snprintf(what, sizeof what, "SSG is %.0f%% of FM, not 25%%", ratio * 100);
    check(ratio > 0.23 && ratio < 0.27, what);
    snprintf(what, sizeof what, "SSG volume 13 is %.2f of 15, not 0.50", step);
    check(step > 0.48 && step < 0.52, what);
}

/* LFO vibrato (22h, B4h PMS) must bend an FM tone. */
static void test_fm_lfo(void){
    enum { TEST_FRAMES = 4410 };
    PC98Opna o[2] = {0};
    s32 buf[2][TEST_FRAMES * 2] = {0};

    for(unsigned i = 0; i < 2; i++){
        setup_latch_tone(&o[i]);
        write_reg(&o[i], 0, 0x22, i ? 0x0F : 0x00, 0);
        write_reg(&o[i], 0, 0xB4, 0xC7, 0);
        pc98_opna_mix(&o[i], buf[i], TEST_FRAMES);
    }
    check(memcmp(buf[0], buf[1], sizeof(buf[0])) != 0, "FM LFO is ignored");
}

/* A key-off and key-on written back to back restart the attack: the CPU is
   not slowed by the chip here, so both can land in one FM sample. */
static void test_fm_retrigger(void){
    enum { TEST_FRAMES = 4410, HEAD_FRAMES = 64 };
    PC98Opna o = {0};
    s32 buf[TEST_FRAMES * 2] = {0};

    setup_latch_tone(&o);
    for(unsigned slot = 0; slot < 4; slot++){
        write_reg(&o, 0, (u8)(0x60 + slot * 4), 0x1F, 0);
        write_reg(&o, 0, (u8)(0x80 + slot * 4), 0xFF, 0);
    }
    pc98_opna_mix(&o, buf, TEST_FRAMES);
    memset(buf, 0, sizeof(buf));
    write_reg(&o, 0, 0x28, 0x00, 0);
    write_reg(&o, 0, 0x28, 0xF0, 0);
    pc98_opna_mix(&o, buf, HEAD_FRAMES);
    check(sample_peak(buf, HEAD_FRAMES) > 1000, "FM retrigger is lost");
}

/* Channel 3, special mode, algorithm 4: each carrier of its own, and the
   two together make the whole channel. */
enum { SOLO_FRAMES = 4410, SOLO_WHOLE = 0 };

static void render_carrier(unsigned slot, s32 *mix){
    PC98Fm *fm = pc98_fm_reset(NULL);
    static const u8 regs[][2] = {
        {0x27, 0x40}, {0xB2, 0x04}, {0xB6, 0xC0},
        {0x32, 1}, {0x36, 1}, {0x3A, 1}, {0x3E, 1},
        {0x42, 30}, {0x46, 30}, {0x4A, 10}, {0x4E, 10},
        {0x52, 31}, {0x56, 31}, {0x5A, 31}, {0x5E, 31},
        {0x82, 15}, {0x86, 15}, {0x8A, 15}, {0x8E, 15},
        {0xAD, 0x22}, {0xA9, 0x69}, {0xAE, 0x22}, {0xAA, 0x69},
        {0xAC, 0x1A}, {0xA8, 0x69}, {0xA6, 0x1A}, {0xA2, 0x69},
        {0x28, 0xF2}
    };

    pc98_fm_set_rate(fm, 44100);
    if(slot != SOLO_WHOLE){
        pc98_fm_solo_carrier(fm, 2, slot - 1);
    }
    for(unsigned i = 0; i < sizeof(regs) / sizeof(regs[0]); i++){
        pc98_fm_write(fm, 0, regs[i][0], regs[i][1]);
    }
    memset(mix, 0, SOLO_FRAMES * 2 * sizeof(*mix));
    pc98_fm_mix(fm, mix, SOLO_FRAMES, ~0u);
    pc98_fm_free(fm);
}

static void test_fm_solo_carrier(void){
    static s32 whole[SOLO_FRAMES * 2], second[SOLO_FRAMES * 2], fourth[SOLO_FRAMES * 2];
    int worst = 0;

    render_carrier(SOLO_WHOLE, whole);
    render_carrier(2, second);
    render_carrier(4, fourth);
    for(unsigned i = 0; i < SOLO_FRAMES * 2; i++){
        int off = abs(whole[i] - second[i] - fourth[i]);
        worst = off > worst ? off : worst;
    }
    check(sample_peak(second, SOLO_FRAMES) > 1000, "FM solo: operator 2 heard");
    check(sample_peak(fourth, SOLO_FRAMES) > 1000, "FM solo: operator 4 heard");
    check(worst <= 16, "FM solo: the carriers add up to the channel");
}

int main(void){
    test_ssg_level();
    test_fm_lfo();
    test_fm_retrigger();
    test_fm_solo_carrier();
    test_ssg_envelope();
    test_chip_id();
    test_timers();
    test_fm_tone();
    test_fm_bank1_keyon();
    test_ssg_pitch();
    test_fnum_latch();
    test_adpcm();
    test_rhythm();
    if(getenv("PC98_RHYTHM_ROM") && *getenv("PC98_RHYTHM_ROM")){
        PC98Opna o = {0};
        s32 buf[2] = {0};
        pc98_opna_reset(&o);
        write_reg(&o, 0, 0x18, 0x9F, 0);
        write_reg(&o, 0, 0x10, 1, 0);
        pc98_opna_mix(&o, buf, 1);
        check(buf[0] == -32 && !buf[1], "wrong YM2608 ROM bass drum attack");
    }
    if(failures){ fprintf(stderr,"%d opna check(s) failed\n", failures); return 1; }
    printf("opna_test: ok\n");
    return 0;
}
