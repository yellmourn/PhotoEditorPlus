#include "PsdNative.h"

#include "Channels.h"
#include "PsdDescriptor.h"
#include "PsdKeep.h"
#include "SmartObject.h"
#include "TextEngine.h"
#include "VectorPath.h"

#include <QCryptographicHash>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFontInfo>
#include <QHash>
#include <QMutex>
#include <QRawFont>
#include <QUuid>

#include <array>
#include <cmath>

QByteArray PsdKeep::checksum(const QImage& img)
{
    QCryptographicHash h(QCryptographicHash::Md5);
    for (int y = 0; y < img.height(); ++y)
        h.addData(QByteArray::fromRawData(reinterpret_cast<const char*>(img.constScanLine(y)), (img.width() * img.depth() + 7) / 8));
    return h.result();
}

namespace PsdNative {

namespace {

const QUuid kSpace = QUuid::fromString(QLatin1String("{6d0c3f0e-5a55-4b0e-9d6d-0a6c1f6a7b11}"));

QString guid(const QByteArray& seed)
{
    return QUuid::createUuidV5(kSpace, seed).toString(QUuid::WithoutBraces).toLower();
}

int byte(double v) { return std::clamp(int(std::lround(v)), 0, 255); }

// ---------------------------------------------------------------- text engine data

// Writes the PostScript-like text that describes a type layer's runs.
class Engine
{
public:
    QByteArray out = "\n\n";

    void open(const char* key = nullptr)
    {
        if (key)
            line(QByteArray("/") + key);
        line("<<");
        ++m_indent;
    }
    void close()
    {
        --m_indent;
        line(">>");
    }
    void openList(const char* key) { line(QByteArray("/") + key + " ["); }
    void closeList() { line("]"); }
    void num(const char* key, double v) { line(QByteArray("/") + key + ' ' + real(v)); }
    void whole(const char* key, int v) { line(QByteArray("/") + key + ' ' + QByteArray::number(v)); }
    void yes(const char* key, bool v) { line(QByteArray("/") + key + (v ? " true" : " false")); }
    void nums(const char* key, const std::vector<double>& v)
    {
        QByteArray l = QByteArray("/") + key + " [";
        for (double x : v)
            l += ' ' + real(x);
        line(l + " ]");
    }
    void wholes(const char* key, const std::vector<int>& v)
    {
        QByteArray l = QByteArray("/") + key + " [";
        for (int x : v)
            l += ' ' + QByteArray::number(x);
        line(l + " ]");
    }
    void text(const char* key, const QString& s)
    {
        QByteArray l = QByteArray("/") + key + " (\xfe\xff";
        for (QChar c : s) {
            for (char b : {char(c.unicode() >> 8), char(c.unicode() & 0xff)}) {
                if (b == '(' || b == ')' || b == '\\')
                    l += '\\';
                l += b;
            }
        }
        line(l + ')');
    }
    void color(const char* key, const QColor& c)
    {
        open(key);
        whole("Type", 1);
        nums("Values", {c.alphaF(), c.redF(), c.greenF(), c.blueF()});
        close();
    }

private:
    static QByteArray real(double v)
    {
        if (std::fabs(v) < 5e-6)
            v = 0;
        QByteArray s = QByteArray::number(v, 'f', 5);
        while (s.endsWith('0') && !s.endsWith(".0"))
            s.chop(1);
        if (s.startsWith("0.") && s != "0.0")
            s.remove(0, 1);
        else if (s.startsWith("-0."))
            s.remove(1, 1);
        return s;
    }
    void line(const QByteArray& s)
    {
        out += QByteArray(m_indent, '\t') + s + '\n';
    }
    int m_indent = 0;
};

void paragraphProperties(Engine& e, const ParaStyle& p, double toPx, bool hyphenate)
{
    // Photoshop's order: left, right, center, last line left / right / center, all.
    static const int just[7] = {0, 2, 1, 3, 5, 4, 6};
    e.open("Properties");
    e.whole("Justification", just[std::clamp(p.align, 0, 6)]);
    e.num("FirstLineIndent", p.indentFirst * toPx);
    e.num("StartIndent", p.indentLeft * toPx);
    e.num("EndIndent", p.indentRight * toPx);
    e.num("SpaceBefore", p.spaceBefore * toPx);
    e.num("SpaceAfter", p.spaceAfter * toPx);
    e.yes("AutoHyphenate", hyphenate);
    e.whole("HyphenatedWordSize", 6);
    e.whole("PreHyphen", 2);
    e.whole("PostHyphen", 2);
    e.whole("ConsecutiveHyphens", 8);
    e.num("Zone", 36);
    e.nums("WordSpacing", {0.8, 1.0, 1.33});
    e.nums("LetterSpacing", {0, 0, 0});
    e.nums("GlyphSpacing", {1, 1, 1});
    e.num("AutoLeading", 1.2);
    e.whole("LeadingType", 0);
    e.yes("Hanging", false);
    e.yes("Burasagari", false);
    e.whole("KinsokuOrder", 0);
    e.yes("EveryLineComposer", false);
    e.close();
}

void styleSheetData(Engine& e, const CharStyle& s, int font, double toPx, bool upright = false)
{
    e.open("StyleSheetData");
    e.whole("Font", font);
    e.num("FontSize", s.size * toPx);
    e.yes("FauxBold", s.fauxBold);
    e.yes("FauxItalic", s.fauxItalic);
    e.yes("AutoLeading", s.leading <= 0);
    e.num("Leading", (s.leading > 0 ? s.leading : s.size * 1.2) * toPx);
    e.num("HorizontalScale", s.hScale / 100);
    e.num("VerticalScale", s.vScale / 100);
    e.whole("Tracking", s.tracking);
    e.yes("AutoKerning", s.kerning != 0);
    e.whole("Kerning", 0);
    e.num("BaselineShift", s.baselineShift * toPx);
    e.whole("FontCaps", s.allCaps ? 2 : s.smallCaps ? 1 : 0);
    e.whole("FontBaseline", s.superscript ? 1 : s.subscript ? 2 : 0);
    e.yes("Underline", s.underline);
    e.yes("Strikethrough", s.strike);
    e.yes("Ligatures", s.openType & OtLigatures);
    e.yes("DLigatures", s.openType & OtDiscretionary);
    e.whole("BaselineDirection", s.tcy ? 3 : upright && !s.rotateRoman ? 1 : 2); // (1 = Latin letters upright in vertical type)
    e.num("Tsume", 0);
    e.whole("StyleRunAlignment", 2);
    e.whole("Language", 0);
    e.yes("NoBreak", false);
    e.color("FillColor", s.color);
    e.color("StrokeColor", Qt::black);
    e.yes("FillFlag", true);
    e.yes("StrokeFlag", false);
    e.yes("FillFirst", true);
    e.whole("YUnderline", 1);
    e.num("OutlineWidth", 1);
    e.whole("CharacterDirection", 0);
    e.yes("HindiNumbers", false);
    e.whole("Kashida", 1);
    e.whole("DiacriticPos", 2);
    e.close();
}

void adjustments(Engine& e)
{
    e.open("Adjustments");
    e.nums("Axis", {1, 0, 1});
    e.nums("XY", {0, 0});
    e.close();
}

void resources(Engine& e, const char* key, const QStringList& fonts, const CharStyle& normal)
{
    struct Kinsoku { const char* name; const char16_t* noStart; const char16_t* noEnd; };
    static const Kinsoku kinsoku[2] = {
        {"PhotoshopKinsokuHard",
         u"\u3001\u3002\uff0c\uff0e\u30fb\uff1a\uff1b\uff1f\uff01\u30fc\u2015\u2019\u201d\uff09\u3015\uff3d\uff5d\u3009\u300b\u300d\u300f\u3011"
         u"\u30fd\u30fe\u309d\u309e\u3005\u3041\u3043\u3045\u3047\u3049\u3063\u3083\u3085\u3087\u308e\u30a1\u30a3\u30a5\u30a7\u30a9\u30c3\u30e3"
         u"\u30e5\u30e7\u30ee\u30f5\u30f6\u309b\u309c?!)]},.:;\u2103\u2109\u00a2\uff05\u2030",
         u"\u2018\u201c\uff08\u3014\uff3b\uff5b\u3008\u300a\u300c\u300e\u3010([{\uffe5\uff04\u00a3\uff20\u00a7\u3012\uff03"},
        {"PhotoshopKinsokuSoft",
         u"\u3001\u3002\uff0c\uff0e\u30fb\uff1a\uff1b\uff1f\uff01\u2019\u201d\uff09\u3015\uff3d\uff5d\u3009\u300b\u300d\u300f\u3011\u30fd\u30fe"
         u"\u309d\u309e\u3005",
         u"\u2018\u201c\uff08\u3014\uff3b\uff5b\u3008\u300a\u300c\u300e\u3010"}};
    e.open(key);
    e.openList("KinsokuSet");
    for (const Kinsoku& k : kinsoku) {
        e.open();
        e.text("Name", QString::fromLatin1(k.name));
        e.text("NoStart", QString::fromUtf16(k.noStart));
        e.text("NoEnd", QString::fromUtf16(k.noEnd));
        e.text("Keep", QString::fromUtf16(u"\u2015\u2025"));
        e.text("Hanging", QString::fromUtf16(u"\u3001\u3002.,"));
        e.close();
    }
    e.closeList();
    e.openList("MojiKumiSet");
    for (int i = 1; i <= 4; ++i) {
        e.open();
        e.text("InternalName", QString("Photoshop6MojiKumiSet%1").arg(i));
        e.close();
    }
    e.closeList();
    e.whole("TheNormalStyleSheet", 0);
    e.whole("TheNormalParagraphSheet", 0);
    e.openList("ParagraphSheetSet");
    e.open();
    e.text("Name", "Normal RGB");
    e.whole("DefaultStyleSheet", 0);
    paragraphProperties(e, ParaStyle(), 1, true);
    e.close();
    e.closeList();
    e.openList("StyleSheetSet");
    e.open();
    e.text("Name", "Normal RGB");
    styleSheetData(e, normal, 0, 1);
    e.close();
    e.closeList();
    e.openList("FontSet");
    for (const QString& f : fonts) {
        e.open();
        e.text("Name", f);
        e.whole("Script", 0);
        e.whole("FontType", f.startsWith("AdobeInvis") ? 0 : 1);
        e.whole("Synthetic", 0);
        e.close();
    }
    e.closeList();
    e.num("SuperscriptSize", .583);
    e.num("SuperscriptPosition", .333);
    e.num("SubscriptSize", .583);
    e.num("SubscriptPosition", .333);
    e.num("SmallCapSize", .7);
    e.close();
}

QByteArray engineData(const TextData& d, double dpi)
{
    const double toPx = dpi / 72.0;
    // The invisible font comes last, as in files made by the original program.
    QStringList fonts;
    std::vector<int> fontOf;
    for (const StyleRun& r : d.runs) {
        const QString ps = postScriptName(r.style);
        if (!fonts.contains(ps))
            fonts << ps;
        fontOf.push_back(int(fonts.indexOf(ps)));
    }
    if (fonts.isEmpty())
        fonts << postScriptName(d.typingStyle);
    fonts << "AdobeInvisFont";

    const QString text = QString(d.text).replace('\n', '\r') + '\r';
    Engine e;
    e.open();
    e.open("EngineDict");
    e.open("Editor");
    e.text("Text", text);
    e.close();

    e.open("ParagraphRun");
    e.open("DefaultRunData");
    e.open("ParagraphSheet");
    e.whole("DefaultStyleSheet", 0);
    e.open("Properties");
    e.close();
    e.close();
    adjustments(e);
    e.close();
    e.openList("RunArray");
    std::vector<int> lengths;
    for (int i = 0; i < d.paragraphCount(); ++i) {
        const auto [from, to] = d.paragraphRange(i);
        lengths.push_back(to - from + 1); // with its line break
        const ParaStyle& p = d.para(i);
        e.open();
        e.open("ParagraphSheet");
        e.whole("DefaultStyleSheet", 0);
        paragraphProperties(e, p, toPx, p.hyphenate);
        e.close();
        adjustments(e);
        e.close();
    }
    e.closeList();
    e.wholes("RunLengthArray", lengths);
    e.whole("IsJoinable", 1);
    e.close();

    e.open("StyleRun");
    e.open("DefaultRunData");
    e.open("StyleSheet");
    e.open("StyleSheetData");
    e.close();
    e.close();
    e.close();
    e.openList("RunArray");
    lengths.clear();
    for (size_t i = 0; i < d.runs.size(); ++i) {
        lengths.push_back(d.runs[i].length + (i + 1 == d.runs.size() ? 1 : 0));
        e.open();
        e.open("StyleSheet");
        styleSheetData(e, d.runs[i].style, fontOf[i], toPx, d.vertical);
        e.close();
        e.close();
    }
    e.closeList();
    e.wholes("RunLengthArray", lengths);
    e.whole("IsJoinable", 2);
    e.close();

    e.open("GridInfo");
    e.yes("GridIsOn", false);
    e.yes("ShowGrid", false);
    e.num("GridSize", 18);
    e.num("GridLeading", 22);
    e.color("GridColor", QColor(0, 0, 255));
    e.color("GridLeadingFillColor", QColor(0, 0, 255));
    e.yes("AlignLineHeightToGridFlags", false);
    e.close();
    static const int aa[5] = {0, 4, 1, 2, 3}; // none, sharp, crisp, strong, smooth
    e.whole("AntiAlias", aa[std::clamp(d.antiAlias, 0, 4)]);
    e.yes("UseFractionalGlyphWidths", true);
    e.open("Rendered");
    e.whole("Version", 1);
    e.open("Shapes");
    e.whole("WritingDirection", d.vertical ? 2 : 0);
    e.openList("Children");
    e.open();
    e.whole("ShapeType", d.boxText ? 1 : 0);
    e.whole("Procession", d.vertical ? 1 : 0);
    e.open("Lines");
    e.whole("WritingDirection", d.vertical ? 2 : 0);
    e.openList("Children");
    e.closeList();
    e.close();
    e.open("Cookie");
    e.open("Photoshop");
    e.whole("ShapeType", d.boxText ? 1 : 0);
    if (d.boxText)
        e.nums("BoxBounds", {0, 0, d.box.width(), d.box.height()});
    else
        e.nums("PointBase", {0, 0});
    e.open("Base");
    e.whole("ShapeType", d.boxText ? 1 : 0);
    e.nums("TransformPoint0", {1, 0});
    e.nums("TransformPoint1", {0, 1});
    e.nums("TransformPoint2", {0, 0});
    e.close();
    e.close();
    e.close();
    e.close();
    e.closeList();
    e.close();
    e.close();
    e.close();
    const CharStyle normal; // the document's default text settings
    resources(e, "ResourceDict", fonts, normal);
    resources(e, "DocumentResources", fonts, normal);
    e.close();
    return e.out;
}

// Reads the PostScript name (name id 6) from a font's name table.
QString nameTablePostScript(const QByteArray& t)
{
    auto u16 = [&t](int at) { return at + 2 <= t.size() ? int(qFromBigEndian<quint16>(reinterpret_cast<const uchar*>(t.constData() + at))) : 0; };
    const int count = u16(2), strings = u16(4);
    QString mac;
    for (int i = 0; i < count; ++i) {
        const int r = 6 + i * 12;
        if (u16(r + 6) != 6)
            continue;
        const QByteArray raw = t.mid(strings + u16(r + 10), u16(r + 8));
        if (u16(r) == 3 || u16(r) == 0) {
            QString s;
            for (int k = 0; k + 1 < raw.size(); k += 2)
                s += QChar(ushort((uchar(raw[k]) << 8) | uchar(raw[k + 1])));
            if (!s.isEmpty())
                return s;
        } else {
            mac = QString::fromLatin1(raw);
        }
    }
    return mac;
}

PsdObj rectObj(const QByteArray& cls, const QRectF& r, const QByteArray& unit, bool versioned = false)
{
    PsdObj o(cls);
    if (versioned)
        o.lng("unitValueQuadVersion", 1);
    return o.unit("Top ", unit, r.top()).unit("Left", unit, r.left()).unit("Btom", unit, r.bottom()).unit("Rght", unit, r.right());
}

PsdObj plainWarp()
{
    return PsdObj("warp")
        .enumv("warpStyle", "warpStyle", "warpNone")
        .doub("warpValue", 0)
        .doub("warpPerspective", 0)
        .doub("warpPerspectiveOther", 0)
        .enumv("warpRotate", "Ornt", "Hrzn");
}

PsdObj smartWarp(const SmartObjectData& d)
{
    const double w = std::max(1, d.source.width()), h = std::max(1, d.source.height());
    const bool mesh = d.mesh.size() == 16;
    PsdObj o("warp");
    o.enumv("warpStyle", "warpStyle", mesh ? "warpCustom" : "warpNone")
        .doub("warpValue", 0)
        .doub("warpPerspective", 0)
        .doub("warpPerspectiveOther", 0)
        .enumv("warpRotate", "Ornt", "Hrzn")
        .obj("bounds", rectObj("Rctn", QRectF(0, 0, w, h), "#Pxl"))
        .lng("uOrder", 4)
        .lng("vOrder", 4);
    if (mesh) {
        std::vector<double> xs, ys;
        for (const QPointF& p : d.mesh) {
            xs.push_back(p.x());
            ys.push_back(p.y());
        }
        o.obj("customEnvelopeWarp", PsdObj("customEnvelopeWarp").points("meshPoints", xs, ys));
    }
    return o;
}

std::vector<double> corners(const QPolygonF& q)
{
    std::vector<double> v;
    for (int i = 0; i < 4; ++i) {
        v.push_back(q.value(i).x());
        v.push_back(q.value(i).y());
    }
    return v;
}

} // namespace

QColor color(const QVariantMap& c)
{
    auto has = [&c](const char* k) { return c.contains(QLatin1String(k)); };
    auto val = [&c](const char* k) { return c.value(QLatin1String(k)).toDouble(); };
    if (has("Rd  "))
        return QColor(byte(val("Rd  ")), byte(val("Grn ")), byte(val("Bl  ")));
    if (has("redFloat"))
        return QColor(byte(val("redFloat") * 255), byte(val("greenFloat") * 255), byte(val("blueFloat") * 255));
    if (has("H   "))
        return QColor::fromHsvF(float(std::fmod(std::fmod(val("H   "), 360.0) + 360.0, 360.0) / 360.0),
                                float(std::clamp(val("Strt") / 100.0, 0.0, 1.0)), float(std::clamp(val("Brgh") / 100.0, 0.0, 1.0)))
            .toRgb();
    if (has("Cyn "))
        return QColor(Channels::cmykToRgb(byte(val("Cyn ") * 2.55), byte(val("Mgnt") * 2.55), byte(val("Ylw ") * 2.55),
                                          byte(val("Blck") * 2.55)));
    if (has("Gry ")) {
        const int g = byte(255 - val("Gry ") * 2.55); // percent of ink
        return QColor(g, g, g);
    }
    if (has("Lmnc"))
        return QColor(Channels::labToRgb(val("Lmnc"), val("A   "), val("B   ")));
    return QColor();
}

// ------------------------------------------------------------------ type

QString postScriptName(const CharStyle& s)
{
    static QMutex mutex;
    static QHash<QString, QString> cache;
    QMutexLocker lock(&mutex);
    if (QFontDatabase::hasFamily(s.family)) {
        const QString key = s.family + '|' + s.style;
        auto it = cache.constFind(key);
        if (it == cache.constEnd()) {
            const QRawFont raw = QRawFont::fromFont(QFontDatabase::font(s.family, s.style, 12));
            it = cache.insert(key, nameTablePostScript(raw.fontTable("name")));
        }
        if (!it.value().isEmpty())
            return it.value();
    }
    if (!s.psName.isEmpty())
        return s.psName;
    // Fonts every Windows PC has, for when they aren't installed here.
    static const std::pair<const char*, std::array<const char*, 4>> known[] = {
        {"Arial", {"ArialMT", "Arial-BoldMT", "Arial-ItalicMT", "Arial-BoldItalicMT"}},
        {"Times New Roman", {"TimesNewRomanPSMT", "TimesNewRomanPS-BoldMT", "TimesNewRomanPS-ItalicMT", "TimesNewRomanPS-BoldItalicMT"}},
        {"Courier New", {"CourierNewPSMT", "CourierNewPS-BoldMT", "CourierNewPS-ItalicMT", "CourierNewPS-BoldItalicMT"}},
    };
    for (const auto& [family, names] : known)
        if (s.family == family)
            return names[size_t(s.style.contains("Bold") + 2 * (s.style.contains("Italic") || s.style.contains("Oblique")))];
    QString f = s.family, st = s.style;
    f.remove(' ');
    st.remove(' ');
    return st.isEmpty() || st == "Regular" ? f : f + '-' + st;
}

QByteArray textBlock(const TextData& data, double dpi)
{
    if (data.onPath || data.text.isEmpty())
        return {};
    TextData d = data;
    // Bullets and numbers are typed characters there.
    int number = 0;
    for (int i = 0; i < d.paragraphCount(); ++i) {
        const int list = d.para(i).list;
        number = list == 2 ? number + 1 : 0;
        if (!list)
            continue;
        const int at = d.paragraphRange(i).first;
        d.insert(at, list == 1 ? QString::fromUtf16(u"\u2022 ") : QString("%1. ").arg(number), d.styleAt(at));
    }
    d.normalize();

    const TextLayout layout(d, dpi);
    const QRectF frame = d.boxText ? QRectF(QPointF(0, 0), d.box) : layout.frame();
    const QRectF ink = layout.paintBounds();
    static const char* aa[5] = {"Anno", "antiAliasSharp", "AnCr", "AnSt", "AnSm"};

    PsdDescWriter w;
    w.u16(1);
    const QTransform& t = d.transform;
    for (double v : {t.m11(), t.m12(), t.m21(), t.m22(), t.dx(), t.dy()})
        w.f64(v);
    w.u16(50);
    w.d += PsdObj("TxLr")
               .text("Txt ", QString(d.text).replace('\n', '\r'))
               .enumv("textGridding", "textGridding", "None")
               .enumv("Ornt", "Ornt", d.vertical ? "Vrtc" : "Hrzn")
               .enumv("AntA", "Annt", aa[std::clamp(d.antiAlias, 0, 4)])
               .obj("bounds", rectObj("bounds", frame, "#Pnt"))
               .obj("boundingBox", rectObj("boundingBox", ink, "#Pnt"))
               .lng("TextIndex", 0)
               .data("EngineData", engineData(d, dpi))
               .versioned();
    w.u16(1);
    static const char* warps[] = {"warpNone", "warpArc", "warpArcLower", "warpArcUpper", "warpArch", "warpBulge",
                                  "warpShellLower", "warpShellUpper", "warpFlag", "warpWave", "warpFish", "warpRise",
                                  "warpFisheye", "warpInflate", "warpSqueeze", "warpTwist"};
    w.d += PsdObj("warp")
               .enumv("warpStyle", "warpStyle", warps[std::clamp(int(d.warp.style), 0, 15)])
               .doub("warpValue", d.warp.style == WarpStyle::None ? 0 : d.warp.bend)
               .doub("warpPerspective", d.warp.hDistort)
               .doub("warpPerspectiveOther", d.warp.vDistort)
               .enumv("warpRotate", "Ornt", d.warp.vertical ? "Vrtc" : "Hrzn")
               .versioned();
    for (int i = 0; i < 4; ++i)
        w.u32(0); // four floats, always zero in current files
    return w.d;
}

QByteArray moveTextBlock(const QByteArray& tysh, double dx, double dy)
{
    if (tysh.size() < 50 || (dx == 0 && dy == 0))
        return tysh;
    QByteArray out = tysh;
    int at = 34; // the last two numbers of the transform
    for (double delta : {dx, dy}) {
        quint64 u = qFromBigEndian<quint64>(reinterpret_cast<const uchar*>(out.constData() + at));
        double v;
        std::memcpy(&v, &u, 8);
        v += delta;
        std::memcpy(&u, &v, 8);
        qToBigEndian<quint64>(u, reinterpret_cast<uchar*>(out.data() + at));
        at += 8;
    }
    return out;
}

// ------------------------------------------------------------------ fills, shapes

PsdObj gradient(const FillData& f)
{
    std::vector<PsdObj> colors, alphas;
    GradientDef d = f.gradientDef();
    if (d.noise) {
        // The random colours as ordinary stops, so they look the same everywhere.
        QGradientStops some;
        const QGradientStops all = d.stops();
        for (int i = 0; i < all.size(); i += 4)
            some.push_back(all[i]);
        some.push_back(all.last());
        d = GradientDef::fromStops(some);
    }
    auto at = [](double pos) { return int(std::lround(std::clamp(pos, 0.0, 1.0) * 4096)); };
    auto mid = [](double m) { return int(std::lround(std::clamp(m, 0.05, 0.95) * 100)); };
    for (const auto& st : d.colors)
        colors.push_back(PsdObj("Clrt")
                             .rgb("Clr ", st.color.red(), st.color.green(), st.color.blue())
                             .enumv("Type", "Clry", "UsrS")
                             .lng("Lctn", at(st.pos))
                             .lng("Mdpn", mid(st.mid)));
    for (const auto& st : d.alphas)
        alphas.push_back(PsdObj("TrnS").unit("Opct", "#Prc", st.alpha * 100).lng("Lctn", at(st.pos)).lng("Mdpn", mid(st.mid)));
    return PsdObj("Grdn", "Gradient")
        .text("Nm  ", "Custom")
        .enumv("GrdF", "GrdF", "CstS")
        .doub("Intr", f.gradient ? d.smoothness * 4096 : 4096)
        .list("Clrs", colors)
        .list("Trns", alphas);
}

std::pair<QByteArray, PsdObj> fillContent(const FillData& f)
{
    if (f.type == FillData::Gradient) {
        static const char* types[5] = {"Lnr ", "Rdl ", "Angl", "Rflc", "Dmnd"};
        return {"GdFl", PsdObj()
                            .unit("Angl", "#Ang", f.angle)
                            .enumv("Type", "GrdT", types[std::clamp(f.gradientStyle, 0, 4)])
                            .boolean("Rvrs", f.reverse)
                            .boolean("Algn", f.alignLayer)
                            .unit("Scl ", "#Prc", f.scale)
                            .obj("Grad", gradient(f))};
    }
    if (f.type == FillData::Pattern && !f.pattern.isNull())
        return {"PtFl", PsdObj()
                            .unit("Scl ", "#Prc", f.scale)
                            .boolean("Algn", true)
                            .obj("Ptrn", PsdObj("Ptrn").text("Nm  ", f.patternName).text("Idnt", patternId(f.pattern)))};
    return {"SoCo", PsdObj().rgb("Clr ", f.color.red(), f.color.green(), f.color.blue())};
}

QByteArray strokeBlock(const ShapeData& s, double dpi)
{
    static const char* caps[3] = {"strokeStyleButtCap", "strokeStyleRoundCap", "strokeStyleSquareCap"};
    static const char* joins[3] = {"strokeStyleMiterJoin", "strokeStyleRoundJoin", "strokeStyleBevelJoin"};
    static const char* aligns[3] = {"strokeStyleAlignInside", "strokeStyleAlignCenter", "strokeStyleAlignOutside"};
    const StrokeStyle& k = s.stroke;
    return PsdObj("strokeStyle")
        .lng("strokeStyleVersion", 2)
        .boolean("strokeEnabled", k.enabled)
        .boolean("fillEnabled", s.fillEnabled)
        .unit("strokeStyleLineWidth", "#Pxl", k.width)
        .unit("strokeStyleLineDashOffset", "#Pnt", 0)
        .doub("strokeStyleMiterLimit", 100)
        .enumv("strokeStyleLineCapType", "strokeStyleLineCapType", caps[std::clamp(k.cap, 0, 2)])
        .enumv("strokeStyleLineJoinType", "strokeStyleLineJoinType", joins[std::clamp(k.join, 0, 2)])
        .enumv("strokeStyleLineAlignment", "strokeStyleLineAlignment", aligns[std::clamp(k.align, 0, 2)])
        .boolean("strokeStyleScaleLock", false)
        .boolean("strokeStyleStrokeAdjust", false)
        .units("strokeStyleLineDashSet", "#Nne", std::vector<double>(k.dash.begin(), k.dash.end()))
        .enumv("strokeStyleBlendMode", "BlnM", "Nrml")
        .unit("strokeStyleOpacity", "#Prc", k.color.alphaF() * 100)
        .obj("strokeStyleContent", PsdObj("solidColorLayer").rgb("Clr ", k.color.red(), k.color.green(), k.color.blue()))
        .doub("strokeStyleResolution", dpi)
        .versioned();
}

QByteArray originBlock(const ShapeData& s, double dpi)
{
    if ((s.kind != 1 && s.kind != 2) || s.box.isEmpty())
        return {};
    // Only while the path is still that live shape.
    const QRectF b = s.path.bounds();
    if (std::fabs(b.left() - s.box.left()) > 0.6 || std::fabs(b.top() - s.box.top()) > 0.6 ||
        std::fabs(b.right() - s.box.right()) > 0.6 || std::fabs(b.bottom() - s.box.bottom()) > 0.6)
        return {};
    PsdObj k;
    k.lng("keyOriginType", s.kind == 2 ? 5 : s.radius > 0 ? 2 : 1).doub("keyOriginResolution", dpi);
    if (s.kind == 1 && s.radius > 0) {
        PsdObj radii("radii");
        radii.lng("unitValueQuadVersion", 1);
        for (const char* corner : {"topRight", "topLeft", "bottomLeft", "bottomRight"})
            radii.unit(corner, "#Pxl", s.radius);
        k.obj("keyOriginRRectRadii", radii);
    }
    k.obj("keyOriginShapeBBox", rectObj("unitRect", s.box, "#Pxl", true)).lng("keyOriginIndex", 0);
    PsdDescWriter w;
    w.u32(1);
    return w.d + PsdObj().list("keyDescriptorList", {k}).versioned();
}

// ------------------------------------------------------------------ patterns

QString patternId(const QImage& tile)
{
    return guid("pattern" + QByteArray::number(tile.width()) + 'x'
                + PsdKeep::checksum(tile.convertToFormat(QImage::Format_ARGB32_Premultiplied)));
}

QByteArray patternEntry(const QImage& tile, const QString& name, const QString& id)
{
    const QImage img = tile.convertToFormat(QImage::Format_ARGB32);
    const int w = img.width(), h = img.height();
    if (w <= 0 || h <= 0 || w > 32767 || h > 32767)
        return {};
    PsdDescWriter mem;
    for (int v : {0, 0, h, w})
        mem.u32(quint32(v));
    mem.u32(24); // room for 24 colour channels, then the two mask channels
    for (int i = 0; i < 26; ++i) {
        const int channel = i < 3 ? i : i == 25 ? 3 : -1; // red, green, blue ... transparency
        if (channel < 0) {
            mem.u32(0);
            continue;
        }
        mem.u32(1);
        mem.u32(quint32(4 + 16 + 2 + 1 + w * h));
        mem.u32(8);
        for (int v : {0, 0, h, w})
            mem.u32(quint32(v));
        mem.u16(8);
        mem.d.append('\0'); // not compressed
        for (int y = 0; y < h; ++y) {
            const QRgb* l = reinterpret_cast<const QRgb*>(img.constScanLine(y));
            for (int x = 0; x < w; ++x)
                mem.d.append(char(channel == 0 ? qRed(l[x]) : channel == 1 ? qGreen(l[x]) : channel == 2 ? qBlue(l[x]) : qAlpha(l[x])));
        }
    }
    PsdDescWriter p;
    p.u32(1);
    p.u32(3); // RGB
    p.u16(quint16(h));
    p.u16(quint16(w));
    p.unicode(name.isEmpty() ? QString("Pattern") : name);
    const QByteArray key = id.toLatin1();
    p.d.append(char(key.size()));
    p.d.append(key);
    p.u32(3);
    p.u32(quint32(mem.d.size()));
    p.d.append(mem.d);
    return p.d;
}

// ------------------------------------------------------------------ smart objects

QString smartId(const QString& uid, const QByteArray& contents)
{
    const QUuid u = QUuid::fromString(uid);
    if (!u.isNull() && uid.size() == 36)
        return uid.toLower();
    return guid("smart" + uid.toUtf8() + QCryptographicHash::hash(contents, QCryptographicHash::Md5));
}

QByteArray placedBlock(const SmartObjectData& d, const QPolygonF& quad, const QString& id, double dpi)
{
    PsdDescWriter w;
    w.d = "soLD";
    w.u32(4);
    const PsdObj time = PsdObj().lng("numerator", 0).lng("denominator", 600);
    const std::vector<double> q = corners(quad);
    w.d += PsdObj()
               .text("Idnt", id)
               .text("placed", QUuid::createUuid().toString(QUuid::WithoutBraces).toLower())
               .lng("PgNm", 1)
               .lng("totalPages", 1)
               .lng("Crop", 1)
               .obj("frameStep", time)
               .obj("duration", time)
               .lng("frameCount", 1)
               .lng("Annt", 16)
               .lng("Type", 2)
               .doubles("Trnf", q)
               .doubles("nonAffineTransform", q)
               .obj("warp", smartWarp(d))
               .obj("Sz  ", PsdObj("Pnt ").doub("Wdth", d.source.width()).doub("Hght", d.source.height()))
               .unit("Rslt", "#Rsl", dpi)
               .lng("comp", -1)
               .obj("compInfo", PsdObj().lng("compID", -1).lng("originalCompID", -1))
               .versioned();
    return w.d;
}

QByteArray placedBlockOld(const SmartObjectData& d, const QPolygonF& quad, const QString& id)
{
    PsdDescWriter w;
    w.d = "plcL";
    w.u32(3);
    const QByteArray key = id.toLatin1();
    w.d.append(char(key.size()));
    w.d.append(key);
    for (int v : {1, 1, 16, 2}) // page, pages, anti-alias policy, raster
        w.u32(quint32(v));
    for (double v : corners(quad))
        w.f64(v);
    w.u32(0);
    w.d += (d.mesh.size() == 16 ? smartWarp(d)
                                : plainWarp()
                                      .obj("bounds", rectObj("Rctn", QRectF(0, 0, d.source.width(), d.source.height()), "#Pxl"))
                                      .lng("uOrder", 4)
                                      .lng("vOrder", 4))
               .versioned();
    return w.d;
}

QByteArray embeddedFile(const SmartObjectData& d, const QString& id)
{
    QString name = QFileInfo(d.fileName).fileName();
    if (name.isEmpty())
        name = "Contents.psb";
    const QString ext = QFileInfo(name).suffix().toLower();
    const QByteArray type = ext == "png" ? "png " : ext == "jpg" || ext == "jpeg" ? "JPEG" : ext == "psb" ? "8BPB"
                          : ext == "psd" ? "8BPS" : ext == "tif" || ext == "tiff" ? "TIFF" : ext == "pdf" ? "PDF " : "    ";
    PsdDescWriter w;
    w.d = "liFD";
    w.u32(2);
    const QByteArray key = id.toLatin1();
    w.d.append(char(key.size()));
    w.d.append(key);
    w.unicode(name);
    w.d.append(type);
    w.u32(0);
    w.u32(quint32(quint64(d.contents.size()) >> 32));
    w.u32(quint32(d.contents.size()));
    w.d.append('\0'); // no page settings
    w.d.append(d.contents);
    return w.d;
}

QByteArray movePlaced(const QByteArray& key, const QByteArray& block, const QPolygonF& quad)
{
    if (quad.size() < 4)
        return block;
    QByteArray out = block;
    const std::vector<double> q = corners(quad);
    auto put = [&out](int at, double v) {
        quint64 u;
        std::memcpy(&u, &v, 8);
        qToBigEndian<quint64>(u, reinterpret_cast<uchar*>(out.data() + at));
    };
    if (key == "PlLd") {
        if (block.size() < 9)
            return block;
        const int at = 9 + uchar(block[8]) + 16;
        if (at + 64 <= out.size())
            for (int i = 0; i < 8; ++i)
                put(at + i * 8, q[size_t(i)]);
        return out;
    }
    for (const QByteArray& name : {QByteArray("Trnf"), QByteArray("nonAffineTransform")}) {
        const QByteArray mark = name + QByteArray("VlLs\0\0\0\x08", 8) + "doub";
        const int at = int(out.indexOf(mark));
        if (at < 0 || at + mark.size() + 8 * 12 - 4 > out.size())
            continue;
        for (int i = 0; i < 8; ++i)
            put(int(at + mark.size()) + i * 12, q[size_t(i)]);
    }
    return out;
}

// ------------------------------------------------------------------ artboards

QByteArray artboardBlock(const QRect& frame, const QColor& c)
{
    const int kind = c.alpha() == 0 ? 3 : c == QColor(Qt::white) ? 1 : c == QColor(Qt::black) ? 2 : 4;
    return PsdObj("artboard")
        .obj("artboardRect", PsdObj("classFloatRect")
                                 .doub("Top ", frame.top())
                                 .doub("Left", frame.left())
                                 .doub("Btom", frame.top() + frame.height())
                                 .doub("Rght", frame.left() + frame.width()))
        .doubles("guideIndeces", {})
        .text("artboardPresetName", QString())
        .rgb("Clr ", c.red(), c.green(), c.blue())
        .lng("artboardBackgroundType", kind)
        .versioned();
}

} // namespace PsdNative
