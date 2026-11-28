/*****************************************************************************
** blueMSX+ native port - Tools > Machine Editor's logic
**
** See MachineEditor.h. Between the two marked lines below is the Windows
** editor's own code (Win32/Win32machineConfig.c), unchanged, so both keep
** doing the same; the few Win32 calls it makes work on the MeCtrl table.
**
** Copyright (C) 2003-2006 Daniel Vik (the Windows editor)
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#include "MachineEditor.h"

#include "ArrayList.h"
#include "Language.h"
#include "Machine.h"
#include "MediaDb.h"
#include "Platform.h"
#include "Properties.h"
#include "RomLoader.h"
#include "SysRomLocator.h"
#include "Actions.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#pragma GCC diagnostic ignored "-Wformat-truncation"
#pragma GCC diagnostic ignored "-Wrestrict"

/* ---- The Win32 calls, on virtual controls ---------------------------------- */

typedef intptr_t HWND;
typedef int      INT;
typedef intptr_t LPARAM;
#ifndef TRUE
#define TRUE  1
#define FALSE 0
#endif

enum { CB_ERR = -1, CB_DELETESTRING = 1, CB_SETCURSEL, CB_GETCURSEL, CB_GETLBTEXT, BM_SETCHECK, BM_GETCHECK };
enum { BST_UNCHECKED = 0, BST_CHECKED = 1, BST_INDETERMINATE = 2 };

static MeCtrl ctrls[ME_COUNT + 1];      /* the last takes what the editor has no use for */

#define IDC_CONFBOARD            ME_BOARD
#define IDC_CONF_SLOTCART1       ME_CART1
#define IDC_CONF_SLOTCART2       ME_CART2
#define IDC_CONF_SLOTSUBSLOTTED1 ME_EXPANDED0
#define IDC_CONF_SLOTSUBSLOTTED2 ME_EXPANDED1
#define IDC_CONF_SLOTSUBSLOTTED3 ME_EXPANDED2
#define IDC_CONF_SLOTSUBSLOTTED4 ME_EXPANDED3
#define IDC_CONF_SLOTPRIMARY1    ME_NONE    /* the radio buttons' other half */
#define IDC_CONF_SLOTPRIMARY2    ME_NONE
#define IDC_CONF_SLOTPRIMARY3    ME_NONE
#define IDC_CONF_SLOTPRIMARY4    ME_NONE
#define IDC_CONF_VIDEOCHIP       ME_VIDEOCHIP
#define IDC_CONF_VRAM            ME_VRAM
#define IDC_AUDIOPSGSTEREO       ME_PSGSTEREO
#define IDC_CPUZ80FREQ           ME_Z80FREQ
#define IDC_CPUR800FREQ          ME_R800FREQ
#define IDC_FDCNUMDRIVES         ME_FDCDRIVES
#define IDC_CMOSENABLE           ME_CMOSENABLE
#define IDC_CMOSBATTERY          ME_CMOSBATTERY
#define IDC_ROMTYPE              ME_ROMTYPE
#define IDC_ROMSLOT              ME_ROMSLOT
#define IDC_ROMADDR              ME_ROMADDR
#define IDC_ROMSIZE              ME_ROMSIZE
#define IDC_ROMIMAGE             ME_ROMIMAGE
#define IDC_ROMBROWSE            ME_ROMBROWSE

static HWND GetDlgItem(HWND dlg, int id) { (void)dlg; return id; }

static void EnableWindow(HWND h, int enable) { ctrls[h].enabled = enable; }

static void SetWindowTextU(HWND h, const char* text)
{
    snprintf(ctrls[h].text, sizeof(ctrls[h].text), "%s", text ? text : "");
}

static void GetWindowTextU(HWND h, char* out, int len)
{
    snprintf(out, len, "%s", ctrls[h].text);
}

static void ComboAddStringU(HWND h, const char* text)
{
    MeCtrl* c = &ctrls[h];
    if (c->count < ME_MAX_ITEMS) snprintf(c->items[c->count++], ME_ITEM_LEN, "%s", text);
}

static intptr_t SendMessage(HWND h, int msg, intptr_t wp, intptr_t lp)
{
    MeCtrl* c = &ctrls[h];
    switch (msg) {
    case CB_DELETESTRING:
        /* The editor only ever empties a list, from the top. */
        if (c->count == 0) return CB_ERR;
        if (--c->count == 0) {
            c->sel = -1;
            c->text[0] = 0;
        }
        else {
            memmove(c->items[0], c->items[1], (size_t)c->count * ME_ITEM_LEN);
        }
        return c->count;
    case CB_SETCURSEL:
        c->sel = wp >= 0 && wp < c->count ? (int)wp : -1;
        if (c->sel >= 0) snprintf(c->text, sizeof(c->text), "%s", c->items[c->sel]);
        return c->sel;
    case CB_GETCURSEL:
        return c->sel >= 0 ? c->sel : CB_ERR;
    case CB_GETLBTEXT:
        if (wp < 0 || wp >= c->count) return CB_ERR;
        strcpy((char*)lp, c->items[wp]);
        return (intptr_t)strlen(c->items[wp]);
    case BM_SETCHECK:
        c->checked = (int)wp;
        return 0;
    case BM_GETCHECK:
        return c->checked;
    }
    return 0;
}

#define SendDlgItemMessage(dlg, id, msg, wp, lp) SendMessage(GetDlgItem(dlg, id), msg, (intptr_t)(wp), (intptr_t)(lp))
#define SendMessage(h, msg, wp, lp) SendMessage(h, msg, (intptr_t)(wp), (intptr_t)(lp))

/* The Windows editor's state. */
static Machine* machine;
static int machineModified;
static char machineName[64];

static void setCartSlotDropdown(HWND hDlg, int cart, int dropdownId);
/* ==== From Win32/Win32machineConfig.c ==================================== */

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wswitch"
#pragma GCC diagnostic ignored "-Wpointer-sign"
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wformat-truncation"

static Machine* machineRef;

static SlotInfo editSlotInfo;
static int      editRamNormalSize;
static int      editRamMapperSize;
static int      editRamMirroredSize;
static int      editExtRamSize;

static int      editMegaRamSize;
static int      editMegaSCSISize;
static int      editEseRamSize;
static int      editWaveSCSISize;
static int      editEseSCCSize;


static void setBtCheck(HWND hDlg, int id, int check, int enable) {
    HWND hwnd = GetDlgItem(hDlg, id);

    if (check) {
        SendMessage(hwnd, BM_SETCHECK, BST_CHECKED, 0);
    }
    else {
        SendMessage(hwnd, BM_SETCHECK, BST_UNCHECKED, 0);
    }
    if (!enable) {
        SendMessage(hwnd, BM_SETCHECK, BST_INDETERMINATE, 0);
    }
}

static int getBtCheck(HWND hDlg, int id) {
    HWND hwnd = GetDlgItem(hDlg, id);

    return BST_CHECKED == SendMessage(hwnd, BM_GETCHECK, 0, 0) ? 1 : 0;
}

static void setSubSlotsEnable(HWND hDlg, int nEnable) {

    if (nEnable) {
        setBtCheck(hDlg, IDC_CONF_SLOTPRIMARY1,   !machine->slot[0].subslotted, 1);
        setBtCheck(hDlg, IDC_CONF_SLOTSUBSLOTTED1, machine->slot[0].subslotted, 1);
        setBtCheck(hDlg, IDC_CONF_SLOTPRIMARY2,   !machine->slot[1].subslotted, 1);
        setBtCheck(hDlg, IDC_CONF_SLOTSUBSLOTTED2, machine->slot[1].subslotted, 1);
        setBtCheck(hDlg, IDC_CONF_SLOTPRIMARY3,   !machine->slot[2].subslotted, 1);
        setBtCheck(hDlg, IDC_CONF_SLOTSUBSLOTTED3, machine->slot[2].subslotted, 1);
        setBtCheck(hDlg, IDC_CONF_SLOTPRIMARY4,   !machine->slot[3].subslotted, 1);
        setBtCheck(hDlg, IDC_CONF_SLOTSUBSLOTTED4, machine->slot[3].subslotted, 1);
        setCartSlotDropdown(hDlg, 0, IDC_CONF_SLOTCART1);
        setCartSlotDropdown(hDlg, 1, IDC_CONF_SLOTCART2);
    }
    else {
        setBtCheck(hDlg, IDC_CONF_SLOTPRIMARY1,    1, 1);
        setBtCheck(hDlg, IDC_CONF_SLOTSUBSLOTTED1, 0, 1);
        setBtCheck(hDlg, IDC_CONF_SLOTPRIMARY2,    1, 1);
        setBtCheck(hDlg, IDC_CONF_SLOTSUBSLOTTED2, 0, 1);
        setBtCheck(hDlg, IDC_CONF_SLOTPRIMARY3,    1, 1);
        setBtCheck(hDlg, IDC_CONF_SLOTSUBSLOTTED3, 0, 1);
        setBtCheck(hDlg, IDC_CONF_SLOTPRIMARY4,    1, 1);
        setBtCheck(hDlg, IDC_CONF_SLOTSUBSLOTTED4, 0, 1);
        machine->slot[0].subslotted = 0;
        machine->slot[1].subslotted = 0;
        machine->slot[2].subslotted = 0;
        machine->slot[3].subslotted = 0;
        setCartSlotDropdown(hDlg, 0, IDC_CONF_SLOTCART1);
        setCartSlotDropdown(hDlg, 1, IDC_CONF_SLOTCART2);
        switch (machine->board.type) {
        case BOARD_SVI:
            SendDlgItemMessage(hDlg, IDC_CONF_SLOTCART1, CB_SETCURSEL, 1, 0);
            SendDlgItemMessage(hDlg, IDC_CONF_SLOTCART2, CB_SETCURSEL, 0, 0);
            break;
        case BOARD_COLECO:
        case BOARD_COLECOADAM:
            SendDlgItemMessage(hDlg, IDC_CONF_SLOTCART1, CB_SETCURSEL, 0, 0);
            SendDlgItemMessage(hDlg, IDC_CONF_SLOTCART2, CB_SETCURSEL, 0, 0);
            break;
        case BOARD_SG1000:
        case BOARD_SC3000:
        case BOARD_SF7000:
            SendDlgItemMessage(hDlg, IDC_CONF_SLOTCART1, CB_SETCURSEL, 0, 0);
            SendDlgItemMessage(hDlg, IDC_CONF_SLOTCART2, CB_SETCURSEL, 0, 0);
            break;
        }
    }
    EnableWindow(GetDlgItem(hDlg, IDC_CONF_SLOTSUBSLOTTED1), nEnable);
    EnableWindow(GetDlgItem(hDlg, IDC_CONF_SLOTSUBSLOTTED2), nEnable);
    EnableWindow(GetDlgItem(hDlg, IDC_CONF_SLOTSUBSLOTTED3), nEnable);
    EnableWindow(GetDlgItem(hDlg, IDC_CONF_SLOTSUBSLOTTED4), nEnable);
    EnableWindow(GetDlgItem(hDlg, IDC_CONF_SLOTCART2), nEnable);
}

static void setBoardDropdown(HWND hDlg) {
    while (CB_ERR != SendDlgItemMessage(hDlg, IDC_CONFBOARD, CB_DELETESTRING, 0, 0));

    ComboAddStringU(GetDlgItem(hDlg, IDC_CONFBOARD), "MSX");
    ComboAddStringU(GetDlgItem(hDlg, IDC_CONFBOARD), "MSX S-3527");
    ComboAddStringU(GetDlgItem(hDlg, IDC_CONFBOARD), "MSX S-1985");
    ComboAddStringU(GetDlgItem(hDlg, IDC_CONFBOARD), "MSX T-9769B");
    ComboAddStringU(GetDlgItem(hDlg, IDC_CONFBOARD), "MSX T-9769C");
    ComboAddStringU(GetDlgItem(hDlg, IDC_CONFBOARD), "MSX Forte II");
    ComboAddStringU(GetDlgItem(hDlg, IDC_CONFBOARD), "SVI");
    ComboAddStringU(GetDlgItem(hDlg, IDC_CONFBOARD), "ColecoVision");
    ComboAddStringU(GetDlgItem(hDlg, IDC_CONFBOARD), "ColecoAdam");
    ComboAddStringU(GetDlgItem(hDlg, IDC_CONFBOARD), "SG-1000");
    ComboAddStringU(GetDlgItem(hDlg, IDC_CONFBOARD), "SC-3000");
    ComboAddStringU(GetDlgItem(hDlg, IDC_CONFBOARD), "SF-7000");

    switch (machine->board.type) {
    default:
    case BOARD_MSX:
        SendDlgItemMessage(hDlg, IDC_CONFBOARD, CB_SETCURSEL, 0, 0);
        setSubSlotsEnable(hDlg, 1);
        break;
    case BOARD_MSX_S3527:
        SendDlgItemMessage(hDlg, IDC_CONFBOARD, CB_SETCURSEL, 1, 0);
        setSubSlotsEnable(hDlg, 1);
        break;
    case BOARD_MSX_S1985:
        SendDlgItemMessage(hDlg, IDC_CONFBOARD, CB_SETCURSEL, 2, 0);
        setSubSlotsEnable(hDlg, 1);
        break;
    case BOARD_MSX_T9769B:
        SendDlgItemMessage(hDlg, IDC_CONFBOARD, CB_SETCURSEL, 3, 0);
        setSubSlotsEnable(hDlg, 1);
        break;
    case BOARD_MSX_T9769C:
        SendDlgItemMessage(hDlg, IDC_CONFBOARD, CB_SETCURSEL, 4, 0);
        setSubSlotsEnable(hDlg, 1);
        break;
    case BOARD_MSX_FORTE_II:
        SendDlgItemMessage(hDlg, IDC_CONFBOARD, CB_SETCURSEL, 5, 0);
        setSubSlotsEnable(hDlg, 0);
        break;
    case BOARD_SVI:
        SendDlgItemMessage(hDlg, IDC_CONFBOARD, CB_SETCURSEL, 6, 0);
        setSubSlotsEnable(hDlg, 0);
        break;
    case BOARD_COLECO:
        SendDlgItemMessage(hDlg, IDC_CONFBOARD, CB_SETCURSEL, 7, 0);
        setSubSlotsEnable(hDlg, 0);
        break;
    case BOARD_COLECOADAM:
        SendDlgItemMessage(hDlg, IDC_CONFBOARD, CB_SETCURSEL, 8, 0);
        setSubSlotsEnable(hDlg, 0);
        break;
    case BOARD_SG1000:
        SendDlgItemMessage(hDlg, IDC_CONFBOARD, CB_SETCURSEL, 9, 0);
        setSubSlotsEnable(hDlg, 0);
        break;
    case BOARD_SC3000:
        SendDlgItemMessage(hDlg, IDC_CONFBOARD, CB_SETCURSEL, 10, 0);
        setSubSlotsEnable(hDlg, 0);
        break;
    case BOARD_SF7000:
        SendDlgItemMessage(hDlg, IDC_CONFBOARD, CB_SETCURSEL, 11, 0);
        setSubSlotsEnable(hDlg, 0);
        break;
    }
}

static int getBoardDropDown(HWND hDlg) {
    int oldType = machine->board.type;
    int idx = (int)SendDlgItemMessage(hDlg, IDC_CONFBOARD, CB_GETCURSEL, 0, 0);

    switch (idx) {
    default:
    case 0:
        machine->board.type = BOARD_MSX;
        setSubSlotsEnable(hDlg, 1);
        break;
    case 1:
        machine->board.type = BOARD_MSX_S3527;
        setSubSlotsEnable(hDlg, 1);
        break;
    case 2:
        machine->board.type = BOARD_MSX_S1985;
        setSubSlotsEnable(hDlg, 1);
        break;
    case 3:
        machine->board.type = BOARD_MSX_T9769B;
        setSubSlotsEnable(hDlg, 1);
        break;
    case 4:
        machine->board.type = BOARD_MSX_T9769C;
        setSubSlotsEnable(hDlg, 1);
        break;
    case 5:
        machine->board.type = BOARD_MSX_FORTE_II;
        setSubSlotsEnable(hDlg, 0);
        break;
    case 6:
        machine->board.type = BOARD_SVI;
        setSubSlotsEnable(hDlg, 0);
        break;
    case 7:
        machine->board.type = BOARD_COLECO;
        setSubSlotsEnable(hDlg, 0);
        break;
    case 8:
        machine->board.type = BOARD_COLECOADAM;
        setSubSlotsEnable(hDlg, 0);
        break;
    case 9:
        machine->board.type = BOARD_SG1000;
        setSubSlotsEnable(hDlg, 0);
        break;
    case 10:
        machine->board.type = BOARD_SC3000;
        setSubSlotsEnable(hDlg, 0);
        break;
    case 11:
        machine->board.type = BOARD_SF7000;
        setSubSlotsEnable(hDlg, 0);
        break;
    }

    return machine->board.type != oldType;
}

static int getCartSlotDropDown(HWND hDlg, int cart, int dropdownId) {
    int slot    = machine->cart[cart].slot;
    int subslot = machine->cart[cart].subslot;

    char selection[64];
    int i;

    int idx = (int)SendMessage(GetDlgItem(hDlg, dropdownId), CB_GETCURSEL, 0, 0);
    int rv = (int)SendMessage(GetDlgItem(hDlg, dropdownId), CB_GETLBTEXT, idx, (LPARAM)selection);

    if (rv == CB_ERR) {
        return 0;
    }

    for (i = 0; i < 4; i++) {
        if (machine->slot[i].subslotted) {
            int j;

            for (j = 0; j < 4; j++) {
                char buffer[128];
                sprintf(buffer, "%s %d-%d", langConfSlot(), i, j);

                if (0 == strcmp(buffer, selection)) {
                    machine->cart[cart].slot = i;
                    machine->cart[cart].subslot = j;
                }
            }
        }
        else {
            char buffer[128];
            sprintf(buffer, "%s %d", langConfSlot(), i);
            if (0 == strcmp(buffer, selection)) {
                machine->cart[cart].slot = i;
                machine->cart[cart].subslot = 0;
            }
        }
    }

    return slot != machine->cart[cart].slot || subslot != machine->cart[cart].subslot;
}

static void setCartSlotDropdown(HWND hDlg, int cart, int dropdownId) {
    int index = 0;
    int i;

    while (CB_ERR != SendDlgItemMessage(hDlg, dropdownId, CB_DELETESTRING, 0, 0));

    for (i = 0; i < 4; i++) {
        if (machine->slot[i].subslotted) {
            int j;

            for (j = 0; j < 4; j++) {
                char buffer[128];
                sprintf(buffer, "%s% d-%d", langConfSlot(), i, j);
                ComboAddStringU(GetDlgItem(hDlg, dropdownId), buffer);
                if (machine->cart[cart].slot == i && machine->cart[cart].subslot == j) {
                    SendDlgItemMessage(hDlg, dropdownId, CB_SETCURSEL, index, 0);
                }
                index++;
            }
        }
        else {
            char buffer[128];
            sprintf(buffer, "%s %d", langConfSlot(), i);
            ComboAddStringU(GetDlgItem(hDlg, dropdownId), buffer);
            if (machine->cart[cart].slot == i) {
                SendDlgItemMessage(hDlg, dropdownId, CB_SETCURSEL, index, 0);
            }
            index++;
        }
    }
}


static void getSizeControl(HWND hDlg)
{
    char selection[64];
    int idx = (int)SendMessage(GetDlgItem(hDlg, IDC_ROMSIZE), CB_GETCURSEL, 0, 0);
    int rv = (int)SendMessage(GetDlgItem(hDlg, IDC_ROMSIZE), CB_GETLBTEXT, idx, (LPARAM)selection);
    int value;

    if (rv == CB_ERR) {
        return;
    }

    rv = sscanf(selection, "%d", &value);
    if (rv != 1) {
        return;
    }

    if (editSlotInfo.romType == RAM_NORMAL) {
        if (value == 8 || value == 16 || value == 24 || value == 32 || value == 64) {
            editRamNormalSize = 1024 * value;
            editSlotInfo.startPage = 8 - editRamNormalSize / 0x2000;
        }
    }

    if (editSlotInfo.romType == RAM_1KB_MIRRORED || editSlotInfo.romType == RAM_2KB_MIRRORED) {
        if (value ==  8 || value == 16 || value == 24 || value == 32 || 
            value == 40 || value == 48 || value == 56 || value == 64) {
            editRamMirroredSize = 1024 * value;
            editSlotInfo.startPage = 8 - editRamMirroredSize / 0x2000;
        }
    }

    if (editSlotInfo.romType == RAM_MAPPER) {
        if (value == 1 || value == 2 || value == 4) {
            editRamMapperSize = 1024 * 1024 * value;
        }
        if (value == 64 || value == 128 || value == 256 || value == 512) {
            editRamMapperSize = 1024 * value;
        }
    }

    if (editSlotInfo.romType == ROM_EXTRAM) {
        if (value == 1 || value == 2 || value == 4) {
            editExtRamSize = 1024 * 1024 * value;
        }
        if (value == 512) {
            editExtRamSize = 1024 * value;
        }
    }

    if (editSlotInfo.romType == ROM_MEGARAM) {
        if (value == 2) {
            editMegaRamSize = 1024 * 1024 * value;
        }
        if (value == 128 || value == 256 || value == 512 || value == 768) {
            editMegaRamSize = 1024 * value;
        }
    }

    if (editSlotInfo.romType == SRAM_MEGASCSI) {
        if (value == 1) {
            editMegaSCSISize = 0x100000;
        }
        if (value == 128 || value == 256 || value == 512) {
            editMegaSCSISize = 1024 * value;
        }
    }

    if (editSlotInfo.romType == SRAM_ESERAM) {
        if (value == 1) {
            editEseRamSize = 0x100000;
        }
        if (value == 128 || value == 256 || value == 512) {
            editEseRamSize = 1024 * value;
        }
    }

    if (editSlotInfo.romType == SRAM_WAVESCSI) {
        if (value == 1) {
            editWaveSCSISize = 0x100000;
        }
        if (value == 128 || value == 256 || value == 512) {
            editWaveSCSISize = 1024 * value;
        }
    }

    if (editSlotInfo.romType == SRAM_ESESCC) {
        if (value == 128 || value == 256 || value == 512) {
            editEseSCCSize = 1024 * value;
        }
    }
}

static void getSlotControl(HWND hDlg)
{
    int index = 0;
    int sel;
    int i;
    int j;

    if (editSlotInfo.romType == SRAM_MATSUSHITA || editSlotInfo.romType == ROM_GIDE ||
        editSlotInfo.romType == SRAM_MATSUSHITA_TURBO ||
        editSlotInfo.romType == ROM_TURBORTIMER || editSlotInfo.romType == ROM_TURBORIO ||
        editSlotInfo.romType == SRAM_S1985 || editSlotInfo.romType == ROM_S1990 ||
        editSlotInfo.romType == ROM_F4INVERTED || editSlotInfo.romType == ROM_F4DEVICE ||
        editSlotInfo.romType == ROM_NMS8280DIGI || editSlotInfo.romType == ROM_NMS1210 || 
        editSlotInfo.romType == ROM_MOONSOUND || editSlotInfo.romType == ROM_MSXMIDI ||
        editSlotInfo.romType == ROM_MSXMIDI_EXTERNAL ||
        editSlotInfo.romType == ROM_KANJI || editSlotInfo.romType == ROM_KANJI12 ||
        editSlotInfo.romType == ROM_JISYO || editSlotInfo.romType == ROM_MSXAUDIODEV ||
        editSlotInfo.romType == ROM_TURBORPCM || editSlotInfo.romType == ROM_SVI328FDC ||
        editSlotInfo.romType == ROM_JOYREXPSG || editSlotInfo.romType == ROM_MAKOTO ||
        editSlotInfo.romType == ROM_OPCODEPSG || editSlotInfo.romType == ROM_OPCODESLOT ||
        editSlotInfo.romType == ROM_SVI328COL80 || editSlotInfo.romType == ROM_SVI328PRN ||
        editSlotInfo.romType == ROM_SVI727COL80 || editSlotInfo.romType == ROM_SVI328RSIDE ||
        editSlotInfo.romType == ROM_MSXPRN || editSlotInfo.romType == ROM_SVI328RS232) {
        return;
    }

    sel = (int)SendDlgItemMessage(hDlg, IDC_ROMSLOT, CB_GETCURSEL, 0, 0);
    if (sel == CB_ERR) {
        return;
    }

    for (i = 0; i < 4; i++) {
        for (j = 0; j < (machine->slot[i].subslotted ? 4 : 1); j++) {
            if (index == sel) {
                editSlotInfo.slot = i;
                editSlotInfo.subslot = j;
            }
            index++;
        }
    }
}

static void getAddressControl(HWND hDlg)
{
    if (editSlotInfo.romType == RAM_NORMAL       || 
        editSlotInfo.romType == RAM_1KB_MIRRORED || 
        editSlotInfo.romType == RAM_2KB_MIRRORED || 
        editSlotInfo.romType == ROM_NORMAL       || 
        editSlotInfo.romType == ROM_DRAM         ||
        editSlotInfo.romType == ROM_MSXMUSIC     ||
        editSlotInfo.romType == ROM_MSXMUSIC_WX  ||
        editSlotInfo.romType == ROM_DISKPATCH    || 
        editSlotInfo.romType == ROM_CASPATCH     ||
        editSlotInfo.romType == ROM_MICROSOL     ||
        editSlotInfo.romType == ROM_NATIONALFDC  ||
        editSlotInfo.romType == ROM_PHILIPSFDC   ||
        editSlotInfo.romType == ROM_SVI707FDC    ||
        editSlotInfo.romType == ROM_SVI738FDC    ||
        editSlotInfo.romType == ROM_BEERIDE      ||
        editSlotInfo.romType == ROM_FMPAC        ||
        editSlotInfo.romType == ROM_MICROSOL80   ||
        editSlotInfo.romType == ROM_BUNSETU) 
    {
        char selection[64];
        int idx = (int)SendMessage(GetDlgItem(hDlg, IDC_ROMADDR), CB_GETCURSEL, 0, 0);
        int rv = (int)SendMessage(GetDlgItem(hDlg, IDC_ROMADDR), CB_GETLBTEXT, idx, (LPARAM)selection);
        int value = 1;

        if (rv == CB_ERR) {
            return;
        }

        rv = sscanf(selection, "%X", &value);
        if (rv != 1 || value & 0x1fff) {
            return;
        }
        editSlotInfo.startPage = value / 0x2000;
    }
}

static void endEditControls(HWND hDlg)
{
    char fileName[512];
    GetWindowTextU(GetDlgItem(hDlg, IDC_ROMIMAGE), fileName, sizeof(fileName));
    strcpy(editSlotInfo.name, fileName);

    switch (editSlotInfo.romType) {
    case RAM_1KB_MIRRORED:
    case RAM_2KB_MIRRORED:
        strcpy(editSlotInfo.name, "");
        editSlotInfo.pageCount = editRamMirroredSize / 0x2000;
        break;
        
    case RAM_NORMAL:
        strcpy(editSlotInfo.name, "");
        editSlotInfo.pageCount = editRamNormalSize / 0x2000;
        break;
        
    case RAM_MAPPER:
        strcpy(editSlotInfo.name, "");
        editSlotInfo.pageCount = editRamMapperSize / 0x2000;
        editSlotInfo.startPage = 0;
        break;

    case ROM_SNATCHER:
    case ROM_SDSNATCHER:
    case ROM_SCCMIRRORED:
    case ROM_SCCEXTENDED:
    case ROM_SONYHBI55:
        strcpy(editSlotInfo.name, "");
        break;

    case ROM_EXTRAM:
        strcpy(editSlotInfo.name, "");
        editSlotInfo.pageCount = editExtRamSize / 0x2000;
        editSlotInfo.startPage = 0;
        break;

    case ROM_MEGARAM:
        strcpy(editSlotInfo.name, "");
        editSlotInfo.pageCount = editMegaRamSize / 0x2000;
        editSlotInfo.startPage = 0;
        break;

    case SRAM_MEGASCSI:
        editSlotInfo.pageCount = editMegaSCSISize / 0x2000;
        editSlotInfo.startPage = 2;
        break;

    case SRAM_ESERAM:
        editSlotInfo.pageCount = editEseRamSize / 0x2000;
        editSlotInfo.startPage = 2;
        break;

    case SRAM_WAVESCSI:
        editSlotInfo.pageCount = editWaveSCSISize / 0x2000;
        editSlotInfo.startPage = 2;
        break;

    case SRAM_ESESCC:
        editSlotInfo.pageCount = editEseSCCSize / 0x2000;
        editSlotInfo.startPage = 2;
        break;

    case ROM_GOUDASCSI:
        editSlotInfo.startPage = 2;
    case ROM_PAC:
    case ROM_FMPAC:
    case ROM_BEERIDE:
    case ROM_MICROSOL80:
        editSlotInfo.pageCount = 2;
        break;

    case ROM_NATIONALFDC:
    case ROM_PHILIPSFDC:
    case ROM_SVI707FDC:
    case ROM_SVI738FDC:
        editSlotInfo.pageCount = 4;
        break;

    case SRAM_S1985:
    case ROM_S1990:
    case SRAM_MATSUSHITA:
    case SRAM_MATSUSHITA_TURBO:
    case ROM_F4INVERTED:
    case ROM_F4DEVICE:
    case ROM_NMS8280DIGI:
    case ROM_MSXMIDI:
    case ROM_MSXMIDI_EXTERNAL:
    case ROM_MSXAUDIODEV:
    case ROM_TURBORPCM:
    case ROM_JOYREXPSG:
    case ROM_MAKOTO:
    case ROM_OPCODEPSG:
    case ROM_OPCODESLOT:
    case ROM_TURBORTIMER:
    case ROM_TURBORIO:
    case ROM_SVI328RSIDE:
    case ROM_SVI328FDC:
    case ROM_SVI328PRN:
    case ROM_SVI328RS232:
    case ROM_MSXPRN:
    case ROM_GIDE:
    case ROM_NMS1210:
        strcpy(editSlotInfo.name, "");
        editSlotInfo.slot      = 0;
        editSlotInfo.subslot   = 0;
        editSlotInfo.startPage = 0;
        editSlotInfo.pageCount = 0;
        break;

    case ROM_JISYO:
    case ROM_KANJI:
    case ROM_KANJI12:
    case ROM_MOONSOUND:
    case ROM_SVI328COL80:
    case ROM_SVI727COL80:
        editSlotInfo.slot      = 0;
        editSlotInfo.subslot   = 0;
        editSlotInfo.startPage = 0;
        editSlotInfo.pageCount = 0;
        break;

    case ROM_MSXDOS2:
    case ROM_ASCII8:
    case ROM_ASCII8SRAM:
    case ROM_ASCII16:
    case ROM_TC8566AF:
    case ROM_TC8566AF_TR:
    case ROM_ASCII16SRAM:
    case ROM_KONAMI4:
    case ROM_KONAMI5:
    case ROM_MANBOW2:
    case ROM_MANBOW2_V2:
    case ROM_HAMARAJANIGHT:
    case ROM_MEGAFLSHSCC:
    case ROM_MEGAFLSHSCCPLUS:
    case ROM_MEGAFLSHSCCPLUS_SD:
    case ROM_ASCII16X:
    case ROM_YAMANOOTO:
    case ROM_FLASHROMSCC:
    case ROM_OBSONET:
    case ROM_DUMAS:
    case ROM_SCC:
    case ROM_SCCPLUS:
    case ROM_MUPACK:
    case ROM_KOEI:
    case ROM_GAMEMASTER2:
    case ROM_RTYPE:
    case ROM_MAJUTSUSHI:
    case ROM_CROSSBLAIM:
    case ROM_HARRYFOX:
    case ROM_KOREAN80:
    case ROM_KOREAN90:
    case ROM_KOREAN126:
    case ROM_HOLYQURAN:
    case ROM_SONYHBIV1:
    case ROM_PLAYBALL:
    case ROM_DOOLY:
    case ROM_NETTOUYAKYUU:
    case ROM_YAMAHANET:
        editSlotInfo.startPage = 2;
        editSlotInfo.pageCount = 4;
        break;

    case ROM_HALNOTE:
    case ROM_NOWIND:
    case ROM_PANASONIC8:
    case ROM_PANASONICWX16:
    case ROM_NEO8:
    case ROM_NEO16:
        editSlotInfo.startPage = 0;
        editSlotInfo.pageCount = 6;
        break;

    case ROM_LODERUNNER:
    case ROM_BASIC:
        editSlotInfo.startPage = 4;
        editSlotInfo.pageCount = 2;
        break;

    case ROM_OPCODEBIOS:
        editSlotInfo.startPage = 0;
        editSlotInfo.pageCount = 1;
        break;

    case ROM_OPCODEMEGA:
    case ROM_OPCODESAVE:
        editSlotInfo.startPage = 4;
        editSlotInfo.pageCount = 4;
        break;

    case ROM_0x4000:
        editSlotInfo.startPage = 2;
        editSlotInfo.pageCount = 4;
        break;

    case ROM_0xC000:
        editSlotInfo.startPage = 6;
        editSlotInfo.pageCount = 2;
        break;

    case ROM_SF7000IPL:
    case ROM_YAMAHASFG01:
        editSlotInfo.startPage = 0;
        editSlotInfo.pageCount = 2;
        break;

    case ROM_FSA1FMMODEM:
        editSlotInfo.startPage = 2;
        editSlotInfo.pageCount = 2;
        break;

    case ROM_YAMAHASFG05:
        editSlotInfo.startPage = 0;
        editSlotInfo.pageCount = 4;
        break;

    case ROM_MSXAUDIO:
    case ROM_NATIONAL:
    case ROM_PLAIN:
    case ROM_MATRAINK:
    case ROM_FORTEII:
    case ROM_FMDAS:
    case ROM_FMPAK:
    case ROM_SUNRISEIDE:
    case ROM_PANASONIC16:
    case ROM_PANASONIC32:
    case ROM_GAMEREADER:
        editSlotInfo.startPage = 0;
        editSlotInfo.pageCount = 8;
        break;
    default:
        {
            int romSize;
            char* buf = romLoad(editSlotInfo.name, NULL, &romSize);
            if (buf != NULL) {
                free(buf);
            }
            else {
                romSize = 0x2000;
            }
            romSize /= 0x2000;
            editSlotInfo.pageCount = romSize > 8 ? 8 : romSize;
        }
    }
}

static void setEditControls(HWND hDlg)
{
    RomType romType = editSlotInfo.romType;
    char buffer[32];
    int romSize = 0;
    int romPages;
    char* buf;
    int i;

    while (CB_ERR != SendDlgItemMessage(hDlg, IDC_ROMSLOT, CB_DELETESTRING, 0, 0));
    while (CB_ERR != SendDlgItemMessage(hDlg, IDC_ROMADDR, CB_DELETESTRING, 0, 0));
    while (CB_ERR != SendDlgItemMessage(hDlg, IDC_ROMSIZE, CB_DELETESTRING, 0, 0));

    EnableWindow(GetDlgItem(hDlg, IDC_ROMSLOT), TRUE);
    EnableWindow(GetDlgItem(hDlg, IDC_ROMADDR), TRUE);
    EnableWindow(GetDlgItem(hDlg, IDC_ROMSIZE), TRUE);
    EnableWindow(GetDlgItem(hDlg, IDC_ROMIMAGE), TRUE);
    EnableWindow(GetDlgItem(hDlg, IDC_ROMBROWSE), TRUE);

    // Set rom size
    buf = romLoad(editSlotInfo.name, NULL, &romSize);
    if (buf != NULL) {
        free(buf);
    }
    romPages = romSize / 0x2000;

    if (romType != RAM_1KB_MIRRORED && romType != RAM_2KB_MIRRORED && 
        romType != RAM_NORMAL && romType != RAM_MAPPER && 
        romType != ROM_MEGARAM && romType != ROM_EXTRAM &&
        romType != SRAM_MATSUSHITA && romType != SRAM_S1985 && romType != ROM_S1990 && 
        romType != SRAM_MATSUSHITA_TURBO &&
        romType != ROM_F4INVERTED && romType != ROM_F4DEVICE && romType != ROM_NMS8280DIGI && 
        romType != ROM_TURBORTIMER && romType != ROM_TURBORIO && romType != ROM_GIDE && romType != ROM_NMS1210 && 
        romType != ROM_MSXAUDIODEV && romType != ROM_TURBORPCM && romType != ROM_SVI328FDC &&
        romType != ROM_MSXMIDI && romType != ROM_MSXMIDI_EXTERNAL &&
        romType != ROM_MSXPRN && romType != ROM_JOYREXPSG && romType != ROM_MAKOTO &&
        romType != ROM_OPCODEPSG && romType != ROM_OPCODESLOT && romType != ROM_OPCODEMEGA &&
        romType != SRAM_MEGASCSI && romType != SRAM_ESERAM && romType != SRAM_WAVESCSI && romType != SRAM_ESESCC &&
        romType != ROM_SVI328RSIDE &&
        romType != ROM_SVI727COL80 && romType != ROM_SVI328COL80 && romType != ROM_SVI328PRN && romType != ROM_SVI328RS232)
    {
        if (romSize == 0) {
            sprintf(buffer, langTextUnknown());
        }
        else if (romSize / 1024 < 1024) {
            sprintf(buffer, "%d kB", romSize / 1024);
        }
        else {
            sprintf(buffer, "%d MB", romSize / 1024 / 1024);
        }
        SetWindowTextU(GetDlgItem(hDlg, IDC_ROMSIZE), buffer);
        EnableWindow(GetDlgItem(hDlg, IDC_ROMSIZE), FALSE);
    }

    // Set ram slot
    if (romType == SRAM_MATSUSHITA || romType == SRAM_S1985 || 
        romType == SRAM_MATSUSHITA_TURBO ||
        romType == ROM_S1990 || romType == ROM_KANJI ||  romType == ROM_GIDE ||
        romType == ROM_TURBORTIMER || romType == ROM_TURBORIO || romType == ROM_NMS1210 ||
        romType == ROM_F4INVERTED || romType == ROM_F4DEVICE ||
        romType == ROM_NMS8280DIGI || 
        romType == ROM_MOONSOUND || romType == ROM_MSXMIDI || romType == ROM_MSXMIDI_EXTERNAL ||
        romType == ROM_MSXAUDIODEV || romType == ROM_TURBORPCM || romType == ROM_JOYREXPSG ||
        romType == ROM_MAKOTO ||
        romType == ROM_KANJI12 || romType == ROM_JISYO || 
        romType == ROM_OPCODEPSG || romType == ROM_OPCODESLOT ||
        romType == ROM_SVI328FDC || romType == ROM_SVI328COL80 || romType == ROM_SVI727COL80 ||
        romType == ROM_SVI328PRN || romType == ROM_MSXPRN || romType == ROM_SVI328RS232 || romType == ROM_SVI328RSIDE)
    {
        EnableWindow(GetDlgItem(hDlg, IDC_ROMSLOT), FALSE);
        SetWindowTextU(GetDlgItem(hDlg, IDC_ROMSLOT), "Unmapped");
    }
    else {
        int index = 0;
        for (i = 0; i < 4; i++) {
            if (machine->slot[i].subslotted) {
                int j;

                for (j = 0; j < 4; j++) {
                    char buffer[128];
                    sprintf(buffer, "%s %d-%d", langConfSlot(), i, j);
                    ComboAddStringU(GetDlgItem(hDlg, IDC_ROMSLOT), buffer);
                    if (editSlotInfo.slot == i && editSlotInfo.subslot == j) {
                        SendDlgItemMessage(hDlg, IDC_ROMSLOT, CB_SETCURSEL, index, 0);
                    }
                    index++;
                }
            }
            else {
                char buffer[128];
                sprintf(buffer, "%s %d", langConfSlot(), i);
                ComboAddStringU(GetDlgItem(hDlg, IDC_ROMSLOT), buffer);
                if (editSlotInfo.slot == i) {
                    SendDlgItemMessage(hDlg, IDC_ROMSLOT, CB_SETCURSEL, index, 0);
                }
                index++;
            }
        }
    }

    // Set address
    if (romType == RAM_NORMAL || romType == RAM_1KB_MIRRORED || romType == RAM_2KB_MIRRORED ||
        romType == ROM_NORMAL || romType == ROM_DISKPATCH || romType == ROM_CASPATCH ||
        romType == ROM_MICROSOL || romType == ROM_NATIONALFDC || romType == ROM_PHILIPSFDC || 
        romType == ROM_SVI707FDC || romType == ROM_SVI738FDC || romType == ROM_MSXMUSIC || romType == ROM_MSXMUSIC_WX ||
		romType == ROM_BEERIDE || romType == ROM_DRAM || romType == ROM_FMPAC || romType == ROM_PAC || 
		romType == ROM_BUNSETU || romType == ROM_MICROSOL80)
    {
        int size = romType == RAM_NORMAL ? editRamNormalSize / 0x2000 : 
                   romType == RAM_1KB_MIRRORED ? editRamMirroredSize / 0x2000 : 
                   romType == RAM_2KB_MIRRORED ? editRamMirroredSize / 0x2000 : 
                   (romType == ROM_NATIONALFDC || romType == ROM_PHILIPSFDC ||  romType == ROM_SVI707FDC || romType == ROM_SVI738FDC) ? 4 : 
                   romType == ROM_FMPAC || romType == ROM_PAC ? 2 : 
                   romPages > 8 ? 8 : romPages < 1 ? 1 : romPages;
        int end = 8 - size;
        int start = editSlotInfo.startPage < end ? editSlotInfo.startPage : end;

        for (i = 0; i <= end; i++) {
            char buffer[32];
            sprintf(buffer, "%.4X - %.4X", i * 0x2000, (i + size) * 0x2000 - 1);
            ComboAddStringU(GetDlgItem(hDlg, IDC_ROMADDR), buffer);
            if (i == start) {
                SendDlgItemMessage(hDlg, IDC_ROMADDR, CB_SETCURSEL, i, 0);
            }
        }
    }

    switch (romType) {
    case RAM_1KB_MIRRORED:
    case RAM_2KB_MIRRORED:
        {
            int index = 0;
            for (i = 8; i <= 64; i += 8) {
                sprintf(buffer, "%d kB", i);
                ComboAddStringU(GetDlgItem(hDlg, IDC_ROMSIZE), buffer);
                if (index == 0 || i == editRamMirroredSize / 1024) {
                    SendDlgItemMessage(hDlg, IDC_ROMSIZE, CB_SETCURSEL, index, 0);
                }
                index++;
            }

            SetWindowTextU(GetDlgItem(hDlg, IDC_ROMIMAGE), "");
            EnableWindow(GetDlgItem(hDlg, IDC_ROMIMAGE), FALSE);
        }
        break;

    case RAM_NORMAL:
        {
            static int RamSizes[] = { 8, 16, 24, 32, 48, 64 };
            int index = 0;
            for (i = 0; i < sizeof(RamSizes) / sizeof(RamSizes[0]); i++) {
                sprintf(buffer, "%d kB", RamSizes[i]);
                ComboAddStringU(GetDlgItem(hDlg, IDC_ROMSIZE), buffer);
                if (index == 0 || RamSizes[i] == editRamNormalSize / 1024) {
                    SendDlgItemMessage(hDlg, IDC_ROMSIZE, CB_SETCURSEL, index, 0);
                }
                index++;
            }

            SetWindowTextU(GetDlgItem(hDlg, IDC_ROMIMAGE), "");
            EnableWindow(GetDlgItem(hDlg, IDC_ROMIMAGE), FALSE);
        }
        break;

    case RAM_MAPPER:
        {
            int index = 0;

            for (i = 64; i <= 4096; i *= 2) {
                char buffer[32];

                if (i < 1000) {
                    sprintf(buffer, "%d kB", i);
                }
                else {
                    sprintf(buffer, "%d MB", i / 1024);
                }
                ComboAddStringU(GetDlgItem(hDlg, IDC_ROMSIZE), buffer);
                if (index == 0 || i == editRamMapperSize / 1024) {
                    SendDlgItemMessage(hDlg, IDC_ROMSIZE, CB_SETCURSEL, index, 0);
                }
                index++;
            }

            EnableWindow(GetDlgItem(hDlg, IDC_ROMADDR), FALSE);
            SetWindowTextU(GetDlgItem(hDlg, IDC_ROMADDR), "0x0000 - 0xFFFF");
            SetWindowTextU(GetDlgItem(hDlg, IDC_ROMIMAGE), "");
            EnableWindow(GetDlgItem(hDlg, IDC_ROMIMAGE), FALSE);
        }            
        break;

    case ROM_EXTRAM:
        {
            int index = 0;
            for (i = 512; i <= 4096; i *= 2) {
                int size = i;
                if (size < 1000) {
                    sprintf(buffer, "%d kB", size);
                }
                else {
                    sprintf(buffer, "%d MB", size / 1024);
                }
                ComboAddStringU(GetDlgItem(hDlg, IDC_ROMSIZE), buffer);
                if (index == 0 || size == editExtRamSize / 1024) {
                    SendDlgItemMessage(hDlg, IDC_ROMSIZE, CB_SETCURSEL, index, 0);
                }
                index++;
            }

            EnableWindow(GetDlgItem(hDlg, IDC_ROMADDR), FALSE);
            SetWindowTextU(GetDlgItem(hDlg, IDC_ROMADDR), "0x0000 - 0xFFFF");
            SetWindowTextU(GetDlgItem(hDlg, IDC_ROMIMAGE), "");
            EnableWindow(GetDlgItem(hDlg, IDC_ROMIMAGE), FALSE);
        }
        break;

    case ROM_MEGARAM:
        {
            int index = 0;
            for (i = 128; i <= 2048; i *= 2) {
                int size = i != 1024 ? i : 768;
                if (size < 1000) {
                    sprintf(buffer, "%d kB", size);
                }
                else {
                    sprintf(buffer, "%d MB", size / 1024);
                }
                ComboAddStringU(GetDlgItem(hDlg, IDC_ROMSIZE), buffer);
                if (index == 0 || size == editMegaRamSize / 1024) {
                    SendDlgItemMessage(hDlg, IDC_ROMSIZE, CB_SETCURSEL, index, 0);
                }
                index++;
            }

            EnableWindow(GetDlgItem(hDlg, IDC_ROMADDR), FALSE);
            SetWindowTextU(GetDlgItem(hDlg, IDC_ROMADDR), "0x0000 - 0xFFFF");
            SetWindowTextU(GetDlgItem(hDlg, IDC_ROMIMAGE), "");
            EnableWindow(GetDlgItem(hDlg, IDC_ROMIMAGE), FALSE);
        }            
        break;

    case SRAM_MEGASCSI:
    case SRAM_ESERAM:
    case SRAM_WAVESCSI:
    case SRAM_ESESCC:
        {
            int src_size;
            INT max;
            int index = 0;

            switch (romType) {
            case SRAM_MEGASCSI:
                src_size = editMegaSCSISize / 1024;
                max = 1024;
                break;
            case SRAM_ESERAM:
                src_size = editEseRamSize / 1024;
                max = 1024;
                break;
            case SRAM_WAVESCSI:
                src_size = editWaveSCSISize / 1024;
                max = 1024;
                break;
            case SRAM_ESESCC:
                src_size = editEseSCCSize / 1024;
                max = 512;
                break;
            }

            for (i = 128; i <= max; i *= 2) {
                int size = i;
                if (size < 1000) {
                    sprintf(buffer, "%d kB", size);
                }
                else {
                    sprintf(buffer, "%d MB", size / 1024);
                }
                ComboAddStringU(GetDlgItem(hDlg, IDC_ROMSIZE), buffer);
                if ((index == 0) || (size == src_size)) {
                    SendDlgItemMessage(hDlg, IDC_ROMSIZE, CB_SETCURSEL, index, 0);
                }
                index++;
            }
            EnableWindow(GetDlgItem(hDlg, IDC_ROMSIZE), editSlotInfo.name[0] ? FALSE : TRUE);
            SetWindowTextU(GetDlgItem(hDlg, IDC_ROMIMAGE), editSlotInfo.name);
            EnableWindow(GetDlgItem(hDlg, IDC_ROMADDR), FALSE);
            SetWindowTextU(GetDlgItem(hDlg, IDC_ROMADDR), "0x4000 - 0xBFFF");
        }
        break;

    case ROM_NORMAL:
    case ROM_DRAM:
    case ROM_DISKPATCH:
    case ROM_CASPATCH:
    case ROM_MICROSOL:
    case ROM_NATIONALFDC:
    case ROM_PHILIPSFDC:
    case ROM_SVI707FDC:
    case ROM_SVI738FDC:
    case ROM_BEERIDE:
    case ROM_FMPAC:
    case ROM_BUNSETU:
    case ROM_MSXMUSIC:
    case ROM_MSXMUSIC_WX:
    case ROM_MICROSOL80:
        SetWindowTextU(GetDlgItem(hDlg, IDC_ROMIMAGE), editSlotInfo.name);
        break;

    case ROM_SF7000IPL:
    case ROM_YAMAHASFG01:
        SetWindowTextU(GetDlgItem(hDlg, IDC_ROMIMAGE), editSlotInfo.name);
        SetWindowTextU(GetDlgItem(hDlg, IDC_ROMADDR), "0x0000 - 0x3FFF");
        EnableWindow(GetDlgItem(hDlg, IDC_ROMADDR), FALSE);
        break;

    case ROM_FSA1FMMODEM:
        SetWindowTextU(GetDlgItem(hDlg, IDC_ROMIMAGE), editSlotInfo.name);
        SetWindowTextU(GetDlgItem(hDlg, IDC_ROMADDR), "0x4000 - 0x7FFF");
        EnableWindow(GetDlgItem(hDlg, IDC_ROMADDR), FALSE);
        break;

    case ROM_YAMAHASFG05:
        SetWindowTextU(GetDlgItem(hDlg, IDC_ROMIMAGE), editSlotInfo.name);
        SetWindowTextU(GetDlgItem(hDlg, IDC_ROMADDR), "0x0000 - 0x7FFF");
        EnableWindow(GetDlgItem(hDlg, IDC_ROMADDR), FALSE);
        break;

    case ROM_SUNRISEIDE:
    case ROM_PANASONIC16:
    case ROM_PANASONIC32:
    case ROM_NATIONAL:
    case ROM_PLAIN:
    case ROM_MATRAINK:
    case ROM_FMPAK:
    case ROM_MSXAUDIO:
    case ROM_FMDAS:
    case ROM_FORTEII:
        SetWindowTextU(GetDlgItem(hDlg, IDC_ROMIMAGE), editSlotInfo.name);
        SetWindowTextU(GetDlgItem(hDlg, IDC_ROMADDR), "0x0000 - 0xFFFF");
        EnableWindow(GetDlgItem(hDlg, IDC_ROMADDR), FALSE);
        break;

    case ROM_LODERUNNER:
    case ROM_BASIC:
        SetWindowTextU(GetDlgItem(hDlg, IDC_ROMIMAGE), editSlotInfo.name);
        SetWindowTextU(GetDlgItem(hDlg, IDC_ROMADDR), "0x8000 - 0xBFFF");
        EnableWindow(GetDlgItem(hDlg, IDC_ROMADDR), FALSE);
        break;

    case ROM_OPCODEBIOS:
        SetWindowTextU(GetDlgItem(hDlg, IDC_ROMIMAGE), editSlotInfo.name);
        SetWindowTextU(GetDlgItem(hDlg, IDC_ROMADDR), "0x0000 - 0x1FFF");
        EnableWindow(GetDlgItem(hDlg, IDC_ROMADDR), FALSE);
        break;

    case ROM_OPCODEMEGA:
    case ROM_OPCODESAVE:
        SetWindowTextU(GetDlgItem(hDlg, IDC_ROMIMAGE), editSlotInfo.name);
        SetWindowTextU(GetDlgItem(hDlg, IDC_ROMADDR), "0x8000 - 0xFFFF");
        EnableWindow(GetDlgItem(hDlg, IDC_ROMADDR), FALSE);
        break;

    case ROM_0x4000:
        SetWindowTextU(GetDlgItem(hDlg, IDC_ROMIMAGE), editSlotInfo.name);
        if (romPages > 6) romPages = 6;
        {
            char buffer[32];
            sprintf(buffer, "%.4X - %.4X", 0x4000, 0x4000 + romPages * 0x2000 - 1);
            SetWindowTextU(GetDlgItem(hDlg, IDC_ROMADDR), buffer);
        }
        EnableWindow(GetDlgItem(hDlg, IDC_ROMADDR), FALSE);
        break;

    case ROM_0xC000:
        SetWindowTextU(GetDlgItem(hDlg, IDC_ROMIMAGE), editSlotInfo.name);
        SetWindowTextU(GetDlgItem(hDlg, IDC_ROMADDR), "0xC000 - 0xFFFF");
        EnableWindow(GetDlgItem(hDlg, IDC_ROMADDR), FALSE);
        break;

    case ROM_MSXDOS2:
    case ROM_ASCII8:
    case ROM_ASCII8SRAM:
    case ROM_ASCII16:
    case ROM_TC8566AF:
    case ROM_TC8566AF_TR:
    case ROM_ASCII16SRAM:
    case ROM_KONAMI4:
    case ROM_KONAMI5:
    case ROM_MANBOW2:
    case ROM_MANBOW2_V2:
    case ROM_HAMARAJANIGHT:
    case ROM_MEGAFLSHSCC:
    case ROM_MEGAFLSHSCCPLUS:
    case ROM_MEGAFLSHSCCPLUS_SD:
    case ROM_ASCII16X:
    case ROM_YAMANOOTO:
    case ROM_FLASHROMSCC:
    case ROM_MUPACK:
    case ROM_OBSONET:
    case ROM_DUMAS:
    case ROM_SCC:
    case ROM_SCCPLUS:
    case ROM_KOEI:
    case ROM_GAMEMASTER2:
    case ROM_RTYPE:
    case ROM_CROSSBLAIM:
    case ROM_HARRYFOX:
    case ROM_MAJUTSUSHI:
    case ROM_KOREAN80:
    case ROM_KOREAN90:
    case ROM_KOREAN126:
    case ROM_HOLYQURAN:
    case ROM_SONYHBIV1:
    case ROM_PLAYBALL:
    case ROM_DOOLY:
    case ROM_NETTOUYAKYUU:
    case ROM_YAMAHANET:
    case ROM_ARC:
        SetWindowTextU(GetDlgItem(hDlg, IDC_ROMIMAGE), editSlotInfo.name);
        SetWindowTextU(GetDlgItem(hDlg, IDC_ROMADDR), "0x4000 - 0xBFFF");
        EnableWindow(GetDlgItem(hDlg, IDC_ROMADDR), FALSE);
        break;

    case ROM_HALNOTE:
    case ROM_NOWIND:
    case ROM_PANASONIC8:
    case ROM_PANASONICWX16:
    case ROM_NEO8:
    case ROM_NEO16:
        SetWindowTextU(GetDlgItem(hDlg, IDC_ROMIMAGE), editSlotInfo.name);
        SetWindowTextU(GetDlgItem(hDlg, IDC_ROMADDR), "0x0000 - 0xBFFF");
        EnableWindow(GetDlgItem(hDlg, IDC_ROMADDR), FALSE);
        break;

    case ROM_GAMEREADER:
        SetWindowTextU(GetDlgItem(hDlg, IDC_ROMIMAGE), editSlotInfo.name);
        SetWindowTextU(GetDlgItem(hDlg, IDC_ROMADDR), "0x0000 - 0xFFFF");
        EnableWindow(GetDlgItem(hDlg, IDC_ROMADDR), FALSE);
        break;
        
    case ROM_PAC:
        SetWindowTextU(GetDlgItem(hDlg, IDC_ROMADDR), "0x4000 - 0x7FFF");
        EnableWindow(GetDlgItem(hDlg, IDC_ROMADDR), FALSE);
        SetWindowTextU(GetDlgItem(hDlg, IDC_ROMIMAGE), "");
        EnableWindow(GetDlgItem(hDlg, IDC_ROMIMAGE), FALSE);
        break;

    case ROM_GOUDASCSI:
        SetWindowTextU(GetDlgItem(hDlg, IDC_ROMIMAGE), editSlotInfo.name);
        SetWindowTextU(GetDlgItem(hDlg, IDC_ROMADDR), "0x4000 - 0x7FFF");
        EnableWindow(GetDlgItem(hDlg, IDC_ROMADDR), FALSE);
        break;

    case ROM_SNATCHER:
    case ROM_SDSNATCHER:
    case ROM_SCCMIRRORED:
    case ROM_SCCEXTENDED:
    case ROM_SONYHBI55:
        SetWindowTextU(GetDlgItem(hDlg, IDC_ROMADDR), "0x4000 - 0xBFFF");
        EnableWindow(GetDlgItem(hDlg, IDC_ROMADDR), FALSE);
        SetWindowTextU(GetDlgItem(hDlg, IDC_ROMIMAGE), "");
        EnableWindow(GetDlgItem(hDlg, IDC_ROMIMAGE), FALSE);
        break;

    case ROM_JISYO:
    case ROM_KANJI:
    case ROM_KANJI12:
    case ROM_MOONSOUND:
    case ROM_SVI328COL80:
    case ROM_SVI727COL80:
        SetWindowTextU(GetDlgItem(hDlg, IDC_ROMIMAGE), editSlotInfo.name);
        SetWindowTextU(GetDlgItem(hDlg, IDC_ROMADDR), "n/a");
        EnableWindow(GetDlgItem(hDlg, IDC_ROMADDR), FALSE);
        break;

    case SRAM_S1985:
    case ROM_S1990:
    case SRAM_MATSUSHITA:
    case SRAM_MATSUSHITA_TURBO:
    case ROM_F4INVERTED:
    case ROM_F4DEVICE:
    case ROM_NMS8280DIGI:
    case ROM_MSXMIDI:
    case ROM_MSXMIDI_EXTERNAL:
    case ROM_TURBORTIMER:
    case ROM_TURBORIO:
    case ROM_MSXAUDIODEV:
    case ROM_TURBORPCM:
    case ROM_JOYREXPSG:
    case ROM_MAKOTO:
    case ROM_OPCODEPSG:
    case ROM_OPCODESLOT:
    case ROM_SVI328FDC:
    case ROM_SVI328PRN:
    case ROM_SVI328RS232:
    case ROM_SVI328RSIDE:
    case ROM_MSXPRN:
    case ROM_GIDE:
    case ROM_NMS1210:
        SetWindowTextU(GetDlgItem(hDlg, IDC_ROMIMAGE), "");
        EnableWindow(GetDlgItem(hDlg, IDC_ROMIMAGE), FALSE);
        EnableWindow(GetDlgItem(hDlg, IDC_ROMBROWSE), FALSE);
        SetWindowTextU(GetDlgItem(hDlg, IDC_ROMADDR), "n/a");
        EnableWindow(GetDlgItem(hDlg, IDC_ROMADDR), FALSE);
        SetWindowTextU(GetDlgItem(hDlg, IDC_ROMSIZE), "");
        EnableWindow(GetDlgItem(hDlg, IDC_ROMSIZE), FALSE);
        break;
    }
}

static RomType romTypeList[] = {
    RAM_NORMAL,
    RAM_1KB_MIRRORED,
    RAM_2KB_MIRRORED,
    RAM_MAPPER,
    ROM_EXTRAM,
    ROM_MEGARAM,
    ROM_NORMAL,
    
    ROM_CASPATCH,
    ROM_DISKPATCH,
    ROM_TC8566AF,
    ROM_TC8566AF_TR,
    ROM_MICROSOL,
    ROM_NATIONALFDC,
    ROM_PHILIPSFDC,
    ROM_SVI707FDC,
    ROM_SVI738FDC,
    ROM_MSXDOS2, /* related */
    ROM_BEERIDE,
    ROM_GIDE,
    ROM_SUNRISEIDE,
    ROM_GOUDASCSI,
    SRAM_MEGASCSI,
    SRAM_WAVESCSI,

    ROM_NMS1210, /* related ? */
    
    ROM_NMS8280DIGI,
    SRAM_S1985,
    ROM_S1990,
    ROM_F4DEVICE,
    ROM_F4INVERTED,
    ROM_TURBORTIMER,
    ROM_TURBORIO,
    ROM_MSXPRN,
    
    ROM_PAC, /* related */
    ROM_FMPAC,
    ROM_FMPAK,
    ROM_MSXMIDI,
    ROM_MSXMIDI_EXTERNAL,
    ROM_MUPACK,
    ROM_MSXMUSIC,
    ROM_MSXMUSIC_WX,
    ROM_MSXAUDIO,
    ROM_MSXAUDIODEV,
    ROM_MOONSOUND,
    ROM_TURBORPCM,
    ROM_YAMAHASFG01,
    ROM_YAMAHASFG05,
    ROM_JOYREXPSG,
    ROM_MAKOTO,
    ROM_OPCODEPSG,
    
    ROM_NOWIND,
    ROM_OBSONET,
    ROM_YAMAHANET,
    
    SRAM_MATSUSHITA,
    SRAM_MATSUSHITA_TURBO,
    ROM_DRAM,
    ROM_PANASONIC8,
    ROM_PANASONICWX16,
    ROM_PANASONIC16,
    ROM_PANASONIC32,
    ROM_FSA1FMMODEM,
    
    ROM_BUNSETU,
    ROM_JISYO,
    ROM_KANJI,
    ROM_KANJI12,
    ROM_NATIONAL,
    ROM_SONYHBI55,
    ROM_SONYHBIV1,
    ROM_SVI727COL80,
    ROM_MICROSOL80,
    ROM_FMDAS,
    
    ROM_FORTEII,
    
    /* normally used with games */
    ROM_PLAIN, /* mirror */
    ROM_0x4000,
    ROM_BASIC, /* 8000 */
    ROM_0xC000,
    ROM_ASCII8,
    ROM_ASCII8SRAM,
    ROM_ASCII16,
    ROM_ASCII16SRAM,
    ROM_KOEI,
    ROM_GAMEMASTER2,
    ROM_KONAMI4NF,
    ROM_KONAMKBDMAS,
    ROM_MAJUTSUSHI,
    ROM_KONAMISYNTH,
    ROM_KONWORDPRO,
    ROM_KONAMI4,
    ROM_KONAMI5, /* SCC */
    ROM_SCC,
    ROM_SCCMIRRORED,
    ROM_SCCEXTENDED,
    ROM_SCCPLUS, /* SCC-I */
    ROM_SNATCHER, /* SCC-I */
    ROM_SDSNATCHER, /* SCC-I */
    ROM_MANBOW2, /* contains SCC */
    ROM_MANBOW2_V2, /* contains SCC */
    ROM_HAMARAJANIGHT, /* contains SCC */
    ROM_MEGAFLSHSCC, /* contains SCC */
    ROM_MEGAFLSHSCCPLUS, /* contains SCC */
    ROM_MEGAFLSHSCCPLUS_SD, /* contains SCC + SD */
    ROM_ASCII16X,
    ROM_NEO8,
    ROM_NEO16,
    ROM_YAMANOOTO, /* contains SCC */
    ROM_FLASHROMSCC, /* contains SCC */
    SRAM_ESESCC, /* contains SCC */
    SRAM_ESERAM,
    ROM_CROSSBLAIM,
    ROM_HALNOTE,
    ROM_HARRYFOX,
    ROM_HOLYQURAN,
    ROM_NETTOUYAKYUU, /* jaleco */
    ROM_LODERUNNER,
    ROM_MATRAINK,
    ROM_RTYPE,
    ROM_PLAYBALL,
    ROM_DOOLY,
    ROM_ASCII16NF, /* super pierrot */
    ROM_KOREAN80,
    ROM_KOREAN90,
    ROM_KOREAN126,
    ROM_ARC,
    
    /* no msx */
    ROM_SVI328RSIDE,
    ROM_SVI328FDC,
    ROM_SVI328PRN,
    ROM_SVI328RS232,
    ROM_SVI328COL80,
    ROM_SF7000IPL,
    ROM_OPCODEBIOS,
    ROM_OPCODEMEGA,
    ROM_OPCODESAVE,
    ROM_OPCODESLOT,
    
    ROM_UNKNOWN,
};

/* Also the item index in IDC_ROMTYPE, which is filled from this list in order.
** -1 for a type the list does not offer. */
static int romTypeListIndex(RomType romType)
{
    int i;

    for (i = 0; romTypeList[i] != ROM_UNKNOWN; i++) {
        if (romTypeList[i] == romType) {
            return i;
        }
    }
    return -1;
}

static void setEditProps(HWND hDlg, char* fileName)
{
    int size;
    int idx;
    char* buf = romLoad(fileName, NULL, &size);

    if ((buf != NULL) &&
       ((editSlotInfo.romType == SRAM_MEGASCSI) ||
        (editSlotInfo.romType == SRAM_ESERAM)   ||
        (editSlotInfo.romType == SRAM_WAVESCSI) ||
        (editSlotInfo.romType == SRAM_ESESCC))) {
        if (((size == 0x100000) && (editSlotInfo.romType != SRAM_ESESCC)) ||
              size == 0x80000 || size == 0x40000 || size == 0x20000) {
            switch (editSlotInfo.romType) {
            case SRAM_MEGASCSI:
                editMegaSCSISize = size;
                break;
            case SRAM_ESERAM:
                editEseRamSize   = size;
                break;
            case SRAM_WAVESCSI:
                editWaveSCSISize = size;
                break;
            case SRAM_ESESCC:
                editEseSCCSize   = size;
                break;
            }
            free(buf);
            return;
        }
    }

    editSlotInfo.romType = ROM_NORMAL;

    if (buf != NULL) {
        MediaType* mediaType = mediaDbLookupRom(buf, size);
        /* A detected type the list cannot show would leave the box naming
        ** something else, so the slot keeps the default instead. */
        if (mediaType != NULL && romTypeListIndex(mediaDbGetRomType(mediaType)) >= 0) {
            editSlotInfo.romType = mediaDbGetRomType(mediaType);
        }

        free(buf);
    }

    idx = romTypeListIndex(editSlotInfo.romType);
    SendMessage(GetDlgItem(hDlg, IDC_ROMTYPE), CB_SETCURSEL, idx, 0);
}


static UInt32 cpuFreq[] = {
    21477270 / 1,
    21477270 / 2,
    21477270 / 3,
    21477270 / 4,
    21477270 / 6,
    21477270 / 9,
    21477270 / 15,
    21477270 / 25,
    21477270 / 50,
    21477270 / 100
};

static int getCpuFreqList(HWND hDlg) {
    UInt32 selZ80  = cpuFreq[SendMessage(GetDlgItem(hDlg, IDC_CPUZ80FREQ),  CB_GETCURSEL, 0, 0)];
    UInt32 selR800 = cpuFreq[SendMessage(GetDlgItem(hDlg, IDC_CPUR800FREQ), CB_GETCURSEL, 0, 0)];
    int change = selZ80 != machine->cpu.freqZ80 || selR800 != machine->cpu.freqR800;

    machine->cpu.freqZ80  = selZ80;
    machine->cpu.freqR800 = selR800;

    return change;

}

static void updateCpuFreqList(HWND hDlg) {
    int i;
    UInt32 selZ80  = 3579545;
    UInt32 selR800 = 7159090;
    
    while (CB_ERR != SendDlgItemMessage(hDlg, IDC_CPUZ80FREQ, CB_DELETESTRING, 0, 0));
    while (CB_ERR != SendDlgItemMessage(hDlg, IDC_CPUR800FREQ, CB_DELETESTRING, 0, 0));

    for (i = 0; i < sizeof(cpuFreq) / sizeof(cpuFreq[0]); i++) {
       char buffer[128];
        sprintf(buffer, "%d.%.3d MHz", cpuFreq[i] / 1000000, (cpuFreq[i] / 1000) % 1000);
        ComboAddStringU(GetDlgItem(hDlg, IDC_CPUZ80FREQ), buffer);
        if (machine->cpu.freqZ80 <= cpuFreq[i]) {
            SendDlgItemMessage(hDlg, IDC_CPUZ80FREQ, CB_SETCURSEL, i, 0);
            selZ80 = cpuFreq[i];
        }
        ComboAddStringU(GetDlgItem(hDlg, IDC_CPUR800FREQ), buffer);
        if (machine->cpu.freqR800 <= cpuFreq[i]) {
            SendDlgItemMessage(hDlg, IDC_CPUR800FREQ, CB_SETCURSEL, i, 0);
            selR800 = cpuFreq[i];
        }
    }
    machine->cpu.freqZ80  = selZ80;
    machine->cpu.freqR800 = selR800;

    EnableWindow(GetDlgItem(hDlg, IDC_CPUR800FREQ), machine->cpu.hasR800);
}

static void updateFdcCountList(HWND hDlg) {
    while (CB_ERR != SendDlgItemMessage(hDlg, IDC_FDCNUMDRIVES, CB_DELETESTRING, 0, 0));

    if (machine->fdc.enabled) {
        ComboAddStringU(GetDlgItem(hDlg, IDC_FDCNUMDRIVES), "1");
        ComboAddStringU(GetDlgItem(hDlg, IDC_FDCNUMDRIVES), "2");
        if (machine->fdc.count == 1) {
            SendDlgItemMessage(hDlg, IDC_FDCNUMDRIVES, CB_SETCURSEL, 0, 0);
        }
        else {
            machine->fdc.count = 2;
            SendDlgItemMessage(hDlg, IDC_FDCNUMDRIVES, CB_SETCURSEL, 1, 0);
        }
    }
    else {
        ComboAddStringU(GetDlgItem(hDlg, IDC_FDCNUMDRIVES), "0");
        SendDlgItemMessage(hDlg, IDC_FDCNUMDRIVES, CB_SETCURSEL, 0, 0);
    }

    EnableWindow(GetDlgItem(hDlg, IDC_FDCNUMDRIVES), machine->fdc.enabled);
}

static int getFdcCountList(HWND hDlg) {
    int change = 0;
    if (machine->fdc.enabled) {
        int index = 1 + (int)SendMessage(GetDlgItem(hDlg, IDC_FDCNUMDRIVES),  CB_GETCURSEL, 0, 0);
        change = index != machine->fdc.count;
        if (index == 1) {
            machine->fdc.count = 1;
        }
        else {
            machine->fdc.count = 2;
        }
    }
    return change;
}



static void updateVramList(HWND hDlg) {
    int vram    = 16;
    int maxVram = 16;
    int selVram = machine->video.vramSize;
    int i;
        
    while (CB_ERR != SendDlgItemMessage(hDlg, IDC_CONF_VRAM, CB_DELETESTRING, 0, 0));

    if (machine->video.vdpVersion == VDP_V9938) {
        vram    = 16;
        maxVram = 128;
    }

    if (machine->video.vdpVersion == VDP_V9958) {
        vram    = 128;
        maxVram = 256;
    }

    /* Kept apart from the V9958, whose 192kB comes from the rewrite below. */
    if (machine->video.vdpVersion == VDP_V9968) {
        vram    = 256;
        maxVram = 256;
    }

    for (i = 0; vram <= maxVram; i++) {
        char buffer[128];
        if (vram == 256 && machine->video.vdpVersion != VDP_V9968) vram = 192;
        if (vram == 32) vram = 64;
        sprintf(buffer, "%d kB", vram);
        ComboAddStringU(GetDlgItem(hDlg, IDC_CONF_VRAM), buffer);
        if (machine->video.vramSize >= 1024 * vram) {
            SendDlgItemMessage(hDlg, IDC_CONF_VRAM, CB_SETCURSEL, i, 0);
            selVram = 1024 * vram;
        }
        vram *= 2;
    }
   
    machine->video.vramSize = selVram;
}

static int getVramList(HWND hDlg) {
    int vramSize = machine->video.vramSize;
    char vramSel[64];
    int idx = (int)SendMessage(GetDlgItem(hDlg, IDC_CONF_VRAM), CB_GETCURSEL, 0, 0);
    int rv = (int)SendMessage(GetDlgItem(hDlg, IDC_CONF_VRAM), CB_GETLBTEXT, idx, (LPARAM)vramSel);

    if (0 == strcmp(vramSel, "16 kB")) {
        machine->video.vramSize = 16 * 1024;
    }
    if (0 == strcmp(vramSel, "64 kB")) {
        machine->video.vramSize = 64 * 1024;
    }
    if (0 == strcmp(vramSel, "128 kB")) {
        machine->video.vramSize = 128 * 1024;
    }
    if (0 == strcmp(vramSel, "192 kB")) {
        machine->video.vramSize = 192 * 1024;
    }
    if (0 == strcmp(vramSel, "256 kB")) {
        machine->video.vramSize = 256 * 1024;
    }

    return vramSize != machine->video.vramSize;
}


#pragma GCC diagnostic pop

/* ==== End of the Windows code =========================================== */

/* ---- What the Windows dialogs did around that code -------------------------- */

static const char* videoChips[] = {
    "TMS9929A   (PAL)", "TMS99x8A   (NTSC)", "TMS9918A   (NTSC)", "V9938", "V9958", "V9968"
};
static const VdpVersion videoChipVersions[] = {
    VDP_TMS9929A, VDP_TMS99x8A, VDP_TMS9918A, VDP_V9938, VDP_V9958, VDP_V9968
};

/* Each page's WM_UPDATEMAHCINE. */
static void refreshPages(void)
{
    int i;

    setCartSlotDropdown(0, 0, IDC_CONF_SLOTCART1);
    setCartSlotDropdown(0, 1, IDC_CONF_SLOTCART2);
    setBoardDropdown(0);
    for (i = 0; i < 4; i++) {
        setBtCheck(0, ME_EXPANDED0 + i, machine->slot[i].subslotted, 1);
    }

    for (i = 0; i < 6; i++) {
        if (machine->video.vdpVersion == videoChipVersions[i]) SendDlgItemMessage(0, IDC_CONF_VIDEOCHIP, CB_SETCURSEL, i, 0);
    }
    updateVramList(0);
    setBtCheck(0, IDC_AUDIOPSGSTEREO, machine->audio.psgstereo, 1);

    updateCpuFreqList(0);
    updateFdcCountList(0);
    setBtCheck(0, IDC_CMOSENABLE, machine->cmos.enable, 1);
    setBtCheck(0, IDC_CMOSBATTERY, machine->cmos.batteryBacked, 1);
    EnableWindow(GetDlgItem(0, IDC_CMOSBATTERY), machine->cmos.enable);
}

static void updateMachine(void)
{
    machineUpdate(machine);
    refreshPages();
    machineModified = 0 != memcmp(machine, machineRef, sizeof(Machine));
}

/* machineCreate finds each "Machines/..." ROM wherever the system ROMs are
** (the openMSX tree, say) and keeps that path; saving it would tie the
** machine to this computer. What was not changed is written as it was. */
#define RAW_MAX 32
static struct { char expanded[512]; char raw[512]; } rawNames[RAW_MAX];
static int rawCount;

static void rememberRawNames(const char* name)
{
    char path[1024];
    FILE* f = NULL;
    char line[1200];
    int i, inSlots = 0;

    rawCount = 0;
    for (i = -1; i < sysRomMachineDirCount() && f == NULL; i++) {
        snprintf(path, sizeof(path), "%s/%s/config.ini", i < 0 ? machineGetDirectory() : sysRomMachineDir(i), name);
        f = fopen(path, "r");
    }
    if (f == NULL) return;
    while (fgets(line, sizeof(line), f) != NULL && rawCount < RAW_MAX) {
        char* q1;
        char* q2;
        if (line[0] == '[') {
            inSlots = 0 == strncmp(line, "[Slots]", 7);
            continue;
        }
        if (!inSlots || (q1 = strchr(line, '"')) == NULL || (q2 = strchr(q1 + 1, '"')) == NULL || q2 == q1 + 1) continue;
        *q2 = 0;
        if (strncasecmp(q1 + 1, "Machines", 8) != 0) continue;
        snprintf(rawNames[rawCount].raw, sizeof(rawNames[0].raw), "%s", q1 + 1);
        snprintf(rawNames[rawCount].expanded, sizeof(rawNames[0].expanded), "%s", q1 + 1);
        machineExpandPath(rawNames[rawCount].expanded, sizeof(rawNames[0].expanded));
        rawCount++;
    }
    fclose(f);
}

/* machineSave with the names as they were read. */
static void saveWithRawNames(void)
{
    static char kept[32][512];
    int i, j;
    for (i = 0; i < machine->slotInfoCount && i < 32; i++) {
        strcpy(kept[i], machine->slotInfo[i].name);
        for (j = 0; j < rawCount; j++) {
            if (0 == strcmp(machine->slotInfo[i].name, rawNames[j].expanded)) {
                snprintf(machine->slotInfo[i].name, sizeof(machine->slotInfo[i].name), "%s", rawNames[j].raw);
                break;
            }
        }
    }
    machineSave(machine);
    for (i = 0; i < machine->slotInfoCount && i < 32; i++) strcpy(machine->slotInfo[i].name, kept[i]);
}

static void loadMachine(const char* name)
{
    rememberRawNames(name);
    Machine* m = machineCreate(name);
    if (machine != NULL) machineDestroy(machine);
    machine = m != NULL ? m : (Machine*)calloc(1, sizeof(Machine));
    snprintf(machineName, sizeof(machineName), "%s", name);
    machineUpdate(machine);
    if (machineRef == NULL) machineRef = (Machine*)calloc(1, sizeof(Machine));
    memcpy(machineRef, machine, sizeof(Machine));
    updateMachine();
}

const MeCtrl* meCtrl(MeId id)
{
    return &ctrls[id < ME_COUNT ? id : ME_NONE];
}

void meOpen(const char* name)
{
    int i;
    for (i = 0; i <= ME_COUNT; i++) {
        memset(&ctrls[i], 0, sizeof(MeCtrl));
        ctrls[i].enabled = 1;
        ctrls[i].sel = -1;
    }
    for (i = 0; i < 6; i++) ComboAddStringU(IDC_CONF_VIDEOCHIP, videoChips[i]);
    machineModified = 0;
    loadMachine(name);
}

void meClose(void)
{
    if (machine != NULL) machineDestroy(machine);
    machine = NULL;
    machineModified = 0;
}

const char* meMachineName(void)
{
    return machineName;
}

int meModified(void)
{
    return machineModified;
}

void meSet(MeId id, int value)
{
    int change = 1;

    if (machine == NULL || id >= ME_COUNT) return;
    if ((id >= ME_EXPANDED0 && id <= ME_EXPANDED3) || id == ME_PSGSTEREO || id == ME_CMOSENABLE || id == ME_CMOSBATTERY) {
        SendMessage(id, BM_SETCHECK, value ? BST_CHECKED : BST_UNCHECKED, 0);
    }
    else {
        SendMessage(id, CB_SETCURSEL, value, 0);
    }

    switch (id) {
    /* slotProc */
    case ME_EXPANDED0: case ME_EXPANDED1: case ME_EXPANDED2: case ME_EXPANDED3:
        machine->slot[id - ME_EXPANDED0].subslotted = value ? 1 : 0;
        break;
    case ME_CART1:  change = getCartSlotDropDown(0, 0, IDC_CONF_SLOTCART1); break;
    case ME_CART2:  change = getCartSlotDropDown(0, 1, IDC_CONF_SLOTCART2); break;
    case ME_BOARD:  change = getBoardDropDown(0); break;

    /* chipsProc */
    case ME_VIDEOCHIP:
        {
            VdpVersion vdpVersion = machine->video.vdpVersion;
            if (value >= 0 && value < 6) machine->video.vdpVersion = videoChipVersions[value];
            change = vdpVersion != machine->video.vdpVersion;
            if (change) {
                machine->video.vramSize = 0x20000;
                updateVramList(0);
            }
        }
        break;
    case ME_VRAM:       change = getVramList(0); break;
    case ME_PSGSTEREO:  machine->audio.psgstereo = getBtCheck(0, IDC_AUDIOPSGSTEREO); break;

    /* extrasProc: the CMOS boxes did not mark the machine changed there,
    ** which left Save disabled; here they do. */
    case ME_Z80FREQ:
    case ME_R800FREQ:   change = getCpuFreqList(0); break;
    case ME_FDCDRIVES:  change = getFdcCountList(0); break;
    case ME_CMOSENABLE:
        machine->cmos.enable = getBtCheck(0, IDC_CMOSENABLE);
        EnableWindow(GetDlgItem(0, IDC_CMOSBATTERY), machine->cmos.enable);
        break;
    case ME_CMOSBATTERY: machine->cmos.batteryBacked = getBtCheck(0, IDC_CMOSBATTERY); break;

    /* slotEditProc */
    case ME_ROMTYPE:
        if (value >= 0) editSlotInfo.romType = romTypeList[value];
        setEditControls(0);
        return;
    case ME_ROMSIZE:  getSizeControl(0);    setEditControls(0); return;
    case ME_ROMSLOT:  getSlotControl(0);    setEditControls(0); return;
    case ME_ROMADDR:  getAddressControl(0); setEditControls(0); return;
    default:
        return;
    }
    if (change) updateMachine();
}

int meMachines(const char*** names)
{
    static ArrayList* list;
    static const char** vec;
    ArrayListIterator* it;
    int n = 0;

    if (list != NULL) arrayListDestroy(list);
    free(vec);
    list = arrayListCreate();
    machineFillAvailable(list, 0);
    vec = (const char**)calloc(arrayListGetSize(list) + 1, sizeof(char*));
    it = arrayListCreateIterator(list);
    while (arrayListCanIterate(it)) vec[n++] = (const char*)arrayListIterate(it);
    arrayListDestroyIterator(it);
    *names = vec;
    return n;
}

void meSelectMachine(const char* name)
{
    if (name != NULL && strcmp(name, machineName) != 0) {
        machineModified = 0;
        loadMachine(name);
    }
}

int meMachineExists(const char* name)
{
    const char** names;
    int n = meMachines(&names);
    int i;
    for (i = 0; i < n; i++) if (0 == strcasecmp(names[i], name)) return 1;
    return 0;
}

void meSave(void)
{
    machineUpdate(machine);
    memcpy(machineRef, machine, sizeof(Machine));
    saveWithRawNames();
    updateMachine();
}

void meSaveAs(const char* name)
{
    if (name == NULL || name[0] == 0 || strlen(name) >= sizeof(machineName)) return;
    snprintf(machineName, sizeof(machineName), "%s", name);
    snprintf(machine->name, sizeof(machine->name), "%s", name);
    saveWithRawNames();
    machineUpdate(machine);
    memcpy(machineRef, machine, sizeof(Machine));
    updateMachine();
}

void meRun(void)
{
    Properties* p = platformGetProperties();
    if (p == NULL) return;
    snprintf(p->emulation.machineName, sizeof(p->emulation.machineName), "%s", machineName);
    actionEmuResetHard();
}

/* addMachineEntry's columns. */
int meEntryCount(void)
{
    return machine ? machine->slotInfoCount : 0;
}

void meEntry(int entry, char* slot, char* address, char* type, char* image, int len, int* error)
{
    const SlotInfo* si = &machine->slotInfo[entry];
    const char* base;
    UInt32 start, end;

    *error = si->error;
    if (si->pageCount == 0) slot[0] = 0;
    else if (si->subslot || machine->slot[si->slot].subslotted) snprintf(slot, len, "%d - %d", si->slot, si->subslot);
    else snprintf(slot, len, "%d", si->slot);

    if (si->slot == 0 && si->subslot == 0 && si->startPage == 0 && si->pageCount == 0) {
        address[0] = 0;
    }
    else {
        if (si->romType == SRAM_MEGASCSI || si->romType == SRAM_ESERAM ||
            si->romType == SRAM_WAVESCSI || si->romType == SRAM_ESESCC) {
            start = 0x4000;
            end   = 0xbfff;
        }
        else {
            start = si->startPage * 0x2000;
            end   = start + si->pageCount * 0x2000 - 1;
            if (end > 0xffff) end = 0xffff;
        }
        snprintf(address, len, "%.4X-%.4X", start, end);
    }

    if (si->romType == RAM_MAPPER || si->romType == RAM_NORMAL || si->romType == ROM_EXTRAM ||
        si->romType == ROM_MEGARAM || si->romType == SRAM_MEGASCSI || si->romType == SRAM_ESERAM ||
        si->romType == SRAM_WAVESCSI || si->romType == SRAM_ESESCC) {
        int size = si->pageCount * 8;
        if (size < 1024) snprintf(type, len, "%d kB %s", size, romTypeToString(si->romType));
        else snprintf(type, len, "%d MB %s", size / 1024, romTypeToString(si->romType));
    }
    else {
        snprintf(type, len, "%s", romTypeToString(si->romType));
    }

    base = strrchr(si->name, '/');
    if (base == NULL) base = strrchr(si->name, '\\');
    snprintf(image, len, "%s", base ? base + 1 : si->name);
}

void meRemove(int index)
{
    int i;
    if (index < 0 || index >= machine->slotInfoCount) return;
    for (i = index; i < machine->slotInfoCount - 1; i++) {
        memcpy(machine->slotInfo + i, machine->slotInfo + i + 1, sizeof(SlotInfo));
    }
    machine->slotInfoCount--;
    memset(machine->slotInfo + machine->slotInfoCount, 0, sizeof(SlotInfo));
    updateMachine();
}

void meMoveEntry(int index, int delta)
{
    int other = index + delta;
    SlotInfo tmp;
    if (index < 0 || other < 0 || index >= machine->slotInfoCount || other >= machine->slotInfoCount) return;
    tmp = machine->slotInfo[index];
    machine->slotInfo[index] = machine->slotInfo[other];
    machine->slotInfo[other] = tmp;
    updateMachine();
}

/* showListDetailDlg and slotEditProc's WM_INITDIALOG. */
static int editIndex;

void meEditBegin(int index)
{
    int i;

    editIndex = index;
    if (index < 0 || index >= machine->slotInfoCount) {
        editIndex = -1;
        memset(&editSlotInfo, 0, sizeof(editSlotInfo));
        editSlotInfo.romType = ROM_NORMAL;
    }
    else {
        memcpy(&editSlotInfo, machine->slotInfo + index, sizeof(editSlotInfo));
    }

    for (i = ME_ROMTYPE; i <= ME_ROMBROWSE; i++) {
        memset(&ctrls[i], 0, sizeof(MeCtrl));
        ctrls[i].enabled = 1;
        ctrls[i].sel = -1;
    }
    for (i = 0; romTypeList[i] != ROM_UNKNOWN; i++) {
        ComboAddStringU(IDC_ROMTYPE, romTypeToString(romTypeList[i]));
        if (romTypeList[i] == editSlotInfo.romType) SendDlgItemMessage(0, IDC_ROMTYPE, CB_SETCURSEL, i, 0);
    }
    SetWindowTextU(IDC_ROMIMAGE, editSlotInfo.name);

    editRamNormalSize   = editSlotInfo.romType == RAM_NORMAL       ? editSlotInfo.pageCount * 0x2000 : 0x10000;
    editRamMirroredSize = editSlotInfo.romType == RAM_1KB_MIRRORED ? editSlotInfo.pageCount * 0x2000 : 0x2000;
    editRamMirroredSize = editSlotInfo.romType == RAM_2KB_MIRRORED ? editSlotInfo.pageCount * 0x2000 : editRamMirroredSize;
    editRamMapperSize   = editSlotInfo.romType == RAM_MAPPER       ? editSlotInfo.pageCount * 0x2000 : 0x10000;
    editMegaRamSize     = editSlotInfo.romType == ROM_MEGARAM      ? editSlotInfo.pageCount * 0x2000 : 0xc0000;
    editExtRamSize      = editSlotInfo.romType == ROM_EXTRAM       ? editSlotInfo.pageCount * 0x2000 : 0x400000;
    editMegaSCSISize    = editSlotInfo.romType == SRAM_MEGASCSI    ? editSlotInfo.pageCount * 0x2000 : 0x100000;
    editEseRamSize      = editSlotInfo.romType == SRAM_ESERAM      ? editSlotInfo.pageCount * 0x2000 : 0x100000;
    editWaveSCSISize    = editSlotInfo.romType == SRAM_WAVESCSI    ? editSlotInfo.pageCount * 0x2000 : 0x100000;
    editEseSCCSize      = editSlotInfo.romType == SRAM_ESESCC      ? editSlotInfo.pageCount * 0x2000 : 0x80000;

    setEditControls(0);
}

void meEditImage(const char* path)
{
    snprintf(editSlotInfo.name, sizeof(editSlotInfo.name), "%s", path);
    SetWindowTextU(IDC_ROMIMAGE, path);
    setEditProps(0, editSlotInfo.name);
    setEditControls(0);
}

void meEditImageText(const char* text)
{
    SetWindowTextU(IDC_ROMIMAGE, text);
    snprintf(editSlotInfo.name, sizeof(editSlotInfo.name), "%s", text);
}

void meEditEnd(int ok)
{
    int index = editIndex;
    if (!ok) return;
    endEditControls(0);
    if (index < 0) {
        if (machine->slotInfoCount >= (int)(sizeof(machine->slotInfo) / sizeof(machine->slotInfo[0]))) return;
        index = machine->slotInfoCount++;
    }
    memcpy(machine->slotInfo + index, &editSlotInfo, sizeof(editSlotInfo));
    machineUpdate(machine);
    updateMachine();
}
