/*****************************************************************************
** blueMSX+ native port - the Trainer, shared by QblueMSX and blueMSX-ImGui
**
** See TrainerCore.h. The search follows Sdk/Plugins/Trainer/Trainer.cpp.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#include "TrainerCore.h"

extern "C" {
#include "Actions.h"
#include "Debugger.h"
#include "Emulator.h"
#include "Platform.h"
#include "Properties.h"
#include "SlotManager.h"
}

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>

namespace trainer {

const Text& textFor(int languageId);     /* TrainerText.cpp */

namespace {

struct SearchStep {
    Compare compare;
    Against against;
    int     value;
    bool    word;
    bool operator==(const SearchStep& o) const {
        return compare == o.compare && against == o.against && value == o.value && word == o.word;
    }
};

struct State {
    std::mutex              lock;
    std::function<void()>   notify;
    BlueDebugger*           listener = nullptr;
    bool                    hasSnapshot = false;
    std::vector<uint8_t>    dataOld = std::vector<uint8_t>(0x10000);
    std::vector<uint8_t>    dataNew = std::vector<uint8_t>(0x10000);
    std::vector<uint8_t>    mask = std::vector<uint8_t>(0x10000);
    std::vector<uint8_t>    maskRef = std::vector<uint8_t>(0x10000);
    std::vector<SearchStep> steps;
    std::vector<Cheat>      cheats;
    int                     pauses = 0;     /* counted by the listener */
    int                     seenPauses = 0;
};

State& st()
{
    static State* s = new State;
    return *s;
}

void readMemory(std::vector<uint8_t>& out)
{
    for (int a = 0; a < 0x10000; a++) out[a] = slotPeek(NULL, (UInt16)a);
}

/* May come before the emulation thread has stopped: update() reads the memory. */
void onPause(void*)
{
    State& s = st();
    {
        std::lock_guard<std::mutex> l(s.lock);
        s.pauses++;
    }
    if (s.notify) s.notify();
}

void onOther(void*)
{
    if (st().notify) st().notify();
}

void onTrace(void*, const char*) {}
void onSetBp(void*, UInt16, UInt16, UInt16) {}

void ensureListener()
{
    State& s = st();
    if (s.listener == nullptr) {
        s.listener = debuggerCreate(onOther, onOther, onPause, onOther, onOther, onTrace, onSetBp, nullptr);
    }
}

int dataAt(const std::vector<uint8_t>& mem, int a, bool word)
{
    return word ? mem[a] + 256 * mem[(a + 1) & 0xffff] : mem[a];
}

bool runStep(State& s, const SearchStep& step)
{
    bool modified = false;
    for (int a = 0; a < 0x10000; a++) {
        if (!s.mask[a]) continue;
        int now = dataAt(s.dataNew, a, step.word);
        int was = dataAt(s.dataOld, a, step.word);
        int ref = 0, cmp = 0;
        switch (step.against) {
        case OLD_VALUE: ref = was;        cmp = now;       break;
        case CHANGE:    ref = step.value; cmp = now - was; break;
        case SPECIFIC:  ref = step.value; cmp = now;       break;
        }
        bool keep = false;
        switch (step.compare) {
        case EQUAL:            keep = cmp == ref; break;
        case NOT_EQUAL:        keep = cmp != ref; break;
        case LESS:             keep = cmp <  ref; break;
        case LESS_OR_EQUAL:    keep = cmp <= ref; break;
        case GREATER:          keep = cmp >  ref; break;
        case GREATER_OR_EQUAL: keep = cmp >= ref; break;
        }
        if (!keep) {
            s.mask[a] = 0;
            modified = true;
        }
    }
    return modified;
}

void pushCheats(State& s)
{
    std::vector<PlatformCheat> list;
    for (const Cheat& c : s.cheats) {
        if (c.enabled) list.push_back({ c.address, (UInt16)(c.value & 0xffff), c.word ? 1 : 0 });
    }
    platformTrainerSetCheats(list.data(), (int)list.size());
}

void insertSorted(State& s, const Cheat& c)
{
    auto at = std::find_if(s.cheats.begin(), s.cheats.end(),
                           [&](const Cheat& x) { return x.address > c.address; });
    s.cheats.insert(at, c);
}

}

const Text& text()
{
    Properties* p = platformGetProperties();
    return textFor(p ? (int)p->language : 0);
}

void setNotify(std::function<void()> notify)
{
    ensureListener();
    st().notify = std::move(notify);
}

/* Each pause the previous take becomes the old values (Trainer.cpp createSnapshot). */
bool update()
{
    State& s = st();
    std::lock_guard<std::mutex> l(s.lock);
    if (s.pauses == s.seenPauses || emulatorGetState() != EMU_PAUSED) return false;
    s.seenPauses = s.pauses;
    if (!s.hasSnapshot) return false;
    s.dataOld.swap(s.dataNew);
    s.maskRef = s.mask;
    readMemory(s.dataNew);
    s.steps.clear();
    return true;
}

bool paused()  { return emulatorGetState() == EMU_PAUSED; }
bool running() { return emulatorGetState() == EMU_RUNNING; }

/* As the toolbar's pause: tells the debuggers too, so this one takes the memory. */
void runOrPause()
{
    if (running() || paused()) actionEmuTogglePause();
}

void snapshot()
{
    State& s = st();
    ensureListener();
    if (!paused()) return;
    std::lock_guard<std::mutex> l(s.lock);
    readMemory(s.dataNew);
    s.dataOld = s.dataNew;
    std::fill(s.mask.begin(), s.mask.end(), 1);
    std::fill(s.maskRef.begin(), s.maskRef.end(), 1);
    s.steps.clear();
    s.hasSnapshot = true;
    s.seenPauses = s.pauses;
}

bool hasSnapshot() { return st().hasSnapshot; }

bool search(Compare compare, Against against, int value, bool word)
{
    State& s = st();
    std::lock_guard<std::mutex> l(s.lock);
    if (!s.hasSnapshot) return false;
    SearchStep step{ compare, against, value, word };
    if (!s.steps.empty() && s.steps.back() == step) return false;
    if (!runStep(s, step)) return false;
    s.steps.push_back(step);
    return true;
}

bool canUndo() { return !st().steps.empty(); }

bool undo()
{
    State& s = st();
    std::lock_guard<std::mutex> l(s.lock);
    if (s.steps.empty()) return false;
    s.steps.pop_back();
    s.mask = s.maskRef;
    for (const SearchStep& step : s.steps) runStep(s, step);
    return true;
}

int matchCount()
{
    State& s = st();
    std::lock_guard<std::mutex> l(s.lock);
    if (!s.hasSnapshot) return 0;
    return (int)std::count(s.mask.begin(), s.mask.end(), 1);
}

std::vector<Match> matches(bool word, int max)
{
    State& s = st();
    std::vector<Match> out;
    std::lock_guard<std::mutex> l(s.lock);
    if (!s.hasSnapshot) return out;
    for (int a = 0; a < 0x10000 && (int)out.size() < max; a++) {
        if (s.mask[a]) out.push_back({ (uint16_t)a, dataAt(s.dataOld, a, word), dataAt(s.dataNew, a, word) });
    }
    return out;
}

const std::vector<Cheat>& cheats() { return st().cheats; }

void addCheat(const Cheat& cheat)
{
    insertSorted(st(), cheat);
    pushCheats(st());
}

void replaceCheat(int index, const Cheat& cheat)
{
    State& s = st();
    if (index < 0 || index >= (int)s.cheats.size()) return;
    s.cheats.erase(s.cheats.begin() + index);
    insertSorted(s, cheat);
    pushCheats(s);
}

void removeCheat(int index)
{
    State& s = st();
    if (index < 0 || index >= (int)s.cheats.size()) return;
    s.cheats.erase(s.cheats.begin() + index);
    pushCheats(s);
}

void removeAllCheats()
{
    st().cheats.clear();
    pushCheats(st());
}

void enableCheat(int index, bool enable)
{
    State& s = st();
    if (index < 0 || index >= (int)s.cheats.size()) return;
    s.cheats[index].enabled = enable;
    pushCheats(s);
}

/* As Trainer.cpp loadCheatFile: "AAAA:VV:size:display:text", or the older
** "type,address,value,x,text" in decimal. Loaded cheats start disabled. */
bool loadCheats(const std::string& path)
{
    FILE* f = fopen(path.c_str(), "r");
    if (f == nullptr) return false;
    State& s = st();
    s.cheats.clear();
    char line[1024];
    for (int n = 0; n < 1000 && fgets(line, sizeof(line), f); n++) {
        if (line[0] == '!') continue;
        line[strcspn(line, "\r\n")] = 0;
        unsigned address = 0, value = 0;
        int size = 0, display = 1, type = 0, dummy = 0, a = 0, v = 0;
        bool ok = sscanf(line, "%X:%X:%d:%d", &address, &value, &size, &display) == 4;
        if (!ok && sscanf(line, "%d,%d,%d,%d", &type, &a, &v, &dummy) == 4) {
            address = (unsigned)a;
            value = (unsigned)v;
            size = 0;
            display = 0;
            ok = true;
        }
        if (!ok) continue;
        const char* desc = line;
        for (int fields = 0; *desc && fields < 4; desc++) {
            if (*desc == ',' || *desc == ':') fields++;
        }
        Cheat c;
        c.description = desc;
        c.address = (uint16_t)address;
        c.value = (int)(value & (size ? 0xffff : 0xff));
        c.word = size == 1;
        c.hex = display == 1;
        c.enabled = false;
        insertSorted(s, c);
    }
    fclose(f);
    pushCheats(s);
    return true;
}

bool saveCheats(const std::string& path)
{
    FILE* f = fopen(path.c_str(), "w");
    if (f == nullptr) return false;
    size_t slash = path.find_last_of('/');
    fprintf(f, "!cheats v2.0 for blueMSX: %s\n", path.c_str() + (slash == std::string::npos ? 0 : slash + 1));
    for (const Cheat& c : st().cheats) {
        fprintf(f, "%.4X:%.2X:%d:%d:%s\n", c.address, c.value, c.word ? 1 : 0, c.hex ? 1 : 0,
                c.description.c_str());
    }
    bool ok = ferror(f) == 0;
    return fclose(f) == 0 && ok;
}

bool parseValue(const std::string& s, bool hex, bool word, int* value)
{
    if (s.empty()) return false;
    char* end = nullptr;
    long v = strtol(s.c_str(), &end, hex ? 16 : 10);
    if (end == s.c_str() || *end != 0) return false;
    long limit = word ? 0xffff : 0xff;
    if (v > limit || v < -limit) return false;
    *value = (int)v;
    return true;
}

std::string formatValue(int value, bool hex, bool word)
{
    char buf[16];
    if (hex) snprintf(buf, sizeof(buf), word ? "%.4X" : "%.2X", value & (word ? 0xffff : 0xff));
    else     snprintf(buf, sizeof(buf), "%d", value);
    return buf;
}

}
