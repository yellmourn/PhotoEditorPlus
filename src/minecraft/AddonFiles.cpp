#include "AddonFiles.h"

#include "../../third_party/assimp/contrib/zlib/zlib.h"

#include <QBuffer>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QSet>
#include <QStringDecoder>
#include <QtEndian>

#include <algorithm>
#include <vector>

namespace {

constexpr qint64 kMostBytes = 512ll << 20; // of one file inside
constexpr int kMostFiles = 200000;
constexpr int kDeepest = 3; // packs in packs

quint16 u16(const char* p) { return qFromLittleEndian<quint16>(p); }
quint32 u32(const char* p) { return qFromLittleEndian<quint32>(p); }
void put16(QByteArray& b, quint32 v)
{
    b.append(char(v & 255));
    b.append(char(v >> 8 & 255));
}
void put32(QByteArray& b, quint32 v)
{
    put16(b, v & 0xffff);
    put16(b, v >> 16);
}

bool isPackFile(const QString& name)
{
    for (const char* e : {".mcpack", ".mcaddon", ".mctemplate", ".mcworld", ".zip"})
        if (name.endsWith(QLatin1String(e), Qt::CaseInsensitive))
            return true;
    return false;
}

QByteArray inflated(const QByteArray& packed, qint64 size)
{
    if (size < 0 || size > kMostBytes || packed.size() > kMostBytes)
        return {};
    QByteArray out(size, Qt::Uninitialized);
    z_stream s = {};
    if (inflateInit2(&s, -15) != Z_OK)
        return {};
    char spare = 0;
    s.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(packed.constData()));
    s.avail_in = uInt(packed.size());
    s.next_out = reinterpret_cast<Bytef*>(size ? out.data() : &spare);
    s.avail_out = uInt(size);
    const int r = inflate(&s, Z_FINISH);
    const bool ok = (r == Z_STREAM_END || (r == Z_BUF_ERROR && !size)) && qint64(s.total_out) == size;
    inflateEnd(&s);
    return ok ? out : QByteArray();
}

QByteArray deflated(const QByteArray& plain)
{
    z_stream s = {};
    if (deflateInit2(&s, 9, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY) != Z_OK)
        return {};
    QByteArray out(qsizetype(deflateBound(&s, uLong(plain.size()))), Qt::Uninitialized);
    s.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(plain.constData()));
    s.avail_in = uInt(plain.size());
    s.next_out = reinterpret_cast<Bytef*>(out.data());
    s.avail_out = uInt(out.size());
    const int r = deflate(&s, Z_FINISH);
    out.truncate(qsizetype(s.total_out));
    deflateEnd(&s);
    return r == Z_STREAM_END ? out : QByteArray();
}

quint32 checksum(const QByteArray& b) { return quint32(crc32(crc32(0, nullptr, 0), reinterpret_cast<const Bytef*>(b.constData()), uInt(b.size()))); }

struct Entry {
    QByteArray raw; // the name as it is written in the file
    QString name;
    quint16 madeBy = 20, needs = 20, flags = 0, method = 0, time = 0, date = 0x21, inside = 0;
    quint32 crc = 0, packed = 0, size = 0, outside = 0, at = 0;
    QByteArray extra, comment;
};

void setTime(Entry& e)
{
    const QDateTime now = QDateTime::currentDateTime();
    e.time = quint16(now.time().hour() << 11 | now.time().minute() << 5 | now.time().second() / 2);
    e.date = quint16((now.date().year() - 1980) << 9 | now.date().month() << 5 | now.date().day());
}

// Puts a file into an entry, squeezed unless that makes it bigger.
QByteArray fill(Entry& e, const QByteArray& data)
{
    QByteArray body = deflated(data);
    e.method = 8;
    if (body.isEmpty() || body.size() >= data.size()) {
        body = data;
        e.method = 0;
    }
    e.crc = checksum(data);
    e.size = quint32(data.size());
    e.packed = quint32(body.size());
    e.flags &= quint16(~(1 | 6 | 8)); // plain, no level, sizes in front
    e.needs = 20;
    setTime(e);
    return body;
}

QByteArray localHeader(const Entry& e, const QByteArray& extra)
{
    QByteArray h;
    put32(h, 0x04034b50);
    put16(h, e.needs);
    put16(h, e.flags & ~8u);
    put16(h, e.method);
    put16(h, e.time);
    put16(h, e.date);
    put32(h, e.crc);
    put32(h, e.packed);
    put32(h, e.size);
    put16(h, quint32(e.raw.size()));
    put16(h, quint32(extra.size()));
    return h + e.raw + extra;
}

QByteArray directory(const std::vector<Entry>& all, quint32 at, const QByteArray& comment)
{
    QByteArray d;
    for (const Entry& e : all) {
        put32(d, 0x02014b50);
        put16(d, e.madeBy);
        put16(d, e.needs);
        put16(d, e.flags & ~8u);
        put16(d, e.method);
        put16(d, e.time);
        put16(d, e.date);
        put32(d, e.crc);
        put32(d, e.packed);
        put32(d, e.size);
        put16(d, quint32(e.raw.size()));
        put16(d, quint32(e.extra.size()));
        put16(d, quint32(e.comment.size()));
        put16(d, 0);
        put16(d, e.inside);
        put32(d, e.outside);
        put32(d, e.at);
        d += e.raw + e.extra + e.comment;
    }
    const quint32 size = quint32(d.size());
    put32(d, 0x06054b50);
    put16(d, 0);
    put16(d, 0);
    put16(d, quint32(all.size()));
    put16(d, quint32(all.size()));
    put32(d, size);
    put32(d, at);
    put16(d, quint32(comment.size()));
    return d + comment;
}

} // namespace

// ------------------------------------------------------------------ one zip file

struct AddonFiles::Archive {
    QString file; // on the disk...
    QByteArray bytes; // ...or in memory
    std::vector<Entry> entries;
    QHash<QString, int> index;
    QByteArray comment;

    std::unique_ptr<QIODevice> device() const
    {
        std::unique_ptr<QIODevice> d;
        if (file.isEmpty()) {
            auto b = std::make_unique<QBuffer>();
            b->setData(bytes);
            d = std::move(b);
        } else {
            d = std::make_unique<QFile>(file);
        }
        if (!d->open(QIODevice::ReadOnly))
            return nullptr;
        return d;
    }

    bool load(QString* error)
    {
        auto fail = [&](const QString& why) {
            if (error)
                *error = why;
            return false;
        };
        const auto d = device();
        if (!d)
            return fail("The file can't be read.");
        const qint64 size = d->size();
        const qint64 tail = std::min<qint64>(size, 65557);
        d->seek(size - tail);
        const QByteArray end = d->read(tail);
        qsizetype e = end.size() - 22;
        while (e >= 0 && !(u32(end.constData() + e) == 0x06054b50 && e + 22 + u16(end.constData() + e + 20) <= end.size()))
            --e;
        if (e < 0)
            return fail("The file is damaged, or it is not a Minecraft addon.");
        const char* p = end.constData() + e;
        const int count = u16(p + 10);
        const quint32 length = u32(p + 12), at = u32(p + 16);
        if (count == 0xffff || at == 0xffffffffu || length == 0xffffffffu)
            return fail("The file is too big: more than 65,000 files or 4 GB can't be opened.");
        comment = end.mid(e + 22, u16(p + 20));
        if (qint64(at) + length > size)
            return fail("The file is damaged.");
        d->seek(at);
        const QByteArray dir = d->read(length);
        qsizetype o = 0;
        for (int i = 0; i < count; ++i) {
            if (o + 46 > dir.size() || u32(dir.constData() + o) != 0x02014b50)
                return fail("The file is damaged.");
            const char* c = dir.constData() + o;
            const int n = u16(c + 28), x = u16(c + 30), k = u16(c + 32);
            if (o + 46 + n + x + k > dir.size())
                return fail("The file is damaged.");
            Entry en;
            en.madeBy = u16(c + 4);
            en.needs = u16(c + 6);
            en.flags = u16(c + 8);
            en.method = u16(c + 10);
            en.time = u16(c + 12);
            en.date = u16(c + 14);
            en.crc = u32(c + 16);
            en.packed = u32(c + 20);
            en.size = u32(c + 24);
            en.inside = u16(c + 36);
            en.outside = u32(c + 38);
            en.at = u32(c + 42);
            en.raw = dir.mid(o + 46, n);
            en.extra = dir.mid(o + 46 + n, x);
            en.comment = dir.mid(o + 46 + n + x, k);
            QStringDecoder utf8(QStringDecoder::Utf8);
            en.name = utf8(en.raw);
            if (utf8.hasError())
                en.name = QString::fromLatin1(en.raw);
            en.name.replace('\\', '/');
            while (en.name.startsWith('/') || en.name.startsWith("./"))
                en.name.remove(0, en.name.startsWith('/') ? 1 : 2);
            o += 46 + n + x + k;
            index.insert(en.name, int(entries.size()));
            entries.push_back(en);
        }
        return true;
    }

    // Where the packed data of an entry starts; -1 = damaged. `extra`: what its own header carries besides.
    static qint64 dataAt(QIODevice& d, const Entry& e, QByteArray* extra = nullptr)
    {
        if (!d.seek(e.at))
            return -1;
        const QByteArray h = d.read(30);
        if (h.size() < 30 || u32(h.constData()) != 0x04034b50)
            return -1;
        const int n = u16(h.constData() + 26), x = u16(h.constData() + 28);
        if (extra) {
            d.seek(qint64(e.at) + 30 + n);
            *extra = d.read(x);
        }
        return qint64(e.at) + 30 + n + x;
    }

    QByteArray read(const QString& name) const
    {
        const auto it = index.constFind(name);
        if (it == index.constEnd())
            return {};
        const Entry& e = entries[size_t(*it)];
        if ((e.flags & 1) || (e.method != 0 && e.method != 8) || e.size > kMostBytes)
            return {};
        const auto d = device();
        if (!d)
            return {};
        const qint64 at = dataAt(*d, e);
        if (at < 0 || !d->seek(at) || at + e.packed > d->size())
            return {};
        QByteArray body = d->read(e.packed);
        if (e.method == 8)
            body = inflated(body, e.size);
        return checksum(body) == e.crc ? body : QByteArray();
    }

    // The same file with some entries replaced or added.
    bool write(const QMap<QString, QByteArray>& files, QIODevice& out, QString* error) const
    {
        auto fail = [&](const QString& why) {
            if (error)
                *error = why;
            return false;
        };
        const auto d = device();
        if (!d)
            return fail("The file can't be read any more.");
        std::vector<Entry> made;
        qint64 at = 0;
        auto put = [&](const QByteArray& b) {
            at += b.size();
            return out.write(b) == b.size();
        };
        QSet<QString> done;
        const QString full = "The addon could not be written. The disk may be full.";
        for (Entry e : entries) {
            const auto fresh = files.constFind(e.name);
            const qint64 start = at;
            if (start > 0xfffffff0ll)
                return fail("The addon would become bigger than 4 GB.");
            if (fresh != files.constEnd()) {
                done.insert(e.name);
                const QByteArray body = fill(e, *fresh);
                e.at = quint32(start);
                if (!put(localHeader(e, {})) || !put(body))
                    return fail(full);
            } else {
                QByteArray extra;
                qint64 from = dataAt(*d, e, &extra);
                if (from < 0 || from + e.packed > d->size())
                    return fail(QString("The addon is damaged: \"%1\" can't be read.").arg(e.name));
                e.at = quint32(start);
                if (!put(localHeader(e, extra)))
                    return fail(full);
                d->seek(from);
                for (qint64 left = e.packed; left > 0;) {
                    const QByteArray part = d->read(std::min<qint64>(left, 1 << 20));
                    if (part.isEmpty())
                        return fail("The addon can't be read any more.");
                    if (!put(part))
                        return fail(full);
                    left -= part.size();
                }
            }
            made.push_back(e);
        }
        for (auto it = files.begin(); it != files.end(); ++it) {
            if (done.contains(it.key()))
                continue;
            Entry e;
            e.name = it.key();
            e.raw = it.key().toUtf8();
            e.flags = 0x800;
            const QByteArray body = fill(e, it.value());
            e.at = quint32(at);
            if (!put(localHeader(e, {})) || !put(body))
                return fail(full);
            made.push_back(e);
        }
        if (made.size() >= 0xffff || at > 0xfffffff0ll)
            return fail("The addon would become too big.");
        if (!put(directory(made, quint32(at), comment)))
            return fail(full);
        return true;
    }
};

// ------------------------------------------------------------------ the addon

AddonFiles::~AddonFiles() = default;

std::shared_ptr<AddonFiles> AddonFiles::open(const QString& path, QString* error)
{
    std::shared_ptr<AddonFiles> f(new AddonFiles);
    const QFileInfo info(path);
    f->m_path = info.absoluteFilePath();
    f->m_kind = info.isDir() ? Folder : Zip;
    if (!info.exists()) {
        if (error)
            *error = "The file is not there any more.";
        return nullptr;
    }
    return f->scan(error) ? f : nullptr;
}

std::shared_ptr<AddonFiles> AddonFiles::single(const QString& file)
{
    std::shared_ptr<AddonFiles> f(new AddonFiles);
    f->m_path = QFileInfo(file).absoluteFilePath();
    f->m_kind = Single;
    f->m_names << QFileInfo(file).fileName();
    return f;
}

QString AddonFiles::filePath(const QString& name) const
{
    if (m_kind == Single)
        return name == QFileInfo(m_path).fileName() ? m_path : QString();
    const QString root = QDir::cleanPath(m_path), full = QDir::cleanPath(root + "/" + name);
    return full.startsWith(root.endsWith('/') ? root : root + "/") ? full : QString(); // (never outside the folder)
}

bool AddonFiles::scan(QString* error)
{
    m_names.clear();
    if (m_kind == Folder) {
        const QDir root(m_path);
        QDirIterator it(m_path, QDir::Files | QDir::NoSymLinks, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QString name = root.relativeFilePath(it.next());
            if (name.startsWith(".git/") || name.contains("/.git/") || name.contains("node_modules/"))
                continue;
            m_names << name;
            if (m_names.size() > kMostFiles) {
                if (error)
                    *error = "This folder holds too many files. Choose the folder of the addon itself.";
                return false;
            }
        }
        m_names.sort();
        return true;
    }
    if (m_kind == Single)
        return true;
    m_archives.clear();
    if (!archive({}, error))
        return false;
    QStringList look = {QString()};
    while (!look.isEmpty()) {
        const QString in = look.takeFirst();
        const auto a = archive(in);
        if (!a)
            continue;
        const int deep = int(in.count('!'));
        for (const Entry& e : a->entries) {
            if (e.name.isEmpty() || e.name.endsWith('/'))
                continue;
            m_names << in + e.name;
            if (deep < kDeepest && isPackFile(e.name))
                look << in + e.name + "!";
        }
        if (m_names.size() > kMostFiles) {
            if (error)
                *error = "This file holds too many files.";
            return false;
        }
    }
    return true;
}

std::shared_ptr<AddonFiles::Archive> AddonFiles::archive(const QString& container, QString* error) const
{
    // Changed by another program meanwhile: everything is read again.
    const QFileInfo info(m_path);
    const qint64 stamp = info.lastModified().toMSecsSinceEpoch() * 31 + info.size();
    if (stamp != m_stamp) {
        m_archives.clear();
        m_stamp = stamp;
    }
    const auto it = m_archives.constFind(container);
    if (it != m_archives.constEnd())
        return *it;
    auto a = std::make_shared<Archive>();
    if (container.isEmpty()) {
        a->file = m_path;
    } else {
        const QString inner = container.chopped(1); // without its "!"
        const qsizetype cut = inner.lastIndexOf('!');
        const auto outer = archive(inner.left(cut + 1), error);
        if (!outer)
            return nullptr;
        a->bytes = outer->read(inner.mid(cut + 1));
    }
    if (!a->load(error))
        return nullptr;
    m_archives.insert(container, a);
    return a;
}

bool AddonFiles::has(const QString& name) const
{
    if (m_kind != Zip) {
        const QString f = filePath(name);
        return !f.isEmpty() && QFileInfo(f).isFile();
    }
    const qsizetype cut = name.lastIndexOf('!');
    const auto a = archive(name.left(cut + 1));
    return a && a->index.contains(name.mid(cut + 1));
}

QByteArray AddonFiles::read(const QString& name) const
{
    if (m_kind != Zip) {
        QFile f(filePath(name));
        return !f.fileName().isEmpty() && f.size() <= kMostBytes && f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
    }
    const qsizetype cut = name.lastIndexOf('!');
    const auto a = archive(name.left(cut + 1));
    return a ? a->read(name.mid(cut + 1)) : QByteArray();
}

bool AddonFiles::write(const QMap<QString, QByteArray>& files, QString* error)
{
    auto fail = [&](const QString& why) {
        if (error)
            *error = why;
        return false;
    };
    if (files.isEmpty())
        return true;
    if (m_kind != Zip) {
        for (auto it = files.begin(); it != files.end(); ++it) {
            const QString path = filePath(it.key());
            if (path.isEmpty())
                return fail(QString("\"%1\" lies outside the addon.").arg(it.key()));
            QDir().mkpath(QFileInfo(path).absolutePath());
            QSaveFile f(path);
            if (!f.open(QIODevice::WriteOnly) || f.write(it.value()) != it.value().size() || !f.commit())
                return fail(QString("\"%1\" could not be written. %2").arg(QDir::toNativeSeparators(path), f.errorString()));
            if (!m_names.contains(it.key()))
                m_names << it.key();
        }
        return true;
    }
    // The innermost packs first: each becomes a changed file of the one around it.
    QMap<QString, QMap<QString, QByteArray>> by; // container -> files
    for (auto it = files.begin(); it != files.end(); ++it) {
        const qsizetype cut = it.key().lastIndexOf('!');
        by[it.key().left(cut + 1)].insert(it.key().mid(cut + 1), it.value());
    }
    while (!by.isEmpty()) {
        QString deepest;
        for (auto it = by.begin(); it != by.end(); ++it)
            if (it.key().count('!') > deepest.count('!'))
                deepest = it.key();
        const QMap<QString, QByteArray> mine = by.take(deepest);
        const auto a = archive(deepest, error);
        if (!a)
            return false;
        if (!deepest.isEmpty()) {
            QBuffer out;
            out.open(QIODevice::WriteOnly);
            if (!a->write(mine, out, error))
                return false;
            const QString inner = deepest.chopped(1);
            const qsizetype cut = inner.lastIndexOf('!');
            by[inner.left(cut + 1)].insert(inner.mid(cut + 1), out.data());
            continue;
        }
        QSaveFile out(m_path);
        if (!out.open(QIODevice::WriteOnly))
            return fail("The addon can't be written: " + out.errorString());
        if (!a->write(mine, out, error)) {
            out.cancelWriting();
            return false;
        }
        if (!out.commit())
            return fail("The addon can't be replaced. Is it open in Minecraft or another program?\n" + out.errorString());
    }
    return scan(error);
}

QByteArray AddonFiles::makeZip(const QMap<QString, QByteArray>& files)
{
    const Archive none;
    QBuffer out;
    out.open(QIODevice::WriteOnly);
    return none.write(files, out, nullptr) ? out.data() : QByteArray();
}

QByteArray AddonFiles::zipped() const
{
    QMap<QString, QByteArray> all;
    for (const QString& n : m_names)
        all.insert(n, read(n));
    return makeZip(all);
}
