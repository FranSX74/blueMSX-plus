/*****************************************************************************
** blueMSX+ native port - what the ported tools' Windows pieces ask of the
** tool host beyond ImGuiWindow.h
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#ifndef TOOL_HOST_INTERNAL_H
#define TOOL_HOST_INTERNAL_H

#include <functional>

/* Runs fn once the tool windows' frames are drawn, as a posted message would. */
void toolHostDefer(std::function<void()> fn);

/* A menu at x, y of the tool window being drawn (logical units). */
struct ToolMenuItem {
    const char* label;
    void (*fn)();
};
void toolHostPopupMenu(float x, float y, const ToolMenuItem* items, int count);

/* A modal dialog of the frontend is open: the tools must not act behind it. */
bool toolHostMainBlocked();

#endif
