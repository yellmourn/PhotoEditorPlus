#pragma once

// Small widgets shared by the adjustment dialogs and the Properties panel.
#include "ImageOps.h"

#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QWidget>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <vector>

// ------------------------------------------------------------------ histogram

// Hue/Saturation: the colours before and after the change, and the range of hues it works on. The inner
// marks hold the hues that change fully; the change fades out towards the outer marks.
class HueRangeBar : public QWidget
{
public:
    explicit HueRangeBar(QWidget* parent) : QWidget(parent)
    {
        setMinimumWidth(200);
        setFixedHeight(46);
        setMouseTracking(true);
        setToolTip("Drag the inner marks to choose which hues change, the outer marks to choose where the change fades out, "
                   "or the bar between them to move the whole range");
    }
    // Four hues (outer, inner, inner, outer); an empty list = all colours.
    void setRange(const std::vector<double>& r, bool recentre)
    {
        if (recentre && r.size() == 4)
            m_start = std::fmod(r[1] + span(r[1], r[2]) / 2 + 180.0, 360.0);
        m_range = r;
        update();
    }
    std::function<QRgb(double hue)> shown;                    // a hue after the change
    std::function<void(const std::vector<double>&)> changed;  // while dragging
    std::function<void()> finished;

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        const int w = width();
        for (int x = 0; x < w; ++x) {
            const double h = std::fmod(m_start + x * 360.0 / w, 360.0);
            p.setPen(QColor::fromHsvF(std::clamp(h / 360.0, 0.0, 0.9999), 1, 1));
            p.drawLine(x, 0, x, 11);
            if (shown)
                p.setPen(QColor(shown(h)));
            p.drawLine(x, 34, x, 45);
        }
        if (m_range.size() != 4)
            return;
        p.setRenderHint(QPainter::Antialiasing);
        const auto pos = positions();
        p.fillRect(QRectF(QPointF(pos[0], 21), QPointF(pos[3], 25)), QColor(0x70, 0x70, 0x70));
        p.fillRect(QRectF(QPointF(pos[1], 21), QPointF(pos[2], 25)), QColor(0xd8, 0xd8, 0xd8));
        p.setPen(QPen(QColor(0x14, 0x14, 0x14), 1));
        p.setBrush(QColor(0xf0, 0xf0, 0xf0));
        for (int i : {0, 3})
            p.drawPolygon(QPolygonF({QPointF(pos[size_t(i)] - 4, 31), QPointF(pos[size_t(i)] + 4, 31), QPointF(pos[size_t(i)], 15)}));
        for (int i : {1, 2})
            p.drawRect(QRectF(pos[size_t(i)] - 2, 15, 4, 16));
    }
    void mousePressEvent(QMouseEvent* e) override
    {
        if (m_range.size() != 4 || e->button() != Qt::LeftButton)
            return;
        m_drag = hit(e->position());
        m_pressX = e->position().x();
        m_pressPos = positions();
    }
    void mouseMoveEvent(QMouseEvent* e) override
    {
        if (m_drag < 0) {
            const int h = m_range.size() == 4 ? hit(e->position()) : -1;
            setCursor(h == 4 ? Qt::OpenHandCursor : h >= 0 ? Qt::SizeHorCursor : Qt::ArrowCursor);
            return;
        }
        std::array<double, 4> q = m_pressPos;
        const double dx = e->position().x() - m_pressX, w = width();
        if (m_drag == 4) {
            for (double& v : q)
                v += dx;
        } else {
            const size_t i = size_t(m_drag);
            const double lo = i == 0 ? q[3] - w + 1 : q[i - 1], hi = i == 3 ? q[0] + w - 1 : q[i + 1];
            q[i] = std::clamp(q[i] + dx, lo, hi);
        }
        std::vector<double> r;
        for (double v : q) {
            const double h = std::fmod(m_start + v * 360.0 / w + 720.0, 360.0);
            r.push_back(std::fmod(std::round(h), 360.0));
        }
        m_range = r;
        update();
        if (changed)
            changed(r);
    }
    void mouseReleaseEvent(QMouseEvent*) override
    {
        if (m_drag >= 0 && finished)
            finished();
        m_drag = -1;
    }

private:
    static double span(double a, double b) { return std::fmod(b - a + 360.0, 360.0); }
    std::array<double, 4> positions() const
    {
        // The two inner marks sit around the middle; the outer ones go out from there.
        std::array<double, 4> p{};
        const double k = width() / 360.0;
        p[1] = span(m_start, m_range[1]) * k;
        p[0] = p[1] - span(m_range[0], m_range[1]) * k;
        p[2] = p[1] + span(m_range[1], m_range[2]) * k;
        p[3] = p[2] + span(m_range[2], m_range[3]) * k;
        return p;
    }
    int hit(const QPointF& at) const
    {
        const auto pos = positions();
        int best = -1;
        double d = 7;
        for (int i : {1, 2, 0, 3})
            if (std::abs(at.x() - pos[size_t(i)]) < d) {
                d = std::abs(at.x() - pos[size_t(i)]);
                best = i;
            }
        if (best < 0 && at.x() > pos[0] && at.x() < pos[3])
            best = 4;
        return best;
    }
    std::vector<double> m_range;
    std::array<double, 4> m_pressPos{};
    double m_start = 180, m_pressX = 0;
    int m_drag = -1;
};

class HistogramWidget : public QWidget
{
public:
    explicit HistogramWidget(QWidget* parent) : QWidget(parent) { setFixedSize(258, 130); }
    void setData(const std::array<int, 256>& h) { m_h = h; update(); }
    std::function<void(QPainter&)> decorate;

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.fillRect(rect(), QColor(0x22, 0x22, 0x22));
        int mx = 1;
        // Ignore the single tallest bar so one spike doesn't flatten everything.
        std::array<int, 256> sorted = m_h;
        std::sort(sorted.begin(), sorted.end());
        mx = std::max(1, sorted[254]);
        p.setPen(QColor(0xb0, 0xb0, 0xb0));
        for (int i = 0; i < 256; ++i) {
            const int hgt = std::min(height() - 2, int(double(m_h[size_t(i)]) / mx * (height() - 2)));
            p.drawLine(i + 1, height() - 1, i + 1, height() - 1 - hgt);
        }
        if (decorate)
            decorate(p);
    }

private:
    std::array<int, 256> m_h{};
};

// The triangles under the Levels histogram: black, midtones and white (or, on a black to white bar, the two output ends).
class LevelHandles : public QWidget
{
public:
    LevelHandles(bool output, QWidget* parent) : QWidget(parent), m_output(output)
    {
        setFixedSize(270, output ? 26 : 13);
        setCursor(Qt::PointingHandCursor);
    }
    std::function<double(int)> value;         // 0 black, 1 white, 2 gamma
    std::function<void(int, double)> moved;
    std::function<void()> released;

protected:
    // The bar starts 7 px in, so that the end triangles fit.
    double x(int which) const
    {
        const double b = value(0), w = value(1);
        if (which == 2)
            return 7 + b + (w - b) * std::pow(0.5, value(2));
        return 7 + (which ? w : b);
    }
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const double top = m_output ? 13 : 0;
        if (m_output) {
            QLinearGradient g(7, 0, 262, 0);
            g.setColorAt(0, Qt::black);
            g.setColorAt(1, Qt::white);
            p.fillRect(QRectF(7, 0, 256, 12), g);
        }
        const QColor fill[3] = {QColor(0x10, 0x10, 0x10), Qt::white, QColor(0x88, 0x88, 0x88)};
        for (int i : m_output ? std::vector<int>{0, 1} : std::vector<int>{2, 0, 1}) {
            const double at = x(i) + 0.5;
            p.setPen(QPen(QColor(0xc8, 0xc8, 0xc8), 1));
            p.setBrush(fill[i]);
            p.drawPolygon(QPolygonF{QPointF(at, top + 1), QPointF(at + 5.5, top + 11), QPointF(at - 5.5, top + 11)});
        }
    }
    void mousePressEvent(QMouseEvent* e) override
    {
        if (e->button() != Qt::LeftButton)
            return;
        m_drag = 0;
        double best = 1e9;
        for (int i = 0; i < (m_output ? 2 : 3); ++i) {
            // Of two handles on one spot, the one that can still move that way.
            const double d = std::abs(e->position().x() - x(i)) + (i == 1 && x(1) > 250 && x(0) > 250 ? 1 : 0);
            if (d < best) {
                best = d;
                m_drag = i;
            }
        }
        mouseMoveEvent(e);
    }
    void mouseMoveEvent(QMouseEvent* e) override
    {
        if (!(e->buttons() & Qt::LeftButton) || m_drag < 0)
            return;
        const double at = std::clamp(e->position().x() - 7, 0.0, 255.0), b = value(0), w = value(1);
        if (m_output)
            moved(m_drag, std::round(at));
        else if (m_drag == 0)
            moved(0, std::min(std::round(at), w - 2));
        else if (m_drag == 1)
            moved(1, std::max(std::round(at), b + 2));
        else
            moved(2, std::clamp(std::log(std::clamp((at - b) / std::max(1.0, w - b), 0.001, 0.999)) / std::log(0.5), 0.1, 9.99));
        update();
    }
    void mouseReleaseEvent(QMouseEvent*) override
    {
        m_drag = -1;
        if (released)
            released();
    }

private:
    bool m_output;
    int m_drag = -1;
};

class CurveWidget : public QWidget
{
public:
    CurveWidget(QWidget* parent) : QWidget(parent) { setFixedSize(276, 276); setMouseTracking(true); }
    std::vector<QPointF>* points = nullptr;
    std::array<int, 256> hist{};
    QColor color = QColor(0xe0, 0xe0, 0xe0);
    std::function<void()> changed;

protected:
    QPointF toWidget(const QPointF& v) const { return QPointF(10 + v.x(), 10 + 255 - v.y()); }
    QPointF toValue(const QPointF& w) const
    {
        return QPointF(std::clamp(w.x() - 10, 0.0, 255.0), std::clamp(255 - (w.y() - 10), 0.0, 255.0));
    }

    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.fillRect(rect(), QColor(0x26, 0x26, 0x26));
        const QRectF area(10, 10, 256, 256);
        // Histogram in the background
        std::array<int, 256> sorted = hist;
        std::sort(sorted.begin(), sorted.end());
        const int mx = std::max(1, sorted[254]);
        p.setPen(QColor(0x3c, 0x3c, 0x3c));
        for (int i = 0; i < 256; ++i)
            p.drawLine(QPointF(10 + i, 266), QPointF(10 + i, 266 - std::min(255.0, hist[size_t(i)] * 255.0 / mx)));
        p.setPen(QPen(QColor(0x50, 0x50, 0x50), 1));
        for (int i = 0; i <= 4; ++i) {
            p.drawLine(QPointF(10 + i * 64, 10), QPointF(10 + i * 64, 266));
            p.drawLine(QPointF(10, 10 + i * 64), QPointF(266, 10 + i * 64));
        }
        p.setPen(QPen(QColor(0x60, 0x60, 0x60), 1, Qt::DashLine));
        p.drawLine(toWidget({0, 0}), toWidget({255, 255}));
        if (!points)
            return;
        const auto lut = ImageOps::curveLut(*points);
        QPainterPath path;
        path.moveTo(toWidget({0, double(lut[0])}));
        for (int i = 1; i < 256; ++i)
            path.lineTo(toWidget({double(i), double(lut[size_t(i)])}));
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(color, 1.5));
        p.drawPath(path);
        p.setBrush(QColor(0x26, 0x26, 0x26));
        for (size_t i = 0; i < points->size(); ++i) {
            p.setPen(QPen(int(i) == m_drag ? Qt::white : color, 1.5));
            p.drawRect(QRectF(toWidget((*points)[i]) - QPointF(4, 4), QSizeF(8, 8)));
        }
    }

    void mousePressEvent(QMouseEvent* e) override
    {
        if (!points)
            return;
        const QPointF v = toValue(e->position());
        m_drag = -1;
        for (size_t i = 0; i < points->size(); ++i)
            if (QLineF(toWidget((*points)[i]), e->position()).length() < 8)
                m_drag = int(i);
        if (m_drag < 0) {
            // Add a point on the curve.
            auto it = std::lower_bound(points->begin(), points->end(), v,
                                       [](const QPointF& a, const QPointF& b) { return a.x() < b.x(); });
            m_drag = int(it - points->begin());
            points->insert(it, v);
        }
        if (changed) changed();
        update();
    }

    void mouseMoveEvent(QMouseEvent* e) override
    {
        if (!points || m_drag < 0 || !(e->buttons() & Qt::LeftButton))
            return;
        auto& pts = *points;
        QPointF v = toValue(e->position());
        const bool endpoint = m_drag == 0 || m_drag == int(pts.size()) - 1;
        // Dragging an inner point far outside removes it.
        if (!endpoint && !QRectF(-20, -20, 316, 316).contains(e->position())) {
            pts.erase(pts.begin() + m_drag);
            m_drag = -1;
        } else {
            const double lo = m_drag > 0 ? pts[size_t(m_drag - 1)].x() + 1 : 0;
            const double hi = m_drag + 1 < int(pts.size()) ? pts[size_t(m_drag + 1)].x() - 1 : 255;
            v.setX(std::clamp(v.x(), lo, hi));
            pts[size_t(m_drag)] = v;
        }
        if (changed) changed();
        update();
    }

    void mouseReleaseEvent(QMouseEvent*) override { m_drag = -1; update(); }

private:
    int m_drag = -1;
};

