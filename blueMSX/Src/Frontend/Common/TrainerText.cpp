/*****************************************************************************
** blueMSX+ native port - the Trainer's texts
**
** The Windows plugin's own translations (Sdk/Plugins/Trainer/Language*.h),
** used as they are. Its ToolInterface.h pulls in <windows.h> only for the
** LanguageId it needs, which is declared here instead; the ids are the
** emulator's EMU_LANG_* ones.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#include <stdlib.h>

/* In a namespace of its own: the Trace Logger's texts have a class Language too. */
namespace trainerlang {

#define TOOL_INTERFACE_H
typedef enum {
    LID_ENGLISH = 0, LID_SWEDISH = 1, LID_JAPANESE = 2, LID_PORTUGUESE = 3, LID_FRENCH = 4,
    LID_DUTCH = 5, LID_SPANISH = 6, LID_ITALIAN = 7, LID_FINNISH = 8, LID_KOREAN = 9,
    LID_GERMAN = 10, LID_POLISH = 11, LID_CHINESESIMP = 12, LID_CHINESETRAD = 13,
    LID_RUSSIAN = 14, LID_CATALAN = 15
} LanguageId;

#include "../../../Sdk/Plugins/Trainer/Language.cpp"

}

using trainerlang::Language;
using trainerlang::LanguageId;

#include "TrainerCore.h"

namespace trainer {

const Text& textFor(int languageId)
{
    static Text t;
    static int  current = -2;

    if (languageId != current) {
        current = languageId;
        Language::SetLanguage((LanguageId)(languageId < 0 ? 0 : languageId));
        t = Text{
            Language::trainerCaption, Language::findCheats, Language::activeCheats,
            Language::snapshot, Language::search, Language::undo, Language::addCheat,
            Language::pause, Language::run, Language::address, Language::oldValue,
            Language::newValue, Language::change, Language::truncated,
            Language::displayValueAs, Language::decimal, Language::hexadecimal,
            Language::dataSize, Language::eightBit, Language::sixteenBit,
            Language::compareType, Language::equal, Language::notEqual, Language::lessThan,
            Language::lessOrEqual, Language::greaterThan, Language::greaterOrEqual,
            Language::compareNewValueWith, Language::specificValue, Language::description,
            Language::value, Language::enable, Language::disable, Language::remove,
            Language::removeAll, Language::newCheat, Language::loadCheatCaption,
            Language::saveCheatCaption, Language::cheatFile, Language::ok, Language::cancel
        };
    }
    return t;
}

}
