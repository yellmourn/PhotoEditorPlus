#include "PopupPalette.h"

#include "BrushLibrary.h"

#include <QGuiApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScreen>

#include <algorithm>
#include <cmath>

namespace {
constexpr int kSize = 340;
constexpr double kOuter = 168, kRingOut = 104, kRingIn = 86;
constexpr int kPresets = 12;
constexpr double kPi = 3.14159265358979323846;
} // namespace

PopupPalette::PopupPalette(const QColor& color, QWidget* parent)
    : QWidget(parent, Qt::Popup | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint)
    , m_color(color)
{
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_DeleteOnClose);
    setMouseTracking(true);
    setFixedSize(kSize, kSize);
    float h = 0, s = 0, v = 0;
    color.toHsv().getHsvF(&h, &s, &v);
    m_hue = h < 0 ? 0 : h;
    m_sat = s;
    m_val = v;
    const auto& presets = BrushLibrary::instance()->presets();
    for (int i = 0; i < int(presets.size()) && i < kPresets; ++i) {
        m_thumbs.push_back(BrushLibrary::thumbnail(presets[size_t(i)], 34));
        m_names.push_back(presets[size_t(i)].name);
    }
}

void PopupPalette::popup(const QPoint& c)
{
    QPoint tl = c - QPoint(kSize / 2, kSize / 2);
    if (QScreen* s = QGuiApplication::screenAt(c)) {
        const QRect a = s->availableGeometry();
        tl.setX(std::clamp(tl.x(), a.left(), a.right() - kSize));
        tl.setY(std::clamp(tl.y(), a.top(), a.bottom() - kSize));
    }
    move(tl);
    show();
    setFocus();
}

QRectF PopupPalette::squareRect() const
{
    const double side = kRingIn * std::sqrt(2.0) - 10;
    return QRectF(kSize / 2.0 - side / 2, kSize / 2.0 - side / 2, side, side);
}

QPointF PopupPalette::presetCentre(int i) const
{
    const int n = std::max(1, int(m_thumbs.size()));
    const double a = -kPi / 2 + 2 * kPi * i / n;
    const double r = (kOuter + kRingOut) / 2 + 2;
    return QPointF(kSize / 2.0 + r * std::cos(a), kSize / 2.0 + r * std::sin(a));
}

PopupPalette::Part PopupPalette::partAt(const QPointF& p, int* preset) const
{
    const QPointF d = p - QPointF(kSize / 2.0, kSize / 2.0);
    const double r = std::hypot(d.x(), d.y());
    if (squareRect().contains(p))
        return Square;
    if (r >= kRingIn && r <= kRingOut)
        return Hue;
    for (int i = 0; i < int(m_thumbs.size()); ++i) {
        const QPointF c = presetCentre(i);
        if (std::hypot(p.x() - c.x(), p.y() - c.y()) <= 22) {
            if (preset)
                *preset = i;
            return Preset;
        }
    }
    return None;
}

void PopupPalette::pick(const QPointF& p)
{
    if (m_drag == Hue) {
        const QPointF d = p - QPointF(kSize / 2.0, kSize / 2.0);
        double a = std::atan2(d.y(), d.x()) / (2 * kPi);
        if (a < 0)
            a += 1;
        m_hue = a;
    } else if (m_drag == Square) {
        const QRectF r = squareRect();
        m_sat = std::clamp((p.x() - r.left()) / r.width(), 0.0, 1.0);
        m_val = std::clamp(1 - (p.y() - r.top()) / r.height(), 0.0, 1.0);
    } else {
        return;
    }
    m_color = QColor::fromHsvF(float(m_hue), float(m_sat), float(m_val));
    emit colorChanged(m_color);
    update();
}

void PopupPalette::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QPointF c(kSize / 2.0, kSize / 2.0);
    // Background disc.
    p.setPen(QPen(QColor(20, 20, 20), 1));
    p.setBrush(QColor(52, 52, 52, 235));
    p.drawEllipse(c, kOuter, kOuter);
    // Brush presets.
    for (int i = 0; i < int(m_thumbs.size()); ++i) {
        const QPointF pc = presetCentre(i);
        p.setPen(QPen(i == m_hover ? QColor(90, 160, 240) : QColor(90, 90, 90), i == m_hover ? 2.5 : 1));
        p.setBrush(QColor(235, 235, 235));
        p.drawEllipse(pc, 21, 21);
        const QImage& t = m_thumbs[size_t(i)];
        p.drawImage(QRectF(pc.x() - 15, pc.y() - 15, 30, 30), t);
    }
    // Hue ring.
    QConicalGradient g(c, 0);
    for (int i = 0; i <= 12; ++i)
        g.setColorAt(i / 12.0, QColor::fromHsvF(float(std::fmod(1.0 - i / 12.0, 1.0)), 1, 1));
    QPainterPath ring;
    ring.addEllipse(c, kRingOut, kRingOut);
    ring.addEllipse(c, kRingIn, kRingIn);
    p.setPen(Qt::NoPen);
    p.setBrush(g);
    p.drawPath(ring);
    // Hue marker.
    const double a = m_hue * 2 * kPi;
    const QPointF hm = c + QPointF(std::cos(a), std::sin(a)) * ((kRingIn + kRingOut) / 2);
    p.setPen(QPen(Qt::white, 2));
    p.setBrush(Qt::NoBrush);
    p.drawEllipse(hm, 7, 7);
    // Saturation / brightness square.
    const QRectF sq = squareRect();
    QLinearGradient sat(sq.topLeft(), sq.topRight());
    sat.setColorAt(0, Qt::white);
    sat.setColorAt(1, QColor::fromHsvF(float(m_hue), 1, 1));
    p.fillRect(sq, sat);
    QLinearGradient val(sq.topLeft(), sq.bottomLeft());
    val.setColorAt(0, QColor(0, 0, 0, 0));
    val.setColorAt(1, Qt::black);
    p.fillRect(sq, val);
    const QPointF sm(sq.left() + m_sat * sq.width(), sq.top() + (1 - m_val) * sq.height());
    p.setPen(QPen(m_val > 0.5 ? Qt::black : Qt::white, 1.5));
    p.drawEllipse(sm, 5, 5);
    // The chosen colour and a hint.
    p.setPen(QPen(QColor(20, 20, 20), 1));
    p.setBrush(m_color);
    p.drawEllipse(QPointF(c.x(), c.y() + kOuter - 24), 9, 9);
    if (m_hover >= 0 && m_hover < int(m_names.size())) {
        p.setPen(QColor(230, 230, 230));
        p.drawText(QRectF(0, c.y() - kOuter + 6, kSize, 16), Qt::AlignCenter, m_names[size_t(m_hover)]);
    }
}

void PopupPalette::mousePressEvent(QMouseEvent* e)
{
    int preset = -1;
    const Part part = partAt(e->position(), &preset);
    if (part == None) {
        const QPointF d = e->position() - QPointF(kSize / 2.0, kSize / 2.0);
        if (std::hypot(d.x(), d.y()) > kOuter)
            close(); // outside the disc
        return;
    }
    if (part == Preset) {
        emit presetChosen(preset);
        close();
        return;
    }
    m_drag = part;
    pick(e->position());
}

void PopupPalette::mouseMoveEvent(QMouseEvent* e)
{
    if (m_drag != None) {
        pick(e->position());
        return;
    }
    int preset = -1;
    const int h = partAt(e->position(), &preset) == Preset ? preset : -1;
    if (h != m_hover) {
        m_hover = h;
        update();
    }
}

void PopupPalette::mouseReleaseEvent(QMouseEvent*) { m_drag = None; }

void PopupPalette::keyPressEvent(QKeyEvent* e)
{
    if (e->key() == Qt::Key_Escape)
        close();
    else
        QWidget::keyPressEvent(e);
}
