#include "tools/FillTools.h"

#include "CanvasView.h"
#include "Document.h"
#include "ImageOps.h"
#include "Layer.h"
#include "LineArt.h"
#include "SelectOps.h"

#include <QPainter>
#include <QJsonDocument>
#include <QKeyEvent>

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
    if (m_settings->contiguous && m_settings->bucketGap > 0) {
        mask = LineArt::floodMask(source, p, tol, m_settings->bucketGap);
    } else if (m_settings->contiguous) {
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
    if (m_settings->bucketGrow > 0) {
        const std::vector<float> away = SelectOps::distanceTo(mask, true);
        for (int y = 0; y < h; ++y) {
            uchar* m = mask.scanLine(y);
            for (int x = 0; x < w; ++x)
                if (away[size_t(y) * w + x] <= float(m_settings->bucketGrow))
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

QString GradientTool::signature() const
{
    return QString("%1|%2|%3|%4|%5|%6|%7|%8").arg(m_settings->gradientStyle).arg(m_settings->gradientReverse)
        .arg(m_settings->gradientIndex).arg(m_settings->gradientOpacity).arg(m_settings->gradientMode)
        .arg(m_settings->gradientDither).arg(m_settings->foreground.rgba()).arg(m_settings->background.rgba())
        + (m_settings->gradientIndex == GradientLibrary::Custom
               ? QString::fromUtf8(QJsonDocument(GradientLibrary::definition(GradientLibrary::Custom).toJson()).toJson(QJsonDocument::Compact))
               : QString());
}

bool GradientTool::isLive() const
{
    if (!m_haveLast)
        return false;
    Document* d = doc();
    Layer* t = d ? d->findLayer(m_layerId) : nullptr;
    if (!t)
        return false;
    // Something else (another tool, undo) changed the pixels: the gradient is final.
    return (m_onMask ? t->mask.image.cacheKey() : t->image.cacheKey()) == m_resultKey;
}

void GradientTool::editLast()
{
    if (isLive()) {
        m_live = true;
        updateView();
    } else {
        status("The last gradient can't be edited any more (the layer changed since). Drag to draw a new one.");
    }
}

void GradientTool::settingsChanged()
{
    if (m_live && isLive() && signature() != m_signature)
        draw(true);
    updateView();
}

int GradientTool::hitHandle(const QPointF& pos) const
{
    if (!m_live)
        return 0;
    const QPointF v = m_view->imageToView(pos);
    auto near = [&](const QPointF& p) { return QLineF(v, m_view->imageToView(p)).length() <= 8; };
    if (near(m_end))
        return 2;
    if (near(m_start))
        return 1;
    if (near((m_start + m_end) / 2))
        return 3;
    return 0;
}

void GradientTool::press(const ToolEvent& e)
{
    if (e.button != Qt::LeftButton)
        return;
    if (m_live && !isLive())
        m_live = false;
    m_handle = hitHandle(e.pos);
    if (m_handle) {
        m_dragging = true;
        m_grab = e.pos;
        m_grabStart = m_start;
        m_grabEnd = m_end;
        return;
    }
    m_live = false; // a new gradient; the last one is final
    if (const Layer* mask = ToolUtil::maskTarget(doc()); mask ? doc()->refusesEdit(mask) : !ToolUtil::paintableLayer(m_view, doc()))
        return;
    m_dragging = true;
    m_start = m_end = e.pos;
}

void GradientTool::move(const ToolEvent& e)
{
    if (!m_dragging) {
        // Settings changed in the options bar while the gradient is live: redraw it.
        if (m_live && signature() != m_signature)
            settingsChanged();
        if (m_live)
            m_view->viewport()->setCursor(hitHandle(e.pos) ? Qt::SizeAllCursor : Qt::CrossCursor);
        return;
    }
    QPointF p = e.pos;
    if (m_handle == 3) {
        const QPointF dlt = p - m_grab;
        m_start = m_grabStart + dlt;
        m_end = m_grabEnd + dlt;
    } else {
        const QPointF anchor = m_handle == 1 ? m_end : m_start;
        if (e.modifiers & Qt::ShiftModifier) {
            // Snap to 45 degree steps.
            QLineF l(anchor, p);
            l.setAngle(std::round(l.angle() / 45.0) * 45.0);
            p = l.p2();
        }
        if (m_handle == 1)
            m_start = p;
        else
            m_end = p;
    }
    if (m_handle && QLineF(m_start, m_end).length() >= 1)
        draw(false); // live preview while moving a handle
    updateView();
}

void GradientTool::release(const ToolEvent&)
{
    if (!m_dragging)
        return;
    m_dragging = false;
    const int handle = m_handle;
    m_handle = 0;
    updateView();
    if (QLineF(m_start, m_end).length() < 1)
        return;
    if (handle == 0)
        m_live = false;
    draw(true);
}

bool GradientTool::key(QKeyEvent* e)
{
    if (m_live && (e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter || e->key() == Qt::Key_Escape)) {
        m_live = false;
        updateView();
        return true;
    }
    return false;
}

bool GradientTool::draw(bool record)
{
    Document* d = doc();
    if (!m_live) {
        // A new gradient: remember the pixels it goes over, so it can be redrawn.
        Layer* maskLayer = ToolUtil::maskTarget(d);
        Layer* target = maskLayer ? maskLayer : ToolUtil::paintableLayer(m_view, d);
        if (!target)
            return false;
        if (!maskLayer)
            ToolUtil::ensureCoversCanvas(target, d->size());
        m_layerId = target->id();
        m_onMask = maskLayer != nullptr;
        m_base = m_onMask ? ToolUtil::maskToGray(target, d->size()) : target->image;
        m_baseOffset = target->offset;
    } else {
        // Redraw: put the saved pixels back first.
        Layer* target = d->findLayer(m_layerId);
        if (!target || d->refusesEdit(target))
            return false;
        if (m_onMask) {
            ToolUtil::grayToMask(target, m_base, m_base.rect());
        } else {
            target->image = m_base;
            target->offset = m_baseOffset;
        }
    }
    Layer* maskLayer = m_onMask ? d->findLayer(m_layerId) : nullptr;
    std::shared_ptr<Layer> proxy;
    Layer* layer = nullptr;
    if (maskLayer) {
        proxy = std::make_shared<Layer>();
        proxy->image = ToolUtil::maskToGray(maskLayer, d->size());
        layer = proxy.get();
    } else {
        layer = d->findLayer(m_layerId);
        if (!layer)
            return false;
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
    if (record)
        d->commit(m_live ? "Edit Gradient" : "Gradient");
    else
        d->refresh();
    Layer* target = d->findLayer(m_layerId);
    m_resultKey = target ? (m_onMask ? target->mask.image.cacheKey() : target->image.cacheKey()) : 0;
    m_signature = signature();
    m_live = true;
    m_haveLast = true;
    return true;
}

void GradientTool::paintOverlay(QPainter& p)
{
    if (!m_dragging && !(m_live && isLive()))
        return;
    const QPointF a = m_view->imageToView(m_start), b = m_view->imageToView(m_end);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(QColor(0, 0, 0, 180), 3));
    p.drawLine(a, b);
    p.setPen(QPen(Qt::white, 1));
    p.drawLine(a, b);
    if (m_live || m_handle) {
        // Colour stops along the line, then the end handles and the move handle in the middle.
        QGradientStops stops = GradientLibrary::resolve(m_settings->gradientIndex, m_settings->foreground, m_settings->background);
        // Midpoints, smoothness and noise make many in-between stops: show only the ones the person set.
        const GradientDef def = GradientLibrary::definition(m_settings->gradientIndex);
        if (def.noise)
            stops.clear();
        else if (stops.size() > def.colors.size() + def.alphas.size()) {
            stops.clear();
            for (const GradientDef::ColorStop& c : def.colors)
                stops.append({c.pos, c.source == GradientDef::Foreground ? m_settings->foreground
                                     : c.source == GradientDef::Background ? m_settings->background : c.color});
        }
        for (const auto& st : stops) {
            const double t = m_settings->gradientReverse ? 1.0 - st.first : st.first;
            const QPointF c = a + (b - a) * t;
            p.setPen(QPen(Qt::black, 1));
            p.setBrush(st.second);
            p.drawRect(QRectF(c.x() - 4, c.y() - 4, 8, 8));
        }
        p.setPen(QPen(Qt::black, 1));
        p.setBrush(Qt::white);
        p.drawEllipse(a, 5, 5);
        p.drawEllipse(b, 5, 5);
        const QPointF m = (a + b) / 2;
        QPolygonF diamond;
        diamond << m + QPointF(0, -5) << m + QPointF(5, 0) << m + QPointF(0, 5) << m + QPointF(-5, 0);
        p.drawPolygon(diamond);
    } else {
        p.setBrush(Qt::white);
        p.drawEllipse(a, 3, 3);
        p.drawEllipse(b, 3, 3);
    }
}
