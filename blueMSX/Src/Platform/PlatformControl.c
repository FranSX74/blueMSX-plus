/*****************************************************************************
**
** blueMSX+ platform layer: Agent Control on POSIX. The pieces the Windows
** build has in Win32Control{Socket,Peer,WindowThread,Instance}.c, written on
** BSD sockets and POSIX threads: the loopback server the MCP server talks to,
** its connection, the work it hands to the window's thread, and the instance
** file that tells tools the port and token.
**
** The CMake build on Windows uses Win32ControlSocket.c, Win32ControlPeer.c and
** Win32ControlInstance.c as they are (same instance folder and file as the
** Win32 build, so one bluemsx-mcp finds every blueMSX+); from this file it
** takes the window-thread hand-over, which goes through the frontend's
** agentWake hook rather than a window message, and what the frontends call.
**
** The instance file and screenshots live in $XDG_DATA_HOME/blueMSXplus/agent
** (~/.local/share/blueMSXplus/agent), or ~/Library/Application Support/... on
** macOS: per user, as %LOCALAPPDATA% is on Windows.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
**
******************************************************************************
*/
#include "Platform.h"
#include "PlatformInternal.h"
#include "ControlSocket.h"
#include "ControlPeer.h"
#include "ControlWindowThread.h"
#include "ControlInstance.h"
#include "ControlRequest.h"
#include "ControlHello.h"
#include "ControlSession.h"
#include "ControlBreak.h"
#include "ControlClient.h"
#include "ControlProtocol.h"
#include "ControlStopLog.h"
#include "ControlDebuggerListener.h"
#include "ArchThread.h"
#include "ArchTimer.h"
#include "Debugger.h"
#include "Properties.h"
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/select.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <pthread.h>
#include <signal.h>
#include <dirent.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define AGENT_SUBFOLDER "blueMSXplus/agent"

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

static UInt32 nowMs(void)
{
    return archGetSystemUpTime(1000);
}

/* Sequentially consistent int atomics, for the window-thread hand-over. */
#ifdef _MSC_VER
static int atomicLoad(volatile int* p)        { return (int)InterlockedCompareExchange((volatile LONG*)p, 0, 0); }
static void atomicStore(volatile int* p, int v) { InterlockedExchange((volatile LONG*)p, v); }
static int atomicSwapIf(volatile int* p, int expected, int desired)
{
    return (int)InterlockedCompareExchange((volatile LONG*)p, desired, expected) == expected;
}
#else
static int atomicLoad(volatile int* p)        { return __atomic_load_n(p, __ATOMIC_SEQ_CST); }
static void atomicStore(volatile int* p, int v) { __atomic_store_n(p, v, __ATOMIC_SEQ_CST); }
static int atomicSwapIf(volatile int* p, int expected, int desired)
{
    return __atomic_compare_exchange_n(p, &expected, desired, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
}
#endif

#ifndef _WIN32

/* ---- the serving thread -------------------------------------------------- */

typedef struct {
    pthread_t   id;
    volatile int done;
} Thread;

static void* threadMain(void* arg)
{
    Thread* thread = (Thread*)arg;
    extern void ctrlPlatformAcceptLoop(void);

    ctrlPlatformAcceptLoop();
    atomicStore(&thread->done, 1);
    return NULL;
}

static Thread* threadStart(void)
{
    Thread* thread = (Thread*)calloc(1, sizeof(Thread));

    if (thread == NULL) return NULL;
    if (pthread_create(&thread->id, NULL, threadMain, thread) != 0) {
        free(thread);
        return NULL;
    }
    return thread;
}

static int threadEnded(Thread* thread)
{
    return atomicLoad(&thread->done);
}

/* Non-zero, and the thread joined and freed, once it ended within timeoutMs. */
static int threadJoin(Thread* thread, int timeoutMs)
{
    UInt32 started = nowMs();

    while (!threadEnded(thread)) {
        if ((int)(nowMs() - started) >= timeoutMs) {
            return 0;
        }
        usleep(5000);
    }
    pthread_join(thread->id, NULL);
    free(thread);
    return 1;
}

/* ---- ControlPeer ---------------------------------------------------------- */

static volatile int clientSocket = -1;

void ctrlPeerSet(uintptr_t socketHandle)
{
    clientSocket = (int)(intptr_t)socketHandle;
}

int ctrlPeerGone(void)
{
    int    fd = clientSocket;
    fd_set readable;
    struct timeval now = { 0, 0 };
    char   byte;

    if (fd < 0) {
        return 0;
    }
    FD_ZERO(&readable);
    FD_SET(fd, &readable);
    if (select(fd + 1, &readable, NULL, NULL, &now) <= 0) {
        return 0;
    }
    /* Readable with nothing to read is a close or a reset; data is a pipelined request. */
    return recv(fd, &byte, 1, MSG_PEEK | MSG_DONTWAIT) <= 0;
}

void ctrlPeerShutdown(void)
{
    int fd = clientSocket;

    if (fd >= 0) {
        shutdown(fd, SHUT_RDWR);
    }
}

/* ---- ControlSocket -------------------------------------------------------- */

#define LISTEN_BACKLOG   4
#define HELLO_TIMEOUT_MS 2000
#define JOIN_MS          5000

static int      listenSocket = -1;
static Thread*  thread;
static Thread*  orphan;
static volatile int running;
static int      boundPort;
static void   (*statusListener)(void);

int ctrlSocketIsListening(void)
{
    return running && listenSocket >= 0;
}

int ctrlSocketPort(void)
{
    return boundPort;
}

static int sendAll(int fd, const char* data, int length)
{
    while (length > 0) {
        ssize_t sent = send(fd, data, (size_t)length, MSG_NOSIGNAL);
        if (sent <= 0) {
            if (sent < 0 && errno == EINTR) continue;
            return 0;
        }
        data += sent;
        length -= (int)sent;
    }
    return 1;
}

static int sendLine(int fd, const char* line)
{
    return sendAll(fd, line, (int)strlen(line)) && sendAll(fd, "\n", 1);
}

static void setReceiveTimeout(int fd, int ms)
{
    struct timeval wait;

    wait.tv_sec  = ms / 1000;
    wait.tv_usec = (ms % 1000) * 1000;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof(wait));
}

/* One client at a time: the request handler's reply buffers are shared. */
static void serveClient(int fd)
{
    static char line[CTRL_LINE_MAX];
    static char reply[CTRL_REPLY_MAX];
    int    length = 0;
    int    overlong = 0;
    CtrlClient client = CTRL_CLIENT_NONE;

    setReceiveTimeout(fd, HELLO_TIMEOUT_MS);
    for (;;) {
        char    chunk[4096];
        ssize_t received = recv(fd, chunk, sizeof(chunk), 0);
        int     i;

        if (received < 0 && errno == EINTR) {
            continue;
        }
        if (received <= 0) {
            break;
        }
        for (i = 0; i < (int)received; i++) {
            if (chunk[i] != '\n') {
                if (length < CTRL_LINE_MAX - 1) {
                    line[length++] = chunk[i];
                }
                else {
                    overlong = 1;
                }
                continue;
            }
            line[length] = 0;
            length = 0;

            if (overlong) {
                overlong = 0;
                ctrlRequestRefuseLine(line, reply, sizeof(reply));
                if (!sendLine(fd, reply) || client == CTRL_CLIENT_NONE) {
                    goto finished;
                }
                continue;
            }
            if (client == CTRL_CLIENT_NONE) {
                char hello[256];

                client = ctrlHelloAnswer(line, ctrlInstanceToken(), hello, sizeof(hello));
                if (client == CTRL_CLIENT_NONE) {
                    sendLine(fd, hello);
                    return;
                }
                /* A greeted client may wait as long as it likes between requests. */
                setReceiveTimeout(fd, 0);
                if (!sendLine(fd, hello)) {
                    goto finished;
                }
                continue;
            }
            ctrlRequestHandle(client, line, reply, sizeof(reply));
            if (!sendLine(fd, reply)) {
                goto finished;
            }
        }
    }

finished:
    if (client != CTRL_CLIENT_NONE) {
        ctrlSessionClose(client);
        ctrlClientClose(client);
        ctrlBreakLeft(nowMs());
    }
}

void ctrlPlatformAcceptLoop(void)
{
    sigset_t blocked;

    /* Signals belong to the window's thread. */
    sigfillset(&blocked);
    pthread_sigmask(SIG_BLOCK, &blocked, NULL);

    dbgMarkAgentThread();
    while (running) {
        struct sockaddr_in from;
        socklen_t fromLength = sizeof(from);
        struct timeval slice = { 0, 250000 };
        fd_set waiting;
        int    fd = listenSocket;
        int    accepted;
        int    ready;

        ctrlBreakTick(nowMs());
        if (fd < 0) {
            break;
        }
        FD_ZERO(&waiting);
        FD_SET(fd, &waiting);
        ready = select(fd + 1, &waiting, NULL, NULL, &slice);
        if (ready == 0 || (ready < 0 && errno == EINTR)) {
            continue;
        }
        accepted = ready > 0 ? accept(fd, (struct sockaddr*)&from, &fromLength) : -1;
        if (accepted < 0) {
            if (!running) {
                break;
            }
            archThreadSleep(20);
            continue;
        }
#ifdef SO_NOSIGPIPE
        {
            int on = 1;
            setsockopt(accepted, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
        }
#endif
        /* Redundant with the loopback bind; kept as a defence in depth. */
        if (from.sin_addr.s_addr != htonl(INADDR_LOOPBACK)) {
            close(accepted);
            continue;
        }
        ctrlPeerSet((uintptr_t)accepted);
        serveClient(accepted);
        ctrlPeerSet((uintptr_t)-1);
        close(accepted);
    }
}

void ctrlSocketPoll(void)
{
    if (orphan != NULL && threadEnded(orphan)) {
        threadJoin(orphan, 0);
        orphan = NULL;
        ctrlBreakDropDeparted();
        if (statusListener != NULL) {
            statusListener();
        }
    }
}

void ctrlSocketSetStatusListener(void (*changed)(void))
{
    statusListener = changed;
}

int ctrlSocketOrphanPending(void)
{
    return orphan != NULL;
}

int ctrlSocketStart(void)
{
    struct sockaddr_in address;
    socklen_t addressLength = sizeof(address);
    int on = 1;

    if (running) {
        return 1;
    }
    ctrlSocketPoll();
    if (ctrlGateLevel() == CTRL_GATE_OFF || orphan != NULL) {
        return 0;
    }

    listenSocket = socket(AF_INET, SOCK_STREAM, 0);
    if (listenSocket < 0) {
        return 0;
    }
    fcntl(listenSocket, F_SETFD, FD_CLOEXEC);
    setsockopt(listenSocket, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));

    memset(&address, 0, sizeof(address));
    address.sin_family      = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port        = 0;

    if (bind(listenSocket, (struct sockaddr*)&address, sizeof(address)) != 0 ||
        listen(listenSocket, LISTEN_BACKLOG) != 0 ||
        getsockname(listenSocket, (struct sockaddr*)&address, &addressLength) != 0)
    {
        close(listenSocket);
        listenSocket = -1;
        return 0;
    }
    boundPort = ntohs(address.sin_port);

    ctrlInstancePublish(boundPort);

    running = 1;
    thread = threadStart();
    if (thread == NULL) {
        running = 0;
        close(listenSocket);
        listenSocket = -1;
        ctrlInstanceRemove();
        return 0;
    }
    return 1;
}

void ctrlSocketStop(int exiting)
{
    int fd;

    if (exiting && orphan != NULL) {
        /* Not killed: the process is about to end anyway. */
        if (!threadJoin(orphan, JOIN_MS)) {
            pthread_detach(orphan->id);
        }
        orphan = NULL;
    }
    if (!running) {
        ctrlInstanceRemove();
        return;
    }
    running = 0;
    ctrlInstanceRemove();
    ctrlClientBlockAll(1);

    /* Shutting the client down ends its recv; closing the listener ends the select. */
    ctrlPeerShutdown();
    fd = listenSocket;
    listenSocket = -1;
    if (fd >= 0) {
        shutdown(fd, SHUT_RDWR);
        close(fd);
    }
    boundPort = 0;
    if (exiting) {
        if (!threadJoin(thread, JOIN_MS)) {
            pthread_detach(thread->id);
        }
        thread = NULL;
        return;
    }
    if (!threadJoin(thread, JOIN_MS)) {
        orphan = thread;
        thread = NULL;
        return;
    }
    thread = NULL;
    ctrlBreakDropDeparted();
}

#endif /* !_WIN32: serving thread, ControlPeer, ControlSocket */

/* ---- ControlWindowThread -------------------------------------------------- */

#define WORK_IDLE      0
#define WORK_PREPARING 1
#define WORK_POSTED    2
#define WORK_RUNNING   3
#define WORK_FINISHED  4
#define WORK_ABANDONED 5

static volatile int workState;
static volatile int workResult;
static void (*postedWork)(int arg);
static int   postedArg;

static int swapState(int expected, int desired)
{
    return atomicSwapIf(&workState, expected, desired);
}

int ctrlWindowThreadRun(void (*work)(int arg), int arg, int timeoutMs)
{
    UInt32 started = nowMs();

    swapState(WORK_FINISHED, WORK_IDLE);
    if (!swapState(WORK_IDLE, WORK_PREPARING) && !swapState(WORK_ABANDONED, WORK_PREPARING)) {
        return CTRL_WINDOW_THREAD_BUSY;
    }
    postedWork = work;
    postedArg  = arg;
    atomicStore(&workState, WORK_POSTED);
    if (platformHooks()->agentWake == NULL || !platformHooks()->agentWake()) {
        atomicStore(&workState, WORK_IDLE);
        return CTRL_WINDOW_THREAD_NOT_TAKEN;
    }

    while ((int)(nowMs() - started) < timeoutMs && !ctrlClientAllBlocked() && !ctrlPeerGone()) {
        if (swapState(WORK_FINISHED, WORK_IDLE)) {
            return atomicLoad(&workResult);
        }
        archThreadSleep(10);
    }
    if (swapState(WORK_POSTED, WORK_ABANDONED)) {
        return CTRL_WINDOW_THREAD_NOT_TAKEN;
    }
    if (swapState(WORK_FINISHED, WORK_IDLE)) {
        return atomicLoad(&workResult);
    }
    return CTRL_WINDOW_THREAD_UNFINISHED;
}

void ctrlWindowThreadRunPosted(int ready)
{
    if (!swapState(WORK_POSTED, WORK_RUNNING)) {
        swapState(WORK_ABANDONED, WORK_IDLE);
        return;
    }
    if (ready) {
        postedWork(postedArg);
    }
    atomicStore(&workResult, ready ? CTRL_WINDOW_THREAD_DONE : CTRL_WINDOW_THREAD_DIALOG);
    atomicStore(&workState, WORK_FINISHED);
}

#ifndef _WIN32

/* ---- ControlInstance ------------------------------------------------------ */

static char sessionToken[33];
static char instancePath[1024];
static volatile int published;
static int  publishedPort;
static char currentMachine[128];
static int  writtenLevel = -1;

static void makeToken(void)
{
    static const char digits[] = "0123456789abcdef";
    unsigned char random[32];
    int i;

    if (getentropy(random, sizeof(random)) != 0) {
        FILE* file = fopen("/dev/urandom", "rb");
        if (file == NULL || fread(random, 1, sizeof(random), file) != sizeof(random)) {
            for (i = 0; i < 32; i++) random[i] = (unsigned char)(rand() ^ (nowMs() >> i));
        }
        if (file != NULL) fclose(file);
    }
    for (i = 0; i < 32; i++) {
        sessionToken[i] = digits[random[i] & 0x0f];
    }
    sessionToken[32] = 0;
}

/* Deliberately not under the settings folder: tools must find it without being told. */
int ctrlInstanceAgentFolder(char* out, int outLen)
{
    const char* home = getenv("HOME");
#ifdef __APPLE__
    if (home == NULL || home[0] == 0) return 0;
    snprintf(out, (size_t)outLen, "%s/Library/Application Support/" AGENT_SUBFOLDER, home);
#else
    const char* data = getenv("XDG_DATA_HOME");

    if (data != NULL && data[0] == '/') {
        snprintf(out, (size_t)outLen, "%s/" AGENT_SUBFOLDER, data);
    }
    else if (home != NULL && home[0] != 0) {
        snprintf(out, (size_t)outLen, "%s/.local/share/" AGENT_SUBFOLDER, home);
    }
    else {
        return 0;
    }
#endif
    return 1;
}

/* Every folder down to the agent one, private to the user: the token is in it. */
static int makeAgentFolder(const char* directory)
{
    char path[1024];
    char* p;

    snprintf(path, sizeof(path), "%s", directory);
    for (p = path + 1; *p; p++) {
        if (*p == '/') {
            *p = 0;
            mkdir(path, 0755);
            *p = '/';
        }
    }
    mkdir(path, 0700);
    chmod(path, 0700);
    return access(path, W_OK) == 0;
}

/* Deletes instance files left by killed emulators; any live pid keeps its file. */
static void sweepDeadInstances(void)
{
    char directory[1024];
    DIR* dir;
    struct dirent* found;

    if (!ctrlInstanceAgentFolder(directory, sizeof(directory))) {
        return;
    }
    dir = opendir(directory);
    if (dir == NULL) {
        return;
    }
    while ((found = readdir(dir)) != NULL) {
        const char* name = found->d_name;
        size_t length = strlen(name);
        size_t suffix = strlen(CTRL_INSTANCE_SUFFIX);
        unsigned long pid;
        char path[1280];

        if (strncmp(name, CTRL_INSTANCE_PREFIX, CTRL_INSTANCE_PREFIX_LEN) != 0 ||
            length <= suffix || strcmp(name + length - suffix, CTRL_INSTANCE_SUFFIX) != 0)
        {
            continue;
        }
        pid = strtoul(name + CTRL_INSTANCE_PREFIX_LEN, NULL, 10);
        if (pid == 0 || (pid_t)pid == getpid()) {
            continue;
        }
        if (kill((pid_t)pid, 0) == 0 || errno == EPERM) {
            continue;
        }
        snprintf(path, sizeof(path), "%s/%s", directory, name);
        unlink(path);
    }
    closedir(dir);
}

static void removeInstanceFile(void)
{
    if (instancePath[0] != 0) {
        unlink(instancePath);
        instancePath[0] = 0;
    }
}

/* Written to a temporary name and renamed, so a client never reads half a file. */
static void writeInstanceFile(void)
{
    char  directory[1024];
    char  temporary[1100];
    FILE* file;
    int   fd;

    if (!ctrlInstanceAgentFolder(directory, sizeof(directory)) || !makeAgentFolder(directory)) {
        return;
    }
    snprintf(instancePath, sizeof(instancePath), "%s/" CTRL_INSTANCE_PREFIX "%lu" CTRL_INSTANCE_SUFFIX,
             directory, (unsigned long)getpid());
    snprintf(temporary, sizeof(temporary), "%s.tmp", instancePath);

    fd = open(temporary, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    file = fd >= 0 ? fdopen(fd, "w") : NULL;
    if (file == NULL) {
        if (fd >= 0) close(fd);
        instancePath[0] = 0;
        return;
    }
    fprintf(file,
            "{\n"
            "  \"pid\": %lu,\n"
            "  \"port\": %d,\n"
            "  \"token\": \"%s\",\n"
            "  \"level\": \"%s\",\n"
            "  \"machine\": \"%s\",\n"
            "  \"protocol\": 1\n"
            "}\n",
            (unsigned long)getpid(), publishedPort, sessionToken,
            ctrlGateLevelText(ctrlGateLevel()), currentMachine);
    if (fclose(file) != 0 || rename(temporary, instancePath) != 0) {
        unlink(temporary);
        instancePath[0] = 0;
        return;
    }
    writtenLevel = ctrlGateLevel();
}

void ctrlInstanceSetMachine(const char* machineName)
{
    int changed = 0;

    if (machineName != NULL) {
        changed = strncmp(currentMachine, machineName, sizeof(currentMachine) - 1) != 0;
        strncpy(currentMachine, machineName, sizeof(currentMachine) - 1);
        currentMachine[sizeof(currentMachine) - 1] = 0;
    }
    if (published && (changed || writtenLevel != ctrlGateLevel())) {
        writeInstanceFile();
        if (!published) {
            removeInstanceFile();
        }
    }
}

void ctrlInstancePublish(int port)
{
    publishedPort = port;
    makeToken();
    sweepDeadInstances();
    writeInstanceFile();
    published = 1;
}

void ctrlInstanceRemove(void)
{
    published = 0;
    removeInstanceFile();
}

const char* ctrlInstanceToken(void)
{
    return sessionToken;
}

#endif /* !_WIN32: ControlInstance */

/* ---- what the frontends call ---------------------------------------------- */

static void activityChanged(void)
{
    if (platformHooks()->agentActivity != NULL) {
        platformHooks()->agentActivity();
    }
}

void platformControlInit(void)
{
    ctrlStopLogCreate();
    ctrlClientCreate();
    ctrlDebuggerListenerCreate();
    ctrlActivitySetListener(activityChanged);
    ctrlSocketSetStatusListener(activityChanged);
}

void platformControlStart(void)
{
    Properties* properties = platformGetProperties();

    ctrlGateSetLevel(properties->emulation.agentControl);
    if (ctrlGateLevel() != CTRL_GATE_OFF) {
        ctrlSocketStart();
    }
}

void platformControlShutdown(void)
{
    ctrlActivitySetListener(NULL);
    ctrlSocketSetStatusListener(NULL);
    ctrlSocketStop(1);
}

void platformControlIdle(void)
{
    dbgChangesDone();
    ctrlSocketPoll();
}

void platformControlUiRun(int ready)
{
    ctrlWindowThreadRunPosted(ready);
}

int platformAgentControlLevel(void)
{
    return ctrlGateLevel();
}

/* Takes effect at once: Off disconnects any client. */
void platformSetAgentControl(int level)
{
    Properties* properties = platformGetProperties();

    if (level == ctrlGateLevel() && (level == CTRL_GATE_OFF || ctrlSocketIsListening())) {
        return;
    }
    properties->emulation.agentControl = level;
    ctrlGateSetLevel(level);
    if (level == CTRL_GATE_OFF) {
        ctrlClientBlockAll(1);
        ctrlSocketStop(0);
    }
    else {
        ctrlClientBlockAll(0);
        ctrlSocketStart();
        ctrlInstanceSetMachine(NULL);
    }
    activityChanged();
}
