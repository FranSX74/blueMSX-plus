/*****************************************************************************
** blueMSX+ native port - the Trace Logger, shared by QblueMSX and blueMSX-ImGui
**
** See TraceLog.h. The texts are the TraceWindow plugin's own translations;
** it has none in Spanish, so those few are given here.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#include <stdlib.h>

namespace tracelang {

#define TOOL_INTERFACE_H
typedef enum {
    LID_ENGLISH = 0, LID_SWEDISH = 1, LID_JAPANESE = 2, LID_PORTUGUESE = 3, LID_FRENCH = 4,
    LID_DUTCH = 5, LID_SPANISH = 6, LID_ITALIAN = 7, LID_FINNISH = 8, LID_KOREAN = 9,
    LID_GERMAN = 10, LID_POLISH = 11, LID_CHINESESIMP = 12, LID_CHINESETRAD = 13,
    LID_RUSSIAN = 14, LID_CATALAN = 15
} LanguageId;

#include "../../../Sdk/Plugins/TraceWindow/Language.cpp"

}

#include "TraceLog.h"

extern "C" {
#include "Debugger.h"
#include "Platform.h"
#include "Properties.h"
}

#include <cstdio>
#include <mutex>

namespace tracelog {

namespace {

const size_t KEEP = 32000;
const size_t DROP = 4000;      /* trimmed in steps, at a line start */

struct State {
    std::mutex            lock;
    std::function<void()> notify;
    BlueDebugger*         listener = nullptr;
    std::string           text;
    uint64_t              generation = 0;
    bool                  notified = false;
    FILE*                 file = nullptr;
};

State& st()
{
    static State* s = new State;
    return *s;
}

void onTrace(void*, const char* message)
{
    State& s = st();
    bool wake = false;
    {
        std::lock_guard<std::mutex> l(s.lock);
        s.text += message;
        if (s.text.size() > KEEP) {
            size_t cut = s.text.find('\n', s.text.size() - KEEP + DROP);
            s.text.erase(0, cut == std::string::npos ? s.text.size() - KEEP : cut + 1);
        }
        if (s.file != nullptr) {
            fputs(message, s.file);
            fflush(s.file);
        }
        s.generation++;
        wake = !s.notified;
        s.notified = true;
    }
    if (wake && s.notify) s.notify();
}

void onEvent(void*) {}
void onSetBp(void*, UInt16, UInt16, UInt16) {}

}

void start(std::function<void()> notify)
{
    State& s = st();
    s.notify = std::move(notify);
    if (s.listener == nullptr) {
        s.listener = debuggerCreate(onEvent, onEvent, onEvent, onEvent, onEvent, onTrace, onSetBp, nullptr);
    }
}

void stop()
{
    State& s = st();
    if (s.listener != nullptr) {
        debuggerDestroy(s.listener);
        s.listener = nullptr;
    }
    stopLogging();
    s.notify = nullptr;
}

std::string text(uint64_t* generation)
{
    State& s = st();
    std::lock_guard<std::mutex> l(s.lock);
    s.notified = false;
    if (generation) *generation = s.generation;
    return s.text;
}

void clear()
{
    State& s = st();
    std::lock_guard<std::mutex> l(s.lock);
    s.text.clear();
    s.generation++;
}

bool logging()
{
    State& s = st();
    std::lock_guard<std::mutex> l(s.lock);
    return s.file != nullptr;
}

bool logTo(const std::string& path)
{
    FILE* f = fopen(path.c_str(), "w");
    if (f == nullptr) return false;
    State& s = st();
    std::lock_guard<std::mutex> l(s.lock);
    if (s.file != nullptr) fclose(s.file);
    s.file = f;
    return true;
}

void stopLogging()
{
    State& s = st();
    std::lock_guard<std::mutex> l(s.lock);
    if (s.file != nullptr) fclose(s.file);
    s.file = nullptr;
}

const Text& labels()
{
    using tracelang::Language;
    static Text t;
    static int  current = -2;
    Properties* p = platformGetProperties();
    int id = p ? (int)p->language : 0;

    if (id != current) {
        current = id;
        Language::SetLanguage((tracelang::LanguageId)(id < 0 ? 0 : id));
        t = Text{ Language::traceWindowCaption, Language::menuFileLogToFile, Language::menuFileStopLogToFile,
                  Language::menuFile, Language::menuFileExit, Language::menuEdit, Language::menuEditSelectAll,
                  Language::menuEditCopy, Language::menuEditClearWindow, Language::openWindowCaption };
        if (id == tracelang::LID_SPANISH) {
            t = Text{ "blueMSX+ - Registro de trazas", "Guardar en un fichero", "Dejar de guardar",
                      "Archivo", "Salir", "Edición", "Seleccionar todo", "Copiar", "Limpiar la ventana",
                      "Fichero de registro" };
        }
    }
    return t;
}

}
