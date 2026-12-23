#include "BlendIfSlider.h"
#include "looks/Look.h"

#include <QMouseEvent>
#include <QPainter>

#include <algorithm>
#include <cmath>

namespace {
constexpr int kPad = 8;
constexpr int kBarTop = 2, kBarH = 10;
}

BlendIfSlider::BlendIfSlider(QWidget* parent) : QWidget(parent)
{
    setMinimumHeight(34);
    setToolTip("Drag the black and white triangles. Hold Alt to split a triangle for a smooth fade.");
}

void BlendIfSlider::setRange(const std::array<unsigned char, 4>& r)
{
    m_r = r;
    update();
}

void BlendIfSlider::setChannel(int channel)
{
    m_channel = channel;
    update();
}

double BlendIfSlider::xOf(int v) const
{
    return kPad + v / 255.0 * (width() - 2 * kPad);
}

int BlendIfSlider::valueAt(double x) const
{
    return std::clamp(int(std::lround((x - kPad) / std::max(1, width() - 2 * kPad) * 255.0)), 0, 255);
}

void BlendIfSlider::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF bar(kPad, kBarTop, width() - 2 * kPad, kBarH);
    QLinearGradient g(bar.topLeft(), bar.topRight());
    g.setColorAt(0, Qt::black);
    const QColor end = m_channel == 1 ? QColor(255, 0, 0) : m_channel == 2 ? QColor(0, 255, 0)
                     : m_channel == 3 ? QColor(0, 0, 255) : QColor(255, 255, 255);
    g.setColorAt(1, end);
    p.setPen(Look::ui(QColor(90, 90, 90)));
    p.setBrush(g);
    p.drawRect(bar);
    // Handles: black pair on the left, white pair on the right; split halves drawn as half triangles.
    for (int i = 0; i < 4; ++i) {
        const double x = xOf(m_r[size_t(i)]);
        const bool black = i < 2;
        const bool split = black ? m_r[0] != m_r[1] : m_r[2] != m_r[3];
        QPolygonF t;
        const double top = kBarTop + kBarH + 1, h = 9;
        if (!split) {
            t << QPointF(x, top) << QPointF(x - 5, top + h) << QPointF(x + 5, top + h);
        } else if (i % 2 == 0) {
            t << QPointF(x, top) << QPointF(x - 5, top + h) << QPointF(x, top + h);
        } else {
            t << QPointF(x, top) << QPointF(x, top + h) << QPointF(x + 5, top + h);
        }
        p.setPen(Look::ui(QColor(160, 160, 160)));
        p.setBrush(black ? Qt::black : Qt::white);
        p.drawPolygon(t);
    }
    // Numbers under the bar.
    QFont f = font();
    f.setPixelSize(10);
    p.setFont(f);
    p.setPen(Look::ui(QColor(200, 200, 200)));
    const QString left = m_r[0] == m_r[1] ? QString::number(m_r[0]) : QString("%1/%2").arg(m_r[0]).arg(m_r[1]);
    const QString right = m_r[2] == m_r[3] ? QString::number(m_r[3]) : QString("%1/%2").arg(m_r[2]).arg(m_r[3]);
    p.drawText(QRectF(kPad, 22, 100, 12), Qt::AlignLeft | Qt::AlignVCenter, left);
    p.drawText(QRectF(width() - kPad - 100, 22, 100, 12), Qt::AlignRight | Qt::AlignVCenter, right);
}

void BlendIfSlider::mousePressEvent(QMouseEvent* e)
{
    const double x = e->position().x();
    int best = -1;
    double bestD = 9;
    for (int i = 0; i < 4; ++i) {
        const double d = std::abs(xOf(m_r[size_t(i)]) - x);
        if (d < bestD || (d == bestD && best >= 0)) {
            bestD = d;
            best = i;
        }
    }
    if (best < 0)
        return;
    // Pick the half on the side the click is on when both halves sit together.
    const bool together = best < 2 ? m_r[0] == m_r[1] : m_r[2] == m_r[3];
    if (together) {
        const int lo = best < 2 ? 0 : 2;
        best = x < xOf(m_r[size_t(lo)]) ? lo : lo + 1;
    }
    m_drag = best;
    m_split = (e->modifiers() & Qt::AltModifier) || !together;
}

void BlendIfSlider::mouseMoveEvent(QMouseEvent* e)
{
    if (m_drag < 0)
        return;
    const int v = valueAt(e->position().x());
    const int pair = m_drag < 2 ? 0 : 2;
    if (m_split) {
        m_r[size_t(m_drag)] = uchar(v);
        // Keep the order black low <= black high <= white low <= white high.
        if (m_drag == 0) m_r[1] = std::max(m_r[1], m_r[0]);
        if (m_drag == 1) m_r[0] = std::min(m_r[0], m_r[1]);
        if (m_drag == 2) m_r[3] = std::max(m_r[3], m_r[2]);
        if (m_drag == 3) m_r[2] = std::min(m_r[2], m_r[3]);
    } else {
        m_r[size_t(pair)] = m_r[size_t(pair + 1)] = uchar(v);
    }
    if (pair == 0 && m_r[1] > m_r[2]) {
        m_r[2] = m_r[1];
        m_r[3] = std::max(m_r[3], m_r[2]);
    }
    if (pair == 2 && m_r[2] < m_r[1]) {
        m_r[1] = m_r[2];
        m_r[0] = std::min(m_r[0], m_r[1]);
    }
    update();
    emit rangeChanged();
}

void BlendIfSlider::mouseReleaseEvent(QMouseEvent*)
{
    m_drag = -1;
}
