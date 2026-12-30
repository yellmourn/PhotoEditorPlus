#include "AiPacks.h"

#include "AiCatalog.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>

using namespace AiCatalog;

namespace {

QString stagingDir()
{
    return userModelsDir() + "/.staging";
}

// Which of the wanted names (wildcards) a file is, -1 = none.
int matchesKeep(const QString& fileName, const QStringList& keep)
{
    for (int i = 0; i < keep.size(); ++i) {
        const QRegularExpression re(QRegularExpression::wildcardToRegularExpression(keep[i]), QRegularExpression::CaseInsensitiveOption);
        if (re.match(fileName).hasMatch())
            return i;
    }
    return -1;
}

// A file of the pack that needs no download: in place already, or part of an engine that came with the program.
// (An engine's archives are looked at one by one: the first one alone doesn't make it complete.)
bool inPlace(const Pack& p, const PackFile& f)
{
    if (!f.keep.isEmpty())
        return packInstalled(p.id) || archiveUnpacked(packTargetDir(p), f);
    const QFileInfo fi(packTargetDir(p) + "/" + f.name);
    return fi.exists() && (f.size <= 0 || fi.size() == f.size);
}

// Unpacks the wanted files of a zip / nupkg into `dest` (flat). Windows 10 1803+ ships tar.exe, which reads zip.
bool unpack(const QString& archive, const QStringList& keep, const QString& dest, QString* why)
{
    const QString tmp = archive + ".x";
    QDir(tmp).removeRecursively();
    QDir().mkpath(tmp);
    QProcess tar;
#ifdef Q_OS_WIN
    const QString exe = QDir::fromNativeSeparators(qEnvironmentVariable("SystemRoot", "C:/Windows")) + "/System32/tar.exe";
#else
    const QString exe = "tar";
#endif
    QStringList args{"-xf", archive, "-C", tmp};
    tar.start(exe, args);
    if (!tar.waitForFinished(30 * 60 * 1000) || tar.exitStatus() != QProcess::NormalExit || tar.exitCode() != 0) {
        // GNU tar can't read zip files: try unzip there.
        bool ok = false;
#ifndef Q_OS_WIN
        QProcess unzip;
        unzip.start("unzip", {"-q", "-o", archive, "-d", tmp});
        ok = unzip.waitForFinished(30 * 60 * 1000) && unzip.exitCode() == 0;
#endif
        if (!ok) {
            *why = "Couldn't unpack " + QFileInfo(archive).fileName() + ".";
            QDir(tmp).removeRecursively();
            return false;
        }
    }
    QDir().mkpath(dest);
    QStringList missing = keep;
    QDirIterator it(tmp, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString f = it.next();
        const QString name = QFileInfo(f).fileName();
        const int which = matchesKeep(name, keep);
        if (which < 0)
            continue;
        const QString to = dest + "/" + name, part = to + ".part"; // (a copy that is cut short must not look like the file)
        QFile::remove(to);
        QFile::remove(part);
        if (!QFile::rename(f, to) && !(QFile::copy(f, part) && QFile::rename(part, to))) {
            QFile::remove(part);
            *why = "Couldn't write " + name + ".";
            QDir(tmp).removeRecursively();
            return false;
        }
        missing.removeAll(keep[which]);
    }
    QDir(tmp).removeRecursively();
    if (!missing.isEmpty()) {
        *why = QFileInfo(archive).fileName() + " didn't have the expected files (" + missing.join(", ") + ").";
        return false;
    }
    return true;
}

} // namespace

AiPackInstaller::AiPackInstaller(QObject* parent) : QObject(parent) {}

AiPackInstaller::~AiPackInstaller()
{
    m_cancelled = true;
    if (m_reply) {
        m_reply->disconnect(this);
        m_reply->abort();
        m_reply->deleteLater();
    }
}

bool AiPackInstaller::fileReady(const Pack& p, const PackFile& f)
{
    // Archives aren't kept, so there is no checksum to compare: the unpacked files tell.
    return inPlace(p, f) && (!f.keep.isEmpty() || checkFile(packTargetDir(p) + "/" + f.name, f).isEmpty());
}

qint64 AiPackInstaller::bytesToDownload(const QStringList& ids) const
{
    qint64 n = 0;
    for (const QString& id : ids)
        if (const Pack* p = findPack(id)) {
            for (const PackFile& f : p->files)
                if (!inPlace(*p, f))
                    n += f.size;
        }
    return n;
}

void AiPackInstaller::install(const QStringList& ids)
{
    if (m_busy)
        return;
    m_queue = ids;
    m_cancelled = false;
    m_busy = true;
    m_total = bytesToDownload(ids);
    m_doneBefore = 0;
    if (!m_net)
        m_net = std::make_unique<QNetworkAccessManager>();
    m_pack.clear();
    next();
}

void AiPackInstaller::cancel()
{
    if (!m_busy)
        return;
    m_cancelled = true;
    if (m_reply)
        m_reply->abort();
}

void AiPackInstaller::fail(const QString& error)
{
    if (m_reply) {
        m_reply->disconnect(this);
        m_reply->deleteLater();
        m_reply = nullptr;
    }
    if (m_out) {
        m_out->close();
        m_out->remove();
        m_out.reset();
    }
    m_busy = false;
    m_queue.clear();
    emit finished(false, m_cancelled ? QString("Cancelled.") : error);
}

void AiPackInstaller::next()
{
    // Next file of the current pack, or the next pack.
    while (true) {
        if (m_cancelled) {
            fail("Cancelled.");
            return;
        }
        const Pack* p = m_pack.isEmpty() ? nullptr : findPack(m_pack);
        if (p) {
            while (++m_fileIndex < p->files.size()) {
                if (fileReady(*p, p->files[m_fileIndex]))
                    continue; // already here
                startFile();
                return;
            }
            for (const QString& old : p->outdated)
                QFile::remove(packTargetDir(*p) + "/" + old);
            const QString done = m_pack;
            m_pack.clear();
            reload();
            emit packDone(done);
            continue;
        }
        if (m_queue.isEmpty()) {
            m_busy = false;
            QDir(stagingDir()).removeRecursively();
            reload();
            emit finished(true, QString());
            return;
        }
        m_pack = m_queue.takeFirst();
        m_fileIndex = -1;
        const Pack* np = findPack(m_pack);
        if (!np) {
            fail("The AI pack \"" + m_pack + "\" isn't in the catalog.");
            return;
        }
        if (!termsAgreed(*np)) {
            fail(QString("%1 has a license of its own that has to be agreed to first.").arg(np->name));
            return;
        }
        if (!np->forThisOs())
            m_pack.clear(); // e.g. the CUDA engine on Linux: nothing to do
    }
}

void AiPackInstaller::startFile()
{
    const Pack* p = findPack(m_pack);
    const PackFile& f = p->files[m_fileIndex];
    QDir().mkpath(stagingDir());
    m_out = std::make_unique<QFile>(stagingDir() + "/" + m_pack + "-" + QString(f.name).replace('/', '_') + ".part");
    if (!m_out->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        fail("Couldn't write to " + QDir::toNativeSeparators(stagingDir()) + ". Is the disk full?");
        return;
    }
    m_hash = std::make_unique<QCryptographicHash>(QCryptographicHash::Sha256);
    m_fileDone = 0;
    QNetworkRequest req{QUrl(f.url)};
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setHeader(QNetworkRequest::UserAgentHeader, "PhotoEditorPlus-AI-Setup");
    req.setTransferTimeout(60 * 1000); // no data for a minute = give up
    m_reply = m_net->get(req);
    connect(m_reply, &QNetworkReply::readyRead, this, [this] {
        const QByteArray b = m_reply->readAll();
        m_hash->addData(b);
        if (m_out->write(b) != b.size()) {
            fail("Couldn't write the download. Is the disk full?");
            return;
        }
        m_fileDone += b.size();
        const Pack* pk = findPack(m_pack);
        emit progress(m_pack, pk ? pk->files[m_fileIndex].name : QString(), m_doneBefore + m_fileDone, m_total);
    });
    connect(m_reply, &QNetworkReply::finished, this, &AiPackInstaller::fileFinished);
}

void AiPackInstaller::fileFinished()
{
    QNetworkReply* r = m_reply;
    m_reply = nullptr;
    r->deleteLater();
    r->disconnect(this);
    const Pack* p = findPack(m_pack);
    const PackFile f = p->files[m_fileIndex];
    if (r->error() != QNetworkReply::NoError) {
        m_reply = nullptr;
        fail(m_cancelled ? QString("Cancelled.")
                         : QString("Downloading %1 failed: %2").arg(f.name, r->errorString()));
        return;
    }
    const QByteArray rest = r->readAll();
    m_hash->addData(rest);
    m_out->write(rest);
    m_fileDone += rest.size();
    m_out->close();
    const QString staged = m_out->fileName();
    m_out.reset();
    const QString sha = QString::fromLatin1(m_hash->result().toHex());
    if ((f.size > 0 && m_fileDone != f.size) || (!f.sha256.isEmpty() && sha != f.sha256)) {
        QFile::remove(staged);
        fail(QString("%1 didn't arrive intact (its checksum doesn't match), so it wasn't installed. Please try again.").arg(f.name));
        return;
    }
    QString why;
    if (!placeFile(staged, &why)) {
        QFile::remove(staged);
        fail(why);
        return;
    }
    m_doneBefore += m_fileDone;
    m_fileDone = 0;
    next();
}

bool AiPackInstaller::placeFile(const QString& staged, QString* why)
{
    const Pack* p = findPack(m_pack);
    const PackFile& f = p->files[m_fileIndex];
    const QString dir = packTargetDir(*p);
    if (!f.keep.isEmpty()) {
        const bool ok = unpack(staged, f.keep, dir, why);
        QFile::remove(staged);
        return ok;
    }
    const QString dest = dir + "/" + f.name;
    QDir().mkpath(QFileInfo(dest).path());
    QFile::remove(dest);
    if (!QFile::rename(staged, dest)) {
        *why = "Couldn't move " + f.name + " into " + QDir::toNativeSeparators(dir) + ".";
        return false;
    }
    return true;
}

// Remembered with the name of the text: another text is asked about again.
bool AiPackInstaller::termsAgreed(const Pack& p)
{
    return p.terms.isEmpty() || QSettings().value("ai/terms/" + p.id).toString() == p.terms;
}

void AiPackInstaller::agreeToTerms(const Pack& p)
{
    if (!p.terms.isEmpty())
        QSettings().setValue("ai/terms/" + p.id, p.terms);
}

QStringList AiPackInstaller::importFolder(const QString& folder, QString* why, QStringList* askFirst)
{
    QStringList complete, problems;
    for (const Pack& p : packs()) {
        if (!p.forThisOs())
            continue;
        bool any = false;
        for (const PackFile& f : p.files) {
            if (fileReady(p, f))
                continue;
            QString src;
            const QString flat = QFileInfo(f.name).fileName();
            for (const QString& c : {folder + "/" + f.name, folder + "/" + p.id + "/" + f.name, folder + "/packs/" + p.id + "/" + f.name,
                                     folder + "/" + flat})
                if (QFileInfo::exists(c)) {
                    src = c;
                    break;
                }
            if (src.isEmpty())
                continue;
            if (!termsAgreed(p)) {
                if (askFirst)
                    *askFirst << p.id;
                else
                    problems << QString("%1: its license has to be agreed to first").arg(p.name);
                break;
            }
            any = true;
            const QString bad = checkFile(src, f);
            if (!bad.isEmpty()) {
                problems << QString("%1: %2").arg(QDir::toNativeSeparators(src), bad);
                continue;
            }
            const QString dir = packTargetDir(p);
            if (!f.keep.isEmpty()) {
                QString w;
                QDir().mkpath(stagingDir());
                const QString tmp = stagingDir() + "/" + flat;
                QFile::remove(tmp);
                if (!QFile::copy(src, tmp) || !unpack(tmp, f.keep, dir, &w))
                    problems << (w.isEmpty() ? "Couldn't copy " + flat : w);
                QFile::remove(tmp);
                continue;
            }
            const QString dest = dir + "/" + f.name;
            QDir().mkpath(QFileInfo(dest).path());
            QFile::remove(dest + ".part");
            if (!QFile::copy(src, dest + ".part") || (QFile::remove(dest), !QFile::rename(dest + ".part", dest)))
                problems << "Couldn't copy " + QDir::toNativeSeparators(src);
        }
        if (any && packInstalled(p.id)) {
            for (const QString& old : p.outdated)
                QFile::remove(packTargetDir(p) + "/" + old);
            complete << p.id;
        }
    }
    reload();
    if (why)
        *why = problems.join("\n");
    return complete;
}

bool AiPackInstaller::removePack(const QString& id, QString* why)
{
    const Pack* p = findPack(id);
    if (!p)
        return false;
    const QString dir = packTargetDir(*p);
    if (QFileInfo(dir).isDir() && !QDir(dir).removeRecursively()) {
        if (why)
            *why = "Some files are in use. Close any AI job and try again.";
        return false;
    }
    reload();
    return true;
}
