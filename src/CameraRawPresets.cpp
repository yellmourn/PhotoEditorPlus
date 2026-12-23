#include "CameraRawPresets.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonDocument>
#include <QSaveFile>
#include <QStandardPaths>
#include <QXmlStreamReader>

#include <cmath>

namespace CameraRawPresets {

namespace {

QString folder()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/Camera Raw Presets";
}

QString safeName(QString s)
{
    for (QChar& c : s)
        if (QString("\\/:*?\"<>|").contains(c) || c < QChar(32))
            c = '_';
    s = s.trimmed().left(80);
    while (s.endsWith('.'))
        s.chop(1);
    return s.isEmpty() ? QString("Preset") : s;
}

bool writeJson(const QString& path, const QJsonObject& o)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile f(path);
    return f.open(QIODevice::WriteOnly) && f.write(QJsonDocument(o).toJson(QJsonDocument::Compact)) >= 0 && f.commit();
}

QString photoFile(const QString& file)
{
    const QByteArray h = QCryptographicHash::hash(QFileInfo(file).absoluteFilePath().toUtf8(), QCryptographicHash::Sha1).toHex();
    return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/CameraRawSettings/" + QString::fromLatin1(h) + ".json";
}

} // namespace

QList<Preset> builtIn()
{
    static const QList<Preset> list{
        {"Color", "Natural Boost", {{"vibrance", 25}, {"contrast", 10}, {"clarity", 8}, {"shadows", 10}}, {}},
        {"Color", "Vivid", {{"vibrance", 45}, {"saturation", 8}, {"contrast", 20}, {"clarity", 15}, {"blacks", -10}}, {}},
        {"Color", "Soft Pastel", {{"contrast", -25}, {"highlights", -20}, {"shadows", 30}, {"vibrance", 12}, {"saturation", -15}, {"exposure", 0.2}}, {}},
        {"Color", "Muted Film", {{"contrast", -12}, {"blacks", 22}, {"saturation", -22}, {"gradeShadowHue", 200}, {"gradeShadowSat", 10},
                                 {"gradeHighHue", 45}, {"gradeHighSat", 10}, {"grain", 18}}, {}},
        {"Color", "Teal and Orange", {{"gradeShadowHue", 190}, {"gradeShadowSat", 22}, {"gradeHighHue", 32}, {"gradeHighSat", 20}, {"contrast", 12},
                                      {"vibrance", 15}}, {}},
        {"Color", "Golden Hour", {{"temp", 28}, {"tint", 4}, {"highlights", -15}, {"shadows", 15}, {"gradeHighHue", 42}, {"gradeHighSat", 14}}, {}},
        {"Color", "Cool Morning", {{"temp", -24}, {"tint", 3}, {"shadows", 12}, {"vibrance", 10}, {"dehaze", -6}}, {}},
        {"Black & White", "Neutral", {{"saturation", -100}, {"contrast", 10}}, {}},
        {"Black & White", "High Contrast", {{"saturation", -100}, {"contrast", 45}, {"clarity", 25}, {"blacks", -20}, {"whites", 12}}, {}},
        {"Black & White", "Dark Sky", {{"saturation", -100}, {"lum_blue", -70}, {"lum_aqua", -45}, {"lum_yellow", 15}, {"contrast", 20}, {"clarity", 15}}, {}},
        {"Black & White", "Old Print", {{"saturation", -100}, {"blacks", 18}, {"gradeMidHue", 38}, {"gradeMidSat", 14}, {"grain", 25}, {"vignette", -15}}, {}},
        {"Portrait", "Soft Skin", {{"texture", -22}, {"clarity", -8}, {"shadows", 12}, {"lum_orange", 10}, {"sat_orange", -6}}, {}},
        {"Portrait", "Studio Contrast", {{"contrast", 18}, {"texture", 10}, {"highlights", -15}, {"sharpen", 30}, {"sharpenMasking", 60}, {"vignette", -10}}, {}},
        {"Landscape", "Clear Air", {{"dehaze", 25}, {"clarity", 15}, {"vibrance", 18}, {"highlights", -25}, {"shadows", 15}}, {}},
        {"Landscape", "Deep Blue Sky", {{"lum_blue", -30}, {"sat_blue", 15}, {"highlights", -30}, {"dehaze", 10}, {"vibrance", 12}}, {}},
        {"Landscape", "Autumn", {{"hue_green", -45}, {"hue_yellow", -25}, {"sat_orange", 15}, {"temp", 10}, {"vibrance", 15}}, {}},
        {"Fix", "Rescue Backlight", {{"shadows", 65}, {"highlights", -55}, {"exposure", 0.3}, {"blacks", -8}, {"vibrance", 10}}, {}},
        {"Fix", "High ISO Clean-up", {{"denoise", 60}, {"sharpen", 25}, {"sharpenMasking", 70}}, {}},
        {"Fix", "Crisp for Web", {{"sharpen", 45}, {"sharpenRadius", 0.8}, {"texture", 12}, {"sharpenMasking", 30}}, {}},
    };
    return list;
}

QList<Preset> user()
{
    QList<Preset> out;
    const QFileInfoList files = QDir(folder()).entryInfoList({"*.json"}, QDir::Files, QDir::Name | QDir::IgnoreCase);
    for (const QFileInfo& f : files) {
        QFile in(f.absoluteFilePath());
        if (!in.open(QIODevice::ReadOnly))
            continue;
        const QJsonObject o = QJsonDocument::fromJson(in.readAll()).object();
        if (o.value("params").isObject())
            out.append({o.value("group").toString("My Presets"), o.value("name").toString(f.completeBaseName()), o.value("params").toObject(),
                        f.absoluteFilePath()});
    }
    return out;
}

bool save(const QString& group, const QString& name, const QJsonObject& params, QString* why)
{
    const QString g = group.trimmed().isEmpty() ? QString("My Presets") : group.trimmed();
    if (writeJson(folder() + "/" + safeName(g + " - " + name) + ".json", QJsonObject{{"group", g}, {"name", name}, {"params", params}}))
        return true;
    if (why)
        *why = "The preset could not be saved.";
    return false;
}

bool remove(const Preset& p) { return !p.file.isEmpty() && QFile::remove(p.file); }

QJsonObject fromXmp(const QByteArray& xmp, QString* name, QString* group)
{
    static const QHash<QString, QString> names = [] {
        QHash<QString, QString> h{
            {"IncrementalTemperature", "temp"}, {"IncrementalTint", "tint"}, {"Exposure2012", "exposure"}, {"Contrast2012", "contrast"},
            {"Highlights2012", "highlights"}, {"Shadows2012", "shadows"}, {"Whites2012", "whites"}, {"Blacks2012", "blacks"},
            {"Texture", "texture"}, {"Clarity2012", "clarity"}, {"Dehaze", "dehaze"}, {"Vibrance", "vibrance"}, {"Saturation", "saturation"},
            {"ParametricShadows", "curveShadows"}, {"ParametricDarks", "curveDarks"}, {"ParametricLights", "curveLights"},
            {"ParametricHighlights", "curveHighlights"}, {"Sharpness", "sharpen"}, {"SharpenRadius", "sharpenRadius"},
            {"SharpenDetail", "sharpenDetail"}, {"SharpenEdgeMasking", "sharpenMasking"}, {"LuminanceSmoothing", "noise"},
            {"ColorNoiseReduction", "colorNoise"}, {"SplitToningShadowHue", "gradeShadowHue"}, {"SplitToningShadowSaturation", "gradeShadowSat"},
            {"SplitToningHighlightHue", "gradeHighHue"}, {"SplitToningHighlightSaturation", "gradeHighSat"}, {"SplitToningBalance", "gradeBalance"},
            {"ColorGradeMidtoneHue", "gradeMidHue"}, {"ColorGradeMidtoneSat", "gradeMidSat"}, {"ColorGradeMidtoneLum", "gradeMidLum"},
            {"ColorGradeShadowLum", "gradeShadowLum"}, {"ColorGradeHighlightLum", "gradeHighLum"}, {"ColorGradeBlending", "gradeBlending"},
            {"PostCropVignetteAmount", "vignette"}, {"PostCropVignetteMidpoint", "vignetteMidpoint"}, {"GrainAmount", "grain"}, {"GrainSize", "grainSize"},
            {"ShadowTint", "calShadowTint"}, {"RedHue", "calRedHue"}, {"RedSaturation", "calRedSat"}, {"GreenHue", "calGreenHue"},
            {"GreenSaturation", "calGreenSat"}, {"BlueHue", "calBlueHue"}, {"BlueSaturation", "calBlueSat"},
            {"DefringePurpleAmount", "fringePurple"}, {"DefringeGreenAmount", "fringeGreen"}, {"LensManualDistortionAmount", "distortion"},
            {"VignetteAmount", "lensVignette"}, {"PerspectiveVertical", "tVertical"}, {"PerspectiveHorizontal", "tHorizontal"},
            {"PerspectiveRotate", "tRotate"}, {"PerspectiveAspect", "tAspect"}, {"PerspectiveScale", "tScale"}, {"PerspectiveX", "tOffsetX"},
            {"PerspectiveY", "tOffsetY"}};
        for (const char* c : {"Red", "Orange", "Yellow", "Green", "Aqua", "Blue", "Purple", "Magenta"}) {
            h.insert(QString("HueAdjustment") + c, "hue_" + QString(c).toLower());
            h.insert(QString("SaturationAdjustment") + c, "sat_" + QString(c).toLower());
            h.insert(QString("LuminanceAdjustment") + c, "lum_" + QString(c).toLower());
        }
        return h;
    }();
    const QString crs = "http://ns.adobe.com/camera-raw-settings/1.0/";
    QJsonObject out;
    bool grey = false;
    auto take = [&](const QString& key, const QString& value) {
        if (key == "ConvertToGrayscale" || key == "Treatment")
            grey = grey || value.compare("True", Qt::CaseInsensitive) == 0 || value.startsWith("Black");
        const auto it = names.constFind(key);
        bool ok = false;
        const double v = value.trimmed().toDouble(&ok); // "+0.50" parses too
        if (it != names.constEnd() && ok && std::isfinite(v))
            out[it.value()] = v;
    };
    QXmlStreamReader x(xmp);
    QString path; // "Name" or "Group" while inside those elements
    while (!x.atEnd()) {
        x.readNext();
        if (x.isStartElement()) {
            for (const QXmlStreamAttribute& a : x.attributes())
                if (a.namespaceUri() == crs)
                    take(a.name().toString(), a.value().toString());
            if (x.namespaceUri() == crs)
                path = x.name().toString();
        } else if (x.isCharacters() && !x.isWhitespace()) {
            if (path == "Name" && name && name->isEmpty())
                *name = x.text().toString().trimmed();
            else if (path == "Group" && group && group->isEmpty())
                *group = x.text().toString().trimmed();
            else if (!path.isEmpty())
                take(path, x.text().toString());
        } else if (x.isEndElement() && x.namespaceUri() == crs) {
            path.clear();
        }
    }
    if (grey)
        out["saturation"] = -100;
    return out;
}

QString import(const QString& path, QString* why)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        *why = "The file could not be read.";
        return {};
    }
    const QByteArray d = f.read(4 << 20);
    QString name, group;
    QJsonObject params;
    if (QFileInfo(path).suffix().compare("json", Qt::CaseInsensitive) == 0) {
        const QJsonObject o = QJsonDocument::fromJson(d).object();
        name = o.value("name").toString();
        group = o.value("group").toString();
        params = o.value("params").toObject();
    } else {
        params = fromXmp(d, &name, &group);
    }
    if (params.isEmpty()) {
        *why = "It holds no settings that Camera Raw here can use.";
        return {};
    }
    if (name.isEmpty())
        name = QFileInfo(path).completeBaseName();
    if (group.isEmpty())
        group = "Imported";
    return save(group, name, params, why) ? name : QString();
}

const QList<Group>& groups()
{
    static const QList<Group> g{{"wb", "White Balance"}, {"basic", "Basic (light and presence)"}, {"curve", "Curve"}, {"detail", "Detail and noise"},
                                {"mixer", "Color Mixer and Point Color"}, {"grading", "Color Grading"}, {"optics", "Optics and fringes"},
                                {"geometry", "Geometry"}, {"effects", "Effects"}, {"calibration", "Calibration"}, {"crop", "Crop"},
                                {"spots", "Spots"}, {"masks", "Masks"}};
    return g;
}

QString groupOf(const QString& k)
{
    if (k == "temp" || k == "tint" || k == "wb")
        return "wb";
    static const QStringList basic{"exposure", "contrast", "highlights", "shadows", "whites", "blacks", "texture", "clarity", "dehaze", "vibrance", "saturation"};
    if (basic.contains(k))
        return "basic";
    if (k.startsWith("curve"))
        return "curve";
    if (k.startsWith("sharpen") || k == "noise" || k == "colorNoise" || k == "denoise" || k == "denoiseAi")
        return "detail";
    if (k.startsWith("hue_") || k.startsWith("sat_") || k.startsWith("lum_") || k == "pointColors")
        return "mixer";
    if (k.startsWith("grade"))
        return "grading";
    if (k.startsWith("lens") || k == "removeCA" || k == "distortion" || k.startsWith("fringe"))
        return "optics";
    if (k.startsWith("upright") || k == "guides" || (k.size() > 1 && k[0] == 't' && k[1].isUpper()))
        return "geometry";
    if (k.startsWith("vignette") || k.startsWith("grain"))
        return "effects";
    if (k.startsWith("cal"))
        return "calibration";
    if (k.startsWith("crop"))
        return "crop";
    if (k == "spots" || k == "masks")
        return k;
    return {};
}

QJsonObject pick(const QJsonObject& params, const QStringList& which)
{
    QJsonObject o;
    for (auto it = params.begin(); it != params.end(); ++it)
        if (which.contains(groupOf(it.key())))
            o.insert(it.key(), it.value());
    return o;
}

QJsonObject copyInto(const QJsonObject& params, const QJsonObject& from, const QStringList& which)
{
    QJsonObject o;
    for (auto it = params.begin(); it != params.end(); ++it)
        if (!which.contains(groupOf(it.key())))
            o.insert(it.key(), it.value());
    const QJsonObject add = pick(from, which);
    for (auto it = add.begin(); it != add.end(); ++it)
        o.insert(it.key(), it.value());
    return o;
}

QJsonObject withoutPictureSettings(const QJsonObject& params)
{
    QJsonObject o = params;
    for (const char* k : {"spots", "masks", "upright", "uprightMode", "guides", "snapshots", "denoiseAi", "cropL", "cropT", "cropR", "cropB", "cropAngle"})
        o.remove(k);
    // The lens is found again for each picture.
    for (const QString& k : o.keys())
        if (k == "lensModel" || k == "lensAuto" || k == "lensFocal" || k == "lensAperture" || k == "lensDistance" || k == "lensCrop")
            o.remove(k);
    return o;
}

void remember(const QString& file, const QJsonObject& params)
{
    writeJson(photoFile(file), QJsonObject{{"file", QFileInfo(file).fileName()}, {"params", params}});
}

QJsonObject recall(const QString& file)
{
    QFile f(photoFile(file));
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(f.readAll()).object().value("params").toObject();
}

} // namespace CameraRawPresets
