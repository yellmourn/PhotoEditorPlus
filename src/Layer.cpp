#include "Layer.h"

#include <atomic>
#include "VectorPath.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include <atomic>

namespace {
std::atomic<quint64> g_nextId{1};
}

const std::vector<BlendModeInfo>& blendModes()
{
    static const std::vector<BlendModeInfo> modes = {
        {BlendMode::PassThrough,  "Pass Through",  "pass", true},
        {BlendMode::Normal,       "Normal",        "norm", false},
        {BlendMode::Dissolve,     "Dissolve",      "diss", true},
        {BlendMode::Darken,       "Darken",        "dark", false},
        {BlendMode::Multiply,     "Multiply",      "mul ", false},
        {BlendMode::ColorBurn,    "Color Burn",    "idiv", false},
        {BlendMode::LinearBurn,   "Linear Burn",   "lbrn", false},
        {BlendMode::DarkerColor,  "Darker Color",  "dkCl", true},
        {BlendMode::Lighten,      "Lighten",       "lite", false},
        {BlendMode::Screen,       "Screen",        "scrn", false},
        {BlendMode::ColorDodge,   "Color Dodge",   "div ", false},
        {BlendMode::LinearDodge,  "Linear Dodge (Add)", "lddg", false},
        {BlendMode::LighterColor, "Lighter Color", "lgCl", true},
        {BlendMode::Overlay,      "Overlay",       "over", false},
        {BlendMode::SoftLight,    "Soft Light",    "sLit", false},
        {BlendMode::HardLight,    "Hard Light",    "hLit", false},
        {BlendMode::VividLight,   "Vivid Light",   "vLit", false},
        {BlendMode::LinearLight,  "Linear Light",  "lLit", false},
        {BlendMode::PinLight,     "Pin Light",     "pLit", false},
        {BlendMode::HardMix,      "Hard Mix",      "hMix", true},
        {BlendMode::Difference,   "Difference",    "diff", false},
        {BlendMode::Exclusion,    "Exclusion",     "smud", false},
        {BlendMode::Subtract,     "Subtract",      "fsub", false},
        {BlendMode::Divide,       "Divide",        "fdiv", true},
        {BlendMode::Hue,          "Hue",           "hue ", false},
        {BlendMode::Saturation,   "Saturation",    "sat ", false},
        {BlendMode::Color,        "Color",         "colr", false},
        {BlendMode::Luminosity,   "Luminosity",    "lum ", false},
    };
    return modes;
}

const BlendModeInfo& blendModeInfo(BlendMode mode)
{
    for (const auto& m : blendModes())
        if (m.mode == mode)
            return m;
    return blendModes()[1];
}

BlendMode blendModeFromPsdKey(const QByteArray& key, bool* known)
{
    for (const auto& m : blendModes()) {
        if (key == QByteArray(m.psdKey, 4)) {
            if (known)
                *known = true;
            return m.mode;
        }
    }
    if (known)
        *known = false;
    return BlendMode::Normal;
}

Layer::Layer()
    : m_id(g_nextId++)
{
}

LayerPtr Layer::createPixelLayer(const QString& name, const QImage& image, const QPoint& offset)
{
    auto l = std::make_shared<Layer>();
    l->name = name;
    l->image = image.format() == QImage::Format_ARGB32_Premultiplied
        ? image : image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    l->offset = offset;
    return l;
}

LayerPtr Layer::createGroup(const QString& name)
{
    auto l = std::make_shared<Layer>();
    l->name = name;
    l->isGroup = true;
    l->blend = BlendMode::PassThrough;
    return l;
}

QRect Layer::contentBounds() const
{
    if (!isGroup)
        return bounds();
    if (isArtboard())
        return artboard; // nothing shows outside the frame
    QRect r;
    for (const auto& c : children)
        r |= c->contentBounds();
    return r;
}

quint64 Serial::next()
{
    static std::atomic<quint64> n{0};
    return ++n;
}

LayerPtr Layer::clone() const
{
    auto l = std::make_shared<Layer>();
    const quint64 newId = l->m_id;
    *l = *this;
    l->m_id = newId;
    l->image = image.copy();
    l->mask.image = mask.image.copy();
    l->masterOf = 0; // (a copy of the master's layers is an ordinary group)
    l->parent = nullptr;
    l->children.clear();
    for (const auto& c : children)
        l->addChild(c->clone());
    return l;
}

LayerPtr Layer::shallowClone() const
{
    auto l = std::make_shared<Layer>(*this); // QImage copies share pixels until written
    l->parent = nullptr;
    l->children.clear();
    for (const auto& c : children)
        l->addChild(c->shallowClone());
    return l;
}

int Layer::indexInParent() const
{
    if (!parent)
        return -1;
    for (size_t i = 0; i < parent->children.size(); ++i)
        if (parent->children[i].get() == this)
            return int(i);
    return -1;
}

void Layer::addChild(const LayerPtr& child, int index)
{
    child->parent = this;
    if (index < 0 || index > int(children.size()))
        children.push_back(child);
    else
        children.insert(children.begin() + index, child);
}

LayerPtr Layer::takeChild(Layer* child)
{
    for (auto it = children.begin(); it != children.end(); ++it) {
        if (it->get() == child) {
            LayerPtr p = *it;
            children.erase(it);
            p->parent = nullptr;
            return p;
        }
    }
    return nullptr;
}

bool Layer::isAncestorOf(const Layer* other) const
{
    for (const Layer* p = other ? other->parent : nullptr; p; p = p->parent)
        if (p == this)
            return true;
    return false;
}

void FillData::setGradient(const GradientDef& def)
{
    gradient = std::make_shared<GradientDef>(def);
    stops = def.stops();
}

GradientDef FillData::gradientDef() const
{
    if (gradient)
        return *gradient;
    GradientDef d = GradientDef::fromStops(stops);
    d.smoothness = 1; // (as colorAt draws them)
    return d;
}

void FillData::setEndColor(bool last, const QColor& c)
{
    GradientDef d = gradientDef();
    if (d.noise || d.colors.isEmpty())
        d = GradientDef::fromStops({{0.0, Qt::black}, {1.0, Qt::white}});
    (last ? d.colors.last() : d.colors.first()).color = c;
    setGradient(d);
}

QRgb FillData::colorAt(double x, double y, const QRectF& area) const
{
    if (type == Solid)
        return color.rgb();
    if (type == Pattern) {
        if (pattern.isNull())
            return color.rgb();
        const double sc = std::max(1.0, scale) / 100.0;
        int px = int(std::floor(x / sc)) % pattern.width();
        int py = int(std::floor(y / sc)) % pattern.height();
        if (px < 0) px += pattern.width();
        if (py < 0) py += pattern.height();
        const QRgb p = reinterpret_cast<const QRgb*>(pattern.constScanLine(py))[px];
        const int a = qAlpha(p);
        if (!a)
            return qRgba(0, 0, 0, 0);
        return qRgba(qRed(p) * 255 / a, qGreen(p) * 255 / a, qBlue(p) * 255 / a, a);
    }
    // Gradient across the area, centred, at `angle`, sized by `scale`. It reaches its last colour where a line
    // from the centre at that angle meets the edge of the area.
    const double cx = area.center().x() + 0.5, cy = area.center().y() + 0.5; // (measured from pixel corners)
    const double rad = angle * 3.14159265358979323846 / 180.0;
    const double dx = std::cos(rad), dy = -std::sin(rad);
    const double half = std::min(area.width() / 2.0 / std::max(1e-6, std::fabs(dx)), area.height() / 2.0 / std::max(1e-6, std::fabs(dy))) *
                        std::max(1.0, scale) / 100.0;
    const double rx = x - cx, ry = y - cy;
    double t = 0;
    switch (gradientStyle) {
    case 1: // radial
        t = std::sqrt(rx * rx + ry * ry) / std::max(1.0, half);
        break;
    case 2: { // angle, clockwise
        const double turn = 2 * 3.14159265358979323846;
        t = std::fmod(rad - std::atan2(-ry, rx) + 4 * turn, turn) / turn;
        break;
    }
    case 3: // reflected
        t = std::fabs(rx * dx + ry * dy) / std::max(1.0, half);
        break;
    case 4: // diamond
        t = (std::fabs(rx * dx + ry * dy) + std::fabs(-rx * dy + ry * dx)) / std::max(1.0, half);
        break;
    default:
        t = ((rx * dx + ry * dy) / std::max(1.0, half) + 1.0) / 2.0;
    }
    t = std::clamp(t, 0.0, 1.0);
    if (reverse)
        t = 1.0 - t;
    if (stops.isEmpty())
        return color.rgb();
    if (t <= stops.first().first)
        return stops.first().second.rgba();
    for (int i = 1; i < stops.size(); ++i) {
        if (t <= stops[i].first) {
            const double span = std::max(1e-6, stops[i].first - stops[i - 1].first);
            const double k = (t - stops[i - 1].first) / span;
            const QRgb c1 = stops[i - 1].second.rgba(), c2 = stops[i].second.rgba();
            if (gradient) { // the curves are in the stops already
                auto mix = [k](int a, int b) { return int(std::lround(a + (b - a) * k)); };
                return qRgba(mix(qRed(c1), qRed(c2)), mix(qGreen(c1), qGreen(c2)), mix(qBlue(c1), qBlue(c2)), mix(qAlpha(c1), qAlpha(c2)));
            }
            const QRgb c0 = stops[std::max(0, i - 2)].second.rgba(), c3 = stops[std::min(int(stops.size()) - 1, i + 1)].second.rgba();
            auto mix = [k](int a, int b, int c, int d) {
                return std::clamp(int(std::lround(GradientDef::curve(a, b, c, d, k))), 0, 255);
            };
            return qRgba(mix(qRed(c0), qRed(c1), qRed(c2), qRed(c3)), mix(qGreen(c0), qGreen(c1), qGreen(c2), qGreen(c3)),
                         mix(qBlue(c0), qBlue(c1), qBlue(c2), qBlue(c3)), mix(qAlpha(c0), qAlpha(c1), qAlpha(c2), qAlpha(c3)));
        }
    }
    return stops.last().second.rgba();
}

QRectF Layer::fillArea(const QSize& docSize) const
{
    QRectF area(QPointF(0, 0), QSizeF(docSize));
    if (!fill || fill->type != FillData::Gradient || !fill->alignLayer)
        return area;
    if (mask.enabled && !mask.image.isNull() && mask.defaultColor == 0) {
        if (m_fillAreaKey != mask.image.cacheKey()) {
            QRect r;
            for (int y = 0; y < mask.image.height(); ++y) {
                const uchar* line = mask.image.constScanLine(y);
                int a = 0, b = mask.image.width() - 1;
                while (a <= b && !line[a])
                    ++a;
                while (b > a && !line[b])
                    --b;
                if (a <= b)
                    r |= QRect(a, y, b - a + 1, 1);
            }
            m_fillArea = r;
            m_fillAreaKey = mask.image.cacheKey();
        }
        area &= QRectF(m_fillArea.translated(mask.offset));
    }
    if (vmask && vmask->enabled && !vmask->invert && !vmask->path.isEmpty())
        area &= vmask->path.bounds();
    return area.isEmpty() ? QRectF(QPointF(0, 0), QSizeF(docSize)) : area;
}

bool Layer::isLocked(int flag) const
{
    if (locks & (flag | LockAll))
        return true;
    for (const Layer* l = parent; l; l = l->parent) // a group locked with "all" protects what's inside
        if (l->locks & LockAll)
            return true;
    return false;
}

void LayerMask::prepareSoft() const
{
    if (feather <= 0 || image.isNull()) {
        m_soft = QImage();
        m_softKey = 0;
        return;
    }
    if (m_softKey == image.cacheKey() && m_softFeather == feather && m_softDefault == defaultColor && !m_soft.isNull()) {
        return;
    }
    // Three box blurs, close to a Gaussian with sigma = feather.
    const double sigma = feather;
    const int radius = std::max(1, int(std::lround(std::sqrt(4.0 * sigma * sigma + 1.0) / 2.0)));
    const int pad = std::min(3 * radius + 1, 3000);
    const int w = image.width() + 2 * pad, h = image.height() + 2 * pad;
    std::vector<uchar> a(size_t(w) * h, defaultColor), b(size_t(w) * h);
    for (int y = 0; y < image.height(); ++y)
        std::memcpy(a.data() + size_t(y + pad) * w + pad, image.constScanLine(y), size_t(image.width()));
    const int n = 2 * radius + 1;
    const quint64 scale = ((quint64(1) << 32) + n / 2) / quint64(n);
    auto mean = [scale](quint64 sum) { return uchar(std::min<quint64>(255, (sum * scale + (quint64(1) << 31)) >> 32)); };
    for (int pass = 0; pass < 3; ++pass) {
        for (int y = 0; y < h; ++y) {
            const uchar* s = a.data() + size_t(y) * w;
            uchar* o = b.data() + size_t(y) * w;
            quint64 sum = quint64(defaultColor) * quint64(radius);
            for (int x = 0; x <= radius; ++x)
                sum += x < w ? s[x] : defaultColor;
            for (int x = 0; x < w; ++x) {
                o[x] = mean(sum);
                sum += x + radius + 1 < w ? s[x + radius + 1] : defaultColor;
                sum -= x - radius >= 0 ? s[x - radius] : defaultColor;
            }
        }
        // Down the columns, a whole row at a time.
        std::vector<quint32> sums(size_t(w), quint32(defaultColor) * quint32(radius));
        for (int y = 0; y <= radius; ++y)
            for (int x = 0; x < w; ++x)
                sums[size_t(x)] += y < h ? b[size_t(y) * w + x] : defaultColor;
        for (int y = 0; y < h; ++y) {
            uchar* o = a.data() + size_t(y) * w;
            const uchar* add = y + radius + 1 < h ? b.data() + size_t(y + radius + 1) * w : nullptr;
            const uchar* sub = y - radius >= 0 ? b.data() + size_t(y - radius) * w : nullptr;
            for (int x = 0; x < w; ++x) {
                o[x] = mean(sums[size_t(x)]);
                sums[size_t(x)] += (add ? add[x] : defaultColor);
                sums[size_t(x)] -= (sub ? sub[x] : defaultColor);
            }
        }
    }
    QImage soft(w, h, QImage::Format_Grayscale8);
    for (int y = 0; y < h; ++y)
        std::memcpy(soft.scanLine(y), a.data() + size_t(y) * w, size_t(w));
    m_soft = soft;
    m_softOffset = offset - QPoint(pad, pad);
    m_softKey = image.cacheKey();
    m_softFeather = feather;
    m_softDefault = defaultColor;
}

LayerMask LayerMask::baked() const
{
    if (!isSoft() || isNull())
        return *this;
    prepareSoft();
    LayerMask out;
    out.enabled = enabled;
    auto thin = [this](int v) { return uchar(std::lround(255.0 - (255.0 - v) * density / 255.0)); };
    const QImage src = feather > 0 && !m_soft.isNull() ? m_soft : image;
    out.offset = feather > 0 && !m_soft.isNull() ? m_softOffset : offset;
    out.defaultColor = thin(defaultColor);
    out.image = src.copy();
    for (int y = 0; y < out.image.height(); ++y) {
        uchar* l = out.image.scanLine(y);
        for (int x = 0; x < out.image.width(); ++x)
            l[x] = thin(l[x]);
    }
    return out;
}

void LayerMask::ensureCovers(const QRect& rect)
{
    if (!image.isNull() && bounds().contains(rect))
        return;
    const QRect target = image.isNull() ? rect : bounds().united(rect);
    QImage img(target.size(), QImage::Format_Grayscale8);
    img.fill(defaultColor);
    for (int y = 0; y < image.height(); ++y)
        std::memcpy(img.scanLine(y + offset.y() - target.top()) + (offset.x() - target.left()), image.constScanLine(y),
                    size_t(image.width()));
    image = img;
    offset = target.topLeft();
}
