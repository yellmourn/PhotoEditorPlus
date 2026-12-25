// Self-checks for saving over a file: a second copy of this program saves again and again and is killed at random
// moments; the file must always be a whole picture, the old one or the new one. Run alone with PEP_ONLY_SAVE=1 layerops
// (PEP_SAVE_KILLS=<times per format>).
#include "Document.h"
#include "FileFormats.h"
#include "Pages.h"
#include "SafeFile.h"
#include "Versions.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QImageReader>
#include <QProcess>
#include <QRandomGenerator>
#include <QTemporaryDir>
#include <QTextStream>
#include <QThread>

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

namespace {
int failures = 0;
#define CHECK(cond) do { if (!(cond)) { QTextStream(stdout) << "FAIL SaveChecks line " << __LINE__ << ": " #cond "\n"; ++failures; } } while (0)

const QSize kSize(900, 700);

QImage picture(QRgb base)
{
    QImage img(kSize, QImage::Format_ARGB32_Premultiplied);
    QRandomGenerator r(base);
    for (int y = 0; y < img.height(); ++y) {
        QRgb* l = reinterpret_cast<QRgb*>(img.scanLine(y));
        for (int x = 0; x < img.width(); ++x) // grain, so that the files are big enough to be caught half written
            l[x] = qRgb(qRed(base) + int(r.bounded(20)), qGreen(base) + int(r.bounded(20)), qBlue(base) + int(r.bounded(20)));
    }
    return img;
}
const QRgb kRed = qRgb(200, 30, 30), kBlue = qRgb(30, 30, 200);

QByteArray bytesOf(const QString& file)
{
    QFile f(file);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

// Whole, and one of the two pictures down to the last row?
bool whole(const QString& file)
{
    if (file.endsWith(".pdf"))
        return bytesOf(file).startsWith("%PDF") && bytesOf(file).trimmed().endsWith("%%EOF");
    QString why;
    const std::unique_ptr<Document> d(Document::load(file, &why));
    if (!d || d->size() != kSize)
        return false;
    const QImage img = d->image().convertToFormat(QImage::Format_RGB32);
    const auto redAt = [&img](int y) {
        int n = 0;
        for (int x = 0; x < 100; ++x)
            n += qRed(img.pixel(x * 9, y)) > qBlue(img.pixel(x * 9, y)) ? 1 : -1;
        return n;
    };
    const int top = redAt(0), end = redAt(kSize.height() - 1);
    return std::abs(top) > 90 && std::abs(end) > 90 && (top > 0) == (end > 0);
}
} // namespace

// The copy that gets killed.
int runSaveLoop(const QString& file)
{
    const std::unique_ptr<Document> red(new Document(picture(kRed))), blue(new Document(picture(kBlue)));
    QTextStream out(stdout);
    out << "ready\n";
    out.flush();
    for (int i = 0;; ++i) {
        QString why;
        if (!(i % 2 ? red : blue)->save(file, 92, &why)) {
            out << "problem: " << why << "\n";
            out.flush();
            return 1;
        }
        out << "saved\n";
        out.flush();
    }
}

int runSaveChecks()
{
    failures = 0;
    QTemporaryDir tmp;
    const int kills = std::max(1, qEnvironmentVariableIsSet("PEP_SAVE_KILLS") ? qEnvironmentVariableIntValue("PEP_SAVE_KILLS") : 8);

    // Something goes wrong half way: the old file stays, and nothing is left beside it.
    {
        const QString file = tmp.filePath("half.png");
        CHECK(SafeFile::write(file, "the old one"));
        QString why;
        CHECK(!SafeFile::replace(file, [&](const QString& f) {
            QFile o(f);
            CHECK(o.open(QIODevice::WriteOnly));
            o.write("half");
            why = "stopped";
            return false;
        }, &why));
        CHECK(why == "stopped" && bytesOf(file) == "the old one");
        CHECK(!SafeFile::replace(file, [](const QString&) { return true; }, &why)); // nothing was written
        CHECK(!why.isEmpty() && bytesOf(file) == "the old one");
        CHECK(SafeFile::replace(file, [](const QString& f) { return SafeFile::write(f, "the new one"); }));
        CHECK(bytesOf(file) == "the new one");
        CHECK(!SafeFile::replace(tmp.filePath("half.pdf"), [](const QString& f) { return SafeFile::write(f, "%PDF-1.4 cut off"); }, &why));
        CHECK(QDir(tmp.path()).entryList(QDir::Files) == QStringList{"half.png"});
    }
    // A cancelled PDF doesn't take the old one with it.
    {
        const std::unique_ptr<Document> d(new Document(picture(kRed)));
        const QString file = tmp.filePath("pages.pdf");
        CHECK(SafeFile::write(file, "old"));
        QString why = "x";
        CHECK(!Pages::writePdf(d.get(), file, {0}, Pages::Layout::Single, &why, [](int, int) { return false; }));
        CHECK(why.isEmpty() && bytesOf(file) == "old");
    }
    // No room for the earlier version (here: a file is in the way of its folder): the save has to know.
    {
        Versions* v = Versions::instance();
        const QString file = tmp.filePath("original.png"), aside = Versions::folder() + "-aside";
        CHECK(SafeFile::save(picture(kRed), file));
        const bool had = QFileInfo::exists(Versions::folder());
        CHECK(!had || QDir().rename(Versions::folder(), aside));
        QDir().mkpath(QFileInfo(Versions::folder()).path());
        CHECK(SafeFile::write(Versions::folder(), "in the way"));
        CHECK(!v->beforeSave(file));
        CHECK(QFile::remove(Versions::folder()));
        CHECK(!had || QDir().rename(aside, Versions::folder()));
        CHECK(v->beforeSave(file) && v->list(file).size() == 1);
        v->removeAll(file);
    }
    // Killed while saving, a few formats side by side.
    struct Case {
        QString suffix, file;
        int bad = 0, saves = 0;
        std::unique_ptr<QProcess> p;
        QByteArray said;
    };
    std::vector<Case> all;
    int during = 0;
    for (const char* suffix : {"png", "jpg", "tif", "webp", "bmp", "gif", "tga", "pdf", "xcf", "psd", "exr", "jp2"}) {
        if (!FileFormats::canWrite(suffix)) {
            QTextStream(stdout) << "SaveChecks: " << suffix << " can't be written here, left out\n";
            continue;
        }
        Case c;
        c.suffix = suffix;
        c.file = tmp.filePath("photo." + c.suffix);
        const std::unique_ptr<Document> d(new Document(picture(kRed)));
        QString why;
        CHECK(d->save(c.file, 92, &why));
        CHECK(whole(c.file));
        all.push_back(std::move(c));
    }
    const size_t together = size_t(std::clamp(QThread::idealThreadCount(), 1, 4));
    for (size_t from = 0; from < all.size(); from += together) {
        const size_t to = std::min(all.size(), from + together);
        for (int i = 0; i < kills; ++i) {
            for (size_t n = from; n < to; ++n) {
                all[n].said.clear();
                all[n].p = std::make_unique<QProcess>();
                all[n].p->start(QCoreApplication::applicationFilePath(), {"--save-loop", all[n].file});
            }
            for (size_t n = from; n < to; ++n) {
                Case& c = all[n];
                QElapsedTimer t;
                t.start();
                while (!c.said.contains("saved") && t.elapsed() < 60000 && c.p->state() != QProcess::NotRunning) {
                    c.p->waitForReadyRead(1000);
                    c.said += c.p->readAllStandardOutput();
                }
                CHECK(c.said.contains("saved"));
            }
            for (size_t n = from; n < to; ++n) {
                Case& c = all[n];
                QThread::msleep(QRandomGenerator::global()->bounded(120));
                during += c.p->state() == QProcess::Running;
                c.p->kill();
                c.p->waitForFinished();
                c.said += c.p->readAllStandardOutput();
                if (c.said.contains("problem")) {
                    QTextStream(stdout) << "SaveChecks: " << c.suffix << " " << c.said << "\n";
                    ++failures;
                }
                c.saves += int(c.said.count("saved"));
                c.bad += !whole(c.file);
            }
        }
    }
    for (const Case& c : all) {
        QTextStream(stdout) << "SaveChecks: " << c.suffix << " killed " << kills << " times in " << c.saves << " saves, " << c.bad << " damaged\n";
        if (c.bad)
            ++failures;
    }
    CHECK(during > 0);
    QTextStream(stdout) << "SaveChecks: " << (failures ? "FAILED" : "passed") << "\n";
    return failures;
}
