/*****************************************************************************
** blueMSX+ native port - MIDI capture of the sound chips
**
** The emulator side of openMSX's MidiRecorder (FranSX74/openmsx-midiexport),
** on blueMSX's chips and clock; the conversion is MidiConvert, unchanged.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#include "MidiRecorder.h"
#include "MidiConvert/MidiConvert.hh"

extern "C" {
#include "Board.h"
#include "Emulator.h"
extern UInt32* boardSysTime;
}

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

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
const std::array<uint8_t, 3> volumes = DEFAULT_CHANNEL_VOLUME;

/* Emulated time. boardSystemTime64() counts HIRES units per CPU cycle and
** goes back when a state is loaded: the recording only adds what went
** forwards, so a loaded state continues where the music was. */
constexpr double HIRES_PER_SECOND = 6.0 * 3579545 * 100000;
UInt64 lastRaw = 0;
double elapsed = 0.0;

double now()
{
    /* No machine has run yet, or it is gone: the time of the last write. */
    if (boardSysTime == NULL || emulatorGetState() == EMU_STOPPED) return elapsed;
    UInt64 raw = boardSystemTime64();
    if (raw > lastRaw) elapsed += double(raw - lastRaw) / HIRES_PER_SECOND;
    lastRaw = raw;
    return elapsed;
}

void log(int id, unsigned reg, uint8_t value, double time)
{
    entries.push_back({ time, chips[id].clock, uint8_t(id), uint8_t(reg), value });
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
        for (unsigned r = 8; r <= 10; ++r) { s.regs[r] = 0; if (recording) log(id, r, 0, time); }
        break;
    case MIDIREC_SCC:
        s.regs[0xAF] = 0;
        if (recording) log(id, 0xAF, 0, time);
        break;
    case MIDIREC_OPLL:
        s.regs.fill(0);
        if (recording) {
            log(id, 0x0E, 0, time);
            for (unsigned r = 0x20; r <= 0x28; ++r) log(id, r, 0, time);
        }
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
}

void midiRecWrite(int id, int reg, UInt8 value)
{
    if (!valid(id)) return;
    auto& s = chips[id];
    reg &= s.kind == MIDIREC_PSG ? 0x0F : s.kind == MIDIREC_OPLL ? 0x3F : 0xFF;
    s.regs[reg] = value;
    if (recording) log(id, unsigned(reg), value, now());
}

void midiRecReset(int id)
{
    if (!valid(id)) return;
    silence(id, recording ? now() : elapsed);
}

void midiRecSync(int id, const UInt8* regs, int count)
{
    if (!valid(id)) return;
    std::copy(regs, regs + std::min<size_t>(size_t(count), chips[id].regs.size()), chips[id].regs.begin());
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
    now();
    elapsed = 0.0;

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
    bool ok = convertAndWrite(now(), result);
    entries.clear();
    entries.shrink_to_fit();
    return ok;
}

}
