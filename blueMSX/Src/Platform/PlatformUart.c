/*****************************************************************************
** blueMSX+ native port - host serial port
**
** What Win32Uart.c does with COMx: the port named by ports.Com.portName is
** opened at 9600 8N1, raw, and a thread hands every received byte to the
** core. Used by the "host" serial port and by the RS-232 cartridges, which
** call archUartCreate themselves.
**
** portName is a device (/dev/ttyUSB0, /dev/ttyS0, /dev/cuaU0 ...) or "pty":
** a pseudo-terminal whose other end (/dev/pts/N, also linked as
** $XDG_RUNTIME_DIR/bluemsx-serial) another program can open, as a null
** modem cable would join two computers.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "ArchUart.h"
#include "Properties.h"
#include "Platform.h"
#include "PlatformInternal.h"
#include "PlatformPaths.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>
#ifdef __linux__
#include <linux/serial.h>
#endif

static int       portFd = -1;
static int       ptySlaveFd = -1;       /* kept open so reads do not fail while nobody is connected */
static int       wakePipe[2] = { -1, -1 };
static pthread_t readThread;
static int       threadRunning;
static char      ptyLink[PLATFORM_PATH_MAX];
static void    (*receiveCallback)(UInt8 value);
static pthread_mutex_t callbackLock = PTHREAD_MUTEX_INITIALIZER;

static void warn(const char* what, const char* name)
{
    char text[PLATFORM_PATH_MAX + 128];
    snprintf(text, sizeof(text), "Serial port %s: %s (%s)", name, what, strerror(errno));
    platformFrontendMessage(FRONTEND_MESSAGE_WARNING, text);
}

static void makeRaw(int fd)
{
    struct termios t;

    if (tcgetattr(fd, &t) != 0) return;
    cfmakeraw(&t);
    cfsetispeed(&t, B9600);
    cfsetospeed(&t, B9600);
    t.c_cflag |= CLOCAL | CREAD;
    t.c_cflag &= ~(CSTOPB | PARENB | CRTSCTS);
    t.c_cflag = (t.c_cflag & ~CSIZE) | CS8;
    t.c_cc[VMIN]  = 1;
    t.c_cc[VTIME] = 0;
    tcsetattr(fd, TCSANOW, &t);
}

static void* readLoop(void* arg)
{
    struct pollfd fds[2];
    UInt8 buf[256];

    (void)arg;
    fds[0].fd = portFd;
    fds[0].events = POLLIN;
    fds[1].fd = wakePipe[0];
    fds[1].events = POLLIN;

    for (;;) {
        ssize_t n;
        int     i;

        if (poll(fds, 2, -1) < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (fds[1].revents) break;
        if (fds[0].revents & (POLLERR | POLLNVAL)) break;
        if (!(fds[0].revents & (POLLIN | POLLHUP))) continue;

        n = read(portFd, buf, sizeof(buf));
        if (n < 0 && (errno == EINTR || errno == EAGAIN)) continue;
        if (n <= 0) {
            /* A pty whose far end closed reports a hang-up until someone opens it again. */
            if (ptySlaveFd >= 0) {
                struct pollfd w = { wakePipe[0], POLLIN, 0 };
                if (poll(&w, 1, 100) > 0) break;
                continue;
            }
            break;
        }
        pthread_mutex_lock(&callbackLock);
        for (i = 0; i < n; i++) {
            if (receiveCallback != NULL) receiveCallback(buf[i]);
        }
        pthread_mutex_unlock(&callbackLock);
    }
    return NULL;
}

static int openPty(void)
{
    const char* runtime = getenv("XDG_RUNTIME_DIR");
    const char* slave;
    char        text[PLATFORM_PATH_MAX + 128];

    portFd = posix_openpt(O_RDWR | O_NOCTTY | O_CLOEXEC);
    if (portFd < 0) {
        warn("could not make a pseudo-terminal", "pty");
        return 0;
    }
    if (grantpt(portFd) != 0 || unlockpt(portFd) != 0 || (slave = ptsname(portFd)) == NULL) {
        warn("could not make a pseudo-terminal", "pty");
        close(portFd);
        portFd = -1;
        return 0;
    }
    ptySlaveFd = open(slave, O_RDWR | O_NOCTTY | O_CLOEXEC);
    if (ptySlaveFd >= 0) makeRaw(ptySlaveFd);

    ptyLink[0] = 0;
    if (runtime && *runtime) {
        snprintf(ptyLink, sizeof(ptyLink), "%s/bluemsx-serial", runtime);
        unlink(ptyLink);
        if (symlink(slave, ptyLink) != 0) ptyLink[0] = 0;
    }
    if (ptyLink[0]) snprintf(text, sizeof(text), "Serial port: %s (also %s)", slave, ptyLink);
    else            snprintf(text, sizeof(text), "Serial port: %s", slave);
    platformFrontendMessage(FRONTEND_MESSAGE_INFO, text);
    return 1;
}

static int openDevice(const char* name)
{
    portFd = open(name, O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    if (portFd < 0) {
        warn(errno == EACCES ? "no permission (is the user in the dialout/uucp group?)"
                             : "could not open it", name);
        return 0;
    }
    /* Blocking from here: the thread polls before reading. */
    fcntl(portFd, F_SETFL, fcntl(portFd, F_GETFL) & ~O_NONBLOCK);
    makeRaw(portFd);
    return 1;
}

static void closeAll(void)
{
    if (threadRunning) {
        UInt8 b = 1;
        while (write(wakePipe[1], &b, 1) < 0 && errno == EINTR) {}
        pthread_join(readThread, NULL);
        threadRunning = 0;
    }
    if (wakePipe[0] >= 0) { close(wakePipe[0]); wakePipe[0] = -1; }
    if (wakePipe[1] >= 0) { close(wakePipe[1]); wakePipe[1] = -1; }
    if (ptySlaveFd >= 0) { close(ptySlaveFd); ptySlaveFd = -1; }
    if (portFd >= 0) { close(portFd); portFd = -1; }
    if (ptyLink[0]) {
        unlink(ptyLink);
        ptyLink[0] = 0;
    }
}

int archUartCreate(void (*archUartReceiveCallback)(UInt8))
{
    Properties* p = platformGetProperties();
    const char* name = p->ports.Com.portName;

    pthread_mutex_lock(&callbackLock);
    receiveCallback = archUartReceiveCallback;
    pthread_mutex_unlock(&callbackLock);

    if (portFd >= 0) return 1;          /* already open, as Win32Uart.c */
    if (name[0] == 0) return 0;

    if (strcmp(name, "pty") == 0 ? !openPty() : !openDevice(name)) return 0;

    if (pipe(wakePipe) != 0) {
        closeAll();
        return 0;
    }
    fcntl(wakePipe[0], F_SETFD, FD_CLOEXEC);
    fcntl(wakePipe[1], F_SETFD, FD_CLOEXEC);
    if (pthread_create(&readThread, NULL, readLoop, NULL) != 0) {
        closeAll();
        return 0;
    }
    threadRunning = 1;
    return 1;
}

void archUartDestroy(void)
{
    pthread_mutex_lock(&callbackLock);
    receiveCallback = NULL;
    pthread_mutex_unlock(&callbackLock);
    closeAll();
}

void archUartTransmit(UInt8 value)
{
    if (portFd < 0) return;
    while (write(portFd, &value, 1) < 0 && errno == EINTR) {}
}

/* ---- Ports for the Ports properties --------------------------------------- */

#ifdef __linux__
/* /dev/ttyS0..31 always exist; only those with a UART behind are real. */
static int realLegacyPort(const char* path)
{
    struct serial_struct info;
    int fd = open(path, O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    int real = 0;

    if (fd < 0) return 0;
    if (ioctl(fd, TIOCGSERIAL, &info) == 0) real = info.type != PORT_UNKNOWN;
    close(fd);
    return real;
}
#endif

static int compareNames(const void* a, const void* b)
{
    return strcmp((const char*)a, (const char*)b);
}

int platformSerialListPorts(char names[][256], int max)
{
    static const char* prefixes[] = {
        "ttyUSB", "ttyACM", "ttyS", "ttyAMA", "rfcomm",  /* Linux */
        "cuaU", "cuau",                                  /* FreeBSD */
        NULL
    };
    char (*found)[256] = NULL;
    int  count = 0, cap = 0, i;
    DIR* dir = opendir("/dev");
    struct dirent* e;

    if (dir == NULL) return 0;
    while ((e = readdir(dir)) != NULL) {
        char path[300];
        int  match = 0, k;

        for (k = 0; prefixes[k]; k++) {
            size_t len = strlen(prefixes[k]);
            if (strncmp(e->d_name, prefixes[k], len) == 0 && e->d_name[len] >= '0' && e->d_name[len] <= '9') {
                match = 1;
                break;
            }
        }
        /* FreeBSD's .init/.lock nodes are not ports. */
        if (!match || strchr(e->d_name, '.')) continue;
        snprintf(path, sizeof(path), "/dev/%s", e->d_name);
#ifdef __linux__
        if (strncmp(e->d_name, "ttyS", 4) == 0 && !realLegacyPort(path)) continue;
#endif
        if (count == cap) {
            void* grown = realloc(found, (size_t)(cap ? cap * 2 : 16) * 256);
            if (grown == NULL) break;
            found = (char (*)[256])grown;
            cap = cap ? cap * 2 : 16;
        }
        snprintf(found[count++], 256, "%s", path);
    }
    closedir(dir);

    if (count > 1) qsort(found, (size_t)count, 256, compareNames);
    for (i = 0; i < count && i < max; i++) memcpy(names[i], found[i], 256);
    free(found);
    return count;
}
