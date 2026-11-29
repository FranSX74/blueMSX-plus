/*****************************************************************************
** QblueMSX - Tools > Live MIDI Mixer, in Qt
**
** One panel per chip the live MIDI output converts (PSG, SCC, MSX-MUSIC),
** a strip per voice: what it plays, its level, mute and solo, and the MIDI
** channel it got. The All strip is the chip's channel volume (CC 7, the one
** of Properties > Ports, kept there). A panel beside them shows the tempo the
** MIDI clock follows. The same calls as the Dear ImGui window
** (Common/ImGuiTools/LiveMidiMixer.cpp); the voice settings last the
** session and apply on MidiRecorder's next tick.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#include "QtApp.h"
#include "QtMixerWidgets.h"
#include "FrontendText.h"

extern "C" {
#include "MidiRecorder.h"
#include "Properties.h"
}

#include <QHBoxLayout>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>

namespace qbm {
namespace {

QString u8(const char* s) { return QString::fromUtf8(s ? s : ""); }

struct ChipDesc {
    MidiRecChip  kind;
    const char*  title;
    const char*  engine;
    unsigned int color;
    int          voices;     /* the drums included */
    int          drums;      /* their index, or -1 */
};

/* The detailed mixer's colours for these chips. */
const ChipDesc chipDescs[3] = {
    { MIDIREC_PSG,  "PSG",       "AY-3-8910", 0x5fe39a, 4, 3 },
    { MIDIREC_SCC,  "SCC",       "Konami",    0x4cc9ff, 5, -1 },
    { MIDIREC_OPLL, "MSX-MUSIC", "YM2413",    0xff8a65, 10, 9 },
};
const unsigned int DRUM_COLOR = 0xff6fb5;   /* the detailed mixer's rhythm */

unsigned allBits(const ChipDesc& c) { return (1u << c.voices) - 1; }

bool anySolo()
{
    for (const ChipDesc& c : chipDescs) {
        if (midiRecGetSolo(c.kind)) return true;
    }
    return false;
}

QString voiceName(const ChipDesc& c, int v)
{
    if (v == c.drums) return u8(c.kind == MIDIREC_PSG ? tx("Noise") : tx("Rhythm"));
    if (c.kind == MIDIREC_PSG) return QString(QChar('A' + v));
    return QString::number(v + 1);
}

int* chipVolumeProperty(MidiRecChip kind)
{
    Properties* p = propGetGlobalProperties();
    return kind == MIDIREC_PSG ? &p->sound.ChipMidi.volumePsg
         : kind == MIDIREC_SCC ? &p->sound.ChipMidi.volumeScc : &p->sound.ChipMidi.volumeMsxMusic;
}

/* A translated text with one %d: the figure in the mono font at a fixed
** width, so the words around it stay put while it changes. */
QString tipWith(const char* fmt, int value, int width, int second = 0)
{
    QString f = u8(fmt);
    int at = f.indexOf("%d");
    if (at < 0) return f.toHtmlEscaped();
    QString rest = f.mid(at + 2);
    rest.replace("%d", QString::number(second));
    rest.replace("%%", "%");
    QString head = f.left(at);
    head.replace("%%", "%");
    QString html = head.toHtmlEscaped() + figureTip(QString::number(value), width) + rest.toHtmlEscaped();
    html.replace("\n", "<br>");
    return "<p style=\"white-space:pre\">" + html + "</p>";
}

/* A light per beat of the bar: the downbeat red, the others green. */
class BeatLights : public QWidget {
public:
    BeatLights() { setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed); }
    void set(int count, int lit)
    {
        if (count == n && lit == beat) return;
        n = qBound(1, count, 12);
        beat = lit;
        update();
    }
    QSize sizeHint() const override { int d = fontMetrics().height(); return QSize(n * d * 3 / 2, d); }
protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        qreal d = qMin<qreal>(height() - 2, (width() - 2) / (n * 1.5));
        qreal gap = d / 2, x = (width() - (n * d + (n - 1) * gap)) / 2, y = (height() - d) / 2;
        for (int i = 0; i < n; i++) {
            QColor c = i == 0 ? QColor(0xe5, 0x48, 0x4d) : QColor(0x3f, 0xb9, 0x50);
            if (beat != i) c.setAlphaF(0.22);
            p.setPen(QPen(palette().color(QPalette::Shadow), 1));
            p.setBrush(c);
            p.drawEllipse(QRectF(x + 0.5, y + 0.5, d - 1, d - 1));
            x += d + gap;
        }
    }
private:
    int n = 4, beat = -1;
};

struct VoiceStrip {
    QWidget* box;
    QLabel *name, *channel;
    Meter* meter;
    Fader* fader;
    QToolButton *mute, *solo;
    float shown = 0;
    unsigned seenHits = 0;
};

struct ChipPanel {
    const ChipDesc* desc;
    QFrame* panel;
    QLabel* title;
    QLabel* cc;
    Fader* volume;
    QToolButton *mute, *solo;
    std::vector<VoiceStrip> voices;
};

class LiveMidiMixerWindow : public QWidget {
public:
    LiveMidiMixerWindow() : QWidget(mainWindow(), Qt::Window)
    {
        /* The chips on the left (PSG and SCC side by side, MSX-MUSIC under
        ** them), a column as wide as the tempo on the right. */
        auto* top = new QHBoxLayout(this);
        int pad = fontMetrics().height() / 3;
        top->setContentsMargins(pad, pad, pad, pad);
        top->setSpacing(pad);

        body = new QWidget;
        top->addWidget(body, 1);

        auto* side = new QVBoxLayout;
        side->setSpacing(pad);
        allOn = new QPushButton;
        allOff = new QPushButton;
        clearSolo = new QPushButton;
        for (QPushButton* b : { allOn, allOff, clearSolo }) {
            b->setFocusPolicy(Qt::NoFocus);
            side->addWidget(b);
        }
        status = new QLabel;
        status->setTextFormat(Qt::PlainText);
        status->setWordWrap(true);
        status->setAlignment(Qt::AlignCenter);
        side->addWidget(status);
        side->addWidget(buildTempo(), 1);
        auto* column = new QWidget;
        column->setLayout(side);
        side->setContentsMargins(0, 0, 0, 0);
        column->setFixedWidth(fontMetrics().height() * 12);
        top->addWidget(column);
        connect(allOn, &QPushButton::clicked, this, []() {
            for (const ChipDesc& c : chipDescs) midiRecSetMuted(c.kind, 0);
        });
        connect(allOff, &QPushButton::clicked, this, []() {
            for (const ChipDesc& c : chipDescs) midiRecSetMuted(c.kind, allBits(c));
        });
        connect(clearSolo, &QPushButton::clicked, this, []() {
            for (const ChipDesc& c : chipDescs) midiRecSetSolo(c.kind, 0);
        });

        timer = new QTimer(this);
        connect(timer, &QTimer::timeout, this, [this]() { tick(); });
        build();
        retranslate();
        /* Two rows of panels: short, as the detailed mixer. */
        resize(sizeHint().width(), fontMetrics().height() * 30);
    }

    void open()
    {
        retranslate();
        tick();
        timer->start(33);
        show();
        raise();
        activateWindow();
    }

    void retranslate()
    {
        setWindowTitle(u8(tx("Live MIDI Mixer")));
        allOn->setText(u8(tx("All Voices On")));
        allOff->setText(u8(tx("All Voices Off")));
        clearSolo->setText(u8(tx("Clear Solo")));
        tempoTitle->setText(u8(tx("Tempo")).toUpper());
        for (ChipPanel& c : chips) {
            c.mute->setToolTip(u8(tx("Mute every voice of the chip")));
            c.solo->setToolTip(u8(tx("Solo every voice of the chip")));
            for (size_t v = 0; v < c.voices.size(); v++) {
                c.voices[v].name->setText(voiceName(*c.desc, (int)v));
                c.voices[v].mute->setToolTip(u8(tx("Mute: no notes (it keeps its channel)")));
                c.voices[v].solo->setToolTip(u8(tx("Solo: only the solo voices sound")));
            }
        }
    }

protected:
    void changeEvent(QEvent* e) override
    {
        if (e->type() == QEvent::PaletteChange || e->type() == QEvent::StyleChange) rebuildPending = true;
        QWidget::changeEvent(e);
    }
    void hideEvent(QHideEvent*) override { timer->stop(); }
    void showEvent(QShowEvent*) override { if (!timer->isActive()) timer->start(33); }

private:
    /* ---- building ---- */
    void build()
    {
        chips.clear();
        delete body->layout();
        for (QWidget* w : body->findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly)) delete w;

        auto* rows = new QVBoxLayout(body);
        int pad = fontMetrics().height() / 3;
        rows->setContentsMargins(0, 0, 0, 0);
        rows->setSpacing(pad);
        for (int k = 0; k < 3; k++) {
            chips.push_back(ChipPanel());
            buildChip(chips.back(), chipDescs[k]);
        }
        auto* first = new QHBoxLayout;
        first->setSpacing(pad);
        first->addWidget(chips[0].panel);
        first->addWidget(chips[1].panel);
        first->addStretch(1);
        auto* second = new QHBoxLayout;
        second->addWidget(chips[2].panel);
        second->addStretch(1);
        rows->addLayout(first, 1);
        rows->addLayout(second, 1);
        wire();
        rebuildPending = false;
    }

    QFrame* panelFrame(QVBoxLayout*& v)
    {
        auto* f = new QFrame;
        f->setFrameShape(QFrame::StyledPanel);
        v = new QVBoxLayout(f);
        int pad = qMax(2, fontMetrics().height() / 5);
        v->setContentsMargins(pad * 2, pad, pad * 2, pad * 2);
        v->setSpacing(pad);
        return f;
    }

    void buildChip(ChipPanel& c, const ChipDesc& d)
    {
        QColor color = hex(d.color);
        int pad = qMax(2, fontMetrics().height() / 5);
        QVBoxLayout* v;
        c.desc = &d;
        c.panel = panelFrame(v);

        auto* head = new QHBoxLayout;
        auto* swatch = rule(color, fontMetrics().height() / 2);
        swatch->setFixedHeight(fontMetrics().height() * 2 / 3);
        head->addWidget(swatch);
        c.title = new QLabel(d.title);
        QFont tf = c.title->font();
        tf.setBold(true);
        c.title->setFont(tf);
        head->addWidget(c.title);
        head->addWidget(dim(caption(d.engine, QColor(), 0.85, false)));
        head->addStretch(1);
        v->addLayout(head);

        auto* strips = new QHBoxLayout;
        strips->setSpacing(pad * 3);

        /* All: channel volume (CC 7) and the chip's mute and solo */
        auto* all = new QFrame;
        all->setFrameShape(QFrame::StyledPanel);
        all->setBackgroundRole(QPalette::AlternateBase);
        all->setAutoFillBackground(true);
        auto* av = new QVBoxLayout(all);
        av->setContentsMargins(pad, pad, pad, pad);
        av->setSpacing(pad);
        av->addWidget(caption(u8(tx("All")).toUpper(), ink(color, palette())));
        av->addWidget(rule(color, 0));
        c.cc = dim(caption(QString(), QColor(), 0.8, false));
        c.cc->setFont([&]() { QFont f = monoFont(); f.setPointSizeF(c.cc->font().pointSizeF()); return f; }());
        av->addWidget(c.cc);
        c.volume = new Fader(midiRecDefaultVolume(d.kind), true);
        c.volume->setRange(127);
        c.volume->setMarks({ { "0", 0 }, { "32", 32 }, { "64", 64 }, { "96", 96 }, { "127", 127 } });
        const MidiRecChip kind = d.kind;
        c.volume->setTipText([kind](int vol) {
            return tipWith(tx("Channel volume of the chip's voices (CC 7): %d\nDouble click: %d"), vol, 3,
                           midiRecDefaultVolume(kind));
        });
        auto* fr = new QHBoxLayout;
        fr->addStretch(1);
        fr->addWidget(c.volume);
        fr->addStretch(1);
        av->addLayout(fr, 1);
        auto* ms = new QHBoxLayout;
        c.mute = toggle("M", QColor(0xe5, 0x48, 0x4d), QString());
        c.solo = toggle("S", QColor(0xf5, 0xb7, 0x0a), QString());
        ms->addWidget(c.mute);
        ms->addWidget(c.solo);
        av->addLayout(ms);
        strips->addWidget(all);

        /* voices */
        for (int k = 0; k < d.voices; k++) {
            VoiceStrip s;
            QColor vc = hex(k == d.drums ? DRUM_COLOR : d.color);
            s.box = new QWidget;
            auto* sv = new QVBoxLayout(s.box);
            sv->setContentsMargins(0, 0, 0, 0);
            sv->setSpacing(pad);
            s.name = caption(QString(), k == d.drums ? ink(vc, palette()) : QColor(), 0.8);
            sv->addWidget(s.name);
            sv->addWidget(rule(vc, 0));
            s.channel = dim(caption(QString(), QColor(), 0.75, false));
            QFont mf = monoFont();
            mf.setPointSizeF(s.channel->font().pointSizeF());
            s.channel->setFont(mf);
            sv->addWidget(s.channel);
            auto* mfv = new QHBoxLayout;
            mfv->setSpacing(3);
            s.meter = new Meter(1);
            s.fader = new Fader(100, false);
            s.fader->setMarks({});
            s.fader->setRange(100);
            const bool drum = k == d.drums;
            s.fader->setTipText([drum](int level) {
                return tipWith(drum ? tx("Level %d %% (of the velocity)") : tx("Level %d %% (of the chip's volume)"),
                               level, 3);
            });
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
            strips->addWidget(s.box);
            c.voices.push_back(s);
        }
        v->addLayout(strips, 1);
    }

    QWidget* buildTempo()
    {
        QVBoxLayout* v;
        QFrame* f = panelFrame(v);
        tempoTitle = new QLabel;
        QFont tf = tempoTitle->font();
        tf.setBold(true);
        tempoTitle->setFont(tf);
        v->addWidget(tempoTitle);
        v->addStretch(1);
        bpm = new QLabel("---");
        bpm->setAlignment(Qt::AlignCenter);
        bpm->setFont(monoFont(font().pointSizeF() * 2.6));
        v->addWidget(bpm);
        v->addWidget(dim(caption("BPM", QColor(), 0.85, true)));
        v->addSpacing(fontMetrics().height() / 2);
        bar = new QLabel("-/-");
        bar->setAlignment(Qt::AlignCenter);
        bar->setFont(monoFont(font().pointSizeF() * 1.5));
        v->addWidget(bar);
        lights = new BeatLights;
        v->addWidget(lights);
        v->addStretch(1);
        clock = dim(caption(QString(), QColor(), 0.85, false));
        clock->setWordWrap(true);
        v->addWidget(clock);
        return f;
    }

    void wire()
    {
        for (ChipPanel& c : chips) {
            const ChipDesc* d = c.desc;
            c.volume->changed = [d](int vol) {
                midiRecSetVolume(d->kind, vol);
                *chipVolumeProperty(d->kind) = vol;
                refreshDialogs();
            };
            connect(c.mute, &QToolButton::clicked, this, [d]() {
                unsigned all = allBits(*d);
                midiRecSetMuted(d->kind, (midiRecGetMuted(d->kind) & all) == all ? 0 : all);
            });
            connect(c.solo, &QToolButton::clicked, this, [d]() {
                unsigned all = allBits(*d);
                midiRecSetSolo(d->kind, (midiRecGetSolo(d->kind) & all) == all ? 0 : all);
            });
            for (size_t k = 0; k < c.voices.size(); k++) {
                VoiceStrip& s = c.voices[k];
                const int v = (int)k;
                s.fader->changed = [d, v](int level) { midiRecSetVoiceLevel(d->kind, v, level); };
                connect(s.mute, &QToolButton::clicked, this, [d, v]() {
                    midiRecSetMuted(d->kind, midiRecGetMuted(d->kind) ^ (1u << v));
                });
                connect(s.solo, &QToolButton::clicked, this, [d, v]() {
                    midiRecSetSolo(d->kind, midiRecGetSolo(d->kind) ^ (1u << v));
                });
            }
        }
    }

    /* ---- every frame ---- */
    void tick()
    {
        if (rebuildPending) {
            build();
            retranslate();
        }
        bool on = midiRecLiveIsOn() != 0;
        Properties* p = propGetGlobalProperties();
        /* Off, the tempo panel says so. */
        status->setVisible(on);
        if (on) status->setText(QString("MIDI: %1").arg(u8(p->sound.ChipMidi.name)));
        bool solos = anySolo();
        clearSolo->setEnabled(solos);

        for (ChipPanel& c : chips) {
            const ChipDesc& d = *c.desc;
            MidiRecVoice info[10] = {};
            bool here = midiRecLiveVoices(d.kind, info, 10) > 0;
            c.title->setEnabled(here);
            unsigned muted = midiRecGetMuted(d.kind), solo = midiRecGetSolo(d.kind), all = allBits(d);
            int vol = midiRecGetVolume(d.kind);
            c.volume->setValue(vol);
            c.cc->setText(QString("CC 7: %1").arg(vol, 3));
            {
                QSignalBlocker b1(c.mute), b2(c.solo);
                c.mute->setChecked((muted & all) == all);
                c.solo->setChecked((solo & all) == all);
            }
            for (int v = 0; v < d.voices; v++) {
                VoiceStrip& s = c.voices[v];
                unsigned bit = 1u << v;
                bool mute = (muted & bit) != 0, so = (solo & bit) != 0;
                bool silenced = mute || (solos && !so);

                QString ch, tip;
                if (!here)                    { ch = "-";   tip = u8(tx("No such chip in this machine")); }
                else if (info[v].channel == -2) { ch = "..."; tip = u8(tx("No channel yet: it gets one at its chip's first note")); }
                else if (info[v].channel < 0) { ch = "-";   tip = u8(tx("No MIDI channel left (16 at most)")); }
                else { ch = QString("ch %1").arg(info[v].channel + 1, 2); tip = QString::asprintf(tx("MIDI channel %d"), info[v].channel + 1); }
                if (s.channel->text() != ch) s.channel->setText(ch);
                if (s.channel->toolTip() != tip) s.channel->setToolTip(tip);

                /* the velocity sounding, falling back; a flash for the notes
                ** too short to be seen between two looks */
                int target = here ? info[v].activity : 0;
                if (here && info[v].hits != s.seenHits) {
                    s.seenHits = info[v].hits;
                    if (target == 0) target = 90;
                }
                s.shown = qMax((float)target, s.shown * 0.75f);
                if (s.shown < 2) s.shown = 0;
                s.meter->setLevels((int)(s.shown * 100 / 127));
                s.meter->setDimmed(!here || silenced);

                s.fader->setValue(midiRecGetVoiceLevel(d.kind, v));
                s.name->setEnabled(here && !silenced);
                QSignalBlocker b1(s.mute), b2(s.solo);
                s.mute->setChecked(mute);
                s.solo->setChecked(so);
            }
        }

        double tempo = 0;
        int beats = 4;
        int state = midiRecClockStatus(&tempo, &beats);
        bool known = on && state >= 1;
        bpm->setText(known ? QString::asprintf("%5.1f", tempo) : QStringLiteral("  ---"));
        QPalette bp = palette();
        QColor bc = !known ? palette().color(QPalette::PlaceholderText)
                  : state == 2 ? ink(QColor(0x5f, 0xe3, 0x9a), palette()) : ink(QColor(0xf5, 0xb7, 0x0a), palette());
        bp.setColor(QPalette::WindowText, bc);
        bpm->setPalette(bp);
        bar->setText(known ? QString("%1/4").arg(beats) : QStringLiteral("-/-"));
        bar->setEnabled(known);
        lights->set(known ? beats : 4, midiRecClockBeat());
        const char* what;
        if (!on) what = tx("The live MIDI output is off: choose a device in Properties > Ports");
        else if (state < 0) what = tx("MIDI clock off (Properties > Ports)");
        else if (state == 0) what = tx("Looking for the beat");
        else if (state == 1) what = tx("Found: the clock starts on the next downbeat");
        else what = tx("MIDI clock running");
        if (clock->text() != u8(what)) clock->setText(u8(what));
    }

    std::vector<ChipPanel> chips;
    QWidget* body;
    QTimer* timer;
    QLabel* status;
    QPushButton *allOn, *allOff, *clearSolo;
    QLabel *tempoTitle = nullptr, *bpm = nullptr, *bar = nullptr, *clock = nullptr;
    BeatLights* lights = nullptr;
    bool rebuildPending = false;
};

LiveMidiMixerWindow* window = nullptr;

} // namespace

void openLiveMidiMixer()
{
    if (window == nullptr) window = new LiveMidiMixerWindow;
    window->open();
}

} // namespace qbm
