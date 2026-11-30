/*****************************************************************************
** blueMSX+ native port - host network for the emulated RTL8019 (ObsoNET etc.)
**
** ports.Eth.hostIf picks where the card's frames go:
**   "user"      user-mode networking with libslirp: a NAT router inside the
**               emulator (DHCP gives 10.0.2.15, gateway 10.0.2.2, DNS
**               10.0.2.3). No privileges or setup; ports.Eth.hostFwd lists
**               ports of this computer (127.0.0.1) forwarded to the MSX
**               ("tcp:2323-23,udp:6000-6000").
**   "tap:NAME"  a TAP interface made beforehand by root, owned by the user
**               (ip tuntap add dev NAME mode tap user $USER), bridged or
**               NATed as the user likes. FreeBSD: /dev/NAME.
**   ""          no network: the card sees no link partner.
**
** The core polls archEthRecvPacket from the emulator thread, one frame per
** call, and sends with archEthSendPacket. The libslirp side is
** PlatformSlirp.c, shared with Windows.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#include "ArchEth.h"
#include "Properties.h"
#include "Platform.h"
#include "PlatformInternal.h"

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
#include <time.h>
#include <unistd.h>
#ifdef __linux__
#include <linux/if.h>
#include <linux/if_tun.h>
#endif
#ifdef BLUEMSX_HAVE_SLIRP
#include "PlatformSlirp.h"
#endif

#define MAX_FRAME   2048

static const UInt8 defaultMac[6] = { 0x02, 0x42, 0x4d, 0x53, 0x58, 0x01 };   /* local, "BMSX" */

static void tell(FrontendMessageKind kind, const char* text)
{
    platformFrontendMessage(kind, text);
}

/* ---- MAC ----------------------------------------------------------------------- */

static int parseMac(UInt8* mac, const char* text)
{
    unsigned v[6];
    int i;

    if (sscanf(text, "%x:%x:%x:%x:%x:%x", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) != 6 &&
        sscanf(text, "%x-%x-%x-%x-%x-%x", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) != 6) {
        return 0;
    }
    for (i = 0; i < 6; i++) {
        if (v[i] > 255) return 0;
        mac[i] = (UInt8)v[i];
    }
    /* The default "00:00:00:00:00:00" means "pick one". */
    return (v[0] | v[1] | v[2] | v[3] | v[4] | v[5]) != 0;
}

void archEthGetMacAddress(UInt8* macAddress)
{
    if (!parseMac(macAddress, platformGetProperties()->ports.Eth.macAddress)) {
        memcpy(macAddress, defaultMac, 6);
    }
}

/* ---- TAP ------------------------------------------------------------------------ */

static int tapFd = -1;

static int tapOpen(const char* name)
{
    char text[256];

#ifdef __linux__
    struct ifreq ifr;

    tapFd = open("/dev/net/tun", O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (tapFd < 0) {
        snprintf(text, sizeof(text), "Network: cannot open /dev/net/tun (%s)", strerror(errno));
        tell(FRONTEND_MESSAGE_WARNING, text);
        return 0;
    }
    memset(&ifr, 0, sizeof(ifr));
    ifr.ifr_flags = IFF_TAP | IFF_NO_PI;
    snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%s", name);
    if (ioctl(tapFd, TUNSETIFF, &ifr) < 0) {
        snprintf(text, sizeof(text),
                 "Network: cannot use TAP interface %s (%s). Make it once as root: "
                 "ip tuntap add dev %s mode tap user $USER", name, strerror(errno), name);
        tell(FRONTEND_MESSAGE_WARNING, text);
        close(tapFd);
        tapFd = -1;
        return 0;
    }
#else
    char path[300];

    snprintf(path, sizeof(path), "/dev/%s", name);
    tapFd = open(path, O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (tapFd < 0) {
        snprintf(text, sizeof(text), "Network: cannot open %s (%s)", path, strerror(errno));
        tell(FRONTEND_MESSAGE_WARNING, text);
        return 0;
    }
#endif
    return 1;
}

static void tapClose(void)
{
    if (tapFd >= 0) {
        close(tapFd);
        tapFd = -1;
    }
}

/* ---- Arch interface -------------------------------------------------------- */

typedef enum { ETH_NONE, ETH_USER, ETH_TAP } EthMode;
static EthMode mode = ETH_NONE;
static int     cardPresent;         /* between the core's create and destroy */

static void ethOpen(void)
{
    Properties* p = platformGetProperties();
    const char* hostIf = p->ports.Eth.hostIf;

    if (p->ports.Eth.disabled) return;

    if (strcmp(hostIf, "user") == 0) {
#ifdef BLUEMSX_HAVE_SLIRP
        if (slirpNetOpen()) mode = ETH_USER;
#else
        tell(FRONTEND_MESSAGE_WARNING, "Network: this build has no user-mode networking (libslirp); use a TAP interface");
#endif
    }
    else if (strncmp(hostIf, "tap:", 4) == 0 && hostIf[4]) {
        if (tapOpen(hostIf + 4)) mode = ETH_TAP;
    }
}

static void ethClose(void)
{
#ifdef BLUEMSX_HAVE_SLIRP
    if (mode == ETH_USER) slirpNetClose();
#endif
    if (mode == ETH_TAP) tapClose();
    mode = ETH_NONE;
}

void archEthCreate(void)
{
    ethClose();
    cardPresent = 1;
    ethOpen();
}

void archEthDestroy(void)
{
    ethClose();
    cardPresent = 0;
}

/* After the network properties change; the emulator is paused. */
void platformEthRestart(void)
{
    if (!cardPresent) return;
    ethClose();
    ethOpen();
}

int archEthSendPacket(UInt8* buffer, UInt32 length)
{
    switch (mode) {
#ifdef BLUEMSX_HAVE_SLIRP
    case ETH_USER:
        return slirpNetSend(buffer, length);
#endif
    case ETH_TAP: {
        ssize_t n;
        while ((n = write(tapFd, buffer, length)) < 0 && errno == EINTR) {}
        return n == (ssize_t)length;
    }
    default:
        return 0;
    }
}

int archEthRecvPacket(UInt8** buffer, UInt32* length)
{
    static UInt8 frame[MAX_FRAME];

    switch (mode) {
#ifdef BLUEMSX_HAVE_SLIRP
    case ETH_USER:
        *length = slirpNetRecv(frame);
        break;
#endif
    case ETH_TAP: {
        ssize_t n = read(tapFd, frame, sizeof(frame));
        *length = n > 0 ? (UInt32)n : 0;
        break;
    }
    default:
        *length = 0;
    }
    if (*length == 0) return 0;
    *buffer = frame;
    return 1;
}

/* ---- Choices for the Ports properties ------------------------------------- */

int platformEthUserAvailable(void)
{
#ifdef BLUEMSX_HAVE_SLIRP
    return 1;
#else
    return 0;
#endif
}

/* Bridging through Npcap is Windows only (PlatformEthWin.c). */
int platformEthListBridges(char names[][64], char labels[][192], int max)
{
    (void)names;
    (void)labels;
    (void)max;
    return 0;
}

/* TAP interfaces that exist now (Linux: /sys/class/net/<name>/tun_flags). */
int platformEthListTaps(char names[][64], int max)
{
    int  n = 0;
#ifdef __linux__
    DIR* dir = opendir("/sys/class/net");
    struct dirent* e;

    if (dir == NULL) return 0;
    while ((e = readdir(dir)) != NULL) {
        char path[300];
        char flags[32] = "";
        FILE* f;
        if (e->d_name[0] == '.') continue;
        snprintf(path, sizeof(path), "/sys/class/net/%s/tun_flags", e->d_name);
        f = fopen(path, "r");
        if (f == NULL) continue;
        if (fgets(flags, sizeof(flags), f) && (strtoul(flags, NULL, 16) & IFF_TAP)) {
            if (n < max) snprintf(names[n], 64, "%.63s", e->d_name);
            n++;
        }
        fclose(f);
    }
    closedir(dir);
#else
    DIR* dir = opendir("/dev");
    struct dirent* e;

    if (dir == NULL) return 0;
    while ((e = readdir(dir)) != NULL) {
        if (strncmp(e->d_name, "tap", 3) != 0 || e->d_name[3] < '0' || e->d_name[3] > '9') continue;
        if (n < max) snprintf(names[n], 64, "%.63s", e->d_name);
        n++;
    }
    closedir(dir);
#endif
    return n;
}
