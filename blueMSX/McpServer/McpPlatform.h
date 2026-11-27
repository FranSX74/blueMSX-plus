/*****************************************************************************
**
** blueMSX+ MCP server: what the POSIX build (Linux, FreeBSD, macOS) needs in
** place of the Win32 headers. Included after them on Windows, where it adds
** nothing but the shared helpers' declarations.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
**
******************************************************************************
*/
#ifndef MCP_PLATFORM_H
#define MCP_PLATFORM_H

#ifndef _WIN32
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <strings.h>
#include <errno.h>

typedef int SOCKET;
typedef unsigned short u_short;
#define INVALID_SOCKET (-1)
#define closesocket    close
#define _snprintf      snprintf
#define _stricmp       strcasecmp
#define _strnicmp      strncasecmp
#include <ctype.h>

static inline char* _strlwr(char* text)
{
    char* p;
    for (p = text; *p; p++) *p = (char)tolower((unsigned char)*p);
    return text;
}

/* The emulator's instance files: $XDG_DATA_HOME/blueMSXplus/agent, as
** Src/Platform/PlatformControl.c writes them. */
int  mcpAgentFolder(char* out, int outLen);

/* stdin, read through a buffer that the cancel watch can look into without
** taking lines from the server's loop: Windows peeks the pipe instead. */
int  mcpStdinReadLine(char* out, int outLen);   /* 0 at end of input */
#endif

#endif
