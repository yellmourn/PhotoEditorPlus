#include "tools/RelightTool.h"

#include "CanvasView.h"
#include "Document.h"
#include "Filters.h"
#include "Layer.h"

#include <QKeyEvent>
#include <QPainter>

#include <algorithm>
#include <cmath>

namespace {
const double kPreviewSide = 1000.0;
const qint64 kFullOnRelease = 8'000'000;
}

bool RelightTool::begin()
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
        status("Select a layer with pixels to relight.");
        return false;
    }
    m_layer = l;
    m_before = l->image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    m_offset = l->offset;
    m_k = std::min(1.0, kPreviewSide / std::max(m_before.width(), m_before.height()));
    m_small = m_k < 1 ? m_before.scaled(m_before.size() * m_k, Qt::IgnoreAspectRatio, Qt::SmoothTransformation) : m_before;
    // Start from the filter's defaults, keeping what was used last time.
    if (const Filters::Def* def = Filters::find("relight")) {
        QJsonObject p = Filters::defaults(*def);
        for (auto it = m_settings->relight.begin(); it != m_settings->relight.end(); ++it)
            p[it.key()] = it.value();
        m_settings->relight = p;
    }
    m_drag = 0;
    m_active = true;
    m_lastDirty = QRect(m_offset, m_before.size());
    status("Drag the light to move it, drag its ring to change its reach. Enter applies, Esc cancels.");
    redraw(true);
    return true;
}

QJsonObject RelightTool::params() const
{
    return m_settings->relight;
}

QPointF RelightTool::lightPos() const
{
    const QSize ds = doc()->size();
    return QPointF(m_settings->relight.value("x").toDouble(25) / 100.0 * ds.width(),
                   m_settings->relight.value("y").toDouble(25) / 100.0 * ds.height());
}

double RelightTool::ringRadius() const
{
    const QSize ds = doc()->size();
    // The filter's falloff is 1 / (1 + 4 (d / reach)^2): half as bright at reach / 2.
    return m_settings->relight.value("reach").toDouble(80) / 100.0 * std::hypot(ds.width(), ds.height()) / 2.0;
}

int RelightTool::hit(const QPointF& docPos) const
{
    const QPointF v = m_view->imageToView(docPos);
    const QPointF c = m_view->imageToView(lightPos());
    const double d = std::hypot(v.x() - c.x(), v.y() - c.y());
    if (d <= 12)
        return 1;
    const double ring = ringRadius() * m_view->zoom();
    if (std::abs(d - ring) <= 6)
        return 2;
    return 0;
}

void RelightTool::redraw(bool full)
{
    if (!m_active || !m_layer)
        return;
    const QSize ds = doc()->size();
    QImage out;
    const bool big = qint64(m_before.width()) * m_before.height() > kFullOnRelease;
    if (m_k >= 1 || (full && !big)) {
        out = m_before.copy();
        Filters::Context c;
        c.docSize = ds;
        c.offset = m_offset;
        Filters::run("relight", out, m_settings->relight, c);
    } else {
        QImage small = m_small.copy();
        Filters::Context c;
        c.docSize = QSize(std::max(1, int(std::round(ds.width() * m_k))), std::max(1, int(std::round(ds.height() * m_k))));
        c.offset = QPoint(int(std::round(m_offset.x() * m_k)), int(std::round(m_offset.y() * m_k)));
        QJsonObject p = m_settings->relight;
        p["smooth"] = std::max(1.0, p.value("smooth").toDouble(8) * m_k);
        Filters::run("relight", small, p, c);
        out = small.scaled(m_before.size(), Qt::IgnoreAspectRatio, full ? Qt::SmoothTransformation : Qt::FastTransformation);
    }
    m_layer->image = out;
    m_layer->offset = m_offset;
    doc()->refresh(m_lastDirty);
    updateView();
}

void RelightTool::optionsChanged()
{
    redraw(true);
}

void RelightTool::moveLight(const QPointF& docPos, bool final)
{
    const QSize ds = doc()->size();
    m_settings->relight["x"] = std::clamp(qRound(docPos.x() / ds.width() * 100.0), 0, 100);
    m_settings->relight["y"] = std::clamp(qRound(docPos.y() / ds.height() * 100.0), 0, 100);
    redraw(final);
}

void RelightTool::press(const ToolEvent& e)
{
    if (!m_active || e.button != Qt::LeftButton)
        return;
    m_drag = hit(e.pos);
    if (m_drag == 1) {
        m_grab = e.pos - lightPos();
    } else if (m_drag == 0) {
        // Click anywhere: the light jumps there and follows the pointer.
        m_drag = 1;
        m_grab = QPointF();
        moveLight(e.pos, false);
    }
}

void RelightTool::move(const ToolEvent& e)
{
    m_hover = e.pos;
    if (m_drag == 1) {
        moveLight(e.pos - m_grab, false);
    } else if (m_drag == 2) {
        const QSize ds = doc()->size();
        const QPointF c = lightPos();
        const double r = std::hypot(e.pos.x() - c.x(), e.pos.y() - c.y());
        const double reach = r * 2.0 / std::hypot(ds.width(), ds.height()) * 100.0;
        m_settings->relight["reach"] = std::clamp(qRound(reach), 5, 300);
        redraw(false);
    } else {
        updateView();
    }
}

void RelightTool::release(const ToolEvent&)
{
    if (m_drag) {
        m_drag = 0;
        redraw(true);
        emit m_view->toolSettingsChanged();
    }
}

QCursor RelightTool::cursor() const
{
    if (!m_active)
        return Qt::CrossCursor;
    switch (hit(m_hover)) {
    case 1: return Qt::SizeAllCursor;
    case 2: return Qt::SizeFDiagCursor;
    default: return Qt::CrossCursor;
    }
}

bool RelightTool::key(QKeyEvent* e)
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
    default:
        return false;
    }
}

void RelightTool::paintOverlay(QPainter& p)
{
    if (!m_active)
        return;
    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);
    const QPointF c = m_view->imageToView(lightPos());
    const double ring = ringRadius() * m_view->zoom();
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(QColor(0, 0, 0, 150), 3));
    p.drawEllipse(c, ring, ring);
    p.setPen(QPen(QColor(255, 255, 255, 220), 1.2, Qt::DashLine));
    p.drawEllipse(c, ring, ring);
    // The light: a small sun.
    const QColor lc = QColor::fromRgba(QRgb(quint32(m_settings->relight.value("color").toDouble(double(qRgb(255, 244, 225))))));
    p.setPen(QPen(Qt::black, 1.2));
    for (int i = 0; i < 8; ++i) {
        const double a = i * 3.14159265358979 / 4;
        const QPointF dir(std::cos(a), std::sin(a));
        p.setPen(QPen(Qt::black, 3, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(c + dir * 10, c + dir * 15);
        p.setPen(QPen(QColor(255, 220, 60), 1.4, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(c + dir * 10, c + dir * 15);
    }
    p.setPen(QPen(Qt::black, 1.2));
    p.setBrush(lc);
    p.drawEllipse(c, 7, 7);
    p.restore();
}

void RelightTool::finish(bool applied)
{
    if (m_layer) {
        m_layer->image = m_before;
        m_layer->offset = m_offset;
        doc()->refresh(m_lastDirty);
    }
    m_active = false;
    m_drag = 0;
    m_layer = nullptr;
    m_before = m_small = QImage();
    const QJsonObject result = applied ? m_result : QJsonObject();
    updateView();
    emit m_view->relightFinished(applied, result);
}

void RelightTool::apply()
{
    if (!m_active)
        return;
    m_result = params();
    finish(true);
}

void RelightTool::cancel()
{
    if (!m_active)
        return;
    finish(false);
}
