/* blueMSX+ platform layer. Force-included on non-Windows builds: maps the MSVC CRT names the core uses. */
#ifndef PLATFORM_COMPAT_H
#define PLATFORM_COMPAT_H
#ifndef _WIN32
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#define sprintf_s snprintf
#define _snprintf  snprintf
#define _vsnprintf vsnprintf
#define _strdup   strdup
#define _strtoi64 strtoll
#define _strtoui64 strtoull
#define _stricmp  strcasecmp
#define _strnicmp strncasecmp
#ifndef __cplusplus
#ifndef min
#define min(a, b) ((a) < (b) ? (a) : (b))
#endif
#ifndef max
#define max(a, b) ((a) > (b) ? (a) : (b))
#endif
#endif
#endif
#endif
