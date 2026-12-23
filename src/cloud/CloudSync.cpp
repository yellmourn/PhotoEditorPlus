#include "cloud/CloudSync.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTimer>
#include <QUuid>

namespace {
constexpr int kRetryMs = 60000;
const char* kSnapshot = ".upload"; // the version on its way, so saving again meanwhile is safe
} // namespace

CloudSync* CloudSync::instance()
{
    static QPointer<CloudSync> s;
    if (!s)
        s = new CloudSync(qApp);
    return s;
}

CloudSync::CloudSync(QObject* parent) : QObject(parent), m_retry(new QTimer(this))
{
    m_retry->setInterval(kRetryMs);
    connect(m_retry, &QTimer::timeout, this, &CloudSync::sendPending);
    for (CloudService* s : CloudService::all())
        connect(s, &CloudService::accountChanged, this, [this, s] {
            if (s->signedIn())
                sendPending();
        });
    reload(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/CloudFiles");
}

void CloudSync::reload(const QString& dir)
{
    m_dir = QDir::cleanPath(QFileInfo(dir).absoluteFilePath());
    m_asking.clear();
    load();
    pending().isEmpty() ? m_retry->stop() : m_retry->start();
}

QString CloudSync::key(const QString& path) { return QDir::cleanPath(QFileInfo(path).absoluteFilePath()); }

void CloudSync::load()
{
    m_links.clear();
    QFile f(m_dir + "/links.json");
    if (!f.open(QIODevice::ReadOnly))
        return;
    const QJsonObject all = QJsonDocument::fromJson(f.readAll()).object();
    for (auto it = all.begin(); it != all.end(); ++it) {
        const QJsonObject o = it.value().toObject();
        Link l;
        l.service = o.value("service").toString();
        l.accountId = o.value("account").toString();
        l.itemId = o.value("item").toString();
        l.rev = o.value("rev").toString();
        l.parentId = o.value("parent").toString();
        l.name = o.value("name").toString();
        l.pending = o.value("pending").toBool();
        l.lastUsed = o.value("used").toInteger();
        for (const QJsonValue& v : o.value("trail").toArray())
            l.trail.push_back({v.toArray().at(0).toString(), v.toArray().at(1).toString()});
        const QString path = m_dir + "/" + it.key();
        if (CloudService::byId(l.service) && QFileInfo::exists(path))
            m_links.insert(path, l);
    }
}

void CloudSync::store()
{
    QJsonObject all;
    for (auto it = m_links.cbegin(); it != m_links.cend(); ++it) {
        const Link& l = it.value();
        QJsonArray trail;
        for (const auto& p : l.trail)
            trail.append(QJsonArray{p.id, p.title});
        all[it.key().mid(m_dir.size() + 1)] = QJsonObject{{"service", l.service}, {"account", l.accountId}, {"item", l.itemId},
            {"rev", l.rev}, {"parent", l.parentId}, {"name", l.name}, {"pending", l.pending}, {"used", l.lastUsed}, {"trail", trail}};
    }
    QDir().mkpath(m_dir);
    QSaveFile f(m_dir + "/links.json");
    if (f.open(QIODevice::WriteOnly)) {
        f.write(QJsonDocument(all).toJson(QJsonDocument::Compact));
        f.commit();
    }
}

QString CloudSync::label(const QString& path) const
{
    const Link l = link(path);
    CloudService* s = CloudService::byId(l.service);
    if (!s)
        return {};
    QStringList parts{s->title()};
    for (const auto& p : l.trail)
        if (p.title != s->title())
            parts << p.title;
    return (parts << l.name).join(" / ");
}

QString CloudSync::safeName(const QString& name)
{
    QString n;
    for (const QChar c : name)
        n += (c.unicode() < 32 || QString("\\/:*?\"<>|").contains(c)) ? QChar('_') : c;
    while (n.endsWith('.') || n.endsWith(' '))
        n.chop(1);
    static const QStringList reserved{"CON", "PRN", "AUX", "NUL", "COM1", "COM2", "COM3", "COM4", "COM5", "COM6", "COM7", "COM8", "COM9",
                                      "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9"};
    if (n.isEmpty() || reserved.contains(n.section('.', 0, 0).trimmed().toUpper()))
        n.prepend('_');
    if (n.size() > 120) { // keep whole paths within what Windows allows
        const QString ext = QFileInfo(n).suffix().left(10);
        n = n.left(110) + (ext.isEmpty() ? QString() : "." + ext);
    }
    return n;
}

QString CloudSync::newPath(const QString& name) const
{
    const QString d = m_dir + "/" + QUuid::createUuid().toString(QUuid::Id128).left(16);
    QDir().mkpath(d);
    return d + "/" + safeName(name);
}

// ------------------------------------------------------------------ opening

void CloudSync::open(CloudService* s, const CloudItem& item, const Trail& trail, CloudJobPtr job, CloudService::Progress progress,
                     std::function<void(const QString&, const QString&)> cb)
{
    QString path;
    for (auto it = m_links.begin(); it != m_links.end(); ++it)
        if (it->service == s->id() && it->accountId == s->accountId() && it->itemId == item.id && (path.isEmpty() || it->rev == item.rev))
            path = it.key();
    if (!path.isEmpty() && QFileInfo::exists(path)
        && (m_links[path].pending || (m_inUse && m_inUse(path)) || m_active.contains(path) || (!item.rev.isEmpty() && m_links[path].rev == item.rev))) {
        m_links[path].lastUsed = QDateTime::currentSecsSinceEpoch();
        store();
        cb(path, {});
        return;
    }
    if (path.isEmpty()) {
        const QByteArray h = QCryptographicHash::hash((s->id() + "\n" + s->accountId() + "\n" + item.id).toUtf8(), QCryptographicHash::Sha1);
        const QString d = m_dir + "/" + QString::fromLatin1(h.toHex().left(16));
        QDir().mkpath(d);
        path = d + "/" + safeName(item.name);
    }
    Link l;
    l.service = s->id();
    l.accountId = s->accountId();
    l.itemId = item.id;
    l.rev = item.rev;
    l.parentId = item.parentId;
    l.name = item.name;
    l.trail = trail;
    l.lastUsed = QDateTime::currentSecsSinceEpoch();
    s->download(item, path, job, progress, [this, path, l, cb](const QString& error) {
        if (error.isEmpty()) {
            m_links.insert(path, l);
            store();
        }
        cb(error.isEmpty() ? path : QString(), error);
    });
}

void CloudSync::refresh(const QString& path, CloudJobPtr job, std::function<void(const QString&)> cb)
{
    const QString k = key(path);
    const Link l = m_links.value(k);
    CloudService* s = CloudService::byId(l.service);
    if (!s || l.pending || m_active.contains(k) || (m_inUse && m_inUse(k))) {
        cb({});
        return;
    }
    if (!s->signedIn() || s->accountId() != l.accountId) {
        cb("This is the copy on this PC: you're not signed in to that " + s->title() + " account.");
        return;
    }
    s->item(l.itemId, [this, s, k, l, job, cb](CloudService::Lookup found, const CloudItem& item, const QString& error) {
        if (found == CloudService::Lookup::Failed) {
            cb("This is the copy on this PC. " + error);
            return;
        }
        if (found == CloudService::Lookup::Missing) {
            cb("This is the copy on this PC: the file is no longer on " + s->title() + ".");
            return;
        }
        if (item.rev == l.rev || (job && job->cancelled) || !m_links.contains(k) || m_links[k].pending) {
            cb({});
            return;
        }
        s->download(item, k, job, nullptr, [this, s, k, item, cb](const QString& why) {
            if (why.isEmpty() && m_links.contains(k)) {
                m_links[k].rev = item.rev;
                store();
            }
            cb(why.isEmpty() ? "Got the newest version from " + s->title() + "." : "This is the copy on this PC. " + why);
        });
    });
}

// ------------------------------------------------------------------ sending

void CloudSync::added(const QString& path, CloudService* s, const CloudService::Target& t, const Trail& trail)
{
    const QString k = key(path);
    // Replacing a file that already has a working copy: that one no longer stands for it.
    if (!t.itemId.isEmpty())
        for (auto it = m_links.begin(); it != m_links.end();)
            it = it->service == s->id() && it->itemId == t.itemId && it.key() != k && !m_active.contains(it.key())
                    && !(m_inUse && m_inUse(it.key())) ? m_links.erase(it)
                                                                                                                  : std::next(it);
    Link l;
    l.service = s->id();
    l.accountId = s->accountId();
    l.itemId = t.itemId;
    l.rev = t.rev;
    l.parentId = t.parentId;
    l.name = t.name;
    l.trail = trail;
    m_links.insert(k, l);
    saved(k);
}

void CloudSync::saved(const QString& path)
{
    const QString k = key(path);
    if (!m_links.contains(k))
        return;
    m_links[k].pending = true;
    m_links[k].lastUsed = QDateTime::currentSecsSinceEpoch();
    store();
    m_asking.removeAll(k); // ask again: this is a new version
    m_retry->start();
    if (m_active.contains(k)) {
        if (!m_again.contains(k))
            m_again << k;
        return;
    }
    run(k);
}

void CloudSync::run(const QString& k)
{
    const Link l = m_links.value(k);
    CloudService* s = CloudService::byId(l.service);
    if (!s || m_active.contains(k))
        return;
    if (!s->signedIn() || s->accountId() != l.accountId) {
        emit failed(k, "You're not signed in to that " + s->title() + " account.");
        return;
    }
    QFile::remove(k + kSnapshot);
    if (!QFile::copy(k, k + kSnapshot)) {
        emit failed(k, "There isn't enough room on this PC to prepare the upload.");
        return;
    }
    m_active.insert(k, std::make_shared<CloudJob>());
    emit progress(k, 0);
    if (l.itemId.isEmpty() || l.rev.isEmpty()) { // a new file, or one that may be replaced whatever it is
        transfer(k);
        return;
    }
    s->item(l.itemId, [this, k, l](CloudService::Lookup found, const CloudItem& item, const QString& error) {
        if (found == CloudService::Lookup::Failed) {
            done(k);
            emit failed(k, error);
        } else if (found == CloudService::Lookup::Missing || item.rev != l.rev) {
            m_asking << k;
            m_seen[k] = item.rev;
            done(k);
            emit conflict(k, found == CloudService::Lookup::Missing);
        } else {
            transfer(k);
        }
    });
}

void CloudSync::transfer(const QString& k)
{
    const Link l = m_links.value(k);
    CloudService* s = CloudService::byId(l.service);
    const CloudService::Target t{l.itemId, l.rev, l.parentId, l.name};
    s->upload(k + kSnapshot, t, m_active.value(k),
              [this, k](qint64 sent, qint64 total) { emit progress(k, total > 0 ? int(sent * 100 / total) : 0); },
              [this, k](CloudService::Upload r, const CloudItem& item, const QString& error) {
                  const bool more = m_again.contains(k);
                  if (r == CloudService::Upload::Conflict && m_links.value(k).itemId.isEmpty()) {
                      done(k); // someone just made a file with this name: ours gets another one
                      resolve(k, Choice::KeepBoth);
                      return;
                  }
                  if (r == CloudService::Upload::Done && m_links.contains(k)) {
                      Link& now = m_links[k];
                      now.itemId = item.id;
                      now.rev = item.rev;
                      now.pending = more;
                      store();
                  } else if (r == CloudService::Upload::Conflict) {
                      m_asking << k;
                      m_seen.remove(k);
                  }
                  done(k);
                  if (r == CloudService::Upload::Done)
                      emit sent(k);
                  else if (r == CloudService::Upload::Conflict)
                      emit conflict(k, false);
                  else
                      emit failed(k, error);
              });
}

void CloudSync::done(const QString& k)
{
    m_active.remove(k);
    QFile::remove(k + kSnapshot);
    if (m_again.removeAll(k) > 0 && !m_asking.contains(k))
        QTimer::singleShot(0, this, [this, k] { run(k); });
    else if (m_active.isEmpty())
        QTimer::singleShot(0, this, [this] {
            if (m_active.isEmpty())
                emit idle();
        });
    if (pending().isEmpty())
        m_retry->stop();
}

void CloudSync::resolve(const QString& path, Choice c)
{
    const QString k = key(path);
    if (!m_links.contains(k) || c == Choice::Later)
        return; // asked again at the next save or start
    m_asking.removeAll(k);
    Link& l = m_links[k];
    CloudService* s = CloudService::byId(l.service);
    if (c == Choice::KeepBoth) {
        const QFileInfo fi(l.name);
        l.name = fi.completeBaseName() + " (from this PC " + QDateTime::currentDateTime().toString("yyyy-MM-dd HH.mm.ss") + ")"
            + (fi.suffix().isEmpty() ? QString() : "." + fi.suffix());
        l.itemId.clear();
    }
    // "Overwrite" covers the version that was found, not one that may come after it.
    const bool gone = m_seen.contains(k) && m_seen.value(k).isEmpty();
    if (gone)
        l.itemId.clear();
    l.rev = m_seen.take(k);
    if (l.itemId.isEmpty() && l.parentId.isEmpty() && s)
        l.parentId = s->places().first().id;
    store();
    run(k);
}

QStringList CloudSync::pending() const
{
    QStringList p;
    for (auto it = m_links.cbegin(); it != m_links.cend(); ++it)
        if (it->pending)
            p << it.key();
    return p;
}

void CloudSync::sendPending()
{
    for (const QString& k : pending()) {
        const Link l = m_links.value(k);
        CloudService* s = CloudService::byId(l.service);
        if (s && s->signedIn() && s->accountId() == l.accountId && !m_asking.contains(k) && !m_active.contains(k))
            run(k);
    }
}

void CloudSync::cleanUp(int days)
{
    const qint64 before = QDateTime::currentSecsSinceEpoch() - qint64(days) * 86400;
    for (auto it = m_links.begin(); it != m_links.end();) {
        if (it->pending || m_active.contains(it.key()) || it->lastUsed >= before) {
            ++it;
            continue;
        }
        QFile::remove(it.key());
        QDir().rmdir(QFileInfo(it.key()).absolutePath()); // only when nothing else is in it
        it = m_links.erase(it);
    }
    store();
}
