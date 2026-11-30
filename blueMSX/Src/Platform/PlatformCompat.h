/* blueMSX+ platform layer. Force-included in the CMake builds. On POSIX it maps
** the MSVC CRT names the core uses; with MSVC, the other way round, for the
** POSIX names the platform layer and the frontends use. */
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
#else
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#define strcasecmp  _stricmp
#define strncasecmp _strnicmp
#define strtok_r    strtok_s
#define popen       _popen
#define pclose      _pclose
#include <time.h>
#define localtime_r(timer, result) (localtime_s((result), (timer)) == 0 ? (result) : NULL)
#define gmtime_r(timer, result)    (gmtime_s((result), (timer)) == 0 ? (result) : NULL)
#endif
#endif
