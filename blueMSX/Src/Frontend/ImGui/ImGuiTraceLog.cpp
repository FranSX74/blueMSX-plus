/*****************************************************************************
** blueMSX-ImGui - Tools > Trace Logger
**
** The Windows TraceWindow plugin: the text programs send with asMSX's debug
** command, kept by TraceLog from start-up, with its File and Edit menus.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#include "ImGuiApp.h"
#include "FrontendText.h"
#include "TraceLog.h"

#include "imgui.h"

#include <algorithm>
#include <string>
#include <vector>

namespace app {

namespace {

bool        traceOpen;
std::string shownText;
uint64_t    shownGeneration = ~0ull;
bool        scrollToEnd;

void chooseLogFile()
{
    defer([]() {
        FrontendFileRequest req = {};
        char out[1024];
        req.kind = FRONTEND_FILE_SAVE_GENERIC;
        req.save = 1;
        req.allowCreate = 1;
        req.title = tracelog::labels().openLogFile;
        req.filters = tx("Text|*.txt");
        req.defaultName = "trace.txt";
        if (chooseFile(&req, out, sizeof(out)) && !tracelog::logTo(out)) {
            showMessage(FRONTEND_MESSAGE_ERROR, out);
        }
    });
}

}

void startTraceLog()
{
    tracelog::start([]() { wakeUp(); });
}

void stopTraceLog()
{
    tracelog::stop();
}

void openTraceLog()
{
    traceOpen = true;
    ImGui::SetWindowFocus("###TraceLogger");
}

void drawTraceLog()
{
    if (!traceOpen) {
        tracelog::text();       /* re-arms the notify */
        return;
    }
    const tracelog::Text& t = tracelog::labels();
    uint64_t generation = 0;
    std::string text = tracelog::text(&generation);
    if (generation != shownGeneration) {
        shownGeneration = generation;
        shownText.swap(text);
        scrollToEnd = true;
    }

    float em = ImGui::GetFontSize();
    ImVec2 screen = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowSize(ImVec2(std::min(em * 36, screen.x - em), std::min(em * 22, screen.y - menuBarHeight() - em)),
                             ImGuiCond_FirstUseEver);
    std::string title = std::string(t.caption) + "###TraceLogger";
    if (!ImGui::Begin(title.c_str(), &traceOpen, ImGuiWindowFlags_MenuBar)) {
        ImGui::End();
        return;
    }
    if (ImGui::BeginMenuBar()) {
        if (ImGui::BeginMenu(t.file)) {
            bool logging = tracelog::logging();
            if (ImGui::MenuItem(logging ? t.stopLogToFile : t.logToFile)) {
                if (logging) tracelog::stopLogging();
                else chooseLogFile();
            }
            ImGui::Separator();
            if (ImGui::MenuItem(t.exit)) traceOpen = false;
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu(t.edit)) {
            if (ImGui::MenuItem(t.copy)) ImGui::SetClipboardText(shownText.c_str());
            ImGui::Separator();
            if (ImGui::MenuItem(t.clearWindow)) tracelog::clear();
            ImGui::EndMenu();
        }
        ImGui::EndMenuBar();
    }

    ImGui::BeginChild("##trace", ImVec2(0, 0), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
    bool atEnd = ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 2;
    if (monoFont) ImGui::PushFont(monoFont, 0.0f);
    /* Line by line, so only the lines in view are laid out. */
    std::vector<std::pair<size_t, size_t>> lines;
    for (size_t at = 0; at < shownText.size();) {
        size_t nl = shownText.find('\n', at);
        size_t end = nl == std::string::npos ? shownText.size() : nl;
        lines.emplace_back(at, end);
        at = end + 1;
    }
    ImGuiListClipper clipper;
    clipper.Begin((int)lines.size());
    while (clipper.Step()) {
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; i++) {
            const char* s = shownText.c_str();
            ImGui::TextUnformatted(s + lines[i].first, s + lines[i].second);
        }
    }
    if (monoFont) ImGui::PopFont();
    if (scrollToEnd && atEnd) ImGui::SetScrollHereY(1.0f);
    scrollToEnd = false;
    ImGui::EndChild();
    ImGui::End();
}

}
