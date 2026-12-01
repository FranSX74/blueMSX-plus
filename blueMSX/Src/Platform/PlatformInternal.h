/*****************************************************************************
** blueMSX+ - Platform layer: internal helpers shared by its source files
******************************************************************************
*/
#ifndef PLATFORM_INTERNAL_H
#define PLATFORM_INTERNAL_H

#include "Frontend.h"
#include "AudioMixer.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Never NULL: an all-NULL table until platformInit. */
const FrontendHooks* platformHooks(void);
void platformInputShutdown(void);

void platformInputInit(void);
void platformKeymapSetDirectory(const char* dir);
void platformKeymapInit(void);
int  platformKeymapLoad(const char* name);
void platformKeymapLock(void);
void platformKeymapUnlock(void);
void platformKeymapResolve(const volatile unsigned char* down, unsigned char* held);

/* Character keyboard mapping (PlatformCharMap.c), emulation thread. */
#define CHARMAP_SHIFT 0x01
#define CHARMAP_CTRL  0x02
#define CHARMAP_GRAPH 0x04
#define CHARMAP_CAPS  0x08
#define CHARMAP_CODE  0x10
/* The UI thread, as a machine starts: reads its config.ini. */
void        platformCharMapMachineStarting(void);
/* Finds the keyboard of the machine started, once built; none for SVI,
** Coleco and Sega. 1 when it looked again. */
int         platformCharMapDetect(void);
const char* platformCharMapLayout(void);        /* "es"; "" for none */
/* The MSX key (EC_*) and CHARMAP_* modifiers that type unicode code; 0 when none does. */
int         platformCharMapFind(unsigned int code, int* ec, int* mods);
void platformFrontendMouseCapture(int capture);
void platformFrontendMessage(FrontendMessageKind kind, const char* text);
void platformMidiShutdown(void);

/* Sends the mix to `callback` instead of the sound card (NULL: back to it);
** takes effect when the sound restarts. */
void platformSoundRedirect(MixerWriteCallback callback);

/* Agent Control (PlatformControl.c), from platformInit and platformShutdown. */
void platformControlInit(void);
void platformControlStart(void);
void platformControlShutdown(void);

#ifdef __cplusplus
}
#endif

#endif
