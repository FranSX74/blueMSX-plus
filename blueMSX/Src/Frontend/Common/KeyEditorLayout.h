/*****************************************************************************
** blueMSX+ native port - the Controls/Keyboard editor's layout, shared by
** QblueMSX and blueMSX-ImGui
**
** The Windows editor is a theme, "Keyboard Config/Theme/theme.xml": three
** pages (joystick 1, joystick 2, keyboard), each a background with the MSX
** keyboard or the device in the port drawn on it, every key a rectangle. This
** reads that file, so both frontends draw the same pictures in the same places.
** The theme's title strip is left out: the window has its own, so every y is
** 24 less than in the file.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#ifndef KEY_EDITOR_LAYOUT_H
#define KEY_EDITOR_LAYOUT_H

#include <string>
#include <vector>

namespace keyeditor {

enum Kind {
    IMAGE,          /* a picture */
    BUTTON,         /* a picture of frames normal, hover, pushed */
    TEXT,           /* a label on a picture: what it says comes from text() */
    OBJECT,         /* a native control: dropdown-keyconfigs, button-ok, button-cancel */
    KEYBOARD,       /* a picture of six frames with keys on it */
};

/* Frames of a KEYBOARD picture, as the theme's toggle buttons use them. */
enum { FRAME_NORMAL = 0, FRAME_HOVER = 1, FRAME_PUSHED = 2, FRAME_UNBOUND = 3 };

struct Key {
    int ec;
    int x, y, w, h;         /* within the picture's frame */
};

struct Element {
    Kind        kind;
    int         x, y;
    int         w, h;       /* OBJECT only */
    std::string image;      /* full path */
    int         frames;
    std::string id;         /* BUTTON: the action; TEXT: the trigger; OBJECT: the id */
    std::string arg;        /* BUTTON: theme-setpage's page */
    unsigned    color;      /* TEXT: 0xRRGGBB */
    std::vector<Key> keys;
    int         port;       /* shown only when port (1 or 2) holds portType; 0 always */
    int         portType;
};

struct Page {
    std::string name;       /* joystick1, joystick2, keyboard */
    int         width, height;
    std::vector<Element> elements;
};

/* Empty when the theme is missing; error() then says why. */
const std::vector<Page>& pages();
const std::string& error();
int pageIndex(const std::string& name);

bool visible(const Element& e);
/* A TEXT element's words now. */
std::string text(const Element& e);
/* The frame a key is drawn with. */
int keyFrame(int ec, bool hover);

/* The table a page edits: 0 keyboard, 1 and 2 the joystick ports. */
int pageTable(const Page& page);

}

#endif
