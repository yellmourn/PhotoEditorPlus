#include "BrushLibrary.h"

#include "Patterns.h"
#include "PsPresets.h"

#include <QCache>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QPainterPath>
#include <QMutex>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <QTemporaryFile>

#include <algorithm>
#include <cmath>
#include <functional>

namespace {

QString userDir()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/brushes";
}

QImage grayCanvas(int size)
{
    QImage img(size, size, QImage::Format_Grayscale8);
    img.fill(0);
    return img;
}

// A few sampled tips drawn by the app so there's more than round brushes out of the box.
QImage chalkTip()
{
    QImage img = grayCanvas(64);
    QRandomGenerator rng(17);
    for (int y = 0; y < 64; ++y)
        for (int x = 0; x < 64; ++x) {
            const double d = std::hypot(x - 31.5, y - 31.5) / 31.0;
            if (d < 1.0 && rng.bounded(100) < int(85 * (1 - d * d)))
                img.scanLine(y)[x] = uchar(150 + rng.bounded(105));
        }
    return img;
}

QImage spatterTip()
{
    QImage img = grayCanvas(64);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    QRandomGenerator rng(5);
    for (int i = 0; i < 40; ++i) {
        const double a = rng.generateDouble() * 6.283, r = std::sqrt(rng.generateDouble()) * 28;
        const double s = 1 + rng.generateDouble() * 4 * (1 - r / 30);
        p.setBrush(QColor(255, 255, 255));
        p.drawEllipse(QPointF(32 + std::cos(a) * r, 32 + std::sin(a) * r), s, s);
    }
    return img;
}

QImage grassTip()
{
    QImage img = grayCanvas(64);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    QRandomGenerator rng(9);
    for (int i = 0; i < 9; ++i) {
        const double x = 10 + rng.generateDouble() * 44;
        QPainterPath path;
        path.moveTo(x - 2, 63);
        path.quadTo(x + (rng.generateDouble() - 0.5) * 20, 30, x + (rng.generateDouble() - 0.5) * 24, 4 + rng.generateDouble() * 16);
        path.quadTo(x + 1, 40, x + 2, 63);
        p.fillPath(path, Qt::white);
    }
    return img;
}

QImage starTip()
{
    QImage img = grayCanvas(64);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    QPolygonF poly;
    for (int i = 0; i < 10; ++i) {
        const double r = i % 2 ? 12 : 30, a = -1.5708 + i * 3.14159 / 5;
        poly << QPointF(32 + std::cos(a) * r, 32 + std::sin(a) * r);
    }
    p.setPen(Qt::NoPen);
    p.setBrush(Qt::white);
    p.drawPolygon(poly);
    return img;
}

QImage dryTip()
{
    QImage img = grayCanvas(64);
    QRandomGenerator rng(23);
    // Bristle streaks across an ellipse.
    for (int k = 0; k < 26; ++k) {
        const int y = 8 + int(rng.bounded(48));
        const int v = 160 + int(rng.bounded(95));
        for (int x = 2; x < 62; ++x) {
            const double e = std::pow((x - 32) / 30.0, 2) + std::pow((y - 32) / 26.0, 2);
            if (e < 1)
                img.scanLine(y)[x] = uchar(v * (1 - e * 0.5));
        }
    }
    return img;
}

std::shared_ptr<const BrushDynamics> dynamics(const std::function<void(BrushDynamics&)>& set)
{
    auto d = std::make_shared<BrushDynamics>();
    set(*d);
    return d;
}

// Two rows of bristles, for flat oil and watercolor brushes.
QImage flatTip(int bristles, quint32 seed, double ragged)
{
    const int w = 128;
    QImage img = grayCanvas(w);
    QRandomGenerator rng(seed);
    std::vector<double> reach;
    for (int i = 0; i < bristles; ++i)
        reach.push_back(1.0 - ragged * rng.generateDouble());
    for (int y = 0; y < w; ++y) {
        uchar* o = img.scanLine(y);
        const double v = (y + 0.5) / w;
        if (v < 0.03 || v > 0.97)
            continue;
        const double k = v * (bristles - 1);
        const int i = std::min(bristles - 2, int(k));
        const double r = reach[size_t(i)] + (reach[size_t(i) + 1] - reach[size_t(i)]) * (k - i);
        const double half = 0.16 * r * std::min(1.0, std::min(v - 0.02, 0.98 - v) * 14);
        for (int x = 0; x < w; ++x) {
            const double u = std::abs((x + 0.5) / w - 0.5);
            o[x] = uchar(255 * std::clamp((half - u) * 30.0 + 0.5, 0.0, 1.0));
        }
    }
    return img;
}

std::vector<BrushPreset> builtIns()
{
    std::vector<BrushPreset> v;
    auto put = [&v](const QString& group, BrushPreset p) {
        p.group = group;
        v.push_back(p);
    };
    const QString general = "General Brushes", dry = "Dry Media", oil = "Oil Paint", water = "Watercolor", fx = "Special Effects";
    for (int s : {1, 3, 5, 9, 13, 19})
        put(general, {QString("Hard Round %1").arg(s), {}, s, 100});
    for (int s : {5, 9, 13, 17, 21, 27, 35, 45, 65, 100, 200, 300})
        put(general, {QString("Soft Round %1").arg(s), {}, s, 0});
    {
        BrushPreset p{"Hard Round Pressure Size", {}, 30, 100, 0, 100, 10};
        p.dyn = dynamics([](BrushDynamics& d) { d.shapeOn = true; });
        p.pressureSize = true;
        put(general, p);
        p.name = "Hard Round Pressure Opacity";
        p.pressureSize = false;
        p.pressureOpacity = true;
        put(general, p);
        p.name = "Soft Round Pressure Opacity";
        p.hardness = 0;
        put(general, p);
    }
    put(general, {"Airbrush Soft", {}, 60, 0, 0, 100, 10});
    put(general, {"Calligraphy Flat", {}, 20, 100, 45, 25, 10});

    auto grain = [](BrushDynamics& d, const QString& pattern, int mode, int depth, int scale) {
        d.textureOn = true;
        d.pattern = std::max(0, Patterns::find({}, pattern));
        d.textureMode = mode;
        d.textureDepth = depth;
        d.textureScale = scale;
    };
    auto textured = [&](BrushPreset p, const QString& pattern, int mode, int depth, int scale, const std::function<void(BrushDynamics&)>& more) {
        p.dyn = dynamics([&](BrushDynamics& d) {
            grain(d, pattern, mode, depth, scale);
            more(d);
        });
        p.patternName = pattern;
        return p;
    };
    {
        BrushPreset pencil = textured({"Pencil", {}, 6, 70, 0, 100, 8}, "Sand", int(TipMix::Height), 70, 60, [](BrushDynamics& d) {
            d.shapeOn = d.transferOn = true;
            d.sizeJitter = 8;
            d.minDiameter = 40;
        });
        pencil.pressureSize = pencil.pressureOpacity = true;
        pencil.flow = 80;
        put(dry, pencil);
        BrushPreset charcoal = textured({"Charcoal", chalkTip(), 45, 100, 0, 60, 8}, "Clouds", int(TipMix::Height), 85, 35, [](BrushDynamics& d) {
            d.shapeOn = true;
            d.angleJitter = 12;
            d.sizeJitter = 10;
        });
        charcoal.pressureOpacity = true;
        put(dry, charcoal);
        put(dry, {"Chalk", chalkTip(), 40, 100, 0, 100, 25});
        put(dry, textured({"Pastel", chalkTip(), 60, 100, 0, 100, 6}, "Sand", int(TipMix::Subtract), 60, 180, [](BrushDynamics& d) {
            d.shapeOn = true;
            d.angleJitter = 100;
        }));
        put(dry, {"Dry Brush", dryTip(), 45, 100, 0, 100, 15});
    }

    auto oilBrush = [&](const QString& name, const QImage& tip, int size, int hardness, int bristles, int thick, int load, int mix, bool turns) {
        BrushPreset p{name, tip, size, hardness, 0, 100, 4};
        p.dyn = dynamics([&](BrushDynamics& d) {
            d.media = 1;
            d.oilBristles = bristles;
            d.oilThickness = thick;
            d.oilLoad = load;
            d.oilMix = mix;
            d.shapeOn = turns;
            d.angleControl = turns ? 6 : 0;
        });
        p.opacity = p.flow = 100;
        put(oil, p);
    };
    oilBrush("Oil Round", {}, 40, 85, 55, 50, 75, 35, false);
    oilBrush("Oil Flat", flatTip(26, 5, 0.35), 70, 100, 70, 60, 70, 35, true);
    oilBrush("Oil Bristle, Dry", flatTip(18, 11, 0.8), 80, 100, 100, 45, 22, 20, true);
    oilBrush("Oil Thick Impasto", flatTip(30, 7, 0.25), 60, 100, 85, 100, 100, 20, true);
    oilBrush("Oil Blender", {}, 70, 50, 45, 25, 100, 100, false);
    oilBrush("Palette Knife", flatTip(4, 3, 0.05), 90, 100, 15, 80, 60, 60, true);

    auto waterBrush = [&](const QString& name, const QImage& tip, int size, int hardness, int wetness, int pigment, int edges, int paper, int flow) {
        BrushPreset p{name, tip, size, hardness, 0, 100, 8};
        p.dyn = dynamics([&](BrushDynamics& d) {
            d.media = 2;
            d.waterWetness = wetness;
            d.waterPigment = pigment;
            d.waterEdges = edges;
            d.waterGrain = paper;
        });
        p.flow = flow;
        put(water, p);
    };
    waterBrush("Watercolor Round", {}, 50, 25, 45, 55, 70, 30, 40);
    waterBrush("Watercolor Wash", {}, 160, 10, 80, 35, 50, 25, 35);
    waterBrush("Watercolor Wet Bloom", {}, 110, 0, 100, 45, 90, 35, 25);
    waterBrush("Watercolor Detail", {}, 12, 70, 20, 80, 60, 15, 60);
    waterBrush("Watercolor Dry", dryTip(), 70, 100, 30, 70, 35, 90, 45);

    put(fx, {"Spatter", spatterTip(), 50, 100, 0, 100, 30});
    put(fx, {"Grass", grassTip(), 60, 100, 0, 100, 40});
    put(fx, {"Star", starTip(), 40, 100, 0, 100, 60});
    return v;
}

struct TipCache {
    QMutex lock;
    QCache<QString, QImage> tips{256 * 1024};  // KB
    QHash<QString, QImage> thumbs;             // small copies, kept
};
TipCache& tipCache()
{
    static TipCache c;
    return c;
}

constexpr int kThumb = 128; // longest side of the small copies next to the tips

QString thumbPath(const QString& tipFile) { return userDir() + "/thumbs/" + tipFile; }

QImage shrunk(const QImage& tip)
{
    if (std::max(tip.width(), tip.height()) <= kThumb)
        return tip;
    return tip.scaled(kThumb, kThumb, Qt::KeepAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_Grayscale8);
}

// Writes beside the target first, so two threads (or two copies of the program) never leave half a file.
bool savePng(const QImage& img, const QString& path)
{
    QTemporaryFile f(path + ".XXXXXX");
    f.setAutoRemove(false);
    if (!f.open())
        return false;
    const bool ok = img.save(&f, "PNG", 85); // light compression: big tips would take seconds otherwise
    f.close();
    if (ok && (QFile::exists(path) || QFile::rename(f.fileName(), path))) {
        QFile::remove(f.fileName());
        return true;
    }
    QFile::remove(f.fileName());
    return ok && QFile::exists(path);
}

QImage loadTip(const QString& file)
{
    if (file.isEmpty())
        return {};
    TipCache& c = tipCache();
    {
        QMutexLocker lock(&c.lock);
        if (const QImage* have = c.tips.object(file))
            return *have;
    }
    const QImage img = QImage(userDir() + "/" + file).convertToFormat(QImage::Format_Grayscale8);
    QMutexLocker lock(&c.lock);
    c.tips.insert(file, new QImage(img), int(std::max<qint64>(1, img.sizeInBytes() / 1024)));
    return img;
}

// A small copy of the tip, for lists and previews.
QImage smallTip(const BrushPreset& p)
{
    if (!p.tip.isNull())
        return shrunk(p.tip);
    if (p.tipFile.isEmpty())
        return {};
    TipCache& c = tipCache();
    {
        QMutexLocker lock(&c.lock);
        const auto it = c.thumbs.constFind(p.tipFile);
        if (it != c.thumbs.constEnd())
            return *it;
    }
    QImage t = QImage(thumbPath(p.tipFile)).convertToFormat(QImage::Format_Grayscale8);
    if (t.isNull()) { // brushes saved by older versions
        t = shrunk(QImage(userDir() + "/" + p.tipFile).convertToFormat(QImage::Format_Grayscale8));
        QDir().mkpath(userDir() + "/thumbs");
        if (!t.isNull())
            savePng(t, thumbPath(p.tipFile));
    }
    QMutexLocker lock(&c.lock);
    c.thumbs.insert(p.tipFile, t);
    return t;
}

QImage lightOnClear(const QImage& tip)
{
    QImage a(tip.size(), QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < tip.height(); ++y) {
        const uchar* s = tip.constScanLine(y);
        QRgb* o = reinterpret_cast<QRgb*>(a.scanLine(y));
        for (int x = 0; x < tip.width(); ++x) {
            const int v = s[x] * 230 / 255;
            o[x] = qRgba(v, v, v, s[x]);
        }
    }
    return a;
}

QJsonObject toJson(const BrushPreset& p)
{
    QJsonObject o{{"name", p.name}, {"size", p.size}, {"hardness", p.hardness}, {"angle", p.angle}, {"roundness", p.roundness},
                  {"spacing", p.spacing}};
    auto text = [&o](const char* key, const QString& v) { if (!v.isEmpty()) o[key] = v; };
    auto flag = [&o](const char* key, bool v) { if (v) o[key] = true; };
    text("group", p.group);
    text("tip", p.tipFile);
    text("dual", p.dualFile);
    text("patternId", p.patternId);
    text("patternName", p.patternName);
    flag("flipX", p.flipX);
    flag("flipY", p.flipY);
    flag("pressureSize", p.pressureSize);
    flag("pressureOpacity", p.pressureOpacity);
    if (p.opacity >= 0)
        o["opacity"] = p.opacity;
    if (p.flow >= 0)
        o["flow"] = p.flow;
    if (p.dyn)
        o["dyn"] = dynToJson(*p.dyn);
    return o;
}

BrushPreset fromJson(const QJsonObject& o)
{
    BrushPreset p;
    p.builtIn = false;
    p.name = o["name"].toString();
    p.size = o["size"].toInt(30);
    p.hardness = o["hardness"].toInt(100);
    p.angle = o["angle"].toInt();
    p.roundness = o["roundness"].toInt(100);
    p.spacing = o["spacing"].toInt(25);
    p.group = o["group"].toString("My Brushes");
    // Only plain file names: these lead to files being read and deleted.
    p.tipFile = QFileInfo(o["tip"].toString()).fileName();
    p.dualFile = QFileInfo(o["dual"].toString()).fileName();
    p.patternId = o["patternId"].toString();
    p.patternName = o["patternName"].toString();
    p.flipX = o["flipX"].toBool();
    p.flipY = o["flipY"].toBool();
    p.pressureSize = o["pressureSize"].toBool();
    p.pressureOpacity = o["pressureOpacity"].toBool();
    p.opacity = o["opacity"].toInt(-1);
    p.flow = o["flow"].toInt(-1);
    if (o.contains("dyn")) {
        auto d = std::make_shared<BrushDynamics>();
        dynFromJson(o["dyn"].toObject(), *d);
        p.dyn = d;
    }
    return p;
}

} // namespace

BrushLibrary* BrushLibrary::instance()
{
    static BrushLibrary* lib = new BrushLibrary;
    return lib;
}

BrushLibrary::BrushLibrary()
{
    m_presets = builtIns();
    QFile f(userDir() + "/brushes.json");
    if (!f.open(QIODevice::ReadOnly))
        return;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    for (const auto& v : doc.isArray() ? doc.array() : doc.object().value("brushes").toArray()) // a plain list before version 2
        m_presets.push_back(fromJson(v.toObject()));
}

QStringList BrushLibrary::groups() const
{
    QStringList l;
    for (const BrushPreset& p : m_presets)
        if (!l.contains(p.group))
            l << p.group;
    return l;
}

QString BrushLibrary::storeTip(const QImage& tip)
{
    if (tip.isNull())
        return {};
    const QImage img = tip.convertToFormat(QImage::Format_Grayscale8);
    QCryptographicHash h(QCryptographicHash::Sha1);
    h.addData(QByteArray::number(img.width()) + "x" + QByteArray::number(img.height()));
    for (int y = 0; y < img.height(); ++y)
        h.addData(QByteArray::fromRawData(reinterpret_cast<const char*>(img.constScanLine(y)), img.width()));
    const QString file = QString::fromLatin1(h.result().toHex().left(24)) + ".png";
    QDir().mkpath(userDir() + "/thumbs");
    if (!QFile::exists(thumbPath(file)))
        savePng(shrunk(img), thumbPath(file));
    if (!QFile::exists(userDir() + "/" + file) && !savePng(img, userDir() + "/" + file))
        return {};
    return file;
}

void BrushLibrary::saveUser()
{
    QDir().mkpath(userDir());
    QJsonArray arr;
    QSet<QString> used;
    for (BrushPreset& p : m_presets) {
        if (p.builtIn)
            continue;
        if (p.tipFile.isEmpty() && !p.tip.isNull()) {
            p.tipFile = storeTip(p.tip);
            if (!p.tipFile.isEmpty())
                p.tip = QImage();
        }
        used << p.tipFile << p.dualFile;
        arr.append(toJson(p));
    }
    QSaveFile f(userDir() + "/brushes.json");
    if (f.open(QIODevice::WriteOnly)) {
        f.write(QJsonDocument(QJsonObject{{"version", 2}, {"brushes", arr}}).toJson(QJsonDocument::Compact));
        if (f.commit()) // tips no brush uses any more
            for (const QString& file : QDir(userDir()).entryList({"*.png"}, QDir::Files))
                if (!used.contains(file)) {
                    QFile::remove(userDir() + "/" + file);
                    QFile::remove(thumbPath(file));
                }
    }
    emit changed();
}

int BrushLibrary::add(const BrushPreset& p)
{
    BrushPreset c = p;
    c.builtIn = false;
    if (c.group.isEmpty())
        c.group = "My Brushes";
    m_presets.push_back(c);
    saveUser();
    return int(m_presets.size()) - 1;
}

void BrushLibrary::add(const std::vector<BrushPreset>& list)
{
    if (list.empty())
        return;
    for (BrushPreset p : list) {
        p.builtIn = false;
        m_presets.push_back(p);
    }
    saveUser();
}

void BrushLibrary::remove(int index)
{
    if (index < 0 || index >= int(m_presets.size()) || m_presets[size_t(index)].builtIn)
        return;
    m_presets.erase(m_presets.begin() + index);
    saveUser();
}

void BrushLibrary::removeGroup(const QString& group)
{
    m_presets.erase(std::remove_if(m_presets.begin(), m_presets.end(),
                                   [&](const BrushPreset& p) { return !p.builtIn && p.group == group; }), m_presets.end());
    saveUser();
}

void BrushLibrary::rename(int index, const QString& name)
{
    if (index < 0 || index >= int(m_presets.size()) || m_presets[size_t(index)].builtIn)
        return;
    m_presets[size_t(index)].name = name;
    saveUser();
}

void BrushLibrary::renameGroup(const QString& group, const QString& name)
{
    for (BrushPreset& p : m_presets)
        if (!p.builtIn && p.group == group)
            p.group = name;
    saveUser();
}

void BrushLibrary::setGroup(int index, const QString& group)
{
    if (index < 0 || index >= int(m_presets.size()) || m_presets[size_t(index)].builtIn)
        return;
    m_presets[size_t(index)].group = group;
    saveUser();
}

int BrushLibrary::importAbr(const QString& path, QString* error)
{
    std::vector<Psd::PatternTile> patterns;
    const std::vector<BrushPreset> found = PsPresets::readBrushes(path, &patterns, error);
    for (const auto& t : patterns)
        Patterns::add(t.name, t.image, t.id);
    add(found);
    return int(found.size());
}

QImage BrushLibrary::tip(const BrushPreset& p)
{
    return !p.tip.isNull() ? p.tip : loadTip(p.tipFile);
}

void BrushLibrary::apply(const BrushPreset& p, ToolSettings& s, BrushParams* params)
{
    s.tip.sampled = tip(p);
    s.tip.name = p.name;
    s.tip.angle = p.angle;
    s.tip.roundness = p.roundness;
    s.tip.spacing = p.spacing;
    s.tip.flipX = p.flipX;
    s.tip.flipY = p.flipY;
    // How the stroke is smoothed belongs to the hand, not to the brush.
    const BrushDynamics old = s.dyn;
    BrushDynamics d = p.dyn ? *p.dyn : BrushDynamics();
    d.smoothingOn = old.smoothingOn;
    d.smoothing = old.smoothing;
    d.pulledString = old.pulledString;
    d.catchUp = old.catchUp;
    d.smoothZoom = old.smoothZoom;
    if (d.dualOn && !p.dualFile.isEmpty())
        d.dualTip = loadTip(p.dualFile);
    if (d.textureOn) {
        const int at = Patterns::find(p.patternId, p.patternName);
        if (at >= 0)
            d.pattern = at;
    } else {
        d.pattern = old.pattern;
    }
    s.dyn = d;
    // Settings a preset brings along last until a preset without them is picked.
    auto lend = [](auto& value, int& before, bool has, int wanted) {
        if (has) {
            if (before < 0)
                before = int(value);
            value = std::decay_t<decltype(value)>(wanted);
        } else if (before >= 0) {
            value = std::decay_t<decltype(value)>(before);
            before = -1;
        }
    };
    lend(s.pressureSize, s.beforePreset.pressureSize, p.pressureSize, 1);
    lend(s.pressureOpacity, s.beforePreset.pressureOpacity, p.pressureOpacity, 1);
    if (params) {
        params->size = p.size;
        params->hardness = p.hardness;
        lend(params->opacity, s.beforePreset.opacity, p.opacity >= 0, p.opacity);
        lend(params->flow, s.beforePreset.flow, p.flow >= 0, p.flow);
    }
}

BrushPreset BrushLibrary::capture(const QString& name, const ToolSettings& s, const BrushParams* params)
{
    BrushPreset p;
    p.name = name;
    p.builtIn = false;
    p.tip = s.tip.sampled;
    p.size = params ? params->size : 30;
    p.hardness = params ? params->hardness : 100;
    p.angle = s.tip.angle;
    p.roundness = s.tip.roundness;
    p.spacing = s.tip.spacing;
    p.flipX = s.tip.flipX;
    p.flipY = s.tip.flipY;
    p.pressureSize = s.pressureSize;
    p.pressureOpacity = s.pressureOpacity;
    if (params && params->flow < 100)
        p.flow = params->flow;
    auto d = std::make_shared<BrushDynamics>(s.dyn);
    if (d->dualOn)
        p.dualFile = storeTip(d->dualTip);
    if (d->textureOn) {
        p.patternId = Patterns::at(d->pattern).id;
        p.patternName = Patterns::at(d->pattern).name;
    }
    d->dualTip = QImage();
    p.dyn = d;
    return p;
}

QImage BrushLibrary::thumbnail(const BrushPreset& p, int size)
{
    QImage img(size, size, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    QPainter g(&img);
    g.setRenderHint(QPainter::Antialiasing);
    g.setRenderHint(QPainter::SmoothPixmapTransform);
    const QImage tip = smallTip(p);
    if (tip.isNull()) {
        const double r = std::clamp(p.size / 2.0, 1.5, size / 2.0 - 2);
        QRadialGradient grad(QPointF(size / 2.0, size / 2.0), r);
        grad.setColorAt(0, QColor(230, 230, 230));
        grad.setColorAt(std::clamp(p.hardness / 100.0, 0.0, 0.99), QColor(230, 230, 230));
        grad.setColorAt(1, QColor(230, 230, 230, 0));
        g.translate(size / 2.0, size / 2.0);
        g.rotate(-p.angle);
        g.scale(1, p.roundness / 100.0);
        g.translate(-size / 2.0, -size / 2.0);
        g.setPen(Qt::NoPen);
        g.setBrush(grad);
        g.drawEllipse(QPointF(size / 2.0, size / 2.0), r, r);
    } else {
        const QImage a = lightOnClear(tip.scaled(size - 4, size - 4, Qt::KeepAspectRatio, Qt::SmoothTransformation)
                                          .convertToFormat(QImage::Format_Grayscale8));
        g.drawImage((size - a.width()) / 2, (size - a.height()) / 2, a);
    }
    return img;
}

QImage BrushLibrary::strokePreview(const BrushPreset& p, const QSize& size)
{
    return strokePreview(smallTip(p), p, size);
}

// An approximation of the real engine: an S-shaped stroke that swells and thins like a pen stroke would.
QImage BrushLibrary::strokePreview(const QImage& tip, const BrushPreset& p, const QSize& size)
{
    const int w = size.width(), h = size.height();
    QImage img(size, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    static const BrushDynamics plain;
    const BrushDynamics& dyn = p.dyn ? *p.dyn : plain;
    QPainter g(&img);
    g.setRenderHint(QPainter::Antialiasing);
    g.setRenderHint(QPainter::SmoothPixmapTransform);
    const double base = std::clamp(double(p.size), 2.0, h * 0.62) / 2.0;
    QRandomGenerator rng(42);
    auto rnd = [&rng] { return rng.generateDouble(); };
    QImage dab;
    if (!tip.isNull()) {
        const int side = std::max(2, int(std::ceil(base * 2)));
        dab = lightOnClear(tip.scaled(side, side, Qt::KeepAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_Grayscale8));
    }
    const double margin = std::min(w * 0.12, base + 6.0), length = std::max(1.0, w - 2 * margin);
    const double spacing = std::max(0.8, base * 2 * std::clamp(p.spacing, 2, 1000) / 100.0);
    const double swing = std::max(0.0, (h / 2.0 - base - 2) * 0.75);
    auto at = [&](double t) { return QPointF(margin + t * length, h / 2.0 - std::sin(t * 6.2832) * swing); };
    double strength = 0.9;
    if (dyn.media == 2)
        strength = 0.25;
    else if (p.flow >= 0)
        strength *= std::clamp(p.flow / 100.0, 0.15, 1.0);
    double t = 0, step = 0;
    for (int i = 0; t <= 1.0; ++i, t += step) {
        const double pressure = std::pow(std::sin(std::clamp(t, 0.02, 0.98) * 3.14159), 0.7);
        // The dabs sit closer together where the stroke is thin, as they do on the canvas.
        step = std::max(0.8, spacing * (p.pressureSize ? std::max(0.08, pressure) : 1.0)) / length;
        const double fade = std::max(0.0, 1.0 - double(i) / std::max(1, dyn.fadeSteps));
        auto control = [&](int c) { return c == 1 ? pressure : c == 2 ? fade : 1.0; };
        double r = base, angle = p.angle, round = p.roundness;
        const QPointF here = at(t);
        if (p.pressureSize)
            r *= std::max({0.08, pressure, dyn.shapeOn ? dyn.minDiameter / 100.0 : 0.0});
        if (dyn.shapeOn) {
            if (dyn.sizeControl >= 2)
                r *= std::max(dyn.minDiameter / 100.0, control(dyn.sizeControl));
            r *= std::max(dyn.minDiameter / 100.0, 1.0 - dyn.sizeJitter / 100.0 * rnd());
            angle += (rnd() * 2 - 1) * dyn.angleJitter * 1.8;
            if (dyn.angleControl == 6)
                angle += QLineF(at(t - 0.01), at(t + 0.01)).angle();
            round = std::max(double(dyn.minRoundness), round * (1.0 - dyn.roundnessJitter / 100.0 * rnd()));
        }
        const int count = dyn.scatterOn ? std::clamp(int(std::lround(dyn.count * (1.0 - dyn.countJitter / 100.0 * rnd()))), 1, 16) : 1;
        for (int k = 0; k < count; ++k) {
            QPointF c = here;
            if (dyn.scatterOn) {
                const double amount = std::min(h * 0.45, dyn.scatter / 100.0 * r * 2);
                c += QPointF(dyn.bothAxes ? (rnd() * 2 - 1) * amount : 0, (rnd() * 2 - 1) * amount);
            }
            double alpha = strength * (p.pressureOpacity ? pressure : 1.0);
            if (dyn.transferOn) {
                alpha *= std::max(dyn.minOpacity / 100.0, control(dyn.opacityControl)) * std::max(dyn.minFlow / 100.0, control(dyn.flowControl));
                alpha *= 1.0 - (dyn.opacityJitter + dyn.flowJitter) / 200.0 * rnd();
            }
            QColor col(230, 230, 230);
            if (dyn.colorOn && dyn.hueJitter > 0)
                col = QColor::fromHsvF(float(rnd() * dyn.hueJitter / 100.0), 0.6f * dyn.hueJitter / 100.f, 0.9f);
            g.save();
            g.translate(c);
            g.rotate(-angle);
            g.scale(p.flipX ? -1 : 1, (p.flipY ? -1 : 1) * std::max(1.0, round) / 100.0);
            g.setOpacity(std::clamp(alpha, 0.0, 1.0));
            if (!dab.isNull()) {
                const double k2 = r * 2 / std::max(dab.width(), dab.height());
                const QSizeF s = QSizeF(dab.size()) * k2;
                g.drawImage(QRectF(QPointF(-s.width() / 2, -s.height() / 2), s), dab);
            } else {
                QRadialGradient grad(QPointF(0, 0), std::max(0.6, r));
                const double inner = std::clamp(p.hardness / 100.0, 0.0, 0.98);
                grad.setColorAt(0, col);
                grad.setColorAt(inner, col);
                grad.setColorAt(inner + (1 - inner) * 0.5, QColor(col.red(), col.green(), col.blue(), 128));
                grad.setColorAt(1, QColor(col.red(), col.green(), col.blue(), 0));
                g.setPen(Qt::NoPen);
                g.setBrush(grad);
                g.drawEllipse(QPointF(0, 0), std::max(0.6, r), std::max(0.6, r));
            }
            g.restore();
        }
    }
    g.end();
    const int tile = dyn.textureOn ? std::max(dyn.pattern, 0) : -1;
    if (tile >= 0 || dyn.dualOn || dyn.media) {
        // Texture, second tip and bristles only as a hint of what they do to the stroke.
        for (int y = 0; y < h; ++y) {
            QRgb* o = reinterpret_cast<QRgb*>(img.scanLine(y));
            const double streak = dyn.media == 1 ? dyn.oilBristles / 100.0 * ((y * 7919 % 13) / 13.0) * 0.7 : 0.0;
            for (int x = 0; x < w; ++x) {
                const int a = qAlpha(o[x]);
                if (!a)
                    continue;
                double k = 1.0 - streak * (0.4 + 0.6 * x / w);
                if (tile >= 0) {
                    double t = Patterns::grayAt(tile, x * 2, y * 2, std::max(20, dyn.textureScale) / 100.0);
                    if (dyn.textureInvert)
                        t = 1 - t;
                    k *= 1.0 - dyn.textureDepth / 100.0 * (1.0 - t);
                }
                quint32 speck = quint32(x / 2) * 374761393u + quint32(y / 2) * 668265263u;
                speck = (speck ^ (speck >> 13)) * 1274126177u;
                if (dyn.dualOn && ((speck >> 16) & 255) < 110)
                    k *= 0.3;
                if (dyn.media == 2 && a < 110)
                    k *= 1.0 + dyn.waterEdges / 100.0 * 1.2;
                auto c = [k](int v) { return std::clamp(int(v * k), 0, 255); };
                o[x] = qRgba(c(qRed(o[x])), c(qGreen(o[x])), c(qBlue(o[x])), c(a));
            }
        }
    }
    return img;
}
