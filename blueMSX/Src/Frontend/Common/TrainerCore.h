/*****************************************************************************
** blueMSX+ native port - the Trainer, shared by QblueMSX and blueMSX-ImGui
**
** What the Windows Trainer plugin (Sdk/Plugins/Trainer) does, without its
** window: find where a game keeps a value by comparing the 64 kB the Z80 sees
** between pauses, and keep cheats (address = value) written while it runs.
**
** Searching: Snapshot takes the memory as it is and marks every address. From
** then on each pause takes the memory again, the previous take becoming the
** "old" values, and Search keeps the addresses whose new value compares as
** asked with the old value, with old + a change, or with a given value.
** Undo puts back the addresses the last search dropped, as Windows does.
**
** Cheats are saved as Windows does (.mcf: "AAAA:VV:size:display:text").
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#ifndef TRAINER_CORE_H
#define TRAINER_CORE_H

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace trainer {

enum Compare { EQUAL, NOT_EQUAL, LESS, LESS_OR_EQUAL, GREATER, GREATER_OR_EQUAL };
enum Against { OLD_VALUE, CHANGE, SPECIFIC };

struct Match {
    uint16_t address;
    int      oldValue;
    int      newValue;
};

struct Cheat {
    std::string description;
    uint16_t    address = 0;
    int         value = 0;
    bool        word = false;       /* 16 bit, little-endian */
    bool        hex = true;         /* how the value is shown */
    bool        enabled = false;
};

/* The window's texts in the emulator's language (the plugin's translations). */
struct Text {
    const char *caption, *findCheats, *activeCheats, *snapshot, *search, *undo, *addCheat,
               *pause, *run, *address, *oldValue, *newValue, *change, *truncated,
               *displayValueAs, *decimal, *hexadecimal, *dataSize, *eightBit, *sixteenBit,
               *compareType, *equal, *notEqual, *lessThan, *lessOrEqual, *greaterThan,
               *greaterOrEqual, *compareNewValueWith, *specificValue, *description, *value,
               *enable, *disable, *remove, *removeAll, *newCheat, *loadCheat, *saveCheat,
               *cheatFile, *ok, *cancel;
};
const Text& text();

/* Created on first use; notify is called from any thread when the machine
** pauses or starts, so the window can refresh on its own thread. */
void setNotify(std::function<void()> notify);
/* On the window's thread after a notify: takes the memory of a new pause.
** True when the search results changed. */
bool update();

bool paused();                  /* searching needs a paused machine */
bool running();
void runOrPause();

/* Searching. */
void snapshot();                /* start again from the memory as it is now */
bool hasSnapshot();
bool search(Compare compare, Against against, int value, bool word);
bool canUndo();
bool undo();
int  matchCount();
/* The first max matches, values read as bytes or words. */
std::vector<Match> matches(bool word, int max);

/* Cheats. Every change is passed on to the emulation at once. */
const std::vector<Cheat>& cheats();
void addCheat(const Cheat& cheat);     /* kept in address order */
void replaceCheat(int index, const Cheat& cheat);
void removeCheat(int index);
void removeAllCheats();
void enableCheat(int index, bool enable);
bool loadCheats(const std::string& path);
bool saveCheats(const std::string& path);

/* "1234" or "04D2" as shown; false when it does not fit the size. */
bool parseValue(const std::string& s, bool hex, bool word, int* value);
std::string formatValue(int value, bool hex, bool word);

}

#endif
