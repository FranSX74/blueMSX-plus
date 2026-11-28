/*****************************************************************************
** blueMSX+ native port - what the Control Deck takes from the Windows
** frontend (Win32Common.h, Win32Menu.h, Win32ShortcutsConfig.h, Utf8Conv.h),
** under the same names, so ControlDeck.cpp builds as it is.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#ifndef DECK_PLATFORM_H
#define DECK_PLATFORM_H

#include <stddef.h>

extern "C" {
#include "ArchMenu.h"
#include "Actions.h"
#include "Emulator.h"
}

/* Inside ControlDeck.cpp's extern "C" block: C++ names, as DeckPlatform.cpp defines them. */
extern "C++" {

/* Held actions: max speed and reverse play while a button (or key) holds them. */
typedef enum {
    HELD_ACTION_MAX_SPEED,
    HELD_ACTION_REVERSE
} HeldAction;

void heldActionPress(HeldAction action, unsigned bits);
void heldActionRelease(HeldAction action, unsigned bits);

/* The Run menu's commands. */
enum {
    MENU_RUN_TOGGLE_PAUSE,
    MENU_RUN_STOP,
    MENU_RUN_RESET_HARD,
    MENU_RUN_RESET_SOFT,
    MENU_RUN_RESET_CLEAN
};
void menuPostRunCommand(int command);
/* Hard, soft and clean reset in a menu at x, y of the window being drawn. */
void menuShowResetChoices(int x, int y);

/* The keys of a shortcut, by the Windows field names the deck asks for. */
struct ShotcutHotkeySet { int id; };
struct Shortcuts {
    ShotcutHotkeySet emulationRunPause;
    ShotcutHotkeySet emuBackFrame;
    ShotcutHotkeySet emuFrameAdvance;
    ShotcutHotkeySet emuBackToChange;
    ShotcutHotkeySet emuAdvanceToChange;
};
const Shortcuts* shortcutsLive();
const char* shortcutsSetToString(const ShotcutHotkeySet* set);
void AnyToUtf8(const char* in, char* out, size_t size);

/* The main window, enabled unless a modal dialog of the frontend is open. */
typedef void* HWND;
typedef long LONG;
typedef struct { LONG x, y; } POINT;
HWND getMainHwnd();
int  IsWindowEnabled(HWND window);
/* Menus here take the drawing window's coordinates: nothing to convert. */
inline void ClientToScreen(HWND, POINT*) {}

}

#endif
