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
#include "Parallel.h"
#include "Patterns.h"
#include "RetouchOps.h"

#include <QKeyEvent>
#include <QPainter>

#include <algorithm>
#include <cmath>
#include <mutex>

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

inline float smoothStep(float a, float b, float x)
{
    const float t = std::clamp((x - a) / std::max(1e-6f, b - a), 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}

// Smooth noise 0..1 whose blobs are about one unit wide.
inline float valueNoise(float x, float y)
{
    const float fx = std::floor(x), fy = std::floor(y);
    const int xi = int(fx), yi = int(fy);
    float tx = x - fx, ty = y - fy;
    tx = tx * tx * (3.f - 2.f * tx);
    ty = ty * ty * (3.f - 2.f * ty);
    const float a = hashNoise(xi, yi), b = hashNoise(xi + 1, yi), c = hashNoise(xi, yi + 1), d = hashNoise(xi + 1, yi + 1);
    return (a + (b - a) * tx) * (1.f - ty) + (c + (d - c) * tx) * ty;
}

// How a texture or the second tip `t` (1 = lets paint through) changes the coverage `a`; `d` = depth 0..1.
inline float mixTip(int mode, float a, float t, float d)
{
    const float lt = 1.f - d * (1.f - t); // the texture at this depth
    switch (TipMix(mode)) {
    case TipMix::Subtract: return std::max(0.f, a - d * (1.f - t));
    case TipMix::Darken: return std::min(a, lt);
    case TipMix::Overlay: {
        const float o = a < 0.5f ? 2.f * a * t : 1.f - 2.f * (1.f - a) * (1.f - t);
        return a + (o - a) * d;
    }
    case TipMix::ColorDodge: return a <= 0.f ? 0.f : std::min(1.f, a / std::max(1e-3f, 1.f - d * t));
    case TipMix::ColorBurn: return a >= 1.f ? 1.f : std::max(0.f, 1.f - (1.f - a) / std::max(1e-3f, lt));
    case TipMix::LinearBurn: return std::max(0.f, a + lt - 1.f);
    case TipMix::HardMix: return std::clamp(3.f * a - 2.f * (1.f - lt) - (1.f - a), 0.f, 1.f);
    case TipMix::LinearHeight: return std::max(a * lt * 0.5f, std::clamp((a - (1.f - t) * d) * (1.f + 4.f * d), 0.f, 1.f));
    case TipMix::Height: return std::clamp((a - (1.f - t) * d) * (1.f + 4.f * d), 0.f, 1.f);
    default: return a * lt;
    }
}

// The brush texture at a document position, with its brightness, contrast and invert settings.
struct Texture {
    const QImage* img = nullptr;
    float scale = 1, gain = 1, shift = 0;
    bool invert = false;
    explicit Texture(const BrushDynamics& d)
        : img(&Patterns::at(d.pattern).image), scale(std::max(0.01f, d.textureScale / 100.f)), invert(d.textureInvert)
    {
        gain = d.textureContrast >= 0 ? 1.f + d.textureContrast / 25.f : 1.f + d.textureContrast / 60.f;
        shift = d.textureBrightness / 150.f;
    }
    float at(int x, int y) const
    {
        const int w = img->width(), h = img->height();
        // Enlarged or shrunk textures are smoothed between their points.
        const float fx = (x + 0.5f) / scale - 0.5f, fy = (y + 0.5f) / scale - 0.5f;
        const float bx = std::floor(fx), by = std::floor(fy);
        auto wrap = [](int v, int n) { v %= n; return v < 0 ? v + n : v; };
        const int x0 = wrap(int(bx), w), y0 = wrap(int(by), h);
        const QRgb* r0 = reinterpret_cast<const QRgb*>(img->constScanLine(y0));
        float g;
        if (scale == 1.f) {
            g = float(qGray(r0[x0]));
        } else {
            const int x1 = x0 + 1 < w ? x0 + 1 : 0, y1 = y0 + 1 < h ? y0 + 1 : 0;
            const QRgb* r1 = reinterpret_cast<const QRgb*>(img->constScanLine(y1));
            const float tx = fx - bx, ty = fy - by;
            g = (qGray(r0[x0]) * (1.f - tx) + qGray(r0[x1]) * tx) * (1.f - ty) + (qGray(r1[x0]) * (1.f - tx) + qGray(r1[x1]) * tx) * ty;
        }
        g = std::clamp((g / 255.f - 0.5f) * gain + 0.5f + shift, 0.f, 1.f);
        return invert ? 1.f - g : g;
    }
};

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
        if (d->refusesEdit(m_maskTarget))
            return;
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
    const bool dual = m_settings->dyn.dualOn && !smudgeLike();
    if (dual && m_dualMask.size() != maskSize)
        m_dualMask.assign(maskSize, 0.f);
    m_dualCarry = 0;
    m_travelled = 0;
    m_bristles.clear();
    if (media() == 1 && m_paint.size() != maskSize)
        m_paint.assign(maskSize, 0.f);
    if ((m_settings->dyn.colorOn && (m_kind == ToolId::Brush || m_kind == ToolId::Pencil)) || media()) {
        m_colorBuf = QImage(m_base.size(), QImage::Format_RGB32);
        m_colorBuf.fill(m_quickMaskLayer ? QColor(qGray(m_settings->foreground.rgb()), qGray(m_settings->foreground.rgb()), qGray(m_settings->foreground.rgb())) : m_settings->foreground);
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
    if (!m_quickMaskLayer && PixelArt::of(d).lock && !PixelArt::of(d).palette.empty())
        m_color = QColor(PixelArt::nearest(m_color.rgb(), PixelArt::of(d).palette));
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

    QPointF start = ((e.modifiers & Qt::ShiftModifier) && m_lastStrokeEnd.x() > -1e8) ? m_lastStrokeEnd : e.pos;
    const bool plain = smoothingKind() && start == e.pos; // not a straight line from the last stroke
    start = m_guide.begin(d, start, m_view->zoom(), plain && CanvasView::viewOptions().drawGuides && CanvasView::viewOptions().extras);
    m_last = start;
    m_smoothPos = start;
    m_follow.begin(d, start, plain && !m_guide.active() && CanvasView::viewOptions().perspective && CanvasView::viewOptions().extras);
    m_lastPressure = e.pressure;
    m_pen = e;
    m_haveInitialAngle = false;
    // A tip that turns with the stroke waits until there is a direction.
    m_awaitingDirection = turnsWithStroke() && !pixelLines();
    if (pixelLines()) {
        std::vector<QPointF> at;
        m_line.begin(start, params().size % 2 == 0, &at);
        pixelDabs(at, e.pressure);
    } else if (!m_awaitingDirection) {
        dab(start, e.pressure);
    }
    if (dual)
        strokeDual(start, start, e.pressure);
    if (start != e.pos && !m_guide.active())
        strokeTo(e.pos, e.pressure);
    if (!smudgeLike())
        composite(m_dirty);

    m_smart = {};
    m_way = {e.pos};
    m_pressures = e.pressure;
    m_restPos = e.pos;
    m_watching = shapeable() && start == e.pos;
    if (m_watching) {
        if (!m_hold) {
            m_hold = std::make_unique<QTimer>();
            m_hold->setSingleShot(true);
            m_hold->setInterval(650);
            QObject::connect(m_hold.get(), &QTimer::timeout, m_view, [this] { toShape(); });
        }
        m_hold->start();
    }
}

bool PaintTool::shapeable() const
{
    return m_settings->smartShape && !m_settings->dyn.buildup && !m_guide.active() && m_strokeName.isEmpty()
           && (m_kind == ToolId::Brush || m_kind == ToolId::Pencil || m_kind == ToolId::Eraser);
}

void PaintTool::toShape()
{
    if (!m_painting || !m_layer || m_smart.kind != SmartShape::Shape::None)
        return;
    m_smart = SmartShape::recognize(m_way, 1 / m_view->zoom());
    if (m_smart.kind == SmartShape::Shape::None)
        return;
    repaint(m_smart.outline(2), m_pressures / double(m_way.size()));
    m_view->toolRested();
    status(m_smart.name() + ". Keep holding and drag to change it, with Shift for " + (m_smart.kind == SmartShape::Shape::Line ? "straight angles." : "a perfect shape."));
}

void PaintTool::repaint(const QPolygonF& line, qreal pressure)
{
    if (line.isEmpty())
        return;
    // Take the stroke back ...
    const QRect old = m_strokeBounds.translated(-m_layer->offset) & m_base.rect();
    for (int y = old.top(); y <= old.bottom(); ++y) {
        std::memcpy(m_layer->image.scanLine(y) + old.left() * 4, m_base.constScanLine(y) + old.left() * 4, size_t(old.width()) * 4);
        if (!m_base16.isNull()) {
            const int k = m_base16.depth() / 8;
            std::memcpy(m_hi16.scanLine(y) + old.left() * k, m_base16.constScanLine(y) + old.left() * k, size_t(old.width() * k));
        }
    }
    clearStrokeBuffers();
    // ... and paint the line from the start.
    m_last = m_smoothPos = line.first();
    m_carry = 0;
    m_dabIndex = 0;
    m_haveInitialAngle = false;
    m_bristles.clear();
    m_travelled = 0;
    m_dualCarry = 0;
    m_lastPressure = pressure;
    m_awaitingDirection = turnsWithStroke() && !pixelLines();
    if (pixelLines()) {
        std::vector<QPointF> at;
        m_line = PixelArt::Line();
        m_line.begin(m_last, params().size % 2 == 0, &at);
        pixelDabs(at, pressure);
    } else if (!m_awaitingDirection) {
        dab(m_last, pressure);
    }
    if (m_settings->dyn.dualOn)
        strokeDual(m_last, m_last, pressure);
    for (int i = 1; i < line.size(); ++i)
        strokeTo(line[i], pressure);
    m_dirty |= old;
    composite(m_dirty);
    updateView();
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
        m_view->updateFlat(QRectF(a.x() - r, a.y() - r, 2 * r, 2 * r));
        m_view->updateFlat(QRectF(b.x() - r, b.y() - r, 2 * r, 2 * r));
        if (m_settings->cloneSlots[m_settings->cloneSlot].set)
            updateView();
        return;
    }
    if (m_smart.kind != SmartShape::Shape::None) { // the shape follows the pointer now
        if (QLineF(m_restPos, e.pos).length() * m_view->zoom() < 4)
            return;
        repaint(SmartShape::dragged(m_smart, m_restPos, e.pos, e.modifiers & Qt::ShiftModifier).outline(2), m_pressures / double(m_way.size()));
        return;
    }
    if (m_watching) {
        m_way << e.pos;
        m_pressures += e.pressure;
        if (QLineF(m_restPos, e.pos).length() * m_view->zoom() > 3) { // (a hand is never quite still)
            m_restPos = e.pos;
            m_hold->start();
        }
    }
    if (m_guide.active()) { // a drawing guide: it is smooth already
        const std::vector<QPointF> way = m_guide.to(e.pos, m_view->zoom());
        if (way.empty())
            return;
        m_pen = e;
        const qreal from = m_lastPressure;
        for (size_t i = 0; i < way.size(); ++i)
            strokeTo(way[i], from + (e.pressure - from) * double(i + 1) / double(way.size()));
        m_smoothPos = way.back();
        composite(m_dirty);
        updateView();
        return;
    }
    const std::optional<QPointF> along = m_follow.at(e.pos, m_view->zoom()); // Perspective Guide lines
    if (!along)
        return;
    const QPointF aim = *along;
    QPointF target = aim;
    const BrushDynamics& dyn = m_settings->dyn;
    const bool smoothable = m_kind == ToolId::Brush || m_kind == ToolId::Pencil || m_kind == ToolId::Eraser
        || m_kind == ToolId::MixerBrush;
    if (smoothable && dyn.smoothingOn && dyn.smoothing > 0) {
        if (dyn.pulledString) {
            // Pulled string: the brush stays put until the pointer pulls the string tight.
            const double len = stringLength();
            const QPointF d = aim - m_smoothPos;
            const double dist = std::hypot(d.x(), d.y());
            if (dist > len)
                m_smoothPos += d * ((dist - len) / dist);
        } else {
            // Lazy mouse: the brush trails behind the pointer for smoother lines.
            const double k = 1.0 - std::min(0.95, dyn.smoothing / 100.0 * 0.92);
            m_smoothPos += (aim - m_smoothPos) * k;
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
        m_view->updateFlat(QRectF(a.x() - r, a.y() - r, 2 * r, 2 * r));
        m_view->updateFlat(QRectF(b.x() - r, b.y() - r, 2 * r, 2 * r));
    }
}

void PaintTool::release(const ToolEvent& e)
{
    if (!m_painting)
        return;
    if (m_smart.kind != SmartShape::Shape::None) { // it stays as it is
        m_lastStrokeEnd = m_last;
        endStroke();
        return;
    }
    const BrushDynamics& dyn = m_settings->dyn;
    const bool smoothed = (m_kind == ToolId::Brush || m_kind == ToolId::Pencil || m_kind == ToolId::Eraser
                           || m_kind == ToolId::MixerBrush) && dyn.smoothingOn && dyn.smoothing > 0;
    // Catch-up: finish at the pointer; otherwise the stroke ends where the brush got to.
    const QPointF end = m_guide.active() ? m_smoothPos : smoothed && !dyn.catchUp ? m_smoothPos : m_follow.at(e.pos, m_view->zoom()).value_or(m_smoothPos);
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
            m_bristles.clear();
            m_travelled = 0;
            m_dualCarry = 0;
            m_lastPressure = pressureAt(0);
            m_awaitingDirection = turnsWithStroke() && !pixelLines();
            if (pixelLines()) {
                std::vector<QPointF> at;
                m_line.end(&at);
                m_line.begin(m_last, params().size % 2 == 0, &at);
                pixelDabs(at, m_lastPressure);
            } else if (!m_awaitingDirection) {
                dab(m_last, m_lastPressure);
            }
            if (m_settings->dyn.dualOn && !smudgeLike())
                strokeDual(m_last, m_last, m_lastPressure);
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

void PaintTool::pixelDabs(const std::vector<QPointF>& at, qreal pressure)
{
    for (const QPointF& p : at)
        dab(p, pressure);
}

void PaintTool::strokeTo(const QPointF& p, qreal pressure)
{
    if (pixelLines()) {
        std::vector<QPointF> at;
        m_line.to(p, &at);
        pixelDabs(at, pressure);
        m_last = p;
        m_lastPressure = pressure;
        return;
    }
    const QLineF line(m_last, p);
    const double len = line.length();
    const BrushParams& bp = params();
    double spacingPct = m_settings->tip.spacing / 100.0;
    if (smudgeLike() || m_kind == ToolId::Blur || m_kind == ToolId::Sharpen)
        spacingPct = std::min(spacingPct, 0.1);
    if (media() == 1)
        spacingPct = std::min(spacingPct, 0.04); // bristles leave unbroken streaks
    const double sizeScale = m_settings->pressureSize ? std::max<qreal>(0.2, pressure) : 1.0;
    const double spacing = std::max(1.0, bp.size * spacingPct * sizeScale);
    if (m_awaitingDirection) {
        if (len < 1.5)
            return;
        m_awaitingDirection = false;
        m_initialAngle = -line.angle(); // clockwise, like the dabs
        m_haveInitialAngle = true;
        m_carry = spacing; // the first dab goes where the stroke started
    }
    double t = spacing - m_carry;
    while (t <= len) {
        const double f = t / len;
        dab(line.pointAt(f), m_lastPressure + (pressure - m_lastPressure) * f);
        t += spacing;
    }
    m_carry = len - (t - spacing);
    if (m_settings->dyn.dualOn && !smudgeLike())
        strokeDual(m_last, p, pressure);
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
    double angle = -tip.angle; // the tip angle counts anticlockwise, dabs turn clockwise
    double roundness = tip.roundness;
    bool flipX = tip.flipX, flipY = tip.flipY;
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
        if (dyn.flipXJitter && rnd() < 0.5)
            flipX = !flipX;
        if (dyn.flipYJitter && rnd() < 0.5)
            flipY = !flipY;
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
    // Flow is how much paint each dab adds; opacity is how strong the stroke can get at this point.
    float flow = bp.flow / 100.f;
    float cap = m_settings->pressureOpacity ? float(pressure) : 1.f;
    if (dyn.transferOn) {
        auto controlled = [&](int c, int minimum) { return float(minimum / 100.0 + (1.0 - minimum / 100.0) * control(c)); };
        if (dyn.flowControl > 0)
            flow *= controlled(dyn.flowControl, dyn.minFlow);
        if (dyn.opacityControl > 0 && !(dyn.opacityControl == 1 && m_settings->pressureOpacity))
            cap *= controlled(dyn.opacityControl, dyn.minOpacity);
        flow *= 1.f - dyn.flowJitter / 100.f * float(rnd());
        cap *= 1.f - dyn.opacityJitter / 100.f * float(rnd());
    }
    float textureDepth = dyn.textureDepth / 100.f;
    if (dyn.textureOn && dyn.textureEachTip) {
        const float low = std::min(textureDepth, dyn.textureMinDepth / 100.f);
        if (dyn.textureDepthControl > 0)
            textureDepth = low + (textureDepth - low) * float(control(dyn.textureDepthControl));
        textureDepth = std::max(low, textureDepth * (1.f - dyn.textureDepthJitter / 100.f * float(rnd())));
    }
    QColor color = m_color;
    if (dyn.colorOn && m_kind != ToolId::Eraser) {
        if (dyn.colorPerTip || m_dabIndex == 1) {
            const double fb = std::clamp((dyn.fgBgControl > 0 ? 1.0 - control(dyn.fgBgControl) : 0.0) + dyn.fgBgJitter / 100.0 * rnd(), 0.0, 1.0);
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
            if (!dyn.colorPerTip)
                m_color = color; // one colour for the whole stroke
        }
    }
    if (media() == 2) {
        // Watercolor picks up a little of the paint it runs over.
        double amount = 0;
        const QColor under = canvasColorUnder(center, radius, &amount);
        const float k = float(amount) * dyn.waterWetness / 100.f * 0.45f;
        if (k > 0.f)
            color = QColor::fromRgbF(color.redF() + (under.redF() - color.redF()) * k, color.greenF() + (under.greenF() - color.greenF()) * k,
                                     color.blueF() + (under.blueF() - color.blueF()) * k);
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
        count = std::clamp(int(std::round(dyn.count * (dyn.countControl > 0 ? control(dyn.countControl) : 1.0)
                                          * (1.0 - dyn.countJitter / 100.0 * rnd()))), 1, 64);
    const QPointF dir = QLineF(m_last, center).length() > 0.01 ? QLineF(m_last, center).unitVector().p2() - m_last
                                                               : QPointF(1, 0);
    for (int i = 0; i < count; ++i) {
        QPointF c = center;
        if (dyn.scatterOn && dyn.scatter > 0) {
            const double amount = dyn.scatter / 100.0 * radius * 2 * (dyn.scatterControl > 0 ? control(dyn.scatterControl) : 1.0);
            const QPointF perp(-dir.y(), dir.x());
            c += perp * ((rnd() * 2 - 1) * amount);
            if (dyn.bothAxes)
                c += dir * ((rnd() * 2 - 1) * amount);
        }
        if (smudgeLike()) {
            smudgeDab(c, radius, bp.opacity / 100.f);
            continue;
        }
        Dab d;
        d.center = c;
        d.radius = radius;
        d.angle = angle;
        d.roundness = roundness;
        d.flipX = flipX;
        d.flipY = flipY;
        d.flow = flow;
        d.cap = cap;
        d.texture = textureDepth;
        if (media() == 1) {
            bristleDab(d, dir);
            continue;
        }
        for (const Dab& one : symmetric(d))
            stamp(one, color);
    }
}

std::vector<PaintTool::Dab> PaintTool::symmetric(const Dab& d) const
{
    // Paint Symmetry: the same dab mirrored / rotated around the canvas centre.
    const QSizeF ds = doc()->size();
    const QPointF mid(ds.width() / 2.0, ds.height() / 2.0);
    const QPointF c = d.center, v = c - mid;
    std::vector<Dab> dabs{d};
    auto add = [&](const QPointF& at, double angle, bool mirrored) {
        Dab o = d;
        o.center = at;
        o.angle = angle;
        if (mirrored)
            o.flipY = !o.flipY;
        dabs.push_back(o);
    };
    switch (m_settings->symmetry) {
    case 1: case 5: add(QPointF(mid.x() - v.x(), c.y()), 180 - d.angle, true); break;
    case 2: add(QPointF(c.x(), mid.y() - v.y()), -d.angle, true); break;
    case 3:
        add(QPointF(mid.x() - v.x(), c.y()), 180 - d.angle, true);
        add(QPointF(c.x(), mid.y() - v.y()), -d.angle, true);
        add(mid - v, d.angle + 180, false);
        break;
    case 4: add(mid + QPointF(v.y(), v.x()), 90 - d.angle, true); break;
    case 6: case 9: case 10: {
        const int n = std::clamp(m_settings->symmetrySegments, 2, 12);
        for (int k = 1; k < n; ++k) {
            const double t = 2 * kPi * k / n;
            const QPointF r(v.x() * std::cos(t) - v.y() * std::sin(t), v.x() * std::sin(t) + v.y() * std::cos(t));
            add(mid + r, d.angle + t * 180 / kPi, false);
            if (m_settings->symmetry == 10) // mandala: each segment mirrored too
                add(mid + QPointF(r.x(), -r.y()), -(d.angle + t * 180 / kPi), true);
        }
        if (m_settings->symmetry == 10)
            add(mid + QPointF(v.x(), -v.y()), -d.angle, true);
        break;
    }
    case 7: // spiral: rotated copies that also move towards the centre
        for (int k = 1; k < 6; ++k) {
            const double t = 2 * kPi * k / 6, f = 1.0 - k * 0.12;
            add(mid + QPointF((v.x() * std::cos(t) - v.y() * std::sin(t)) * f, (v.x() * std::sin(t) + v.y() * std::cos(t)) * f),
                d.angle + t * 180 / kPi, false);
        }
        break;
    case 8: add(c + QPointF(ds.width() / 4.0 * (v.x() < 0 ? 1 : -1), 0), d.angle, false); break;
    default: break;
    }
    if (CanvasView::viewOptions().patternPreview) {
        // Pattern Preview: dabs over an edge come back in on the other side (seamless tiles).
        const double reach = d.radius * 1.5 + 2;
        const size_t n = dabs.size();
        for (size_t k = 0; k < n; ++k)
            for (int sx = -1; sx <= 1; ++sx)
                for (int sy = -1; sy <= 1; ++sy) {
                    if (!sx && !sy)
                        continue;
                    const QPointF wc = dabs[k].center + QPointF(sx * ds.width(), sy * ds.height());
                    if (wc.x() + reach >= 0 && wc.y() + reach >= 0 && wc.x() - reach <= ds.width() && wc.y() - reach <= ds.height()) {
                        Dab o = dabs[k];
                        o.center = wc;
                        dabs.push_back(o);
                    }
                }
    }
    return dabs;
}

bool PaintTool::turnsWithStroke() const
{
    const BrushDynamics& d = m_settings->dyn;
    return !smudgeLike() && (media() == 1 || (d.shapeOn && (d.angleControl == 5 || d.angleControl == 6)));
}

int PaintTool::media() const
{
    return m_kind == ToolId::Brush && !m_quickMaskLayer ? m_settings->dyn.media : 0;
}

double PaintTool::stringLength() const
{
    // Up to 100 screen pixels at 100% smoothing; in image pixels when not following the zoom.
    const BrushDynamics& dyn = m_settings->dyn;
    const double len = dyn.smoothing / 100.0 * 100.0;
    return dyn.smoothZoom ? len / std::max(0.01, m_view->zoom()) : len;
}

const QImage& PaintTool::sampledTip(const QImage& tip, int diameter) const
{
    // Small tips are scaled to exactly the size in use. Big ones come from a short ladder of sizes and are
    // scaled while painting: resampling a huge tip for every dab of a pressure stroke would take far too long.
    const int full = std::max(tip.width(), tip.height());
    int want = std::max(1, diameter);
    if (want > 160) {
        want = full;
        while (want / 2 >= diameter)
            want /= 2;
    }
    const std::pair<qint64, int> key{tip.cacheKey(), want};
    const auto it = m_tipCache.find(key);
    if (it != m_tipCache.end())
        return it->second;
    qint64 bytes = 0;
    for (const auto& [k, img] : m_tipCache)
        bytes += img.sizeInBytes();
    if (bytes > 64 * 1024 * 1024 || m_tipCache.size() > 400)
        m_tipCache.clear();
    if (want == full)
        return m_tipCache.emplace(key, tip).first->second;
    const QSize s = tip.size().scaled(want, want, Qt::KeepAspectRatio).expandedTo(QSize(1, 1));
    // Halving first keeps thin bristles that a direct jump to a small size would lose.
    QImage from = tip;
    while (from.width() >= s.width() * 4 && from.height() >= s.height() * 4 && from.width() > 8 && from.height() > 8)
        from = from.scaled(from.size() / 2, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    return m_tipCache.emplace(key, from.scaled(s, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                                       .convertToFormat(QImage::Format_Grayscale8)).first->second;
}

PaintTool::TipSampler PaintTool::sampler(const QImage& tip, int hardness, double radius) const
{
    TipSampler t;
    t.radius = float(radius);
    if (!tip.isNull() && m_kind != ToolId::Pencil) {
        const QImage& img = sampledTip(tip, int(std::lround(radius * 2)));
        t.bits = img.constBits();
        t.w = img.width();
        t.h = img.height();
        t.stride = int(img.bytesPerLine());
        t.scale = float(std::max(t.w, t.h) / std::max(1.0, radius * 2));
        t.cx = t.w / 2.f - 0.5f;
        t.cy = t.h / 2.f - 0.5f;
        return t;
    }
    if (m_kind == ToolId::Pencil) {
        t.hardEdge = true;
        t.radius = std::max(0.5f, t.radius);
    }
    t.hard = hardness / 100.f;
    t.inner = t.radius * t.hard;
    return t;
}

float PaintTool::TipSampler::at(float u, float v) const
{
    if (bits) {
        const float tx = u * scale + cx, ty = v * scale + cy;
        if (tx <= -1.f || ty <= -1.f || tx >= float(w) || ty >= float(h))
            return 0.f;
        const int x0 = int(tx + 1.f) - 1, y0 = int(ty + 1.f) - 1;
        const float fx = tx - x0, fy = ty - y0;
        const uchar* r0 = y0 >= 0 ? bits + qsizetype(y0) * stride : nullptr;
        const uchar* r1 = y0 + 1 < h ? bits + qsizetype(y0 + 1) * stride : nullptr;
        const bool left = x0 >= 0, right = x0 + 1 < w;
        const float a = r0 ? (left ? r0[x0] : 0) * (1.f - fx) + (right ? r0[x0 + 1] : 0) * fx : 0.f;
        const float b = r1 ? (left ? r1[x0] : 0) * (1.f - fx) + (right ? r1[x0 + 1] : 0) * fx : 0.f;
        return (a * (1.f - fy) + b * fy) * (1.f / 255.f);
    }
    const float d2 = u * u + v * v;
    if (hardEdge)
        return d2 <= radius * radius ? 1.f : 0.f;
    if (d2 >= (radius + 0.5f) * (radius + 0.5f))
        return 0.f;
    if (hard >= 0.999f)
        return d2 <= (radius - 0.5f) * std::fabs(radius - 0.5f) ? 1.f : std::clamp(radius + 0.5f - std::sqrt(d2), 0.f, 1.f);
    const float dist = std::sqrt(d2);
    if (dist <= inner)
        return 1.f;
    const float t = (dist - inner) / (radius - inner + 1e-6f);
    const float a = 1.f - t * t * (3.f - 2.f * t);
    return dist > radius ? a * std::clamp(radius + 0.5f - dist, 0.f, 1.f) : a;
}

void PaintTool::stamp(const Dab& dab, const QColor& color)
{
    const BrushDynamics& dyn = m_settings->dyn;
    QPointF c = dab.center - QPointF(m_layer->offset);
    const double radius = dab.radius;
    const bool pencil = m_kind == ToolId::Pencil;
    if (pencil) {
        // Pencil dabs sit on the pixel grid so a 1 px pencil paints exactly one pixel.
        if (int(std::round(radius * 2)) % 2)
            c = QPointF(std::floor(c.x()) + 0.5, std::floor(c.y()) + 0.5);
        else
            c = QPointF(std::round(c.x()), std::round(c.y()));
    }
    const TipSampler tip = sampler(m_settings->tip.sampled, params().hardness, radius);
    const double reach = (tip.bits ? radius * 1.42 : radius) + 1.5; // a turned picture tip sticks out at its corners
    const QRect box = QRect(QPoint(int(std::floor(c.x() - reach)), int(std::floor(c.y() - reach))),
                            QPoint(int(std::ceil(c.x() + reach)), int(std::ceil(c.y() + reach)))) & m_base.rect();
    if (box.isEmpty() || dab.flow <= 0.f || dab.cap <= 0.f)
        return;
    const double rad = dab.angle * kPi / 180.0;
    const float ca = float(std::cos(rad)), sa = float(std::sin(rad));
    const float rr = 1.f / float(std::max(0.01, dab.roundness / 100.0));
    const float fx = dab.flipX ? -1.f : 1.f, fy = dab.flipY ? -1.f : 1.f;
    const int w = m_base.width();
    const QPoint off = m_layer->offset;
    const QRgb dabRgb = color.rgb();
    const bool textured = dyn.textureOn && dyn.textureEachTip;
    const Texture texture(dyn);
    float* const mask = m_mask.data();
    uchar* const colors = m_colorBuf.isNull() ? nullptr : m_colorBuf.bits();
    const qsizetype colorBpl = m_colorBuf.bytesPerLine();
    const float flow = dab.flow, cap = dab.cap;
    parallelBands(box.top(), box.bottom(), box.width(), [&](int first, int last) {
        for (int y = first; y <= last; ++y) {
            float* m = mask + size_t(y) * w;
            QRgb* cb = colors ? reinterpret_cast<QRgb*>(colors + colorBpl * y) : nullptr;
            const float dy = float(y + 0.5 - c.y());
            for (int x = box.left(); x <= box.right(); ++x) {
                const float dx = float(x + 0.5 - c.x());
                float a = tip.at((dx * ca + dy * sa) * fx, (dy * ca - dx * sa) * rr * fy);
                if (a <= 0.f)
                    continue;
                if (textured)
                    a = mixTip(dyn.textureMode, a, texture.at(x + off.x(), y + off.y()), dab.texture);
                if (dyn.noise && a < 0.999f)
                    a = std::clamp(a + (hashNoise(x + off.x(), y + off.y()) - 0.5f) * 2.4f * a * (1.f - a), 0.f, 1.f);
                const float add = a * flow;
                if (add <= 0.f)
                    continue;
                const float before = m[x];
                const float now = pencil ? std::max(before, add * cap) : before < cap ? before + add * (cap - before) : before;
                m[x] = now;
                if (cb) {
                    // Colour dynamics: mix the dab colour into what is already in the stroke.
                    const float t = now > 0.f ? std::min(1.f, add * cap / now) : 1.f;
                    const QRgb o = cb[x];
                    cb[x] = qRgb(int(qRed(o) + (qRed(dabRgb) - qRed(o)) * t + 0.5f), int(qGreen(o) + (qGreen(dabRgb) - qGreen(o)) * t + 0.5f),
                                 int(qBlue(o) + (qBlue(dabRgb) - qBlue(o)) * t + 0.5f));
                }
            }
        }
    });
    m_dirty |= box;
    m_maskUsed |= box;
}

// The second tip of a dual brush paints a stroke of its own along the same line.
void PaintTool::strokeDual(const QPointF& from, const QPointF& to, qreal pressure)
{
    const BrushDynamics& dyn = m_settings->dyn;
    const double size = std::max(1.0, params().size * dyn.dualSize / 100.0);
    const double spacing = std::max(1.0, size * dyn.dualSpacing / 100.0);
    const QLineF line(from, to);
    const double len = line.length();
    const bool first = len < 1e-6;
    const QPointF along = first ? QPointF(1, 0) : (to - from) / len;
    const QPointF across(-along.y(), along.x());
    auto rnd = [this] { return m_rng.generateDouble(); };
    auto put = [&](const QPointF& at) {
        for (int i = 0; i < std::clamp(dyn.dualCount, 1, 16); ++i) {
            const double amount = dyn.dualScatter / 100.0 * size;
            Dab d;
            d.center = at + across * ((rnd() * 2 - 1) * amount);
            if (dyn.dualBothAxes)
                d.center += along * ((rnd() * 2 - 1) * amount);
            d.radius = size / 2 * (m_settings->pressureSize ? std::max<qreal>(0.05, pressure) : 1.0);
            // Turned at random, so the two tips don't repeat side by side.
            d.angle = dyn.dualTip.isNull() ? -dyn.dualAngle : rnd() * 360.0;
            d.roundness = dyn.dualRoundness;
            for (const Dab& one : symmetric(d))
                stampDual(one);
        }
    };
    if (first) {
        put(from);
        return;
    }
    double t = spacing - m_dualCarry;
    for (; t <= len; t += spacing)
        put(line.pointAt(t / len));
    m_dualCarry = len - (t - spacing);
}

void PaintTool::stampDual(const Dab& dab)
{
    const BrushDynamics& dyn = m_settings->dyn;
    const QPointF c = dab.center - QPointF(m_layer->offset);
    const TipSampler tip = sampler(dyn.dualTip, dyn.dualHardness, dab.radius);
    const double reach = (tip.bits ? dab.radius * 1.42 : dab.radius) + 1.5;
    const QRect box = QRect(QPoint(int(std::floor(c.x() - reach)), int(std::floor(c.y() - reach))),
                            QPoint(int(std::ceil(c.x() + reach)), int(std::ceil(c.y() + reach)))) & m_base.rect();
    if (box.isEmpty())
        return;
    const double rad = dab.angle * kPi / 180.0;
    const float ca = float(std::cos(rad)), sa = float(std::sin(rad)), rr = 1.f / float(std::max(0.01, dab.roundness / 100.0));
    const int w = m_base.width();
    parallelBands(box.top(), box.bottom(), box.width(), [&](int first, int last) {
        for (int y = first; y <= last; ++y) {
            float* m = m_dualMask.data() + size_t(y) * w;
            const float dy = float(y + 0.5 - c.y());
            for (int x = box.left(); x <= box.right(); ++x) {
                const float dx = float(x + 0.5 - c.x());
                m[x] = std::max(m[x], tip.at(dx * ca + dy * sa, (dy * ca - dx * sa) * rr));
            }
        }
    });
    m_maskUsed |= box;
    m_dirty |= box & m_maskUsed;
}

// How much colour lies under the brush: the average of a few points of the layer, white left out (it reads as bare paper).
QColor PaintTool::canvasColorUnder(const QPointF& center, double radius, double* amount) const
{
    const QPointF c = center - QPointF(m_layer->offset);
    float r = 0, g = 0, b = 0, sum = 0;
    for (int j = -2; j <= 2; ++j)
        for (int i = -2; i <= 2; ++i) {
            const QPoint p(int(c.x() + i * radius * 0.35), int(c.y() + j * radius * 0.35));
            if (!m_base.rect().contains(p))
                continue;
            const QRgb px = reinterpret_cast<const QRgb*>(m_base.constScanLine(p.y()))[p.x()];
            const int a = qAlpha(px);
            const int lowest = std::min({qRed(px), qGreen(px), qBlue(px)});
            const float wgt = float(a - lowest) / 255.f; // coloured or dark = paint
            if (wgt <= 0.f)
                continue;
            const float k = wgt / a;
            r += qRed(px) * k;
            g += qGreen(px) * k;
            b += qBlue(px) * k;
            sum += wgt;
        }
    *amount = sum / 25.0;
    return sum > 0.f ? QColor::fromRgbF(std::min(1.f, r / sum), std::min(1.f, g / sum), std::min(1.f, b / sum)) : QColor(Qt::white);
}

// Oil: the tip is a row of bristles. Each carries its own paint, picks up what it runs over and runs dry on its own.
void PaintTool::bristleDab(const Dab& dab, const QPointF& dirIn)
{
    const BrushDynamics& dyn = m_settings->dyn;
    const double radius = dab.radius;
    if (m_bristles.empty()) {
        const int n = std::clamp(int(params().size / 2.2), 6, 220);
        const QColor fg = m_color;
        for (int i = 0; i < n; ++i) {
            Bristle b;
            b.strength = 0.35f + 0.65f * float(m_rng.generateDouble());
            b.load = 0.55f + 0.45f * float(m_rng.generateDouble());
            const float tone = 1.f + (float(m_rng.generateDouble()) - 0.5f) * 0.10f;
            b.r = std::min(255.f, fg.red() * tone);
            b.g = std::min(255.f, fg.green() * tone);
            b.b = std::min(255.f, fg.blue() * tone);
            m_bristles.push_back(b);
        }
        m_travelled = 0;
        const double a = qDegreesToRadians(m_initialAngle);
        m_bristleDir = m_haveInitialAngle ? QPointF(std::cos(a), std::sin(a)) : dirIn;
    }
    // The brush turns with the stroke, but not in jerks.
    const QPointF moved = dab.center - m_last;
    const double step = std::hypot(moved.x(), moved.y());
    if (step > 0.5) {
        const double k = std::min(1.0, step / std::max(2.0, radius * 0.35));
        m_bristleDir = m_bristleDir * (1 - k) + moved / step * k;
        const double l = std::hypot(m_bristleDir.x(), m_bristleDir.y());
        m_bristleDir = l > 1e-3 ? m_bristleDir / l : moved / step;
        m_travelled += std::max(1.0, params().size * 0.04);
    }
    const QPointF dir = m_bristleDir, across(-dir.y(), dir.x());
    const int n = int(m_bristles.size());
    const float mix = dyn.oilMix / 100.f;
    // Paint left: a full brush covers a long way, a nearly empty one starts scratching at once.
    const double range = std::max(1.0, params().size * (1.0 + dyn.oilLoad / 100.0 * dyn.oilLoad / 100.0 * 40.0));
    const float used = dyn.oilLoad >= 100 ? 0.f : float(m_travelled / range);
    const QPointF lc = dab.center - QPointF(m_layer->offset);
    const QColor fg = m_color;
    for (int i = 0; i < n; ++i) {
        Bristle& b = m_bristles[size_t(i)];
        const double at = (2.0 * (i + 0.5) / n - 1.0) * radius;
        const QPoint p((lc + across * at).toPoint());
        if (mix > 0.f && m_base.rect().contains(p)) {
            const QRgb px = reinterpret_cast<const QRgb*>(m_layer->image.constScanLine(p.y()))[p.x()];
            const int a = qAlpha(px);
            if (a > 0) {
                const bool bare = qRed(px) == 255 && qGreen(px) == 255 && qBlue(px) == 255; // untouched white
                const float k = mix * mix * (bare ? 0.02f : 0.16f) * a / 255.f;
                b.r += (qRed(px) * 255.f / a - b.r) * k;
                b.g += (qGreen(px) * 255.f / a - b.g) * k;
                b.b += (qBlue(px) * 255.f / a - b.b) * k;
            }
            const float back = 0.03f * (1.f - mix * 0.8f);
            b.r += (fg.red() - b.r) * back;
            b.g += (fg.green() - b.g) * back;
            b.b += (fg.blue() - b.b) * back;
        }
    }
    const float streaks = dyn.oilBristles / 100.f;
    const int w = m_base.width();
    const QPoint off = m_layer->offset;
    const float grainScale = 1.f / 2.2f;
    for (const Dab& one : symmetric(dab)) {
        // Where this copy's bristles run: the same turn or mirror as the copy itself.
        QPointF d1 = dir;
        if (one.angle != dab.angle || one.flipY != dab.flipY) {
            const double turn = (one.angle - (one.flipY != dab.flipY ? -dab.angle : dab.angle)) * kPi / 180.0;
            const QPointF m = one.flipY != dab.flipY ? QPointF(dir.x(), -dir.y()) : dir;
            d1 = QPointF(m.x() * std::cos(turn) - m.y() * std::sin(turn), m.x() * std::sin(turn) + m.y() * std::cos(turn));
        }
        const QPointF a1 = one.flipY != dab.flipY ? QPointF(d1.y(), -d1.x()) : QPointF(-d1.y(), d1.x());
        const QPointF c = one.center - QPointF(off);
        const TipSampler tip = sampler(m_settings->tip.sampled, params().hardness, radius);
        const double reach = (tip.bits ? radius * 1.42 : radius) + 1.5;
        const QRect box = QRect(QPoint(int(std::floor(c.x() - reach)), int(std::floor(c.y() - reach))),
                                QPoint(int(std::ceil(c.x() + reach)), int(std::ceil(c.y() + reach)))) & m_base.rect();
        if (box.isEmpty())
            continue;
        const double rad = one.angle * kPi / 180.0;
        const float ca = float(std::cos(rad)), sa = float(std::sin(rad)), rr = 1.f / float(std::max(0.01, one.roundness / 100.0));
        const float fx = one.flipX ? -1.f : 1.f, fy = one.flipY ? -1.f : 1.f;
        const float ax = float(a1.x()), ay = float(a1.y());
        uchar* const colors = m_colorBuf.bits();
        const qsizetype colorBpl = m_colorBuf.bytesPerLine();
        parallelBands(box.top(), box.bottom(), box.width() * 2, [&](int first, int last) {
            for (int y = first; y <= last; ++y) {
                float* m = m_mask.data() + size_t(y) * w;
                float* paint = m_paint.data() + size_t(y) * w;
                QRgb* cb = reinterpret_cast<QRgb*>(colors + colorBpl * y);
                const float dy = float(y + 0.5 - c.y());
                for (int x = box.left(); x <= box.right(); ++x) {
                    const float dx = float(x + 0.5 - c.x());
                    const float a = tip.at((dx * ca + dy * sa) * fx, (dy * ca - dx * sa) * rr * fy);
                    if (a <= 0.f)
                        continue;
                    const float pos = std::clamp(((dx * ax + dy * ay) / float(radius) + 1.f) * 0.5f * n - 0.5f, 0.f, n - 1.f);
                    const int i0 = int(pos), i1 = std::min(n - 1, i0 + 1);
                    const float f = pos - i0;
                    const Bristle &p0 = m_bristles[size_t(i0)], &p1 = m_bristles[size_t(i1)];
                    const float strength = p0.strength + (p1.strength - p0.strength) * f;
                    const float load = p0.load + (p1.load - p0.load) * f;
                    // Dry bristles only catch the raised grain of the canvas.
                    const float left = std::clamp(load + 0.25f - used * (1.6f - strength), 0.f, 1.f);
                    const float grain = valueNoise((x + off.x()) * grainScale, (y + off.y()) * grainScale) * 0.6f
                                      + hashNoise(x + off.x(), y + off.y()) * 0.4f;
                    const float wetEnough = smoothStep(0.f, 0.35f, left - grain * 0.55f);
                    const float add = a * (1.f - streaks * 0.55f * (1.f - strength)) * wetEnough * one.flow;
                    if (add <= 0.003f)
                        continue;
                    const float before = m[x];
                    const float now = before < one.cap ? before + add * (one.cap - before) : before;
                    m[x] = now;
                    const float t = now > 0.f ? std::clamp(add / now, 0.f, 1.f) * 0.85f : 1.f;
                    const QRgb o = cb[x];
                    const float r = p0.r + (p1.r - p0.r) * f, g = p0.g + (p1.g - p0.g) * f, bl = p0.b + (p1.b - p0.b) * f;
                    cb[x] = before <= 0.f ? qRgb(int(r + 0.5f), int(g + 0.5f), int(bl + 0.5f))
                                          : qRgb(int(qRed(o) + (r - qRed(o)) * t + 0.5f), int(qGreen(o) + (g - qGreen(o)) * t + 0.5f),
                                                 int(qBlue(o) + (bl - qBlue(o)) * t + 0.5f));
                    // Thickness: ridges between the bristles, less where the paint runs out.
                    paint[x] += (strength * strength * left * (0.4f + 0.6f * streaks) - paint[x]) * std::min(1.f, add * 0.6f);
                }
            }
        });
        m_dirty |= box;
        m_maskUsed |= box;
    }
}

void PaintTool::coverageRow(int y, int x0, int x1, float* out) const
{
    const BrushDynamics& dyn = m_settings->dyn;
    const size_t row = size_t(y) * m_base.width();
    const float* m = m_mask.data() + row;
    std::copy(m + x0, m + x1 + 1, out);
    if (smudgeLike())
        return;
    const QPoint off = m_layer->offset;
    if (dyn.dualOn && m_dualMask.size() == m_mask.size()) {
        const float* d = m_dualMask.data() + row;
        for (int x = x0; x <= x1; ++x)
            if (out[x - x0] > 0.f)
                out[x - x0] = mixTip(dyn.dualMode, out[x - x0], d[x], 1.f);
    }
    if (dyn.textureOn && !dyn.textureEachTip) {
        const Texture texture(dyn);
        for (int x = x0; x <= x1; ++x)
            if (out[x - x0] > 0.f)
                out[x - x0] = mixTip(dyn.textureMode, out[x - x0], texture.at(x + off.x(), y + off.y()), dyn.textureDepth / 100.f);
    }
    if (media() == 2) {
        // Watercolor: the wet shape gets a ragged outline, pigment gathers along it and settles in the paper's grain.
        const float wetness = dyn.waterWetness / 100.f, pigment = dyn.waterPigment / 100.f;
        const float rimAmount = dyn.waterEdges / 100.f, grain = dyn.waterGrain / 100.f;
        const float big = 1.f / std::clamp(params().size / 7.f, 3.f, 90.f), small = 1.f / std::clamp(params().size / 28.f, 1.5f, 14.f);
        const int dy = y + off.y();
        for (int x = x0; x <= x1; ++x) {
            const float a = out[x - x0];
            if (a <= 0.f)
                continue;
            const int dx = x + off.x();
            const float n1 = valueNoise(dx * big, dy * big), n2 = valueNoise(dx * small + 31.f, dy * small + 17.f);
            const float ragged = ((n1 - 0.5f) * 0.5f + (n2 - 0.5f) * 0.2f) * (0.25f + wetness);
            const float start = std::clamp(0.24f + ragged, 0.03f, 0.75f);
            const float inside = smoothStep(start, start + 0.2f, a);
            const float rim = inside * (1.f - smoothStep(start + 0.12f, start + 0.45f, a));
            const float blotch = 0.78f + 0.44f * valueNoise(dx * big * 0.55f + 7.f, dy * big * 0.55f + 3.f);
            const float paper = valueNoise(dx * 0.45f, dy * 0.45f) * 0.55f + hashNoise(dx, dy) * 0.45f;
            float d = inside * (0.12f + 0.62f * pigment) * blotch + rim * rimAmount * (0.15f + 0.45f * pigment);
            d *= 1.f - grain * (paper - 0.35f) * 1.1f;
            out[x - x0] = std::clamp(d, 0.f, 1.f);
        }
        return;
    }
    if (dyn.wetEdges)
        for (int x = x0; x <= x1; ++x) {
            float& a = out[x - x0];
            a = a * 0.5f + a * (1.f - a) * 1.6f;
        }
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
    const TipSampler tip = sampler(m_settings->tip.sampled, params().hardness, radius);
    uchar* const bits8 = m_layer->image.bits();
    uchar* const bits16 = deep ? m_hi16.bits() : nullptr;
    const qsizetype bpl8 = m_layer->image.bytesPerLine(), bpl16 = deep ? m_hi16.bytesPerLine() : 0;
    const float pxMax = t_pxMax;
    std::mutex joining;
    parallelBands(0, n - 1, n, [&](int first, int last) {
    t_pxMax = pxMax;
    int minX = m_base.width(), maxX = -1, minY = m_base.height(), maxY = -1;
    for (int j = first; j <= last; ++j) {
        const int ly = cy - R + j;
        if (ly < 0 || ly >= m_base.height())
            continue;
        QRgb* row = reinterpret_cast<QRgb*>(bits8 + bpl8 * ly);
        uchar* row16 = deep ? bits16 + bpl16 * ly : nullptr;
        const int dyDoc = ly + off.y();
        const uchar* s = (hasSel && dyDoc >= 0 && dyDoc < sel.height()) ? sel.constScanLine(dyDoc) : nullptr;
        for (int i = 0; i < n; ++i) {
            const int lx = cx - R + i;
            if (lx < 0 || lx >= m_base.width())
                continue;
            float t = tip.at(float(i - R - (c.x() - cx)), float(j - R - (c.y() - cy)));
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
            } else if (t > 0.f) {
                const int a = std::clamp(int(out[3] + 0.5f), 0, 255);
                row[lx] = qRgba(std::clamp(int(out[0] + 0.5f), 0, a), std::clamp(int(out[1] + 0.5f), 0, a),
                                std::clamp(int(out[2] + 0.5f), 0, a), a);
            }
            if (t > 0.f) {
                minX = std::min(minX, lx);
                maxX = std::max(maxX, lx);
                minY = std::min(minY, ly);
                maxY = std::max(maxY, ly);
            }
        }
    }
    if (maxX >= minX) {
        std::lock_guard lock(joining);
        touched |= QRect(QPoint(minX, minY), QPoint(maxX, maxY));
    }
    });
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
    if (media() == 1)
        layerRect = layerRect.adjusted(-1, -1, 1, 1) & m_base.rect(); // the light on the paint looks at its neighbours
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
    uchar* const bits8 = m_layer->image.bits();
    uchar* const bits16 = deep ? m_hi16.bits() : nullptr;
    const qsizetype bpl8 = m_layer->image.bytesPerLine(), bpl16 = deep ? m_hi16.bytesPerLine() : 0;
    const float pxMax = t_pxMax;
    const int wet = media();
    const float relief = wet == 1 ? m_settings->dyn.oilThickness / 100.f : 0.f;
    // Watercolor is see-through: it tints what is below it instead of covering it.
    const int brushMode = wet == 2 && m_settings->paintMode == int(BlendMode::Normal) ? int(BlendMode::Multiply) : m_settings->paintMode;

    parallelBands(layerRect.top(), layerRect.bottom(), layerRect.width() * 3, [&](int firstRow, int lastRow) {
    t_pxMax = pxMax;
    std::vector<float> coverage(size_t(layerRect.width()));
    for (int y = firstRow; y <= lastRow; ++y) {
        const QRgb* b = reinterpret_cast<const QRgb*>(m_base.constScanLine(y));
        QRgb* o = reinterpret_cast<QRgb*>(bits8 + bpl8 * y);
        const uchar* b16 = deep ? m_base16.constScanLine(y) : nullptr;
        uchar* o16 = deep ? bits16 + bpl16 * y : nullptr;
        coverageRow(y, layerRect.left(), layerRect.right(), coverage.data());
        const float* m = coverage.data() - layerRect.left();
        // Oil: the paint's thickness here and in the rows around, for light and shade.
        const float* paint = relief > 0.f ? &m_paint[size_t(y) * w] : nullptr;
        const float* paintUp = paint ? &m_paint[size_t(std::max(0, y - 1)) * w] : nullptr;
        const float* paintDown = paint ? &m_paint[size_t(std::min(m_base.height() - 1, y + 1)) * w] : nullptr;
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
                if (paint) {
                    // Lit from the top left: slopes facing the light get brighter, the others darker.
                    const float dx = paint[std::min(w - 1, x + 1)] - paint[std::max(0, x - 1)];
                    const float dy2 = paintDown[x] - paintUp[x];
                    const float light = std::clamp((dx + dy2) * relief * 1.6f, -0.45f, 0.5f);
                    if (light >= 0.f) {
                        r += (255.f - r) * light;
                        g += (255.f - g) * light;
                        bl += (255.f - bl) * light;
                    } else {
                        r *= 1.f + light;
                        g *= 1.f + light;
                        bl *= 1.f + light;
                    }
                }
                const int mode = m_kind == ToolId::Eraser ? int(BlendMode::Normal) : brushMode;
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
    });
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
    if (m_awaitingDirection) { // just a click
        m_awaitingDirection = false;
        dab(m_last, m_lastPressure);
        composite(m_dirty);
    }
    if (pixelLines()) { // the last square of the line
        std::vector<QPointF> at;
        m_line.end(&at);
        pixelDabs(at, m_lastPressure);
        composite(m_dirty);
    }
    m_painting = false;
    if (m_airbrush)
        m_airbrush->stop();
    if (m_hold)
        m_hold->stop();
    m_watching = false;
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
    clearStrokeBuffers();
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

void PaintTool::clearStrokeBuffers()
{
    for (std::vector<float>* buf : {&m_mask, &m_dualMask, &m_paint}) {
        if (buf->size() < size_t(m_maskWidth) * (m_maskUsed.bottom() + 1))
            continue;
        for (int y = m_maskUsed.top(); y <= m_maskUsed.bottom(); ++y)
            std::fill_n(buf->begin() + qint64(y) * m_maskWidth + m_maskUsed.left(), m_maskUsed.width(), 0.f);
    }
    m_maskUsed = QRect();
}

void PaintTool::deactivate()
{
    endStroke();
    for (std::vector<float>* buf : {&m_dualMask, &m_paint}) {
        buf->clear();
        buf->shrink_to_fit();
    }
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
        // The edges of a sampled tip, drawn once for each size on screen.
        const int px = std::clamp(int(std::lround(r * 2)), 4, 1024);
        const std::pair<qint64, int> key{tip.sampled.cacheKey(), px};
        if (m_ghost.isNull() || m_ghostKey != key) {
            const QImage t = sampledTip(tip.sampled, px);
            m_ghost = QImage(t.size(), QImage::Format_ARGB32_Premultiplied);
            m_ghost.fill(Qt::transparent);
            auto solid = [&t](int x, int y) {
                return x >= 0 && y >= 0 && x < t.width() && y < t.height() && t.constScanLine(y)[x] > 70;
            };
            for (int y = 0; y < t.height(); ++y) {
                QRgb* o = reinterpret_cast<QRgb*>(m_ghost.scanLine(y));
                for (int x = 0; x < t.width(); ++x)
                    if (solid(x, y) && !(solid(x - 1, y) && solid(x + 1, y) && solid(x, y - 1) && solid(x, y + 1)))
                        o[x] = (x + y) % 2 ? qRgba(210, 210, 210, 210) : qRgba(0, 0, 0, 170);
            }
            m_ghostKey = key;
        }
        p.scale(tip.flipX ? -1 : 1, (tip.flipY ? -1 : 1) * tip.roundness / 100.0);
        const QSizeF size = QSizeF(m_ghost.size()) * (r * 2 / px);
        p.drawImage(QRectF(QPointF(-size.width() / 2, -size.height() / 2), size), m_ghost);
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
