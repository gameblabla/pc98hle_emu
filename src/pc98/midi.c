#define TSF_IMPLEMENTATION
#include "../../TinySoundFont/tsf.h"

#include "pc98/midi.h"

#include <stdlib.h>

enum {
    MIDI_CHANNELS = 16,
    MIDI_DRUM_CHANNEL = 9,
    MIDI_DATA_MASK = 0x7F,
    MIDI_STATUS_MASK = 0x80,
    MIDI_REALTIME_MIN = 0xF8,
    MIDI_SYSEX = 0xF0,
    MIDI_SYSEX_END = 0xF7,
    MIDI_SYSTEM_RESET = 0xFF,
    MPU_UART = 0x3F,
    MPU_RESET = 0xFF,
    MPU_ACK = 0xFE,
    MPU_INPUT_EMPTY = 0x80,
};

struct PC98Midi {
    tsf *synth;
    u8 status;
    u8 data[2];
    u8 data_count;
    u8 data_needed;
    u8 reply;
    u8 reply_ready;
    u8 sysex;
};

static const float MIDI_GAIN_DB = -6.0f;

static void midi_reset(PC98Midi *midi){
    tsf_reset(midi->synth);
    midi->status = 0;
    midi->data_count = 0;
    midi->data_needed = 0;
    midi->sysex = 0;

    for(int channel = 0; channel < MIDI_CHANNELS; channel++){
        tsf_channel_set_presetnumber(midi->synth, channel, 0,
                                     channel == MIDI_DRUM_CHANNEL);
    }
}

static void midi_event(PC98Midi *midi){
    int channel = midi->status & 0x0F;
    int first = midi->data[0] & MIDI_DATA_MASK;
    int second = midi->data[1] & MIDI_DATA_MASK;

    switch(midi->status & 0xF0){
    case 0x80:
        tsf_channel_note_off(midi->synth, channel, first);
        break;
    case 0x90:
        if(second == 0){
            tsf_channel_note_off(midi->synth, channel, first);
            break;
        }
        tsf_channel_note_on(midi->synth, channel, first, second / 127.0f);
        break;
    case 0xB0:
        tsf_channel_midi_control(midi->synth, channel, first, second);
        break;
    case 0xC0:
        tsf_channel_set_presetnumber(midi->synth, channel, first,
                                     channel == MIDI_DRUM_CHANNEL);
        break;
    case 0xE0:
        tsf_channel_set_pitchwheel(midi->synth, channel, first | (second << 7));
        break;
    default:
        break;
    }
}

PC98Midi *pc98_midi_create(const char *sf2_path, unsigned rate){
    if(!sf2_path || !rate){
        return NULL;
    }

    PC98Midi *midi = calloc(1, sizeof(*midi));
    if(!midi){
        return NULL;
    }

    midi->synth = tsf_load_filename(sf2_path);
    if(!midi->synth){
        free(midi);
        return NULL;
    }

    tsf_set_output(midi->synth, TSF_STEREO_INTERLEAVED, (int)rate,
                   MIDI_GAIN_DB);
    midi_reset(midi);
    return midi;
}

void pc98_midi_destroy(PC98Midi *midi){
    if(!midi){
        return;
    }

    tsf_close(midi->synth);
    free(midi);
}

void pc98_midi_set_rate(PC98Midi *midi, unsigned rate){
    if(!midi || !rate){
        return;
    }

    tsf_set_output(midi->synth, TSF_STEREO_INTERLEAVED, (int)rate,
                   MIDI_GAIN_DB);
}

u8 pc98_midi_status(const PC98Midi *midi){
    if(!midi){
        return MPU_INPUT_EMPTY;
    }

    return midi->reply_ready ? 0 : MPU_INPUT_EMPTY;
}

u8 pc98_midi_read(PC98Midi *midi){
    if(!midi || !midi->reply_ready){
        return MPU_ACK;
    }

    midi->reply_ready = 0;
    return midi->reply;
}

void pc98_midi_cmd(PC98Midi *midi, u8 command){
    if(!midi){
        return;
    }

    if(command == MPU_RESET){
        midi_reset(midi);
    }

    midi->reply = MPU_ACK;
    midi->reply_ready = 1;
}

void pc98_midi_write(PC98Midi *midi, u8 data){
    if(!midi){
        return;
    }
    if(data >= MIDI_REALTIME_MIN){
        if(data == MIDI_SYSTEM_RESET){
            midi_reset(midi);
        }
        return;
    }
    if(midi->sysex){
        midi->sysex = data != MIDI_SYSEX_END;
        return;
    }
    if(data == MIDI_SYSEX){
        midi->sysex = 1;
        midi->data_count = 0;
        return;
    }
    if(data & MIDI_STATUS_MASK){
        midi->status = data;
        midi->data_count = 0;
        midi->data_needed = (u8)(((data & 0xE0) == 0xC0) ? 1 : 2);
        return;
    }
    if(!(midi->status & MIDI_STATUS_MASK) || !midi->data_needed){
        return;
    }

    midi->data[midi->data_count++] = data & MIDI_DATA_MASK;
    if(midi->data_count < midi->data_needed){
        return;
    }

    midi_event(midi);
    midi->data_count = 0;
}

void pc98_midi_render(PC98Midi *midi, s16 *out, unsigned frames){
    if(!midi || !out || !frames){
        return;
    }

    tsf_render_short(midi->synth, out, (int)frames, 1);
}
