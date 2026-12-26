// Actions panel: recording and playing commands, and File > Automate > Batch.
#include "MainWindow.h"
#include "tools/Tool.h"
#include "PsEvents.h"
#include "DocArea.h"
#include "ExportFiles.h"
#include "CrashLog.h"
#include "ExtraFormats.h"
#include "HighBit.h"
#include "Actions.h"
#include "Adjustments.h"
#include "CanvasView.h"
#include "ColorSwatches.h"
#include "Document.h"
#include "ToolBox.h"
#include "Filters.h"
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
#include <QRegularExpression>
#include <QSettings>
#include <QSpinBox>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTabWidget>
#include <QTextStream>
#include <QUuid>
#include <QVBoxLayout>

#include <memory>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include <shlobj.h>
#include <shobjidl.h>
#endif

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
    connect(m_timeline, &TimelinePanel::animateRequested, this, [this] { startAnimate(); });
    connect(m_timeline, &TimelinePanel::addAudioRequested, this, [this] { addAudio(); });
    connect(m_timeline, &TimelinePanel::exportRequested, this, [this] {
        CanvasView* v = currentView();
        if (!v)
            return;
        QString path = QFileDialog::getSaveFileName(this, "Save as Animated GIF",
                                                    ExportFiles::docDir(v->document()) + "/" + ExportFiles::docBase(v->document()) + ".gif",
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
    const AdjustmentData a{kind, params.isEmpty() ? Adjustments::defaults(kind) : params};
    if (const LayerPtr grey = ToolUtil::greyTarget(d)) { // a mask or an alpha channel
        ToolUtil::setGreyTarget(d, Adjustments::apply(grey->image, a, grey.get(), d));
    } else {
        Layer* l = d->activeLayer();
        l->image = Adjustments::apply(l->image, a, l, d);
        HighBit::adopt(l);
    }
    d->commit(Adjustments::name(kind));
}

namespace {
// Windows opened by a step get the normal pointer, not the hourglass.
struct NormalCursor {
    NormalCursor() : had(QApplication::overrideCursor() != nullptr)
    {
        if (had)
            QApplication::setOverrideCursor(Qt::ArrowCursor);
    }
    ~NormalCursor()
    {
        if (had)
            QApplication::restoreOverrideCursor();
    }
    bool had;
};
} // namespace

QString MainWindow::playStep(const ActionStep& st, const ActionSet* set, int depth)
{
    ActionManager& m = ActionManager::get();
    if (st.type == "script")
        return runJsx(st.id);
    if (st.type == "plugin") {
        std::unique_ptr<NormalCursor> c(st.dialog ? new NormalCursor : nullptr);
        return runPlugin(st.id, st.dialog, st.params);
    }
    if (st.type == "stop") {
        const NormalCursor c;
        QMessageBox box(QMessageBox::Information, "Actions", st.params.value("text").toString(), QMessageBox::NoButton, this);
        QPushButton* stop = box.addButton("Stop", QMessageBox::RejectRole);
        if (st.params.value("continue").toBool())
            box.setDefaultButton(box.addButton("Continue", QMessageBox::AcceptRole));
        box.exec();
        return box.clickedButton() == stop || !st.params.value("continue").toBool() ? QString(kStopped) : QString();
    }
    if (st.type == "menu") {
        QAction* a = nullptr;
        for (const Shortcuts::MenuCommand& c : Shortcuts::menuCommands())
            if (c.id == st.id || QString(c.id).remove("…") == st.id)
                a = c.action;
        if (!a || !a->isEnabled())
            return QString("The command \"%1\" isn't available now.").arg(st.id.isEmpty() ? st.name : st.id);
        if (st.id == "File/Close" && st.params.value("save").toString() == "no" && currentView())
            currentView()->document()->setModified(false); // the action was recorded with "don't save"
        const NormalCursor c;
        m.setPlayback(st.params, st.dialog);
        a->trigger();
        m.clearPlayback();
        return {};
    }
    CanvasView* v = currentView();
    if (!v)
        return "No document is open.";
    if (st.type == "filter") {
        if (!Filters::find(st.id))
            return QString("The filter \"%1\" isn't installed.").arg(st.name);
        std::unique_ptr<NormalCursor> c(st.dialog ? new NormalCursor : nullptr);
        runFilter(st.id, st.dialog, st.params);
    } else if (st.type == "adjust") {
        std::unique_ptr<NormalCursor> c(st.dialog ? new NormalCursor : nullptr);
        applyAdjustmentStep(st.id.toInt(), st.params, st.dialog);
    } else if (st.type == "tool") {
        if (!v->replayToolStep(ToolId(st.id.toInt()), st.params))
            return QString("The step \"%1\" couldn't be played.").arg(st.name);
    } else if (st.type == "event") {
        v->finishTool();
        PsEvents::Host host;
        host.doc = v->document();
        host.color = [this](bool fg) { return fg ? m_settings.foreground : m_settings.background; };
        host.setColor = [this](bool fg, const QColor& c) {
            if (fg)
                m_toolBox->swatches()->setForeground(c);
            else
                m_toolBox->swatches()->setBackground(c);
        };
        host.play = [this](const ActionStep& s) { return playStep(s, nullptr); };
        host.add = [this](Document* d) { addDocument(d, true); };
        host.playAction = [this, set, depth](const QString& setName, const QString& action) {
            if (depth > 20)
                return QString("The actions keep calling each other in a circle.");
            std::vector<const ActionSet*> look;
            if (set && (setName.isEmpty() || set->name == setName))
                look.push_back(set);
            for (const ActionSet& s : ActionManager::get().sets)
                if (setName.isEmpty() || s.name == setName)
                    look.push_back(&s);
            for (const ActionSet* s : look)
                for (size_t a = 0; a < s->actions.size(); ++a)
                    if (s->actions[a].name == action)
                        return playSteps(*s, int(a), 0, depth + 1);
            return QString("The action \"%1\" isn't here.").arg(action);
        };
        return PsEvents::play(st.id, st.params.toVariantMap(), host);
    } else if (st.type == "if" && set) {
        const QString next = st.params.value(ActionConditions::holds(st.params.value("cond").toString(), v->document()) ? "then" : "else").toString();
        if (next.isEmpty())
            return {};
        if (depth > 20)
            return "The actions keep calling each other in a circle.";
        for (size_t i = 0; i < set->actions.size(); ++i)
            if (set->actions[i].name == next)
                return playSteps(*set, int(i), 0, depth + 1);
        return QString("The action \"%1\" isn't in this set any more.").arg(next);
    }
    return {};
}

QString MainWindow::playSteps(const ActionSet& setNow, int action, int fromStep, int depth)
{
    const ActionSet set = setNow; // copy: steps may change the list
    if (action < 0 || action >= int(set.actions.size()))
        return "The action is gone.";
    ActionManager& m = ActionManager::get();
    const bool wasPlaying = m.playing();
    m.setPlaying(true);
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const ActionItem& act = set.actions[size_t(action)];
    QString why;
    for (size_t i = size_t(std::max(0, fromStep)); i < act.steps.size() && why.isEmpty(); ++i) {
        const ActionStep& st = act.steps[i];
        if (!st.enabled)
            continue;
        if (!currentView())
            break;
        statusBar()->showMessage(QString("Playing \"%1\": %2").arg(act.name, st.name));
        why = playStep(st, &set, depth);
        QApplication::processEvents();
    }
    QApplication::restoreOverrideCursor();
    m.setPlaying(wasPlaying);
    return why;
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
    const QString name = m.sets[size_t(set)].actions[size_t(action)].name;
    const QString why = playSteps(m.sets[size_t(set)], action, fromStep);
    if (why == kStopped)
        statusBar()->showMessage(QString("Stopped \"%1\"").arg(name), 4000);
    else if (!why.isEmpty())
        QMessageBox::warning(this, "Actions", why + "\n\nThe action stopped there.");
    else
        statusBar()->showMessage(QString("Played \"%1\"").arg(name), 4000);
}

// The settings window of Batch (source folder) and Create Droplet (name and place of the droplet).
// The folder or the droplet's file comes back in `where`.
static bool chooseJob(QWidget* parent, bool droplet, BatchJob* job, QString* where)
{
    ActionManager& am = ActionManager::get();
    if (am.sets.empty())
        return false;
    QSettings s;
    QDialog dlg(parent);
    dlg.setWindowTitle(droplet ? "Create Droplet" : "Batch");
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
    QObject::connect(setCombo, qOverload<int>(&QComboBox::currentIndexChanged), &dlg, [&] { fillActions(); });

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
    QObject::connect(srcBtn, &QPushButton::clicked, &dlg, [&] {
        const QString d = QFileDialog::getExistingDirectory(&dlg, "Source Folder", srcEdit->text());
        if (!d.isEmpty())
            srcEdit->setText(d);
    });
    QObject::connect(dstBtn, &QPushButton::clicked, &dlg, [&] {
        const QString d = QFileDialog::getExistingDirectory(&dlg, "Destination Folder", dstEdit->text());
        if (!d.isEmpty())
            dstEdit->setText(d);
    });
    auto* name = new QLineEdit(&dlg);
    auto* place = new QLineEdit(s.value("droplet/folder", QStandardPaths::writableLocation(QStandardPaths::DesktopLocation)).toString(), &dlg);
    auto* placeBtn = new QPushButton("Choose…", &dlg);
    QObject::connect(placeBtn, &QPushButton::clicked, &dlg, [&] {
        const QString d = QFileDialog::getExistingDirectory(&dlg, "Where the Droplet Goes", place->text());
        if (!d.isEmpty())
            place->setText(d);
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
    if (droplet) {
        form->insertRow(0, "Droplet name:", name);
        form->insertRow(1, "Put it in:", row(place, placeBtn));
        name->setText(actCombo->currentText());
        QObject::connect(actCombo, &QComboBox::currentTextChanged, name, [name](const QString& t) {
            if (!name->isModified())
                name->setText(t);
        });
        srcEdit->hide();
        srcBtn->hide();
    } else {
        form->addRow("Source folder:", row(srcEdit, srcBtn));
        name->hide();
        place->hide();
        placeBtn->hide();
    }
    form->addRow("", subfolders);
    form->addRow("Destination:", dstMode);
    form->addRow("Folder:", row(dstEdit, dstBtn));
    form->addRow("Save as:", format);
    form->addRow("JPEG/WebP quality:", quality);
    form->addRow("File name suffix:", suffix);
    form->addRow("Errors:", errors);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    auto* lay = new QVBoxLayout(&dlg);
    lay->addLayout(form);
    if (droplet) {
        auto* tip = new QLabel("Drag pictures or folders onto the droplet and the action runs on them. For a lot of files, drop their folder.", &dlg);
        tip->setWordWrap(true);
        lay->addWidget(tip);
    }
    lay->addWidget(buttons);
    dlg.setMinimumWidth(520);
    while (dlg.exec() == QDialog::Accepted) {
        const int set = setCombo->currentIndex();
        const QString clean = name->text().trimmed().remove(QRegularExpression("[\\\\/:*?\"<>|]"));
        QString bad;
        if (actCombo->currentIndex() < 0)
            bad = "Choose an action to run.";
        else if (dstMode->currentIndex() == 0 && (dstEdit->text().isEmpty() || !QDir(dstEdit->text()).exists()))
            bad = "Choose a destination folder that exists.";
        else if (droplet && clean.isEmpty())
            bad = "Give the droplet a name.";
        else if (droplet && !QDir(place->text()).exists())
            bad = "Choose a place for the droplet that exists.";
        else if (!droplet && (srcEdit->text().isEmpty() || !QDir(srcEdit->text()).exists()))
            bad = "Choose a source folder that exists.";
        if (!bad.isEmpty()) {
            QMessageBox::warning(&dlg, dlg.windowTitle(), bad);
            continue;
        }
        if (droplet)
            s.setValue("droplet/folder", place->text());
        else
            s.setValue("batch/source", srcEdit->text());
        s.setValue("batch/dest", dstEdit->text());
        s.setValue("batch/destMode", dstMode->currentIndex());
        s.setValue("batch/format", format->currentIndex());
        s.setValue("batch/quality", quality->value());
        s.setValue("batch/suffix", suffix->text());
        job->set = am.sets[size_t(set)];
        job->action = actCombo->currentText();
        job->destination = dstMode->currentIndex();
        job->folder = dstEdit->text();
        job->format = format->currentIndex();
        job->quality = quality->value();
        job->suffix = suffix->text();
        job->subfolders = subfolders->isChecked();
        job->stopOnError = errors->currentIndex() == 0;
        *where = droplet ? QDir(place->text()).filePath(clean) : srcEdit->text();
        return true;
    }
    return false;
}

QStringList MainWindow::runBatch(const BatchJob& job, const QStringList& files)
{
    QStringList log;
    const int action = job.actionIndex();
    if (action < 0)
        return {QString("The action \"%1\" is gone.").arg(job.action)};
    QProgressDialog progress("Processing images…", "Stop", 0, int(files.size()), this);
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(0);
    struct Guard {
        int &a, &b;
        Guard(int& x, int& y) : a(x), b(y) { ++a; ++b; }
        ~Guard() { --a; --b; }
    } guard(m_quietOpen, m_unattended);
    for (int i = 0; i < files.size(); ++i) {
        progress.setValue(i);
        progress.setLabelText(QString("Processing %1 of %2: %3").arg(i + 1).arg(files.size()).arg(QFileInfo(files[i]).fileName()));
        QApplication::processEvents();
        if (progress.wasCanceled() || (job.stopOnError && !log.isEmpty()))
            break;
        const int before = m_tabs->count();
        if (!openFile(files[i]) || m_tabs->count() == before) {
            log << QString("Could not open %1: %2").arg(files[i], m_tabs->count() == before && m_openProblem.isEmpty() ? QString("it is already open") : m_openProblem);
            continue;
        }
        const QPointer<CanvasView> opened = currentView();
        const QString why = playSteps(job.set, action, 0);
        if (why == kStopped) {
            log << QString("Stopped at %1").arg(files[i]);
            break; // the file stays open to look at
        }
        if (!why.isEmpty()) {
            log << QString("%1: %2").arg(files[i], why);
            if (job.stopOnError)
                break;
        }
        // The action may have closed the file or made a new document: save the one it ended on.
        const QPointer<CanvasView> v = currentView();
        if (v && job.destination != BatchJob::LeaveOpen) {
            Document* d = v->document();
            QString saveWhy;
            if (why.isEmpty() && !d->save(job.target(files[i]), job.quality, &saveWhy)) {
                log << QString("Could not save %1: %2").arg(job.target(files[i]), saveWhy);
                if (job.stopOnError)
                    break;
            }
        }
        if (job.destination != BatchJob::LeaveOpen)
            for (const QPointer<CanvasView>& w : {v, opened})
                if (w && m_tabs->indexOf(w) >= 0) {
                    w->document()->setModified(false);
                    closeTab(m_tabs->indexOf(w));
                    QCoreApplication::sendPostedEvents(w, QEvent::DeferredDelete); // free its memory now
                }
    }
    progress.setValue(int(files.size()));
    if (!log.isEmpty() && !job.stopOnError && job.destination == BatchJob::Folder) {
        QFile f(QDir(job.folder).filePath("Batch errors.txt"));
        if (f.open(QIODevice::WriteOnly | QIODevice::Text))
            QTextStream(&f) << log.join("\n") << "\n";
    }
    return log;
}

void MainWindow::batchDialog()
{
    BatchJob job;
    QString source;
    if (!chooseJob(this, false, &job, &source))
        return;
    const QStringList files = BatchJob::collect({source}, job.subfolders);
    if (files.isEmpty()) {
        QMessageBox::information(this, "Batch", "No images were found in the source folder.");
        return;
    }
    const QStringList log = runBatch(job, files);
    if (!log.isEmpty() && job.stopOnError)
        QMessageBox::warning(this, "Batch", log.first() + "\n\nThe batch stopped there.");
    statusBar()->showMessage(QString("Batch finished: %1 files%2").arg(files.size()).arg(log.isEmpty() ? "" : QString(", %1 problems").arg(log.size())), 6000);
}

// ------------------------------------------------------------------ droplets

namespace {
// A shortcut on the desktop that starts this program with the job; files dropped on it are added by Windows.
bool makeDropletLink(const QString& link, const QString& jobFile, const QString& about)
{
    const QString exe = QCoreApplication::applicationFilePath();
#ifdef Q_OS_WIN
    const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    IShellLinkW* sl = nullptr;
    bool ok = false;
    auto w = [](const QString& s) { return reinterpret_cast<const wchar_t*>(s.utf16()); };
    if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, reinterpret_cast<void**>(&sl)))) {
        const QString target = QDir::toNativeSeparators(exe), dir = QDir::toNativeSeparators(QCoreApplication::applicationDirPath());
        const QString args = "--droplet \"" + QDir::toNativeSeparators(jobFile) + "\"";
        sl->SetPath(w(target));
        sl->SetArguments(w(args));
        sl->SetWorkingDirectory(w(dir));
        sl->SetIconLocation(w(target), 0);
        sl->SetDescription(w(about));
        IPersistFile* pf = nullptr;
        if (SUCCEEDED(sl->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(&pf)))) {
            ok = SUCCEEDED(pf->Save(w(QDir::toNativeSeparators(link + ".lnk")), TRUE));
            pf->Release();
        }
        sl->Release();
    }
    if (SUCCEEDED(init))
        CoUninitialize();
    return ok;
#else
    QFile f(link + ".desktop");
    if (!f.open(QIODevice::WriteOnly | QIODevice::Text))
        return false;
    QTextStream(&f) << "[Desktop Entry]\nType=Application\nName=" << QFileInfo(link).fileName() << "\nComment=" << about << "\nExec=\"" << exe
                    << "\" --droplet \"" << jobFile << "\" %F\nIcon=image-x-generic\n";
    f.close();
    return f.setPermissions(f.permissions() | QFileDevice::ExeOwner);
#endif
}
} // namespace

void MainWindow::createDroplet()
{
    BatchJob job;
    QString link;
    if (!chooseJob(this, true, &job, &link))
        return;
#ifdef Q_OS_WIN
    const QString file = link + ".lnk";
#else
    const QString file = link + ".desktop";
#endif
    if (QFileInfo::exists(file) &&
        QMessageBox::question(this, "Create Droplet", QString("\"%1\" is already there. Replace it?").arg(QFileInfo(link).fileName())) != QMessageBox::Yes)
        return;
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/Droplets";
    QDir().mkpath(dir);
    const QString jobFile = dir + "/" + QUuid::createUuid().toString(QUuid::WithoutBraces) + ".json";
    QFile f(jobFile);
    const bool ok = f.open(QIODevice::WriteOnly) && f.write(QJsonDocument(job.toJson()).toJson()) > 0;
    f.close();
    if (!ok || !makeDropletLink(link, jobFile, "Runs the action \"" + job.action + "\" on the pictures dropped here")) {
        QMessageBox::warning(this, "Create Droplet", "The droplet couldn't be made in " + QDir::toNativeSeparators(QFileInfo(link).absolutePath()) + ".");
        return;
    }
    statusBar()->showMessage(QString("Droplet \"%1\" is ready").arg(QFileInfo(link).fileName()), 6000);
}

bool MainWindow::runDroplet(const QString& jobFile, const QStringList& paths)
{
    QFile f(jobFile);
    const QJsonObject o = f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll()).object() : QJsonObject();
    if (o.isEmpty()) {
        QMessageBox::warning(this, "Droplet", "This droplet's settings are gone. Make it again with File > Automate > Create Droplet.");
        return true;
    }
    const BatchJob job = BatchJob::fromJson(o);
    const QStringList files = BatchJob::collect(paths, job.subfolders);
    if (files.isEmpty()) {
        QMessageBox::information(this, "Droplet", paths.isEmpty() ? "Drag pictures or folders onto the droplet to run it on them." : "No pictures were found in what was dropped.");
        return true;
    }
    if (job.destination == BatchJob::Folder && !QDir(job.folder).exists()) {
        QMessageBox::warning(this, "Droplet", "The folder for the results is gone: " + QDir::toNativeSeparators(job.folder));
        return true;
    }
    const QStringList log = runBatch(job, files);
    if (!log.isEmpty())
        QMessageBox::warning(this, "Droplet", QString("%1 of %2 pictures had a problem:\n\n%3").arg(log.size()).arg(files.size()).arg(log.mid(0, 8).join("\n")));
    return m_tabs->count() == 0;
}
