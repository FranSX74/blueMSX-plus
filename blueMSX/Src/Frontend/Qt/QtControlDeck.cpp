/*****************************************************************************
** QblueMSX - Tools > Control Deck, in Qt
**
** A small window of transport controls in one row: run or pause, a frame or
** a screen update back and forward, stop; rewind and maximum speed while
** held; 100, 25 and 10 % speed; the state and the frame count; hard reset
** with the other resets under its arrow. The same calls as the Dear ImGui
** deck (Win32/ImGui/ControlDeck); a greyed-out control says in its tooltip
** why it cannot act now. It does not take the keyboard from the screen.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#include "QtApp.h"
#include "FrontendText.h"
#include "DeckPlatform.h"

extern "C" {
#include "Actions.h"
#include "ArchMenu.h"
#include "Emulator.h"
#include "Language.h"
#include "Platform.h"
#include "PlatformShortcuts.h"
#include "Properties.h"
}

#include <QApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QPainter>
#include <QTimer>
#include <QToolButton>

namespace qbm {
namespace {

QString u8(const char* s) { return QString::fromUtf8(s ? s : ""); }

/* The deck's holder bit for held actions, clear of the shortcut key slots. */
const unsigned DECK_HOLD_BIT = 1u << 31;

bool appExiting = false;

/* Why an action refuses, as the tip of its greyed-out control; NULL: it can. */
const char* refusalText(ActionRefusal why)
{
    switch (why) {
    case ACTION_REFUSED_DIR_GATE:      return tx("a directory is being chosen");
    case ACTION_REFUSED_STOPPED:       return tx("stopped");
    case ACTION_REFUSED_REVERSE:       return tx("playing in reverse");
    case ACTION_REFUSED_STEPPING_BACK: return tx("stepping back");
    case ACTION_REFUSED_REWIND_OFF:    return tx("reverse play is off in the settings");
    case ACTION_REFUSED_HOST_MEDIUM:   return tx("a physical drive is inserted or directory changes are unsaved");
    case ACTION_REFUSED_PACED:         return tx("another video chip drives the screen");
    /* A frame step under way: the button stays live, lit, and says it waits. */
    case ACTION_REFUSED_WAITING:
    default:                           return NULL;
    }
}

/* What a control does, or why it cannot now. */
QString tipOf(const QString& what, const char* whyNot)
{
    if (whyNot == NULL) return what;
    QString f = u8(tx("%s: not available while %s"));
    return f.replace(f.indexOf("%s"), 2, what).replace(f.indexOf("%s"), 2, u8(whyNot));
}

/* what, with the keys of its shortcut. */
QString withKey(const QString& what, int shortcut)
{
    if (shortcut < 0) return what;
    const char* keys = platformShortcutText((ShortcutId)shortcut);
    return keys != NULL && keys[0] ? QString("%1 (%2)").arg(what, u8(keys)) : what;
}

QToolButton* deckButton(const char* icon)
{
    auto* b = new QToolButton;
    b->setAutoRaise(true);
    b->setFocusPolicy(Qt::NoFocus);
    b->setIcon(lineIcon(icon));
    int s = b->fontMetrics().height();
    b->setIconSize(QSize(s, s));
    return b;
}

/* A coloured dot: running, paused or stopped. */
class Dot : public QWidget {
public:
    Dot() { int d = fontMetrics().height() / 2; setFixedSize(d, d); }
    void setColor(const QColor& c) { if (c != color) { color = c; update(); } }
protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        p.drawEllipse(rect());
    }
private:
    QColor color;
};

class ControlDeck : public QWidget {
public:
    ControlDeck() : QWidget(mainWindow(), Qt::Window | Qt::WindowDoesNotAcceptFocus)
    {
        setAttribute(Qt::WA_ShowWithoutActivating);
        auto* row = new QHBoxLayout(this);
        int pad = fontMetrics().height() / 3;
        row->setContentsMargins(pad, pad, pad, pad);
        row->setSpacing(1);
        int group = fontMetrics().height() * 2 / 3;

        run        = deckButton("play");
        backFrame  = deckButton("frame-back");
        frame      = deckButton("frame-forward");
        backChange = deckButton("change-back");
        change     = deckButton("change-forward");
        stop       = deckButton("square");
        rewind     = deckButton("rewind");
        fast       = deckButton("fast-forward");
        for (QToolButton* b : { run, backFrame, frame, backChange, change, stop }) row->addWidget(b);
        for (QToolButton* b : { backFrame, frame, backChange, change }) b->setCheckable(true);
        row->addSpacing(group);
        row->addWidget(rewind);
        row->addWidget(fast);
        for (QToolButton* b : { rewind, fast }) b->setCheckable(true);
        row->addSpacing(group);

        static const int pcts[3] = { 100, 25, 10 };
        for (int i = 0; i < 3; i++) {
            speeds[i] = new QToolButton;
            speeds[i]->setAutoRaise(true);
            speeds[i]->setCheckable(true);
            speeds[i]->setFocusPolicy(Qt::NoFocus);
            speeds[i]->setText(QString("%1%").arg(pcts[i]));
            row->addWidget(speeds[i]);
            const int pct = pcts[i];
            connect(speeds[i], &QToolButton::clicked, this, [pct]() { actionEmuSpeedPercent(pct); });
        }
        row->addSpacing(group);

        /* the state and the frame count, each as wide as its widest text so
        ** the reset button stays put */
        dot = new Dot;
        row->addWidget(dot);
        row->addSpacing(pad * 2);
        state = new QLabel;
        row->addWidget(state);
        row->addSpacing(group);
        frameNo = new QLabel;
        frameNo->setFont(monoFont());
        frameNo->setForegroundRole(QPalette::PlaceholderText);
        frameNo->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        row->addWidget(frameNo);
        row->addSpacing(group);

        reset = deckButton("power");
        reset->setPopupMode(QToolButton::MenuButtonPopup);
        resetMenu = new QMenu(reset);
        reset->setMenu(resetMenu);
        row->addWidget(reset);

        connect(run, &QToolButton::clicked, this, []() { actionEmuTogglePause(); });
        connect(backFrame, &QToolButton::clicked, this, [this]() { actionEmuBackFrame(); refresh(); });
        connect(frame, &QToolButton::clicked, this, [this]() { actionEmuFrameAdvance(); refresh(); });
        connect(backChange, &QToolButton::clicked, this, [this]() { actionEmuBackToChange(); refresh(); });
        connect(change, &QToolButton::clicked, this, [this]() { actionEmuAdvanceToChange(); refresh(); });
        connect(stop, &QToolButton::clicked, this, []() { actionEmuStop(); });
        connect(reset, &QToolButton::clicked, this, []() { actionEmuResetHard(); });
        holdOn(rewind, HELD_ACTION_REVERSE);
        holdOn(fast, HELD_ACTION_MAX_SPEED);

        timer = new QTimer(this);
        connect(timer, &QTimer::timeout, this, [this]() { refresh(); });
        retranslate();
        refresh();
    }

    void open()
    {
        retranslate();
        refresh();
        layout()->activate();
        setFixedSize(sizeHint());   /* a fixed size: a tiling desktop floats it */
        show();
        timer->start(50);
        Properties* p = propGetGlobalProperties();
        if (p != NULL) p->controlDeck.open = 1;
        archUpdateMenu(0);
    }

    void retranslate()
    {
        setWindowTitle(u8(langMenuToolsControlDeck()));
        resetMenu->clear();
        resetMenu->addAction(u8(langMenuRunHardReset()), []() { actionEmuResetHard(); });
        resetMenu->addAction(u8(langMenuRunSoftReset()), []() { actionEmuResetSoft(); });
        resetMenu->addAction(u8(langMenuRunCleanReset()), []() { actionEmuResetClean(); });
        /* as wide as the widest word and frame number */
        QFontMetrics fm(state->font());
        int w = 0;
        for (const char* s : { tx("Running"), tx("Paused"), tx("Stopped"), tx("No update"), tx("Cannot go back") }) {
            w = qMax(w, fm.horizontalAdvance(u8(s)));
        }
        state->setFixedWidth(w);
        QFontMetrics mf(frameNo->font());
        frameNo->setFixedWidth(mf.horizontalAdvance(QString::asprintf(tx("Frame %u"), 8888888u)));
    }

    void dropHolds()
    {
        release(HELD_ACTION_MAX_SPEED);
        release(HELD_ACTION_REVERSE);
    }

protected:
    void closeEvent(QCloseEvent* e) override
    {
        timer->stop();
        dropHolds();
        if (!appExiting) {
            Properties* p = propGetGlobalProperties();
            if (p != NULL) p->controlDeck.open = 0;
            archUpdateMenu(0);
        }
        QWidget::closeEvent(e);
    }

    void changeEvent(QEvent* e) override
    {
        if (e->type() == QEvent::LanguageChange) retranslate();
        QWidget::changeEvent(e);
    }

private:
    /* Held while the mouse holds it down; pressed again every tick, as a
    ** held key repeats, since max speed can be switched off elsewhere. */
    void holdOn(QToolButton* b, HeldAction action)
    {
        connect(b, &QToolButton::pressed, this, [this, b, action]() {
            if (!b->isEnabled()) return;
            holding[action] = true;
            heldActionPress(action, DECK_HOLD_BIT);
        });
        connect(b, &QToolButton::released, this, [this, action]() { release(action); });
        connect(b, &QToolButton::clicked, this, [b, this, action]() { b->setChecked(holding[action]); });
    }

    void release(HeldAction action)
    {
        if (holding[action]) {
            holding[action] = false;
            heldActionRelease(action, DECK_HOLD_BIT);
        }
    }

    static void setButton(QToolButton* b, const QString& what, const char* whyNot, bool lit)
    {
        b->setEnabled(whyNot == NULL);
        QString tip = tipOf(what, whyNot);
        if (b->toolTip() != tip) b->setToolTip(tip);
        if (b->isCheckable() && b->isChecked() != lit) b->setChecked(lit);
    }

    void refresh()
    {
        EmuState st = emulatorGetState();
        bool stopped = st == EMU_STOPPED, paused = st == EMU_PAUSED, running = !stopped && !paused;
        bool changing = emulatorChangeStepArmed() != 0;
        bool waiting = emulatorFrameStopPending() && !changing;
        int backing = emulatorBackStepPending();
        /* A modal dialog: the deck must not act behind it. */
        const char* modal = QApplication::activeModalWidget() != nullptr ? tx("a dialog is open") : NULL;
        const char* gate = modal ? modal : actionDirGateOpen() ? tx("a directory is being chosen") : NULL;

        run->setIcon(lineIcon(running ? "pause" : "play"));
        setButton(run, withKey(u8(tx(running ? "Pause" : "Run")), SC_RUN_PAUSE), gate, false);

        const char* frameNot = modal ? modal : refusalText(actionFrameAdvanceRefusal());
        const char* changeNot = modal ? modal : refusalText(actionAdvanceToChangeRefusal());
        const char* backNot = modal ? modal : refusalText(actionBackStepRefusal());
        const char* holdNot = modal ? modal : refusalText(actionHoldRefusal(0));
        const char* rewindNot = modal ? modal : refusalText(actionHoldRefusal(1));

        QString backTip = u8(tx("Back one frame"));
        QString backChangeTip = u8(tx("Back to the previous screen update"));
        if (backing == 2) {
            backChangeTip = u8(tx("Searching back for the previous screen update (press again to cancel)"));
        }
        else if (paused && emulatorBackStepGaveUp() == 2) {
            backChangeTip = QString::asprintf(tx("No screen update in %d frames"), emulatorChangeStepLimit());
        }
        else if (paused && emulatorBackStepGaveUp() == 1) {
            backTip = backChangeTip = u8(tx("Cannot go back further: no older frame is kept to stop at"));
        }
        setButton(backFrame, backTip, backNot, backing == 1);
        setButton(frame, u8(tx(waiting ? "Waiting for the end of the frame" : "Advance one frame")), frameNot, waiting);
        setButton(backChange, backChangeTip, backNot, backing == 2);
        QString changeTip = u8(tx("Advance to the next screen update"));
        if (changing) changeTip = u8(tx("Waiting for a screen update (press again to cancel)"));
        else if (paused && emulatorChangeStepGaveUp()) {
            changeTip = QString::asprintf(tx("No screen update in %d frames"), emulatorChangeStepLimit());
        }
        setButton(change, changeTip, changeNot, changing);
        setButton(stop, u8(tx("Stop")), modal ? modal : stopped ? tx("stopped") : NULL, false);

        setButton(rewind, u8(tx("Rewind while held")), rewindNot, holding[HELD_ACTION_REVERSE]);
        setButton(fast, u8(tx("Maximum speed while held")), holdNot, holding[HELD_ACTION_MAX_SPEED]);
        if (rewindNot) release(HELD_ACTION_REVERSE);
        else if (holding[HELD_ACTION_REVERSE]) heldActionPress(HELD_ACTION_REVERSE, DECK_HOLD_BIT);
        if (holdNot) release(HELD_ACTION_MAX_SPEED);
        else if (holding[HELD_ACTION_MAX_SPEED]) heldActionPress(HELD_ACTION_MAX_SPEED, DECK_HOLD_BIT);

        static const int pcts[3] = { 100, 25, 10 };
        Properties* p = propGetGlobalProperties();
        for (int i = 0; i < 3; i++) {
            bool on = p != NULL && p->emulation.speed == emulatorPercentToLogFrequency(pcts[i]);
            setButton(speeds[i], QString::asprintf(tx("%d%% speed"), pcts[i]), modal, on);
        }

        /* Paused by a step that saw no change in its frames, or by a step
        ** back with nothing older. */
        bool noChange = paused && (emulatorChangeStepGaveUp() || emulatorBackStepGaveUp() == 2);
        bool noBack = paused && emulatorBackStepGaveUp() == 1;
        const char* word = stopped ? tx("Stopped") : noChange ? tx("No update") : noBack ? tx("Cannot go back")
                         : paused ? tx("Paused") : tx("Running");
        if (state->text() != u8(word)) state->setText(u8(word));
        dot->setColor(stopped ? palette().color(QPalette::PlaceholderText)
                    : paused ? QColor(0xf5, 0xb7, 0x0a) : QColor(0x3f, 0xb9, 0x50));
        frameNo->setText(QString::asprintf(tx("Frame %u"), (unsigned)emulatorGetMachineFrame()));

        setButton(reset, u8(tx("Hard reset")), modal, false);
        reset->setToolTip(reset->toolTip());
    }

    QToolButton *run, *backFrame, *frame, *backChange, *change, *stop, *rewind, *fast, *reset;
    QToolButton* speeds[3];
    QMenu* resetMenu;
    Dot* dot;
    QLabel *state, *frameNo;
    QTimer* timer;
    bool holding[2] = { false, false };
};

ControlDeck* deck = nullptr;

} // namespace

void toggleControlDeck()
{
    if (deck != nullptr && deck->isVisible()) {
        deck->close();
        return;
    }
    if (deck == nullptr) deck = new ControlDeck;
    deck->open();
}

int controlDeckOpen()
{
    return deck != nullptr && deck->isVisible() ? 1 : 0;
}

void controlDeckStart()
{
    Properties* p = propGetGlobalProperties();
    if (p != NULL && p->controlDeck.open && !controlDeckOpen()) toggleControlDeck();
}

void controlDeckAppExit()
{
    appExiting = true;
    if (deck != nullptr) deck->dropHolds();
}

} // namespace qbm
