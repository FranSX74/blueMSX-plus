/*****************************************************************************
** blueMSX+ - Platform layer: which MSX keys type a character
**
** The character keyboard mapping types what the host keyboard gives (a '"'
** made with Shift+2 on a Spanish PC) with the keys that give it on the MSX
** in use, not with the keys at the same place. The tables are openMSX's
** (PlatformUnicodeMaps.inc). The machine names its keyboard in config.ini,
** [Keyboard] layout=es; otherwise the BIOS ID bytes at 0x2B-0x2C tell it.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#include "PlatformInternal.h"
#include "Board.h"
#include "Machine.h"
#include "MsxPPI.h"
#include "InputEvent.h"
#include "Properties.h"
#include "SlotManager.h"

#include <stdio.h>
#include <string.h>

typedef struct {
    unsigned int  code;     /* unicode */
    unsigned char rowCol;   /* row << 4 | column of the MSX key matrix */
    unsigned char mods;     /* CHARMAP_* */
} CharMapEntry;

typedef struct {
    const char*         name;
    const CharMapEntry* entries;
    int                 count;
} CharMapLayout;

#include "PlatformUnicodeMaps.inc"

#define X(r,k7,k6,k5,k4,k3,k2,k1,k0) { k0, k1, k2, k3, k4, k5, k6, k7 },
static const int matrix[12][8] = {
    MSX_KEY_MATRIX(X)
};
#undef X

static const CharMapLayout* current;
static char currentName[32];

static const CharMapLayout* layoutNamed(const char* name)
{
    size_t i;
    for (i = 0; i < sizeof(layouts) / sizeof(layouts[0]); i++) {
        if (strcmp(layouts[i].name, name) == 0) return &layouts[i];
    }
    return NULL;
}

static int contains(const UInt8* data, int size, const char* text)
{
    int len = (int)strlen(text), i;
    for (i = 0; i + len <= size; i++) {
        if (memcmp(data + i, text, (size_t)len) == 0) return 1;
    }
    return 0;
}

/* The keyboard type of byte 0x2C, low nibble (the MSX Technical Handbook's
** list; 7 is the Swedish machines'). C-BIOS writes no keyboard there. */
static const char* layoutFromBios(void)
{
    static const char* byType[] = { "jp_jis", "int", "fr", "gb", "de", "ru", "es", "se" };
    const UInt8* bios = slotDebugGetBankData(0, 0, 0);
    int type;

    if (bios == NULL) return NULL;
    if (contains(bios, 0x2000, "C-BIOS")) {
        return (bios[0x2b] & 0x0f) == 0 ? "jp_jis" : "int";
    }
    type = bios[0x2c] & 0x0f;
    return type < (int)(sizeof(byType) / sizeof(byType[0])) ? byType[type] : "int";
}

/* The UI thread, as the machine starts: machineCreate shares a buffer with
** the emulator's start, so it is not called on the emulation thread. */
static char configLayout[32];
static volatile int detectWanted = 1;

void platformCharMapMachineStarting(void)
{
    Properties* p = propGetGlobalProperties();
    configLayout[0] = 0;
    if (p != NULL && p->emulation.machineName[0]) {
        Machine* m = machineCreate(p->emulation.machineName);
        if (m != NULL) {
            snprintf(configLayout, sizeof(configLayout), "%s", m->keyboardLayout);
            machineDestroy(m);
        }
    }
    detectWanted = 1;
}

/* The emulation thread, once the machine is built: returns 1 when the
** keyboard may have changed. */
int platformCharMapDetect(void)
{
    const char* name = NULL;

    if (!detectWanted) return 0;
    detectWanted = 0;
    current = NULL;
    currentName[0] = 0;
    if ((boardGetType() & BOARD_MASK) != BOARD_MSX) return 1;

    if (configLayout[0] && layoutNamed(configLayout) != NULL) name = configLayout;
    if (name == NULL) name = layoutFromBios();
    if (name == NULL) name = "int";

    current = layoutNamed(name);
    snprintf(currentName, sizeof(currentName), "%s", current ? current->name : "");
    return 1;
}

const char* platformCharMapLayout(void)
{
    return currentName;
}

int platformCharMapFind(unsigned int code, int* ec, int* mods)
{
    int lo = 0, hi;
    if (current == NULL) return 0;
    hi = current->count - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        const CharMapEntry* e = &current->entries[mid];
        if (e->code == code) {
            int row = e->rowCol >> 4, col = e->rowCol & 0x0f;
            if (row >= 12 || col >= 8 || matrix[row][col] == EC_NONE) return 0;
            *ec = matrix[row][col];
            *mods = e->mods;
            return 1;
        }
        if (e->code < code) lo = mid + 1;
        else                hi = mid - 1;
    }
    return 0;
}
