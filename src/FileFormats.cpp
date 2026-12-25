#include "FileFormats.h"

#include "BoxFormats.h"
#include "SafeFile.h"

#include <QFile>
#include <QImageWriter>
#include <QPageSize>
#include <QPainter>
#include <QPdfWriter>

namespace FileFormats {

QString Format::filter() const
{
    QStringList pats;
    for (const QString& e : exts)
        pats << "*." + e;
    return name + " (" + pats.join(' ') + ")";
}

const QList<Format>& writable()
{
    static const QList<Format> list = [] {
        QList<Format> l;
        const QList<QByteArray> qt = QImageWriter::supportedImageFormats();
        l.append({"Photoshop", "psd", {"psd"}, true});
        l.append({"Large Document Format", "psb", {"psb"}, true});
        l.append({"GIMP", "xcf", {"xcf"}, true});
        l.append({"PNG", "png", {"png"}, false});
        l.append({"JPEG", "jpg", {"jpg", "jpeg", "jpe"}, false});
        l.append({"GIF", "gif", {"gif"}, false});
        l.append({"BMP", "bmp", {"bmp"}, false});
        if (qt.contains("tiff"))
            l.append({"TIFF", "tif", {"tif", "tiff"}, false});
        if (qt.contains("webp"))
            l.append({"WebP", "webp", {"webp"}, false});
        if (BoxFormats::canWrite()) {
            l.append({"AVIF", "avif", {"avif"}, false});
            l.append({"HEIC", "heic", {"heic", "heif"}, false});
            l.append({"JPEG XL", "jxl", {"jxl"}, false});
        }
        l.append({"JPEG 2000", "jp2", {"jp2"}, false});
        l.append({"Targa", "tga", {"tga"}, false});
        l.append({"Photoshop PDF", "pdf", {"pdf"}, false});
        l.append({"OpenEXR", "exr", {"exr"}, false});
        l.append({"Radiance HDR", "hdr", {"hdr"}, false});
        l.append({"Portable Float Map", "pfm", {"pfm"}, false});
        if (qt.contains("ico"))
            l.append({"Icon", "ico", {"ico"}, false});
        if (qt.contains("ppm"))
            l.append({"Portable Bit Map", "ppm", {"ppm", "pgm", "pbm"}, false});
        return l;
    }();
    return list;
}

const Format* byFilter(const QString& filter)
{
    for (const Format& f : writable())
        if (f.filter() == filter)
            return &f;
    return nullptr;
}

const Format* bySuffix(const QString& suffix)
{
    const QString s = suffix.toLower();
    for (const Format& f : writable())
        if (f.exts.contains(s))
            return &f;
    return nullptr;
}

bool keepsLayers(const QString& suffix)
{
    const Format* f = bySuffix(suffix);
    return f && f->layers;
}

bool canWrite(const QString& suffix)
{
    return bySuffix(suffix) != nullptr;
}

bool writeTga(const QImage& src, const QString& path, QString* error)
{
    const QImage img = src.convertToFormat(QImage::Format_ARGB32);
    QByteArray o;
    const char header[18] = {0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                             char(img.width() & 0xff), char(img.width() >> 8), char(img.height() & 0xff), char(img.height() >> 8),
                             32, 0x28}; // 32 bits, 8 alpha bits, rows top to bottom
    o.append(header, 18);
    o.reserve(18 + img.width() * img.height() * 4 + 26);
    for (int y = 0; y < img.height(); ++y) {
        const QRgb* l = reinterpret_cast<const QRgb*>(img.constScanLine(y));
        for (int x = 0; x < img.width(); ++x) {
            o.append(char(qBlue(l[x])));
            o.append(char(qGreen(l[x])));
            o.append(char(qRed(l[x])));
            o.append(char(qAlpha(l[x])));
        }
    }
    o.append(QByteArray(8, '\0'));
    o.append("TRUEVISION-XFILE.", 18);
    return SafeFile::write(path, o, error);
}

static bool pdfInto(const QImage& img, double dpi, const QString& path, QString* error)
{
    QPdfWriter pdf(path);
    if (dpi <= 0)
        dpi = 72;
    pdf.setResolution(int(std::lround(dpi)));
    pdf.setPageSize(QPageSize(QSizeF(img.width() / dpi * 72.0, img.height() / dpi * 72.0), QPageSize::Point));
    pdf.setPageMargins(QMarginsF(0, 0, 0, 0));
    pdf.setCreator("PhotoEditorPlus");
    QPainter p;
    if (!p.begin(&pdf)) {
        if (error)
            *error = "Couldn't create the PDF file.";
        return false;
    }
    p.drawImage(QRect(0, 0, img.width(), img.height()), img);
    p.end();
    return true;
}

bool writePdf(const QImage& img, double dpi, const QString& path, QString* error)
{
    return SafeFile::replace(path, [&](const QString& file) { return pdfInto(img, dpi, file, error); }, error);
}

QImage forIcon(const QImage& img)
{
    if (img.width() <= 256 && img.height() <= 256)
        return img;
    return img.scaled(256, 256, Qt::KeepAspectRatio, Qt::SmoothTransformation);
}

} // namespace FileFormats
