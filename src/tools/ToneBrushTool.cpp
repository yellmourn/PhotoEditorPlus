#include "tools/ToneBrushTool.h"

#include "Adjustments.h"
#include "CanvasView.h"
#include "Compositor.h"
#include "Document.h"
#include "FilterUtil.h"
#include "Layer.h"

#include <QPainter>

#include <algorithm>
#include <cmath>
#include <vector>

namespace {
constexpr const char* kLayerName = "Tone Match";

// Soft version (1/4 size) of the opaque parts of a picture: r, g, b and how much there is.
struct Soft {
    int w = 0, h = 0;
    std::vector<float> c[4];
    void at(double x, double y, float* out) const // picture pixels
    {
        const float gx = std::clamp(float(x) / 4.f - 0.5f, 0.f, float(w - 1)), gy = std::clamp(float(y) / 4.f - 0.5f, 0.f, float(h - 1));
        const int x0 = int(gx), y0 = int(gy), x1 = std::min(x0 + 1, w - 1), y1 = std::min(y0 + 1, h - 1);
        const float fx = gx - x0, fy = gy - y0;
        for (int k = 0; k < 4; ++k) {
            const auto& p = c[k];
            out[k] = (p[size_t(y0) * w + x0] * (1 - fx) + p[size_t(y0) * w + x1] * fx) * (1 - fy)
                     + (p[size_t(y1) * w + x0] * (1 - fx) + p[size_t(y1) * w + x1] * fx) * fy;
        }
    }
};

Soft soften(const QImage& img, double area)
{
    Soft s;
    s.w = std::max(1, (img.width() + 3) / 4);
    s.h = std::max(1, (img.height() + 3) / 4);
    for (auto& p : s.c)
        p.assign(size_t(s.w) * s.h, 0.f);
    for (int gy = 0; gy < s.h; ++gy)
        for (int gx = 0; gx < s.w; ++gx) {
            float sum[4] = {0, 0, 0, 0};
            for (int y = gy * 4; y < std::min(gy * 4 + 4, img.height()); ++y) {
                const QRgb* l = reinterpret_cast<const QRgb*>(img.constScanLine(y));
                for (int x = gx * 4; x < std::min(gx * 4 + 4, img.width()); ++x) {
                    sum[0] += qRed(l[x]);
                    sum[1] += qGreen(l[x]);
                    sum[2] += qBlue(l[x]);
                    sum[3] += qAlpha(l[x]);
                }
            }
            for (int k = 0; k < 4; ++k)
                s.c[k][size_t(gy) * s.w + gx] = sum[k] / (255.f * 16.f);
        }
    for (auto& p : s.c)
        Adjustments::boxBlurPlane(p, s.w, s.h, std::max(1, int(area / 8 + 0.5)));
    return s;
}
} // namespace

QImage ToneBrushTool::matched(const QImage& objectIn, const QPoint& offset, const QImage& below, double area, bool color)
{
    const QImage object = objectIn.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const Soft mine = soften(object, area), theirs = soften(below, area);
    QImage out = object.copy();
    out.bits();
    Filters::util::parallelRows(out.height(), [&](int y) {
        const QRgb* s = reinterpret_cast<const QRgb*>(object.constScanLine(y));
        QRgb* o = reinterpret_cast<QRgb*>(out.bits() + qsizetype(y) * out.bytesPerLine());
        for (int x = 0; x < out.width(); ++x) {
            const int a = qAlpha(s[x]);
            if (!a)
                continue;
            float m[4], t[4];
            mine.at(x + 0.5, y + 0.5, m);
            theirs.at(x + offset.x() + 0.5, y + offset.y() + 0.5, t);
            if (m[3] < 1e-3f || t[3] < 1e-2f)
                continue; // nothing underneath to match
            float k[3];
            const float lm = Filters::util::lumf(m[0], m[1], m[2]) / m[3], lt = Filters::util::lumf(t[0], t[1], t[2]) / t[3];
            // A curve that keeps black and white where they are and takes the local average to the one underneath.
            auto odds = [](float v) {
                v = std::clamp(v, 0.02f, 0.98f);
                return v / (1.f - v);
            };
            for (int c = 0; c < 3; ++c)
                k[c] = std::clamp(color ? odds(t[c] / t[3]) / odds(m[c] / m[3]) : odds(lt) / odds(lm), 1.f / 60.f, 60.f);
            auto apply = [a](int v, float g) {
                const float c = std::min(1.f, float(v) / a);
                return int(c * g / (1.f + (g - 1.f) * c) * a + 0.5f);
            };
            o[x] = qRgba(apply(qRed(s[x]), k[0]), apply(qGreen(s[x]), k[1]), apply(qBlue(s[x]), k[2]), a);
        }
    });
    return out;
}

void ToneBrushTool::press(const ToolEvent& e)
{
    if (e.button != Qt::LeftButton)
        return;
    Document* d = doc();
    m_target = nullptr;
    m_created = false;
    m_pixels = m_settings->tonePixels;
    Layer* object = d->activeLayer();
    Layer* tone = nullptr;
    auto isTone = [](const Layer* l) { return l && l->clipped && !l->isGroup && l->name.startsWith(kLayerName) && !l->image.isNull(); };
    if (isTone(object)) {
        // The tone layer itself is chosen: its object is the layer it is clipped to.
        tone = object;
        int i = object->indexInParent();
        while (i > 0 && object->parent->children[size_t(i)]->clipped)
            --i;
        object = object->parent->children[size_t(i)].get();
        m_pixels = false;
    }
    if (!object || object->isGroup || object->isSpecial() || object->image.isNull() || object == d->root()) {
        status("Choose the pasted layer first: the Tone Brush matches it to what lies underneath.");
        return;
    }
    if (m_pixels) {
        object = ToolUtil::paintableLayer(m_view, d);
        if (!object)
            return;
    }
    const QImage below = Compositor::pictureBelow(*d->root(), *object, d->size());
    const QRect seen = object->bounds() & QRect(QPoint(0, 0), d->size());
    bool any = false;
    for (int y = seen.top(); y <= seen.bottom() && !any; y += 4)
        for (int x = seen.left(); x <= seen.right() && !any; x += 4)
            any = qAlpha(reinterpret_cast<const QRgb*>(below.constScanLine(y))[x]) > 8;
    if (!any) {
        status("There is nothing underneath this layer to match it to.");
        return;
    }
    m_matched = matched(object->image, object->offset, below, m_settings->toneArea, m_settings->toneMatch == 1);
    m_matchedAt = object->offset;
    if (m_pixels) {
        m_target = object;
        m_base = object->image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        m_amount = QImage(m_base.size(), QImage::Format_Grayscale8);
        m_amount.fill(0);
    } else {
        if (!tone) {
            const int i = object->indexInParent();
            const auto& siblings = object->parent->children;
            if (size_t(i) + 1 < siblings.size() && isTone(siblings[size_t(i) + 1].get()))
                tone = siblings[size_t(i) + 1].get();
        }
        if (!tone) {
            QImage blank(object->image.size(), QImage::Format_ARGB32_Premultiplied);
            blank.fill(Qt::transparent);
            auto l = Layer::createPixelLayer(kLayerName, blank, object->offset);
            l->clipped = true;
            tone = l.get();
            object->parent->addChild(l, object->indexInParent() + 1);
            m_created = true;
        } else if (tone->bounds() != object->bounds()) {
            // The object was moved or changed its size: the tone layer covers it again.
            QImage img(object->image.size(), QImage::Format_ARGB32_Premultiplied);
            img.fill(Qt::transparent);
            QPainter p(&img);
            p.drawImage(tone->offset - object->offset, tone->image);
            p.end();
            tone->image = img;
            tone->offset = object->offset;
        }
        tone->image.detach();
        m_target = tone;
        m_amount = tone->image.convertToFormat(QImage::Format_Alpha8);
        m_amount.reinterpretAsFormat(QImage::Format_Grayscale8);
    }
    m_strokeRect = QRect();
    m_erase = bool(e.modifiers & Qt::AltModifier);
    if (m_erase && m_pixels)
        m_erase = false;
    beginStroke(e.pos);
    updateView();
}

void ToneBrushTool::stamp(const QPointF& at)
{
    if (!m_target)
        return;
    const BrushParams& b = m_settings->brushFor(int(ToolId::ToneBrush));
    const QRect r = MaskBrush::dab(m_amount, m_matchedAt, at, diameter(), b.hardness / 100.0, b.opacity / 100.0, m_erase);
    if (r.isEmpty())
        return;
    Document* d = doc();
    const QRect lr = r.translated(-m_matchedAt);
    QImage& img = m_target->image;
    for (int y = lr.top(); y <= lr.bottom(); ++y) {
        const uchar* am = m_amount.constScanLine(y);
        const QRgb* q = reinterpret_cast<const QRgb*>(m_matched.constScanLine(y));
        const QRgb* bs = m_pixels ? reinterpret_cast<const QRgb*>(m_base.constScanLine(y)) : nullptr;
        QRgb* o = reinterpret_cast<QRgb*>(img.scanLine(y));
        for (int x = lr.left(); x <= lr.right(); ++x) {
            const int s = d->selectionAt(std::clamp(x + m_matchedAt.x(), 0, d->width() - 1), std::clamp(y + m_matchedAt.y(), 0, d->height() - 1));
            if (!s)
                continue;
            const int k = am[x] * s / 255;
            if (m_pixels) {
                auto mix = [k](int u, int v) { return u + (v - u) * k / 255; };
                o[x] = qRgba(mix(qRed(bs[x]), qRed(q[x])), mix(qGreen(bs[x]), qGreen(q[x])), mix(qBlue(bs[x]), qBlue(q[x])), qAlpha(bs[x]));
            } else {
                const QRgb u = qUnpremultiply(q[x]);
                o[x] = qPremultiply(qRgba(qRed(u), qGreen(u), qBlue(u), qAlpha(q[x]) ? k : 0));
            }
        }
    }
    m_strokeRect |= r;
    d->refresh(r);
}

void ToneBrushTool::finish()
{
    if (!m_painting)
        return;
    m_painting = false;
    if (m_target)
        doc()->commit("Tone Brush");
    m_target = nullptr;
    m_base = m_matched = m_amount = QImage();
}

void ToneBrushTool::release(const ToolEvent&)
{
    finish();
    updateView();
}

void ToneBrushTool::deactivate()
{
    finish();
    m_hoverValid = false;
}
