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

