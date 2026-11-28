/*****************************************************************************
** blueMSX+ native port - printer port choices shared by the frontends
**
** The printer port selector: none, SIMPL/Covox, a file, and the host printer
** (PlatformPrinter.c) either as PNG pages in the Printer folder or as one
** entry per CUPS queue. A queue saved in the properties but gone is kept in
** the list, marked, so opening the dialog does not lose it.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#ifndef FRONTEND_PRINTER_H
#define FRONTEND_PRINTER_H

extern "C" {
#include "Language.h"
#include "Platform.h"
#include "Properties.h"
}

#include <cstdio>
#include <string>
#include <vector>

struct LptChoice {
    std::string label;
    int         type;       /* P_LPT_* */
    std::string queue;      /* ports.Lpt.name for P_LPT_HOST */
};

static inline const char* lptText(const char* english, const char* spanish)
{
    return langGetLanguage() == EMU_LANG_SPANISH ? spanish : english;
}

static inline const char* lptPngLabel()
{
    return lptText("Printer: save pages as PNG", "Impresora: guardar páginas como PNG");
}

static inline std::string lptQueueLabel(const std::string& queue)
{
    return std::string(lptText("Printer: ", "Impresora: ")) + queue;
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
        list.push_back({ lptQueueLabel(name) + lptText(" (not present)", " (no está)"), P_LPT_HOST, name });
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
    return lptText("Device file (raw, optional)", "Dispositivo (raw, opcional)");
}

#endif
