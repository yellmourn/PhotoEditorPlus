#include "tools/MyPaintTool.h"

#include "CanvasView.h"
#include "Document.h"
#include "HighBit.h"
#include "Layer.h"

#include <algorithm>

MyPaintTool::MyPaintTool(CanvasView* view, ToolSettings* settings) : MaskBrushBase(view, settings)
{
    m_still.setInterval(25);
    QObject::connect(&m_still, &QTimer::timeout, m_view, [this] {
        if (!m_painting || m_clock.elapsed() < 20)
            return;
        go(m_last, double(m_clock.restart()) / 1000.0);
        show();
    });
}

void MyPaintTool::press(const ToolEvent& e)
{
    if (e.button != Qt::LeftButton || m_painting)
        return;
    Document* d = doc();
    if (d->maskEditing() || d->quickMask()) {
        status("MyPaint brushes paint on layers. Use the Brush tool for masks.");
        return;
    }
    Layer* l = ToolUtil::paintableLayer(m_view, d);
    if (!l)
        return;
    ToolUtil::ensureCoversCanvas(l, d->size());
    m_layer = l;
    m_keepAlpha = l->isBackground || l->isLocked(Layer::LockTransparency);
    m_base = d->beginStrokePixels(l);
    if (m_base.constBits() == l->image.constBits())
        l->image = m_base.copy();
    const int bits = HighBit::depth(d);
    m_surface = std::make_unique<MyPaint::Surface>(bits == 32 ? HighBit::mergedFloat(*l, m_base)
                                                   : bits == 16 ? HighBit::merged16(*l, m_base) : m_base);
    const MyPaint::Preset& preset = MyPaint::preset(m_settings->myPaintBrush);
    const BrushParams& b = m_settings->brushFor(int(ToolId::MyPaint));
    m_brush.load(preset.settings);
    m_brush.setColor(m_settings->foreground);
    m_brush.setSize(b.size);
    m_brush.setOpacity(b.opacity / 100.0);
    m_brush.setErase(m_settings->myPaintErase || (e.modifiers & Qt::AltModifier));
    m_strokeRect = QRect();
    m_pen = e;
    m_painting = true;
    const QPointF start = m_guide.begin(d, e.pos, m_view->zoom(), CanvasView::viewOptions().drawGuides && CanvasView::viewOptions().extras);
    m_last = start;
    m_brush.begin(*m_surface, start - m_layer->offset, m_view->zoom());
    m_clock.start();
    go(start, 0.005);
    show();
    m_still.start();
}

void MyPaintTool::go(const QPointF& p, double seconds)
{
    const double pressure = m_pen.fromPen ? m_pen.pressure : 0.5; // a mouse presses half, as in MyPaint
    m_brush.to(*m_surface, p - m_layer->offset, pressure, {m_pen.tiltX / 60.0, m_pen.tiltY / 60.0}, seconds, m_view->zoom(), m_pen.rotation);
    m_last = p;
}

void MyPaintTool::move(const ToolEvent& e)
{
    m_hover = e.pos;
    m_hoverValid = true;
    if (m_painting) {
        m_pen = e;
        const std::vector<QPointF> way = m_guide.to(e.pos, m_view->zoom());
        const double seconds = std::min(0.5, double(m_clock.restart()) / 1000.0);
        for (const QPointF& p : way)
            go(p, seconds / double(way.size()));
        show();
    }
    updateView();
}

void MyPaintTool::show()
{
    const QRect r = m_surface->takeDirty();
    if (r.isEmpty() || !m_layer)
        return;
    Document* d = doc();
    QImage& img = m_layer->image;
    const bool selected = d->hasSelection();
    for (int y = r.top(); y <= r.bottom(); ++y) {
        QRgb* o = reinterpret_cast<QRgb*>(img.scanLine(y));
        const QRgb* was = reinterpret_cast<const QRgb*>(m_base.constScanLine(y));
        const int dy = y + m_layer->offset.y();
        for (int x = r.left(); x <= r.right(); ++x) {
            const float* p = m_surface->pixel(x, y);
            float v[4] = {p[0], p[1], p[2], p[3]};
            if (m_keepAlpha) { // same transparency as before
                const float a = float(qAlpha(was[x])) / 255.f;
                for (int i = 0; i < 3; ++i)
                    v[i] = p[3] > 0 ? p[i] / p[3] * a : 0;
                if (p[3] < a) // paint that was taken away: the old color stays that much
                    for (int i = 0; i < 3; ++i) {
                        const int w = i == 0 ? qRed(was[x]) : i == 1 ? qGreen(was[x]) : qBlue(was[x]);
                        v[i] = p[i] + float(w) / 255.f * (a - p[3]) / std::max(a, 1e-4f);
                    }
                v[3] = a;
            }
            if (selected) {
                const int dx = x + m_layer->offset.x();
                const int s = dx >= 0 && dy >= 0 && dx < d->width() && dy < d->height() ? d->selectionAt(dx, dy) : 0;
                if (s < 255) {
                    const float k = float(s) / 255.f;
                    const int w[4] = {qRed(was[x]), qGreen(was[x]), qBlue(was[x]), qAlpha(was[x])};
                    for (int i = 0; i < 4; ++i)
                        v[i] = float(w[i]) / 255.f + (v[i] - float(w[i]) / 255.f) * k;
                }
            }
            o[x] = HighBit::to8(v);
        }
    }
    m_strokeRect |= r;
    d->refresh(r.translated(m_layer->offset));
}

void MyPaintTool::finish()
{
    if (!m_painting)
        return;
    m_painting = false;
    m_still.stop();
    Document* d = doc();
    if (m_layer && !m_strokeRect.isEmpty()) {
        const int bits = HighBit::depth(d);
        if (bits > 8 && !d->hasSelection() && !m_keepAlpha) {
            // The fine steps of the stroke as well.
            QImage deep = bits == 32 ? HighBit::mergedFloat(*m_layer, m_base) : HighBit::merged16(*m_layer, m_base);
            for (int y = m_strokeRect.top(); y <= m_strokeRect.bottom(); ++y)
                for (int x = m_strokeRect.left(); x <= m_strokeRect.right(); ++x) {
                    const float* p = m_surface->pixel(x, y);
                    if (bits == 32)
                        std::copy_n(p, 4, reinterpret_cast<float*>(deep.scanLine(y)) + size_t(x) * 4);
                    else
                        reinterpret_cast<QRgba64*>(deep.scanLine(y))[x] = HighBit::to16(p);
                }
            HighBit::setHi(m_layer, deep, bits);
            d->commit("MyPaint Brush");
        } else {
            d->commitRegion("MyPaint Brush", m_strokeRect.translated(m_layer->offset), true);
        }
    }
    m_layer = nullptr;
    m_surface.reset();
    m_base = QImage();
}

void MyPaintTool::release(const ToolEvent& e)
{
    if (!m_painting)
        return;
    const double seconds = std::min(0.5, double(m_clock.restart()) / 1000.0);
    // Off the paper; slow brushes catch up a little.
    m_pen = e;
    m_pen.fromPen = true;
    m_pen.pressure = 0;
    go(m_last, seconds + 0.005);
    show();
    finish();
    updateView();
}

void MyPaintTool::deactivate()
{
    finish();
    m_hoverValid = false;
}
