/*****************************************************************************
** blueMSX+ native port - the frontends' own texts in the language of the UI
**
** blueMSX's language files hold the texts the Windows version has. What the
** native frontends add (the debugger, the CRT controls, dialogs of their
** own...) is written in English and wrapped in tx(): tx("Close") gives the
** text in the language chosen, or the English one when it has none.
** Translations live in Text/<language>.inc, keyed by the English text.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#ifndef FRONTEND_TEXT_H
#define FRONTEND_TEXT_H

#ifdef __cplusplus
extern "C" {
#endif

/* english, as UTF-8, in the current UI language (langGetLanguage()). */
const char* tx(const char* english);

#ifdef __cplusplus
}
#endif

#endif
