/*****************************************************************************
**
** blueMSX-ImGui: the Agent Activity window (as Win32ActivityPanel.c: a status
** line, then one row per action, oldest first, what went wrong in amber).
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
**
******************************************************************************
*/
#include "ImGuiApp.h"
#include "imgui.h"

extern "C" {
#include "Language.h"
}
#include "AgentActivity.h"

#include <string>

namespace app {

static bool activityOpen;

void openAgentActivity()
{
    activityOpen = true;
    ImGui::SetWindowFocus(langMenuToolsAgentActivity());
}

static std::string title()
{
    std::string t = langMenuToolsAgentActivity();
    size_t dots = t.find("...");
    if (dots != std::string::npos) t.erase(dots);
    return t + "###AgentActivity";
}

void drawAgentActivity()
{
    if (!activityOpen) return;

    ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 60, ImGui::GetFontSize() * 24),
                             ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(title().c_str(), &activityOpen)) {
        ImGui::End();
        return;
    }

    char status[AGENT_ACTIVITY_STATUS_MAX];
    agentActivityStatus(status, sizeof(status));
    if (monoFont) ImGui::PushFont(monoFont, 0.0f);
    ImGui::TextUnformatted(status);

    UInt32 first = 0, last = 0;
    int rows = ctrlActivitySeqRange(&first, &last) ? (int)(last - first + 1) : 0;
    ImGuiTableFlags flags = ImGuiTableFlags_ScrollY | ImGuiTableFlags_ScrollX |
                            ImGuiTableFlags_Resizable | ImGuiTableFlags_RowBg |
                            ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit;
    if (ImGui::BeginTable("log", AGENT_ACTIVITY_COLUMNS, flags)) {
        ImGui::TableSetupScrollFreeze(0, 1);
        /* In characters: the table is first laid out before any row exists. */
        static const float widths[AGENT_ACTIVITY_COLUMNS - 1] = { 13, 8, 17, 42 };
        float ch = ImGui::CalcTextSize("0").x;
        for (int c = 0; c < AGENT_ACTIVITY_COLUMNS; c++) {
            if (c < AGENT_ACTIVITY_COLUMNS - 1) {
                ImGui::TableSetupColumn(agentActivityColumnTitle(c), ImGuiTableColumnFlags_WidthFixed,
                                        widths[c] * ch);
            }
            else {
                ImGui::TableSetupColumn(agentActivityColumnTitle(c), ImGuiTableColumnFlags_WidthStretch);
            }
        }
        ImGui::TableHeadersRow();

        /* Follows new rows only while the view is at the end. */
        bool atEnd = ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 1.0f;
        bool dark = ImGui::GetStyle().Colors[ImGuiCol_WindowBg].x < 0.5f;
        ImVec4 amber = dark ? ImVec4(1.0f, 0.77f, 0.31f, 1.0f) : ImVec4(0.59f, 0.31f, 0.0f, 1.0f);

        ImGuiListClipper clipper;
        clipper.Begin(rows);
        while (clipper.Step()) {
            for (int r = clipper.DisplayStart; r < clipper.DisplayEnd; r++) {
                CtrlActivityEntry entry;
                if (!ctrlActivityEntryBySeq(first + (UInt32)r, &entry)) continue;
                bool wrong = agentActivityWentWrong(&entry) != 0;
                ImGui::TableNextRow();
                if (wrong) ImGui::PushStyleColor(ImGuiCol_Text, amber);
                for (int c = 0; c < AGENT_ACTIVITY_COLUMNS; c++) {
                    char cell[AGENT_ACTIVITY_CELL_MAX];
                    agentActivityCell(&entry, c, cell, sizeof(cell));
                    ImGui::TableSetColumnIndex(c);
                    ImGui::TextUnformatted(cell);
                    if ((c == 3 || c == 4) && cell[0] && ImGui::IsItemHovered()) {
                        ImGui::SetTooltip("%s", cell);
                    }
                }
                if (wrong) ImGui::PopStyleColor();
            }
        }
        if (atEnd) ImGui::SetScrollHereY(1.0f);
        ImGui::EndTable();
    }
    if (monoFont) ImGui::PopFont();
    ImGui::End();
}

}
