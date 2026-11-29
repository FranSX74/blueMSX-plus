/*****************************************************************************
** blueMSX+ native port - the Live MIDI Mixer
**
** One panel per sound chip that the live MIDI output converts (PSG, SCC,
** MSX-MUSIC), one strip per voice: what it plays, its level, mute and solo,
** and the MIDI channel it got. The ALL strip is the chip's channel volume
** (CC 7, the one of Properties > Ports, kept there). The top bar shows the
** MIDI clock. The voice settings last the session (MidiRecorder applies
** them on its next tick, so nothing here stops the emulator).
**
** The look is that of Hesoten's Detailed Mixer (Win32/ImGui/DetailedMixer),
** whose drawing helpers are copied here as they are file local there.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#include "LiveMidiMixer.h"
#include "ImGuiWindow.h"

#include "imgui.h"

extern "C" {
#include "MidiRecorder.h"
#include "Properties.h"
#include "../FrontendText.h"
}

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <map>
#include <string>
#include <vector>

/* Sizes are in pixels at 96 DPI and scaled when drawn. */
#define SEGS        18
#define TRACK_H     trackH     /* the meters and faders take the height there is */
#define TRACK_MIN   100.0f
#define STRIP_W     44.0f
#define STRIP_STEP  46.0f      /* at least; the panels take the width there is */
#define TEMPO_MIN   150.0f     /* the tempo panel, beside MSX-MUSIC */
#define TEMPO_MAX   240.0f
#define ALL_W       72.0f
#define PANEL_GAP   6.0f
#define HEADER_H    27.0f
#define FOOTER_H    8.0f
#define TITLE_X     9.0f
#define TOPBAR_H    32.0f
#define TOP_BTN_H   24.0f
#define TOP_BTN_PAD 20.0f
#define FRAME       3.0f
#define MARGIN      10.0f

/* A strip from its top: name, colour bar, channel, meter and fader, buttons. */
#define BAR_Y       21.0f
#define CHANNEL_Y   26.0f
#define TRACK_Y     46.0f
#define BUTTON_Y    (TRACK_Y + TRACK_H + 6)
#define BUTTON_H    22.0f
#define STRIP_H     (BUTTON_Y + BUTTON_H)
#define WELL_H      (6 + STRIP_H + 6)
#define PANEL_H     (HEADER_H + WELL_H + FOOTER_H)

#define F_TOP       16.0f
#define F_TITLE     20.0f
#define F_HEAD      16.0f
#define F_NAME      17.0f
#define F_BTN       16.0f
#define F_MARK      14.0f
#define F_BPM       46.0f
#define F_METER     24.0f

struct ChipDesc {
    MidiRecChip  kind;
    const char*  title;
    const char*  engine;
    unsigned int color;
    int          voices;     /* the drums included */
    int          drums;      /* their index, or -1 */
};

/* The Detailed Mixer's colours for these chips. */
static const ChipDesc chipDescs[3] = {
    { MIDIREC_PSG,  "PSG",       "AY-3-8910", 0x5fe39a, 4, 3 },
    { MIDIREC_SCC,  "SCC",       "Konami",    0x4cc9ff, 5, -1 },
    { MIDIREC_OPLL, "MSX-MUSIC", "YM2413",    0xff8a65, 10, 9 },
};
#define DRUM_COLOR 0xff6fb5     /* the Detailed Mixer's rhythm */

static float S = 1.0f;
static float trackH = TRACK_MIN;

/* What the meters show: the velocity sounding, falling back slowly, and a
** flash for the notes too short to be seen between two frames. */
static float    shown[3][10];
static unsigned seenHits[3][10];

static inline float px(float v) { return v * S; }
template <class T> static inline T maxOf(T a, T b) { return a > b ? a : b; }
template <class T> static inline T minOf(T a, T b) { return a < b ? a : b; }
template <class T> static inline T clampOf(T v, T lo, T hi) { return v < lo ? lo : v > hi ? hi : v; }

static ImU32 rgb(unsigned int hex, int alpha = 255)
{
    return IM_COL32((hex >> 16) & 0xff, (hex >> 8) & 0xff, hex & 0xff, alpha);
}

/* ---- the Detailed Mixer's drawing ------------------------------------- */

struct Ramp {
    ImU32 edge[SEGS], core[SEGS], glow[SEGS], off[SEGS];
};

static ImU32 hsl(float h, float s, float l, int alpha = 255)
{
    float c = (1 - fabsf(2 * l - 1)) * s;
    float hp = fmodf(h, 360.0f) / 60.0f;
    float x = c * (1 - fabsf(fmodf(hp, 2.0f) - 1));
    float r = 0, g = 0, b = 0;
    if      (hp < 1) { r = c; g = x; }
    else if (hp < 2) { r = x; g = c; }
    else if (hp < 3) { g = c; b = x; }
    else if (hp < 4) { g = x; b = c; }
    else if (hp < 5) { r = x; b = c; }
    else             { r = c; b = x; }
    float m = l - c / 2;
    return IM_COL32((int)((r + m) * 255), (int)((g + m) * 255), (int)((b + m) * 255), alpha);
}

static float hueOf(unsigned int hex)
{
    float r = ((hex >> 16) & 0xff) / 255.0f, g = ((hex >> 8) & 0xff) / 255.0f, b = (hex & 0xff) / 255.0f;
    float mx = maxOf(r, maxOf(g, b)), mn = minOf(r, minOf(g, b)), d = mx - mn, h = 0;
    if (d > 0) {
        h = mx == r ? fmodf((g - b) / d, 6.0f) : mx == g ? (b - r) / d + 2 : (r - g) / d + 4;
    }
    return fmodf(h * 60 + 360, 360.0f);
}

static const Ramp& rampFor(unsigned int hex)
{
    static std::map<unsigned int, Ramp> cache;
    auto it = cache.find(hex);
    if (it != cache.end()) return it->second;
    Ramp& r = cache[hex];
    float h = hueOf(hex);
    for (int k = 0; k < SEGS; k++) {
        float f = k / (float)(SEGS - 1);
        float hue = fmodf(h + 40 - 65 * f + 360, 360.0f);
        float l = 0.46f + 0.28f * f;
        if (k == SEGS - 1) {
            hue = 355;
            l = 0.66f;
        }
        r.edge[k] = hsl(hue, 0.9f, l - 0.10f);
        r.core[k] = hsl(hue, 1.0f, minOf(0.94f, l + 0.22f));
        r.glow[k] = hsl(hue, 1.0f, l, 70);
        r.off[k]  = hsl(hue, 0.28f, 0.17f + 0.05f * f);
    }
    return r;
}

static void drawMeter(ImDrawList* dl, ImVec2 p, float w, unsigned int color, int percent)
{
    const Ramp& r = rampFor(color);
    int lit = (percent * SEGS + 50) / 100;
    float step = px(TRACK_H) / SEGS;
    float h = step - px(1);
    for (int k = 0; k < SEGS; k++) {
        float y1 = p.y + px(TRACK_H) - k * step;
        ImVec2 a(p.x, y1 - h), b(p.x + w, y1);
        if (k < lit) {
            float mid = (a.x + b.x) / 2;
            dl->AddRectFilled(ImVec2(a.x - px(1), a.y - px(1)), ImVec2(b.x + px(1), b.y + px(1)), r.glow[k], px(2));
            dl->AddRectFilledMultiColor(a, ImVec2(mid, b.y), r.edge[k], r.core[k], r.core[k], r.edge[k]);
            dl->AddRectFilledMultiColor(ImVec2(mid, a.y), b, r.core[k], r.edge[k], r.edge[k], r.core[k]);
        }
        else {
            dl->AddRectFilled(a, b, r.off[k], px(1));
        }
    }
}

static float textWidth(const char* s, float size)
{
    return ImGui::GetFont()->CalcTextSizeA(px(size), FLT_MAX, 0, s).x / S;
}

static void text(ImDrawList* dl, ImVec2 p, float size, ImU32 col, const char* s)
{
    dl->AddText(ImGui::GetFont(), px(size), p, col, s);
}

static void textCentered(ImDrawList* dl, float cx, float y, float size, ImU32 col, const char* s)
{
    text(dl, ImVec2(cx - px(textWidth(s, size)) / 2, y), size, col, s);
}

static void panelBody(ImDrawList* dl, ImVec2 a, ImVec2 b)
{
    dl->AddRectFilled(ImVec2(a.x, a.y + px(2)), ImVec2(b.x, b.y + px(2)), IM_COL32(0, 0, 0, 90), px(6));
    dl->AddRectFilled(a, b, rgb(0x444c56), px(6));
    dl->AddRectFilledMultiColor(ImVec2(a.x + px(3), a.y + px(1)), ImVec2(b.x - px(3), a.y + px(70)),
                                rgb(0x6a7380), rgb(0x6a7380), rgb(0x444c56), rgb(0x444c56));
    dl->AddRect(a, b, rgb(0x22272c), px(6));
    dl->AddLine(ImVec2(a.x + px(6), a.y + px(1)), ImVec2(b.x - px(6), a.y + px(1)), IM_COL32(255, 255, 255, 56));
}

static void well(ImDrawList* dl, ImVec2 a, ImVec2 b)
{
    dl->AddRectFilled(a, ImVec2(b.x, b.y + px(1)), IM_COL32(255, 255, 255, 30), px(6));
    dl->AddRectFilled(a, b, rgb(0x23272c), px(6));
    dl->AddRectFilledMultiColor(ImVec2(a.x + px(3), a.y), ImVec2(b.x - px(3), a.y + px(4)),
                                IM_COL32(0, 0, 0, 120), IM_COL32(0, 0, 0, 120), IM_COL32(0, 0, 0, 0), IM_COL32(0, 0, 0, 0));
}

static bool button(ImDrawList* dl, const char* id, const char* label, ImVec2 p, ImVec2 size, float fontSize,
                   bool on, unsigned int onBg, unsigned int onFg, bool enabled = true, bool dim = false)
{
    ImGui::SetCursorScreenPos(p);
    bool clicked = ImGui::InvisibleButton(id, size) && enabled;
    bool hover = enabled && ImGui::IsItemHovered();
    ImVec2 b(p.x + size.x, p.y + size.y);
    if (on) {
        dl->AddRectFilled(p, b, rgb(onBg, dim ? 90 : 255), px(3));
    }
    else {
        unsigned int top = hover ? 0x59626d : 0x4a525c, bottom = hover ? 0x474f59 : 0x3a4048;
        dl->AddRectFilledMultiColor(ImVec2(p.x + px(1), p.y + px(1)), ImVec2(b.x - px(1), b.y - px(1)),
                                    rgb(top), rgb(top), rgb(bottom), rgb(bottom));
    }
    dl->AddRect(p, b, on ? IM_COL32(0, 0, 0, 90) : rgb(0x22272c), px(3));
    textCentered(dl, (p.x + b.x) / 2, p.y + (size.y - px(fontSize)) / 2 - px(1), fontSize,
                 on && !dim ? rgb(onFg) : rgb(enabled ? 0xd5dbe2 : 0x7d8691), label);
    return clicked;
}

static void tipBeside(float left, float right, float y, const char* tip)
{
    ImGuiViewport* vp = ImGui::GetMainViewport();
    ImVec2 pad = ImGui::GetStyle().WindowPadding;
    ImVec2 size = ImGui::CalcTextSize(tip);
    float w = size.x + pad.x * 2, h = size.y + pad.y * 2;
    float x = left - px(8) - w;
    if (x < vp->Pos.x) x = right + px(8);
    x = maxOf(vp->Pos.x, minOf(x, vp->Pos.x + vp->Size.x - w));
    float top = maxOf(vp->Pos.y, minOf(y - h / 2, vp->Pos.y + vp->Size.y - h));
    ImGui::SetNextWindowPos(ImVec2(x, top), ImGuiCond_Always);
    ImGui::SetTooltip("%s", tip);
}

/* A vertical fader over 0..top; a double click sets reset, the wheel steps.
** Returns true when the value changed. */
static bool fader(ImDrawList* dl, const char* id, ImVec2 p, float w, float h, float thumbH, int* value,
                  int top, int reset, const char* tip)
{
    ImGui::SetCursorScreenPos(p);
    ImGui::InvisibleButton(id, ImVec2(w, h));
    static ImGuiID resetHeld = 0;
    ImGuiID item = ImGui::GetItemID();
    int old = *value;
    if (resetHeld == item && !ImGui::IsItemActive()) resetHeld = 0;
    bool ownWheel = ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
    if (ImGui::IsItemActive() && resetHeld != item) {
        float y = ImGui::GetIO().MousePos.y - p.y - thumbH / 2;
        *value = (int)floorf(top * (1.0f - y / (h - thumbH)) + 0.5f);
    }
    if (ImGui::IsItemHovered()) {
        if (ImGui::IsMouseDoubleClicked(0)) {
            *value = reset;
            resetHeld = item;
        }
        float wheel = ImGui::GetIO().MouseWheel;
        if (ownWheel && wheel != 0) *value += wheel > 0 ? 3 : -3;
    }
    *value = maxOf(0, minOf(top, *value));
    float cx = p.x + w / 2;
    dl->AddRectFilled(ImVec2(cx - px(2), p.y), ImVec2(cx + px(2), p.y + h), rgb(0x0e1012), px(2));
    dl->AddRect(ImVec2(cx - px(2), p.y), ImVec2(cx + px(2), p.y + h), rgb(0x3a4048), px(2));
    float ty = p.y + (1.0f - *value / (float)top) * (h - thumbH);
    dl->AddRectFilled(ImVec2(p.x, ty + px(1)), ImVec2(p.x + w, ty + thumbH + px(2)), IM_COL32(0, 0, 0, 160), px(2));
    dl->AddRectFilled(ImVec2(p.x, ty), ImVec2(p.x + w, ty + thumbH), rgb(0xb4bcc6), px(2));
    for (float ly = ty + px(1); ly < ty + thumbH - px(1); ly += px(3)) {
        dl->AddRectFilled(ImVec2(p.x + px(1), ly), ImVec2(p.x + w - px(1), ly + px(2)), rgb(0xf1f4f7));
    }
    dl->AddRect(ImVec2(p.x, ty), ImVec2(p.x + w, ty + thumbH), rgb(0x6c7480), px(2));
    if (ImGui::IsItemHovered() || ImGui::IsItemActive()) {
        tipBeside(p.x, p.x + w, ty + thumbH / 2, tip);
    }
    return *value != old;
}

/* ---- the mixer -------------------------------------------------------- */

static unsigned allBits(const ChipDesc& c) { return (1u << c.voices) - 1; }

static bool anySolo()
{
    for (const ChipDesc& c : chipDescs) {
        if (midiRecGetSolo(c.kind)) return true;
    }
    return false;
}

static void voiceName(const ChipDesc& c, int v, char* buf, size_t size)
{
    if (v == c.drums) snprintf(buf, size, "%s", c.kind == MIDIREC_PSG ? tx("Noise") : tx("Rhythm"));
    else if (c.kind == MIDIREC_PSG) snprintf(buf, size, "%c", 'A' + v);
    else snprintf(buf, size, "%d", v + 1);
}

static void voiceStrip(ImDrawList* dl, const ChipDesc& c, int v, const MidiRecVoice* info, bool here, ImVec2 p)
{
    int k = (int)(&c - chipDescs);
    unsigned bit = 1u << v;
    bool mute = (midiRecGetMuted(c.kind) & bit) != 0;
    bool solo = (midiRecGetSolo(c.kind) & bit) != 0;
    bool silenced = mute || (anySolo() && !solo);
    unsigned color = v == c.drums ? DRUM_COLOR : c.color;
    int alpha = !here ? 80 : silenced ? 130 : 255;
    float cx = p.x + px(STRIP_W) / 2;
    char buf[96];

    ImGui::PushID(v);
    voiceName(c, v, buf, sizeof(buf));
    float nameSize = F_NAME, nameW = textWidth(buf, F_NAME);
    if (nameW > STRIP_W - 2) nameSize = F_NAME * (STRIP_W - 2) / nameW;
    textCentered(dl, cx, p.y + px(1) + px(F_NAME - nameSize) / 2, nameSize, rgb(0xe8ecf1, alpha), buf);
    dl->AddRectFilled(ImVec2(cx - px(16), p.y + px(BAR_Y)), ImVec2(cx + px(16), p.y + px(BAR_Y + 2)), rgb(color, alpha), px(1));

    /* the MIDI channel it got */
    const char* tip;
    if (!here)                     { snprintf(buf, sizeof(buf), "-");   tip = tx("No such chip in this machine"); }
    else if (info->channel == -2)  { snprintf(buf, sizeof(buf), "...");  tip = tx("No channel yet: it gets one at its chip's first note"); }
    else if (info->channel < 0)    { snprintf(buf, sizeof(buf), "-");   tip = tx("No MIDI channel left (16 at most)"); }
    else                           { snprintf(buf, sizeof(buf), "ch %d", info->channel + 1); tip = NULL; }
    textCentered(dl, cx, p.y + px(CHANNEL_Y), F_MARK, rgb(0xaab3be, alpha), buf);
    ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + px(CHANNEL_Y)));
    ImGui::InvisibleButton("ch", ImVec2(px(STRIP_W), px(F_MARK + 2)));
    if (ImGui::IsItemHovered()) {
        char t[128];
        if (tip == NULL) snprintf(t, sizeof(t), tx("MIDI channel %d"), info->channel + 1);
        ImGui::SetTooltip("%s", tip != NULL ? tip : t);
    }

    /* what it plays: the velocity sounding, after the volumes */
    float& m = shown[k][v];
    int target = here ? info->activity : 0;
    if (here && info->hits != seenHits[k][v]) {
        seenHits[k][v] = info->hits;
        if (target == 0) target = 90;   /* a note that came and went */
    }
    m = maxOf((float)target, m * 0.86f);
    if (m < 2) m = 0;
    ImVec2 track(p.x + px(7), p.y + px(TRACK_Y));
    drawMeter(dl, track, px(8), color, (int)(m * 100 / 127));
    if (!here || silenced) {
        dl->AddRectFilled(track, ImVec2(track.x + px(8), track.y + px(TRACK_H)), IM_COL32(35, 39, 44, 170));
    }

    int level = midiRecGetVoiceLevel(c.kind, v);
    snprintf(buf, sizeof(buf), v == c.drums ? tx("Level %d %% (of the velocity)") : tx("Level %d %% (of the chip's volume)"),
             level);
    if (fader(dl, "f", ImVec2(p.x + px(21), track.y), px(16), px(TRACK_H), px(11), &level, 100, 100, buf)) {
        midiRecSetVoiceLevel(c.kind, v, level);
    }

    if (button(dl, "m", "M", ImVec2(p.x + px(2), p.y + px(BUTTON_Y)), ImVec2(px(19), px(BUTTON_H)), F_BTN,
               mute, 0xff5f6d, 0xffffff)) {
        midiRecSetMuted(c.kind, midiRecGetMuted(c.kind) ^ bit);
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tx("Mute: no notes (it keeps its channel)"));
    if (button(dl, "s", "S", ImVec2(p.x + px(23), p.y + px(BUTTON_Y)), ImVec2(px(19), px(BUTTON_H)), F_BTN,
               solo, 0xffd34e, 0x2a2100)) {
        midiRecSetSolo(c.kind, midiRecGetSolo(c.kind) ^ bit);
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tx("Solo: only the solo voices sound"));
    ImGui::PopID();
}

static int* chipVolumeProperty(MidiRecChip kind)
{
    Properties* p = propGetGlobalProperties();
    return kind == MIDIREC_PSG ? &p->sound.ChipMidi.volumePsg
         : kind == MIDIREC_SCC ? &p->sound.ChipMidi.volumeScc : &p->sound.ChipMidi.volumeMsxMusic;
}

static void allStrip(ImDrawList* dl, const ChipDesc& c, ImVec2 a)
{
    ImVec2 b(a.x + px(ALL_W), a.y + px(STRIP_H));
    float cx = (a.x + b.x) / 2;
    char buf[128];
    dl->AddRectFilled(ImVec2(a.x, a.y - px(2)), ImVec2(b.x, b.y + px(2)), rgb(0x2c3137), px(5));
    dl->AddRect(ImVec2(a.x, a.y - px(2)), ImVec2(b.x, b.y + px(2)), rgb(0x3d444d), px(5));
    textCentered(dl, cx, a.y + px(1), F_NAME, rgb(c.color), "ALL");
    dl->AddRectFilled(ImVec2(cx - px(24), a.y + px(BAR_Y)), ImVec2(cx + px(24), a.y + px(BAR_Y + 2)), rgb(c.color), px(1));

    int vol = midiRecGetVolume(c.kind);
    snprintf(buf, sizeof(buf), "CC 7: %d", vol);
    textCentered(dl, cx, a.y + px(CHANNEL_Y), F_MARK, rgb(0xaab3be), buf);
    /* the scale, every 32 */
    ImVec2 track(a.x + px(40), a.y + px(TRACK_Y));
    for (int mark = 0; mark <= 127; mark += 32) {
        float y = track.y + (1.0f - mark / 127.0f) * (px(TRACK_H) - px(12)) + px(6);
        snprintf(buf, sizeof(buf), "%d", mark);
        text(dl, ImVec2(a.x + px(34) - px(textWidth(buf, F_MARK)), y - px(F_MARK / 2)), F_MARK, rgb(0x8a939e), buf);
    }
    snprintf(buf, sizeof(buf), tx("Channel volume of the chip's voices (CC 7): %d\nDouble click: %d"), vol,
             midiRecDefaultVolume(c.kind));
    if (fader(dl, "all", ImVec2(track.x, track.y), px(18), px(TRACK_H), px(12), &vol, 127,
              midiRecDefaultVolume(c.kind), buf)) {
        midiRecSetVolume(c.kind, vol);
        *chipVolumeProperty(c.kind) = vol;
    }

    unsigned all = allBits(c);
    bool allMuted = (midiRecGetMuted(c.kind) & all) == all;
    if (button(dl, "allm", "M", ImVec2(a.x + px(6), a.y + px(BUTTON_Y)), ImVec2(px(29), px(BUTTON_H)), F_NAME,
               allMuted, 0xff5f6d, 0xffffff)) {
        midiRecSetMuted(c.kind, allMuted ? 0 : all);
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tx("Mute every voice of the chip"));
    bool allSolo = (midiRecGetSolo(c.kind) & all) == all;
    if (button(dl, "alls", "S", ImVec2(a.x + px(37), a.y + px(BUTTON_Y)), ImVec2(px(29), px(BUTTON_H)), F_NAME,
               allSolo, 0xffd34e, 0x2a2100)) {
        midiRecSetSolo(c.kind, allSolo ? 0 : all);
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tx("Solo every voice of the chip"));
}

/* Around the strips of a chip panel. */
#define PANEL_FIXED (7 + 6 + ALL_W + 10 + 4 + 7)

static float panelWidth(const ChipDesc& c, float step)
{
    return PANEL_FIXED + c.voices * step;
}

static void drawPanel(ImDrawList* dl, const ChipDesc& c, ImVec2 a, float step)
{
    MidiRecVoice info[10] = {};
    bool here = midiRecLiveVoices(c.kind, info, 10) > 0;
    ImVec2 b(a.x + px(panelWidth(c, step)), a.y + px(PANEL_H));
    ImGui::PushID(c.title);
    panelBody(dl, a, b);
    text(dl, ImVec2(a.x + px(TITLE_X), a.y + px(3)), F_TITLE, rgb(here ? 0xe8ecf1 : 0x9aa3ad), c.title);
    text(dl, ImVec2(a.x + px(TITLE_X) + px(textWidth(c.title, F_TITLE) + 8), a.y + px(7)), F_HEAD, rgb(0xc3cad3),
         c.engine);
    ImVec2 wa(a.x + px(7), a.y + px(HEADER_H)), wb(b.x - px(7), a.y + px(HEADER_H + WELL_H));
    well(dl, wa, wb);
    float x = wa.x + px(6), y = wa.y + px(6);
    allStrip(dl, c, ImVec2(x, y));
    x += px(ALL_W + 10);
    for (int v = 0; v < c.voices; v++) {
        voiceStrip(dl, c, v, &info[v], here, ImVec2(x + px(v * step + (step - STRIP_STEP) / 2), y));
    }
    ImGui::PopID();
}

/* The tempo the MIDI clock follows: BPM, bar, a light per beat. */
static void drawTempo(ImDrawList* dl, ImVec2 a, float w)
{
    double bpm = 0;
    int beats = 4;
    int state = midiRecClockStatus(&bpm, &beats);
    bool on = midiRecLiveIsOn() != 0;
    int beat = midiRecClockBeat();
    ImVec2 b(a.x + px(w), a.y + px(PANEL_H));
    char buf[160];

    panelBody(dl, a, b);
    text(dl, ImVec2(a.x + px(TITLE_X), a.y + px(3)), F_TITLE, rgb(0xe8ecf1), tx("Tempo"));
    ImVec2 wa(a.x + px(7), a.y + px(HEADER_H)), wb(b.x - px(7), a.y + px(HEADER_H + WELL_H));
    well(dl, wa, wb);
    float cx = (wa.x + wb.x) / 2, inner = w - 14 - 12;
    bool known = on && state >= 1;

    /* the clock's state, in as many lines as it takes, at the bottom */
    const char* what;
    if (!on) what = tx("The live MIDI output is off: choose a device in Properties > Ports");
    else if (state < 0) what = tx("MIDI clock off (Properties > Ports)");
    else if (state == 0) what = tx("Looking for the beat");
    else if (state == 1) what = tx("Found: the clock starts on the next downbeat");
    else what = tx("MIDI clock running");
    std::vector<std::string> lines;
    {
        std::string words(what), line;
        size_t at = 0;
        while (at < words.size()) {
            size_t end = words.find(' ', at);
            if (end == std::string::npos) end = words.size();
            std::string word = words.substr(at, end - at);
            std::string tryLine = line.empty() ? word : line + " " + word;
            if (!line.empty() && textWidth(tryLine.c_str(), F_MARK) > inner) {
                lines.push_back(line);
                line = word;
            }
            else {
                line = tryLine;
            }
            at = end + 1;
        }
        if (!line.empty()) lines.push_back(line);
    }
    float lineH = F_MARK + 3;
    float textTop = (wb.y - wa.y) / S - 6 - lines.size() * lineH;     /* from the well's top */

    /* Above it: BPM, its label, the bar and the lights. The gaps give way
    ** first when the well is short, then the size of the BPM. */
    if (known) snprintf(buf, sizeof(buf), "%.1f", bpm);
    else snprintf(buf, sizeof(buf), "---");
    float size = minOf(F_BPM, F_BPM * inner / maxOf(1.0f, textWidth(buf, F_BPM)));
    int n = known ? beats : 4;
    float r = minOf(9.0f, (inner - 6 * (n - 1)) / (2.0f * n)), gap = 6;
    const float gaps = 12 + 2 + 14 + 14 + 10;
    float fixed = F_HEAD + F_METER + 2 * r;
    float room = textTop - fixed - size;
    float g = clampOf(room / gaps, 0.3f, 1.0f);
    if (room < gaps * g) size = maxOf(F_HEAD, textTop - fixed - gaps * g);

    float y = wa.y + px(12 * g);
    textCentered(dl, cx, y, size, rgb(!known ? 0x6c7480 : state == 2 ? 0x5fe39a : 0xffd34e), buf);
    y += px(size + 2 * g);
    textCentered(dl, cx, y, F_HEAD, rgb(0xaab3be), "BPM");
    y += px(F_HEAD + 14 * g);
    if (known) snprintf(buf, sizeof(buf), "%d/4", beats);
    else snprintf(buf, sizeof(buf), "-/-");
    textCentered(dl, cx, y, F_METER, rgb(known ? 0xe8ecf1 : 0x6c7480), buf);
    y += px(F_METER + 14 * g);

    /* a light per beat of the bar: the downbeat in red, the others green */
    float x = cx - px(n * 2 * r + (n - 1) * gap) / 2;
    for (int i = 0; i < n; i++) {
        ImVec2 c(x + px(r), y + px(r));
        bool lit = beat == i;
        unsigned hue = i == 0 ? 0xff5f6d : 0x5fe39a;
        if (lit) dl->AddCircleFilled(c, px(r + 3), rgb(hue, 70));
        dl->AddCircleFilled(c, px(r), lit ? rgb(hue) : rgb(hue, 40));
        dl->AddCircle(c, px(r), rgb(0x22272c), 0, px(1));
        x += px(2 * r + gap);
    }
    y += px(2 * r + 10 * g);

    /* the state under the lights */
    for (const std::string& line : lines) {
        if (y + px(lineH) > wb.y) break;
        textCentered(dl, cx, y, F_MARK, rgb(0xaab3be), line.c_str());
        y += px(lineH);
    }
}

static void draw(ImGuiToolWindow*, void*)
{
    ImGuiViewport* vp = ImGui::GetMainViewport();
    S = ImGui::GetStyle().FontScaleDpi;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 o = vp->Pos, e(vp->Pos.x + vp->Size.x, vp->Pos.y + vp->Size.y);

    /* The window is whatever size the window manager gives it: the panels
    ** share the width, the meters take the height. */
    float avail = vp->Size.x / S - FRAME * 2 - MARGIN * 2;
    float step1 = maxOf(STRIP_STEP, (avail - PANEL_FIXED - PANEL_GAP - TEMPO_MAX) / chipDescs[2].voices);
    float tempoW = maxOf(TEMPO_MIN, avail - PANEL_FIXED - PANEL_GAP - chipDescs[2].voices * step1);
    float rowW = PANEL_FIXED + PANEL_GAP + chipDescs[2].voices * step1 + tempoW;
    float step0 = (rowW - 2 * PANEL_FIXED - PANEL_GAP) / (chipDescs[0].voices + chipDescs[1].voices);
    float availH = vp->Size.y / S - FRAME * 2 - TOPBAR_H - MARGIN * 2;
    trackH = TRACK_MIN;
    trackH = maxOf(TRACK_MIN, (availH - PANEL_GAP) / 2 - (PANEL_H - TRACK_MIN));

    ImGui::PushClipRect(o, e, false);
    dl->AddRectFilledMultiColor(o, e, rgb(0xa3adba), rgb(0xa3adba), rgb(0x7d8794), rgb(0x7d8794));
    ImVec2 ia(o.x + px(FRAME), o.y + px(FRAME)), ib(e.x - px(FRAME), e.y - px(FRAME));
    dl->AddRectFilled(ia, ib, rgb(0x33393f), px(4));
    ImVec2 ta = ia, tb(ib.x, ia.y + px(TOPBAR_H));
    dl->AddRectFilledMultiColor(ta, tb, rgb(0x8f99a6), rgb(0x8f99a6), rgb(0x5d6774), rgb(0x5d6774));
    dl->AddLine(ImVec2(ta.x, tb.y), tb, rgb(0x2b3036));

    /* top bar: where the MIDI goes on the left, all on / all off / clear solo on the right */
    float by = ta.y + px((TOPBAR_H - TOP_BTN_H) / 2);
    float bx = tb.x - px(10);
    struct { const char* label; int action; } buttons[] = {
        { tx("All Voices On"), 0 }, { tx("All Voices Off"), 1 }, { tx("Clear Solo"), 2 },
    };
    for (const auto& btn : buttons) {
        float w = px(textWidth(btn.label, F_TOP) + TOP_BTN_PAD);
        bx -= w;
        bool enabled = btn.action != 2 || anySolo();
        if (button(dl, btn.label, btn.label, ImVec2(bx, by), ImVec2(w, px(TOP_BTN_H)), F_TOP, false, 0, 0, enabled)) {
            for (const ChipDesc& c : chipDescs) {
                if (btn.action == 0) midiRecSetMuted(c.kind, 0);
                else if (btn.action == 1) midiRecSetMuted(c.kind, allBits(c));
                else midiRecSetSolo(c.kind, 0);
            }
        }
        bx -= px(8);
    }
    char status[320];
    unsigned color = 0xe8ecf1;
    if (midiRecLiveIsOn()) {
        snprintf(status, sizeof(status), "MIDI: %s", propGetGlobalProperties()->sound.ChipMidi.name);
    }
    else {
        snprintf(status, sizeof(status), "%s", tx("The live MIDI output is off: choose a device in Properties > Ports"));
        color = 0xffd34e;
    }
    float room = bx - ta.x - px(12);
    float size = F_TOP;
    if (px(textWidth(status, size)) > room) size = maxOf(10.0f, size * room / px(textWidth(status, size)));
    ImGui::PushClipRect(ta, ImVec2(bx - px(4), tb.y), true);
    text(dl, ImVec2(ta.x + px(10), ta.y + px((TOPBAR_H - size) / 2) - px(1)), size, rgb(color), status);
    ImGui::PopClipRect();

    /* PSG and SCC, then MSX-MUSIC and the tempo */
    ImVec2 r(ia.x + px(MARGIN), tb.y + px(MARGIN));
    drawPanel(dl, chipDescs[0], r, step0);
    drawPanel(dl, chipDescs[1], ImVec2(r.x + px(panelWidth(chipDescs[0], step0) + PANEL_GAP), r.y), step0);
    float y1 = r.y + px(PANEL_H + PANEL_GAP);
    drawPanel(dl, chipDescs[2], ImVec2(r.x, y1), step1);
    drawTempo(dl, ImVec2(r.x + px(panelWidth(chipDescs[2], step1) + PANEL_GAP), y1), tempoW);
    ImGui::PopClipRect();
}

extern "C" void liveMidiMixerShow(void)
{
    ImGuiToolDesc desc = {};
    desc.id     = "livemidimixer";
    desc.title  = tx("Live MIDI Mixer");
    desc.width  = (int)(FRAME * 2 + MARGIN * 2 + PANEL_FIXED + PANEL_GAP + 10 * STRIP_STEP + 190);
    desc.height = (int)(FRAME * 2 + TOPBAR_H + MARGIN * 2 + 2 * (PANEL_H - TRACK_MIN + 120) + PANEL_GAP);
    desc.flags  = IMGUI_TOOL_ALWAYS_DARK;
    desc.draw   = draw;
    desc.placement = &propGetGlobalProperties()->liveMidiMixer.window;
    imguiToolOpen(&desc);
}
