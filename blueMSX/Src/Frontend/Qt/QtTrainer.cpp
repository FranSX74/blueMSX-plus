/*****************************************************************************
** QblueMSX - Tools > Trainer
**
** The Windows Trainer plugin's two pages over the shared TrainerCore: find
** where a game keeps a value, and the cheats that hold it.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#include "QtApp.h"
#include "FrontendText.h"
#include "TrainerCore.h"

#include <QApplication>
#include <QButtonGroup>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QTabWidget>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <atomic>

namespace qbm {
namespace {

using namespace trainer;

const int MAX_ROWS = 1024;

QString tr8(const char* s) { return QString::fromUtf8(s).trimmed(); }

/* Two radio buttons in a group box; returns the box. */
QGroupBox* pair(const char* title, QRadioButton*& a, const char* aText, QRadioButton*& b, const char* bText)
{
    auto* box = new QGroupBox(tr8(title));
    auto* l = new QVBoxLayout(box);
    l->addWidget(a = new QRadioButton(tr8(aText)));
    l->addWidget(b = new QRadioButton(tr8(bText)));
    return box;
}

/* Description, address, value, display and size: the plugin's cheat dialog. */
bool editCheat(QWidget* parent, Cheat& c, const char* title)
{
    const Text& t = text();
    QDialog dlg(parent);
    dlg.setWindowTitle(tr8(title));
    auto* form = new QFormLayout(&dlg);
    auto* desc = new QLineEdit(QString::fromStdString(c.description));
    desc->setMinimumWidth(260);
    auto* addr = new QLineEdit(QString::fromStdString(formatValue(c.address, true, true)));
    addr->setMaxLength(4);
    auto* value = new QLineEdit(QString::fromStdString(formatValue(c.value, c.hex, c.word)));
    QRadioButton *dec, *hex, *b8, *b16;
    QGroupBox* display = pair(t.displayValueAs, dec, t.decimal, hex, t.hexadecimal);
    QGroupBox* size = pair(t.dataSize, b8, t.eightBit, b16, t.sixteenBit);
    (c.hex ? hex : dec)->setChecked(true);
    (c.word ? b16 : b8)->setChecked(true);
    auto* boxes = new QHBoxLayout;
    boxes->addWidget(display);
    boxes->addWidget(size);
    form->addRow(tr8(t.description), desc);
    form->addRow(tr8(t.address), addr);
    form->addRow(tr8(t.value), value);
    form->addRow(boxes);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText(tr8(t.ok));
    buttons->button(QDialogButtonBox::Cancel)->setText(tr8(t.cancel));
    form->addRow(buttons);

    /* The value is shown again when the display or the size changes. */
    int current = c.value;
    bool curHex = c.hex, curWord = c.word;
    auto reshow = [&]() {
        int v;
        if (parseValue(value->text().toStdString(), curHex, curWord, &v)) current = v;
        curHex = hex->isChecked();
        curWord = b16->isChecked();
        current &= curWord ? 0xffff : 0xff;
        value->setText(QString::fromStdString(formatValue(current, curHex, curWord)));
    };
    for (QRadioButton* r : { dec, hex, b8, b16 }) QObject::connect(r, &QRadioButton::toggled, &dlg, [&](bool on) { if (on) reshow(); });

    QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, [&]() {
        int a, v;
        bool ok = parseValue(addr->text().toStdString(), true, true, &a) && a >= 0;
        ok = ok && parseValue(value->text().toStdString(), hex->isChecked(), b16->isChecked(), &v);
        if (!ok) {
            QApplication::beep();
            return;
        }
        c.description = desc->text().toStdString();
        c.address = (uint16_t)a;
        c.value = v & (b16->isChecked() ? 0xffff : 0xff);
        c.hex = hex->isChecked();
        c.word = b16->isChecked();
        dlg.accept();
    });
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    return dlg.exec() == QDialog::Accepted;
}

class TrainerWindow : public QWidget {
public:
    TrainerWindow() : QWidget(mainWindow(), Qt::Window)
    {
        const Text& t = text();
        setWindowTitle(tr8(t.caption));
        auto* tabs = new QTabWidget;
        tabs->addTab(findPage(), tr8(t.findCheats));
        tabs->addTab(cheatsPage(), tr8(t.activeCheats));
        auto* l = new QVBoxLayout(this);
        l->addWidget(tabs);
        resize(720, 520);
    }

    void refresh()
    {
        const Text& t = text();
        bool isPaused = paused();
        bool on = isPaused || running();
        for (QPushButton* b : { runFind, runCheats }) {
            b->setText(tr8(running() ? t.pause : t.run));
            b->setEnabled(on);
        }
        snapshotBt->setEnabled(isPaused);
        searchBt->setEnabled(isPaused && hasSnapshot());
        undoBt->setEnabled(isPaused && canUndo());
        fillMatches();
        addFromFind->setEnabled(isPaused && results->currentItem() != nullptr &&
                                results->currentItem()->data(0, Qt::UserRole).isValid());
        fillCheats();
    }

private:
    bool word() const { return b16->isChecked(); }
    bool hex() const  { return hexBt->isChecked(); }

    QWidget* findPage()
    {
        const Text& t = text();
        auto* page = new QWidget;
        auto* grid = new QGridLayout(page);

        auto* left = new QVBoxLayout;
        left->addWidget(pair(t.displayValueAs, decBt, t.decimal, hexBt, t.hexadecimal));
        left->addWidget(pair(t.dataSize, b8, t.eightBit, b16, t.sixteenBit));
        decBt->setChecked(true);
        b8->setChecked(true);

        auto* cmpBox = new QGroupBox(tr8(t.compareType));
        auto* cmpLayout = new QGridLayout(cmpBox);
        const char* names[] = { t.equal, t.notEqual, t.lessThan, t.lessOrEqual, t.greaterThan, t.greaterOrEqual };
        for (int i = 0; i < 6; i++) {
            compareBt[i] = new QRadioButton(tr8(names[i]));
            cmpLayout->addWidget(compareBt[i], i / 2, i % 2);
        }
        compareBt[0]->setChecked(true);
        left->addWidget(cmpBox);

        auto* withBox = new QGroupBox(tr8(t.compareNewValueWith));
        auto* withLayout = new QGridLayout(withBox);
        withLayout->addWidget(againstBt[OLD_VALUE] = new QRadioButton(tr8(t.oldValue)), 0, 0);
        withLayout->addWidget(againstBt[CHANGE] = new QRadioButton(tr8(t.change)), 1, 0);
        withLayout->addWidget(changeEdit = new QLineEdit("1"), 1, 1);
        withLayout->addWidget(againstBt[SPECIFIC] = new QRadioButton(tr8(t.specificValue)), 2, 0);
        withLayout->addWidget(specificEdit = new QLineEdit("0"), 2, 1);
        againstBt[SPECIFIC]->setChecked(true);
        changeEdit->setMaximumWidth(80);
        specificEdit->setMaximumWidth(80);
        left->addWidget(withBox);
        left->addStretch();

        results = new QTreeWidget;
        results->setRootIsDecorated(false);
        results->setUniformRowHeights(true);
        results->setHeaderLabels({ tr8(t.address), tr8(t.oldValue), tr8(t.newValue), tr8(t.change) });
        results->header()->setSectionResizeMode(QHeaderView::Stretch);
        count = new QLabel;

        auto* buttons = new QHBoxLayout;
        buttons->addWidget(runFind = new QPushButton);
        buttons->addStretch();
        buttons->addWidget(snapshotBt = new QPushButton(tr8(t.snapshot)));
        buttons->addWidget(searchBt = new QPushButton(tr8(t.search)));
        buttons->addWidget(undoBt = new QPushButton(tr8(t.undo)));
        buttons->addWidget(addFromFind = new QPushButton(tr8(t.addCheat)));

        auto* right = new QVBoxLayout;
        right->addWidget(results, 1);
        right->addWidget(count);
        grid->addLayout(left, 0, 0);
        grid->addLayout(right, 0, 1);
        grid->setColumnStretch(1, 1);
        grid->addLayout(buttons, 1, 0, 1, 2);

        connect(runFind, &QPushButton::clicked, this, []() { runOrPause(); });
        connect(snapshotBt, &QPushButton::clicked, this, [this]() { snapshot(); refresh(); });
        connect(searchBt, &QPushButton::clicked, this, [this]() { doSearch(); });
        connect(undoBt, &QPushButton::clicked, this, [this]() { undo(); refresh(); });
        connect(addFromFind, &QPushButton::clicked, this, [this]() { addFromMatch(); });
        connect(results, &QTreeWidget::itemDoubleClicked, this, [this]() { if (paused()) addFromMatch(); });
        connect(results, &QTreeWidget::currentItemChanged, this, [this]() {
            addFromFind->setEnabled(paused() && results->currentItem() &&
                                    results->currentItem()->data(0, Qt::UserRole).isValid());
        });
        for (QRadioButton* r : { decBt, hexBt, b8, b16 }) {
            connect(r, &QRadioButton::toggled, this, [this](bool on) { if (on) fillMatches(); });
        }
        return page;
    }

    QWidget* cheatsPage()
    {
        const Text& t = text();
        auto* page = new QWidget;
        auto* l = new QVBoxLayout(page);
        cheatList = new QTreeWidget;
        cheatList->setRootIsDecorated(false);
        cheatList->setHeaderLabels({ tr8(t.description), tr8(t.address), tr8(t.value) });
        cheatList->header()->setSectionResizeMode(0, QHeaderView::Stretch);
        l->addWidget(cheatList, 1);

        auto* buttons = new QHBoxLayout;
        buttons->addWidget(runCheats = new QPushButton);
        buttons->addStretch();
        QPushButton* add = new QPushButton(tr8(t.addCheat));
        buttons->addWidget(add);
        buttons->addWidget(enableBt = new QPushButton(tr8(t.enable)));
        buttons->addWidget(removeBt = new QPushButton(tr8(t.remove)));
        buttons->addWidget(removeAllBt = new QPushButton(tr8(t.removeAll)));
        QPushButton* load = new QPushButton(tr8(t.loadCheat));
        buttons->addWidget(load);
        buttons->addWidget(saveBt = new QPushButton(tr8(t.saveCheat)));
        l->addLayout(buttons);

        connect(runCheats, &QPushButton::clicked, this, []() { runOrPause(); });
        connect(add, &QPushButton::clicked, this, [this]() {
            Cheat c;
            c.description = text().newCheat;
            c.enabled = true;
            if (editCheat(this, c, text().addCheat)) addCheat(c);
            refresh();
        });
        connect(enableBt, &QPushButton::clicked, this, [this]() {
            int i = selectedCheat();
            if (i >= 0) enableCheat(i, !cheats()[i].enabled);
            refresh();
        });
        connect(removeBt, &QPushButton::clicked, this, [this]() { removeCheat(selectedCheat()); refresh(); });
        connect(removeAllBt, &QPushButton::clicked, this, [this]() { removeAllCheats(); refresh(); });
        connect(load, &QPushButton::clicked, this, [this]() { fileAction(false); });
        connect(saveBt, &QPushButton::clicked, this, [this]() { fileAction(true); });
        connect(cheatList, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* item, int column) {
            if (filling || column != 0) return;
            int i = cheatList->indexOfTopLevelItem(item);
            bool on = item->checkState(0) == Qt::Checked;
            if (i >= 0 && cheats()[i].enabled != on) enableCheat(i, on);
            updateCheatButtons();
        });
        connect(cheatList, &QTreeWidget::currentItemChanged, this, [this]() { updateCheatButtons(); });
        connect(cheatList, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* item) {
            int i = cheatList->indexOfTopLevelItem(item);
            if (i < 0) return;
            Cheat c = cheats()[i];
            if (editCheat(this, c, text().change)) replaceCheat(i, c);
            refresh();
        });
        return page;
    }

    int selectedCheat() const
    {
        return cheatList->currentItem() ? cheatList->indexOfTopLevelItem(cheatList->currentItem()) : -1;
    }

    void updateCheatButtons()
    {
        int i = selectedCheat();
        enableBt->setEnabled(i >= 0);
        removeBt->setEnabled(i >= 0);
        removeAllBt->setEnabled(!cheats().empty());
        saveBt->setEnabled(!cheats().empty());
        enableBt->setText(tr8(i >= 0 && cheats()[i].enabled ? text().disable : text().enable));
    }

    void doSearch()
    {
        Compare compare = EQUAL;
        Against against = SPECIFIC;
        for (int i = 0; i < 6; i++) if (compareBt[i]->isChecked()) compare = (Compare)i;
        for (int i = 0; i < 3; i++) if (againstBt[i]->isChecked()) against = (Against)i;
        int value = 0;
        if (against != OLD_VALUE) {
            QLineEdit* e = against == CHANGE ? changeEdit : specificEdit;
            if (!parseValue(e->text().toStdString(), hex(), word(), &value)) {
                QApplication::beep();
                e->setFocus();
                return;
            }
        }
        search(compare, against, value, word());
        refresh();
    }

    void addFromMatch()
    {
        QTreeWidgetItem* item = results->currentItem();
        if (item == nullptr || !item->data(0, Qt::UserRole).isValid()) return;
        Cheat c;
        c.description = text().newCheat;
        c.address = (uint16_t)item->data(0, Qt::UserRole).toInt();
        c.value = item->data(2, Qt::UserRole).toInt();
        c.word = word();
        c.hex = hex();
        c.enabled = true;
        if (editCheat(this, c, text().addCheat)) addCheat(c);
        refresh();
    }

    void fileAction(bool save)
    {
        FrontendFileRequest req = {};
        char out[1024];
        req.kind = FRONTEND_FILE_SAVE_GENERIC;
        req.save = save ? 1 : 0;
        req.allowCreate = save ? 1 : 0;
        req.title = save ? text().saveCheat : text().loadCheat;
        req.filters = tx("blueMSX cheats|*.mcf");
        req.defaultName = save ? "cheats.mcf" : NULL;
        if (!chooseFile(&req, out, sizeof(out))) return;
        std::string path = out;
        if (save && path.find('.', path.find_last_of('/') + 1) == std::string::npos) path += ".mcf";
        bool ok = save ? saveCheats(path) : loadCheats(path);
        if (!ok) showMessage(FRONTEND_MESSAGE_ERROR, QString::fromStdString(path));
        refresh();
    }

    void fillMatches()
    {
        const Text& t = text();
        int keep = results->currentItem() ? results->currentItem()->data(0, Qt::UserRole).toInt() : -1;
        results->clear();
        int total = matchCount();
        if (!hasSnapshot()) {
            count->clear();
            return;
        }
        std::vector<Match> list = matches(word(), MAX_ROWS);
        QList<QTreeWidgetItem*> items;
        QTreeWidgetItem* current = nullptr;
        for (const Match& m : list) {
            int diff = m.newValue - m.oldValue;
            if (hex()) diff &= word() ? 0xffff : 0xff;
            auto* item = new QTreeWidgetItem({
                QString::fromStdString(formatValue(m.address, true, true)),
                QString::fromStdString(formatValue(m.oldValue, hex(), word())),
                QString::fromStdString(formatValue(m.newValue, hex(), word())),
                QString::fromStdString(formatValue(diff, hex(), word())) });
            for (int c = 0; c < 4; c++) {
                item->setFont(c, monoFont());
                item->setTextAlignment(c, Qt::AlignRight | Qt::AlignVCenter);
            }
            item->setData(0, Qt::UserRole, (int)m.address);
            item->setData(2, Qt::UserRole, m.newValue);
            if (m.address == keep) current = item;
            items.append(item);
        }
        if (total > MAX_ROWS) items.append(new QTreeWidgetItem({ tr8(t.truncated) }));
        results->addTopLevelItems(items);
        if (current) results->setCurrentItem(current);
        count->setText(QString::number(total));
    }

    void fillCheats()
    {
        int keep = selectedCheat();
        filling = true;
        cheatList->clear();
        for (const Cheat& c : cheats()) {
            auto* item = new QTreeWidgetItem({ QString::fromStdString(c.description),
                                               QString::fromStdString(formatValue(c.address, true, true)),
                                               QString::fromStdString(formatValue(c.value, c.hex, c.word)) });
            for (int col = 1; col < 3; col++) {
                item->setFont(col, monoFont());
                item->setTextAlignment(col, Qt::AlignRight | Qt::AlignVCenter);
            }
            item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
            item->setCheckState(0, c.enabled ? Qt::Checked : Qt::Unchecked);
            cheatList->addTopLevelItem(item);
        }
        if (keep >= 0 && keep < cheatList->topLevelItemCount()) cheatList->setCurrentItem(cheatList->topLevelItem(keep));
        filling = false;
        updateCheatButtons();
    }

    QRadioButton *decBt, *hexBt, *b8, *b16;
    QRadioButton *compareBt[6], *againstBt[3];
    QLineEdit    *changeEdit, *specificEdit;
    QTreeWidget  *results, *cheatList;
    QLabel       *count;
    QPushButton  *runFind, *runCheats, *snapshotBt, *searchBt, *undoBt, *addFromFind;
    QPushButton  *enableBt, *removeBt, *removeAllBt, *saveBt;
    bool          filling = false;
};

TrainerWindow*    window = nullptr;
std::atomic<bool> posted{false};

}

void openTrainer()
{
    if (window == nullptr) {
        window = new TrainerWindow;
        /* From any thread: one refresh queued at a time. */
        trainer::setNotify([]() {
            if (posted.exchange(true)) return;
            post([]() {
                posted = false;
                bool changed = trainer::update();
                if (window != nullptr && window->isVisible()) window->refresh();
                (void)changed;
            });
        });
        QObject::connect(qApp, &QApplication::aboutToQuit, []() {
            trainer::setNotify(nullptr);
            delete window;
            window = nullptr;
        });
    }
    window->refresh();
    window->show();
    window->raise();
    window->activateWindow();
}

}
