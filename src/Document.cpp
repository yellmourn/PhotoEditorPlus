#include "Document.h"

#include <QFileInfo>
#include <QImageReader>
#include <QImageWriter>
#include <QPainter>

Document::Document(const QImage& image, QObject* parent)
    : QObject(parent)
    , m_image(image.convertToFormat(QImage::Format_ARGB32_Premultiplied))
{
    if (image.dotsPerMeterX() > 0)
        m_dpi = image.dotsPerMeterX() * 0.0254;
}

Document* Document::createBlank(int width, int height, const QColor& fill, double dpi,
                                const QString& name, QObject* parent)
{
    QImage img(width, height, QImage::Format_ARGB32_Premultiplied);
    if (img.isNull())
        return nullptr;
    img.fill(fill);
    const int dpm = qRound(dpi / 0.0254);
    img.setDotsPerMeterX(dpm);
    img.setDotsPerMeterY(dpm);
    auto* doc = new Document(img, parent);
    doc->m_dpi = dpi;
    doc->m_untitledName = name;
    return doc;
}

Document* Document::load(const QString& path, QString* errorMessage, QObject* parent)
{
    QImageReader reader(path);
    reader.setAutoTransform(true); // respect camera EXIF orientation
    reader.setAllocationLimit(4096); // MB; allow very large photos
    const QImage img = reader.read();
    if (img.isNull()) {
        if (errorMessage)
            *errorMessage = reader.errorString();
        return nullptr;
    }
    auto* doc = new Document(img, parent);
    doc->m_filePath = QFileInfo(path).absoluteFilePath();
    return doc;
}

bool Document::save(const QString& path, int jpegQuality, QString* errorMessage)
{
    const QString suffix = QFileInfo(path).suffix().toLower();
    QImageWriter writer(path);
    QImage out = m_image;

    if (suffix == "jpg" || suffix == "jpeg") {
        // JPEG has no transparency: flatten onto white like other editors do.
        QImage flat(m_image.size(), QImage::Format_RGB32);
        flat.fill(Qt::white);
        QPainter p(&flat);
        p.drawImage(0, 0, m_image);
        p.end();
        out = flat;
        writer.setQuality(jpegQuality);
        writer.setOptimizedWrite(true);
        writer.setProgressiveScanWrite(true);
    } else if (suffix == "png") {
        out = m_image.convertToFormat(QImage::Format_ARGB32);
        writer.setCompression(6);
    }

    const int dpm = qRound(m_dpi / 0.0254);
    out.setDotsPerMeterX(dpm);
    out.setDotsPerMeterY(dpm);

    if (!writer.write(out)) {
        if (errorMessage)
            *errorMessage = writer.errorString();
        return false;
    }
    m_filePath = QFileInfo(path).absoluteFilePath();
    setModified(false);
    return true;
}

QString Document::displayName() const
{
    if (m_filePath.isEmpty())
        return m_untitledName.isEmpty() ? QStringLiteral("Untitled") : m_untitledName;
    return QFileInfo(m_filePath).fileName();
}

void Document::setModified(bool modified)
{
    if (m_modified == modified)
        return;
    m_modified = modified;
    emit modifiedChanged(modified);
}

QColor Document::sampleColor(int x, int y, int radius) const
{
    if (!m_image.rect().contains(x, y))
        return QColor();
    qint64 r = 0, g = 0, b = 0, a = 0, n = 0;
    for (int yy = y - radius; yy <= y + radius; ++yy) {
        for (int xx = x - radius; xx <= x + radius; ++xx) {
            if (!m_image.rect().contains(xx, yy))
                continue;
            const QColor c = m_image.pixelColor(xx, yy); // un-premultiplied
            r += c.red(); g += c.green(); b += c.blue(); a += c.alpha();
            ++n;
        }
    }
    if (n == 0)
        return QColor();
    return QColor(int(r / n), int(g / n), int(b / n), int(a / n));
}
