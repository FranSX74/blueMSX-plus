/*****************************************************************************
** blueMSX+ native port - the Controls/Keyboard editor's layout
**
** See KeyEditorLayout.h.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#include "KeyEditorLayout.h"

#include "tinyxml.h"

extern "C" {
#include "ArchInput.h"
#include "InputEvent.h"
#include "JoystickPort.h"
#include "Language.h"
#include "Platform.h"
}

#include <cstdio>
#include <cstring>

namespace keyeditor {

namespace {

const int TOP_STRIP = 24;

std::vector<Page> thePages;
std::string       theError;
bool              loaded;

const struct { const char* name; int type; } portNames[] = {
    { "none", JOYSTICK_PORT_NONE },                 { "joystick", JOYSTICK_PORT_JOYSTICK },
    { "mouse", JOYSTICK_PORT_MOUSE },               { "tetris2dongle", JOYSTICK_PORT_TETRIS2DONGLE },
    { "gunstick", JOYSTICK_PORT_GUNSTICK },         { "colecojoystick", JOYSTICK_PORT_COLECOJOYSTICK },
    { "magickeydongle", JOYSTICK_PORT_MAGICKEYDONGLE }, { "asciilaser", JOYSTICK_PORT_ASCIILASER },
    { "arkanoidpad", JOYSTICK_PORT_ARKANOID_PAD },  { "superaction", JOYSTICK_PORT_SUPERACTION },
    { "steeringwheel", JOYSTICK_PORT_STEERINGWHEEL },
};

int attr(TiXmlElement* el, const char* name, int def = 0)
{
    int v = def;
    el->QueryIntAttribute(name, &v);
    return v;
}

std::string str(TiXmlElement* el, const char* name)
{
    const char* v = el->Attribute(name);
    return v ? v : "";
}

/* "keyboard-enable" is always so here; "not keyboard-enable" never. */
bool parseVisible(const std::string& v, int* port, int* type)
{
    *port = 0;
    *type = 0;
    if (v.empty() || v == "keyboard-enable") return true;
    if (v.compare(0, 4, "not ") == 0) return false;
    if (v.size() > 6 && v.compare(0, 4, "port") == 0 && v[5] == '-') {
        std::string name = v.substr(6);
        for (auto& p : portNames) {
            if (name == p.name) {
                *port = v[4] - '0';
                *type = p.type;
                return true;
            }
        }
    }
    return true;
}

void addElements(Page& page, TiXmlElement* parent, const std::string& dir, int dx, int dy,
                 int port, int type)
{
    for (TiXmlElement* el = parent->FirstChildElement(); el != nullptr; el = el->NextSiblingElement()) {
        std::string tag = el->Value();
        int elPort = port, elType = type;
        if (el->Attribute("visible")) {
            if (!parseVisible(str(el, "visible"), &elPort, &elType)) continue;
        }
        int x = attr(el, "x") + dx;
        int y = attr(el, "y") + dy;

        if (tag == "block") {
            addElements(page, el, dir, x, y, elPort, elType);
            continue;
        }
        Element e{};
        e.x = x;
        e.y = y;
        e.port = elPort;
        e.portType = elType;
        e.frames = 1;
        if (el->Attribute("src")) e.image = dir + "/" + str(el, "src");

        if (tag == "dragimage" || tag == "image") {
            if (y < 0) continue;            /* the title strip */
            e.kind = IMAGE;
        }
        else if (tag == "button") {
            e.kind = BUTTON;
            e.frames = 3;
            e.id = str(el, "action");
            e.arg = str(el, "arga");
            if (e.id == "theme-close" || e.id == "theme-minimize") continue;
        }
        else if (tag == "text") {
            e.kind = TEXT;
            e.id = str(el, "trigger");
            unsigned c = 0;
            std::sscanf(str(el, "fgcolor").c_str(), "%x", &c);
            e.color = c;
        }
        else if (tag == "object") {
            e.kind = OBJECT;
            e.id = str(el, "id");
            e.w = attr(el, "width", 60);
            e.h = attr(el, "height", 24);
        }
        else if (tag == "keyboard") {
            e.kind = KEYBOARD;
            e.frames = 6;
            for (TiXmlElement* k = el->FirstChildElement("key"); k != nullptr; k = k->NextSiblingElement("key")) {
                int ec = inputEventStringToCode(str(k, "code").c_str());
                if (ec <= 0) continue;
                e.keys.push_back(Key{ ec, attr(k, "x"), attr(k, "y"), attr(k, "width"), attr(k, "height") });
            }
        }
        else {
            continue;
        }
        page.elements.push_back(e);
    }
}

void load()
{
    loaded = true;
    const PlatformPaths* paths = platformPaths();
    std::string dir = std::string(paths ? paths->dataDir : "") + "/Keyboard Config/Theme";
    std::string file = dir + "/theme.xml";
    TiXmlDocument doc(file.c_str());
    if (!doc.LoadFile()) {
        theError = file + ": " + (doc.ErrorDesc() ? doc.ErrorDesc() : "cannot be read");
        return;
    }
    TiXmlElement* window = doc.RootElement();
    if (window != nullptr && std::strcmp(window->Value(), "window") != 0) {
        window = window->FirstChildElement("window");
    }
    if (window == nullptr) {
        theError = file + ": no window";
        return;
    }
    for (TiXmlElement* p = window->FirstChildElement("page"); p != nullptr; p = p->NextSiblingElement("page")) {
        Page page;
        page.name = str(p, "name");
        page.width = attr(p, "width", 500);
        page.height = attr(p, "height", 330) - TOP_STRIP;
        addElements(page, p, dir, 0, -TOP_STRIP, 0, 0);
        thePages.push_back(page);
    }
}

}

const std::vector<Page>& pages()
{
    if (!loaded) load();
    return thePages;
}

const std::string& error()
{
    pages();
    return theError;
}

int pageIndex(const std::string& name)
{
    const std::vector<Page>& p = pages();
    for (size_t i = 0; i < p.size(); i++) {
        if (p[i].name == name) return (int)i;
    }
    return -1;
}

bool visible(const Element& e)
{
    return e.port == 0 || (int)joystickPortGetType(e.port - 1) == e.portType;
}

std::string text(const Element& e)
{
    const char* s = "";
    if      (e.id == "lang-kbd-selkey")    s = langKeyconfigSelectedKey();
    else if (e.id == "lang-kbd-mappedto")  s = langKeyconfigMappedTo();
    else if (e.id == "lang-kbd-mapscheme") s = langKeyconfigMappingScheme();
    else if (e.id == "text-selectedkey")   s = archGetSelectedKey();
    else if (e.id == "text-mappedkey")     s = archGetMappedKey();
    else if (e.id == "text-joyport1")      s = joystickPortGetDescription(joystickPortGetType(0), 1);
    else if (e.id == "text-joyport2")      s = joystickPortGetDescription(joystickPortGetType(1), 1);
    return s ? s : "";
}

int keyFrame(int ec, bool hover)
{
    bool pushed = platformKeymapPressed(ec) || platformKeymapSelected() == ec;
    int frame = pushed ? FRAME_PUSHED : hover ? FRAME_HOVER : FRAME_NORMAL;
    if (!platformKeymapIsBound(ec)) frame += FRAME_UNBOUND;
    return frame;
}

int pageTable(const Page& page)
{
    if (page.name == "joystick1") return 1;
    if (page.name == "joystick2") return 2;
    return 0;
}

}
