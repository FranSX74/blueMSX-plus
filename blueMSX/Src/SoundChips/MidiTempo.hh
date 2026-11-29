/*****************************************************************************
** blueMSX+ native port - the tempo of the music the sound chips play
**
** For the MIDI clock of the live output: a synth or an arranger keyboard
** follows the MSX music. The notes the converters make (MidiConvert) come
** in as onsets; every half second the last seconds are analysed:
**
**  - the beat period, from the autocorrelation of the onsets (with its
**    multiples, and a preference for tempos near 150 BPM);
**  - its phase, and then a least squares fit of the onsets that fall on
**    the beats, which gives the period to the millisecond (game music
**    moves in whole frames, or in a fixed fraction of them);
**  - the bar, 3 or 4 beats, from the accents (drums, bass) on every beat.
**
** It locks when the grid explains the music for two analyses in a row,
** and lets go when it does not any more, or after a silence. Once locked
** the beats keep their numbers, so the clock that follows them can be
** corrected without jumps.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#ifndef MIDI_TEMPO_HH
#define MIDI_TEMPO_HH

#include <cstdint>
#include <deque>
#include <vector>

class TempoTracker {
public:
    /* Times in seconds, any origin, never going back. */
    void reset();
    /* `voice`: a number per chip voice (the drums of a chip are one). */
    void note(double time, int voice, uint8_t note, uint8_t velocity, bool drum);
    /* Analyse what came until `now`; call it every ANALYSIS_PERIOD. */
    void update(double now);

    static constexpr double ANALYSIS_PERIOD = 0.5;

    bool   locked() const { return isLocked; }
    double beatPeriod() const { return period; }    /* seconds */
    double bpm() const { return 60.0 / period; }
    int    beatsPerBar() const { return barBeats; }
    /* The time of beat n (beat 0 is a downbeat). */
    double beatTime(double n) const { return origin + n * period; }
    /* The beat number of the first downbeat at or after `time`. */
    long   nextDownbeat(double time) const;

private:
    struct Onset {
        double time;
        float  weight;      /* how much it marks the beat */
        float  accent;      /* how much it marks the bar */
        int    voice;
        uint8_t note;
        bool   drum;
    };
    struct Grid {
        double origin;
        double period;
        double onGrid;      /* share of the weight on the grid (to 1/4 or 1/3 beat) */
        double coverage;    /* share of the recent beats with an onset */
        double goodVoices;  /* share of the voices on the grid */
        std::vector<char> good;     /* per voice: on the grid */
    };
    struct VoiceState {
        double time = -1.0, beforeTime = -1.0;
        int    note = -1, before = -1;
    };

    bool estimate(double now, Grid& g) const;
    bool estimatePass(double now, Grid& g) const;
    bool refit(double now, Grid& g) const;
    void quality(double now, Grid& g) const;
    void decideBar(double now);
    void findRoles(double now);
    double weightOf(const Onset& o) const { return o.weight * role[o.voice]; }

    std::deque<Onset> onsets;
    std::vector<VoiceState> voiceState;
    std::vector<char> good;     /* the voices the locked grid follows */
    std::vector<double> role;   /* per voice: the drums and the bass count more */
    bool   isLocked = false;
    double origin = 0.0;
    double period = 0.5;
    int    barBeats = 4;
    int    agree = 0;       /* analyses in a row with the same candidate */
    int    misses = 0;      /* locked analyses in a row that did not fit */
    Grid   candidate = {};
};

#endif
