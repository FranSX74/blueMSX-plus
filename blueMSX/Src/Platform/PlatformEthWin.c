/*****************************************************************************
** blueMSX+ native port - host network for the emulated RTL8019, Windows
**
** PlatformEth.c's Windows twin. ports.Eth.hostIf:
**   "user"         user-mode networking with libslirp (PlatformSlirp.c, as on
**                  Linux): a NAT router inside the emulator, nothing to
**                  install, works over Wi-Fi.
**   "pcap:{GUID}"  bridges the card to that network adapter through Npcap,
**                  as Win32Eth.c does: the MSX shows up on the adapter's
**                  network with a MAC of its own. Npcap (npcap.com) must be
**                  installed; Packet.dll is loaded when needed, so the
**                  emulator runs without it. Wi-Fi adapters often drop frames
**                  from a MAC that is not theirs (Npcap reports
**                  ERROR_GEN_FAILURE when sending, tried with an Intel AX200):
**                  bridge to a wired adapter.
**   ""             no network.
** "tap:" is not available on Windows.
**
** The core polls archEthRecvPacket from the emulator thread; the adapter is
** read without waiting, a buffer of frames at a time, as Win32Eth.c does.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#include <iphlpapi.h>

#include "ArchEth.h"
#include "Properties.h"
#include "Platform.h"
#include "PlatformInternal.h"
#ifdef BLUEMSX_HAVE_SLIRP
#include "PlatformSlirp.h"
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef NDIS_PACKET_TYPE_PROMISCUOUS
#define NDIS_PACKET_TYPE_PROMISCUOUS 0x00000020
#endif

static const UInt8 defaultMac[6] = { 0x02, 0x42, 0x4d, 0x53, 0x58, 0x01 };   /* local, "BMSX" */

/* ---- Packet.dll (Npcap), as Packet32.h declares it ------------------------- */

typedef struct {
    HANDLE     hEvent;
    OVERLAPPED overLapped;
    PVOID      buffer;
    UINT       length;
    DWORD      bytesReceived;
    BOOLEAN    ioComplete;
} Packet;

typedef struct {
    long tvSec;
    long tvUsec;
} BpfTimeval;

typedef struct {
    BpfTimeval     tstamp;
    UINT           caplen;
    UINT           datalen;
    unsigned short hdrlen;
} BpfHdr;

#define WORDALIGN(x) (((x) + (sizeof(int) - 1)) & ~(sizeof(int) - 1))

typedef void* Adapter;

static void*   (*pOpenAdapter)(char*);
static void    (*pCloseAdapter)(Adapter);
static BOOLEAN (*pSetHwFilter)(Adapter, ULONG);
static BOOLEAN (*pGetAdapterNames)(char*, PULONG);
static BOOLEAN (*pSendPacket)(Adapter, Packet*, BOOLEAN);
static BOOLEAN (*pReceivePacket)(Adapter, Packet*, BOOLEAN);
static BOOLEAN (*pSetBuff)(Adapter, int);
static BOOLEAN (*pSetReadTimeout)(Adapter, int);
static Packet* (*pAllocatePacket)(void);
static void    (*pInitPacket)(Packet*, PVOID, UINT);
static void    (*pFreePacket)(Packet*);

static int packetLoaded;            /* 0 not tried, 1 loaded, -1 missing */

static int loadPacketLibrary(void)
{
    char    path[MAX_PATH + 32];
    HMODULE dll = NULL;
    UINT    n;

    if (packetLoaded) return packetLoaded > 0;
    packetLoaded = -1;

    /* Npcap keeps its DLLs apart unless installed in WinPcap compatible mode. */
    n = GetSystemDirectoryA(path, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        strcat(path, "\\Npcap\\Packet.dll");
        dll = LoadLibraryExA(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    }
    if (dll == NULL) dll = LoadLibraryExA("Packet.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (dll == NULL) return 0;

#define LOAD(var, name) *(FARPROC*)&var = GetProcAddress(dll, name); if (var == NULL) return 0
    LOAD(pOpenAdapter,     "PacketOpenAdapter");
    LOAD(pCloseAdapter,    "PacketCloseAdapter");
    LOAD(pSetHwFilter,     "PacketSetHwFilter");
    LOAD(pGetAdapterNames, "PacketGetAdapterNames");
    LOAD(pSendPacket,      "PacketSendPacket");
    LOAD(pReceivePacket,   "PacketReceivePacket");
    LOAD(pSetBuff,         "PacketSetBuff");
    LOAD(pSetReadTimeout,  "PacketSetReadTimeout");
    LOAD(pAllocatePacket,  "PacketAllocatePacket");
    LOAD(pInitPacket,      "PacketInitPacket");
    LOAD(pFreePacket,      "PacketFreePacket");
#undef LOAD
    packetLoaded = 1;
    return 1;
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
    return (v[0] | v[1] | v[2] | v[3] | v[4] | v[5]) != 0;
}

void archEthGetMacAddress(UInt8* macAddress)
{
    if (!parseMac(macAddress, platformGetProperties()->ports.Eth.macAddress)) {
        memcpy(macAddress, defaultMac, 6);
    }
}

/* ---- The bridge ------------------------------------------------------------ */

static Adapter adapter;
static Packet* pkSend;
static Packet* pkRecv;
static UInt8   recvBuffer[256 * 1024];
static UInt32  recvOffset, recvLength;
static int     cardPresent;
static int     userMode;            /* "user": libslirp instead of an adapter */
static int     sendWarned;          /* once per open: the card sends often */

static void ethClose(void)
{
#ifdef BLUEMSX_HAVE_SLIRP
    if (userMode) slirpNetClose();
#endif
    userMode = 0;
    if (adapter == NULL) return;
    if (pkSend) pFreePacket(pkSend);
    if (pkRecv) pFreePacket(pkRecv);
    pkSend = pkRecv = NULL;
    pCloseAdapter(adapter);
    adapter = NULL;
    recvOffset = recvLength = 0;
}

static void ethOpen(void)
{
    Properties* p = platformGetProperties();
    const char* hostIf = p->ports.Eth.hostIf;
    char        device[256];
    char        text[400];

    if (p->ports.Eth.disabled || hostIf[0] == 0) return;

    if (strcmp(hostIf, "user") == 0) {
#ifdef BLUEMSX_HAVE_SLIRP
        userMode = slirpNetOpen();
#else
        platformFrontendMessage(FRONTEND_MESSAGE_WARNING,
                                "Network: this build has no user-mode networking (libslirp)");
#endif
        return;
    }

    if (strncmp(hostIf, "pcap:", 5) != 0 || hostIf[5] == 0) {
        snprintf(text, sizeof(text), "Network: \"%s\" is not available on Windows; choose a network adapter", hostIf);
        platformFrontendMessage(FRONTEND_MESSAGE_WARNING, text);
        return;
    }
    if (!loadPacketLibrary()) {
        platformFrontendMessage(FRONTEND_MESSAGE_WARNING,
                                "Network: Npcap is not installed (https://npcap.com); the MSX has no network");
        return;
    }
    snprintf(device, sizeof(device), "\\Device\\NPF_%s", hostIf + 5);
    adapter = pOpenAdapter(device);
    if (adapter == NULL) {
        snprintf(text, sizeof(text), "Network: cannot open the adapter %s with Npcap", hostIf + 5);
        platformFrontendMessage(FRONTEND_MESSAGE_WARNING, text);
        return;
    }
    pSetHwFilter(adapter, NDIS_PACKET_TYPE_PROMISCUOUS);
    pSetBuff(adapter, 512 * 1024);
    pSetReadTimeout(adapter, -1);           /* never wait: the emulator thread polls */
    sendWarned = 0;
    pkSend = pAllocatePacket();
    pkRecv = pAllocatePacket();
    if (pkSend == NULL || pkRecv == NULL) ethClose();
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

void platformEthRestart(void)
{
    if (!cardPresent) return;
    ethClose();
    ethOpen();
}

int archEthSendPacket(UInt8* buffer, UInt32 length)
{
#ifdef BLUEMSX_HAVE_SLIRP
    if (userMode) return slirpNetSend(buffer, length);
#endif
    if (adapter == NULL) return 0;
    pInitPacket(pkSend, buffer, length);
    if (pSendPacket(adapter, pkSend, TRUE)) return 1;

    if (!sendWarned) {
        DWORD error = GetLastError();
        sendWarned = 1;
        /* Wi-Fi drivers refuse frames from a MAC that is not the adapter's
           (ERROR_GEN_FAILURE); NDIS says so when the cable is out. */
        platformFrontendMessage(FRONTEND_MESSAGE_WARNING,
            error == ERROR_GEN_FAILURE
                ? "Network: the adapter refuses to send the MSX's frames; Wi-Fi adapters do this. Use a wired adapter."
                : error == 0x8034001F
                ? "Network: the adapter is not connected"
                : "Network: the adapter could not send a frame");
    }
    return 0;
}

int archEthRecvPacket(UInt8** buffer, UInt32* length)
{
#ifdef BLUEMSX_HAVE_SLIRP
    if (userMode) {
        static UInt8 frame[2048];
        *length = slirpNetRecv(frame);
        *buffer = frame;
        return *length != 0;
    }
#endif
    if (adapter == NULL) return 0;

    if (recvOffset >= recvLength) {
        recvOffset = recvLength = 0;
        pInitPacket(pkRecv, recvBuffer, sizeof(recvBuffer));
        if (pReceivePacket(adapter, pkRecv, TRUE)) recvLength = pkRecv->bytesReceived;
    }
    if (recvOffset + sizeof(BpfHdr) <= recvLength) {
        const BpfHdr* hdr = (const BpfHdr*)(recvBuffer + recvOffset);
        *buffer = recvBuffer + recvOffset + hdr->hdrlen;
        *length = hdr->caplen;
        recvOffset += (UInt32)WORDALIGN(hdr->hdrlen + hdr->caplen);
        return 1;
    }
    return 0;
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

int platformEthListTaps(char names[][64], int max)
{
    (void)names;
    (void)max;
    return 0;
}

static void wideToUtf8(const wchar_t* in, char* out, int outLen)
{
    if (in == NULL || WideCharToMultiByte(CP_UTF8, 0, in, -1, out, outLen, NULL, NULL) == 0) out[0] = 0;
}

/* The friendly name ("Ethernet", "Wi-Fi") and model of the adapter with that GUID. */
static void adapterLabel(const char* guid, char* label, int labelLen)
{
    ULONG                 size = 32 * 1024;
    IP_ADAPTER_ADDRESSES* list = NULL;
    ULONG                 r = ERROR_BUFFER_OVERFLOW;

    snprintf(label, (size_t)labelLen, "%s", guid);
    for (int tries = 0; tries < 3 && r == ERROR_BUFFER_OVERFLOW; tries++) {
        free(list);
        list = (IP_ADAPTER_ADDRESSES*)malloc(size);
        if (list == NULL) return;
        r = GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
                                 GAA_FLAG_SKIP_DNS_SERVER | GAA_FLAG_SKIP_UNICAST, NULL, list, &size);
    }
    if (r == NO_ERROR) {
        for (IP_ADAPTER_ADDRESSES* a = list; a != NULL; a = a->Next) {
            char name[128], model[128];
            if (_stricmp(a->AdapterName, guid) != 0) continue;
            wideToUtf8(a->FriendlyName, name, sizeof(name));
            wideToUtf8(a->Description, model, sizeof(model));
            if (name[0] && model[0]) snprintf(label, (size_t)labelLen, "%s (%s)", name, model);
            else if (name[0])        snprintf(label, (size_t)labelLen, "%s", name);
            break;
        }
    }
    free(list);
}

/* Network adapters Npcap can bridge to, as "{GUID}" for "pcap:{GUID}", with
** labels to show. None when Npcap is not installed. Returns how many. */
int platformEthListBridges(char names[][64], char labels[][192], int max)
{
    ULONG len = 0;
    char* all;
    int   n = 0;

    if (!loadPacketLibrary()) return 0;
    pGetAdapterNames(NULL, &len);
    if (len == 0 || (all = (char*)malloc(len)) == NULL) return 0;
    if (pGetAdapterNames(all, &len)) {
        /* Names, an empty one, then descriptions: only the names are used. */
        for (char* dev = all; *dev && dev < all + len; dev += strlen(dev) + 1) {
            const char* guid = strchr(dev, '{');
            if (guid == NULL) continue;     /* NPF_Loopback */
            if (n < max) {
                snprintf(names[n], 64, "%.63s", guid);
                adapterLabel(names[n], labels[n], 192);
            }
            n++;
        }
    }
    free(all);
    return n;
}
