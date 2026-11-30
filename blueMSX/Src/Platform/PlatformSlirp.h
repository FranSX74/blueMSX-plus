/*****************************************************************************
** blueMSX+ native port - user-mode networking with libslirp (PlatformSlirp.c)
**
** Only built with BLUEMSX_HAVE_SLIRP. Open and close from the emulator
** thread; send and receive one frame at a time from the emulator thread.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#ifndef PLATFORM_SLIRP_H
#define PLATFORM_SLIRP_H

#include "MsxTypes.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Starts the NAT with ports.Eth.hostFwd's forwards; 0 when it cannot. */
int    slirpNetOpen(void);
void   slirpNetClose(void);
/* 1 queued, 0 dropped (queue full). */
int    slirpNetSend(const UInt8* buffer, UInt32 length);
/* Copies the next frame for the card into `frame` (2048 bytes); its length, or 0. */
UInt32 slirpNetRecv(UInt8* frame);

#ifdef __cplusplus
}
#endif

#endif
