/*****************************************************************************
**
** QblueMSX: Agent Control on the window's side. The Agent Activity window
** (as Win32ActivityPanel.c: a status line, then one row per action, oldest
** first, what went wrong in amber, Ctrl and + / - / 0 for the text size),
** and the hooks that run an agent's work on this thread.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
**
******************************************************************************
*/
#include "QtApp.h"

extern "C" {
#include "Platform.h"
#include "Language.h"
}
#include "AgentActivity.h"

#include <QAbstractTableModel>
#include <QApplication>
#include <QFontDatabase>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QPalette>
#include <QScrollBar>
#include <QTableView>
#include <QThread>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>
#include <atomic>

namespace qbm {

namespace {

/* Row i shows the entry with seq base + i; the log itself is the store. */
class ActivityModel : public QAbstractTableModel {
public:
    int rowCount(const QModelIndex& parent = QModelIndex()) const override
    {
        return parent.isValid() ? 0 : rows;
    }
    int columnCount(const QModelIndex& parent = QModelIndex()) const override
    {
        return parent.isValid() ? 0 : AGENT_ACTIVITY_COLUMNS;
    }
    QVariant headerData(int section, Qt::Orientation o, int role) const override
    {
        if (o == Qt::Horizontal && role == Qt::DisplayRole) {
            return QString::fromUtf8(agentActivityColumnTitle(section));
        }
        return QVariant();
    }
    QVariant data(const QModelIndex& index, int role) const override
    {
        const CtrlActivityEntry* e = entry(index.row());
        if (e == nullptr) return QVariant();
        if (role == Qt::DisplayRole || role == Qt::ToolTipRole) {
            char cell[AGENT_ACTIVITY_CELL_MAX];
            if (role == Qt::ToolTipRole) {
                /* The Target and Result in full: a column too narrow cuts them. */
                char target[AGENT_ACTIVITY_CELL_MAX];
                agentActivityCell(e, 3, target, sizeof(target));
                agentActivityCell(e, 4, cell, sizeof(cell));
                return QString::fromUtf8(target) + (target[0] && cell[0] ? "\n" : "") + QString::fromUtf8(cell);
            }
            agentActivityCell(e, index.column(), cell, sizeof(cell));
            return QString::fromUtf8(cell);
        }
        if (role == Qt::ForegroundRole && agentActivityWentWrong(e)) {
            bool dark = qApp->palette().color(QPalette::Window).lightness() < 128;
            return dark ? QColor(255, 196, 80) : QColor(150, 80, 0);
        }
        return QVariant();
    }

    /* Rows follow the log; returns true when rows were added at the end. */
    bool refresh()
    {
        UInt32 first = 0, last = 0;
        int count = ctrlActivitySeqRange(&first, &last) ? (int)(last - first + 1) : 0;
        if (count == 0) first = 1;
        cachedSeq = 0;
        if (first != base || count < rows) {
            beginResetModel();
            base = first;
            rows = count;
            endResetModel();
            return true;
        }
        if (count > rows) {
            beginInsertRows(QModelIndex(), rows, count - 1);
            rows = count;
            endInsertRows();
        }
        /* The last row may have folded more accesses into itself. */
        if (rows > 0) {
            Q_EMIT dataChanged(index(rows - 1, 0), index(rows - 1, AGENT_ACTIVITY_COLUMNS - 1));
        }
        return true;
    }

private:
    const CtrlActivityEntry* entry(int row) const
    {
        UInt32 seq = base + (UInt32)row;
        if (row < 0 || row >= rows) return nullptr;
        if (cachedSeq != seq) {
            if (!ctrlActivityEntryBySeq(seq, &cached)) return nullptr;
            cachedSeq = seq;
        }
        return &cached;
    }

    UInt32 base = 1;
    int    rows = 0;
    mutable CtrlActivityEntry cached;
    mutable UInt32 cachedSeq = 0;
};

class ActivityWindow : public QWidget {
public:
    ActivityWindow()
    {
        setWindowTitle(QString::fromUtf8(langMenuToolsAgentActivity()).remove("...").remove(QChar(0x2026)));
        status = new QLabel(this);
        status->setTextInteractionFlags(Qt::TextSelectableByMouse);
        status->setWordWrap(true);
        table = new QTableView(this);
        table->setModel(&model);
        table->setSelectionBehavior(QAbstractItemView::SelectRows);
        table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        table->setWordWrap(false);
        table->setShowGrid(false);
        table->verticalHeader()->hide();
        table->horizontalHeader()->setStretchLastSection(true);
        table->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft);
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(6, 6, 6, 6);
        layout->addWidget(status);
        layout->addWidget(table, 1);
        resize(1100, 440);
        setFontPoints(10);
        refresh();
    }

    void refresh()
    {
        char text[AGENT_ACTIVITY_STATUS_MAX];
        QScrollBar* bar = table->verticalScrollBar();
        bool atEnd = bar->value() >= bar->maximum();

        agentActivityStatus(text, sizeof(text));
        status->setText(QString::fromUtf8(text));
        model.refresh();
        fitColumns();
        /* Follows new rows only while the view is at the end. */
        if (atEnd) table->scrollToBottom();
    }

protected:
    void keyPressEvent(QKeyEvent* e) override
    {
        if (e->modifiers() & Qt::ControlModifier) {
            if (e->key() == Qt::Key_Plus || e->key() == Qt::Key_Equal) { setFontPoints(points + 1); return; }
            if (e->key() == Qt::Key_Minus) { setFontPoints(points - 1); return; }
            if (e->key() == Qt::Key_0) { setFontPoints(10); return; }
        }
        QWidget::keyPressEvent(e);
    }

private:
    void setFontPoints(int p)
    {
        points = qBound(6, p, 24);
        QFont f = monoFont();
        f.setPointSize(points);
        table->setFont(f);
        /* sentences, not figures: the window's own font, wrapped */
        QFont prose = font();
        prose.setPointSize(points);
        status->setFont(prose);
        table->verticalHeader()->setDefaultSectionSize(QFontMetrics(f).height() + 4);
        fitColumns(true);
    }

    /* Columns grow to what they show, never shrink under the person's own drag;
    ** Result takes what is left. */
    void fitColumns(bool reset = false)
    {
        QHeaderView* header = table->horizontalHeader();
        QFontMetrics metrics(table->font());
        int rows = model.rowCount();
        /* The newest rows are enough to size by: the log may hold thousands. */
        int from = rows > 200 ? rows - 200 : 0;
        for (int c = 0; c < AGENT_ACTIVITY_COLUMNS - 1; c++) {
            int wanted = header->sectionSizeHint(c);
            for (int r = from; r < rows; r++) {
                QString text = model.data(model.index(r, c), Qt::DisplayRole).toString();
                wanted = qMax(wanted, metrics.horizontalAdvance(text) + 16);
            }
            wanted = qMin(wanted, 420);
            if (reset || wanted > header->sectionSize(c)) header->resizeSection(c, wanted);
        }
    }

    QLabel*       status;
    QTableView*   table;
    ActivityModel model;
    int           points = 10;
};

ActivityWindow*   activity = nullptr;
std::atomic<bool> refreshPosted{false};

}

void openAgentActivity()
{
    if (activity == nullptr) {
        activity = new ActivityWindow;
        QObject::connect(qApp, &QApplication::aboutToQuit, []() { delete activity; activity = nullptr; });
    }
    activity->refresh();
    activity->show();
    activity->raise();
    activity->activateWindow();
}

/* From any thread, with the log locked: at most one refresh queued, at most
** one every 80 ms, so a stream of entries does not take this thread. */
void agentActivityChanged()
{
    if (refreshPosted.exchange(true)) return;
    post([]() {
        QTimer::singleShot(80, []() {
            refreshPosted = false;
            if (activity != nullptr && activity->isVisible()) activity->refresh();
        });
    });
}

/* From the serving thread: the work runs here, unless a menu or a dialog has
** a loop of its own running, as the Windows build refuses then too. */
int agentWake()
{
    if (mainWindow() == nullptr) return 0;
    post([]() {
        bool ready = QThread::currentThread()->loopLevel() <= 1 &&
                     QApplication::activeModalWidget() == nullptr &&
                     QApplication::activePopupWidget() == nullptr;
        platformControlUiRun(ready ? 1 : 0);
    });
    return 1;
}

}
