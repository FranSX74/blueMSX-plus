/*****************************************************************************
** blueMSX+ - Platform layer: user interface hooks
**
** The arch* calls below need a user interface. They are turned into
** FrontendHooks calls; without a frontend implementation they do nothing.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#include "Platform.h"
#include "PlatformInternal.h"

#include "ArchDialog.h"
#include "ArchFile.h"
#include "ArchMenu.h"
#include "ArchNotifications.h"
#include "Properties.h"
#include "MediaDb.h"
#include "Language.h"
#include "Disk.h"
#include <SDL3/SDL.h>
#include <stdlib.h>

#include <stdio.h>
#include <string.h>

/* ---- Menus ---------------------------------------------------------------- */

static void showMenu(FrontendMenu menu, int x, int y)
{
    if (platformHooks()->showMenu) platformHooks()->showMenu(menu, x, y);
}

void archUpdateMenu(int show)
{
    if (platformHooks()->menuUpdate) platformHooks()->menuUpdate(show);
}

void archShowMenuSpecialCart1(int x, int y) { showMenu(FRONTEND_MENU_SPECIAL_CART1, x, y); }
void archShowMenuSpecialCart2(int x, int y) { showMenu(FRONTEND_MENU_SPECIAL_CART2, x, y); }
void archShowMenuReset(int x, int y)        { showMenu(FRONTEND_MENU_RESET, x, y); }
void archShowMenuHelp(int x, int y)         { showMenu(FRONTEND_MENU_HELP, x, y); }
void archShowMenuRun(int x, int y)          { showMenu(FRONTEND_MENU_RUN, x, y); }
void archShowMenuFile(int x, int y)         { showMenu(FRONTEND_MENU_FILE, x, y); }
void archShowMenuCart1(int x, int y)        { showMenu(FRONTEND_MENU_CART1, x, y); }
void archShowMenuCart2(int x, int y)        { showMenu(FRONTEND_MENU_CART2, x, y); }
void archShowMenuHarddisk(int x, int y)     { showMenu(FRONTEND_MENU_HARDDISK, x, y); }
void archShowMenuDiskA(int x, int y)        { showMenu(FRONTEND_MENU_DISKA, x, y); }
void archShowMenuDiskB(int x, int y)        { showMenu(FRONTEND_MENU_DISKB, x, y); }
void archShowMenuCassette(int x, int y)     { showMenu(FRONTEND_MENU_CASSETTE, x, y); }
void archShowMenuPrinter(int x, int y)      { showMenu(FRONTEND_MENU_PRINTER, x, y); }
void archShowMenuZoom(int x, int y)         { showMenu(FRONTEND_MENU_ZOOM, x, y); }
void archShowMenuOptions(int x, int y)      { showMenu(FRONTEND_MENU_OPTIONS, x, y); }
void archShowMenuTools(int x, int y)        { showMenu(FRONTEND_MENU_TOOLS, x, y); }
void archShowMenuJoyPort1(int x, int y)     { showMenu(FRONTEND_MENU_JOYPORT1, x, y); }
void archShowMenuJoyPort2(int x, int y)     { showMenu(FRONTEND_MENU_JOYPORT2, x, y); }
int  archMenuStripHeight(void)
{
    const FrontendHooks* h = platformHooks();
    return h->menuStripHeight ? h->menuStripHeight() : 0;
}
void archSetDpiOverride(unsigned int dpi)   {}

/* ---- Dialogs and window --------------------------------------------------- */

static void showDialog(FrontendDialog dialog, int arg)
{
    if (platformHooks()->showDialog) platformHooks()->showDialog(dialog, arg);
}

static void windowCommand(FrontendWindowCommand command)
{
    if (platformHooks()->windowCommand) platformHooks()->windowCommand(command);
}

void archShowPropertiesDialog(PropPage page) { showDialog(FRONTEND_DIALOG_PROPERTIES, (int)page); }
void archShowLanguageDialog(void)   { showDialog(FRONTEND_DIALOG_LANGUAGE, 0); }
void archShowHelpDialog(void)       { showDialog(FRONTEND_DIALOG_HELP, 0); }
void archShowAboutDialog(void)      { showDialog(FRONTEND_DIALOG_ABOUT, 0); }
void archShowCassettePosDialog(void){ showDialog(FRONTEND_DIALOG_CASSETTE_POS, 0); }
void archShowShortcutsEditor(void)  { showDialog(FRONTEND_DIALOG_SHORTCUTS, 0); }
void archShowKeyboardEditor(void)   { showDialog(FRONTEND_DIALOG_KEYBOARD, 0); }
void archShowMixer(void)            { showDialog(FRONTEND_DIALOG_MIXER, 0); }
void archShowDebugger(void)         { showDialog(FRONTEND_DIALOG_DEBUGGER, 0); }
void platformShowAgentActivity(void) { showDialog(FRONTEND_DIALOG_AGENT_ACTIVITY, 0); }
void platformShowLoadMemory(void)    { showDialog(FRONTEND_DIALOG_LOAD_MEMORY, 0); }
void platformShowDetailedMixer(void) { showDialog(FRONTEND_DIALOG_DETAILED_MIXER, 0); }
void platformShowLiveMidiMixer(void) { showDialog(FRONTEND_DIALOG_LIVE_MIDI_MIXER, 0); }
void platformToggleControlDeck(void) { showDialog(FRONTEND_DIALOG_CONTROL_DECK, 0); }
int  platformControlDeckOpen(void)
{
    return platformHooks()->controlDeckOpen ? platformHooks()->controlDeckOpen() : -1;
}
void platformShowTraceLogger(void)   { showDialog(FRONTEND_DIALOG_TRACE_LOGGER, 0); }
void archShowTrainer(void)          { showDialog(FRONTEND_DIALOG_TRAINER, 0); }
void archShowMachineEditor(void)    { showDialog(FRONTEND_DIALOG_MACHINE_EDITOR, 0); }

void archShowNoRomInZipDialog(void)  { platformFrontendMessage(FRONTEND_MESSAGE_WARNING, "The zip file holds no ROM image."); }
void archShowNoDiskInZipDialog(void) { platformFrontendMessage(FRONTEND_MESSAGE_WARNING, "The zip file holds no disk image."); }
void archShowNoCasInZipDialog(void)  { platformFrontendMessage(FRONTEND_MESSAGE_WARNING, "The zip file holds no cassette image."); }

void archShowStartEmuFailDialog(const char* machineName)
{
    char msg[512];
    snprintf(msg, sizeof(msg), "The emulation could not start with machine \"%s\". "
             "Its system ROMs may be missing.", machineName ? machineName : "");
    platformFrontendMessage(FRONTEND_MESSAGE_ERROR, msg);
}

void archShowDirAsDskOverflowDialog(int skippedCount, int skippedBytes)
{
    char msg[256];
    snprintf(msg, sizeof(msg), "%d file(s) (%d bytes) did not fit on the disk image.",
             skippedCount, skippedBytes);
    platformFrontendMessage(FRONTEND_MESSAGE_WARNING, msg);
}

void archMaximizeWindow(void)     { windowCommand(FRONTEND_WINDOW_MAXIMIZE); }
void archMinimizeWindow(void)     { windowCommand(FRONTEND_WINDOW_MINIMIZE); }
void archMinimizeMainWindow(void) { windowCommand(FRONTEND_WINDOW_MINIMIZE); }
void archCloseWindow(void)        { windowCommand(FRONTEND_WINDOW_CLOSE); }

void archQuit(void)
{
    if (platformHooks()->quit) platformHooks()->quit();
}

/* ---- Notifications -------------------------------------------------------- */

void archEmulationStartNotification(void)
{
    if (platformHooks()->emulationState) platformHooks()->emulationState(1);
}

void archEmulationStopNotification(void)
{
    if (platformHooks()->emulationState) platformHooks()->emulationState(0);
}

void archEmulationStartFailure(void)
{
    platformFrontendMessage(FRONTEND_MESSAGE_ERROR, "The emulation failed to start.");
}

void archEmuSuspendSignal(void) {}
void archDiskQuickChangeNotify(void) {}

void archReplayMissing(const char* fileName)
{
    char msg[600];
    snprintf(msg, sizeof(msg), "Replay file not found: %s", fileName);
    platformFrontendMessage(FRONTEND_MESSAGE_WARNING, msg);
}

void archReplaySaveFailure(const char* fileName)
{
    char msg[600];
    snprintf(msg, sizeof(msg), "Could not save the replay: %s", fileName);
    platformFrontendMessage(FRONTEND_MESSAGE_ERROR, msg);
}

void archCaptureToastInfo(const char* message)
{
    if (message) platformFrontendMessage(FRONTEND_MESSAGE_INFO, message);
}

void archCaptureToastSaved(const char* savedPath)
{
    char msg[600];
    if (savedPath == NULL) return;
    snprintf(msg, sizeof(msg), "Saved %s", savedPath);
    platformFrontendMessage(FRONTEND_MESSAGE_INFO, msg);
}

/* Skin hooks: page switches and window drags go to the frontend; theme child
** windows belong to the Win32 UI. */
void  archThemeSetNext(void) {}
void  archThemeUpdate(struct Theme* theme) { windowCommand(FRONTEND_WINDOW_THEME_PAGE); }
void* archWindowCreate(struct Theme* theme, int childWindow) { return NULL; }
void  archWindowApplyOwnership(void* hwnd) {}
void  archWindowApplyOwnershipAll(void) {}
void  archWindowStartMove(void) { windowCommand(FRONTEND_WINDOW_START_MOVE); }
void  archWindowMove(void) {}
void  archWindowEndMove(void) {}

/* ---- File choosers -------------------------------------------------------- */

#define ROM_FILTER  "ROM images|*.rom;*.ri;*.mx1;*.mx2;*.col;*.sg;*.sc;*.zip|All files|*"
#define DISK_FILTER "Disk images|*.dsk;*.di1;*.di2;*.360;*.720;*.sf7;*.zip|All files|*"
#define HD_FILTER   "Hard disk images|*.dsk;*.hdd;*.img;*.ide;*.zip|All files|*"
#define CAS_FILTER  "Cassette images|*.cas;*.wav;*.tsx;*.zip|All files|*"
#define STA_FILTER  "Saved states|*.sta|All files|*"
#define CAP_FILTER  "Replays|*.cap|All files|*"

static char chosen[1024];

static char* choose(FrontendFileKind kind, int index, int save, int directory,
                    int allowCreate, const char* title, const char* defaultDir,
                    const char* defaultName, const char* filters, char* rememberDir)
{
    FrontendFileRequest request;

    if (platformHooks()->chooseFile == NULL) {
        return NULL;
    }
    memset(&request, 0, sizeof(request));
    request.kind        = kind;
    request.index       = index;
    request.save        = save;
    request.directory   = directory;
    request.allowCreate = allowCreate;
    request.title       = title;
    request.defaultDir  = defaultDir;
    request.defaultName = defaultName;
    request.filters     = filters;

    if (!platformHooks()->chooseFile(&request, chosen, sizeof(chosen)) || chosen[0] == 0) {
        return NULL;
    }
    if (rememberDir != NULL) {
        char* slash;
        snprintf(rememberDir, PROP_MAXPATH, "%s", chosen);
        slash = strrchr(rememberDir, '/');
        if (slash != NULL && !directory) *slash = 0;
    }
    return chosen;
}

char* archFilenameGetOpenRom(Properties* properties, int cartSlot, RomType* romType)
{
    if (romType) *romType = ROM_UNKNOWN;
    return choose(FRONTEND_FILE_OPEN_ROM, cartSlot, 0, 0, 0, "Insert cartridge",
                  properties->cartridge.defDir, NULL, ROM_FILTER, properties->cartridge.defDir);
}

char* archFilenameGetOpenDisk(Properties* properties, int drive, int allowCreate)
{
    return choose(FRONTEND_FILE_OPEN_DISK, drive, 0, 0, allowCreate, "Insert disk",
                  properties->diskdrive.defDir, NULL, DISK_FILTER, properties->diskdrive.defDir);
}

char* archFilenameGetOpenHarddisk(Properties* properties, int drive, int allowCreate)
{
    return choose(FRONTEND_FILE_OPEN_HARDDISK, drive, 0, 0, allowCreate, "Insert hard disk",
                  properties->diskdrive.defHdDir, NULL, HD_FILTER, properties->diskdrive.defHdDir);
}

/* *outMsxFormat comes in with the caller's default (MSX-DOS 2 for a floppy,
** Nextor for a hard disk) and is left as it is: there is no format choice. */
char* archDirnameGetOpenDirDisk(Properties* properties, int drive, int* outMsxFormat)
{
    (void)outMsxFormat;
    if (drive >= FIRST_INTERNAL_HD_INDEX) {
        return choose(FRONTEND_FILE_OPEN_DISK_DIR, drive, 0, 1, 0, langMenuDiskDirInsert(),
                      properties->diskdrive.defHdDir, NULL, NULL, properties->diskdrive.defHdDir);
    }
    return choose(FRONTEND_FILE_OPEN_DISK_DIR, drive, 0, 1, 0, langMenuDiskDirInsert(),
                  properties->diskdrive.defDir, NULL, NULL, properties->diskdrive.defDir);
}

void archShowDirDiskSkippedDialog(int tooLarge, int onlineOnly, int subDirs)
{
    char msg[1536] = "";

    if (tooLarge > 0) {
        snprintf(msg + strlen(msg), sizeof(msg) - strlen(msg), langErrorDirDiskTooLarge(), tooLarge);
    }
    if (onlineOnly > 0) {
        if (msg[0]) strcat(msg, "\n\n");
        snprintf(msg + strlen(msg), sizeof(msg) - strlen(msg), langErrorDirDiskOnline(), onlineOnly);
    }
    if (subDirs > 0) {
        if (msg[0]) strcat(msg, "\n\n");
        snprintf(msg + strlen(msg), sizeof(msg) - strlen(msg), langErrorDirDiskSubdirs(), subDirs);
    }
    if (msg[0]) platformFrontendMessage(FRONTEND_MESSAGE_WARNING, msg);
}

void archShowDirUnreadable(const char* directory)
{
    char msg[1536];

    snprintf(msg, sizeof(msg), langErrorDirDiskUnreadable(), directory);
    platformFrontendMessage(FRONTEND_MESSAGE_WARNING, msg);
}

/* ---- Questions ------------------------------------------------------------ */

static int ask(FrontendMessageKind kind, const char* text, const char* const* buttons, int count,
               int defaultIndex, int cancelIndex)
{
    const FrontendHooks* hooks = platformHooks();
    SDL_MessageBoxButtonData data[4];
    SDL_MessageBoxData box;
    int pressed = cancelIndex;
    int i;

    if (hooks->ask != NULL) {
        return hooks->ask(kind, langWarningTitle(), text, buttons, count, defaultIndex, cancelIndex);
    }
    SDL_zero(box);
    for (i = 0; i < count && i < 4; i++) {
        SDL_zero(data[i]);
        data[i].buttonID = i;
        data[i].text = buttons[i];
        if (i == defaultIndex) data[i].flags |= SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT;
        if (i == cancelIndex) data[i].flags |= SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT;
    }
    box.flags = kind == FRONTEND_MESSAGE_ERROR ? SDL_MESSAGEBOX_ERROR : SDL_MESSAGEBOX_WARNING;
    box.title = langWarningTitle();
    box.message = text;
    box.numbuttons = i;
    box.buttons = data;
    if (!SDL_ShowMessageBox(&box, &pressed)) return cancelIndex;
    return pressed;
}

static int askYesNo(const char* text)
{
    const char* buttons[2] = { langDlgYes(), langDlgNo() };

    return ask(FRONTEND_MESSAGE_WARNING, text, buttons, 2, 1, 1) == 0;
}

/* There is no hidden mode here: the window is always there to ask. */
int archDirUnattended(void)
{
    return 0;
}

void archReportDirUnattended(const char* directory, int written)
{
    fprintf(stderr, "blueMSX+: %s %s\n", written ? "Writing what the MSX changed to the directory:" :
            "Dropping what the MSX changed, as its writeback option is not given:", directory);
}

/* 1 write, 2 forget what the MSX wrote, 0 cancel; forgetting is asked twice. */
int archAskDirChanges(const char* directory, int created, int changed, int deleted, int skipped, int mass)
{
    const char* buttons[3] = { langDlgDirWriteApply(), langDlgDirWriteDiscard(), langDlgCancel() };
    char text[4096];
    int answer;

    snprintf(text, sizeof(text) - 512, langDlgDirWriteSummary(), directory, created, changed, deleted, skipped);
    if (mass) {
        strcat(text, "\n\n");
        strncat(text, langDlgDirWriteMass(), 500);
    }
    do {
        answer = ask(FRONTEND_MESSAGE_WARNING, text, buttons, 3, 0, 2) + 1;
        if (answer == 3) answer = 0;
    } while (answer == 2 && !askYesNo(langDlgDirWriteDiscardSure()));
    return answer;
}

int archAskDirInvalid(const char* directory)
{
    char text[4096];

    snprintf(text, sizeof(text), langErrorDirWriteInvalid(), directory);
    return askYesNo(text);
}

int archAskDirHostError(const char* directory)
{
    char text[4096];

    snprintf(text, sizeof(text), langErrorDirWriteHost(), directory);
    return askYesNo(text);
}

void archShowDirStateLoaded(void)
{
    platformFrontendMessage(FRONTEND_MESSAGE_INFO, langInfoDirWriteState());
}

void archShowDirWriteFailed(int failed, const char* session)
{
    char text[4096];

    snprintf(text, sizeof(text), langErrorDirWriteFailed(), failed, session);
    platformFrontendMessage(FRONTEND_MESSAGE_WARNING, text);
}

char* archFilenameGetOpenCas(Properties* properties)
{
    return choose(FRONTEND_FILE_OPEN_CAS, 0, 0, 0, 0, "Insert cassette",
                  properties->cassette.defDir, NULL, CAS_FILTER, properties->cassette.defDir);
}

char* archFilenameGetNewCas(Properties* properties)
{
    return choose(FRONTEND_FILE_NEW_CAS, 0, 1, 0, 1, "New cassette image",
                  properties->cassette.defDir, "new.cas", CAS_FILTER, properties->cassette.defDir);
}

char* archFilenameGetSaveCas(Properties* properties, int* type)
{
    if (type) *type = 0;
    return choose(FRONTEND_FILE_SAVE_CAS, 0, 1, 0, 1, "Save cassette",
                  properties->cassette.defDir, NULL, CAS_FILTER, properties->cassette.defDir);
}

char* archFilenameGetOpenState(Properties* properties)
{
    return choose(FRONTEND_FILE_OPEN_STATE, 0, 0, 0, 0, "Load state",
                  NULL, NULL, STA_FILTER, NULL);
}

char* archFilenameGetSaveState(Properties* properties)
{
    return choose(FRONTEND_FILE_SAVE_STATE, 0, 1, 0, 1, "Save state",
                  NULL, NULL, STA_FILTER, NULL);
}

char* archFilenameGetOpenCapture(Properties* properties)
{
    return choose(FRONTEND_FILE_OPEN_CAPTURE, 0, 0, 0, 0, "Load replay",
                  NULL, NULL, CAP_FILTER, NULL);
}

char* archFilenameGetSaveCapture(Properties* properties, const char* title, const char* defaultDir,
                                 const char* defaultName, const char* extension,
                                 const char* fileTypeLabel)
{
    char filters[256];
    snprintf(filters, sizeof(filters), "%s|*%s|All files|*",
             fileTypeLabel ? fileTypeLabel : "Files", extension ? extension : "");
    return choose(FRONTEND_FILE_SAVE_CAPTURE, 0, 1, 0, 1, title, defaultDir, defaultName,
                  filters, NULL);
}

char* archFileSave(char* title, char* extensionList, char* defaultDir, char* extensions,
                   int* selectedExtension, char* defExt)
{
    if (selectedExtension) *selectedExtension = 0;
    return choose(FRONTEND_FILE_SAVE_GENERIC, 0, 1, 0, 1, title, defaultDir, NULL, NULL, NULL);
}

/* ---- One file out of a zip ------------------------------------------------ */

static char* chooseInZip(const char* title, const char* description, const char* zipName,
                         const char* fileList, int count, const char* current, int* autostart)
{
    static char chosen[512];
    const char** items;
    FrontendListRequest req;
    const char* p = fileList;
    int i;
    int index;

    if (platformHooks()->chooseFromList == NULL || fileList == NULL || count <= 0) {
        return NULL;
    }
    items = (const char**)calloc(count, sizeof(char*));
    if (items == NULL) return NULL;

    memset(&req, 0, sizeof(req));
    req.title = title;
    req.description = description;
    req.zipName = zipName;
    req.items = items;
    req.count = count;
    req.selected = -1;
    req.autostart = autostart ? *autostart : -1;
    for (i = 0; i < count; i++) {
        items[i] = p;
        if (current && strcmp(current, p) == 0) req.selected = i;
        p += strlen(p) + 1;
    }

    index = platformHooks()->chooseFromList(&req);
    if (index >= 0 && index < count) {
        snprintf(chosen, sizeof(chosen), "%s", items[index]);
        if (autostart && *autostart != -1) *autostart = req.autostart;
    }
    free(items);
    return index >= 0 && index < count ? chosen : NULL;
}

char* archFilenameGetOpenRomZip(Properties* properties, int cartSlot, const char* fname,
                                const char* fileList, int count, int* autostart, int* romType)
{
    char* name = chooseInZip(langDlgLoadRom(), langDlgLoadRomDesc(), fname, fileList, count,
                             properties->media.carts[cartSlot ? 1 : 0].fileNameInZip, autostart);
    if (name && romType) *romType = ROM_UNKNOWN;
    return name;
}

char* archFilenameGetOpenDiskZip(Properties* properties, int drive, const char* fname,
                                 const char* fileList, int count, int* autostart)
{
    return chooseInZip(langDlgLoadDsk(), langDlgLoadDskDesc(), fname, fileList, count,
                       properties->media.disks[drive ? 1 : 0].fileNameInZip, autostart);
}

char* archFilenameGetOpenCasZip(Properties* properties, const char* fname,
                                const char* fileList, int count, int* autostart)
{
    return chooseInZip(langDlgLoadCas(), langDlgLoadCasDesc(), fname, fileList, count,
                       properties->media.tapes[0].fileNameInZip, autostart);
}

char* archFilenameGetOpenAnyZip(Properties* properties, const char* fname,
                                const char* fileList, int count, int* autostart, int* romType)
{
    char* name = chooseInZip(langDlgLoadRomDskCas(), langDlgLoadRomDskCasDesc(), fname,
                             fileList, count, NULL, autostart);
    if (name && romType) *romType = ROM_UNKNOWN;
    return name;
}
