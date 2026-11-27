/*****************************************************************************
**
** blueMSX+ frontends: the text of the Agent Activity panel, shared by Qt and
** ImGui. Generated from the cell formatting of Win32/Win32ActivityPanel.c
** (copied verbatim, so it follows upstream), plus the time in local time.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
**
******************************************************************************
*/
#include "AgentActivity.h"
#include "ControlClient.h"
#include "ControlSocket.h"
#include "ControlAddress.h"
#include "Language.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

#define CELL_MAX   AGENT_ACTIVITY_CELL_MAX
#define STATUS_MAX AGENT_ACTIVITY_STATUS_MAX

#define COLUMN_TIME      0
#define COLUMN_CLIENT    1
#define COLUMN_OPERATION 2
#define COLUMN_TARGET    3
#define COLUMN_RESULT    4
#define COLUMN_COUNT     5

typedef char* (*LangText)();

/* loggedAt is a UTC FILETIME (100 ns since 1601). */
static void formatTime(const CtrlActivityEntry* entry, char* out, int len)
{
    UInt64    ticks = entry->loggedAt;
    time_t    seconds;
    struct tm at;

    if (ticks < 116444736000000000ULL) {
        out[0] = 0;
        return;
    }
    ticks -= 116444736000000000ULL;
    seconds = (time_t)(ticks / 10000000ULL);
    if (localtime_r(&seconds, &at) == NULL) {
        out[0] = 0;
        return;
    }
    snprintf(out, (size_t)len, "%02d:%02d:%02d.%03u", at.tm_hour, at.tm_min, at.tm_sec,
             (unsigned)((ticks / 10000ULL) % 1000ULL));
}

/* Indexed by CTRL_ACT_*; a verb added there needs its name here. DENIED shows its op name. */
static const LangText verbNames[CTRL_ACT_VERB_COUNT] = {
    NULL,
    langActivityVerbRead, langActivityVerbWrite, langActivityVerbRun, langActivityVerbPause,
    langActivityVerbStep, langActivityVerbReset, langActivityVerbBreakSet,
    langActivityVerbBreakClear, langActivityVerbWatchSet, langActivityVerbWatchClear,
    langActivityVerbHuntStart, langActivityVerbHuntRefine, langActivityVerbHuntList,
    langActivityVerbHuntEnd, langActivityVerbConnect, langActivityVerbDisconnect,
    NULL, langActivityVerbRevoked, langActivityVerbKeyTap,
    langActivityVerbLoadSymbols, langActivityVerbUndo, langActivityVerbSnapshot,
    langActivityVerbRegWrite, langActivityVerbBankSwitch, langActivityVerbScreenSave,
    langActivityVerbType, langActivityVerbResetSoft, langActivityVerbKeyPress,
    langActivityVerbKeyRelease, langActivityVerbSnapshotRestore, langActivityVerbStepOver,
    langActivityVerbStepOut, langActivityVerbRunUntilStop, langActivityVerbBreakClearAll,
    langActivityVerbScreenText
};

static const LangText columnTitles[COLUMN_COUNT] = {
    langActivityColTime, langActivityColClient, langActivityColOperation,
    langActivityColTarget, langActivityColResult
};

/* A client by its own name and the number the emulator gave it: "mcp #1". */
static int clientName(const char* label, int client, char* out, int len)
{
    return label[0] != 0 ? snprintf(out, (size_t)len, "%s #%d", label, client)
                         : snprintf(out, (size_t)len, "#%d", client);
}

static void formatOperation(const CtrlActivityEntry* entry, char* out, int len)
{
    const char* verb = entry->verb < CTRL_ACT_VERB_COUNT && verbNames[entry->verb] != NULL
                       ? verbNames[entry->verb]() : entry->detail;

    if (entry->count > 1) {
        snprintf(out, (size_t)len, "%s x%u", verb, (unsigned)entry->count);
    }
    else {
        snprintf(out, (size_t)len, "%s", verb);
    }
}

/* The storage first, then the Z80 address it was reached at: slot3.2:seg0+0x0030 (Z80 0xC030). */
static void formatPlace(const CtrlActivityEntry* entry, char* out, int len)
{
    char   start[64];
    UInt32 span = entry->rangeEnd > entry->addr.offset + 1 ? entry->rangeEnd - 1 - entry->addr.offset : 0;
    int    used;

    if (entry->addr.space == CTRL_SPACE_CPU) {
        snprintf(start, sizeof(start), "Z80 0x%04X", (unsigned)entry->addr.offset);
    }
    else {
        ctrlAddrPrint(&entry->addr, start, sizeof(start));
    }
    if (span > 0) {
        used = snprintf(out, (size_t)len, "%s-0x%04X", start, (unsigned)(entry->addr.offset + span));
    }
    else {
        used = snprintf(out, (size_t)len, "%s", start);
    }
    if (entry->z80 < 0 || used < 0 || used >= len) {
        return;
    }
    if (span > 0) {
        snprintf(out + used, (size_t)(len - used), " (Z80 0x%04X-0x%04X)",
                 (unsigned)entry->z80, (unsigned)(entry->z80 + span));
    }
    else {
        snprintf(out + used, (size_t)(len - used), " (Z80 0x%04X)", (unsigned)entry->z80);
    }
}

static void formatTarget(const CtrlActivityEntry* entry, char* out, int len)
{
    if (entry->hasAddr) {
        formatPlace(entry, out, len);
    }
    else if (entry->verb == CTRL_ACT_STEP && entry->amount > 1) {
        snprintf(out, (size_t)len, langActivityInstructions(), (unsigned)entry->amount);
    }
    else {
        snprintf(out, (size_t)len, "%s", entry->target);
    }
}

/* Hex bytes, with "..." when the write was longer than the bytes kept. */
static void formatBytes(const UInt8* bytes, int count, int more, char* out, int len)
{
    int used = 0;
    int i;

    out[0] = 0;
    for (i = 0; i < count && used + 4 < len; i++) {
        used += snprintf(out + used, (size_t)(len - used), i > 0 ? " %02X" : "%02X", bytes[i]);
    }
    if (more && used + 4 < len) {
        strcpy(out + used, " ...");
    }
}

/* The bytes before and as read back after; either side is left out when it could not be read. */
static void formatChange(const CtrlActivityEntry* entry, char* out, int len)
{
    char before[40];
    char after[40];
    char change[CELL_MAX];
    int  more = entry->bytes > CTRL_ACT_PEEK;

    formatBytes(entry->before, entry->beforeLen, more, before, sizeof(before));
    formatBytes(entry->after, entry->afterLen, more, after, sizeof(after));
    if (entry->outcome == CTRL_ACT_NOT_KEPT_ROM ||
        (entry->outcome == CTRL_ACT_NOT_KEPT && entry->beforeLen > 0 &&
         entry->beforeLen == entry->afterLen &&
         memcmp(entry->before, entry->after, entry->beforeLen) == 0))
    {
        snprintf(out, (size_t)len, entry->outcome == CTRL_ACT_NOT_KEPT_ROM
                                   ? langActivityNotKeptRom() : langActivityNotKeptSame(), before);
        return;
    }
    if (entry->beforeLen > 0 && entry->afterLen > 0) {
        snprintf(change, sizeof(change), langActivityWasNow(), before, after);
    }
    else if (entry->afterLen > 0) {
        snprintf(change, sizeof(change), langActivityNow(), after);
    }
    else {
        snprintf(change, sizeof(change), entry->beforeLen > 0 ? langActivityWas() : "%s", before);
    }
    snprintf(out, (size_t)len, entry->outcome == CTRL_ACT_NOT_KEPT ? langActivityNotKeptChange()
                                                                  : "%s", change);
}

/* What it did, before any failure: never a parameter of the action, which the Operation and
** Target show. */
static void formatOutcome(const CtrlActivityEntry* entry, char* out, int len)
{
    switch (entry->verb) {
    case CTRL_ACT_WRITE:
    case CTRL_ACT_UNDO:
        formatChange(entry, out, len);
        return;
    case CTRL_ACT_HUNT_START:
    case CTRL_ACT_HUNT_REFINE:
        /* A failed one may have counted nothing. */
        if (entry->outcome == CTRL_ACT_FAILED) {
            out[0] = 0;
            return;
        }
        snprintf(out, (size_t)len, entry->verb == CTRL_ACT_HUNT_START ? langActivityCandidates()
                                                                      : langActivityLeft(),
                 (unsigned)entry->amount);
        return;
    case CTRL_ACT_CONNECT:
    case CTRL_ACT_DISCONNECT:
    case CTRL_ACT_REVOKED:
    case CTRL_ACT_DENIED:
        /* Their detail is the client's name, or the op name, which Client or Operation shows. */
        out[0] = 0;
        return;
    }
    snprintf(out, (size_t)len, "%s", entry->outcome == CTRL_ACT_TIMED_OUT
                                      ? langActivityTimedOut() : entry->detail);
}

/* Why a request failed, from its error code: the common ones in words, else the code. */
static const char* failureReason(const char* code)
{
    static const struct { const char* code; LangText reason; } reasons[] = {
        { "no_machine", langActivityWhyNoMachine },    { "not_paused", langActivityWhyNotPaused },
        { "busy", langActivityWhyBusy },               { "dialog_open", langActivityWhyBusy },
        { "bad_address", langActivityWhyBadAddress },  { "bad_at", langActivityWhyBadAddress },
        { "out_of_range", langActivityWhyOutOfRange }, { "read_only", langActivityWhyReadOnly },
        { NULL, NULL }
    };
    int i;

    for (i = 0; reasons[i].code != NULL; i++) {
        if (strcmp(code, reasons[i].code) == 0) {
            return reasons[i].reason();
        }
    }
    return code;
}

static void formatResult(const CtrlActivityEntry* entry, char* out, int len)
{
    int used;

    if (entry->outcome == CTRL_ACT_READ_ONLY || entry->outcome == CTRL_ACT_CUT_OFF) {
        snprintf(out, (size_t)len, langActivityRefused(), entry->outcome == CTRL_ACT_READ_ONLY
                                                        ? langActivityWhyReadOnly()
                                                        : langActivityWhyCutOff());
        return;
    }
    formatOutcome(entry, out, len);
    used = (int)strlen(out);
    if (entry->outcome != CTRL_ACT_FAILED || used + 2 >= len) {
        return;
    }
    if (used > 0) {
        strcpy(out + used, "  ");
        used += 2;
    }
    if (entry->code[0] != 0) {
        snprintf(out + used, (size_t)(len - used), langActivityFailedWhy(),
                 failureReason(entry->code));
    }
    else {
        snprintf(out + used, (size_t)(len - used), "%s", langActivityFailed());
    }
}

static const char* gateMenuText(int level)
{
    switch (level) {
    case CTRL_GATE_READONLY: return langMenuAgentReadOnly();
    case CTRL_GATE_FULL:     return langMenuAgentFull();
    default:                 return langMenuAgentOff();
    }
}

/* Each client still connected by name and number, and whether it was cut off. */
static void formatClients(char* out, int len)
{
    CtrlClientInfo clients[CTRL_CLIENT_MAX];
    char names[STATUS_MAX];
    int  count = ctrlClientList(clients, CTRL_CLIENT_MAX);
    int  used = 0;
    int  i;

    if (count == 0) {
        snprintf(out, (size_t)len, "%s", langActivityNoTool());
        return;
    }
    names[0] = 0;
    for (i = 0; i < count && used >= 0 && used < (int)sizeof(names) - 2; i++) {
        if (i > 0) {
            used += snprintf(names + used, sizeof(names) - (size_t)used, ", ");
        }
        used += clientName(clients[i].label, (int)clients[i].client, names + used,
                           (int)sizeof(names) - used);
        if (clients[i].revoked && used >= 0 && used < (int)sizeof(names)) {
            used += snprintf(names + used, sizeof(names) - (size_t)used, " (%s)",
                             langActivityRevokedTag());
        }
    }
    snprintf(out, (size_t)len, langActivityConnected(), names);
}

static void formatStatus(char* out, int len)
{
    char   clients[STATUS_MAX];
    UInt32 first;
    UInt32 last;
    int    used;

    if (ctrlSocketIsListening()) {
        used = snprintf(out, (size_t)len, langActivityListening(),
                        ctrlSocketPort(), gateMenuText(ctrlGateLevel()));
    }
    else {
        used = snprintf(out, (size_t)len, "%s", ctrlSocketOrphanPending()
                        ? langActivityStillClosing() : langActivityNotListening());
    }
    formatClients(clients, sizeof(clients));
    if (used >= 0 && used < len) {
        used += snprintf(out + used, (size_t)(len - used), "\n%s", clients);
    }
    if (ctrlActivitySeqRange(&first, &last) && first > 1 && used >= 0 && used + 2 < len) {
        strcpy(out + used, "\n");
        snprintf(out + used + 1, (size_t)(len - used - 1), langActivityDropped(),
                 (unsigned)(first - 1));
    }
}

/* What did not happen as asked: refused, failed, or a write the memory did not keep. */
static int wentWrong(const CtrlActivityEntry* entry)
{
    switch (entry->outcome) {
    case CTRL_ACT_FAILED:
    case CTRL_ACT_NOT_KEPT:
    case CTRL_ACT_NOT_KEPT_ROM:
    case CTRL_ACT_READ_ONLY:
    case CTRL_ACT_CUT_OFF:
        return 1;
    default:
        return 0;
    }
}

static void formatCell(const CtrlActivityEntry* entry, int column, char* out, int len)
{
    switch (column) {
    case COLUMN_TIME:      formatTime(entry, out, len);      break;
    case COLUMN_CLIENT:    clientName(entry->label, (int)entry->client, out, len); break;
    case COLUMN_OPERATION: formatOperation(entry, out, len); break;
    case COLUMN_TARGET:    formatTarget(entry, out, len);    break;
    default:               formatResult(entry, out, len);    break;
    }
}

const char* agentActivityColumnTitle(int column)
{
    return column >= 0 && column < COLUMN_COUNT ? columnTitles[column]() : "";
}

void agentActivityCell(const CtrlActivityEntry* entry, int column, char* out, int len)
{
    formatCell(entry, column, out, len);
}

void agentActivityStatus(char* out, int len)
{
    formatStatus(out, len);
}

int agentActivityWentWrong(const CtrlActivityEntry* entry)
{
    return wentWrong(entry);
}

const char* agentActivityGateText(int level)
{
    return gateMenuText(level);
}
