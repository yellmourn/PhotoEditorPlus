#include "tools/FillTools.h"

#include "CanvasView.h"
#include "Document.h"
#include "ImageOps.h"
#include "Layer.h"

#include <QPainter>

#include <cmath>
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
    ImageOps::fillLayer(layer, mask, m_settings->foreground, m_settings->fillOpacity / 100.0, d);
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
    QImage grad(d->size(), QImage::Format_ARGB32_Premultiplied);
    grad.fill(Qt::transparent);
    QPainter p(&grad);
    if (m_settings->gradientShape == GradientShape::Radial) {
        QRadialGradient g(m_start, QLineF(m_start, m_end).length());
        g.setColorAt(0, a);
        g.setColorAt(1, b);
        p.fillRect(grad.rect(), g);
    } else {
        QLinearGradient g(m_start, m_end);
        g.setColorAt(0, a);
        g.setColorAt(1, b);
        p.fillRect(grad.rect(), g);
    }
    p.end();
    ImageOps::drawOverLayer(layer, grad, m_settings->gradientOpacity / 100.0, d);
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
