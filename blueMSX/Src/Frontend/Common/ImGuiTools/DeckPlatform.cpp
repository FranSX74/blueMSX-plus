/*****************************************************************************
** blueMSX+ native port - the Windows frontend's pieces the Control Deck uses
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#include "DeckPlatform.h"
#include "ToolHost.h"
#include "ToolHostInternal.h"

extern "C" {
#include "Language.h"
#include "PlatformShortcuts.h"
}

#include <stdio.h>

/* As Win32.c: a hold of either may run the machine from a pause, the first one only. */
static unsigned maxSpeedHeld = 0;
static unsigned reverseHeld  = 0;

void heldActionPress(HeldAction action, unsigned bits)
{
    int first = maxSpeedHeld == 0 && reverseHeld == 0;

    if (bits == 0) return;

    if (action == HELD_ACTION_MAX_SPEED) {
        actionMaxSpeedSet();
        maxSpeedHeld |= bits;
        if (first) actionHoldBegin(0);
    }
    else {
        if (first)                 actionHoldBegin(1);
        else if (reverseHeld == 0) actionStartPlayReverse();
        reverseHeld |= bits;
    }
}

void heldActionRelease(HeldAction action, unsigned bits)
{
    unsigned* held = action == HELD_ACTION_MAX_SPEED ? &maxSpeedHeld : &reverseHeld;

    if (bits == 0 || *held == 0) return;

    *held &= ~bits;
    if (*held != 0) return;

    if (maxSpeedHeld == 0 && reverseHeld == 0) {
        actionHoldEnd(action == HELD_ACTION_REVERSE);
    }
    else if (action == HELD_ACTION_MAX_SPEED) actionMaxSpeedRelease();
    else                                      actionStopPlayReverse();
}

/* Windows posts these to the main window; here they wait for the frame to end. */
void menuPostRunCommand(int command)
{
    toolHostDefer([command]() {
        switch (command) {
        case MENU_RUN_TOGGLE_PAUSE: actionEmuTogglePause(); break;
        case MENU_RUN_STOP:         actionEmuStop();        break;
        case MENU_RUN_RESET_HARD:   actionEmuResetHard();   break;
        case MENU_RUN_RESET_SOFT:   actionEmuResetSoft();   break;
        case MENU_RUN_RESET_CLEAN:  actionEmuResetClean();  break;
        }
    });
}

void menuShowResetChoices(int x, int y)
{
    static ToolMenuItem items[3];
    items[0] = { langMenuRunHardReset(),  []() { menuPostRunCommand(MENU_RUN_RESET_HARD); } };
    items[1] = { langMenuRunSoftReset(),  []() { menuPostRunCommand(MENU_RUN_RESET_SOFT); } };
    items[2] = { langMenuRunCleanReset(), []() { menuPostRunCommand(MENU_RUN_RESET_CLEAN); } };
    toolHostPopupMenu((float)x, (float)y, items, 3);
}

/* Only Run/Pause has a shortcut here: frame steps have none yet. */
const Shortcuts* shortcutsLive()
{
    static const Shortcuts live = { { SC_RUN_PAUSE }, { -1 }, { -1 }, { -1 }, { -1 } };
    return &live;
}

const char* shortcutsSetToString(const ShotcutHotkeySet* set)
{
    return set->id < 0 ? "" : platformShortcutText((ShortcutId)set->id);
}

void AnyToUtf8(const char* in, char* out, size_t size)
{
    snprintf(out, size, "%s", in ? in : "");
}

HWND getMainHwnd()
{
    static int main;
    return &main;
}

int IsWindowEnabled(HWND)
{
    return !toolHostMainBlocked();
}
