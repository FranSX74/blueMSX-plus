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
/* The frontend's own SDL window, parent of the tool windows. */
void toolHostSetMainWindow(SDL_Window* window);
/* At exit: the windows close and their places are kept in the properties. */
void toolHostShutdown(void);
/* The next frame of the newest tool window, saved as BMP (test harness). */
void toolHostSnapshot(const char* path);
/* A left click at logical x, y of the newest tool window (test harness). */
void toolHostTestClick(float x, float y);

/* After the frontend's window shows: what was open at the last exit opens again. */
void toolHostStart(void);
/* The frontend has a deck of its own: toolHostStart leaves the tool host's closed. */
void toolHostSetOwnDeck(int own);

/* A monospaced TrueType font in memory for the tools' figures, kept alive
** by the caller; call before toolHostStart. NULL: a system font. */
void toolHostSetMonoFont(const void* data, int size);
/* Asks whether a modal dialog of the frontend is open. */
void toolHostSetModalQuery(int (*query)(void));
/* Makes the frontend's own OpenGL context current again after a tool window
** drew with SDL's OpenGL renderer in the same thread (QblueMSX). */
void toolHostSetGlRestore(void (*restore)(void));
/* Around SDL renderer calls made outside the tool windows' drawing. */
void toolHostGlEnter(void);
void toolHostGlLeave(void);

/* The tools, as the Windows menu opens them. */
void toolHostShowDetailedMixer(void);
void toolHostShowVdpViewer(void);
void toolHostToggleControlDeck(void);
int  toolHostControlDeckOpen(void);

#ifdef __cplusplus
}
#endif

#endif
