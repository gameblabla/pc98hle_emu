#ifndef PC98_MIDI_H
#define PC98_MIDI_H

#include "types.h"

typedef struct PC98Midi PC98Midi;

PC98Midi *pc98_midi_create(const char *sf2_path, unsigned rate);
void pc98_midi_destroy(PC98Midi *midi);
void pc98_midi_set_rate(PC98Midi *midi, unsigned rate);
u8 pc98_midi_status(const PC98Midi *midi);
u8 pc98_midi_read(PC98Midi *midi);
void pc98_midi_cmd(PC98Midi *midi, u8 command);
void pc98_midi_write(PC98Midi *midi, u8 data);
void pc98_midi_render(PC98Midi *midi, s16 *out, unsigned frames);

#endif
