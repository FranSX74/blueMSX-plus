/*****************************************************************************
** blueMSX+ native port - MIDI capture of the sound chips
**
** The emulator side of openMSX's MidiRecorder (FranSX74/openmsx-midiexport),
** on blueMSX's chips and clock; the conversion is MidiConvert, unchanged.
** The live output is openMSX's MSXMidiTap on the same converters.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#include "MidiRecorder.h"
#include "MidiConvert/MidiConvert.hh"
#include "MidiTempo.hh"

extern "C" {
#include "Board.h"
#include "Emulator.h"
extern UInt32* boardSysTime;
}

#include <algorithm>
#include <array>
#include <atomic>
#include <deque>
#include <memory>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

#ifdef _MSC_VER
#define strcasecmp _stricmp
#endif

using namespace openmsx::midi;

namespace {

constexpr float PSG_CLOCK = 3579545.0f / 2;

struct LogEntry {
    double  time;   /* seconds since the start of the recording */
    float   clock;
    uint8_t chip;
    uint8_t reg;
    uint8_t value;
};

struct ChipState {
    MidiRecChip kind = MIDIREC_PSG;
    std::array<uint8_t, 256> regs = {};
    float clock = PSG_CLOCK;
    bool alive = true;      /* false: destroyed, the id is free */
};

std::vector<ChipState> chips;
std::vector<LogEntry> entries;
std::string filename;
bool recording = false;
bool simple = false;
bool arpeggioChords = true;
bool percussion = false;
/* Written by the frontends too (the Live MIDI Mixer), read on the emulator thread. */
std::array<std::atomic<uint8_t>, 3> volumes = { DEFAULT_CHANNEL_VOLUME[0], DEFAULT_CHANNEL_VOLUME[1],
                                                DEFAULT_CHANNEL_VOLUME[2] };
double recStart = 0.0;      /* the emulated time the recording started */

/* Emulated time. boardSystemTime64() counts HIRES units per CPU cycle and
** goes back when a state is loaded: the recording only adds what went
** forwards, so a loaded state continues where the music was. */
std::atomic<bool> liveResync{false};
std::atomic<bool> tempoReset{false};    /* the music jumped: a state was loaded */

constexpr double HIRES_PER_SECOND = 6.0 * 3579545 * 100000;
UInt64 lastRaw = 0;
double elapsed = 0.0;
bool loading = false;       /* the time does not move while a state loads */

double now()
{
    /* No machine has run yet, or it is gone: the time of the last write. */
    if (loading || boardSysTime == NULL || emulatorGetState() == EMU_STOPPED) return elapsed;
    UInt64 raw = boardSystemTime64();
    if (raw > lastRaw) elapsed += double(raw - lastRaw) / HIRES_PER_SECOND;
    else if (raw < lastRaw) { liveResync = true; tempoReset = true; }  /* a state was loaded */
    lastRaw = raw;
    return elapsed;
}

void log(int id, unsigned reg, uint8_t value, double time)
{
    entries.push_back({ std::max(0.0, time - recStart), chips[id].clock, uint8_t(id), uint8_t(reg), value });
}

void liveWrite(int id, unsigned reg, uint8_t value, double time);
bool live = false;

/* A register write that the recording and the live output see. */
void feed(int id, unsigned reg, uint8_t value, double time)
{
    if (recording) log(id, reg, value, time);
    if (live) liveWrite(id, reg, value, time);
}

bool valid(int id)
{
    return id >= 0 && size_t(id) < chips.size() && chips[id].alive;
}

/* The voices of a chip go silent (reset, destroyed). */
void silence(int id, double time)
{
    auto& s = chips[id];
    switch (s.kind) {
    case MIDIREC_PSG:
        for (unsigned r = 8; r <= 10; ++r) { s.regs[r] = 0; feed(id, r, 0, time); }
        break;
    case MIDIREC_SCC:
        s.regs[0xAF] = 0;
        feed(id, 0xAF, 0, time);
        break;
    case MIDIREC_OPLL:
        s.regs.fill(0);
        feed(id, 0x0E, 0, time);
        for (unsigned r = 0x20; r <= 0x28; ++r) feed(id, r, 0, time);
        break;
    }
}

bool writeFile(const std::string& name, const std::vector<const Track*>& tracks, uint32_t endTick)
{
    std::string out = buildMidiFile(tracks, endTick);
    /* The tempo track is named after the emulator; same length, so no
    ** chunk size changes and MidiConvert stays as in openMSX. */
    static const char named[] = "\xFF\x03\x07openMSX";
    size_t at = out.find(named, 0, sizeof(named) - 1);
    if (at != std::string::npos) out.replace(at + 3, 7, "blueMSX");
    FILE* f = fopen(name.c_str(), "wb");
    if (f == NULL) return false;
    bool ok = fwrite(out.data(), 1, out.size(), f) == out.size();
    return fclose(f) == 0 && ok;
}

/* MidiRecorder::convertAndWrite of openMSX. */
bool convertAndWrite(double duration, MidiRecResult* result)
{
    result->seconds = std::round(duration * 100.0) / 100.0;
    uint32_t endTick = toTick(duration);
    uint64_t steps = uint64_t(duration / GRID_SECONDS) + 1;
    bool full = !simple;

    std::vector<Track> tracks;
    tracks.reserve(64 * (chips.size() + 1));    /* references stay valid */

    using Group = Track::Group;
    size_t numPsg = 0, numScc = 0, numOpll = 0;
    for (const auto& c : chips) {
        (c.kind == MIDIREC_PSG ? numPsg : c.kind == MIDIREC_SCC ? numScc : numOpll)++;
    }
    size_t psgIndex = 0, sccIndex = 0, opllIndex = 0;

    /* PSG first, then SCC and MSX-MUSIC, so the channel order is always the same. */
    for (auto kind : { MIDIREC_PSG, MIDIREC_SCC, MIDIREC_OPLL })
    for (unsigned id = 0; id < chips.size(); ++id) {
        if (chips[id].kind != kind) continue;
        std::vector<const LogEntry*> list;
        for (const auto& e : entries) {
            if (e.chip == id) list.push_back(&e);
        }
        if (list.empty()) continue;
        size_t idx = 0;
        float clock = list.front()->clock;

        if (kind == MIDIREC_PSG) {
            std::string suffix = numPsg > 1 ? std::to_string(++psgIndex) : std::string();
            static const char* const voiceNames[3] = { "A", "B", "C" };
            std::array<Track*, 3> tt = {};
            for (unsigned v = 0; v < 3; ++v) {
                tracks.emplace_back("PSG" + suffix + " " + voiceNames[v], Group::PSG_SCC, true);
                tracks.back().setup(PROGRAM_SQUARE_LEAD, uint8_t(v == 0 ? 40 : v == 1 ? 64 : 88),
                                    volumes[0]);
                tt[v] = &tracks.back();
            }
            tracks.emplace_back("PSG" + suffix + " noise", Group::PSG_SCC, false);
            Track* drumTrack = &tracks.back();

            PsgConverter psg(full);
            for (uint64_t n = 0; n <= steps; ++n) {
                double g = double(n) * GRID_SECONDS;
                uint32_t tick = std::min(toTick(g), endTick);
                while (idx < list.size() && list[idx]->time <= g) {
                    const auto& e = *list[idx++];
                    clock = e.clock;
                    psg.write(e.reg, e.value, e.time);
                }
                psg.step(g, tick, clock, tt, *drumTrack);
            }
            psg.finish(endTick, tt, *drumTrack);
            if (percussion) {
                for (unsigned v = 0; v < 3; ++v) {
                    collapseArpeggios(*tt[v]);  /* their falling parts are not drums */
                    sweepsToDrums(*tt[v], *drumTrack);
                }
            }
        }
        else if (kind == MIDIREC_SCC) {
            std::string suffix = numScc > 1 ? std::to_string(++sccIndex) + " " : std::string();
            std::array<Track*, 5> tt = {};
            for (unsigned c = 0; c < 5; ++c) {
                tracks.emplace_back("SCC " + suffix + std::to_string(c + 1), Group::PSG_SCC, true);
                tracks.back().setup(PROGRAM_SQUARE_LEAD, 64, volumes[1]);
                tt[c] = &tracks.back();
            }
            Track* sccDrums = nullptr;
            if (percussion) {
                tracks.emplace_back("SCC " + suffix + "drums", Group::PSG_SCC, false);
                sccDrums = &tracks.back();
            }
            SccConverter scc(full);
            for (uint64_t n = 0; n <= steps; ++n) {
                double g = double(n) * GRID_SECONDS;
                uint32_t tick = std::min(toTick(g), endTick);
                while (idx < list.size() && list[idx]->time <= g) {
                    const auto& e = *list[idx++];
                    scc.write(e.reg, e.value);
                }
                scc.step(tick, clock, tt);
            }
            scc.finish(endTick, tt);
            if (sccDrums) {
                for (unsigned c = 0; c < 5; ++c) {
                    collapseArpeggios(*tt[c]);
                    sweepsToDrums(*tt[c], *sccDrums);
                }
            }
        }
        else {
            std::string suffix = numOpll > 1 ? std::to_string(++opllIndex) + " " : std::string();
            std::array<Track*, 9> tt = {};
            for (unsigned c = 0; c < 9; ++c) {
                tracks.emplace_back("MSX-Music " + suffix + std::to_string(c + 1), Group::MSX_MUSIC, true);
                tracks.back().setup(OPLL_PROGRAMS[0], 64, volumes[2]);
                tt[c] = &tracks.back();
            }
            tracks.emplace_back("MSX-Music " + suffix + "rhythm", Group::MSX_MUSIC, false);
            Track* drumTrack = &tracks.back();

            OpllConverter opll(full);
            for (uint64_t n = 0; n <= steps; ++n) {
                double g = double(n) * GRID_SECONDS;
                uint32_t tick = std::min(toTick(g), endTick);
                while (idx < list.size() && list[idx]->time <= g) {
                    const auto& e = *list[idx++];
                    opll.write(e.reg, e.value);
                }
                opll.step(tick, tt, *drumTrack);
            }
            opll.finish(endTick, tt, *drumTrack);
        }
    }

    if (arpeggioChords || simple) {
        for (auto& t : tracks) {
            if (t.melodic) collapseArpeggios(t);
        }
    }
    for (auto& t : tracks) {
        if (t.melodic) dropShortNotes(t, simple ? SIMPLE_MIN_NOTE_TICKS : GLITCH_NOTE_TICKS);
    }

    /* Keep only the tracks that were used, assign MIDI channels. */
    size_t melodic[2] = { 0, 0 };
    for (const auto& t : tracks) {
        if (t.used == 0) continue;
        if (t.melodic) ++melodic[size_t(t.group)];
        (t.melodic ? result->notes : result->drums) += int(t.used);
    }
    bool split = melodic[0] > 0 && melodic[1] > 0 && melodic[0] + melodic[1] > MELODIC_CHANNELS;

    auto writeGroup = [&](std::optional<Group> only, const std::string& file) {
        std::vector<const Track*> out;
        size_t next = 0;
        for (auto& t : tracks) {
            if (t.used == 0) continue;
            if (only && t.group != *only) continue;
            if (t.melodic) {
                if (next >= MELODIC_CHANNELS) continue;     /* too many voices */
                t.channel = int(next >= DRUM_CHANNEL ? next + 1 : next);
                ++next;
            }
            else {
                t.channel = DRUM_CHANNEL;
            }
            out.push_back(&t);
        }
        if (!writeFile(file, out, endTick)) {
            snprintf(result->error, sizeof(result->error), "%s", file.c_str());
            return false;
        }
        return true;
    };

    if (!split) return writeGroup(std::nullopt, filename);

    std::string second = filename;
    size_t dot = second.size() >= 4 && strcasecmp(second.c_str() + second.size() - 4, ".mid") == 0
                 ? second.size() - 4 : second.size();
    second.insert(dot, "-msxmusic");
    snprintf(result->file2, sizeof(result->file2), "%s", second.c_str());
    return writeGroup(Group::PSG_SCC, filename) && writeGroup(Group::MSX_MUSIC, second);
}


/* ---- Live output: openMSX's MSXMidiTap --------------------------------- */

constexpr int PENDING = -2;     /* the chip has no MIDI channels yet */

/* The Live MIDI Mixer, per chip kind and voice (bit/index i is track i, the
** one after the tracks the drums): what the frontends ask, from any thread,
** and what the emulator thread applies on its next tick. */
constexpr unsigned MAX_VOICES = 10;     /* MSX-MUSIC: 9 and the rhythm */
template <class T> using PerVoice = std::array<std::array<std::atomic<T>, MAX_VOICES>, 3>;
std::array<std::atomic<unsigned>, 3> wantMuted{}, wantSolo{};
PerVoice<uint8_t> cut;          /* 100 - the voice's level (0-100): 0 is full */
PerVoice<uint8_t> activity;     /* the velocity that sounds now, 0 when none */
PerVoice<unsigned> hits;        /* note ons sent */
PerVoice<int8_t> voiceChannel;  /* of the first chip of the kind */
std::array<std::atomic<bool>, 3> present{};
std::array<unsigned, 3> muted = { 0, 0, 0 };    /* applied: mute and solo */

int kindIndex(MidiRecChip kind)
{
    return kind == MIDIREC_PSG ? 0 : kind == MIDIREC_SCC ? 1 : 2;
}

int levelOf(MidiRecChip kind, size_t i)
{
    return i < MAX_VOICES ? 100 - cut[kindIndex(kind)][i] : 100;
}

/* The channel volume of a melodic voice: the chip's times the voice's. */
uint8_t wantCc(MidiRecChip kind, size_t i)
{
    return uint8_t((volumes[kindIndex(kind)] * levelOf(kind, i) + 50) / 100);
}

struct LiveChip {
    int id;
    MidiRecChip kind;
    std::vector<Track> tracks;
    std::unique_ptr<Track> drums;           /* PSG noise, MSX-MUSIC rhythm */
    std::vector<int> channels;              /* -1: none, PENDING: not yet */
    /* While pending: the last program, controllers and pitch bend of every
    ** track, sent before its first note. */
    std::vector<std::vector<Event>> held;
    /* Clean mode: the events of a track (the drums last) wait here to be
    ** cleaned, and then for their time to be sent. */
    struct Lane {
        explicit Lane(bool melodic) : cleaner(melodic, true) {}
        LiveCleaner cleaner;
        std::deque<Event> ready;
    };
    std::vector<Lane> lanes;
    std::unique_ptr<PsgConverter> psg;
    std::unique_ptr<SccConverter> scc;
    std::unique_ptr<OpllConverter> opll;
    std::vector<uint8_t> sentCc;    /* per track: the CC 7 it was given last */
    std::vector<int> sounding;      /* per voice (the drums last): notes on */

    bool pending() const { return !channels.empty() && channels[0] == PENDING; }

    void step(double g, uint32_t tick)
    {
        if (psg) psg->step(g, tick, chips[id].clock, { &tracks[0], &tracks[1], &tracks[2] }, *drums);
        else if (scc) scc->step(tick, float(OPLL_CLOCK), sccTracks());
        else opll->step(tick, opllTracks(), *drums);
    }
    void finish(uint32_t tick)
    {
        if (psg) psg->finish(tick, { &tracks[0], &tracks[1], &tracks[2] }, *drums);
        else if (scc) scc->finish(tick, sccTracks());
        else opll->finish(tick, opllTracks(), *drums);
    }
    std::array<Track*, 5> sccTracks()
    {
        return { &tracks[0], &tracks[1], &tracks[2], &tracks[3], &tracks[4] };
    }
    std::array<Track*, 9> opllTracks()
    {
        std::array<Track*, 9> r;
        for (unsigned c = 0; c < 9; ++c) r[c] = &tracks[c];
        return r;
    }
};

std::vector<std::unique_ptr<LiveChip>> liveChips;
MidiRecSend liveSend = nullptr;
bool liveClean = false;
bool liveArpeggio = true;
bool cleanActive = false;
double liveStart = 0.0;
int nextChannel = 0;

uint32_t liveTick(double time)
{
    return toTick(std::max(0.0, time - liveStart));
}

LiveChip* findLive(int id)
{
    for (auto& c : liveChips) {
        if (c->id == id) return c.get();
    }
    return nullptr;
}

/* `channels` empty: pending. */
LiveChip* createLive(int id, const std::vector<int>& channels)
{
    auto chip = std::make_unique<LiveChip>();
    chip->id = id;
    chip->kind = chips[id].kind;
    using Group = Track::Group;
    unsigned n = 0;
    switch (chip->kind) {
    case MIDIREC_PSG: {
        static const char* const name[3] = { "A", "B", "C" };
        static const uint8_t pan[3] = { 40, 64, 88 };
        for (unsigned v = 0; v < 3; ++v) {
            chip->tracks.emplace_back(name[v], Group::PSG_SCC, true);
            chip->tracks.back().setup(PROGRAM_SQUARE_LEAD, pan[v], wantCc(MIDIREC_PSG, v));
        }
        chip->drums = std::make_unique<Track>("noise", Group::PSG_SCC, false);
        chip->psg = std::make_unique<PsgConverter>(true);
        n = 3;
        break;
    }
    case MIDIREC_SCC:
        for (unsigned c = 0; c < 5; ++c) {
            chip->tracks.emplace_back("SCC", Group::PSG_SCC, true);
            chip->tracks.back().setup(PROGRAM_SQUARE_LEAD, 64, wantCc(MIDIREC_SCC, c));
        }
        chip->scc = std::make_unique<SccConverter>(true);
        n = 5;
        break;
    case MIDIREC_OPLL:
        for (unsigned c = 0; c < 9; ++c) {
            chip->tracks.emplace_back("FM", Group::MSX_MUSIC, true);
            chip->tracks.back().setup(OPLL_PROGRAMS[0], 64, wantCc(MIDIREC_OPLL, c));
        }
        chip->drums = std::make_unique<Track>("rhythm", Group::MSX_MUSIC, false);
        chip->opll = std::make_unique<OpllConverter>(true);
        n = 9;
        break;
    }
    chip->channels = channels.empty() ? std::vector<int>(n, PENDING) : channels;
    for (unsigned i = 0; i < n; ++i) chip->sentCc.push_back(wantCc(chip->kind, i));
    chip->sounding.assign(n + 1, 0);
    liveChips.push_back(std::move(chip));
    return liveChips.back().get();
}

/* A chip that is already playing: its registers as they are now. */
void loadRegisters(LiveChip& chip, double time)
{
    const auto& r = chips[chip.id].regs;
    switch (chip.kind) {
    case MIDIREC_PSG:
        for (unsigned i = 0; i < 14; ++i) chip.psg->write(i, r[i], time - liveStart);
        break;
    case MIDIREC_SCC:
        /* the deformation first: it decides how the frequencies count */
        chip.scc->write(0xB0, r[0xB0]);
        for (unsigned i = 0; i < 0xB0; ++i) chip.scc->write(i, r[i]);
        break;
    case MIDIREC_OPLL:
        for (unsigned i = 0; i < 0x39; ++i) chip.opll->write(i, r[i]);
        break;
    }
}

void liveWrite(int id, unsigned reg, uint8_t value, double time)
{
    LiveChip* chip = findLive(id);
    if (chip == nullptr) chip = createLive(id, {});
    if (chip->psg) chip->psg->write(reg, value, time - liveStart);
    else if (chip->scc) chip->scc->write(reg, value);
    else chip->opll->write(reg, value);
}

bool isMuted(const LiveChip& chip, size_t i)
{
    return (muted[kindIndex(chip.kind)] >> i) & 1;
}

bool isNoteOn(const Event& e)
{
    return (e.data[0] & 0xF0) == 0x90 && e.data[2] != 0;
}

int allocateChannel()
{
    if (nextChannel == int(DRUM_CHANNEL)) ++nextChannel;
    return nextChannel < 16 ? nextChannel++ : -1;
}

void sendEvent(const Event& e, int channel)
{
    if (channel < 0 || liveSend == nullptr) return;
    UInt8 msg[3] = { UInt8((e.data[0] & 0xF0) | channel), e.data[1], e.data[2] };
    liveSend(msg, int(e.size));
}

/* Keep, of the events of a track without a channel yet, what decides how its
** first note sounds: the last program, the last value of every controller and
** the last pitch bend. The pitch bend range (RPN 0) is sent again as a whole. */
void holdEvent(std::vector<Event>& held, const Event& e)
{
    uint8_t type = e.data[0] & 0xF0;
    if (type == 0x80 || type == 0x90) return;   /* notes off (a note on assigns the channel) */
    uint8_t cc = e.data[1];
    if (type == 0xB0 && (cc == 101 || cc == 100 || cc == 6 || cc == 38)) {
        bool hasRpn = std::any_of(held.begin(), held.end(), [](const Event& h) {
            return (h.data[0] & 0xF0) == 0xB0 && h.data[1] == 101;
        });
        if (!hasRpn) {
            held.push_back({ e.tick, { 0xB0, 101, 0 }, 3 });
            held.push_back({ e.tick, { 0xB0, 100, 0 }, 3 });
            held.push_back({ e.tick, { 0xB0, 6, uint8_t(BEND_RANGE) }, 3 });
            held.push_back({ e.tick, { 0xB0, 38, 0 }, 3 });
            held.push_back({ e.tick, { 0xB0, 101, 127 }, 3 });
            held.push_back({ e.tick, { 0xB0, 100, 127 }, 3 });
        }
        return;
    }
    auto same = [&](const Event& h) {
        return (h.data[0] & 0xF0) == type && (type != 0xB0 || h.data[1] == cc);
    };
    auto it = std::find_if(held.begin(), held.end(), same);
    if (it != held.end()) *it = e;
    else held.push_back(e);
}

/* What the mixer shows of voice `i`: e went out. */
void noteSent(LiveChip& chip, size_t i, const Event& e, int shown)
{
    uint8_t type = e.data[0] & 0xF0;
    if (type != 0x80 && type != 0x90) return;
    int k = kindIndex(chip.kind);
    if (i >= chip.sounding.size() || i >= MAX_VOICES) return;
    if (isNoteOn(e)) {
        ++chip.sounding[i];
        activity[k][i] = uint8_t(std::clamp(shown, 1, 127));
        ++hits[k][i];
    }
    else if (chip.sounding[i] > 0 && --chip.sounding[i] == 0) {
        activity[k][i] = 0;
    }
}

/* An event of the drums of `chip`: their level scales the velocity (the
** drum channel is shared by the chips). */
void sendDrum(LiveChip& chip, const Event& e)
{
    size_t i = chip.tracks.size();
    if (isNoteOn(e)) {
        int level = levelOf(chip.kind, i);
        if (isMuted(chip, i) || level == 0) return;
        Event out = e;
        out.data[2] = uint8_t(std::max(1, (e.data[2] * level + 50) / 100));
        sendEvent(out, int(DRUM_CHANNEL));
        noteSent(chip, i, out, out.data[2]);
        return;
    }
    sendEvent(e, int(DRUM_CHANNEL));
    noteSent(chip, i, e, 0);
}

/* An event of melodic track `i` of `chip`. */
void deliver(LiveChip& chip, size_t i, const Event& in)
{
    /* A muted voice keeps its program and controllers, without notes. */
    if (isNoteOn(in) && isMuted(chip, i)) return;
    Event e = in;
    if ((e.data[0] & 0xF0) == 0xB0 && e.data[1] == 7) e.data[2] = wantCc(chip.kind, i);
    if (chip.pending()) {
        chip.held.resize(chip.tracks.size());
        bool noteOn = (e.data[0] & 0xF0) == 0x90 && e.data[2] != 0;
        if (!noteOn) {
            holdEvent(chip.held[i], e);
            return;
        }
        /* first note of this chip: all its voices get their channels now */
        for (auto& c : chip.channels) c = allocateChannel();
        for (size_t t = 0; t < chip.held.size(); ++t) {
            for (const auto& h : chip.held[t]) sendEvent(h, chip.channels[t]);
        }
        chip.held.clear();
    }
    sendEvent(e, chip.channels[i]);
    if (chip.channels[i] >= 0) noteSent(chip, i, e, e.data[2] * wantCc(chip.kind, i) / 127);
}

/* Clean mode. `all`: send everything that is waiting. */
void flushClean(uint32_t now, bool all)
{
    for (auto& chip : liveChips) {
        size_t n = chip->tracks.size() + (chip->drums ? 1 : 0);
        while (chip->lanes.size() < n) {
            chip->lanes.emplace_back(chip->lanes.size() < chip->tracks.size());
        }
        for (size_t i = 0; i < n; ++i) {
            bool isDrums = i >= chip->tracks.size();
            Track& track = isDrums ? *chip->drums : chip->tracks[i];
            auto& lane = chip->lanes[i];
            lane.cleaner.setArpeggio(liveArpeggio);
            for (const auto& e : track.events) lane.cleaner.push(e);
            track.events.clear();
            if (all) lane.cleaner.drain(lane.ready);
            else lane.cleaner.process(now, lane.ready);
            while (!lane.ready.empty() && (all || lane.ready.front().tick + LIVE_LATENCY_TICKS <= now)) {
                if (isDrums) sendDrum(*chip, lane.ready.front());
                else deliver(*chip, i, lane.ready.front());
                lane.ready.pop_front();
            }
        }
    }
}

void feedTempo();

void flush(uint32_t now)
{
    feedTempo();
    if (liveClean) {
        flushClean(now, false);
        cleanActive = true;
        return;
    }
    if (cleanActive) {
        /* back to raw: whatever waits goes out now */
        flushClean(now, true);
        cleanActive = false;
    }
    for (auto& chip : liveChips) {
        for (size_t i = 0; i < chip->tracks.size(); ++i) {
            auto& track = chip->tracks[i];
            for (const auto& e : track.events) deliver(*chip, i, e);
            track.events.clear();
        }
        if (chip->drums) {
            for (const auto& e : chip->drums->events) sendDrum(*chip, e);
            chip->drums->events.clear();
        }
    }
}

void soundOff()
{
    if (liveSend == nullptr) return;
    for (UInt8 channel = 0; channel < 16; ++channel) {
        for (UInt8 controller : { UInt8(120), UInt8(123) }) {
            UInt8 msg[3] = { UInt8(0xB0 | channel), controller, 0 };
            liveSend(msg, 3);
        }
    }
}

/* The notes the converters know of end, and then all sound off + all notes
** off for what they do not know about. */
void clockStop();

void allNotesOff(double time)
{
    uint32_t tick = liveTick(time);
    for (auto& chip : liveChips) chip->finish(tick);
    flush(tick);
    if (cleanActive) flushClean(tick, true);
    cleanActive = false;
    soundOff();
}

/* Silence, and start the conversion again from the registers, with the
** channels the voices had: the voices that sound start new notes. */
void restartLive(double time)
{
    allNotesOff(time);
    for (auto& kind : activity) for (auto& a : kind) a = 0;
    std::vector<std::pair<int, std::vector<int>>> had;
    for (const auto& c : liveChips) {
        if (valid(c->id) && chips[c->id].kind == c->kind) {
            had.emplace_back(c->id, c->pending() ? std::vector<int>() : c->channels);
        }
    }
    liveChips.clear();
    liveStart = time;
    for (size_t id = 0; id < chips.size(); ++id) {
        if (!chips[id].alive) continue;
        std::vector<int> channels;
        for (const auto& h : had) {
            if (h.first == int(id)) channels = h.second;
        }
        loadRegisters(*createLive(int(id), channels), time);
    }
}

/* ---- MIDI clock: the tempo of the music (MidiTempo) --------------------- */

TempoTracker tempo;
bool clockOn = false;
/* A Start went out and no Stop since: the platform sends a Stop at a pause. */
std::atomic<bool> clockRunning{false};
std::atomic<int> clockState{0};         /* for the frontends, see midiRecClockStatus */
std::atomic<double> clockBpm{0.0};
std::atomic<int> clockBeats{4};
std::atomic<long> clockBeatNow{-1};    /* beats since the Start, -1 not running */
bool clockStarting = false;     /* a Start waits for the downbeat `startBeat` */
bool clockPaused = false;       /* stopped by a pause: Continue at the next pulse */
long startBeat = 0;
long pulse = 0;                 /* pulses since the Start, 24 per beat */
double nextPulse = 0.0;
double nextAnalysis = 0.0;
/* BLUEMSX_MIDI_METRONOME=1: wood blocks on the beats, to hear the clock. */
const bool metronome = getenv("BLUEMSX_MIDI_METRONOME") != nullptr;
int metronomeNote = -1;

void sendBytes(std::initializer_list<UInt8> bytes)
{
    if (liveSend == nullptr) return;
    UInt8 msg[3];
    int n = 0;
    for (UInt8 b : bytes) msg[n++] = b;
    liveSend(msg, n);
}

void metronomeOff()
{
    if (metronomeNote < 0) return;
    sendBytes({ 0x89, UInt8(metronomeNote), 0 });
    metronomeNote = -1;
}

void metronomeBeat(long beat)
{
    if (!metronome) return;
    metronomeOff();
    bool down = beat % tempo.beatsPerBar() == 0;
    metronomeNote = down ? 76 : 77;
    sendBytes({ 0x99, UInt8(metronomeNote), UInt8(down ? 120 : 90) });
}

void clockStop()
{
    if (clockRunning) sendBytes({ 0xFC });
    clockRunning = false;
    clockStarting = false;
    clockPaused = false;
    metronomeOff();
}

/* The notes the converters made, before they are sent or cleaned. */
void feedTempo()
{
    if (!clockOn) return;
    for (auto& chip : liveChips) {
        size_t n = chip->tracks.size();
        for (size_t i = 0; i <= n; ++i) {
            Track* t = i < n ? &chip->tracks[i] : chip->drums.get();
            if (t == nullptr) continue;
            if (isMuted(*chip, i)) continue;
            for (const auto& e : t->events) {
                if (!isNoteOn(e)) continue;
                tempo.note(liveStart + e.tick / double(TICKS_PER_SECOND), chip->id * 16 + int(std::min<size_t>(i, 15)),
                           e.data[1], e.data[2], i == n);
            }
        }
    }
}

/* Every tick: the analysis, the Start on a downbeat, and the pulses that
** are due, kept on the beats of the tempo with small corrections. */
void clockTick(double time)
{
    if (!clockOn) return;
    if (tempoReset.exchange(false)) {
        clockStop();
        tempo.reset();
    }
    if (time >= nextAnalysis || time < nextAnalysis - 1.0) {
        tempo.update(time);
        nextAnalysis = time + TempoTracker::ANALYSIS_PERIOD;
    }
    clockState = !tempo.locked() ? 0 : clockRunning ? 2 : 1;
    clockBpm = tempo.locked() ? tempo.bpm() : 0.0;
    clockBeats = tempo.beatsPerBar();
    clockBeatNow = clockRunning && pulse > 0 ? long((pulse - 1) / 24) : -1;
    /* what goes out now: in the clean mode the music is late */
    double out = time - (liveClean ? LIVE_LATENCY_TICKS / double(TICKS_PER_SECOND) : 0.0);
    if (!tempo.locked()) {
        clockStop();
        return;
    }
    double step = tempo.beatPeriod() / 24;
    if (!clockRunning && !clockStarting) {
        startBeat = tempo.nextDownbeat(out + 0.02);
        clockStarting = true;
    }
    if (clockStarting) {
        if (out < tempo.beatTime(startBeat)) return;
        clockStarting = false;
        clockRunning = true;
        clockPaused = false;
        sendBytes({ 0xFA });
        sendBytes({ 0xF8 });
        metronomeBeat(0);
        pulse = 1;
        nextPulse = tempo.beatTime(startBeat) + step;
    }
    for (int sent = 0; out >= nextPulse && sent < 4; ++sent) {
        if (clockPaused) {
            sendBytes({ 0xFB });
            clockPaused = false;
        }
        sendBytes({ 0xF8 });
        if (pulse % 24 == 0) metronomeBeat(pulse / 24);
        else if (pulse % 24 == 6) metronomeOff();
        ++pulse;
        /* towards where the tempo puts this pulse, a little at a time */
        double want = tempo.beatTime(startBeat + pulse / 24.0);
        double error = nextPulse + step - want;
        if (std::fabs(error) > 6 * step) {      /* lost: start again on a downbeat */
            clockStop();
            return;
        }
        nextPulse += step - std::clamp(0.1 * error, -0.1 * step, 0.1 * step);
    }
}

}

extern "C" {

int midiRecRegister(MidiRecChip kind)
{
    /* The id of a destroyed chip of the same kind: a recording continues
    ** its voices in the same tracks (a machine restarted while recording). */
    auto it = std::find_if(chips.begin(), chips.end(),
                           [&](const ChipState& c) { return !c.alive && c.kind == kind; });
    if (it == chips.end()) it = chips.insert(chips.end(), ChipState{});
    *it = ChipState{};
    it->kind = kind;
    it->clock = kind == MIDIREC_PSG ? PSG_CLOCK : float(OPLL_CLOCK);
    return int(it - chips.begin());
}

void midiRecUnregister(int id)
{
    if (!valid(id)) return;
    /* The board may be half gone: the time of the last write will do. */
    silence(id, elapsed);
    chips[id].regs.fill(0);
    chips[id].alive = false;
    if (live) {
        uint32_t tick = liveTick(elapsed);
        if (LiveChip* chip = findLive(id)) chip->finish(tick);
        flush(tick);
        if (cleanActive) flushClean(tick, true);
        liveChips.erase(std::remove_if(liveChips.begin(), liveChips.end(),
                                       [&](const std::unique_ptr<LiveChip>& c) { return c->id == id; }),
                        liveChips.end());
        /* The machine is gone: the next one starts with the channels free. */
        if (std::none_of(chips.begin(), chips.end(), [](const ChipState& c) { return c.alive; })) {
            clockStop();
            tempo.reset();
            soundOff();
            liveChips.clear();
            nextChannel = 0;
            cleanActive = false;
        }
    }
}

void midiRecWrite(int id, int reg, UInt8 value)
{
    if (!valid(id)) return;
    auto& s = chips[id];
    reg &= s.kind == MIDIREC_PSG ? 0x0F : s.kind == MIDIREC_OPLL ? 0x3F : 0xFF;
    s.regs[reg] = value;
    if (recording || live) feed(id, unsigned(reg), value, now());
}

void midiRecReset(int id)
{
    if (!valid(id)) return;
    silence(id, recording || live ? now() : elapsed);
}

void midiRecSync(int id, const UInt8* regs, int count)
{
    if (!valid(id)) return;
    std::copy(regs, regs + std::min<size_t>(size_t(count), chips[id].regs.size()), chips[id].regs.begin());
    liveResync = true;      /* a state was loaded */
}

int midiRecIsRecording(void)
{
    return recording;
}

const char* midiRecFilename(void)
{
    return filename.c_str();
}

int midiRecStart(const char* file, int simple_, int arpeggioChords_, int percussion_,
                 char* error, int errorSize)
{
    if (recording) {
        snprintf(error, size_t(errorSize), "Already recording to %s", filename.c_str());
        return 0;
    }
    FILE* f = fopen(file, "ab");    /* fail early if it cannot be created */
    if (f == NULL) {
        snprintf(error, size_t(errorSize), "Cannot write to %s", file);
        return 0;
    }
    fclose(f);
    filename = file;
    simple = simple_ != 0;
    arpeggioChords = arpeggioChords_ != 0;
    percussion = percussion_ != 0;
    entries.clear();
    recStart = now();

    /* The state the chips are in. */
    for (size_t i = 0; i < chips.size(); ++i) {
        const auto& s = chips[i];
        if (!s.alive) continue;
        unsigned num = s.kind == MIDIREC_PSG ? 14 : s.kind == MIDIREC_SCC ? 0xB1 : 0x39;
        auto add = [&](unsigned r) { entries.push_back({ 0.0, s.clock, uint8_t(i), uint8_t(r), s.regs[r] }); };
        /* The SCC deformation first: it decides how the frequencies count. */
        if (s.kind == MIDIREC_SCC) add(0xB0);
        for (unsigned r = 0; r < num; ++r) {
            if (s.kind == MIDIREC_SCC && r == 0xB0) continue;
            add(r);
        }
    }
    recording = true;
    return 1;
}

int midiRecStop(MidiRecResult* result)
{
    MidiRecResult dummy;
    if (result == NULL) result = &dummy;
    memset(result, 0, sizeof(*result));
    if (!recording) return 1;
    recording = false;
    bool ok = convertAndWrite(std::max(0.0, now() - recStart), result);
    entries.clear();
    entries.shrink_to_fit();
    return ok;
}

void midiRecSetVolume(MidiRecChip kind, int volume)
{
    uint8_t v = uint8_t(std::clamp(volume, 0, 127));
    volumes[kindIndex(kind)] = v;     /* the live output: on the next tick */
}

void midiRecSetMuted(MidiRecChip kind, unsigned mask)
{
    wantMuted[kindIndex(kind)] = mask;
}

unsigned midiRecGetMuted(MidiRecChip kind)
{
    return wantMuted[kindIndex(kind)];
}

void midiRecSetSolo(MidiRecChip kind, unsigned mask)
{
    wantSolo[kindIndex(kind)] = mask;
}

unsigned midiRecGetSolo(MidiRecChip kind)
{
    return wantSolo[kindIndex(kind)];
}

void midiRecSetVoiceLevel(MidiRecChip kind, int voice, int level)
{
    if (voice < 0 || voice >= int(MAX_VOICES)) return;
    cut[kindIndex(kind)][voice] = uint8_t(100 - std::clamp(level, 0, 100));
}

int midiRecGetVoiceLevel(MidiRecChip kind, int voice)
{
    return voice >= 0 && voice < int(MAX_VOICES) ? levelOf(kind, size_t(voice)) : 100;
}

int midiRecLiveVoices(MidiRecChip kind, MidiRecVoice* voices, int max)
{
    int k = kindIndex(kind);
    if (!live || !present[k]) return 0;
    int n = kind == MIDIREC_PSG ? 4 : kind == MIDIREC_SCC ? 5 : 10;
    for (int i = 0; i < n && i < max; ++i) {
        voices[i].channel = voiceChannel[k][i];
        voices[i].activity = activity[k][i];
        voices[i].hits = hits[k][i];
    }
    return n;
}

int midiRecGetVolume(MidiRecChip kind)
{
    return volumes[kindIndex(kind)];
}

int midiRecDefaultVolume(MidiRecChip kind)
{
    return DEFAULT_CHANNEL_VOLUME[kindIndex(kind)];
}

void midiRecLiveStart(MidiRecSend send, int clean, int arpeggioChords)
{
    liveClean = clean != 0;
    liveArpeggio = arpeggioChords != 0;
    if (live && liveSend == send) return;   /* a new mode: flush() changes to it */
    if (live) midiRecLiveStop();
    liveSend = send;
    live = true;
    liveResync = false;
    restartLive(now());
}

void midiRecLiveStop(void)
{
    if (!live) return;
    clockStop();
    allNotesOff(now());
    liveChips.clear();
    nextChannel = 0;
    for (auto& p : present) p = false;
    live = false;
    liveSend = nullptr;
}

int midiRecLiveIsOn(void)
{
    return live;
}

void midiRecLoadBegin(int running)
{
    if (running) now();     /* else the clock is the old board's, or gone */
    loading = true;
}

void midiRecLoadEnd(void)
{
    loading = false;
    if (boardSysTime != NULL) lastRaw = boardSystemTime64();
    liveResync = true;
    tempoReset = true;
}

void midiRecLiveResync(void)
{
    liveResync = true;
}

/* What the Live MIDI Mixer asked: mute and solo (the notes of the voices
** muted now end), channel volumes, and what it shows. */
void applyMixer(uint32_t tick)
{
    bool anySolo = std::any_of(wantSolo.begin(), wantSolo.end(), [](const auto& m) { return m != 0; });
    for (int k = 0; k < 3; ++k) {
        unsigned want = wantMuted[k] | (anySolo ? ~wantSolo[k] & ((1u << MAX_VOICES) - 1) : 0);
        unsigned now = want & ~muted[k];
        muted[k] = want;
        present[k] = false;
        if (now == 0) continue;
        for (auto& chip : liveChips) {
            if (kindIndex(chip->kind) != k) continue;
            for (size_t i = 0; i < chip->sounding.size() && i < MAX_VOICES; ++i) {
                if (!(now >> i & 1)) continue;
                int channel = i < chip->channels.size() ? chip->channels[i] : -1;
                if (channel >= 0 && liveSend) {
                    UInt8 msg[3] = { UInt8(0xB0 | channel), 123, 0 };
                    liveSend(msg, 3);
                }
                chip->sounding[i] = 0;
                activity[k][i] = 0;
            }
        }
    }
    std::array<bool, 3> first = { true, true, true };
    for (auto& chip : liveChips) {
        int k = kindIndex(chip->kind);
        for (size_t i = 0; i < chip->tracks.size(); ++i) {
            uint8_t cc = wantCc(chip->kind, i);
            if (cc != chip->sentCc[i]) {
                chip->tracks[i].add(tick, 0xB0, 7, cc);
                chip->sentCc[i] = cc;
            }
        }
        if (!first[k]) continue;
        first[k] = false;
        present[k] = true;
        for (size_t i = 0; i < MAX_VOICES; ++i) {
            int channel = i < chip->channels.size() ? chip->channels[i] : i == chip->tracks.size() && chip->drums ? int(DRUM_CHANNEL) : -1;
            voiceChannel[k][i] = int8_t(channel);
        }
    }
}

void midiRecTick(void)
{
    if (!live) return;
    double time = now();
    if (liveResync.exchange(false)) {
        /* after a pause, which sent a Stop: Continue */
        if (clockRunning) clockPaused = true;
        restartLive(time);
    }
    double g = time - liveStart;
    uint32_t tick = liveTick(time);
    for (auto& chip : liveChips) chip->step(g, tick);
    applyMixer(tick);
    flush(tick);
    clockTick(time);
}

void midiRecLiveSetClock(int on)
{
    if (clockOn && !on) clockStop();
    if (on && !clockOn) {
        tempo.reset();
        nextAnalysis = 0.0;
    }
    clockOn = on != 0;
    if (!clockOn) clockState = 0;
}

int midiRecClockRunning(void)
{
    return clockRunning;
}

int midiRecClockBeat(void)
{
    if (!clockRunning) return -1;
    long beat = clockBeatNow;
    return beat < 0 ? -1 : int(beat % std::max(1, clockBeats.load()));
}

int midiRecClockStatus(double* bpm, int* beatsPerBar)
{
    if (bpm) *bpm = clockBpm;
    if (beatsPerBar) *beatsPerBar = clockBeats;
    return clockOn ? clockState.load() : -1;
}

}
