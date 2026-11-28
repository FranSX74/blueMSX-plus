/*****************************************************************************
** blueMSX+ native port - the windows of the ImGui tools (Detailed Mixer,
** VDP Viewer, Control Deck), shared by QblueMSX and blueMSX-ImGui
**
** The tools are Hesoten's Windows ones, unchanged; they ask for windows
** through Win32/ImGui/ImGuiWindow.h. Here each is an SDL window with its own
** renderer and ImGui context. The frontend's loop hands over SDL events and
** asks for frames.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#ifndef TOOL_HOST_H
#define TOOL_HOST_H

#include <SDL3/SDL.h>

#ifdef __cplusplus
extern "C" {
#endif

/* An event of a tool window is used, and true returned. */
int  toolHostEvent(const SDL_Event* ev);
/* Draws the open tool windows, at most at 60 frames a second. */
void toolHostFrame(void);
int  toolHostAnyOpen(void);
/* At exit: the windows close and their places are kept in the properties. */
void toolHostShutdown(void);
/* The next frame of the newest tool window, saved as BMP (test harness). */
void toolHostSnapshot(const char* path);
/* A left click at logical x, y of the newest tool window (test harness). */
void toolHostTestClick(float x, float y);

/* The tools, as the Windows menu opens them. */
void toolHostShowDetailedMixer(void);

#ifdef __cplusplus
}
#endif

#endif
