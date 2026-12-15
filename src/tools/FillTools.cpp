#include "tools/FillTools.h"

#include "CanvasView.h"
#include "Document.h"
#include "ImageOps.h"
#include "Layer.h"

#include <QPainter>

#include <cmath>
#include <algorithm>
#include "Patterns.h"
#include "GradientLibrary.h"
#include "ToolSettings.h"
static constexpr double M_PI_PEP = 3.14159265358979323846;
#include <vector>

// ------------------------------------------------------------------ paint bucket

void BucketTool::press(const ToolEvent& e)
{
    if (e.button != Qt::LeftButton)
        return;
    Document* d = doc();
    Layer* layer = ToolUtil::paintableLayer(m_view, d);
    if (!layer)
        return;
    const QPoint p(int(std::floor(e.pos.x())), int(std::floor(e.pos.y())));
    if (!QRect(QPoint(0, 0), d->size()).contains(p))
        return;
    ToolUtil::ensureCoversCanvas(layer, d->size());

    // Colours are compared on the layer itself, or on the whole image.
    const QImage source = m_settings->sampleAllLayers
        ? d->image()
        : layer->image.copy(QRect(-layer->offset, d->size()));
    const int w = source.width(), h = source.height();
    const QRgb seed = source.pixel(p);
    const int tol = m_settings->tolerance;
    auto similar = [&](QRgb c) {
        return std::abs(qRed(c) - qRed(seed)) <= tol && std::abs(qGreen(c) - qGreen(seed)) <= tol
            && std::abs(qBlue(c) - qBlue(seed)) <= tol && std::abs(qAlpha(c) - qAlpha(seed)) <= tol;
    };

    QImage mask(w, h, QImage::Format_Grayscale8);
    mask.fill(0);
    if (m_settings->contiguous) {
        // Scanline flood fill.
        std::vector<QPoint> stack{p};
        while (!stack.empty()) {
            QPoint q = stack.back();
            stack.pop_back();
            const QRgb* line = reinterpret_cast<const QRgb*>(source.constScanLine(q.y()));
            uchar* m = mask.scanLine(q.y());
            if (m[q.x()] || !similar(line[q.x()]))
                continue;
            int l = q.x(), r = q.x();
            while (l > 0 && !m[l - 1] && similar(line[l - 1])) --l;
            while (r < w - 1 && !m[r + 1] && similar(line[r + 1])) ++r;
            std::fill(m + l, m + r + 1, uchar(255));
            for (int ny : {q.y() - 1, q.y() + 1}) {
                if (ny < 0 || ny >= h)
                    continue;
                const QRgb* nl = reinterpret_cast<const QRgb*>(source.constScanLine(ny));
                const uchar* nm = mask.constScanLine(ny);
                bool inRun = false;
                for (int x = l; x <= r; ++x) {
                    const bool ok = !nm[x] && similar(nl[x]);
                    if (ok && !inRun)
                        stack.push_back(QPoint(x, ny));
                    inRun = ok;
                }
            }
        }
    } else {
        for (int y = 0; y < h; ++y) {
            const QRgb* line = reinterpret_cast<const QRgb*>(source.constScanLine(y));
            uchar* m = mask.scanLine(y);
            for (int x = 0; x < w; ++x)
                if (similar(line[x]))
                    m[x] = 255;
        }
    }
    if (m_settings->antiAlias && m_settings->bucketAntiAlias) {
        // Soften the fill's edge by a pixel, like the familiar editor's Anti-alias.
        QImage soft(mask.size(), QImage::Format_Grayscale8);
        for (int y = 0; y < h; ++y) {
            const uchar* r0 = mask.constScanLine(std::max(0, y - 1));
            const uchar* r1 = mask.constScanLine(y);
            const uchar* r2 = mask.constScanLine(std::min(h - 1, y + 1));
            uchar* o = soft.scanLine(y);
            for (int x = 0; x < w; ++x) {
                if (r1[x] == 255) {
                    // Inside pixels stay full unless they touch the edge.
                    const int xl = std::max(0, x - 1), xr = std::min(w - 1, x + 1);
                    const int sum = r0[x] + r2[x] + r1[xl] + r1[xr];
                    o[x] = sum == 4 * 255 ? 255 : 210;
                } else {
                    const int xl = std::max(0, x - 1), xr = std::min(w - 1, x + 1);
                    o[x] = (r0[x] + r2[x] + r1[xl] + r1[xr]) > 0 ? 40 : 0;
                }
            }
        }
        mask = soft;
    }
    const QRgb fg = m_settings->foreground.rgb();
    const bool pattern = m_settings->bucketSource == 1;
    const Pattern& pat = Patterns::at(m_settings->pattern);
    ImageOps::fillLayerWith(layer, mask, [&](int x, int y) {
        if (!pattern || pat.image.isNull())
            return fg;
        const QImage& t = pat.image;
        return qUnpremultiply(t.pixel(x % t.width(), y % t.height())) | 0xff000000u;
    }, m_settings->fillOpacity / 100.0, m_settings->bucketMode, d);
    d->commit("Paint Bucket");
}

// ------------------------------------------------------------------ gradient

void GradientTool::press(const ToolEvent& e)
{
    if (e.button != Qt::LeftButton)
        return;
    if (!ToolUtil::maskTarget(doc()) && !ToolUtil::paintableLayer(m_view, doc()))
        return;
    m_dragging = true;
    m_start = m_end = e.pos;
}

void GradientTool::move(const ToolEvent& e)
{
    if (!m_dragging)
        return;
    m_end = e.pos;
    if (e.modifiers & Qt::ShiftModifier) {
        // Snap to 45 degree steps.
        QLineF l(m_start, m_end);
        l.setAngle(std::round(l.angle() / 45.0) * 45.0);
        m_end = l.p2();
    }
    updateView();
}

void GradientTool::release(const ToolEvent&)
{
    if (!m_dragging)
        return;
    m_dragging = false;
    updateView();
    if (QLineF(m_start, m_end).length() < 1)
        return;
    Document* d = doc();
    Layer* maskLayer = ToolUtil::maskTarget(d);
    std::shared_ptr<Layer> proxy;
    Layer* layer = nullptr;
    if (maskLayer) {
        proxy = std::make_shared<Layer>();
        proxy->image = ToolUtil::maskToGray(maskLayer, d->size());
        layer = proxy.get();
    } else {
        layer = ToolUtil::paintableLayer(m_view, d);
        if (!layer)
            return;
        ToolUtil::ensureCoversCanvas(layer, d->size());
    }

    QColor a = m_settings->foreground, b = m_settings->background;
    if (maskLayer) {
        a = QColor(qGray(a.rgb()), qGray(a.rgb()), qGray(a.rgb()));
        b = QColor(qGray(b.rgb()), qGray(b.rgb()), qGray(b.rgb()));
    }
    if (m_settings->gradientReverse)
        std::swap(a, b);
    // Five styles (linear, radial, angle, reflected, diamond), the chosen gradient's stops and dither.
    QGradientStops stops = GradientLibrary::resolve(m_settings->gradientIndex, m_settings->foreground, m_settings->background);
    (void)a;
    (void)b;
    if (m_settings->gradientReverse) {
        QGradientStops rev;
        for (auto it = stops.rbegin(); it != stops.rend(); ++it)
            rev.push_back({1.0 - it->first, it->second});
        stops = rev;
    }
    if (maskLayer)
        for (auto& st : stops) {
            const int g = qGray(st.second.rgb());
            st.second = QColor(g, g, g, st.second.alpha());
        }
    // Colour table for quick lookups.
    std::vector<QRgb> table(1024);
    for (int i = 0; i < 1024; ++i) {
        const double t = i / 1023.0;
        size_t k = 0;
        while (k + 1 < size_t(stops.size()) && stops[int(k + 1)].first < t)
            ++k;
        const auto& s0 = stops[int(k)];
        const auto& s1 = stops[int(std::min<size_t>(k + 1, size_t(stops.size()) - 1))];
        const double span = std::max(1e-9, s1.first - s0.first);
        const double f = std::clamp((t - s0.first) / span, 0.0, 1.0);
        const QColor c0 = s0.second, c1 = s1.second;
        const double al = c0.alphaF() + (c1.alphaF() - c0.alphaF()) * f;
        table[size_t(i)] = qPremultiply(qRgba(int(c0.red() + (c1.red() - c0.red()) * f + 0.5),
                                              int(c0.green() + (c1.green() - c0.green()) * f + 0.5),
                                              int(c0.blue() + (c1.blue() - c0.blue()) * f + 0.5), int(al * 255 + 0.5)));
    }
    QImage grad(d->size(), QImage::Format_ARGB32_Premultiplied);
    const QPointF dir = m_end - m_start;
    const double len = std::max(1e-6, std::hypot(dir.x(), dir.y()));
    const double ux = dir.x() / len, uy = dir.y() / len;
    const int style = m_settings->gradientStyle;
    const double baseAngle = std::atan2(uy, ux);
    for (int y = 0; y < grad.height(); ++y) {
        QRgb* o = reinterpret_cast<QRgb*>(grad.scanLine(y));
        for (int x = 0; x < grad.width(); ++x) {
            const double px = x + 0.5 - m_start.x(), py = y + 0.5 - m_start.y();
            const double along = (px * ux + py * uy) / len, across = (-px * uy + py * ux) / len;
            double t;
            switch (style) {
            case 1: t = std::hypot(px, py) / len; break;
            case 2: {
                double ang = std::atan2(py, px) - baseAngle;
                ang = std::fmod(ang + 4 * M_PI_PEP, 2 * M_PI_PEP);
                t = 1.0 - ang / (2 * M_PI_PEP);
                break;
            }
            case 3: t = std::fabs(along); break;
            case 4: t = std::fabs(along) + std::fabs(across); break;
            default: t = along; break;
            }
            if (m_settings->gradientDither)
                t += ((quint32(x * 2654435761u) ^ quint32(y * 40503u)) % 1000 / 1000.0 - 0.5) / 512.0;
            o[x] = table[size_t(std::clamp(int(t * 1023 + 0.5), 0, 1023))];
        }
    }
    ImageOps::drawOverLayerMode(layer, grad, m_settings->gradientOpacity / 100.0, maskLayer ? int(BlendMode::Normal) : m_settings->gradientMode, d);
    if (maskLayer)
        ToolUtil::grayToMask(maskLayer, proxy->image, proxy->image.rect());
    d->commit("Gradient");
}

void GradientTool::paintOverlay(QPainter& p)
{
    if (!m_dragging)
        return;
    const QPointF a = m_view->imageToView(m_start), b = m_view->imageToView(m_end);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(QColor(0, 0, 0, 180), 3));
    p.drawLine(a, b);
    p.setPen(QPen(Qt::white, 1));
    p.drawLine(a, b);
    p.setBrush(Qt::white);
    p.drawEllipse(a, 3, 3);
    p.drawEllipse(b, 3, 3);
}
