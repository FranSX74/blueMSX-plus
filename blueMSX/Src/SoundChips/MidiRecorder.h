/*****************************************************************************
** blueMSX+ native port - MIDI capture of the sound chips
**
** Records what the PSG, the SCC and the MSX-MUSIC (YM2413) play as a
** Standard MIDI File, one track per chip voice. While recording only the
** register writes are logged, with their emulated time; when it stops they
** are converted (MidiConvert, shared with openMSX's midi_record) and the
** file is written. More than 15 melodic voices split the result in two
** files: PSG and SCC in the first, MSX-MUSIC in the second (-msxmusic).
**
** The chips call the functions below on every register write; they cost
** next to nothing while not recording. Start and stop are called with the
** emulator suspended (they read the emulated time).
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#ifndef MIDI_RECORDER_H
#define MIDI_RECORDER_H

#include "MsxTypes.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { MIDIREC_PSG, MIDIREC_SCC, MIDIREC_OPLL } MidiRecChip;

/* A chip is created: the id it passes to the functions below. */
int  midiRecRegister(MidiRecChip kind);
/* The chip is destroyed: a recording ends its notes. */
void midiRecUnregister(int id);

/* A register write. PSG: 0-15. YM2413: 0x00-0x3F. SCC, in the SCC+ layout:
** 0x00-0x9F the waves of voices 1-5, 0xA0-0xA9 frequencies, 0xAA-0xAE
** volumes, 0xAF channel enable, 0xB0 deformation. */
void midiRecWrite(int id, int reg, UInt8 value);
/* The chip was reset: its voices are silent. */
void midiRecReset(int id);
/* The registers of a chip after a state was loaded (same layout). */
void midiRecSync(int id, const UInt8* regs, int count);

typedef struct {
    int    notes;
    int    drums;
    double seconds;
    char   file2[512];      /* the MSX-MUSIC file when the result was split */
    char   error[256];      /* set when it failed */
} MidiRecResult;

int  midiRecIsRecording(void);
const char* midiRecFilename(void);
/* Returns 0 and sets error when the file cannot be created. */
int  midiRecStart(const char* filename, int simple, int arpeggioChords, int percussion,
                  char* error, int errorSize);
/* Converts and writes the file(s); returns 0 on a write error. */
int  midiRecStop(MidiRecResult* result);

#ifdef __cplusplus
}
#endif

#endif
