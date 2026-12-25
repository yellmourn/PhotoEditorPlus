#include "PhotoLibrary.h"

#include "ExifData.h"
#include "ExtraFormats.h"
#include "PhotoInfo.h"
#include "PsdFormat.h"
#include "formats/LayeredFiles.h"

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
#include <QSaveFile>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>
#include <QTimer>

#include <algorithm>

namespace PhotoLibrary {
namespace {
QString keyOf(const QString& path) { return QDir::cleanPath(QFileInfo(path).absoluteFilePath()); }

// photo.cr2 -> photo.xmp, or photo.cr2.xmp when that is what is there.
QString sidecar(const QString& path, bool existing)
{
    const QFileInfo f(path);
    const QString a = f.absolutePath() + "/" + f.completeBaseName() + ".xmp", b = path + ".xmp";
    if (QFile::exists(b))
        return b;
    if (QFile::exists(a))
        return a;
    return existing ? QString() : a;
}

std::vector<PsdKeep::Resource> readSidecar(const QString& file)
{
    QFile f(file);
    if (file.isEmpty() || !f.open(QIODevice::ReadOnly) || f.size() > (8 << 20))
        return {};
    return {{PhotoInfo::kXmp, {}, f.readAll()}};
}

void writeSidecar(const QString& path, int stars)
{
    const QString file = sidecar(path, false);
    std::vector<PsdKeep::Resource> info = readSidecar(file);
    PhotoInfo::Details d = PhotoInfo::details(info);
    if (d.rating == stars)
        return;
    d.rating = stars;
    info = PhotoInfo::withDetails(info, d);
    for (const PsdKeep::Resource& r : info)
        if (r.id == PhotoInfo::kXmp) {
            QSaveFile out(file);
            if (out.open(QIODevice::WriteOnly) && out.write(r.data) == r.data.size())
                out.commit();
        }
}

QString thumbFolder()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/Thumbnails";
}
} // namespace

QStringList labelNames() { return {"No Label", "Red", "Yellow", "Green", "Blue", "Purple"}; }

Marks& Marks::get()
{
    static Marks m;
    return m;
}

Marks::Marks()
{
    setFile(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/photo-marks.json");
    if (qApp)
        connect(qApp, &QCoreApplication::aboutToQuit, this, &Marks::flush);
}

void Marks::setFile(const QString& file)
{
    flush();
    m_file = file;
    m_marks.clear();
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly))
        return;
    const QJsonObject all = QJsonDocument::fromJson(f.readAll()).object();
    for (auto it = all.begin(); it != all.end(); ++it) {
        const QJsonArray a = it.value().toArray();
        m_marks.insert(it.key(), {std::clamp(a.at(0).toInt(), 0, 5), std::clamp(a.at(1).toInt(), 0, 5), std::clamp(a.at(2).toInt(), -1, 1)});
    }
}

void Marks::later()
{
    if (m_dirty)
        return;
    m_dirty = true;
    QTimer::singleShot(1500, this, &Marks::flush);
}

void Marks::flush()
{
    if (!m_dirty)
        return;
    m_dirty = false;
    QJsonObject all;
    for (auto it = m_marks.constBegin(); it != m_marks.constEnd(); ++it)
        all[it.key()] = QJsonArray{it->stars, it->label, it->flag};
    QDir().mkpath(QFileInfo(m_file).absolutePath());
    QSaveFile f(m_file);
    if (f.open(QIODevice::WriteOnly)) {
        f.write(QJsonDocument(all).toJson(QJsonDocument::Compact));
        f.commit();
    }
}

Mark Marks::of(const QString& path, bool* known) const
{
    const auto it = m_marks.constFind(keyOf(path));
    if (known)
        *known = it != m_marks.constEnd();
    return it == m_marks.constEnd() ? Mark() : *it;
}

bool Marks::writesSidecars() { return QSettings().value("browser/sidecars", false).toBool(); }
void Marks::setWritesSidecars(bool on) { QSettings().setValue("browser/sidecars", on); }

void Marks::set(const QStringList& paths, const Mark& mark)
{
    for (const QString& p : paths) {
        m_marks.insert(keyOf(p), mark);
        if (writesSidecars())
            writeSidecar(p, mark.stars);
    }
    later();
    emit changed(paths);
}

void Marks::moved(const QString& from, const QString& to)
{
    const QString a = keyOf(from), b = keyOf(to);
    QHash<QString, Mark> add;
    for (auto it = m_marks.begin(); it != m_marks.end();) {
        if (it.key() == a || it.key().startsWith(a + "/")) {
            add.insert(b + it.key().mid(a.size()), it.value());
            it = m_marks.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = add.constBegin(); it != add.constEnd(); ++it)
        m_marks.insert(it.key(), it.value());
    if (!add.isEmpty())
        later();
}

void Marks::copied(const QString& from, const QString& to)
{
    if (const auto it = m_marks.constFind(keyOf(from)); it != m_marks.constEnd()) {
        const Mark m = *it;
        m_marks.insert(keyOf(to), m);
        later();
    }
}

void Marks::removed(const QString& path)
{
    if (m_marks.remove(keyOf(path)))
        later();
}

bool isPhoto(const QString& path)
{
    static const QSet<QString> known = [] {
        QSet<QString> s;
        for (const QByteArray& f : QImageReader::supportedImageFormats())
            s.insert(QString::fromLatin1(f).toLower());
        for (const QString& e : ExtraFormats::readableSuffixes())
            s.insert(e);
        for (const char* e : {"psd", "psb", "xcf"})
            s.insert(e);
        for (const QString& e : LayeredFiles::suffixes())
            s.insert(e);
        return s;
    }();
    return known.contains(QFileInfo(path).suffix().toLower());
}

Facts facts(const QString& path)
{
    Facts f;
    f.read = true;
    const QString suffix = QFileInfo(path).suffix().toLower();
    const std::vector<PsdKeep::Resource> info = suffix == "psd" || suffix == "psb" ? std::vector<PsdKeep::Resource>() : PhotoInfo::read(path);
    PhotoInfo::Details d = PhotoInfo::details(info);
    if (const PhotoInfo::Details s = PhotoInfo::details(readSidecar(sidecar(path, true))); s.rating > 0)
        d.rating = s.rating;
    f.stars = d.rating;
    f.title = d.title;
    f.author = d.author;
    f.words = (d.keywords.join(", ") + " " + d.description + " " + d.city + " " + d.country).simplified();
    for (const PsdKeep::Resource& r : info)
        if (r.id == PhotoInfo::kExif) {
            const ExifData::Block b = ExifData::parse(r.data);
            const QString make = b.text(b.main, 271), model = b.text(b.main, 272);
            f.camera = model.startsWith(make.section(' ', 0, 0), Qt::CaseInsensitive) ? model : (make + " " + model).trimmed();
            f.taken = QDateTime::fromString(b.text(b.exif, 0x9003).left(19), "yyyy:MM:dd HH:mm:ss");
        }
    QImageReader r(path);
    r.setAutoTransform(true);
    f.size = r.size();
    if (r.transformation() & QImageIOHandler::TransformationRotate90)
        f.size.transpose();
    return f;
}

QStringList picture(const QString& path)
{
    QStringList out;
    const QFileInfo f(path);
    const Facts k = facts(path);
    if (k.size.isValid())
        out << QString("Size\t%1 × %2 px").arg(k.size.width()).arg(k.size.height());
    out << "File\t" + QLocale().formattedDataSize(f.size());
    out << "Changed\t" + QLocale().toString(f.lastModified(), QLocale::ShortFormat);
    if (!k.title.isEmpty())
        out << "Title\t" + k.title;
    if (!k.author.isEmpty())
        out << "Author\t" + k.author;
    if (!k.words.isEmpty())
        out << "Keywords\t" + k.words;
    const QString suffix = f.suffix().toLower();
    if (suffix != "psd" && suffix != "psb")
        for (const PsdKeep::Resource& r : PhotoInfo::read(path))
            if (r.id == PhotoInfo::kExif)
                for (const auto& p : ExifData::describe(r.data))
                    out << p.first + "\t" + p.second;
    return out;
}

QImage thumbnail(const QString& path, int box)
{
    const QFileInfo f(path);
    const QByteArray key = QCryptographicHash::hash((keyOf(path) + "|" + QString::number(f.size()) + "|" + QString::number(f.lastModified().toMSecsSinceEpoch()) +
                                                     "|" + QString::number(box)).toUtf8(), QCryptographicHash::Sha1).toHex();
    const QString store = thumbFolder() + "/" + QString::fromLatin1(key.left(2)) + "/" + QString::fromLatin1(key);
    for (const char* e : {".jpg", ".png"})
        if (QImage kept(store + e); !kept.isNull())
            return kept;
    const QString suffix = f.suffix().toLower();
    QImage img = suffix == "psd" || suffix == "psb" ? Psd::readThumbnail(path) : ExtraFormats::thumbnail(path, QSize(box, box));
    if (img.isNull() && !ExtraFormats::isRaw(suffix) && f.size() < (200 << 20))
    {
        QString why;
        img = ExtraFormats::read(path, &why);
    }
    if (img.isNull())
        return img;
    if (img.width() > box || img.height() > box)
        img = img.scaled(box, box, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    QDir().mkpath(QFileInfo(store).absolutePath());
    if (img.hasAlphaChannel())
        img.save(store + ".png");
    else
        img.save(store + ".jpg", "JPG", 85);
    return img;
}

void tidyThumbnails(qint64 most)
{
    struct F {
        qint64 when, size;
        QString path;
    };
    std::vector<F> all;
    qint64 sum = 0;
    QDirIterator it(thumbFolder(), QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        const QFileInfo f = it.fileInfo();
        all.push_back({f.lastModified().toMSecsSinceEpoch(), f.size(), f.filePath()});
        sum += f.size();
    }
    if (sum <= most)
        return;
    std::sort(all.begin(), all.end(), [](const F& a, const F& b) { return a.when < b.when; });
    for (const F& f : all) {
        if (sum <= most * 3 / 4)
            break;
        if (QFile::remove(f.path))
            sum -= f.size;
    }
}

} // namespace PhotoLibrary
