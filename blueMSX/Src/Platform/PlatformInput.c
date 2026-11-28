/*****************************************************************************
** blueMSX+ - Platform layer: keyboard, mouse and joysticks
**
** Frontends report keys as USB HID usage codes (SDL_Scancode numbering) with
** platformKeyEvent; the state is applied to the emulated keyboard when the
** emulation thread polls (archPollInput). The default mapping is the one of
** the classic blueMSX SDL port.
**
** Copyright (C) 2003-2006 Daniel Vik (keyboard tables)
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#include "Platform.h"
#include "PlatformInternal.h"
#include "PlatformShortcuts.h"
#include "ArchInput.h"
#include "InputEvent.h"
#include "MsxTypes.h"
#include "Language.h"

#include <SDL3/SDL_scancode.h>
#include <SDL3/SDL_mutex.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_events.h>
#include <stdio.h>
#include <string.h>

#define KBD_TABLE_LEN PLATFORM_KEY_CODES

static volatile unsigned char keyDown[KBD_TABLE_LEN];   /* written by the UI thread */
/* Taken by the editor when pressed: ignored until let go. */
static volatile unsigned char swallowed[KBD_TABLE_LEN];
static unsigned char ecHeld[EC_KEYCOUNT];
static volatile int hasFocus = 1;
static int kbdModifiers;

static void padInit(void);

static int modifiersFrom(const volatile unsigned char* down)
{
    return (down[SDL_SCANCODE_LSHIFT] ? 1 << 0 : 0) | (down[SDL_SCANCODE_RSHIFT] ? 1 << 1 : 0) |
           (down[SDL_SCANCODE_LCTRL]  ? 1 << 2 : 0) | (down[SDL_SCANCODE_RCTRL]  ? 1 << 3 : 0) |
           (down[SDL_SCANCODE_LALT]   ? 1 << 4 : 0) | (down[SDL_SCANCODE_RALT]   ? 1 << 5 : 0) |
           (down[SDL_SCANCODE_LGUI]   ? 1 << 6 : 0) | (down[SDL_SCANCODE_RGUI]   ? 1 << 7 : 0);
}

void platformInputInit(void)
{
    memset((void*)keyDown, 0, sizeof(keyDown));
    memset((void*)swallowed, 0, sizeof(swallowed));
    memset(ecHeld, 0, sizeof(ecHeld));
    platformKeymapInit();
    inputEventReset();
    kbdModifiers = 0;
    padInit();
}

void platformKeyEvent(int scancode, int pressed)
{
    if (scancode <= 0 || scancode >= PLATFORM_PAD_BASE) {
        return;
    }
    if (!pressed && swallowed[scancode]) {
        swallowed[scancode] = 0;
        keyDown[scancode] = 0;
        platformShortcutKey(scancode, 0);
        return;
    }
    /* The editor binds the key instead. */
    if (pressed && !keyDown[scancode] && platformKeymapCapture(scancode)) {
        swallowed[scancode] = 1;
        return;
    }
    /* A shortcut key does not reach the MSX. Modifiers always do, and are
    ** tracked by the shortcut module too. */
    if (platformShortcutKey(scancode, pressed) && !keyDown[scancode]) {
        return;
    }
    keyDown[scancode] = pressed ? 1 : 0;
}

void platformKeyboardFocus(int focused)
{
    hasFocus = focused;
    if (!focused) {
        memset((void*)keyDown, 0, sizeof(keyDown));
        platformShortcutsReleaseAll();
    }
}

/* Emulation thread. */
void archPollInput(void)
{
    static unsigned char down[KBD_TABLE_LEN];
    unsigned char held[EC_KEYCOUNT];
    int i;

    kbdModifiers = modifiersFrom(keyDown);
    for (i = 0; i < KBD_TABLE_LEN; i++) {
        down[i] = hasFocus && keyDown[i] && !swallowed[i];
    }
    platformKeymapLock();
    platformKeymapResolve(down, held);
    platformKeymapUnlock();
    /* Only what changed, so keys pressed from elsewhere (the theme) stay. */
    for (i = 1; i < EC_KEYCOUNT; i++) {
        if (held[i] == ecHeld[i]) continue;
        ecHeld[i] = held[i];
        if (held[i]) inputEventSet(i);
        else         inputEventUnset(i);
    }
}

int archPollEvent(void) { return 0; }

/* The Input Editor theme's hooks. */
void  archKeyboardSetSelectedKey(int keyCode) { platformKeymapSelect(keyCode); }
char* archGetSelectedKey(void)
{
    const char* name = platformKeymapSelected() ? inputEventCodeToString(platformKeymapSelected()) : NULL;
    return (char*)(name ? name : "");
}
char* archGetMappedKey(void)
{
    static char buf[256];
    if (platformKeymapSelected() == 0) return "";
    if (platformKeymapDescribe(platformKeymapSelected(), buf, sizeof(buf)) == 0) return langKeyboardMappedHint();
    return buf;
}
int   archKeyboardIsKeyConfigured(int msxKeyCode) { return platformKeymapIsBound(msxKeyCode) > 0; }
int   archKeyboardIsKeySelected(int msxKeyCode) { return msxKeyCode != 0 && platformKeymapSelected() == msxKeyCode; }
char* archKeyconfigSelectedKeyTitle(void) { return langKeyconfigSelectedKey(); }
char* archKeyconfigMappedToTitle(void) { return langKeyconfigMappedTo(); }
char* archKeyconfigMappingSchemeTitle(void) { return langKeyconfigMappingScheme(); }

int platformKeymapPressed(int ec)
{
    return ec > 0 && ec < EC_KEYCOUNT && inputEventGetState(ec);
}

/* ---- Gamepads ---------------------------------------------------------------
** The first two gamepads drive MSX joysticks 1 and 2: d-pad or left stick for
** the directions, A/X for trigger 1 and B/Y for trigger 2. They press the
** joystick pseudo keys, so the keyboard tables can remap them like any key. */

#define PAD_MAX        2
#define STICK_DEADZONE 12000

static struct {
    SDL_JoystickID id;
    SDL_Gamepad*   pad;
    char           name[128];
} pads[PAD_MAX];

static void padRefresh(int n)
{
    /* XInput's order: A B X Y LB RB Back Start LS RS LT RT, then the directions. */
    static const SDL_GamepadButton buttons[10] = {
        SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_EAST, SDL_GAMEPAD_BUTTON_WEST,
        SDL_GAMEPAD_BUTTON_NORTH, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER,
        SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, SDL_GAMEPAD_BUTTON_BACK, SDL_GAMEPAD_BUTTON_START,
        SDL_GAMEPAD_BUTTON_LEFT_STICK, SDL_GAMEPAD_BUTTON_RIGHT_STICK
    };
    SDL_Gamepad* g = pads[n].pad;
    unsigned char now[PLATFORM_PAD_CONTROLS];
    int ax = 0, ay = 0;
    int i;

    memset(now, 0, sizeof(now));
    if (g != NULL) {
        ax = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTX);
        ay = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTY);
        for (i = 0; i < 10; i++) now[i] = SDL_GetGamepadButton(g, buttons[i]) ? 1 : 0;
        now[10] = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFT_TRIGGER)  > STICK_DEADZONE;
        now[11] = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > STICK_DEADZONE;
        now[12] = SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_DPAD_UP)    || ay < -STICK_DEADZONE;
        now[13] = SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_DPAD_DOWN)  || ay >  STICK_DEADZONE;
        now[14] = SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_DPAD_LEFT)  || ax < -STICK_DEADZONE;
        now[15] = SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_DPAD_RIGHT) || ax >  STICK_DEADZONE;
    }
    for (i = 0; i < PLATFORM_PAD_CONTROLS; i++) {
        int code = PLATFORM_PAD_CODE(n, i);
        if (now[i] && !keyDown[code] && platformKeymapCapture(code)) swallowed[code] = 1;
        if (!now[i]) swallowed[code] = 0;
        keyDown[code] = now[i];
    }
}

static int padIndex(SDL_JoystickID id)
{
    int n;
    for (n = 0; n < PAD_MAX; n++) {
        if (pads[n].pad != NULL && pads[n].id == id) return n;
    }
    return -1;
}

static void padOpen(SDL_JoystickID id)
{
    int n;
    if (padIndex(id) >= 0) return;
    for (n = 0; n < PAD_MAX; n++) {
        if (pads[n].pad == NULL) {
            const char* name;
            pads[n].pad = SDL_OpenGamepad(id);
            if (pads[n].pad == NULL) return;
            pads[n].id = id;
            name = SDL_GetGamepadName(pads[n].pad);
            snprintf(pads[n].name, sizeof(pads[n].name), "%s", name ? name : "Gamepad");
            padRefresh(n);
            return;
        }
    }
}

static void padClose(SDL_JoystickID id)
{
    int n = padIndex(id);
    if (n < 0) return;
    SDL_CloseGamepad(pads[n].pad);
    pads[n].pad = NULL;
    pads[n].name[0] = 0;
    padRefresh(n);
}

void platformHandleSdlEvent(const SDL_Event* ev)
{
    int n;
    switch (ev->type) {
    case SDL_EVENT_GAMEPAD_ADDED:
        padOpen(ev->gdevice.which);
        break;
    case SDL_EVENT_GAMEPAD_REMOVED:
        padClose(ev->gdevice.which);
        break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
        if ((n = padIndex(ev->gbutton.which)) >= 0) padRefresh(n);
        break;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        if ((n = padIndex(ev->gaxis.which)) >= 0) padRefresh(n);
        break;
    default:
        break;
    }
}

static void padInit(void)
{
    SDL_JoystickID* ids;
    int count = 0;
    int i;

    memset(pads, 0, sizeof(pads));
    if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD)) return;
    ids = SDL_GetGamepads(&count);
    for (i = 0; ids != NULL && i < count; i++) padOpen(ids[i]);
    SDL_free(ids);
}

void platformInputShutdown(void)
{
    int n;
    for (n = 0; n < PAD_MAX; n++) {
        if (pads[n].pad != NULL) SDL_CloseGamepad(pads[n].pad);
        pads[n].pad = NULL;
    }
    SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
}

void  archUpdateJoystick(void) {}
UInt8 archJoystickGetState(int joystickNo) { return 0; }   /* joysticks go through keys */

int archJoystickGetCount(void)
{
    int n, count = 0;
    for (n = 0; n < PAD_MAX; n++) if (pads[n].pad != NULL) count++;
    return count;
}

char* archJoystickGetName(int index)
{
    int n;
    for (n = 0; n < PAD_MAX; n++) {
        if (pads[n].pad != NULL && index-- == 0) return pads[n].name;
    }
    return "";
}

/* ---- Mouse ---------------------------------------------------------------- */

static struct {
    SDL_Mutex* lock;
    AmEnableMode mode;
    int dx, dy;           /* accumulated relative motion */
    float x, y;           /* absolute, 0..1 */
    int buttons;
    int forceLock;
} mouse;

void platformMouseMotion(int dx, int dy, float x, float y)
{
    if (mouse.lock) SDL_LockMutex(mouse.lock);
    mouse.dx += dx;
    mouse.dy += dy;
    mouse.x = x;
    mouse.y = y;
    if (mouse.lock) SDL_UnlockMutex(mouse.lock);
}

void platformMouseButton(int button, int pressed)
{
    int bit = button == 1 ? 1 : (button == 2 || button == 3) ? 2 : 0;
    if (pressed) mouse.buttons |= bit;
    else         mouse.buttons &= ~bit;
}

void archMouseEmuEnable(AmEnableMode mode)
{
    if (mouse.lock == NULL) mouse.lock = SDL_CreateMutex();
    mouse.mode = mode;
    mouse.dx = mouse.dy = 0;
    platformFrontendMouseCapture(mode == AM_ENABLE_MOUSE || mouse.forceLock);
}

void archMouseSetForceLock(int lock)
{
    mouse.forceLock = lock;
    platformFrontendMouseCapture(mouse.mode == AM_ENABLE_MOUSE || lock);
}

void archMouseGetState(int* dx, int* dy)
{
    if (mouse.lock) SDL_LockMutex(mouse.lock);
    if (mouse.mode == AM_ENABLE_LASER) {
        *dx = (int)(mouse.x * 0x10000);
        *dy = (int)(mouse.y * 0x10000);
    }
    else {
        *dx = mouse.dx;
        *dy = mouse.dy;
        mouse.dx = mouse.dy = 0;
    }
    if (mouse.lock) SDL_UnlockMutex(mouse.lock);
}

int archMouseGetButtonState(int checkAlways)
{
    return mouse.mode != AM_DISABLE || checkAlways ? mouse.buttons : 0;
}
