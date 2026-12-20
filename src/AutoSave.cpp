#include "AutoSave.h"

#include "CrashLog.h"
#include "Document.h"
#include "Preferences.h"
#include "PsdFormat.h"

#include <QApplication>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QStandardPaths>
#include <QTimer>
#include <QUuid>
#include <QVBoxLayout>
#include <QDialog>
#include <QDialogButtonBox>
#include <QtConcurrent/QtConcurrentRun>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <csignal>
#include <unistd.h>
#endif

namespace {
qint64 nowMs() { return QDateTime::currentMSecsSinceEpoch(); }

bool processAlive(qint64 pid)
{
    if (pid <= 0)
        return false;
    if (pid == QCoreApplication::applicationPid())
        return true;
#ifdef Q_OS_WIN
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, DWORD(pid));
    if (!h)
        return false;
    DWORD code = 0;
    const bool alive = GetExitCodeProcess(h, &code) && code == STILL_ACTIVE;
    CloseHandle(h);
    if (!alive)
        return false;
    // Make sure it is still this app and not a recycled process id.
    wchar_t path[MAX_PATH] = {};
    DWORD n = MAX_PATH;
    HANDLE q = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, DWORD(pid));
    bool ours = true;
    if (q) {
        if (QueryFullProcessImageNameW(q, 0, path, &n))
            ours = QFileInfo(QString::fromWCharArray(path, int(n))).fileName().compare(
                       QFileInfo(QCoreApplication::applicationFilePath()).fileName(), Qt::CaseInsensitive) == 0;
        CloseHandle(q);
    }
    return ours;
#else
    return ::kill(pid_t(pid), 0) == 0;
#endif
}
} // namespace

AutoSave::AutoSave(QObject* parent)
    : QObject(parent)
{
    QDir().mkpath(folder());
    m_timer = new QTimer(this);
    m_timer->setInterval(20 * 1000);
    connect(m_timer, &QTimer::timeout, this, &AutoSave::tick);
    m_timer->start();
    // Test hook: PEP_AUTOSAVE_SECONDS=5 saves every few seconds.
    const int testSecs = qEnvironmentVariableIntValue("PEP_AUTOSAVE_SECONDS");
    if (testSecs > 0)
        m_timer->setInterval(1000);
}

QString AutoSave::folder()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/AutoRecover";
}

void AutoSave::watch(Document* doc)
{
    if (!doc || m_entries.count(doc))
        return;
    Entry e;
    e.doc = doc;
    e.id = QString("%1-%2").arg(QCoreApplication::applicationPid()).arg(QUuid::createUuid().toString(QUuid::Id128).left(12));
    e.lastSave = nowMs();
    m_entries[doc] = e;
    connect(doc, &Document::historyChanged, this, [this, doc] {
        auto it = m_entries.find(doc);
        if (it != m_entries.end())
            it->second.lastChange = nowMs();
    });
    connect(doc, &Document::modifiedChanged, this, [this, doc](bool modified) {
        auto it = m_entries.find(doc);
        if (it == m_entries.end() || modified)
            return;
        // Saved: the recovery copy is no longer needed.
        if (it->second.hasFile)
            removeFiles(it->second.id);
        it->second.hasFile = false;
        it->second.lastSave = nowMs();
    });
    connect(doc, &QObject::destroyed, this, [this, doc] { forget(doc); });
}

void AutoSave::forget(Document* doc)
{
    auto it = m_entries.find(doc);
    if (it == m_entries.end())
        return;
    if (!it->second.writing)
        removeFiles(it->second.id); // a write in progress removes its own file when it ends
    m_entries.erase(it);
}

void AutoSave::removeFiles(const QString& id)
{
    const QString base = folder() + "/" + id;
    for (const char* ext : {".psd", ".psb", ".json", ".psd.tmp", ".psb.tmp"})
        QFile::remove(base + ext);
}

void AutoSave::tick()
{
    const int minutes = Preferences::get().autoSaveMinutes;
    const int testSecs = qEnvironmentVariableIntValue("PEP_AUTOSAVE_SECONDS");
    if (minutes <= 0 && testSecs <= 0)
        return;
    const qint64 every = testSecs > 0 ? qint64(testSecs) * 1000 : qint64(minutes) * 60 * 1000;
    const qint64 now = nowMs();
    for (auto& [doc, e] : m_entries) {
        if (!e.doc || e.writing || !e.doc->isModified())
            continue;
        if (e.lastChange <= e.lastSave && e.hasFile)
            continue; // nothing new since the last copy
        if (now - e.lastSave < every)
            continue;
        write(e);
    }
}

void AutoSave::saveNow()
{
    for (auto& [doc, e] : m_entries)
        if (e.doc && !e.writing && e.doc->isModified())
            write(e);
}

void AutoSave::write(Entry& e)
{
    Document* doc = e.doc;
    const QSize sz = doc->size();
    const QString ext = (sz.width() > 30000 || sz.height() > 30000) ? ".psb" : ".psd";
    const QString base = folder() + "/" + e.id;
    const QString target = base + ext;
    // A copy that shares the pixels: the user can keep working while it is written.
    Document* copy = Document::fromState(doc->currentState(), doc->displayName(), nullptr, false);
    copy->meta() = doc->meta();
    copy->moveToThread(nullptr);

    QJsonObject info;
    info["name"] = doc->displayName();
    info["path"] = doc->filePath();
    info["pid"] = qint64(QCoreApplication::applicationPid());
    info["saved"] = QDateTime::currentDateTime().toString(Qt::ISODate);
    info["file"] = QFileInfo(target).fileName();

    e.writing = true;
    e.lastSave = nowMs();
    ++m_inFlight;
    const QString id = e.id;
    QPointer<Document> watched = doc;
    CrashLog::note("Auto-save: " + doc->displayName());
    auto future = QtConcurrent::run([copy, target, base, info]() -> bool {
        copy->refresh();
        QString err;
        const QString tmp = target + ".tmp";
        bool ok = Psd::write(*copy, tmp, &err);
        delete copy;
        if (ok) {
            QFile::remove(target);
            ok = QFile::rename(tmp, target);
        } else {
            QFile::remove(tmp);
        }
        if (ok) {
            QFile f(base + ".json");
            if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
                f.write(QJsonDocument(info).toJson());
        }
        return ok;
    });
    // Finish on the main thread.
    auto* poll = new QTimer(this);
    poll->setInterval(200);
    connect(poll, &QTimer::timeout, this, [this, poll, future, id, watched, doc]() mutable {
        if (!future.isFinished())
            return;
        poll->stop();
        poll->deleteLater();
        --m_inFlight;
        const bool ok = future.result();
        auto it = m_entries.find(doc);
        if (it == m_entries.end() || !watched || it->second.id != id) {
            removeFiles(id); // closed meanwhile
            return;
        }
        it->second.writing = false;
        if (!watched->isModified()) { // saved meanwhile
            removeFiles(id);
            it->second.hasFile = false;
            return;
        }
        it->second.hasFile = ok;
        if (ok)
            emit saved(watched->displayName());
    });
    poll->start();
}

void AutoSave::cleanupOnExit()
{
    for (auto& [doc, e] : m_entries)
        if (!e.writing)
            removeFiles(e.id);
    m_entries.clear();
}

QStringList AutoSave::pendingRecoveries()
{
    QStringList out;
    QDir dir(folder());
    for (const QFileInfo& fi : dir.entryInfoList({"*.json"}, QDir::Files, QDir::Time)) {
        QFile f(fi.absoluteFilePath());
        if (!f.open(QIODevice::ReadOnly))
            continue;
        const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
        if (processAlive(o.value("pid").toVariant().toLongLong()))
            continue; // belongs to a copy of the app that is still running
        const QString file = dir.absoluteFilePath(o.value("file").toString());
        if (QFileInfo::exists(file))
            out << fi.absoluteFilePath();
        else
            QFile::remove(fi.absoluteFilePath());
    }
    // Leftover half-written files from a crash during auto-save.
    for (const QFileInfo& fi : dir.entryInfoList({"*.tmp"}, QDir::Files)) {
        const qint64 pid = fi.fileName().section('-', 0, 0).toLongLong();
        if (!processAlive(pid))
            QFile::remove(fi.absoluteFilePath());
    }
    return out;
}

void AutoSave::offerRecovery(QWidget* parent, const std::function<void(Document*)>& open)
{
    const QStringList infos = pendingRecoveries();
    if (infos.isEmpty())
        return;
    QDialog dlg(parent);
    dlg.setWindowTitle("Recover Documents");
    auto* v = new QVBoxLayout(&dlg);
    auto* label = new QLabel(QString("PhotoEditorPlus closed before %1 could be saved. These recovered copies were "
                                     "found. Tick the ones to open:")
                                 .arg(infos.size() == 1 ? "a document" : "some documents"),
                             &dlg);
    label->setWordWrap(true);
    v->addWidget(label);
    auto* list = new QListWidget(&dlg);
    std::vector<QJsonObject> objs;
    for (const QString& p : infos) {
        QFile f(p);
        f.open(QIODevice::ReadOnly);
        const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
        objs.push_back(o);
        const QDateTime when = QDateTime::fromString(o.value("saved").toString(), Qt::ISODate);
        auto* item = new QListWidgetItem(QString("%1   (saved %2)").arg(o.value("name").toString(),
                                                                       QLocale().toString(when, QLocale::ShortFormat)),
                                         list);
        item->setCheckState(Qt::Checked);
        if (!o.value("path").toString().isEmpty())
            item->setToolTip("Original file: " + QDir::toNativeSeparators(o.value("path").toString()));
    }
    v->addWidget(list);
    auto* bb = new QDialogButtonBox(&dlg);
    QPushButton* openBtn = bb->addButton("Open Recovered", QDialogButtonBox::AcceptRole);
    QPushButton* discard = bb->addButton("Discard All", QDialogButtonBox::DestructiveRole);
    bb->addButton("Later", QDialogButtonBox::RejectRole);
    v->addWidget(bb);
    QObject::connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    QObject::connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    QObject::connect(discard, &QPushButton::clicked, &dlg, [&dlg] { dlg.done(2); });
    Q_UNUSED(openBtn);
    dlg.resize(460, 300);
    const int r = dlg.exec();
    if (r == QDialog::Rejected)
        return; // keep them for next time
    const QDir dir(folder());
    for (int i = 0; i < int(infos.size()); ++i) {
        const QJsonObject& o = objs[size_t(i)];
        const QString file = dir.absoluteFilePath(o.value("file").toString());
        if (r == QDialog::Accepted && list->item(i)->checkState() == Qt::Checked) {
            QString err;
            Document* doc = Psd::read(file, &err, nullptr);
            if (doc) {
                const QString orig = o.value("path").toString();
                doc->setFilePath(QString());
                doc->setUntitledName(QFileInfo(o.value("name").toString()).completeBaseName() + " (Recovered)");
                if (!orig.isEmpty())
                    doc->meta()["recoveredFrom"] = orig;
                doc->setModified(true);
                open(doc);
            } else {
                QMessageBox::warning(parent, "Recover Documents",
                                     "Could not open the recovered copy of " + o.value("name").toString() + ".\n\n" + err +
                                         "\n\nIt was kept in:\n" + QDir::toNativeSeparators(file));
                continue;
            }
        } else if (r == QDialog::Accepted) {
            continue; // unticked: keep for later
        }
        QFile::remove(file);
        QFile::remove(infos[i]);
    }
}
