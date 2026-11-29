/*****************************************************************************
** QblueMSX - Qt frontend: file choosers, lists, messages and small dialogs
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#include "ToolHost.h"
#include "FrontendText.h"
#include "QtApp.h"
#include "QtMixerWidgets.h"
#include "FrontendMenus.h"

extern "C" {
#include "Actions.h"
#include "AudioMixer.h"
#include "Casette.h"
#include "Emulator.h"
#include "Language.h"
#include "version.h"
}

#include <QCheckBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QEvent>
#include <QFileDialog>
#include <QGridLayout>
#include <QHeaderView>
#include <QSignalBlocker>
#include <QSlider>
#include <QTableWidget>
#include <QLabel>
#include <QLineEdit>
#include <QHBoxLayout>
#include <QFormLayout>
#include <QRegularExpressionValidator>
#include <QListWidget>
#include <QProgressBar>
#include <QPushButton>
#include <QTimer>
#include <QMessageBox>
#include <QUrl>
#include <QVBoxLayout>

#include <cstdlib>
#include <cstring>

namespace qbm {

static QString u8(const char* s) { return QString::fromUtf8(s ? s : ""); }

/* "Label|*.rom;*.ri|Label 2|*.zip" -> "Label (*.rom *.ri)", "Label 2 (*.zip)" */
static QStringList qtFilters(const char* filters)
{
    QStringList out;
    if (filters == NULL) return out;
    QStringList parts = u8(filters).split('|');
    for (int i = 0; i + 1 < parts.size(); i += 2) {
        QString patterns = parts[i + 1];
        patterns.replace(';', ' ');
        out << parts[i] + " (" + patterns + ")";
    }
    return out;
}

/* BLUEMSX_TEST runs need Qt's own dialog, which the script can drive. */
static bool useNativeDialogs()
{
    return getenv("BLUEMSX_TEST") == NULL;
}

int chooseFile(const FrontendFileRequest* req, char* out, int outSize)
{
    QFileDialog dlg(mainWindow(), u8(req->title), u8(req->defaultDir));
    if (req->directory) {
        dlg.setFileMode(QFileDialog::Directory);
        dlg.setOption(QFileDialog::ShowDirsOnly);
    }
    else if (req->save || req->allowCreate) {
        dlg.setFileMode(QFileDialog::AnyFile);
    }
    else {
        dlg.setFileMode(QFileDialog::ExistingFile);
    }
    dlg.setAcceptMode(req->save ? QFileDialog::AcceptSave : QFileDialog::AcceptOpen);
    if (!useNativeDialogs()) dlg.setOption(QFileDialog::DontUseNativeDialog);
    QStringList filters = qtFilters(req->filters);
    if (!filters.isEmpty()) {
        filters << QString::fromUtf8(langFileAll()) + " (*)";
        dlg.setNameFilters(filters);
    }
    if (req->defaultName && *req->defaultName) dlg.selectFile(u8(req->defaultName));

    if (dlg.exec() != QDialog::Accepted || dlg.selectedFiles().isEmpty()) return 0;
    QByteArray path = dlg.selectedFiles().first().toUtf8();
    if (path.size() >= outSize) return 0;
    memcpy(out, path.constData(), path.size() + 1);
    return 1;
}

int chooseFromList(FrontendListRequest* req)
{
    QDialog dlg(mainWindow());
    dlg.setWindowTitle(u8(req->title));
    auto* layout = new QVBoxLayout(&dlg);
    if (req->description) {
        auto* label = new QLabel(u8(req->description));
        label->setWordWrap(true);
        layout->addWidget(label);
    }
    if (req->zipName) {
        auto* zip = new QLabel(u8(fe::baseName(req->zipName)));
        zip->setEnabled(false);
        layout->addWidget(zip);
    }
    auto* list = new QListWidget;
    for (int i = 0; i < req->count; i++) list->addItem(u8(req->items[i]));
    list->setCurrentRow(req->selected >= 0 ? req->selected : 0);
    layout->addWidget(list);
    QCheckBox* reset = NULL;
    if (req->autostart >= 0) {
        reset = new QCheckBox(u8(langDlgZipReset()));
        reset->setChecked(req->autostart > 0);
        layout->addWidget(reset);
    }
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText(u8(langDlgOK()));
    buttons->button(QDialogButtonBox::Cancel)->setText(u8(langDlgCancel()));
    layout->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    QObject::connect(list, &QListWidget::itemDoubleClicked, &dlg, &QDialog::accept);
    dlg.resize(420, 360);
    list->setFocus();

    if (dlg.exec() != QDialog::Accepted || list->currentRow() < 0) return -1;
    if (reset) req->autostart = reset->isChecked() ? 1 : 0;
    return list->currentRow();
}

void showMessage(FrontendMessageKind kind, const QString& text)
{
    switch (kind) {
    case FRONTEND_MESSAGE_ERROR:
        QMessageBox::critical(mainWindow(), "QblueMSX", text);
        break;
    case FRONTEND_MESSAGE_WARNING:
        QMessageBox::warning(mainWindow(), "QblueMSX", text);
        break;
    default:
        if (mainWindow()) mainWindow()->screen()->showNotice(text);
        break;
    }
}

/* A question with buttons of its own (directory write-back, for one). */
int askQuestion(FrontendMessageKind kind, const char* title, const char* text,
                const char* const* buttons, int count, int defaultIndex, int cancelIndex)
{
    QMessageBox box(mainWindow());
    QList<QAbstractButton*> made;

    box.setIcon(kind == FRONTEND_MESSAGE_ERROR ? QMessageBox::Critical : QMessageBox::Warning);
    box.setWindowTitle(u8(title));
    box.setText(u8(text));
    for (int i = 0; i < count; i++) {
        QPushButton* b = box.addButton(u8(buttons[i]), i == cancelIndex ? QMessageBox::RejectRole
                                                                        : QMessageBox::AcceptRole);
        made.append(b);
        if (i == defaultIndex) box.setDefaultButton(b);
        if (i == cancelIndex) box.setEscapeButton(b);
    }
    box.exec();
    int pressed = made.indexOf(box.clickedButton());
    return pressed < 0 ? cancelIndex : pressed;
}

static void showAbout()
{
    QString text = QString("<h3>QblueMSX</h3>"
                           "<p>blueMSX+ %1, Qt %2</p>"
                           "<p>%3</p><p>%4</p>"
                           "<p>%5 GNU General Public License, version 2 or later.</p>"
                           "<p><a href=\"https://github.com/Hesoten/blueMSX-plus\">"
                           "https://github.com/Hesoten/blueMSX-plus</a></p>")
                       .arg(BLUE_MSX_VERSION, qVersion(), u8(langDlgAboutForkNote()).toHtmlEscaped(),
                            u8(langDlgAboutOrigDevel()).toHtmlEscaped(), u8(langDlgAboutLisence()).toHtmlEscaped());
    QMessageBox box(mainWindow());
    box.setWindowTitle(u8(langDlgAboutTitle()));
    box.setTextFormat(Qt::RichText);
    box.setText(text);
    box.exec();
}

/* ---- Language ---------------------------------------------------------------- */

static QDialog* languageDialog;

static void openLanguage()
{
    delete languageDialog;
    auto* dlg = languageDialog = new QDialog(mainWindow());
    dlg->setWindowTitle(u8(langDlgLangTitle()));
    auto* layout = new QVBoxLayout(dlg);
    layout->addWidget(new QLabel(u8(langDlgLangLangText())));
    auto* list = new QListWidget;
    Properties* p = platformGetProperties();
    for (int i = 0; ; i++) {
        EmuLanguageType t = langGetType(i);
        if (t == EMU_LANG_UNKNOWN) break;
        auto* item = new QListWidgetItem(u8(langToName(t, 1)));
        item->setData(Qt::UserRole, (int)t);
        list->addItem(item);
        if (p->language == t) list->setCurrentItem(item);
    }
    layout->addWidget(list);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText(u8(langDlgOK()));
    buttons->button(QDialogButtonBox::Cancel)->setText(u8(langDlgCancel()));
    layout->addWidget(buttons);
    auto choose = [dlg, list]() {
        QListWidgetItem* item = list->currentItem();
        dlg->close();
        if (item == NULL) return;
        EmuLanguageType t = (EmuLanguageType)item->data(Qt::UserRole).toInt();
        post([t]() {
            Properties* q = platformGetProperties();
            if (q->language == t) return;
            Properties old = *q;
            q->language = t;
            langSetLanguage(t);
            platformApplyProperties(&old);
            platformSaveProperties();
            if (mainWindow()) {
                mainWindow()->rebuildMenuBar();
                mainWindow()->applyWindowSettings();    /* the skin has language-dependent tooltips */
            }
            refreshDialogs();
        });
    };
    QObject::connect(buttons, &QDialogButtonBox::accepted, dlg, choose);
    QObject::connect(buttons, &QDialogButtonBox::rejected, dlg, &QDialog::close);
    QObject::connect(list, &QListWidget::itemDoubleClicked, dlg, choose);
    dlg->resize(300, 420);
    dlg->show();
}

/* ---- Cassette position --------------------------------------------------------- */

static void openTape()
{
    static const char* const types[] = { "ASCII", tx("Binary"), tx("Basic"), tx("Custom") };
    bool suspended = false;
    if (emulatorGetState() == EMU_RUNNING) {
        emulatorSuspend();
        suspended = true;
    }

    QDialog dlg(mainWindow());
    dlg.setWindowTitle(u8(langDlgTapeTitle()));
    auto* layout = new QVBoxLayout(&dlg);
    auto* position = new QLabel;
    layout->addWidget(position);
    auto* table = new QTableWidget;
    table->setColumnCount(3);
    table->setHorizontalHeaderLabels({ u8(langDlgTabPosition()), u8(langDlgTabType()), u8(langDlgTabFilename()) });
    table->verticalHeader()->hide();
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->horizontalHeader()->setStretchLastSection(true);
    layout->addWidget(table, 1);

    int count = 0;
    TapeContent* tc = tapeGetContent(&count);
    table->setRowCount(tc ? count : 0);
    UInt32 cur = tapeGetCurrentPos();
    for (int i = 0; tc && i < count; i++) {
        char name[9];
        memcpy(name, tc[i].fileName, 8);
        name[8] = 0;
        table->setItem(i, 0, new QTableWidgetItem(QString::number(tc[i].pos)));
        table->setItem(i, 1, new QTableWidgetItem(types[tc[i].type & 3]));
        table->setItem(i, 2, new QTableWidgetItem(u8(name)));
        if ((UInt32)tc[i].pos == cur) table->selectRow(i);
    }
    auto showPos = [position]() {
        position->setText(QString("%1 %2 / %3").arg(u8(langDlgTapeCurrentPos()))
                              .arg(tapeGetCurrentPos()).arg(tapeGetLength()));
    };
    showPos();

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText(u8(langDlgOK()));
    buttons->button(QDialogButtonBox::Cancel)->setText(u8(langDlgCancel()));
    auto* rewind = buttons->addButton(u8(langMenuCasRewind()), QDialogButtonBox::ActionRole);
    layout->addWidget(buttons);
    QObject::connect(rewind, &QPushButton::clicked, [&]() {
        tapeSetCurrentPos(0);
        table->clearSelection();
        showPos();
    });
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    QObject::connect(table, &QTableWidget::cellDoubleClicked, &dlg, &QDialog::accept);
    dlg.resize(420, 400);

    if (dlg.exec() == QDialog::Accepted && tc) {
        int row = table->currentRow();
        if (row >= 0 && row < count && table->selectionModel()->hasSelection()) tapeSetCurrentPos(tc[row].pos);
    }
    if (suspended) emulatorResume();
}

/* ---- Mixer ------------------------------------------------------------------------ */

/* Options > Sound mixer: a strip per kind of sound, as the detailed mixer's
** compact panels: name, meter beside the volume fader, pan under it, mute;
** the master on the right with the stereo switch. */
class MixerDialog : public QDialog {
public:
    MixerDialog() : QDialog(mainWindow())
    {
        static const char* const names[MIXER_CHANNEL_TYPE_COUNT] = {
            "PSG", "SCC", "MSX-MUSIC", "MSX-AUDIO", "MoonSound", "Yamaha SFG", tx("Keyboard"), "PCM", "I/O",
            "MIDI", tx("Cassette"),
        };
        setWindowTitle(u8(langMenuToolsMixer()));
        Properties* p = platformGetProperties();
        auto* row = new QHBoxLayout(this);
        int pad = fontMetrics().height() / 3;
        row->setContentsMargins(pad * 2, pad * 2, pad * 2, pad * 2);
        row->setSpacing(pad);
        const QColor red(0xe5, 0x48, 0x4d);

        for (int i = 0; i < MIXER_CHANNEL_TYPE_COUNT; i++) {
            if (names[i] == NULL) continue;
            MixerChannel* ch = &p->sound.mixerChannel[i];
            QVBoxLayout* v;
            QFrame* strip = makeStrip(u8(names[i]), v);
            auto* meter = new Meter(2);
            auto* fader = new Fader(100, true);
            auto* mf = new QHBoxLayout;
            mf->setSpacing(3);
            mf->addStretch(1);
            mf->addWidget(meter);
            mf->addWidget(fader);
            mf->addStretch(1);
            v->addLayout(mf, 1);
            auto* pan = new PanBar;
            v->addWidget(pan);
            /* the figure too: the bar alone shows a small lean poorly */
            auto* panBox = new QLineEdit;
            panBox->setFont(monoFont(font().pointSizeF() * 0.9));
            panBox->setAlignment(Qt::AlignCenter);
            panBox->setFixedWidth(QFontMetrics(panBox->font()).horizontalAdvance("-100") + 14);
            panBox->setToolTip(u8(tx("-100 to 100: negative to the left; 0 or C the centre")));
            panBox->setValidator(new QRegularExpressionValidator(
                QRegularExpression("^\\s*([cC]|[lLrR]?\\s*\\d{0,3}|[-+]?\\d{0,3})\\s*$"), panBox));
            auto* pb = new QHBoxLayout;
            pb->addStretch(1);
            pb->addWidget(panBox);
            pb->addStretch(1);
            v->addLayout(pb);
            auto* mute = toggle("M", red, QString());
            auto* mr = new QHBoxLayout;
            mr->addStretch(1);
            mr->addWidget(mute);
            mr->addStretch(1);
            v->addLayout(mr);
            row->addWidget(strip);

            fader->changed = [ch, i](int vol) {
                ch->volume = vol;
                mixerSetChannelTypeVolume(platformGetMixer(), i, vol);
            };
            pan->changed = [ch, i, panBox](int v) {
                ch->pan = v;
                mixerSetChannelTypePan(platformGetMixer(), i, v);
                if (!panBox->hasFocus()) panBox->setText(panText(v));
            };
            /* typed: -100..100 (negative left), C or 0 the centre, or L30 / R30 */
            connect(panBox, &QLineEdit::editingFinished, [ch, i, pan, panBox]() {
                QString t = panBox->text().trimmed().toUpper().remove(' ');
                int lean = 0;
                bool ok = true;
                if (t.isEmpty() || t == "C") lean = 0;
                else if (t.startsWith('L')) lean = -t.mid(1).toInt(&ok);
                else if (t.startsWith('R')) lean = t.mid(1).toInt(&ok);
                else lean = t.toInt(&ok);
                if (ok) {
                    /* the engine's pan steps by two of these */
                    int v = 50 + qBound(-100, lean, 100) / 2;
                    ch->pan = v;
                    mixerSetChannelTypePan(platformGetMixer(), i, v);
                    pan->setValue(v);
                }
                panBox->setText(panText(ch->pan));
            });
            connect(mute, &QToolButton::toggled, [ch, i, fader, pan, panBox, meter](bool muted) {
                ch->enable = !muted;
                mixerEnableChannelType(platformGetMixer(), i, !muted);
                fader->setEnabled(!muted);
                pan->setEnabled(!muted);
                panBox->setEnabled(!muted);
                meter->setDimmed(muted);
            });
            syncs.push_back([=]() {
                QSignalBlocker a(mute);
                mute->setChecked(ch->enable == 0);
                fader->setValue(ch->volume);
                pan->setValue(ch->pan);
                if (!panBox->hasFocus()) panBox->setText(panText(ch->pan));
                panBox->setEnabled(ch->enable != 0);
                fader->setEnabled(ch->enable != 0);
                pan->setEnabled(ch->enable != 0);
                meter->setDimmed(ch->enable == 0);
            });
            meters.push_back([meter, i]() {
                Mixer* m = platformGetMixer();
                if (m) meter->setLevels(mixerMeterGetTypePercent(m, i, 0), mixerMeterGetTypePercent(m, i, 1));
            });
        }

        /* the master */
        row->addSpacing(pad);
        QVBoxLayout* v;
        QFrame* strip = makeStrip(u8(tx("Master")).toUpper(), v);
        auto* meter = new Meter(2);
        auto* fader = new Fader(75, true);
        auto* mf = new QHBoxLayout;
        mf->setSpacing(3);
        mf->addStretch(1);
        mf->addWidget(meter);
        mf->addWidget(fader);
        mf->addStretch(1);
        v->addLayout(mf, 1);
        auto* stereo = new QToolButton;
        stereo->setCheckable(true);
        stereo->setFocusPolicy(Qt::NoFocus);
        stereo->setText(u8(tx("Stereo")));
        stereo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        v->addWidget(stereo);
        auto* mute = toggle("M", red, QString());
        auto* mr = new QHBoxLayout;
        mr->addStretch(1);
        mr->addWidget(mute);
        mr->addStretch(1);
        v->addLayout(mr);
        row->addWidget(strip);
        fader->changed = [p](int vol) {
            p->sound.masterVolume = vol;
            mixerSetMasterVolume(platformGetMixer(), vol);
        };
        connect(mute, &QToolButton::toggled, [p, fader, meter](bool muted) {
            p->sound.masterEnable = !muted;
            mixerEnableMaster(platformGetMixer(), !muted);
            fader->setEnabled(!muted);
            meter->setDimmed(muted);
        });
        connect(stereo, &QToolButton::clicked, []() { post([]() { actionVolumeToggleStereo(); refreshDialogs(); }); });
        syncs.push_back([=]() {
            QSignalBlocker a(mute), b(stereo);
            mute->setChecked(p->sound.masterEnable == 0);
            fader->setValue(p->sound.masterVolume);
            fader->setEnabled(p->sound.masterEnable != 0);
            meter->setDimmed(p->sound.masterEnable == 0);
            stereo->setChecked(p->sound.stereo != 0);
        });
        meters.push_back([meter]() {
            Mixer* m = platformGetMixer();
            if (m) meter->setLevels(mixerMeterGetMasterPercent(m, 0), mixerMeterGetMasterPercent(m, 1));
        });

        /* every strip as wide as the widest */
        int w = 0;
        for (QFrame* f : strips) w = qMax(w, f->minimumWidth());
        for (QFrame* f : strips) f->setFixedWidth(w);

        timer = new QTimer(this);
        connect(timer, &QTimer::timeout, this, [this]() { for (auto& fn : meters) fn(); });
        connect(this, &QDialog::finished, [this]() { timer->stop(); platformSaveProperties(); });
        resize(sizeHint().width(), fontMetrics().height() * 17);
    }

    void sync() { for (auto& fn : syncs) fn(); }

protected:
    void showEvent(QShowEvent* e) override { timer->start(33); QDialog::showEvent(e); }
    /* The toggles' style sheets keep the palette they were set with. */
    void changeEvent(QEvent* e) override
    {
        if (e->type() == QEvent::PaletteChange || e->type() == QEvent::StyleChange) {
            for (QToolButton* b : findChildren<QToolButton*>()) {
                QString ss = b->styleSheet();
                if (ss.isEmpty()) continue;
                b->setStyleSheet(QString());
                b->setStyleSheet(ss);
            }
        }
        QDialog::changeEvent(e);
    }
    void hideEvent(QHideEvent* e) override { timer->stop(); QDialog::hideEvent(e); }

private:
    QFrame* makeStrip(const QString& name, QVBoxLayout*& v)
    {
        auto* f = new QFrame;
        f->setFrameShape(QFrame::StyledPanel);
        v = new QVBoxLayout(f);
        int pad = qMax(2, fontMetrics().height() / 5);
        v->setContentsMargins(pad * 2, pad * 2, pad * 2, pad * 2);
        v->setSpacing(pad * 2);
        QLabel* title = caption(name, QColor(), 0.8, true);
        v->addWidget(title);
        f->setMinimumWidth(qMax(fontMetrics().height() * 4, title->sizeHint().width() + pad * 4));
        strips.push_back(f);
        return f;
    }

    std::vector<std::function<void()>> syncs, meters;
    std::vector<QFrame*> strips;
    QTimer* timer;
};

static MixerDialog* mixerDialog;

static void openMixer()
{
    if (mixerDialog && !mixerDialog->isVisible()) {
        delete mixerDialog;
        mixerDialog = NULL;
    }
    if (mixerDialog == NULL) mixerDialog = new MixerDialog;
    mixerDialog->sync();
    mixerDialog->show();
    mixerDialog->raise();
    mixerDialog->activateWindow();
}

void refreshDialogs()
{
    refreshProperties();
    if (mixerDialog && mixerDialog->isVisible()) mixerDialog->sync();
}

/* ---- Dispatch ----------------------------------------------------------------------- */

/* ---- Create video clip: progress of a replay rendering to MP4 ---------------- */

static void openRenderProgress()
{
    auto* dlg = new QDialog(mainWindow());
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    dlg->setWindowModality(Qt::ApplicationModal);
    dlg->setWindowTitle(QString::fromUtf8(langMenuVideoRender()));
    auto* layout = new QVBoxLayout(dlg);
    auto* text = new QLabel;
    auto* bar = new QProgressBar;
    bar->setRange(0, 1000);
    bar->setTextVisible(false);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Cancel)->setText(QString::fromUtf8(langDlgCancel()));
    layout->addWidget(text);
    layout->addWidget(bar);
    layout->addWidget(buttons);
    dlg->resize(420, dlg->sizeHint().height());

    auto update = [dlg, text, bar]() {
        if (platformReplayRenderDone()) {
            platformReplayRenderStop(0);
            dlg->close();
            return;
        }
        int amount = platformReplayRenderProgress();
        if (amount < 0) {
            dlg->close();
            return;
        }
        bar->setValue(amount);
        text->setText(QString("%1 %2.%3%").arg(QString::fromUtf8(langDlgAmountCompleted()))
                          .arg(amount / 10).arg(amount % 10));
    };
    update();
    auto* timer = new QTimer(dlg);
    QObject::connect(timer, &QTimer::timeout, dlg, update);
    /* Cancel and the window's close button: stop, keep what was written. */
    QObject::connect(dlg, &QDialog::finished, [](int) {
        if (platformReplayRendering()) platformReplayRenderStop(1);
    });
    QObject::connect(buttons, &QDialogButtonBox::rejected, dlg, &QDialog::reject);
    timer->start(100);
    dlg->show();
}

/* ---- Load memory ------------------------------------------------------------ */

static void openLoadMemory()
{
    static QString lastFile, lastAddress = "C000";
    auto* dlg = new QDialog(mainWindow());
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    dlg->setWindowTitle(u8(langMenuToolsLoadMemory()));
    auto* form = new QFormLayout(dlg);

    auto* file = new QLineEdit(lastFile);
    file->setMinimumWidth(320);
    auto* browse = new QToolButton;
    browse->setText(QString(QChar(0x2026)));
    auto* fileRow = new QHBoxLayout;
    fileRow->addWidget(file, 1);
    fileRow->addWidget(browse);
    form->addRow(cleanTitle(langConfEditMemFile()) + ":", fileRow);

    auto* address = new QLineEdit(lastAddress);
    address->setValidator(new QRegularExpressionValidator(QRegularExpression("[0-9A-Fa-f]{1,4}"), address));
    address->setMaxLength(4);
    address->setFont(monoFont());
    address->setFixedWidth(QFontMetrics(address->font()).horizontalAdvance("FFFF") + 16);
    form->addRow(cleanTitle(langConfEditMemAddress()) + ":", address);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText(u8(langDlgOK()));
    buttons->button(QDialogButtonBox::Cancel)->setText(u8(langDlgCancel()));
    form->addRow(buttons);

    QObject::connect(browse, &QPushButton::clicked, dlg, [file]() {
        FrontendFileRequest req = {};
        char out[1024];
        req.kind = FRONTEND_FILE_SAVE_GENERIC;
        req.title = langMenuToolsLoadMemory();
        if (chooseFile(&req, out, sizeof(out))) file->setText(QString::fromUtf8(out));
    });
    QObject::connect(buttons, &QDialogButtonBox::accepted, dlg, [dlg, file, address]() {
        bool ok = false;
        int addr = address->text().toInt(&ok, 16);
        if (file->text().isEmpty() || !ok) return;
        lastFile = file->text();
        lastAddress = address->text().toUpper();
        char err[600];
        int n = platformLoadMemory(lastFile.toUtf8().constData(), addr, err, sizeof(err));
        if (n < 0) {
            showMessage(FRONTEND_MESSAGE_ERROR, QString::fromUtf8(err));
            return;
        }
        auto hex4 = [](int v) { return QString("%1").arg(v, 4, 16, QChar('0')).toUpper(); };
        showMessage(FRONTEND_MESSAGE_INFO, QString(tx("%1: %2 bytes, %3-%4")).arg(u8(langMenuToolsLoadMemory()))
                    .arg(n).arg(hex4(addr)).arg(hex4(n ? addr + n - 1 : addr)));
        dlg->close();
    });
    QObject::connect(buttons, &QDialogButtonBox::rejected, dlg, &QDialog::close);
    dlg->show();
}

void openDialog(FrontendDialog dialog, int arg)
{
    switch (dialog) {
    case FRONTEND_DIALOG_PROPERTIES:   openProperties(arg); break;
    case FRONTEND_DIALOG_LANGUAGE:     openLanguage(); break;
    case FRONTEND_DIALOG_ABOUT:        showAbout(); break;
    case FRONTEND_DIALOG_HELP:
        QDesktopServices::openUrl(QUrl("https://github.com/Hesoten/blueMSX-plus#readme"));
        break;
    case FRONTEND_DIALOG_CASSETTE_POS: openTape(); break;
    case FRONTEND_DIALOG_SHORTCUTS:    openShortcutEditor(); break;
    case FRONTEND_DIALOG_MIXER:        openMixer(); break;
    case FRONTEND_DIALOG_RENDER_VIDEO: openRenderProgress(); break;
    case FRONTEND_DIALOG_DEBUGGER:     openDebugger(); break;
    case FRONTEND_DIALOG_AGENT_ACTIVITY: openAgentActivity(); break;
    case FRONTEND_DIALOG_LOAD_MEMORY:  openLoadMemory(); break;
    case FRONTEND_DIALOG_TRAINER:      openTrainer(); break;
    case FRONTEND_DIALOG_TRACE_LOGGER: openTraceLog(); break;
    case FRONTEND_DIALOG_KEYBOARD:     openKeyEditor(); break;
    case FRONTEND_DIALOG_MACHINE_EDITOR: openMachineEditor(); break;
    case FRONTEND_DIALOG_DETAILED_MIXER: openDetailedMixer(); break;
    case FRONTEND_DIALOG_LIVE_MIDI_MIXER: openLiveMidiMixer(); break;
    case FRONTEND_DIALOG_CONTROL_DECK:   toggleControlDeck(); break;
    case FRONTEND_DIALOG_VDP_VIEWER:     toolHostShowVdpViewer(); break;
    default:
        if (mainWindow()) mainWindow()->screen()->showNotice(tx("Not available yet in QblueMSX"));
        break;
    }
}

}
