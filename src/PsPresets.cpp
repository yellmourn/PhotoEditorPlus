#include "PsPresets.h"

#include "AtnImport.h"
#include "GradientLibrary.h"
#include "LayerStyle.h"
#include "Patterns.h"
#include "PsdDescriptor.h"
#include "SwatchLibrary.h"
#include "VectorPath.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QStandardPaths>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
#include <thread>

namespace {

// A growing position in a block of big-endian data.
struct Reader {
    const QByteArray& d;
    qint64 pos = 0;
    bool ok = true;
    bool need(qint64 n)
    {
        if (n < 0 || pos + n > d.size())
            ok = false;
        return ok;
    }
    quint8 u8() { return need(1) ? quint8(d[pos++]) : 0; }
    quint16 u16()
    {
        if (!need(2))
            return 0;
        pos += 2;
        return qFromBigEndian<quint16>(reinterpret_cast<const uchar*>(d.constData() + pos - 2));
    }
    quint32 u32()
    {
        if (!need(4))
            return 0;
        pos += 4;
        return qFromBigEndian<quint32>(reinterpret_cast<const uchar*>(d.constData() + pos - 4));
    }
};

QImage readTip(Reader& r)
{
    const qint32 top = qint32(r.u32()), left = qint32(r.u32()), bottom = qint32(r.u32()), right = qint32(r.u32());
    const int depth = r.u16();
    const bool rle = r.u8() != 0;
    const qint64 w = qint64(right) - left, h = qint64(bottom) - top;
    if (!r.ok || w <= 0 || h <= 0 || w > 10000 || h > 10000 || (depth != 8 && depth != 16))
        return {};
    const int bytes = depth / 8;
    const qint64 rowBytes = w * bytes;
    QByteArray data;
    if (!rle) {
        if (!r.need(rowBytes * h))
            return {};
        data = QByteArray::fromRawData(r.d.constData() + r.pos, rowBytes * h);
    } else {
        data = QByteArray(rowBytes * h, 0);
        std::vector<int> lens;
        for (int y = 0; y < h; ++y)
            lens.push_back(r.u16());
        for (int y = 0; y < h; ++y) {
            if (!r.need(lens[size_t(y)]))
                return {};
            const char* s = r.d.constData() + r.pos;
            const char* const end = s + lens[size_t(y)];
            char* o = data.data() + y * rowBytes;
            char* const oEnd = o + rowBytes;
            while (s < end && o < oEnd) {
                const int n = qint8(*s++);
                if (n >= 0) {
                    const qint64 c = std::min<qint64>({n + 1, end - s, oEnd - o});
                    std::copy(s, s + c, o);
                    s += n + 1;
                    o += c;
                } else if (n != -128 && s < end) {
                    const qint64 c = std::min<qint64>(1 - n, oEnd - o);
                    std::fill(o, o + c, *s++);
                    o += c;
                }
            }
            r.pos += lens[size_t(y)];
        }
    }
    QImage img(int(w), int(h), QImage::Format_Grayscale8);
    for (int y = 0; y < h; ++y) {
        uchar* o = img.scanLine(y);
        const uchar* s = reinterpret_cast<const uchar*>(data.constData()) + y * rowBytes;
        for (int x = 0; x < w; ++x)
            o[x] = s[x * bytes]; // the high byte of 16-bit tips
    }
    return img;
}

int number(const QVariantMap& m, const char* key, int def, int lo, int hi)
{
    return m.contains(key) ? std::clamp(int(std::lround(m.value(key).toDouble())), lo, hi) : def;
}

// "Control" menus: the numbers in the files (0 off, 1 fade, 2 pen pressure, 3 pen tilt, 4 wheel) as ours.
int control(const QVariantMap& vary)
{
    switch (vary.value("bVTy").toInt()) {
    case 1: return 2;
    case 2: return 1;
    case 3: return 3;
    case 4: return 4;
    default: return 0;
    }
}
int jitter(const QVariantMap& vary) { return number(vary, "jitter", 0, 0, 1000); }

int tipMix(const QString& mode)
{
    static const QHash<QString, TipMix> modes{
        {"Mltp", TipMix::Multiply}, {"Sbtr", TipMix::Subtract}, {"blendSubtraction", TipMix::Subtract}, {"Drkn", TipMix::Darken},
        {"Ovrl", TipMix::Overlay}, {"CDdg", TipMix::ColorDodge}, {"CBrn", TipMix::ColorBurn}, {"linearBurn", TipMix::LinearBurn},
        {"hardMix", TipMix::HardMix}, {"linearHeight", TipMix::LinearHeight}, {"Hght", TipMix::Height}};
    return int(modes.value(mode, TipMix::Multiply));
}

struct BrushTipInfo {
    int size = 30, hardness = 100, angle = 0, roundness = 100, spacing = 25;
    bool flipX = false, flipY = false;
    QString sample;
};

BrushTipInfo tipInfo(const QVariantMap& b)
{
    BrushTipInfo t;
    t.size = number(b, "Dmtr", 30, 1, 5000);
    t.hardness = number(b, "Hrdn", 100, 0, 100);
    t.angle = number(b, "Angl", 0, -360, 360);
    if (t.angle > 180)
        t.angle -= 360;
    if (t.angle < -180)
        t.angle += 360;
    t.roundness = number(b, "Rndn", 100, 1, 100);
    t.spacing = b.contains("Intr") && !b.value("Intr").toBool() ? 5 : number(b, "Spcn", 25, 1, 1000);
    t.flipX = b.value("flipX").toBool();
    t.flipY = b.value("flipY").toBool();
    t.sample = b.value("sampledData").toString();
    return t;
}

BrushPreset brushFrom(const QVariantMap& b, const QHash<QString, QString>& tips)
{
    BrushPreset p;
    p.builtIn = false;
    p.name = PsPresets::plainName(b.value("Nm  ").toString());
    const BrushTipInfo t = tipInfo(b.value("Brsh").toMap());
    p.size = t.size;
    p.hardness = t.hardness;
    p.angle = t.angle;
    p.roundness = t.roundness;
    p.spacing = t.spacing;
    p.flipX = t.flipX;
    p.flipY = t.flipY;
    p.tipFile = tips.value(t.sample);

    BrushDynamics d;
    d.minRoundness = 1;
    const QVariantMap shape = b.value("Brsh").toMap();
    if (shape.value("_class").toString() == "dBrush") {
        // Bristle tips: our bristles, without the oil paint's thickness and mixing.
        d.media = 1;
        d.oilThickness = d.oilMix = 0;
        d.oilLoad = 100;
        d.oilBristles = std::clamp(100 - int(shape.value("Dnst").toDouble() * 100), 20, 95);
        if (shape.value("Shp ").toInt() >= 5) // the flat ones
            p.roundness = 30;
        p.hardness = 90;
    } else if (shape.value("_class").toString() == "dTips") {
        // Chalk and airbrush tips that wear down there: a plain round tip here.
        p.hardness = number(shape, "dtipsHardness", 100, 0, 100);
        d.noise = shape.value("dtipsAirbrushGranularity").toDouble() > 30;
    }
    if (b.value("useTipDynamics").toBool()) {
        const QVariantMap size = b.value("szVr").toMap(), angle = b.value("angleDynamics").toMap(), round = b.value("roundnessDynamics").toMap();
        d.shapeOn = true;
        d.sizeJitter = std::min(100, jitter(size));
        d.sizeControl = control(size);
        d.minDiameter = number(b, "minimumDiameter", 0, 0, 100);
        d.angleJitter = std::min(100, jitter(angle));
        const int turn = angle.value("bVTy").toInt(); // 5 initial direction, 6 direction, 7 and 8 rotation
        d.angleControl = turn == 5 || turn == 6 ? turn : turn == 7 || turn == 8 ? 4 : turn == 4 ? 0 : control(angle);
        d.roundnessJitter = std::min(100, jitter(round));
        const int tiltRound = round.value("bVTy").toInt();
        d.roundnessControl = tiltRound >= 7 ? 5 : control(round);
        d.minRoundness = number(b, "minimumRoundness", 25, 1, 100);
        d.flipXJitter = b.value("flipX").toBool();
        d.flipYJitter = b.value("flipY").toBool();
        for (const QVariantMap& v : {size, angle, round})
            if (v.value("bVTy").toInt() == 1)
                d.fadeSteps = number(v, "fStp", 25, 1, 9999);
        p.pressureSize = d.sizeControl == 1;
    }
    if (b.value("useScatter").toBool()) {
        const QVariantMap scatter = b.value("scatterDynamics").toMap(), count = b.value("countDynamics").toMap();
        d.scatterOn = true;
        d.scatter = std::min(1000, jitter(scatter));
        d.scatterControl = control(scatter);
        d.bothAxes = b.value("bothAxes").toBool();
        d.count = number(b, "Cnt ", 1, 1, 16);
        d.countJitter = std::min(100, jitter(count));
        d.countControl = control(count);
    }
    if (b.value("useTexture").toBool()) {
        const QVariantMap depth = b.value("textureDepthDynamics").toMap();
        d.textureOn = true;
        p.patternId = b.value("Txtr").toMap().value("Idnt").toString();
        p.patternName = PsPresets::plainName(b.value("Txtr").toMap().value("Nm  ").toString());
        d.textureInvert = b.value("InvT").toBool();
        d.textureScale = number(b, "textureScale", 100, 1, 1000);
        d.textureBrightness = number(b, "textureBrightness", 0, -150, 150);
        d.textureContrast = number(b, "textureContrast", 0, -50, 100);
        d.textureEachTip = b.value("TxtC").toBool();
        d.textureMode = tipMix(b.value("textureBlendMode").toString());
        d.textureDepth = number(b, "textureDepth", 100, 0, 100);
        d.textureMinDepth = number(b, "minimumDepth", 0, 0, 100);
        d.textureDepthJitter = std::min(100, jitter(depth));
        d.textureDepthControl = control(depth);
    }
    const QVariantMap dual = b.value("dualBrush").toMap();
    if (dual.value("useDualBrush").toBool()) {
        const BrushTipInfo t2 = tipInfo(dual.value("Brsh").toMap());
        d.dualOn = true;
        d.dualSize = std::clamp(int(std::lround(100.0 * t2.size / std::max(1, p.size))), 1, 1000);
        d.dualHardness = t2.hardness;
        d.dualAngle = t2.angle;
        d.dualRoundness = t2.roundness;
        d.dualSpacing = number(dual, "Spcn", t2.spacing, 1, 1000);
        d.dualMode = tipMix(dual.value("BlnM").toString());
        if (dual.value("useScatter").toBool()) {
            d.dualScatter = std::min(1000, jitter(dual.value("scatterDynamics").toMap()));
            d.dualCount = number(dual, "Cnt ", 1, 1, 16);
            d.dualBothAxes = dual.value("bothAxes").toBool();
        }
        p.dualFile = tips.value(t2.sample);
    }
    if (b.value("useColorDynamics").toBool()) {
        const QVariantMap mix = b.value("clVr").toMap();
        d.colorOn = true;
        d.fgBgJitter = std::min(100, jitter(mix));
        d.fgBgControl = control(mix);
        d.hueJitter = number(b, "H   ", 0, 0, 100);
        d.satJitter = number(b, "Strt", 0, 0, 100);
        d.brightJitter = number(b, "Brgh", 0, 0, 100);
        d.purity = number(b, "purity", 0, -100, 100);
        d.colorPerTip = !b.contains("colorDynamicsPerTip") || b.value("colorDynamicsPerTip").toBool();
    }
    if (b.value("usePaintDynamics").toBool()) {
        const QVariantMap opacity = b.value("opVr").toMap(), flow = b.value("prVr").toMap();
        d.transferOn = true;
        d.opacityJitter = std::min(100, jitter(opacity));
        d.opacityControl = control(opacity);
        d.minOpacity = number(opacity, "Mnm ", 0, 0, 100);
        d.flowJitter = std::min(100, jitter(flow));
        d.flowControl = control(flow);
        d.minFlow = number(flow, "Mnm ", 0, 0, 100);
    }
    d.wetEdges = b.value("Wtdg").toBool();
    d.noise = d.noise || b.value("Nose").toBool();
    d.buildup = b.value("Rpt ").toBool();
    if (dynToJson(d) != dynToJson([] { BrushDynamics plain; plain.minRoundness = 1; return plain; }()))
        p.dyn = std::make_shared<const BrushDynamics>(d);
    const QVariantMap tool = b.value("toolOptions").toMap();
    if (tool.contains("Opct"))
        p.opacity = number(tool, "Opct", 100, 1, 100);
    if (tool.contains("flow"))
        p.flow = number(tool, "flow", 100, 1, 100);
    return p;
}

QByteArray readAll(const QString& file, QString* why)
{
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly)) {
        if (why)
            *why = "The file can't be opened. " + f.errorString();
        return {};
    }
    return f.readAll();
}

} // namespace

namespace PsPresets {

QString plainName(const QString& name)
{
    return name.startsWith("$$$/") && name.contains('=') ? name.section('=', -1) : name;
}

std::vector<BrushPreset> readBrushes(const QString& file, std::vector<Psd::PatternTile>* patterns, QString* why, const Progress& progress)
{
    std::vector<BrushPreset> found;
    const QByteArray data = readAll(file, why);
    if (data.isEmpty())
        return found;
    const QString base = QFileInfo(file).completeBaseName();
    Reader r{data};
    const int version = r.u16();
    if (version == 1 || version == 2) {
        const int count = r.u16();
        for (int i = 0; i < count && r.ok; ++i) {
            const int type = r.u16();
            const qint64 next = r.pos + 4 + r.u32();
            BrushPreset p;
            p.builtIn = false;
            p.group = base;
            p.name = QString("%1 %2").arg(base).arg(i + 1);
            r.u32();
            p.spacing = std::clamp(int(r.u16()), 1, 1000);
            if (type == 1) {
                p.size = std::clamp(int(r.u16()), 1, 5000);
                p.roundness = std::clamp(int(r.u16()), 1, 100);
                p.angle = std::clamp(int(qint16(r.u16())), -180, 180);
                p.hardness = std::clamp(int(r.u16()), 0, 100);
                if (r.ok)
                    found.push_back(p);
            } else if (type == 2) {
                if (version == 2) {
                    const quint32 len = r.u32();
                    QString name;
                    for (quint32 k = 0; k < len && r.ok && len < 4096; ++k)
                        if (const quint16 c = r.u16())
                            name += QChar(c);
                    if (!name.isEmpty())
                        p.name = plainName(name);
                }
                r.u8(); // smoothing
                r.pos += 8;
                const QImage tip = readTip(r);
                if (!tip.isNull()) {
                    p.size = std::max(tip.width(), tip.height());
                    p.tipFile = BrushLibrary::storeTip(tip);
                    found.push_back(p);
                }
            }
            r.pos = next;
            r.ok = next <= data.size();
        }
        if (found.empty() && why)
            *why = "No brushes were found in the file.";
        return found;
    }
    if (version < 6 || version > 10) {
        if (why)
            *why = QString("This isn't a brush file this program can read (version %1).").arg(version);
        return found;
    }
    const int sub = r.u16();
    struct Sample {
        QString id;
        qint64 at;
    };
    std::vector<Sample> samples;
    QByteArray desc, order;
    while (r.pos + 12 <= data.size()) {
        if (data.mid(r.pos, 4) != "8BIM")
            break;
        const QByteArray key = data.mid(r.pos + 4, 4);
        r.pos += 8;
        const qint64 len = r.u32(), start = r.pos, end = std::min<qint64>(start + len, data.size());
        if (key == "samp") {
            while (r.pos + 4 < end) {
                const qint64 size = r.u32(), at = r.pos;
                if (size <= 0)
                    break;
                const int idLen = uchar(data[at]);
                samples.push_back({QString::fromLatin1(data.mid(at + 1, idLen)), at + (sub == 1 ? 47 : 301)});
                r.pos = at + (size + 3) / 4 * 4;
            }
        } else if (key == "patt" && patterns) {
            for (Psd::PatternTile& t : Psd::readPatternTiles(QByteArray::fromRawData(data.constData() + start, end - start)))
                patterns->push_back({t.id, plainName(t.name), t.image});
        } else if (key == "desc") {
            desc = data.mid(start, end - start);
        } else if (key == "phry") {
            order = data.mid(start, end - start);
        }
        r.pos = start + (len + 3) / 4 * 4;
    }

    // The tips are big: decode and store them on several cores, and let go of each one right away.
    QHash<QString, QString> tips;
    QHash<QString, int> tipSizes;
    std::mutex lock;
    std::atomic<size_t> nextSample{0};
    std::atomic<bool> stop{false};
    auto work = [&](bool mainWorker) {
        for (;;) {
            const size_t i = nextSample.fetch_add(1);
            if (i >= samples.size() || stop)
                return;
            Reader sr{data, samples[i].at};
            const QImage tip = readTip(sr);
            const QString stored = BrushLibrary::storeTip(tip);
            {
                std::lock_guard g(lock);
                if (!stored.isEmpty()) {
                    tips.insert(samples[i].id, stored);
                    tipSizes.insert(samples[i].id, std::max(tip.width(), tip.height()));
                }
            }
            if (mainWorker && progress && !progress(double(i) / double(samples.size()), "Reading brushes"))
                stop = true;
        }
    };
    std::vector<std::thread> pool;
    for (unsigned i = 1; i < std::clamp(std::thread::hardware_concurrency(), 1u, 8u); ++i)
        pool.emplace_back(work, false);
    work(true);
    for (std::thread& t : pool)
        t.join();
    if (stop)
        return {};

    // Settings and names, and the folders they were arranged in.
    QVariantList list;
    if (desc.size() > 4) {
        PsdDescReader dr{desc, 4};
        list = dr.descriptor().value("Brsh").toList();
    }
    QStringList folders;
    if (order.size() > 4) {
        PsdDescReader dr{order, 4};
        const QVariantList items = dr.descriptor().value("hierarchy").toList();
        QStringList open;
        for (const QVariant& v : items) {
            const QVariantMap m = v.toMap();
            const QString cls = m.value("_class").toString();
            if (cls == "Grup")
                open << plainName(m.value("Nm  ").toString());
            else if (cls == "groupEnd" && !open.isEmpty())
                open.removeLast();
            else if (cls == "preset")
                folders << open.join(" / ");
        }
    }
    int n = 0;
    for (const QVariant& v : list) {
        BrushPreset p = brushFrom(v.toMap(), tips);
        const QString folder = folders.size() == list.size() ? folders[n] : QString();
        ++n;
        p.group = !folder.isEmpty() ? folder : base == "Brushes" ? QString("Imported Brushes") : base;
        if (p.name.isEmpty())
            p.name = QString("%1 %2").arg(base).arg(n);
        if (p.tipFile.isEmpty() && !v.toMap().value("Brsh").toMap().value("sampledData").toString().isEmpty())
            continue; // its picture is damaged or missing
        found.push_back(p);
    }
    if (list.isEmpty())
        for (const Sample& s : samples) { // only tips, no settings
            if (!tips.contains(s.id))
                continue;
            BrushPreset p;
            p.builtIn = false;
            p.group = base;
            p.name = QString("%1 %2").arg(base).arg(++n);
            p.size = tipSizes.value(s.id);
            p.tipFile = tips.value(s.id);
            found.push_back(p);
        }
    if (found.empty() && why)
        *why = "No brushes were found in the file.";
    return found;
}

std::vector<Psd::PatternTile> readPatterns(const QByteArray& data, QString* why)
{
    std::vector<Psd::PatternTile> v;
    if (data.left(4) == "8BPT")
        v = Psd::readPatternTiles(data.mid(10), false); // signature, version, count
    if (v.empty() && why)
        *why = "No patterns could be read from the file.";
    for (Psd::PatternTile& t : v)
        t.name = plainName(t.name);
    return v;
}

std::vector<StylePreset> readStyles(const QByteArray& data, std::vector<Psd::PatternTile>* patterns, QString* why)
{
    std::vector<StylePreset> v;
    Reader r{data, 6}; // version, "8BSL"
    if (data.mid(2, 4) != "8BSL") {
        if (why)
            *why = "This isn't a layer styles file.";
        return v;
    }
    r.u16();
    const quint32 patternBytes = r.u32();
    QHash<QString, QImage> tiles;
    if (r.need(patternBytes)) {
        for (Psd::PatternTile& t : Psd::readPatternTiles(data.mid(r.pos, patternBytes))) {
            tiles.insert("id:" + t.id, t.image);
            tiles.insert("name:" + t.name, t.image);
            if (patterns)
                patterns->push_back({t.id, plainName(t.name), t.image});
        }
        r.pos += patternBytes;
    }
    auto tile = [&tiles](const QString& id, const QString& name) {
        const QImage img = tiles.value("id:" + id);
        if (!img.isNull())
            return img;
        const int have = Patterns::find(id, plainName(name));
        return have >= 0 ? Patterns::at(have).image : tiles.value("name:" + name);
    };
    const quint32 count = r.u32();
    for (quint32 i = 0; i < count && r.ok; ++i) {
        const qint64 len = r.u32(), start = r.pos;
        if (!r.need(len))
            break;
        PsdDescReader dr{data, int(start + 4)};
        const QString name = plainName(dr.descriptor().value("Nm  ").toString());
        dr.u32();
        const QVariantMap all = dr.descriptor();
        // The layer effects sit inside a wider description of the style.
        if (dr.ok && all.contains("Lefx")) {
            LayerStyle st;
            if (LayerStyles::fromDescriptor(all.value("Lefx").toMap(), st) && st.any()) {
                auto fill = [&tile](FillData& f) {
                    if (f.type == FillData::Pattern)
                        f.pattern = tile(f.patternId, f.patternName);
                };
                fill(st.patternOverlay.fill);
                fill(st.stroke.fill);
                for (auto& s : st.moreStrokes)
                    fill(s.fill);
                if (!st.bevel.textureId.isEmpty() || !st.bevel.textureName.isEmpty())
                    st.bevel.texture = tile(st.bevel.textureId, st.bevel.textureName);
                v.push_back({name.isEmpty() ? QString("Style %1").arg(i + 1) : name, st});
            }
        }
        r.pos = start + (len + 3) / 4 * 4;
    }
    if (v.empty() && why)
        *why = "No layer styles were found in the file.";
    return v;
}

std::vector<std::pair<QString, GradientDef>> readGradients(const QByteArray& data, QString* why)
{
    std::vector<std::pair<QString, GradientDef>> v;
    Reader r{data, 4};
    if (data.left(4) != "8BGR" || r.u16() != 5) {
        if (why)
            *why = "This isn't a gradient file this program can read.";
        return v;
    }
    r.u32();
    PsdDescReader dr{data, int(r.pos)};
    const QVariantList list = dr.descriptor().value("GrdL").toList();
    for (const QVariant& g : list) {
        const QVariantMap m = g.toMap();
        FillData f;
        if (!LayerStyles::gradientFromPsd(m, f))
            continue;
        const QString name = plainName(m.value("Grad").toMap().value("Nm  ").toString());
        v.push_back({name.isEmpty() ? QString("Gradient %1").arg(v.size() + 1) : name, f.gradientDef()});
    }
    if (v.empty() && why)
        *why = "No gradients were found in the file.";
    return v;
}

int kindOf(const QString& file)
{
    static const QHash<QString, int> byName{{"abr", Brushes}, {"pat", PatternTiles}, {"asl", Styles}, {"grd", Gradients},
                                            {"csh", CustomShapes}, {"aco", Swatches}, {"atn", ActionSets}};
    const QFileInfo info(file);
    if (const int k = byName.value(info.suffix().toLower()))
        return k;
    if (info.suffix().toLower() != "psp")
        return 0;
    static const QHash<QString, int> settings{{"Brushes", Brushes}, {"Patterns", PatternTiles}, {"Styles", Styles}, {"Gradients", Gradients},
                                              {"CustomShapes", CustomShapes}, {"Swatches", Swatches}, {"Actions Palette", ActionSets}};
    return settings.value(info.completeBaseName());
}

QString kindName(int kind)
{
    switch (kind) {
    case Brushes: return "Brushes";
    case PatternTiles: return "Patterns";
    case Styles: return "Layer styles";
    case Gradients: return "Gradients";
    case CustomShapes: return "Custom shapes";
    case Swatches: return "Color swatches";
    case ActionSets: return "Actions";
    default: return {};
    }
}

QString fileFilter()
{
    return "Photoshop presets (*.abr *.pat *.asl *.grd *.csh *.aco *.atn *.psp)";
}

std::vector<Installed> installedIn(const QString& roaming)
{
    std::vector<Installed> v;
    const QDir base(roaming + "/Adobe");
    QStringList dirs = base.entryList({"Adobe Photoshop*"}, QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    std::reverse(dirs.begin(), dirs.end()); // newest first
    for (const QString& name : dirs) {
        const QDir app(base.filePath(name));
        for (const QString& sub : app.entryList({"*Settings"}, QDir::Dirs | QDir::NoDotAndDotDot)) {
            const QDir d(app.filePath(sub));
            Installed one;
            one.title = QString(name).remove("Adobe ");
            for (const QString& f : d.entryList({"*.psp"}, QDir::Files, QDir::Name))
                if (const int k = kindOf(f); k && QFileInfo(d.filePath(f)).size() > 100)
                    one.files.push_back({k, d.filePath(f)});
            std::sort(one.files.begin(), one.files.end());
            if (!one.files.empty())
                v.push_back(one);
        }
    }
    return v;
}

std::vector<Installed> installed()
{
    const QString roaming = qEnvironmentVariable("PEP_PS_SETTINGS", qEnvironmentVariable("APPDATA"));
    return roaming.isEmpty() ? std::vector<Installed>() : installedIn(roaming);
}

Loaded read(const QStringList& files, const Progress& progress)
{
    Loaded l;
    int n = 0;
    for (const QString& file : files) {
        const double from = double(n++) / std::max<qsizetype>(1, files.size()), share = 1.0 / std::max<qsizetype>(1, files.size());
        const QString shown = QFileInfo(file).fileName();
        if (progress && !progress(from, "Reading " + shown))
            return l;
        QString why;
        const int kind = kindOf(file);
        if (kind == Brushes) {
            const auto b = readBrushes(file, &l.patterns, &why, [&](double t, const QString&) {
                return !progress || progress(from + t * share, "Reading " + shown);
            });
            l.brushes.insert(l.brushes.end(), b.begin(), b.end());
        } else if (kind == CustomShapes) {
            l.shapeFiles << file;
        } else if (kind == Swatches) {
            l.swatchFiles << file;
        } else if (kind) {
            const QByteArray data = readAll(file, &why);
            if (data.isEmpty() && why.isEmpty())
                why = "The file is empty.";
            if (!data.isEmpty() && kind == PatternTiles) {
                const auto p = readPatterns(data, &why);
                l.patterns.insert(l.patterns.end(), p.begin(), p.end());
            } else if (!data.isEmpty() && kind == Styles) {
                const auto s = readStyles(data, &l.patterns, &why);
                l.styles.insert(l.styles.end(), s.begin(), s.end());
            } else if (!data.isEmpty() && kind == Gradients) {
                const auto g = readGradients(data, &why);
                l.gradients.insert(l.gradients.end(), g.begin(), g.end());
            } else if (!data.isEmpty()) {
                Atn::readAll(data, &l.actions, &why, &l.unsupportedSteps);
            }
        } else {
            why = "This kind of file isn't known.";
        }
        if (!why.isEmpty())
            l.problems << shown + ": " + why;
    }
    return l;
}

QString add(const Loaded& l)
{
    QStringList done;
    auto told = [&done](int n, const QString& one, const QString& many) {
        if (n)
            done << QString("%1 %2").arg(n).arg(n == 1 ? one : many);
    };
    int n = 0;
    for (const Psd::PatternTile& t : l.patterns)
        if (Patterns::find(t.id, t.id.isEmpty() ? t.name : QString()) < 0) {
            Patterns::add(t.name, t.image, t.id);
            ++n;
        }
    const int patternCount = n;

    BrushLibrary* lib = BrushLibrary::instance();
    std::vector<BrushPreset> fresh;
    for (const BrushPreset& p : l.brushes) {
        const auto same = [&p](const BrushPreset& o) {
            return o.name == p.name && o.group == p.group && o.tipFile == p.tipFile && o.size == p.size && o.hardness == p.hardness
                && !o.dyn == !p.dyn;
        };
        if (std::none_of(lib->presets().begin(), lib->presets().end(), same))
            fresh.push_back(p);
    }
    lib->add(fresh);
    told(int(fresh.size()), "brush", "brushes");
    told(patternCount, "pattern", "patterns");

    told(StyleLibrary::addUser(l.styles), "layer style", "layer styles");
    told(GradientLibrary::add(l.gradients), "gradient", "gradients");
    n = 0;
    QStringList problems = l.problems;
    for (const QString& f : l.shapeFiles) {
        QString why;
        const int added = Shapes::importCsh(f, &why);
        n += added;
        if (!added && !why.isEmpty())
            problems << QFileInfo(f).fileName() + ": " + why;
    }
    told(n, "shape", "shapes");
    n = int(SwatchLibrary::instance()->swatches().size());
    for (const QString& f : l.swatchFiles) {
        QString why;
        if (!SwatchLibrary::instance()->load(f, true, &why))
            problems << QFileInfo(f).fileName() + ": " + why;
    }
    told(int(SwatchLibrary::instance()->swatches().size()) - n, "swatch", "swatches");
    n = 0;
    ActionManager& am = ActionManager::get();
    for (const ActionSet& s : l.actions) {
        const bool have = std::any_of(am.sets.begin(), am.sets.end(), [&s](const ActionSet& o) {
            return o.name == s.name && o.actions.size() == s.actions.size();
        });
        if (have || s.actions.empty())
            continue;
        am.sets.push_back(s);
        n += int(s.actions.size());
    }
    if (n)
        am.notifyChanged();
    told(n, "action", "actions");
    QString text = done.isEmpty() ? QString("Nothing new was added: these presets are here already, or the files were empty.")
                                  : "Added " + (done.size() > 1 ? done.mid(0, done.size() - 1).join(", ") + " and " + done.last() : done.first()) + ".";
    if (n && l.unsupportedSteps)
        text += QString(l.unsupportedSteps == 1
                    ? "\n\n%1 action step can't run here. It is listed in the Actions panel, switched off."
                    : "\n\n%1 action steps can't run here. They are listed in the Actions panel, switched off.")
                    .arg(l.unsupportedSteps);
    if (!problems.isEmpty())
        text += "\n\nNot everything could be read:\n" + problems.join("\n");
    return text;
}

} // namespace PsPresets
