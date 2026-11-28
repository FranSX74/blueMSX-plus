/*****************************************************************************
** blueMSX+ native port - the frontends' own texts in the language of the UI
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#include "FrontendText.h"

extern "C" {
#include "Language.h"
}

#include <cstring>
#include <mutex>
#include <string_view>
#include <unordered_map>

namespace {

struct Pair { const char* english; const char* text; };

const Pair swedish[]     = {
#include "Text/Swedish.inc"
{ NULL, NULL } };
const Pair japanese[]    = {
#include "Text/Japanese.inc"
{ NULL, NULL } };
const Pair portuguese[]  = {
#include "Text/Portuguese.inc"
{ NULL, NULL } };
const Pair french[]      = {
#include "Text/French.inc"
{ NULL, NULL } };
const Pair dutch[]       = {
#include "Text/Dutch.inc"
{ NULL, NULL } };
const Pair spanish[]     = {
#include "Text/Spanish.inc"
{ NULL, NULL } };
const Pair italian[]     = {
#include "Text/Italian.inc"
{ NULL, NULL } };
const Pair finnish[]     = {
#include "Text/Finnish.inc"
{ NULL, NULL } };
const Pair korean[]      = {
#include "Text/Korean.inc"
{ NULL, NULL } };
const Pair german[]      = {
#include "Text/German.inc"
{ NULL, NULL } };
const Pair polish[]      = {
#include "Text/Polish.inc"
{ NULL, NULL } };
const Pair chineseSimp[] = {
#include "Text/ChineseSimplified.inc"
{ NULL, NULL } };
const Pair chineseTrad[] = {
#include "Text/ChineseTraditional.inc"
{ NULL, NULL } };
const Pair russian[]     = {
#include "Text/Russian.inc"
{ NULL, NULL } };
const Pair catalan[]     = {
#include "Text/Catalan.inc"
{ NULL, NULL } };

const Pair* table(int language)
{
    switch (language) {
    case EMU_LANG_SWEDISH:     return swedish;
    case EMU_LANG_JAPANESE:    return japanese;
    case EMU_LANG_PORTUGUESE:  return portuguese;
    case EMU_LANG_FRENCH:      return french;
    case EMU_LANG_DUTCH:       return dutch;
    case EMU_LANG_SPANISH:     return spanish;
    case EMU_LANG_ITALIAN:     return italian;
    case EMU_LANG_FINNISH:     return finnish;
    case EMU_LANG_KOREAN:      return korean;
    case EMU_LANG_GERMAN:      return german;
    case EMU_LANG_POLISH:      return polish;
    case EMU_LANG_CHINESESIMP: return chineseSimp;
    case EMU_LANG_CHINESETRAD: return chineseTrad;
    case EMU_LANG_RUSSIAN:     return russian;
    case EMU_LANG_CATALAN:     return catalan;
    default:                   return NULL;
    }
}

std::mutex lock;
int built = -2;
std::unordered_map<std::string_view, const char*> texts;

}

const char* tx(const char* english)
{
    if (english == NULL) return "";
    int language = langGetLanguage();
    std::lock_guard<std::mutex> guard(lock);
    if (language != built) {
        texts.clear();
        for (const Pair* p = table(language); p != NULL && p->english != NULL; p++) {
            if (p->text[0]) texts.emplace(p->english, p->text);
        }
        built = language;
    }
    auto it = texts.find(english);
    return it == texts.end() ? english : it->second;
}
