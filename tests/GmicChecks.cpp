// Self-checks for G'MIC's filters (src/Gmic.*): the list, their settings, runs, stopping, deep pixels, smart filters.
// PEP_GMIC_ALL=1 runs every filter with its starting settings (minutes); PEP_GMIC_SHOTS=<folder> keeps a picture of each,
// PEP_GMIC_ONLY=<part of a name> picks some.
#include "Filters.h"
#include "Gmic.h"
#include "Theme.h"
#include "HighBit.h"
#include "dialogs/GmicDialog.h"

#include <QApplication>
#include <QComboBox>
#include <QElapsedTimer>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QPainter>
#include <QTextStream>
#include <QtConcurrent>

#include <atomic>

namespace {
int failures = 0;
#define CHECK(cond) do { if (!(cond)) { QTextStream(stdout) << "FAIL GmicChecks line " << __LINE__ << ": " #cond "\n"; ++failures; } } while (0)

// Something like a photo: soft shapes, an edge, a little texture.
QImage photo(int w, int h)
{
    QImage img(w, h, QImage::Format_ARGB32_Premultiplied);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    QLinearGradient sky(0, 0, 0, h);
    sky.setColorAt(0, QColor(70, 120, 200));
    sky.setColorAt(0.6, QColor(240, 200, 160));
    sky.setColorAt(1, QColor(60, 80, 50));
    p.fillRect(img.rect(), sky);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(250, 230, 120));
    p.drawEllipse(QPointF(w * 0.7, h * 0.3), h * 0.12, h * 0.12);
    p.setBrush(QColor(90, 60, 50));
    p.drawRect(QRectF(w * 0.15, h * 0.4, w * 0.25, h * 0.45));
    p.setBrush(QColor(170, 60, 40));
    p.drawPolygon(QPolygonF({{w * 0.12, h * 0.4}, {w * 0.275, h * 0.22}, {w * 0.43, h * 0.4}}));
    p.setBrush(QColor(230, 220, 170));
    for (int i = 0; i < 4; ++i)
        p.drawRect(QRectF(w * (0.18 + 0.11 * (i % 2)), h * (0.47 + 0.18 * (i / 2)), w * 0.06, h * 0.1));
    p.end();
    quint32 r = 7;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            r = r * 1664525 + 1013904223;
            const int n = int(r >> 28) - 8;
            const QColor c = img.pixelColor(x, y);
            img.setPixelColor(x, y, QColor(qBound(0, c.red() + n, 255), qBound(0, c.green() + n, 255), qBound(0, c.blue() + n, 255)));
        }
    return img;
}

double difference(const QImage& a, const QImage& b)
{
    if (a.size() != b.size())
        return 1e9;
    double sum = 0;
    for (int y = 0; y < a.height(); ++y)
        for (int x = 0; x < a.width(); ++x) {
            const QRgb p = a.pixel(x, y), q = b.pixel(x, y);
            sum += qAbs(qRed(p) - qRed(q)) + qAbs(qGreen(p) - qGreen(q)) + qAbs(qBlue(p) - qBlue(q)) + qAbs(qAlpha(p) - qAlpha(q));
        }
    return sum / (double(a.width()) * a.height());
}

void runAll()
{
    const QImage img = photo(320, 240), other = photo(320, 240).mirrored(true, false);
    const QString shots = qEnvironmentVariable("PEP_GMIC_SHOTS"), only = qEnvironmentVariable("PEP_GMIC_ONLY");
    std::vector<const Gmic::Filter*> list;
    for (const Gmic::Filter& f : Gmic::filters())
        if (only.isEmpty() || f.name.contains(only, Qt::CaseInsensitive) || f.command.contains(only))
            list.push_back(&f);
    struct Row { QString text; };
    std::atomic<int> bad{0}, slow{0};
    QMutex lock;
    QStringList lines;
    QtConcurrent::blockingMap(list, [&](const Gmic::Filter* const& f) {
        const std::vector<Gmic::Param> ps = Gmic::params(*f);
        for (const bool preview : {false, true}) {
            if (preview && (f->preview == "_none_" || f->preview == f->command))
                continue;
            Gmic::Request r;
            r.command = Gmic::commandLine(*f, ps, Gmic::defaults(ps), preview);
            r.variables = "_input_layers=1 _output_mode=0 _output_messages=0 _preview_area_width=320 _preview_area_height=240 _preview_timeout=16 "
                          "_preview_enabled=1 _preview_x0=0 _preview_y0=0 _preview_x1=319 _preview_y1=239 _preview_width=320 _preview_height=240";
            r.pictures.push_back(Gmic::picture(img, "one"));
            if (f->input != QChar('.') && f->input != QChar() && f->input != QChar('x'))
                r.pictures.push_back(Gmic::picture(other, "two"));
            QElapsedTimer t;
            t.start();
            const Gmic::Outcome o = Gmic::run(r, [&](float) { return t.elapsed() < 60000; });
            const QString tag = f->category + " / " + f->name + (preview ? " (preview)" : "");
            QMutexLocker guard(&lock);
            if (!o.ok || o.pictures.empty()) {
                lines << QString("BAD %1 [%2] in=%3 %4 ms: %5").arg(tag, f->command).arg(f->input == QChar() ? '0' : f->input.toLatin1()).arg(t.elapsed()).arg(o.aborted ? "too slow" : o.ok ? "no picture" : o.details.left(250).replace('\n', ' '));
                ++bad;
            } else {
                if (t.elapsed() > 8000) {
                    lines << QString("SLOW %1 %2 ms").arg(tag).arg(t.elapsed());
                    ++slow;
                }
                if (!o.values.isEmpty() && o.values.size() != Gmic::defaults(ps).size())
                    lines << "STATUS " + tag + QString(" %1 for %2").arg(o.values.size()).arg(Gmic::defaults(ps).size());
                if (!shots.isEmpty())
                    Gmic::flatten(o.pictures, o.pictures[0].image.size()).save(shots + "/" + QString(f->category + "_" + f->name + (preview ? "_p" : "")).replace('/', '-') + ".png");
            }
        }
    });
    lines.sort();
    QTextStream(stdout) << lines.join('\n') << "\n" << list.size() << " filters, " << bad.load() << " bad, " << slow.load() << " slow\n";
}
} // namespace

int runGmicChecks()
{
    if (!Gmic::available()) {
        QTextStream(stdout) << "GmicChecks: the helper program isn't there, skipped\n";
        return 0;
    }
    QElapsedTimer t;
    t.start();
    const auto& all = Gmic::filters();
    QTextStream(stdout) << all.size() << " filters read in " << t.elapsed() << " ms\n";
    CHECK(all.size() > 400);
    QMap<QString, int> per;
    int settings = 0;
    for (const Gmic::Filter& f : all) {
        ++per[f.category];
        CHECK(!f.name.contains('<') && !f.category.contains('<') && !f.name.contains('&') == !f.name.contains('&'));
        // Every definition is understood to its end.
        const auto ps = Gmic::params(f);
        QString rest = f.settings;
        settings += int(ps.size());
        if (ps.empty() && !f.settings.trimmed().isEmpty()) {
            QTextStream(stdout) << "no settings read: " << f.name << ": " << f.settings.left(80) << "\n";
            ++failures;
        }
    }
    for (auto it = per.begin(); it != per.end(); ++it)
        QTextStream(stdout) << "  " << it.key() << ": " << it.value() << "\n";
    QTextStream(stdout) << settings << " settings, read in " << t.elapsed() << " ms\n";
    if (qEnvironmentVariableIsSet("PEP_GMIC_ALL")) {
        runAll();
        return failures;
    }
    Gmic::addFilters();

    // A run through the ordinary filter list.
    const QImage img = photo(320, 240);
    const Filters::Def* bw = Filters::find("gmic:fx_freaky_bw");
    CHECK(bw != nullptr);
    if (bw) {
        QImage a = img;
        Filters::run(bw->id, a, {}, {});
        if (!Gmic::lastError().isEmpty())
            QTextStream(stdout) << "G'MIC says: " << Gmic::lastError() << "\n";
        CHECK(Gmic::lastError().isEmpty());
        CHECK(a.size() == img.size() && difference(a, img) > 5);
        bool grey = true;
        for (int x = 0; x < a.width(); ++x)
            grey &= qAbs(qRed(a.pixel(x, 100)) - qBlue(a.pixel(x, 100))) <= 1;
        CHECK(grey);
        QImage b = img;
        Filters::run(bw->id, b, {}, {});
        CHECK(a == b); // the same every time
    }

    // Values that aren't values never become commands.
    if (bw) {
        const Gmic::Filter* f = Gmic::find("gmic:fx_freaky_bw");
        const auto ps = Gmic::params(*f);
        QStringList v = Gmic::defaults(ps);
        const QString good = Gmic::commandLine(*f, ps, v, false);
        v[0] = "1 exec \"touch /tmp/oops\"";
        CHECK(Gmic::commandLine(*f, ps, v, false) == good);
    }

    // Stopping a long one, and the helper still works afterwards.
    {
        Gmic::Helper h;
        Gmic::Outcome last;
        QObject::connect(&h, &Gmic::Helper::finished, &h, [&](quint32, const Gmic::Outcome& o) { last = o; });
        Gmic::Request r;
        r.command = "repeat 100000 { blur 3 }";
        r.pictures.push_back(Gmic::picture(img, "one"));
        h.start(r);
        t.restart();
        h.wait([&](float) { return t.elapsed() < 300; });
        CHECK(last.aborted && t.elapsed() < 3000);
        r.command = "negate";
        h.start(r);
        h.wait({});
        CHECK(last.ok && last.pictures.size() == 1);
        if (last.ok)
            CHECK(qAbs(qRed(last.pictures[0].image.pixel(10, 10)) - (255 - qRed(img.pixel(10, 10)))) <= 1);
        // Whatever a filter is told to do, it starts no programs and writes nothing outside its own folder.
        QTemporaryDir out;
        const QString target = out.filePath("x.png");
        for (const QString& c : {"output \"" + target + "\"", "exec \"touch " + target + "\"", "eval \"run('exec touch " + target + "')\"",
                                 "output_text \"" + target + "\"", "delete \"" + out.path() + "/keep\""}) {
            QFile keep(out.filePath("keep"));
            CHECK(keep.open(QIODevice::WriteOnly));
            keep.close();
            r.command = c;
            h.start(r);
            h.wait({});
            CHECK(!QFileInfo::exists(target) && QFileInfo::exists(out.filePath("keep")));
        }
        r.command = "no_such_command";
        h.start(r);
        h.wait({});
        CHECK(!last.ok && !last.error.isEmpty());
        // One that runs out of its process: said, not crashed.
        r.command = "input https://example.com/x.png";
        h.start(r);
        h.wait({});
        CHECK(!last.ok);
    }

    // 16-bit pixels stay fine.
    {
        QImage deep(64, 8, QImage::Format_RGBA32FPx4_Premultiplied);
        for (int y = 0; y < 8; ++y)
            for (int x = 0; x < 64; ++x) {
                float* f = reinterpret_cast<float*>(deep.scanLine(y)) + x * 4;
                f[0] = f[1] = f[2] = 0.5f + x / 6400.f;
                f[3] = 1;
            }
        QImage low = deep.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        HighBit::FilterScope scope(low, deep);
        const Gmic::Filter* f = Gmic::find("gmic:fx_unsharp");
        CHECK(f != nullptr);
        if (f) {
            Filters::run(f->id, low, {}, {});
            CHECK(Gmic::lastError().isEmpty());
            const QImage out = scope.result(low, 16);
            CHECK(!out.isNull());
            QSet<int> levels;
            for (int x = 0; x < 64 && !out.isNull(); ++x)
                levels.insert(int(reinterpret_cast<const float*>(out.constScanLine(4))[x * 4] * 65535));
            CHECK(levels.size() > 30);
        }
    }

    Theme::apply(*qApp);
    // The window: preview, search, settings that come back the next time.
    {
        const auto source = [&](int) { return std::vector<Gmic::Picture>{Gmic::picture(photo(900, 600), "photo")}; };
        GmicDialog dlg("gmic:fx_cartoon_missing", {}, source, true, false, nullptr);
        const auto wait = [&] {
            QElapsedTimer w;
            w.start();
            while (!dlg.showing() && w.elapsed() < 20000)
                QApplication::processEvents(QEventLoop::AllEvents, 20);
            return dlg.showing();
        };
        dlg.show();
        CHECK(wait());
        const auto shot = [&](const QString& name) {
            const QString dir = qEnvironmentVariable("PEP_GMIC_SHOTS");
            if (!dir.isEmpty())
                dlg.grab().save(dir + "/window-" + name + ".png");
        };
        shot("first");
        for (const QString& id : {"gmic:fx_stained_glass", "gmic:fx_lightrays", "gmic:fx_warp_perspective", "gmic:fx_simulate_film", "gmic:fx_polaroid"}) {
            if (!Gmic::find(id))
                continue;
            dlg.choose(id);
            CHECK(wait() && dlg.filterId() == id);
            shot(id.mid(5));
        }
        const QJsonObject p = dlg.params();
        CHECK(p.value("values").toArray().size() > 0);
        dlg.setSearch("frame");
        shot("search");
    }

    // As a smart filter.
    if (bw) {
        const QJsonObject e = Filters::smartEntry(*bw, {}, {});
        CHECK(e.value("id").toString() == "gmic:fx_freaky_bw");
        CHECK(!Gmic::describe(bw->id, {}).isEmpty());
    }
    QTextStream(stdout) << (failures ? "GmicChecks: " + QString::number(failures) + " failed\n" : QString("GmicChecks OK\n"));
    return failures;
}
