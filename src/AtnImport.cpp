#include "AtnImport.h"

#include "Adjustments.h"
#include "PsdDescriptor.h"

#include <QJsonObject>
#include <QVariantMap>

#include <cmath>
#include <functional>

namespace Atn {

namespace {

// Is this event one of the names (4-letter code or long name)?
bool is(const QString& ev, std::initializer_list<const char*> names)
{
    for (const char* n : names)
        if (ev == QLatin1String(n))
            return true;
    return false;
}

double num(const QVariantMap& d, const char* key, double def)
{
    const auto it = d.find(QString::fromLatin1(key));
    if (it == d.end())
        return def;
    bool ok = false;
    const double v = it->toDouble(&ok);
    return ok ? v : def;
}

QString enumValue(const QVariantMap& d, const char* key) { return d.value(QString::fromLatin1(key)).toString(); }

// The class of the first item the "null" reference points at ("Dcmn" document, "Lyr " layer ...).
QString targetClass(const QVariantMap& d)
{
    const QVariantList ref = d.value("null").toList();
    return ref.isEmpty() ? QString() : ref.front().toMap().value("class").toString();
}

ActionStep filter(const char* id, const QString& name, QJsonObject params = {})
{
    ActionStep s;
    s.type = "filter";
    s.id = id;
    s.name = name;
    s.params = params;
    return s;
}

ActionStep adjust(AdjKind k, QJsonObject params = {})
{
    ActionStep s;
    s.type = "adjust";
    s.id = QString::number(int(k));
    s.name = Adjustments::name(k);
    if (!params.isEmpty()) {
        QJsonObject full = Adjustments::defaults(k);
        for (auto it = params.begin(); it != params.end(); ++it)
            full[it.key()] = it.value();
        s.params = full;
    }
    return s;
}

ActionStep menu(const QString& path)
{
    ActionStep s;
    s.type = "menu";
    s.id = path;
    s.name = path.section('/', -1);
    return s;
}

} // namespace

bool mapEvent(const QString& ev, const QVariantMap& d, ActionStep& out)
{
    const QString tc = targetClass(d);
    if (is(ev, {"Stop", "stop"})) {
        out = {"stop", "", "Stop", {{"text", d.value("Msge", d.value("message")).toString()}, {"continue", d.value("Cntn", d.value("continue")).toBool()}}, true, false};
        return true;
    }
    // Filters
    if (is(ev, {"GsnB", "gaussianBlur"}))
        out = filter("gaussianBlur", "Gaussian Blur", {{"radius", num(d, "Rds ", 4)}});
    else if (is(ev, {"Blr ", "blurEvent"}))
        out = filter("blur", "Blur");
    else if (is(ev, {"BlrM", "blurMore"}))
        out = filter("blurMore", "Blur More");
    else if (is(ev, {"Avrg", "average"}))
        out = filter("average", "Average");
    else if (is(ev, {"boxblur", "boxBlur"}))
        out = filter("boxBlur", "Box Blur", {{"radius", num(d, "Rds ", 10)}});
    else if (is(ev, {"MtnB", "motionBlur"}))
        out = filter("motionBlur", "Motion Blur", {{"angle", num(d, "Angl", 0)}, {"distance", num(d, "Dstn", 10)}});
    else if (is(ev, {"Mdn ", "median"}))
        out = filter("median", "Median", {{"radius", num(d, "Rds ", 1)}});
    else if (is(ev, {"Dspc", "despeckle"}))
        out = filter("despeckle", "Despeckle");
    else if (is(ev, {"AdNs", "addNoise"}))
        out = filter("addNoise", "Add Noise",
                     {{"amount", num(d, "Nose", 12.5)},
                      {"distribution", enumValue(d, "Dstr") == "Unfr" ? 0 : 1},
                      {"mono", d.value("Mnch").toBool()}});
    else if (is(ev, {"Shrp", "sharpen"}))
        out = filter("sharpen", "Sharpen");
    else if (is(ev, {"ShrM", "sharpenMore"}))
        out = filter("sharpenMore", "Sharpen More");
    else if (is(ev, {"ShrE", "sharpenEdges"}))
        out = filter("sharpenEdges", "Sharpen Edges");
    else if (is(ev, {"UnsM", "unsharpMask"}))
        out = filter("unsharpMask", "Unsharp Mask",
                     {{"amount", num(d, "Amnt", 100)}, {"radius", num(d, "Rds ", 1)}, {"threshold", num(d, "Thsh", 0)}});
    else if (is(ev, {"FndE", "findEdges"}))
        out = filter("findEdges", "Find Edges");
    else if (is(ev, {"Slrz", "solarize"}))
        out = filter("solarize", "Solarize");
    else if (is(ev, {"Clds", "clouds"}))
        out = filter("clouds", "Clouds");
    else if (is(ev, {"DfrC", "differenceClouds"}))
        out = filter("differenceClouds", "Difference Clouds");
    else if (is(ev, {"Frgm", "fragment"}))
        out = filter("fragment", "Fragment");
    else if (is(ev, {"Msc ", "mosaic"}))
        out = filter("mosaic", "Mosaic", {{"cell", num(d, "ClSz", 8)}});
    else if (is(ev, {"HghP", "highPass"}))
        out = filter("highPass", "High Pass", {{"radius", num(d, "Rds ", 10)}});
    else if (is(ev, {"Mxm ", "maximum"}))
        out = filter("maximum", "Maximum", {{"radius", num(d, "Rds ", 1)}});
    else if (is(ev, {"Mnm ", "minimum"}))
        out = filter("minimum", "Minimum", {{"radius", num(d, "Rds ", 1)}});
    else if (is(ev, {"Embs", "emboss"}))
        out = filter("emboss", "Emboss");
    else if (is(ev, {"Dfs ", "diffuse"}))
        out = filter("diffuse", "Diffuse");
    // Adjustments
    else if (is(ev, {"Invr", "invert"}))
        out = adjust(AdjKind::Invert);
    else if (is(ev, {"Dstt", "desaturate"}))
        out = adjust(AdjKind::Desaturate);
    else if (is(ev, {"Eqlz", "equalize"}))
        out = adjust(AdjKind::Equalize);
    else if (is(ev, {"Thrs", "thresholdClassEvent"}))
        out = adjust(AdjKind::Threshold, {{"level", int(num(d, "Lvl ", 128))}});
    else if (is(ev, {"Pstr", "posterization"}))
        out = adjust(AdjKind::Posterize, {{"levels", int(num(d, "Lvls", 4))}});
    else if (is(ev, {"BrgC", "brightnessEvent"}))
        out = adjust(AdjKind::BrightnessContrast, {{"brightness", int(num(d, "Brgh", 0))}, {"contrast", int(num(d, "Cntr", 0))},
                                                   {"legacy", d.value("useLegacy").toBool()}});
    else if (is(ev, {"Lvls", "levels"}) && d.value("Auto").toBool())
        out = menu("Image/Auto Tone");
    else if (is(ev, {"Lvls", "levels"}) && d.value("AuCo").toBool())
        out = menu("Image/Auto Contrast");
    else if (is(ev, {"Crvs", "curves"}) && d.value("Auto").toBool())
        out = menu("Image/Auto Tone");
    // Menu commands
    else if (is(ev, {"FltI", "flattenImage"}))
        out = menu("Layer/Flatten Image");
    else if (is(ev, {"Mrg2", "mergeLayersNew", "mergeLayers"}))
        out = menu("Layer/Merge Down");
    else if (is(ev, {"Dplc", "duplicate"}) && tc == "Lyr ")
        out = menu("Layer/Duplicate Layer");
    else if (is(ev, {"Dlt ", "delete"}) && tc == "Lyr ")
        out = menu("Layer/Delete Layer");
    else if (is(ev, {"Mk  ", "make"}) && tc == "Lyr ")
        out = menu("Layer/New/Layer");
    else if (is(ev, {"Flip", "flip"})) {
        const bool horiz = enumValue(d, "Axis") == "Hrzn";
        out = tc == "Dcmn" || tc.isEmpty() ? menu(horiz ? "Image/Image Rotation/Flip Canvas Horizontal" : "Image/Image Rotation/Flip Canvas Vertical")
                                          : menu(horiz ? "Edit/Transform/Flip Horizontal" : "Edit/Transform/Flip Vertical");
    } else if (is(ev, {"Rtte", "rotateEventEnum"})) {
        const double a = num(d, "Angl", 90);
        const QString which = std::abs(std::abs(a) - 180) < 1 ? "180°" : a > 0 ? "90° Clockwise" : "90° Counter Clockwise";
        out = tc == "Dcmn" || tc.isEmpty() ? menu("Image/Image Rotation/" + which)
                                          : menu(std::abs(std::abs(a) - 180) < 1 ? "Edit/Transform/Rotate 180°"
                                                 : a > 0 ? "Edit/Transform/Rotate 90° Clockwise"
                                                         : "Edit/Transform/Rotate 90° Counter Clockwise");
    } else if (is(ev, {"CnvM", "convertMode"})) {
        const QString t = d.value("T   ").toString();
        if (t == "Grys" || t == "grayscaleMode")
            out = menu("Image/Mode/Grayscale");
        else if (t == "RGBM" || t == "RGBColorMode")
            out = menu("Image/Mode/RGB Color");
        else if (t == "CMYM" || t == "CMYKColorMode")
            out = menu("Image/Mode/CMYK Color");
        else if (t == "LbCM" || t == "labColorMode")
            out = menu("Image/Mode/Lab Color");
        else
            return false;
    } else if (is(ev, {"ImgS", "imageSize"})) {
        out = menu("Image/Image Size");
        out.dialog = true; // the size is chosen when it plays
    } else if (is(ev, {"CnvS", "canvasSize"})) {
        out = menu("Image/Canvas Size");
        out.dialog = true;
    } else if (is(ev, {"Crop", "crop"}))
        out = menu("Image/Crop");
    else if (is(ev, {"Invs", "inverse"}))
        out = menu("Select/Inverse");
    else if (is(ev, {"setd", "set"}) && tc == "Chnl" && (enumValue(d, "T   ") == "None" || d.value("T   ").toString() == "None"))
        out = menu("Select/Deselect");
    else if (is(ev, {"setd", "set"}) && tc == "Chnl" && d.value("T   ").toString() == "Al  ")
        out = menu("Select/All");
    else if (is(ev, {"save"}))
        out = menu("File/Save");
    else if (is(ev, {"Cls ", "close"}))
        out = menu("File/Close");
    else
        return false;
    return true;
}

namespace {
struct Reader {
    const QByteArray& d;
    int pos = 0;
    bool ok = true;
    bool need(int n)
    {
        if (n < 0 || pos + n > d.size())
            ok = false;
        return ok;
    }
    quint32 u32()
    {
        if (!need(4))
            return 0;
        const quint32 v = qFromBigEndian<quint32>(reinterpret_cast<const uchar*>(d.constData() + pos));
        pos += 4;
        return v;
    }
    quint16 u16()
    {
        if (!need(2))
            return 0;
        const quint16 v = qFromBigEndian<quint16>(reinterpret_cast<const uchar*>(d.constData() + pos));
        pos += 2;
        return v;
    }
    quint8 u8()
    {
        if (!need(1))
            return 0;
        return quint8(d[pos++]);
    }
    QString unicode()
    {
        const quint32 n = u32();
        if (n > 100000 || !need(int(n) * 2))
            return {};
        QString s;
        for (quint32 i = 0; i < n; ++i)
            s += QChar(u16());
        while (s.endsWith(QChar(0)))
            s.chop(1);
        return s;
    }
    QByteArray ascii()
    {
        const quint32 n = u32();
        if (n > 100000 || !need(int(n)))
            return {};
        const QByteArray b = d.mid(pos, int(n));
        pos += int(n);
        return b;
    }
};

} // namespace

static bool readSet(Reader& r, ActionSet* out, QString* why, int* unsupported)
{
    const QByteArray& data = r.d;
    ActionSet set;
    set.name = r.unicode();
    r.u8(); // expanded
    const quint32 nActions = r.u32();
    int skipped = 0;
    for (quint32 a = 0; a < nActions && r.ok && a < 10000; ++a) {
        ActionItem item;
        r.u16(); // function key
        r.u8();  // shift
        r.u8();  // command
        r.u16(); // colour
        item.name = r.unicode();
        r.u8(); // expanded
        const quint32 nItems = r.u32();
        for (quint32 i = 0; i < nItems && r.ok && i < 100000; ++i) {
            r.u8(); // expanded
            const bool enabled = r.u8() != 0;
            r.u8(); // has a dialog
            const quint8 dialogOptions = r.u8();
            // The identifier: 'TEXT' + string, or 'long' + 4-letter code.
            if (!r.need(4))
                break;
            const QByteArray type = data.mid(r.pos, 4);
            r.pos += 4;
            QString event;
            if (type == "TEXT") {
                event = QString::fromLatin1(r.ascii());
            } else if (type == "long") {
                if (!r.need(4))
                    break;
                event = QString::fromLatin1(data.mid(r.pos, 4));
                r.pos += 4;
            } else {
                r.ok = false;
                break;
            }
            const QString display = QString::fromUtf8(r.ascii());
            const qint32 hasDesc = qint32(r.u32());
            QVariantMap desc;
            if (hasDesc == -1) {
                PsdDescReader dr{data, r.pos};
                desc = dr.descriptor();
                if (!dr.ok) {
                    r.ok = false;
                    break;
                }
                r.pos = dr.pos;
            }
            ActionStep st;
            if (mapEvent(event, desc, st)) {
                st.enabled = enabled;
                st.dialog = st.dialog || dialogOptions == 2;
            } else {
                st.type = "unsupported";
                st.id = event;
                st.name = "Not available here: " + (display.isEmpty() ? event : display);
                st.enabled = false;
                ++skipped;
            }
            item.steps.push_back(st);
        }
        set.actions.push_back(item);
    }
    if (!r.ok && set.actions.empty()) {
        if (why)
            *why = "The actions file is damaged or uses a layout this program doesn't know.";
        return false;
    }
    if (set.name.isEmpty())
        set.name = "Imported Actions";
    if (unsupported)
        *unsupported += skipped;
    if (!r.ok && why)
        *why = "Part of the file could not be read; the actions before that point were imported.";
    *out = set;
    return true;
}

bool readAll(const QByteArray& data, std::vector<ActionSet>* out, QString* why, int* unsupported)
{
    Reader r{data};
    const quint32 version = r.u32();
    if (!r.ok || (version != 16 && version != 12)) {
        if (why)
            *why = "This isn't a Photoshop actions file this program can read.";
        return false;
    }
    // The palette file starts with the number of sets, a .atn file with its set's name. Both are numbers, so
    // try the first reading and fall back when it doesn't fit.
    const int start = r.pos;
    auto sets = [&](quint32 count, std::vector<ActionSet>* found, QString* w, int* skipped) {
        for (quint32 i = 0; i < count; ++i) {
            ActionSet s;
            if (!readSet(r, &s, w, skipped))
                return false;
            found->push_back(s);
            if (!r.ok)
                return false;
        }
        return true;
    };
    std::vector<ActionSet> found;
    QString w;
    int skipped = 0;
    const bool one = sets(1, &found, &w, &skipped);
    if (!one || found.empty() || r.pos < data.size() - 64) {
        std::vector<ActionSet> all;
        QString w2;
        int skipped2 = 0;
        r.pos = start;
        r.ok = true;
        const quint32 count = r.u32();
        if (count > 0 && count < 10000)
            sets(count, &all, &w2, &skipped2);
        size_t a = 0, b = 0;
        for (const ActionSet& s : found)
            a += s.actions.size();
        for (const ActionSet& s : all)
            b += s.actions.size();
        if (b > a) {
            found = all;
            w = w2;
            skipped = skipped2;
        }
    }
    if (why && !w.isEmpty())
        *why = w;
    if (unsupported)
        *unsupported += skipped;
    out->insert(out->end(), found.begin(), found.end());
    return !found.empty();
}

bool read(const QByteArray& data, ActionSet* out, QString* why, int* unsupported)
{
    std::vector<ActionSet> all;
    int skipped = 0;
    if (!readAll(data, &all, why, &skipped))
        return false;
    *out = all.front();
    if (unsupported)
        *unsupported = skipped;
    return true;
}

} // namespace Atn
