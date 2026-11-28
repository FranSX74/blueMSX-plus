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
** call, and sends with archEthSendPacket. libslirp is not thread safe, so it
** runs on a thread of its own, fed through queues.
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
#include <arpa/inet.h>
#include <netinet/in.h>
#include <slirp/libslirp.h>
#endif

#define MAX_FRAME   2048
#define QUEUE_SLOTS 128

static const UInt8 defaultMac[6] = { 0x02, 0x42, 0x4d, 0x53, 0x58, 0x01 };   /* local, "BMSX" */

static void tell(FrontendMessageKind kind, const char* text)
{
    platformFrontendMessage(kind, text);
}

/* ---- Frame queues ------------------------------------------------------------ */

typedef struct {
    UInt8  data[QUEUE_SLOTS][MAX_FRAME];
    UInt32 length[QUEUE_SLOTS];
    int    head, tail;              /* head == tail: empty */
    pthread_mutex_t lock;
} FrameQueue;

static int queuePush(FrameQueue* q, const UInt8* data, size_t length)
{
    int next, ok = 0;

    if (length > MAX_FRAME) return 0;
    pthread_mutex_lock(&q->lock);
    next = (q->head + 1) % QUEUE_SLOTS;
    if (next != q->tail) {          /* full: drop, as a busy card would */
        memcpy(q->data[q->head], data, length);
        q->length[q->head] = (UInt32)length;
        q->head = next;
        ok = 1;
    }
    pthread_mutex_unlock(&q->lock);
    return ok;
}

/* Copies the oldest frame into `out`; returns its length, or 0. */
static UInt32 queuePop(FrameQueue* q, UInt8* out)
{
    UInt32 length = 0;

    pthread_mutex_lock(&q->lock);
    if (q->tail != q->head) {
        length = q->length[q->tail];
        memcpy(out, q->data[q->tail], length);
        q->tail = (q->tail + 1) % QUEUE_SLOTS;
    }
    pthread_mutex_unlock(&q->lock);
    return length;
}

static void queueClear(FrameQueue* q)
{
    pthread_mutex_lock(&q->lock);
    q->head = q->tail = 0;
    pthread_mutex_unlock(&q->lock);
}

static FrameQueue toGuest = { .lock = PTHREAD_MUTEX_INITIALIZER };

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

/* ---- User-mode networking (libslirp) ----------------------------------------- */

#ifdef BLUEMSX_HAVE_SLIRP

typedef struct SlirpTimer {
    SlirpTimerCb       cb;
    void*              opaque;
    int64_t            expire;      /* ms, -1 = stopped */
    struct SlirpTimer* next;
} SlirpTimer;

static Slirp*       slirp;
static pthread_t    slirpThread;
static int          slirpRunning;
static int          wakePipe[2] = { -1, -1 };
static volatile int slirpStop;
static SlirpTimer*  timers;         /* only touched on the slirp thread */
static FrameQueue   toSlirp = { .lock = PTHREAD_MUTEX_INITIALIZER };

static struct pollfd* pollFds;
static int            pollCount, pollCap;

static int64_t nowNs(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

static void wake(void)
{
    UInt8 b = 1;
    if (wakePipe[1] >= 0) while (write(wakePipe[1], &b, 1) < 0 && errno == EINTR) {}
}

static slirp_ssize_t cbSendPacket(const void* buf, size_t len, void* opaque)
{
    (void)opaque;
    queuePush(&toGuest, (const UInt8*)buf, len);
    return (slirp_ssize_t)len;
}

static void cbGuestError(const char* msg, void* opaque)
{
    (void)opaque;
    fprintf(stderr, "blueMSX+ network: %s\n", msg);
}

static int64_t cbClockGetNs(void* opaque)
{
    (void)opaque;
    return nowNs();
}

static void* cbTimerNew(SlirpTimerCb cb, void* cbOpaque, void* opaque)
{
    SlirpTimer* t = (SlirpTimer*)calloc(1, sizeof(SlirpTimer));
    (void)opaque;
    if (t == NULL) return NULL;
    t->cb = cb;
    t->opaque = cbOpaque;
    t->expire = -1;
    t->next = timers;
    timers = t;
    return t;
}

static void cbTimerFree(void* timer, void* opaque)
{
    SlirpTimer** p = &timers;
    (void)opaque;
    while (*p) {
        if (*p == timer) {
            *p = ((SlirpTimer*)timer)->next;
            free(timer);
            return;
        }
        p = &(*p)->next;
    }
}

static void cbTimerMod(void* timer, int64_t expireMs, void* opaque)
{
    (void)opaque;
    ((SlirpTimer*)timer)->expire = expireMs;
}

static void cbRegisterPollFd(int fd, void* opaque) { (void)fd; (void)opaque; }
static void cbUnregisterPollFd(int fd, void* opaque) { (void)fd; (void)opaque; }
static void cbNotify(void* opaque) { (void)opaque; wake(); }

static const SlirpCb slirpCallbacks = {
    .send_packet        = cbSendPacket,
    .guest_error        = cbGuestError,
    .clock_get_ns       = cbClockGetNs,
    .timer_new          = cbTimerNew,
    .timer_free         = cbTimerFree,
    .timer_mod          = cbTimerMod,
    .register_poll_fd   = cbRegisterPollFd,
    .unregister_poll_fd = cbUnregisterPollFd,
    .notify             = cbNotify,
};

static int slirpEvents(int events)
{
    int e = 0;
    if (events & SLIRP_POLL_IN)  e |= POLLIN;
    if (events & SLIRP_POLL_OUT) e |= POLLOUT;
    if (events & SLIRP_POLL_PRI) e |= POLLPRI;
    if (events & SLIRP_POLL_ERR) e |= POLLERR;
    if (events & SLIRP_POLL_HUP) e |= POLLHUP;
    return e;
}

static int cbAddPoll(int fd, int events, void* opaque)
{
    (void)opaque;
    if (pollCount == pollCap) {
        int   cap = pollCap ? pollCap * 2 : 32;
        void* grown = realloc(pollFds, (size_t)cap * sizeof(struct pollfd));
        if (grown == NULL) return -1;
        pollFds = (struct pollfd*)grown;
        pollCap = cap;
    }
    pollFds[pollCount].fd = fd;
    pollFds[pollCount].events = (short)slirpEvents(events);
    pollFds[pollCount].revents = 0;
    return pollCount++;
}

static int cbGetREvents(int idx, void* opaque)
{
    int r, e = 0;
    (void)opaque;
    if (idx < 0 || idx >= pollCount) return 0;
    r = pollFds[idx].revents;
    if (r & POLLIN)  e |= SLIRP_POLL_IN;
    if (r & POLLOUT) e |= SLIRP_POLL_OUT;
    if (r & POLLPRI) e |= SLIRP_POLL_PRI;
    if (r & POLLERR) e |= SLIRP_POLL_ERR;
    if (r & POLLHUP) e |= SLIRP_POLL_HUP;
    return e;
}

static void runTimers(void)
{
    int64_t now = nowNs() / 1000000;
    int again = 1;

    /* A callback may free or add timers: start over after each one. */
    while (again) {
        SlirpTimer* t;
        again = 0;
        for (t = timers; t; t = t->next) {
            if (t->expire >= 0 && t->expire <= now) {
                t->expire = -1;
                t->cb(t->opaque);
                again = 1;
                break;
            }
        }
    }
}

static void* slirpLoop(void* arg)
{
    static UInt8 frame[MAX_FRAME];
    (void)arg;

    while (!slirpStop) {
        uint32_t timeout = 100;
        UInt32   length;
        int      n;

        while ((length = queuePop(&toSlirp, frame)) > 0) {
            slirp_input(slirp, frame, (int)length);
        }

        pollCount = 0;
        cbAddPoll(wakePipe[0], SLIRP_POLL_IN, NULL);
        slirp_pollfds_fill(slirp, &timeout, cbAddPoll, NULL);
        {
            int64_t now = nowNs() / 1000000;
            SlirpTimer* t;
            for (t = timers; t; t = t->next) {
                if (t->expire >= 0) {
                    int64_t left = t->expire - now;
                    if (left < 0) left = 0;
                    if ((uint32_t)left < timeout) timeout = (uint32_t)left;
                }
            }
        }
        n = poll(pollFds, (nfds_t)pollCount, (int)timeout);
        if (n > 0 && (pollFds[0].revents & POLLIN)) {
            UInt8 drain[64];
            while (read(wakePipe[0], drain, sizeof(drain)) > 0) {}
        }
        slirp_pollfds_poll(slirp, n < 0, cbGetREvents, NULL);
        runTimers();
    }
    return NULL;
}

/* "tcp:2323-23,udp:6000-6000"; a bare "2323-23" is TCP. */
static void addForwards(const char* list)
{
    char  copy[256];
    char* save = NULL;
    char* item;
    struct in_addr any, guest;   /* `any`: where the host listens */

    any.s_addr = htonl(INADDR_LOOPBACK);     /* this computer only, not the LAN */
    inet_pton(AF_INET, "10.0.2.15", &guest);
    snprintf(copy, sizeof(copy), "%s", list);
    for (item = strtok_r(copy, ", ", &save); item; item = strtok_r(NULL, ", ", &save)) {
        int  udp = 0, hostPort, guestPort;
        char text[160];
        if (strncmp(item, "udp:", 4) == 0) { udp = 1; item += 4; }
        else if (strncmp(item, "tcp:", 4) == 0) item += 4;
        if (sscanf(item, "%d-%d", &hostPort, &guestPort) != 2 ||
            hostPort <= 0 || hostPort > 65535 || guestPort <= 0 || guestPort > 65535) {
            snprintf(text, sizeof(text), "Network: forward \"%s\" not understood (use tcp:HOST-MSX)", item);
            tell(FRONTEND_MESSAGE_WARNING, text);
            continue;
        }
        if (slirp_add_hostfwd(slirp, udp, any, hostPort, guest, guestPort) < 0) {
            snprintf(text, sizeof(text), "Network: cannot forward host port %d (%s)", hostPort, strerror(errno));
            tell(FRONTEND_MESSAGE_WARNING, text);
        }
    }
}

static int slirpOpen(void)
{
    SlirpConfig cfg;

    memset(&cfg, 0, sizeof(cfg));
    cfg.version = 1;
    cfg.in_enabled = true;
    inet_pton(AF_INET, "10.0.2.0", &cfg.vnetwork);
    inet_pton(AF_INET, "255.255.255.0", &cfg.vnetmask);
    inet_pton(AF_INET, "10.0.2.2", &cfg.vhost);
    inet_pton(AF_INET, "10.0.2.15", &cfg.vdhcp_start);
    inet_pton(AF_INET, "10.0.2.3", &cfg.vnameserver);
    cfg.vhostname = "msx";
    cfg.if_mtu = 1500;
    cfg.if_mru = 1500;

    slirpStop = 0;
    if (pipe(wakePipe) != 0) return 0;
    fcntl(wakePipe[0], F_SETFL, O_NONBLOCK);
    fcntl(wakePipe[0], F_SETFD, FD_CLOEXEC);
    fcntl(wakePipe[1], F_SETFD, FD_CLOEXEC);

    slirp = slirp_new(&cfg, &slirpCallbacks, NULL);
    if (slirp == NULL) {
        tell(FRONTEND_MESSAGE_WARNING, "Network: libslirp could not start");
        close(wakePipe[0]); close(wakePipe[1]);
        wakePipe[0] = wakePipe[1] = -1;
        return 0;
    }
    addForwards(platformGetProperties()->ports.Eth.hostFwd);
    queueClear(&toSlirp);
    if (pthread_create(&slirpThread, NULL, slirpLoop, NULL) != 0) {
        slirp_cleanup(slirp);
        slirp = NULL;
        return 0;
    }
    slirpRunning = 1;
    return 1;
}

static void slirpClose(void)
{
    if (slirpRunning) {
        slirpStop = 1;
        wake();
        pthread_join(slirpThread, NULL);
        slirpRunning = 0;
    }
    if (slirp) {
        slirp_cleanup(slirp);
        slirp = NULL;
    }
    while (timers) {
        SlirpTimer* t = timers;
        timers = t->next;
        free(t);
    }
    if (wakePipe[0] >= 0) { close(wakePipe[0]); wakePipe[0] = -1; }
    if (wakePipe[1] >= 0) { close(wakePipe[1]); wakePipe[1] = -1; }
}

#endif /* BLUEMSX_HAVE_SLIRP */

/* ---- Arch interface -------------------------------------------------------- */

typedef enum { ETH_NONE, ETH_USER, ETH_TAP } EthMode;
static EthMode mode = ETH_NONE;
static int     cardPresent;         /* between the core's create and destroy */

static void ethOpen(void)
{
    Properties* p = platformGetProperties();
    const char* hostIf = p->ports.Eth.hostIf;

    queueClear(&toGuest);
    if (p->ports.Eth.disabled) return;

    if (strcmp(hostIf, "user") == 0) {
#ifdef BLUEMSX_HAVE_SLIRP
        if (slirpOpen()) mode = ETH_USER;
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
    if (mode == ETH_USER) slirpClose();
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
        if (!queuePush(&toSlirp, buffer, length)) return 0;
        wake();
        return 1;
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
    case ETH_USER:
        *length = queuePop(&toGuest, frame);
        break;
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
