#include "Layer.h"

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

LayerPtr Layer::clone() const
{
    auto l = std::make_shared<Layer>();
    const quint64 newId = l->m_id;
    *l = *this;
    l->m_id = newId;
    l->image = image.copy();
    l->mask.image = mask.image.copy();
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

QRgb FillData::colorAt(double x, double y, const QSize& docSize) const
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
    // Gradient across the canvas, centred, at `angle`, sized by `scale`.
    const double cx = docSize.width() / 2.0, cy = docSize.height() / 2.0;
    const double rad = angle * 3.14159265358979323846 / 180.0;
    const double dx = std::cos(rad), dy = -std::sin(rad);
    const double half = (std::fabs(dx) * docSize.width() + std::fabs(dy) * docSize.height()) / 2.0 * std::max(1.0, scale) / 100.0;
    const double rx = x - cx, ry = y - cy;
    double t = 0;
    switch (gradientStyle) {
    case 1: // radial
        t = std::sqrt(rx * rx + ry * ry) / std::max(1.0, half);
        break;
    case 2: { // angle
        double a = std::atan2(-ry, rx) - rad;
        a = std::fmod(a + 4 * 3.14159265358979323846, 2 * 3.14159265358979323846);
        t = a / (2 * 3.14159265358979323846);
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
            const QColor& a = stops[i - 1].second;
            const QColor& b = stops[i].second;
            return qRgba(int(a.red() + (b.red() - a.red()) * k), int(a.green() + (b.green() - a.green()) * k),
                         int(a.blue() + (b.blue() - a.blue()) * k), int(a.alpha() + (b.alpha() - a.alpha()) * k));
        }
    }
    return stops.last().second.rgba();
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
