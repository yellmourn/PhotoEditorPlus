#include "tools/BlurGalleryTool.h"

#include "CanvasView.h"
#include "Document.h"
#include "Layer.h"

#include <QKeyEvent>
#include <QPainter>
#include <QPainterPath>
#include <QtMath>

#include <algorithm>
#include <cmath>

using BlurGallery::Kind;
using BlurGallery::Pin;

namespace {
const double kDragSide = 520.0;      // preview size while dragging
const double kSettleSide = 1800.0;   // preview size after a drag, for big images
const qint64 kFullPixels = 6'000'000; // up to this, the real result shows after a drag
const double kRing = 22.0;           // ring radius on screen

QPointF rot(const QPointF& v, double deg)
{
    const double a = qDegreesToRadians(deg), c = std::cos(a), s = std::sin(a);
    return {v.x() * c - v.y() * s, v.x() * s + v.y() * c};
}

QPointF bez(const Pin& p, double t)
{
    return (1 - t) * (1 - t) * p.c + 2 * (1 - t) * t * p.ctrl + t * t * p.p2;
}

double ringAngle(const QPointF& center, const QPointF& at) // degrees clockwise from 12 o'clock
{
    return qRadiansToDegrees(std::atan2(at.x() - center.x(), -(at.y() - center.y())));
}
} // namespace

bool BlurGalleryTool::begin(Kind first, const QJsonObject& start)
{
    if (m_active)
        return true;
    Document* d = doc();
    Layer* l = d ? d->activeLayer() : nullptr;
    if (l && d->refusesEdit(l))
        return false;
    if (l && l->isLocked(Layer::LockPixels)) {
        status(QString("The pixels of \"%1\" are locked. Unlock them with the lock buttons in the Layers panel.").arg(l->name));
        return false;
    }
    if (!l || l->isGroup || l->isSpecial() || l->image.isNull()) {
        status("Select a layer with pixels to use the Blur Gallery.");
        return false;
    }
    m_layer = l;
    m_before = l->image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    m_offset = l->offset;
    m_kSmall = std::min(1.0, kDragSide / std::max(m_before.width(), m_before.height()));
    m_small = m_kSmall < 1 ? m_before.scaled(m_before.size() * m_kSmall, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                           : m_before;
    m_pins.clear();
    m_fx = BlurGallery::Effects();
    if (!start.isEmpty()) {
        // Editing earlier pins (a Blur Gallery smart filter): its effects come back too.
        BlurGallery::fromJson(start, m_pins, m_fx);
        m_settings->blurBokeh = qRound(m_fx.bokeh * 100);
        m_settings->blurRange = qRound(m_fx.range * 100);
        m_settings->blurNoise = qRound(m_fx.noise * 100);
    } else {
        m_fx.bokeh = m_settings->blurBokeh / 100.0;
        m_fx.range = m_settings->blurRange / 100.0;
        m_fx.noise = m_settings->blurNoise / 100.0;
    }
    m_settings->blurKind = m_pins.empty() ? int(first) : int(m_pins.back().kind);
    if (m_pins.empty()) {
        // First pin in the middle of what you see (or of the layer).
        QRectF vis = m_view->visibleImageRect();
        if (vis.isEmpty())
            vis = QRectF(m_offset, m_before.size());
        m_pins.push_back(BlurGallery::defaultPin(first, vis.center(), d->size()));
    }
    m_selected = int(m_pins.size()) - 1;
    m_active = true;
    m_dragging = false;
    m_overlay = QImage();
    syncSettings();
    refreshPreview(true);
    status("Click to add a pin, drag a pin to move it, turn its ring to change the blur. Delete removes a pin, "
           "H hides the pins, P shows the original. Enter applies, Esc cancels.");
    return true;
}

QJsonObject BlurGalleryTool::params() const
{
    return BlurGallery::toJson(m_pins, m_fx);
}

void BlurGalleryTool::syncSettings()
{
    if (m_selected >= 0 && m_selected < int(m_pins.size())) {
        const Pin& p = m_pins[size_t(m_selected)];
        m_settings->blurValue = int(std::lround(p.blur));
        m_settings->blurKind = int(p.kind);
    }
    emit m_view->toolSettingsChanged();
}

void BlurGalleryTool::optionsChanged()
{
    if (!m_active)
        return;
    if (m_selected >= 0 && m_selected < int(m_pins.size()))
        m_pins[size_t(m_selected)].blur = std::clamp(double(m_settings->blurValue), 0.0, maxValue(m_pins[size_t(m_selected)]));
    m_fx.bokeh = m_settings->blurBokeh / 100.0;
    m_fx.range = m_settings->blurRange / 100.0;
    m_fx.noise = m_settings->blurNoise / 100.0;
    refreshPreview(true);
}

void BlurGalleryTool::removeAllPins()
{
    m_pins.clear();
    m_selected = -1;
    refreshPreview(true);
}

double BlurGalleryTool::maxValue(const Pin& p) const
{
    return p.kind == Kind::Spin ? 360.0 : 500.0;
}

QString BlurGalleryTool::valueText(const Pin& p) const
{
    switch (p.kind) {
    case Kind::Spin: return QString("Blur Angle: %1°").arg(int(std::lround(p.blur)));
    case Kind::Path: return QString("Speed: %1%").arg(int(std::lround(p.blur)));
    default: return QString("Blur: %1 px").arg(int(std::lround(p.blur)));
    }
}

void BlurGalleryTool::refreshPreview(bool final)
{
    if (!m_active || !m_layer)
        return;
    const QRect rect(m_offset, m_before.size());
    if (!m_settings->blurPreview || m_pins.empty()) {
        m_overlay = QImage();
        if (m_layer->image.constBits() != m_before.constBits()) {
            m_layer->image = m_before;
            doc()->refresh(rect);
        }
        updateView();
        return;
    }
    const qint64 px = qint64(m_before.width()) * m_before.height();
    if (!final) {
        // While dragging: a small preview drawn over the layer.
        QImage img = m_small;
        const QPoint off(int(std::round(m_offset.x() * m_kSmall)), int(std::round(m_offset.y() * m_kSmall)));
        BlurGallery::render(img, m_pins, m_fx, off, m_kSmall);
        m_overlay = img;
        m_overlayK = m_kSmall;
    } else if (px <= kFullPixels) {
        QImage img = m_before;
        BlurGallery::render(img, m_pins, m_fx, m_offset, 1.0);
        m_layer->image = img;
        m_overlay = QImage();
        doc()->refresh(rect);
    } else {
        const double k = std::min(1.0, kSettleSide / std::max(m_before.width(), m_before.height()));
        QImage img = m_before.scaled(m_before.size() * k, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        const QPoint off(int(std::round(m_offset.x() * k)), int(std::round(m_offset.y() * k)));
        BlurGallery::render(img, m_pins, m_fx, off, k);
        m_overlay = img;
        m_overlayK = k;
    }
    updateView();
}

BlurGalleryTool::Hit BlurGalleryTool::hitTest(const QPointF& docPos) const
{
    const QPointF v = m_view->imageToView(docPos);
    const double z = m_view->zoom();
    auto near = [&v](const QPointF& a, double r) { return std::hypot(a.x() - v.x(), a.y() - v.y()) <= r; };
    // The selected pin's handles first, then every pin's centre and ring.
    auto handles = [&](int i, Hit& out) -> bool {
        const Pin& p = m_pins[size_t(i)];
        const QPointF c = m_view->imageToView(p.c);
        if (p.kind == Kind::Iris || p.kind == Kind::Spin) {
            const QPointF ax = rot(QPointF(p.rx * z, 0), p.angle), ay = rot(QPointF(0, p.ry * z), p.angle);
            for (int s : {1, -1}) {
                if (near(c + ax * s, 6)) { out = {i, Part::AxisX, s}; return true; }
                if (near(c + ay * s, 6)) { out = {i, Part::AxisY, s}; return true; }
            }
            const double f = p.feather, d45 = std::sqrt(0.5);
            for (int sx : {1, -1})
                for (int sy : {1, -1})
                    if (near(c + rot(QPointF(sx * f * p.rx * z * d45, sy * f * p.ry * z * d45), p.angle), 6)) {
                        out = {i, Part::Feather, 1};
                        return true;
                    }
            // On the outline: rotate.
            const QPointF l = rot(v - c, -p.angle);
            const double e = std::hypot(l.x() / std::max(1.0, p.rx * z), l.y() / std::max(1.0, p.ry * z));
            const double edgePx = std::abs(e - 1.0) * std::min(p.rx, p.ry) * z;
            if (edgePx <= 5) {
                out = {i, Part::Outline, 1};
                return true;
            }
        } else if (p.kind == Kind::TiltShift) {
            const QPointF n = rot(QPointF(0, 1), p.angle);
            const double d = (v - c).x() * n.x() + (v - c).y() * n.y();
            for (int s : {1, -1})
                if (near(c + n * (s * p.focus * z), 6)) { out = {i, Part::Turn, s}; return true; }
            if (std::abs(std::abs(d) - p.focus * z) <= 4) { out = {i, Part::Focus, d < 0 ? -1 : 1}; return true; }
            if (std::abs(std::abs(d) - (p.focus + p.trans) * z) <= 4) { out = {i, Part::Fade, d < 0 ? -1 : 1}; return true; }
        } else if (p.kind == Kind::Path) {
            if (near(m_view->imageToView(p.c), 7)) { out = {i, Part::PathStart, 1}; return true; }
            if (near(m_view->imageToView(p.p2), 7)) { out = {i, Part::PathEnd, 1}; return true; }
            if (near(m_view->imageToView(p.ctrl), 6)) { out = {i, Part::PathCtrl, 1}; return true; }
        }
        return false;
    };
    Hit h;
    if (m_selected >= 0 && m_selected < int(m_pins.size()) && handles(m_selected, h))
        return h;
    for (int i = int(m_pins.size()) - 1; i >= 0; --i) {
        const Pin& p = m_pins[size_t(i)];
        const QPointF c = m_view->imageToView(p.kind == Kind::Path ? bez(p, 0.5) : p.c);
        const double dist = std::hypot(c.x() - v.x(), c.y() - v.y());
        if (dist <= 7)
            return {i, Part::Center, 1};
        if (std::abs(dist - kRing) <= 5)
            return {i, Part::Ring, 1};
        if (p.kind == Kind::Path && i != m_selected) {
            Hit ph;
            if (handles(i, ph))
                return ph;
        }
    }
    return {};
}

void BlurGalleryTool::press(const ToolEvent& e)
{
    if (!m_active || e.button != Qt::LeftButton)
        return;
    Hit h = hitTest(e.pos);
    if (h.pin >= 0 && h.part == Part::Center && (e.modifiers & Qt::AltModifier)) {
        m_pins.erase(m_pins.begin() + h.pin);
        m_selected = m_pins.empty() ? -1 : int(m_pins.size()) - 1;
        syncSettings();
        refreshPreview(true);
        return;
    }
    if (h.pin < 0) {
        // Empty spot: a new pin of the kind picked in the options bar.
        const Kind k = Kind(std::clamp(m_settings->blurKind, 0, 4));
        Pin p = BlurGallery::defaultPin(k, e.pos, doc()->size());
        if (m_selected >= 0 && m_selected < int(m_pins.size()) && m_pins[size_t(m_selected)].kind == k)
            p.blur = m_pins[size_t(m_selected)].blur; // new pins start like the last one
        m_pins.push_back(p);
        m_selected = int(m_pins.size()) - 1;
        h = {m_selected, Part::Center, 1};
        syncSettings();
    }
    m_selected = h.pin;
    m_drag = h;
    m_dragging = true;
    const Pin& p = m_pins[size_t(h.pin)];
    m_grab = (p.kind == Kind::Path ? bez(p, 0.5) : p.c) - e.pos;
    const QPointF center = m_view->imageToView(p.kind == Kind::Path ? bez(p, 0.5) : p.c);
    m_lastRingAngle = ringAngle(center, m_view->imageToView(e.pos));
    m_hud = h.part == Part::Ring;
    {
        const QPointF d = e.pos - p.c;
        m_angleOffset = p.angle - qRadiansToDegrees(std::atan2(d.y(), d.x()));
    }
    m_throttle.start();
    syncSettings();
    updateView();
}

void BlurGalleryTool::move(const ToolEvent& e)
{
    m_hover = e.pos;
    if (!m_active)
        return;
    if (!m_dragging || m_drag.pin < 0 || m_drag.pin >= int(m_pins.size())) {
        updateView();
        return;
    }
    Pin& p = m_pins[size_t(m_drag.pin)];
    const QPointF local = rot(e.pos - p.c, -p.angle);
    switch (m_drag.part) {
    case Part::Center: {
        const QPointF to = e.pos + m_grab;
        const QPointF d = to - (p.kind == Kind::Path ? bez(p, 0.5) : p.c);
        p.c += d;
        p.p2 += d;
        p.ctrl += d;
        break;
    }
    case Part::Ring: {
        const QPointF center = m_view->imageToView(p.kind == Kind::Path ? bez(p, 0.5) : p.c);
        const double a = ringAngle(center, m_view->imageToView(e.pos));
        double da = a - m_lastRingAngle;
        if (da > 180) da -= 360;
        if (da < -180) da += 360;
        m_lastRingAngle = a;
        const double perDegree = p.kind == Kind::Spin ? 1.0 : 0.5;
        p.blur = std::clamp(p.blur + da * perDegree, 0.0, maxValue(p));
        m_settings->blurValue = int(std::lround(p.blur));
        emit m_view->toolSettingsChanged();
        break;
    }
    case Part::AxisX:
        p.rx = std::max(4.0, std::abs(local.x()));
        if (e.modifiers & Qt::ShiftModifier)
            p.ry = p.rx;
        break;
    case Part::AxisY:
        p.ry = std::max(4.0, std::abs(local.y()));
        if (e.modifiers & Qt::ShiftModifier)
            p.rx = p.ry;
        break;
    case Part::Outline:
    case Part::Turn: {
        // Turns with the pointer, keeping the grabbed point under it. Shift: steps of 15°.
        const QPointF d = e.pos - p.c;
        double a = qRadiansToDegrees(std::atan2(d.y(), d.x())) + m_angleOffset;
        if (e.modifiers & Qt::ShiftModifier)
            a = std::round(a / 15.0) * 15.0;
        p.angle = std::fmod(a + 720.0, 360.0);
        break;
    }
    case Part::Feather: {
        const double e2 = std::hypot(local.x() / std::max(1.0, p.rx), local.y() / std::max(1.0, p.ry));
        p.feather = std::clamp(e2, 0.0, 0.98);
        break;
    }
    case Part::Focus: {
        const QPointF n = rot(QPointF(0, 1), p.angle);
        const double d = std::abs((e.pos - p.c).x() * n.x() + (e.pos - p.c).y() * n.y());
        const double outer = p.focus + p.trans;
        p.focus = std::clamp(d, 0.0, outer - 1);
        p.trans = outer - p.focus;
        break;
    }
    case Part::Fade: {
        const QPointF n = rot(QPointF(0, 1), p.angle);
        const double d = std::abs((e.pos - p.c).x() * n.x() + (e.pos - p.c).y() * n.y());
        p.trans = std::max(1.0, d - p.focus);
        break;
    }
    case Part::PathStart: p.c = e.pos; break;
    case Part::PathEnd: p.p2 = e.pos; break;
    case Part::PathCtrl: p.ctrl = e.pos; break;
    default: break;
    }
    if (m_throttle.elapsed() >= 35) {
        refreshPreview(false);
        m_throttle.restart();
    } else {
        updateView();
    }
}

void BlurGalleryTool::release(const ToolEvent&)
{
    if (!m_dragging)
        return;
    m_dragging = false;
    m_hud = false;
    syncSettings();
    refreshPreview(true);
}

QCursor BlurGalleryTool::cursor() const
{
    if (!m_active)
        return Qt::ArrowCursor;
    const Hit h = hitTest(m_hover);
    switch (h.part) {
    case Part::Center:
    case Part::PathStart:
    case Part::PathEnd:
    case Part::PathCtrl:
        return Qt::SizeAllCursor;
    case Part::Ring:
    case Part::Outline:
    case Part::Turn:
        return Qt::PointingHandCursor;
    case Part::None:
        return Qt::CrossCursor;
    default:
        return Qt::SizeFDiagCursor;
    }
}

bool BlurGalleryTool::key(QKeyEvent* e)
{
    if (!m_active)
        return false;
    switch (e->key()) {
    case Qt::Key_Return:
    case Qt::Key_Enter:
        apply();
        return true;
    case Qt::Key_Escape:
        cancel();
        return true;
    case Qt::Key_Delete:
    case Qt::Key_Backspace:
        if (m_selected >= 0 && m_selected < int(m_pins.size())) {
            m_pins.erase(m_pins.begin() + m_selected);
            m_selected = m_pins.empty() ? -1 : int(m_pins.size()) - 1;
            syncSettings();
            refreshPreview(true);
        }
        return true;
    case Qt::Key_H:
        m_settings->blurShowPins = !m_settings->blurShowPins;
        emit m_view->toolSettingsChanged();
        updateView();
        return true;
    case Qt::Key_P:
        m_settings->blurPreview = !m_settings->blurPreview;
        emit m_view->toolSettingsChanged();
        refreshPreview(true);
        return true;
    default:
        return false;
    }
}

void BlurGalleryTool::paintOverlay(QPainter& p)
{
    if (!m_active)
        return;
    p.save();
    if (!m_overlay.isNull() && m_settings->blurPreview) {
        const QRectF r(m_view->imageToView(QPointF(m_offset)),
                       m_view->imageToView(QPointF(m_offset) + QPointF(m_before.width(), m_before.height())));
        p.setRenderHint(QPainter::SmoothPixmapTransform, true);
        p.drawImage(r, m_overlay);
    }
    if (!m_settings->blurShowPins) {
        p.restore();
        return;
    }
    p.setRenderHint(QPainter::Antialiasing, true);
    const double z = m_view->zoom();
    const QPen dark(QColor(0, 0, 0, 170), 3.0), light(QColor(255, 255, 255, 235), 1.3);
    auto twoTone = [&p, &dark, &light](const std::function<void()>& draw) {
        p.setPen(dark);
        draw();
        p.setPen(light);
        draw();
    };
    auto handleSquare = [&p](const QPointF& c) {
        p.setPen(QPen(Qt::black, 1));
        p.setBrush(Qt::white);
        p.drawRect(QRectF(c - QPointF(3.5, 3.5), QSizeF(7, 7)));
    };
    auto dot = [&p](const QPointF& c, double r) {
        p.setPen(QPen(Qt::black, 1));
        p.setBrush(Qt::white);
        p.drawEllipse(c, r, r);
    };
    for (size_t i = 0; i < m_pins.size(); ++i) {
        const Pin& pin = m_pins[i];
        const bool sel = int(i) == m_selected;
        const QPointF c = m_view->imageToView(pin.c);
        p.setBrush(Qt::NoBrush);
        if (sel && (pin.kind == Kind::Iris || pin.kind == Kind::Spin)) {
            p.save();
            p.translate(c);
            p.rotate(pin.angle);
            const QRectF el(-pin.rx * z, -pin.ry * z, 2 * pin.rx * z, 2 * pin.ry * z);
            twoTone([&] { p.drawEllipse(el); });
            p.restore();
            for (int s : {1, -1}) {
                handleSquare(c + rot(QPointF(s * pin.rx * z, 0), pin.angle));
                handleSquare(c + rot(QPointF(0, s * pin.ry * z), pin.angle));
            }
            const double d45 = std::sqrt(0.5);
            for (int sx : {1, -1})
                for (int sy : {1, -1})
                    dot(c + rot(QPointF(sx * pin.feather * pin.rx * z * d45, sy * pin.feather * pin.ry * z * d45), pin.angle), 3.5);
        } else if (sel && pin.kind == Kind::TiltShift) {
            const QPointF dir = rot(QPointF(1, 0), pin.angle), n = rot(QPointF(0, 1), pin.angle);
            const double far = 6000;
            p.save();
            p.setClipRect(QRectF(m_view->imageToView(QPointF(0, 0)),
                                 m_view->imageToView(QPointF(doc()->width(), doc()->height()))));
            for (int s : {1, -1}) {
                const QPointF a = c + n * (s * pin.focus * z);
                twoTone([&] { p.drawLine(a - dir * far, a + dir * far); });
                const QPointF b = c + n * (s * (pin.focus + pin.trans) * z);
                QPen dd = dark, dl = light;
                dd.setStyle(Qt::DashLine);
                dl.setStyle(Qt::DashLine);
                p.setPen(dd);
                p.drawLine(b - dir * far, b + dir * far);
                p.setPen(dl);
                p.drawLine(b - dir * far, b + dir * far);
                dot(a, 4.5); // turn handle
            }
            p.restore();
        } else if (pin.kind == Kind::Path) {
            QPainterPath path;
            path.moveTo(m_view->imageToView(pin.c));
            path.quadTo(m_view->imageToView(pin.ctrl), m_view->imageToView(pin.p2));
            p.setPen(QPen(QColor(0, 0, 0, 170), 4));
            p.drawPath(path);
            p.setPen(QPen(QColor(70, 150, 255), 2));
            p.drawPath(path);
            // Arrow head at the end.
            const QPointF e = m_view->imageToView(pin.p2);
            QPointF t = m_view->imageToView(pin.p2) - m_view->imageToView(bez(pin, 0.95));
            const double tl = std::hypot(t.x(), t.y());
            if (tl > 0.01) {
                t /= tl;
                const QPointF nn(-t.y(), t.x());
                QPolygonF head({e + t * 4, e - t * 9 + nn * 5, e - t * 9 - nn * 5});
                p.setBrush(QColor(70, 150, 255));
                p.drawPolygon(head);
                p.setBrush(Qt::NoBrush);
            }
            dot(m_view->imageToView(pin.c), 5);
            dot(m_view->imageToView(pin.p2), 5);
            if (sel) {
                p.setPen(QPen(QColor(255, 255, 255, 160), 1, Qt::DotLine));
                p.drawLine(m_view->imageToView(pin.c), m_view->imageToView(pin.ctrl));
                p.drawLine(m_view->imageToView(pin.p2), m_view->imageToView(pin.ctrl));
                handleSquare(m_view->imageToView(pin.ctrl));
            }
        }
        // The pin and its ring: the bright arc shows the amount.
        const QPointF rc = pin.kind == Kind::Path ? m_view->imageToView(bez(pin, 0.5)) : c;
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QColor(0, 0, 0, 150), 7));
        p.drawEllipse(rc, kRing, kRing);
        p.setPen(QPen(QColor(150, 150, 150, 220), 4));
        p.drawEllipse(rc, kRing, kRing);
        const double frac = std::clamp(pin.blur / maxValue(pin), 0.0, 1.0);
        p.setPen(QPen(sel ? QColor(255, 255, 255) : QColor(225, 225, 225), 4, Qt::SolidLine, Qt::FlatCap));
        // drawArc: 1/16 degree, counter-clockwise from 3 o'clock; ours runs clockwise from 12.
        p.drawArc(QRectF(rc - QPointF(kRing, kRing), QSizeF(2 * kRing, 2 * kRing)), 90 * 16,
                  -int(std::max(frac, 0.02) * 360 * 16));
        p.setPen(QPen(Qt::black, 1.2));
        p.setBrush(sel ? QColor(255, 255, 255) : QColor(200, 200, 200));
        p.drawEllipse(rc, 5.5, 5.5);
        if (sel) {
            p.setBrush(QColor(46, 134, 255));
            p.setPen(Qt::NoPen);
            p.drawEllipse(rc, 2.5, 2.5);
        }
        if (sel && m_hud) {
            const QString t = valueText(pin);
            QFont f = p.font();
            f.setPixelSize(12);
            p.setFont(f);
            const QRectF box(rc + QPointF(kRing + 10, -12), QSizeF(QFontMetricsF(f).horizontalAdvance(t) + 14, 22));
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(30, 30, 30, 225));
            p.drawRoundedRect(box, 4, 4);
            p.setPen(Qt::white);
            p.drawText(box, Qt::AlignCenter, t);
        }
    }
    p.restore();
}

void BlurGalleryTool::finish(bool applied)
{
    if (m_layer) {
        m_layer->image = m_before;
        m_layer->offset = m_offset;
        doc()->refresh(QRect(m_offset, m_before.size()));
    }
    m_active = false;
    m_dragging = false;
    m_layer = nullptr;
    m_before = m_small = m_overlay = QImage();
    const QJsonObject result = applied ? m_result : QJsonObject();
    m_pins.clear();
    m_selected = -1;
    updateView();
    emit m_view->blurGalleryFinished(applied, result);
}

void BlurGalleryTool::apply()
{
    if (!m_active)
        return;
    m_result = params();
    finish(!m_pins.empty());
}

void BlurGalleryTool::cancel()
{
    if (!m_active)
        return;
    finish(false);
}
