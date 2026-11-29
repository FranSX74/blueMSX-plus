/*****************************************************************************
** QblueMSX - Tools > Mixer (detailed), in Qt
**
** Volume, mute, solo and level meters per chip and per voice, on the same
** mixer calls as the Dear ImGui window (Win32/ImGui/DetailedMixer): one
** panel per chip in a row that scrolls sideways, the master on the right.
** Each panel has an "All" strip (pan, stereo meter, fader, mute, solo) and
** a strip per voice, grouped as the chip groups them (tone, FM, rhythm...).
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#include "QtApp.h"
#include "FrontendText.h"

extern "C" {
#include "AudioMixer.h"
#include "Language.h"
#include "Properties.h"
}

#include <QDial>
#include <QElapsedTimer>
#include <QPushButton>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScrollArea>
#include <QScrollBar>
#include <QTimer>
#include <QToolButton>
#include <QToolTip>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <vector>

namespace qbm {
namespace {

QString u8(const char* s) { return QString::fromUtf8(s ? s : ""); }

const int MAX_CHIPS = 64;

/* ---- names, colours, volume curve (as the ImGui window) ----------------------- */

const char* typeName(int type)
{
    switch (type) {
    case MIXER_CHANNEL_PSG:        return "PSG";
    case MIXER_CHANNEL_SCC:        return "SCC";
    case MIXER_CHANNEL_MSXMUSIC:   return "MSX-MUSIC";
    case MIXER_CHANNEL_MSXAUDIO:   return "MSX-AUDIO";
    case MIXER_CHANNEL_MOONSOUND:  return "MoonSound";
    case MIXER_CHANNEL_YAMAHA_SFG: return "SFG";
    case MIXER_CHANNEL_KEYBOARD:   return "KEYCLICK";
    case MIXER_CHANNEL_PCM:        return "PCM";
    case MIXER_CHANNEL_IO:         return "I/O";
    case MIXER_CHANNEL_MIDI:       return "MIDI";
    case MIXER_CHANNEL_CASSETTE:   return "CAS";
    case MIXER_CHANNEL_OPNA_FM:    return "OPNA";
    case MIXER_CHANNEL_OPNA_SSG:   return "OPNA";
    case MIXER_CHANNEL_Y8960:      return "Y8960";
    }
    return "?";
}

unsigned int typeColor(int type)
{
    switch (type) {
    case MIXER_CHANNEL_PSG:        return 0x5fe39a;
    case MIXER_CHANNEL_SCC:        return 0x4cc9ff;
    case MIXER_CHANNEL_MSXMUSIC:   return 0xff8a65;
    case MIXER_CHANNEL_MSXAUDIO:   return 0xf2d05a;
    case MIXER_CHANNEL_MOONSOUND:  return 0xffb547;
    case MIXER_CHANNEL_YAMAHA_SFG: return 0x7fa8ff;
    case MIXER_CHANNEL_KEYBOARD:   return 0xc5ccd6;
    case MIXER_CHANNEL_PCM:        return 0x3fd8c8;
    case MIXER_CHANNEL_IO:         return 0x9fb4cc;
    case MIXER_CHANNEL_MIDI:       return 0xe08cff;
    case MIXER_CHANNEL_CASSETTE:   return 0xd9a066;
    case MIXER_CHANNEL_OPNA_FM:    return 0xff7a7a;
    case MIXER_CHANNEL_OPNA_SSG:   return 0x5fe39a;
    }
    return 0xc5ccd6;
}

/* A Y8960 block takes the colours and voice headings of the chip it stands in for. */
int lookType(const MixerInstanceInfo& i)
{
    static const struct { const char* name; int type; } blocks[] = {
        { "SCC", MIXER_CHANNEL_SCC }, { "OPLL", MIXER_CHANNEL_MSXMUSIC }, { "OPL2", MIXER_CHANNEL_MSXAUDIO },
        { "SSG", MIXER_CHANNEL_PSG }, { "OPM", MIXER_CHANNEL_YAMAHA_SFG }
    };
    if (i.type == MIXER_CHANNEL_Y8960) {
        for (const auto& b : blocks) {
            if (!strcmp(i.name, b.name)) return b.type;
        }
    }
    return i.type;
}

const char* engineName(int type)
{
    Properties* p = propGetGlobalProperties();
    if (p == NULL) return "";
    if (type == MIXER_CHANNEL_MSXMUSIC) {
        switch (p->sound.chip.ym2413BackendActive) {
        case PROP_YM2413_BACKEND_OPENMSX:   return "openMSX";
        case PROP_YM2413_BACKEND_OPENMSX_2: return "original blueMSX";
        case PROP_YM2413_BACKEND_EMU2413:   return "emu2413";
        case PROP_YM2413_BACKEND_NUKED:     return "Nuked OPLL";
        }
    }
    if (type == MIXER_CHANNEL_MSXAUDIO) {
        switch (p->sound.chip.y8950BackendActive) {
        case PROP_Y8950_BACKEND_FMOPL:   return "original blueMSX";
        case PROP_Y8950_BACKEND_EMU8950: return "emu8950";
        case PROP_Y8950_BACKEND_OPENMSX: return "openMSX";
        }
    }
    return "";
}

enum { CLASS_MAIN, CLASS_RHYTHM, CLASS_WAVE, CLASS_ADPCM };

int voiceClass(const MixerVoiceInfo& v)
{
    switch (v.group) {
    case MIXER_VOICE_RHYTHM: return CLASS_RHYTHM;
    case MIXER_VOICE_WAVE:   return CLASS_WAVE;
    case MIXER_VOICE_ADPCM:  return CLASS_ADPCM;
    case -1: {
        const char* n = v.name;
        if (!strcmp(n, "BD") || !strcmp(n, "HH") || !strcmp(n, "SD") || !strcmp(n, "TOM") || !strcmp(n, "CYM")) {
            return CLASS_RHYTHM;
        }
        if (n[0] == 'W' && n[1] >= '0' && n[1] <= '9') return CLASS_WAVE;
        if (!strcmp(n, "ADPCM")) return CLASS_ADPCM;
        return CLASS_MAIN;
    }
    }
    return CLASS_MAIN;
}

const char* className(int type, int cls)
{
    switch (cls) {
    case CLASS_RHYTHM: return "RHYTHM";
    case CLASS_WAVE:   return "WAVE";
    case CLASS_ADPCM:  return "ADPCM";
    }
    switch (type) {
    case MIXER_CHANNEL_PSG:
    case MIXER_CHANNEL_OPNA_SSG: return "TONE";
    case MIXER_CHANNEL_SCC:      return "WAVETABLE";
    }
    return "FM";
}

unsigned int classColor(int type, int cls)
{
    switch (cls) {
    case CLASS_RHYTHM: return 0xff6fb5;
    case CLASS_WAVE:   return 0xa990ff;
    case CLASS_ADPCM:  return 0x3fd8c8;
    }
    return typeColor(type);
}

/* The music chips in type order, then PCM and the machine's own noises. */
int typeRank(int type)
{
    switch (type) {
    case MIXER_CHANNEL_PCM:      return MIXER_CHANNEL_TYPE_COUNT;
    case MIXER_CHANNEL_KEYBOARD: return MIXER_CHANNEL_TYPE_COUNT + 1;
    case MIXER_CHANNEL_IO:       return MIXER_CHANNEL_TYPE_COUNT + 2;
    case MIXER_CHANNEL_CASSETTE: return MIXER_CHANNEL_TYPE_COUNT + 3;
    default:                     return type;
    }
}

/* The engine's curve: 100 is unity, each step a third of a dB, the bottom
** pulled to silence. */
double volumeGain(int v)
{
    double bottom = pow(10.0, -100 / 60.0);
    return v >= 100 ? 1.0 : (pow(10.0, (v - 100) / 60.0) - bottom) / (1.0 - bottom);
}

QString volumeText(int v)
{
    double g = volumeGain(v);
    return g <= 0.0 ? QStringLiteral("-∞ dB") : QString::asprintf("%.1f dB", 20.0 * log10(g));
}

/* A figure for a tooltip in the mono font, right-aligned in `width`
** characters so its digits stay put while a control moves. */
QString figureTip(const QString& text, int width)
{
    QString t = text.rightJustified(width).toHtmlEscaped();
    return QString("<span style=\"font-family:'%1'; white-space:pre\">%2</span>")
           .arg(monoFont().family(), t);
}

QString volumeTip(int v) { return figureTip(volumeText(v), 8); }

int volumeForDb(double db)
{
    double bottom = pow(10.0, -100 / 60.0);
    return (int)floor(100 + 60 * log10(pow(10.0, db / 20.0) * (1.0 - bottom) + bottom) + 0.5);
}

QString panText(int pan)
{
    if (pan == 50) return QStringLiteral("C");
    return QString::asprintf("%c%d", pan < 50 ? 'L' : 'R', (pan < 50 ? 50 - pan : pan - 50) * 2);
}

QColor hex(unsigned int c) { return QColor((c >> 16) & 0xff, (c >> 8) & 0xff, c & 0xff); }

/* A colour readable as ink on this palette: the chip colours are light, made
** for a dark window. */
QColor ink(const QColor& c, const QPalette& pal)
{
    return isDarkPalette(pal) ? c : c.darker(165);
}

/* ---- widgets -------------------------------------------------------------------- */

/* A vertical level meter of one or two channels: green, amber from -6 dB-ish
** (75 %), red at the top; a peak line that holds a second, then falls. */
class Meter : public QWidget {
public:
    Meter(int channels, QWidget* parent = nullptr) : QWidget(parent), channels(channels)
    {
        setAttribute(Qt::WA_OpaquePaintEvent, false);
        setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
    }

    void setLevels(int a, int b = 0)
    {
        int v[2] = { qBound(0, a, 100), qBound(0, b, 100) };
        qint64 now = clock();
        bool changed = false;
        for (int i = 0; i < channels; i++) {
            if (v[i] != level[i]) { level[i] = v[i]; changed = true; }
            if (v[i] >= peak[i]) { peak[i] = v[i]; peakAt[i] = now; changed = true; }
            else if (now - peakAt[i] > 1000 && peak[i] > 0) { peak[i] = qMax(v[i], peak[i] - 2); changed = true; }
        }
        if (changed) update();
    }

    void setDimmed(bool d) { if (d != dimmed) { dimmed = d; update(); } }

    QSize sizeHint() const override { return QSize(channels * barW() + (channels - 1) * 2, 90); }
    QSize minimumSizeHint() const override { return QSize(sizeHint().width(), 40); }

protected:
    int barW() const { return qMax(4, fontMetrics().height() / 4); }

    static qint64 clock()
    {
        static QElapsedTimer t;
        if (!t.isValid()) t.start();
        return t.elapsed();
    }

    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        int w = barW(), h = height();
        QLinearGradient g(0, h, 0, 0);
        g.setColorAt(0.0, QColor(0x2e, 0xa0, 0x43));
        g.setColorAt(0.70, QColor(0x3f, 0xb9, 0x50));
        g.setColorAt(0.76, QColor(0xd2, 0x99, 0x22));
        g.setColorAt(0.90, QColor(0xe3, 0xb3, 0x41));
        g.setColorAt(0.93, QColor(0xf8, 0x51, 0x49));
        g.setColorAt(1.0, QColor(0xff, 0x6b, 0x60));
        for (int i = 0; i < channels; i++) {
            QRectF r(i * (w + 2), 0, w, h);
            p.setPen(Qt::NoPen);
            p.setBrush(isDarkPalette(palette()) ? QColor(0x14, 0x16, 0x19) : palette().color(QPalette::Window).darker(122));
            p.drawRoundedRect(r, 2, 2);
            int lit = h * level[i] / 100;
            if (lit > 0) {
                p.setOpacity(dimmed ? 0.35 : 1.0);
                p.setBrush(g);
                p.drawRoundedRect(QRectF(r.x(), h - lit, w, lit), 2, 2);
                p.setOpacity(1.0);
            }
            if (peak[i] > 0) {
                int y = h - h * peak[i] / 100;
                p.fillRect(QRectF(r.x(), qBound(0, y, h - 2), w, 2),
                           peak[i] >= 93 ? QColor(0xff, 0x6b, 0x60) : QColor(0xe6, 0xed, 0xf3));
            }
        }
    }

private:
    int channels;
    int level[2] = { 0, 0 }, peak[2] = { 0, 0 };
    qint64 peakAt[2] = { 0, 0 };
    bool dimmed = false;
};

/* A vertical fader 0..100 on the engine's curve, with dB marks; double click
** (or right click) goes back to `reset`; the wheel and arrow keys step it. */
class Fader : public QWidget {
public:
    Fader(int reset, bool marks, QWidget* parent = nullptr) : QWidget(parent), reset(reset), marks(marks)
    {
        setFocusPolicy(Qt::WheelFocus);
        setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
    }

    std::function<void(int)> changed;

    void setValue(int v)
    {
        v = qBound(0, v, 100);
        if (v == value || dragging) return;
        value = v;
        setToolTip(volumeTip(value));
        update();
    }

    QSize sizeHint() const override
    {
        int mark = marks ? fontMetrics().horizontalAdvance("-24") + 4 : 0;
        return QSize(mark + capW(), 90);
    }
    QSize minimumSizeHint() const override { return QSize(sizeHint().width(), 50); }

protected:
    int capW() const { return qMax(12, fontMetrics().height() * 3 / 4); }
    int capH() const { return qMax(8, fontMetrics().height() / 2); }
    int trackX() const { return width() - capW() / 2; }
    int yFor(int v) const { return capH() / 2 + (100 - v) * (height() - capH()) / 100; }
    int valueAt(int y) const
    {
        int span = qMax(1, height() - capH());
        return qBound(0, 100 - (y - capH() / 2) * 100 / span, 100);
    }

    void set(int v)
    {
        v = qBound(0, v, 100);
        if (v == value) return;
        value = v;
        setToolTip(volumeTip(value));
        update();
        if (changed) changed(value);
    }

    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QPalette& pal = palette();
        bool on = isEnabled();
        int x = trackX();
        /* marks */
        if (marks) {
            QFont f = font();
            f.setPointSizeF(f.pointSizeF() * 0.75);
            p.setFont(f);
            p.setPen(pal.color(QPalette::PlaceholderText));
            static const struct { const char* t; double db; } m[] = {
                { "0", 0 }, { "-6", -6 }, { "-12", -12 }, { "-24", -24 }
            };
            int right = x - capW() / 2 - 3;
            for (const auto& k : m) {
                int y = yFor(volumeForDb(k.db));
                p.drawText(QRect(0, y - 8, right, 16), Qt::AlignRight | Qt::AlignVCenter, k.t);
            }
        }
        /* track, lit below the cap */
        QColor groove = pal.color(QPalette::Mid);
        p.setPen(Qt::NoPen);
        p.setBrush(isDarkPalette(pal) ? QColor(0x14, 0x16, 0x19) : groove);
        p.drawRoundedRect(QRectF(x - 2, capH() / 2, 4, height() - capH()), 2, 2);
        QColor fill = accentColor();
        if (!on) fill.setAlphaF(0.35);
        p.setBrush(fill);
        int cy = yFor(value);
        p.drawRoundedRect(QRectF(x - 2, cy, 4, height() - capH() / 2 - cy), 2, 2);
        /* unity tick */
        p.setPen(QPen(pal.color(QPalette::PlaceholderText), 1));
        int uy = yFor(100);
        p.drawLine(x - capW() / 2, uy, x - capW() / 2 + 3, uy);
        /* cap */
        QRectF cap(x - capW() / 2.0 + 0.5, cy - capH() / 2.0 + 0.5, capW() - 1, capH() - 1);
        QLinearGradient g(cap.topLeft(), cap.bottomLeft());
        QColor top = pal.color(QPalette::Button).lighter(isDarkPalette(pal) ? 160 : 105);
        g.setColorAt(0, top);
        g.setColorAt(1, pal.color(QPalette::Button));
        p.setBrush(g);
        p.setPen(QPen(hasFocus() ? accentColor() : pal.color(QPalette::Shadow), 1));
        p.setOpacity(on ? 1.0 : 0.5);
        p.drawRoundedRect(cap, 3, 3);
        p.setPen(QPen(pal.color(QPalette::ButtonText), 1.5));
        p.drawLine(QPointF(cap.left() + 3, cy), QPointF(cap.right() - 3, cy));
    }

    void mousePressEvent(QMouseEvent* e) override
    {
        if (e->button() == Qt::RightButton) { set(reset); return; }
        if (e->button() != Qt::LeftButton) return;
        int y = e->position().toPoint().y();
        int cy = yFor(value);
        grabOffset = qAbs(y - cy) <= capH() ? y - cy : 0;
        if (grabOffset == 0) set(valueAt(y));
        dragging = true;
        QToolTip::showText(e->globalPosition().toPoint(), volumeTip(value), this);
    }

    void mouseMoveEvent(QMouseEvent* e) override
    {
        if (!dragging) return;
        int v = valueAt(e->position().toPoint().y() - grabOffset);
        dragging = false;
        set(v);
        dragging = true;
        QToolTip::showText(e->globalPosition().toPoint(), volumeTip(value), this);
    }

    void mouseReleaseEvent(QMouseEvent*) override { dragging = false; }
    void mouseDoubleClickEvent(QMouseEvent*) override { set(reset); }

    void wheelEvent(QWheelEvent* e) override
    {
        int steps = e->angleDelta().y() / 120;
        if (steps == 0) steps = e->angleDelta().y() > 0 ? 1 : e->angleDelta().y() < 0 ? -1 : 0;
        set(value + steps * 3);
        e->accept();
    }

    void keyPressEvent(QKeyEvent* e) override
    {
        switch (e->key()) {
        case Qt::Key_Up:       set(value + 1); break;
        case Qt::Key_Down:     set(value - 1); break;
        case Qt::Key_PageUp:   set(value + 10); break;
        case Qt::Key_PageDown: set(value - 10); break;
        case Qt::Key_Home:     set(reset); break;
        default: QWidget::keyPressEvent(e);
        }
    }

    void focusInEvent(QFocusEvent*) override { update(); }
    void focusOutEvent(QFocusEvent*) override { update(); }

private:
    int value = -1, reset;
    bool marks, dragging = false;
    int grabOffset = 0;
};

/* A small pan knob 0..100; double click centres it. */
class PanKnob : public QDial {
public:
    explicit PanKnob(QWidget* parent = nullptr) : QDial(parent)
    {
        setRange(0, 100);
        setNotchesVisible(false);
        setWrapping(false);
        int s = fontMetrics().height() * 3 / 2;
        setFixedSize(s, s);
    }
protected:
    void mouseDoubleClickEvent(QMouseEvent*) override { setValue(50); }
};

/* Mute and solo: small toggles, red and amber when on. */
QToolButton* toggle(const QString& text, const QColor& on, const QString& tip)
{
    auto* b = new QToolButton;
    b->setText(text);
    b->setCheckable(true);
    b->setToolTip(tip);
    b->setFocusPolicy(Qt::NoFocus);
    b->setAutoRaise(false);
    QFont f = b->font();
    f.setPointSizeF(f.pointSizeF() * 0.85);
    b->setFont(f);
    int h = b->fontMetrics().height() + 4;
    b->setFixedSize(h + 2, h);
    QColor text2 = on.lightness() > 150 ? QColor(0x2a, 0x21, 0x00) : Qt::white;
    b->setStyleSheet(QString("QToolButton:checked { background: %1; color: %2; border: 1px solid %3;"
                             " border-radius: 3px; font-weight: bold; }")
                     .arg(on.name(), text2.name(), on.darker(130).name()));
    return b;
}

QLabel* caption(const QString& text, const QColor& color, qreal scale = 0.8, bool bold = true)
{
    auto* l = new QLabel(text);
    QFont f = l->font();
    f.setPointSizeF(f.pointSizeF() * scale);
    f.setBold(bold);
    l->setFont(f);
    l->setAlignment(Qt::AlignHCenter | Qt::AlignVCenter);
    if (color.isValid()) {
        QPalette pal = l->palette();
        pal.setColor(QPalette::WindowText, color);
        l->setPalette(pal);
    }
    return l;
}

/* Secondary text that follows the palette when it changes. */
QLabel* dim(QLabel* l)
{
    l->setForegroundRole(QPalette::PlaceholderText);
    return l;
}

QFrame* rule(const QColor& c, int width)
{
    auto* f = new QFrame;
    f->setFixedHeight(2);
    if (width > 0) f->setFixedWidth(width);
    f->setAutoFillBackground(true);
    if (c.isValid()) {
        QPalette pal = f->palette();
        pal.setColor(QPalette::Window, c);
        f->setPalette(pal);
    }
    else {
        f->setBackgroundRole(QPalette::Highlight);
    }
    return f;
}

/* ---- the window ----------------------------------------------------------------- */

struct VoiceStrip {
    QLabel* name;
    Meter* meter;
    Fader* fader;
    QToolButton *mute, *solo;
    QWidget* box;
};

struct ChipView {
    MixerInstanceInfo info;
    bool shared = false;
    int volume = 100, mute = 0, solo = 0;
    QFrame* panel = nullptr;
    QWidget* voicesBox = nullptr;
    QToolButton* fold = nullptr;
    PanKnob* pan = nullptr;
    Meter* meter = nullptr;
    Fader* fader = nullptr;
    QToolButton *mute_ = nullptr, *solo_ = nullptr;
    std::vector<VoiceStrip> voices;
    std::vector<int> vVolume, vMute, vSolo;
};

long chipKey(const MixerInstanceInfo& i)
{
    return ((long)i.type << 24) | ((long)(i.slot & 0xff) << 16) | ((long)(i.sslot & 0xff) << 8) | (i.index & 0xff);
}

class DetailedMixerWindow : public QWidget {
public:
    DetailedMixerWindow() : QWidget(mainWindow(), Qt::Window)
    {
        setWindowTitle(u8(langMenuToolsMixerDetailed()));
        auto* top = new QVBoxLayout(this);
        int pad = fontMetrics().height() / 3;
        top->setContentsMargins(pad, pad, pad, pad);
        top->setSpacing(pad);

        auto* bar = new QHBoxLayout;
        soloBadge = new QLabel;
        soloBadge->setStyleSheet("QLabel { background: #f5b70a; color: #2a2100; border-radius: 9px;"
                                 " padding: 1px 9px; font-weight: bold; }");
        soloBadge->hide();
        clearSolo = new QPushButton;
        foldAll = new QPushButton;
        for (QPushButton* b : { clearSolo, foldAll }) b->setFocusPolicy(Qt::NoFocus);
        bar->addStretch(1);
        bar->addWidget(soloBadge);
        bar->addWidget(clearSolo);
        bar->addWidget(foldAll);
        top->addLayout(bar);
        connect(clearSolo, &QPushButton::clicked, this, [this]() { clearSolos(); });
        connect(foldAll, &QPushButton::clicked, this, [this]() {
            bool anyFolded = anyChipFolded();
            for (ChipView& c : chips) if (!c.voices.empty()) folded[chipKey(c.info)] = !anyFolded;
            applyFolds();
        });

        auto* body = new QHBoxLayout;
        body->setSpacing(pad);
        scroll = new QScrollArea;
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        row = new QWidget;
        rowLayout = new QHBoxLayout(row);
        rowLayout->setContentsMargins(0, 0, 0, 0);
        rowLayout->setSpacing(pad);
        scroll->setWidget(row);
        body->addWidget(scroll, 1);
        body->addWidget(buildMaster());
        top->addLayout(body, 1);

        timer = new QTimer(this);
        connect(timer, &QTimer::timeout, this, [this]() { tick(); });
        /* Short: the window grows with the screen, and a tall one
        ** opens mostly empty. */
        resize(fontMetrics().height() * 72, fontMetrics().height() * 18);
        retranslate();
    }

    void open()
    {
        if (Mixer* m = mixerGetGlobalMixer()) mixerEnableDetailMeters(m, 1);
        generation = ~0u;
        tick();
        timer->start(33);
        show();
        raise();
        activateWindow();
    }

    void retranslate()
    {
        clearSolo->setText(u8(tx("Clear solo")));
        updateFoldButton();
        masterTitle->setText(u8(tx("Master")).toUpper());
    }

protected:
    /* Chip colours, captions and toggles are set when the panels are built:
    ** a light or dark switch builds them again. */
    void changeEvent(QEvent* e) override
    {
        if (e->type() == QEvent::PaletteChange || e->type() == QEvent::StyleChange) {
            generation = ~0u;
            if (masterMute != nullptr) {          /* built once: restyle it */
                QString ss = masterMute->styleSheet();
                masterMute->setStyleSheet(QString());
                masterMute->setStyleSheet(ss);
            }
        }
        QWidget::changeEvent(e);
    }

    void hideEvent(QHideEvent*) override
    {
        timer->stop();
        if (Mixer* m = mixerGetGlobalMixer()) mixerEnableDetailMeters(m, 0);
    }

    void showEvent(QShowEvent*) override
    {
        if (!timer->isActive()) {
            if (Mixer* m = mixerGetGlobalMixer()) mixerEnableDetailMeters(m, 1);
            timer->start(33);
        }
    }

private:
    /* ---- master ---- */
    QWidget* buildMaster()
    {
        auto* panel = new QFrame;
        panel->setFrameShape(QFrame::StyledPanel);
        auto* v = new QVBoxLayout(panel);
        masterTitle = caption(QString(), QColor(), 0.95);
        v->addWidget(masterTitle);
        v->addWidget(rule(QColor(), 0));
        auto* h = new QHBoxLayout;
        masterMeter = new Meter(2);
        masterFader = new Fader(75, true);
        h->addStretch(1);
        h->addWidget(masterMeter);
        h->addSpacing(4);
        h->addWidget(masterFader);
        h->addStretch(1);
        v->addLayout(h, 1);
        masterMute = toggle("M", QColor(0xe5, 0x48, 0x4d), u8(langMenuToolsMixer()));
        auto* mrow = new QHBoxLayout;
        mrow->addStretch(1);
        mrow->addWidget(masterMute);
        mrow->addStretch(1);
        v->addLayout(mrow);
        masterFader->changed = [](int vol) {
            Properties* p = propGetGlobalProperties();
            if (p == NULL) return;
            p->sound.masterVolume = vol;
            mixerSetMasterVolume(mixerGetGlobalMixer(), vol);
            refreshDialogs();
        };
        connect(masterMute, &QToolButton::clicked, this, [](bool on) {
            Properties* p = propGetGlobalProperties();
            if (p == NULL) return;
            p->sound.masterEnable = !on;
            mixerEnableMaster(mixerGetGlobalMixer(), !on);
            refreshDialogs();
        });
        panel->setMinimumWidth(fontMetrics().height() * 5);
        return panel;
    }

    /* ---- building the panels ---- */
    void rebuild(MixerInstanceInfo* info, int count)
    {
        for (ChipView& c : chips) delete c.panel;
        chips.clear();
        while (QLayoutItem* it = rowLayout->takeAt(0)) delete it;

        int perType[MIXER_CHANNEL_TYPE_COUNT] = { 0 };
        for (int i = 0; i < count; i++) {
            if (info[i].index >= 1 && info[i].type >= 0 && info[i].type < MIXER_CHANNEL_TYPE_COUNT) perType[info[i].type]++;
        }
        std::vector<MixerInstanceInfo> list;
        for (int i = 0; i < count; i++) if (info[i].index >= 1) list.push_back(info[i]);
        std::stable_sort(list.begin(), list.end(), [](const MixerInstanceInfo& a, const MixerInstanceInfo& b) {
            if (a.type != b.type)   return typeRank(a.type) < typeRank(b.type);
            if (a.slot != b.slot)   return a.slot < b.slot;
            if (a.sslot != b.sslot) return a.sslot < b.sslot;
            return a.index < b.index;
        });

        Mixer* mixer = mixerGetGlobalMixer();
        for (const MixerInstanceInfo& in : list) {
            ChipView c;
            c.info = in;
            c.shared = in.type >= 0 && in.type < MIXER_CHANNEL_TYPE_COUNT && perType[in.type] > 1;
            buildChip(mixer, c, list);
            chips.push_back(c);
            rowLayout->addWidget(chips.back().panel);
        }
        rowLayout->addStretch(1);
        applyFolds();
        wire();
    }

    QString chipTitle(const MixerInstanceInfo& in, bool shared, const std::vector<MixerInstanceInfo>& all)
    {
        const char* name = in.name;
        bool slotted = in.slot >= 0 && shared;
        if (name[0]) {
            slotted = false;
            for (const MixerInstanceInfo& o : all) {
                if (&o != &in && o.handle != in.handle && o.type == in.type && !strcmp(o.name, name)) slotted = in.slot >= 0;
            }
        }
        QString t = name[0] ? QString("%1 %2").arg(typeName(in.type), u8(name)) : QString(typeName(in.type));
        if (slotted) t += QString(" (Slot %1-%2)").arg(in.slot).arg(in.sslot);
        if (in.index > 1 && !name[0]) t += QString(" %1").arg(in.index);
        return t;
    }

    void buildChip(Mixer* mixer, ChipView& c, const std::vector<MixerInstanceInfo>& all)
    {
        QColor color = hex(typeColor(lookType(c.info)));
        QColor colorInk = ink(color, palette());
        c.panel = new QFrame;
        c.panel->setFrameShape(QFrame::StyledPanel);
        auto* v = new QVBoxLayout(c.panel);
        int pad = qMax(2, fontMetrics().height() / 5);
        v->setContentsMargins(pad * 2, pad, pad * 2, pad * 2);
        v->setSpacing(pad);

        /* header: colour, title, engine, fold */
        auto* head = new QHBoxLayout;
        auto* swatch = rule(color, fontMetrics().height() / 2);
        swatch->setFixedHeight(fontMetrics().height() * 2 / 3);
        head->addWidget(swatch);
        auto* title = new QLabel(chipTitle(c.info, c.shared, all));
        QFont tf = title->font();
        tf.setBold(true);
        title->setFont(tf);
        head->addWidget(title);
        const char* engine = engineName(c.info.type);
        if (engine[0]) {
            auto* e = dim(caption(u8(engine), QColor(), 0.85, false));
            head->addWidget(e);
        }
        head->addStretch(1);
        c.fold = new QToolButton;
        c.fold->setAutoRaise(true);
        c.fold->setFocusPolicy(Qt::NoFocus);
        head->addWidget(c.fold);
        v->addLayout(head);

        auto* strips = new QHBoxLayout;
        strips->setSpacing(pad * 3);

        /* All: pan, stereo meter, fader, M S */
        auto* all_ = new QFrame;
        all_->setFrameShape(QFrame::StyledPanel);
        all_->setBackgroundRole(QPalette::AlternateBase);
        all_->setAutoFillBackground(true);
        auto* av = new QVBoxLayout(all_);
        av->setContentsMargins(pad, pad, pad, pad);
        av->setSpacing(pad);
        c.pan = new PanKnob;
        auto* panRow = new QHBoxLayout;
        panRow->addWidget(dim(caption("L", QColor(), 0.75, false)));
        panRow->addWidget(c.pan);
        panRow->addWidget(dim(caption("R", QColor(), 0.75, false)));
        av->addLayout(panRow);
        av->addWidget(caption(u8(tx("All")).toUpper(), colorInk));
        av->addWidget(rule(color, 0));
        auto* mf = new QHBoxLayout;
        c.meter = new Meter(2);
        c.fader = new Fader(100, true);
        mf->addWidget(c.fader);
        mf->addWidget(c.meter);
        av->addLayout(mf, 1);
        auto* ms = new QHBoxLayout;
        c.mute_ = toggle("M", QColor(0xe5, 0x48, 0x4d), QString());
        c.solo_ = toggle("S", QColor(0xf5, 0xb7, 0x0a), QString());
        ms->addWidget(c.mute_);
        ms->addWidget(c.solo_);
        av->addLayout(ms);
        strips->addWidget(all_);

        /* voices, in their groups */
        MixerVoiceInfo vi[MIXER_MAX_VOICES];
        int n = mixerGetVoices(mixer, c.info.handle, vi, MIXER_MAX_VOICES);
        c.voicesBox = new QWidget;
        auto* vrow = new QHBoxLayout(c.voicesBox);
        vrow->setContentsMargins(0, 0, 0, 0);
        vrow->setSpacing(pad * 3);
        int from = 0;
        while (from < n) {
            int cls = voiceClass(vi[from]);
            int to = from + 1;
            while (to < n && voiceClass(vi[to]) == cls) to++;
            QColor gc = hex(classColor(lookType(c.info), cls));
            auto* group = new QVBoxLayout;
            group->setSpacing(pad);
            group->addWidget(caption(className(lookType(c.info), cls), ink(gc, palette())));
            group->addWidget(rule(gc, 0));
            auto* gs = new QHBoxLayout;
            gs->setSpacing(pad);
            for (int k = from; k < to; k++) {
                VoiceStrip s;
                s.box = new QWidget;
                auto* sv = new QVBoxLayout(s.box);
                sv->setContentsMargins(0, 0, 0, 0);
                sv->setSpacing(pad);
                s.name = caption(u8(vi[k].name), QColor(), 0.8);
                sv->addWidget(s.name);
                auto* mfv = new QHBoxLayout;
                mfv->setSpacing(3);
                s.meter = new Meter(1);
                s.fader = new Fader(100, false);
                mfv->addWidget(s.meter);
                mfv->addWidget(s.fader);
                sv->addLayout(mfv, 1);
                auto* b = new QHBoxLayout;
                b->setSpacing(2);
                s.mute = toggle("M", QColor(0xe5, 0x48, 0x4d), QString());
                s.solo = toggle("S", QColor(0xf5, 0xb7, 0x0a), QString());
                int bw = s.mute->height();
                s.mute->setFixedWidth(bw);
                s.solo->setFixedWidth(bw);
                b->addWidget(s.mute);
                b->addWidget(s.solo);
                sv->addLayout(b);
                gs->addWidget(s.box);
                c.voices.push_back(s);
            }
            group->addLayout(gs, 1);
            vrow->addLayout(group);
            from = to;
        }
        c.vVolume.assign(n, 100);
        c.vMute.assign(n, 0);
        c.vSolo.assign(n, 0);
        strips->addWidget(c.voicesBox);
        if (n == 0) c.fold->hide();
        v->addLayout(strips, 1);
    }

    /* Connections, by index into chips (the vector is complete by now). */
    void wire()
    {
        for (size_t i = 0; i < chips.size(); i++) {
            ChipView& c = chips[i];
            connect(c.fold, &QToolButton::clicked, this, [this, i]() {
                long k = chipKey(chips[i].info);
                folded[k] = !folded[k];
                applyFolds();
            });
            connect(c.pan, &QDial::valueChanged, this, [this, i](int pan) {
                setTypePan(chips[i].info.type, pan);
                c_panTip(i);
            });
            c.fader->changed = [this, i](int vol) {
                ChipView& c = chips[i];
                c.volume = vol;
                setChip(c, c.volume, c.mute, c.solo);
            };
            connect(c.mute_, &QToolButton::clicked, this, [this, i]() { toggleChipMute(chips[i]); });
            connect(c.solo_, &QToolButton::clicked, this, [this, i](bool on) {
                ChipView& c = chips[i];
                c.solo = on;
                setChip(c, c.volume, c.mute, c.solo);
            });
            for (size_t v = 0; v < c.voices.size(); v++) {
                VoiceStrip& s = c.voices[v];
                s.fader->changed = [this, i, v](int vol) {
                    ChipView& c = chips[i];
                    c.vVolume[v] = vol;
                    setVoice(c, (int)v, vol, c.vMute[v], c.vSolo[v]);
                };
                connect(s.mute, &QToolButton::clicked, this, [this, i, v](bool on) {
                    ChipView& c = chips[i];
                    c.vMute[v] = on;
                    setVoice(c, (int)v, c.vVolume[v], c.vMute[v], c.vSolo[v]);
                });
                connect(s.solo, &QToolButton::clicked, this, [this, i, v](bool on) {
                    ChipView& c = chips[i];
                    c.vSolo[v] = on;
                    setVoice(c, (int)v, c.vVolume[v], c.vMute[v], c.vSolo[v]);
                });
            }
        }
    }

    void c_panTip(size_t i)
    {
        ChipView& c = chips[i];
        c.pan->setToolTip(u8(tx("Pan")) + " " + figureTip(panText(c.pan->value()), 3));
        if (c.pan->isSliderDown()) QToolTip::showText(QCursor::pos(), figureTip(panText(c.pan->value()), 3), c.pan);
    }

    /* ---- mixer calls (as the ImGui window) ---- */
    void setChip(const ChipView& c, int volume, int mute, int solo)
    {
        mixerSetInstance(mixerGetGlobalMixer(), c.info.type, c.info.slot, c.info.sslot, c.info.index, volume, mute, solo);
    }

    void setVoice(const ChipView& c, int v, int volume, int mute, int solo)
    {
        mixerSetVoice(mixerGetGlobalMixer(), c.info.type, c.info.slot, c.info.sslot, c.info.index, v, volume, mute, solo);
    }

    static bool typeMuted(int type)
    {
        Properties* p = propGetGlobalProperties();
        return p != NULL && type >= 0 && type < MIXER_CHANNEL_TYPE_COUNT && !p->sound.mixerChannel[type].enable;
    }

    static void setTypeMute(int type, bool mute)
    {
        Properties* p = propGetGlobalProperties();
        if (p != NULL && type >= 0 && type < MIXER_CHANNEL_TYPE_COUNT) {
            p->sound.mixerChannel[type].enable = !mute;
            mixerEnableChannelType(mixerGetGlobalMixer(), type, !mute);
            refreshDialogs();
        }
    }

    static void setTypePan(int type, int pan)
    {
        Properties* p = propGetGlobalProperties();
        if (p != NULL && type >= 0 && type < MIXER_CHANNEL_TYPE_COUNT) {
            p->sound.mixerChannel[type].pan = pan;
            mixerSetChannelTypePan(mixerGetGlobalMixer(), type, pan);
            refreshDialogs();
        }
    }

    static bool chipMuted(const ChipView& c) { return c.mute || typeMuted(c.info.type); }

    /* The only chip of its type mutes the type, as the Sound Mixer does. One of
    ** several mutes itself for this run only; unmuting it while the whole type
    ** is muted keeps the others of the type silent. */
    void toggleChipMute(ChipView& c)
    {
        if (!chipMuted(c)) {
            if (c.shared) {
                c.mute = 1;
                setChip(c, c.volume, 1, c.solo);
            }
            else {
                setTypeMute(c.info.type, true);
            }
            return;
        }
        if (typeMuted(c.info.type)) {
            for (ChipView& o : chips) {
                if (&o == &c || o.info.type != c.info.type) continue;
                for (size_t v = 0; v < o.voices.size(); v++) {
                    if (o.vSolo[v]) {
                        o.vSolo[v] = 0;
                        setVoice(o, (int)v, o.vVolume[v], o.vMute[v], 0);
                    }
                }
                if (!o.mute || o.solo) {
                    o.mute = 1;
                    o.solo = 0;
                    setChip(o, o.volume, 1, 0);
                }
            }
            setTypeMute(c.info.type, false);
        }
        if (c.mute) {
            c.mute = 0;
            setChip(c, c.volume, 0, c.solo);
        }
    }

    void clearSolos()
    {
        for (ChipView& c : chips) {
            if (c.solo) { c.solo = 0; setChip(c, c.volume, c.mute, 0); }
            for (size_t v = 0; v < c.voices.size(); v++) {
                if (c.vSolo[v]) { c.vSolo[v] = 0; setVoice(c, (int)v, c.vVolume[v], c.vMute[v], 0); }
            }
        }
    }

    /* ---- folding ---- */
    bool anyChipFolded() const
    {
        for (const ChipView& c : chips) {
            auto it = folded.find(chipKey(c.info));
            if (!c.voices.empty() && it != folded.end() && it->second) return true;
        }
        return false;
    }

    void applyFolds()
    {
        for (ChipView& c : chips) {
            auto it = folded.find(chipKey(c.info));
            bool f = it != folded.end() && it->second;
            c.voicesBox->setVisible(!f);
            c.fold->setIcon(lineIcon(f ? "maximize" : "minimize"));
            c.fold->setToolTip(f ? u8(tx("Expand the channels")) : u8(tx("Collapse the channels")));
        }
        updateFoldButton();
    }

    void updateFoldButton()
    {
        foldAll->setText(anyChipFolded() ? u8(tx("Expand all")) : u8(tx("Collapse all")));
    }

    /* ---- every frame ---- */
    void tick()
    {
        Mixer* mixer = mixerGetGlobalMixer();
        if (mixer == NULL) return;
        MixerInstanceInfo info[MAX_CHIPS];
        UInt32 gen = 0;
        int count = qMin(mixerGetInstances(mixer, info, MAX_CHIPS, &gen), MAX_CHIPS);
        if (gen != generation) {
            generation = gen;
            rebuild(info, count);
        }

        Properties* p = propGetGlobalProperties();
        int solos = 0;
        for (ChipView& c : chips) {
            const MixerInstanceInfo& in = c.info;
            mixerGetInstanceSetting(mixer, in.type, in.slot, in.sslot, in.index, -1, &c.volume, &c.mute, &c.solo);
            solos += c.solo != 0;
            c.fader->setValue(c.volume);
            {
                QSignalBlocker b1(c.mute_), b2(c.solo_), b3(c.pan);
                c.mute_->setChecked(chipMuted(c));
                c.solo_->setChecked(c.solo != 0);
                int pan = p != NULL && in.type >= 0 && in.type < MIXER_CHANNEL_TYPE_COUNT ? p->sound.mixerChannel[in.type].pan : 50;
                if (!c.pan->isSliderDown()) c.pan->setValue(pan);
                c.pan->setToolTip(u8(tx("Pan")) + " " + figureTip(panText(c.pan->value()), 3));
            }
            c.meter->setLevels(mixerMeterGetInstancePercent(mixer, in.handle, 0),
                               mixerMeterGetInstancePercent(mixer, in.handle, 1));
            if (c.voices.empty() || !c.voicesBox->isVisible()) {
                for (size_t v = 0; v < c.voices.size(); v++) {
                    mixerGetInstanceSetting(mixer, in.type, in.slot, in.sslot, in.index, (int)v,
                                            &c.vVolume[v], &c.vMute[v], &c.vSolo[v]);
                    solos += c.vSolo[v] != 0;
                }
                continue;
            }
            MixerVoiceInfo vi[MIXER_MAX_VOICES];
            int n = qMin(mixerGetVoices(mixer, in.handle, vi, MIXER_MAX_VOICES), (int)c.voices.size());
            for (int v = 0; v < n; v++) {
                VoiceStrip& s = c.voices[v];
                mixerGetInstanceSetting(mixer, in.type, in.slot, in.sslot, in.index, v,
                                        &c.vVolume[v], &c.vMute[v], &c.vSolo[v]);
                solos += c.vSolo[v] != 0;
                bool dead = !vi[v].live, idle = !dead && vi[v].idle;
                s.fader->setValue(c.vVolume[v]);
                s.fader->setEnabled(!dead);
                s.meter->setLevels(dead ? 0 : mixerMeterGetVoicePercent(mixer, in.handle, v));
                s.meter->setDimmed(dead || idle);
                s.name->setEnabled(!dead && !idle);
                QSignalBlocker b1(s.mute), b2(s.solo);
                s.mute->setChecked(c.vMute[v] != 0);
                s.solo->setChecked(c.vSolo[v] != 0);
                s.mute->setEnabled(!dead || c.vMute[v]);
                s.solo->setEnabled(!dead || c.vSolo[v]);
                QString tip = dead ? u8(tx("This engine has no per-channel output"))
                            : idle ? u8(tx("Not used in the chip's current mode")) : QString();
                if (s.box->toolTip() != tip) s.box->setToolTip(tip);
                bool overridden = c.vSolo[v] && c.solo;
                s.solo->setToolTip(overridden ? u8(tx("The whole chip is soloed, so this channel's solo has no effect")) : QString());
            }
        }

        clearSolo->setEnabled(solos > 0);
        soloBadge->setVisible(solos > 0);
        if (solos > 0) soloBadge->setText(u8(tx("Solo: %1")).arg(solos));

        masterMeter->setLevels(mixerMeterGetMasterPercent(mixer, 0), mixerMeterGetMasterPercent(mixer, 1));
        if (p != NULL) {
            masterFader->setValue(p->sound.masterVolume);
            QSignalBlocker b(masterMute);
            masterMute->setChecked(!p->sound.masterEnable);
        }
    }

    std::vector<ChipView> chips;
    std::map<long, bool> folded;
    UInt32 generation = ~0u;
    QTimer* timer;
    QScrollArea* scroll;
    QWidget* row;
    QHBoxLayout* rowLayout;
    QLabel* soloBadge;
    QPushButton *clearSolo, *foldAll;
    QLabel* masterTitle;
    Meter* masterMeter;
    Fader* masterFader;
    QToolButton* masterMute = nullptr;
};

DetailedMixerWindow* window = nullptr;

} // namespace

void openDetailedMixer()
{
    if (window == nullptr) window = new DetailedMixerWindow;
    window->retranslate();
    window->open();
}

} // namespace qbm
