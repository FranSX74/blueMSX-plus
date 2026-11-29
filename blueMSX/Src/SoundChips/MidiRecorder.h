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
** The same conversion can go out live to a MIDI port (midiRecLiveStart),
** like openMSX's MIDI Tap: every chip voice gets a MIDI channel when it
** plays its first note (channel 10 is the drums), in the order they are
** used; the voices beyond 15 are not sent. The clean mode sends it 0.3 s
** late, without glitches and with the arpeggios as chords.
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

/* MIDI channel volume (CC 7, 0-127) of the voices of a chip, for the
** captures and the live output. */
void midiRecSetVolume(MidiRecChip kind, int volume);
int  midiRecGetVolume(MidiRecChip kind);
int  midiRecDefaultVolume(MidiRecChip kind);

/* The Live MIDI Mixer: per chip kind, voice i is PSG A-C, SCC 1-5 or
** MSX-MUSIC 1-9, and the one after them the drums (PSG noise: 3, MSX-MUSIC
** rhythm: 9). Session settings of the live output, from any thread; they
** apply on the next tick (5 ms).
** Muted voices (bit i) send no notes and are left out of the tempo; they
** keep their channels. While any voice of any chip is solo, only the solo
** voices sound. */
void     midiRecSetMuted(MidiRecChip kind, unsigned mask);
unsigned midiRecGetMuted(MidiRecChip kind);
void     midiRecSetSolo(MidiRecChip kind, unsigned mask);
unsigned midiRecGetSolo(MidiRecChip kind);
/* 0-100, times the chip's volume (CC 7); the drums: their velocity. */
void midiRecSetVoiceLevel(MidiRecChip kind, int voice, int level);
int  midiRecGetVoiceLevel(MidiRecChip kind, int voice);
typedef struct {
    int      channel;   /* MIDI channel 0-15, -2 before its chip plays, -1 none */
    int      activity;  /* the velocity sounding now (after the volumes), 0 none */
    unsigned hits;      /* note ons so far: a short note between two looks */
} MidiRecVoice;
/* The voices of the first chip of a kind on the live output; 0 when the
** live output is off or there is no such chip. */
int midiRecLiveVoices(MidiRecChip kind, MidiRecVoice* voices, int max);

/* The live output: `send` gets every MIDI message (status byte included).
** Start again to change the mode; it keeps the channels the voices have. */
typedef void (*MidiRecSend)(const UInt8* message, int length);
void midiRecLiveStart(MidiRecSend send, int clean, int arpeggioChords);
void midiRecLiveStop(void);
int  midiRecLiveIsOn(void);
/* The synthesizer was silenced (the emulator paused): the voices that sound
** start their notes again when it runs. Any thread. */
void midiRecLiveResync(void);
/* The board loads a state: the emulated time it sets is not time that
** went by (the capture goes on from where it was). `running`: over the
** machine that runs now, so its clock is good until then. */
void midiRecLoadBegin(int running);
void midiRecLoadEnd(void);
/* MIDI clock on the live output (Start, 24 pulses per beat, Stop and
** Continue), with the tempo found in the music (MidiTempo): it starts on a
** downbeat once the beats are clear and stops when they are not. */
void midiRecLiveSetClock(int on);
/* A Start went out and no Stop since. Any thread. */
int  midiRecClockRunning(void);
/* -1 off, 0 looking for the beat, 1 found (waiting for a downbeat),
** 2 running. Any thread. */
int  midiRecClockStatus(double* bpm, int* beatsPerBar);
/* While running: the beat of the bar that sounds now (0 the downbeat), else -1. */
int  midiRecClockBeat(void);
/* The board calls it every 5 ms of emulated time. */
void midiRecTick(void);

#ifdef __cplusplus
}
#endif

#endif
