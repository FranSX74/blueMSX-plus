/*****************************************************************************
** blueMSX+ native port - the tempo of the music the sound chips play
** (see MidiTempo.hh)
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#include "MidiTempo.hh"

#include <algorithm>
#include <cmath>
#include <vector>
#ifdef TEMPO_DEBUG
#include <cstdio>
#endif

namespace {

constexpr double WINDOW = 12.0;         /* seconds analysed */
constexpr double MIN_SPAN = 5.0;        /* of music before a first estimate */
constexpr double BAR_WINDOW = 16.0;
constexpr double SILENCE = 2.0;         /* no notes for this long: unlocked */
constexpr double KEEP = 20.0;
constexpr double BIN = 0.01;
constexpr double MIN_BEAT = 0.30;       /* 200 BPM */
constexpr double MAX_BEAT = 1.00;       /* 60 BPM */
constexpr double FIT_TOLERANCE = 0.035;
constexpr double GRID_TOLERANCE = 0.010;  /* the notes come on frames, to 5 ms */
constexpr double FRAGMENT = 0.050;        /* closer notes of a voice: ornaments */
constexpr double TRILL = 0.300;           /* a voice going back and forth: a trill */
constexpr double GOOD_VOICE = 0.6;        /* a voice on the grid; the others play free */
/* The drums and the bass mark the beat best (in PSG music above all, the
** bass is simple and steady): they weigh more than the melody. */
constexpr double DRUM_ROLE = 2.0;
constexpr double BASS_ROLE = 2.5;
constexpr double BASS_PITCH = 60.0;       /* the bass is under middle C */
constexpr double BEAT_TOLERANCE = 0.035;

/* To lock, and to stay locked. */
constexpr double LOCK_ON_GRID = 0.85;
constexpr double LOCK_COVERAGE = 0.6;
constexpr double LOCK_VOICES = 0.5;     /* share of the voices on the grid */
constexpr double KEEP_ON_GRID = 0.75;
constexpr double KEEP_COVERAGE = 0.4;
constexpr int    KEEP_MISSES = 4;


/* Tempos near 150 BPM are the likely ones (an octave away: 0.6): game
** music is fast, and 150 is 24 frames a beat at 60 Hz. */
double prior(double beat)
{
    double octaves = std::log2(60.0 / beat / 150.0);
    return std::exp(-0.5 * octaves * octaves);
}

}

void TempoTracker::reset()
{
    onsets.clear();
    voiceState.clear();
    isLocked = false;
    barBeats = 4;
    agree = 0;
    misses = 0;
}

void TempoTracker::note(double time, int voice, uint8_t note, uint8_t velocity, bool drum)
{
    float v = velocity / 127.0f;
    if (v <= 0.0f || voice < 0 || voice > 255) return;
    if (size_t(voice) >= voiceState.size()) voiceState.resize(voice + 1);
    VoiceState& vs = voiceState[voice];
    bool fragment = vs.time >= 0.0 && time - vs.time < FRAGMENT;
    bool trill = !drum && vs.before >= 0 && note == vs.before && std::abs(note - vs.note) <= 2 &&
                 time - vs.beforeTime < TRILL;
    vs.before = vs.note;
    vs.beforeTime = vs.time;
    vs.note = note;
    vs.time = time;
    if (fragment || trill) return;
    bool kick = drum && (note == 35 || note == 36);
    float weight = drum ? 1.5f * v : v;
    float accent = drum ? (kick ? 3.0f : 1.0f) * v : (note < 52 ? 1.5f : 0.5f) * v;
    onsets.push_back({ time, weight, accent, voice, note, drum });
}

long TempoTracker::nextDownbeat(double time) const
{
    long n = long(std::ceil((time - origin) / period));
    long bar = barBeats;
    long r = ((n % bar) + bar) % bar;
    return r == 0 ? n : n + (bar - r);
}

/* A grid of beats from nothing; again without the voices that turn out
** to play free of it (trills, effects on their own timer). */
bool TempoTracker::estimate(double now, Grid& g) const
{
    g.good.assign(voiceState.size(), 1);
    if (!estimatePass(now, g)) return false;
    if (std::all_of(g.good.begin(), g.good.end(), [](char c) { return c != 0; })) return true;
    Grid again = g;
    if (!estimatePass(now, again)) return true;
    if (again.onGrid > g.onGrid) g = again;
    return true;
}

/* Autocorrelation of the onsets of the good voices of `g`, every voice
** with the same weight, then phase and fit. */
bool TempoTracker::estimatePass(double now, Grid& g) const
{
    double start = now - WINDOW;
    double first = -1.0;
    int count = 0;
    std::vector<int> perVoice(voiceState.size(), 0);
    for (const auto& o : onsets) {
        if (o.time < start || !g.good[o.voice]) continue;
        if (first < 0) first = o.time;
        ++count;
        ++perVoice[o.voice];
    }
    if (count < 16 || now - first < MIN_SPAN) return false;

    const int n = int(WINDOW / BIN);
    std::vector<double> e(n, 0.0);
    for (const auto& o : onsets) {
        int i = int((o.time - start) / BIN);
        if (i >= 0 && i < n && g.good[o.voice]) e[i] += weightOf(o) / std::sqrt(double(perVoice[o.voice]));
    }
    /* a frame of tolerance: a gaussian of 15 ms */
    std::vector<double> s(n, 0.0);
    static const double kernel[9] = { 0.03, 0.14, 0.41, 0.80, 1.0, 0.80, 0.41, 0.14, 0.03 };
    for (int i = 0; i < n; ++i) {
        if (e[i] == 0.0) continue;
        for (int k = -4; k <= 4; ++k) {
            if (i + k >= 0 && i + k < n) s[i + k] += e[i] * kernel[k + 4];
        }
    }

    const int minLag = int(MIN_BEAT / BIN), maxLag = int(MAX_BEAT / BIN);
    /* the score below reads up to 4 * (maxLag + 1) */
    std::vector<double> r(4 * (maxLag + 1) + 1, 0.0);
    for (int lag = 1; lag < int(r.size()) && lag < n; ++lag) {
        double sum = 0.0;
        for (int i = 0; i + lag < n; ++i) sum += s[i] * s[i + lag];
        r[lag] = sum / (n - lag);
    }
    std::vector<double> score(maxLag + 2, 0.0);
    for (int lag = minLag; lag <= maxLag + 1; ++lag) {
        double comb = r[lag] + r[2 * lag] / 2 + r[3 * lag] / 3 + r[4 * lag] / 4;
        score[lag] = comb * prior(lag * BIN);
    }
    /* The highest peaks, each taken through phase, fit and quality: the
    ** first one is often a beat and a half, or two thirds of one. */
    std::vector<int> peaks;
    for (int lag = minLag + 1; lag <= maxLag; ++lag) {
        if (score[lag] > 0.0 && score[lag] >= score[lag - 1] && score[lag] > score[lag + 1]) peaks.push_back(lag);
    }
    std::sort(peaks.begin(), peaks.end(), [&](int x, int y) { return score[x] > score[y]; });
    if (peaks.size() > 5) peaks.resize(5);

    const std::vector<char> mask = g.good;
    Grid best = g;
    bool found = false;
    double bestValue = -1.0;
    for (int peak : peaks) {
        double lag = peak;
        double a = score[peak - 1], b = score[peak], c = score[peak + 1];
        if (a - 2 * b + c < 0.0) lag += 0.5 * (a - c) / (a - 2 * b + c);

        /* the phase with the most onsets on the beats */
        double bestPhase = 0.0, bestSum = -1.0;
        for (int p = 0; p < int(std::ceil(lag)); ++p) {
            double sum = 0.0;
            for (double x = p; x < n - 1; x += lag) {
                int i = int(x);
                double f = x - i;
                sum += s[i] * (1 - f) + s[i + 1] * f;
            }
            if (sum > bestSum) { bestSum = sum; bestPhase = p; }
        }
        Grid c2 = g;
        c2.good = mask;
        c2.origin = start + bestPhase * BIN;
        c2.period = lag * BIN;
        if (!refit(now, c2)) continue;
        if (c2.coverage < LOCK_COVERAGE) continue;
        double value = score[peak] * c2.onGrid * c2.onGrid * c2.goodVoices;
        if (value > bestValue) {
            bestValue = value;
            best = c2;
            found = true;
        }
    }
    if (found) g = best;
    return found;
}

/* The least squares line through the onsets on the beats of `g`, keeping
** the numbers of the beats. */
bool TempoTracker::refit(double now, Grid& g) const
{
    double start = now - WINDOW;
    for (int iteration = 0; iteration < 3; ++iteration) {
        double sw = 0, sn = 0, st = 0, snn = 0, snt = 0;
        double nMin = 1e18, nMax = -1e18;
        int points = 0;
        for (const auto& o : onsets) {
            if (o.time < start || !g.good[o.voice]) continue;
            double n = std::round((o.time - g.origin) / g.period);
            double d = o.time - (g.origin + n * g.period);
            if (std::fabs(d) > FIT_TOLERANCE) continue;
            double w = weightOf(o);
            sw += w; sn += w * n; st += w * o.time; snn += w * n * n; snt += w * n * o.time;
            nMin = std::min(nMin, n);
            nMax = std::max(nMax, n);
            ++points;
        }
        if (points < 8 || nMax - nMin < 4) return false;
        double det = sw * snn - sn * sn;
        if (det <= 0.0) return false;
        double period = (sw * snt - sn * st) / det;
        double origin = (st - period * sn) / sw;
        if (std::fabs(period / g.period - 1.0) > 0.05) return false;
        g.period = period;
        g.origin = origin;
    }
    quality(now, g);
    return true;
}

void TempoTracker::quality(double now, Grid& g) const
{
    double start = now - WINDOW;
    /* Every voice: the share of its onsets on the beats divided in k, above
    ** what onsets at random would give, for the division that suits it
    ** best. A voice may play a frame or two after the others (the driver
    ** updates it later): it is measured from its own mean offset. */
    static const int divisions[] = { 1, 2, 3, 4, 6, 8 };
    size_t voices = voiceState.size();
    std::vector<double> score(voices, 0.0), total(voices, 0.0);
    for (int k : divisions) {
        double step = g.period / k;
        double chance = 2 * GRID_TOLERANCE / step;
        if (chance >= 0.6) continue;
        auto residual = [&](const Onset& o) {
            double x = (o.time - g.origin) / step;
            return (x - std::round(x)) * step;
        };
        std::vector<double> sum(voices, 0.0), weight(voices, 0.0), on(voices, 0.0), all(voices, 0.0);
        for (const auto& o : onsets) {
            if (o.time < start) continue;
            double d = residual(o);
            if (std::fabs(d) < FIT_TOLERANCE) { sum[o.voice] += o.weight * d; weight[o.voice] += o.weight; }
        }
        for (const auto& o : onsets) {
            if (o.time < start) continue;
            double offset = weight[o.voice] > 0 ? sum[o.voice] / weight[o.voice] : 0.0;
            all[o.voice] += o.weight;
            if (std::fabs(residual(o) - offset) < GRID_TOLERANCE) on[o.voice] += o.weight;
        }
        for (size_t v = 0; v < voices; ++v) {
            if (all[v] <= 0) continue;
            score[v] = std::max(score[v], (on[v] / all[v] - chance) / (1 - chance));
            total[v] = all[v];
        }
    }
    /* The voices with few onsets say little: they count as on the grid. */
    double weighted = 0, weights = 0;
    int active = 0, good = 0;
    g.good.assign(voices, 1);
    for (size_t v = 0; v < voices; ++v) {
        if (total[v] <= 0) continue;
        int onsetsOfVoice = 0;
        for (const auto& o : onsets) onsetsOfVoice += o.time >= start && size_t(o.voice) == v;
        if (onsetsOfVoice < 4) continue;
        ++active;
        if (score[v] < GOOD_VOICE) { g.good[v] = 0; continue; }
        ++good;
        weighted += score[v] * total[v] * role[v];
        weights += total[v] * role[v];
    }
    g.onGrid = weights > 0 ? weighted / weights : 0.0;
    g.goodVoices = active > 0 ? double(good) / active : 0.0;

    /* the beats of the last 8 seconds that have an onset of a good voice */
    long first = long(std::ceil((now - 8.0 - g.origin) / g.period));
    long last = long(std::floor((now - g.origin) / g.period));
    int beats = 0, hit = 0;
    size_t j = 0;
    for (long n = first; n <= last; ++n) {
        double t = g.origin + n * g.period;
        while (j < onsets.size() && onsets[j].time < t - BEAT_TOLERANCE) ++j;
        ++beats;
        for (size_t k = j; k < onsets.size() && onsets[k].time <= t + BEAT_TOLERANCE; ++k) {
            if (g.good[onsets[k].voice]) { ++hit; break; }
        }
    }
    g.coverage = beats > 0 ? double(hit) / beats : 0.0;
}

/* 3 or 4 beats, from the accents, and the downbeat becomes beat 0. */
void TempoTracker::decideBar(double now)
{
    long first = long(std::ceil((now - BAR_WINDOW - origin) / period));
    long last = long(std::floor((now - origin) / period));
    std::vector<double> accent;
    size_t j = 0;
    for (long n = first; n <= last; ++n) {
        double t = origin + n * period;
        double sum = 0.0;
        while (j < onsets.size() && onsets[j].time < t - BEAT_TOLERANCE) ++j;
        for (size_t k = j; k < onsets.size() && onsets[k].time <= t + BEAT_TOLERANCE; ++k) {
            if (size_t(onsets[k].voice) >= good.size() || good[onsets[k].voice]) sum += onsets[k].accent;
        }
        accent.push_back(sum);
    }
    auto contrast = [&](int bar, int& downbeat) {
        std::vector<double> sum(bar, 0.0);
        std::vector<int> count(bar, 0);
        double all = 0.0;
        for (size_t i = 0; i < accent.size(); ++i) {
            int r = int(((first + long(i)) % bar + bar) % bar);
            sum[r] += accent[i];
            ++count[r];
            all += accent[i];
        }
        if (all <= 0.0) { downbeat = 0; return 0.0; }
        double mean = all / accent.size();
        double top = -1.0;
        for (int r = 0; r < bar; ++r) {
            double m = count[r] ? sum[r] / count[r] : 0.0;
            if (m > top) { top = m; downbeat = r; }
        }
        return (top - mean) / mean;
    };
    int down3 = 0, down4 = 0;
    double c3 = contrast(3, down3);
    double c4 = contrast(4, down4);
    bool ternary = c3 > 0.25 && c3 > 1.3 * c4;
    barBeats = ternary ? 3 : 4;
    origin += (ternary ? down3 : down4) * period;
}

/* The drums, and the melodic voice with the lowest notes if they are low:
** the bass. */
void TempoTracker::findRoles(double now)
{
    size_t voices = voiceState.size();
    role.assign(voices, 1.0);
    std::vector<double> pitch(voices, 0.0);
    std::vector<int> count(voices, 0);
    std::vector<char> drums(voices, 0);
    for (const auto& o : onsets) {
        if (o.time < now - WINDOW) continue;
        pitch[o.voice] += o.note;
        ++count[o.voice];
        drums[o.voice] |= o.drum;
    }
    int bass = -1;
    for (size_t v = 0; v < voices; ++v) {
        if (count[v] == 0) continue;
        if (drums[v]) { role[v] = DRUM_ROLE; continue; }
        if (count[v] < 4) continue;
        pitch[v] /= count[v];
        if (pitch[v] < BASS_PITCH && (bass < 0 || pitch[v] < pitch[bass])) bass = int(v);
    }
    if (bass >= 0) role[bass] = BASS_ROLE;
}

void TempoTracker::update(double now)
{
    while (!onsets.empty() && onsets.front().time < now - KEEP) onsets.pop_front();
    findRoles(now);
    if (onsets.empty() || onsets.back().time < now - SILENCE) {
        isLocked = false;
        agree = 0;
        return;
    }
    if (isLocked) {
        Grid g = { origin, period, 0, 0, 0, good };
        g.good.resize(voiceState.size(), 1);
        if (refit(now, g) && g.onGrid >= KEEP_ON_GRID && g.coverage >= KEEP_COVERAGE &&
            g.goodVoices >= LOCK_VOICES) {
            origin = g.origin;
            period = g.period;
            good = g.good;
            misses = 0;
        }
        else if (++misses >= KEEP_MISSES) {
            isLocked = false;
            agree = 0;
        }
        return;
    }
    Grid g = {};
    bool ok = estimate(now, g);
#ifdef TEMPO_DEBUG
    if (ok) fprintf(stderr, "    %6.1f est %6.2f BPM grid %.2f cov %.2f voices %.2f\n", now, 60 / g.period, g.onGrid, g.coverage, g.goodVoices);
    else fprintf(stderr, "    %6.1f est failed\n", now);
#endif
    if (!ok || g.onGrid < LOCK_ON_GRID || g.coverage < LOCK_COVERAGE || g.goodVoices < LOCK_VOICES) {
        agree = 0;
        return;
    }
    agree = (agree > 0 && std::fabs(g.period / candidate.period - 1.0) < 0.02) ? agree + 1 : 1;
    candidate = g;
    if (agree >= 2) {
        isLocked = true;
        origin = g.origin;
        period = g.period;
        good = g.good;
        misses = 0;
        decideBar(now);
    }
}
