/*****************************************************************************
** blueMSX+ native port - MIDI on Windows (WinMM)
**
** PlatformMidi.c's Windows twin, with the same behaviour on top of WinMM:
** "MIDI out" (MSX-MIDI, SFG, Music Module... to a synth), "MIDI in" and
** "Keyboard in" (the Yamaha YK keyboards), and "Sound chips out" (the PSG,
** SCC and MSX-MUSIC as MIDI, from MidiRecorder, with its clock). MT-32 to
** GM program mapping, a note counter per key for the keyboards with an
** optional channel filter, and silence while the emulator is paused.
**
** A device is kept in the properties by its name, which survives devices
** coming and going; Win32Midi.c's "midi-out", "midi-out-N" and "midi-in-N"
** are still understood. Windows has no ports of an application's own, so
** there is no "virtual": loopMIDI (or similar) makes a port to route through.
** A device opened twice (say, the synth for MIDI out and for the sound
** chips) is opened once and shared.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>

#include "Platform.h"
#include "PlatformInternal.h"
#include "ArchMidi.h"
#include "Language.h"
#include "MidiRecorder.h"
#include "Properties.h"
#include "SaveState.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _MSC_VER
#pragma comment(lib, "winmm.lib")
#endif

static const UInt8 MT32toGM[128] = {
    0,   1,   2,   4,   4,   5,   5,   3,   16,  16,
    16,  16,  19,  19,  19,  21,  6,   6,   6,   7,
    7,   7,   8,   8,   62,  57,  63,  58,  38,  38,
    39,  39,  88,  33,  52,  35,  97,  100, 38,  39,
    14,  102, 68,  103, 44,  92,  46,  80,  48,  49,
    51,  45,  40,  40,  42,  42,  43,  46,  46,  24,
    25,  28,  27,  104, 32,  32,  34,  33,  36,  37,
    39,  35,  79,  73,  76,  72,  74,  75,  64,  65,
    66,  67,  71,  71,  69,  70,  60,  22,  56,  59,
    57,  63,  60,  60,  58,  61,  61,  11,  11,  99,
    100, 9,   14,  13,  12,  107, 106, 77,  78,  78,
    76,  111, 47,  117, 127, 115, 118, 116, 118, 126,
    121, 121, 55,  124, 120, 125, 126, 127
};

#define MAX_SYSEX 4096
#define MAX_OPEN  4

struct ArchMidi {
    int          device;        /* in: 0 MIDI in, 1 keyboard; out: 0; -1 none */
    ArchMidiInCb callback;
    void*        ref;
};

/* A byte stream cut into messages: running status, system exclusive and
** real-time bytes in between, as an MSX MIDI interface sends them. */
typedef struct {
    UInt8 status;               /* 0: none yet */
    UInt8 data[2];
    int   have, need;
    UInt8 sysex[MAX_SYSEX];
    int   sysexLength;          /* -1: not in one */
} Parser;

/* WinMM handles, shared by the users of one device. */
typedef struct {
    char      id[256];
    HMIDIOUT  handle;
    int       refs;
} OpenOut;

#define SYSEX_BUFFERS 2

typedef struct {
    char      id[256];
    HMIDIIN   handle;
    int       refs;
    int       closing;          /* buffers coming back are not queued again */
    MIDIHDR   header[SYSEX_BUFFERS];
    char      sysex[SYSEX_BUFFERS][MAX_SYSEX];
} OpenIn;

typedef struct {
    int       slot;             /* OpenIn index, -1 closed */
    int       refCount;
    ArchMidi* owner;
    int       notes[256];
} InDevice;

static SRWLOCK lock = SRWLOCK_INIT;
static struct {
    int      ready;
    OpenOut  outs[MAX_OPEN];
    OpenIn   ins[MAX_OPEN];

    int      out;               /* OpenOut index of MIDI out, -1 closed */
    int      outRefs;
    Parser   parser;
    int      noteOn;
    int      program[16];       /* last program per channel, -1 none */
    int      mt32ToGm;

    InDevice in[2];
    int      channelFilter;     /* 0 all, else channel + 1 */

    int      enabled;
    int      tap;               /* OpenOut index of "Sound chips out", -1 closed */
} midi;

static void init(void)          /* with the lock */
{
    int i;
    if (midi.ready) return;
    midi.ready = 1;
    midi.out = midi.tap = -1;
    midi.in[0].slot = midi.in[1].slot = -1;
    for (i = 0; i < 16; i++) midi.program[i] = -1;
    midi.parser.sysexLength = -1;
    midi.enabled = 1;
}

static void openError(const char* id)
{
    char msg[512];
    snprintf(msg, sizeof(msg), langErrorMidiOpenFailed(), id);
    platformFrontendMessage(FRONTEND_MESSAGE_ERROR, msg);
}

/* ---- Devices and their names ---------------------------------------------- */

static void wideToUtf8(const WCHAR* in, char* out, int outSize)
{
    if (WideCharToMultiByte(CP_UTF8, 0, in, -1, out, outSize, NULL, NULL) == 0) out[0] = 0;
}

/* Device `index` (or MIDI_MAPPER) by name; 0 when it does not exist. */
static int deviceName(int output, UINT index, char* name, int size)
{
    if (output) {
        MIDIOUTCAPSW caps;
        if (midiOutGetDevCapsW(index, &caps, sizeof(caps)) != MMSYSERR_NOERROR) return 0;
        wideToUtf8(caps.szPname, name, size);
    }
    else {
        MIDIINCAPSW caps;
        if (midiInGetDevCapsW(index, &caps, sizeof(caps)) != MMSYSERR_NOERROR) return 0;
        wideToUtf8(caps.szPname, name, size);
    }
    return 1;
}

/* The devices as the properties name them: the device's name, with " #2",
** " #3" when names repeat. The MIDI mapper goes first among the outputs. */
static int listDevices(int output, PlatformMidiPort* ports, int max, UINT* indexes)
{
    UINT count = output ? midiOutGetNumDevs() : midiInGetNumDevs();
    int  n = 0;
    UINT i;

    if (output && count > 0) {
        char name[256];
        if (deviceName(1, MIDI_MAPPER, name, sizeof(name))) {
            if (n < max) {
                snprintf(ports[n].id, sizeof(ports[n].id), "%s", name);
                snprintf(ports[n].name, sizeof(ports[n].name), "%s", name);
                if (indexes) indexes[n] = MIDI_MAPPER;
            }
            n++;
        }
    }
    for (i = 0; i < count; i++) {
        char name[256], id[256];
        int  same = 0, k;
        if (!deviceName(output, i, name, sizeof(name))) continue;
        for (k = 0; k < n && k < max; k++) {
            if (strncmp(ports[k].name, name, sizeof(ports[k].name)) == 0) same++;
        }
        if (same) snprintf(id, sizeof(id), "%s #%d", name, same + 1);
        else      snprintf(id, sizeof(id), "%s", name);
        if (n < max) {
            snprintf(ports[n].id, sizeof(ports[n].id), "%s", id);
            snprintf(ports[n].name, sizeof(ports[n].name), "%s", name);
            if (indexes) indexes[n] = i;
        }
        n++;
    }
    return n;
}

/* The WinMM device for an id of the properties; 0 when there is none. */
static int findDevice(int output, const char* id, UINT* index)
{
    PlatformMidiPort ports[64];
    UINT indexes[64];
    int  n, i;
    unsigned legacy;

    /* Win32Midi.c's ids. */
    if (output && strcmp(id, "midi-out") == 0) { *index = MIDI_MAPPER; return 1; }
    if (sscanf(id, output ? "midi-out-%u" : "midi-in-%u", &legacy) == 1) {
        char name[256];
        if (!deviceName(output, legacy, name, sizeof(name))) return 0;
        *index = legacy;
        return 1;
    }

    n = listDevices(output, ports, 64, indexes);
    for (i = 0; i < n && i < 64; i++) {
        if (strcmp(ports[i].id, id) == 0) {
            *index = indexes[i];
            return 1;
        }
    }
    return 0;
}

/* ---- Outputs ----------------------------------------------------------------- */

/* The id that failed to open under the lock, shown once it is released:
** the message box must not keep the other threads waiting. */
static char failedOut[256];

static void showFailedOut(void)         /* without the lock */
{
    char id[256];
    AcquireSRWLockExclusive(&lock);
    snprintf(id, sizeof(id), "%s", failedOut);
    failedOut[0] = 0;
    ReleaseSRWLockExclusive(&lock);
    if (id[0] != 0) openError(id);
}

/* An open output slot for `id`, shared; -1 when not (see showFailedOut). */
static int openOut(const char* id)      /* with the lock */
{
    UINT index;
    int  i, slot = -1;

    if (id == NULL || id[0] == 0) return -1;
    for (i = 0; i < MAX_OPEN; i++) {
        if (midi.outs[i].refs > 0 && strcmp(midi.outs[i].id, id) == 0) {
            midi.outs[i].refs++;
            return i;
        }
        if (midi.outs[i].refs == 0 && slot < 0) slot = i;
    }
    if (slot < 0 || !findDevice(1, id, &index) ||
        midiOutOpen(&midi.outs[slot].handle, index, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) {
        snprintf(failedOut, sizeof(failedOut), "%s", id);
        return -1;
    }
    snprintf(midi.outs[slot].id, sizeof(midi.outs[slot].id), "%s", id);
    midi.outs[slot].refs = 1;
    return slot;
}

static void closeOut(int slot)          /* with the lock */
{
    if (slot < 0 || midi.outs[slot].refs <= 0) return;
    if (--midi.outs[slot].refs == 0) {
        midiOutReset(midi.outs[slot].handle);
        midiOutClose(midi.outs[slot].handle);
        midi.outs[slot].handle = NULL;
    }
}

static void sendShort(int slot, UInt8 status, UInt8 d1, UInt8 d2)
{
    if (slot < 0) return;
    midiOutShortMsg(midi.outs[slot].handle, (DWORD)status | ((DWORD)d1 << 8) | ((DWORD)d2 << 16));
}

/* Waits for the driver to take it, as Win32Midi.c does. */
static void sendLong(int slot, const UInt8* data, int length)
{
    MIDIHDR header;
    HMIDIOUT h;
    int tries = 50;

    if (slot < 0 || length <= 0) return;
    h = midi.outs[slot].handle;
    memset(&header, 0, sizeof(header));
    header.lpData = (LPSTR)data;
    header.dwBufferLength = (DWORD)length;
    if (midiOutPrepareHeader(h, &header, sizeof(header)) != MMSYSERR_NOERROR) return;
    if (midiOutLongMsg(h, &header, sizeof(header)) == MMSYSERR_NOERROR) {
        while (!(header.dwFlags & MHDR_DONE) && --tries) Sleep(1);
    }
    midiOutUnprepareHeader(h, &header, sizeof(header));
}

static void allSoundOff(int slot)
{
    int ch;
    for (ch = 0; ch < 16; ch++) {
        sendShort(slot, (UInt8)(0xb0 | ch), 120, 0);    /* all sounds off */
        sendShort(slot, (UInt8)(0xb0 | ch), 123, 0);    /* all notes off */
    }
}

static void sendProgram(int channel, int program)
{
    sendShort(midi.out, (UInt8)(0xc0 | channel), midi.mt32ToGm ? MT32toGM[program & 0x7f] : (UInt8)program, 0);
}

/* Data bytes after a status byte. */
static int dataLength(UInt8 status)
{
    switch (status & 0xf0) {
    case 0xc0: case 0xd0: return 1;
    case 0xf0:
        switch (status) {
        case 0xf1: case 0xf3: return 1;
        case 0xf2:            return 2;
        default:              return 0;
        }
    default:   return 2;
    }
}

static void parserReset(Parser* p)
{
    p->status = 0;
    p->have = p->need = 0;
    p->sysexLength = -1;
}

/* One complete short message from MIDI out. */
static void outMessage(UInt8 status, UInt8 d1, UInt8 d2)
{
    switch (status & 0xf0) {
    case 0x90:
        if (d2 > 0) midi.noteOn = 1;
        break;
    case 0xc0:
        midi.program[status & 15] = d1 & 0x7f;
        if (midi.mt32ToGm) d1 = MT32toGM[d1 & 0x7f];
        break;
    }
    sendShort(midi.out, status, d1, d2);
}

ArchMidi* archMidiOutCreate(int device)
{
    Properties* p = propGetGlobalProperties();
    ArchMidi* archMidi = (ArchMidi*)calloc(1, sizeof(ArchMidi));
    if (archMidi == NULL) return NULL;
    archMidi->device = -1;
    if (device != 0) return archMidi;

    AcquireSRWLockExclusive(&lock);
    init();
    if (midi.out < 0) {
        midi.out = openOut(p->sound.MidiOut.name);
        midi.outRefs = 0;
        parserReset(&midi.parser);
    }
    if (midi.out >= 0) {
        midi.outRefs++;
        archMidi->device = 0;
    }
    ReleaseSRWLockExclusive(&lock);
    showFailedOut();
    return archMidi;
}

void archMidiOutDestroy(ArchMidi* archMidi)
{
    if (archMidi == NULL) return;
    AcquireSRWLockExclusive(&lock);
    if (archMidi->device == 0 && midi.out >= 0 && --midi.outRefs <= 0) {
        allSoundOff(midi.out);
        closeOut(midi.out);
        midi.out = -1;
    }
    ReleaseSRWLockExclusive(&lock);
    free(archMidi);
}

void archMidiOutTransmit(ArchMidi* archMidi, UInt8 value)
{
    Parser* p = &midi.parser;

    if (archMidi == NULL || archMidi->device != 0) return;
    AcquireSRWLockExclusive(&lock);
    if (midi.out < 0) {
        ReleaseSRWLockExclusive(&lock);
        return;
    }
    if (value >= 0xf8) {                    /* real time: may come anywhere */
        sendShort(midi.out, value, 0, 0);
    }
    else if (value == 0xf0) {
        p->sysexLength = 0;
        p->sysex[p->sysexLength++] = value;
        p->status = 0;
    }
    else if (p->sysexLength >= 0) {
        if (p->sysexLength < MAX_SYSEX) p->sysex[p->sysexLength++] = value;
        else                            p->sysexLength = MAX_SYSEX + 1;   /* too long: dropped */
        if (value == 0xf7) {
            if (p->sysexLength <= MAX_SYSEX) sendLong(midi.out, p->sysex, p->sysexLength);
            p->sysexLength = -1;
        }
        else if (value & 0x80) {            /* a status byte ends it unfinished */
            p->sysexLength = -1;
            p->status = value;
            p->have = 0;
            p->need = dataLength(value);
            if (p->need == 0) {
                sendShort(midi.out, value, 0, 0);
                if (value >= 0xf0) p->status = 0;
            }
        }
    }
    else if (value & 0x80) {
        p->status = value;
        p->have = 0;
        p->need = dataLength(value);
        if (p->need == 0) {                 /* tune request, end of exclusive */
            sendShort(midi.out, value, 0, 0);
            p->status = 0;
        }
    }
    else if (p->status != 0) {              /* data, also under running status */
        p->data[p->have++] = value;
        if (p->have == p->need) {
            outMessage(p->status, p->data[0], p->need > 1 ? p->data[1] : 0);
            p->have = 0;
            if (p->status >= 0xf0) p->status = 0;   /* system messages have no running status */
        }
    }
    ReleaseSRWLockExclusive(&lock);
}

int archMidiGetNoteOn(void)
{
    int on;
    AcquireSRWLockExclusive(&lock);
    on = midi.noteOn;
    midi.noteOn = 0;
    ReleaseSRWLockExclusive(&lock);
    return on;
}

/* The synth's volume belongs to the synth; the mixer slider is not applied. */
void archMidiUpdateVolume(int left, int right) { (void)left; (void)right; }

void archMidiEnable(int enable)
{
    int resumed;
    AcquireSRWLockExclusive(&lock);
    init();
    if (midi.enabled && !enable && midi.out >= 0) allSoundOff(midi.out);
    /* The sound chips' notes stop too, and their MIDI clock; they start
    ** again when it runs. */
    if (midi.enabled && !enable && midi.tap >= 0) {
        if (midiRecClockRunning()) sendShort(midi.tap, 0xfc, 0, 0);
        allSoundOff(midi.tap);
    }
    resumed = !midi.enabled && enable;
    midi.enabled = enable;
    ReleaseSRWLockExclusive(&lock);
    if (resumed) midiRecLiveResync();
}

/* ---- The sound chips as MIDI (MidiRecorder's live output) ---------------- */

int platformMidiTapOpen(const char* id)
{
    int ok;
    AcquireSRWLockExclusive(&lock);
    init();
    if (midi.tap >= 0) {
        allSoundOff(midi.tap);
        closeOut(midi.tap);
    }
    midi.tap = openOut(id);
    ok = midi.tap >= 0;
    ReleaseSRWLockExclusive(&lock);
    showFailedOut();
    return ok;
}

void platformMidiTapClose(void)
{
    AcquireSRWLockExclusive(&lock);
    init();
    if (midi.tap >= 0) {
        allSoundOff(midi.tap);
        closeOut(midi.tap);
        midi.tap = -1;
    }
    ReleaseSRWLockExclusive(&lock);
}

/* Whole messages: short ones, real-time bytes (the clock) and exclusives. */
void platformMidiTapSend(const unsigned char* message, int length)
{
    AcquireSRWLockExclusive(&lock);
    if (midi.tap >= 0 && length > 0) {
        if (message[0] == 0xf0) sendLong(midi.tap, message, length);
        else sendShort(midi.tap, message[0], length > 1 ? message[1] : 0, length > 2 ? message[2] : 0);
    }
    ReleaseSRWLockExclusive(&lock);
}

void platformMidiSetMt32ToGm(int enable)
{
    int ch;
    AcquireSRWLockExclusive(&lock);
    init();
    midi.mt32ToGm = enable;
    if (midi.out >= 0) {
        for (ch = 0; ch < 16; ch++) {
            if (midi.program[ch] >= 0) sendProgram(ch, midi.program[ch]);
        }
    }
    ReleaseSRWLockExclusive(&lock);
}

/* Saved like Win32Midi.c's program change history, so states move between
** the builds; the running message buffers are not kept. */
void archMidiSaveState(void)
{
    SaveState* state = saveStateOpenForWrite("ArchMidi");
    int ch, n = 0;
    char key[32];

    AcquireSRWLockExclusive(&lock);
    init();
    for (ch = 0; ch < 16; ch++) {
        if (midi.program[ch] < 0) continue;
        snprintf(key, sizeof(key), "history_%d", n++);
        saveStateSet(state, key, 0xc0 | ch | (midi.program[ch] << 8));
    }
    ReleaseSRWLockExclusive(&lock);
    for (; n < 256; n++) {
        snprintf(key, sizeof(key), "history_%d", n);
        saveStateSet(state, key, 0);
    }
    saveStateSet(state, "history_head", 0);
    saveStateClose(state);
}

void archMidiLoadState(void)
{
    SaveState* state = saveStateOpenForRead("ArchMidi");
    int head = saveStateGet(state, "history_head", 0);
    int i, mt32;
    char key[32];

    AcquireSRWLockExclusive(&lock);
    init();
    for (i = 0; i < 16; i++) midi.program[i] = -1;
    for (i = 0; i < 256; i++) {     /* oldest first, the newest wins */
        UInt32 msg;
        snprintf(key, sizeof(key), "history_%d", (head + i) & 255);
        msg = saveStateGet(state, key, 0);
        if ((msg & 0xf0) == 0xc0) midi.program[msg & 15] = (msg >> 8) & 0x7f;
    }
    parserReset(&midi.parser);
    mt32 = midi.mt32ToGm;
    ReleaseSRWLockExclusive(&lock);
    saveStateClose(state);

    platformMidiSetMt32ToGm(mt32);  /* resend the programs */
}

/* ---- Input -------------------------------------------------------------- */

/* To the users of input `slot`, with the lock. */
static void deliver(int slot, const UInt8* bytes, int length)
{
    int i;
    for (i = 0; i < 2; i++) {
        InDevice* d = &midi.in[i];
        if (d->slot != slot) continue;
        if (midi.enabled && d->owner != NULL && d->owner->callback != NULL) {
            d->owner->callback(d->owner->ref, (UInt8*)bytes, (UInt32)length);
        }
    }
}

/* WinMM's thread: short messages, and system exclusives in the buffers
** queued at open, each queued again once its bytes are handed on. */
static void CALLBACK inCallback(HMIDIIN handle, UINT msg, DWORD_PTR instance,
                                DWORD_PTR param1, DWORD_PTR param2)
{
    int   slot = (int)instance;
    UInt8 bytes[3];
    int   length, i;

    (void)param2;
    if (msg == MIM_LONGDATA) {
        MIDIHDR* header = (MIDIHDR*)param1;
        int again;
        AcquireSRWLockExclusive(&lock);
        if (header->dwBytesRecorded > 0) deliver(slot, (const UInt8*)header->lpData, (int)header->dwBytesRecorded);
        again = !midi.ins[slot].closing;
        ReleaseSRWLockExclusive(&lock);
        if (again) midiInAddBuffer(handle, header, sizeof(*header));
        return;
    }
    if (msg != MIM_DATA) return;
    bytes[0] = (UInt8)(param1 & 0xff);
    bytes[1] = (UInt8)((param1 >> 8) & 0xff);
    bytes[2] = (UInt8)((param1 >> 16) & 0xff);
    length = 1 + dataLength(bytes[0]);

    AcquireSRWLockExclusive(&lock);
    for (i = 0; i < 2; i++) {
        InDevice* d = &midi.in[i];
        if (d->slot != slot) continue;
        if (((bytes[0] & 0xf0) == 0x90 || (bytes[0] & 0xf0) == 0x80) &&
            (midi.channelFilter == 0 || midi.channelFilter == (bytes[0] & 0x0f) + 1)) {
            int note = bytes[1] & 0x7f;
            if ((bytes[0] & 0xf0) == 0x90 && bytes[2] > 0) d->notes[note]++;
            else if (d->notes[note] > 0) d->notes[note]--;
        }
    }
    deliver(slot, bytes, length);
    ReleaseSRWLockExclusive(&lock);
}

/* Opened outside the lock: WinMM may call back while it opens. */
static int openIn(const char* id)
{
    UINT    index;
    HMIDIIN handle;
    int     i, slot = -1;

    if (id == NULL || id[0] == 0) return -1;
    AcquireSRWLockExclusive(&lock);
    for (i = 0; i < MAX_OPEN; i++) {
        if (midi.ins[i].refs > 0 && strcmp(midi.ins[i].id, id) == 0) {
            midi.ins[i].refs++;
            ReleaseSRWLockExclusive(&lock);
            return i;
        }
        if (midi.ins[i].refs == 0 && slot < 0) slot = i;
    }
    if (slot >= 0) midi.ins[slot].refs = -1;            /* reserved while opening */
    ReleaseSRWLockExclusive(&lock);

    if (slot < 0 || !findDevice(0, id, &index) ||
        midiInOpen(&handle, index, (DWORD_PTR)inCallback, (DWORD_PTR)slot, CALLBACK_FUNCTION) != MMSYSERR_NOERROR) {
        if (slot >= 0) {
            AcquireSRWLockExclusive(&lock);
            midi.ins[slot].refs = 0;
            ReleaseSRWLockExclusive(&lock);
        }
        openError(id);
        return -1;
    }
    AcquireSRWLockExclusive(&lock);
    midi.ins[slot].handle = handle;
    snprintf(midi.ins[slot].id, sizeof(midi.ins[slot].id), "%s", id);
    midi.ins[slot].refs = 1;
    midi.ins[slot].closing = 0;
    ReleaseSRWLockExclusive(&lock);
    for (i = 0; i < SYSEX_BUFFERS; i++) {
        MIDIHDR* h = &midi.ins[slot].header[i];
        memset(h, 0, sizeof(*h));
        h->lpData = midi.ins[slot].sysex[i];
        h->dwBufferLength = MAX_SYSEX;
        if (midiInPrepareHeader(handle, h, sizeof(*h)) == MMSYSERR_NOERROR) midiInAddBuffer(handle, h, sizeof(*h));
    }
    midiInStart(handle);
    return slot;
}

/* Closed outside the lock: midiInClose waits for a callback that may be
** waiting for the lock. */
static void closeIn(int slot)
{
    HMIDIIN handle = NULL;
    if (slot < 0) return;
    AcquireSRWLockExclusive(&lock);
    if (midi.ins[slot].refs > 0 && --midi.ins[slot].refs == 0) {
        handle = midi.ins[slot].handle;
        midi.ins[slot].handle = NULL;
        midi.ins[slot].closing = 1;
        midi.ins[slot].refs = -1;       /* not reused until closed */
    }
    ReleaseSRWLockExclusive(&lock);
    if (handle != NULL) {
        int i;
        midiInStop(handle);
        midiInReset(handle);            /* gives the buffers back */
        for (i = 0; i < SYSEX_BUFFERS; i++) {
            midiInUnprepareHeader(handle, &midi.ins[slot].header[i], sizeof(MIDIHDR));
        }
        midiInClose(handle);
        AcquireSRWLockExclusive(&lock);
        midi.ins[slot].refs = 0;
        ReleaseSRWLockExclusive(&lock);
    }
}

ArchMidi* archMidiInCreate(int device, ArchMidiInCb cb, void* ref)
{
    Properties* p = propGetGlobalProperties();
    ArchMidi* archMidi = (ArchMidi*)calloc(1, sizeof(ArchMidi));
    InDevice* d;
    int open;

    if (archMidi == NULL) return NULL;
    archMidi->device = -1;
    archMidi->callback = cb;
    archMidi->ref = ref;
    if (device != 0 && device != 1) return archMidi;

    AcquireSRWLockExclusive(&lock);
    init();
    d = &midi.in[device];
    open = d->slot >= 0;
    ReleaseSRWLockExclusive(&lock);
    if (!open) {
        int slot = openIn(device == 1 ? p->sound.YkIn.name : p->sound.MidiIn.name);
        AcquireSRWLockExclusive(&lock);
        if (d->slot < 0) {
            d->slot = slot;
            d->refCount = 0;
            memset(d->notes, 0, sizeof(d->notes));
            slot = -1;
        }
        ReleaseSRWLockExclusive(&lock);
        closeIn(slot);                  /* another one opened it meanwhile */
    }
    AcquireSRWLockExclusive(&lock);
    if (d->slot >= 0) {
        d->refCount++;
        d->owner = archMidi;
        archMidi->device = device;
    }
    ReleaseSRWLockExclusive(&lock);
    return archMidi;
}

void archMidiInDestroy(ArchMidi* archMidi)
{
    int slot = -1;
    if (archMidi == NULL) return;
    AcquireSRWLockExclusive(&lock);
    if (archMidi->device == 0 || archMidi->device == 1) {
        InDevice* d = &midi.in[archMidi->device];
        if (d->owner == archMidi) d->owner = NULL;
        if (d->slot >= 0 && --d->refCount <= 0) {
            slot = d->slot;
            d->slot = -1;
        }
    }
    ReleaseSRWLockExclusive(&lock);
    closeIn(slot);
    free(archMidi);
}

int archMidiInGetNoteOn(ArchMidi* archMidi, int note)
{
    int on;
    if (archMidi == NULL || (archMidi->device != 0 && archMidi->device != 1) || note < 0 || note >= 256) return 0;
    AcquireSRWLockExclusive(&lock);
    on = midi.in[archMidi->device].notes[note];
    ReleaseSRWLockExclusive(&lock);
    return on;
}

void platformMidiSetChannelFilter(int channel)
{
    int i;
    AcquireSRWLockExclusive(&lock);
    init();
    midi.channelFilter = channel;
    for (i = 0; i < 2; i++) memset(midi.in[i].notes, 0, sizeof(midi.in[i].notes));
    ReleaseSRWLockExclusive(&lock);
}

/* ---- For the properties ----------------------------------------------------- */

int platformMidiAvailable(void)
{
    return midiOutGetNumDevs() + midiInGetNumDevs() > 0;
}

int platformMidiListPorts(int output, PlatformMidiPort* ports, int max)
{
    PlatformMidiPort none[1];
    if (ports == NULL || max <= 0) return listDevices(output, none, 0, NULL);
    return listDevices(output, ports, max, NULL);
}

void platformMidiShutdown(void)
{
    int slots[2];
    AcquireSRWLockExclusive(&lock);
    init();
    if (midi.out >= 0) {
        allSoundOff(midi.out);
        closeOut(midi.out);
        midi.out = -1;
    }
    if (midi.tap >= 0) {
        allSoundOff(midi.tap);
        closeOut(midi.tap);
        midi.tap = -1;
    }
    slots[0] = midi.in[0].slot;
    slots[1] = midi.in[1].slot;
    midi.in[0].slot = midi.in[1].slot = -1;
    ReleaseSRWLockExclusive(&lock);
    closeIn(slots[0]);
    closeIn(slots[1]);
}
