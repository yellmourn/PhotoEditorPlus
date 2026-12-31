// The smaller models behind Harmonize, Neural Filters and Clean Up Layers. They all run on the processor
// too, in seconds.
#include "Tasks.h"

#include "ai/AiCatalog.h"

#include <QBuffer>
#include <QFile>
#include <QJsonArray>
#include <QPainter>
#include <QtEndian>
#include <QTransform>

#include <algorithm>
#include <array>
#include <cmath>

namespace Ai {

namespace {
using namespace detail;

const char* kOddShape = "The model's answer has an unexpected shape.";

QImage onColor(const QImage& img, const QColor& under)
{
    QImage out(img.size(), QImage::Format_RGB888);
    out.fill(under);
    QPainter p(&out);
    p.drawImage(0, 0, img);
    return out;
}

float toLinear(float v) { return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); }
float toGamma(float v) { return v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.f / 2.4f) - 0.055f; }

// CIE Lab with the D65 white point; r, g, b in 0..1.
float labL(float r, float g, float b)
{
    const float y = 0.212671f * toLinear(r) + 0.715160f * toLinear(g) + 0.072169f * toLinear(b);
    return y > 0.008856f ? 116.f * std::cbrt(y) - 16.f : 903.3f * y;
}

std::array<float, 3> fromLab(float L, float a, float b)
{
    const float fy = (L + 16.f) / 116.f, fx = fy + a / 500.f, fz = fy - b / 200.f;
    auto inv = [](float f) { return f > 0.206893f ? f * f * f : (f - 16.f / 116.f) / 7.787f; };
    const float X = 0.950456f * inv(fx), Y = inv(fy), Z = 1.088754f * inv(fz);
    auto out = [](float v) { return std::clamp(toGamma(std::clamp(v, 0.f, 1.f)), 0.f, 1.f); };
    return {out(3.240479f * X - 1.537150f * Y - 0.498535f * Z), out(-0.969256f * X + 1.875991f * Y + 0.041556f * Z),
            out(0.055648f * X - 0.204043f * Y + 1.057311f * Z)};
}

// A plane of floats read in between its values (x, y in plane pixels).
float sample(const float* p, int w, int h, float x, float y)
{
    x = std::clamp(x, 0.f, float(w - 1));
    y = std::clamp(y, 0.f, float(h - 1));
    const int x0 = int(x), y0 = int(y), x1 = std::min(x0 + 1, w - 1), y1 = std::min(y0 + 1, h - 1);
    const float fx = x - x0, fy = y - y0;
    const float a = p[size_t(y0) * w + x0] * (1 - fx) + p[size_t(y0) * w + x1] * fx;
    const float b = p[size_t(y1) * w + x0] * (1 - fx) + p[size_t(y1) * w + x1] * fx;
    return a * (1 - fy) + b * fy;
}

uchar byteOf(float v) { return uchar(std::clamp(int(std::lround(v * 255.f)), 0, 255)); }

QImage rgbFrom(const Tensor& t, float lo, float hi)
{
    const int h = int(t.shape[2]), w = int(t.shape[3]);
    QImage img(w, h, QImage::Format_RGB888);
    for (int y = 0; y < h; ++y) {
        uchar* row = img.scanLine(y);
        for (int x = 0; x < w; ++x)
            for (int c = 0; c < 3; ++c)
                row[x * 3 + c] = byteOf((t.f[(size_t(c) * h + y) * w + x] - lo) / (hi - lo));
    }
    return img;
}

bool isImage(const Tensor& t, int channels) { return t.shape.size() == 4 && t.shape[1] == channels && !t.f.empty(); }

// Five points per face: the eyes (left one in the picture first), nose, corners of the mouth.
using FacePoints = std::array<QPointF, 5>;

bool facePoints(const QJsonObject& params, FacePoints* out)
{
    const QJsonArray a = params.value("points").toArray();
    if (a.size() != 10)
        return false;
    for (int i = 0; i < 5; ++i)
        (*out)[size_t(i)] = QPointF(a[i * 2].toDouble(), a[i * 2 + 1].toDouble());
    return true;
}

// A part of the picture turned, scaled and cut to side x side; toPicture maps its pixels back.
QImage warped(const QImage& rgb, const QTransform& toPicture, int side)
{
    // Scaling down a lot needs a smaller source first, or detail turns to noise.
    const double k = std::hypot(toPicture.m11(), toPicture.m12());
    QImage src = rgb;
    double s = 1;
    if (k > 1.6) {
        s = 1 / k;
        src = rgb.scaled(std::max(1, int(rgb.width() * s)), std::max(1, int(rgb.height() * s)), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    }
    const double sx = double(src.width()) / rgb.width(), sy = double(src.height()) / rgb.height();
    QImage out(side, side, QImage::Format_RGB888);
    for (int y = 0; y < side; ++y) {
        uchar* row = out.scanLine(y);
        for (int x = 0; x < side; ++x) {
            const QPointF p = toPicture.map(QPointF(x + 0.5, y + 0.5));
            const double fx = std::clamp(p.x() * sx - 0.5, 0.0, src.width() - 1.0), fy = std::clamp(p.y() * sy - 0.5, 0.0, src.height() - 1.0);
            const int x0 = int(fx), y0 = int(fy), x1 = std::min(x0 + 1, src.width() - 1), y1 = std::min(y0 + 1, src.height() - 1);
            const double ax = fx - x0, ay = fy - y0;
            const uchar *r0 = src.constScanLine(y0), *r1 = src.constScanLine(y1);
            for (int c = 0; c < 3; ++c)
                row[x * 3 + c] = uchar(std::lround((r0[x0 * 3 + c] * (1 - ax) + r0[x1 * 3 + c] * ax) * (1 - ay)
                                                   + (r1[x0 * 3 + c] * (1 - ax) + r1[x1 * 3 + c] * ax) * ay));
        }
    }
    return out;
}

// Puts a side x side face back: a patch with soft edges, sized to the area it covers in the picture.
void placeBack(const QImage& face, const QImage& mask, const QTransform& toPicture, const QRect& picture, Result* r)
{
    const int side = face.width();
    r->rect = toPicture.mapRect(QRectF(0, 0, side, side)).toAlignedRect() & picture;
    if (r->rect.isEmpty()) {
        r->error = "The face is outside the picture.";
        return;
    }
    const QTransform back = toPicture.inverted();
    QImage patch(r->rect.size(), QImage::Format_RGBA8888);
    patch.fill(Qt::transparent);
    for (int y = 0; y < patch.height(); ++y) {
        uchar* row = patch.scanLine(y);
        for (int x = 0; x < patch.width(); ++x) {
            const QPointF p = back.map(QPointF(x + r->rect.x() + 0.5, y + r->rect.y() + 0.5)) - QPointF(0.5, 0.5);
            if (p.x() < 0 || p.y() < 0 || p.x() > side - 1 || p.y() > side - 1)
                continue;
            const int x0 = int(p.x()), y0 = int(p.y()), x1 = std::min(x0 + 1, side - 1), y1 = std::min(y0 + 1, side - 1);
            const double ax = p.x() - x0, ay = p.y() - y0;
            auto mix = [&](const QImage& im, int step, int c) {
                const uchar *r0 = im.constScanLine(y0), *r1 = im.constScanLine(y1);
                return uchar(std::lround((r0[x0 * step + c] * (1 - ax) + r0[x1 * step + c] * ax) * (1 - ay)
                                         + (r1[x0 * step + c] * (1 - ax) + r1[x1 * step + c] * ax) * ay));
            };
            for (int c = 0; c < 3; ++c)
                row[x * 4 + c] = mix(face, 3, c);
            row[x * 4 + 3] = mix(mask, 1, 0);
        }
    }
    r->image = patch;
}

// White in the middle, fading to nothing at the border.
QImage softSquare(int side, int border)
{
    QImage m(side, side, QImage::Format_Grayscale8);
    for (int y = 0; y < side; ++y) {
        uchar* row = m.scanLine(y);
        for (int x = 0; x < side; ++x) {
            const float d = std::clamp(float(std::min({x, y, side - 1 - x, side - 1 - y})) / border, 0.f, 1.f);
            row[x] = byteOf(d * d * (3 - 2 * d));
        }
    }
    return m;
}

} // namespace

// Harmonize: the model looks at the whole scene and answers with one small colour formula per place; those
// are applied to the pasted thing at full size, so no detail is lost.
Result Worker::harmonize(Job& job)
{
    Result r;
    const AiCatalog::Model* m = AiCatalog::findModel(job.modelId);
    if (!m) {
        r.error = "The selected model isn't in the catalog.";
        return r;
    }
    const QImage mask = job.mask.convertToFormat(QImage::Format_Grayscale8);
    const QRect thing = maskBounds(mask);
    if (thing.isEmpty()) {
        r.error = "There's nothing to blend in.";
        return r;
    }
    Session* s = session(m->id, AiCatalog::modelFile(*m, "model"), &r.error);
    if (!s)
        return r;
    r.error.clear();
    const int side = m->spec.value("size").toInt(256);
    const QRect area = contextRect(thing, job.image.rect(), 1.0, 64);
    const QImage scene = onColor(job.image.copy(area), Qt::white).scaled(side, side, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    const QImage small = mask.copy(area).scaled(side, side, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    Tensor tm = Tensor::floats({1, 1, side, side});
    for (int y = 0; y < side; ++y)
        for (int x = 0; x < side; ++x)
            tm.f[size_t(y) * side + x] = small.constScanLine(y)[x] / 255.f;
    std::vector<Tensor> out;
    if (!s->run({{"image", toTensor(scene, {})}, {"mask", tm}}, out, &r.error))
        return r;
    if (out.empty() || !isImage(out[0], 12)) {
        r.error = kOddShape;
        return r;
    }
    const int pw = int(out[0].shape[3]), ph = int(out[0].shape[2]);
    const float* plane = out[0].f.data();
    const size_t step = size_t(pw) * ph;
    // The thing's own colours when given (its soft edges have none of the background in them).
    const QImage own = (job.extras.value(0).size() == job.image.size() ? job.extras[0] : job.image).convertToFormat(QImage::Format_RGBA8888);
    r.rect = thing;
    r.image = QImage(thing.size(), QImage::Format_RGBA8888);
    for (int y = 0; y < thing.height(); ++y) {
        const uchar* src = own.constScanLine(y + thing.y()) + thing.x() * 4;
        uchar* d = r.image.scanLine(y);
        const float fy = (y + thing.y() - area.y() + 0.5f) * ph / area.height() - 0.5f;
        for (int x = 0; x < thing.width(); ++x) {
            const float fx = (x + thing.x() - area.x() + 0.5f) * pw / area.width() - 0.5f;
            float k[12];
            for (int c = 0; c < 12; ++c)
                k[c] = sample(plane + size_t(c) * step, pw, ph, fx, fy);
            const float in[3] = {src[x * 4] / 255.f, src[x * 4 + 1] / 255.f, src[x * 4 + 2] / 255.f};
            for (int c = 0; c < 3; ++c)
                d[x * 4 + c] = byteOf(k[c * 3] * in[0] + k[c * 3 + 1] * in[1] + k[c * 3 + 2] * in[2] + k[9 + c]);
            d[x * 4 + 3] = src[x * 4 + 3];
        }
    }
    return r;
}

// Colorize: the model gives colour for the picture's lightness; the lightness itself stays untouched.
Result Worker::colorize(Job& job)
{
    Result r;
    const AiCatalog::Model* m = AiCatalog::findModel(job.modelId);
    Session* s = m ? session(m->id, AiCatalog::modelFile(*m, "model"), &r.error) : nullptr;
    if (!s) {
        if (r.error.isEmpty())
            r.error = "The selected model isn't in the catalog.";
        return r;
    }
    r.error.clear();
    const int side = m->spec.value("size").toInt(512);
    const QImage src = job.image.convertToFormat(QImage::Format_RGBA8888);
    QImage grey = onColor(src, Qt::white).scaled(side, side, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    for (int y = 0; y < side; ++y) {
        uchar* p = grey.scanLine(y);
        for (int x = 0; x < side; ++x, p += 3)
            p[0] = p[1] = p[2] = byteOf(fromLab(labL(p[0] / 255.f, p[1] / 255.f, p[2] / 255.f), 0, 0)[1]);
    }
    if (job.progress)
        job.progress(0.1);
    std::vector<Tensor> out;
    if (!s->run({{s->inputs().front().name, toTensor(grey, {})}}, out, &r.error))
        return r;
    if (out.empty() || !isImage(out[0], 2)) {
        r.error = kOddShape;
        return r;
    }
    // The models paint more colour than photos have; strong colour is held back, most of all in the dark.
    const float scale = jnum(m->spec, "colorScale", 1.f), most = jnum(m->spec, "maxChroma", 50.f);
    Tensor& ab = out[0];
    const int w = int(ab.shape[3]), h = int(ab.shape[2]);
    const size_t n = size_t(w) * h;
    r.image = QImage(src.size(), QImage::Format_RGBA8888);
    for (int y = 0; y < src.height(); ++y) {
        const uchar* p = src.constScanLine(y);
        uchar* d = r.image.scanLine(y);
        const float fy = (y + 0.5f) * h / src.height() - 0.5f;
        for (int x = 0; x < src.width(); ++x, p += 4, d += 4) {
            const float fx = (x + 0.5f) * w / src.width() - 0.5f;
            const float L = labL(p[0] / 255.f, p[1] / 255.f, p[2] / 255.f);
            float a = sample(ab.f.data(), w, h, fx, fy) * scale, b = sample(ab.f.data() + n, w, h, fx, fy) * scale;
            const float chroma = std::hypot(a, b), cap = most * std::clamp(L / 35.f, 0.1f, 1.f);
            if (chroma > 1e-3f) {
                const float k = cap * std::tanh(chroma / cap) / chroma;
                a *= k;
                b *= k;
            }
            const std::array<float, 3> c = fromLab(L, a, b);
            for (int i = 0; i < 3; ++i)
                d[i] = byteOf(c[size_t(i)]);
            d[3] = p[3];
        }
    }
    return r;
}

// The outlines of one face (MediaPipe's face mesh): 478 points as x, y numbers in the picture; empty when it isn't
// sure. `across` = from the left eye to the right one.
QJsonArray faceMesh(Session* s, const QImage& rgb, const QRectF& box, const QPointF& across, QString* why)
{
    constexpr int side = 256;
    const double size = std::max(box.width(), box.height()) * 1.5, angle = std::atan2(across.y(), across.x());
    // From the square crop to the picture.
    QTransform t;
    t.translate(box.center().x(), box.center().y());
    t.rotateRadians(angle);
    t.scale(size / side, size / side);
    t.translate(-side / 2.0, -side / 2.0);
    QImage crop(side, side, QImage::Format_RGB888);
    crop.fill(Qt::black);
    {
        QPainter p(&crop);
        // Large faces are made smaller first, so that nothing is skipped.
        const double k = std::min(1.0, side * 1.5 / size);
        const QRect part = t.mapRect(QRectF(0, 0, side, side)).toAlignedRect().adjusted(-2, -2, 2, 2) & rgb.rect();
        if (part.isEmpty())
            return {};
        const QImage small = rgb.copy(part).scaled(std::max(1, int(part.width() * k)), std::max(1, int(part.height() * k)), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.setTransform(t.inverted());
        p.drawImage(QRectF(part), small);
    }
    std::vector<Tensor> out;
    if (!s->run({{s->inputs().front().name, toTensor(crop, {{"layout", "nhwc"}})}}, out, why))
        return {};
    const Tensor *points = nullptr, *sure = nullptr;
    for (size_t i = 0; i < out.size(); ++i) {
        if (out[i].f.size() == 478 * 3)
            points = &out[i];
        else if (s->outputs()[i].name == "Identity_1" && !out[i].f.empty())
            sure = &out[i];
    }
    if (!points || (sure && sure->f[0] < 0)) // (a logit: 0 = as likely as not)
        return {};
    QJsonArray list;
    for (size_t i = 0; i < 478; ++i) {
        const QPointF q = t.map(QPointF(points->f[i * 3], points->f[i * 3 + 1]));
        list.append(std::round(q.x() * 100) / 100);
        list.append(std::round(q.y() * 100) / 100);
    }
    return list;
}

namespace {

// The parts of a picture to look at one by one, so that small things are large enough for a model that sees `side` pixels: smaller and
// smaller overlapping squares, until one is at most `finest` times as large as the model's picture.
std::vector<QRect> closerLooks(QSize s, int side, double finest)
{
    std::vector<QRect> out;
    for (int size = std::max(s.width(), s.height()), first = 1; first || size > side * finest; first = 0) {
        size = std::max(1, int(size * 0.58));
        auto starts = [size](int all) {
            std::vector<int> at;
            const int n = all <= size ? 1 : int(std::ceil((all - size * 0.2) / (size * 0.8)));
            for (int i = 0; i < n; ++i)
                at.push_back(n == 1 ? 0 : int(std::lround(double(i) * (all - size) / (n - 1))));
            return at;
        };
        for (const int y : starts(s.height()))
            for (const int x : starts(s.width()))
                out.push_back(QRect(x, y, size, size) & QRect(QPoint(), s));
    }
    return out;
}

// Cut off at the edge of a part that isn't the edge of the picture: another part shows all of it.
bool cutOff(const QRectF& box, const QRect& part, QSize all)
{
    const double e = std::max(part.width(), part.height()) * 0.01;
    return (part.left() > 0 && box.left() < part.left() + e) || (part.top() > 0 && box.top() < part.top() + e)
           || (part.right() + 1 < all.width() && box.right() > part.right() + 1 - e) || (part.bottom() + 1 < all.height() && box.bottom() > part.bottom() + 1 - e);
}

// The same thing, seen twice.
bool sameThing(const QRectF& a, const QRectF& b)
{
    const QRectF i = a & b;
    return i.width() * i.height() > 0.4 * std::min(a.width() * a.height(), b.width() * b.height());
}

} // namespace

// License plates: info "plates" = [{"score", "box":[x,y,w,h]}], the surest first.
Result Worker::plates(Job& job)
{
    Result r;
    const AiCatalog::Model* m = AiCatalog::findModel(job.modelId);
    Session* s = m ? session(m->id, AiCatalog::modelFile(*m, "model"), &r.error) : nullptr;
    if (!s) {
        if (r.error.isEmpty())
            r.error = "The selected model isn't in the catalog.";
        return r;
    }
    r.error.clear();
    const int side = m->spec.value("size").toInt(608);
    const double minScore = job.params.value("minScore").toDouble(m->spec.value("minScore").toDouble(0.3));
    const QImage rgb = onColor(job.image, Qt::white);
    std::vector<QRect> parts = closerLooks(rgb.size(), side, 3.5);
    parts.insert(parts.begin(), rgb.rect());
    std::vector<std::pair<float, QRectF>> found, keep;
    for (size_t n = 0; n < parts.size(); ++n) {
        if (job.cancelled && *job.cancelled) {
            r.error = "Cancelled.";
            return r;
        }
        const QRect& part = parts[n];
        const double k = double(side) / std::max(part.width(), part.height());
        const QSize size(std::max(1, int(std::lround(part.width() * k))), std::max(1, int(std::lround(part.height() * k))));
        const QPoint at((side - size.width()) / 2, (side - size.height()) / 2);
        QImage page(side, side, QImage::Format_RGB888);
        page.fill(QColor(114, 114, 114));
        {
            QPainter p(&page);
            p.drawImage(at, rgb.copy(part).scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
        }
        std::vector<Tensor> out;
        if (!s->run({{s->inputs().front().name, toTensor(page, {})}}, out, &r.error))
            return r;
        if (out.empty() || out[0].f.size() % 7) {
            r.error = kOddShape;
            return r;
        }
        for (size_t i = 0; i + 7 <= out[0].f.size(); i += 7) { // picture number, left, top, right, bottom, kind, score
            const float* v = out[0].f.data() + i;
            const QRectF box = QRectF(QPointF((v[1] - at.x()) / k + part.x(), (v[2] - at.y()) / k + part.y()),
                                      QPointF((v[3] - at.x()) / k + part.x(), (v[4] - at.y()) / k + part.y())) & QRectF(rgb.rect());
            // Smaller than this nobody can read it.
            if (v[6] >= minScore && box.width() >= 8 && box.height() >= 4 && !cutOff(box, part, rgb.size()))
                found.push_back({v[6], box});
        }
        if (job.progress)
            job.progress(double(n + 1) / double(parts.size()));
    }
    std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    for (const auto& f : found)
        if (std::none_of(keep.begin(), keep.end(), [&](const auto& o) { return sameThing(f.second, o.second); }))
            keep.push_back(f);
    QJsonArray list;
    for (const auto& [score, b] : keep)
        list.append(QJsonObject{{"score", score}, {"box", QJsonArray{b.x(), b.y(), b.width(), b.height()}}});
    r.info["plates"] = list;
    r.image = QImage(1, 1, QImage::Format_Grayscale8); // an answer always carries a picture
    r.image.fill(0);
    return r;
}

// Where the faces are: info "faces" = [{"score", "box":[x,y,w,h], "points":[10 numbers]}], biggest first.
// params "mesh": true adds "mesh" to each face, see faceMesh(). "thorough": true also looks for small ones, part by part.
Result Worker::faces(Job& job)
{
    Result r;
    const AiCatalog::Model* m = AiCatalog::findModel(job.modelId);
    Session* s = m ? session(m->id, AiCatalog::modelFile(*m, "model"), &r.error) : nullptr;
    if (!s) {
        if (r.error.isEmpty())
            r.error = "The selected model isn't in the catalog.";
        return r;
    }
    r.error.clear();
    const int side = m->spec.value("size").toInt(640);
    struct Face {
        float score;
        QRectF box;
        FacePoints pts;
    };
    std::vector<Face> found;
    const QImage rgb = onColor(job.image, Qt::white);
    // Faces that fill the picture are found better small, so it is looked at in two sizes.
    std::vector<std::pair<QRect, double>> looks{{rgb.rect(), 1.0}, {rgb.rect(), 0.4}};
    const bool thorough = job.params.value("thorough").toBool();
    if (thorough)
        for (const QRect& part : closerLooks(rgb.size(), side, 1.8))
            looks.push_back({part, 1.0});
    const float minScore = float(job.params.value("minScore").toDouble(0.7));
    for (size_t n = 0; n < looks.size(); ++n) {
        if (job.cancelled && *job.cancelled) {
            r.error = "Cancelled.";
            return r;
        }
        const auto& [part, fill] = looks[n];
        const double k = side * fill / std::max(part.width(), part.height());
        QImage page(side, side, QImage::Format_RGB888);
        page.fill(Qt::black);
        {
            QPainter p(&page);
            p.drawImage(0, 0, (part == rgb.rect() ? rgb : rgb.copy(part)).scaled(std::max(1, int(std::lround(part.width() * k))), std::max(1, int(std::lround(part.height() * k))),
                                         Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
        }
        std::vector<Tensor> out;
        if (!s->run({{s->inputs().front().name, toTensor(page, {{"scale", 1.0}, {"bgr", true}})}}, out, &r.error))
            return r;
        auto get = [&](const std::string& name) -> const Tensor* {
            for (size_t i = 0; i < out.size(); ++i)
                if (s->outputs()[i].name == name)
                    return &out[i];
            return nullptr;
        };
        for (const int stride : {8, 16, 32}) {
            const std::string n = std::to_string(stride);
            const Tensor *cls = get("cls_" + n), *obj = get("obj_" + n), *box = get("bbox_" + n), *kps = get("kps_" + n);
            const int cols = side / stride;
            const size_t cells = size_t(cols) * cols;
            if (!cls || !obj || !box || !kps || cls->f.size() < cells || obj->f.size() < cells || box->f.size() < cells * 4 || kps->f.size() < cells * 10) {
                r.error = kOddShape;
                return r;
            }
            for (size_t i = 0; i < cells; ++i) {
                const float score = std::sqrt(std::clamp(cls->f[i], 0.f, 1.f) * std::clamp(obj->f[i], 0.f, 1.f));
                if (score < minScore)
                    continue;
                const double cx = double(i % size_t(cols)), cy = double(i / size_t(cols)), u = stride / k;
                Face f;
                f.score = score;
                const double bw = std::exp(box->f[i * 4 + 2]) * u, bh = std::exp(box->f[i * 4 + 3]) * u;
                f.box = QRectF(part.x() + (cx + box->f[i * 4]) * u - bw / 2, part.y() + (cy + box->f[i * 4 + 1]) * u - bh / 2, bw, bh);
                for (size_t j = 0; j < 5; ++j)
                    f.pts[j] = QPointF(part.x() + (cx + kps->f[i * 10 + j * 2]) * u, part.y() + (cy + kps->f[i * 10 + j * 2 + 1]) * u);
                if (f.box.width() >= 12 && !cutOff(f.box, part, rgb.size()))
                    found.push_back(f);
            }
        }
        if (thorough && job.progress)
            job.progress(double(n + 1) / double(looks.size()));
    }
    std::sort(found.begin(), found.end(), [](const Face& a, const Face& b) { return a.score > b.score; });
    std::vector<Face> keep;
    for (const Face& f : found) {
        if (std::none_of(keep.begin(), keep.end(), [&](const Face& o) { return sameThing(f.box, o.box); }))
            keep.push_back(f);
    }
    std::sort(keep.begin(), keep.end(), [](const Face& a, const Face& b) { return a.box.width() * a.box.height() > b.box.width() * b.box.height(); });
    Session* mesh = nullptr;
    if (const QString file = AiCatalog::modelFile(*m, "mesh"); job.params.value("mesh").toBool() && QFile::exists(file))
        mesh = session(m->id + "-mesh", file, &r.error);
    r.error.clear();
    QJsonArray list;
    for (const Face& f : keep) {
        QJsonArray pts;
        for (const QPointF& p : f.pts) {
            pts.append(p.x());
            pts.append(p.y());
        }
        QJsonObject o{{"score", f.score}, {"box", QJsonArray{f.box.x(), f.box.y(), f.box.width(), f.box.height()}}, {"points", pts}};
        if (mesh && list.size() < 24) {
            QString why; // (without it the five points still do)
            if (const QJsonArray a = faceMesh(mesh, rgb, f.box, f.pts[1] - f.pts[0], &why); !a.isEmpty())
                o["mesh"] = a;
        }
        list.append(o);
    }
    r.info["faces"] = list;
    r.image = QImage(1, 1, QImage::Format_Grayscale8); // an answer always carries a picture
    r.image.fill(0);
    return r;
}

namespace {

using Points21 = std::array<std::array<float, 3>, 21>; // the face model's 21 points in space

struct FaceState {
    float pitch = 0, yaw = 0, roll = 0; // degrees
    float t[3] = {0, 0, 0}, scale = 1;
    Points21 rest{}, exp{};
};

// Angles come as 66 votes, 3 degrees apart.
float degreesOf(const Tensor& t)
{
    double sum = 0, at = 0;
    const float top = *std::max_element(t.f.begin(), t.f.end());
    for (size_t i = 0; i < t.f.size(); ++i) {
        const double e = std::exp(double(t.f[i] - top));
        sum += e;
        at += e * double(i);
    }
    return float(at / sum * 3.0 - 97.5);
}

Tensor posed(const FaceState& f)
{
    const double d = 3.14159265358979323846 / 180;
    const double cx = std::cos(f.pitch * d), sx = std::sin(f.pitch * d), cy = std::cos(f.yaw * d), sy = std::sin(f.yaw * d),
                 cz = std::cos(f.roll * d), sz = std::sin(f.roll * d);
    // Rz * Ry * Rx, used the other way round (points are rows).
    const double R[3][3] = {{cz * cy, cz * sy * sx - sz * cx, cz * sy * cx + sz * sx},
                            {sz * cy, sz * sy * sx + cz * cx, sz * sy * cx - cz * sx},
                            {-sy, cy * sx, cy * cx}};
    Tensor out = Tensor::floats({1, 21, 3});
    for (size_t i = 0; i < 21; ++i)
        for (size_t c = 0; c < 3; ++c) {
            double v = 0;
            for (size_t k = 0; k < 3; ++k)
                v += f.rest[i][k] * R[c][k];
            out.f[i * 3 + c] = float(f.scale * (v + f.exp[i][c]) + (c < 2 ? f.t[c] : 0.f));
        }
    return out;
}

} // namespace

// Face changes (LivePortrait). params: "points" (10 numbers from "faces") and, each -100..100:
// smile, surprise, anger, eyes, gazeX, gazeY, mouth, brows, turn, nod, lean.
Result Worker::face(Job& job)
{
    Result r;
    const AiCatalog::Model* m = AiCatalog::findModel(job.modelId);
    FacePoints pts;
    if (!m || !facePoints(job.params, &pts)) {
        r.error = m ? "No face was found in this picture." : "The selected model isn't in the catalog.";
        return r;
    }
    // The square the model works on: upright, with the whole head in it.
    const QPointF eyes = (pts[0] + pts[1]) / 2, mouth = (pts[3] + pts[4]) / 2;
    QPointF down = mouth - eyes;
    // Seen from the side the eyes are close together: the eye-mouth line alone gives the size.
    const double d = std::max(4.0, std::hypot(down.x(), down.y()));
    down /= d;
    const QPointF right(down.y(), -down.x());
    const double side = 5.06 * d;
    const QPointF centre = eyes + down * (0.75 * d - 0.125 * side);
    const double k = side / 512;
    const QPointF corner = centre - (right + down) * (side / 2);
    const QTransform toPicture(right.x() * k, right.y() * k, down.x() * k, down.y() * k, corner.x(), corner.y());

    const QImage rgb = onColor(job.image, Qt::white);
    const QImage crop = warped(rgb, toPicture, 512);
    auto run = [&](const char* part, const std::map<std::string, Tensor>& in, std::vector<Tensor>* out) {
        Session* s = session(m->id, AiCatalog::modelFile(*m, part), &r.error);
        if (!s)
            return false;
        r.error.clear();
        std::map<std::string, Tensor> named = in;
        if (named.size() == 1) {
            Tensor t = std::move(named.begin()->second);
            named.clear();
            named[s->inputs().front().name] = std::move(t);
        }
        return s->run(named, *out, &r.error);
    };

    // What the face looks like now; kept while the same face is being changed.
    const QByteArray key = "face" + QByteArray::number(qHashBits(crop.constBits(), size_t(crop.sizeInBytes())));
    if (m_seenKey != key || m_seen.size() != 9) {
        m_seenKey.clear();
        const Tensor in = toTensor(crop.scaled(256, 256, Qt::IgnoreAspectRatio, Qt::SmoothTransformation), {});
        std::vector<Tensor> feature, motion;
        if (!run("appearance", {{"img", in}}, &feature) || !run("motion", {{"img", in}}, &motion))
            return r;
        if (feature.size() != 1 || motion.size() != 7 || motion[4].f.size() != 63 || motion[6].f.size() != 63 || motion[3].f.size() != 3) {
            r.error = kOddShape;
            return r;
        }
        m_seen = {feature[0]};
        m_seen.insert(m_seen.end(), motion.begin(), motion.end());
        m_seen.push_back(Tensor()); // the unchanged face as the model draws it (made below)
        m_seenKey = key;
    }
    FaceState now;
    now.pitch = degreesOf(m_seen[1]);
    now.yaw = degreesOf(m_seen[2]);
    now.roll = degreesOf(m_seen[3]);
    std::copy_n(m_seen[4].f.begin(), 3, now.t);
    now.scale = m_seen[6].f[0];
    for (size_t i = 0; i < 63; ++i) {
        now.exp[i / 3][i % 3] = m_seen[5].f[i];
        now.rest[i / 3][i % 3] = m_seen[7].f[i];
    }

    // The sliders move a few of the 21 points (the same ones LivePortrait's own editor moves).
    FaceState then = now;
    auto v = [&](const char* name) { return std::clamp(jnum(job.params, name, 0.f), -100.f, 100.f) / 100.f; };
    auto e = [&then](int point, int axis) -> float& { return then.exp[size_t(point)][size_t(axis)]; };
    const float surprise = std::max(0.f, v("surprise")), anger = std::max(0.f, v("anger"));
    const float smile = v("smile") * 1.2f;
    e(20, 1) -= smile * 0.01f;
    e(14, 1) -= smile * 0.02f;
    e(17, 1) += smile * 0.0065f;
    e(17, 2) += smile * 0.003f;
    for (const int p : {13, 16})
        e(p, 1) -= smile * 0.00275f;
    for (const int p : {3, 7})
        e(p, 1) -= smile * 0.0035f;
    const float open = v("eyes") + surprise * 0.6f - anger * 0.25f; // -1 shut .. 1 wide
    const float blink = open < 0 ? open * 22.f : open * 10.f;
    const float gazeX = v("gazeX") * 22.f, gazeY = v("gazeY") * 18.f;
    e(11, 0) += gazeX * (gazeX > 0 ? 0.0007f : 0.001f);
    e(15, 0) += gazeX * (gazeX > 0 ? 0.001f : 0.0007f);
    const float lid = blink - gazeY / 2;
    for (const int p : {11, 15})
        e(p, 1) -= lid * 0.001f + gazeY * 0.001f;
    for (const int p : {13, 16})
        e(p, 1) += lid * 0.0003f;
    const float brows = std::clamp(v("brows") + surprise - anger, -1.f, 1.f) * 25.f;
    if (brows > 0) {
        e(1, 1) += brows * 0.001f;
        e(2, 1) -= brows * 0.001f;
    } else {
        e(1, 0) -= brows * 0.001f;
        e(2, 0) += brows * 0.001f;
        e(1, 1) += brows * 0.0003f;
        e(2, 1) -= brows * 0.0003f;
    }
    const float lips = std::clamp(v("mouth") + surprise * 0.45f, -1.f, 1.f) * 100.f;
    e(19, 1) += lips * 0.001f;
    e(19, 2) += lips * 0.0001f;
    e(17, 1) -= lips * 0.0001f;
    const float press = -anger * 14.f;
    e(14, 1) += press * 0.001f;
    for (const int p : {3, 7})
        e(p, 1) -= press * 0.0005f;
    e(17, 2) -= press * 0.0005f;
    then.yaw += v("turn") * 25.f;
    then.pitch -= v("nod") * 18.f;
    then.roll += v("lean") * 20.f;

    const Tensor from = posed(now);
    auto draw = [&](const FaceState& f, QImage* img) {
        Tensor to = posed(f);
        Tensor both = Tensor::floats({1, 126});
        std::copy(from.f.begin(), from.f.end(), both.f.begin());
        std::copy(to.f.begin(), to.f.end(), both.f.begin() + 63);
        std::vector<Tensor> out;
        if (!run("stitching", {{"input", both}}, &out))
            return false;
        if (out.empty() || out[0].f.size() != 65) {
            r.error = kOddShape;
            return false;
        }
        for (size_t i = 0; i < 63; ++i) // keeps the shoulders where they are
            to.f[i] += out[0].f[i] + (i % 3 < 2 ? out[0].f[63 + i % 3] : 0.f);
        if (!run("generator", {{"feature_3d", m_seen[0]}, {"kp_source", from}, {"kp_driving", to}}, &out))
            return false;
        if (out.empty() || !isImage(out[0], 3)) {
            r.error = kOddShape;
            return false;
        }
        *img = rgbFrom(out[0], 0.f, 1.f);
        return true;
    };
    if (job.progress)
        job.progress(0.3);
    QImage same;
    if (m_seen[8].f.empty()) {
        if (!draw(now, &same))
            return r;
        m_seen[8] = toTensor(same, {});
    } else {
        same = rgbFrom(m_seen[8], 0.f, 1.f);
    }
    if (job.progress)
        job.progress(0.6);
    QImage changed;
    if (!draw(then, &changed))
        return r;
    // Only what really moved is replaced, so hair, clothes and background keep the photo's own sharpness.
    QImage moved(512, 512, QImage::Format_Grayscale8);
    for (int y = 0; y < 512; ++y) {
        const uchar *a = same.constScanLine(y), *b = changed.constScanLine(y);
        uchar* o = moved.scanLine(y);
        for (int x = 0; x < 512; ++x) {
            const int diff = std::max({std::abs(a[x * 3] - b[x * 3]), std::abs(a[x * 3 + 1] - b[x * 3 + 1]), std::abs(a[x * 3 + 2] - b[x * 3 + 2])});
            o[x] = diff > 10 ? 255 : 0;
        }
    }
    moved = blurMask(growMask(moved, 7), 5);
    const QImage edge = softSquare(512, 40);
    for (int y = 0; y < 512; ++y) {
        uchar* o = moved.scanLine(y);
        const uchar* s = edge.constScanLine(y);
        for (int x = 0; x < 512; ++x)
            o[x] = uchar(o[x] * s[x] / 255);
    }
    placeBack(changed, moved, toPicture, job.image.rect(), &r);
    return r;
}

// Makes a blurred or damaged face clear (GFPGAN). params "points" as above.
Result Worker::restoreFace(Job& job)
{
    Result r;
    const AiCatalog::Model* m = AiCatalog::findModel(job.modelId);
    FacePoints pts;
    if (!m || !facePoints(job.params, &pts)) {
        r.error = m ? "No face was found in this picture." : "The selected model isn't in the catalog.";
        return r;
    }
    // Eyes, nose and mouth go to fixed places: the best turn + scale + shift for the five points.
    static const FacePoints want = {QPointF(192.98138, 239.94708), QPointF(318.90277, 240.1936), QPointF(256.63416, 314.01935),
                                    QPointF(201.26117, 371.41043), QPointF(313.08905, 371.15118)};
    QPointF mp, mw;
    for (size_t i = 0; i < 5; ++i) {
        mp += pts[i] / 5;
        mw += want[i] / 5;
    }
    double a = 0, b = 0, n = 0;
    for (size_t i = 0; i < 5; ++i) {
        const QPointF p = want[i] - mw, q = pts[i] - mp;
        a += p.x() * q.x() + p.y() * q.y();
        b += p.x() * q.y() - p.y() * q.x();
        n += p.x() * p.x() + p.y() * p.y();
    }
    a /= n;
    b /= n;
    if (std::hypot(a, b) < 1e-3) {
        r.error = "This face is too small.";
        return r;
    }
    const QTransform toPicture(a, b, -b, a, mp.x() - a * mw.x() + b * mw.y(), mp.y() - b * mw.x() - a * mw.y());
    Session* s = session(m->id, AiCatalog::modelFile(*m, "model"), &r.error);
    if (!s)
        return r;
    r.error.clear();
    const QImage crop = warped(onColor(job.image, Qt::white), toPicture, 512);
    std::vector<Tensor> out;
    if (job.progress)
        job.progress(0.2);
    if (!s->run({{s->inputs().front().name, toTensor(crop, {{"mean", QJsonArray{0.5, 0.5, 0.5}}, {"std", QJsonArray{0.5, 0.5, 0.5}}})}}, out, &r.error))
        return r;
    if (out.empty() || !isImage(out[0], 3)) {
        r.error = kOddShape;
        return r;
    }
    // An oval around the face: the model invents hair and background, the photo's own are better.
    QImage oval(512, 512, QImage::Format_Grayscale8);
    oval.fill(0);
    {
        QPainter p(&oval);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(Qt::white);
        p.drawEllipse(QPointF(256, 285), 172, 205);
    }
    placeBack(rgbFrom(out[0], -1.f, 1.f), blurMask(oval, 14), toPicture, job.image.rect(), &r);
    return r;
}

// The look of the extra picture on the picture. params: "strokes" = working size in pixels (bigger = finer strokes).
Result Worker::style(Job& job)
{
    Result r;
    const AiCatalog::Model* m = AiCatalog::findModel(job.modelId);
    const QImage extra = job.extras.value(0);
    if (!m || extra.isNull()) {
        r.error = m ? "Pick a style picture first." : "The selected model isn't in the catalog.";
        return r;
    }
    Session* s = session(m->id, AiCatalog::modelFile(*m, "model"), &r.error);
    if (!s)
        return r;
    r.error.clear();
    const QJsonObject nhwc{{"layout", "nhwc"}};
    const int tile = m->spec.value("tile").toInt(256);
    // The style picture's middle square.
    const int cut = std::min(extra.width(), extra.height());
    const QImage look = onColor(extra.copy((extra.width() - cut) / 2, (extra.height() - cut) / 2, cut, cut), Qt::white)
                            .scaled(tile, tile, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    const Tensor styleIn = toTensor(look, nhwc);
    const int longest = std::clamp(job.params.value("strokes").toInt(768), tile, 2048);
    QSize work = job.image.size().scaled(longest, longest, Qt::KeepAspectRatio);
    work = QSize(std::max(work.width(), tile), std::max(work.height(), tile));
    const QImage src = onColor(job.image, Qt::white).scaled(work, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    const int overlap = tile / 4, step = tile - overlap;
    const int nx = (work.width() - overlap + step - 1) / step, ny = (work.height() - overlap + step - 1) / step;
    std::vector<float> acc(size_t(work.width()) * work.height() * 3, 0.f), sum(size_t(work.width()) * work.height(), 0.f);
    int done = 0;
    for (int ty = 0; ty < std::max(1, ny); ++ty)
        for (int tx = 0; tx < std::max(1, nx); ++tx) {
            if (job.cancelled && *job.cancelled) {
                r.error = "Cancelled.";
                return r;
            }
            const int ox = std::min(tx * step, work.width() - tile), oy = std::min(ty * step, work.height() - tile);
            std::vector<Tensor> out;
            if (!s->run({{"content", toTensor(src.copy(ox, oy, tile, tile), nhwc)}, {"style", styleIn}}, out, &r.error))
                return r;
            if (out.empty() || out[0].shape != std::vector<int64_t>{1, tile, tile, 3}) {
                r.error = kOddShape;
                return r;
            }
            for (int y = 0; y < tile; ++y)
                for (int x = 0; x < tile; ++x) {
                    // Full weight inside, fading over the overlap.
                    const float w = std::min({1.f, (std::min(x, tile - 1 - x) + 1.f) / overlap}) * std::min({1.f, (std::min(y, tile - 1 - y) + 1.f) / overlap});
                    const size_t at = size_t(oy + y) * work.width() + size_t(ox + x);
                    for (size_t c = 0; c < 3; ++c)
                        acc[at * 3 + c] += w * out[0].f[(size_t(y) * tile + x) * 3 + c];
                    sum[at] += w;
                }
            if (job.progress)
                job.progress(double(++done) / (std::max(1, nx) * std::max(1, ny)));
        }
    r.image = QImage(work, QImage::Format_RGBA8888);
    for (int y = 0; y < work.height(); ++y) {
        uchar* d = r.image.scanLine(y);
        for (int x = 0; x < work.width(); ++x) {
            const size_t at = size_t(y) * work.width() + size_t(x);
            for (size_t c = 0; c < 3; ++c)
                d[size_t(x) * 4 + c] = byteOf(acc[at * 3 + c] / sum[at]);
            d[x * 4 + 3] = 255;
        }
    }
    return r;
}

namespace {

// resources/ai/names.bin (tools/ai/make_names.py): "PEPN", count, size, then per name its text and
// `size` signed bytes: where that word sits among pictures.
struct Names {
    QStringList words;
    int size = 0;
    std::vector<qint8> v;
};

const Names& nameList()
{
    static const Names list = [] {
        Names n;
        QFile f(":/ai/names.bin");
        if (!f.open(QIODevice::ReadOnly) || f.read(4) != "PEPN")
            return n;
        auto number = [&f] {
            quint32 x = 0;
            const QByteArray b = f.read(4);
            if (b.size() == 4)
                x = qFromLittleEndian<quint32>(b.constData());
            return int(x);
        };
        const int count = number();
        n.size = number();
        for (int i = 0; i < count; ++i) {
            const QByteArray len = f.read(1);
            if (len.isEmpty())
                break;
            const QString word = QString::fromUtf8(f.read(uchar(len[0])));
            const QByteArray row = f.read(n.size);
            if (row.size() != n.size)
                break;
            n.words << word;
            n.v.insert(n.v.end(), row.begin(), row.end());
        }
        return n;
    }();
    return list;
}

} // namespace

// What the picture shows: info "names" = [{"name", "score"}], the likeliest first.
Result Worker::names(Job& job)
{
    Result r;
    const AiCatalog::Model* m = AiCatalog::findModel(job.modelId);
    const Names& list = nameList();
    if (!m || list.words.isEmpty()) {
        r.error = "The selected model isn't in the catalog.";
        return r;
    }
    Session* s = session(m->id, AiCatalog::modelFile(*m, "model"), &r.error);
    if (!s)
        return r;
    r.error.clear();
    const QJsonObject input = m->spec.value("input").toObject();
    const QSize size = inputSize(input, QSize(224, 224));
    // The whole thing on a plain square, so nothing is squashed or cut off.
    QImage page(size, QImage::Format_RGB888);
    page.fill(QColor(235, 235, 235));
    {
        const QImage fit = job.image.scaled(size, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        QPainter p(&page);
        p.drawImage((size.width() - fit.width()) / 2, (size.height() - fit.height()) / 2, fit);
    }
    std::vector<Tensor> out;
    if (!s->run({{s->inputs().front().name, toTensor(page, input)}}, out, &r.error))
        return r;
    if (out.empty() || int(out[0].f.size()) != list.size) {
        r.error = kOddShape;
        return r;
    }
    std::vector<std::pair<float, int>> best;
    double len = 0;
    for (const float v : out[0].f)
        len += double(v) * v;
    for (int i = 0; i < list.words.size(); ++i) {
        double dot = 0, own = 0;
        for (int k = 0; k < list.size; ++k) {
            const double w = list.v[size_t(i) * list.size + size_t(k)];
            dot += w * out[0].f[size_t(k)];
            own += w * w;
        }
        best.push_back({float(dot / std::sqrt(std::max(1e-9, own * len))), i});
    }
    std::sort(best.begin(), best.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    QJsonArray names;
    for (size_t i = 0; i < best.size() && i < 5; ++i)
        names.append(QJsonObject{{"name", list.words[best[i].second]}, {"score", best[i].first}});
    r.info["names"] = names;
    r.image = QImage(1, 1, QImage::Format_Grayscale8);
    r.image.fill(0);
    return r;
}

// Search by Content: a sentence (params "text") or photos (the picture and the extra ones) as rows of numbers. The closer
// two rows point the same way, the better the sentence fits the photo. info "vectors": one row for each, as 16-bit numbers in base64.
// (8 bits are too few: one number in each row is far bigger than the others, which would end up as 0 to 5.)
Result Worker::search(Job& job)
{
    Result r;
    const AiCatalog::Model* m = AiCatalog::findModel(job.modelId);
    if (!m) {
        r.error = "The selected model isn't in the catalog.";
        return r;
    }
    const QString text = job.params.value("text").toString();
    const bool words = !text.isEmpty();
    Session* s = session(m->id, AiCatalog::modelFile(*m, words ? "text" : "model"), &r.error);
    if (!s)
        return r;
    r.error.clear();
    const std::string output = m->spec.value("vector").toString("pooler_output").toStdString();
    QJsonArray vectors;
    auto run = [&](const Tensor& in) {
        std::vector<Tensor> out;
        if (!s->run({{s->inputs().front().name, in}}, out, &r.error, {output}))
            return false;
        float most = 0;
        if (!out.empty())
            for (const float v : out[0].f)
                most = std::max(most, std::abs(v));
        if (!(most > 0) || !std::isfinite(most)) {
            r.error = kOddShape;
            return false;
        }
        QByteArray row(qsizetype(out[0].f.size()) * 2, 0);
        for (size_t i = 0; i < out[0].f.size(); ++i)
            qToLittleEndian<qint16>(qint16(std::lround(out[0].f[i] / most * 32767)), row.data() + i * 2);
        vectors.append(QString::fromLatin1(row.toBase64()));
        return true;
    };
    if (words) {
        if (!m_searchWords) {
            auto list = std::make_unique<GemmaTokenizer>();
            if (!list->load(AiCatalog::modelFile(*m, "tokenizer"), &r.error))
                return r;
            m_searchWords = std::move(list);
        }
        const int length = m->spec.value("words").toInt(64);
        if (!run(Tensor::ints({1, length}, m_searchWords->encode(text, length))))
            return r;
    } else {
        const QJsonObject input = m->spec.value("input").toObject();
        const QSize size = inputSize(input, QSize(256, 256));
        const QList<QImage> photos = QList<QImage>{job.image} + job.extras;
        for (const QImage& photo : photos) {
            if (job.cancelled && job.cancelled->load()) {
                r.error = "Cancelled.";
                return r;
            }
            // (Squeezed to a square, not cut: that's how the model learned.)
            if (!run(toTensor(photo.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation), input)))
                return r;
        }
    }
    r.info["vectors"] = vectors;
    r.image = QImage(1, 1, QImage::Format_Grayscale8);
    r.image.fill(0);
    return r;
}

} // namespace Ai
