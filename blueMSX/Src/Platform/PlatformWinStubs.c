/*****************************************************************************
** blueMSX+ - Platform layer, Windows (CMake/MSVC build): what is not ported yet
**
** PlatformEth.c (TAP/slirp), PlatformUart.c (pseudo-terminals) and
** PlatformVideoIn.c (V4L2/FFmpeg) are POSIX. Until they have Windows code, the
** Windows build offers no network, serial or video-in devices to choose.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#include "Platform.h"
#include "PlatformInternal.h"
#include "ArchEth.h"
#include "ArchUart.h"
#include "ArchVideoIn.h"
#include "Properties.h"

#include <string.h>

/* ---- Network -------------------------------------------------------------- */

void archEthGetMacAddress(UInt8* macAddress) { memset(macAddress, 0, 6); }
void archEthCreate(void) {}
void archEthDestroy(void) {}
void platformEthRestart(void) {}
int  archEthSendPacket(UInt8* buffer, UInt32 length) { (void)buffer; (void)length; return 0; }
int  archEthRecvPacket(UInt8** buffer, UInt32* length) { (void)buffer; (void)length; return 0; }
int  platformEthUserAvailable(void) { return 0; }
int  platformEthListTaps(char names[][64], int max) { (void)names; (void)max; return 0; }

/* ---- Serial port ---------------------------------------------------------- */

int  archUartCreate(void (*archUartReceiveCallback)(UInt8)) { (void)archUartReceiveCallback; return 0; }
void archUartDestroy(void) {}
void archUartTransmit(UInt8 value) { (void)value; }
int  platformSerialListPorts(char names[][256], int max) { (void)names; (void)max; return 0; }

/* ---- Video in ------------------------------------------------------------- */

void        platformVideoInInit(void) {}
void        platformVideoInShutdown(void) {}
int         platformVideoInCount(void) { return 1; }
const char* platformVideoInName(int index) { (void)index; return NULL; }
int         platformVideoInActive(void) { return 0; }
void        platformVideoInSelect(int index) { (void)index; }
int         archVideoInIsVideoConnected(void) { return 0; }
UInt16*     archVideoInBufferGet(int width, int height) { (void)width; (void)height; return NULL; }
