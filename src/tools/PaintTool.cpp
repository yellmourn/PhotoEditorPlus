#include "../Compositor.h"
#include "tools/PaintTool.h"
#include <QTransform>
#include <QtMath>
#include <QPainterPath>
#include <QRgba64>
#include "HighBit.h"
#include "Compositor.h"
#include <cstring>
#include "Channels.h"
#include <QTimer>

#include <QGuiApplication>
#include <QMessageBox>

#include "CanvasView.h"
#include "Document.h"
#include "ImageOps.h"
#include "Layer.h"
#include "Patterns.h"
#include "RetouchOps.h"

#include <QKeyEvent>
#include <QPainter>

#include <algorithm>
#include <cmath>

namespace {

constexpr double kPi = 3.14159265358979;

inline QRgb lerpPremul(QRgb a, QRgb b, float t)
{
    const float k = 1.f - t;
    return qRgba(int(qRed(a) * k + qRed(b) * t + 0.5f), int(qGreen(a) * k + qGreen(b) * t + 0.5f),
                 int(qBlue(a) * k + qBlue(b) * t + 0.5f), int(qAlpha(a) * k + qAlpha(b) * t + 0.5f));
}

inline void unpremul(QRgb p, float& r, float& g, float& b)
{
    const int a = qAlpha(p);
    if (a == 0) {
        r = g = b = 0;
        return;
    }
    r = qRed(p) * 255.f / a;
    g = qGreen(p) * 255.f / a;
    b = qBlue(p) * 255.f / a;
}

inline QRgb premul(float r, float g, float b, int a)
{
    const float k = a / 255.f;
    return qRgba(int(std::clamp(r, 0.f, 255.f) * k + 0.5f), int(std::clamp(g, 0.f, 255.f) * k + 0.5f),
                 int(std::clamp(b, 0.f, 255.f) * k + 0.5f), a);
}

// A premultiplied pixel as floats on the 0..255 scale (fractions keep 16-bit precision).
struct PxF {
    float r, g, b, a;
};
inline PxF pxFrom8(QRgb p) { return {float(qRed(p)), float(qGreen(p)), float(qBlue(p)), float(qAlpha(p))}; }
inline PxF pxFrom64(QRgba64 p) { return {p.red() / 257.f, p.green() / 257.f, p.blue() / 257.f, p.alpha() / 257.f}; }
// Highest colour value while painting: 255 (white), or far above it in 32-bit (HDR) documents.
thread_local float t_pxMax = 255.f;
// Deep pixels (RGBA64 in 16-bit documents, floats in 32-bit ones) on the 0..255 scale.
inline PxF pxFromDeep(const uchar* line, int x, bool fl)
{
    if (fl) {
        const float* f = reinterpret_cast<const float*>(line) + size_t(x) * 4;
        return {f[0] * 255.f, f[1] * 255.f, f[2] * 255.f, f[3] * 255.f};
    }
    return pxFrom64(reinterpret_cast<const QRgba64*>(line)[x]);
}
inline void copyDeep(const uchar* from, uchar* to, int x, bool fl)
{
    const size_t n = fl ? 16 : 8;
    std::memcpy(to + size_t(x) * n, from + size_t(x) * n, n);
}
inline PxF pxScale(PxF p, float k) { return {p.r * k, p.g * k, p.b * k, p.a * k}; }
// The colour of `now` with the transparency of `was` (locked transparent pixels).
inline PxF keepAlpha(const PxF& now, const PxF& was)
{
    if (was.a <= 0.f || now.a <= 0.f)
        return was;
    PxF out = pxScale(now, was.a / now.a);
    out.a = was.a;
    return out;
}
inline PxF pxLerp(PxF a, PxF b, float t)
{
    const float k = 1.f - t;
    return {a.r * k + b.r * t, a.g * k + b.g * t, a.b * k + b.b * t, a.a * k + b.a * t};
}
inline void pxUnpremul(PxF p, float& r, float& g, float& b)
{
    if (p.a <= 0.f) {
        r = g = b = 0;
        return;
    }
    r = p.r * 255.f / p.a;
    g = p.g * 255.f / p.a;
    b = p.b * 255.f / p.a;
}
inline PxF pxPremul(float r, float g, float b, float a)
{
    const float k = a / 255.f;
    return {std::clamp(r, 0.f, t_pxMax) * k, std::clamp(g, 0.f, t_pxMax) * k, std::clamp(b, 0.f, t_pxMax) * k, a};
}
inline QRgb pxTo8(PxF p)
{
    auto c = [](float v) { return std::clamp(int(v + 0.5f), 0, 255); };
    const int a = c(p.a);
    return qRgba(std::min(c(p.r), a), std::min(c(p.g), a), std::min(c(p.b), a), a);
}
inline QRgba64 pxTo64(PxF p)
{
    auto c = [](float v) { return quint16(std::clamp(int(v * 257.f + 0.5f), 0, 65535)); };
    const quint16 a = c(p.a);
    return QRgba64::fromRgba64(std::min(c(p.r), a), std::min(c(p.g), a), std::min(c(p.b), a), a);
}
// Writes a deep pixel and returns its 8-bit value.
inline QRgb pxToDeep(PxF p, uchar* line, int x, bool fl)
{
    if (fl) {
        float* f = reinterpret_cast<float*>(line) + size_t(x) * 4;
        f[3] = std::clamp(p.a / 255.f, 0.f, 1.f);
        f[0] = std::max(0.f, p.r / 255.f);
        f[1] = std::max(0.f, p.g / 255.f);
        f[2] = std::max(0.f, p.b / 255.f);
        return HighBit::to8(f);
    }
    const QRgba64 v = pxTo64(p);
    reinterpret_cast<QRgba64*>(line)[x] = v;
    return v.toArgb32();
}

// Similarity 0..1 of two colours for the given tolerance (0..255).
inline float similarity(QRgb premulPx, QRgb sample, int tol)
{
    float r, g, b;
    unpremul(premulPx, r, g, b);
    const float d = std::max({std::fabs(r - qRed(sample)), std::fabs(g - qGreen(sample)), std::fabs(b - qBlue(sample))});
    const float t = std::max(1, tol);
    return std::clamp(1.f - (d - t * 0.7f) / (t * 0.3f + 1.f), 0.f, 1.f);
}

inline float hashNoise(int x, int y)
{
    quint32 h = quint32(x) * 374761393u + quint32(y) * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return float(h & 0xffff) / 65535.f;
}

QImage boxBlurImage(const QImage& img, int radius)
{
    const int w = img.width(), h = img.height();
    std::vector<float> data(size_t(w) * h * 4);
    for (int y = 0; y < h; ++y) {
        const QRgb* line = reinterpret_cast<const QRgb*>(img.constScanLine(y));
        for (int x = 0; x < w; ++x) {
            float* d = &data[(size_t(y) * w + x) * 4];
            d[0] = qRed(line[x]);
            d[1] = qGreen(line[x]);
            d[2] = qBlue(line[x]);
            d[3] = qAlpha(line[x]);
        }
    }
    RetouchOps::blurPlanes(data, w, h, 4, radius);
    QImage out(img.size(), QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < h; ++y) {
        QRgb* line = reinterpret_cast<QRgb*>(out.scanLine(y));
        for (int x = 0; x < w; ++x) {
            const float* d = &data[(size_t(y) * w + x) * 4];
            const int a = std::clamp(int(d[3] + 0.5f), 0, 255);
            line[x] = qRgba(std::min(a, int(d[0] + 0.5f)), std::min(a, int(d[1] + 0.5f)), std::min(a, int(d[2] + 0.5f)), a);
        }
    }
    return out;
}

} // namespace

PaintTool::PaintTool(CanvasView* view, ToolSettings* settings, ToolId kind) : Tool(view, settings), m_kind(kind)
{
    paramsFor(settings, kind);
}

BrushParams& PaintTool::paramsFor(ToolSettings* settings, ToolId kind)
{
    if (kind == ToolId::Brush)
        return settings->brush;
    if (kind == ToolId::Eraser)
        return settings->eraser;
    if (!settings->toolBrushes.count(int(kind))) {
        BrushParams bp;
        switch (kind) {
        case ToolId::Pencil: bp = {1, 100, 100, 100}; break;
        case ToolId::Dodge:
        case ToolId::Burn: bp = {65, 0, 50, 100}; break;
        case ToolId::Sponge: bp = {65, 0, 50, 50}; break;
        case ToolId::Blur:
        case ToolId::Sharpen: bp = {40, 0, 50, 100}; break;
        case ToolId::Smudge: bp = {40, 0, 50, 100}; break;
        case ToolId::SpotHeal: bp = {25, 100, 100, 100}; break;
        case ToolId::Heal: bp = {30, 100, 100, 100}; break;
        case ToolId::CloneStamp:
        case ToolId::PatternStamp: bp = {60, 0, 100, 100}; break;
        case ToolId::BgEraser: bp = {60, 100, 100, 100}; break;
        default: bp = {30, 80, 100, 100}; break;
        }
        settings->toolBrushes[int(kind)] = bp;
    }
    return settings->toolBrushes[int(kind)];
}

BrushParams& PaintTool::params() const
{
    return paramsFor(m_settings, m_kind);
}

QString PaintTool::historyName(ToolId kind)
{
    QString n = toolInfo(kind).name;
    return n.replace(" Tool", "");
}

bool PaintTool::usesTip() const
{
    return true;
}

QCursor PaintTool::cursor() const
{
    return Qt::CrossCursor;
}

// ------------------------------------------------------------------ stroke

void PaintTool::press(const ToolEvent& e)
{
    if (e.button != Qt::LeftButton)
        return;
    // Alt+click sets the source for the clone stamp and healing brush.
    if ((m_kind == ToolId::CloneStamp || m_kind == ToolId::Heal) && (e.modifiers & Qt::AltModifier)) {
        m_settings->cloneSlots[m_settings->cloneSlot].point = e.pos;
        m_settings->cloneSlots[m_settings->cloneSlot].set = true;
        m_cloneAnchor = QPointF(-1e9, -1e9);
        status("Source set. Paint to copy from it.");
        emit m_view->toolSettingsChanged(); // Clone Source panel
        updateView();
        return;
    }
    beginStroke(e);
}

void PaintTool::beginStroke(const ToolEvent& e)
{
    Document* d = doc();
    if ((m_kind == ToolId::CloneStamp || m_kind == ToolId::Heal) && !m_settings->cloneSlots[m_settings->cloneSlot].set) {
        status("Alt-click to choose where to copy from first.");
        const QString what = m_kind == ToolId::CloneStamp ? "the clone stamp" : "the healing brush";
        QMessageBox::critical(m_view, "PhotoEditorPlus",
                              QString("Could not use %1 because the area to clone has not been defined "
                                      "(Alt-click to define a source point).").arg(what));
        return;
    }
    Layer* layer = nullptr;
    m_maskTarget = ToolUtil::maskTarget(d);
    m_alphaTarget = d->editingAlpha();
    if (m_alphaTarget >= 0 && m_alphaTarget < int(Channels::list(d).list.size())) {
        // Paint the alpha channel as a grey image (white = selected).
        m_maskTarget = nullptr;
        m_quickMaskLayer = std::make_shared<Layer>();
        const QImage& ch = Channels::list(d).list[size_t(m_alphaTarget)].image;
        QImage img(d->size(), QImage::Format_ARGB32_Premultiplied);
        for (int y = 0; y < img.height(); ++y) {
            const uchar* s = ch.constScanLine(y);
            QRgb* o = reinterpret_cast<QRgb*>(img.scanLine(y));
            for (int x = 0; x < img.width(); ++x)
                o[x] = qRgb(s[x], s[x], s[x]);
        }
        m_quickMaskLayer->image = img;
        layer = m_quickMaskLayer.get();
        // Work on a private copy of the channel list (undo keeps the old one).
        doc()->root()->channels = std::make_shared<const ChannelList>(Channels::list(d));
    } else if (m_maskTarget) {
        if (!m_maskTarget->visible) {
            status("The selected layer is hidden. Show it first to edit it.");
            return;
        }
        // Paint the layer mask as a grey image.
        m_quickMaskLayer = std::make_shared<Layer>();
        m_quickMaskLayer->image = ToolUtil::maskToGray(m_maskTarget, d->size());
        layer = m_quickMaskLayer.get();
    } else if (d->quickMask()) {
        // Paint the selection as a grey image.
        m_quickMaskLayer = std::make_shared<Layer>();
        const QImage& sel = d->editableSelection();
        QImage img(d->size(), QImage::Format_ARGB32_Premultiplied);
        for (int y = 0; y < img.height(); ++y) {
            const uchar* s = sel.constScanLine(y);
            QRgb* o = reinterpret_cast<QRgb*>(img.scanLine(y));
            for (int x = 0; x < img.width(); ++x)
                o[x] = qRgb(s[x], s[x], s[x]);
        }
        m_quickMaskLayer->image = img;
        layer = m_quickMaskLayer.get();
    } else {
        layer = ToolUtil::paintableLayer(m_view, d);
        if (!layer)
            return;
        if (m_kind == ToolId::BgEraser && !layer->isBackground && layer->isLocked(Layer::LockTransparency)) {
            status("Transparent pixels are locked on this layer, so they can't be erased. Unlock them in the Layers panel.");
            return;
        }
        ToolUtil::ensureCoversCanvas(layer, d->size());
        if (m_kind == ToolId::BgEraser && layer->isBackground) {
            // Erasing to transparency needs a normal layer.
            layer->isBackground = false;
            layer->name = "Layer 0";
        }
    }
    m_layer = layer;
    m_keepAlpha = !m_quickMaskLayer && !layer->isBackground && layer->isLocked(Layer::LockTransparency);
    // The history usually has its own copy of these pixels already: use that as the "before" picture and
    // paint straight into the layer. Copying a big layer for every stroke makes painting stutter.
    m_base = m_quickMaskLayer ? layer->image : d->beginStrokePixels(layer);
    if (m_base.constBits() == layer->image.constBits())
        layer->image = m_base.copy();
    // 16/32-bit document: paint at full depth (not for masks / Quick Mask).
    m_base16 = QImage();
    m_hi16 = QImage();
    m_sourceF = QImage();
    t_pxMax = 255.f;
    if (!m_quickMaskLayer && HighBit::isDeep(d)) {
        m_base16 = HighBit::isFloat(d) ? HighBit::mergedFloat(*layer, m_base) : HighBit::merged16(*layer, m_base);
        m_hi16 = m_base16.copy();
        if (HighBit::isFloat(d))
            t_pxMax = 65504.f * 255.f;
    }
    const size_t maskSize = size_t(m_base.width()) * m_base.height();
    if (m_mask.size() != maskSize) // (kept between strokes; the end of a stroke clears what it used)
        m_mask.assign(maskSize, 0.f);
    m_maskWidth = m_base.width();
    m_maskUsed = QRect();
    m_colorBuf = QImage();
    if (m_settings->dyn.colorOn && (m_kind == ToolId::Brush || m_kind == ToolId::Pencil)) {
        m_colorBuf = QImage(m_base.size(), QImage::Format_RGB32);
        m_colorBuf.fill(m_settings->foreground);
    }
    m_painting = true;
    if (m_settings->dyn.buildup && (m_kind == ToolId::Brush || m_kind == ToolId::Eraser)) {
        // Airbrush: while the button is held, paint keeps building up even when the pen is still.
        if (!m_airbrush) {
            m_airbrush = std::make_unique<QTimer>();
            m_airbrush->setInterval(70);
            QObject::connect(m_airbrush.get(), &QTimer::timeout, m_view, [this] {
                if (!m_painting || !m_layer)
                    return;
                dab(m_last, m_lastPressure);
                composite(m_dirty);
            });
        }
        m_airbrush->start();
    }
    m_carry = 0;
    m_dabIndex = 0;
    m_dirty = QRect();
    m_strokeBounds = QRect();
    m_sampled = false;
    m_smudgeBuf.clear();
    m_reservoir = 1.f;

    const bool erasesToBg = m_kind == ToolId::Eraser && (layer->isBackground || m_quickMaskLayer || m_keepAlpha);
    m_color = erasesToBg ? m_settings->background : m_settings->foreground;
    if (m_quickMaskLayer) {
        const int g = qGray(m_color.rgb());
        m_color = QColor(g, g, g);
    }

    // Clone source offset: aligned keeps the first offset for every stroke.
    if (m_kind == ToolId::CloneStamp || m_kind == ToolId::Heal) {
        if (!m_settings->cloneAligned || m_cloneAnchor.x() < -1e8)
            m_cloneAnchor = e.pos;
        const QPointF off = m_settings->cloneSlots[m_settings->cloneSlot].point - m_cloneAnchor;
        m_sourceOffset = QPoint(int(std::round(off.x())), int(std::round(off.y())));
    }
    if (m_kind == ToolId::BgEraser && m_settings->bgEraseSampling == 2)
        m_sample = m_settings->background.rgb(), m_sampled = true;
    if (m_kind == ToolId::ColorReplace && m_settings->replaceSampling == 2)
        m_sample = m_settings->background.rgb(), m_sampled = true;
    prepareSource();

    const QPointF start = ((e.modifiers & Qt::ShiftModifier) && m_lastStrokeEnd.x() > -1e8) ? m_lastStrokeEnd : e.pos;
    m_last = start;
    m_smoothPos = start;
    m_lastPressure = e.pressure;
    m_pen = e;
    m_haveInitialAngle = false;
    dab(start, e.pressure);
    if (start != e.pos)
        strokeTo(e.pos, e.pressure);
    if (!smudgeLike())
        composite(m_dirty);
}

void PaintTool::prepareSource()
{
    m_source = QImage();
    Document* d = doc();
    const QPoint off = m_layer->offset;
    switch (m_kind) {
    case ToolId::CloneStamp:
    case ToolId::Heal:
        if (m_settings->cloneSampleAll && !d->quickMask()) {
            m_source = QImage(m_base.size(), QImage::Format_ARGB32_Premultiplied);
            m_source.fill(Qt::transparent);
            QPainter p(&m_source);
            p.setCompositionMode(QPainter::CompositionMode_Source);
            p.drawImage(-off, d->image());
            if (!m_base16.isNull()) {
                // Deep "sample all layers" source.
                const QImage all = Compositor::renderDeep(*d->root(), d->size(), HighBit::depth(d));
                m_sourceF = QImage(m_base16.size(), m_base16.format());
                m_sourceF.fill(Qt::transparent);
                const QImage conv = all.convertToFormat(m_base16.format());
                const int bpp = HighBit::isFloatImage(m_base16) ? 16 : 8;
                for (int y = 0; y < m_sourceF.height(); ++y) {
                    const int dy = y + off.y();
                    if (dy < 0 || dy >= conv.height())
                        continue;
                    const int x0 = std::max(0, -off.x()), x1 = std::min(m_sourceF.width(), conv.width() - off.x());
                    if (x1 > x0)
                        std::memcpy(m_sourceF.scanLine(y) + size_t(x0) * bpp, conv.constScanLine(dy) + size_t(x0 + off.x()) * bpp,
                                    size_t(x1 - x0) * bpp);
                }
            }
        } else {
            m_source = m_base;
            m_sourceF = m_base16;
        }
        break;
    case ToolId::HistoryBrush: {
        const Layer* src = d->quickMask() ? nullptr : d->historySourceLayer(m_layer->id());
        if (!src || src->image.isNull()) {
            if (!d->quickMask())
                status("This layer didn't exist in the History Brush source state.");
            m_source = m_base;
            break;
        }
        m_source = QImage(m_base.size(), QImage::Format_ARGB32_Premultiplied);
        m_source.fill(Qt::transparent);
        QPainter p(&m_source);
        p.setCompositionMode(QPainter::CompositionMode_Source);
        p.drawImage(src->offset - off, src->image);
        break;
    }
    case ToolId::Blur:
        m_source = boxBlurImage(m_base, 3);
        break;
    case ToolId::Sharpen: {
        const QImage soft = boxBlurImage(m_base, 2);
        m_source = QImage(m_base.size(), QImage::Format_ARGB32_Premultiplied);
        for (int y = 0; y < m_base.height(); ++y) {
            const QRgb* b = reinterpret_cast<const QRgb*>(m_base.constScanLine(y));
            const QRgb* s = reinterpret_cast<const QRgb*>(soft.constScanLine(y));
            QRgb* o = reinterpret_cast<QRgb*>(m_source.scanLine(y));
            for (int x = 0; x < m_base.width(); ++x) {
                const int a = qAlpha(b[x]);
                auto ch = [&](int bc, int sc) { return std::clamp(bc + (bc - sc) * 3 / 2, 0, a); };
                o[x] = qRgba(ch(qRed(b[x]), qRed(s[x])), ch(qGreen(b[x]), qGreen(s[x])), ch(qBlue(b[x]), qBlue(s[x])), a);
            }
        }
        break;
    }
    default:
        break;
    }
}

QRgb PaintTool::sourceAt(int lx, int ly) const
{
    if (m_kind == ToolId::PatternStamp) {
        const QImage& pat = Patterns::at(m_settings->pattern).image;
        const QPoint d = QPoint(lx, ly) + m_layer->offset;
        int px = d.x() % pat.width(), py = d.y() % pat.height();
        if (px < 0) px += pat.width();
        if (py < 0) py += pat.height();
        return reinterpret_cast<const QRgb*>(pat.constScanLine(py))[px];
    }
    if (m_source.isNull())
        return reinterpret_cast<const QRgb*>(m_base.constScanLine(ly))[lx];
    int sx = lx, sy = ly;
    const ToolSettings::CloneSlot& slot = m_settings->cloneSlots[m_settings->cloneSlot];
    if (m_kind == ToolId::CloneStamp && !slot.identity()) {
        // Scaled / rotated / flipped source (Clone Source panel), around the stroke's anchor.
        const QPointF d = QPointF(lx, ly) + QPointF(m_layer->offset) - m_cloneAnchor;
        const double a = -slot.angle * 3.14159265358979 / 180.0;
        double x = d.x() * std::cos(a) - d.y() * std::sin(a), y = d.x() * std::sin(a) + d.y() * std::cos(a);
        x = x / (slot.w / 100.0) * (slot.flipH ? -1 : 1);
        y = y / (slot.h / 100.0) * (slot.flipV ? -1 : 1);
        const QPointF s = m_cloneAnchor + QPointF(m_sourceOffset) + QPointF(x, y) - QPointF(m_layer->offset);
        sx = int(std::floor(s.x()));
        sy = int(std::floor(s.y()));
        if (sx < 0 || sy < 0 || sx >= m_source.width() || sy >= m_source.height())
            return 0;
    } else if (m_kind == ToolId::CloneStamp || m_kind == ToolId::Heal) {
        sx += m_sourceOffset.x();
        sy += m_sourceOffset.y();
        if (sx < 0 || sy < 0 || sx >= m_source.width() || sy >= m_source.height())
            return 0;
    }
    return reinterpret_cast<const QRgb*>(m_source.constScanLine(sy))[sx];
}

bool PaintTool::sourceAtDeep(int lx, int ly, float* out) const
{
    if (m_sourceF.isNull() || m_kind == ToolId::PatternStamp)
        return false;
    int sx = lx, sy = ly;
    const ToolSettings::CloneSlot& slot = m_settings->cloneSlots[m_settings->cloneSlot];
    if (m_kind == ToolId::CloneStamp && !slot.identity())
        return false; // scaled / rotated source: 8-bit sampling
    if (m_kind == ToolId::CloneStamp || m_kind == ToolId::Heal) {
        sx += m_sourceOffset.x();
        sy += m_sourceOffset.y();
    }
    if (sx < 0 || sy < 0 || sx >= m_sourceF.width() || sy >= m_sourceF.height()) {
        out[0] = out[1] = out[2] = out[3] = 0.f;
        return true;
    }
    const PxF p = pxFromDeep(m_sourceF.constScanLine(sy), sx, HighBit::isFloatImage(m_sourceF));
    out[0] = p.r;
    out[1] = p.g;
    out[2] = p.b;
    out[3] = p.a;
    return true;
}

void PaintTool::move(const ToolEvent& e)
{
    const QPointF oldHover = m_hover;
    m_hover = e.pos;
    if (!m_painting) {
        const double r = std::max(params().size / 2.0 * m_view->zoom(), 8.0) + 4;
        const QPointF a = m_view->imageToView(oldHover), b = m_view->imageToView(m_hover);
        m_view->viewport()->update(QRectF(a.x() - r, a.y() - r, 2 * r, 2 * r).toAlignedRect());
        m_view->viewport()->update(QRectF(b.x() - r, b.y() - r, 2 * r, 2 * r).toAlignedRect());
        if (m_settings->cloneSlots[m_settings->cloneSlot].set)
            updateView();
        return;
    }
    QPointF target = e.pos;
    const BrushDynamics& dyn = m_settings->dyn;
    const bool smoothable = m_kind == ToolId::Brush || m_kind == ToolId::Pencil || m_kind == ToolId::Eraser
        || m_kind == ToolId::MixerBrush;
    if (smoothable && dyn.smoothingOn && dyn.smoothing > 0) {
        if (dyn.pulledString) {
            // Pulled string: the brush stays put until the pointer pulls the string tight.
            const double len = stringLength();
            const QPointF d = e.pos - m_smoothPos;
            const double dist = std::hypot(d.x(), d.y());
            if (dist > len)
                m_smoothPos += d * ((dist - len) / dist);
        } else {
            // Lazy mouse: the brush trails behind the pointer for smoother lines.
            const double k = 1.0 - std::min(0.95, dyn.smoothing / 100.0 * 0.92);
            m_smoothPos += (e.pos - m_smoothPos) * k;
        }
        target = m_smoothPos;
    }
    m_pen = e;
    strokeTo(target, e.pressure);
    if (smudgeLike()) {
        m_view->viewport()->update();
    } else {
        composite(m_dirty);
    }
    if (m_kind == ToolId::CloneStamp || m_kind == ToolId::Heal || (dyn.pulledString && dyn.smoothingOn && dyn.smoothing > 0)) {
        updateView();
    } else {
        // The canvas only redraws the painted part: also move the brush outline.
        const double r = std::max(params().size / 2.0 * m_view->zoom(), 8.0) + 4;
        const QPointF a = m_view->imageToView(oldHover), b = m_view->imageToView(m_hover);
        m_view->viewport()->update(QRectF(a.x() - r, a.y() - r, 2 * r, 2 * r).toAlignedRect());
        m_view->viewport()->update(QRectF(b.x() - r, b.y() - r, 2 * r, 2 * r).toAlignedRect());
    }
}

void PaintTool::release(const ToolEvent& e)
{
    if (!m_painting)
        return;
    const BrushDynamics& dyn = m_settings->dyn;
    const bool smoothed = (m_kind == ToolId::Brush || m_kind == ToolId::Pencil || m_kind == ToolId::Eraser
                           || m_kind == ToolId::MixerBrush) && dyn.smoothingOn && dyn.smoothing > 0;
    // Catch-up: finish at the pointer; otherwise the stroke ends where the brush got to.
    const QPointF end = smoothed && !dyn.catchUp ? m_smoothPos : e.pos;
    strokeTo(end, e.pressure);
    if (!smudgeLike())
        composite(m_dirty);
    m_lastStrokeEnd = end;
    endStroke();
}

void PaintTool::strokeLines(const std::vector<QPolygonF>& lines, bool simulatePressure, const QString& name)
{
    m_strokeName = name;
    auto pressureAt = [&](double t) { return simulatePressure ? std::pow(std::sin(kPi * std::clamp(t, 0.0, 1.0)), 0.8) : 1.0; };
    for (const QPolygonF& line : lines) {
        if (line.isEmpty())
            continue;
        if (!m_painting) {
            ToolEvent e;
            e.pos = line.first();
            e.button = Qt::LeftButton;
            e.pressure = pressureAt(0);
            beginStroke(e);
            if (!m_painting)
                break; // nothing to paint on (a message was shown)
        } else {
            // Jump to the next line without painting in between.
            m_last = m_smoothPos = line.first();
            m_carry = 0;
            m_haveInitialAngle = false;
            m_smudgeBuf.clear();
            m_lastPressure = pressureAt(0);
            dab(m_last, m_lastPressure);
        }
        double total = 0, done = 0;
        for (int i = 1; i < line.size(); ++i)
            total += QLineF(line[i - 1], line[i]).length();
        for (int i = 1; i < line.size(); ++i) {
            done += QLineF(line[i - 1], line[i]).length();
            strokeTo(line[i], pressureAt(total > 0 ? done / total : 0));
        }
        if (!smudgeLike())
            composite(m_dirty);
    }
    if (m_painting)
        endStroke();
    m_strokeName.clear();
}

void PaintTool::strokeTo(const QPointF& p, qreal pressure)
{
    const QLineF line(m_last, p);
    const double len = line.length();
    const BrushParams& bp = params();
    double spacingPct = m_settings->tip.spacing / 100.0;
    if (smudgeLike() || m_kind == ToolId::Blur || m_kind == ToolId::Sharpen)
        spacingPct = std::min(spacingPct, 0.1);
    const double sizeScale = m_settings->pressureSize ? std::max<qreal>(0.2, pressure) : 1.0;
    const double spacing = std::max(1.0, bp.size * spacingPct * sizeScale);
    double t = spacing - m_carry;
    while (t <= len) {
        const double f = t / len;
        dab(line.pointAt(f), m_lastPressure + (pressure - m_lastPressure) * f);
        t += spacing;
    }
    m_carry = len - (t - spacing);
    m_last = p;
    m_lastPressure = pressure;
}

void PaintTool::dab(const QPointF& center, qreal pressure)
{
    const BrushParams& bp = params();
    const BrushDynamics& dyn = m_settings->dyn;
    const BrushTip& tip = m_settings->tip;
    auto rnd = [this] { return m_rng.generateDouble(); };
    ++m_dabIndex;

    double scale = m_settings->pressureSize ? std::max<qreal>(0.05, pressure) : 1.0;
    double angle = tip.angle;
    double roundness = tip.roundness;
    // Pen inputs as 0..1 for the Brush Settings "Control" menus.
    const double tiltAmount = std::min(1.0, std::hypot(m_pen.tiltX, m_pen.tiltY) / 60.0);
    const double upright = 1.0 - tiltAmount; // 1 = pen held straight up
    const double wheel = std::clamp((m_pen.wheel + 1.0) / 2.0, 0.0, 1.0);
    const double fade = std::max(0.0, 1.0 - double(m_dabIndex) / std::max(1, dyn.fadeSteps));
    auto control = [&](int c) -> double {
        switch (c) {
        case 1: return pressure;
        case 2: return fade;
        case 3: return m_pen.fromPen ? upright : 1.0;
        case 4: return m_pen.fromPen ? wheel : 1.0;
        default: return 1.0;
        }
    };
    if (dyn.shapeOn) {
        if (dyn.sizeControl >= 2) // pressure is the options-bar pressure button above
            scale *= control(dyn.sizeControl);
        scale *= 1.0 - dyn.sizeJitter / 100.0 * rnd();
        scale = std::max(scale, dyn.minDiameter / 100.0 * (m_settings->pressureSize ? pressure : 1.0));
        angle += (rnd() * 2 - 1) * dyn.angleJitter / 100.0 * 180.0;
        const QLineF motion(m_last, center);
        const double dirAngle = motion.length() > 0.5 ? -motion.angle() : (m_haveInitialAngle ? m_initialAngle : 0.0);
        if (!m_haveInitialAngle && motion.length() > 0.5) {
            m_initialAngle = dirAngle;
            m_haveInitialAngle = true;
        }
        switch (dyn.angleControl) {
        case 1: angle += pressure * 360.0; break;
        case 2: angle += (1.0 - fade) * 360.0; break;
        case 3: // the brush turns with the direction the pen leans
            if (m_pen.fromPen && tiltAmount > 0.02)
                angle += qRadiansToDegrees(std::atan2(m_pen.tiltY, m_pen.tiltX));
            break;
        case 4: angle += m_pen.rotation; break;
        case 5: angle += m_haveInitialAngle ? m_initialAngle : 0.0; break;
        case 6: angle += dirAngle; break;
        default: break;
        }
        roundness *= 1.0 - dyn.roundnessJitter / 100.0 * rnd();
        if (dyn.roundnessControl == 5)
            roundness *= std::abs(std::cos(qDegreesToRadians(m_pen.rotation)));
        else if (dyn.roundnessControl > 0)
            roundness *= control(dyn.roundnessControl);
        roundness = std::max(roundness, double(dyn.minRoundness));
    }
    const double radius = std::max(0.5, bp.size / 2.0 * scale);
    float flow = bp.flow / 100.f * (m_settings->pressureOpacity ? float(pressure) : 1.f);
    if (dyn.transferOn) {
        flow *= 1.f - dyn.flowJitter / 100.f * float(rnd());
        flow *= 1.f - dyn.opacityJitter / 100.f * float(rnd());
        if (dyn.flowControl > 0)
            flow *= float(control(dyn.flowControl));
        if (dyn.opacityControl > 0 && !(dyn.opacityControl == 1 && m_settings->pressureOpacity))
            flow *= float(control(dyn.opacityControl));
    }
    QColor color = m_color;
    if (dyn.colorOn && m_kind != ToolId::Eraser) {
        const double fb = dyn.fgBgJitter / 100.0 * rnd();
        const QColor fg = m_settings->foreground, bg = m_settings->background;
        color = QColor::fromRgbF(float(fg.redF() + (bg.redF() - fg.redF()) * fb),
                                 float(fg.greenF() + (bg.greenF() - fg.greenF()) * fb),
                                 float(fg.blueF() + (bg.blueF() - fg.blueF()) * fb));
        float h, s, v;
        color.getHsvF(&h, &s, &v);
        if (h < 0)
            h = 0;
        h = float(std::fmod(h + (rnd() * 2 - 1) * dyn.hueJitter / 200.0 + 1.0, 1.0));
        s = float(std::clamp(s * (1.0 - dyn.satJitter / 100.0 * rnd()) + dyn.purity / 100.0, 0.0, 1.0));
        v = float(std::clamp(v * (1.0 - dyn.brightJitter / 100.0 * rnd()), 0.0, 1.0));
        color = QColor::fromHsvF(h, s, v);
    }

    // Sampling for the background eraser and colour replacement.
    if ((m_kind == ToolId::BgEraser && m_settings->bgEraseSampling == 0)
        || (m_kind == ToolId::ColorReplace && m_settings->replaceSampling == 0) || !m_sampled) {
        if (m_kind == ToolId::BgEraser || m_kind == ToolId::ColorReplace) {
            const QPoint lc = (center - QPointF(m_layer->offset)).toPoint();
            if (m_base.rect().contains(lc)) {
                float r, g, b;
                unpremul(m_base.pixel(lc), r, g, b);
                m_sample = qRgb(int(r), int(g), int(b));
                m_sampled = true;
            }
        }
    }

    int count = 1;
    if (dyn.scatterOn)
        count = std::max(1, dyn.count + int(std::round(dyn.countJitter / 100.0 * rnd() * dyn.count)));
    const QPointF dir = QLineF(m_last, center).length() > 0.01 ? QLineF(m_last, center).unitVector().p2() - m_last
                                                               : QPointF(1, 0);
    for (int i = 0; i < count; ++i) {
        QPointF c = center;
        if (dyn.scatterOn && dyn.scatter > 0) {
            const double amount = dyn.scatter / 100.0 * radius * 2;
            const QPointF perp(-dir.y(), dir.x());
            c += perp * ((rnd() * 2 - 1) * amount);
            if (dyn.bothAxes)
                c += dir * ((rnd() * 2 - 1) * amount);
        }
        if (smudgeLike()) {
            smudgeDab(c, radius, bp.opacity / 100.f);
            continue;
        }
        // Paint Symmetry: the same dab mirrored / rotated around the canvas centre.
        const QSizeF ds = doc()->size();
        const QPointF mid(ds.width() / 2.0, ds.height() / 2.0);
        const int sym = m_settings->symmetry;
        std::vector<std::pair<QPointF, double>> dabs{{c, angle}};
        const QPointF v = c - mid;
        switch (sym) {
        case 1: case 5: dabs.push_back({QPointF(mid.x() - v.x(), c.y()), 180 - angle}); break;
        case 2: dabs.push_back({QPointF(c.x(), mid.y() - v.y()), -angle}); break;
        case 3:
            dabs.push_back({QPointF(mid.x() - v.x(), c.y()), 180 - angle});
            dabs.push_back({QPointF(c.x(), mid.y() - v.y()), -angle});
            dabs.push_back({mid - v, angle + 180});
            break;
        case 4: dabs.push_back({mid + QPointF(v.y(), v.x()), 90 - angle}); break;
        case 6: case 9: case 10: {
            const int n = std::clamp(m_settings->symmetrySegments, 2, 12);
            for (int k = 1; k < n; ++k) {
                const double t = 2 * kPi * k / n;
                const QPointF r(v.x() * std::cos(t) - v.y() * std::sin(t), v.x() * std::sin(t) + v.y() * std::cos(t));
                dabs.push_back({mid + r, angle + t * 180 / kPi});
                if (sym == 10) // mandala: each segment mirrored too
                    dabs.push_back({mid + QPointF(r.x(), -r.y()), -(angle + t * 180 / kPi)});
            }
            if (sym == 10)
                dabs.push_back({mid + QPointF(v.x(), -v.y()), -angle});
            break;
        }
        case 7: { // spiral: rotated copies that also shrink towards the centre
            for (int k = 1; k < 6; ++k) {
                const double t = 2 * kPi * k / 6, f = 1.0 - k * 0.12;
                dabs.push_back({mid + QPointF((v.x() * std::cos(t) - v.y() * std::sin(t)) * f,
                                              (v.x() * std::sin(t) + v.y() * std::cos(t)) * f), angle + t * 180 / kPi});
            }
            break;
        }
        case 8: dabs.push_back({c + QPointF(ds.width() / 4.0 * (v.x() < 0 ? 1 : -1), 0), angle}); break;
        default: break;
        }
        if (CanvasView::viewOptions().patternPreview) {
            // Pattern Preview: dabs over an edge come back in on the other side (seamless tiles).
            const double reach = radius + 2;
            const size_t n = dabs.size();
            for (size_t k = 0; k < n; ++k)
                for (int sx = -1; sx <= 1; ++sx)
                    for (int sy = -1; sy <= 1; ++sy) {
                        if (!sx && !sy)
                            continue;
                        const QPointF wc = dabs[k].first + QPointF(sx * ds.width(), sy * ds.height());
                        if (wc.x() + reach >= 0 && wc.y() + reach >= 0 && wc.x() - reach <= ds.width()
                            && wc.y() - reach <= ds.height())
                            dabs.push_back({wc, dabs[k].second});
                    }
        }
        for (const auto& dd : dabs)
            stamp(dd.first, radius, dd.second, roundness, flow, color);
    }
}

double PaintTool::stringLength() const
{
    // Up to 100 screen pixels at 100% smoothing; in image pixels when not following the zoom.
    const BrushDynamics& dyn = m_settings->dyn;
    const double len = dyn.smoothing / 100.0 * 100.0;
    return dyn.smoothZoom ? len / std::max(0.01, m_view->zoom()) : len;
}

const QImage& PaintTool::sampledTip(int diameter) const
{
    const BrushTip& tip = m_settings->tip;
    const void* key = tip.sampled.constBits();
    if (key != m_tipCacheKey) {
        m_tipCache.clear();
        m_tipCacheKey = key;
    }
    auto it = m_tipCache.find(diameter);
    if (it != m_tipCache.end())
        return it->second;
    if (m_tipCache.size() > 64)
        m_tipCache.clear();
    const QSize s = tip.sampled.size().scaled(std::max(1, diameter), std::max(1, diameter), Qt::KeepAspectRatio);
    QImage scaled = tip.sampled.scaled(s.expandedTo(QSize(1, 1)), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    return m_tipCache.emplace(diameter, scaled.convertToFormat(QImage::Format_Grayscale8)).first->second;
}

float PaintTool::tipValue(double u, double v, double radius) const
{
    const BrushTip& tip = m_settings->tip;
    if (!tip.sampled.isNull() && m_kind != ToolId::Pencil) {
        const QImage& t = sampledTip(int(std::round(radius * 2)));
        const double tx = u + t.width() / 2.0 - 0.5, ty = v + t.height() / 2.0 - 0.5;
        const int x0 = int(std::floor(tx)), y0 = int(std::floor(ty));
        const double fx = tx - x0, fy = ty - y0;
        auto px = [&](int x, int y) -> double {
            if (x < 0 || y < 0 || x >= t.width() || y >= t.height())
                return 0;
            return t.constScanLine(y)[x] / 255.0;
        };
        return float((px(x0, y0) * (1 - fx) + px(x0 + 1, y0) * fx) * (1 - fy)
                     + (px(x0, y0 + 1) * (1 - fx) + px(x0 + 1, y0 + 1) * fx) * fy);
    }
    const double dist = std::sqrt(u * u + v * v);
    if (m_kind == ToolId::Pencil)
        return dist <= std::max(0.5, radius) ? 1.f : 0.f;
    const double hard = params().hardness / 100.0;
    const double inner = radius * hard;
    if (dist <= inner)
        return 1.f;
    if (dist >= radius + 0.5)
        return 0.f;
    if (hard >= 0.999)
        return float(std::clamp(radius + 0.5 - dist, 0.0, 1.0));
    const double t = (dist - inner) / (radius - inner + 1e-6);
    double a = 1.0 - t * t * (3 - 2 * t);
    if (dist > radius)
        a *= std::clamp(radius + 0.5 - dist, 0.0, 1.0);
    return float(a);
}

void PaintTool::stamp(const QPointF& center, double radius, double angle, double roundness, float flow, const QColor& color)
{
    const BrushTip& tip = m_settings->tip;
    const BrushDynamics& dyn = m_settings->dyn;
    QPointF c = center - QPointF(m_layer->offset);
    if (m_kind == ToolId::Pencil) {
        // Pencil dabs sit on the pixel grid so a 1 px pencil paints exactly one pixel.
        if (int(std::round(radius * 2)) % 2)
            c = QPointF(std::floor(c.x()) + 0.5, std::floor(c.y()) + 0.5);
        else
            c = QPointF(std::round(c.x()), std::round(c.y()));
    }
    const double reach = radius + 1.5;
    const int x0 = std::max(0, int(std::floor(c.x() - reach)));
    const int y0 = std::max(0, int(std::floor(c.y() - reach)));
    const int x1 = std::min(m_base.width() - 1, int(std::ceil(c.x() + reach)));
    const int y1 = std::min(m_base.height() - 1, int(std::ceil(c.y() + reach)));
    if (x0 > x1 || y0 > y1)
        return;
    const double rad = angle * kPi / 180.0;
    const double ca = std::cos(rad), sa = std::sin(rad);
    const double rr = std::max(0.01, roundness / 100.0);
    const bool pencil = m_kind == ToolId::Pencil;
    const int w = m_base.width();
    const QPoint off = m_layer->offset;
    // Dual brush: a second, scattered round tip that the main tip is cut by.
    QPointF dualC;
    double dualR = 0;
    if (dyn.dualOn) {
        dualR = std::max(1.0, radius * dyn.dualSize / 100.0);
        const double sc = dyn.dualScatter / 100.0 * radius * 2;
        dualC = c + QPointF((m_rng.generateDouble() * 2 - 1) * sc, (m_rng.generateDouble() * 2 - 1) * sc);
    }
    const QRgb dabRgb = color.rgb();
    for (int y = y0; y <= y1; ++y) {
        float* m = &m_mask[size_t(y) * w];
        QRgb* cb = m_colorBuf.isNull() ? nullptr : reinterpret_cast<QRgb*>(m_colorBuf.scanLine(y));
        const double dy = y + 0.5 - c.y();
        for (int x = x0; x <= x1; ++x) {
            const double dx = x + 0.5 - c.x();
            double u = dx * ca + dy * sa;
            double v = (-dx * sa + dy * ca) / rr;
            if (tip.flipX) u = -u;
            if (tip.flipY) v = -v;
            float a = tipValue(u, v, radius);
            if (a <= 0.f)
                continue;
            if (pencil)
                a = a >= 0.5f ? 1.f : 0.f;
            if (dyn.textureOn) {
                float g = Patterns::grayAt(dyn.pattern, x + off.x(), y + off.y(), dyn.textureScale / 100.0);
                if (dyn.textureInvert)
                    g = 1.f - g;
                a *= 1.f - dyn.textureDepth / 100.f * (1.f - g);
            }
            if (dyn.dualOn) {
                const double ddx = x + 0.5 - dualC.x(), ddy = y + 0.5 - dualC.y();
                if (ddx * ddx + ddy * ddy > dualR * dualR)
                    a *= 0.15f;
            }
            if (dyn.noise && a < 0.999f)
                a = std::clamp(a + (hashNoise(x + off.x(), y + off.y()) - 0.5f) * 1.2f * a * (1.f - a) * 2.f, 0.f, 1.f);
            if (dyn.wetEdges)
                a = a * 0.5f + a * (1.f - a) * 1.2f;
            const float add = a * flow;
            if (add <= 0.f)
                continue;
            const float before = m[x];
            m[x] = pencil ? std::max(m[x], add) : before + add * (1.f - before);
            if (cb) {
                // Colour dynamics: mix the dab colour into what is already in the stroke.
                const float t = m[x] > 0.f ? add / m[x] : 1.f;
                const QRgb o = cb[x];
                cb[x] = qRgb(int(qRed(o) + (qRed(dabRgb) - qRed(o)) * t + 0.5f),
                             int(qGreen(o) + (qGreen(dabRgb) - qGreen(o)) * t + 0.5f),
                             int(qBlue(o) + (qBlue(dabRgb) - qBlue(o)) * t + 0.5f));
            }
        }
    }
    m_dirty |= QRect(QPoint(x0, y0), QPoint(x1, y1));
    m_maskUsed |= QRect(QPoint(x0, y0), QPoint(x1, y1));
}

void PaintTool::smudgeDab(const QPointF& center, double radius, float strength)
{
    Document* d = doc();
    const QPointF c = center - QPointF(m_layer->offset);
    const int cx = int(std::round(c.x())), cy = int(std::round(c.y()));
    if (m_smudgeBuf.empty()) {
        m_smudgeR = int(std::ceil(radius)) + 1;
        const int n = 2 * m_smudgeR + 1;
        m_smudgeBuf.assign(size_t(n) * n * 4, 0.f);
        const bool loadColor = m_kind == ToolId::MixerBrush ? m_settings->mixerLoadEach || !m_settings->mixerClean
                                                            : m_settings->fingerPainting;
        const QColor fg = m_settings->foreground;
        for (int j = 0; j < n; ++j)
            for (int i = 0; i < n; ++i) {
                float* b = &m_smudgeBuf[(size_t(j) * n + i) * 4];
                const int lx = cx - m_smudgeR + i, ly = cy - m_smudgeR + j;
                const bool inside = lx >= 0 && ly >= 0 && lx < m_base.width() && ly < m_base.height();
                if (inside && !loadColor && !m_hi16.isNull()) {
                    const PxF dp = pxFromDeep(m_hi16.constScanLine(ly), lx, HighBit::isFloatImage(m_hi16));
                    b[0] = dp.r;
                    b[1] = dp.g;
                    b[2] = dp.b;
                    b[3] = dp.a;
                    continue;
                }
                QRgb p = inside ? m_layer->image.pixel(lx, ly) : 0;
                if (loadColor)
                    p = fg.rgb();
                b[0] = qRed(p);
                b[1] = qGreen(p);
                b[2] = qBlue(p);
                b[3] = qAlpha(p);
            }
    }
    const int R = m_smudgeR, n = 2 * R + 1;
    const QPoint off = m_layer->offset;
    const bool hasSel = d->hasSelection() && !d->quickMask();
    const QImage& sel = d->selection();
    const bool mixer = m_kind == ToolId::MixerBrush;
    const float wet = m_settings->mixerWet / 100.f, mix = m_settings->mixerMix / 100.f;
    const float mixFlow = params().flow / 100.f;
    const QColor fg = m_settings->foreground;
    const float res[4] = {float(fg.red()), float(fg.green()), float(fg.blue()), 255.f};
    const bool deep = !m_hi16.isNull();
    const bool fl = deep && HighBit::isFloatImage(m_hi16);
    QRect touched;
    for (int j = 0; j < n; ++j) {
        const int ly = cy - R + j;
        if (ly < 0 || ly >= m_base.height())
            continue;
        QRgb* row = reinterpret_cast<QRgb*>(m_layer->image.scanLine(ly));
        uchar* row16 = deep ? m_hi16.scanLine(ly) : nullptr;
        const int dyDoc = ly + off.y();
        const uchar* s = (hasSel && dyDoc >= 0 && dyDoc < sel.height()) ? sel.constScanLine(dyDoc) : nullptr;
        for (int i = 0; i < n; ++i) {
            const int lx = cx - R + i;
            if (lx < 0 || lx >= m_base.width())
                continue;
            float t = tipValue(i - R + 0.5 - (c.x() - cx + 0.5), j - R + 0.5 - (c.y() - cy + 0.5), radius);
            if (hasSel) {
                const int dxDoc = lx + off.x();
                t *= (s && dxDoc >= 0 && dxDoc < sel.width()) ? s[dxDoc] / 255.f : 0.f;
            }
            float* b = &m_smudgeBuf[(size_t(j) * n + i) * 4];
            const QRgb p = row[lx];
            const PxF dp = deep ? pxFromDeep(row16, lx, fl) : pxFrom8(p);
            const float px[4] = {dp.r, dp.g, dp.b, dp.a};
            float out[4];
            if (!mixer) {
                for (int k = 0; k < 4; ++k) {
                    b[k] = px[k] + (b[k] - px[k]) * strength;
                    out[k] = px[k] + (b[k] - px[k]) * t;
                }
            } else {
                // Pick up canvas paint, mix with the brush's load, lay it down.
                for (int k = 0; k < 4; ++k) {
                    b[k] = b[k] + (px[k] - b[k]) * wet * 0.5f;
                    const float paint = b[k] + (res[k] - b[k]) * (1.f - mix) * m_reservoir;
                    out[k] = px[k] + (paint - px[k]) * t * mixFlow;
                }
            }
            if (m_keepAlpha) {
                const PxF kept = keepAlpha(PxF{out[0], out[1], out[2], out[3]}, dp);
                out[0] = kept.r;
                out[1] = kept.g;
                out[2] = kept.b;
                out[3] = kept.a;
            }
            if (t > 0.f && deep) {
                row[lx] = pxToDeep(PxF{out[0], out[1], out[2], out[3]}, row16, lx, fl);
                touched |= QRect(lx, ly, 1, 1);
            } else if (t > 0.f) {
                const int a = std::clamp(int(out[3] + 0.5f), 0, 255);
                row[lx] = qRgba(std::clamp(int(out[0] + 0.5f), 0, a), std::clamp(int(out[1] + 0.5f), 0, a),
                                std::clamp(int(out[2] + 0.5f), 0, a), a);
                touched |= QRect(lx, ly, 1, 1);
            }
        }
    }
    if (mixer)
        m_reservoir *= 1.f - (100 - m_settings->mixerLoad) / 100.f * 0.03f;
    if (touched.isEmpty())
        return;
    m_strokeBounds |= touched.translated(off);
    if (m_quickMaskLayer)
        updateQuickMask(touched);
    else
        d->refresh(touched.translated(off));
}

void PaintTool::composite(QRect layerRect)
{
    if (layerRect.isEmpty())
        return;
    Document* d = doc();
    const float opacity = params().opacity / 100.f;
    const int w = m_base.width();
    const QPoint off = m_layer->offset;
    const bool qm = m_quickMaskLayer != nullptr;
    const bool hasSel = d->hasSelection() && !qm;
    const QImage& sel = d->selection();
    const float cr = m_color.red(), cg = m_color.green(), cb = m_color.blue();
    const bool eraseAlpha = (m_kind == ToolId::Eraser && !m_layer->isBackground && !qm && !m_keepAlpha) || m_kind == ToolId::BgEraser;
    const int range = m_settings->toneRange;
    const QColor fg = m_settings->foreground;
    float fgH = 0, fgS = 0, fgL = 0;
    fg.getHslF(&fgH, &fgS, &fgL);
    if (fgH < 0)
        fgH = 0;
    // 16/32-bit documents: work from the deep pixels and keep the deep result (m_hi16).
    const bool deep = !m_base16.isNull();
    const bool fl = deep && HighBit::isFloatImage(m_base16);

    for (int y = layerRect.top(); y <= layerRect.bottom(); ++y) {
        const QRgb* b = reinterpret_cast<const QRgb*>(m_base.constScanLine(y));
        QRgb* o = reinterpret_cast<QRgb*>(m_layer->image.scanLine(y));
        const uchar* b16 = deep ? m_base16.constScanLine(y) : nullptr;
        uchar* o16 = deep ? m_hi16.scanLine(y) : nullptr;
        const float* m = &m_mask[size_t(y) * w];
        const QRgb* colorRow = m_colorBuf.isNull() ? nullptr : reinterpret_cast<const QRgb*>(m_colorBuf.constScanLine(y));
        const int dy = y + off.y();
        const uchar* s = (hasSel && dy >= 0 && dy < sel.height()) ? sel.constScanLine(dy) : nullptr;
        for (int x = layerRect.left(); x <= layerRect.right(); ++x) {
            float a = m[x] * opacity;
            if (hasSel) {
                const int dx = x + off.x();
                a *= (s && dx >= 0 && dx < sel.width()) ? s[dx] / 255.f : 0.f;
            }
            if (a <= 0.f) {
                o[x] = b[x];
                if (deep)
                    copyDeep(b16, o16, x, fl);
                continue;
            }
            const PxF was = deep ? pxFromDeep(b16, x, fl) : pxFrom8(b[x]);
            PxF p = was;
            if (m_keepAlpha && p.a > 0.f) // locked transparency: paint as if the pixel was solid
                p = pxScale(p, 255.f / p.a);
            PxF out = p;
            switch (m_kind) {
            case ToolId::Brush:
            case ToolId::Pencil:
            case ToolId::Eraser: {
                if (eraseAlpha) {
                    out = pxScale(p, 1.f - a);
                    break;
                }
                float r = cr, g = cg, bl = cb;
                if (colorRow) {
                    r = qRed(colorRow[x]);
                    g = qGreen(colorRow[x]);
                    bl = qBlue(colorRow[x]);
                }
                const int mode = m_kind == ToolId::Eraser ? int(BlendMode::Normal) : m_settings->paintMode;
                if (mode == PaintModes::Clear) {
                    out = pxScale(p, 1.f - a);
                    break;
                }
                if (mode == PaintModes::Behind) {
                    // Paint only shows where the layer is transparent.
                    const float k = a * (1.f - p.a / 255.f);
                    out = {p.r + r * k, p.g + g * k, p.b + bl * k, p.a + 255 * k};
                    break;
                }
                if (mode != int(BlendMode::Normal) && p.a > 0) {
                    // Blend the paint with the layer's colour, then lay it on as normal paint.
                    const float ba = p.a / 255.f;
                    const float br = p.r / 255.f / ba, bg = p.g / 255.f / ba, bb = p.b / 255.f / ba;
                    float sr = r / 255.f, sg = g / 255.f, sb = bl / 255.f;
                    const BlendMode bm = BlendMode(mode);
                    if (bm == BlendMode::Hue || bm == BlendMode::Saturation || bm == BlendMode::Color || bm == BlendMode::Luminosity) {
                        float bh, bs, bv, ph, ps, pv;
                        QColor::fromRgbF(br, bg, bb).getHslF(&bh, &bs, &bv);
                        QColor::fromRgbF(sr, sg, sb).getHslF(&ph, &ps, &pv);
                        if (bh < 0) bh = 0;
                        if (ph < 0) ph = 0;
                        QColor c = bm == BlendMode::Hue ? QColor::fromHslF(ph, bs, bv)
                                 : bm == BlendMode::Saturation ? QColor::fromHslF(bh, ps, bv)
                                 : bm == BlendMode::Color ? QColor::fromHslF(ph, ps, bv)
                                                          : QColor::fromHslF(bh, bs, pv);
                        sr = c.redF(); sg = c.greenF(); sb = c.blueF();
                    } else if (bm == BlendMode::Dissolve) {
                        if (hashNoise(x, y) > a)
                            a = 0.f;
                        else
                            a = 1.f;
                    } else {
                        sr = Compositor::blendSeparable(bm, br, sr);
                        sg = Compositor::blendSeparable(bm, bg, sg);
                        sb = Compositor::blendSeparable(bm, bb, sb);
                    }
                    // Where the layer is partly transparent, the plain paint colour shows through.
                    r = std::clamp((sr * ba + r / 255.f * (1.f - ba)) * 255.f, 0.f, 255.f);
                    g = std::clamp((sg * ba + g / 255.f * (1.f - ba)) * 255.f, 0.f, 255.f);
                    bl = std::clamp((sb * ba + bl / 255.f * (1.f - ba)) * 255.f, 0.f, 255.f);
                }
                const float k = 1.f - a;
                out = {r * a + p.r * k, g * a + p.g * k, bl * a + p.b * k, 255 * a + p.a * k};
                break;
            }
            case ToolId::BgEraser: {
                float sim = similarity(b[x], m_sample, m_settings->bgEraseTolerance);
                if (m_settings->protectForeground && similarity(b[x], fg.rgb(), 20) > 0.5f)
                    sim = 0;
                out = pxScale(p, 1.f - a * sim);
                break;
            }
            case ToolId::ColorReplace: {
                const float sim = similarity(b[x], m_sample, m_settings->replaceTolerance);
                if (sim <= 0.f || p.a <= 0.f)
                    break;
                float r, g, bl;
                pxUnpremul(p, r, g, bl);
                float h, sa, l;
                QColor::fromRgbF(std::clamp(r / 255.f, 0.f, 1.f), std::clamp(g / 255.f, 0.f, 1.f),
                                 std::clamp(bl / 255.f, 0.f, 1.f)).getHslF(&h, &sa, &l);
                if (h < 0)
                    h = fgH;
                switch (m_settings->replaceMode) {
                case 0: h = fgH; break;
                case 1: sa = fgS; break;
                case 2: l = fgL; break;
                default: h = fgH; sa = fgS; break;
                }
                const QColor t = QColor::fromHslF(h, sa, l);
                out = pxLerp(p, pxPremul(t.redF() * 255.f, t.greenF() * 255.f, t.blueF() * 255.f, p.a), a * sim);
                break;
            }
            case ToolId::Dodge:
            case ToolId::Burn: {
                if (p.a <= 0.f)
                    break;
                float r, g, bl;
                pxUnpremul(p, r, g, bl);
                const float L = (0.299f * r + 0.587f * g + 0.114f * bl) / 255.f;
                float wgt = range == 0 ? (1 - L) * (1 - L) : range == 2 ? L * L : 1.f - std::fabs(2 * L - 1) * 0.8f;
                const float k = a * wgt * 0.6f;
                float nr, ng, nb;
                if (m_kind == ToolId::Dodge) {
                    if (m_settings->protectTones) {
                        const float target = std::min(1.f, L + (1 - L) * k);
                        const float ratio = L > 0.001f ? target / L : 1.f;
                        const float mx = std::max({r, g, bl, 1.f});
                        const float lim = 255.f / mx;
                        const float rr = std::min(ratio, lim);
                        nr = r * rr;
                        ng = g * rr;
                        nb = bl * rr;
                        if (ratio > lim) {
                            // Out of headroom: move towards white for the rest.
                            const float extra = std::min(1.f, (ratio - lim) / ratio);
                            nr += (255 - nr) * extra;
                            ng += (255 - ng) * extra;
                            nb += (255 - nb) * extra;
                        }
                    } else {
                        nr = r + (255 - r) * k;
                        ng = g + (255 - g) * k;
                        nb = bl + (255 - bl) * k;
                    }
                } else {
                    nr = r * (1 - k);
                    ng = g * (1 - k);
                    nb = bl * (1 - k);
                    if (m_settings->protectTones) {
                        // Keep saturation from going muddy in the shadows.
                        const float gray = 0.299f * nr + 0.587f * ng + 0.114f * nb;
                        nr = gray + (nr - gray) * (1 + k * 0.3f);
                        ng = gray + (ng - gray) * (1 + k * 0.3f);
                        nb = gray + (nb - gray) * (1 + k * 0.3f);
                    }
                }
                out = pxPremul(nr, ng, nb, p.a);
                break;
            }
            case ToolId::Sponge: {
                if (p.a <= 0.f)
                    break;
                float r, g, bl;
                pxUnpremul(p, r, g, bl);
                const float gray = 0.299f * r + 0.587f * g + 0.114f * bl;
                const float f = m_settings->spongeMode == 0 ? 1.f - a : 1.f + a;
                out = pxPremul(gray + (r - gray) * f, gray + (g - gray) * f, gray + (bl - gray) * f, p.a);
                break;
            }
            case ToolId::SpotHeal: {
                // Preview while painting: a translucent dark stroke.
                out = pxLerp(p, pxFrom8(qRgba(40, 40, 40, 255)), a * 0.55f);
                break;
            }
            case ToolId::Blur:
            case ToolId::Sharpen: {
                const QRgb t = sourceAt(x, y);
                // Keep the layer's transparency the same.
                const PxF tt = qAlpha(t) ? pxPremul(qRed(t) * 255.f / qAlpha(t), qGreen(t) * 255.f / qAlpha(t),
                                                    qBlue(t) * 255.f / qAlpha(t), p.a)
                                         : p;
                out = pxLerp(p, m_kind == ToolId::Blur ? pxFrom8(t) : tt, a);
                break;
            }
            default: { // clone, pattern stamp, healing (preview), history brush
                float sf[4];
                if (deep && sourceAtDeep(x, y, sf))
                    out = pxLerp(p, PxF{sf[0], sf[1], sf[2], sf[3]}, a);
                else
                    out = pxLerp(p, pxFrom8(sourceAt(x, y)), a);
                break;
            }
            }
            if (m_keepAlpha)
                out = keepAlpha(out, was);
            if (deep) {
                o[x] = pxToDeep(out, o16, x, fl);
            } else {
                o[x] = pxTo8(out);
            }
        }
    }
    // Only one colour channel selected in the Channels panel: keep the others as they were.
    const int single = d->activeChannel();
    if (!qm && single >= 0 && single < 3 && Channels::setup(d).mode == ColorMode::RGB) {
        for (int y = layerRect.top(); y <= layerRect.bottom(); ++y) {
            QRgb* o = reinterpret_cast<QRgb*>(m_layer->image.scanLine(y));
            const QRgb* b = reinterpret_cast<const QRgb*>(m_base.constScanLine(y));
            uchar* o16 = deep ? m_hi16.scanLine(y) : nullptr;
            for (int x = layerRect.left(); x <= layerRect.right(); ++x) {
                if (o[x] == b[x])
                    continue;
                const QRgb n = qUnpremultiply(o[x]), u = qUnpremultiply(b[x]);
                const int a = qAlpha(b[x]);
                o[x] = qPremultiply(qRgba(single == 0 ? qRed(n) : qRed(u), single == 1 ? qGreen(n) : qGreen(u),
                                          single == 2 ? qBlue(n) : qBlue(u), a));
                if (o16)
                    pxToDeep(pxFrom8(o[x]), o16, x, fl);
            }
        }
    }
    const QRect docRect = layerRect.translated(off);
    m_strokeBounds |= docRect;
    m_dirty = QRect();
    if (qm)
        updateQuickMask(layerRect);
    else
        d->refresh(docRect);
}

void PaintTool::updateQuickMask(const QRect& layerRect)
{
    Document* d = doc();
    if (m_alphaTarget >= 0) {
        auto* list = const_cast<ChannelList*>(d->root()->channels.get());
        if (!list || m_alphaTarget >= int(list->list.size()))
            return;
        QImage& ch = list->list[size_t(m_alphaTarget)].image;
        const QRect r = layerRect & ch.rect();
        for (int y = r.top(); y <= r.bottom(); ++y) {
            const QRgb* src = reinterpret_cast<const QRgb*>(m_layer->image.constScanLine(y));
            uchar* o = ch.scanLine(y);
            for (int x = r.left(); x <= r.right(); ++x)
                o[x] = uchar(qRed(src[x]));
        }
        emit d->channelsChanged();
        return;
    }
    if (m_maskTarget) {
        ToolUtil::grayToMask(m_maskTarget, m_layer->image, layerRect);
        d->refresh(layerRect);
        return;
    }
    QImage& sel = d->editableSelection();
    const QRect r = layerRect & sel.rect();
    for (int y = r.top(); y <= r.bottom(); ++y) {
        const QRgb* src = reinterpret_cast<const QRgb*>(m_layer->image.constScanLine(y));
        uchar* o = sel.scanLine(y);
        for (int x = r.left(); x <= r.right(); ++x)
            o[x] = uchar(qRed(src[x]));
    }
    d->selectionPixelsEdited(r);
}

void PaintTool::endStroke()
{
    if (!m_painting)
        return;
    m_painting = false;
    if (m_airbrush)
        m_airbrush->stop();
    Document* d = doc();
    const QRect layerBounds = m_strokeBounds.translated(-m_layer->offset) & m_base.rect();
    if (!layerBounds.isEmpty() && (m_kind == ToolId::Heal || m_kind == ToolId::SpotHeal)) {
        // Replace the preview with the healed result.
        const float opacity = params().opacity / 100.f;
        std::vector<float> mask = m_mask;
        if (opacity < 1.f)
            for (float& v : mask)
                v *= opacity;
        if (d->hasSelection() && !m_quickMaskLayer) {
            const QImage& sel = d->selection();
            for (int y = layerBounds.top(); y <= layerBounds.bottom(); ++y)
                for (int x = layerBounds.left(); x <= layerBounds.right(); ++x) {
                    const QPoint dp = QPoint(x, y) + m_layer->offset;
                    mask[size_t(y) * m_base.width() + x] *= sel.rect().contains(dp) ? sel.pixel(dp) & 0xff : 0;
                    mask[size_t(y) * m_base.width() + x] /= 255.f;
                }
        }
        QPoint offset = m_sourceOffset;
        const QImage* from = &m_source;
        if (m_kind == ToolId::SpotHeal) {
            offset = RetouchOps::findSourceOffset(m_base, mask, layerBounds, m_settings->spotHealType == 0);
            from = &m_base;
        }
        const int extent = std::max(layerBounds.width(), layerBounds.height());
        const QRect region = layerBounds.adjusted(-extent, -extent, extent, extent) & m_base.rect();
        QImage src(m_base.size(), QImage::Format_ARGB32_Premultiplied);
        src.fill(Qt::transparent);
        for (int y = region.top(); y <= region.bottom(); ++y) {
            QRgb* o = reinterpret_cast<QRgb*>(src.scanLine(y));
            const int sy = y + offset.y();
            if (sy < 0 || sy >= from->height())
                continue;
            const QRgb* f = reinterpret_cast<const QRgb*>(from->constScanLine(sy));
            for (int x = region.left(); x <= region.right(); ++x) {
                const int sx = x + offset.x();
                o[x] = (sx >= 0 && sx < from->width()) ? f[sx] : reinterpret_cast<const QRgb*>(m_base.constScanLine(y))[x];
            }
        }
        if (!m_hi16.isNull()) {
            // Deep healing: the same blend on the deep pixels; the 8-bit copy follows.
            const QImage* fromF = m_kind == ToolId::SpotHeal || m_sourceF.isNull() ? &m_base16 : &m_sourceF;
            QImage srcF = m_base16.copy();
            const int bpp = HighBit::isFloatImage(m_base16) ? 16 : 8;
            const QImage fromConv = fromF->format() == m_base16.format() ? *fromF : fromF->convertToFormat(m_base16.format());
            for (int y = region.top(); y <= region.bottom(); ++y) {
                const int sy = y + offset.y();
                if (sy < 0 || sy >= fromConv.height())
                    continue;
                for (int x = region.left(); x <= region.right(); ++x) {
                    const int sx = x + offset.x();
                    if (sx >= 0 && sx < fromConv.width())
                        std::memcpy(srcF.scanLine(y) + size_t(x) * bpp, fromConv.constScanLine(sy) + size_t(sx) * bpp, size_t(bpp));
                }
            }
            RetouchOps::healDeep(m_hi16, m_base16, srcF, mask, layerBounds);
            for (int y = region.top(); y <= region.bottom(); ++y) {
                QRgb* o = reinterpret_cast<QRgb*>(m_layer->image.scanLine(y));
                const uchar* h = m_hi16.constScanLine(y);
                for (int x = region.left(); x <= region.right(); ++x)
                    o[x] = bpp == 16 ? HighBit::to8(reinterpret_cast<const float*>(h) + size_t(x) * 4)
                                     : HighBit::to8(reinterpret_cast<const QRgba64*>(h)[x]);
            }
        } else {
            RetouchOps::heal(m_layer->image, m_base, src, mask, layerBounds);
        }
        if (m_keepAlpha)
            ImageOps::restoreTransparency(m_layer->image, m_layer->offset, m_base, m_layer->offset);
        if (m_quickMaskLayer)
            updateQuickMask(region);
        else
            d->refresh(region.translated(m_layer->offset));
    }
    for (int y = m_maskUsed.top(); y <= m_maskUsed.bottom(); ++y)
        std::fill_n(m_mask.begin() + qint64(y) * m_maskWidth + m_maskUsed.left(), m_maskUsed.width(), 0.f);
    m_maskUsed = QRect();
    m_source = QImage();
    m_colorBuf = QImage();
    m_smudgeBuf.clear();
    m_base = QImage();
    if (!m_hi16.isNull() && m_layer && !m_quickMaskLayer && !m_strokeBounds.isEmpty())
        HighBit::setHi(m_layer, m_hi16, HighBit::depth(d)); // the stroke's deep result (8-bit pixels already match it)
    m_base16 = QImage();
    m_hi16 = QImage();
    m_sourceF = QImage();
    t_pxMax = 255.f;
    if (m_quickMaskLayer) {
        m_quickMaskLayer.reset();
        m_layer = nullptr;
        Layer* target = m_maskTarget;
        m_maskTarget = nullptr;
        if (m_alphaTarget >= 0) {
            m_alphaTarget = -1;
            if (!m_strokeBounds.isEmpty())
                d->commit((m_strokeName.isEmpty() ? historyName(m_kind) : m_strokeName));
            d->notifyChannelsChanged();
            return;
        }
        if (target) {
            if (!m_strokeBounds.isEmpty())
                d->commit((m_strokeName.isEmpty() ? historyName(m_kind) : m_strokeName));
            return;
        }
        if (!m_strokeBounds.isEmpty())
            d->setSelection(d->selection(), "Quick Mask " + (m_strokeName.isEmpty() ? historyName(m_kind) : m_strokeName));
        return;
    }
    m_layer = nullptr;
    if (!m_strokeBounds.isEmpty())
        d->commitRegion((m_strokeName.isEmpty() ? historyName(m_kind) : m_strokeName), m_strokeBounds.adjusted(-2, -2, 2, 2), true);
}

void PaintTool::deactivate()
{
    endStroke();
    m_mask.clear();
    m_mask.shrink_to_fit();
}

bool PaintTool::key(QKeyEvent* e)
{
    BrushParams& bp = params();
    auto step = [](int size) { return size < 10 ? 1 : size < 50 ? 5 : size < 100 ? 10 : size < 300 ? 25 : 50; };
    if (e->key() == Qt::Key_BracketRight) {
        if (e->modifiers() & Qt::ShiftModifier)
            bp.hardness = std::min(100, bp.hardness + 25);
        else
            bp.size = std::min(5000, bp.size + step(bp.size));
    } else if (e->key() == Qt::Key_BracketLeft) {
        if (e->modifiers() & Qt::ShiftModifier)
            bp.hardness = std::max(0, bp.hardness - 25);
        else
            bp.size = std::max(1, bp.size - step(bp.size - 1));
    } else if (e->key() >= Qt::Key_0 && e->key() <= Qt::Key_9 && !(e->modifiers() & (Qt::ControlModifier | Qt::AltModifier))) {
        // Number keys set opacity (1 = 10% ... 0 = 100%), like the familiar editor.
        const int n = e->key() - Qt::Key_0;
        bp.opacity = n == 0 ? 100 : n * 10;
    } else {
        return false;
    }
    emit m_view->toolSettingsChanged();
    updateView();
    return true;
}

void PaintTool::paintOverlay(QPainter& p)
{
    if (m_hover.x() < -1e8)
        return;
    const BrushDynamics& sdyn = m_settings->dyn;
    if (m_painting && sdyn.pulledString && sdyn.smoothingOn && sdyn.smoothing > 0) {
        // The string: a circle around the brush and a line to the pointer.
        const QPointF bc = m_view->imageToView(m_smoothPos);
        const double sr = stringLength() * m_view->zoom();
        p.save();
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QColor(200, 120, 255, 200), 1));
        p.drawEllipse(bc, sr, sr);
        p.drawLine(bc, m_view->imageToView(m_hover));
        p.restore();
    }
    const QPointF c = m_view->imageToView(m_hover);
    const double r = params().size / 2.0 * m_view->zoom();
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setBrush(Qt::NoBrush);
    // Holding Alt: a targeting circle (brush size) with a crosshair for picking the source.
    if ((m_kind == ToolId::CloneStamp || m_kind == ToolId::Heal) && !m_painting &&
        (QGuiApplication::queryKeyboardModifiers() & Qt::AltModifier)) {
        const double rr = std::max(6.0, r);
        const double arm = rr + 6;
        for (int pass = 0; pass < 2; ++pass) {
            p.setPen(QPen(pass ? QColor(255, 255, 255, 220) : QColor(0, 0, 0, 200), pass ? 1 : 3));
            p.drawEllipse(c, rr, rr);
            p.drawLine(c + QPointF(-arm, 0), c + QPointF(-3, 0));
            p.drawLine(c + QPointF(3, 0), c + QPointF(arm, 0));
            p.drawLine(c + QPointF(0, -arm), c + QPointF(0, -3));
            p.drawLine(c + QPointF(0, 3), c + QPointF(0, arm));
        }
        return;
    }
    // Clone source crosshair follows the brush while painting.
    if ((m_kind == ToolId::CloneStamp || m_kind == ToolId::Heal) && m_settings->cloneSlots[m_settings->cloneSlot].set) {
        QPointF src = m_settings->cloneSlots[m_settings->cloneSlot].point;
        if (m_painting || (m_settings->cloneAligned && m_cloneAnchor.x() > -1e8))
            src = m_hover + QPointF(m_sourceOffset);
        if (!m_painting && m_cloneAnchor.x() < -1e8)
            src = m_settings->cloneSlots[m_settings->cloneSlot].point;
        const QPointF v = m_view->imageToView(src);
        if (m_settings->cloneOverlay && m_kind == ToolId::CloneStamp && !m_painting && m_hover.x() > -1e8) {
            // Show Overlay: a preview of what will be copied, inside the brush.
            const Layer* l = doc()->activeLayer();
            if (l && !l->image.isNull()) {
                const double rr = std::max(4.0, r);
                QPainterPath clip;
                clip.addEllipse(c, rr, rr);
                p.save();
                p.setClipPath(clip);
                p.setOpacity(m_settings->cloneOverlayOpacity / 100.0);
                const QPointF shift = m_hover - src; // source pixels move by this
                const ToolSettings::CloneSlot& slot = m_settings->cloneSlots[m_settings->cloneSlot];
                QTransform t;
                t.translate(c.x(), c.y());
                t.rotate(slot.angle);
                t.scale(slot.w / 100.0 * (slot.flipH ? -1 : 1), slot.h / 100.0 * (slot.flipV ? -1 : 1));
                t.translate(-c.x(), -c.y());
                p.setTransform(t, true);
                const QPointF o = m_view->imageToView(QPointF(l->offset) + shift);
                p.drawImage(QRectF(o, QSizeF(l->image.size()) * m_view->zoom()), l->image);
                p.restore();
            }
        }
        p.setPen(QPen(QColor(255, 255, 255, 220), 1));
        p.drawLine(v + QPointF(-6, 0), v + QPointF(6, 0));
        p.drawLine(v + QPointF(0, -6), v + QPointF(0, 6));
        p.setPen(QPen(QColor(0, 0, 0, 160), 1));
        p.drawEllipse(v, std::max(3.0, r), std::max(3.0, r));
    }
    if (r < 3) {
        p.setPen(QPen(Qt::black, 1));
        p.drawLine(c + QPointF(-5, 0), c + QPointF(5, 0));
        p.drawLine(c + QPointF(0, -5), c + QPointF(0, 5));
        return;
    }
    const BrushTip& tip = m_settings->tip;
    p.save();
    p.translate(c);
    p.rotate(-tip.angle);
    const double ry = r * tip.roundness / 100.0;
    if (!tip.sampled.isNull()) {
        // Outline of a sampled tip: draw its shape faintly.
        const QImage& t = sampledTip(int(std::round(params().size)));
        const double sc = m_view->zoom();
        QImage a(t.size(), QImage::Format_ARGB32_Premultiplied);
        for (int y = 0; y < t.height(); ++y) {
            const uchar* s = t.constScanLine(y);
            QRgb* o = reinterpret_cast<QRgb*>(a.scanLine(y));
            for (int x = 0; x < t.width(); ++x) {
                const int v = s[x] > 40 ? 110 : 0;
                o[x] = qRgba(v, v, v, v);
            }
        }
        p.scale(sc, sc * tip.roundness / 100.0);
        p.drawImage(QPointF(-t.width() / 2.0, -t.height() / 2.0), a);
        p.restore();
        return;
    }
    p.setPen(QPen(QColor(0, 0, 0, 200), 1));
    p.drawEllipse(QPointF(0, 0), r + 0.5, ry + 0.5);
    p.setPen(QPen(QColor(255, 255, 255, 200), 1));
    p.drawEllipse(QPointF(0, 0), r - 0.5, std::max(0.5, ry - 0.5));
    p.restore();
}
PaintTool::~PaintTool() = default;
