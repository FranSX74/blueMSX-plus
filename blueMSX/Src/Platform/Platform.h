/*****************************************************************************
** blueMSX+ - Platform layer: API for frontends
**
** A frontend calls platformInit() with its hooks, runs its own event loop,
** forwards input with the platformKey/Mouse functions, draws frames with
** platformRenderFrame() when told to, and calls platformShutdown() at exit.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#ifndef PLATFORM_H
#define PLATFORM_H

#include "Frontend.h"
#include "PlatformPaths.h"

#ifdef __cplusplus
extern "C" {
#endif

struct Properties;
struct Video;
struct Mixer;

/* Width and height of the emulated screen at zoom 1. */
#define PLATFORM_SCREEN_WIDTH  320
#define PLATFORM_SCREEN_HEIGHT 240

/* Sets up paths, settings, sound and the emulator, applies the command line
** and starts the emulation. Returns 0 on success, 1 when the program should
** exit normally (e.g. /help), -1 on error (message already reported). */
int  platformInit(int argc, char** argv, const FrontendHooks* hooks);

/* Stops the emulation and frees everything platformInit created. */
void platformShutdown(void);

struct Properties* platformGetProperties(void);

/* Applies settings a frontend dialog changed in platformGetProperties()
** (video, sound, mixer, ports, switches, language, shortcut profile). `old`
** is a copy taken before the change. Settings are saved at exit, or now with
** platformSaveProperties. */
void platformApplyProperties(const struct Properties* old);
void platformSaveProperties(void);
struct Video*      platformGetVideo(void);
struct Mixer*      platformGetMixer(void);

/* ---- Display ------------------------------------------------------------- */

/* Renders the latest emulated frame as 32 bit XRGB8888 pixels into `dst`,
** which must hold (320 * zoom) x (240 * zoom) pixels with `pitch` bytes per
** line. Returns the zoom actually used. UI thread only. */
int  platformRenderFrame(void* dst, int pitch, int zoom);

/* The part of the rendered frame to show, in pixels of the zoomed frame:
** with horizontal stretch the side borders are cropped away, with vertical
** stretch 7 lines top and bottom, as the Win32 frontend does. The caller
** scales that rectangle to its 4:3 screen area. */
void platformScreenSourceRect(int zoom, int* x, int* y, int* w, int* h);

/* Whether the last rendered frame was interlaced (480i or the VDP's IL
** raster), where scanlines are left out as on a real set. */
int  platformLastFrameInterlaced(void);

/* The frontend draws the scanlines on the GPU: the software renderer leaves
** them out. */
void platformSetGpuScanlines(int on);

/* ---- Video recording (PlatformRecorder.cpp, FFmpeg) ---------------------- */

#define PLATFORM_PIXELS_BGRA 0      /* B, G, R, X bytes (XRGB8888 little endian) */
#define PLATFORM_PIXELS_RGBA 1

/* 1 when the build can record video (FFmpeg). */
int  platformRecorderAvailable(void);
/* 1 while File > Record video is on. */
int  platformRecorderActive(void);
/* A frontend that shows the frame through a shader passes the processed
** picture itself with platformRecorderAddFrame (on); otherwise the software
** frame is recorded as it is rendered. */
void platformRecorderSetPostRender(int on);
int  platformRecorderPostRender(void);
/* Records the frame being shown (UI thread). `pitch` may be negative for a
** bottom-up image (pass the address of the top row). */
void platformRecorderAddFrame(const void* pixels, int width, int height, int pitch, int format);

/* Replay to video (File > Video capture > Create video clip). The frontend
** shows FRONTEND_DIALOG_RENDER_VIDEO while it runs: progress 0..1000,
** Done once the replay has ended, then Stop (cancelled: the user gave up). */
int  platformReplayRenderStart(const char* capFile, const char* mp4File);
int  platformReplayRendering(void);
int  platformReplayRenderProgress(void);
int  platformReplayRenderDone(void);
void platformReplayRenderStop(int cancelled);
/* Shader frontends, after the recordFrame hook (UI thread): take each frame
** waiting, shade it at any size and give the result back. */
int  platformRecorderTakeFrame(const void** pixels, int* width, int* height, int* pitch);
void platformRecorderGiveFrame(const void* pixels, int width, int height, int pitch, int format);

/* Tells the emulator the frame requested by displayUpdate was rendered. */
void platformDisplayDone(void);
/* After a present that showed a rendered frame, once the host's vertical
** blank let it through (a present with vsync on): Sync to PC Vertical Blank
** waits for it. */
void platformDisplayPresented(void);

/* ---- MIDI (ALSA sequencer) ---------------------------------------------- */

/* A device for sound.MidiOut/MidiIn/YkIn.name (type P_MIDI_HOST): `id` is
** what the properties keep, `name` what the user sees. "virtual" is our own
** port left unconnected. */
typedef struct {
    char id[256];
    char name[256];
} PlatformMidiPort;

int  platformMidiAvailable(void);
/* Synth/output ports when `output`, else input sources; returns how many
** exist (may exceed `max`). */
int  platformMidiListPorts(int output, PlatformMidiPort* ports, int max);
void platformMidiSetMt32ToGm(int enable);
void platformMidiSetChannelFilter(int channel);     /* 0 all, 1..16 */
/* "Sound chips out": the port MidiRecorder's live output goes to, connected
** to `id` (a PlatformMidiPort id or "virtual"). Open again to change it. */
int  platformMidiTapOpen(const char* id);
void platformMidiTapClose(void);
void platformMidiTapSend(const unsigned char* message, int length);

/* ---- Printer (PlatformPrinter.c) ------------------------------------------ */

/* CUPS queues for ports.Lpt.name (type P_LPT_HOST); an empty name saves the
** pages as PNG in the Printer folder. Returns how many exist (may exceed
** `max`); 0 without CUPS. Runs lpstat: call it from the UI, not per frame. */
int  platformPrinterListQueues(char names[][256], int max);

/* ---- Serial port (PlatformUart.c) ----------------------------------------- */

/* Serial devices for ports.Com.portName (sorted paths); "pty" is also valid
** there. Returns how many exist (may exceed `max`). */
int  platformSerialListPorts(char names[][256], int max);

/* ---- Network (PlatformEth.c) ---------------------------------------------- */

/* 1 when ports.Eth.hostIf "user" (libslirp) is built in. */
int  platformEthUserAvailable(void);
/* TAP interfaces that exist now, for "tap:NAME". Returns how many (may
** exceed `max`). */
int  platformEthListTaps(char names[][64], int max);
/* Network adapters the card can be bridged to (Windows, through Npcap), as
** "{GUID}" for "pcap:{GUID}", with labels to show. Returns how many (may
** exceed `max`); none elsewhere or without Npcap. */
int  platformEthListBridges(char names[][64], char labels[][192], int max);

/* Video input (PlatformVideoIn.c), GUI thread. Index 0 is none, 1 the test
** pattern, then the capture devices; the name is NULL for the first two. */
void        platformVideoInInit(void);
void        platformVideoInShutdown(void);
int         platformVideoInCount(void);
const char* platformVideoInName(int index);
int         platformVideoInActive(void);
void        platformVideoInSelect(int index);
/* Reopens the host side after the network properties changed. */
void platformEthRestart(void);

/* ---- Input --------------------------------------------------------------- */

/* Keys are USB HID usage codes, the numbering of SDL_Scancode. */
void platformKeyEvent(int scancode, int pressed);
/* The same, with the character (unicode) the press gave on the host, or 0:
** with keyboard.characterMapping on, the MSX types that character. */
void platformKeyEventText(int scancode, int pressed, unsigned int code);
/* A character that came with no key (an input method, a composed key). */
void platformKeyText(unsigned int code);
void platformKeyboardFocus(int focused);

/* Gamepad hot-plug, buttons and axes: pass every SDL event (UI thread).
** Other events are ignored. */
union SDL_Event;
void platformHandleSdlEvent(const union SDL_Event* event);
/* SDL frontends: a key event for the MSX, with the text event after it when
** there is one (taken off the queue); and text that came with no key. Text
** input must be on (SDL_StartTextInput) for the character mapping. */
void platformSdlKeyEvent(const union SDL_Event* event);
void platformSdlTextEvent(const union SDL_Event* event);

/* ---- Controls and keyboard mapping (PlatformKeymap.c) -------------------
** Host controls are numbered as keys: SDL scancodes, then 16 controls for
** each of the two pads (XInput's twelve buttons, then up, down, left, right). */
#define PLATFORM_KEY_CODES        512
#define PLATFORM_PADS             2
#define PLATFORM_PAD_CONTROLS     16
#define PLATFORM_PAD_BASE         448
#define PLATFORM_PAD_CODE(pad, control) (PLATFORM_PAD_BASE + (pad) * PLATFORM_PAD_CONTROLS + (control))
#define PLATFORM_KEYMAP_NAME_LEN  64

/* The table an MSX key (EC_*) is in: 0 keyboard, 1 and 2 the joystick ports. */
int  platformKeymapTableForEc(int ec);
/* While an MSX key is selected, the next host key or pad control pressed is
** bound to it, or taken off when it already was, instead of reaching the MSX. */
void platformKeymapEditing(int on);            /* the editor is open */
void platformKeymapSelect(int ec);
int  platformKeymapSelected(void);
int  platformKeymapCapture(int code);           /* 1 when the editor took it */
void platformKeymapClear(int ec);
void platformKeymapResetTable(int table);       /* the defaults, for one tab */
int  platformKeymapIsBound(int ec);
int  platformKeymapDescribe(int ec, char* out, int len);   /* "A, Pad 1 B"; the count */
const char* platformKeymapHostName(int code, char* buf, int len);
/* Whether the MSX key is held now. */
int  platformKeymapPressed(int ec);
/* Profiles: "Keyboard Config/<name>.config", the Windows build's format. */
int  platformKeymapModified(void);
void platformKeymapRevert(void);
const char* platformKeymapCurrent(void);
int  platformKeymapProfiles(char (*names)[PLATFORM_KEYMAP_NAME_LEN], int max);
int  platformKeymapSave(const char* name);
void platformKeymapUse(const char* name);       /* loads it and keeps it in the settings */

/* Relative motion in host pixels, and the absolute position normalised to
** 0..1 over the emulated screen (for light guns and the like). */
void platformMouseMotion(int dx, int dy, float x, float y);
void platformMouseButton(int button, int pressed);  /* 1 left, 2 middle, 3 right */

/* ---- Agent Control (PlatformControl.c) ---------------------------------- */
/* On the window's thread, each pass of its loop. */
void platformControlIdle(void);
/* On the window's thread, for each agentWake. */
void platformControlUiRun(int ready);
int  platformAgentControlLevel(void);          /* CTRL_GATE_OFF, _READONLY, _FULL */
void platformSetAgentControl(int level);
void platformShowAgentActivity(void);
void platformShowLoadMemory(void);
void platformShowTraceLogger(void);

/* Tools > Trainer (PlatformTrainer.c): the enabled cheats, written into the
** memory the Z80 sees once a frame while the machine runs. A word is
** little-endian, as the Trainer reads it when searching. */
typedef struct {
    unsigned short address;
    unsigned short value;
    int    word;
} PlatformCheat;
void platformTrainerSetCheats(const PlatformCheat* cheats, int count);
void platformTrainerFrame(void);

/* Tools > Load Memory: writes a file's bytes into the memory the Z80 sees
** now, from address on, as Win32's dialog does (the emulation is suspended
** meanwhile). Returns the bytes written, or -1 with the reason in err. */
int  platformLoadMemory(const char* path, int address, char* err, int errLen);

/* [UI] The window is about to close: what the MSX wrote to a directory disk
** is offered to the host first. 0 when the person chose to stay. */
int  platformConfirmQuit(void);

#ifdef __cplusplus
}
#endif

#endif
