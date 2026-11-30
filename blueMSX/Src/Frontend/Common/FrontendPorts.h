/*****************************************************************************
** blueMSX+ native port - printer and serial port choices shared by the
** frontends
**
** The printer port selector: none, SIMPL/Covox, a file, and the host printer
** (PlatformPrinter.c) either as PNG pages in the Printer folder or as one
** entry per CUPS queue. A queue saved in the properties but gone is kept in
** the list, marked, so opening the dialog does not lose it.
**
** The serial port selector: none, a file, and the host serial port
** (PlatformUart.c) on a pseudo-terminal or on one of the devices found.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#ifndef FRONTEND_PORTS_H
#define FRONTEND_PORTS_H

extern "C" {
#include "Language.h"
#include "Platform.h"
#include "Properties.h"
}

#include <cstdio>
#include <cstring>
#include "FrontendText.h"

#include <string>
#include <vector>

struct LptChoice {
    std::string label;
    int         type;       /* P_LPT_* */
    std::string queue;      /* ports.Lpt.name for P_LPT_HOST */
};

static inline const char* lptPngLabel()
{
    return tx("Printer: save pages as PNG");
}

static inline std::string lptQueueLabel(const std::string& queue)
{
    return std::string(tx("Printer: ")) + queue;
}

/* The current choice's label, without asking CUPS. */
static inline std::string lptCurrentLabel(int type, const char* name)
{
    switch (type) {
    case P_LPT_SIMPL: return langPropPortsSimplCovox();
    case P_LPT_FILE:  return langPropPortsFile();
    case P_LPT_HOST:  return name[0] ? lptQueueLabel(name) : lptPngLabel();
    default:          return langPropPortsNone();
    }
}

/* Asks CUPS for its queues (runs lpstat): call when the list is shown, not
** every frame. */
static inline std::vector<std::string> lptQueues()
{
    std::vector<std::string> out;
    char queues[32][256];
    int n = platformPrinterListQueues(queues, 32);
    if (n > 32) n = 32;
    for (int i = 0; i < n; i++) out.push_back(queues[i]);
    return out;
}

/* `selected` gets the entry matching the properties. */
static inline std::vector<LptChoice> lptChoices(const std::vector<std::string>& queues,
                                                int type, const char* name, int* selected)
{
    std::vector<LptChoice> list;
    list.push_back({ langPropPortsNone(), P_LPT_NONE, "" });
    list.push_back({ langPropPortsSimplCovox(), P_LPT_SIMPL, "" });
    list.push_back({ langPropPortsFile(), P_LPT_FILE, "" });
    list.push_back({ lptPngLabel(), P_LPT_HOST, "" });
    for (const std::string& q : queues) list.push_back({ lptQueueLabel(q), P_LPT_HOST, q });

    *selected = 0;
    for (size_t i = 0; i < list.size(); i++) {
        if (list[i].type == type && (type != P_LPT_HOST || list[i].queue == name)) {
            *selected = (int)i;
            return list;
        }
    }
    if (type == P_LPT_HOST) {
        list.push_back({ lptQueueLabel(name) + tx(" (not present)"), P_LPT_HOST, name });
        *selected = (int)list.size() - 1;
    }
    return list;
}

static inline void lptSelect(const LptChoice& c, Properties* p)
{
    p->ports.Lpt.type = c.type;
    if (c.type == P_LPT_HOST) {
        snprintf(p->ports.Lpt.name, sizeof(p->ports.Lpt.name), "%s", c.queue.c_str());
    }
}

/* Raw output may go to a device file instead of the queue. */
static inline const char* lptDeviceLabel()
{
    return tx("Device file (raw, optional)");
}

/* ---- Serial port ----------------------------------------------------------- */

struct ComChoice {
    std::string label;
    int         type;       /* P_COM_* */
    std::string port;       /* ports.Com.portName for P_COM_HOST */
};

/* "pty" is the emulator's own end: a pseudo-terminal, or a named pipe on Windows. */
static inline const char* comPtyLabel()
{
#ifdef _WIN32
    return tx("Named pipe (bluemsx-serial)");
#else
    return tx("Pseudo-terminal (pty)");
#endif
}

static inline std::string comCurrentLabel(int type, const char* port)
{
    switch (type) {
    case P_COM_FILE: return langPropPortsComFile();
    case P_COM_HOST: return strcmp(port, "pty") == 0 ? std::string(comPtyLabel()) : std::string(port);
    default:         return langPropPortsNone();
    }
}

/* Looks in /dev (the registry on Windows): call when the list is shown, not every frame. */
static inline std::vector<std::string> comPorts()
{
    std::vector<std::string> out;
    char ports[64][256];
    int n = platformSerialListPorts(ports, 64);
    if (n > 64) n = 64;
    for (int i = 0; i < n; i++) out.push_back(ports[i]);
    return out;
}

static inline std::vector<ComChoice> comChoices(const std::vector<std::string>& ports,
                                                int type, const char* port, int* selected)
{
    std::vector<ComChoice> list;
    list.push_back({ langPropPortsNone(), P_COM_NONE, "" });
    list.push_back({ langPropPortsComFile(), P_COM_FILE, "" });
    list.push_back({ comPtyLabel(), P_COM_HOST, "pty" });
    for (const std::string& d : ports) list.push_back({ d, P_COM_HOST, d });

    *selected = 0;
    for (size_t i = 0; i < list.size(); i++) {
        if (list[i].type == type && (type != P_COM_HOST || list[i].port == port)) {
            *selected = (int)i;
            return list;
        }
    }
    if (type == P_COM_HOST) {
        list.push_back({ std::string(port) + tx(" (not present)"), P_COM_HOST, port });
        *selected = (int)list.size() - 1;
    }
    return list;
}

/* The RS-232 cartridges use portName whatever the type, as on Windows. */
static inline void comSelect(const ComChoice& c, Properties* p)
{
    p->ports.Com.type = c.type;
    if (c.type == P_COM_HOST) {
        snprintf(p->ports.Com.portName, sizeof(p->ports.Com.portName), "%s", c.port.c_str());
    }
}

/* ---- Network ------------------------------------------------------------------ */

struct EthChoice {
    std::string label;
    std::string hostIf;     /* ports.Eth.hostIf */
};

static inline const char* ethForwardLabel()
{
    return tx("Forwarded ports (tcp:PC-MSX, ...)");
}

static inline const char* ethMacLabel()
{
    return tx("MAC address");
}

static inline std::string ethCurrentLabel(const char* hostIf)
{
    if (hostIf[0] == 0) return langTextNone();
    if (strcmp(hostIf, "user") == 0) {
        return tx("User-mode network (NAT, no setup)");
    }
    if (strncmp(hostIf, "tap:", 4) == 0) return std::string("TAP: ") + (hostIf + 4);
    if (strncmp(hostIf, "pcap:", 5) == 0) {
        /* Shown every frame: ask Npcap only when the choice changes. */
        static std::string cachedIf, cachedLabel;
        if (cachedIf != hostIf) {
            char names[16][64], labels[16][192];
            int n = platformEthListBridges(names, labels, 16);
            cachedIf = hostIf;
            cachedLabel = std::string("Npcap: ") + (hostIf + 5);
            for (int i = 0; i < n && i < 16; i++) {
                if (strcmp(names[i], hostIf + 5) == 0) cachedLabel = std::string("Npcap: ") + labels[i];
            }
        }
        return cachedLabel;
    }
    return hostIf;
}

/* Reads /sys (asks Npcap on Windows): fine for a menu that is being opened. */
static inline std::vector<EthChoice> ethChoices(const char* current, int* selected)
{
    std::vector<EthChoice> list;
    list.push_back({ langTextNone(), "" });
    if (platformEthUserAvailable()) {
        list.push_back({ tx("User-mode network (NAT, no setup)"), "user" });
    }
    char taps[16][64];
    int n = platformEthListTaps(taps, 16);
    if (n > 16) n = 16;
    for (int i = 0; i < n; i++) list.push_back({ std::string("TAP: ") + taps[i], std::string("tap:") + taps[i] });
    char bridges[16][64], bridgeLabels[16][192];
    n = platformEthListBridges(bridges, bridgeLabels, 16);
    if (n > 16) n = 16;
    for (int i = 0; i < n; i++) {
        list.push_back({ std::string("Npcap: ") + bridgeLabels[i], std::string("pcap:") + bridges[i] });
    }

    *selected = -1;
    for (size_t i = 0; i < list.size(); i++) {
        if (list[i].hostIf == current) *selected = (int)i;
    }
    if (*selected < 0) {
        std::string name = current;
        std::string label = name.compare(0, 4, "tap:") == 0 ? "TAP: " + name.substr(4)
                          : name.compare(0, 5, "pcap:") == 0 ? "Npcap: " + name.substr(5) : name;
        list.push_back({ label + tx(" (not present)"), name });
        *selected = (int)list.size() - 1;
    }
    return list;
}

#endif
