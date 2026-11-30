/*****************************************************************************
** blueMSX+ - Platform layer: file locations
**
** See PlatformPaths.h.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#include "PlatformPaths.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <direct.h>
#define mkdir(path, mode) _mkdir(path)
#define realpath(path, out) _fullpath(out, path, PLATFORM_PATH_MAX)
#ifndef S_ISDIR
#define S_ISDIR(m) (((m) & S_IFMT) == S_IFDIR)
#define S_ISREG(m) (((m) & S_IFMT) == S_IFREG)
#endif
#else
#include <unistd.h>
#endif

static PlatformPaths paths;

const PlatformPaths* platformPaths(void)
{
    return &paths;
}

char* platformPathJoin(char* out, int outSize, const char* dir, const char* name)
{
    size_t len = strlen(dir);
    snprintf(out, outSize, "%s%s%s", dir, (len > 0 && dir[len - 1] == '/') ? "" : "/", name);
    return out;
}

int platformIsDir(const char* path)
{
    struct stat st;
    return path != NULL && *path && stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

int platformIsFile(const char* path)
{
    struct stat st;
    return path != NULL && *path && stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

int platformMakeDirs(const char* dir)
{
    char buf[PLATFORM_PATH_MAX];
    char* p;

    if (platformIsDir(dir)) return 0;
    snprintf(buf, sizeof(buf), "%s", dir);
    for (p = buf + 1; *p; p++) {
        if (*p == '/' && p[-1] != ':') {    /* not the root of a Windows drive */
            *p = 0;
            if (mkdir(buf, 0755) != 0 && errno != EEXIST) return -1;
            *p = '/';
        }
    }
    return mkdir(buf, 0755) == 0 || errno == EEXIST ? 0 : -1;
}

#ifdef _WIN32
/* Windows hands out paths with backslashes; the platform layer joins with '/',
** which Windows accepts as well. */
static void forwardSlashes(char* path)
{
    for (; *path; path++) if (*path == '\\') *path = '/';
}

static const char* envPath(const char* name)
{
    static char buf[4][PLATFORM_PATH_MAX];
    static int  next;
    const char* value = getenv(name);
    char*       out;

    if (value == NULL || !*value) return NULL;
    out = buf[next++ & 3];
    snprintf(out, PLATFORM_PATH_MAX, "%s", value);
    forwardSlashes(out);
    return out;
}
#endif

static const char* homeDir(void)
{
#ifdef _WIN32
    const char* home = envPath("USERPROFILE");
#else
    const char* home = getenv("HOME");
#endif
    return home != NULL && *home ? home : ".";
}

static void exeDir(const char* argv0, char* out, int outSize)
{
    char buf[PLATFORM_PATH_MAX];
#ifdef _WIN32
    int n = (int)GetModuleFileNameA(NULL, buf, sizeof(buf) - 1);
#else
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
#endif
    char* slash;

    if (n > 0) {
        buf[n] = 0;
    }
    else if (argv0 == NULL || realpath(argv0, buf) == NULL) {
        snprintf(out, outSize, ".");
        return;
    }
#ifdef _WIN32
    forwardSlashes(buf);
#endif
    slash = strrchr(buf, '/');
    if (slash != NULL) *slash = 0;
    snprintf(out, outSize, "%s", buf);
}

static void findDataDir(const char* argv0)
{
    char exe[PLATFORM_PATH_MAX];
    char candidate[PLATFORM_PATH_MAX];
    char probe[PLATFORM_PATH_MAX];
    const char* env = getenv("BLUEMSX_DATA_DIR");

    paths.dataDir[0] = 0;
    if (env != NULL && *env) {
        snprintf(paths.dataDir, sizeof(paths.dataDir), "%s", env);
        return;
    }

    exeDir(argv0, exe, sizeof(exe));

    /* Installed (<prefix>/bin + <prefix>/share/bluemsx) or the build tree,
    ** which mirrors that layout. */
    snprintf(candidate, sizeof(candidate), "%s/../share/bluemsx", exe);
    if (platformIsDir(platformPathJoin(probe, sizeof(probe), candidate, "Machines"))) {
        if (realpath(candidate, paths.dataDir) == NULL) {
            snprintf(paths.dataDir, sizeof(paths.dataDir), "%s", candidate);
        }
#ifdef _WIN32
        forwardSlashes(paths.dataDir);
#endif
        return;
    }

    /* Portable: data next to the executable. */
    if (platformIsDir(platformPathJoin(probe, sizeof(probe), exe, "Machines"))) {
        snprintf(paths.dataDir, sizeof(paths.dataDir), "%s", exe);
        return;
    }

#ifdef BLUEMSX_INSTALL_DATADIR
    snprintf(paths.dataDir, sizeof(paths.dataDir), "%s", BLUEMSX_INSTALL_DATADIR);
#endif
}

#ifdef _WIN32
/* %APPDATA%/bluemsx; there is no older layout to keep using. A portable
** copy (bin/, share/ and an empty config/ side by side, say on a USB stick)
** keeps its settings, saves and captures in that config folder. */
static void findConfigDir(const char* argv0)
{
    const char* env = getenv("BLUEMSX_CONFIG_DIR");
    const char* appData = envPath("APPDATA");
    char exe[PLATFORM_PATH_MAX];
    char portable[PLATFORM_PATH_MAX];

    paths.legacyDir[0] = 0;
    exeDir(argv0, exe, sizeof(exe));
    snprintf(portable, sizeof(portable), "%s/../config", exe);
    if (env != NULL && *env) {
        snprintf(paths.configDir, sizeof(paths.configDir), "%s", env);
        forwardSlashes(paths.configDir);
    }
    else if (platformIsDir(portable)) {
        if (realpath(portable, paths.configDir) == NULL) {
            snprintf(paths.configDir, sizeof(paths.configDir), "%s", portable);
        }
        forwardSlashes(paths.configDir);
    }
    else {
        snprintf(paths.configDir, sizeof(paths.configDir), "%s/bluemsx", appData ? appData : homeDir());
    }
}
#else
static void findConfigDir(const char* argv0)
{
    char xdg[PLATFORM_PATH_MAX];
    char classic[PLATFORM_PATH_MAX];
    const char* env = getenv("BLUEMSX_CONFIG_DIR");
    const char* xdgHome = getenv("XDG_CONFIG_HOME");

    (void)argv0;
    if (xdgHome != NULL && *xdgHome == '/') {
        snprintf(xdg, sizeof(xdg), "%s/bluemsx", xdgHome);
    }
    else {
        snprintf(xdg, sizeof(xdg), "%s/.config/bluemsx", homeDir());
    }
    snprintf(classic, sizeof(classic), "%s/.blueMSX", homeDir());

    paths.legacyDir[0] = 0;
    if (env != NULL && *env) {
        snprintf(paths.configDir, sizeof(paths.configDir), "%s", env);
    }
    else if (!platformIsDir(xdg) && platformIsDir(classic)) {
        /* Only the classic folder exists: keep using it. */
        snprintf(paths.configDir, sizeof(paths.configDir), "%s", classic);
        return;
    }
    else {
        snprintf(paths.configDir, sizeof(paths.configDir), "%s", xdg);
    }

    if (strcmp(paths.configDir, classic) != 0 && platformIsDir(classic)) {
        snprintf(paths.legacyDir, sizeof(paths.legacyDir), "%s", classic);
    }
}

#endif

static void findOpenMsxDirs(void)
{
    const char* userData = getenv("OPENMSX_USER_DATA");
    char dir[PLATFORM_PATH_MAX];
    int n = 0;

    paths.openMsxRomDirs[0][0] = 0;
    paths.openMsxRomDirs[1][0] = 0;

    if (userData != NULL && *userData) {
        snprintf(dir, sizeof(dir), "%s/systemroms", userData);
        if (platformIsDir(dir)) {
            snprintf(paths.openMsxRomDirs[n++], PLATFORM_PATH_MAX, "%s", dir);
        }
    }
#ifdef _WIN32
    snprintf(dir, sizeof(dir), "%s/Documents/openMSX/share/systemroms", homeDir());
#else
    snprintf(dir, sizeof(dir), "%s/.openMSX/share/systemroms", homeDir());
#endif
    if (platformIsDir(dir) && (n == 0 || strcmp(dir, paths.openMsxRomDirs[0]) != 0)) {
        snprintf(paths.openMsxRomDirs[n++], PLATFORM_PATH_MAX, "%s", dir);
    }
}

int platformPathsInit(const char* argv0)
{
    memset(&paths, 0, sizeof(paths));
    findConfigDir(argv0);
    findDataDir(argv0);
    findOpenMsxDirs();

    if (platformMakeDirs(paths.configDir) != 0) {
        fprintf(stderr, "blueMSX+: cannot create %s: %s\n", paths.configDir, strerror(errno));
        return -1;
    }
    return 0;
}
