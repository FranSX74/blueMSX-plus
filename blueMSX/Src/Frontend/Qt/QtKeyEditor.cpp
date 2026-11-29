/*****************************************************************************
** QblueMSX - Tools > Controls/Keyboard editor
**
** The MSX keyboard and the controllers of both joystick ports drawn in the
** desktop's look, at whatever size the window has. Click an MSX key (or a
** controller's control), then press the host key or pad control for it;
** pressing one already bound takes it off. Up to three per key. A right
** click on a key clears it; on the background, it offers to reset the page.
** Each key shows the host key bound to it when that is not its own name.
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
#include "ArchInput.h"
#include "InputEvent.h"
#include "JoystickPort.h"
#include "Language.h"
#include "Platform.h"
}

#include <QCloseEvent>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QTabBar>
#include <QTimer>
#include <QToolTip>
#include <QVBoxLayout>

#include <vector>

namespace qbm {
namespace {

QString u8(const char* s) { return QString::fromUtf8(s ? s : ""); }

/* A key: its event code, label and place in the page's units (a key is 20
** wide, a row 15 high). */
struct KeyCap {
    int     ec;
    QString label;
    QRectF  r;
    bool    round = false;     /* a controller's button */
    QString tip;               /* what it is, when the label does not say */
};

int ec(const char* name) { return inputEventStringToCode(name); }

/* The MSX keyboard, as the Turbo R lays it out. */
std::vector<KeyCap> keyboardKeys()
{
    struct K { const char* name; const char* label; int x, y, w, h; };
    static const K keys[] = {
        { "f1", "F1", 10, 0, 27, 15 }, { "f2", "F2", 37, 0, 26, 15 }, { "f3", "F3", 63, 0, 26, 15 },
        { "f4", "F4", 89, 0, 26, 15 }, { "f5", "F5", 115, 0, 26, 15 },
        { "stop", "STOP", 148, 0, 26, 15 }, { "cls", "HOME", 174, 0, 26, 15 }, { "select", "SELECT", 207, 0, 26, 15 },
        { "ins", "INS", 233, 0, 26, 15 }, { "del", "DEL", 259, 0, 26, 15 },
        { "esc", "ESC", 0, 20, 19, 15 }, { "1", "1", 19, 20, 20, 15 }, { "2", "2", 39, 20, 20, 15 },
        { "3", "3", 59, 20, 19, 15 }, { "4", "4", 78, 20, 20, 15 }, { "5", "5", 98, 20, 20, 15 },
        { "6", "6", 118, 20, 19, 15 }, { "7", "7", 137, 20, 20, 15 }, { "8", "8", 157, 20, 20, 15 },
        { "9", "9", 177, 20, 19, 15 }, { "0", "0", 196, 20, 20, 15 }, { "neg", "-", 216, 20, 20, 15 },
        { "circomflex", "^", 236, 20, 19, 15 }, { "backslash", "\\", 255, 20, 20, 15 }, { "backspace", "BS", 275, 20, 20, 15 },
        { "tab", "TAB", 0, 35, 29, 15 }, { "q", "Q", 29, 35, 20, 15 }, { "w", "W", 49, 35, 20, 15 },
        { "e", "E", 69, 35, 19, 15 }, { "r", "R", 88, 35, 20, 15 }, { "t", "T", 108, 35, 20, 15 },
        { "y", "Y", 128, 35, 19, 15 }, { "u", "U", 147, 35, 20, 15 }, { "i", "I", 167, 35, 20, 15 },
        { "o", "O", 187, 35, 19, 15 }, { "p", "P", 206, 35, 20, 15 }, { "at", "@", 226, 35, 20, 15 },
        { "leftbracket", "[", 246, 35, 20, 15 }, { "return", "RETURN", 268, 35, 27, 30 },
        { "ctrl", "CTRL", 0, 50, 35, 15 }, { "a", "A", 35, 50, 20, 15 }, { "s", "S", 55, 50, 20, 15 },
        { "d", "D", 75, 50, 19, 15 }, { "f", "F", 94, 50, 20, 15 }, { "g", "G", 114, 50, 20, 15 },
        { "h", "H", 134, 50, 19, 15 }, { "j", "J", 153, 50, 20, 15 }, { "k", "K", 173, 50, 20, 15 },
        { "l", "L", 193, 50, 19, 15 }, { "semicolon", ";", 212, 50, 20, 15 }, { "colon", ":", 232, 50, 20, 15 },
        { "rightbracket", "]", 252, 50, 19, 15 },
        { "leftshift", "SHIFT", 0, 65, 45, 15 }, { "z", "Z", 45, 65, 20, 15 }, { "x", "X", 65, 65, 19, 15 },
        { "c", "C", 84, 65, 20, 15 }, { "v", "V", 104, 65, 20, 15 }, { "b", "B", 124, 65, 19, 15 },
        { "n", "N", 143, 65, 20, 15 }, { "m", "M", 163, 65, 20, 15 }, { "comma", ",", 183, 65, 19, 15 },
        { "period", ".", 202, 65, 20, 15 }, { "div", "/", 222, 65, 20, 15 }, { "underscore", "_", 242, 65, 19, 15 },
        { "rightshift", "SHIFT", 261, 65, 34, 15 },
        { "caps", "CAPS", 45, 80, 20, 15 }, { "graph", "GRAPH", 65, 80, 19, 15 }, { "torikeshi", "取消", 84, 80, 20, 15 },
        { "space", "", 104, 80, 98, 15 }, { "jikkou", "実行", 202, 80, 40, 15 }, { "code", "CODE", 242, 80, 19, 15 },
        { "pause", "PAUSE", 261, 80, 34, 15 },
        { "num7", "7", 305, 0, 19, 15 }, { "num8", "8", 324, 0, 20, 15 }, { "num9", "9", 344, 0, 20, 15 },
        { "numdiv", "/", 364, 0, 19, 15 }, { "num4", "4", 305, 15, 19, 15 }, { "num5", "5", 324, 15, 20, 15 },
        { "num6", "6", 344, 15, 20, 15 }, { "nummul", "*", 364, 15, 19, 15 }, { "num1", "1", 305, 30, 19, 15 },
        { "num2", "2", 324, 30, 20, 15 }, { "num3", "3", 344, 30, 20, 15 }, { "numsub", "-", 364, 30, 19, 15 },
        { "num0", "0", 305, 45, 19, 15 }, { "numperiod", ".", 324, 45, 20, 15 }, { "numcomma", ",", 344, 45, 20, 15 },
        { "numadd", "+", 364, 45, 19, 15 },
        { "up", "↑", 324, 65, 20, 15 }, { "left", "←", 305, 80, 19, 15 }, { "down", "↓", 324, 80, 20, 15 },
        { "right", "→", 344, 80, 20, 15 },
    };
    std::vector<KeyCap> out;
    for (const K& k : keys) {
        KeyCap c;
        c.ec = ec(k.name);
        c.label = QString::fromUtf8(k.label);
        c.r = QRectF(k.x, k.y, k.w, k.h);
        if (!strcmp(k.name, "torikeshi")) c.tip = "Torikeshi";
        if (!strcmp(k.name, "jikkou")) c.tip = "Jikkou";
        if (!strcmp(k.name, "space")) c.tip = "Space";
        if (k.name[0] == 'n' && k.name[1] == 'u' && k.name[2] == 'm') c.tip = "Numpad " + c.label;
        out.push_back(c);
    }
    return out;
}

/* A controller on joystick port `port` (1 or 2), as its type has it. */
std::vector<KeyCap> controllerKeys(int port, JoystickPortType type)
{
    std::vector<KeyCap> out;
    QString joy = QString("joy%1-").arg(port), col = QString("coleco%1-").arg(port);
    auto add = [&](const QString& name, const QString& label, qreal x, qreal y, qreal w, qreal h, bool round = false) {
        KeyCap c;
        c.ec = ec(name.toLatin1().constData());
        c.label = label;
        c.r = QRectF(x, y, w, h);
        c.round = round;
        out.push_back(c);
    };
    auto pad = [&](qreal x, qreal y) {
        add(joy + "up", "↑", x + 18, y, 18, 18);
        add(joy + "left", "←", x, y + 18, 18, 18);
        add(joy + "right", "→", x + 36, y + 18, 18, 18);
        add(joy + "down", "↓", x + 18, y + 36, 18, 18);
    };
    auto keypad = [&](qreal x, qreal y) {
        static const char* names[12] = { "1", "2", "3", "4", "5", "6", "7", "8", "9", "star", "0", "hashmark" };
        static const char* labels[12] = { "1", "2", "3", "4", "5", "6", "7", "8", "9", "*", "0", "#" };
        for (int i = 0; i < 12; i++) add(col + names[i], labels[i], x + (i % 3) * 16, y + (i / 3) * 14, 16, 14);
    };
    switch (type) {
    case JOYSTICK_PORT_JOYSTICK:
        pad(0, 0);
        add(joy + "button1", "1", 80, 16, 22, 22, true);
        add(joy + "button2", "2", 106, 16, 22, 22, true);
        break;
    case JOYSTICK_PORT_COLECOJOYSTICK:
        pad(0, 0);
        add(joy + "button1", "L", 66, 4, 18, 20, true);
        add(joy + "button2", "R", 66, 30, 18, 20, true);
        keypad(100, 0);
        break;
    case JOYSTICK_PORT_SUPERACTION:
        pad(0, 0);
        add(joy + "button1", "1", 66, 0, 18, 13, true);
        add(joy + "button2", "2", 66, 14, 18, 13, true);
        add(joy + "button3", "3", 66, 28, 18, 13, true);
        add(joy + "button4", "4", 66, 42, 18, 13, true);
        keypad(100, 0);
        add(joy + "quadwheelA", "↺", 160, 8, 22, 18);
        add(joy + "quadwheelB", "↻", 160, 30, 22, 18);
        out[out.size() - 2].tip = u8(tx("Wheel")) + " A";
        out[out.size() - 1].tip = u8(tx("Wheel")) + " B";
        break;
    default:
        break;
    }
    return out;
}

/* ---- the keys, drawn -------------------------------------------------------------- */

class KeyView : public QWidget {
public:
    KeyView()
    {
        setMouseTracking(true);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        auto* t = new QTimer(this);
        connect(t, &QTimer::timeout, this, [this]() { update(); });   /* host keys pressed light up */
        t->start(50);
    }

    std::function<void(QPoint)> backgroundMenu;

    void setKeys(std::vector<KeyCap> k, qreal maxScale)
    {
        keys = std::move(k);
        cap = maxScale;
        bounds = QRectF();
        for (const KeyCap& c : keys) bounds |= c.round ? c.r.adjusted(-c.r.width() * 0.3, 0, c.r.width() * 0.3, c.r.height() * 0.5) : c.r;
        hover = -1;
        update();
    }

    void setEmptyText(const QString& t) { empty = t; update(); }

    QSize sizeHint() const override { return QSize(760, 220); }
    QSize minimumSizeHint() const override { return QSize(380, 110); }

protected:
    qreal scale() const
    {
        if (bounds.isEmpty()) return 1;
        return qMin(cap, qMin((width() - 8) / bounds.width(), (height() - 8) / bounds.height()));
    }
    QPointF origin() const
    {
        qreal s = scale();
        return QPointF((width() - bounds.width() * s) / 2 - bounds.x() * s, (height() - bounds.height() * s) / 2 - bounds.y() * s);
    }
    QRectF place(const KeyCap& c) const
    {
        qreal s = scale();
        QPointF o = origin();
        return QRectF(o.x() + c.r.x() * s, o.y() + c.r.y() * s, c.r.width() * s, c.r.height() * s);
    }
    int keyAt(QPointF p) const
    {
        for (size_t i = 0; i < keys.size(); i++) {
            if (place(keys[i]).contains(p)) return (int)i;
        }
        return -1;
    }

    /* The binding's first name, when it is not the key's own label. */
    QString boundName(const KeyCap& c) const
    {
        char buf[128] = "";
        if (platformKeymapDescribe(c.ec, buf, sizeof(buf)) <= 0) return QString();
        QString first = u8(buf).section(',', 0, 0).trimmed();
        if (first.compare(c.label, Qt::CaseInsensitive) == 0) return QString();
        return first;
    }

    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QPalette& pal = palette();
        if (keys.empty()) {
            p.setPen(pal.color(QPalette::PlaceholderText));
            p.drawText(rect(), Qt::AlignCenter | Qt::TextWordWrap, empty);
            return;
        }
        qreal s = scale();
        bool dark = isDarkPalette(pal);
        QColor face = pal.color(QPalette::Button);
        QColor faceTop = face.lighter(dark ? 125 : 104);
        QColor edge = pal.color(QPalette::Shadow);
        edge.setAlphaF(dark ? 0.9 : 0.35);
        QFont f = font();
        int selected = platformKeymapSelected();

        for (size_t i = 0; i < keys.size(); i++) {
            const KeyCap& c = keys[i];
            QRectF r = place(c).adjusted(1.5, 1.5, -1.5, -1.5);
            bool bound = platformKeymapIsBound(c.ec) != 0;
            bool sel = selected == c.ec, down = platformKeymapPressed(c.ec) != 0;
            bool hov = (int)i == hover;
            qreal radius = c.round ? qMin(r.width(), r.height()) / 2 : qMax<qreal>(2.5, s * 1.6);

            QPainterPath path;
            path.addRoundedRect(r, radius, radius);
            /* the base under the cap */
            p.setPen(Qt::NoPen);
            p.setBrush(edge);
            p.drawPath(path.translated(0, 1));
            QLinearGradient g(r.topLeft(), r.bottomLeft());
            if (sel || down) {
                QColor a = pal.color(QPalette::Highlight);
                if (down && !sel) a = a.lighter(dark ? 130 : 145);
                g.setColorAt(0, a.lighter(110));
                g.setColorAt(1, a);
            }
            else {
                g.setColorAt(0, hov ? faceTop.lighter(dark ? 118 : 103) : faceTop);
                g.setColorAt(1, hov ? face.lighter(dark ? 115 : 102) : face);
            }
            p.setBrush(g);
            QPen border(sel ? pal.color(QPalette::Highlight).darker(120) : edge, 1);
            if (!bound && !sel) {
                border.setColor(pal.color(QPalette::PlaceholderText));
                border.setStyle(Qt::DashLine);
            }
            p.setPen(border);
            p.drawPath(path);

            /* label, and the bound host key under it when it differs */
            QColor ink = sel || down ? pal.color(QPalette::HighlightedText)
                       : bound ? pal.color(QPalette::ButtonText) : pal.color(QPalette::PlaceholderText);
            QString host = bound ? boundName(c) : QString();
            qreal h = r.height();
            if (c.round) {
                /* the number in the middle, the host key under the button */
                QFont nf = f;
                nf.setPixelSize(qMax(7, (int)(h * 0.48)));
                p.setFont(nf);
                p.setPen(ink);
                p.drawText(r, Qt::AlignCenter, c.label);
                if (!host.isEmpty()) {
                    QFont hf = monoFont();
                    QRectF under(r.center().x() - r.width() * 0.8, r.bottom() + 3, r.width() * 1.6, h * 0.4);
                    int px = qMax(6, (int)(h * 0.24));
                    hf.setPixelSize(px);
                    qreal need = QFontMetricsF(hf).horizontalAdvance(host);
                    if (need > under.width()) hf.setPixelSize(qMax(6, (int)(px * under.width() / need)));
                    p.setFont(hf);
                    p.setPen(accentColor());
                    p.drawText(under, Qt::AlignHCenter | Qt::AlignTop,
                               QFontMetricsF(hf).elidedText(host, Qt::ElideRight, under.width()));
                }
                continue;
            }
            QFont lf = f;
            lf.setPixelSize(qMax(7, (int)qMin(h * (host.isEmpty() ? 0.48 : 0.40), r.width() * 0.42)));
            QFontMetricsF lm(lf);
            if (lm.horizontalAdvance(c.label) > r.width() - 4) {
                lf.setPixelSize(qMax(6, (int)(lf.pixelSize() * (r.width() - 4) / lm.horizontalAdvance(c.label))));
            }
            p.setFont(lf);
            p.setPen(ink);
            QRectF top = host.isEmpty() ? r : QRectF(r.x(), r.y() + 1, r.width(), h * 0.58);
            p.drawText(top, Qt::AlignCenter, c.label);
            if (!host.isEmpty() && h >= 18) {
                /* as large as fits, then cut */
                QFont hf = monoFont();
                int px = qMax(6, (int)(h * 0.27));
                hf.setPixelSize(px);
                qreal room = r.width() - 4, need = QFontMetricsF(hf).horizontalAdvance(host);
                if (need > room) hf.setPixelSize(qMax(6, (int)(px * room / need)));
                p.setFont(hf);
                QColor hi = ink;
                if (!(sel || down)) hi = accentColor();
                p.setPen(hi);
                QRectF bottom(r.x() + 2, r.y() + h * 0.56, r.width() - 4, h * 0.40);
                p.drawText(bottom, Qt::AlignCenter, QFontMetricsF(hf).elidedText(host, Qt::ElideRight, bottom.width()));
            }
        }
    }

    void mouseMoveEvent(QMouseEvent* e) override
    {
        int k = keyAt(e->position());
        if (k != hover) {
            hover = k;
            update();
            if (k >= 0) {
                char buf[160] = "";
                platformKeymapDescribe(keys[k].ec, buf, sizeof(buf));
                QString what = keys[k].tip.isEmpty() ? keys[k].label : keys[k].tip;
                QString tip = buf[0] ? QString("%1 → %2").arg(what, u8(buf)) : what;
                setToolTip(tip);
            }
            else {
                setToolTip(QString());
            }
        }
    }

    void leaveEvent(QEvent*) override { hover = -1; update(); }

    void mousePressEvent(QMouseEvent* e) override
    {
        int k = keyAt(e->position());
        if (e->button() == Qt::RightButton) {
            if (k >= 0) platformKeymapClear(keys[k].ec);
            else if (backgroundMenu) backgroundMenu(e->globalPosition().toPoint());
            update();
            return;
        }
        if (k >= 0) {
            int ecode = keys[k].ec;
            platformKeymapSelect(platformKeymapSelected() == ecode ? 0 : ecode);
            window()->setFocus();
            update();
        }
        else {
            platformKeymapSelect(0);
        }
    }

private:
    std::vector<KeyCap> keys;
    QRectF bounds;
    qreal cap = 4;
    int hover = -1;
    QString empty;
};

/* ---- the window ------------------------------------------------------------------- */

class KeyEditorWindow : public QWidget {
public:
    KeyEditorWindow() : QWidget(mainWindow(), Qt::Window)
    {
        setFocusPolicy(Qt::StrongFocus);
        auto* v = new QVBoxLayout(this);
        int pad = fontMetrics().height() / 2;
        v->setContentsMargins(pad, pad, pad, pad);
        v->setSpacing(pad);

        auto* top = new QHBoxLayout;
        tabs = new QTabBar;
        tabs->setExpanding(false);
        tabs->setFocusPolicy(Qt::NoFocus);
        tabs->addTab(QString());
        tabs->addTab(QString());
        tabs->addTab(QString());
        top->addWidget(tabs);
        top->addStretch(1);
        deviceLabel = new QLabel;
        device = new QComboBox;
        device->setFocusPolicy(Qt::NoFocus);
        top->addWidget(deviceLabel);
        top->addWidget(device);
        v->addLayout(top);
        connect(tabs, &QTabBar::currentChanged, this, [this](int) { showPage(); });
        connect(device, QOverload<int>::of(&QComboBox::activated), this, [this](int i) {
            int port = tabs->currentIndex() - 1;
            if (port < 0) return;
            joystickPortSetType(port, (JoystickPortType)device->itemData(i).toInt());
            showPage();
        });

        view = new KeyView;
        view->backgroundMenu = [this](QPoint at) {
            QMenu menu;
            int table = tabs->currentIndex();
            menu.addAction(u8(langKeyconfigResetTab()), [table]() { platformKeymapResetTable(table); });
            menu.exec(at);
        };
        v->addWidget(view, 1);

        auto* info = new QGridLayout;
        info->setHorizontalSpacing(pad);
        selLabel = new QLabel;
        mapLabel = new QLabel;
        selValue = new QLabel;
        mapValue = new QLabel;
        selValue->setFont(monoFont());
        mapValue->setFont(monoFont());
        for (QLabel* l : { selLabel, mapLabel }) l->setForegroundRole(QPalette::PlaceholderText);
        info->addWidget(selLabel, 0, 0);
        info->addWidget(selValue, 0, 1);
        info->addWidget(mapLabel, 0, 2);
        info->addWidget(mapValue, 0, 3);
        info->setColumnMinimumWidth(1, fontMetrics().height() * 8);
        info->setColumnStretch(3, 1);
        v->addLayout(info);
        hint = new QLabel;
        hint->setWordWrap(true);
        hint->setForegroundRole(QPalette::PlaceholderText);
        v->addWidget(hint);

        auto* bottom = new QHBoxLayout;
        schemeLabel = new QLabel;
        profiles = new QComboBox;
        profiles->setEditable(true);
        profiles->setInsertPolicy(QComboBox::NoInsert);
        profiles->setFocusPolicy(Qt::ClickFocus);
        profiles->setMinimumContentsLength(16);
        connect(profiles, QOverload<int>::of(&QComboBox::activated), this, [this](int) { switchProfile(); });
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        for (QAbstractButton* b : buttons->buttons()) b->setFocusPolicy(Qt::NoFocus);
        buttons->button(QDialogButtonBox::Ok)->setText(u8(langDlgOK()));
        buttons->button(QDialogButtonBox::Cancel)->setText(u8(langDlgCancel()));
        connect(buttons, &QDialogButtonBox::accepted, this, [this]() { accept(); });
        connect(buttons, &QDialogButtonBox::rejected, this, [this]() { platformKeymapRevert(); hide(); });
        bottom->addWidget(schemeLabel);
        bottom->addWidget(profiles);
        bottom->addStretch(1);
        bottom->addWidget(buttons);
        v->addLayout(bottom);

        auto* timer = new QTimer(this);
        connect(timer, &QTimer::timeout, this, [this]() { refreshInfo(); });
        timer->start(100);

        resize(fontMetrics().height() * 58, fontMetrics().height() * 22);
    }

    void open()
    {
        retranslate();
        fillProfiles();
        showPage();
        platformKeymapEditing(1);
        show();
        raise();
        activateWindow();
        setFocus();
    }

protected:
    /* Every key, Tab and Escape included, goes to the selected MSX key. */
    bool event(QEvent* ev) override
    {
        if (ev->type() == QEvent::KeyPress || ev->type() == QEvent::ShortcutOverride) {
            auto* k = static_cast<QKeyEvent*>(ev);
            if (!k->isAutoRepeat() && platformKeymapSelected() != 0) {
                if (ev->type() == QEvent::ShortcutOverride) { ev->accept(); return true; }
                int hid = hidFromKeyEvent(k);
                if (hid && platformKeymapCapture(hid)) { view->update(); return true; }
            }
        }
        return QWidget::event(ev);
    }

    void closeEvent(QCloseEvent* ev) override
    {
        if (platformKeymapModified() &&
            QMessageBox::question(this, windowTitle(), u8(langWarningDiscardChanges())) != QMessageBox::Yes) {
            ev->ignore();
            return;
        }
        platformKeymapRevert();
        ev->accept();
    }

    void hideEvent(QHideEvent*) override { platformKeymapEditing(0); }

private:
    void retranslate()
    {
        setWindowTitle(u8(langMenuToolsCtrlEditor()).remove("..."));
        tabs->setTabText(0, u8(tx("Keyboard")));
        tabs->setTabText(1, u8(tx("Port 1")));
        tabs->setTabText(2, u8(tx("Port 2")));
        deviceLabel->setText(u8(tx("Device")));
        selLabel->setText(cleanTitle(langKeyconfigSelectedKey()));
        mapLabel->setText(cleanTitle(langKeyconfigMappedTo()));
        schemeLabel->setText(cleanTitle(langKeyconfigMappingScheme()));
        hint->setText(u8(tx("Click a key, then press the host key or pad control for it. Right click a key to clear it.")));
        view->setEmptyText(u8(tx("This device has no controls to assign")));
    }

    void showPage()
    {
        platformKeymapSelect(0);
        int page = tabs->currentIndex();
        if (page <= 0) {
            deviceLabel->hide();
            device->hide();
            view->setKeys(keyboardKeys(), 4.5);
            return;
        }
        int port = page - 1;
        JoystickPortType current = joystickPortGetType(port);
        device->clear();
        for (int t = 0; t < joystickPortGetTypeCount(); t++) {
            if (!joystickPortTypeEnabled(port, (JoystickPortType)t)) continue;
            device->addItem(u8(joystickPortGetDescription((JoystickPortType)t, 1)), t);
            if (t == (int)current) device->setCurrentIndex(device->count() - 1);
        }
        deviceLabel->show();
        device->show();
        view->setKeys(controllerKeys(page, current), 3.2);
    }

    void refreshInfo()
    {
        QString sel = u8(archGetSelectedKey()), map = u8(archGetMappedKey());
        if (selValue->text() != sel) selValue->setText(sel);
        if (mapValue->text() != map) mapValue->setText(map);
    }

    void fillProfiles()
    {
        static char names[64][PLATFORM_KEYMAP_NAME_LEN];
        int n = platformKeymapProfiles(names, 64);
        profiles->clear();
        for (int i = 0; i < n; i++) profiles->addItem(u8(names[i]));
        profiles->setCurrentText(u8(platformKeymapCurrent()));
    }

    void switchProfile()
    {
        QString name = profiles->currentText().trimmed();
        if (name.isEmpty() || name == u8(platformKeymapCurrent())) return;
        if (platformKeymapModified() &&
            QMessageBox::question(this, windowTitle(), u8(langWarningDiscardChanges())) != QMessageBox::Yes) {
            profiles->setCurrentText(u8(platformKeymapCurrent()));
            return;
        }
        platformKeymapUse(name.toUtf8().constData());
        fillProfiles();
        view->update();
    }

    /* A name typed in the list saves under that name. */
    void accept()
    {
        QString name = profiles->currentText().trimmed();
        if (name.isEmpty()) name = u8(platformKeymapCurrent());
        bool other = name != u8(platformKeymapCurrent());
        if ((platformKeymapModified() || other) && !platformKeymapSave(name.toUtf8().constData())) {
            showMessage(FRONTEND_MESSAGE_ERROR, name);
            return;
        }
        platformKeymapUse(name.toUtf8().constData());
        hide();
    }

    QTabBar* tabs;
    QLabel* deviceLabel;
    QComboBox* device;
    KeyView* view;
    QLabel *selLabel, *mapLabel, *selValue, *mapValue, *hint, *schemeLabel;
    QComboBox* profiles;
};

KeyEditorWindow* window = nullptr;

} // namespace

void openKeyEditor()
{
    if (window == nullptr) window = new KeyEditorWindow;
    window->open();
}

} // namespace qbm
