#include "GradientLibrary.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QSettings>

#include <algorithm>

namespace {

GradientPreset fixed(const QString& name, std::initializer_list<std::pair<double, QColor>> stops)
{
    GradientPreset p;
    p.name = name;
    p.kind = 2;
    for (const auto& s : stops)
        p.stops.push_back({s.first, s.second});
    return p;
}

std::vector<GradientPreset>& lib()
{
    static std::vector<GradientPreset> l;
    static bool loaded = false;
    if (loaded)
        return l;
    loaded = true;
    GradientPreset a;
    a.name = "Foreground to Background";
    a.kind = 0;
    l.push_back(a);
    GradientPreset b;
    b.name = "Foreground to Transparent";
    b.kind = 1;
    l.push_back(b);
    l.push_back(fixed("Black, White", {{0, Qt::black}, {1, Qt::white}}));
    l.push_back(fixed("Basics: White to Transparent", {{0, Qt::white}, {1, QColor(255, 255, 255, 0)}}));
    l.push_back(fixed("Spectrum", {{0, QColor(255, 0, 0)}, {0.17, QColor(255, 255, 0)}, {0.33, QColor(0, 255, 0)},
                                   {0.5, QColor(0, 255, 255)}, {0.67, QColor(0, 0, 255)}, {0.83, QColor(255, 0, 255)},
                                   {1, QColor(255, 0, 0)}}));
    l.push_back(fixed("Sunset", {{0, QColor(0x2b, 0x1b, 0x5a)}, {0.45, QColor(0xd9, 0x3f, 0x6a)}, {0.75, QColor(0xf7, 0x8a, 0x3c)},
                                 {1, QColor(0xff, 0xd8, 0x6b)}}));
    l.push_back(fixed("Ocean", {{0, QColor(0x02, 0x2c, 0x5c)}, {0.5, QColor(0x0f, 0x7c, 0xb8)}, {1, QColor(0x9d, 0xe5, 0xf2)}}));
    l.push_back(fixed("Forest", {{0, QColor(0x10, 0x30, 0x18)}, {0.5, QColor(0x3e, 0x7c, 0x3a)}, {1, QColor(0xc9, 0xe2, 0x8a)}}));
    l.push_back(fixed("Copper", {{0, QColor(0x5a, 0x22, 0x0c)}, {0.3, QColor(0xc6, 0x6b, 0x33)}, {0.55, QColor(0xf4, 0xc0, 0x96)},
                                 {0.8, QColor(0x9a, 0x45, 0x1c)}, {1, QColor(0x3c, 0x15, 0x05)}}));
    l.push_back(fixed("Chrome", {{0, QColor(0x29, 0x3a, 0x52)}, {0.45, QColor(0xf2, 0xf5, 0xfa)}, {0.5, QColor(0x5a, 0x45, 0x2c)},
                                 {0.7, QColor(0xc9, 0xa6, 0x7a)}, {1, QColor(0xff, 0xff, 0xff)}}));
    l.push_back(fixed("Pastel", {{0, QColor(0xff, 0xc8, 0xdd)}, {0.5, QColor(0xc8, 0xe0, 0xff)}, {1, QColor(0xd8, 0xff, 0xd0)}}));
    l.push_back(fixed("Fire", {{0, QColor(0x20, 0, 0)}, {0.35, QColor(0xc0, 0x10, 0)}, {0.7, QColor(0xff, 0x90, 0)}, {1, QColor(0xff, 0xf6, 0xb0)}}));
    // The user's own, saved between runs.
    const QJsonArray arr = QJsonDocument::fromJson(QSettings().value("gradients/user").toByteArray()).array();
    for (const auto& v : arr) {
        const QJsonObject o = v.toObject();
        GradientPreset p;
        p.name = o.value("name").toString();
        p.builtIn = false;
        for (const auto& sv : o.value("stops").toArray()) {
            const QJsonArray s = sv.toArray();
            p.stops.push_back({s.at(0).toDouble(), QColor::fromRgba(quint32(s.at(1).toDouble()))});
        }
        if (o.contains("def")) {
            p.def = std::make_shared<GradientDef>(GradientDef::fromJson(o.value("def").toObject()));
            p.stops = p.def->stops();
        }
        if (p.stops.size() >= 2)
            l.push_back(p);
    }
    return l;
}

void save()
{
    QJsonArray arr;
    for (const auto& p : lib()) {
        if (p.builtIn)
            continue;
        if (p.def) {
            arr.append(QJsonObject{{"name", p.name}, {"def", p.def->toJson()}});
            continue;
        }
        QJsonArray stops;
        for (const auto& s : p.stops)
            stops.append(QJsonArray{s.first, double(s.second.rgba())});
        arr.append(QJsonObject{{"name", p.name}, {"stops", stops}});
    }
    QSettings().setValue("gradients/user", QJsonDocument(arr).toJson(QJsonDocument::Compact));
}

GradientDef& custom()
{
    static GradientDef d = [] {
        const QByteArray saved = QSettings().value("gradients/current").toByteArray();
        return saved.isEmpty() ? GradientDef() : GradientDef::fromJson(QJsonDocument::fromJson(saved).object());
    }();
    return d;
}

} // namespace

namespace GradientLibrary {

const std::vector<GradientPreset>& all() { return lib(); }

QGradientStops resolve(int index, const QColor& fg, const QColor& bg)
{
    if (index == Custom)
        return custom().stops(fg, bg);
    const auto& l = lib();
    const GradientPreset& p = l[size_t(std::clamp(index, 0, int(l.size()) - 1))];
    if (p.kind == 0)
        return {{0.0, fg}, {1.0, bg}};
    if (p.kind == 1) {
        QColor t = fg;
        t.setAlpha(0);
        return {{0.0, fg}, {1.0, t}};
    }
    return p.def ? p.def->stops(fg, bg) : p.stops;
}

void setCustom(const GradientDef& def)
{
    custom() = def;
    QSettings().setValue("gradients/current", QJsonDocument(def.toJson()).toJson(QJsonDocument::Compact));
}

GradientDef definition(int index)
{
    if (index == Custom)
        return custom();
    const auto& l = lib();
    const GradientPreset& p = l[size_t(std::clamp(index, 0, int(l.size()) - 1))];
    if (p.def)
        return *p.def;
    GradientDef d;
    if (p.kind == 0)
        return d;
    if (p.kind == 1) {
        d.colors[1].source = GradientDef::Foreground;
        d.alphas[1].alpha = 0;
        return d;
    }
    return GradientDef::fromStops(p.stops);
}

int add(const QString& name, const GradientDef& def)
{
    GradientPreset p;
    p.name = name;
    p.def = std::make_shared<GradientDef>(def);
    p.stops = def.stops();
    p.builtIn = false;
    lib().push_back(p);
    save();
    return int(lib().size()) - 1;
}

int add(const std::vector<std::pair<QString, GradientDef>>& list)
{
    int added = 0;
    for (const auto& [name, def] : list) {
        const QJsonObject json = def.toJson();
        const bool have = std::any_of(lib().begin(), lib().end(), [&name = name, &json](const GradientPreset& p) {
            return p.name == name && p.def && p.def->toJson() == json;
        });
        if (have)
            continue;
        GradientPreset p;
        p.name = name;
        p.def = std::make_shared<GradientDef>(def);
        p.stops = def.stops();
        p.builtIn = false;
        lib().push_back(p);
        ++added;
    }
    if (added)
        save();
    return added;
}

QImage swatch(int index, const QSize& size, const QColor& fg, const QColor& bg)
{
    return swatch(resolve(index, fg, bg), size);
}

QImage swatch(const QGradientStops& stops, const QSize& size)
{
    QImage img(size, QImage::Format_ARGB32_Premultiplied);
    QPainter p(&img);
    // Checkerboard so transparency shows.
    const int c = 4;
    for (int y = 0; y < size.height(); y += c)
        for (int x = 0; x < size.width(); x += c)
            p.fillRect(x, y, c, c, ((x / c + y / c) % 2) ? QColor(200, 200, 200) : Qt::white);
    QLinearGradient g(0, 0, size.width(), 0);
    g.setStops(stops);
    p.fillRect(img.rect(), g);
    p.setPen(QColor(0, 0, 0, 120));
    p.drawRect(img.rect().adjusted(0, 0, -1, -1));
    return img;
}

int add(const QString& name, const QGradientStops& stops)
{
    GradientPreset p;
    p.name = name;
    p.stops = stops;
    p.builtIn = false;
    lib().push_back(p);
    save();
    return int(lib().size()) - 1;
}

void remove(int index)
{
    auto& l = lib();
    if (index < 0 || index >= int(l.size()) || l[size_t(index)].builtIn)
        return;
    l.erase(l.begin() + index);
    save();
}

void rename(int index, const QString& name)
{
    auto& l = lib();
    if (index < 0 || index >= int(l.size()) || l[size_t(index)].builtIn)
        return;
    l[size_t(index)].name = name;
    save();
}

} // namespace GradientLibrary
