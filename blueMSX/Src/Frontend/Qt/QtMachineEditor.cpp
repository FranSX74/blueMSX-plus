/*****************************************************************************
** QblueMSX - Tools > Machine Editor
**
** The Windows editor's dialog: the machine to edit, four pages (slots,
** memory, chips, extras), Save, Save As, Run and Close. What each control
** offers and does is the Windows code's, in Frontend/Common/MachineEditor.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#include "QtApp.h"
#include "MachineEditor.h"

extern "C" {
#include "Language.h"
}

#include <QButtonGroup>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QRadioButton>
#include <QStyle>
#include <QTabWidget>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <functional>
#include <vector>

namespace qbm {
namespace {

QString u8(const char* s) { return QString::fromUtf8(s ? s : ""); }

/* Keeps the widgets of virtual controls in step with them. */
class Binder {
public:
    QComboBox* combo(MeId id)
    {
        auto* c = new QComboBox;
        QObject::connect(c, QOverload<int>::of(&QComboBox::activated), [this, id, c](int i) {
            if (c->property("placeholder").toBool()) return;
            meSet(id, i);
            changed();
        });
        combos.push_back({ id, c });
        return c;
    }

    QCheckBox* check(MeId id, const char* text)
    {
        auto* c = new QCheckBox(cleanTitle(text));
        QObject::connect(c, &QCheckBox::clicked, [this, id](bool on) {
            meSet(id, on ? 1 : 0);
            changed();
        });
        checks.push_back({ id, c });
        return c;
    }

    /* Primary / Expanded, as the Windows radio buttons. */
    QWidget* expansion(MeId id)
    {
        auto* w = new QWidget;
        auto* l = new QHBoxLayout(w);
        l->setContentsMargins(0, 0, 0, 0);
        auto* primary = new QRadioButton(u8(langConfSlotPrimary()));
        auto* expanded = new QRadioButton(u8(langConfSlotExpanded()));
        auto* group = new QButtonGroup(w);
        group->addButton(primary, 0);
        group->addButton(expanded, 1);
        l->addWidget(primary);
        l->addWidget(expanded);
        l->addStretch();
        QObject::connect(group, &QButtonGroup::idClicked, [this, id](int on) {
            meSet(id, on);
            changed();
        });
        radios.push_back({ id, { primary, expanded } });
        return w;
    }

    void refresh()
    {
        for (auto& b : combos) {
            const MeCtrl* m = meCtrl(b.id);
            QSignalBlocker block(b.w);
            b.w->clear();
            bool placeholder = m->count == 0;
            b.w->setProperty("placeholder", placeholder);
            if (placeholder) {
                b.w->addItem(u8(m->text));
                b.w->setCurrentIndex(0);
            }
            else {
                for (int i = 0; i < m->count; i++) b.w->addItem(u8(m->items[i]));
                b.w->setCurrentIndex(m->sel);
                if (m->sel < 0) b.w->setPlaceholderText(u8(m->text));
            }
            b.w->setEnabled(m->enabled && !placeholder);
        }
        for (auto& b : checks) {
            const MeCtrl* m = meCtrl(b.id);
            QSignalBlocker block(b.w);
            b.w->setChecked(m->checked == 1);
            b.w->setEnabled(m->enabled);
        }
        for (auto& b : radios) {
            const MeCtrl* m = meCtrl(b.id);
            QSignalBlocker b0(b.w.first), b1(b.w.second);
            b.w.first->setChecked(m->checked != 1);
            b.w.second->setChecked(m->checked == 1);
            b.w.second->setEnabled(m->enabled);
        }
    }

    std::function<void()> changed = []() {};

private:
    struct C { MeId id; QComboBox* w; };
    struct K { MeId id; QCheckBox* w; };
    struct R { MeId id; std::pair<QRadioButton*, QRadioButton*> w; };
    std::vector<C> combos;
    std::vector<K> checks;
    std::vector<R> radios;
};

QGroupBox* group(const char* title, QLayout* layout)
{
    auto* g = new QGroupBox(cleanTitle(title));
    g->setLayout(layout);
    return g;
}

/* slotEditProc */
bool editEntry(QWidget* parent, int index)
{
    meEditBegin(index);
    QDialog dlg(parent);
    dlg.setWindowTitle(u8(langConfEditMemTitle()));
    Binder b;
    auto* form = new QFormLayout;
    form->addRow(u8(langConfEditMemType()), b.combo(ME_ROMTYPE));

    auto* fileRow = new QHBoxLayout;
    auto* file = new QLineEdit;
    auto* browse = new QPushButton;
    browse->setIcon(dlg.style()->standardIcon(QStyle::SP_DirOpenIcon));
    fileRow->addWidget(file, 1);
    fileRow->addWidget(browse);
    form->addRow(u8(langConfEditMemFile()), fileRow);
    form->addRow(u8(langConfEditMemAddress()), b.combo(ME_ROMADDR));
    form->addRow(u8(langConfEditMemSize()), b.combo(ME_ROMSIZE));
    form->addRow(u8(langConfEditMemSlot()), b.combo(ME_ROMSLOT));

    auto syncFile = [&]() {
        const MeCtrl* m = meCtrl(ME_ROMIMAGE);
        QSignalBlocker block(file);
        if (file->text() != u8(m->text)) file->setText(u8(m->text));
        file->setEnabled(m->enabled);
        browse->setEnabled(m->enabled && meCtrl(ME_ROMBROWSE)->enabled);
    };
    b.changed = [&]() { b.refresh(); syncFile(); };
    QObject::connect(file, &QLineEdit::textEdited, [](const QString& t) { meEditImageText(t.toUtf8().constData()); });
    QObject::connect(browse, &QPushButton::clicked, [&]() {
        FrontendFileRequest req = {};
        char out[1024];
        req.kind = FRONTEND_FILE_SAVE_GENERIC;
        req.title = langConfOpenRom();
        req.filters = "ROM|*.rom;*.ri;*.mx1;*.mx2;*.col;*.sms;*.sg;*.sc;*.sram;*.zip|*|*";
        if (chooseFile(&req, out, sizeof(out))) {
            meEditImage(out);
            b.changed();
        }
    });

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText(u8(langDlgOK()));
    buttons->button(QDialogButtonBox::Cancel)->setText(u8(langDlgCancel()));
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);

    auto* l = new QVBoxLayout(&dlg);
    l->addWidget(group(langConfEditMemGB(), form));
    l->addWidget(buttons);
    dlg.resize(520, dlg.sizeHint().height());
    b.changed();

    bool ok = dlg.exec() == QDialog::Accepted;
    meEditEnd(ok);
    return ok;
}

class MachineEditorWindow : public QWidget {
public:
    MachineEditorWindow() : QWidget(mainWindow(), Qt::Window)
    {
        setWindowTitle(u8(langConfTitle()));
        auto* l = new QVBoxLayout(this);

        auto* top = new QHBoxLayout;
        top->addWidget(new QLabel(u8(langConfConfigText())));
        machines = new QComboBox;
        top->addWidget(machines, 1);
        l->addLayout(top);
        connect(machines, QOverload<int>::of(&QComboBox::activated), this, [this](int) { pickMachine(); });

        auto* tabs = new QTabWidget;
        tabs->addTab(slotsPage(), u8(langConfSlotLayout()));
        tabs->addTab(memoryPage(), u8(langConfMemory()));
        tabs->addTab(chipsPage(), u8(langConfChipEmulation()));
        tabs->addTab(extrasPage(), u8(langConfChipExtras()));
        l->addWidget(tabs, 1);

        auto* row = new QHBoxLayout;
        save = new QPushButton(u8(langDlgSave()));
        saveAs = new QPushButton(u8(langDlgSaveAs()));
        run = new QPushButton(u8(langDlgRun()));
        auto* close = new QPushButton(u8(langDlgClose()));
        row->addWidget(save);
        row->addWidget(saveAs);
        row->addStretch();
        row->addWidget(run);
        row->addWidget(close);
        l->addLayout(row);
        connect(save, &QPushButton::clicked, this, [this]() { doSave(); });
        connect(saveAs, &QPushButton::clicked, this, [this]() { doSaveAs(); });
        connect(run, &QPushButton::clicked, this, [this]() {
            if (!askLeave(langConfExitSaveTitle())) return;
            meRun();
            hide();
        });
        connect(close, &QPushButton::clicked, this, [this]() { QWidget::close(); });

        binder.changed = [this]() { refresh(); };
        resize(640, 460);
    }

    void open()
    {
        Properties* p = platformGetProperties();
        meOpen(p ? p->emulation.machineName : "");
        fillMachines();
        refresh();
        show();
        raise();
        activateWindow();
    }

protected:
    void closeEvent(QCloseEvent* ev) override
    {
        if (!askLeave(langConfExitSaveTitle())) {
            ev->ignore();
            return;
        }
        meClose();
        ev->accept();
    }

private:
    QWidget* slotsPage()
    {
        auto* w = new QWidget;
        auto* l = new QVBoxLayout(w);

        auto* board = new QFormLayout;
        board->addRow(u8(langConfBoardText()), binder.combo(ME_BOARD));
        l->addWidget(group(langConfBoardGB(), board));

        auto* slots = new QFormLayout;
        for (int i = 0; i < 4; i++) {
            slots->addRow(QString("%1 %2").arg(u8(langConfSlot())).arg(i), binder.expansion((MeId)(ME_EXPANDED0 + i)));
        }
        l->addWidget(group(langConfSlotLayoutGB(), slots));

        auto* carts = new QFormLayout;
        carts->addRow(QString("%1 1:").arg(u8(langConfCartridge())), binder.combo(ME_CART1));
        carts->addRow(QString("%1 2:").arg(u8(langConfCartridge())), binder.combo(ME_CART2));
        l->addWidget(group(langConfSlotExtSlotGB(), carts));
        l->addStretch();
        return w;
    }

    QWidget* memoryPage()
    {
        auto* w = new QWidget;
        auto* l = new QVBoxLayout(w);
        list = new QTreeWidget;
        list->setRootIsDecorated(false);
        list->setColumnCount(5);
        list->setHeaderLabels({ "", u8(langConfMemSlot()), u8(langConfMemAddress()), u8(langConfMemType()),
                                u8(langConfMemRomImage()) });
        for (int c = 0; c < 4; c++) list->header()->setSectionResizeMode(c, QHeaderView::ResizeToContents);
        list->header()->setSectionResizeMode(4, QHeaderView::Stretch);
        l->addWidget(list, 1);
        auto* row = new QHBoxLayout;
        auto* add = new QPushButton(u8(langConfMemAdd()));
        edit = new QPushButton(u8(langConfMemEdit()));
        remove = new QPushButton(u8(langConfMemRemove()));
        row->addWidget(add);
        row->addWidget(edit);
        row->addWidget(remove);
        row->addStretch();
        l->addLayout(row);

        auto editAt = [this](int index) {
            if (editEntry(this, index)) refresh();
            if (index >= 0 && index < list->topLevelItemCount()) list->setCurrentItem(list->topLevelItem(index));
        };
        connect(add, &QPushButton::clicked, this, [editAt]() { editAt(-1); });
        connect(edit, &QPushButton::clicked, this, [this, editAt]() { editAt(currentEntry()); });
        connect(list, &QTreeWidget::itemActivated, this, [this, editAt]() { editAt(currentEntry()); });
        connect(remove, &QPushButton::clicked, this, [this]() {
            int index = currentEntry();
            if (index < 0) return;
            meRemove(index);
            refresh();
            if (index < list->topLevelItemCount()) list->setCurrentItem(list->topLevelItem(index));
        });
        connect(list, &QTreeWidget::currentItemChanged, this, [this]() { updateButtons(); });
        return w;
    }

    QWidget* chipsPage()
    {
        auto* w = new QWidget;
        auto* l = new QVBoxLayout(w);
        auto* video = new QFormLayout;
        video->addRow(u8(langConfChipVideoChip()), binder.combo(ME_VIDEOCHIP));
        video->addRow(u8(langConfChipVideoRam()), binder.combo(ME_VRAM));
        l->addWidget(group(langConfChipVideoGB(), video));
        auto* sound = new QVBoxLayout;
        sound->addWidget(binder.check(ME_PSGSTEREO, langConfChipPsgStereoText()));
        l->addWidget(group(langConfChipSoundGB(), sound));
        l->addStretch();
        return w;
    }

    QWidget* extrasPage()
    {
        auto* w = new QWidget;
        auto* l = new QVBoxLayout(w);
        auto* cpu = new QFormLayout;
        cpu->addRow(u8(langConfChipZ80FreqText()), binder.combo(ME_Z80FREQ));
        cpu->addRow(u8(langConfChipR800FreqText()), binder.combo(ME_R800FREQ));
        l->addWidget(group(langConfChipCpuFreqGB(), cpu));
        auto* fdc = new QFormLayout;
        fdc->addRow(u8(langConfChipFdcNumDrivesText()), binder.combo(ME_FDCDRIVES));
        l->addWidget(group(langConfChipFdcGB(), fdc));
        auto* cmos = new QVBoxLayout;
        cmos->addWidget(binder.check(ME_CMOSENABLE, langConfCmosEnableText()));
        cmos->addWidget(binder.check(ME_CMOSBATTERY, langConfCmosBatteryText()));
        l->addWidget(group(langConfCmosGB(), cmos));
        l->addStretch();
        return w;
    }

    int currentEntry() const
    {
        QTreeWidgetItem* it = list->currentItem();
        return it ? list->indexOfTopLevelItem(it) : -1;
    }

    void updateButtons()
    {
        bool sel = currentEntry() >= 0;
        edit->setEnabled(sel);
        remove->setEnabled(sel);
        save->setEnabled(meModified());
    }

    void refresh()
    {
        binder.refresh();
        int keep = currentEntry();
        list->clear();
        for (int i = 0; i < meEntryCount(); i++) {
            char slot[128], addr[128], type[128], image[128];
            int error = 0;
            meEntry(i, slot, addr, type, image, sizeof(slot), &error);
            auto* it = new QTreeWidgetItem({ "", u8(slot), u8(addr), u8(type), u8(image) });
            if (error) it->setIcon(0, style()->standardIcon(QStyle::SP_MessageBoxWarning));
            list->addTopLevelItem(it);
        }
        if (keep >= 0 && keep < list->topLevelItemCount()) list->setCurrentItem(list->topLevelItem(keep));
        updateButtons();
    }

    void fillMachines()
    {
        const char** names;
        int n = meMachines(&names);
        QSignalBlocker block(machines);
        machines->clear();
        for (int i = 0; i < n; i++) machines->addItem(u8(names[i]));
        machines->setCurrentText(u8(meMachineName()));
    }

    /* closeProc and discardProc: OK leaves the changes behind. */
    bool askLeave(const char* title)
    {
        if (!meModified()) return true;
        return QMessageBox::question(this, u8(title), u8(langConfExitSaveText()),
                                     QMessageBox::Ok | QMessageBox::Cancel) == QMessageBox::Ok;
    }

    void pickMachine()
    {
        QString name = machines->currentText();
        if (name == u8(meMachineName())) return;
        if (!askLeave(langConfDiscardTitle())) {
            fillMachines();
            return;
        }
        meSelectMachine(name.toUtf8().constData());
        refresh();
    }

    /* saveProc */
    bool askSave(const QString& name)
    {
        return QMessageBox::question(this, u8(langConfSaveTitle()),
                                     u8(langConfSaveText()) + "\n\n    \"" + name + "\" ?",
                                     QMessageBox::Ok | QMessageBox::Cancel) == QMessageBox::Ok;
    }

    void doSave()
    {
        if (askSave(u8(meMachineName()))) {
            meSave();
            refresh();
        }
    }

    /* saveAsProc: a name, offered the existing ones; one of them is asked about. */
    void doSaveAs()
    {
        const char** names;
        int n = meMachines(&names);
        QStringList list;
        for (int i = 0; i < n; i++) list << u8(names[i]);
        bool ok = false;
        QString name = QInputDialog::getItem(this, u8(langConfSaveAsTitle()), u8(langConfSaveAsMachineName()),
                                             list, list.indexOf(u8(meMachineName())), true, &ok).trimmed();
        if (!ok || name.isEmpty()) return;
        QByteArray utf8 = name.toUtf8();
        if (utf8.size() >= 64 || name.contains('/')) {
            showMessage(FRONTEND_MESSAGE_ERROR, name);
            return;
        }
        if (meMachineExists(utf8.constData()) && !askSave(name)) return;
        meSaveAs(utf8.constData());
        fillMachines();
        refresh();
    }

    Binder       binder;
    QComboBox*   machines;
    QTreeWidget* list;
    QPushButton* edit;
    QPushButton* remove;
    QPushButton* save;
    QPushButton* saveAs;
    QPushButton* run;
};

MachineEditorWindow* window = nullptr;

}

void openMachineEditor()
{
    if (window == nullptr) window = new MachineEditorWindow;
    window->open();
}

}
