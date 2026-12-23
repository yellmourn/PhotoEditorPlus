// Checks for photo information in saved files, HEIC / AVIF / JPEG XL and the OpenEXR kinds.
#include "BoxFormats.h"
#include "Document.h"
#include "ExifData.h"
#include "HdrFormats.h"
#include "HighBit.h"
#include "Layer.h"
#include "PhotoInfo.h"
#include "ColorProfiles.h"
#include "FileFormats.h"
#include "dialogs/FileInfoDialog.h"

#include <QApplication>
#include <QColorSpace>
#include <QDir>
#include <QImage>
#include <QImageWriter>
#include <QPainter>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTextStream>

#include <cmath>
#include <memory>

namespace {

int s_failures = 0;
QTextStream out(stdout);

#define CHECK(cond)                                                                                     \
    do {                                                                                                \
        if (!(cond)) {                                                                                  \
            ++s_failures;                                                                               \
            out << "FAIL FileChecks line " << __LINE__ << ": " #cond << Qt::endl;                        \
        }                                                                                               \
    } while (0)

QImage photo(int w, int h, bool clear)
{
    QImage img(w, h, QImage::Format_ARGB32);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            img.setPixel(x, y, qRgba(x * 255 / w, y * 255 / h, 128 + int(60 * std::sin(x * 0.1) * std::cos(y * 0.07)), clear ? 255 - x * 200 / w : 255));
    return img;
}

double difference(const QImage& a, const QImage& b)
{
    if (a.size() != b.size())
        return 999;
    const QImage p = a.convertToFormat(QImage::Format_ARGB32), q = b.convertToFormat(QImage::Format_ARGB32);
    double s = 0;
    for (int y = 0; y < p.height(); ++y)
        for (int x = 0; x < p.width(); ++x) {
            const QRgb c = p.pixel(x, y), d = q.pixel(x, y);
            s += std::abs(qRed(c) - qRed(d)) + std::abs(qGreen(c) - qGreen(d)) + std::abs(qBlue(c) - qBlue(d)) + std::abs(qAlpha(c) - qAlpha(d));
        }
    return s / p.width() / p.height() / 4;
}

std::vector<PsdKeep::Resource> cameraNotes()
{
    ExifData::Block b;
    b.setText(b.main, 271, "Acme");
    b.setText(b.main, 272, "Acme Click 5");
    b.setText(b.exif, 0x9003, "2024:05:01 12:30:00");
    b.setText(b.exif, 0xa434, "35mm f/2");
    b.setRational(b.exif, 0x829a, 1.0 / 250);
    b.setRational(b.exif, 0x829d, 2.8);
    b.setNumber(b.exif, 0x8827, 400);
    b.setNumber(b.exif, 0xa002, 9999);
    b.setText(b.gps, 1, "N");
    return {{PhotoInfo::kExif, {}, ExifData::build(b)}};
}

QString value(const std::vector<PsdKeep::Resource>& info, const QString& key)
{
    for (const auto& [k, v] : ExifData::describe(PhotoInfo::exif(info)))
        if (k == key)
            return v;
    return {};
}

void information()
{
    PhotoInfo::Details d;
    d.title = "Harbour <at> dusk & more";
    d.author = QString::fromUtf8("J\xc3\xb8rgen \xe5\xb1\xb1");
    d.description = "Two\nlines";
    d.keywords = {"sea", "boats"};
    d.notice = "(c) 2026";
    d.url = "https://example.com";
    d.city = "Bergen";
    d.country = "Norway";
    d.copyright = 1;
    d.rating = 4;
    const auto info = PhotoInfo::withDetails(cameraNotes(), d);
    CHECK(PhotoInfo::details(info) == d);
    CHECK(value(info, "Exposure") == "1/250 s" && value(info, "Aperture") == "f/2.8" && value(info, "ISO") == "400");
    CHECK(value(info, "Camera") == "Acme Click 5" && value(info, "Date taken") == "2024-05-01 12:30:00");
    // The older forms alone say the same where they can.
    auto older = info;
    older.erase(std::remove_if(older.begin(), older.end(), [](const auto& r) { return r.id == PhotoInfo::kXmp; }), older.end());
    PhotoInfo::Details o = PhotoInfo::details(older), want = d;
    want.rating = 0;
    CHECK(o == want);
    // Changing them again replaces, and the old words are gone from every form.
    PhotoInfo::Details e = d;
    e.author = "Someone Else";
    e.keywords = {"one"};
    const auto again = PhotoInfo::withDetails(info, e);
    CHECK(PhotoInfo::details(again) == e);
    for (const auto& r : again)
        CHECK(!r.data.contains(d.author.toUtf8()) && !r.data.contains("boats"));
    CHECK(value(again, "Lens") == "35mm f/2");
    // XMP from other programs: their own entries stay.
    const QByteArray foreign = "<?xpacket begin='' id='x'?><x:xmpmeta xmlns:x='adobe:ns:meta/'><rdf:RDF xmlns:rdf='http://www.w3.org/1999/02/22-rdf-syntax-ns#'>"
                               "<rdf:Description rdf:about='' xmlns:crs='http://ns.adobe.com/camera-raw-settings/1.0/' xmlns:xmp='http://ns.adobe.com/xap/1.0/'"
                               " xmlns:dc='http://purl.org/dc/elements/1.1/' xmlns:exif='http://ns.adobe.com/exif/1.0/' exif:GPSLatitude='1' crs:Exposure2012='+0.5' xmp:Rating='2'>"
                               "<dc:subject><rdf:Bag><rdf:li>a</rdf:li><rdf:li>b</rdf:li></rdf:Bag></dc:subject></rdf:Description></rdf:RDF></x:xmpmeta><?xpacket end='w'?>";
    std::vector<PsdKeep::Resource> f{{PhotoInfo::kXmp, {}, foreign}};
    CHECK(PhotoInfo::details(f).rating == 2 && PhotoInfo::details(f).keywords == QStringList({"a", "b"}));
    f = PhotoInfo::withDetails(f, d);
    CHECK(PhotoInfo::details(f) == d && PhotoInfo::xmp(f).contains("Exposure2012") && PhotoInfo::xmp(f).contains("GPSLatitude"));
    const auto away = PhotoInfo::withoutLocation(f);
    CHECK(!PhotoInfo::xmp(away).contains("GPS") && !PhotoInfo::xmp(away).contains("Bergen") && PhotoInfo::details(away).author == d.author);
    CHECK(ExifData::parse(PhotoInfo::exif(PhotoInfo::withoutLocation(info))).gps.empty() && value(PhotoInfo::withoutLocation(info), "ISO") == "400");
    const auto web = PhotoInfo::copyrightOnly(info);
    CHECK(PhotoInfo::details(web).author == d.author && PhotoInfo::details(web).title.isEmpty() && value(web, "Camera").isEmpty());

    // Through every kind of file, saved by the app and opened again.
    QTemporaryDir dir;
    QStringList kinds{"jpg", "png", "psd"};
    for (const char* k : {"tif", "webp"})
        if (FileFormats::canWrite(k))
            kinds << k;
        else
            out << "note: no " << k << " writer here" << Qt::endl;
    if (BoxFormats::canWrite())
        kinds << "heic" << "avif" << "jxl";
    for (const QString& k : kinds) {
        Document doc(photo(121, 80, false).convertToFormat(QImage::Format_RGB32));
        auto keep = std::make_shared<PsdKeep>();
        keep->resources = info;
        keep->docSize = doc.size();
        doc.root()->psdKeep = keep;
        const QString path = dir.filePath("a." + k);
        QString why;
        CHECK(doc.save(path, 95, &why));
        const auto back = k == "psd" ? std::vector<PsdKeep::Resource>() : PhotoInfo::read(path);
        if (k != "psd") {
            const bool same = PhotoInfo::details(back) == d;
            CHECK(same);
            CHECK(value(back, "Exposure") == "1/250 s" && value(back, "Lens") == "35mm f/2");
            const ExifData::Block b = ExifData::parse(PhotoInfo::exif(back));
            CHECK(int(b.number(b.exif, 0xa002)) == 121 && b.text(b.gps, 1) == "N");
            if (!same || !why.isEmpty())
                out << "   in " << k << ": " << why << Qt::endl;
        }
        if (k == "heic")
            continue; // (only Windows builds can open these)
        std::unique_ptr<Document> r(Document::load(path, &why));
        CHECK(r && r->size() == QSize(121, 80) && difference(r->composite8(), doc.composite8()) < 4);
        CHECK(r && r->root()->psdKeep && PhotoInfo::details(r->root()->psdKeep->resources) == d);
        if (!r)
            out << "   " << k << ": " << why << Qt::endl;
    }
    // The window: nothing touched = nothing changed.
    {
        FileInfoDialog w(info, "x");
        const auto same = w.result();
        CHECK(same.size() == info.size() && std::equal(same.begin(), same.end(), info.begin(), [](const auto& a, const auto& b) { return a.data == b.data; }));
        for (QPushButton* b : w.findChildren<QPushButton*>())
            if (b->text() == "Remove Everything")
                b->click();
        CHECK(w.result().empty());
    }
    // Damaged notes are never trouble.
    for (const auto& r : info)
        for (int cut = 0; cut < r.data.size(); cut += 3) {
            QByteArray bad = r.data.left(cut) + QByteArray(8, char(0xff)) + r.data.mid(cut + 8);
            const std::vector<PsdKeep::Resource> b{{r.id, {}, bad}};
            PhotoInfo::withDetails(PhotoInfo::withoutLocation(b), PhotoInfo::details(b));
            ExifData::describe(PhotoInfo::exif(b));
        }
}

void boxes()
{
    if (!BoxFormats::canWrite()) {
        out << "note: no FFmpeg, HEIC / AVIF / JPEG XL not checked" << Qt::endl;
        return;
    }
    const QString keep = qEnvironmentVariable("PEP_FILE_OUT"); // files for other programs to open
    for (const char* k : {"avif", "jxl", "heic"})
        for (const bool clear : {false, true})
            for (const bool deep : {false, true}) {
                const QImage img = clear ? photo(131, 67, true) : photo(131, 67, false).convertToFormat(QImage::Format_RGB32);
                const QImage src = deep ? img.convertToFormat(clear ? QImage::Format_RGBA64 : QImage::Format_RGBX64) : img;
                QByteArray d;
                QString why;
                const QList<ColorProfiles::Entry> rgb = ColorProfiles::list(ColorProfiles::Space::Rgb);
                const QByteArray icc = deep && rgb.size() > 1 ? ColorProfiles::data(rgb[1].key) : QByteArray();
                CHECK(BoxFormats::encode(src, k, 95, {icc, PhotoInfo::exif(cameraNotes()), "<x/>"}, &d, &why));
                if (!why.isEmpty())
                    out << k << ": " << why << Qt::endl;
                const BoxFormats::Extras x = BoxFormats::readExtras(d);
                CHECK(x.xmp == "<x/>" && x.exif == PhotoInfo::exif(cameraNotes()));
                if (QByteArray(k) != "jxl")
                    CHECK(x.icc == icc);
                if (!keep.isEmpty()) {
                    const QString name = QString("%1/%2%3.%4").arg(keep, clear ? "clear" : "solid", deep ? "16" : "8", k);
                    QFile f(name);
                    f.open(QIODevice::WriteOnly);
                    f.write(d);
                    img.save(QString("%1/%2.png").arg(keep, clear ? "clear" : "solid"));
                }
                if (QByteArray(k) != "jxl")
                    continue;
                QImage back = BoxFormats::decode(d, k, &why), want = img;
                if (!icc.isEmpty()) {
                    // The decoder may name the colours differently: compare how they look.
                    want.setColorSpace(QColorSpace::fromIccProfile(icc));
                    want.convertToColorSpace(QColorSpace::SRgb);
                    back.convertToColorSpace(QColorSpace::SRgb);
                }
                CHECK(difference(back, want) < 3);
                CHECK(BoxFormats::encode(src, k, 100, {}, &d, &why) && difference(BoxFormats::decode(d, k, &why), img) == 0);
                for (int cut = 0; cut < 300; cut += 7) // damaged headers
                    BoxFormats::readExtras(d.left(cut) + QByteArray(4, char(0xff)) + d.mid(cut + 4));
            }
}

// Every OpenEXR kind, made with the format's own library (OpenEXR 3.5), against the uncompressed file.
void openExr()
{
    const QDir dir(qEnvironmentVariable("PEP_EXR_DIR", QString(PEP_FIXTURES) + "/exr"));
    const QImage ref = HdrFormats::read(dir.filePath("none-float.exr"));
    CHECK(!ref.isNull());
    const auto loud = qInstallMessageHandler([](QtMsgType, const QMessageLogContext&, const QString&) {}); // (damaged files on purpose)
    int n = 0;
    for (const QString& name : dir.entryList({"*.exr"})) {
        QString why;
        const QImage img = HdrFormats::read(dir.filePath(name), &why);
        double worst = 1e9;
        if (img.size() == ref.size()) {
            worst = 0;
            for (int y = 0; y < img.height(); ++y) {
                const float *a = reinterpret_cast<const float*>(img.constScanLine(y)), *b = reinterpret_cast<const float*>(ref.constScanLine(y));
                for (int x = 0; x < img.width() * 4; ++x)
                    worst = std::max(worst, double(std::fabs(a[x] - b[x]) / (0.05f + std::fabs(b[x]))));
            }
        }
        const double limit = name.startsWith("b44") ? 0.6 : 0.002; // B44 throws detail away
        if (worst > limit)
            out << name << ": off by " << worst << " " << why << Qt::endl;
        CHECK(worst <= limit);
        ++n;
        // Damaged files are refused or come out damaged, nothing worse.
        QFile f(dir.filePath(name));
        f.open(QIODevice::ReadOnly);
        const QByteArray d = f.readAll();
        QTemporaryDir tmp;
        for (int k = 0; k < 40 && d.size() < 200000; ++k) {
            QByteArray bad = d;
            for (int j = 0; j < 6; ++j)
                bad[int((quint64(k) * 7919 + quint64(j) * 104729 + 300) % quint64(bad.size()))] = char(k * 37 + j);
            QFile g(tmp.filePath("bad.exr"));
            g.open(QIODevice::WriteOnly);
            g.write(k % 4 ? bad : d.left(d.size() * k / 40));
            g.close();
            HdrFormats::read(g.fileName(), &why);
        }
    }
    qInstallMessageHandler(loud);
    out << "OpenEXR kinds read: " << n << Qt::endl;
}

} // namespace

int fileChecks()
{
    s_failures = 0;
    information();
    boxes();
    openExr();
    out << "file checks done, " << s_failures << " failures" << Qt::endl;
    return s_failures;
}
