/*****************************************************************************
** blueMSX+ native port - the Trainer's cheats
**
** The Windows Trainer plugin writes its cheats from the window's thread every
** 100 ms while the machine runs. Here they are written on the emulation
** thread once a frame, into the memory the Z80 sees (as the debugger writes
** it), so a value a game keeps lowering is put back before it is drawn.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#include "Platform.h"
#include "PlatformInternal.h"
#include "Emulator.h"
#include "SlotManager.h"

#include <pthread.h>
#include <string.h>

#define MAX_CHEATS 1024

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static PlatformCheat   cheats[MAX_CHEATS];
static int             cheatCount;

void platformTrainerSetCheats(const PlatformCheat* list, int count)
{
    if (count > MAX_CHEATS) count = MAX_CHEATS;
    if (count < 0) count = 0;
    pthread_mutex_lock(&lock);
    if (count > 0) memcpy(cheats, list, sizeof(PlatformCheat) * (size_t)count);
    cheatCount = count;
    pthread_mutex_unlock(&lock);
}

/* Emulation thread, once a frame. */
void platformTrainerFrame(void)
{
    int i;

    if (cheatCount == 0 || emulatorGetState() != EMU_RUNNING) return;
    pthread_mutex_lock(&lock);
    for (i = 0; i < cheatCount; i++) {
        const PlatformCheat* c = &cheats[i];
        slotWrite(NULL, c->address, (UInt8)(c->value & 0xff));
        if (c->word) {
            slotWrite(NULL, (UInt16)(c->address + 1), (UInt8)(c->value >> 8));
        }
    }
    pthread_mutex_unlock(&lock);
}
