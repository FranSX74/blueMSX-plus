/*****************************************************************************
** blueMSX-ImGui - Tools > Controls/Keyboard editor
**
** The Windows Input Editor: its theme's pictures, drawn twice their size,
** with the profile list and OK/Cancel where the theme puts them. Click an MSX
** key (or a joystick control), then press the host key or pad control for it;
** pressing one already bound takes it off. Up to three per key. A right click
** on a key clears it; on the background, it offers to reset the page.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#include "ImGuiApp.h"
#include "KeyEditorLayout.h"

extern "C" {
#include "JoystickPort.h"
#include "Language.h"
}

#include "imgui.h"

#include <SDL3/SDL.h>

#include <map>
#include <string>

namespace app {

namespace {

using namespace keyeditor;

struct Picture {
    SDL_Texture* tex = nullptr;
    int w = 0, h = 0;
};

bool editorOpen;
bool editorFocused;
bool askDiscard;            /* closing with changes */
int  page = -1;
std::map<std::string, Picture> pictures;

const Picture& picture(const std::string& path)
{
    auto it = pictures.find(path);
    if (it != pictures.end()) return it->second;
    Picture p;
    SDL_Surface* s = SDL_LoadBMP(path.c_str());
    if (s != nullptr) {
        p.w = s->w;
        p.h = s->h;
        p.tex = SDL_CreateTextureFromSurface(renderer, s);
        if (p.tex) SDL_SetTextureScaleMode(p.tex, SDL_SCALEMODE_NEAREST);
        SDL_DestroySurface(s);
    }
    return pictures.emplace(path, p).first->second;
}

/* Part of a picture, at page coordinates. */
void blit(ImDrawList* dl, ImVec2 origin, float scale, const Picture& p, int sx, int sy, int w, int h, int x, int y)
{
    if (p.tex == nullptr || p.w == 0 || p.h == 0) return;
    ImVec2 a(origin.x + x * scale, origin.y + y * scale);
    ImVec2 b(a.x + w * scale, a.y + h * scale);
    ImVec2 uv0((float)sx / p.w, (float)sy / p.h);
    ImVec2 uv1((float)(sx + w) / p.w, (float)(sy + h) / p.h);
    dl->AddImage((ImTextureID)(intptr_t)p.tex, a, b, uv0, uv1);
}

void close()
{
    editorOpen = false;
    platformKeymapEditing(0);
}

void accept()
{
    if (platformKeymapModified() && !platformKeymapSave(platformKeymapCurrent())) {
        showMessage(FRONTEND_MESSAGE_ERROR, platformKeymapCurrent());
        return;
    }
    platformKeymapUse(platformKeymapCurrent());
    close();
}

}

void openKeyEditor()
{
    editorOpen = true;
    platformKeymapEditing(1);
    if (page < 0) page = pageIndex("keyboard") < 0 ? 0 : pageIndex("keyboard");
    ImGui::SetWindowFocus("###KeyEditor");
}

/* A key for the selected MSX key, while the editor has the focus. */
bool keyEditorWantsKey(int scancode)
{
    return editorOpen && editorFocused && platformKeymapSelected() != 0 && platformKeymapCapture(scancode);
}

void drawKeyEditor()
{
    editorFocused = false;
    if (!editorOpen) return;

    const std::vector<Page>& ps = pages();
    ImVec2 screen = ImGui::GetIO().DisplaySize;
    float scale = 2.0f;
    if (!ps.empty() && (ps[page].width * 2 + 40 > screen.x || ps[page].height * 2 + 80 > screen.y)) scale = 1.0f;

    std::string title = std::string(langMenuToolsCtrlEditor());
    size_t dots = title.find("...");
    if (dots != std::string::npos) title.erase(dots, 3);
    title += "###KeyEditor";

    bool open = true;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    bool shown = ImGui::Begin(title.c_str(), &open, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoScrollbar);
    ImGui::PopStyleVar();
    if (!open) {
        if (platformKeymapModified()) askDiscard = true;
        else close();
    }
    if (!shown) {
        ImGui::End();
        return;
    }
    editorFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);

    if (ps.empty()) {
        ImGui::TextUnformatted(error().c_str());
        ImGui::End();
        return;
    }
    const Page& pg = ps[page];
    ImVec2 origin = ImGui::GetCursorScreenPos();
    ImVec2 size(pg.width * scale, pg.height * scale);

    /* The page takes the clicks; the native controls go over it. */
    ImGui::SetNextItemAllowOverlap();
    ImGui::InvisibleButton("##page", size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    bool pageHovered = ImGui::IsItemHovered();
    ImVec2 m = ImGui::GetIO().MousePos;
    int mx = (int)((m.x - origin.x) / scale), my = (int)((m.y - origin.y) / scale);
    if (!pageHovered) mx = my = -1;
    auto inside = [&](int x, int y, int w, int h) { return mx >= x && my >= y && mx < x + w && my < y + h; };

    ImDrawList* dl = ImGui::GetWindowDrawList();
    int clickedKey = 0;
    const Element* clickedButton = nullptr;
    bool leftClick = pageHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
    bool rightClick = pageHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right);

    for (const Element& e : pg.elements) {
        if (!visible(e)) continue;
        switch (e.kind) {
        case IMAGE: {
            const Picture& p = picture(e.image);
            blit(dl, origin, scale, p, 0, 0, p.w, p.h, e.x, e.y);
            break;
        }
        case BUTTON: {
            const Picture& p = picture(e.image);
            int w = p.w / e.frames;
            bool hover = inside(e.x, e.y, w, p.h);
            int frame = hover ? (ImGui::IsMouseDown(ImGuiMouseButton_Left) ? 2 : 1) : 0;
            blit(dl, origin, scale, p, frame * w, 0, w, p.h, e.x, e.y);
            if (hover && leftClick) clickedButton = &e;
            break;
        }
        case TEXT: {
            const Picture& p = picture(e.image);
            blit(dl, origin, scale, p, 0, 0, p.w, p.h, e.x, e.y);
            std::string s = text(e);
            ImFont* font = ImGui::GetFont();
            float px = p.h * scale * 0.95f;
            ImVec2 at(origin.x + (e.x + 2) * scale, origin.y + e.y * scale + (p.h * scale - px) / 2);
            ImVec4 clip(origin.x + e.x * scale, origin.y + e.y * scale,
                        origin.x + (e.x + p.w - 2) * scale, origin.y + (e.y + p.h) * scale);
            ImU32 col = IM_COL32((e.color >> 16) & 0xff, (e.color >> 8) & 0xff, e.color & 0xff, 255);
            dl->AddText(font, px, at, col, s.c_str(), nullptr, 0.0f, &clip);
            break;
        }
        case KEYBOARD: {
            const Picture& p = picture(e.image);
            int w = p.w / e.frames;
            blit(dl, origin, scale, p, 0, 0, w, p.h, e.x, e.y);
            for (const Key& k : e.keys) {
                bool hover = inside(e.x + k.x, e.y + k.y, k.w, k.h);
                int frame = keyFrame(k.ec, hover);
                blit(dl, origin, scale, p, frame * w + k.x, k.y, k.w, k.h, e.x + k.x, e.y + k.y);
                if (hover && (leftClick || rightClick)) clickedKey = k.ec;
            }
            break;
        }
        case OBJECT:
            break;
        }
    }

    if (clickedKey && leftClick) {
        platformKeymapSelect(platformKeymapSelected() == clickedKey ? 0 : clickedKey);
    }
    else if (clickedKey && rightClick) {
        platformKeymapClear(clickedKey);
    }
    else if (rightClick) {
        ImGui::OpenPopup("##keyeditorpage");
    }
    if (clickedButton != nullptr) {
        if (clickedButton->id == "theme-setpage") {
            int n = pageIndex(clickedButton->arg);
            if (n >= 0) {
                page = n;
                platformKeymapSelect(0);
            }
        }
        else if (clickedButton->id == "menu-joyport1" || clickedButton->id == "menu-joyport2") {
            ImGui::OpenPopup(clickedButton->id == "menu-joyport1" ? "##joyport0" : "##joyport1");
        }
    }

    if (ImGui::BeginPopup("##keyeditorpage")) {
        if (ImGui::MenuItem(langKeyconfigResetTab())) platformKeymapResetTable(pageTable(pg));
        ImGui::EndPopup();
    }
    for (int port = 0; port < 2; port++) {
        if (!ImGui::BeginPopup(port == 0 ? "##joyport0" : "##joyport1")) continue;
        JoystickPortType current = joystickPortGetType(port);
        for (int t = 0; t < joystickPortGetTypeCount(); t++) {
            if (!joystickPortTypeEnabled(port, (JoystickPortType)t)) continue;
            if (ImGui::MenuItem(joystickPortGetDescription((JoystickPortType)t, 1), nullptr, current == t)) {
                joystickPortSetType(port, (JoystickPortType)t);
                platformKeymapSelect(0);
            }
        }
        ImGui::EndPopup();
    }

    /* The theme's native controls. */
    for (const Element& e : pg.elements) {
        if (e.kind != OBJECT) continue;
        ImGui::SetCursorScreenPos(ImVec2(origin.x + e.x * scale, origin.y + e.y * scale));
        float w = e.w * scale;
        if (e.id == "dropdown-keyconfigs") {
            ImGui::SetNextItemWidth(w);
            if (ImGui::BeginCombo("##profiles", platformKeymapCurrent())) {
                static char names[64][PLATFORM_KEYMAP_NAME_LEN];
                int n = platformKeymapProfiles(names, 64);
                for (int i = 0; i < n; i++) {
                    bool cur = std::string(names[i]) == platformKeymapCurrent();
                    if (ImGui::Selectable(names[i], cur) && !cur) {
                        std::string name = names[i];
                        platformKeymapUse(name.c_str());
                    }
                }
                ImGui::EndCombo();
            }
        }
        else if (e.id == "button-ok") {
            if (ImGui::Button(langDlgOK(), ImVec2(w, 0))) accept();
        }
        else if (e.id == "button-cancel") {
            if (ImGui::Button(langDlgCancel(), ImVec2(w, 0))) {
                platformKeymapRevert();
                close();
            }
        }
    }
    /* Back below the page, so the window keeps its size. */
    ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + size.y));
    ImGui::Dummy(ImVec2(0, 0));

    if (askDiscard) {
        ImGui::OpenPopup("##discard");
        askDiscard = false;
    }
    if (ImGui::BeginPopupModal("##discard", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar)) {
        ImGui::TextUnformatted(langWarningDiscardChanges());
        if (ImGui::Button(langDlgOK())) {
            platformKeymapRevert();
            close();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button(langDlgCancel())) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::End();
}

}
