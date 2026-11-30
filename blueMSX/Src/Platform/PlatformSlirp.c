/*****************************************************************************
** blueMSX+ native port - user-mode networking with libslirp
**
** ports.Eth.hostIf "user": a NAT router inside the emulator (DHCP gives
** 10.0.2.15, gateway 10.0.2.2, DNS 10.0.2.3). No privileges or setup;
** ports.Eth.hostFwd lists ports of this computer (127.0.0.1) forwarded to the
** MSX ("tcp:2323-23,udp:6000-6000"). Used by PlatformEth.c and, on Windows,
** by PlatformEthWin.c.
**
** libslirp is not thread safe, so it runs on a thread of its own, fed through
** queues: the emulator thread pushes the card's frames and pops the frames
** for the card. The thread sleeps in poll() (WSAPoll() on Windows) on
** libslirp's sockets plus one of its own that wakes it: a pipe on POSIX, a
** UDP socket on 127.0.0.1 that sends to itself on Windows.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <time.h>
#include <unistd.h>
#endif

#include "PlatformSlirp.h"
#include "Properties.h"
#include "Platform.h"
#include "PlatformInternal.h"
#include "PlatformCompat.h"

#include <slirp/libslirp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The socket API (libslirp 4.8) is the one that holds a Windows SOCKET. */
#if defined(SLIRP_CHECK_VERSION)
#if SLIRP_CHECK_VERSION(4, 8, 0)
#define SOCKET_API 1
#endif
#endif
#ifndef SOCKET_API
#define SOCKET_API 0
#ifdef _WIN32
#error "libslirp 4.8 or later is needed on Windows"
#endif
#endif

#define MAX_FRAME   2048
#define QUEUE_SLOTS 128

static void tell(FrontendMessageKind kind, const char* text)
{
    platformFrontendMessage(kind, text);
}

/* ---- Small portability layer ------------------------------------------------ */

#ifdef _WIN32
typedef SRWLOCK         Lock;
#define LOCK_INIT       SRWLOCK_INIT
#define lockTake(l)     AcquireSRWLockExclusive(l)
#define lockGive(l)     ReleaseSRWLockExclusive(l)
typedef WSAPOLLFD       PollFd;
typedef slirp_os_socket PollSocket;
#define pollWait(fds, n, ms) WSAPoll((fds), (ULONG)(n), (ms))
#else
typedef pthread_mutex_t Lock;
#define LOCK_INIT       PTHREAD_MUTEX_INITIALIZER
#define lockTake(l)     pthread_mutex_lock(l)
#define lockGive(l)     pthread_mutex_unlock(l)
typedef struct pollfd   PollFd;
typedef int             PollSocket;
#define pollWait(fds, n, ms) poll((fds), (nfds_t)(n), (ms))
#endif

static int64_t nowNs(void)
{
#ifdef _WIN32
    static LARGE_INTEGER freq;
    LARGE_INTEGER now;
    if (freq.QuadPart == 0) QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    return (int64_t)((double)now.QuadPart * 1e9 / (double)freq.QuadPart);
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
#endif
}

/* ---- Frame queues ------------------------------------------------------------ */

typedef struct {
    UInt8  data[QUEUE_SLOTS][MAX_FRAME];
    UInt32 length[QUEUE_SLOTS];
    int    head, tail;              /* head == tail: empty */
    Lock   lock;
} FrameQueue;

static int queuePush(FrameQueue* q, const UInt8* data, size_t length)
{
    int next, ok = 0;

    if (length > MAX_FRAME) return 0;
    lockTake(&q->lock);
    next = (q->head + 1) % QUEUE_SLOTS;
    if (next != q->tail) {          /* full: drop, as a busy card would */
        memcpy(q->data[q->head], data, length);
        q->length[q->head] = (UInt32)length;
        q->head = next;
        ok = 1;
    }
    lockGive(&q->lock);
    return ok;
}

/* Copies the oldest frame into `out`; returns its length, or 0. */
static UInt32 queuePop(FrameQueue* q, UInt8* out)
{
    UInt32 length = 0;

    lockTake(&q->lock);
    if (q->tail != q->head) {
        length = q->length[q->tail];
        memcpy(out, q->data[q->tail], length);
        q->tail = (q->tail + 1) % QUEUE_SLOTS;
    }
    lockGive(&q->lock);
    return length;
}

static void queueClear(FrameQueue* q)
{
    lockTake(&q->lock);
    q->head = q->tail = 0;
    lockGive(&q->lock);
}

static FrameQueue toGuest = { .lock = LOCK_INIT };
static FrameQueue toSlirp = { .lock = LOCK_INIT };

/* ---- Waking the thread ------------------------------------------------------ */

#ifdef _WIN32
static SOCKET             wakeSocket = INVALID_SOCKET;
static struct sockaddr_in wakeAddr;

static int wakeOpen(void)
{
    WSADATA     wsa;
    u_long      nonBlocking = 1;
    int         len = sizeof(wakeAddr);

    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return 0;
    wakeSocket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (wakeSocket == INVALID_SOCKET) return 0;
    memset(&wakeAddr, 0, sizeof(wakeAddr));
    wakeAddr.sin_family = AF_INET;
    wakeAddr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(wakeSocket, (struct sockaddr*)&wakeAddr, sizeof(wakeAddr)) != 0 ||
        getsockname(wakeSocket, (struct sockaddr*)&wakeAddr, &len) != 0) {
        closesocket(wakeSocket);
        wakeSocket = INVALID_SOCKET;
        return 0;
    }
    ioctlsocket(wakeSocket, FIONBIO, &nonBlocking);
    return 1;
}

static void wake(void)
{
    char b = 1;
    if (wakeSocket != INVALID_SOCKET) {
        sendto(wakeSocket, &b, 1, 0, (struct sockaddr*)&wakeAddr, sizeof(wakeAddr));
    }
}

static void wakeDrain(void)
{
    char drain[64];
    while (recv(wakeSocket, drain, sizeof(drain), 0) > 0) {}
}

static void wakeClose(void)
{
    if (wakeSocket != INVALID_SOCKET) {
        closesocket(wakeSocket);
        wakeSocket = INVALID_SOCKET;
        WSACleanup();
    }
}
#define WAKE_SOCKET wakeSocket
#else
static int wakePipe[2] = { -1, -1 };

static int wakeOpen(void)
{
    if (pipe(wakePipe) != 0) return 0;
    fcntl(wakePipe[0], F_SETFL, O_NONBLOCK);
    fcntl(wakePipe[0], F_SETFD, FD_CLOEXEC);
    fcntl(wakePipe[1], F_SETFD, FD_CLOEXEC);
    return 1;
}

static void wake(void)
{
    UInt8 b = 1;
    if (wakePipe[1] >= 0) while (write(wakePipe[1], &b, 1) < 0 && errno == EINTR) {}
}

static void wakeDrain(void)
{
    UInt8 drain[64];
    while (read(wakePipe[0], drain, sizeof(drain)) > 0) {}
}

static void wakeClose(void)
{
    if (wakePipe[0] >= 0) { close(wakePipe[0]); wakePipe[0] = -1; }
    if (wakePipe[1] >= 0) { close(wakePipe[1]); wakePipe[1] = -1; }
}
#define WAKE_SOCKET wakePipe[0]
#endif

/* ---- libslirp callbacks ------------------------------------------------------ */

typedef struct SlirpTimer {
    SlirpTimerCb       cb;
    void*              opaque;
    int64_t            expire;      /* ms, -1 = stopped */
    struct SlirpTimer* next;
} SlirpTimer;

static Slirp*       slirp;
static int          slirpRunning;
static volatile int slirpStop;
static SlirpTimer*  timers;         /* only touched on the slirp thread */
#ifdef _WIN32
static HANDLE       slirpThread;
#else
static pthread_t    slirpThread;
#endif

static PollFd* pollFds;
static int     pollCount, pollCap;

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

static void cbNotify(void* opaque) { (void)opaque; wake(); }

#if SOCKET_API
static void cbRegisterPollSocket(slirp_os_socket s, void* opaque) { (void)s; (void)opaque; }
static void cbUnregisterPollSocket(slirp_os_socket s, void* opaque) { (void)s; (void)opaque; }
#else
static void cbRegisterPollFd(int fd, void* opaque) { (void)fd; (void)opaque; }
static void cbUnregisterPollFd(int fd, void* opaque) { (void)fd; (void)opaque; }
#endif

static const SlirpCb slirpCallbacks = {
    .send_packet            = cbSendPacket,
    .guest_error            = cbGuestError,
    .clock_get_ns           = cbClockGetNs,
    .timer_new              = cbTimerNew,
    .timer_free             = cbTimerFree,
    .timer_mod              = cbTimerMod,
#if SOCKET_API
    .notify                 = cbNotify,
    .register_poll_socket   = cbRegisterPollSocket,
    .unregister_poll_socket = cbUnregisterPollSocket,
#else
    .register_poll_fd       = cbRegisterPollFd,
    .unregister_poll_fd     = cbUnregisterPollFd,
    .notify                 = cbNotify,
#endif
};

/* WSAPoll refuses POLLPRI and takes no error flags in `events`: only ask for
** reading and writing there, as QEMU does. */
static int slirpEvents(int events)
{
    int e = 0;
#ifdef _WIN32
    if (events & SLIRP_POLL_IN)  e |= POLLRDNORM;
    if (events & SLIRP_POLL_OUT) e |= POLLWRNORM;
#else
    if (events & SLIRP_POLL_IN)  e |= POLLIN;
    if (events & SLIRP_POLL_OUT) e |= POLLOUT;
    if (events & SLIRP_POLL_PRI) e |= POLLPRI;
    if (events & SLIRP_POLL_ERR) e |= POLLERR;
    if (events & SLIRP_POLL_HUP) e |= POLLHUP;
#endif
    return e;
}

static int addPoll(PollSocket fd, int events, void* opaque)
{
    (void)opaque;
    if (pollCount == pollCap) {
        int   cap = pollCap ? pollCap * 2 : 32;
        void* grown = realloc(pollFds, (size_t)cap * sizeof(PollFd));
        if (grown == NULL) return -1;
        pollFds = (PollFd*)grown;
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
#ifdef _WIN32
    if (r & (POLLRDNORM | POLLRDBAND)) e |= SLIRP_POLL_IN;
    if (r & POLLWRNORM)                e |= SLIRP_POLL_OUT;
    if (r & POLLERR)                   e |= SLIRP_POLL_ERR;
    if (r & POLLHUP)                   e |= SLIRP_POLL_IN | SLIRP_POLL_HUP;
#else
    if (r & POLLIN)  e |= SLIRP_POLL_IN;
    if (r & POLLOUT) e |= SLIRP_POLL_OUT;
    if (r & POLLPRI) e |= SLIRP_POLL_PRI;
    if (r & POLLERR) e |= SLIRP_POLL_ERR;
    if (r & POLLHUP) e |= SLIRP_POLL_HUP;
#endif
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

/* ---- The thread -------------------------------------------------------------- */

static void slirpLoop(void)
{
    static UInt8 frame[MAX_FRAME];

    while (!slirpStop) {
        uint32_t timeout = 100;
        UInt32   length;
        int      n;

        while ((length = queuePop(&toSlirp, frame)) > 0) {
            slirp_input(slirp, frame, (int)length);
        }

        pollCount = 0;
        addPoll(WAKE_SOCKET, SLIRP_POLL_IN, NULL);
#if SOCKET_API
        slirp_pollfds_fill_socket(slirp, &timeout, addPoll, NULL);
#else
        slirp_pollfds_fill(slirp, &timeout, addPoll, NULL);
#endif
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
        n = pollWait(pollFds, pollCount, (int)timeout);
        if (n > 0 && pollFds[0].revents) wakeDrain();
        slirp_pollfds_poll(slirp, n < 0, cbGetREvents, NULL);
        runTimers();
    }
}

#ifdef _WIN32
static DWORD WINAPI slirpThreadMain(LPVOID arg) { (void)arg; slirpLoop(); return 0; }
#else
static void* slirpThreadMain(void* arg) { (void)arg; slirpLoop(); return NULL; }
#endif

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
            snprintf(text, sizeof(text), "Network: cannot forward host port %d (it is in use?)", hostPort);
            tell(FRONTEND_MESSAGE_WARNING, text);
        }
    }
}

/* ---- What PlatformEth.c / PlatformEthWin.c call ------------------------------ */

int slirpNetOpen(void)
{
    SlirpConfig cfg;

    memset(&cfg, 0, sizeof(cfg));
    cfg.version = SOCKET_API ? 6 : 1;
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
    queueClear(&toGuest);
    queueClear(&toSlirp);
    if (!wakeOpen()) {
        wakeClose();
        return 0;
    }

    slirp = slirp_new(&cfg, &slirpCallbacks, NULL);
    if (slirp == NULL) {
        tell(FRONTEND_MESSAGE_WARNING, "Network: libslirp could not start");
        wakeClose();
        return 0;
    }
    addForwards(platformGetProperties()->ports.Eth.hostFwd);
#ifdef _WIN32
    slirpThread = CreateThread(NULL, 0, slirpThreadMain, NULL, 0, NULL);
    if (slirpThread == NULL) {
#else
    if (pthread_create(&slirpThread, NULL, slirpThreadMain, NULL) != 0) {
#endif
        slirp_cleanup(slirp);
        slirp = NULL;
        wakeClose();
        return 0;
    }
    slirpRunning = 1;
    return 1;
}

void slirpNetClose(void)
{
    if (slirpRunning) {
        slirpStop = 1;
        wake();
#ifdef _WIN32
        WaitForSingleObject(slirpThread, INFINITE);
        CloseHandle(slirpThread);
#else
        pthread_join(slirpThread, NULL);
#endif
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
    wakeClose();
    queueClear(&toGuest);
}

int slirpNetSend(const UInt8* buffer, UInt32 length)
{
    if (!queuePush(&toSlirp, buffer, length)) return 0;
    wake();
    return 1;
}

UInt32 slirpNetRecv(UInt8* frame)
{
    return queuePop(&toGuest, frame);
}
