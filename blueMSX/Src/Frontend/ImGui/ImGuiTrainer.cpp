/*****************************************************************************
** blueMSX-ImGui - Tools > Trainer
**
** The Windows Trainer plugin's two pages over the shared TrainerCore: find
** where a game keeps a value, and the cheats that hold it.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#include "ImGuiApp.h"
#include "FrontendText.h"
#include "TrainerCore.h"

#include "imgui.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace app {

namespace {

using namespace trainer;

const int MAX_ROWS = 1024;

bool trainerOpen;
bool notifySet;

/* Find page. */
int  displayHex;            /* 0 decimal, 1 hex */
int  sizeWord;              /* 0 8 bit, 1 16 bit */
int  compareType = EQUAL;
int  againstType = SPECIFIC;
char changeText[8] = "1";
char specificText[8] = "0";
int  selectedMatch = -1;    /* an address */

/* Cheats page. */
int  selectedCheat = -1;

/* The cheat being edited, in a popup. */
struct Edit {
    bool  open = false;
    int   index = -1;       /* -1: a new one */
    Cheat cheat;
    char  description[128];
    char  address[8];
    char  value[8];
    int   hex, word;
} edit;

std::string label(const char* text, const char* id)
{
    std::string s = text;
    while (!s.empty() && s.back() == ' ') s.pop_back();
    return s + "##" + id;
}

void startEdit(const Cheat& c, int index)
{
    edit.open = true;
    edit.index = index;
    edit.cheat = c;
    snprintf(edit.description, sizeof(edit.description), "%s", c.description.c_str());
    snprintf(edit.address, sizeof(edit.address), "%s", formatValue(c.address, true, true).c_str());
    snprintf(edit.value, sizeof(edit.value), "%s", formatValue(c.value, c.hex, c.word).c_str());
    edit.hex = c.hex;
    edit.word = c.word;
}

/* The value shown again when the display or the size changes. */
void reshowValue(int oldHex, int oldWord)
{
    int v = 0;
    parseValue(edit.value, oldHex, oldWord, &v);
    v &= edit.word ? 0xffff : 0xff;
    snprintf(edit.value, sizeof(edit.value), "%s", formatValue(v, edit.hex, edit.word).c_str());
}

void drawEdit()
{
    const Text& t = text();
    const char* id = edit.index < 0 ? "##trainerAdd" : "##trainerEdit";
    std::string title = std::string(edit.index < 0 ? t.addCheat : t.change) + id;
    if (edit.open) {
        ImGui::OpenPopup(title.c_str());
        edit.open = false;
    }
    if (!ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;

    float em = ImGui::GetFontSize();
    ImGui::TextUnformatted(t.description);
    ImGui::SetNextItemWidth(em * 20);
    ImGui::InputText("##desc", edit.description, sizeof(edit.description));
    ImGui::TextUnformatted(t.address);
    ImGui::SetNextItemWidth(em * 5);
    ImGui::InputText("##addr", edit.address, 5, ImGuiInputTextFlags_CharsHexadecimal | ImGuiInputTextFlags_CharsUppercase);
    ImGui::TextUnformatted(t.value);
    ImGui::SetNextItemWidth(em * 6);
    ImGui::InputText("##value", edit.value, sizeof(edit.value),
                     edit.hex ? ImGuiInputTextFlags_CharsHexadecimal | ImGuiInputTextFlags_CharsUppercase : 0);

    int oldHex = edit.hex, oldWord = edit.word;
    ImGui::SeparatorText(t.displayValueAs);
    ImGui::RadioButton(label(t.decimal, "edec").c_str(), &edit.hex, 0);
    ImGui::SameLine();
    ImGui::RadioButton(label(t.hexadecimal, "ehex").c_str(), &edit.hex, 1);
    ImGui::SeparatorText(t.dataSize);
    ImGui::RadioButton(label(t.eightBit, "e8").c_str(), &edit.word, 0);
    ImGui::SameLine();
    ImGui::RadioButton(label(t.sixteenBit, "e16").c_str(), &edit.word, 1);
    if (oldHex != edit.hex || oldWord != edit.word) reshowValue(oldHex, oldWord);

    ImGui::Separator();
    int a = 0, v = 0;
    bool valid = parseValue(edit.address, true, true, &a) && a >= 0 &&
                 parseValue(edit.value, edit.hex, edit.word, &v);
    ImGui::BeginDisabled(!valid);
    if (ImGui::Button(t.ok)) {
        Cheat c = edit.cheat;
        c.description = edit.description;
        c.address = (uint16_t)a;
        c.value = v & (edit.word ? 0xffff : 0xff);
        c.hex = edit.hex != 0;
        c.word = edit.word != 0;
        if (edit.index < 0) addCheat(c);
        else replaceCheat(edit.index, c);
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button(t.cancel)) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

void runButton()
{
    const Text& t = text();
    ImGui::BeginDisabled(!running() && !paused());
    if (ImGui::Button(running() ? t.pause : t.run, ImVec2(ImGui::GetFontSize() * 6, 0))) runOrPause();
    ImGui::EndDisabled();
}

void addFromMatch(int address)
{
    for (const Match& m : matches(sizeWord != 0, MAX_ROWS)) {
        if (m.address != address) continue;
        Cheat c;
        c.description = text().newCheat;
        c.address = m.address;
        c.value = m.newValue;
        c.word = sizeWord != 0;
        c.hex = displayHex != 0;
        c.enabled = true;
        startEdit(c, -1);
        return;
    }
}

void drawFind()
{
    const Text& t = text();
    float em = ImGui::GetFontSize();
    bool isPaused = paused();
    bool word = sizeWord != 0, hex = displayHex != 0;

    ImGui::BeginChild("##findOptions", ImVec2(em * 19, 0), ImGuiChildFlags_None);
    ImGui::SeparatorText(t.displayValueAs);
    ImGui::RadioButton(label(t.decimal, "dec").c_str(), &displayHex, 0);
    ImGui::SameLine();
    ImGui::RadioButton(label(t.hexadecimal, "hex").c_str(), &displayHex, 1);
    ImGui::SeparatorText(t.dataSize);
    ImGui::RadioButton(label(t.eightBit, "b8").c_str(), &sizeWord, 0);
    ImGui::SameLine();
    ImGui::RadioButton(label(t.sixteenBit, "b16").c_str(), &sizeWord, 1);
    ImGui::SeparatorText(t.compareType);
    const char* names[] = { t.equal, t.notEqual, t.lessThan, t.lessOrEqual, t.greaterThan, t.greaterOrEqual };
    for (int i = 0; i < 6; i++) {
        if (i % 2) ImGui::SameLine(em * 9);
        char id[8];
        snprintf(id, sizeof(id), "cmp%d", i);
        ImGui::RadioButton(label(names[i], id).c_str(), &compareType, i);
    }
    ImGui::SeparatorText(t.compareNewValueWith);
    ImGui::RadioButton(label(t.oldValue, "old").c_str(), &againstType, OLD_VALUE);
    ImGui::RadioButton(label(t.change, "chg").c_str(), &againstType, CHANGE);
    ImGui::SameLine(em * 9);
    ImGui::SetNextItemWidth(em * 5);
    ImGui::InputText("##change", changeText, sizeof(changeText));
    ImGui::RadioButton(label(t.specificValue, "spc").c_str(), &againstType, SPECIFIC);
    ImGui::SameLine(em * 9);
    ImGui::SetNextItemWidth(em * 5);
    ImGui::InputText("##specific", specificText, sizeof(specificText));
    ImGui::EndChild();

    ImGui::SameLine();
    ImGui::BeginGroup();
    float buttonsH = ImGui::GetFrameHeightWithSpacing() * 2;
    ImGuiTableFlags flags = ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersOuter |
                            ImGuiTableFlags_Resizable;
    int total = matchCount();
    if (ImGui::BeginTable("##matches", 4, flags, ImVec2(0, ImGui::GetContentRegionAvail().y - buttonsH))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn(t.address);
        ImGui::TableSetupColumn(t.oldValue);
        ImGui::TableSetupColumn(t.newValue);
        ImGui::TableSetupColumn(t.change);
        ImGui::TableHeadersRow();
        if (hasSnapshot()) {
            std::vector<Match> list = matches(word, MAX_ROWS);
            ImGuiListClipper clipper;
            clipper.Begin((int)list.size());
            while (clipper.Step()) {
                for (int r = clipper.DisplayStart; r < clipper.DisplayEnd; r++) {
                    const Match& m = list[r];
                    int diff = m.newValue - m.oldValue;
                    if (hex) diff &= word ? 0xffff : 0xff;
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    std::string a = formatValue(m.address, true, true);
                    if (ImGui::Selectable((a + "##m").c_str(), selectedMatch == m.address,
                                          ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick)) {
                        selectedMatch = m.address;
                        if (ImGui::IsMouseDoubleClicked(0) && isPaused) addFromMatch(m.address);
                    }
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(formatValue(m.oldValue, hex, word).c_str());
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(formatValue(m.newValue, hex, word).c_str());
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(formatValue(diff, hex, word).c_str());
                }
            }
            if (total > MAX_ROWS) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextDisabled("%s", t.truncated);
            }
        }
        ImGui::EndTable();
    }
    if (hasSnapshot()) ImGui::Text("%d", total);
    else ImGui::NewLine();

    runButton();
    ImGui::SameLine();
    ImGui::BeginDisabled(!isPaused);
    if (ImGui::Button(t.snapshot)) snapshot();
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!isPaused || !hasSnapshot());
    if (ImGui::Button(t.search)) {
        int value = 0;
        const char* s = againstType == CHANGE ? changeText : specificText;
        if (againstType == OLD_VALUE || parseValue(s, hex, word, &value)) {
            search((Compare)compareType, (Against)againstType, value, word);
        }
        else {
            showMessage(FRONTEND_MESSAGE_WARNING, std::string(t.value) + ": " + s);
        }
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!isPaused || !canUndo());
    if (ImGui::Button(t.undo)) undo();
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!isPaused || selectedMatch < 0);
    if (ImGui::Button(t.addCheat)) addFromMatch(selectedMatch);
    ImGui::EndDisabled();
    ImGui::EndGroup();
}

void fileAction(bool save)
{
    defer([save]() {
        const Text& t = text();
        FrontendFileRequest req = {};
        char out[1024];
        req.kind = FRONTEND_FILE_SAVE_GENERIC;
        req.save = save ? 1 : 0;
        req.allowCreate = save ? 1 : 0;
        req.title = save ? t.saveCheat : t.loadCheat;
        req.filters = tx("blueMSX cheats|*.mcf");
        req.defaultName = save ? "cheats.mcf" : NULL;
        if (!chooseFile(&req, out, sizeof(out))) return;
        std::string path = out;
        if (save && path.find('.', path.find_last_of('/') + 1) == std::string::npos) path += ".mcf";
        if (!(save ? saveCheats(path) : loadCheats(path))) showMessage(FRONTEND_MESSAGE_ERROR, path);
        selectedCheat = -1;
    });
}

void drawCheats()
{
    const Text& t = text();
    const std::vector<Cheat>& list = cheats();
    if (selectedCheat >= (int)list.size()) selectedCheat = -1;

    float buttonsH = ImGui::GetFrameHeightWithSpacing();
    ImGuiTableFlags flags = ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersOuter |
                            ImGuiTableFlags_Resizable;
    int toggle = -1, open = -1;
    if (ImGui::BeginTable("##cheats", 3, flags, ImVec2(0, ImGui::GetContentRegionAvail().y - buttonsH))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn(t.description, ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn(t.address, ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 6);
        ImGui::TableSetupColumn(t.value, ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 6);
        ImGui::TableHeadersRow();
        for (int i = 0; i < (int)list.size(); i++) {
            const Cheat& c = list[i];
            ImGui::PushID(i);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            bool on = c.enabled;
            if (ImGui::Checkbox("##on", &on)) toggle = i;
            ImGui::SameLine();
            if (ImGui::Selectable(c.description.c_str(), selectedCheat == i,
                                  ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick)) {
                selectedCheat = i;
                if (ImGui::IsMouseDoubleClicked(0)) open = i;
            }
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(formatValue(c.address, true, true).c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(formatValue(c.value, c.hex, c.word).c_str());
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (toggle >= 0) enableCheat(toggle, !list[toggle].enabled);
    if (open >= 0) startEdit(list[open], open);

    runButton();
    ImGui::SameLine();
    if (ImGui::Button(t.addCheat)) {
        Cheat c;
        c.description = t.newCheat;
        c.enabled = true;
        startEdit(c, -1);
    }
    ImGui::SameLine();
    int sel = selectedCheat;
    ImGui::BeginDisabled(sel < 0);
    if (ImGui::Button(sel >= 0 && list[sel].enabled ? t.disable : t.enable)) enableCheat(sel, !list[sel].enabled);
    ImGui::SameLine();
    if (ImGui::Button(t.remove)) {
        removeCheat(sel);
        selectedCheat = -1;
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(list.empty());
    if (ImGui::Button(t.removeAll)) {
        removeAllCheats();
        selectedCheat = -1;
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button(t.loadCheat)) fileAction(false);
    ImGui::SameLine();
    ImGui::BeginDisabled(list.empty());
    if (ImGui::Button(t.saveCheat)) fileAction(true);
    ImGui::EndDisabled();
}

}

void openTrainer()
{
    trainerOpen = true;
    if (!notifySet) {
        notifySet = true;
        trainer::setNotify([]() { wakeUp(); });
    }
    ImGui::SetWindowFocus("###Trainer");
}

void drawTrainer()
{
    trainer::update();
    if (!trainerOpen) return;
    const Text& t = text();
    std::string title = std::string(t.caption) + "###Trainer";
    ImVec2 screen = ImGui::GetIO().DisplaySize;
    float em = ImGui::GetFontSize();
    ImGui::SetNextWindowSize(ImVec2(std::min(em * 44, screen.x - em), std::min(em * 30, screen.y - menuBarHeight() - em)),
                             ImGuiCond_FirstUseEver);
    if (ImGui::Begin(title.c_str(), &trainerOpen, ImGuiWindowFlags_NoCollapse)) {
        if (ImGui::BeginTabBar("##trainerTabs")) {
            if (ImGui::BeginTabItem(label(t.findCheats, "find").c_str())) {
                drawFind();
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem(label(t.activeCheats, "active").c_str())) {
                drawCheats();
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
        drawEdit();
    }
    ImGui::End();
}

}
