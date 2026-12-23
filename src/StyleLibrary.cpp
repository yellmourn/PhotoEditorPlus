// Layer style presets (Styles panel and the Layer Style window's Styles page).
#include "StyleLibrary.h"

#include "Compositor.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPainter>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>

#include <algorithm>
#include <functional>

namespace StyleLibrary {

// ---- Styles: built-in looks plus the user's own (styles.json; older versions kept them in QSettings "styles/user").

namespace {

QString userFile() { return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/styles.json"; }

std::vector<StylePreset>& userStyles()
{
    static std::vector<StylePreset> list = [] {
        std::vector<StylePreset> v;
        QFile f(userFile());
        const QByteArray json = f.open(QIODevice::ReadOnly) ? f.readAll() : QSettings().value("styles/user").toByteArray();
        for (const auto& x : QJsonDocument::fromJson(json).array())
            v.push_back({x.toObject().value("name").toString(), LayerStyle::fromJson(x.toObject().value("style").toObject())});
        return v;
    }();
    return list;
}

} // namespace

std::vector<StylePreset> builtIn()
{
    std::vector<StylePreset> v;
    auto add = [&v](const QString& name, const std::function<void(LayerStyle&)>& fn) {
        StylePreset p;
        p.name = name;
        fn(p.style);
        v.push_back(p);
    };
    add("Drop Shadow", [](LayerStyle& s) { s.dropShadow.on = true; s.dropShadow.distance = 6; s.dropShadow.size = 8; });
    add("Soft Glow", [](LayerStyle& s) { s.outerGlow.on = true; s.outerGlow.size = 14; s.outerGlow.color = QColor(255, 240, 160); });
    add("Bevel", [](LayerStyle& s) { s.bevel.on = true; s.bevel.size = 8; s.dropShadow.on = true; s.dropShadow.distance = 3; });
    add("Pillow", [](LayerStyle& s) { s.bevel.on = true; s.bevel.style = 3; s.bevel.size = 10; });
    add("Black Stroke", [](LayerStyle& s) { s.stroke.on = true; s.stroke.size = 4; s.stroke.fill.color = Qt::black; });
    add("White Stroke + Shadow", [](LayerStyle& s) {
        s.stroke.on = true; s.stroke.size = 5; s.stroke.fill.color = Qt::white;
        s.dropShadow.on = true; s.dropShadow.distance = 5; s.dropShadow.size = 6;
    });
    add("Gold", [](LayerStyle& s) {
        s.gradientOverlay.on = true;
        s.gradientOverlay.fill.type = FillData::Gradient;
        s.gradientOverlay.fill.stops = {{0, QColor(0x8a, 0x5c, 0x10)}, {0.45, QColor(0xf6, 0xd3, 0x6b)}, {0.55, QColor(0xc8, 0x92, 0x2a)}, {1, QColor(0xff, 0xe9, 0xa6)}};
        s.bevel.on = true; s.bevel.size = 6;
        s.dropShadow.on = true; s.dropShadow.distance = 4;
    });
    add("Chrome", [](LayerStyle& s) {
        s.gradientOverlay.on = true;
        s.gradientOverlay.fill.type = FillData::Gradient;
        s.gradientOverlay.fill.stops = {{0, QColor(0x2b, 0x3a, 0x52)}, {0.48, QColor(0xf2, 0xf5, 0xfa)}, {0.52, QColor(0x50, 0x44, 0x33)}, {1, QColor(0xe0, 0xe0, 0xe0)}};
        s.bevel.on = true; s.bevel.size = 5; s.bevel.technique = 1;
    });
    add("Neon", [](LayerStyle& s) {
        s.colorOverlay.on = true; s.colorOverlay.fill.color = QColor(0xff, 0x4f, 0xd8);
        s.outerGlow.on = true; s.outerGlow.size = 18; s.outerGlow.color = QColor(0xff, 0x2f, 0xc8); s.outerGlow.opacity = 90;
        s.innerGlow.on = true; s.innerGlow.color = Qt::white; s.innerGlow.size = 4;
    });
    add("Inset", [](LayerStyle& s) { s.innerShadow.on = true; s.innerShadow.distance = 4; s.innerShadow.size = 6; });
    add("Embossed", [](LayerStyle& s) { s.bevel.on = true; s.bevel.style = 2; s.bevel.size = 6; });
    add("Satin", [](LayerStyle& s) { s.satin.on = true; s.colorOverlay.on = true; s.colorOverlay.fill.color = QColor(0x3d, 0x7d, 0xd8); });
    return v;
}

std::vector<StylePreset> all()
{
    std::vector<StylePreset> v = builtIn();
    const auto& user = userStyles();
    v.insert(v.end(), user.begin(), user.end());
    return v;
}

void saveUser(const std::vector<StylePreset>& user)
{
    QJsonArray arr;
    for (const auto& p : user)
        arr.append(QJsonObject{{"name", p.name}, {"style", p.style.toJson()}});
    userStyles() = user;
    QDir().mkpath(QFileInfo(userFile()).path());
    QSaveFile f(userFile());
    if (f.open(QIODevice::WriteOnly)) {
        f.write(QJsonDocument(arr).toJson(QJsonDocument::Compact));
        if (f.commit())
            QSettings().remove("styles/user");
    }
}

QImage thumb(const LayerStyle& style, int px)
{
    const QSize size(px, px);
    auto root = std::make_shared<Layer>();
    root->isGroup = true;
    QImage shape(size, QImage::Format_ARGB32_Premultiplied);
    shape.fill(Qt::transparent);
    {
        QPainter p(&shape);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0x9a, 0x9a, 0x9a));
        p.drawRoundedRect(QRectF(px * 0.21, px * 0.21, px * 0.58, px * 0.58), px / 8.0, px / 8.0);
    }
    auto l = Layer::createPixelLayer("s", shape, QPoint());
    l->style = std::make_shared<const LayerStyle>(style);
    root->addChild(l);
    QImage out(size, QImage::Format_ARGB32_Premultiplied);
    out.fill(QColor(0x3c, 0x3c, 0x3c));
    QPainter p(&out);
    p.drawImage(0, 0, Compositor::render(*root, size));
    return out;
}


void addUser(const QString& name, const LayerStyle& style)
{
    std::vector<StylePreset> user = userStyles();
    user.push_back({name, style});
    saveUser(user);
}

int addUser(const std::vector<StylePreset>& list)
{
    std::vector<StylePreset> user = userStyles();
    const size_t before = user.size();
    for (const StylePreset& p : list)
        if (std::none_of(user.begin(), user.end(), [&p](const StylePreset& o) {
                return o.name == p.name && o.style.toJson() == p.style.toJson();
            }))
            user.push_back(p);
    if (user.size() > before)
        saveUser(user);
    return int(user.size() - before);
}

} // namespace StyleLibrary
