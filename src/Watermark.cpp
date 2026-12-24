#include "Watermark.h"

#include <QColorSpace>
#include <QFontMetricsF>
#include <QJsonDocument>
#include <QMutex>
#include <QPainter>
#include <QPainterPath>
#include <QSettings>

#include <algorithm>
#include <cmath>

namespace Watermark {

QJsonObject settings() { return QJsonDocument::fromJson(QSettings().value("watermark/settings").toByteArray()).object(); }
void setSettings(const QJsonObject& s) { QSettings().setValue("watermark/settings", QJsonDocument(s).toJson(QJsonDocument::Compact)); }
bool onExports() { return settings().value("auto").toBool(); }

QImage alone(const QSize& size, const QJsonObject& s)
{
    QImage out(size, QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    // One mark, drawn upright on a picture of its own.
    const double across = std::max(8.0, size.width() * std::clamp(s.value("size").toDouble(30), 1.0, 100.0) / 100);
    QImage mark;
    const bool shadow = s.value("shadow").toBool(true);
    if (s.value("kind").toInt() == 1) {
        const QImage logo = QImage::fromData(QByteArray::fromBase64(s.value("picture").toString().toLatin1()));
        if (logo.isNull())
            return out;
        const int w = std::max(1, int(across));
        const int h = std::max(1, int(std::lround(double(w) * logo.height() / logo.width())));
        const int pad = shadow ? std::max(2, w / 40) : 0;
        mark = QImage(w + 2 * pad, h + 2 * pad, QImage::Format_ARGB32_Premultiplied);
        mark.fill(Qt::transparent);
        const QImage scaled = logo.convertToFormat(QImage::Format_ARGB32_Premultiplied).scaled(w, h, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        QPainter p(&mark);
        if (shadow) {
            QImage dark = scaled;
            QPainter q(&dark);
            q.setCompositionMode(QPainter::CompositionMode_SourceIn);
            q.fillRect(dark.rect(), QColor(0, 0, 0, 40));
            q.end();
            for (int i = 0; i < 8; ++i)
                p.drawImage(QPointF(pad + std::cos(i * 0.7854) * pad * 0.5, pad + pad * 0.3 + std::sin(i * 0.7854) * pad * 0.5), dark);
        }
        p.drawImage(pad, pad, scaled);
    } else {
        const QString text = s.value("text").toString().trimmed();
        if (text.isEmpty())
            return out;
        QFont f(s.value("font").toString());
        f.setBold(s.value("bold").toBool());
        f.setPixelSize(200);
        const QStringList lines = text.split('\n');
        const QFontMetricsF fm(f);
        QPainterPath path;
        double wide = 1;
        for (const QString& l : lines)
            wide = std::max(wide, fm.horizontalAdvance(l));
        for (int i = 0; i < lines.size(); ++i)
            path.addText((wide - fm.horizontalAdvance(lines[i])) / 2, fm.ascent() + i * fm.lineSpacing(), f, lines[i]);
        const QRectF b = path.boundingRect();
        const double k = across / std::max(1.0, b.width());
        const double pad = shadow ? std::max(2.0, b.height() * k / lines.size() * 0.12) : 1;
        mark = QImage(int(std::ceil(b.width() * k + 2 * pad)), int(std::ceil(b.height() * k + 2 * pad)), QImage::Format_ARGB32_Premultiplied);
        mark.fill(Qt::transparent);
        QPainter p(&mark);
        p.setRenderHint(QPainter::Antialiasing);
        p.translate(pad, pad);
        p.scale(k, k);
        p.translate(-b.topLeft());
        if (shadow) {
            p.save();
            p.translate(0, pad * 0.35 / k);
            for (int i = 3; i > 0; --i)
                p.strokePath(path, QPen(QColor(0, 0, 0, 45), pad / k * 0.5 * i, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p.restore();
        }
        const QColor c(s.value("color").toString("#ffffff"));
        p.fillPath(path, c.isValid() ? c : QColor(Qt::white));
    }
    const double angle = s.value("angle").toDouble();
    QPainter p(&out);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    p.setOpacity(std::clamp(s.value("opacity").toDouble(50), 0.0, 100.0) / 100);
    const QRectF turned = QTransform().rotate(angle).mapRect(QRectF(0, 0, mark.width(), mark.height()));
    auto draw = [&](const QPointF& c) {
        p.save();
        p.translate(c);
        p.rotate(angle);
        p.drawImage(QPointF(-mark.width() / 2.0, -mark.height() / 2.0), mark);
        p.restore();
    };
    const int place = s.value("place").toInt(8);
    if (place >= 9) {
        const double stepX = mark.width() * 1.35, stepY = std::max(mark.height() * 2.2, mark.width() * 0.45);
        p.translate(size.width() / 2.0, size.height() / 2.0);
        p.rotate(angle);
        const double reach = std::hypot(size.width(), size.height()) / 2 + mark.width();
        int row = int(-reach / stepY);
        for (double y = row * stepY; y < reach; y += stepY, ++row)
            for (double x = -std::ceil(reach / stepX) * stepX + (row & 1 ? stepX / 2 : 0); x < reach; x += stepX)
                p.drawImage(QPointF(x - mark.width() / 2.0, y - mark.height() / 2.0), mark);
        return out;
    }
    const double m = std::min(size.width(), size.height()) * std::clamp(s.value("margin").toDouble(3), 0.0, 40.0) / 100;
    const double w = turned.width() / 2 + m, h = turned.height() / 2 + m;
    const double xs[3] = {w, size.width() / 2.0, size.width() - w}, ys[3] = {h, size.height() / 2.0, size.height() - h};
    draw({xs[place % 3], ys[place / 3]});
    return out;
}

QImage apply(const QImage& img, const QJsonObject& s)
{
    if (img.isNull())
        return img;
    QImage out = img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    QPainter p(&out);
    p.drawImage(0, 0, alone(img.size(), s));
    p.end();
    out.setDotsPerMeterX(img.dotsPerMeterX());
    out.setDotsPerMeterY(img.dotsPerMeterY());
    out.setColorSpace(img.colorSpace());
    return out;
}

} // namespace Watermark
