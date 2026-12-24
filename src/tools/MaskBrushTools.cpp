#include "tools/MaskBrushTools.h"

#include "Adjustments.h"
#include "CanvasView.h"
#include "Document.h"
#include "Layer.h"
#include "HighBit.h"
#include "ToolSettings.h"
#include "tools/Tool.h"

#include <QPainter>

#include <algorithm>
#include <cmath>

namespace MaskBrush {

QRect dab(QImage& gray, const QPoint& offset, const QPointF& at, double diameter, double hardness, double strength,
          bool erase)
{
    const double r = std::max(0.5, diameter / 2.0);
    const QPointF c = at - QPointF(offset);
    const QRect area = QRect(int(std::floor(c.x() - r)), int(std::floor(c.y() - r)), int(std::ceil(2 * r)) + 2,
                             int(std::ceil(2 * r)) + 2)
                           .intersected(gray.rect());
    if (area.isEmpty())
        return {};
    const double inner = r * std::clamp(hardness, 0.0, 0.99);
    const double top = 255.0 * std::clamp(strength, 0.0, 1.0);
    for (int y = area.top(); y <= area.bottom(); ++y) {
        uchar* line = gray.scanLine(y);
        for (int x = area.left(); x <= area.right(); ++x) {
            const double d = std::hypot(x + 0.5 - c.x(), y + 0.5 - c.y());
            if (d >= r)
                continue;
            double f = 1.0;
            if (d > inner) {
                const double t = (d - inner) / (r - inner);
                f = 1.0 - t * t * (3 - 2 * t);
            }
            const int v = int(top * f + 0.5);
            if (erase)
                line[x] = uchar(std::min<int>(line[x], 255 - v));
            else
                line[x] = uchar(std::max<int>(line[x], v));
        }
    }
    return area.translated(offset);
}

} // namespace MaskBrush

// ------------------------------------------------------------------ shared stroke

double MaskBrushBase::diameter() const
{
    return std::max(1, m_settings->brushFor(int(brushId())).size);
}

void MaskBrushBase::beginStroke(const QPointF& at)
{
    m_painting = true;
    m_last = at;
    stamp(at);
}

void MaskBrushBase::move(const ToolEvent& e)
{
    m_hover = e.pos;
    m_hoverValid = true;
    if (!m_painting) {
        updateView();
        return;
    }
    const double spacing = std::max(1.0, diameter() * 0.12);
    QPointF d = e.pos - m_last;
    double len = std::hypot(d.x(), d.y());
    while (len >= spacing) {
        m_last += d / len * spacing;
        stamp(m_last);
        d = e.pos - m_last;
        len = std::hypot(d.x(), d.y());
    }
    updateView();
}

void MaskBrushBase::paintOverlay(QPainter& p)
{
    if (!m_hoverValid)
        return;
    const QPointF c = m_view->imageToView(m_hover);
    const double r = diameter() / 2.0 * m_view->zoom();
    p.setRenderHint(QPainter::Antialiasing);
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(QColor(0, 0, 0, 160), 1));
    p.drawEllipse(c, r + 1, r + 1);
    p.setPen(QPen(QColor(255, 255, 255, 220), 1));
    p.drawEllipse(c, r, r);
    p.drawLine(c - QPointF(3, 0), c + QPointF(3, 0));
    p.drawLine(c - QPointF(0, 3), c + QPointF(0, 3));
}

// ------------------------------------------------------------------ Selection Brush

void SelectionBrushTool::press(const ToolEvent& e)
{
    if (e.button != Qt::LeftButton)
        return;
    Document* d = doc();
    if (d->hasSelection()) {
        m_mask = d->selection().convertToFormat(QImage::Format_Grayscale8);
    } else {
        m_mask = QImage(d->size(), QImage::Format_Grayscale8);
        m_mask.fill(0);
    }
    m_overlay = QImage(d->size(), QImage::Format_ARGB32_Premultiplied);
    m_overlay.fill(Qt::transparent);
    m_erase = (m_settings->selBrushMode == 1) != bool(e.modifiers & Qt::AltModifier);
    beginStroke(e.pos);
    updateView();
}

void SelectionBrushTool::stamp(const QPointF& at)
{
    const BrushParams& b = m_settings->brushFor(int(ToolId::SelectionBrush));
    const QRect r = MaskBrush::dab(m_mask, QPoint(), at, diameter(), b.hardness / 100.0, b.opacity / 100.0, m_erase);
    // Tint: blue where selected, so the painted area shows before the outline is redrawn.
    for (int y = r.top(); y <= r.bottom(); ++y) {
        const uchar* s = m_mask.constScanLine(y);
        QRgb* o = reinterpret_cast<QRgb*>(m_overlay.scanLine(y));
        for (int x = r.left(); x <= r.right(); ++x) {
            const int a = s[x] * 110 / 255;
            o[x] = qRgba(30 * a / 255, 140 * a / 255, 235 * a / 255, a);
        }
    }
}

void SelectionBrushTool::release(const ToolEvent&)
{
    if (!m_painting)
        return;
    m_painting = false;
    doc()->setSelection(m_mask, "Selection Brush");
    m_mask = QImage();
    m_overlay = QImage();
    updateView();
}

void SelectionBrushTool::deactivate()
{
    if (m_painting) {
        m_painting = false;
        doc()->setSelection(m_mask, "Selection Brush");
    }
    m_mask = QImage();
    m_overlay = QImage();
    m_hoverValid = false;
}

void SelectionBrushTool::paintOverlay(QPainter& p)
{
    if (!m_overlay.isNull()) {
        const QRectF r(m_view->imageToView(QPointF(0, 0)), m_view->imageToView(QPointF(m_overlay.width(), m_overlay.height())));
        p.drawImage(r, m_overlay);
    }
    MaskBrushBase::paintOverlay(p);
}

// ------------------------------------------------------------------ Adjustment Brush

const std::vector<int>& AdjustmentBrushTool::kinds()
{
    static const std::vector<int> k = {int(AdjKind::Light), int(AdjKind::ColorVibrance), int(AdjKind::ClarityDehaze),
                                       int(AdjKind::Grain), int(AdjKind::Exposure), int(AdjKind::HueSaturation),
                                       int(AdjKind::Curves), int(AdjKind::BrightnessContrast)};
    return k;
}

QStringList AdjustmentBrushTool::kindNames()
{
    QStringList n;
    for (int k : kinds())
        n << Adjustments::name(AdjKind(k));
    return n;
}

QJsonObject AdjustmentBrushTool::startParams(int k)
{
    const AdjKind kind = AdjKind(k);
    QJsonObject p = Adjustments::defaults(kind);
    // Start with a visible change so the painted area shows; the sliders are in Properties.
    if (kind == AdjKind::Light)
        p["exposure"] = 0.5;
    else if (kind == AdjKind::ColorVibrance)
        p["saturation"] = 25;
    else if (kind == AdjKind::ClarityDehaze)
        p["clarity"] = 40;
    else if (kind == AdjKind::Exposure)
        p["exposure"] = 0.5;
    else if (kind == AdjKind::HueSaturation)
        p["saturation"] = 25;
    else if (kind == AdjKind::BrightnessContrast)
        p["brightness"] = 25;
    return p;
}

QJsonObject AdjustmentBrushTool::pixelParams(const ToolSettings* s, int k)
{
    const QJsonValue v = s->adjBrushPixelParams.value(QString::number(k));
    return v.isObject() ? v.toObject() : startParams(k);
}

Layer* AdjustmentBrushTool::newBrushLayer(Document* d, int k)
{
    const AdjKind kind = AdjKind(k);
    auto layer = std::make_shared<Layer>();
    layer->name = d->nextLayerName(Adjustments::name(kind));
    const QJsonObject p = startParams(k);
    layer->adjustment = std::make_shared<AdjustmentData>(AdjustmentData{kind, p});
    layer->mask.image = QImage(d->size(), QImage::Format_Grayscale8);
    layer->mask.image.fill(0);
    layer->mask.defaultColor = 0;
    Layer* raw = d->insertLayer(layer);
    d->setMaskEditing(true);
    return raw;
}

Layer* AdjustmentBrushTool::target() const
{
    Layer* a = doc()->activeLayer();
    return a && a->adjustment ? a : nullptr;
}

void AdjustmentBrushTool::press(const ToolEvent& e)
{
    if (e.button != Qt::LeftButton)
        return;
    Document* d = doc();
    m_created = false;
    m_pixelLayer = nullptr;
    if (m_settings->adjBrushPixels && !target()) {
        // Straight onto the layer's pixels: adjust a copy once, then brush it in.
        Layer* l = ToolUtil::paintableLayer(m_view, d);
        if (!l)
            return;
        ToolUtil::ensureCoversCanvas(l, d->size());
        const auto& ks = kinds();
        const int k = ks[size_t(std::clamp(m_settings->adjBrushKind, 0, int(ks.size()) - 1))];
        m_base = l->image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        m_adjusted = Adjustments::apply(m_base, AdjustmentData{AdjKind(k), pixelParams(m_settings, k)}, l, d)
                         .convertToFormat(QImage::Format_ARGB32_Premultiplied);
        if (m_adjusted.size() != m_base.size())
            return;
        m_amount = QImage(m_base.size(), QImage::Format_Grayscale8);
        m_amount.fill(0);
        m_pixelLayer = l;
        m_strokeRect = QRect();
        m_erase = false;
        beginStroke(e.pos);
        return;
    }
    Layer* t = m_settings->adjBrushNew ? nullptr : target();
    if (!t) {
        const auto& ks = kinds();
        t = newBrushLayer(d, ks[size_t(std::clamp(m_settings->adjBrushKind, 0, int(ks.size()) - 1))]);
        m_created = true;
        m_settings->adjBrushNew = false;
        emit m_view->toolSettingsChanged();
        emit m_view->panelRequested("Properties");
    }
    if (!t || d->refusesEdit(t))
        return;
    t->mask.ensureCovers(QRect(QPoint(), d->size()));
    m_erase = bool(e.modifiers & Qt::AltModifier);
    beginStroke(e.pos);
}

void AdjustmentBrushTool::stampPixels(const QPointF& at)
{
    Layer* l = m_pixelLayer;
    const BrushParams& b = m_settings->brushFor(int(ToolId::AdjustmentBrush));
    const QRect r = MaskBrush::dab(m_amount, l->offset, at, diameter(), b.hardness / 100.0, b.opacity / 100.0, false);
    if (r.isEmpty())
        return;
    Document* d = doc();
    const QRect lr = r.translated(-l->offset);
    QImage& img = l->image; // painted in place (undo keeps the copy made before the stroke)
    for (int y = lr.top(); y <= lr.bottom(); ++y) {
        const uchar* a = m_amount.constScanLine(y);
        const QRgb* bs = reinterpret_cast<const QRgb*>(m_base.constScanLine(y));
        const QRgb* ad = reinterpret_cast<const QRgb*>(m_adjusted.constScanLine(y));
        QRgb* o = reinterpret_cast<QRgb*>(img.scanLine(y));
        for (int x = lr.left(); x <= lr.right(); ++x) {
            int k = a[x];
            const QPoint dp = QPoint(x, y) + l->offset;
            if (d->hasSelection())
                k = k * d->selectionAt(dp.x(), dp.y()) / 255;
            const QRgb p = bs[x], q = ad[x];
            auto mix = [k](int u, int v) { return u + (v - u) * k / 255; };
            o[x] = qRgba(mix(qRed(p), qRed(q)), mix(qGreen(p), qGreen(q)), mix(qBlue(p), qBlue(q)), mix(qAlpha(p), qAlpha(q)));
        }
    }
    m_strokeRect |= r;
    d->refresh(r);
}

void AdjustmentBrushTool::stamp(const QPointF& at)
{
    if (m_pixelLayer) {
        stampPixels(at);
        return;
    }
    Layer* t = target();
    if (!t)
        return;
    const BrushParams& b = m_settings->brushFor(int(ToolId::AdjustmentBrush));
    const QRect r = MaskBrush::dab(t->mask.image, t->mask.offset, at, diameter(), b.hardness / 100.0, b.opacity / 100.0,
                                   m_erase);
    if (r.isEmpty())
        return;
    if (m_overlayLayer == t && m_overlay.size() == t->mask.image.size()) {
        // Keep the red overlay in step (painting in place doesn't change the image's key).
        const QRect lr = r.translated(-t->mask.offset);
        for (int y = lr.top(); y <= lr.bottom(); ++y) {
            const uchar* s = t->mask.image.constScanLine(y);
            QRgb* o = reinterpret_cast<QRgb*>(m_overlay.scanLine(y));
            for (int x = lr.left(); x <= lr.right(); ++x) {
                const int a = s[x] * 100 / 255;
                o[x] = qRgba(230 * a / 255, 40 * a / 255, 40 * a / 255, a);
            }
        }
        m_overlayKey = t->mask.image.cacheKey();
    }
    doc()->refresh(r);
}

void AdjustmentBrushTool::release(const ToolEvent&)
{
    if (!m_painting)
        return;
    m_painting = false;
    if (m_pixelLayer) {
        if (HighBit::has(*m_pixelLayer))
            HighBit::set16(m_pixelLayer, HighBit::mergedHi(*m_pixelLayer)); // keep the deep copy in step
        m_pixelLayer = nullptr;
        m_base = m_adjusted = m_amount = QImage();
        if (!m_strokeRect.isEmpty())
            doc()->commitRegion("Adjustment Brush", m_strokeRect);
        return;
    }
    doc()->commit(m_created ? "Adjustment Brush (new layer)" : "Adjustment Brush");
    m_created = false;
}

QImage AdjustmentBrushTool::overlayFor(Layer* layer) const
{
    const QImage& m = layer->mask.image;
    if (m_overlayLayer != layer || m_overlayKey != m.cacheKey() || m_overlay.size() != m.size()) {
        m_overlay = QImage(m.size(), QImage::Format_ARGB32_Premultiplied);
        for (int y = 0; y < m.height(); ++y) {
            const uchar* s = m.constScanLine(y);
            QRgb* o = reinterpret_cast<QRgb*>(m_overlay.scanLine(y));
            for (int x = 0; x < m.width(); ++x) {
                const int a = s[x] * 100 / 255;
                o[x] = qRgba(230 * a / 255, 40 * a / 255, 40 * a / 255, a);
            }
        }
        m_overlayLayer = layer;
        m_overlayKey = m.cacheKey();
    }
    return m_overlay;
}

void AdjustmentBrushTool::paintOverlay(QPainter& p)
{
    Layer* t = target();
    if (t && m_settings->adjBrushOverlay && !t->mask.image.isNull()) {
        const QImage o = overlayFor(t);
        const QPoint off = t->mask.offset;
        const QRectF r(m_view->imageToView(QPointF(off)), m_view->imageToView(QPointF(off + QPoint(o.width(), o.height()))));
        p.drawImage(r, o);
    }
    MaskBrushBase::paintOverlay(p);
}
