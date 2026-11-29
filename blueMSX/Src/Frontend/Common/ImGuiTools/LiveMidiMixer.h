/*****************************************************************************
** blueMSX+ native port - the Live MIDI Mixer
**
** The voices of the sound chips as the live MIDI output sends them: a
** level, mute and solo per voice, the chip's channel volume, what each
** voice plays and the MIDI clock. Drawn like Hesoten's Detailed Mixer.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#ifndef LIVE_MIDI_MIXER_H
#define LIVE_MIDI_MIXER_H

#ifdef __cplusplus
extern "C" {
#endif

/* Open the window, or bring it to the front. */
void liveMidiMixerShow(void);

#ifdef __cplusplus
}
#endif

#endif
