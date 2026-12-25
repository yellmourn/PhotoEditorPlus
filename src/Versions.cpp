#include "Versions.h"

#include "CrashLog.h"
#include "Document.h"
#include "Preferences.h"
#include "PsdFormat.h"
#include "QuickThumb.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <QThreadPool>
#include <QUuid>

#include <algorithm>

namespace {

QMutex s_lock; // the index files: read and changed from the copying thread too

QString cleanPath(const QString& path) { return QDir::cleanPath(QFileInfo(path).absoluteFilePath()); }

QString storeOf(const QString& path)
{
#ifdef Q_OS_WIN
    const QString key = cleanPath(path).toLower(); // the same file however its name is typed
#else
    const QString key = cleanPath(path);
#endif
    return Versions::folder() + "/" + QString::fromLatin1(QCryptographicHash::hash(key.toUtf8(), QCryptographicHash::Sha1).toHex().left(20));
}

struct Index {
    QString path;
    std::vector<Versions::Version> versions; // oldest first
};

Index load(const QString& dir)
{
    Index ix;
    QFile f(dir + "/index.json");
    if (!f.open(QIODevice::ReadOnly))
        return ix;
    const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
    ix.path = o.value("path").toString();
    for (const auto& x : o.value("versions").toArray()) {
        const QJsonObject v = x.toObject();
        Versions::Version r;
        r.id = QFileInfo(v.value("id").toString()).fileName(); // only plain names: files get deleted by it
        if (r.id.isEmpty())
            continue;
        r.file = dir + "/" + r.id;
        r.when = QDateTime::fromMSecsSinceEpoch(qint64(v.value("when").toDouble()));
        r.bytes = qint64(v.value("bytes").toDouble());
        r.size = QSize(v.value("w").toInt(), v.value("h").toInt());
        r.layers = v.value("layers").toInt();
        r.note = v.value("note").toString();
        r.keep = v.value("keep").toBool();
        r.source = qint64(v.value("source").toDouble());
        r.found = v.value("found").toBool();
        if (QFile::exists(r.file))
            ix.versions.push_back(r);
    }
    return ix;
}

bool store(const QString& dir, const Index& ix)
{
    QJsonArray a;
    for (const Versions::Version& v : ix.versions) {
        QJsonObject o{{"id", v.id}, {"when", double(v.when.toMSecsSinceEpoch())}, {"bytes", double(v.bytes)}, {"w", v.size.width()},
                      {"h", v.size.height()}, {"layers", v.layers}, {"source", double(v.source)}};
        if (!v.note.isEmpty())
            o["note"] = v.note;
        if (v.keep)
            o["keep"] = true;
        if (v.found)
            o["found"] = true;
        a.append(o);
    }
    QSaveFile f(dir + "/index.json");
    return f.open(QIODevice::WriteOnly) && f.write(QJsonDocument(QJsonObject{{"path", ix.path}, {"versions", a}}).toJson()) > 0 && f.commit();
}

void dropFiles(const Versions::Version& v)
{
    QFile::remove(v.file);
    QFile::remove(v.file + ".preview.png");
}

QByteArray fingerprint(const QString& file)
{
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    QCryptographicHash h(QCryptographicHash::Md5);
    h.addData(&f);
    return h.result();
}

} // namespace

Versions::Versions() : QObject(nullptr), m_pool(new QThreadPool(this))
{
    m_pool->setMaxThreadCount(1); // one after the other: a file can be saved again while its last copy is being made
}

Versions* Versions::instance()
{
    static Versions* v = new Versions;
    return v;
}

QString Versions::folder()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/Versions";
}

bool Versions::beforeSave(const QString& path)
{
    const QFileInfo info(path);
    if (!Preferences::get().keepVersions || !info.exists() || info.size() == 0)
        return true;
    waitForCopies();
    const QString dir = storeOf(path);
    {
        QMutexLocker lock(&s_lock);
        const Index ix = load(dir);
        // Known already when the newest version is this very file.
        if (!ix.versions.empty()) {
            const Version& last = ix.versions.back();
            if (last.bytes == info.size()
                && (last.source == info.lastModified().toMSecsSinceEpoch() || fingerprint(last.file) == fingerprint(path)))
                return true;
        }
    }
    QImageReader reader(path);
    QImage preview = Psd::readThumbnail(path);
    QSize size = reader.size();
    if (preview.isNull() && reader.canRead()) {
        if (size.isValid() && size.width() > 1000)
            reader.setScaledSize(size.scaled(1000, 1000, Qt::KeepAspectRatio));
        preview = reader.read();
    }
    if (!size.isValid())
        size = preview.size();
    // This copy has to be finished before the save starts writing.
    return add(path, preview, size, 0, true);
}

void Versions::afterSave(const Document* doc, const QString& path)
{
    if (!Preferences::get().keepVersions || !QFileInfo::exists(path))
        return;
    const QImage& img = doc->image();
    QSize small = img.size();
    if (small.width() > 1000 || small.height() > 1000)
        small.scale(1000, 1000, Qt::KeepAspectRatio);
    const QImage preview = quickThumb(img, small.expandedTo(QSize(1, 1)));
    const int layers = doc->layerCount();
    const QSize size = doc->size();
    m_pool->start([this, path, preview, size, layers] { add(path, preview, size, layers, false); });
}

bool Versions::add(const QString& path, const QImage& preview, const QSize& size, int layers, bool found)
{
    const QFileInfo info(path);
    const QString dir = storeOf(path);
    QDir().mkpath(dir);
    Version v;
    v.when = found ? info.lastModified() : QDateTime::currentDateTime();
    v.id = v.when.toString("yyyyMMdd-hhmmss-") + QUuid::createUuid().toString(QUuid::Id128).left(6) + "." + info.suffix().toLower();
    v.file = dir + "/" + v.id;
    v.bytes = info.size();
    v.size = size;
    v.layers = layers;
    v.found = found;
    v.source = info.lastModified().toMSecsSinceEpoch();
    {
        QMutexLocker lock(&s_lock);
        const Index ix = load(dir);
        if (!ix.versions.empty() && ix.versions.back().bytes == v.bytes && fingerprint(ix.versions.back().file) == fingerprint(path))
            return true; // saved again without a change
    }
    if (!QFile::copy(path, v.file)) {
        CrashLog::note("Version history: the copy could not be written");
        QFile::remove(v.file);
        return false;
    }
    QFile::setPermissions(v.file, QFile::permissions(v.file) | QFile::ReadOwner | QFile::WriteOwner);
    if (!preview.isNull())
        preview.save(v.file + ".preview.png", "PNG", 60);
    {
        QMutexLocker lock(&s_lock);
        Index ix = load(dir);
        ix.path = cleanPath(path);
        ix.versions.push_back(v);
        store(dir, ix);
    }
    tidy(path);
    QMetaObject::invokeMethod(this, [this, path] { emit changed(path); }, Qt::QueuedConnection);
    return true;
}

QStringList Versions::thinned(const std::vector<Version>& v, const QDateTime& now, int most)
{
    QStringList out;
    QSet<QString> days;
    int kept = 0;
    for (size_t i = 0; i < v.size(); ++i) { // newest first: the last save of a day or week is the one that stays
        const Version& one = v[i];
        const qint64 age = one.when.secsTo(now);
        const bool pinned = one.keep || !one.note.isEmpty() || i == 0;
        bool drop = false;
        if (!pinned && age > 24 * 3600) {
            const QDate d = one.when.date();
            const QString slot = age > 60 * 24 * 3600 ? QString("w%1").arg(d.toJulianDay() / 7) : QString("d%1").arg(d.toJulianDay());
            drop = days.contains(slot) && !one.found;
            days << slot;
        }
        if (!pinned && !drop && kept >= most)
            drop = true;
        if (drop)
            out << one.id;
        else
            ++kept;
    }
    return out;
}

void Versions::tidy(const QString& path)
{
    std::vector<Version> newest = list(path);
    const QStringList drop = thinned(newest, QDateTime::currentDateTime(), 100);
    for (const QString& id : drop)
        remove(path, id);

    // Over the size limit: the oldest versions of any file go first, but every file keeps its newest one.
    const qint64 limit = qint64(std::max(1, Preferences::get().versionsMaxGB)) * 1024 * 1024 * 1024;
    qint64 total = totalBytes();
    if (total <= limit)
        return;
    struct Old {
        QString path;
        Version v;
    };
    std::vector<Old> old;
    for (const QString& f : files()) {
        const auto l = list(f);
        for (size_t i = 1; i < l.size(); ++i)
            if (!l[i].keep)
                old.push_back({f, l[i]});
    }
    std::sort(old.begin(), old.end(), [](const Old& a, const Old& b) { return a.v.when < b.v.when; });
    for (const Old& o : old) {
        if (total <= limit)
            break;
        remove(o.path, o.v.id);
        total -= o.v.bytes;
    }
}

void Versions::waitForCopies() { m_pool->waitForDone(); }

std::vector<Versions::Version> Versions::list(const QString& path) const
{
    QMutexLocker lock(&s_lock);
    std::vector<Version> v = load(storeOf(path)).versions;
    std::reverse(v.begin(), v.end());
    return v;
}

QStringList Versions::files() const
{
    std::vector<std::pair<QDateTime, QString>> found;
    QMutexLocker lock(&s_lock);
    for (const QString& d : QDir(folder()).entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        const Index ix = load(folder() + "/" + d);
        if (!ix.versions.empty() && !ix.path.isEmpty())
            found.push_back({ix.versions.back().when, ix.path});
    }
    std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    QStringList l;
    for (const auto& f : found)
        l << f.second;
    return l;
}

QImage Versions::preview(const Version& v) const { return QImage(v.file + ".preview.png"); }

void Versions::setNote(const QString& path, const QString& id, const QString& note)
{
    {
        QMutexLocker lock(&s_lock);
        Index ix = load(storeOf(path));
        for (Version& v : ix.versions)
            if (v.id == id)
                v.note = note;
        store(storeOf(path), ix);
    }
    emit changed(path);
}

void Versions::setKeep(const QString& path, const QString& id, bool keep)
{
    {
        QMutexLocker lock(&s_lock);
        Index ix = load(storeOf(path));
        for (Version& v : ix.versions)
            if (v.id == id)
                v.keep = keep;
        store(storeOf(path), ix);
    }
    emit changed(path);
}

void Versions::remove(const QString& path, const QString& id)
{
    QMutexLocker lock(&s_lock);
    const QString dir = storeOf(path);
    Index ix = load(dir);
    for (size_t i = 0; i < ix.versions.size(); ++i)
        if (ix.versions[i].id == id) {
            dropFiles(ix.versions[i]);
            ix.versions.erase(ix.versions.begin() + long(i));
            break;
        }
    store(dir, ix);
}

void Versions::removeAll(const QString& path)
{
    waitForCopies();
    QMutexLocker lock(&s_lock);
    const QString dir = storeOf(path);
    for (const Version& v : load(dir).versions)
        dropFiles(v);
    QFile::remove(dir + "/index.json");
    QDir().rmdir(dir);
}

void Versions::removeEverything()
{
    for (const QString& f : files())
        removeAll(f);
}

qint64 Versions::totalBytes() const
{
    qint64 n = 0;
    QDirIterator it(folder(), QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        n += it.fileInfo().size();
    }
    return n;
}
