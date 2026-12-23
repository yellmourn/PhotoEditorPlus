#include "Liquify.h"

#include "FilterUtil.h"

#include <QByteArray>
#include <QtGlobal>

#include <algorithm>
#include <cmath>

void LiquifyField::init(const QRect& docRect, int s)
{
    step = std::max(1, s);
    origin = docRect.topLeft();
    w = docRect.width() / step + 2;
    h = docRect.height() / step + 2;
    d.assign(size_t(w) * h * 2, 0.f);
    frozen.assign(size_t(w) * h, 0.f);
}

bool LiquifyField::isIdentity() const
{
    return std::all_of(d.begin(), d.end(), [](float v) { return std::abs(v) < 1e-3f; });
}

QPointF LiquifyField::at(double x, double y) const
{
    if (isEmpty())
        return {};
    const double gx = (x - origin.x()) / step, gy = (y - origin.y()) / step;
    if (gx < 0 || gy < 0 || gx > w - 1 || gy > h - 1)
        return {};
    const int x0 = std::min(int(gx), w - 2), y0 = std::min(int(gy), h - 2);
    const float tx = float(gx - x0), ty = float(gy - y0);
    const float* a = d.data() + (size_t(y0) * w + x0) * 2;
    const float* b = a + 2;
    const float* c = a + size_t(w) * 2;
    const float* e = c + 2;
    const float dx = (a[0] * (1 - tx) + b[0] * tx) * (1 - ty) + (c[0] * (1 - tx) + e[0] * tx) * ty;
    const float dy = (a[1] * (1 - tx) + b[1] * tx) * (1 - ty) + (c[1] * (1 - tx) + e[1] * tx) * ty;
    return {dx, dy};
}

QJsonObject LiquifyField::toJson() const
{
    QJsonObject o;
    o["step"] = step;
    o["w"] = w;
    o["h"] = h;
    o["x"] = origin.x();
    o["y"] = origin.y();
    // Stored as 16-bit fixed point (1/16 px), compressed.
    QByteArray raw(int(d.size() * 2), '\0');
    qint16* p = reinterpret_cast<qint16*>(raw.data());
    for (size_t i = 0; i < d.size(); ++i)
        p[i] = qint16(std::clamp(std::lround(d[i] * 16.f), -32767L, 32767L));
    o["data"] = QString::fromLatin1(qCompress(raw, 9).toBase64());
    return o;
}

LiquifyField LiquifyField::fromJson(const QJsonObject& o)
{
    LiquifyField f;
    f.step = std::max(1, o.value("step").toInt(1));
    f.w = o.value("w").toInt();
    f.h = o.value("h").toInt();
    f.origin = QPoint(o.value("x").toInt(), o.value("y").toInt());
    const QByteArray raw = qUncompress(QByteArray::fromBase64(o.value("data").toString().toLatin1()));
    if (f.w <= 0 || f.h <= 0 || raw.size() != f.w * f.h * 4) {
        f.w = f.h = 0;
        return f;
    }
    f.d.resize(size_t(f.w) * f.h * 2);
    const qint16* p = reinterpret_cast<const qint16*>(raw.constData());
    for (size_t i = 0; i < f.d.size(); ++i)
        f.d[i] = p[i] / 16.f;
    f.frozen.assign(size_t(f.w) * f.h, 0.f);
    return f;
}

namespace Liquify {

QRect dab(LiquifyField& f, Tool tool, const Brush& b, const QPointF& at, const QPointF& delta, double penPressure)
{
    if (f.isEmpty())
        return {};
    const double radius = std::max(1.0, b.size / 2);
    const double gr = radius / f.step;
    const double cx = (at.x() - f.origin.x()) / f.step, cy = (at.y() - f.origin.y()) / f.step;
    const int x0 = std::max(0, int(std::floor(cx - gr))), x1 = std::min(f.w - 1, int(std::ceil(cx + gr)));
    const int y0 = std::max(0, int(std::floor(cy - gr))), y1 = std::min(f.h - 1, int(std::ceil(cy + gr)));
    if (x0 > x1 || y0 > y1)
        return {};
    const double strength = b.pressure / 100.0 * penPressure;
    const double soft = b.density / 100.0; // 0 = hard edge, 1 = very soft
    auto falloff = [&](double dist) {
        const double t = dist / gr;
        if (t >= 1)
            return 0.0;
        const double hard = 1 - std::pow(t, 8);
        const double smooth = 0.5 + 0.5 * std::cos(t * Filters::util::kPi);
        return hard * (1 - soft) + smooth * soft;
    };

    if (tool == Tool::Freeze || tool == Tool::Thaw) {
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) {
                const double w = falloff(std::hypot(x - cx, y - cy)) * strength;
                float& fz = f.frozen[size_t(y) * f.w + x];
                fz = tool == Tool::Freeze ? std::max(fz, float(w)) : std::min(fz, float(1 - w));
            }
        return QRect(QPoint(f.origin.x() + x0 * f.step, f.origin.y() + y0 * f.step),
                     QPoint(f.origin.x() + x1 * f.step, f.origin.y() + y1 * f.step));
    }

    // Copy of the old values (with a margin, since warps read from nearby points).
    const int m = int(std::ceil(gr + std::hypot(delta.x(), delta.y()) / f.step)) + 2;
    const int ox0 = std::max(0, x0 - m), oy0 = std::max(0, y0 - m);
    const int ox1 = std::min(f.w - 1, x1 + m), oy1 = std::min(f.h - 1, y1 + m);
    const int ow = ox1 - ox0 + 1;
    std::vector<float> old(size_t(ow) * (oy1 - oy0 + 1) * 2);
    for (int y = oy0; y <= oy1; ++y)
        std::copy(f.d.begin() + (size_t(y) * f.w + ox0) * 2, f.d.begin() + (size_t(y) * f.w + ox1 + 1) * 2,
                  old.begin() + size_t(y - oy0) * ow * 2);
    auto oldAt = [&](double gx, double gy, float& dx, float& dy) {
        gx = std::clamp(gx, double(ox0), double(ox1));
        gy = std::clamp(gy, double(oy0), double(oy1));
        const int ix = std::min(int(gx), std::max(ox0, ox1 - 1)), iy = std::min(int(gy), std::max(oy0, oy1 - 1));
        const float tx = float(std::clamp(gx - ix, 0.0, 1.0)), ty = float(std::clamp(gy - iy, 0.0, 1.0));
        auto v = [&](int x, int y, int c) {
            x = std::min(x, ox1);
            y = std::min(y, oy1);
            return old[(size_t(y - oy0) * ow + (x - ox0)) * 2 + c];
        };
        for (int c = 0; c < 2; ++c) {
            const float r = (v(ix, iy, c) * (1 - tx) + v(ix + 1, iy, c) * tx) * (1 - ty) + (v(ix, iy + 1, c) * (1 - tx) + v(ix + 1, iy + 1, c) * tx) * ty;
            (c ? dy : dx) = r;
        }
    };

    const double rate = b.rate / 100.0;
    for (int y = y0; y <= y1; ++y)
        for (int x = x0; x <= x1; ++x) {
            const size_t i = size_t(y) * f.w + x;
            double w = falloff(std::hypot(x - cx, y - cy)) * strength * (1 - f.frozen[i]);
            if (w <= 0)
                continue;
            float* dp = f.d.data() + i * 2;
            const double px = x - cx, py = y - cy; // grid units from the centre
            double qx = x, qy = y;                 // where (in the old output) this point now takes its pixels from
            switch (tool) {
            case Tool::ForwardWarp:
                qx = x - w * delta.x() / f.step;
                qy = y - w * delta.y() / f.step;
                break;
            case Tool::PushLeft: // dragging up pushes pixels left, down pushes them right
                qx = x - w * delta.y() / f.step * 0.5;
                qy = y + w * delta.x() / f.step * 0.5;
                break;
            case Tool::Bloat:
                qx = x - w * rate * 0.06 * px;
                qy = y - w * rate * 0.06 * py;
                break;
            case Tool::Pucker:
                qx = x + w * rate * 0.06 * px;
                qy = y + w * rate * 0.06 * py;
                break;
            case Tool::TwirlCW:
            case Tool::TwirlCCW: {
                const double a = (tool == Tool::TwirlCW ? -1 : 1) * w * rate * 0.08;
                qx = cx + px * std::cos(a) - py * std::sin(a);
                qy = cy + px * std::sin(a) + py * std::cos(a);
                break;
            }
            case Tool::Reconstruct: {
                const float k = float(1 - w * rate * 0.15);
                dp[0] *= k;
                dp[1] *= k;
                continue;
            }
            case Tool::Smooth: {
                float sx = 0, sy = 0;
                int n = 0;
                for (int j = -2; j <= 2; ++j)
                    for (int ii = -2; ii <= 2; ++ii) {
                        float ax, ay;
                        oldAt(x + ii, y + j, ax, ay);
                        sx += ax;
                        sy += ay;
                        ++n;
                    }
                const float k = float(w * rate * 0.4);
                dp[0] += (sx / n - dp[0]) * k;
                dp[1] += (sy / n - dp[1]) * k;
                continue;
            }
            default:
                continue;
            }
            float ox, oy;
            oldAt(qx, qy, ox, oy);
            dp[0] = float((qx - x) * f.step + ox);
            dp[1] = float((qy - y) * f.step + oy);
        }
    const int pad = 2 * f.step;
    return QRect(QPoint(f.origin.x() + x0 * f.step - pad, f.origin.y() + y0 * f.step - pad),
                 QPoint(f.origin.x() + x1 * f.step + pad, f.origin.y() + y1 * f.step + pad));
}

void render(const QImage& src, const QPoint& offset, const LiquifyField& f, QImage& out, const QRect& rect)
{
    using namespace Filters::util;
    const QRect r = rect.translated(-offset) & src.rect();
    if (r.isEmpty())
        return;
    // Sample from a float copy of the source (premultiplied).
    static thread_local const QImage* cachedFor = nullptr;
    static thread_local qint64 cachedKey = 0;
    static thread_local FImg fsrc;
    if (cachedFor != &src || cachedKey != src.cacheKey()) {
        fsrc = toF(src);
        cachedFor = &src;
        cachedKey = src.cacheKey();
    }
    const FImg& s = fsrc;
    out.detach(); // (its own copy before several threads write into it)
    parallelRows(r.height(), [&](int row) {
        const int y = r.top() + row;
        QRgb* o = reinterpret_cast<QRgb*>(out.scanLine(y));
        for (int x = r.left(); x <= r.right(); ++x) {
            const QPointF dsp = f.at(x + offset.x() + 0.5, y + offset.y() + 0.5);
            float px[4];
            sampleF(s, x + 0.5 + dsp.x(), y + 0.5 + dsp.y(), px, 1);
            const int a = to8(px[3]);
            o[x] = qRgba(std::min(to8(px[0]), a), std::min(to8(px[1]), a), std::min(to8(px[2]), a), a);
        }
    });
}

} // namespace Liquify
