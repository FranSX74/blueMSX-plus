/*****************************************************************************
** blueMSX-ImGui - Tools > Machine Editor
**
** The Windows editor's dialog: the machine to edit, four pages (slots,
** memory, chips, extras), Save, Save As, Run and Close. What each control
** offers and does is the Windows code's, in Frontend/Common/MachineEditor.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#include "ImGuiApp.h"
#include "MachineEditor.h"

extern "C" {
#include "Language.h"
}

#include "imgui.h"

#include <algorithm>
#include <string>

namespace app {

namespace {

bool editorOpen;
int  selectedEntry = -1;
bool entryOpen;              /* the entry dialog */
bool openEntryPopup;
char saveAsName[64];

enum class Ask { NONE, SAVE, SAVE_AS_OVERWRITE, LEAVE_CLOSE, LEAVE_RUN, LEAVE_SWITCH };
Ask         ask = Ask::NONE;
bool        openAskPopup;
std::string switchTo;

float labelWidth()
{
    return ImGui::GetFontSize() * 8;
}

/* A virtual control drawn as a combo box. */
void combo(MeId id, const char* label)
{
    const MeCtrl* m = meCtrl(id);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label);
    ImGui::SameLine(labelWidth());
    ImGui::SetNextItemWidth(-1);
    bool placeholder = m->count == 0;
    ImGui::BeginDisabled(!m->enabled || placeholder);
    std::string name = std::string("##") + std::to_string((int)id);
    const char* shown = placeholder || m->sel < 0 ? m->text : m->items[m->sel];
    if (ImGui::BeginCombo(name.c_str(), shown)) {
        for (int i = 0; i < m->count; i++) {
            if (ImGui::Selectable(m->items[i], i == m->sel)) meSet(id, i);
        }
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
}

void check(MeId id, const char* label)
{
    const MeCtrl* m = meCtrl(id);
    bool on = m->checked == 1;
    ImGui::BeginDisabled(!m->enabled);
    if (ImGui::Checkbox(label, &on)) meSet(id, on ? 1 : 0);
    ImGui::EndDisabled();
}

void groupTitle(const char* title)
{
    ImGui::Spacing();
    ImGui::SeparatorText(title);
}

void slotsPage()
{
    groupTitle(langConfBoardGB());
    combo(ME_BOARD, langConfBoardText());

    groupTitle(langConfSlotLayoutGB());
    for (int i = 0; i < 4; i++) {
        const MeCtrl* m = meCtrl((MeId)(ME_EXPANDED0 + i));
        ImGui::PushID(i);
        ImGui::AlignTextToFramePadding();
        ImGui::Text("%s %d", langConfSlot(), i);
        ImGui::SameLine(labelWidth());
        if (ImGui::RadioButton(langConfSlotPrimary(), m->checked != 1)) meSet((MeId)(ME_EXPANDED0 + i), 0);
        ImGui::SameLine();
        ImGui::BeginDisabled(!m->enabled);
        if (ImGui::RadioButton(langConfSlotExpanded(), m->checked == 1)) meSet((MeId)(ME_EXPANDED0 + i), 1);
        ImGui::EndDisabled();
        ImGui::PopID();
    }

    groupTitle(langConfSlotExtSlotGB());
    std::string c1 = std::string(langConfCartridge()) + " 1:";
    std::string c2 = std::string(langConfCartridge()) + " 2:";
    combo(ME_CART1, c1.c_str());
    combo(ME_CART2, c2.c_str());
}

void memoryPage()
{
    float buttons = ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y;
    ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersOuter | ImGuiTableFlags_ScrollY |
                            ImGuiTableFlags_Resizable;
    if (ImGui::BeginTable("##entries", 5, flags, ImVec2(0, -buttons))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize());
        ImGui::TableSetupColumn(langConfMemSlot(), ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 4);
        ImGui::TableSetupColumn(langConfMemAddress(), ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 6);
        ImGui::TableSetupColumn(langConfMemType(), ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn(langConfMemRomImage(), ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableHeadersRow();
        for (int i = 0; i < meEntryCount(); i++) {
            char slot[128], addr[128], type[128], image[128];
            int error = 0;
            meEntry(i, slot, addr, type, image, sizeof(slot), &error);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::PushID(i);
            if (ImGui::Selectable(error ? "!" : "", selectedEntry == i,
                                  ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick)) {
                selectedEntry = i;
                if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                    meEditBegin(i);
                    openEntryPopup = true;
                }
            }
            ImGui::PopID();
            ImGui::TableNextColumn(); ImGui::TextUnformatted(slot);
            ImGui::TableNextColumn(); ImGui::TextUnformatted(addr);
            ImGui::TableNextColumn(); ImGui::TextUnformatted(type);
            ImGui::TableNextColumn(); ImGui::TextUnformatted(image);
        }
        ImGui::EndTable();
    }
    if (selectedEntry >= meEntryCount()) selectedEntry = meEntryCount() - 1;
    if (ImGui::Button(langConfMemAdd())) {
        meEditBegin(-1);
        selectedEntry = -1;
        openEntryPopup = true;
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(selectedEntry < 0);
    if (ImGui::Button(langConfMemEdit())) {
        meEditBegin(selectedEntry);
        openEntryPopup = true;
    }
    ImGui::SameLine();
    if (ImGui::Button(langConfMemRemove())) meRemove(selectedEntry);
    ImGui::EndDisabled();
}

void chipsPage()
{
    groupTitle(langConfChipVideoGB());
    combo(ME_VIDEOCHIP, langConfChipVideoChip());
    combo(ME_VRAM, langConfChipVideoRam());
    groupTitle(langConfChipSoundGB());
    check(ME_PSGSTEREO, langConfChipPsgStereoText());
}

void extrasPage()
{
    groupTitle(langConfChipCpuFreqGB());
    combo(ME_Z80FREQ, langConfChipZ80FreqText());
    combo(ME_R800FREQ, langConfChipR800FreqText());
    groupTitle(langConfChipFdcGB());
    combo(ME_FDCDRIVES, langConfChipFdcNumDrivesText());
    groupTitle(langConfCmosGB());
    check(ME_CMOSENABLE, langConfCmosEnableText());
    check(ME_CMOSBATTERY, langConfCmosBatteryText());
}

/* slotEditProc */
void entryDialog()
{
    if (openEntryPopup) {
        ImGui::OpenPopup("###MachineEntry");
        openEntryPopup = false;
        entryOpen = true;
    }
    std::string title = std::string(langConfEditMemTitle()) + "###MachineEntry";
    ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 32, 0), ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_NoSavedSettings)) return;

    ImGui::SeparatorText(langConfEditMemGB());
    combo(ME_ROMTYPE, langConfEditMemType());

    const MeCtrl* image = meCtrl(ME_ROMIMAGE);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(langConfEditMemFile());
    ImGui::SameLine(labelWidth());
    char buf[512];
    snprintf(buf, sizeof(buf), "%s", image->text);
    ImGui::BeginDisabled(!image->enabled);
    ImGui::SetNextItemWidth(-ImGui::GetFrameHeight() * 2.5f);
    if (ImGui::InputText("##file", buf, sizeof(buf))) meEditImageText(buf);
    ImGui::SameLine();
    ImGui::BeginDisabled(!meCtrl(ME_ROMBROWSE)->enabled);
    if (ImGui::Button("...", ImVec2(-1, 0))) {
        defer([]() {
            FrontendFileRequest req = {};
            char out[1024];
            req.kind = FRONTEND_FILE_SAVE_GENERIC;
            req.title = langConfOpenRom();
            req.filters = "ROM|*.rom;*.ri;*.mx1;*.mx2;*.col;*.sms;*.sg;*.sc;*.sram;*.zip|*|*";
            if (chooseFile(&req, out, sizeof(out))) meEditImage(out);
        });
    }
    ImGui::EndDisabled();
    ImGui::EndDisabled();

    combo(ME_ROMADDR, langConfEditMemAddress());
    combo(ME_ROMSIZE, langConfEditMemSize());
    combo(ME_ROMSLOT, langConfEditMemSlot());

    ImGui::Spacing();
    float w = ImGui::GetFontSize() * 6;
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - w * 2 - ImGui::GetStyle().ItemSpacing.x);
    if (ImGui::Button(langDlgOK(), ImVec2(w, 0))) {
        meEditEnd(1);
        entryOpen = false;
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button(langDlgCancel(), ImVec2(w, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        meEditEnd(0);
        entryOpen = false;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void requestAsk(Ask a)
{
    ask = a;
    openAskPopup = true;
}

void leave(Ask why)
{
    if (meModified()) {
        requestAsk(why);
        return;
    }
    switch (why) {
    case Ask::LEAVE_RUN:    meRun(); meClose(); editorOpen = false; break;
    case Ask::LEAVE_CLOSE:  meClose(); editorOpen = false; break;
    case Ask::LEAVE_SWITCH: meSelectMachine(switchTo.c_str()); break;
    default: break;
    }
}

/* saveProc, closeProc and discardProc. */
void askDialog()
{
    if (openAskPopup) {
        ImGui::OpenPopup("###MachineAsk");
        openAskPopup = false;
    }
    const char* title = ask == Ask::SAVE || ask == Ask::SAVE_AS_OVERWRITE ? langConfSaveTitle()
                      : ask == Ask::LEAVE_SWITCH                           ? langConfDiscardTitle()
                                                                           : langConfExitSaveTitle();
    std::string t = std::string(title) + "###MachineAsk";
    if (!ImGui::BeginPopupModal(t.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings)) return;
    if (ask == Ask::SAVE || ask == Ask::SAVE_AS_OVERWRITE) {
        ImGui::TextUnformatted(langConfSaveText());
        ImGui::Text("    \"%s\" ?", ask == Ask::SAVE ? meMachineName() : saveAsName);
    }
    else {
        ImGui::TextUnformatted(langConfExitSaveText());
    }
    ImGui::Spacing();
    if (ImGui::Button(langDlgOK(), ImVec2(ImGui::GetFontSize() * 6, 0))) {
        Ask a = ask;
        ask = Ask::NONE;
        ImGui::CloseCurrentPopup();
        switch (a) {
        case Ask::SAVE:              meSave(); break;
        case Ask::SAVE_AS_OVERWRITE: meSaveAs(saveAsName); break;
        case Ask::LEAVE_RUN:         meRun(); meClose(); editorOpen = false; break;
        case Ask::LEAVE_CLOSE:       meClose(); editorOpen = false; break;
        case Ask::LEAVE_SWITCH:      meSelectMachine(switchTo.c_str()); break;
        default: break;
        }
    }
    ImGui::SameLine();
    if (ImGui::Button(langDlgCancel(), ImVec2(ImGui::GetFontSize() * 6, 0))) {
        ask = Ask::NONE;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

/* saveAsProc: a name, with the existing ones to pick from. */
void saveAsDialog()
{
    std::string title = std::string(langConfSaveAsTitle()) + "###MachineSaveAs";
    ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 26, ImGui::GetFontSize() * 24), ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_NoSavedSettings)) return;
    ImGui::TextUnformatted(langConfSaveAsMachineName());
    ImGui::SetNextItemWidth(-1);
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    bool enter = ImGui::InputText("##name", saveAsName, sizeof(saveAsName), ImGuiInputTextFlags_EnterReturnsTrue);
    float bottom = ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y;
    if (ImGui::BeginListBox("##machines", ImVec2(-1, -bottom))) {
        const char** names;
        int n = meMachines(&names);
        for (int i = 0; i < n; i++) {
            if (ImGui::Selectable(names[i], strcasecmp(names[i], saveAsName) == 0)) {
                snprintf(saveAsName, sizeof(saveAsName), "%s", names[i]);
            }
        }
        ImGui::EndListBox();
    }
    bool valid = saveAsName[0] != 0 && strchr(saveAsName, '/') == nullptr;
    ImGui::BeginDisabled(!valid);
    bool save = ImGui::Button(langDlgSave(), ImVec2(ImGui::GetFontSize() * 6, 0)) || (enter && valid);
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button(langDlgCancel(), ImVec2(ImGui::GetFontSize() * 6, 0))) ImGui::CloseCurrentPopup();
    if (save) {
        ImGui::CloseCurrentPopup();
        if (meMachineExists(saveAsName)) requestAsk(Ask::SAVE_AS_OVERWRITE);
        else meSaveAs(saveAsName);
    }
    ImGui::EndPopup();
}

}

void openMachineEditor()
{
    if (!editorOpen) {
        Properties* p = platformGetProperties();
        meOpen(p ? p->emulation.machineName : "");
        selectedEntry = -1;
    }
    editorOpen = true;
    ImGui::SetWindowFocus("###MachineEditor");
}

void drawMachineEditor()
{
    if (!editorOpen) return;

    float em = ImGui::GetFontSize();
    ImVec2 screen = ImGui::GetIO().DisplaySize;
    ImVec2 size(std::min(em * 38, screen.x - em), std::min(em * 30, screen.y - menuBarHeight() - em));
    ImGui::SetNextWindowSize(size, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2((screen.x - size.x) / 2, menuBarHeight() + std::max(em / 2, (screen.y - menuBarHeight() - size.y) / 2)),
                            ImGuiCond_FirstUseEver);
    std::string title = std::string(langConfTitle()) + "###MachineEditor";
    bool open = true;
    if (!ImGui::Begin(title.c_str(), &open)) {
        ImGui::End();
        if (!open) leave(Ask::LEAVE_CLOSE);
        return;
    }
    /* Kept inside the screen, below the menu. */
    ImVec2 pos = ImGui::GetWindowPos(), cur = ImGui::GetWindowSize();
    float top = menuBarHeight();
    if (cur.x > screen.x || cur.y > screen.y - top) {
        cur = ImVec2(std::min(cur.x, screen.x), std::min(cur.y, screen.y - top));
        ImGui::SetWindowSize(cur);
    }
    if (pos.y < top || pos.y + cur.y > screen.y || pos.x < 0 || pos.x + cur.x > screen.x) {
        ImGui::SetWindowPos(ImVec2(std::clamp(pos.x, 0.0f, screen.x - cur.x), std::clamp(pos.y, top, screen.y - cur.y)));
    }

    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(langConfConfigText());
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##machine", meMachineName())) {
        const char** names;
        int n = meMachines(&names);
        for (int i = 0; i < n; i++) {
            bool cur = strcmp(names[i], meMachineName()) == 0;
            if (ImGui::Selectable(names[i], cur) && !cur) {
                switchTo = names[i];
                leave(Ask::LEAVE_SWITCH);
            }
        }
        ImGui::EndCombo();
    }

    float bottom = ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y;
    ImGui::BeginChild("##pages", ImVec2(0, -bottom));
    if (ImGui::BeginTabBar("##machinetabs")) {
        if (ImGui::BeginTabItem(langConfSlotLayout())) { slotsPage(); ImGui::EndTabItem(); }
        if (ImGui::BeginTabItem(langConfMemory())) { memoryPage(); ImGui::EndTabItem(); }
        if (ImGui::BeginTabItem(langConfChipEmulation())) { chipsPage(); ImGui::EndTabItem(); }
        if (ImGui::BeginTabItem(langConfChipExtras())) { extrasPage(); ImGui::EndTabItem(); }
        ImGui::EndTabBar();
    }
    ImGui::EndChild();

    float w = em * 6;
    ImGui::BeginDisabled(!meModified());
    if (ImGui::Button(langDlgSave(), ImVec2(w, 0))) requestAsk(Ask::SAVE);
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button(langDlgSaveAs(), ImVec2(w, 0))) {
        snprintf(saveAsName, sizeof(saveAsName), "%s", meMachineName());
        ImGui::OpenPopup("###MachineSaveAs");
    }
    ImGui::SameLine(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - w * 2 - ImGui::GetStyle().ItemSpacing.x);
    if (ImGui::Button(langDlgRun(), ImVec2(w, 0))) leave(Ask::LEAVE_RUN);
    ImGui::SameLine();
    if (ImGui::Button(langDlgClose(), ImVec2(w, 0))) leave(Ask::LEAVE_CLOSE);

    entryDialog();
    saveAsDialog();
    askDialog();
    ImGui::End();
    if (!open) leave(Ask::LEAVE_CLOSE);
}

}
