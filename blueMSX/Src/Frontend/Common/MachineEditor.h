/*****************************************************************************
** blueMSX+ native port - Tools > Machine Editor, shared by QblueMSX and
** blueMSX-ImGui
**
** The Windows editor's logic (Win32machineConfig.c) is kept as it was, over
** "virtual controls": each control of its dialogs is a MeCtrl the frontends
** draw and report changes to. Four pages, as on Windows: slots (board, slot
** expansion, cartridge slots), memory (the list of what is in which slot,
** each entry edited in a dialog), chips (video and sound) and extras (CPU
** speeds, disk drives, CMOS).
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#ifndef MACHINE_EDITOR_H
#define MACHINE_EDITOR_H

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    /* Slots */
    ME_BOARD, ME_CART1, ME_CART2,
    ME_EXPANDED0, ME_EXPANDED1, ME_EXPANDED2, ME_EXPANDED3,     /* checkboxes */
    /* Chips */
    ME_VIDEOCHIP, ME_VRAM, ME_PSGSTEREO,
    /* Extras */
    ME_Z80FREQ, ME_R800FREQ, ME_FDCDRIVES, ME_CMOSENABLE, ME_CMOSBATTERY,
    /* The memory entry dialog */
    ME_ROMTYPE, ME_ROMSLOT, ME_ROMADDR, ME_ROMSIZE, ME_ROMIMAGE, ME_ROMBROWSE,
    ME_COUNT,
    ME_NONE = ME_COUNT
} MeId;

#define ME_MAX_ITEMS 160
#define ME_ITEM_LEN  64

/* A combo box, a check box or a text field. A combo with no items, or none
** chosen, shows text. */
typedef struct {
    int  enabled;
    int  checked;           /* 0, 1, or 2 for neither */
    char text[512];
    int  count;
    char items[ME_MAX_ITEMS][ME_ITEM_LEN];
    int  sel;               /* -1 none */
} MeCtrl;

const MeCtrl* meCtrl(MeId id);

/* Opens the machine to edit (the one running, as on Windows). */
void meOpen(const char* machineName);
void meClose(void);

const char* meMachineName(void);
int  meModified(void);
/* A combo's item chosen, or a check box set: what Windows did on WM_COMMAND. */
void meSet(MeId id, int value);

/* The machines to choose from; the names stay valid until the next call. */
int  meMachines(const char*** names);
/* Another machine: the caller has asked about losing the changes. */
void meSelectMachine(const char* name);
int  meMachineExists(const char* name);
void meSave(void);
void meSaveAs(const char* name);
/* Run: the edited machine becomes the emulator's, and it is restarted. */
void meRun(void);

/* The memory page: slot, address, type and image of each entry; error is set
** when its image could not be found. */
int  meEntryCount(void);
void meEntry(int index, char* slot, char* address, char* type, char* image, int len, int* error);
void meRemove(int index);
void meMoveEntry(int index, int delta);

/* The entry dialog, for entry index or a new one (-1). */
void meEditBegin(int index);
void meEditImage(const char* path);         /* browsed: also guesses the type */
void meEditImageText(const char* text);     /* typed */
void meEditEnd(int ok);

#ifdef __cplusplus
}
#endif

#endif
