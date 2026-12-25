#include "TimeLapse.h"

#include "Document.h"
#include "GifWriter.h"
#include "Video.h"
#include "VideoFFmpeg.h"
#include "SafeFile.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QJsonObject>
#include <QPainter>
#include <QStandardPaths>
#include <QThreadPool>
#include <QTimer>
#include <QUuid>

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace {

QString root() { return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/TimeLapse"; }

QString idOf(const Document* d)
{
    const QString id = d ? d->meta().value("timeLapse").toObject()["id"].toString() : QString();
    // (it comes out of a file, so it has to look like one of ours)
    return QUuid::fromString("{" + id + "}").isNull() ? QString() : id;
}

QThreadPool& writer()
{
    static QThreadPool pool;
    pool.setMaxThreadCount(1); // in order
    return pool;
}

} // namespace

TimeLapse& TimeLapse::instance()
{
    static TimeLapse t;
    return t;
}

TimeLapse::TimeLapse()
{
    // Recordings that nothing was added to for half a year.
    for (const QFileInfo& i : QDir(root()).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot))
        if (!QUuid::fromString("{" + i.fileName() + "}").isNull() && i.lastModified().daysTo(QDateTime::currentDateTime()) > 183)
            QDir(i.filePath()).removeRecursively();
}

QString TimeLapse::folder(const Document* d)
{
    const QString id = idOf(d);
    return id.isEmpty() ? QString() : root() + "/" + id;
}

QStringList TimeLapse::frames(const Document* d)
{
    const QString dir = folder(d);
    QStringList out;
    if (!dir.isEmpty())
        for (const QString& f : QDir(dir).entryList({"*.jpg"}, QDir::Files, QDir::Name))
            out << dir + "/" + f;
    return out;
}

bool TimeLapse::recording(const Document* d) const { return m_on.contains(d); }

void TimeLapse::watch(Document* d)
{
    if (m_on.contains(d))
        return;
    State s;
    const QStringList have = frames(d);
    if (!have.isEmpty())
        s.number = QFileInfo(have.last()).completeBaseName().toInt();
    m_on.insert(d, s);
    connect(d, &QObject::destroyed, this, [this, d] { m_on.remove(d); });
    connect(d, &Document::historyChanged, this, [this, d] {
        const auto it = m_on.find(d);
        if (it == m_on.end() || it->waiting)
            return;
        it->waiting = true;
        const QPointer<Document> doc(d);
        QTimer::singleShot(350, this, [this, doc] { // (not while the next stroke has just begun)
            if (doc)
                capture(doc);
        });
    });
    capture(d);
}

void TimeLapse::start(Document* d)
{
    if (!d || recording(d))
        return;
    QString id = idOf(d);
    if (id.isEmpty())
        id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    d->meta()["timeLapse"] = QJsonObject{{"id", id}, {"on", true}};
    d->setModified(true);
    watch(d);
    emit changed();
}

void TimeLapse::stop(Document* d)
{
    if (!recording(d))
        return;
    capture(d); // the last state
    m_on.remove(d);
    disconnect(d, nullptr, this, nullptr);
    d->meta()["timeLapse"] = QJsonObject{{"id", idOf(d)}, {"on", false}};
    d->setModified(true);
    emit changed();
}

void TimeLapse::resume(Document* d)
{
    if (d && !recording(d) && !idOf(d).isEmpty() && d->meta().value("timeLapse").toObject()["on"].toBool()) {
        watch(d);
        emit changed();
    }
}

void TimeLapse::discard(Document* d)
{
    const QString dir = folder(d);
    stop(d);
    finish();
    if (!dir.isEmpty())
        QDir(dir).removeRecursively();
    d->meta().remove("timeLapse");
    d->setModified(true);
    emit changed();
}

void TimeLapse::finish() { writer().waitForDone(); }

void TimeLapse::capture(Document* d)
{
    const auto it = m_on.find(d);
    if (it == m_on.end())
        return;
    it->waiting = false;
    const QImage img = d->image(); // shares the pixels
    if (img.isNull() || img.cacheKey() == it->last)
        return;
    it->last = img.cacheKey();
    const QString dir = folder(d);
    const int number = ++it->number;
    writer().start([img, dir, number] {
        QDir().mkpath(dir);
        const QSize size = img.width() > kSide || img.height() > kSide ? img.size().scaled(kSide, kSide, Qt::KeepAspectRatio) : img.size();
        QImage small(size, QImage::Format_RGB32);
        small.fill(Qt::white);
        QPainter p(&small);
        p.drawImage(0, 0, size == img.size() ? img : img.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
        p.end();
        // A step that changed nothing to see doesn't count.
        const QStringList have = QDir(dir).entryList({"*.jpg"}, QDir::Files, QDir::Name);
        QByteArray last;
        if (QFile f(have.isEmpty() ? QString() : dir + "/" + have.last()); !have.isEmpty() && f.open(QIODevice::ReadOnly))
            last = f.readAll();
        const QString path = QString("%1/%2.jpg").arg(dir).arg(number, 6, 10, QLatin1Char('0'));
        small.save(path, "JPG", 88);
        if (QFile f(path); !last.isEmpty() && f.open(QIODevice::ReadOnly) && f.readAll() == last) {
            f.close();
            QFile::remove(path);
        }
        if (number % 200 == 0) {
            const QStringList all = QDir(dir).entryList({"*.jpg"}, QDir::Files, QDir::Name);
            if (all.size() > kMost)
                for (int i = 1; i + 1 < all.size(); i += 2)
                    QFile::remove(dir + "/" + all[i]);
        }
    });
}

std::vector<int> TimeLapse::plan(int pictures, const Options& o)
{
    std::vector<int> out;
    if (pictures <= 0)
        return out;
    const int run = std::max(1, int(std::lround(o.seconds * o.fps)));
    for (int i = 0; i < run; ++i)
        out.push_back(run == 1 ? pictures - 1 : int(std::int64_t(i) * (pictures - 1) / (run - 1)));
    for (int i = 0; i < int(std::lround(o.hold * o.fps)); ++i)
        out.push_back(pictures - 1);
    return out;
}

QSize TimeLapse::filmSize(const QStringList& files, int side)
{
    if (files.isEmpty())
        return {};
    // As the finished picture is; even numbers, which video needs.
    QSize s = QImageReader(files.last()).size();
    if (s.isEmpty())
        return {};
    if (std::max(s.width(), s.height()) > side)
        s = s.scaled(side, side, Qt::KeepAspectRatio);
    return {std::max(2, s.width() / 2 * 2), std::max(2, s.height() / 2 * 2)};
}

QImage TimeLapse::filmFrame(const QString& file, const QSize& size)
{
    QImage out(size, QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::white);
    const QImage img(file);
    if (img.isNull())
        return out;
    // The canvas may have had another shape back then.
    const QSize s = img.size().scaled(size, Qt::KeepAspectRatio);
    const bool same = std::abs(s.width() - size.width()) <= 2 && std::abs(s.height() - size.height()) <= 2;
    QPainter p(&out);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    const QRect to = same ? out.rect() : QRect(QPoint((size.width() - s.width()) / 2, (size.height() - s.height()) / 2), s);
    p.drawImage(to.topLeft(), img.scaled(to.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
    return out;
}

bool TimeLapse::save(const QStringList& files, const QString& path, const Options& given, const std::function<bool(int)>& progress, QString* why)
{
    Options o = given;
    const bool gif = o.format == "gif";
    if (gif)
        o.fps = std::min(o.fps, 12.5); // GIF players don't like more
    const QSize size = filmSize(files, o.side);
    if (size.isEmpty()) {
        *why = "The recording has no pictures yet.";
        return false;
    }
    const std::vector<int> film = plan(int(files.size()), o);
    int have = -1;
    bool stopped = false;
    QImage now;
    auto frame = [&](int i) {
        if (progress && !progress(int(i * 100.0 / double(film.size()))))
            stopped = true;
        if (stopped)
            return QImage();
        if (film[size_t(i)] != have) {
            have = film[size_t(i)];
            now = filmFrame(files[have], size);
        }
        return now;
    };
    bool ok = false;
    if (gif) {
        std::vector<QImage> pictures;
        std::vector<double> delays;
        for (int i = 0; i < int(film.size()) && !stopped; ++i) {
            if (i && film[size_t(i)] == film[size_t(i - 1)]) {
                delays.back() += 1 / o.fps;
                continue;
            }
            pictures.push_back(frame(i));
            delays.push_back(1 / o.fps);
        }
        ok = !stopped && Gif::write(path, pictures, delays, Gif::Options(), why);
    } else if (o.format == "mp4") {
        ok = SafeFile::replace(path, [&](const QString& file) { return VideoIO::writeMp4(file, int(film.size()), o.fps, size, 12000, frame, why); }, why);
    } else {
        ok = SafeFile::replace(path, [&](const QString& file) { return VideoFFmpeg::write(file, o.format, int(film.size()), o.fps, size, 2, frame, why); }, why);
    }
    if (stopped) {
        why->clear();
        return false;
    }
    return ok;
}
