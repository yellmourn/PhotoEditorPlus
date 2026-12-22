// Actions panel: recording and playing commands, and File > Automate > Batch.
#include "MainWindow.h"
#include "DocArea.h"
#include "CrashLog.h"
#include "ExtraFormats.h"
#include "HighBit.h"
#include "Actions.h"
#include "Adjustments.h"
#include "CanvasView.h"
#include "Document.h"
#include "Layer.h"
#include "Shortcuts.h"
#include "dialogs/AdjustmentDialogs.h"
#include "panels/ActionsPanel.h"
#include "panels/TimelinePanel.h"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDirIterator>
#include <QDockWidget>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QProgressDialog>
#include <QPushButton>
#include <QRadioButton>
#include <QSettings>
#include <QSpinBox>
#include <QStatusBar>
#include <QTabWidget>
#include <QTextStream>
#include <QVBoxLayout>

void MainWindow::createActionsDock(const std::function<QDockWidget*(const QString&, const QString&, QWidget*)>& makeDock)
{
    m_actions = new ActionsPanel(this);
    m_actionsDock = makeDock("Actions", "ActionsDock", m_actions);
    connect(m_actions, &ActionsPanel::playRequested, this, &MainWindow::playAction);
    connect(m_actions, &ActionsPanel::batchRequested, this, &MainWindow::batchDialog);
    m_timeline = new TimelinePanel(this);
    m_timelineDock = makeDock("Timeline", "TimelineDock", m_timeline);
    m_timelineDock->setMinimumHeight(150);
    connect(m_timeline, &TimelinePanel::importVideoRequested, this, [this] { importVideo(); });
    connect(m_timeline, &TimelinePanel::renderVideoRequested, this, [this] { renderVideo(); });
    connect(m_timeline, &TimelinePanel::addAudioRequested, this, [this] { addAudio(); });
    connect(m_timeline, &TimelinePanel::exportRequested, this, [this] {
        CanvasView* v = currentView();
        if (!v)
            return;
        QSettings s;
        const QString base = v->document()->isUntitled() ? s.value("lastSaveDir").toString() + "/" + v->document()->displayName()
                                                         : v->document()->filePath();
        QString path = QFileDialog::getSaveFileName(this, "Save as Animated GIF",
                                                    QFileInfo(base).path() + "/" + QFileInfo(base).completeBaseName() + ".gif",
                                                    "GIF (*.gif)");
        if (path.isEmpty())
            return;
        if (!path.endsWith(".gif", Qt::CaseInsensitive))
            path += ".gif";
        QString why;
        QApplication::setOverrideCursor(Qt::WaitCursor);
        const bool ok = v->document()->save(path, 92, &why, true);
        QApplication::restoreOverrideCursor();
        if (!ok)
            QMessageBox::warning(this, "Save as Animated GIF", "Couldn't save the GIF: " + why);
        else
            statusBar()->showMessage("Saved " + QFileInfo(path).fileName(), 5000);
    });
}

// Menu commands that don't change a document (or record themselves) are left out.
static bool recordableMenu(const QString& id, const QAction* a)
{
    if (a->property("pepSelfRecord").toBool())
        return false;
    static const QStringList skip = {"View/", "Window/", "Help/", "Edit/Undo", "Edit/Redo", "Edit/Preferences", "Edit/Keyboard Shortcuts",
                                     "File/Open Recent", "File/Exit", "File/Automate", "Edit/Color Settings", "File/Close All"};
    for (const QString& s : skip)
        if (id.startsWith(s))
            return false;
    return true;
}

void MainWindow::installActionRecorder()
{
    // Every menu command leaves a note for crash reports.
    for (const Shortcuts::MenuCommand& c : Shortcuts::menuCommands()) {
        const QString id = c.id;
        connect(c.action, &QAction::triggered, this, [id] { CrashLog::note("Menu: " + id); });
    }
    for (const Shortcuts::MenuCommand& c : Shortcuts::menuCommands()) {
        if (!recordableMenu(c.id, c.action))
            continue;
        const QString id = c.id;
        connect(c.action, &QAction::triggered, this, [id] {
            ActionManager& m = ActionManager::get();
            if (m.recording())
                m.record({"menu", id, id.section('/', -1), {}, true, false});
        });
    }
}

void MainWindow::applyAdjustmentStep(int k, const QJsonObject& params, bool dialog)
{
    CanvasView* v = currentView();
    if (!v)
        return;
    const AdjKind kind = AdjKind(k);
    if (dialog && Adjustments::hasDialog(kind)) {
        // The window opens with the recorded settings.
        QSettings s;
        s.setValue("adjustments/" + QString::number(k), QJsonDocument(params).toJson(QJsonDocument::Compact));
        runAdjustmentDialog(k);
        return;
    }
    v->finishTool();
    Document* d = v->document();
    if (!AdjustmentDialog::canAdjust(d, this))
        return;
    Layer* l = d->activeLayer();
    l->image = Adjustments::apply(l->image, AdjustmentData{kind, params.isEmpty() ? Adjustments::defaults(kind) : params}, l, d);
    HighBit::adopt(l);
    d->commit(Adjustments::name(kind));
}

void MainWindow::playAction(int set, int action, int fromStep)
{
    ActionManager& m = ActionManager::get();
    if (set < 0 || set >= int(m.sets.size()) || action < 0 || action >= int(m.sets[size_t(set)].actions.size()))
        return;
    if (m.recording()) {
        QMessageBox::information(this, "Actions", "Stop recording before playing an action.");
        return;
    }
    if (!currentView()) {
        QMessageBox::information(this, "Actions", "Open a document to play an action on.");
        return;
    }
    const ActionItem act = m.sets[size_t(set)].actions[size_t(action)]; // copy: steps may change the list
    m.setPlaying(true);
    QApplication::setOverrideCursor(Qt::WaitCursor);
    for (size_t i = size_t(std::max(0, fromStep)); i < act.steps.size(); ++i) {
        const ActionStep& st = act.steps[i];
        if (!st.enabled)
            continue;
        if (!currentView())
            break;
        statusBar()->showMessage(QString("Playing \"%1\": %2").arg(act.name, st.name));
        if (st.dialog)
            QApplication::restoreOverrideCursor();
        if (st.type == "filter") {
            runFilter(st.id, st.dialog, st.params);
        } else if (st.type == "adjust") {
            applyAdjustmentStep(st.id.toInt(), st.params, st.dialog);
        } else if (st.type == "menu") {
            QAction* a = nullptr;
            for (const Shortcuts::MenuCommand& c : Shortcuts::menuCommands())
                if (c.id == st.id)
                    a = c.action;
            if (!a || !a->isEnabled()) {
                QApplication::restoreOverrideCursor();
                QMessageBox::warning(this, "Actions", QString("The command \"%1\" isn't available now, so the action stopped.").arg(st.name));
                m.setPlaying(false);
                return;
            }
            QApplication::restoreOverrideCursor();
            m.setPlayback(st.params, st.dialog);
            a->trigger();
            m.clearPlayback();
            QApplication::setOverrideCursor(Qt::WaitCursor);
        } else if (st.type == "tool") {
            if (!currentView()->replayToolStep(ToolId(st.id.toInt()), st.params)) {
                QApplication::restoreOverrideCursor();
                QMessageBox::warning(this, "Actions", QString("The step \"%1\" couldn't be played, so the action stopped.").arg(st.name));
                m.setPlaying(false);
                return;
            }
        }
        if (st.dialog)
            QApplication::setOverrideCursor(Qt::WaitCursor);
        QApplication::processEvents();
    }
    QApplication::restoreOverrideCursor();
    m.setPlaying(false);
    statusBar()->showMessage(QString("Played \"%1\"").arg(act.name), 4000);
}

void MainWindow::batchDialog()
{
    ActionManager& am = ActionManager::get();
    if (am.sets.empty())
        return;
    QSettings s;
    QDialog dlg(this);
    dlg.setWindowTitle("Batch");
    auto* setCombo = new QComboBox(&dlg);
    auto* actCombo = new QComboBox(&dlg);
    for (const ActionSet& set : am.sets)
        setCombo->addItem(set.name);
    auto fillActions = [&] {
        actCombo->clear();
        const int i = setCombo->currentIndex();
        if (i >= 0)
            for (const ActionItem& a : am.sets[size_t(i)].actions)
                actCombo->addItem(a.name);
    };
    fillActions();
    connect(setCombo, qOverload<int>(&QComboBox::currentIndexChanged), &dlg, [&] { fillActions(); });

    auto* srcEdit = new QLineEdit(s.value("batch/source").toString(), &dlg);
    auto* srcBtn = new QPushButton("Choose…", &dlg);
    auto* subfolders = new QCheckBox("Include All Subfolders", &dlg);
    auto* dstMode = new QComboBox(&dlg);
    dstMode->addItems({"Folder", "Save and Close", "None (leave open)"});
    dstMode->setCurrentIndex(s.value("batch/destMode", 0).toInt());
    auto* dstEdit = new QLineEdit(s.value("batch/dest").toString(), &dlg);
    auto* dstBtn = new QPushButton("Choose…", &dlg);
    auto* format = new QComboBox(&dlg);
    format->addItems({"Same as original", "PSD", "PNG", "JPEG", "TIFF", "WebP"});
    format->setCurrentIndex(s.value("batch/format", 0).toInt());
    auto* quality = new QSpinBox(&dlg);
    quality->setRange(1, 100);
    quality->setValue(s.value("batch/quality", 90).toInt());
    auto* suffix = new QLineEdit(s.value("batch/suffix").toString(), &dlg);
    suffix->setPlaceholderText("added to each file name, e.g. _edited");
    auto* errors = new QComboBox(&dlg);
    errors->addItems({"Stop for Errors", "Log Errors to File"});
    connect(srcBtn, &QPushButton::clicked, &dlg, [&] {
        const QString d = QFileDialog::getExistingDirectory(&dlg, "Source Folder", srcEdit->text());
        if (!d.isEmpty())
            srcEdit->setText(d);
    });
    connect(dstBtn, &QPushButton::clicked, &dlg, [&] {
        const QString d = QFileDialog::getExistingDirectory(&dlg, "Destination Folder", dstEdit->text());
        if (!d.isEmpty())
            dstEdit->setText(d);
    });
    auto row = [&dlg](QWidget* a, QWidget* b) {
        auto* w = new QWidget(&dlg);
        auto* h = new QHBoxLayout(w);
        h->setContentsMargins(0, 0, 0, 0);
        h->addWidget(a, 1);
        h->addWidget(b);
        return w;
    };
    auto* form = new QFormLayout;
    form->addRow("Set:", setCombo);
    form->addRow("Action:", actCombo);
    form->addRow("Source folder:", row(srcEdit, srcBtn));
    form->addRow("", subfolders);
    form->addRow("Destination:", dstMode);
    form->addRow("Folder:", row(dstEdit, dstBtn));
    form->addRow("Save as:", format);
    form->addRow("JPEG/WebP quality:", quality);
    form->addRow("File name suffix:", suffix);
    form->addRow("Errors:", errors);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    auto* lay = new QVBoxLayout(&dlg);
    lay->addLayout(form);
    lay->addWidget(buttons);
    dlg.setMinimumWidth(520);
    if (dlg.exec() != QDialog::Accepted)
        return;
    s.setValue("batch/source", srcEdit->text());
    s.setValue("batch/dest", dstEdit->text());
    s.setValue("batch/destMode", dstMode->currentIndex());
    s.setValue("batch/format", format->currentIndex());
    s.setValue("batch/quality", quality->value());
    s.setValue("batch/suffix", suffix->text());

    const int set = setCombo->currentIndex(), action = actCombo->currentIndex();
    if (action < 0) {
        QMessageBox::information(this, "Batch", "Choose an action to run.");
        return;
    }
    QStringList files;
    QStringList filters = {"*.psd", "*.psb", "*.png", "*.jpg", "*.jpeg", "*.bmp", "*.gif", "*.tif", "*.tiff", "*.webp"};
    for (const QString& e : ExtraFormats::readableSuffixes())
        filters << "*." + e;
    QDirIterator it(srcEdit->text(), filters, QDir::Files,
                    subfolders->isChecked() ? QDirIterator::Subdirectories : QDirIterator::NoIteratorFlags);
    while (it.hasNext())
        files << it.next();
    files.sort();
    if (files.isEmpty()) {
        QMessageBox::information(this, "Batch", "No images were found in the source folder.");
        return;
    }
    const int mode = dstMode->currentIndex();
    const QString destDir = dstEdit->text();
    if (mode == 0 && (destDir.isEmpty() || !QDir(destDir).exists())) {
        QMessageBox::warning(this, "Batch", "Choose a destination folder that exists.");
        return;
    }
    static const char* exts[] = {"", "psd", "png", "jpg", "tif", "webp"};
    QStringList log;
    QProgressDialog progress("Processing images…", "Stop", 0, int(files.size()), this);
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(0);
    ++m_quietOpen;
    struct QuietGuard {
        int& n;
        ~QuietGuard() { --n; }
    } quietGuard{m_quietOpen};
    for (int i = 0; i < files.size(); ++i) {
        progress.setValue(i);
        progress.setLabelText(QString("Processing %1 of %2: %3").arg(i + 1).arg(files.size()).arg(QFileInfo(files[i]).fileName()));
        QApplication::processEvents();
        if (progress.wasCanceled())
            break;
        const int before = m_tabs->count();
        if (!openFile(files[i]) || m_tabs->count() == before) {
            log << "Could not open " + files[i];
            if (errors->currentIndex() == 0)
                break;
            continue;
        }
        playAction(set, action, 0);
        CanvasView* v = currentView();
        if (!v)
            continue;
        Document* d = v->document();
        if (mode == 2)
            continue;
        QString target;
        if (mode == 0) {
            const QFileInfo fi(files[i]);
            const QString ext = format->currentIndex() == 0 ? fi.suffix() : QString(exts[format->currentIndex()]);
            target = QDir(destDir).filePath(fi.completeBaseName() + suffix->text() + "." + ext);
        } else {
            target = files[i];
        }
        QString why;
        if (!d->save(target, quality->value(), &why)) {
            log << QString("Could not save %1: %2").arg(target, why);
            if (errors->currentIndex() == 0) {
                QMessageBox::warning(this, "Batch", log.last());
                break;
            }
        }
        d->setModified(false);
        closeTab(m_tabs->indexOf(v));
    }
    progress.setValue(int(files.size()));
    if (!log.isEmpty() && errors->currentIndex() == 1 && mode == 0) {
        QFile f(QDir(destDir).filePath("Batch errors.txt"));
        if (f.open(QIODevice::WriteOnly | QIODevice::Text))
            QTextStream(&f) << log.join("\n") << "\n";
    }
    statusBar()->showMessage(QString("Batch finished: %1 files%2").arg(files.size()).arg(log.isEmpty() ? "" : QString(", %1 problems").arg(log.size())), 6000);
}
