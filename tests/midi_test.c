#include "pc98/midi.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

enum {
    TEST_RATE = 44100,
    TEST_FRAMES = 4096,
    MIDI_NOTE_ON = 0x90,
    MIDI_NOTE_OFF = 0x80,
    MIDI_PROGRAM = 0xC0,
    MPU_UART = 0x3F,
    MPU_RESET = 0xFF,
    MPU_ACK = 0xFE,
    MPU_INPUT_EMPTY = 0x80,
    MPU_OUTPUT_BUSY = 0x40,
};

static void test_mpu(PC98Midi *midi){
    pc98_midi_cmd(midi, MPU_RESET);
    assert((pc98_midi_status(midi) & MPU_INPUT_EMPTY) == 0);
    assert(pc98_midi_read(midi) == MPU_ACK);
    assert((pc98_midi_status(midi) & MPU_INPUT_EMPTY) != 0);

    pc98_midi_cmd(midi, MPU_UART);
    assert(pc98_midi_read(midi) == MPU_ACK);
    assert((pc98_midi_status(midi) & MPU_OUTPUT_BUSY) == 0);
}

static void test_audio(PC98Midi *midi){
    s16 *pcm = calloc(TEST_FRAMES * 2u, sizeof(*pcm));
    assert(pcm);

    pc98_midi_write(midi, MIDI_PROGRAM);
    pc98_midi_write(midi, 0);
    pc98_midi_write(midi, MIDI_NOTE_ON);
    pc98_midi_write(midi, 60);
    pc98_midi_write(midi, 100);
    pc98_midi_write(midi, 64);
    pc98_midi_write(midi, 100);
    pc98_midi_render(midi, pcm, TEST_FRAMES);

    int audible = 0;
    for(unsigned i = 0; i < TEST_FRAMES * 2u; i++){
        if(pcm[i] != 0){
            audible = 1;
            break;
        }
    }
    assert(audible);

    pc98_midi_write(midi, MIDI_NOTE_OFF);
    pc98_midi_write(midi, 60);
    pc98_midi_write(midi, 0);
    free(pcm);
}

int main(int argc, char **argv){
    const char *sf2 = argc > 1 ? argv[1] : "General_User.sf2";
    PC98Midi *midi = pc98_midi_create(sf2, TEST_RATE);
    assert(midi);

    test_mpu(midi);
    test_audio(midi);

    pc98_midi_destroy(midi);
    puts("midi_test: ok");
    return 0;
}
