/*****************************************************************************
** QblueMSX - Tools > Trace Logger
**
** The Windows TraceWindow plugin: the text programs send with asMSX's debug
** command, kept by TraceLog from start-up, with its File and Edit menus.
** Ctrl+wheel changes the font size, as in the plugin.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#include "QtApp.h"
#include "FrontendText.h"
#include "TraceLog.h"

#include <QApplication>
#include <QFontDatabase>
#include <QMenuBar>
#include <QPlainTextEdit>
#include <QScrollBar>
#include <QTimer>
#include <QVBoxLayout>

#include <atomic>

namespace qbm {
namespace {

class TraceWindow : public QWidget {
public:
    TraceWindow() : QWidget(mainWindow(), Qt::Window)
    {
        const tracelog::Text& t = tracelog::labels();
        setWindowTitle(QString::fromUtf8(t.caption));
        auto* l = new QVBoxLayout(this);
        l->setContentsMargins(0, 0, 0, 0);
        auto* bar = new QMenuBar;
        l->setMenuBar(bar);

        QMenu* file = bar->addMenu(QString::fromUtf8(t.file));
        logAction = file->addAction(QString::fromUtf8(t.logToFile), [this]() { toggleLogging(); });
        file->addSeparator();
        file->addAction(QString::fromUtf8(t.exit), [this]() { close(); });

        QMenu* edit = bar->addMenu(QString::fromUtf8(t.edit));
        edit->addAction(QString::fromUtf8(t.selectAll), QKeySequence::SelectAll, [this]() { view->selectAll(); });
        edit->addAction(QString::fromUtf8(t.copy), QKeySequence::Copy, [this]() { view->copy(); });
        edit->addSeparator();
        edit->addAction(QString::fromUtf8(t.clearWindow), [this]() { tracelog::clear(); refresh(); });

        view = new QPlainTextEdit;
        view->setReadOnly(true);
        view->setLineWrapMode(QPlainTextEdit::NoWrap);
        view->setFont(monoFont());
        view->setPlaceholderText(tx("Nothing yet. A program writes here with asMSX's debug command (LD D,D, then JR over the text)."));
        l->addWidget(view);
        resize(600, 400);
    }

    void refresh()
    {
        uint64_t generation = 0;
        std::string text = tracelog::text(&generation);
        if (generation == shown) return;
        shown = generation;
        QScrollBar* bar = view->verticalScrollBar();
        bool atEnd = bar->value() >= bar->maximum() - 2;
        int keep = bar->value();
        view->setPlainText(QString::fromUtf8(text.c_str(), (int)text.size()));
        if (atEnd) bar->setValue(bar->maximum());
        else bar->setValue(keep);
        logAction->setText(QString::fromUtf8(tracelog::logging() ? tracelog::labels().stopLogToFile
                                                                : tracelog::labels().logToFile));
    }

private:
    void toggleLogging()
    {
        if (tracelog::logging()) {
            tracelog::stopLogging();
        }
        else {
            FrontendFileRequest req = {};
            char out[1024];
            req.kind = FRONTEND_FILE_SAVE_GENERIC;
            req.save = 1;
            req.allowCreate = 1;
            req.title = tracelog::labels().openLogFile;
            req.filters = tx("Text|*.txt");
            req.defaultName = "trace.txt";
            if (chooseFile(&req, out, sizeof(out)) && !tracelog::logTo(out)) {
                showMessage(FRONTEND_MESSAGE_ERROR, QString::fromUtf8(out));
            }
        }
        logAction->setText(QString::fromUtf8(tracelog::logging() ? tracelog::labels().stopLogToFile
                                                                : tracelog::labels().logToFile));
    }

    QPlainTextEdit* view;
    QAction*        logAction;
    uint64_t        shown = ~0ull;
};

TraceWindow*      window = nullptr;
std::atomic<bool> posted{false};

}

/* At start-up: the log keeps what comes before the window opens. */
void startTraceLog()
{
    tracelog::start([]() {
        if (posted.exchange(true)) return;
        post([]() {
            /* At most ten refreshes a second while a program floods it. */
            QTimer::singleShot(100, []() {
                posted = false;
                if (window != nullptr && window->isVisible()) window->refresh();
                else tracelog::text();      /* re-arms the notify */
            });
        });
    });
    QObject::connect(qApp, &QApplication::aboutToQuit, []() {
        tracelog::stop();
        delete window;
        window = nullptr;
    });
}

void openTraceLog()
{
    if (window == nullptr) window = new TraceWindow;
    window->refresh();
    window->show();
    window->raise();
    window->activateWindow();
}

}
