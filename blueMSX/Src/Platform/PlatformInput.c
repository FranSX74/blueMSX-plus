/*****************************************************************************
** blueMSX+ - Platform layer: keyboard, mouse and joysticks
**
** Frontends report keys as USB HID usage codes (SDL_Scancode numbering) with
** platformKeyEvent; the state is applied to the emulated keyboard when the
** emulation thread polls (archPollInput). The default mapping is the one of
** the classic blueMSX SDL port.
**
** With keyboard.characterMapping on (the default), a key that gives a
** character on the host types that character on the MSX, with the keys the
** MSX in use has for it (PlatformCharMap.c), as openMSX does. The other keys
** keep the mapping above. The keys then go through a queue, so that the MSX
** sees each press and release in the order typed, however fast.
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
#include "Board.h"
#include "Properties.h"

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

/* ---- Character mapping: the queue -------------------------------------------
** Filled by the UI thread, emptied by the emulation thread. A key with no
** scancode (0) is text without a key, as an input method gives it. */
#define QUEUE_LEN  256
#define ACTIVE_MAX 8

typedef struct {
    short        scancode;
    char         down;
    unsigned int code;          /* the character the press gave; 0 for none */
} QueuedKey;

static QueuedKey      queue[QUEUE_LEN];
static int            queueHead;
static int            queueCount;
static SDL_Mutex*     queueLock;
static volatile int   charReset = 1;

/* The emulation thread's side. */
typedef struct {
    int          scancode;
    unsigned int code;
    int          ec;
    int          mods;
} HeldChar;

static unsigned char  posDown[KBD_TABLE_LEN];  /* keys that go by the mapping */
static HeldChar       heldChars[ACTIVE_MAX];
static int            heldCharCount;
static UInt32         nextKeyTime;
static int            charModeWas = -1;

static int characterMappingOn(void)
{
    Properties* p = propGetGlobalProperties();
    return p != NULL && p->keyboard.characterMapping;
}

static void queuePush(int scancode, int down, unsigned int code)
{
    if (queueLock == NULL) return;
    SDL_LockMutex(queueLock);
    if (queueCount < QUEUE_LEN) {
        QueuedKey* k = &queue[(queueHead + queueCount) % QUEUE_LEN];
        k->scancode = (short)scancode;
        k->down     = (char)down;
        k->code     = code;
        queueCount++;
    }
    SDL_UnlockMutex(queueLock);
}

static int queuePop(QueuedKey* out)
{
    int got = 0;
    if (queueLock == NULL) return 0;
    SDL_LockMutex(queueLock);
    if (queueCount > 0) {
        *out = queue[queueHead];
        queueHead = (queueHead + 1) % QUEUE_LEN;
        queueCount--;
        got = 1;
    }
    SDL_UnlockMutex(queueLock);
    return got;
}

static void queueClear(void)
{
    if (queueLock == NULL) return;
    SDL_LockMutex(queueLock);
    queueHead = queueCount = 0;
    SDL_UnlockMutex(queueLock);
}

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
    if (queueLock == NULL) queueLock = SDL_CreateMutex();
    platformKeymapInit();
    inputEventReset();
    kbdModifiers = 0;
    padInit();
}

void platformKeyEvent(int scancode, int pressed)
{
    platformKeyEventText(scancode, pressed, 0);
}

void platformKeyEventText(int scancode, int pressed, unsigned int code)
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
    if (characterMappingOn() && (pressed != 0) != (keyDown[scancode] != 0)) {
        queuePush(scancode, pressed, pressed ? code : 0);
    }
    keyDown[scancode] = pressed ? 1 : 0;
}

void platformKeyText(unsigned int code)
{
    if (!hasFocus || code < 0x20 || !characterMappingOn()) {
        return;
    }
    queuePush(0, 1, code);
    queuePush(0, 0, code);
}

void platformKeyboardFocus(int focused)
{
    hasFocus = focused;
    if (!focused) {
        memset((void*)keyDown, 0, sizeof(keyDown));
        platformShortcutsReleaseAll();
        queueClear();
        charReset = 1;
    }
}

/* ---- SDL frontends ----------------------------------------------------------
** SDL gives a key and the text it typed as two events, the text right after
** the key (a composed character comes after the last key of it). */

static void textCodes(const char* text, unsigned int* first)
{
    size_t len = SDL_strlen(text);
    Uint32 code;
    while (len > 0 && (code = SDL_StepUTF8(&text, &len)) != 0) {
        if (first != NULL && *first == 0) *first = code;
        else                              platformKeyText(code);
    }
}

void platformSdlKeyEvent(const SDL_Event* ev)
{
    SDL_Event next;
    unsigned int code = 0;
    int withText = SDL_PeepEvents(&next, 1, SDL_PEEKEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST) == 1 &&
                   next.type == SDL_EVENT_TEXT_INPUT;

    if (ev->type != SDL_EVENT_KEY_DOWN && ev->type != SDL_EVENT_KEY_UP) return;
    if (withText && ev->key.down) {
        SDL_PeepEvents(&next, 1, SDL_GETEVENT, SDL_EVENT_TEXT_INPUT, SDL_EVENT_TEXT_INPUT);
        /* The MSX repeats keys itself. */
        if (!ev->key.repeat && next.text.text != NULL) textCodes(next.text.text, &code);
    }
    if (!ev->key.repeat) platformKeyEventText(ev->key.scancode, ev->key.down, code);
}

void platformSdlTextEvent(const SDL_Event* ev)
{
    if (ev->type == SDL_EVENT_TEXT_INPUT && ev->text.text != NULL) textCodes(ev->text.text, NULL);
}

/* ---- Character mapping: the emulation thread ------------------------------ */

/* Keys that give a character on any host layout (not the space bar, the
** keypad, Return or Tab, which go by the mapping). */
static int isCharacterKey(int scancode)
{
    return (scancode >= SDL_SCANCODE_A && scancode <= SDL_SCANCODE_0) ||
           (scancode >= SDL_SCANCODE_MINUS && scancode <= SDL_SCANCODE_SLASH) ||
           scancode == SDL_SCANCODE_NONUSBACKSLASH;
}

static void releaseChar(int i)
{
    memmove(&heldChars[i], &heldChars[i + 1], (size_t)(heldCharCount - i - 1) * sizeof(HeldChar));
    heldCharCount--;
}

static void applyQueued(const QueuedKey* k)
{
    int i;

    if (!k->down) {
        /* The character this key typed, or the oldest one typed without a key. */
        for (i = 0; i < heldCharCount; i++) {
            if (heldChars[i].scancode == k->scancode) {
                releaseChar(i);
                break;
            }
        }
        if (k->scancode > 0) posDown[k->scancode] = 0;
        return;
    }
    if (k->code != 0) {
        int ec, mods;
        if (platformCharMapFind(k->code, &ec, &mods)) {
            if (heldCharCount == ACTIVE_MAX) releaseChar(0);
            heldChars[heldCharCount].scancode = k->scancode;
            heldChars[heldCharCount].code     = k->code;
            heldChars[heldCharCount].ec       = ec;
            heldChars[heldCharCount].mods     = mods;
            heldCharCount++;
        }
        /* A character this MSX cannot type gives nothing. */
        return;
    }
    if (k->scancode <= 0) return;
    /* A character key that gave no character: with Ctrl, Alt or the logo
    ** key it goes by the mapping (Ctrl+C); alone it is a dead key or half of
    ** an AltGr combination, and gives nothing. */
    if (isCharacterKey(k->scancode) &&
        !posDown[SDL_SCANCODE_LCTRL] && !posDown[SDL_SCANCODE_RCTRL] &&
        !posDown[SDL_SCANCODE_LALT] && !posDown[SDL_SCANCODE_LGUI] && !posDown[SDL_SCANCODE_RGUI]) {
        return;
    }
    posDown[k->scancode] = 1;
}

/* One queued key at a time, and each state long enough for the MSX to see
** it: the BIOS reads the whole keyboard only every third interrupt (60 ms on
** a 50 Hz machine). A press lasts 1/10 s at least, a release 1/20 s, also when
** the host let go sooner. Emulated time, so a pause holds the keys back. */
static void processQueue(void)
{
    UInt32 now = boardSystemTime();
    QueuedKey k;

    if ((Int32)(now - nextKeyTime) < 0 || !queuePop(&k)) {
        return;
    }
    applyQueued(&k);
    nextKeyTime = now + (k.down ? boardFrequency() / 10 : boardFrequency() / 20);
}

/* The keys and modifiers the characters held need, over those the mapping
** gives. Shift is what the character needs, except for letters, which keep
** the host's Shift so that CAPS on both sides agree. AltGr (the right Alt)
** made the host character, so the CODE it maps to is not pressed. */
static void overlayChars(unsigned char* held)
{
    const HeldChar* last;
    int i, letter, shift;

    if (heldCharCount == 0) return;
    for (i = 0; i < heldCharCount; i++) held[heldChars[i].ec] = 1;
    last = &heldChars[heldCharCount - 1];
    letter = (last->code >= 'A' && last->code <= 'Z') || (last->code >= 'a' && last->code <= 'z');
    shift = letter ? (held[EC_LSHIFT] || held[EC_RSHIFT]) : (last->mods & CHARMAP_SHIFT) != 0;
    held[EC_LSHIFT] = (unsigned char)shift;
    held[EC_RSHIFT] = 0;
    held[EC_CTRL]   = (last->mods & CHARMAP_CTRL) != 0;
    held[EC_GRAPH]  = held[EC_GRAPH] || (last->mods & CHARMAP_GRAPH) != 0;
    held[EC_CODE]   = (held[EC_CODE] && !posDown[SDL_SCANCODE_RALT]) || (last->mods & CHARMAP_CODE) != 0;
}

static void resetChars(void)
{
    memset(posDown, 0, sizeof(posDown));
    heldCharCount = 0;
    nextKeyTime = boardSystemTime();
}

/* Emulation thread. */
void archPollInput(void)
{
    static unsigned char down[KBD_TABLE_LEN];
    unsigned char held[EC_KEYCOUNT];
    int charMode;
    int i;

    if (platformCharMapDetect()) charReset = 1;
    charMode = characterMappingOn() && platformCharMapLayout()[0] != 0;
    if (charMode != charModeWas || charReset) {
        charModeWas = charMode;
        charReset = 0;
        queueClear();
        resetChars();
        /* Keys held across the change go by the mapping until let go. */
        if (charMode) {
            for (i = 0; i < PLATFORM_PAD_BASE; i++) posDown[i] = keyDown[i] && !isCharacterKey(i);
        }
    }
    if (charMode) processQueue();
    else          queueClear();

    kbdModifiers = modifiersFrom(keyDown);
    for (i = 0; i < KBD_TABLE_LEN; i++) {
        int on = charMode && i < PLATFORM_PAD_BASE ? posDown[i] : keyDown[i];
        down[i] = hasFocus && on && !swallowed[i];
    }
    platformKeymapLock();
    platformKeymapResolve(down, held);
    platformKeymapUnlock();
    if (charMode && hasFocus) overlayChars(held);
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
