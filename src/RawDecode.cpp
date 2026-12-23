#include "RawDecode.h"

#include <QDateTime>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#endif
#include <libraw/libraw.h>

#include <cstring>
#include <memory>

namespace RawDecode {

namespace {
QString errorText(int code)
{
    switch (code) {
    case LIBRAW_FILE_UNSUPPORTED: return "This camera's RAW format isn't supported yet.";
    case LIBRAW_UNSUFFICIENT_MEMORY: return "There isn't enough memory to open this RAW file.";
    case LIBRAW_DATA_ERROR: return "The RAW file is damaged.";
    case LIBRAW_IO_ERROR: return "The RAW file ends too early or could not be read.";
    default: return QString("The RAW file could not be decoded (%1).").arg(QString::fromLatin1(libraw_strerror(code)));
    }
}
} // namespace

QImage decode(const QByteArray& data, QString* why, QString* format, const Options& o)
{
    auto raw = std::make_unique<LibRaw>();
    auto fail = [&](int code) {
        if (why)
            *why = errorText(code);
        return QImage();
    };
    int rc = raw->open_buffer(data.constData(), size_t(data.size()));
    if (rc != LIBRAW_SUCCESS)
        return fail(rc);
    auto& p = raw->imgdata.params;
    p.output_bps = 16;
    p.output_color = 1; // sRGB
    p.use_camera_wb = o.cameraWhiteBalance ? 1 : 0;
    p.use_auto_wb = o.cameraWhiteBalance ? 0 : 1;
    p.highlight = o.highlights;
    p.no_auto_bright = o.autoBright ? 0 : 1;
    p.half_size = o.halfSize ? 1 : 0;
    p.user_qual = 3; // AHD demosaic
    // sRGB tone curve (the default gamma settings are BT.709-like)
    p.gamm[0] = 1 / 2.4;
    p.gamm[1] = 12.92;
    rc = raw->unpack();
    if (rc != LIBRAW_SUCCESS)
        return fail(rc);
    rc = raw->dcraw_process();
    if (rc != LIBRAW_SUCCESS)
        return fail(rc);
    int err = 0;
    libraw_processed_image_t* mem = raw->dcraw_make_mem_image(&err);
    if (!mem)
        return fail(err ? err : LIBRAW_UNSPECIFIED_ERROR);
    std::unique_ptr<libraw_processed_image_t, void (*)(libraw_processed_image_t*)> guard(mem, LibRaw::dcraw_clear_mem);
    if (mem->type != LIBRAW_IMAGE_BITMAP || (mem->colors != 3 && mem->colors != 1)) {
        if (why)
            *why = "The RAW file decoded to an unexpected layout.";
        return {};
    }
    QImage img(mem->width, mem->height, QImage::Format_RGBX64);
    if (img.isNull()) {
        if (why)
            *why = "There isn't enough memory to open this RAW file.";
        return {};
    }
    const int c = mem->colors;
    const size_t rowBytes = size_t(mem->width) * c * (mem->bits / 8);
    for (int y = 0; y < mem->height; ++y) {
        const uchar* row = mem->data + rowBytes * y;
        QRgba64* out = reinterpret_cast<QRgba64*>(img.scanLine(y));
        for (int x = 0; x < mem->width; ++x) {
            quint16 v[3];
            for (int k = 0; k < 3; ++k) {
                const int ch = c == 1 ? 0 : k;
                if (mem->bits == 16) {
                    quint16 s;
                    std::memcpy(&s, row + (size_t(x) * c + ch) * 2, 2);
                    v[k] = s;
                } else {
                    v[k] = quint16(row[size_t(x) * c + ch] * 257);
                }
            }
            out[x] = qRgba64(v[0], v[1], v[2], 65535);
        }
    }
    if (format) {
        const auto& id = raw->imgdata.idata;
        *format = QString("Camera RAW (%1 %2)").arg(QString::fromLatin1(id.make), QString::fromLatin1(id.model)).trimmed();
    }
    return img;
}

QString cameraName(const QByteArray& data)
{
    auto raw = std::make_unique<LibRaw>();
    if (raw->open_buffer(data.constData(), size_t(data.size())) != LIBRAW_SUCCESS)
        return {};
    const auto& id = raw->imgdata.idata;
    return QString("%1 %2").arg(QString::fromLatin1(id.make), QString::fromLatin1(id.model)).trimmed();
}

LensInfo lensInfo(const QByteArray& data)
{
    LensInfo li;
    auto raw = std::make_unique<LibRaw>();
    if (raw->open_buffer(data.constData(), size_t(data.size())) != LIBRAW_SUCCESS)
        return li;
    const auto& id = raw->imgdata.idata;
    const auto& lens = raw->imgdata.lens;
    li.make = QString::fromLatin1(id.make).trimmed();
    li.model = QString::fromLatin1(id.model).trimmed();
    li.lens = QString::fromLatin1(lens.Lens).trimmed();
    if (li.lens.isEmpty())
        li.lens = QString::fromLatin1(lens.makernotes.Lens).trimmed();
    li.focal = raw->imgdata.other.focal_len;
    li.aperture = raw->imgdata.other.aperture;
    li.iso = raw->imgdata.other.iso_speed;
    li.exposure = raw->imgdata.other.shutter;
    if (raw->imgdata.other.timestamp > 0)
        li.taken = QDateTime::fromSecsSinceEpoch(raw->imgdata.other.timestamp).toString("yyyy:MM:dd HH:mm:ss");
    li.artist = QString::fromUtf8(raw->imgdata.other.artist).trimmed();
    li.focal35 = lens.FocalLengthIn35mmFormat > 0 ? double(lens.FocalLengthIn35mmFormat)
                                                  : double(lens.makernotes.FocalLengthIn35mmFormat);
    return li;
}

} // namespace RawDecode
