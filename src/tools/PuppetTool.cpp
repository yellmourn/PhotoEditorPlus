#include "tools/PuppetTool.h"

#include "CanvasView.h"
#include "Document.h"
#include "Layer.h"

#include <QKeyEvent>
#include <QPainter>

#include <algorithm>
#include <cmath>

namespace {
const double kPreviewSide = 1400.0; // longest side of the image bent while dragging
const qint64 kFullOnRelease = 9'000'000; // pixels: up to this, the full size is drawn when a drag ends
}

bool PuppetTool::begin(const QJsonObject& start)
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
        status("Select a layer with pixels to use Puppet Warp.");
        return false;
    }
    m_layer = l;
    m_before = l->image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    m_offset = l->offset;
    m_k = std::min(1.0, kPreviewSide / std::max(m_before.width(), m_before.height()));
    m_small = m_k < 1 ? m_before.scaled(m_before.size() * m_k, Qt::IgnoreAspectRatio, Qt::SmoothTransformation) : m_before;
    m_settings->puppetMode = std::clamp(start.value("mode").toInt(m_settings->puppetMode), 0, 2);
    m_settings->puppetDensity = std::clamp(start.value("density").toInt(m_settings->puppetDensity), 0, 2);
    m_settings->puppetExpansion = start.value("expansion").toInt(m_settings->puppetExpansion);
    m_pins = Puppet::pinsFromJson(start);
    m_selected = -1;
    m_drag = false;
    m_active = true;
    m_lastDirty = QRect(m_offset, m_before.size());
    rebuild();
    status("Click to add pins, drag a pin to bend. Alt+click removes a pin. Enter applies, Esc cancels.");
    return true;
}

void PuppetTool::rebuild()
{
    m_mesh = Puppet::build(m_before, m_offset, m_settings->puppetDensity, m_settings->puppetExpansion);
    const QPoint po(int(std::round(m_offset.x() * m_k)), int(std::round(m_offset.y() * m_k)));
    m_smallMesh = Puppet::build(m_small, po, m_settings->puppetDensity, int(m_settings->puppetExpansion * m_k));
    redeform(true);
}

void PuppetTool::redeform(bool full)
{
    if (!m_active || !m_layer)
        return;
    const auto mode = Puppet::Mode(m_settings->puppetMode);
    Puppet::deform(m_mesh, m_pins, mode);
    QImage out;
    const bool big = qint64(m_before.width()) * m_before.height() > kFullOnRelease;
    if (m_k >= 1 || (full && !big)) {
        Puppet::render(m_before, m_offset, m_mesh, out);
    } else {
        std::vector<Puppet::Pin> sp = m_pins;
        for (auto& p : sp) {
            p.from *= m_k;
            p.to *= m_k;
        }
        Puppet::deform(m_smallMesh, sp, mode);
        const QPoint po(int(std::round(m_offset.x() * m_k)), int(std::round(m_offset.y() * m_k)));
        QImage small;
        Puppet::render(m_small, po, m_smallMesh, small);
        out = small.scaled(m_before.size(), Qt::IgnoreAspectRatio,
                           full ? Qt::SmoothTransformation : Qt::FastTransformation);
    }
    if (m_pins.empty())
        out = m_before;
    m_layer->image = out;
    m_layer->offset = m_offset;
    doc()->refresh(m_lastDirty);
    updateView();
}

QJsonObject PuppetTool::params() const
{
    return Puppet::toJson(m_pins, Puppet::Mode(m_settings->puppetMode), m_settings->puppetDensity,
                          m_settings->puppetExpansion);
}

void PuppetTool::optionsChanged()
{
    if (m_active)
        rebuild();
}

void PuppetTool::removeAllPins()
{
    m_pins.clear();
    m_selected = -1;
    redeform(true);
}

int PuppetTool::pinAt(const QPointF& docPos) const
{
    const QPointF v = m_view->imageToView(docPos);
    for (int i = int(m_pins.size()) - 1; i >= 0; --i) {
        const QPointF d = m_view->imageToView(m_pins[size_t(i)].to) - v;
        if (std::hypot(d.x(), d.y()) <= 8)
            return i;
    }
    return -1;
}

void PuppetTool::addPinAt(const QPointF& docPos)
{
    // The new pin holds the original point that shows here now (undo the bend by a few steps).
    QPointF from = docPos;
    if (!m_pins.empty())
        for (int it = 0; it < 30; ++it)
            from += (docPos - Puppet::map(from, m_pins, Puppet::Mode(m_settings->puppetMode))) * 0.8;
    m_pins.push_back({from, docPos});
    m_selected = int(m_pins.size()) - 1;
    redeform(true);
}

void PuppetTool::dragPin(int index, const QPointF& to, bool final)
{
    if (index < 0 || index >= int(m_pins.size()))
        return;
    m_pins[size_t(index)].to = to;
    redeform(final);
}

void PuppetTool::press(const ToolEvent& e)
{
    if (!m_active || e.button != Qt::LeftButton)
        return;
    const int hit = pinAt(e.pos);
    if (hit >= 0 && (e.modifiers & Qt::AltModifier)) {
        m_pins.erase(m_pins.begin() + hit);
        m_selected = -1;
        redeform(true);
        return;
    }
    if (hit >= 0) {
        m_selected = hit;
        m_drag = true;
        m_grab = e.pos - m_pins[size_t(hit)].to;
        updateView();
        return;
    }
    addPinAt(e.pos);
    m_drag = true;
    m_grab = QPointF();
}

void PuppetTool::move(const ToolEvent& e)
{
    m_hover = e.pos;
    if (m_drag && m_selected >= 0)
        dragPin(m_selected, e.pos - m_grab, false);
}

void PuppetTool::release(const ToolEvent&)
{
    if (m_drag) {
        m_drag = false;
        redeform(true);
    }
}

QCursor PuppetTool::cursor() const
{
    return m_active && pinAt(m_hover) >= 0 ? Qt::SizeAllCursor : Qt::CrossCursor;
}

bool PuppetTool::key(QKeyEvent* e)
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
        if (m_selected >= 0) {
            m_pins.erase(m_pins.begin() + m_selected);
            m_selected = -1;
            redeform(true);
        }
        return true;
    default:
        return false;
    }
}

void PuppetTool::paintOverlay(QPainter& p)
{
    if (!m_active)
        return;
    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);
    if (m_settings->puppetShowMesh) {
        p.setPen(QPen(QColor(80, 80, 80, 190), 0));
        const Puppet::Mesh& m = m_mesh;
        auto v = [&](int i, int j) { return m_view->imageToView(m.dst[size_t(j) * (m.cols + 1) + i]); };
        for (int j = 0; j < m.rows; ++j)
            for (int i = 0; i < m.cols; ++i) {
                if (!m.cell[size_t(j) * m.cols + i])
                    continue;
                const QPointF a = v(i, j), b = v(i + 1, j), c = v(i + 1, j + 1), d = v(i, j + 1);
                p.drawLine(a, b);
                p.drawLine(b, c);
                p.drawLine(c, d);
                p.drawLine(d, a);
                p.drawLine(a, c);
            }
    }
    for (size_t i = 0; i < m_pins.size(); ++i) {
        const QPointF c = m_view->imageToView(m_pins[i].to);
        p.setPen(QPen(Qt::black, 1.2));
        p.setBrush(QColor(255, 220, 0));
        p.drawEllipse(c, 6, 6);
        if (int(i) == m_selected) {
            p.setBrush(Qt::black);
            p.drawEllipse(c, 2.5, 2.5);
        }
    }
    p.restore();
}

void PuppetTool::finish(bool applied)
{
    // Put the layer back as it was; MainWindow applies the result as a filter (one history step).
    if (m_layer) {
        m_layer->image = m_before;
        m_layer->offset = m_offset;
        doc()->refresh(m_lastDirty);
    }
    m_active = false;
    m_drag = false;
    m_layer = nullptr;
    m_before = m_small = QImage();
    m_mesh = m_smallMesh = Puppet::Mesh();
    const QJsonObject result = applied ? m_result : QJsonObject();
    m_pins.clear();
    m_selected = -1;
    updateView();
    emit m_view->puppetFinished(applied, result);
}

void PuppetTool::apply()
{
    if (!m_active)
        return;
    m_result = params();
    finish(!m_pins.empty());
}

void PuppetTool::cancel()
{
    if (!m_active)
        return;
    finish(false);
}
