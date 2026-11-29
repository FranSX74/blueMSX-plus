/*****************************************************************************
** QblueMSX - toolbar and status bar of the Qt window (no skin)
**
** The toolbar runs the emulator and opens the media menus and tools; the
** status bar shows what the skins showed: drive and tape activity, CAPS and
** KANA, the machine, the screen mode, frames per second, host CPU use and
** emulation speed. Both are plain widgets that follow the desktop's style
** and scale with the screen.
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
#include "Actions.h"
#include "Emulator.h"
#include "Language.h"
#include "ThemeTriggers.h"
#include "Properties.h"
}

#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QSettings>
#include <QToolButton>

namespace qbm {

static QString u8(const char* s) { return QString::fromUtf8(s ? s : ""); }

/* ---- Toolbar --------------------------------------------------------------------- */

MainToolBar::MainToolBar(QWidget* parent) : QToolBar(parent)
{
    setMovable(false);
    setFloatable(false);
    setIconSize(QSize(20, 20));
    setToolButtonStyle(Qt::ToolButtonIconOnly);
    setContextMenuPolicy(Qt::PreventContextMenu);

    runPause = addAction(lineIcon("play"), QString(), []() { actionEmuTogglePause(); });
    stop     = addAction(lineIcon("square"), QString(), []() { actionEmuStop(); });
    softReset = addAction(lineIcon("rotate-ccw"), QString(), []() { actionEmuResetSoft(); });
    hardReset = addAction(lineIcon("power"), QString(), []() { actionEmuResetHard(); });
    addSeparator();
    cart1 = mediaButton("memory-stick", "1", FRONTEND_MENU_CART1);
    cart2 = mediaButton("memory-stick", "2", FRONTEND_MENU_CART2);
    diskA = mediaButton("save", "A", FRONTEND_MENU_DISKA);
    diskB = mediaButton("save", "B", FRONTEND_MENU_DISKB);
    tape  = mediaButton("cassette-tape", QString(), FRONTEND_MENU_CASSETTE);
    hd    = mediaButton("hard-drive", QString(), FRONTEND_MENU_HARDDISK);
    addSeparator();
    shot       = addAction(lineIcon("camera"), QString(), []() { actionScreenCapture(); });
    fullscreen = addAction(lineIcon("maximize"), QString(), []() { actionFullscreenToggle(); });
    addSeparator();
    settings = addAction(lineIcon("settings"), QString(), []() { actionPropShowEmulation(); });
    mixer    = addAction(lineIcon("sliders-vertical"), QString(), []() { actionToolsShowMixer(); });
    controls = addAction(lineIcon("keyboard"), QString(), []() { actionToolsShowKeyboardEditor(); });
    debugger = addAction(lineIcon("bug"), QString(), []() { actionToolsShowDebugger(); });

    retranslate();
    refresh();
}

QToolButton* MainToolBar::mediaButton(const char* icon, const QString& label, FrontendMenu which)
{
    auto* b = new QToolButton(this);
    b->setIcon(lineIcon(icon));
    b->setText(label);
    b->setToolButtonStyle(label.isEmpty() ? Qt::ToolButtonIconOnly : Qt::ToolButtonTextBesideIcon);
    b->setPopupMode(QToolButton::InstantPopup);
    b->setFocusPolicy(Qt::NoFocus);
    auto* menu = new QMenu(b);
    fillMenu(menu, which);
    connect(menu, &QMenu::aboutToShow, menu, [menu, which]() { fillMenu(menu, which); });
    b->setMenu(menu);
    addWidget(b);
    return b;
}

void MainToolBar::retranslate()
{
    stop->setToolTip(u8(langMenuRunStop()));
    softReset->setToolTip(u8(langMenuRunSoftReset()));
    hardReset->setToolTip(u8(langMenuRunHardReset()));
    cart1->setToolTip(u8(langMenuFileCart()) + " 1");
    cart2->setToolTip(u8(langMenuFileCart()) + " 2");
    diskA->setToolTip(u8(langMenuFileDisk()) + " A");
    diskB->setToolTip(u8(langMenuFileDisk()) + " B");
    tape->setToolTip(u8(langMenuFileCas()));
    hd->setToolTip(u8(langMenuFileHarddisk()));
    shot->setToolTip(u8(langMenuFileScreenShot()));
    fullscreen->setToolTip(u8(langMenuZoomFullscreen()));
    settings->setToolTip(u8(langMenuPropsEmulation()));
    mixer->setToolTip(u8(langMenuToolsMixer()));
    controls->setToolTip(u8(langMenuToolsCtrlEditor()));
    debugger->setToolTip(u8(langMenuToolsDebugger()));
    running = -1;   /* the run/pause tip too */
    refresh();
}

void MainToolBar::refresh()
{
    int now = themeTriggerEmuRunning() ? 1 : 0;
    bool stopped = themeTriggerEmuStopped() != 0;
    if (now != running) {
        running = now;
        runPause->setIcon(lineIcon(now ? "pause" : "play"));
        runPause->setToolTip(u8(now ? langMenuRunPause() : langMenuRunRun()));
    }
    stop->setEnabled(!stopped);
}

/* ---- Status bar ------------------------------------------------------------------- */

/* A lamp (drive, tape, CAPS): a dot lit in the accent, and a short name. */
class Lamp : public QWidget {
public:
    Lamp(const QString& name, std::function<int()> lit, QWidget* parent)
        : QWidget(parent), name(name), litFn(std::move(lit))
    {
        setFocusPolicy(Qt::NoFocus);
    }

    void poll()
    {
        bool now = litFn() != 0;
        if (now != on) {
            on = now;
            update();
        }
    }

    std::function<void(QPoint)> clicked;

    QSize sizeHint() const override
    {
        QFontMetrics fm(font());
        int d = dot();
        return QSize(d + fm.height() / 3 + fm.horizontalAdvance(name), fm.height());
    }

protected:
    int dot() const { return qMax(6, fontMetrics().height() * 9 / 20); }

    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QPalette& pal = palette();
        int d = dot();
        QRectF r(0.5, (height() - d) / 2.0 + 0.5, d - 1, d - 1);
        if (on) {
            p.setPen(Qt::NoPen);
            p.setBrush(accentColor());
        }
        else {
            QColor ring = pal.color(QPalette::PlaceholderText);
            p.setPen(QPen(ring, 1));
            p.setBrush(Qt::NoBrush);
        }
        p.drawEllipse(r);
        p.setPen(pal.color(on ? QPalette::WindowText : QPalette::PlaceholderText));
        p.drawText(QRect(d + fontMetrics().height() / 3, 0, width(), height()),
                   Qt::AlignVCenter | Qt::AlignLeft, name);
    }

    void mouseReleaseEvent(QMouseEvent* e) override
    {
        if (e->button() == Qt::LeftButton && clicked && rect().contains(e->position().toPoint())) {
            clicked(mapToGlobal(QPoint(0, 0)));
        }
    }

private:
    QString name;
    std::function<int()> litFn;
    bool on = false;
};

/* A text field; `mono` for figures, which keep their place as they change. */
static QLabel* field(QWidget* parent, bool mono)
{
    auto* l = new QLabel(parent);
    if (mono) l->setFont(monoFont(parent->font().pointSizeF()));
    l->setFocusPolicy(Qt::NoFocus);
    return l;
}

static void setText(QLabel* l, const QString& s)
{
    if (l->text() != s) l->setText(s);
}

StatusStrip::StatusStrip(QWidget* parent) : QWidget(parent)
{
    setAutoFillBackground(true);
    setBackgroundRole(QPalette::Window);

    auto popup = [](FrontendMenu which) {
        return [which](QPoint at) {
            auto* m = new QMenu();
            m->setAttribute(Qt::WA_DeleteOnClose);
            fillMenu(m, which);
            m->popup(at - QPoint(0, m->sizeHint().height()));
        };
    };
    lamps.push_back(new Lamp("A", themeTriggerLedDiskA, this));
    lamps.back()->clicked = popup(FRONTEND_MENU_DISKA);
    lamps.push_back(new Lamp("B", themeTriggerLedDiskB, this));
    lamps.back()->clicked = popup(FRONTEND_MENU_DISKB);
    lamps.push_back(new Lamp("CAS", themeTriggerLedCas, this));
    lamps.back()->clicked = popup(FRONTEND_MENU_CASSETTE);
    lamps.push_back(new Lamp("HD", themeTriggerLedHd, this));
    lamps.back()->clicked = popup(FRONTEND_MENU_HARDDISK);
    lamps.push_back(new Lamp("CAPS", themeTriggerLedCaps, this));
    lamps.push_back(new Lamp("KANA", themeTriggerLedKana, this));

    machine = field(this, false);
    machine->setCursor(Qt::PointingHandCursor);
    machine->installEventFilter(this);
    screenMode = field(this, true);
    fps = field(this, true);
    cpu = field(this, true);
    speed = field(this, true);
    speed->setCursor(Qt::PointingHandCursor);
    speed->installEventFilter(this);

    retranslate();
    refresh();
}

QSize StatusStrip::sizeHint() const
{
    int pad = fontMetrics().height() / 3;
    return QSize(0, fontMetrics().height() + 2 * pad);
}

/* Lamps from the left, figures from the right, the machine's name between
** (elided). When the window is too narrow, fields go in this order: CPU
** use, screen mode, KANA, CAPS, HD, speed. Drives A and B, the tape and
** the frame rate always stay. */
void StatusStrip::relayout()
{
    int pad = fontMetrics().height() / 3;
    int gap = pad * 3;
    int h = height();
    int avail = width() - 4 * pad;

    enum { A, B, CAS, HD, CAPS, KANA };
    QWidget* figures[] = { screenMode, fps, cpu, speed };
    /* drop: 0 stays; otherwise the highest goes first. */
    struct Item { QWidget* w; int drop; };
    std::vector<Item> items = {
        { lamps[A], 0 }, { lamps[B], 0 }, { lamps[CAS], 0 }, { lamps[HD], 2 },
        { lamps[CAPS], 3 }, { lamps[KANA], 4 },
        { screenMode, 5 }, { fps, 0 }, { cpu, 6 }, { speed, 1 },
    };
    auto widthOf = [](QWidget* w) { return w->sizeHint().width(); };
    int minMachine = fontMetrics().horizontalAdvance(QStringLiteral("MSX2…"));
    int level = 0;
    for (;; level++) {
        int need = minMachine, count = 1;
        for (const Item& it : items) {
            if (it.drop == 0 || it.drop <= 6 - level) { need += widthOf(it.w); count++; }
        }
        need += gap * count;
        if (need <= avail || level >= 6) break;
    }
    auto shown = [&](QWidget* w) {
        for (const Item& it : items) if (it.w == w) return it.drop == 0 || it.drop <= 6 - level;
        return true;
    };

    int x = 2 * pad;
    for (int i = 0; i < (int)lamps.size(); i++) {
        bool on = shown(lamps[i]);
        lamps[i]->setVisible(on);
        if (!on) continue;
        int w = widthOf(lamps[i]);
        lamps[i]->setGeometry(x, 0, w, h);
        x += w + (i == HD ? 2 * gap : gap);
    }
    int right = width() - 2 * pad;
    for (int i = 3; i >= 0; i--) {
        QWidget* f = figures[i];
        bool on = shown(f) && !static_cast<QLabel*>(f)->text().isEmpty();
        f->setVisible(on);
        if (!on) continue;
        int w = widthOf(f);
        right -= w;
        f->setGeometry(right, 0, w, h);
        right -= gap;
    }
    int mw = qMax(0, right - x);
    machine->setText(fontMetrics().elidedText(machineName, Qt::ElideRight, mw));
    machine->setToolTip(machineName + "\n" + u8(langMenuPropsEmulation()));
    machine->setGeometry(right - mw, 0, mw, h);
    machine->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
}

void StatusStrip::resizeEvent(QResizeEvent*)
{
    relayout();
}

bool StatusStrip::eventFilter(QObject* o, QEvent* e)
{
    if (e->type() == QEvent::MouseButtonRelease) {
        if (o == machine) actionPropShowEmulation();
        else if (o == speed) actionEmuSpeedNormal();
    }
    return QWidget::eventFilter(o, e);
}

void StatusStrip::retranslate()
{
    const QString tips[] = {
        u8(langMenuFileDisk()) + " A", u8(langMenuFileDisk()) + " B",
        u8(langMenuFileCas()), u8(langMenuFileHarddisk()), "CAPS", "KANA",
    };
    for (int i = 0; i < (int)lamps.size(); i++) lamps[i]->setToolTip(tips[i]);
    speed->setToolTip(u8(tx("Emulation speed (click: normal)")));
    cpu->setToolTip(u8(tx("Host CPU use")));
}

void StatusStrip::refresh()
{
    for (Lamp* l : lamps) l->poll();
    bool stopped = themeTriggerEmuStopped() != 0;
    bool paused  = themeTriggerEmuPaused() != 0;
    QString name = u8(themeTriggerMachineName());
    setText(screenMode, stopped ? QString() : u8(themeTriggerScreenModeShort()));
    if (stopped)     setText(fps, u8(tx("Stopped")));
    else if (paused) setText(fps, u8(tx("Paused")));
    else             setText(fps, u8(themeTriggerFpsString()) + " fps");
    fps->setFont(stopped || paused ? font() : monoFont(font().pointSizeF()));
    setText(cpu, u8(themeTriggerCpuString()).trimmed());
    setText(speed, u8(themeTriggerEmuFrequency()));

    /* Lay out again only when a field changed width (or the name changed). */
    int widths = 0;
    for (QLabel* l : { screenMode, fps, cpu, speed }) widths = widths * 31 + l->sizeHint().width();
    if (name != machineName || widths != lastWidths) {
        machineName = name;
        lastWidths = widths;
        relayout();
    }
}

/* ---- Visibility ------------------------------------------------------------------- */

static bool chromeSetting(const char* key)
{
    return QSettings().value(QString("window/") + key, true).toBool();
}

bool toolbarWanted()   { return chromeSetting("toolbar"); }
bool statusBarWanted() { return chromeSetting("statusbar"); }

bool fitWanted() { return QSettings().value("window/fit", false).toBool(); }
void setFitWanted(bool fit) { QSettings().setValue("window/fit", fit); }

int screenZoom()
{
    Properties* p = platformGetProperties();
    if (p == NULL || p->video.windowSize == P_VIDEO_SIZEFULLSCREEN || fitWanted()) return 0;
    return qBound(1, p->video.windowSize - P_VIDEO_SIZEX1 + 1, 8);
}

void setChromeWanted(bool toolbar, bool statusBar)
{
    QSettings s;
    s.setValue("window/toolbar", toolbar);
    s.setValue("window/statusbar", statusBar);
}

} // namespace qbm
