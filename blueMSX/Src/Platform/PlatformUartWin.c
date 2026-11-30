/*****************************************************************************
** blueMSX+ native port - host serial port, Windows
**
** PlatformUart.c's Windows twin. ports.Com.portName is a COM port ("COM3")
** or "pty": on Windows the emulator's own end is a named pipe,
** \\.\pipe\bluemsx-serial, that another program (a terminal, a script, a
** second emulator) opens, as a null modem cable would join two computers.
** Ports open at 9600 8N1, raw, as in Win32Uart.c; a thread hands every
** received byte to the core.
**
** Both kinds are opened overlapped, so the reading thread waits on the read
** and on a stop event, and archUartTransmit can write meanwhile.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "ArchUart.h"
#include "Properties.h"
#include "Platform.h"
#include "PlatformInternal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PIPE_NAME "\\\\.\\pipe\\bluemsx-serial"

static HANDLE port = INVALID_HANDLE_VALUE;
static int    isPipe;
static HANDLE stopEvent;
static HANDLE readThread;
static void (*receiveCallback)(UInt8 value);
static SRWLOCK callbackLock = SRWLOCK_INIT;
static SRWLOCK writeLock = SRWLOCK_INIT;

static void warn(const char* what, const char* name)
{
    char text[512];
    char reason[256] = "";
    DWORD error = GetLastError();

    FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, error, 0,
                   reason, sizeof(reason), NULL);
    reason[strcspn(reason, "\r\n")] = 0;
    snprintf(text, sizeof(text), "Serial port %s: %s (%s)", name, what, reason);
    platformFrontendMessage(FRONTEND_MESSAGE_WARNING, text);
}

/* Waits for an overlapped operation or the stop event. 1 done, 0 failed, -1 stop. */
static int waitIo(OVERLAPPED* ov, DWORD* transferred)
{
    HANDLE events[2] = { ov->hEvent, stopEvent };
    DWORD  r = WaitForMultipleObjects(2, events, FALSE, INFINITE);

    if (r != WAIT_OBJECT_0) {
        CancelIoEx(port, ov);
        GetOverlappedResult(port, ov, transferred, TRUE);
        return -1;
    }
    return GetOverlappedResult(port, ov, transferred, FALSE) ? 1 : 0;
}

/* Waits until a program opens the pipe. 1 connected, -1 stop. */
static int pipeConnect(OVERLAPPED* ov)
{
    DWORD dummy;

    for (;;) {
        ResetEvent(ov->hEvent);
        if (ConnectNamedPipe(port, ov) || GetLastError() == ERROR_PIPE_CONNECTED) return 1;
        if (GetLastError() == ERROR_IO_PENDING) {
            int r = waitIo(ov, &dummy);
            if (r != 0) return r;
        }
        /* Anything else: try again shortly, unless asked to stop. */
        if (WaitForSingleObject(stopEvent, 100) == WAIT_OBJECT_0) return -1;
    }
}

static DWORD WINAPI readLoop(LPVOID arg)
{
    OVERLAPPED ov;
    UInt8      buf[256];

    (void)arg;
    memset(&ov, 0, sizeof(ov));
    ov.hEvent = CreateEventA(NULL, TRUE, FALSE, NULL);
    if (ov.hEvent == NULL) return 0;

    if (isPipe && pipeConnect(&ov) < 0) goto done;

    for (;;) {
        DWORD n = 0;
        int   r;

        ResetEvent(ov.hEvent);
        if (ReadFile(port, buf, sizeof(buf), &n, &ov)) {
            r = 1;
        }
        else if (GetLastError() == ERROR_IO_PENDING) {
            r = waitIo(&ov, &n);
        }
        else {
            r = 0;
        }
        if (r < 0) break;
        if (r == 0) {
            /* The program at the far end of the pipe went away: wait for the next. */
            if (isPipe && GetLastError() == ERROR_BROKEN_PIPE) {
                DisconnectNamedPipe(port);
                if (pipeConnect(&ov) < 0) break;
                continue;
            }
            if (WaitForSingleObject(stopEvent, 100) == WAIT_OBJECT_0) break;
            continue;
        }
        AcquireSRWLockExclusive(&callbackLock);
        for (DWORD i = 0; i < n; i++) {
            if (receiveCallback != NULL) receiveCallback(buf[i]);
        }
        ReleaseSRWLockExclusive(&callbackLock);
    }
done:
    CloseHandle(ov.hEvent);
    return 0;
}

static int openPipe(void)
{
    port = CreateNamedPipeA(PIPE_NAME, PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                            PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                            1, 4096, 4096, 0, NULL);
    if (port == INVALID_HANDLE_VALUE) {
        warn("could not make the named pipe", PIPE_NAME);
        return 0;
    }
    isPipe = 1;
    platformFrontendMessage(FRONTEND_MESSAGE_INFO, "Serial port: " PIPE_NAME);
    return 1;
}

static int openDevice(const char* name)
{
    char         path[300];
    DCB          dcb;
    COMMTIMEOUTS timeouts;

    /* COM10 and up are only reachable through \\.\ */
    if (strncmp(name, "\\\\", 2) == 0) snprintf(path, sizeof(path), "%s", name);
    else                               snprintf(path, sizeof(path), "\\\\.\\%s", name);

    port = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
    if (port == INVALID_HANDLE_VALUE) {
        warn(GetLastError() == ERROR_ACCESS_DENIED ? "another program is using it" : "could not open it", name);
        return 0;
    }
    isPipe = 0;

    memset(&dcb, 0, sizeof(dcb));
    dcb.DCBlength = sizeof(dcb);
    if (!GetCommState(port, &dcb)) {
        warn("is not a serial port", name);
        return 0;
    }
    SetupComm(port, 4096, 4096);
    dcb.BaudRate          = CBR_9600;
    dcb.fBinary           = TRUE;
    dcb.fParity           = FALSE;
    dcb.fOutxCtsFlow      = FALSE;
    dcb.fOutxDsrFlow      = FALSE;
    dcb.fDtrControl       = DTR_CONTROL_ENABLE;
    dcb.fDsrSensitivity   = FALSE;
    dcb.fTXContinueOnXoff = FALSE;
    dcb.fOutX             = FALSE;
    dcb.fInX              = FALSE;
    dcb.fErrorChar        = FALSE;
    dcb.fNull             = FALSE;
    dcb.fRtsControl       = RTS_CONTROL_ENABLE;
    dcb.fAbortOnError     = FALSE;
    dcb.ByteSize          = 8;
    dcb.Parity            = NOPARITY;
    dcb.StopBits          = ONESTOPBIT;
    if (!SetCommState(port, &dcb)) {
        warn("could not set 9600 8N1", name);
        return 0;
    }

    /* A read returns as soon as a byte is there, or after a second with none. */
    timeouts.ReadIntervalTimeout         = MAXDWORD;
    timeouts.ReadTotalTimeoutMultiplier  = MAXDWORD;
    timeouts.ReadTotalTimeoutConstant    = 1000;
    timeouts.WriteTotalTimeoutMultiplier = 0;
    timeouts.WriteTotalTimeoutConstant   = 1000;
    SetCommTimeouts(port, &timeouts);
    return 1;
}

static void closeAll(void)
{
    if (readThread != NULL) {
        SetEvent(stopEvent);
        WaitForSingleObject(readThread, INFINITE);
        CloseHandle(readThread);
        readThread = NULL;
    }
    if (stopEvent != NULL) {
        CloseHandle(stopEvent);
        stopEvent = NULL;
    }
    if (port != INVALID_HANDLE_VALUE) {
        if (isPipe) DisconnectNamedPipe(port);
        CloseHandle(port);
        port = INVALID_HANDLE_VALUE;
    }
}

int archUartCreate(void (*archUartReceiveCallback)(UInt8))
{
    const char* name = platformGetProperties()->ports.Com.portName;

    AcquireSRWLockExclusive(&callbackLock);
    receiveCallback = archUartReceiveCallback;
    ReleaseSRWLockExclusive(&callbackLock);

    if (port != INVALID_HANDLE_VALUE) return 1;     /* already open, as Win32Uart.c */
    if (name[0] == 0) return 0;

    if (strcmp(name, "pty") == 0 ? !openPipe() : !openDevice(name)) {
        closeAll();
        return 0;
    }
    stopEvent  = CreateEventA(NULL, TRUE, FALSE, NULL);
    readThread = stopEvent ? CreateThread(NULL, 0, readLoop, NULL, 0, NULL) : NULL;
    if (readThread == NULL) {
        closeAll();
        return 0;
    }
    return 1;
}

void archUartDestroy(void)
{
    AcquireSRWLockExclusive(&callbackLock);
    receiveCallback = NULL;
    ReleaseSRWLockExclusive(&callbackLock);
    closeAll();
}

void archUartTransmit(UInt8 value)
{
    OVERLAPPED ov;
    DWORD      n;

    if (port == INVALID_HANDLE_VALUE) return;

    AcquireSRWLockExclusive(&writeLock);
    memset(&ov, 0, sizeof(ov));
    ov.hEvent = CreateEventA(NULL, TRUE, FALSE, NULL);
    if (ov.hEvent != NULL) {
        /* A pipe nobody has opened yet drops the byte, as a cable to nothing would. */
        if (!WriteFile(port, &value, 1, &n, &ov) && GetLastError() == ERROR_IO_PENDING) {
            GetOverlappedResult(port, &ov, &n, TRUE);
        }
        CloseHandle(ov.hEvent);
    }
    ReleaseSRWLockExclusive(&writeLock);
}

/* ---- Ports for the Ports properties --------------------------------------- */

static int portNumber(const char* name)
{
    return _strnicmp(name, "COM", 3) == 0 ? atoi(name + 3) : 0;
}

static int compareNames(const void* a, const void* b)
{
    int na = portNumber((const char*)a), nb = portNumber((const char*)b);
    if (na != nb) return na < nb ? -1 : 1;
    return strcmp((const char*)a, (const char*)b);
}

/* The serial ports Windows knows now: HKLM\HARDWARE\DEVICEMAP\SERIALCOMM. */
int platformSerialListPorts(char names[][256], int max)
{
    char (*found)[256] = NULL;
    int  count = 0, cap = 0, i;
    HKEY key;

    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "HARDWARE\\DEVICEMAP\\SERIALCOMM", 0, KEY_READ, &key) != ERROR_SUCCESS) {
        return 0;
    }
    for (DWORD index = 0;; index++) {
        char  valueName[256];
        char  data[256];
        DWORD nameLen = sizeof(valueName), dataLen = sizeof(data) - 1, type;

        if (RegEnumValueA(key, index, valueName, &nameLen, NULL, &type, (BYTE*)data, &dataLen) != ERROR_SUCCESS) break;
        if (type != REG_SZ) continue;
        data[dataLen] = 0;
        if (count == cap) {
            void* grown = realloc(found, (size_t)(cap ? cap * 2 : 16) * 256);
            if (grown == NULL) break;
            found = (char (*)[256])grown;
            cap = cap ? cap * 2 : 16;
        }
        snprintf(found[count++], 256, "%s", data);
    }
    RegCloseKey(key);

    if (count > 1) qsort(found, (size_t)count, 256, compareNames);
    for (i = 0; i < count && i < max; i++) memcpy(names[i], found[i], 256);
    free(found);
    return count;
}
