/*****************************************************************************
** blueMSX+ native port - the Trace Logger, shared by QblueMSX and blueMSX-ImGui
**
** What the Windows TraceWindow plugin (Sdk/Plugins/TraceWindow) keeps: the
** text a program sends with asMSX's debug command (LD D,D then JR over the
** text), from start-up on, the last 32000 characters or so, and optionally
** every line into a file.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#ifndef TRACE_LOG_H
#define TRACE_LOG_H

#include <cstdint>
#include <functional>
#include <string>

namespace tracelog {

/* At start-up, so nothing sent before the window opens is lost. notify comes
** from the emulation thread, at most once until text() is read again. */
void start(std::function<void()> notify);
void stop();

/* The kept text, and a count that moves whenever it changes. */
std::string text(uint64_t* generation = nullptr);
void clear();

bool logging();
bool logTo(const std::string& path);    /* false when it cannot be opened */
void stopLogging();

/* The window's texts in the emulator's language (the plugin's translations). */
struct Text {
    const char *caption, *logToFile, *stopLogToFile, *file, *exit, *edit, *selectAll,
               *copy, *clearWindow, *openLogFile;
};
const Text& labels();

}

#endif
