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
