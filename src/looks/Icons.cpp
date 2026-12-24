#include "looks/Icons.h"

#include "looks/Look.h"
#include "UiStyle.h"

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QIconEngine>
#include <QPainter>
#include <QPixmap>
#include <QRegularExpression>
#include <QSvgRenderer>

#include <algorithm>
#include <memory>

namespace Icons {

namespace {

QHash<QString, std::shared_ptr<QSvgRenderer>>& cache()
{
    static QHash<QString, std::shared_ptr<QSvgRenderer>> c;
    return c;
}

const char* folder()
{
    switch (Look::style()) {
    case UiStyle::Gimp: return "gimp";
    case UiStyle::Krita: return "krita";
    case UiStyle::Affinity: return "affinity";
    case UiStyle::PaintNet: return "paintnet";
    default: return nullptr;
    }
}

std::shared_ptr<QSvgRenderer> renderer(const QString& path, const QColor& single = {})
{
    const QString key = path + (single.isValid() ? single.name() : QString());
    auto& r = cache()[key];
    if (r)
        return r;
    QString file = path;
    bool own = false;
    if (const char* f = folder()) {
        const QString mine = QString(":/looks/%1/%2").arg(f, QFileInfo(path).fileName());
        if (QFile::exists(mine)) {
            file = mine;
            own = true;
        }
    }
    QFile in(file);
    if (!in.open(QIODevice::ReadOnly))
        return nullptr;
    QString svg = QString::fromUtf8(in.readAll());
    if (single.isValid()) {
        static const QRegularExpression hex("#([0-9a-fA-F]{6}|[0-9a-fA-F]{3})\\b");
        svg.replace(hex, single.name());
    } else if (!own && !Look::standard()) {
        // Black and white can be part of the picture (fills); the grays belong to the look.
        static const QRegularExpression light("#(d4d4d4|c8c8c8|d0d0d0|b8b8b8|e8e8e8|f0f0f0)\\b", QRegularExpression::CaseInsensitiveOption);
        svg.replace(light, Look::light() ? "#4a4a4a" : Look::style() == UiStyle::Krita ? "#d2d2d2" : "#dcdcdc");
        if (Look::style() == UiStyle::Gimp || Look::style() == UiStyle::Krita) { // bolder pictures there
            static const QRegularExpression pen("stroke-width=\"([0-9.]+)\"");
            const double k = Look::style() == UiStyle::Gimp ? 1.35 : 1.2;
            QString bold;
            qsizetype at = 0;
            for (auto it = pen.globalMatch(svg); it.hasNext();) {
                const auto m = it.next();
                bold += svg.mid(at, m.capturedStart(1) - at) + QString::number(m.captured(1).toDouble() * k);
                at = m.capturedEnd(1);
            }
            svg = bold + svg.mid(at);
        }
    }
    r = std::make_shared<QSvgRenderer>(svg.toUtf8());
    r->setAspectRatioMode(Qt::KeepAspectRatio);
    return r;
}

class Engine : public QIconEngine
{
public:
    explicit Engine(const QString& path) : m_path(path) {}

    void paint(QPainter* p, const QRect& rect, QIcon::Mode mode, QIcon::State) override
    {
        const auto r = renderer(m_path);
        if (!r)
            return;
        p->save();
        if (mode == QIcon::Disabled)
            p->setOpacity(p->opacity() * 0.38);
        p->setRenderHint(QPainter::Antialiasing);
        r->render(p, QRectF(rect));
        p->restore();
    }
    QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State state) override
    {
        QPixmap pm(size);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        paint(&p, QRect(QPoint(), size), mode, state);
        return pm;
    }
    QPixmap scaledPixmap(const QSize& size, QIcon::Mode mode, QIcon::State state, qreal) override { return pixmap(size, mode, state); }
    QSize actualSize(const QSize& size, QIcon::Mode, QIcon::State) override { return size; }
    QIconEngine* clone() const override { return new Engine(*this); }
    QString key() const override { return "pep"; }

private:
    QString m_path;
};

class DrawnEngine : public QIconEngine
{
public:
    DrawnEngine(int size, std::function<void(QPainter&, const QColor&)> draw) : m_size(size), m_draw(std::move(draw)) {}

    void paint(QPainter* p, const QRect& rect, QIcon::Mode mode, QIcon::State) override
    {
        const double k = std::min(rect.width(), rect.height()) / double(m_size);
        const QColor line = Look::ui(QColor(0xd0, 0xd0, 0xd0));
        p->save();
        if (mode == QIcon::Disabled)
            p->setOpacity(p->opacity() * 0.38);
        p->setRenderHint(QPainter::Antialiasing);
        p->translate(rect.x() + (rect.width() - m_size * k) / 2, rect.y() + (rect.height() - m_size * k) / 2);
        p->scale(k, k);
        p->setPen(QPen(line, 1.2));
        m_draw(*p, line);
        p->restore();
    }
    QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State state) override
    {
        QPixmap pm(size);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        paint(&p, QRect(QPoint(), size), mode, state);
        return pm;
    }
    QPixmap scaledPixmap(const QSize& size, QIcon::Mode mode, QIcon::State state, qreal) override { return pixmap(size, mode, state); }
    QSize actualSize(const QSize& size, QIcon::Mode, QIcon::State) override { return size; }
    QIconEngine* clone() const override { return new DrawnEngine(*this); }
    QString key() const override { return "pepDrawn"; }

private:
    int m_size;
    std::function<void(QPainter&, const QColor&)> m_draw;
};

} // namespace

QIcon drawn(int size, const std::function<void(QPainter&, const QColor&)>& draw) { return QIcon(new DrawnEngine(size, draw)); }

QIcon get(const QString& path)
{
    if (path.isEmpty())
        return {};
    if (!path.endsWith(".svg"))
        return QIcon(path);
    return QIcon(new Engine(path));
}

QIcon named(const QString& name) { return get(QString(":/icons/%1.svg").arg(name)); }

QPixmap pixmap(const QString& name, int size, qreal dpr, const QColor& color)
{
    QPixmap pm(QSize(size, size) * dpr);
    pm.fill(Qt::transparent);
    if (const auto r = renderer(QString(":/icons/%1.svg").arg(name), color)) {
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing);
        r->render(&p, QRectF(pm.rect()));
    }
    pm.setDevicePixelRatio(dpr);
    return pm;
}

void forget() { cache().clear(); }

} // namespace Icons
