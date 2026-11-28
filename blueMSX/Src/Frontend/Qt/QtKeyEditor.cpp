/*****************************************************************************
** QblueMSX - Tools > Controls/Keyboard editor
**
** The Windows Input Editor: its theme's pictures, drawn twice their size,
** with the profile list and OK/Cancel where the theme puts them. Click an MSX
** key (or a joystick control), then press the host key or pad control for it;
** pressing one already bound takes it off. Up to three per key. A right click
** on a key clears it; on the background, it offers to reset the page.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#include "QtApp.h"
#include "KeyEditorLayout.h"

extern "C" {
#include "JoystickPort.h"
#include "Language.h"
}

#include <QComboBox>
#include <QCloseEvent>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QTimer>

#include <map>

namespace qbm {
namespace {

using namespace keyeditor;

const int SCALE = 2;

QString u8(const char* s) { return QString::fromUtf8(s ? s : ""); }

class KeyEditorWindow : public QWidget {
public:
    KeyEditorWindow() : QWidget(mainWindow(), Qt::Window)
    {
        setWindowTitle(u8(langMenuToolsCtrlEditor()).remove("..."));
        setMouseTracking(true);
        setFocusPolicy(Qt::StrongFocus);

        profiles = new QComboBox(this);
        profiles->setEditable(true);
        profiles->setInsertPolicy(QComboBox::NoInsert);
        profiles->setFocusPolicy(Qt::ClickFocus);
        connect(profiles, QOverload<int>::of(&QComboBox::activated), this, [this](int) { switchProfile(); });

        ok = new QPushButton(u8(langDlgOK()), this);
        cancel = new QPushButton(u8(langDlgCancel()), this);
        ok->setFocusPolicy(Qt::NoFocus);
        cancel->setFocusPolicy(Qt::NoFocus);
        connect(ok, &QPushButton::clicked, this, [this]() { accept(); });
        connect(cancel, &QPushButton::clicked, this, [this]() { platformKeymapRevert(); hide(); });

        auto* timer = new QTimer(this);
        connect(timer, &QTimer::timeout, this, [this]() { update(); });
        timer->start(50);

        int start = pageIndex("keyboard");
        setPage(start < 0 ? 0 : start);
    }

    void open()
    {
        fillProfiles();
        platformKeymapEditing(1);
        show();
        raise();
        activateWindow();
        setFocus();
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        const std::vector<Page>& ps = pages();
        if (ps.empty()) {
            p.drawText(rect().adjusted(8, 8, -8, -8), Qt::TextWordWrap, QString::fromStdString(error()));
            return;
        }
        p.scale(SCALE, SCALE);
        p.setRenderHint(QPainter::SmoothPixmapTransform, false);
        QFont font = p.font();
        font.setPixelSize(9);
        p.setFont(font);

        for (const Element& e : ps[page].elements) {
            if (!visible(e)) continue;
            switch (e.kind) {
            case IMAGE:
                p.drawPixmap(e.x, e.y, pixmap(e.image));
                break;
            case BUTTON: {
                const QPixmap& pm = pixmap(e.image);
                int w = pm.width() / e.frames;
                QRect r(e.x, e.y, w, pm.height());
                int frame = r.contains(mouse) ? (pressedButton ? 2 : 1) : 0;
                p.drawPixmap(e.x, e.y, pm, frame * w, 0, w, pm.height());
                break;
            }
            case TEXT: {
                const QPixmap& pm = pixmap(e.image);
                p.drawPixmap(e.x, e.y, pm);
                p.setPen(QColor::fromRgb(e.color));
                p.drawText(QRect(e.x + 2, e.y - 1, pm.width() - 4, pm.height() + 2),
                           Qt::AlignLeft | Qt::AlignVCenter, u8(text(e).c_str()));
                break;
            }
            case KEYBOARD: {
                const QPixmap& pm = pixmap(e.image);
                int w = pm.width() / e.frames;
                p.drawPixmap(e.x, e.y, pm, 0, 0, w, pm.height());
                for (const Key& k : e.keys) {
                    bool hover = QRect(e.x + k.x, e.y + k.y, k.w, k.h).contains(mouse);
                    int frame = keyFrame(k.ec, hover);
                    p.drawPixmap(e.x + k.x, e.y + k.y, pm, frame * w + k.x, k.y, k.w, k.h);
                }
                break;
            }
            case OBJECT:
                break;
            }
        }
    }

    void mouseMoveEvent(QMouseEvent* ev) override
    {
        mouse = ev->position().toPoint() / SCALE;
    }

    void leaveEvent(QEvent*) override
    {
        mouse = QPoint(-1, -1);
    }

    void mousePressEvent(QMouseEvent* ev) override
    {
        setFocus();
        mouse = ev->position().toPoint() / SCALE;
        int ec = keyAt(mouse);
        if (ev->button() == Qt::RightButton) {
            if (ec) {
                platformKeymapClear(ec);
            }
            else {
                QMenu menu;
                int table = pageTable(pages()[page]);
                menu.addAction(u8(langKeyconfigResetTab()), [table]() { platformKeymapResetTable(table); });
                menu.exec(ev->globalPosition().toPoint());
            }
            return;
        }
        if (ec) {
            platformKeymapSelect(platformKeymapSelected() == ec ? 0 : ec);
            return;
        }
        pressedButton = buttonAt(mouse);
    }

    void mouseReleaseEvent(QMouseEvent* ev) override
    {
        const Element* b = buttonAt(ev->position().toPoint() / SCALE);
        if (b != nullptr && b == pressedButton) {
            if (b->id == "theme-setpage") {
                int n = pageIndex(b->arg);
                if (n >= 0) setPage(n);
            }
            else if (b->id == "menu-joyport1" || b->id == "menu-joyport2") {
                portMenu(b->id == "menu-joyport1" ? 0 : 1, ev->globalPosition().toPoint());
            }
        }
        pressedButton = nullptr;
    }

    /* Every key, Tab and Escape included, goes to the selected MSX key. */
    bool event(QEvent* ev) override
    {
        if (ev->type() == QEvent::KeyPress) {
            auto* k = static_cast<QKeyEvent*>(ev);
            if (!k->isAutoRepeat() && platformKeymapSelected() != 0) {
                int hid = hidFromKeyEvent(k);
                if (hid && platformKeymapCapture(hid)) return true;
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

    void hideEvent(QHideEvent*) override
    {
        platformKeymapEditing(0);
    }

private:
    const QPixmap& pixmap(const std::string& path)
    {
        auto it = cache.find(path);
        if (it == cache.end()) it = cache.emplace(path, QPixmap(QString::fromStdString(path))).first;
        return it->second;
    }

    void setPage(int n)
    {
        const std::vector<Page>& ps = pages();
        platformKeymapSelect(0);
        if (ps.empty()) {
            setFixedSize(500, 120);
            profiles->hide();
            ok->hide();
            cancel->hide();
            return;
        }
        page = n;
        setFixedSize(ps[n].width * SCALE, ps[n].height * SCALE);
        for (const Element& e : ps[n].elements) {
            if (e.kind != OBJECT) continue;
            QWidget* w = e.id == "dropdown-keyconfigs" ? (QWidget*)profiles
                       : e.id == "button-ok"           ? (QWidget*)ok
                       : e.id == "button-cancel"       ? (QWidget*)cancel : nullptr;
            if (w) w->setGeometry(e.x * SCALE, e.y * SCALE, e.w * SCALE, e.h * SCALE);
        }
        update();
    }

    int keyAt(QPoint at) const
    {
        const std::vector<Page>& ps = pages();
        if (ps.empty()) return 0;
        for (const Element& e : ps[page].elements) {
            if (e.kind != KEYBOARD || !visible(e)) continue;
            for (const Key& k : e.keys) {
                if (QRect(e.x + k.x, e.y + k.y, k.w, k.h).contains(at)) return k.ec;
            }
        }
        return 0;
    }

    const Element* buttonAt(QPoint at)
    {
        const std::vector<Page>& ps = pages();
        if (ps.empty()) return nullptr;
        for (const Element& e : ps[page].elements) {
            if (e.kind != BUTTON || !visible(e)) continue;
            const QPixmap& pm = pixmap(e.image);
            if (QRect(e.x, e.y, pm.width() / e.frames, pm.height()).contains(at)) return &e;
        }
        return nullptr;
    }

    void portMenu(int port, QPoint at)
    {
        QMenu menu;
        JoystickPortType current = joystickPortGetType(port);
        for (int t = 0; t < joystickPortGetTypeCount(); t++) {
            if (!joystickPortTypeEnabled(port, (JoystickPortType)t)) continue;
            QAction* a = menu.addAction(u8(joystickPortGetDescription((JoystickPortType)t, 1)),
                                        [port, t]() { joystickPortSetType(port, (JoystickPortType)t); });
            a->setCheckable(true);
            a->setChecked(current == t);
        }
        menu.exec(at);
        platformKeymapSelect(0);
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

    QComboBox*   profiles;
    QPushButton* ok;
    QPushButton* cancel;
    int          page = 0;
    QPoint       mouse{-1, -1};
    const Element* pressedButton = nullptr;
    std::map<std::string, QPixmap> cache;
};

KeyEditorWindow* window = nullptr;

}

void openKeyEditor()
{
    if (window == nullptr) window = new KeyEditorWindow;
    window->open();
}

}
