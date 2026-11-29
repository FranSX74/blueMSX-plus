/*****************************************************************************
** blueMSX+ native port - MIDI with the ALSA sequencer
**
** The emulator gets one sequencer client, "blueMSX", with a port per open
** device: "MIDI out" (MSX-MIDI, SFG, Music Module... to a synth), "MIDI in"
** and "Keyboard in" (the Yamaha YK keyboards), and "Sound chips out" (the
** PSG, SCC and MSX-MUSIC as MIDI, from MidiRecorder). A device is chosen in the
** properties by an id string "client:port" made of the ALSA names, so it
** survives the client numbers changing between sessions; "virtual" opens
** the port without connecting it, for aconnect/qpwgraph routing.
**
** Same behaviour as Win32Midi.c: MT-32 to GM program mapping, a note
** counter per key for the keyboards with an optional channel filter, and
** silence while the emulator is paused.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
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

#ifdef BLUEMSX_HAVE_ALSA

#include <alsa/asoundlib.h>
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <time.h>
#include <unistd.h>
#if defined(__FreeBSD__)
#include <pthread_np.h>
#elif defined(__linux__)
extern int pthread_setname_np(pthread_t thread, const char* name);    /* _GNU_SOURCE */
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

struct ArchMidi {
    int          device;        /* in: 0 MIDI in, 1 keyboard; out: -1 */
    ArchMidiInCb callback;
    void*        ref;
};

typedef struct {
    int       port;             /* our ALSA port, -1 when closed */
    int       refCount;
    ArchMidi* owner;            /* gets the bytes (input) */
    int       notes[256];
} Device;

static struct {
    pthread_mutex_t lock;
    snd_seq_t*      seq;
    int             client;
    int             failed;

    Device          out;
    snd_midi_event_t* encoder;
    int             noteOn;
    int             program[16];    /* last program per channel, -1 none */
    int             mt32ToGm;

    Device          in[2];
    snd_midi_event_t* decoder;
    int             channelFilter;  /* 0 all, else channel + 1 */
    pthread_t       thread;
    int             threadRunning;
    int             wakePipe[2];

    int             enabled;

    int             tapPort;        /* "Sound chips out", -1 when closed */
    snd_midi_event_t* tapEncoder;
} midi = { PTHREAD_MUTEX_INITIALIZER, NULL, -1, 0, { -1 } };

static void initDevices(void)
{
    static int done;
    int i;
    if (done) return;
    done = 1;
    midi.out.port = -1;
    midi.tapPort = -1;
    for (i = 0; i < 2; i++) midi.in[i].port = -1;
    for (i = 0; i < 16; i++) midi.program[i] = -1;
    midi.enabled = 1;
    midi.wakePipe[0] = midi.wakePipe[1] = -1;
    snd_midi_event_new(MAX_SYSEX, &midi.encoder);
    snd_midi_event_new(MAX_SYSEX, &midi.decoder);
    snd_midi_event_new(16, &midi.tapEncoder);
    snd_midi_event_no_status(midi.decoder, 1);  /* full status bytes for the MSX side */
}

/* ---- Port list ---------------------------------------------------------- */

/* Walks the sequencer's ports; `want` is the capability the other end needs. */
static int listPorts(int output, PlatformMidiPort* ports, int max)
{
    snd_seq_client_info_t* ci;
    snd_seq_port_info_t* pi;
    unsigned want = output ? (SND_SEQ_PORT_CAP_WRITE | SND_SEQ_PORT_CAP_SUBS_WRITE)
                           : (SND_SEQ_PORT_CAP_READ | SND_SEQ_PORT_CAP_SUBS_READ);
    int count = 0;

    snd_seq_client_info_alloca(&ci);
    snd_seq_port_info_alloca(&pi);
    snd_seq_client_info_set_client(ci, -1);
    while (snd_seq_query_next_client(midi.seq, ci) >= 0) {
        int client = snd_seq_client_info_get_client(ci);
        if (client == SND_SEQ_CLIENT_SYSTEM || client == midi.client) continue;
        snd_seq_port_info_set_client(pi, client);
        snd_seq_port_info_set_port(pi, -1);
        while (snd_seq_query_next_port(midi.seq, pi) >= 0) {
            unsigned caps = snd_seq_port_info_get_capability(pi);
            unsigned type = snd_seq_port_info_get_type(pi);
            if ((caps & want) != want || (caps & SND_SEQ_PORT_CAP_NO_EXPORT)) continue;
            if (!(type & (SND_SEQ_PORT_TYPE_MIDI_GENERIC | SND_SEQ_PORT_TYPE_SYNTH |
                          SND_SEQ_PORT_TYPE_APPLICATION | SND_SEQ_PORT_TYPE_HARDWARE |
                          SND_SEQ_PORT_TYPE_SOFTWARE))) continue;
            if (count < max && ports != NULL) {
                PlatformMidiPort* p = &ports[count];
                snprintf(p->id, sizeof(p->id), "%s:%s", snd_seq_client_info_get_name(ci),
                         snd_seq_port_info_get_name(pi));
                const char* cname = snd_seq_client_info_get_name(ci);
                const char* pname = snd_seq_port_info_get_name(pi);
                /* "Midi Through Port-0" says it all; FreeBSD's "port-0" does not. */
                if (strncmp(pname, cname, strlen(cname)) == 0) {
                    snprintf(p->name, sizeof(p->name), "%s (%d:%d)", pname, client,
                             snd_seq_port_info_get_port(pi));
                }
                else {
                    snprintf(p->name, sizeof(p->name), "%s: %s (%d:%d)", cname, pname, client,
                             snd_seq_port_info_get_port(pi));
                }
            }
            count++;
        }
    }
    return count;
}

/* "client:port" by name, or a numeric "14:0" typed by hand. */
static int findPort(int output, const char* id, snd_seq_addr_t* addr)
{
    snd_seq_client_info_t* ci;
    snd_seq_port_info_t* pi;
    int c, p;
    char tail;

    if (sscanf(id, "%d:%d%c", &c, &p, &tail) == 2) {
        addr->client = c;
        addr->port = p;
        return 1;
    }
    snd_seq_client_info_alloca(&ci);
    snd_seq_port_info_alloca(&pi);
    snd_seq_client_info_set_client(ci, -1);
    while (snd_seq_query_next_client(midi.seq, ci) >= 0) {
        const char* cname = snd_seq_client_info_get_name(ci);
        size_t n = strlen(cname);
        int client = snd_seq_client_info_get_client(ci);
        if (client == midi.client || strncmp(id, cname, n) != 0 || id[n] != ':') continue;
        snd_seq_port_info_set_client(pi, client);
        snd_seq_port_info_set_port(pi, -1);
        while (snd_seq_query_next_port(midi.seq, pi) >= 0) {
            if (strcmp(id + n + 1, snd_seq_port_info_get_name(pi)) == 0) {
                addr->client = client;
                addr->port = snd_seq_port_info_get_port(pi);
                return 1;
            }
        }
    }
    return 0;
}

static void openError(const char* id)
{
    char msg[512];
    snprintf(msg, sizeof(msg), langErrorMidiOpenFailed(), id);
    platformFrontendMessage(FRONTEND_MESSAGE_ERROR, msg);
}

/* ---- The MIDI thread ------------------------------------------------------
** Everything that talks to the sequencer for output (events, ports, the
** port list) goes through one thread: a synthesizer or a sequencer server
** that stops reading (alsa-seq-server writing to a USB port nobody drains)
** then blocks that thread only. The emulator puts its events in a queue
** and never waits; a full queue loses events. What needs an answer (open a
** port, list them) waits for it CALL_TIMEOUT_MS at most and fails after.
**
** Locks, always in this order: io (the snd_seq_t, held by whoever does
** I/O: this thread, the input thread), midi.lock (the state; never held
** while waiting), queue.lock. */

#define QUEUE_BYTES     (512 * 1024)
#define CALL_TIMEOUT_MS 2000

enum { TARGET_OUT, TARGET_TAP };
enum { ITEM_EVENT, ITEM_CALL };

typedef struct Call Call;
struct Call {
    int  (*run)(Call*);         /* on the MIDI thread, with io held */
    void (*undo)(Call*);        /* there too, when the caller gave up waiting */
    int  refs;                  /* the caller's and the thread's */
    int  done;
    int  abandoned;
    int  result;
    int  failed;                /* openPort: the device was not found or refused */
    int  output;
    int  port;
    char name[32];
    char id[256];
    PlatformMidiPort* ports;    /* the call's own, copied out on success */
    int  max;
};

typedef struct {
    UInt8  kind;
    UInt8  target;
    UInt16 length;              /* the variable data after the event */
} ItemHead;

static pthread_mutex_t io = PTHREAD_MUTEX_INITIALIZER;

static struct {
    pthread_mutex_t lock;
    pthread_cond_t  wake;       /* to the thread: there is work */
    pthread_cond_t  done;       /* to the callers: a call finished, or the thread ended */
    UInt8*          buf;
    size_t          head, used;
    pthread_t       thread;
    int             started;
    int             stop;
    int             exited;
    unsigned        dropped;
} queue = { PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, PTHREAD_COND_INITIALIZER };

static void ringPut(const void* data, size_t n)
{
    size_t at = (queue.head + queue.used) % QUEUE_BYTES;
    size_t first = n < QUEUE_BYTES - at ? n : QUEUE_BYTES - at;
    memcpy(queue.buf + at, data, first);
    memcpy(queue.buf, (const UInt8*)data + first, n - first);
    queue.used += n;
}

static void ringGet(void* data, size_t n)
{
    size_t first = n < QUEUE_BYTES - queue.head ? n : QUEUE_BYTES - queue.head;
    memcpy(data, queue.buf + queue.head, first);
    memcpy((UInt8*)data + first, queue.buf, n - first);
    queue.head = (queue.head + n) % QUEUE_BYTES;
    queue.used -= n;
}

static void releaseCall(Call* call)     /* with queue.lock held */
{
    if (--call->refs == 0) {
        free(call->ports);
        free(call);
    }
}

static void sendNow(int port, snd_seq_event_t* ev)     /* with io held */
{
    int tries = 100;
    if (midi.seq == NULL || port < 0) return;
    snd_seq_ev_set_source(ev, port);
    snd_seq_ev_set_subs(ev);
    snd_seq_ev_set_direct(ev);
    while (snd_seq_event_output_direct(midi.seq, ev) == -EAGAIN && --tries) {
        pthread_mutex_unlock(&io);
        usleep(200);
        pthread_mutex_lock(&io);
    }
}

static void* midiThread(void* arg)
{
    static UInt8 data[MAX_SYSEX];

    pthread_mutex_lock(&queue.lock);
    for (;;) {
        ItemHead h;
        snd_seq_event_t ev;
        Call* call = NULL;

        while (queue.used == 0 && !queue.stop) pthread_cond_wait(&queue.wake, &queue.lock);
        if (queue.used == 0) break;
        ringGet(&h, sizeof(h));
        if (h.kind == ITEM_EVENT) {
            ringGet(&ev, sizeof(ev));
            ringGet(data, h.length);
        }
        else {
            ringGet(&call, sizeof(call));
        }
        pthread_mutex_unlock(&queue.lock);

        pthread_mutex_lock(&io);
        if (h.kind == ITEM_EVENT) {
            int port;
            pthread_mutex_lock(&midi.lock);
            port = h.target == TARGET_TAP ? midi.tapPort : midi.out.port;
            pthread_mutex_unlock(&midi.lock);
            if (h.length > 0) ev.data.ext.ptr = data;
            sendNow(port, &ev);
            pthread_mutex_unlock(&io);
            pthread_mutex_lock(&queue.lock);
        }
        else {
            int result = call->run(call);
            int abandoned;
            pthread_mutex_lock(&queue.lock);
            abandoned = call->abandoned;
            pthread_mutex_unlock(&queue.lock);
            if (abandoned && call->undo) {
                call->result = result;
                call->undo(call);
            }
            pthread_mutex_unlock(&io);
            pthread_mutex_lock(&queue.lock);
            call->result = result;
            call->done = 1;
            releaseCall(call);
            pthread_cond_broadcast(&queue.done);
        }
    }
    queue.exited = 1;
    pthread_cond_broadcast(&queue.done);
    pthread_mutex_unlock(&queue.lock);
    return NULL;
}

/* With queue.lock held. */
static int startThread(void)
{
    if (queue.started) return !queue.exited;
    if (queue.buf == NULL) queue.buf = (UInt8*)malloc(QUEUE_BYTES);
    if (queue.buf == NULL) return 0;
    queue.stop = queue.exited = 0;
    if (pthread_create(&queue.thread, NULL, midiThread, NULL) != 0) return 0;
#if defined(__FreeBSD__)
    pthread_set_name_np(queue.thread, "bluemsx-midi");
#elif defined(__linux__)
    pthread_setname_np(queue.thread, "bluemsx-midi");
#endif
    queue.started = 1;
    return 1;
}

/* Never waits: when the queue is full the event is lost. */
static void queueEvent(int target, const snd_seq_event_t* ev)
{
    ItemHead h = { ITEM_EVENT, (UInt8)target, 0 };
    if (snd_seq_ev_is_variable(ev)) {
        if (ev->data.ext.len > MAX_SYSEX) return;
        h.length = (UInt16)ev->data.ext.len;
    }
    pthread_mutex_lock(&queue.lock);
    if (!startThread() || queue.used + sizeof(h) + sizeof(*ev) + h.length > QUEUE_BYTES) {
        queue.dropped++;
    }
    else {
        ringPut(&h, sizeof(h));
        ringPut(ev, sizeof(*ev));
        if (h.length > 0) ringPut(ev->data.ext.ptr, h.length);
        pthread_cond_signal(&queue.wake);
    }
    pthread_mutex_unlock(&queue.lock);
}

static Call* newCall(int (*run)(Call*), void (*undo)(Call*))
{
    Call* call = (Call*)calloc(1, sizeof(Call));
    if (call == NULL) return NULL;
    call->run = run;
    call->undo = undo;
    call->refs = 1;
    call->port = -1;
    call->result = -1;
    return call;
}

/* Runs `call` on the MIDI thread, after what is queued before it. Returns
** 0 when it did not finish in time; the call is released either way.
** Never with midi.lock held. */
static int runCall(Call* call, int* result)
{
    struct timespec until;
    int finished;
    ItemHead h = { ITEM_CALL, 0, 0 };

    clock_gettime(CLOCK_REALTIME, &until);
    until.tv_sec += CALL_TIMEOUT_MS / 1000;
    until.tv_nsec += (CALL_TIMEOUT_MS % 1000) * 1000000L;
    if (until.tv_nsec >= 1000000000L) {
        until.tv_sec++;
        until.tv_nsec -= 1000000000L;
    }

    pthread_mutex_lock(&queue.lock);
    if (!startThread() || queue.used + sizeof(h) + sizeof(call) > QUEUE_BYTES) {
        releaseCall(call);
        pthread_mutex_unlock(&queue.lock);
        return 0;
    }
    call->refs++;
    ringPut(&h, sizeof(h));
    ringPut(&call, sizeof(call));
    pthread_cond_signal(&queue.wake);
    while (!call->done && !queue.exited) {
        if (pthread_cond_timedwait(&queue.done, &queue.lock, &until) != 0) break;
    }
    finished = call->done;
    if (!finished) call->abandoned = 1;
    if (finished && result) *result = call->result;
    releaseCall(call);
    pthread_mutex_unlock(&queue.lock);
    if (!finished) fprintf(stderr, "MIDI: the sequencer does not answer\n");
    return finished;
}

/* ---- Calls (on the MIDI thread, io held) ---------------------------------- */

static int openSequencer(void)
{
    snd_seq_t* seq;
    if (midi.seq != NULL) return 1;
    if (midi.failed) return 0;
    if (snd_seq_open(&seq, "default", SND_SEQ_OPEN_DUPLEX, SND_SEQ_NONBLOCK) < 0) {
        midi.failed = 1;
        fprintf(stderr, "MIDI: cannot open the ALSA sequencer\n");
        return 0;
    }
    snd_seq_set_client_name(seq, "blueMSX");
    pthread_mutex_lock(&midi.lock);
    midi.seq = seq;
    midi.client = snd_seq_client_id(seq);
    pthread_mutex_unlock(&midi.lock);
    return 1;
}

static int callOpenSequencer(Call* call)
{
    return openSequencer();
}

static int callListPorts(Call* call)
{
    return openSequencer() ? listPorts(call->output, call->ports, call->max) : 0;
}

/* Our port, connected to the chosen device unless it is "virtual". */
static int callOpenPort(Call* call)
{
    unsigned caps = call->output ? (SND_SEQ_PORT_CAP_READ | SND_SEQ_PORT_CAP_SUBS_READ)
                                 : (SND_SEQ_PORT_CAP_WRITE | SND_SEQ_PORT_CAP_SUBS_WRITE);
    snd_seq_addr_t addr;
    int port;

    if (!openSequencer() || call->id[0] == 0) return -1;
    port = snd_seq_create_simple_port(midi.seq, call->name, caps,
                                      SND_SEQ_PORT_TYPE_MIDI_GENERIC | SND_SEQ_PORT_TYPE_APPLICATION);
    if (port < 0) return -1;
    if (strcmp(call->id, "virtual") == 0) return port;

    if (!findPort(call->output, call->id, &addr) ||
        (call->output ? snd_seq_connect_to(midi.seq, port, addr.client, addr.port)
                      : snd_seq_connect_from(midi.seq, port, addr.client, addr.port)) < 0) {
        snd_seq_delete_simple_port(midi.seq, port);
        call->failed = 1;
        return -1;
    }
    return port;
}

static void undoOpenPort(Call* call)
{
    if (call->result >= 0 && midi.seq != NULL) snd_seq_delete_simple_port(midi.seq, call->result);
}

static int callDeletePort(Call* call)
{
    if (midi.seq != NULL && call->port >= 0) snd_seq_delete_simple_port(midi.seq, call->port);
    return 0;
}

/* ---- From the other threads ------------------------------------------------ */

/* Without midi.lock. Shows the error when it fails; -1 then. */
static int openPort(int output, const char* name, const char* id)
{
    Call* call;
    int port = -1;
    if (id == NULL || id[0] == 0) return -1;
    call = newCall(callOpenPort, undoOpenPort);
    if (call == NULL) return -1;
    call->output = output;
    snprintf(call->name, sizeof(call->name), "%s", name);
    snprintf(call->id, sizeof(call->id), "%s", id);
    call->refs++;                       /* to read `failed` afterwards */
    if (!runCall(call, &port) || (port < 0 && call->failed)) {
        port = -1;
        openError(id);
    }
    pthread_mutex_lock(&queue.lock);
    releaseCall(call);
    pthread_mutex_unlock(&queue.lock);
    return port;
}

/* Without midi.lock; what was queued for it goes out first. */
static void deletePort(int port)
{
    Call* call;
    if (port < 0) return;
    call = newCall(callDeletePort, NULL);
    if (call == NULL) return;
    call->port = port;
    runCall(call, NULL);
}

static void sendEvent(snd_seq_event_t* ev)
{
    queueEvent(TARGET_OUT, ev);
}

static void sendProgram(int channel, int program)
{
    snd_seq_event_t ev;
    snd_seq_ev_clear(&ev);
    snd_seq_ev_set_pgmchange(&ev, channel, midi.mt32ToGm ? MT32toGM[program & 0x7f] : program);
    sendEvent(&ev);
}

static void allSoundOffTo(int target)
{
    int ch;
    for (ch = 0; ch < 16; ch++) {
        snd_seq_event_t ev;
        snd_seq_ev_clear(&ev);
        snd_seq_ev_set_controller(&ev, ch, MIDI_CTL_ALL_SOUNDS_OFF, 0);
        queueEvent(target, &ev);
        snd_seq_ev_clear(&ev);
        snd_seq_ev_set_controller(&ev, ch, MIDI_CTL_ALL_NOTES_OFF, 0);
        queueEvent(target, &ev);
    }
}

ArchMidi* archMidiOutCreate(int device)
{
    Properties* p = propGetGlobalProperties();
    ArchMidi* archMidi = (ArchMidi*)calloc(1, sizeof(ArchMidi));
    int open;
    archMidi->device = -1;
    if (device != 0) return archMidi;

    pthread_mutex_lock(&midi.lock);
    initDevices();
    open = midi.out.port >= 0;
    pthread_mutex_unlock(&midi.lock);
    if (!open) {
        int port = openPort(1, "MIDI out", p->sound.MidiOut.name);
        pthread_mutex_lock(&midi.lock);
        if (midi.out.port < 0) {
            midi.out.port = port;
            snd_midi_event_reset_encode(midi.encoder);
            midi.out.refCount = 0;
            port = -1;
        }
        pthread_mutex_unlock(&midi.lock);
        deletePort(port);               /* another one opened it meanwhile */
    }
    pthread_mutex_lock(&midi.lock);
    if (midi.out.port >= 0) {
        midi.out.refCount++;
        archMidi->device = 0;
    }
    pthread_mutex_unlock(&midi.lock);
    return archMidi;
}

void archMidiOutDestroy(ArchMidi* archMidi)
{
    int port = -1;
    if (archMidi == NULL) return;
    pthread_mutex_lock(&midi.lock);
    if (archMidi->device == 0 && midi.out.port >= 0 && --midi.out.refCount <= 0) {
        port = midi.out.port;
    }
    pthread_mutex_unlock(&midi.lock);
    if (port >= 0) {
        allSoundOffTo(TARGET_OUT);
        deletePort(port);
        pthread_mutex_lock(&midi.lock);
        if (midi.out.port == port && midi.out.refCount <= 0) midi.out.port = -1;
        pthread_mutex_unlock(&midi.lock);
    }
    free(archMidi);
}

void archMidiOutTransmit(ArchMidi* archMidi, UInt8 value)
{
    snd_seq_event_t ev;

    if (archMidi == NULL || archMidi->device != 0) return;
    pthread_mutex_lock(&midi.lock);
    if (midi.out.port >= 0 && snd_midi_event_encode_byte(midi.encoder, value, &ev) == 1) {
        switch (ev.type) {
        case SND_SEQ_EVENT_NOTEON:
            if (ev.data.note.velocity > 0) midi.noteOn = 1;
            break;
        case SND_SEQ_EVENT_PGMCHANGE:
            midi.program[ev.data.control.channel & 15] = ev.data.control.value & 0x7f;
            if (midi.mt32ToGm) ev.data.control.value = MT32toGM[ev.data.control.value & 0x7f];
            break;
        }
        sendEvent(&ev);
    }
    pthread_mutex_unlock(&midi.lock);
}

int archMidiGetNoteOn(void)
{
    int on;
    pthread_mutex_lock(&midi.lock);
    on = midi.noteOn;
    midi.noteOn = 0;
    pthread_mutex_unlock(&midi.lock);
    return on;
}

/* The synth's volume belongs to the synth; the mixer slider is not applied. */
void archMidiUpdateVolume(int left, int right) {}

void archMidiEnable(int enable)
{
    int resumed;
    pthread_mutex_lock(&midi.lock);
    initDevices();
    if (midi.enabled && !enable && midi.out.port >= 0) allSoundOffTo(TARGET_OUT);
    /* The sound chips' notes stop too, and their MIDI clock; they start
    ** again when it runs. */
    if (midi.enabled && !enable && midi.tapPort >= 0) {
        if (midiRecClockRunning()) {
            snd_seq_event_t ev;
            snd_seq_ev_clear(&ev);
            ev.type = SND_SEQ_EVENT_STOP;
            queueEvent(TARGET_TAP, &ev);
        }
        allSoundOffTo(TARGET_TAP);
    }
    resumed = !midi.enabled && enable;
    midi.enabled = enable;
    pthread_mutex_unlock(&midi.lock);
    if (resumed) midiRecLiveResync();
}

/* ---- The sound chips as MIDI (MidiRecorder's live output) ---------------- */

static void closeTap(void)
{
    int port;
    pthread_mutex_lock(&midi.lock);
    initDevices();
    port = midi.tapPort;
    pthread_mutex_unlock(&midi.lock);
    if (port < 0) return;
    allSoundOffTo(TARGET_TAP);
    deletePort(port);
    pthread_mutex_lock(&midi.lock);
    if (midi.tapPort == port) midi.tapPort = -1;
    pthread_mutex_unlock(&midi.lock);
}

int platformMidiTapOpen(const char* id)
{
    int port;
    closeTap();
    port = openPort(1, "Sound chips out", id);
    pthread_mutex_lock(&midi.lock);
    midi.tapPort = port;
    snd_midi_event_reset_encode(midi.tapEncoder);
    pthread_mutex_unlock(&midi.lock);
    return port >= 0;
}

void platformMidiTapClose(void)
{
    closeTap();
}

void platformMidiTapSend(const unsigned char* message, int length)
{
    snd_seq_event_t ev;
    pthread_mutex_lock(&midi.lock);
    if (midi.tapPort >= 0) {
        snd_seq_ev_clear(&ev);
        snd_midi_event_reset_encode(midi.tapEncoder);   /* whole messages, no running status */
        if (snd_midi_event_encode(midi.tapEncoder, message, length, &ev) == length &&
            ev.type != SND_SEQ_EVENT_NONE) {
            queueEvent(TARGET_TAP, &ev);
        }
    }
    pthread_mutex_unlock(&midi.lock);
}

void platformMidiSetMt32ToGm(int enable)
{
    int ch;
    pthread_mutex_lock(&midi.lock);
    initDevices();
    midi.mt32ToGm = enable;
    if (midi.out.port >= 0) {
        for (ch = 0; ch < 16; ch++) {
            if (midi.program[ch] >= 0) sendProgram(ch, midi.program[ch]);
        }
    }
    pthread_mutex_unlock(&midi.lock);
}

/* Saved like Win32Midi.c's program change history, so states move between
** the two; the running message buffers are not kept. */
void archMidiSaveState(void)
{
    SaveState* state = saveStateOpenForWrite("ArchMidi");
    int ch, n = 0;
    char key[32];

    pthread_mutex_lock(&midi.lock);
    initDevices();
    for (ch = 0; ch < 16; ch++) {
        if (midi.program[ch] < 0) continue;
        snprintf(key, sizeof(key), "history_%d", n++);
        saveStateSet(state, key, 0xc0 | ch | (midi.program[ch] << 8));
    }
    pthread_mutex_unlock(&midi.lock);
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
    int i;
    char key[32];

    pthread_mutex_lock(&midi.lock);
    initDevices();
    for (i = 0; i < 16; i++) midi.program[i] = -1;
    for (i = 0; i < 256; i++) {     /* oldest first, the newest wins */
        UInt32 msg;
        snprintf(key, sizeof(key), "history_%d", (head + i) & 255);
        msg = saveStateGet(state, key, 0);
        if ((msg & 0xf0) == 0xc0) midi.program[msg & 15] = (msg >> 8) & 0x7f;
    }
    snd_midi_event_reset_encode(midi.encoder);
    pthread_mutex_unlock(&midi.lock);
    saveStateClose(state);

    platformMidiSetMt32ToGm(midi.mt32ToGm);     /* resend the programs */
}

/* ---- Input -------------------------------------------------------------- */

static void handleInput(snd_seq_event_t* ev)
{
    unsigned char bytes[MAX_SYSEX];
    long length;
    int i;

    snd_midi_event_reset_decode(midi.decoder);
    length = snd_midi_event_decode(midi.decoder, bytes, sizeof(bytes), ev);
    if (length <= 0) return;

    for (i = 0; i < 2; i++) {
        Device* d = &midi.in[i];
        if (d->port < 0 || d->port != ev->dest.port) continue;
        if ((ev->type == SND_SEQ_EVENT_NOTEON || ev->type == SND_SEQ_EVENT_NOTEOFF) &&
            (midi.channelFilter == 0 || midi.channelFilter == ev->data.note.channel + 1)) {
            int note = ev->data.note.note & 0x7f;
            if (ev->type == SND_SEQ_EVENT_NOTEON && ev->data.note.velocity > 0) d->notes[note]++;
            else if (d->notes[note] > 0) d->notes[note]--;
        }
        if (midi.enabled && d->owner != NULL && d->owner->callback != NULL) {
            d->owner->callback(d->owner->ref, bytes, (UInt32)length);
        }
    }
}

static int inputRunning(void)
{
    int running;
    pthread_mutex_lock(&midi.lock);
    running = midi.threadRunning;
    pthread_mutex_unlock(&midi.lock);
    return running;
}

/* io, or give up when the input stops (the MIDI thread may be stuck). */
static int lockIo(void)
{
    for (;;) {
        struct timespec until;
        clock_gettime(CLOCK_REALTIME, &until);
        until.tv_nsec += 100000000L;
        if (until.tv_nsec >= 1000000000L) {
            until.tv_sec++;
            until.tv_nsec -= 1000000000L;
        }
        if (pthread_mutex_timedlock(&io, &until) == 0) return 1;
        if (!inputRunning()) return 0;
    }
}

static void* inputThread(void* arg)
{
    for (;;) {
        struct pollfd fds[8];
        int n, count;

        if (!lockIo()) break;
        fds[0].fd = midi.wakePipe[0];
        fds[0].events = POLLIN;
        count = midi.seq != NULL ? snd_seq_poll_descriptors(midi.seq, fds + 1, 7, POLLIN) : 0;
        pthread_mutex_unlock(&io);
        if (!inputRunning()) break;

        n = poll(fds, count + 1, -1);
        if (n <= 0) continue;
        if (fds[0].revents & POLLIN) {
            char c;
            if (read(midi.wakePipe[0], &c, 1) < 0) {}
            continue;
        }

        if (!lockIo()) break;
        pthread_mutex_lock(&midi.lock);
        for (;;) {
            snd_seq_event_t* ev = NULL;
            int r = snd_seq_event_input(midi.seq, &ev);
            if (r == -EAGAIN || r == -ENOSPC) {
                if (r == -ENOSPC) continue;     /* overrun: some input was lost */
                break;
            }
            if (r < 0 || ev == NULL) break;
            handleInput(ev);
            if (snd_seq_event_input_pending(midi.seq, 0) <= 0) break;
        }
        pthread_mutex_unlock(&midi.lock);
        pthread_mutex_unlock(&io);
    }
    return NULL;
}

static void startInput(void)    /* with midi.lock held */
{
    if (midi.threadRunning) return;
    if (midi.wakePipe[0] < 0 && pipe(midi.wakePipe) < 0) return;
    midi.threadRunning = 1;
    if (pthread_create(&midi.thread, NULL, inputThread, NULL) != 0) midi.threadRunning = 0;
}

/* Called without the lock. */
static void stopInput(void)
{
    char c = 0;
    pthread_mutex_lock(&midi.lock);
    if (!midi.threadRunning || midi.in[0].port >= 0 || midi.in[1].port >= 0) {
        pthread_mutex_unlock(&midi.lock);
        return;
    }
    midi.threadRunning = 0;
    pthread_mutex_unlock(&midi.lock);
    if (write(midi.wakePipe[1], &c, 1) < 0) {}
    pthread_join(midi.thread, NULL);
}

ArchMidi* archMidiInCreate(int device, ArchMidiInCb cb, void* ref)
{
    Properties* p = propGetGlobalProperties();
    ArchMidi* archMidi = (ArchMidi*)calloc(1, sizeof(ArchMidi));
    Device* d;
    int open;

    archMidi->device = -1;
    archMidi->callback = cb;
    archMidi->ref = ref;
    if (device != 0 && device != 1) return archMidi;

    pthread_mutex_lock(&midi.lock);
    initDevices();
    d = &midi.in[device];
    open = d->port >= 0;
    pthread_mutex_unlock(&midi.lock);
    if (!open) {
        int port = openPort(0, device == 1 ? "Keyboard in" : "MIDI in",
                            device == 1 ? p->sound.YkIn.name : p->sound.MidiIn.name);
        pthread_mutex_lock(&midi.lock);
        if (d->port < 0) {
            d->port = port;
            d->refCount = 0;
            memset(d->notes, 0, sizeof(d->notes));
            if (d->port >= 0) startInput();
            port = -1;
        }
        pthread_mutex_unlock(&midi.lock);
        deletePort(port);
    }
    pthread_mutex_lock(&midi.lock);
    if (d->port >= 0) {
        d->refCount++;
        d->owner = archMidi;
        archMidi->device = device;
    }
    pthread_mutex_unlock(&midi.lock);
    return archMidi;
}

void archMidiInDestroy(ArchMidi* archMidi)
{
    int port = -1;
    if (archMidi == NULL) return;
    pthread_mutex_lock(&midi.lock);
    if (archMidi->device == 0 || archMidi->device == 1) {
        Device* d = &midi.in[archMidi->device];
        if (d->owner == archMidi) d->owner = NULL;
        if (d->port >= 0 && --d->refCount <= 0) {
            port = d->port;
            d->port = -1;
        }
    }
    pthread_mutex_unlock(&midi.lock);
    deletePort(port);
    stopInput();
    free(archMidi);
}

int archMidiInGetNoteOn(ArchMidi* archMidi, int note)
{
    int on = 0;
    if (archMidi == NULL || (archMidi->device != 0 && archMidi->device != 1) || note < 0 || note >= 256) return 0;
    pthread_mutex_lock(&midi.lock);
    on = midi.in[archMidi->device].notes[note];
    pthread_mutex_unlock(&midi.lock);
    return on;
}

void platformMidiSetChannelFilter(int channel)
{
    int i;
    pthread_mutex_lock(&midi.lock);
    initDevices();
    midi.channelFilter = channel;
    for (i = 0; i < 2; i++) memset(midi.in[i].notes, 0, sizeof(midi.in[i].notes));
    pthread_mutex_unlock(&midi.lock);
}

int platformMidiAvailable(void)
{
    int ok = 0;
    Call* call;
    pthread_mutex_lock(&midi.lock);
    initDevices();
    ok = midi.seq != NULL;
    pthread_mutex_unlock(&midi.lock);
    if (ok) return 1;
    call = newCall(callOpenSequencer, NULL);
    if (call == NULL || !runCall(call, &ok)) return 0;
    return ok > 0;
}

int platformMidiListPorts(int output, PlatformMidiPort* ports, int max)
{
    Call* call;
    int count = 0;
    if (max < 0) max = 0;
    call = newCall(callListPorts, NULL);
    if (call == NULL) return 0;
    call->output = output;
    call->max = ports != NULL ? max : 0;
    if (call->max > 0) {
        call->ports = (PlatformMidiPort*)calloc(call->max, sizeof(PlatformMidiPort));
        if (call->ports == NULL) call->max = 0;
    }
    call->refs++;                       /* to copy the list afterwards */
    if (!runCall(call, &count)) count = 0;
    if (count > 0 && ports != NULL && call->ports != NULL) {
        memcpy(ports, call->ports, (count < call->max ? count : call->max) * sizeof(PlatformMidiPort));
    }
    pthread_mutex_lock(&queue.lock);
    releaseCall(call);
    pthread_mutex_unlock(&queue.lock);
    return count;
}

void platformMidiShutdown(void)
{
    int out, tap, in0, in1, exited;
    struct timespec until;

    pthread_mutex_lock(&midi.lock);
    initDevices();
    out = midi.out.port;
    tap = midi.tapPort;
    in0 = midi.in[0].port;
    in1 = midi.in[1].port;
    pthread_mutex_unlock(&midi.lock);
    if (out >= 0) allSoundOffTo(TARGET_OUT);
    if (tap >= 0) allSoundOffTo(TARGET_TAP);
    deletePort(out);
    deletePort(tap);
    deletePort(in0);
    deletePort(in1);
    pthread_mutex_lock(&midi.lock);
    midi.out.port = midi.tapPort = midi.in[0].port = midi.in[1].port = -1;
    pthread_mutex_unlock(&midi.lock);
    stopInput();

    /* The MIDI thread, if it ends in time; a stuck one stays behind. */
    pthread_mutex_lock(&queue.lock);
    exited = !queue.started;
    if (queue.started) {
        clock_gettime(CLOCK_REALTIME, &until);
        until.tv_sec += 1;
        queue.stop = 1;
        pthread_cond_signal(&queue.wake);
        while (!queue.exited) {
            if (pthread_cond_timedwait(&queue.done, &queue.lock, &until) != 0) break;
        }
        exited = queue.exited;
    }
    pthread_mutex_unlock(&queue.lock);
    if (!exited) {
        pthread_detach(queue.thread);
        return;
    }
    if (queue.started) pthread_join(queue.thread, NULL);
    pthread_mutex_lock(&queue.lock);
    queue.started = 0;
    if (queue.dropped) fprintf(stderr, "MIDI: %u events lost (the synthesizer did not keep up)\n", queue.dropped);
    pthread_mutex_unlock(&queue.lock);

    pthread_mutex_lock(&io);
    pthread_mutex_lock(&midi.lock);
    if (midi.seq != NULL) {
        snd_seq_close(midi.seq);
        midi.seq = NULL;
    }
    pthread_mutex_unlock(&midi.lock);
    pthread_mutex_unlock(&io);
}

#else   /* no ALSA: MIDI goes nowhere (a .mid file still works) */

void archMidiEnable(int enable) {}
int  archMidiGetNoteOn(void) { return 0; }
void archMidiUpdateVolume(int left, int right) {}
void archMidiLoadState(void) {}
void archMidiSaveState(void) {}
ArchMidi* archMidiInCreate(int device, ArchMidiInCb cb, void* ref) { return NULL; }
void archMidiInDestroy(ArchMidi* archMidi) {}
int  archMidiInGetNoteOn(ArchMidi* archMidi, int note) { return 0; }
ArchMidi* archMidiOutCreate(int device) { return NULL; }
void archMidiOutDestroy(ArchMidi* archMidi) {}
void archMidiOutTransmit(ArchMidi* archMidi, UInt8 value) {}

int  platformMidiAvailable(void) { return 0; }
int  platformMidiListPorts(int output, PlatformMidiPort* ports, int max) { return 0; }
void platformMidiSetMt32ToGm(int enable) {}
void platformMidiSetChannelFilter(int channel) {}
void platformMidiShutdown(void) {}
int  platformMidiTapOpen(const char* id) { return 0; }
void platformMidiTapClose(void) {}
void platformMidiTapSend(const unsigned char* message, int length) {}

#endif
