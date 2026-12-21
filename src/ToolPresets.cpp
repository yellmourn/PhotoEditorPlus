#include "ToolPresets.h"

#include "ToolSettings.h"
#include "tools/PaintTool.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QSettings>

namespace ToolPresets {

namespace {

// Simple option fields, saved by name. Every preset keeps them all; a tool only uses its own.
struct IntField { const char* key; int ToolSettings::*member; };
struct BoolField { const char* key; bool ToolSettings::*member; };
struct DoubleField { const char* key; double ToolSettings::*member; };

const IntField kInts[] = {
    {"typeVariant", &ToolSettings::typeVariant}, {"typeAntiAlias", &ToolSettings::typeAntiAlias},
    {"feather", &ToolSettings::feather}, {"magneticWidth", &ToolSettings::magneticWidth},
    {"magneticContrast", &ToolSettings::magneticContrast}, {"magneticFrequency", &ToolSettings::magneticFrequency},
    {"wandTolerance", &ToolSettings::wandTolerance}, {"quickSelectSize", &ToolSettings::quickSelectSize},
    {"tolerance", &ToolSettings::tolerance}, {"fillOpacity", &ToolSettings::fillOpacity},
    {"gradientOpacity", &ToolSettings::gradientOpacity}, {"spotHealType", &ToolSettings::spotHealType},
    {"toneRange", &ToolSettings::toneRange}, {"spongeMode", &ToolSettings::spongeMode},
    {"replaceMode", &ToolSettings::replaceMode}, {"replaceSampling", &ToolSettings::replaceSampling},
    {"replaceTolerance", &ToolSettings::replaceTolerance}, {"bgEraseTolerance", &ToolSettings::bgEraseTolerance},
    {"bgEraseSampling", &ToolSettings::bgEraseSampling}, {"mixerWet", &ToolSettings::mixerWet},
    {"mixerLoad", &ToolSettings::mixerLoad}, {"mixerMix", &ToolSettings::mixerMix},
    {"patchMode", &ToolSettings::patchMode}, {"caMoveMode", &ToolSettings::caMoveMode},
    {"caMoveStructure", &ToolSettings::caMoveStructure}, {"caMoveColor", &ToolSettings::caMoveColor},
    {"redEyePupil", &ToolSettings::redEyePupil}, {"redEyeDarken", &ToolSettings::redEyeDarken},
    {"wireSize", &ToolSettings::wireSize}, {"wireColor", &ToolSettings::wireColor},
    {"wireSensitivity", &ToolSettings::wireSensitivity}, {"wireFill", &ToolSettings::wireFill},
    {"pattern", &ToolSettings::pattern}, {"shapeKind", &ToolSettings::shapeKind},
    {"shapeMode", &ToolSettings::shapeMode}, {"shapeStrokeWidth", &ToolSettings::shapeStrokeWidth},
    {"shapeStrokeAlign", &ToolSettings::shapeStrokeAlign}, {"shapeRadius", &ToolSettings::shapeRadius},
    {"polygonSides", &ToolSettings::polygonSides}, {"starRatio", &ToolSettings::starRatio},
    {"lineWeight", &ToolSettings::lineWeight}, {"customShape", &ToolSettings::customShape},
    {"sampleRadius", &ToolSettings::sampleRadius}, {"paintMode", &ToolSettings::paintMode},
    {"symmetry", &ToolSettings::symmetry}, {"symmetrySegments", &ToolSettings::symmetrySegments},
    {"marqueeStyle", &ToolSettings::marqueeStyle}, {"sampleLayers", &ToolSettings::sampleLayers},
    {"gradientStyle", &ToolSettings::gradientStyle}, {"bucketSource", &ToolSettings::bucketSource},
    {"bucketMode", &ToolSettings::bucketMode}, {"cropRatioMode", &ToolSettings::cropRatioMode},
};
const BoolField kBools[] = {
    {"pressureSize", &ToolSettings::pressureSize}, {"pressureOpacity", &ToolSettings::pressureOpacity},
    {"antiAlias", &ToolSettings::antiAlias}, {"wandContiguous", &ToolSettings::wandContiguous},
    {"wandSampleAll", &ToolSettings::wandSampleAll}, {"contiguous", &ToolSettings::contiguous},
    {"sampleAllLayers", &ToolSettings::sampleAllLayers}, {"gradientReverse", &ToolSettings::gradientReverse},
    {"cloneAligned", &ToolSettings::cloneAligned}, {"cloneSampleAll", &ToolSettings::cloneSampleAll},
    {"protectTones", &ToolSettings::protectTones}, {"fingerPainting", &ToolSettings::fingerPainting},
    {"protectForeground", &ToolSettings::protectForeground}, {"mixerClean", &ToolSettings::mixerClean},
    {"mixerLoadEach", &ToolSettings::mixerLoadEach}, {"patternAligned", &ToolSettings::patternAligned},
    {"cropDeletePixels", &ToolSettings::cropDeletePixels}, {"shapeFillEnabled", &ToolSettings::shapeFillEnabled},
    {"shapeStrokeEnabled", &ToolSettings::shapeStrokeEnabled}, {"gradientDither", &ToolSettings::gradientDither},
    {"bucketAntiAlias", &ToolSettings::bucketAntiAlias}, {"cropContentAware", &ToolSettings::cropContentAware},
};
const DoubleField kDoubles[] = {
    {"marqueeW", &ToolSettings::marqueeW}, {"marqueeH", &ToolSettings::marqueeH},
    {"cropW", &ToolSettings::cropW}, {"cropH", &ToolSettings::cropH},
};

QJsonObject brushJson(const BrushParams& b)
{
    return {{"size", b.size}, {"hardness", b.hardness}, {"opacity", b.opacity}, {"flow", b.flow}};
}

void brushFrom(const QJsonObject& o, BrushParams& b)
{
    b.size = o.value("size").toInt(b.size);
    b.hardness = o.value("hardness").toInt(b.hardness);
    b.opacity = o.value("opacity").toInt(b.opacity);
    b.flow = o.value("flow").toInt(b.flow);
}

// Brush Settings dynamics, field by field (ints and bools of BrushDynamics).
QJsonObject dynJson(const BrushDynamics& d)
{
    QJsonObject o;
#define PEP_DYN(f) o[#f] = d.f;
    PEP_DYN(shapeOn) PEP_DYN(sizeJitter) PEP_DYN(minDiameter) PEP_DYN(angleJitter) PEP_DYN(roundnessJitter)
    PEP_DYN(minRoundness) PEP_DYN(sizeControl) PEP_DYN(angleControl) PEP_DYN(roundnessControl) PEP_DYN(opacityControl) PEP_DYN(flowControl) PEP_DYN(fadeSteps) PEP_DYN(scatterOn) PEP_DYN(scatter) PEP_DYN(count)
    PEP_DYN(countJitter) PEP_DYN(bothAxes) PEP_DYN(textureOn) PEP_DYN(textureScale) PEP_DYN(textureDepth)
    PEP_DYN(pattern) PEP_DYN(textureInvert) PEP_DYN(dualOn) PEP_DYN(dualSize) PEP_DYN(dualSpacing) PEP_DYN(dualScatter)
    PEP_DYN(colorOn) PEP_DYN(fgBgJitter) PEP_DYN(hueJitter) PEP_DYN(satJitter) PEP_DYN(brightJitter) PEP_DYN(purity)
    PEP_DYN(transferOn) PEP_DYN(opacityJitter) PEP_DYN(flowJitter) PEP_DYN(noise) PEP_DYN(wetEdges) PEP_DYN(buildup)
    PEP_DYN(smoothingOn) PEP_DYN(smoothing)
#undef PEP_DYN
    return o;
}

template <typename T> void readInto(const QJsonObject& o, const char* key, T& v)
{
    if (!o.contains(key))
        return;
    if constexpr (std::is_same_v<T, bool>)
        v = o.value(key).toBool();
    else
        v = o.value(key).toInt();
}

void dynFrom(const QJsonObject& o, BrushDynamics& d)
{
#define PEP_DYN(f) readInto(o, #f, d.f);
    PEP_DYN(shapeOn) PEP_DYN(sizeJitter) PEP_DYN(minDiameter) PEP_DYN(angleJitter) PEP_DYN(roundnessJitter)
    PEP_DYN(minRoundness) PEP_DYN(sizeControl) PEP_DYN(angleControl) PEP_DYN(roundnessControl) PEP_DYN(opacityControl) PEP_DYN(flowControl) PEP_DYN(fadeSteps) PEP_DYN(scatterOn) PEP_DYN(scatter) PEP_DYN(count)
    PEP_DYN(countJitter) PEP_DYN(bothAxes) PEP_DYN(textureOn) PEP_DYN(textureScale) PEP_DYN(textureDepth)
    PEP_DYN(pattern) PEP_DYN(textureInvert) PEP_DYN(dualOn) PEP_DYN(dualSize) PEP_DYN(dualSpacing) PEP_DYN(dualScatter)
    PEP_DYN(colorOn) PEP_DYN(fgBgJitter) PEP_DYN(hueJitter) PEP_DYN(satJitter) PEP_DYN(brightJitter) PEP_DYN(purity)
    PEP_DYN(transferOn) PEP_DYN(opacityJitter) PEP_DYN(flowJitter) PEP_DYN(noise) PEP_DYN(wetEdges) PEP_DYN(buildup)
    PEP_DYN(smoothingOn) PEP_DYN(smoothing)
#undef PEP_DYN
}

QJsonArray load()
{
    return QJsonDocument::fromJson(QSettings().value("toolPresets/list").toByteArray()).array();
}

void store(const QJsonArray& a)
{
    QSettings().setValue("toolPresets/list", QJsonDocument(a).toJson(QJsonDocument::Compact));
}

} // namespace

QJsonObject capture(ToolId tool, ToolSettings& s)
{
    QJsonObject o;
    for (const auto& f : kInts)
        o[f.key] = s.*f.member;
    for (const auto& f : kBools)
        o[f.key] = s.*f.member;
    for (const auto& f : kDoubles)
        o[f.key] = s.*f.member;
    o["selectionMode"] = int(s.selectionMode);
    o["marqueeShape"] = int(s.marqueeShape);
    o["brush"] = brushJson(PaintTool::paramsFor(&s, tool));
    o["dyn"] = dynJson(s.dyn);
    o["tip"] = QJsonObject{{"angle", s.tip.angle}, {"roundness", s.tip.roundness}, {"spacing", s.tip.spacing},
                           {"flipX", s.tip.flipX}, {"flipY", s.tip.flipY}, {"name", s.tip.name}};
    o["fg"] = s.foreground.name(QColor::HexArgb);
    if (tool == ToolId::Type) {
        o["typeStyle"] = s.typeStyle.toJson();
        o["typePara"] = s.typePara.toJson();
    }
    if (s.shapeFill.isValid())
        o["shapeFill"] = s.shapeFill.name(QColor::HexArgb);
    o["shapeStroke"] = s.shapeStroke.name(QColor::HexArgb);
    return o;
}

void apply(const Preset& p, ToolSettings& s)
{
    const QJsonObject& o = p.data;
    for (const auto& f : kInts)
        if (o.contains(f.key))
            s.*f.member = o.value(f.key).toInt();
    for (const auto& f : kBools)
        if (o.contains(f.key))
            s.*f.member = o.value(f.key).toBool();
    for (const auto& f : kDoubles)
        if (o.contains(f.key))
            s.*f.member = o.value(f.key).toDouble();
    if (o.contains("selectionMode"))
        s.selectionMode = SelectionMode(o.value("selectionMode").toInt());
    if (o.contains("marqueeShape"))
        s.marqueeShape = MarqueeShape(o.value("marqueeShape").toInt());
    brushFrom(o.value("brush").toObject(), PaintTool::paramsFor(&s, p.tool));
    dynFrom(o.value("dyn").toObject(), s.dyn);
    const QJsonObject tip = o.value("tip").toObject();
    if (!tip.isEmpty()) {
        s.tip.angle = tip.value("angle").toInt(s.tip.angle);
        s.tip.roundness = tip.value("roundness").toInt(s.tip.roundness);
        s.tip.spacing = tip.value("spacing").toInt(s.tip.spacing);
        s.tip.flipX = tip.value("flipX").toBool();
        s.tip.flipY = tip.value("flipY").toBool();
    }
    if (p.tool == ToolId::Type && o.contains("typeStyle")) {
        s.typeStyle = CharStyle::fromJson(o.value("typeStyle").toObject());
        s.typePara = ParaStyle::fromJson(o.value("typePara").toObject());
    }
    if (o.contains("shapeFill"))
        s.shapeFill = QColor(o.value("shapeFill").toString());
    if (o.contains("shapeStroke"))
        s.shapeStroke = QColor(o.value("shapeStroke").toString());
}

std::vector<Preset> all()
{
    std::vector<Preset> out;
    for (const QJsonValue& v : load()) {
        const QJsonObject o = v.toObject();
        out.push_back({o.value("name").toString(), ToolId(o.value("tool").toInt()), o.value("data").toObject()});
    }
    return out;
}

std::vector<Preset> forTool(ToolId tool)
{
    std::vector<Preset> out;
    for (const Preset& p : all())
        if (p.tool == tool)
            out.push_back(p);
    return out;
}

void save(const QString& name, ToolId tool, ToolSettings& settings)
{
    QJsonArray a = load();
    for (int i = a.size() - 1; i >= 0; --i) {
        const QJsonObject o = a[i].toObject();
        if (o.value("name").toString() == name && o.value("tool").toInt() == int(tool))
            a.removeAt(i);
    }
    a.append(QJsonObject{{"name", name}, {"tool", int(tool)}, {"data", capture(tool, settings)}});
    store(a);
}

void remove(const QString& name, ToolId tool)
{
    QJsonArray a = load();
    for (int i = a.size() - 1; i >= 0; --i) {
        const QJsonObject o = a[i].toObject();
        if (o.value("name").toString() == name && o.value("tool").toInt() == int(tool))
            a.removeAt(i);
    }
    store(a);
}

void rename(const QString& name, ToolId tool, const QString& newName)
{
    QJsonArray a = load();
    for (int i = 0; i < a.size(); ++i) {
        QJsonObject o = a[i].toObject();
        if (o.value("name").toString() == name && o.value("tool").toInt() == int(tool)) {
            o["name"] = newName;
            a[i] = o;
        }
    }
    store(a);
}

} // namespace ToolPresets
