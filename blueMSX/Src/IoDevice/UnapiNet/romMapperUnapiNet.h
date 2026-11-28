/*****************************************************************************
** blueMSX+ native port - UnapiNet, the MSX-UNAPI TCP/IP bridge of openMSX
**
** A cartridge with no ROM: I/O ports 28h (commands, write only) and 29h
** (parameters and replies) reach the host's sockets. The MSX side is
** UNAPINET (antxiko/openMSXnet, protocol v2), installed under Nextor or
** MSX-DOS 2; UNAPI TCP/IP programs (hget, telnet, sntp...) then work.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#ifndef ROMMAPPER_UNAPINET_H
#define ROMMAPPER_UNAPINET_H

#ifdef __cplusplus
extern "C" {
#endif

/* slot < 0: a device of the machine, not in a cartridge slot. */
int romMapperUnapiNetCreate(int slot, int sslot);

#ifdef __cplusplus
}
#endif

#endif
