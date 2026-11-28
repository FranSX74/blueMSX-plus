/*****************************************************************************
** blueMSX+ - Platform layer: which host keys and pad controls press which
** MSX keys, and the profiles that keep them (Tools > Controls/Keyboard editor)
**
** The profiles are the Windows build's "Keyboard Config/<name>.config": a
** section Keymapping-0 for the MSX keyboard and Keymapping-1/2 for the
** joystick ports, one entry per MSX key with up to three host controls. Keys
** are written with their DirectInput names and pads as "XInput <n> : <button>",
** so a profile made on Windows works here and the other way round. A name
** with no counterpart here is kept and written back as it was.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#include "Platform.h"
#include "PlatformInternal.h"
#include "ArchGlob.h"
#include "IniFileParser.h"
#include "InputEvent.h"
#include "Properties.h"

#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_mutex.h>
#include <SDL3/SDL_scancode.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TABLES      3
#define PER_EC      3
#define GHOST_LEN   64
#define NAME_LEN    PLATFORM_KEYMAP_NAME_LEN

static const char DefaultName[] = "blueMSX";
static const char Unassigned[]  = "(none)";

typedef struct {
    short code[PER_EC];                 /* host controls, 0 = free */
    char  ghost[PER_EC][GHOST_LEN];     /* names nothing here answers to, kept for saving */
} Binding;

static Binding  map[TABLES][EC_KEYCOUNT];
static Binding  saved[TABLES][EC_KEYCOUNT];
static char     current[NAME_LEN];
static char     directory[PLATFORM_PATH_MAX - 80];   /* room for the name */
static SDL_Mutex* lock;
static volatile int selectedEc;
static volatile int editing;

/* ---- Names -------------------------------------------------------------- */

static const struct { const char* dik; int code; } dikNames[] = {
    { "0", SDL_SCANCODE_0 }, { "1", SDL_SCANCODE_1 }, { "2", SDL_SCANCODE_2 },
    { "3", SDL_SCANCODE_3 }, { "4", SDL_SCANCODE_4 }, { "5", SDL_SCANCODE_5 },
    { "6", SDL_SCANCODE_6 }, { "7", SDL_SCANCODE_7 }, { "8", SDL_SCANCODE_8 },
    { "9", SDL_SCANCODE_9 },
    { "A", SDL_SCANCODE_A }, { "B", SDL_SCANCODE_B }, { "C", SDL_SCANCODE_C },
    { "D", SDL_SCANCODE_D }, { "E", SDL_SCANCODE_E }, { "F", SDL_SCANCODE_F },
    { "G", SDL_SCANCODE_G }, { "H", SDL_SCANCODE_H }, { "I", SDL_SCANCODE_I },
    { "J", SDL_SCANCODE_J }, { "K", SDL_SCANCODE_K }, { "L", SDL_SCANCODE_L },
    { "M", SDL_SCANCODE_M }, { "N", SDL_SCANCODE_N }, { "O", SDL_SCANCODE_O },
    { "P", SDL_SCANCODE_P }, { "Q", SDL_SCANCODE_Q }, { "R", SDL_SCANCODE_R },
    { "S", SDL_SCANCODE_S }, { "T", SDL_SCANCODE_T }, { "U", SDL_SCANCODE_U },
    { "V", SDL_SCANCODE_V }, { "W", SDL_SCANCODE_W }, { "X", SDL_SCANCODE_X },
    { "Y", SDL_SCANCODE_Y }, { "Z", SDL_SCANCODE_Z },
    { "F1", SDL_SCANCODE_F1 }, { "F2", SDL_SCANCODE_F2 }, { "F3", SDL_SCANCODE_F3 },
    { "F4", SDL_SCANCODE_F4 }, { "F5", SDL_SCANCODE_F5 }, { "F6", SDL_SCANCODE_F6 },
    { "F7", SDL_SCANCODE_F7 }, { "F8", SDL_SCANCODE_F8 }, { "F9", SDL_SCANCODE_F9 },
    { "F10", SDL_SCANCODE_F10 }, { "F11", SDL_SCANCODE_F11 }, { "F12", SDL_SCANCODE_F12 },
    { "F13", SDL_SCANCODE_F13 }, { "F14", SDL_SCANCODE_F14 }, { "F15", SDL_SCANCODE_F15 },
    { "ESCAPE", SDL_SCANCODE_ESCAPE },     { "MINUS", SDL_SCANCODE_MINUS },
    { "EQUALS", SDL_SCANCODE_EQUALS },     { "BACK", SDL_SCANCODE_BACKSPACE },
    { "TAB", SDL_SCANCODE_TAB },           { "LBRACKET", SDL_SCANCODE_LEFTBRACKET },
    { "RBRACKET", SDL_SCANCODE_RIGHTBRACKET }, { "RETURN", SDL_SCANCODE_RETURN },
    { "LCONTROL", SDL_SCANCODE_LCTRL },    { "RCONTROL", SDL_SCANCODE_RCTRL },
    { "SEMICOLON", SDL_SCANCODE_SEMICOLON }, { "APOSTROPHE", SDL_SCANCODE_APOSTROPHE },
    { "GRAVE", SDL_SCANCODE_GRAVE },       { "LSHIFT", SDL_SCANCODE_LSHIFT },
    { "RSHIFT", SDL_SCANCODE_RSHIFT },     { "BACKSLASH", SDL_SCANCODE_BACKSLASH },
    { "COMMA", SDL_SCANCODE_COMMA },       { "PERIOD", SDL_SCANCODE_PERIOD },
    { "SLASH", SDL_SCANCODE_SLASH },       { "SPACE", SDL_SCANCODE_SPACE },
    { "LMENU", SDL_SCANCODE_LALT },        { "RMENU", SDL_SCANCODE_RALT },
    { "LWIN", SDL_SCANCODE_LGUI },         { "RWIN", SDL_SCANCODE_RGUI },
    { "APPS", SDL_SCANCODE_APPLICATION },  { "CAPITAL", SDL_SCANCODE_CAPSLOCK },
    { "NUMLOCK", SDL_SCANCODE_NUMLOCKCLEAR }, { "SCROLL", SDL_SCANCODE_SCROLLLOCK },
    { "SYSRQ", SDL_SCANCODE_PRINTSCREEN }, { "PAUSE", SDL_SCANCODE_PAUSE },
    { "INSERT", SDL_SCANCODE_INSERT },     { "DELETE", SDL_SCANCODE_DELETE },
    { "HOME", SDL_SCANCODE_HOME },         { "END", SDL_SCANCODE_END },
    { "PRIOR", SDL_SCANCODE_PAGEUP },      { "NEXT", SDL_SCANCODE_PAGEDOWN },
    { "UP", SDL_SCANCODE_UP },             { "DOWN", SDL_SCANCODE_DOWN },
    { "LEFT", SDL_SCANCODE_LEFT },         { "RIGHT", SDL_SCANCODE_RIGHT },
    { "NUMPAD0", SDL_SCANCODE_KP_0 }, { "NUMPAD1", SDL_SCANCODE_KP_1 },
    { "NUMPAD2", SDL_SCANCODE_KP_2 }, { "NUMPAD3", SDL_SCANCODE_KP_3 },
    { "NUMPAD4", SDL_SCANCODE_KP_4 }, { "NUMPAD5", SDL_SCANCODE_KP_5 },
    { "NUMPAD6", SDL_SCANCODE_KP_6 }, { "NUMPAD7", SDL_SCANCODE_KP_7 },
    { "NUMPAD8", SDL_SCANCODE_KP_8 }, { "NUMPAD9", SDL_SCANCODE_KP_9 },
    { "MULTIPLY", SDL_SCANCODE_KP_MULTIPLY }, { "ADD", SDL_SCANCODE_KP_PLUS },
    { "SUBTRACT", SDL_SCANCODE_KP_MINUS },    { "DIVIDE", SDL_SCANCODE_KP_DIVIDE },
    { "DECIMAL", SDL_SCANCODE_KP_PERIOD },    { "NUMPADENTER", SDL_SCANCODE_KP_ENTER },
    { "NUMPADEQUALS", SDL_SCANCODE_KP_EQUALS }, { "NUMPADCOMMA", SDL_SCANCODE_KP_COMMA },
    { "OEM_102", SDL_SCANCODE_NONUSBACKSLASH },
    { "ABNT_C1", SDL_SCANCODE_INTERNATIONAL1 }, { "KANA", SDL_SCANCODE_INTERNATIONAL2 },
    { "YEN", SDL_SCANCODE_INTERNATIONAL3 },     { "CONVERT", SDL_SCANCODE_INTERNATIONAL4 },
    { "NOCONVERT", SDL_SCANCODE_INTERNATIONAL5 },
    { "MUTE", SDL_SCANCODE_MUTE }, { "VOLUMEUP", SDL_SCANCODE_VOLUMEUP },
    { "VOLUMEDOWN", SDL_SCANCODE_VOLUMEDOWN },
    { "SLEEP", SDL_SCANCODE_SLEEP }, { "POWER", SDL_SCANCODE_POWER },
    { "PLAYPAUSE", SDL_SCANCODE_MEDIA_PLAY_PAUSE }, { "MEDIASTOP", SDL_SCANCODE_MEDIA_STOP },
    { "NEXTTRACK", SDL_SCANCODE_MEDIA_NEXT_TRACK }, { "PREVTRACK", SDL_SCANCODE_MEDIA_PREVIOUS_TRACK },
    { "WEBSEARCH", SDL_SCANCODE_AC_SEARCH }, { "WEBHOME", SDL_SCANCODE_AC_HOME },
    { "WEBBACK", SDL_SCANCODE_AC_BACK },     { "WEBFORWARD", SDL_SCANCODE_AC_FORWARD },
    { "WEBSTOP", SDL_SCANCODE_AC_STOP },     { "WEBREFRESH", SDL_SCANCODE_AC_REFRESH },
    { "WEBFAVORITES", SDL_SCANCODE_AC_BOOKMARKS },
    { "NONUSHASH", SDL_SCANCODE_NONUSHASH },    /* no DIK of its own: the ISO key by Return */
};

/* XInput's twelve buttons as the Windows build names them, then the directions. */
static const char* padControlNames[PLATFORM_PAD_CONTROLS] = {
    "A", "B", "X", "Y", "LB", "RB", "Back", "Start", "LS", "RS", "LT", "RT",
    "up", "down", "left", "right"
};

static int codeForName(const char* name)
{
    size_t i;
    int pad;
    char control[16];

    for (i = 0; i < sizeof(dikNames) / sizeof(dikNames[0]); i++) {
        if (0 == strcmp(dikNames[i].dik, name)) return dikNames[i].code;
    }
    if (sscanf(name, "XInput %d : %15s", &pad, control) == 2 && pad >= 1 && pad <= PLATFORM_PADS) {
        for (i = 0; i < PLATFORM_PAD_CONTROLS; i++) {
            if (0 == strcmp(padControlNames[i], control)) {
                return PLATFORM_PAD_CODE(pad - 1, (int)i);
            }
        }
    }
    if (0 == strncmp(name, "SDL ", 4)) {
        int code = atoi(name + 4);
        if (code > 0 && code < PLATFORM_PAD_BASE) return code;
    }
    return 0;
}

/* How the profile writes a host control. */
static const char* fileName(int code, char* buf, int len)
{
    size_t i;
    if (code >= PLATFORM_PAD_BASE) {
        int n = code - PLATFORM_PAD_BASE;
        snprintf(buf, len, "XInput %d : %s", n / PLATFORM_PAD_CONTROLS + 1,
                 padControlNames[n % PLATFORM_PAD_CONTROLS]);
        return buf;
    }
    for (i = 0; i < sizeof(dikNames) / sizeof(dikNames[0]); i++) {
        if (dikNames[i].code == code) return dikNames[i].dik;
    }
    snprintf(buf, len, "SDL %d", code);
    return buf;
}

const char* platformKeymapHostName(int code, char* buf, int len)
{
    if (code >= PLATFORM_PAD_BASE) {
        int n = code - PLATFORM_PAD_BASE;
        snprintf(buf, len, "Pad %d %s", n / PLATFORM_PAD_CONTROLS + 1,
                 padControlNames[n % PLATFORM_PAD_CONTROLS]);
    }
    else {
        const char* name = SDL_GetScancodeName((SDL_Scancode)code);
        if (name == NULL || name[0] == 0) snprintf(buf, len, "#%d", code);
        else snprintf(buf, len, "%s", name);
    }
    return buf;
}

/* ---- Defaults: the Windows build's -------------------------------------- */

static const struct { int table; const char* name; int ec; } defaults[] = {
    { 0, "0", EC_0 }, { 0, "1", EC_1 }, { 0, "2", EC_2 }, { 0, "3", EC_3 }, { 0, "4", EC_4 },
    { 0, "5", EC_5 }, { 0, "6", EC_6 }, { 0, "7", EC_7 }, { 0, "8", EC_8 }, { 0, "9", EC_9 },
    { 0, "MINUS", EC_NEG },        { 0, "EQUALS", EC_CIRCFLX },   { 0, "BACKSLASH", EC_BKSLASH },
    { 0, "LBRACKET", EC_AT },      { 0, "RBRACKET", EC_LBRACK },  { 0, "SEMICOLON", EC_SEMICOL },
    { 0, "APOSTROPHE", EC_COLON }, { 0, "GRAVE", EC_RBRACK },     { 0, "COMMA", EC_COMMA },
    { 0, "PERIOD", EC_PERIOD },    { 0, "SLASH", EC_DIV },        { 0, "RCONTROL", EC_UNDSCRE },
    { 0, "A", EC_A }, { 0, "B", EC_B }, { 0, "C", EC_C }, { 0, "D", EC_D }, { 0, "E", EC_E },
    { 0, "F", EC_F }, { 0, "G", EC_G }, { 0, "H", EC_H }, { 0, "I", EC_I }, { 0, "J", EC_J },
    { 0, "K", EC_K }, { 0, "L", EC_L }, { 0, "M", EC_M }, { 0, "N", EC_N }, { 0, "O", EC_O },
    { 0, "P", EC_P }, { 0, "Q", EC_Q }, { 0, "R", EC_R }, { 0, "S", EC_S }, { 0, "T", EC_T },
    { 0, "U", EC_U }, { 0, "V", EC_V }, { 0, "W", EC_W }, { 0, "X", EC_X }, { 0, "Y", EC_Y },
    { 0, "Z", EC_Z },
    { 0, "F1", EC_F1 }, { 0, "F2", EC_F2 }, { 0, "F3", EC_F3 }, { 0, "F4", EC_F4 },
    { 0, "F5", EC_F5 }, { 0, "ESCAPE", EC_ESC }, { 0, "TAB", EC_TAB }, { 0, "PRIOR", EC_STOP },
    { 0, "BACK", EC_BKSPACE }, { 0, "END", EC_SELECT }, { 0, "RETURN", EC_RETURN },
    { 0, "SPACE", EC_SPACE }, { 0, "HOME", EC_CLS }, { 0, "INSERT", EC_INS },
    { 0, "DELETE", EC_DEL }, { 0, "LEFT", EC_LEFT }, { 0, "UP", EC_UP },
    { 0, "RIGHT", EC_RIGHT }, { 0, "DOWN", EC_DOWN },
    { 0, "MULTIPLY", EC_NUMMUL }, { 0, "ADD", EC_NUMADD }, { 0, "DIVIDE", EC_NUMDIV },
    { 0, "SUBTRACT", EC_NUMSUB }, { 0, "DECIMAL", EC_NUMPER }, { 0, "NEXT", EC_NUMCOM },
    { 0, "NUMPAD0", EC_NUM0 }, { 0, "NUMPAD1", EC_NUM1 }, { 0, "NUMPAD2", EC_NUM2 },
    { 0, "NUMPAD3", EC_NUM3 }, { 0, "NUMPAD4", EC_NUM4 }, { 0, "NUMPAD5", EC_NUM5 },
    { 0, "NUMPAD6", EC_NUM6 }, { 0, "NUMPAD7", EC_NUM7 }, { 0, "NUMPAD8", EC_NUM8 },
    { 0, "NUMPAD9", EC_NUM9 },
    { 0, "LWIN", EC_TORIKE }, { 0, "RWIN", EC_JIKKOU }, { 0, "LSHIFT", EC_LSHIFT },
    { 0, "RSHIFT", EC_RSHIFT }, { 0, "LCONTROL", EC_CTRL }, { 0, "LMENU", EC_GRAPH },
    { 0, "RMENU", EC_CODE }, { 0, "CAPITAL", EC_CAPS }, { 0, "NUMPADENTER", EC_PAUSE },
    { 0, "SYSRQ", EC_PRINT },

    { 1, "XInput 1 : A", EC_JOY1_BUTTON1 },    { 1, "XInput 1 : B", EC_JOY1_BUTTON2 },
    { 1, "XInput 1 : X", EC_JOY1_BUTTON3 },    { 1, "XInput 1 : Y", EC_JOY1_BUTTON4 },
    { 1, "XInput 1 : Back", EC_JOY1_WHEELA },  { 1, "XInput 1 : Start", EC_JOY1_WHEELB },
    { 1, "XInput 1 : up", EC_JOY1_UP },        { 1, "XInput 1 : down", EC_JOY1_DOWN },
    { 1, "XInput 1 : left", EC_JOY1_LEFT },    { 1, "XInput 1 : right", EC_JOY1_RIGHT },
    { 1, "0", EC_COLECO1_0 }, { 1, "1", EC_COLECO1_1 }, { 1, "2", EC_COLECO1_2 },
    { 1, "3", EC_COLECO1_3 }, { 1, "4", EC_COLECO1_4 }, { 1, "5", EC_COLECO1_5 },
    { 1, "6", EC_COLECO1_6 }, { 1, "7", EC_COLECO1_7 }, { 1, "8", EC_COLECO1_8 },
    { 1, "9", EC_COLECO1_9 }, { 1, "MINUS", EC_COLECO1_STAR }, { 1, "EQUALS", EC_COLECO1_HASH },

    { 2, "XInput 2 : A", EC_JOY2_BUTTON1 },    { 2, "XInput 2 : B", EC_JOY2_BUTTON2 },
    { 2, "XInput 2 : X", EC_JOY2_BUTTON3 },    { 2, "XInput 2 : Y", EC_JOY2_BUTTON4 },
    { 2, "XInput 2 : Back", EC_JOY2_WHEELA },  { 2, "XInput 2 : Start", EC_JOY2_WHEELB },
    { 2, "XInput 2 : up", EC_JOY2_UP },        { 2, "XInput 2 : down", EC_JOY2_DOWN },
    { 2, "XInput 2 : left", EC_JOY2_LEFT },    { 2, "XInput 2 : right", EC_JOY2_RIGHT },
    { 2, "NUMPAD0", EC_COLECO2_0 }, { 2, "NUMPAD1", EC_COLECO2_1 }, { 2, "NUMPAD2", EC_COLECO2_2 },
    { 2, "NUMPAD3", EC_COLECO2_3 }, { 2, "NUMPAD4", EC_COLECO2_4 }, { 2, "NUMPAD5", EC_COLECO2_5 },
    { 2, "NUMPAD6", EC_COLECO2_6 }, { 2, "NUMPAD7", EC_COLECO2_7 }, { 2, "NUMPAD8", EC_COLECO2_8 },
    { 2, "NUMPAD9", EC_COLECO2_9 }, { 2, "MULTIPLY", EC_COLECO2_STAR }, { 2, "DIVIDE", EC_COLECO2_HASH },
};

int platformKeymapTableForEc(int ec)
{
    if (inputEventIsJoystick1(ec)) return 1;
    if (inputEventIsJoystick2(ec)) return 2;
    return 0;
}

static int hasDefault(int table, int ec)
{
    size_t i;
    for (i = 0; i < sizeof(defaults) / sizeof(defaults[0]); i++) {
        if (defaults[i].table == table && defaults[i].ec == ec) return 1;
    }
    return 0;
}

static int used(const Binding* b)
{
    int i, n = 0;
    for (i = 0; i < PER_EC; i++) n += (b->code[i] != 0) + (b->ghost[i][0] != 0);
    return n;
}

static int addCode(Binding* b, int code)
{
    int i;
    for (i = 0; i < PER_EC; i++) if (b->code[i] == code) return 1;
    if (used(b) >= PER_EC) return 0;
    for (i = 0; i < PER_EC; i++) {
        if (b->code[i] == 0) {
            b->code[i] = (short)code;
            return 1;
        }
    }
    return 0;
}

static void addName(Binding* b, const char* name)
{
    int code = codeForName(name);
    int i;
    if (code > 0) {
        addCode(b, code);
        return;
    }
    if (used(b) >= PER_EC || strlen(name) >= GHOST_LEN) return;
    for (i = 0; i < PER_EC; i++) {
        if (b->ghost[i][0] == 0) {
            strcpy(b->ghost[i], name);
            return;
        }
    }
}

static void loadDefaults(int table, int ec)
{
    size_t i;
    memset(&map[table][ec], 0, sizeof(Binding));
    for (i = 0; i < sizeof(defaults) / sizeof(defaults[0]); i++) {
        if (defaults[i].table == table && defaults[i].ec == ec) addName(&map[table][ec], defaults[i].name);
    }
}

/* ---- The emulation thread's side ---------------------------------------- */

void platformKeymapLock(void)   { if (lock) SDL_LockMutex(lock); }
void platformKeymapUnlock(void) { if (lock) SDL_UnlockMutex(lock); }

/* Under the lock: which MSX keys the held host controls press. */
void platformKeymapResolve(const volatile unsigned char* down, unsigned char* held)
{
    int t, ec, i;
    memset(held, 0, EC_KEYCOUNT);
    for (t = 0; t < TABLES; t++) {
        for (ec = 1; ec < EC_KEYCOUNT; ec++) {
            const Binding* b = &map[t][ec];
            for (i = 0; i < PER_EC; i++) {
                if (b->code[i] > 0 && b->code[i] < PLATFORM_KEY_CODES && down[b->code[i]]) {
                    held[ec] = 1;
                }
            }
        }
    }
}

/* ---- The editor's side --------------------------------------------------- */

/* Only while the editor is open, as on Windows: a theme's keyboard in the
** main window selects keys too. */
void platformKeymapEditing(int on)
{
    editing = on;
    if (!on) selectedEc = 0;
}

void platformKeymapSelect(int ec)
{
    selectedEc = editing && ec > 0 && ec < EC_KEYCOUNT ? ec : 0;
}

int platformKeymapSelected(void)
{
    return selectedEc;
}

int platformKeymapCapture(int code)
{
    int ec = selectedEc;
    Binding* b;
    int i;

    if (ec == 0 || code <= 0 || code >= PLATFORM_KEY_CODES) return 0;
    platformKeymapLock();
    b = &map[platformKeymapTableForEc(ec)][ec];
    /* Pressed again, it is taken off: as on Windows. */
    for (i = 0; i < PER_EC; i++) {
        if (b->code[i] == code) {
            b->code[i] = 0;
            platformKeymapUnlock();
            return 1;
        }
    }
    addCode(b, code);
    platformKeymapUnlock();
    return 1;
}

void platformKeymapClear(int ec)
{
    if (ec <= 0 || ec >= EC_KEYCOUNT) return;
    platformKeymapLock();
    memset(&map[platformKeymapTableForEc(ec)][ec], 0, sizeof(Binding));
    platformKeymapUnlock();
}

void platformKeymapResetTable(int table)
{
    int ec;
    if (table < 0 || table >= TABLES) return;
    platformKeymapLock();
    for (ec = 1; ec < EC_KEYCOUNT; ec++) {
        if (platformKeymapTableForEc(ec) == table) loadDefaults(table, ec);
    }
    platformKeymapUnlock();
}

int platformKeymapIsBound(int ec)
{
    int n;
    if (ec <= 0 || ec >= EC_KEYCOUNT) return 0;
    platformKeymapLock();
    n = used(&map[platformKeymapTableForEc(ec)][ec]);
    platformKeymapUnlock();
    return n;
}

int platformKeymapDescribe(int ec, char* out, int len)
{
    const Binding* b;
    int i, n = 0;

    out[0] = 0;
    if (ec <= 0 || ec >= EC_KEYCOUNT) return 0;
    platformKeymapLock();
    b = &map[platformKeymapTableForEc(ec)][ec];
    for (i = 0; i < PER_EC; i++) {
        char name[GHOST_LEN];
        const char* one;
        if (b->code[i]) one = platformKeymapHostName(b->code[i], name, sizeof(name));
        else continue;
        snprintf(out + strlen(out), len - strlen(out), "%s%s", n++ ? ", " : "", one);
    }
    for (i = 0; i < PER_EC; i++) {
        if (b->ghost[i][0] == 0) continue;
        snprintf(out + strlen(out), len - strlen(out), "%s%s", n++ ? ", " : "", b->ghost[i]);
    }
    platformKeymapUnlock();
    return n;
}

int platformKeymapModified(void)
{
    int rv;
    platformKeymapLock();
    rv = memcmp(map, saved, sizeof(map)) != 0;
    platformKeymapUnlock();
    return rv;
}

void platformKeymapRevert(void)
{
    platformKeymapLock();
    memcpy(map, saved, sizeof(map));
    platformKeymapUnlock();
}

const char* platformKeymapCurrent(void)
{
    return current;
}

/* ---- Profiles ------------------------------------------------------------ */

static void profilePath(char* out, int len, const char* name)
{
    snprintf(out, len, "%s/%s.config", directory, name);
}

void platformKeymapSetDirectory(const char* dir)
{
    snprintf(directory, sizeof(directory), "%s", dir);
}

int platformKeymapProfiles(char (*names)[PLATFORM_KEYMAP_NAME_LEN], int max)
{
    char pattern[PLATFORM_PATH_MAX];
    ArchGlob* glob;
    int count = 0;
    int i, j;

    snprintf(pattern, sizeof(pattern), "%s/*.config", directory);
    glob = archGlob(pattern, ARCH_GLOB_FILES);
    for (i = 0; glob != NULL && i < glob->count && count < max; i++) {
        const char* base = strrchr(glob->pathVector[i], '/');
        size_t len;
        base = base ? base + 1 : glob->pathVector[i];
        len = strlen(base) - strlen(".config");
        if (len == 0 || len >= NAME_LEN) continue;
        memcpy(names[count], base, len);
        names[count][len] = 0;
        count++;
    }
    if (glob) archGlobFree(glob);
    /* The profile in use is offered even before it is first saved. */
    for (j = 0; j < count && strcmp(names[j], current) != 0; j++) {}
    if (j == count && current[0] && count < max) strcpy(names[count++], current);
    /* Sorted, as a list to pick from. */
    for (i = 1; i < count; i++) {
        for (j = i; j > 0 && strcasecmp(names[j - 1], names[j]) > 0; j--) {
            char tmp[NAME_LEN];
            strcpy(tmp, names[j]);
            strcpy(names[j], names[j - 1]);
            strcpy(names[j - 1], tmp);
        }
    }
    return count;
}

static int validName(const char* name)
{
    return name != NULL && name[0] != 0 && strlen(name) < NAME_LEN && strchr(name, '/') == NULL;
}

int platformKeymapLoad(const char* name)
{
    char path[PLATFORM_PATH_MAX];
    IniFile* ini;
    FILE* f;
    int t, ec;

    if (!validName(name)) name = DefaultName;

    profilePath(path, sizeof(path), name);
    f = fopen(path, "r");
    platformKeymapLock();
    snprintf(current, sizeof(current), "%s", name);
    for (t = 0; t < TABLES; t++) {
        for (ec = 1; ec < EC_KEYCOUNT; ec++) {
            if (platformKeymapTableForEc(ec) == t) loadDefaults(t, ec);
            else memset(&map[t][ec], 0, sizeof(Binding));
        }
    }
    if (f == NULL) {
        /* A profile not saved yet: the defaults, under its name. */
        memcpy(saved, map, sizeof(map));
        platformKeymapUnlock();
        return 0;
    }
    fclose(f);

    ini = iniFileOpen(path);
    for (t = 0; ini != NULL && t < TABLES; t++) {
        char section[32];
        snprintf(section, sizeof(section), "Keymapping-%d", t);
        for (ec = 1; ec < EC_KEYCOUNT; ec++) {
            const char* ecName = inputEventCodeToString(ec);
            char key[40];
            char value[512];
            char* p;

            if (ecName == NULL || ecName[0] == 0 || platformKeymapTableForEc(ec) != t) continue;
            /* The Windows build writes the key with a trailing space. */
            snprintf(key, sizeof(key), "%s ", ecName);
            iniFileGetString(ini, section, key, "", value, sizeof(value));
            if (value[0] == 0) continue;                /* the default */
            memset(&map[t][ec], 0, sizeof(Binding));
            if (0 == strcmp(value, Unassigned)) continue;
            /* Comma separated; a name with a comma or a quote is quoted. */
            for (p = value; *p;) {
                char token[GHOST_LEN * 2];
                int n = 0, quoted = 0;
                while (*p == ' ' || *p == ',') p++;
                while (*p && *p != ',') {
                    if (*p == '"') {
                        quoted = 1;
                        for (p++; *p && *p != '"'; p++) if (n < (int)sizeof(token) - 1) token[n++] = *p;
                        if (*p == '"') p++;
                        continue;
                    }
                    if (n < (int)sizeof(token) - 1) token[n++] = *p;
                    p++;
                }
                if (!quoted) while (n > 0 && token[n - 1] == ' ') n--;
                token[n] = 0;
                if (n > 0) addName(&map[t][ec], token);
            }
        }
    }
    if (ini) iniFileClose(ini);
    memcpy(saved, map, sizeof(map));
    platformKeymapUnlock();
    return 1;
}

static void appendToken(char* list, int len, const char* token)
{
    int quote = strchr(token, ',') != NULL || strchr(token, '"') != NULL || token[0] == ' ';
    snprintf(list + strlen(list), len - strlen(list), "%s%s%s%s", list[0] ? "," : "",
             quote ? "\"" : "", token, quote ? "\"" : "");
}

int platformKeymapSave(const char* name)
{
    char path[PLATFORM_PATH_MAX];
    IniFile* ini;
    int t, ec, i;
    int ok;

    if (!validName(name)) return 0;
    profilePath(path, sizeof(path), name);
    ini = iniFileOpen(path);
    if (ini == NULL) return 0;

    platformKeymapLock();
    for (t = 0; t < TABLES; t++) {
        char section[32];
        snprintf(section, sizeof(section), "Keymapping-%d", t);
        for (ec = 1; ec < EC_KEYCOUNT; ec++) {
            const char* ecName = inputEventCodeToString(ec);
            const Binding* b = &map[t][ec];
            char key[40];
            char value[512];

            if (ecName == NULL || ecName[0] == 0 || platformKeymapTableForEc(ec) != t) continue;
            value[0] = 0;
            for (i = 0; i < PER_EC; i++) {
                char buf[GHOST_LEN];
                if (b->code[i]) appendToken(value, sizeof(value), fileName(b->code[i], buf, sizeof(buf)));
            }
            for (i = 0; i < PER_EC; i++) {
                if (b->ghost[i][0]) appendToken(value, sizeof(value), b->ghost[i]);
            }
            /* Empty would bring the default back. */
            if (value[0] == 0 && hasDefault(t, ec)) strcpy(value, Unassigned);
            snprintf(key, sizeof(key), "%s ", ecName);
            iniFileWriteString(ini, section, key, value);
        }
    }
    platformKeymapUnlock();

    ok = iniFileClose(ini);
    if (ok) {
        platformKeymapLock();
        memcpy(saved, map, sizeof(map));
        snprintf(current, sizeof(current), "%s", name);
        platformKeymapUnlock();
    }
    return ok;
}

void platformKeymapInit(void)
{
    Properties* p = platformGetProperties();
    if (lock == NULL) lock = SDL_CreateMutex();
    platformKeymapLoad(p ? p->keyboard.configFile : DefaultName);
}

/* The profile in use, kept in the settings. */
void platformKeymapUse(const char* name)
{
    Properties* p = platformGetProperties();
    platformKeymapLoad(name);
    if (p) snprintf(p->keyboard.configFile, sizeof(p->keyboard.configFile), "%s", current);
}
