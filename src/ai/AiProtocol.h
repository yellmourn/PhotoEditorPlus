// Messages between the editor and PhotoEditorPlus.AIWorker over a local socket (a named pipe on
// Windows). A message = 4-byte little-endian JSON length, the JSON, then the binary blobs whose sizes
// the JSON lists in "blobs" (pixels travel this way, so nothing touches the disk).
#pragma once

#include <QByteArray>
#include <QIODevice>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QtEndian>

#include <cstring>

namespace AiProtocol {

struct Message {
    QJsonObject json;
    QList<QByteArray> blobs;
};

inline QByteArray encode(QJsonObject json, const QList<QByteArray>& blobs = {})
{
    QJsonArray sizes;
    for (const QByteArray& b : blobs)
        sizes.append(double(b.size()));
    if (!blobs.isEmpty())
        json["blobs"] = sizes;
    const QByteArray j = QJsonDocument(json).toJson(QJsonDocument::Compact);
    QByteArray out;
    qint64 total = 4 + j.size();
    for (const QByteArray& b : blobs)
        total += b.size();
    out.reserve(qsizetype(total));
    char len[4];
    qToLittleEndian<quint32>(quint32(j.size()), len);
    out.append(len, 4);
    out.append(j);
    for (const QByteArray& b : blobs)
        out.append(b);
    return out;
}

// Collects bytes and hands out whole messages.
class Reader {
public:
    void feed(const QByteArray& bytes) { m_buf.append(bytes); }
    bool next(Message& msg)
    {
        if (m_buf.size() < 4)
            return false;
        const quint32 jlen = qFromLittleEndian<quint32>(m_buf.constData());
        if (qint64(m_buf.size()) < 4 + qint64(jlen))
            return false;
        const QJsonObject json = QJsonDocument::fromJson(m_buf.mid(4, qsizetype(jlen))).object();
        qint64 need = 4 + qint64(jlen);
        const QJsonArray sizes = json.value("blobs").toArray();
        for (const QJsonValue& s : sizes)
            need += qint64(s.toDouble());
        if (qint64(m_buf.size()) < need)
            return false;
        msg.json = json;
        msg.blobs.clear();
        qint64 pos = 4 + qint64(jlen);
        for (const QJsonValue& s : sizes) {
            const qint64 n = qint64(s.toDouble());
            msg.blobs.push_back(m_buf.mid(qsizetype(pos), qsizetype(n)));
            pos += n;
        }
        m_buf.remove(0, qsizetype(need));
        return true;
    }

private:
    QByteArray m_buf;
};

// Pixels as tightly packed rows. fmt: "rgba8" (unpremultiplied), "gray8", "gray16".
inline QByteArray imageBlob(const QImage& src, QString* fmt)
{
    QImage img;
    int bpp = 4;
    if (src.format() == QImage::Format_Grayscale8) {
        img = src;
        bpp = 1;
        *fmt = "gray8";
    } else if (src.format() == QImage::Format_Grayscale16) {
        img = src;
        bpp = 2;
        *fmt = "gray16";
    } else {
        img = src.convertToFormat(QImage::Format_RGBA8888);
        *fmt = "rgba8";
    }
    const qsizetype rowBytes = qsizetype(img.width()) * bpp;
    QByteArray out(rowBytes * img.height(), Qt::Uninitialized);
    for (int y = 0; y < img.height(); ++y)
        memcpy(out.data() + rowBytes * y, img.constScanLine(y), size_t(rowBytes));
    return out;
}

inline QImage blobImage(const QByteArray& b, int w, int h, const QString& fmt)
{
    QImage::Format f = QImage::Format_RGBA8888;
    int bpp = 4;
    if (fmt == "gray8") {
        f = QImage::Format_Grayscale8;
        bpp = 1;
    } else if (fmt == "gray16") {
        f = QImage::Format_Grayscale16;
        bpp = 2;
    }
    const qsizetype rowBytes = qsizetype(w) * bpp;
    if (w <= 0 || h <= 0 || b.size() < rowBytes * h)
        return QImage();
    QImage img(w, h, f);
    for (int y = 0; y < h; ++y)
        memcpy(img.scanLine(y), b.constData() + rowBytes * y, size_t(rowBytes));
    return img;
}

} // namespace AiProtocol
