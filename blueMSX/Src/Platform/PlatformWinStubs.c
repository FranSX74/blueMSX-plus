/*****************************************************************************
** blueMSX+ - Platform layer, Windows (CMake/MSVC build): what is not ported yet
**
** PlatformVideoIn.c (V4L2/FFmpeg) is POSIX. Until it has Windows code, the
** Windows build offers no video-in devices to choose.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#include "Platform.h"
#include "PlatformInternal.h"
#include "ArchVideoIn.h"
#include "Properties.h"

#include <string.h>

/* ---- Video in ------------------------------------------------------------- */

void        platformVideoInInit(void) {}
void        platformVideoInShutdown(void) {}
int         platformVideoInCount(void) { return 1; }
const char* platformVideoInName(int index) { (void)index; return NULL; }
int         platformVideoInActive(void) { return 0; }
void        platformVideoInSelect(int index) { (void)index; }
int         archVideoInIsVideoConnected(void) { return 0; }
UInt16*     archVideoInBufferGet(int width, int height) { (void)width; (void)height; return NULL; }
