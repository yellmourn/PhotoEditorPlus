#include "Updates.h"

#include "Preferences.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>
#include <QStorageInfo>

Updates& Updates::get()
{
    static Updates* u = new Updates;
    return *u;
}

Updates::Updates() : QObject(qApp), m_net(new QNetworkAccessManager(this))
{
    m_source = QUrl("https://api.github.com/repos/yellmourn/PhotoEditorPlus/releases/latest");
    m_version = QCoreApplication::applicationVersion().isEmpty() ? QString(APP_VERSION) : QCoreApplication::applicationVersion();
    m_folder = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/Updates";
    // The installer of the version that runs now has done its job.
    const QRegularExpression name("PhotoEditorPlus-Setup-([0-9.]+)\\.exe");
    for (const QString& f : QDir(m_folder).entryList({"PhotoEditorPlus-Setup-*"}, QDir::Files))
        if (const auto m = name.match(f); f.endsWith(".part") || (m.hasMatch() && compare(m.captured(1), m_version) <= 0))
            QFile::remove(m_folder + "/" + f);
}

int Updates::compare(const QString& a, const QString& b)
{
    const QStringList x = a.split('.'), y = b.split('.');
    for (int i = 0; i < std::max(x.size(), y.size()); ++i) {
        const int d = x.value(i).toInt() - y.value(i).toInt();
        if (d)
            return d < 0 ? -1 : 1;
    }
    return 0;
}

Updates::Release Updates::parse(const QByteArray& json)
{
    const QJsonObject o = QJsonDocument::fromJson(json).object();
    Release r;
    static const QRegularExpression version("^v?([0-9]+(\\.[0-9]+)+)$");
    const auto m = version.match(o["tag_name"].toString());
    if (!m.hasMatch() || o["draft"].toBool() || o["prerelease"].toBool())
        return r;
    r.version = m.captured(1);
    r.page = QUrl(o["html_url"].toString());
    // Between the marks: what's new in plain words. The rest is for people who read the release page.
    const QString body = o["body"].toString();
    const int from = int(body.indexOf("<!-- new -->")), to = int(body.indexOf("<!-- /new -->"));
    if (from >= 0 && to > from)
        r.notes = body.mid(from + 12, to - from - 12).trimmed();
    const QString wanted = "PhotoEditorPlus-Setup-" + r.version + ".exe";
    for (const QJsonValue& v : o["assets"].toArray()) {
        const QJsonObject a = v.toObject();
        if (a["name"].toString() != wanted)
            continue;
        r.fileName = wanted;
        r.file = QUrl(a["browser_download_url"].toString());
        r.size = qint64(a["size"].toDouble());
        const QString digest = a["digest"].toString();
        if (digest.startsWith("sha256:"))
            r.sha256 = digest.mid(7).toLower().toLatin1();
    }
    return r;
}

bool Updates::installed()
{
    return QFile::exists(QCoreApplication::applicationDirPath() + "/install-files.txt");
}

void Updates::setSource(const QUrl& url, const QString& version, const QString& folder)
{
    m_source = url;
    m_version = version;
    m_folder = folder;
    m_test = true;
    m_release = {};
    set(Idle);
}

void Updates::set(State s, const QString& problem)
{
    m_state = s;
    m_problem = problem;
    emit changed();
}

void Updates::checkDaily()
{
    QSettings st;
    const QDateTime last = st.value("updates/asked").toDateTime();
    if (!Preferences::get().checkUpdates || (last.isValid() && last <= QDateTime::currentDateTimeUtc() && last.secsTo(QDateTime::currentDateTimeUtc()) < 20 * 3600))
        return;
    check();
    m_quiet = true;
}

void Updates::check()
{
    m_quiet = false;
    if (m_state == Checking || m_state == Downloading)
        return;
    QNetworkRequest q(m_source);
    q.setRawHeader("Accept", "application/vnd.github+json");
    q.setHeader(QNetworkRequest::UserAgentHeader, "PhotoEditorPlus");
    q.setTransferTimeout(20000);
    m_reply = m_net->get(q);
    set(Checking);
    connect(m_reply, &QNetworkReply::finished, this, [this, r = m_reply] {
        r->deleteLater();
        if (m_reply == r)
            m_reply = nullptr;
        if (m_state != Checking)
            return;
        if (r->error() != QNetworkReply::NoError) {
            set(Failed, "The release page could not be reached. Check the internet connection and try again later.");
            return;
        }
        QSettings().setValue("updates/asked", QDateTime::currentDateTimeUtc());
        const Release found = parse(r->readAll());
        if (!found.isValid()) {
            set(Failed, "The release page gave an answer this version doesn't understand.");
            return;
        }
        m_release = found;
        if (compare(found.version, m_version) <= 0 || (m_quiet && QSettings().value("updates/skip").toString() == found.version)) {
            set(Current);
            return;
        }
        // Downloaded before, but not installed yet?
        m_path = m_folder + "/" + found.fileName;
        QFile f(m_path);
        if (!found.sha256.isEmpty() && f.size() == found.size && f.open(QIODevice::ReadOnly)) {
            QCryptographicHash h(QCryptographicHash::Sha256);
            h.addData(&f);
            if (h.result().toHex() == found.sha256) {
                set(Ready);
                return;
            }
        }
        set(Available);
    });
}

void Updates::skip()
{
    QSettings().setValue("updates/skip", m_release.version);
    set(Idle);
}

void Updates::cancel()
{
    if (m_state != Downloading)
        return;
    set(Available);
    if (m_reply)
        m_reply->abort();
}

void Updates::download()
{
    if (m_state == Downloading)
        return;
    // Only our own release page, and only when it says what the file has to look like.
    const bool ours = m_release.file.scheme() == "https" && m_release.file.host() == "github.com" && m_release.file.path().startsWith("/yellmourn/PhotoEditorPlus/releases/");
    if (m_release.file.isEmpty() || m_release.sha256.size() != 64 || (!ours && !m_test)) {
        set(Failed, "This version can't be downloaded from here. Open the release page to get it.");
        return;
    }
    QDir().mkpath(m_folder);
    if (QStorageInfo(m_folder).bytesAvailable() < m_release.size + (200ll << 20)) {
        set(Failed, "There isn't enough room on the disk for the download.");
        return;
    }
    m_path = m_folder + "/" + m_release.fileName;
    m_file = new QFile(m_path + ".part", this);
    if (!m_file->open(QIODevice::WriteOnly)) {
        delete m_file;
        m_file = nullptr;
        set(Failed, "The download could not be saved.");
        return;
    }
    QNetworkRequest q(m_release.file);
    q.setHeader(QNetworkRequest::UserAgentHeader, "PhotoEditorPlus");
    q.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    q.setTransferTimeout(60000);
    m_progress = 0;
    m_reply = m_net->get(q);
    set(Downloading);
    connect(m_reply, &QNetworkReply::readyRead, this, [this, r = m_reply] {
        if (m_file && r == m_reply)
            m_file->write(r->readAll());
    });
    connect(m_reply, &QNetworkReply::downloadProgress, this, [this](qint64 now, qint64 all) {
        if (all <= 0)
            all = m_release.size;
        const double p = all > 0 ? double(now) / double(all) : 0;
        if (m_state == Downloading && (p - m_progress > 0.004 || p >= 1)) {
            m_progress = p;
            emit changed();
        }
    });
    connect(m_reply, &QNetworkReply::finished, this, &Updates::finishDownload);
}

void Updates::finishDownload()
{
    QNetworkReply* r = m_reply;
    m_reply = nullptr;
    if (!r)
        return;
    r->deleteLater();
    const bool ok = r->error() == QNetworkReply::NoError;
    if (m_file) {
        if (ok)
            m_file->write(r->readAll());
        m_file->close();
        delete m_file;
        m_file = nullptr;
    }
    if (m_state != Downloading) { // stopped
        QFile::remove(m_path + ".part");
        return;
    }
    if (!ok) {
        QFile::remove(m_path + ".part");
        set(Failed, "The download stopped before it was complete. Try again.");
        return;
    }
    QFile f(m_path + ".part");
    QCryptographicHash h(QCryptographicHash::Sha256);
    if (!f.open(QIODevice::ReadOnly) || !h.addData(&f) || h.result().toHex() != m_release.sha256) {
        f.close();
        f.remove();
        set(Failed, "The download was damaged on the way and was thrown away. Try again.");
        return;
    }
    f.close();
    QFile::remove(m_path);
    if (!QFile::rename(m_path + ".part", m_path)) {
        set(Failed, "The download could not be saved.");
        return;
    }
    set(Ready);
}

bool Updates::startInstaller()
{
    return m_state == Ready && QFile::exists(m_path) && QProcess::startDetached(m_path, {"/PEPUPDATE"});
}
