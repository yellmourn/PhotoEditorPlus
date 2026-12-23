#include "looks/LookWidgets.h"

#include "BrushLibrary.h"
#include "Document.h"
#include "Layer.h"
#include "looks/Look.h"

#include <QContextMenuEvent>
#include <QHelpEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScrollBar>
#include <QToolTip>

#include <algorithm>
#include <cmath>

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr int kStrip = 11; // height of one strip of shades

QColor hsv(double h, double s, double v) { return QColor::fromHsvF(float(std::clamp(h, 0.0, 0.99999)), float(std::clamp(s, 0.0, 1.0)), float(std::clamp(v, 0.0, 1.0))); }

// Weights of p in the triangle a b c.
void weights(const QPointF& p, const QPointF& a, const QPointF& b, const QPointF& c, double* wa, double* wb, double* wc)
{
    const double d = (b.y() - c.y()) * (a.x() - c.x()) + (c.x() - b.x()) * (a.y() - c.y());
    *wa = ((b.y() - c.y()) * (p.x() - c.x()) + (c.x() - b.x()) * (p.y() - c.y())) / d;
    *wb = ((c.y() - a.y()) * (p.x() - c.x()) + (a.x() - c.x()) * (p.y() - c.y())) / d;
    *wc = 1 - *wa - *wb;
}
} // namespace

// ------------------------------------------------------------------ ColorDial

ColorDial::ColorDial(QWidget* parent) : QWidget(parent)
{
    setMinimumSize(110, 110);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setCursor(Qt::CrossCursor);
}

void ColorDial::setKind(Kind k)
{
    m_kind = k;
    m_cache = {};
    update();
}

QColor ColorDial::color() const { return hsv(m_h, m_s, m_v); }

void ColorDial::setColor(const QColor& c)
{
    if (c.rgb() == color().rgb())
        return;
    if (c.hsvHueF() >= 0)
        m_h = c.hsvHueF();
    if (c.value() > 0)
        m_s = c.hsvSaturationF();
    m_v = c.valueF();
    update();
}

QRectF ColorDial::dial() const
{
    const int strips = m_kind == Triangle ? 3 * kStrip + 4 : 0;
    const double d = std::min(width() - 2, height() - 2 - strips);
    return QRectF((width() - d) / 2, 1, d, d);
}

double ColorDial::ringWidth() const { return m_kind == Turned ? dial().width() * 0.1 : std::max(8.0, dial().width() * 0.08); }

void ColorDial::corners(QPointF* hue, QPointF* white, QPointF* black) const
{
    const QPointF c = dial().center();
    const double r = dial().width() / 2 - ringWidth() - (m_kind == Turned ? 1 : 3);
    auto at = [&](double degrees) { return c + QPointF(std::cos(degrees * kPi / 180), -std::sin(degrees * kPi / 180)) * r; };
    if (m_kind == Turned) {
        *hue = at(0);
        *black = at(120);
        *white = at(240);
    } else {
        *black = at(90);
        *white = at(210);
        *hue = at(330);
    }
}

QRect ColorDial::stripRect(int i) const { return QRect(0, height() - (3 - i) * kStrip, width(), kStrip); }

// The strips: how strong, how bright, and both.
QColor ColorDial::stripColor(int i, double t) const
{
    switch (i) {
    case 0: return hsv(m_h, m_s, t);
    case 1: return hsv(m_h, t, std::max(m_v, t * 0.6));
    default: return hsv(m_h, m_s * (1 - t), m_v + (1 - m_v) * t);
    }
}

QImage ColorDial::draw(qreal dpr) const
{
    QImage img(size() * dpr, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    const QRectF d = dial();
    const QPointF c = d.center();
    const double R = d.width() / 2, r = R - ringWidth();
    QPointF ph, pw, pb;
    corners(&ph, &pw, &pb);
    const QColor full = hsv(m_h, 1, 1);
    for (int y = 0; y < int(std::min<double>(img.height(), (d.bottom() + 2) * dpr)); ++y) {
        auto* line = reinterpret_cast<QRgb*>(img.scanLine(y));
        for (int x = 0; x < img.width(); ++x) {
            const QPointF p((x + 0.5) / dpr, (y + 0.5) / dpr);
            const double dx = p.x() - c.x(), dy = p.y() - c.y(), dist = std::hypot(dx, dy);
            if (dist > R + 1)
                continue;
            QColor col;
            double alpha = 0;
            // Krita has red at the left and turns clockwise; the others have it at the right, counterclockwise.
            double hue = m_kind == Triangle ? std::atan2(dy, dx) / (2 * kPi) + 0.5 : m_kind == Turned ? std::atan2(-dy, dx) / (2 * kPi)
                                                                                                      : std::atan2(dy, dx) / (2 * kPi);
            hue -= std::floor(hue);
            if (m_kind == Turned)
                hue = hue <= 0 ? 0 : 1 - hue;
            if (m_kind == Disc) {
                hue = 1 - hue;
                alpha = std::clamp((R - dist) * dpr + 0.5, 0.0, 1.0);
                col = hsv(hue, dist / R, 1);
            } else if (dist >= r - 1) {
                alpha = std::clamp(std::min(R - dist, dist - r) * dpr + 0.5, 0.0, 1.0);
                col = hsv(hue, 1, 1);
            }
            if (m_kind != Disc && dist < r) {
                double a, b, w;
                weights(p, ph, pw, pb, &a, &w, &b);
                const double side = std::hypot(ph.x() - pw.x(), ph.y() - pw.y()) * 0.866 * dpr;
                const double in = std::min({a, w, b}) * side + 0.5;
                if (in > 0) {
                    a = std::max(a, 0.0);
                    w = std::max(w, 0.0);
                    const double sum = std::max(1e-6, a + w + std::max(b, 0.0));
                    a /= sum;
                    w /= sum;
                    col = QColor::fromRgbF(float(std::min(1.0, full.redF() * a + w)), float(std::min(1.0, full.greenF() * a + w)),
                                           float(std::min(1.0, full.blueF() * a + w)));
                    alpha = std::min(1.0, in);
                }
            }
            if (alpha <= 0)
                continue;
            col.setAlphaF(float(alpha));
            line[x] = qPremultiply(col.rgba());
        }
    }
    img.setDevicePixelRatio(dpr);
    return img;
}

void ColorDial::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    const qreal dpr = devicePixelRatioF();
    const double hue = m_kind == Disc ? 0 : m_h;
    if (m_cache.size() != size() * dpr || m_cacheHue != hue) {
        m_cache = draw(dpr);
        m_cacheHue = hue;
    }
    p.drawImage(0, 0, m_cache);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF d = dial();
    const QPointF c = d.center();
    const double R = d.width() / 2, mid = R - ringWidth() / 2;
    auto spot = [&p](const QPointF& at, double r) {
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(Qt::black, 2.6));
        p.drawEllipse(at, r, r);
        p.setPen(QPen(Qt::white, 1.2));
        p.drawEllipse(at, r, r);
    };
    if (m_kind == Disc) {
        const double a = 2 * kPi * (1 - m_h);
        spot(c + QPointF(std::cos(a), std::sin(a)) * R * m_s, 3.8);
        return;
    }
    QPointF ph, pw, pb;
    corners(&ph, &pw, &pb);
    const QPointF at = ph * (m_s * m_v) + pw * ((1 - m_s) * m_v) + pb * (1 - m_v);
    if (m_kind == Turned) {
        const double a = 2 * kPi * m_h;
        spot(c + QPointF(std::cos(a), std::sin(a)) * mid, 5);
        spot(at, 5);
        return;
    }
    const double a = 2 * kPi * (m_h - 0.5);
    const QPointF dir(std::cos(a), std::sin(a));
    p.setPen(QPen(QColor(0x30, 0x30, 0x30), 3));
    p.drawLine(c + dir * (R - ringWidth()), c + dir * R);
    p.setPen(QPen(Qt::white, 1.2));
    p.drawLine(c + dir * (R - ringWidth()), c + dir * R);
    spot(at, 4);
    // The strips.
    p.setRenderHint(QPainter::Antialiasing, false);
    for (int i = 0; i < 3; ++i) {
        const QRect r = stripRect(i);
        QLinearGradient g(r.topLeft(), r.topRight());
        for (int k = 0; k <= 8; ++k)
            g.setColorAt(k / 8.0, stripColor(i, k / 8.0));
        p.fillRect(r.adjusted(0, 0, 0, -1), g);
        const int x = r.left() + int(m_mark[i] * (r.width() - 1));
        p.setPen(Qt::white);
        p.setBrush(Qt::NoBrush);
        p.drawRect(QRect(x - 4, r.top(), 8, r.height() - 2));
    }
}

void ColorDial::mousePressEvent(QMouseEvent* e)
{
    if (e->button() != Qt::LeftButton)
        return;
    const QPointF p = e->position();
    m_part = None;
    if (m_kind == Triangle)
        for (int i = 0; i < 3; ++i)
            if (stripRect(i).contains(p.toPoint()))
                m_part = Part(Strip0 + i);
    if (m_part == None) {
        const QPointF d = p - dial().center();
        const double dist = std::hypot(d.x(), d.y()), R = dial().width() / 2;
        if (m_kind != Disc && dist > R - ringWidth() - 1 && dist < R + 4)
            m_part = Ring;
        else if (dist < R + 4)
            m_part = Inside;
    }
    pick(p);
}

void ColorDial::mouseMoveEvent(QMouseEvent* e)
{
    if (e->buttons() & Qt::LeftButton)
        pick(e->position());
}

void ColorDial::pick(const QPointF& p)
{
    const QPointF c = dial().center(), d = p - c;
    if (m_part == Ring) {
        double h = std::atan2(d.y(), d.x()) / (2 * kPi) + (m_kind == Triangle ? 0.5 : 0);
        m_h = h - std::floor(h);
    } else if (m_part == Inside && m_kind == Disc) {
        double h = 1 - std::atan2(d.y(), d.x()) / (2 * kPi);
        m_h = h - std::floor(h);
        m_s = std::min(1.0, std::hypot(d.x(), d.y()) / (dial().width() / 2));
        if (m_v < 0.02)
            m_v = 1; // from black: the disc shows full colors
    } else if (m_part == Inside) {
        QPointF ph, pw, pb;
        corners(&ph, &pw, &pb);
        double a, w, b;
        weights(p, ph, pw, pb, &a, &w, &b);
        a = std::max(0.0, a);
        w = std::max(0.0, w);
        b = std::max(0.0, b);
        const double sum = a + w + b;
        m_v = (a + w) / sum;
        if (m_v > 0.001)
            m_s = a / (a + w);
    } else if (m_part >= Strip0) {
        const int i = m_part - Strip0;
        m_mark[i] = std::clamp(p.x() / std::max(1, width() - 1), 0.0, 1.0);
        const QColor col = stripColor(i, m_mark[i]);
        m_s = col.value() ? col.hsvSaturationF() : m_s;
        m_v = col.valueF();
    } else {
        return;
    }
    update();
    emit colorEdited(color());
}

// ------------------------------------------------------------------ BrushTiles

BrushTiles::BrushTiles(QWidget* parent) : QAbstractScrollArea(parent)
{
    setFrameShape(QFrame::NoFrame);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    viewport()->setMouseTracking(true);
    connect(BrushLibrary::instance(), &BrushLibrary::changed, this, &BrushTiles::reload);
    reload();
}

void BrushTiles::setLook(int columns, bool tipsOnly)
{
    m_columns = columns;
    m_tips = tipsOnly;
    m_pictures.clear();
    layoutBars();
    viewport()->update();
}

void BrushTiles::setFilter(const QString& group, const QString& words)
{
    m_group = group;
    m_words = words;
    reload();
}

void BrushTiles::reload()
{
    m_pictures.clear();
    m_shown.clear();
    const auto& all = BrushLibrary::instance()->presets();
    const QStringList words = m_words.split(' ', Qt::SkipEmptyParts);
    for (int i = 0; i < int(all.size()); ++i) {
        const BrushPreset& b = all[size_t(i)];
        if (!m_group.isEmpty() && b.group != m_group)
            continue;
        if (std::all_of(words.begin(), words.end(), [&](const QString& w) { return b.name.contains(w, Qt::CaseInsensitive); }))
            m_shown.push_back(i);
    }
    if (m_current >= int(all.size()))
        m_current = -1;
    layoutBars();
    viewport()->update();
}

void BrushTiles::setCurrent(int preset)
{
    m_current = preset;
    viewport()->update();
}

int BrushTiles::tile() const
{
    if (m_tips)
        return 34;
    return std::max(24, viewport()->width() / m_columns);
}

void BrushTiles::layoutBars()
{
    const int t = tile(), cols = std::max(1, m_tips ? viewport()->width() / t : m_columns);
    if (m_tips)
        m_columns = cols;
    const int rows = (int(m_shown.size()) + cols - 1) / cols;
    verticalScrollBar()->setRange(0, std::max(0, rows * t - viewport()->height()));
    verticalScrollBar()->setPageStep(viewport()->height());
    verticalScrollBar()->setSingleStep(t);
}

void BrushTiles::resizeEvent(QResizeEvent* e)
{
    QAbstractScrollArea::resizeEvent(e);
    layoutBars();
}

QPixmap BrushTiles::picture(int preset, int size) const
{
    const qreal dpr = devicePixelRatioF();
    const int px = int(size * dpr);
    if (m_pictureSize != px) {
        m_pictures.clear();
        m_pictureSize = px;
    }
    QPixmap& pm = m_pictures[preset];
    if (!pm.isNull())
        return pm;
    const BrushPreset& b = BrushLibrary::instance()->presets()[size_t(preset)];
    QImage img(px, px, QImage::Format_ARGB32_Premultiplied);
    img.fill(m_tips ? QColor(Qt::white) : QColor(0xd2, 0xd2, 0xd2));
    QPainter p(&img);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    auto dark = [](QImage light) { // what the library draws light becomes ink
        light = light.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        for (int y = 0; y < light.height(); ++y) {
            auto* l = reinterpret_cast<QRgb*>(light.scanLine(y));
            for (int x = 0; x < light.width(); ++x) {
                const int a = qAlpha(l[x]) == 255 ? qGray(l[x]) : qAlpha(l[x]);
                l[x] = qRgba(0, 0, 0, a);
            }
        }
        return light;
    };
    if (m_tips) {
        p.drawImage(QRect(px / 16, px / 16, px * 7 / 8, px * 7 / 8), dark(BrushLibrary::thumbnail(b, px * 7 / 8)));
    } else {
        // The tip at the top right, the stroke it leaves below.
        QLinearGradient light(0, 0, px, px);
        light.setColorAt(0, QColor(0xe2, 0xe2, 0xe2));
        light.setColorAt(1, QColor(0xc4, 0xc4, 0xc4));
        p.fillRect(img.rect(), light);
        const int t = px / 2;
        p.setOpacity(0.55);
        p.drawImage(QRect(px - t - px / 16, px / 16, t, t), dark(BrushLibrary::thumbnail(b, t)));
        p.setOpacity(1);
        p.drawImage(QRect(px / 16, px / 2, px * 7 / 8, px * 7 / 16),
                    dark(BrushLibrary::strokePreview(b, QSize(px * 7 / 8, px * 7 / 16))));
    }
    p.end();
    pm = QPixmap::fromImage(img);
    pm.setDevicePixelRatio(dpr);
    return pm;
}

void BrushTiles::paintEvent(QPaintEvent*)
{
    QPainter p(viewport());
    p.fillRect(viewport()->rect(), Look::ui(QColor(0x26, 0x26, 0x26)));
    const int t = tile(), top = verticalScrollBar()->value();
    for (int row = top / t; row * t - top < viewport()->height(); ++row)
        for (int col = 0; col < m_columns; ++col) {
            const int i = row * m_columns + col;
            if (i >= int(m_shown.size()))
                return;
            const QRect r(col * t, row * t - top, t - 1, t - 1);
            p.drawPixmap(r, picture(m_shown[size_t(i)], t - 1));
            if (m_shown[size_t(i)] == m_current) {
                if (!m_tips)
                    p.fillRect(r, QColor(0x3f, 0x9a, 0xd0, 120));
                p.setPen(QPen(m_tips ? Look::accent() : QColor(0x4a, 0x8f, 0xc0), 2));
                p.setBrush(Qt::NoBrush);
                p.drawRect(r.adjusted(1, 1, -1, -1));
            }
        }
}

int BrushTiles::at(const QPoint& p) const
{
    const int t = tile(), col = p.x() / t, i = (p.y() + verticalScrollBar()->value()) / t * m_columns + col;
    return p.x() < 0 || p.y() < 0 || col >= m_columns || i >= int(m_shown.size()) ? -1 : i;
}

void BrushTiles::mousePressEvent(QMouseEvent* e)
{
    const int i = at(e->position().toPoint());
    if (i < 0)
        return;
    setCurrent(m_shown[size_t(i)]);
    if (e->button() == Qt::LeftButton)
        emit chosen(m_current);
}

void BrushTiles::mouseMoveEvent(QMouseEvent* e)
{
    const int i = at(e->position().toPoint());
    emit hovered(i < 0 ? -1 : m_shown[size_t(i)]);
}

void BrushTiles::contextMenuEvent(QContextMenuEvent* e) { emit menuRequested(e->globalPos()); }

bool BrushTiles::viewportEvent(QEvent* e)
{
    if (e->type() == QEvent::ToolTip) {
        auto* h = static_cast<QHelpEvent*>(e);
        const int i = at(h->pos());
        if (i >= 0) {
            const BrushPreset& b = BrushLibrary::instance()->presets()[size_t(m_shown[size_t(i)])];
            QToolTip::showText(h->globalPos(), QString("%1\n%2 px, %3").arg(b.name).arg(b.size).arg(b.group), viewport());
        }
        return true;
    }
    return QAbstractScrollArea::viewportEvent(e);
}

// ------------------------------------------------------------------ PictureStrip

PictureStrip::PictureStrip(bool list, QWidget* parent) : QWidget(parent), m_list(list)
{
    setMouseTracking(true);
    setProperty("pepDrag", !list);
    if (list) {
        setMinimumHeight(60);
        return;
    }
    setMinimumWidth(100);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    m_more = new QToolButton(this);
    m_more->setText(QString::fromUtf8("\u2304"));
    m_more->setToolTip("The open pictures");
    m_more->setFocusPolicy(Qt::NoFocus);
    m_more->setAutoRaise(true);
    m_more->setFixedSize(20, 20);
    connect(m_more, &QToolButton::clicked, this, [this] {
        QMenu menu(this);
        for (int i = 0; i < int(m_items.size()); ++i) {
            QAction* a = menu.addAction(QString(m_items[size_t(i)].text).replace("&", "&&"), this, [this, i] { emit picked(i); });
            a->setCheckable(true);
            a->setChecked(m_items[size_t(i)].current);
        }
        menu.exec(m_more->mapToGlobal(QPoint(0, m_more->height())));
    });
}

void PictureStrip::refresh(bool pictures)
{
    if (!items)
        return;
    m_items = items();
    if (m_more)
        m_more->setVisible(!m_items.empty());
    QHash<const void*, QPixmap> keep;
    const QSize box = m_list ? QSize(44, 36) : QSize(69, 38);
    const qreal dpr = devicePixelRatioF();
    for (const Item& it : m_items) {
        if (!it.doc)
            continue;
        QPixmap pm = m_thumbs.value(it.doc.data());
        if (pm.isNull() || (pictures && it.current)) {
            const QSize s = it.doc->size().scaled(box, Qt::KeepAspectRatio).expandedTo(QSize(4, 4));
            // Small steps first: scaling the whole picture down smoothly in one go is slow.
            const QImage full = it.doc->composite8();
            const QImage rough = full.scaled(s * dpr * 2, Qt::IgnoreAspectRatio, Qt::FastTransformation);
            QImage small = rough.scaled(s * dpr, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
            QImage out(small.size(), QImage::Format_ARGB32_Premultiplied);
            QPainter p(&out);
            for (int y = 0; y < out.height(); y += 4)
                for (int x = 0; x < out.width(); x += 4)
                    p.fillRect(x, y, 4, 4, ((x + y) / 4) % 2 ? QColor(0xcc, 0xcc, 0xcc) : Qt::white);
            p.drawImage(0, 0, small);
            p.end();
            pm = QPixmap::fromImage(out);
            pm.setDevicePixelRatio(dpr);
        }
        keep.insert(it.doc.data(), pm);
    }
    m_thumbs = keep;
    if (m_list)
        setMinimumHeight(std::max(60, int(m_items.size()) * 42));
    resizeEvent(nullptr);
    update();
}

QRect PictureStrip::itemRect(int i) const
{
    return m_list ? QRect(0, i * 42, width(), 42) : QRect(10 + i * 80, 0, 77, height());
}

QRect PictureStrip::closeRect(int i) const
{
    const QRect r = itemRect(i);
    return m_list ? QRect(r.right() - 20, r.center().y() - 7, 15, 15) : QRect(r.right() - 17, r.top() + 4, 14, 14);
}

void PictureStrip::resizeEvent(QResizeEvent*)
{
    if (m_more)
        m_more->move(std::min(width() - 22, itemRect(int(m_items.size())).left() - 1), 27);
}

void PictureStrip::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    if (m_list)
        p.fillRect(rect(), Look::ui(QColor(0x26, 0x26, 0x26)));
    for (int i = 0; i < int(m_items.size()); ++i) {
        const QRect r = itemRect(i);
        const Item& it = m_items[size_t(i)];
        const QPixmap pm = m_thumbs.value(it.doc.data());
        const QSize s = pm.isNull() ? QSize() : pm.size() / pm.devicePixelRatio();
        if (m_list) {
            if (it.current)
                p.fillRect(r, Look::ui(QColor(0x4a, 0x4a, 0x4a)));
            p.drawPixmap(QPoint(4 + (44 - s.width()) / 2, r.center().y() - s.height() / 2), pm);
            p.setPen(Look::text());
            p.drawText(r.adjusted(56, 0, -24, 0), Qt::AlignVCenter, p.fontMetrics().elidedText(it.text, Qt::ElideMiddle, r.width() - 82));
        } else {
            if (it.current || i == m_hot) {
                p.fillRect(r, it.current ? QColor(0xbf, 0xdd, 0xf5) : QColor(0xe0, 0xef, 0xfb));
                p.setPen(it.current ? QColor(0x00, 0x78, 0xd7) : QColor(0xa9, 0xcd, 0xec));
                p.drawRect(r.adjusted(0, 0, -1, -1));
            }
            const QPoint at(r.center().x() - s.width() / 2 + 1, 54 - s.height() / 2);
            p.drawPixmap(at, pm);
            p.setPen(QColor(0xb0, 0xb0, 0xb0));
            p.drawRect(QRect(at, s).adjusted(-1, -1, 0, 0));
            if (it.doc && it.doc->isModified()) { // not saved yet
                p.setPen(QColor(0xe0, 0x70, 0x10));
                p.drawText(QRect(r.left() + 4, 2, 14, 16), "*");
            }
        }
        if (i == m_hot && (!m_list || it.current)) {
            const QRect c = closeRect(i);
            p.setRenderHint(QPainter::Antialiasing);
            if (!m_list)
                p.fillRect(c, QColor(0xc8, 0x50, 0x4f));
            p.setPen(QPen(m_list ? Look::text() : QColor(Qt::white), 1.4));
            p.drawLine(QPointF(c.left() + 4, c.top() + 4), QPointF(c.right() - 3, c.bottom() - 3));
            p.drawLine(QPointF(c.right() - 3, c.top() + 4), QPointF(c.left() + 4, c.bottom() - 3));
            p.setRenderHint(QPainter::Antialiasing, false);
        }
    }
}

void PictureStrip::mousePressEvent(QMouseEvent* e)
{
    for (int i = 0; i < int(m_items.size()); ++i)
        if (itemRect(i).contains(e->position().toPoint())) {
            if (e->button() == Qt::MiddleButton || closeRect(i).contains(e->position().toPoint()))
                emit closeRequested(i);
            else if (e->button() == Qt::LeftButton)
                emit picked(i);
            return;
        }
    e->ignore();
}

void PictureStrip::mouseMoveEvent(QMouseEvent* e)
{
    int hot = -1;
    for (int i = 0; i < int(m_items.size()); ++i)
        if (itemRect(i).contains(e->position().toPoint()))
            hot = i;
    if (hot != m_hot) {
        m_hot = hot;
        setToolTip(hot < 0 ? QString() : m_items[size_t(hot)].text);
        setProperty("pepDrag", !m_list && hot < 0); // an empty spot moves the window
        update();
    }
}

void PictureStrip::leaveEvent(QEvent*)
{
    m_hot = -1;
    update();
}

// ------------------------------------------------------------------ AngleDial

AngleDial::AngleDial(QWidget* parent) : QWidget(parent)
{
    setFixedSize(sizeHint());
    setToolTip("Turn the view: drag around the dial. Double-click to set it straight.");
}

void AngleDial::setAngle(double degrees)
{
    if (std::abs(degrees - m_angle) < 0.005)
        return;
    m_angle = degrees;
    update();
}

void AngleDial::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QPointF c(11, height() / 2.0);
    p.setPen(QPen(Look::ui(QColor(0x1e, 0x1e, 0x1e)), 1));
    p.setBrush(Look::ui(QColor(0x26, 0x26, 0x26)));
    p.drawEllipse(c, 8, 8);
    const double a = m_angle * kPi / 180;
    p.setPen(QPen(Look::text(), 1.4));
    p.drawLine(c, c + QPointF(std::cos(a), std::sin(a)) * 7);
    p.setPen(Look::text());
    p.drawText(rect().adjusted(25, 0, 0, 0), Qt::AlignVCenter, QString::number(m_angle, 'f', 2) + QString::fromUtf8("°"));
}

void AngleDial::mousePressEvent(QMouseEvent* e) { mouseMoveEvent(e); }

void AngleDial::mouseMoveEvent(QMouseEvent* e)
{
    if (!(e->buttons() & Qt::LeftButton) || (e->type() == QEvent::MouseButtonPress && e->position().x() > 24))
        return;
    const QPointF d = e->position() - QPointF(11, height() / 2.0);
    double a = std::round(std::atan2(d.y(), d.x()) * 180 / kPi);
    if (e->modifiers() & Qt::ShiftModifier)
        a = std::round(a / 15) * 15;
    emit angleEdited(a);
}

// ------------------------------------------------------------------ the GIMP style's faint pictures

namespace {
// Our mark: a brush stroke that sweeps up into a plus sign.
void drawMark(QPainter& p, const QRectF& r, const QColor& c)
{
    p.setRenderHint(QPainter::Antialiasing);
    p.save();
    p.translate(r.topLeft());
    p.scale(r.width() / 1000, r.height() / 1000);
    QPainterPath s;
    s.moveTo(0, 620);
    s.cubicTo(180, 860, 560, 880, 1010, 120);
    s.cubicTo(1040, 420, 960, 800, 700, 1000);
    s.lineTo(0, 1000);
    s.closeSubpath();
    QPainterPath plus;
    plus.addRoundedRect(QRectF(255, 740, 230, 62), 31, 31);
    plus.addRoundedRect(QRectF(339, 656, 62, 230), 31, 31);
    p.setPen(Qt::NoPen);
    p.setBrush(c);
    p.drawPath(s.subtracted(plus.simplified()));
    p.restore();
}
} // namespace

EmptyPage::EmptyPage(QWidget* parent) : QWidget(parent) { setObjectName("EmptyPage"); }

void EmptyPage::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.fillRect(rect(), Look::window());
    const double s = std::min(width() * 0.7, height() * 1.0);
    drawMark(p, QRectF(0, height() - s * 0.97, s, s * 0.97), Look::window().lighter(122));
}

ToolHeader::ToolHeader(QWidget* parent) : QWidget(parent) { setFixedHeight(28); }

void ToolHeader::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    drawMark(p, QRectF(8, -46, width() - 16, 76), Look::window().lighter(118));
}
