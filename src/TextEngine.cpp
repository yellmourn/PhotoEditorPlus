#include "TextEngine.h"
#include "FilterUtil.h"
#include "VectorPath.h"
#include "PsdNative.h"
#include "Spell.h"
#include "TextFlow.h"
#include <QPaintEngine>
#include <QLocale>
#include <QDateTime>
#include <QTextList>
#include "PsdDescriptor.h"

#include <QAbstractTextDocumentLayout>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QHash>
#include <QMutex>
#include <QJsonArray>
#include <QPainter>
#include <QPen>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextLayout>
#include <QRawFont>
#include <QGlyphRun>
#include <QtEndian>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {
constexpr double kPi = 3.14159265358979323846;
}

// ================================================================ styles

bool CharStyle::operator==(const CharStyle& o) const
{
    return family == o.family && style == o.style && size == o.size && leading == o.leading && kerning == o.kerning &&
           tracking == o.tracking && hScale == o.hScale && vScale == o.vScale && baselineShift == o.baselineShift &&
           color == o.color && fauxBold == o.fauxBold && fauxItalic == o.fauxItalic && allCaps == o.allCaps &&
           smallCaps == o.smallCaps && superscript == o.superscript && subscript == o.subscript &&
           underline == o.underline && strike == o.strike && openType == o.openType && stylisticSet == o.stylisticSet &&
           axes == o.axes && tsume == o.tsume && tcy == o.tcy && rotateRoman == o.rotateRoman;
}

QJsonObject CharStyle::toJson() const
{
    QJsonObject o;
    o["family"] = family;
    o["style"] = style;
    o["size"] = size;
    o["leading"] = leading;
    o["kerning"] = kerning;
    o["tracking"] = tracking;
    o["hScale"] = hScale;
    o["vScale"] = vScale;
    o["baseline"] = baselineShift;
    o["color"] = color.name(QColor::HexArgb);
    int flags = 0;
    const bool f[] = {fauxBold, fauxItalic, allCaps, smallCaps, superscript, subscript, underline, strike};
    for (int i = 0; i < 8; ++i)
        if (f[i])
            flags |= 1 << i;
    o["flags"] = flags;
    if (openType != 3)
        o["ot"] = openType;
    if (stylisticSet)
        o["ss"] = stylisticSet;
    if (!axes.isEmpty())
        o["axes"] = axes;
    if (!psName.isEmpty())
        o["ps"] = psName;
    if (tsume)
        o["tsume"] = tsume;
    if (tcy)
        o["tcy"] = true;
    if (rotateRoman)
        o["rotRoman"] = true;
    return o;
}

CharStyle CharStyle::fromJson(const QJsonObject& o)
{
    CharStyle s;
    s.family = o["family"].toString(s.family);
    s.style = o["style"].toString(s.style);
    s.size = o["size"].toDouble(s.size);
    s.leading = o["leading"].toDouble(0);
    s.kerning = o["kerning"].toInt(1);
    s.tracking = o["tracking"].toInt(0);
    s.hScale = o["hScale"].toDouble(100);
    s.vScale = o["vScale"].toDouble(100);
    s.baselineShift = o["baseline"].toDouble(0);
    s.color = QColor(o["color"].toString("#ff000000"));
    const int flags = o["flags"].toInt(0);
    bool* f[] = {&s.fauxBold, &s.fauxItalic, &s.allCaps, &s.smallCaps, &s.superscript, &s.subscript, &s.underline, &s.strike};
    for (int i = 0; i < 8; ++i)
        *f[i] = flags & (1 << i);
    s.openType = o["ot"].toInt(3);
    s.stylisticSet = std::clamp(o["ss"].toInt(0), 0, 20);
    s.axes = o["axes"].toString();
    s.psName = o["ps"].toString();
    s.tsume = std::clamp(o["tsume"].toInt(0), 0, 100);
    s.tcy = o["tcy"].toBool();
    s.rotateRoman = o["rotRoman"].toBool();
    return s;
}

void applyCharField(CharStyle& s, CharField f, const QVariant& v)
{
    switch (f) {
    case CharField::Family: s.family = v.toString(); s.psName.clear(); break;
    case CharField::Style: s.style = v.toString(); s.psName.clear(); break;
    case CharField::Size: s.size = std::clamp(v.toDouble(), 0.1, 1296.0); break;
    case CharField::Leading: s.leading = std::max(0.0, v.toDouble()); break;
    case CharField::Kerning: s.kerning = v.toInt(); break;
    case CharField::Tracking: s.tracking = std::clamp(v.toInt(), -1000, 10000); break;
    case CharField::HScale: s.hScale = std::clamp(v.toDouble(), 1.0, 1000.0); break;
    case CharField::VScale: s.vScale = std::clamp(v.toDouble(), 1.0, 1000.0); break;
    case CharField::Baseline: s.baselineShift = v.toDouble(); break;
    case CharField::Color: s.color = v.value<QColor>(); break;
    case CharField::FauxBold: s.fauxBold = v.toBool(); break;
    case CharField::FauxItalic: s.fauxItalic = v.toBool(); break;
    case CharField::AllCaps: s.allCaps = v.toBool(); if (s.allCaps) s.smallCaps = false; break;
    case CharField::SmallCaps: s.smallCaps = v.toBool(); if (s.smallCaps) s.allCaps = false; break;
    case CharField::Superscript: s.superscript = v.toBool(); if (s.superscript) s.subscript = false; break;
    case CharField::Subscript: s.subscript = v.toBool(); if (s.subscript) s.superscript = false; break;
    case CharField::Underline: s.underline = v.toBool(); break;
    case CharField::Strike: s.strike = v.toBool(); break;
    case CharField::OpenType: s.openType = v.toInt(); break;
    case CharField::StylisticSet: s.stylisticSet = std::clamp(v.toInt(), 0, 20); break;
    case CharField::Axes: s.axes = v.toString(); break;
    case CharField::Tsume: s.tsume = std::clamp(v.toInt(), 0, 100); break;
    case CharField::TateChuYoko: s.tcy = v.toBool(); break;
    case CharField::RotateRoman: s.rotateRoman = v.toBool(); break;
    }
}

bool openTypeSupported()
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
    return true;
#else
    return false;
#endif
}

QMap<QString, double> parseAxes(const QString& s)
{
    QMap<QString, double> m;
    for (const QString& part : s.split(';', Qt::SkipEmptyParts)) {
        const int eq = part.indexOf('=');
        if (eq != 4)
            continue;
        bool ok = false;
        const double v = part.mid(eq + 1).toDouble(&ok);
        if (ok)
            m.insert(part.left(4), v);
    }
    return m;
}

QString formatAxes(const QMap<QString, double>& m)
{
    QStringList parts;
    for (auto it = m.begin(); it != m.end(); ++it)
        parts << it.key() + "=" + QString::number(it.value(), 'g', 6);
    return parts.join(';');
}

bool ParaStyle::operator==(const ParaStyle& o) const
{
    return align == o.align && indentLeft == o.indentLeft && indentRight == o.indentRight &&
           indentFirst == o.indentFirst && spaceBefore == o.spaceBefore && spaceAfter == o.spaceAfter &&
           hyphenate == o.hyphenate && list == o.list && direction == o.direction && kinsoku == o.kinsoku &&
           mojikumi == o.mojikumi;
}

QJsonObject ParaStyle::toJson() const
{
    QJsonObject o;
    o["align"] = align;
    o["left"] = indentLeft;
    o["right"] = indentRight;
    o["first"] = indentFirst;
    o["before"] = spaceBefore;
    o["after"] = spaceAfter;
    o["hyphenate"] = hyphenate;
    if (list)
        o["list"] = list;
    if (direction)
        o["direction"] = direction;
    if (kinsoku != 2)
        o["kinsoku"] = kinsoku;
    if (mojikumi)
        o["mojikumi"] = mojikumi;
    return o;
}

ParaStyle ParaStyle::fromJson(const QJsonObject& o)
{
    ParaStyle p;
    p.align = o["align"].toInt(0);
    p.indentLeft = o["left"].toDouble();
    p.indentRight = o["right"].toDouble();
    p.indentFirst = o["first"].toDouble();
    p.spaceBefore = o["before"].toDouble();
    p.spaceAfter = o["after"].toDouble();
    p.hyphenate = o["hyphenate"].toBool();
    p.list = std::clamp(o["list"].toInt(0), 0, 2);
    p.direction = std::clamp(o["direction"].toInt(0), 0, 2);
    p.kinsoku = std::clamp(o["kinsoku"].toInt(2), 0, 2);
    p.mojikumi = std::clamp(o["mojikumi"].toInt(0), 0, 1);
    return p;
}

void applyParaField(ParaStyle& s, ParaField f, const QVariant& v)
{
    switch (f) {
    case ParaField::Align: s.align = std::clamp(v.toInt(), 0, 6); break;
    case ParaField::IndentLeft: s.indentLeft = v.toDouble(); break;
    case ParaField::IndentRight: s.indentRight = v.toDouble(); break;
    case ParaField::IndentFirst: s.indentFirst = v.toDouble(); break;
    case ParaField::SpaceBefore: s.spaceBefore = v.toDouble(); break;
    case ParaField::SpaceAfter: s.spaceAfter = v.toDouble(); break;
    case ParaField::Hyphenate: s.hyphenate = v.toBool(); break;
    case ParaField::List: s.list = std::clamp(v.toInt(), 0, 2); break;
    case ParaField::Direction: s.direction = std::clamp(v.toInt(), 0, 2); break;
    case ParaField::Kinsoku: s.kinsoku = std::clamp(v.toInt(), 0, 2); break;
    case ParaField::Mojikumi: s.mojikumi = std::clamp(v.toInt(), 0, 1); break;
    }
}

QStringList warpStyleNames()
{
    return {"None", "Arc", "Arc Lower", "Arc Upper", "Arch", "Bulge", "Shell Lower", "Shell Upper", "Flag", "Wave",
            "Fish", "Rise", "Fisheye", "Inflate", "Squeeze", "Twist"};
}

// ================================================================ TextData

int TextData::paragraphAt(int pos) const
{
    pos = std::clamp(pos, 0, int(text.size()));
    return int(QStringView(text).left(pos).count('\n'));
}

std::pair<int, int> TextData::paragraphRange(int index) const
{
    int start = 0;
    for (int i = 0; i < index; ++i) {
        const int nl = int(text.indexOf('\n', start));
        if (nl < 0)
            return {int(text.size()), int(text.size())};
        start = nl + 1;
    }
    int end = int(text.indexOf('\n', start));
    if (end < 0)
        end = int(text.size());
    return {start, end};
}

CharStyle TextData::styleAt(int pos) const
{
    if (text.isEmpty() || runs.empty())
        return typingStyle;
    int ch = std::clamp(pos - 1, 0, int(text.size()) - 1);
    if (pos > 0 && pos - 1 < text.size() && text[pos - 1] == '\n' && pos < text.size())
        ch = pos; // start of a paragraph: use the paragraph's first character
    int acc = 0;
    for (const StyleRun& r : runs) {
        if (ch < acc + r.length)
            return r.style;
        acc += r.length;
    }
    return runs.back().style;
}

ParaStyle& TextData::para(int index)
{
    if (paras.empty())
        paras.resize(1);
    return paras[size_t(std::clamp(index, 0, int(paras.size()) - 1))];
}

const ParaStyle& TextData::para(int index) const
{
    static const ParaStyle def;
    if (paras.empty())
        return def;
    return paras[size_t(std::clamp(index, 0, int(paras.size()) - 1))];
}

void TextData::insert(int pos, const QString& s, const CharStyle& style)
{
    if (s.isEmpty())
        return;
    pos = std::clamp(pos, 0, int(text.size()));
    normalize();
    // Split the run at pos and put the new run in between.
    std::vector<StyleRun> out;
    int acc = 0;
    bool done = false;
    for (const StyleRun& r : runs) {
        if (!done && pos >= acc && pos <= acc + r.length) {
            const int before = pos - acc;
            if (before > 0)
                out.push_back({before, r.style});
            out.push_back({int(s.size()), style});
            if (r.length - before > 0)
                out.push_back({r.length - before, r.style});
            done = true;
        } else {
            out.push_back(r);
        }
        acc += r.length;
    }
    if (!done)
        out.push_back({int(s.size()), style});
    runs = out;
    // New paragraphs copy the style of the one they were split from.
    const int p = paragraphAt(pos);
    const int newParas = int(s.count('\n'));
    if (paras.empty())
        paras.resize(1);
    const ParaStyle ps = para(p);
    paras.insert(paras.begin() + std::min<size_t>(size_t(p) + 1, paras.size()), size_t(newParas), ps);
    text.insert(pos, s);
    normalize();
}

void TextData::remove(int pos, int length)
{
    pos = std::clamp(pos, 0, int(text.size()));
    length = std::clamp(length, 0, int(text.size()) - pos);
    if (length == 0)
        return;
    normalize();
    const int p = paragraphAt(pos);
    const int gone = int(QStringView(text).mid(pos, length).count('\n'));
    if (gone > 0 && size_t(p + 1) < paras.size())
        paras.erase(paras.begin() + p + 1, paras.begin() + std::min<size_t>(paras.size(), size_t(p + 1 + gone)));
    int acc = 0;
    for (StyleRun& r : runs) {
        const int a = std::max(acc, pos), b = std::min(acc + r.length, pos + length);
        acc += r.length;
        if (b > a)
            r.length -= b - a;
    }
    if (!runs.empty() && text.size() == length)
        typingStyle = runs.front().style;
    text.remove(pos, length);
    normalize();
}

void TextData::replace(int pos, int length, const QString& s)
{
    const CharStyle st = styleAt(pos + 1);
    // Insert first, so a paragraph or text that empties in between keeps its styles.
    insert(pos + length, s, st);
    remove(pos, length);
}

void TextData::setShape(const QPainterPath& shape)
{
    const QRectF b = shape.boundingRect();
    if (b.width() < 1 || b.height() < 1)
        return;
    path = shape.translated(-b.topLeft());
    transform = QTransform::fromTranslate(b.left(), b.top()) * transform;
    box = b.size();
    boxText = inShape = true;
    onPath = vertical = false;
}

void TextData::resizeBox(const QSizeF& size)
{
    if (inShape && box.width() > 0 && box.height() > 0)
        path = QTransform::fromScale(size.width() / box.width(), size.height() / box.height()).map(path);
    box = size;
}

void TextData::applyChar(int from, int to, const std::function<void(CharStyle&)>& f)
{
    if (from > to)
        std::swap(from, to);
    from = std::clamp(from, 0, int(text.size()));
    to = std::clamp(to, 0, int(text.size()));
    if (from == to)
        return;
    normalize();
    std::vector<StyleRun> out;
    int acc = 0;
    for (const StyleRun& r : runs) {
        const int a = acc, b = acc + r.length;
        acc = b;
        const int s = std::max(a, from), e = std::min(b, to);
        if (e <= s) {
            out.push_back(r);
            continue;
        }
        if (s > a)
            out.push_back({s - a, r.style});
        StyleRun mid{e - s, r.style};
        f(mid.style);
        out.push_back(mid);
        if (b > e)
            out.push_back({b - e, r.style});
    }
    runs = out;
    normalize();
}

void TextData::applyPara(int from, int to, const std::function<void(ParaStyle&)>& f)
{
    normalize();
    const int a = paragraphAt(std::min(from, to)), b = paragraphAt(std::max(from, to));
    for (int i = a; i <= b; ++i)
        f(para(i));
}

void TextData::normalize()
{
    int total = 0;
    std::vector<StyleRun> out;
    for (const StyleRun& r : runs) {
        if (r.length <= 0)
            continue;
        if (!out.empty() && out.back().style == r.style)
            out.back().length += r.length;
        else
            out.push_back(r);
        total += r.length;
    }
    if (total < text.size()) {
        if (out.empty())
            out.push_back({int(text.size()) - total, typingStyle});
        else
            out.back().length += int(text.size()) - total;
    } else if (total > text.size()) {
        int extra = total - int(text.size());
        while (extra > 0 && !out.empty()) {
            const int cut = std::min(extra, out.back().length);
            out.back().length -= cut;
            extra -= cut;
            if (out.back().length == 0)
                out.pop_back();
        }
    }
    runs = out;
    const size_t n = size_t(paragraphCount());
    if (paras.empty())
        paras.resize(1);
    if (paras.size() != n)
        paras.resize(n, paras.back());
}

QString TextData::layerName() const
{
    QString n = text.section('\n', 0, 0).simplified();
    if (n.size() > 40)
        n = n.left(40);
    return n.isEmpty() ? QString("Type Layer") : n;
}

QJsonObject TextData::toJson() const
{
    QJsonObject o;
    o["version"] = 1;
    o["text"] = text;
    QJsonArray r;
    for (const StyleRun& s : runs) {
        QJsonObject j = s.style.toJson();
        j["length"] = s.length;
        r.append(j);
    }
    o["runs"] = r;
    QJsonArray p;
    for (const ParaStyle& s : paras)
        p.append(s.toJson());
    o["paras"] = p;
    o["typing"] = typingStyle.toJson();
    o["box"] = boxText;
    o["boxW"] = box.width();
    o["boxH"] = box.height();
    o["vertical"] = vertical;
    o["aa"] = antiAlias;
    o["xf"] = QJsonArray{transform.m11(), transform.m12(), transform.m13(), transform.m21(), transform.m22(),
                         transform.m23(), transform.m31(), transform.m32(), transform.m33()};
    o["warp"] = QJsonArray{int(warp.style), warp.vertical, warp.bend, warp.hDistort, warp.vDistort};
    if (soften > 0)
        o["soft"] = soften;
    if (!language.isEmpty())
        o["lang"] = language;
    if (inShape)
        o["inShape"] = true;
    if (onPath || inShape) {
        QJsonArray pe;
        for (int i = 0; i < path.elementCount(); ++i) {
            const QPainterPath::Element e = path.elementAt(i);
            pe.append(int(e.type));
            pe.append(e.x);
            pe.append(e.y);
        }
        o["path"] = pe;
        o["pathStart"] = pathStart;
        o["pathFlip"] = pathFlip;
    }
    o["rx"] = rasterOffset.x();
    o["ry"] = rasterOffset.y();
    return o;
}

TextData TextData::fromJson(const QJsonObject& o)
{
    TextData d;
    d.text = o["text"].toString();
    for (const QJsonValue& v : o["runs"].toArray()) {
        const QJsonObject j = v.toObject();
        d.runs.push_back({j["length"].toInt(), CharStyle::fromJson(j)});
    }
    for (const QJsonValue& v : o["paras"].toArray())
        d.paras.push_back(ParaStyle::fromJson(v.toObject()));
    d.typingStyle = CharStyle::fromJson(o["typing"].toObject());
    d.boxText = o["box"].toBool();
    d.box = QSizeF(o["boxW"].toDouble(), o["boxH"].toDouble());
    d.vertical = o["vertical"].toBool();
    d.antiAlias = o["aa"].toInt(2);
    const QJsonArray x = o["xf"].toArray();
    if (x.size() == 9)
        d.transform = QTransform(x[0].toDouble(), x[1].toDouble(), x[2].toDouble(), x[3].toDouble(), x[4].toDouble(),
                                 x[5].toDouble(), x[6].toDouble(), x[7].toDouble(), x[8].toDouble());
    const QJsonArray w = o["warp"].toArray();
    if (w.size() == 5)
        d.warp = {WarpStyle(std::clamp(w[0].toInt(), 0, 15)), w[1].toBool(), w[2].toInt(), w[3].toInt(), w[4].toInt()};
    d.rasterOffset = QPoint(o["rx"].toInt(), o["ry"].toInt());
    d.language = o["lang"].toString();
    d.soften = std::clamp(o["soft"].toDouble(), 0.0, 100.0);
    if (o.contains("path")) {
        const QJsonArray pe = o["path"].toArray();
        QPainterPath pp;
        for (int i = 0; i + 2 < pe.size(); i += 3) {
            const int t = pe[i].toInt();
            const QPointF pt(pe[i + 1].toDouble(), pe[i + 2].toDouble());
            if (t == QPainterPath::MoveToElement)
                pp.moveTo(pt);
            else if (t == QPainterPath::LineToElement)
                pp.lineTo(pt);
            else if (t == QPainterPath::CurveToElement && i + 8 < pe.size()) {
                const QPointF c2(pe[i + 4].toDouble(), pe[i + 5].toDouble());
                const QPointF e(pe[i + 7].toDouble(), pe[i + 8].toDouble());
                pp.cubicTo(pt, c2, e);
                i += 6;
            }
        }
        d.path = pp;
        d.inShape = o["inShape"].toBool() && !pp.isEmpty() && d.boxText;
        d.onPath = !pp.isEmpty() && !d.inShape;
        d.pathStart = o["pathStart"].toDouble();
        d.pathFlip = o["pathFlip"].toBool();
    }
    d.normalize();
    return d;
}

// ================================================================ layout

TextLayout::TextLayout(const TextData& data, double dpi)
    : m_data(data), m_dpi(dpi > 1 ? dpi : 72.0), m_device(TextEngine::makeDevice(QSize(4, 4)))
{
    if (m_data.onPath)
        layoutPath();
    else if (m_data.vertical)
        layoutVertical();
    else
        layoutHorizontal();
}

void TextLayout::layoutPath()
{
    layoutHorizontal();
    m_pathLen = m_data.path.length();
    double xBase = 0;
    double asc = 0, desc = 0;
    for (QTextBlock b = m_doc->begin(); b.isValid(); b = b.next()) {
        QTextLayout* tl = b.layout();
        if (!tl)
            continue;
        double blockW = 0;
        for (int li = 0; li < tl->lineCount(); ++li) {
            const QTextLine line = tl->lineAt(li);
            for (int i = line.textStart(); i < line.textStart() + line.textLength(); ++i) {
                const int pos = b.position() + i;
                if (pos >= int(m_data.text.size()))
                    break;
                const CharStyle st = m_data.styleAt(pos + 1);
                PChar c;
                c.pos = pos;
                c.x0 = xBase + line.cursorToX(i);
                c.x1 = xBase + line.cursorToX(i + 1);
                if (c.x1 < c.x0)
                    std::swap(c.x0, c.x1);
                c.shift = raiseOf(st);
                c.font = fontFor(st);
                c.color = st.color;
                c.ch = m_data.text.at(pos);
                c.outline = st.fauxBold;
                const QFontMetricsF fm(c.font, &m_device);
                asc = std::max(asc, fm.ascent());
                desc = std::max(desc, fm.descent());
                m_pchars.push_back(c);
            }
            // The shaped glyphs of this line, one style run at a time (glyph runs carry no colour).
            const int lineEnd = line.textStart() + line.textLength();
            const double baseY = line.y() + line.ascent();
            for (int i = line.textStart(); i < lineEnd;) {
                const int pos = b.position() + i;
                if (pos >= int(m_data.text.size()))
                    break;
                const CharStyle st = m_data.styleAt(pos + 1);
                int j = i + 1;
                while (j < lineEnd && b.position() + j < int(m_data.text.size()) && m_data.styleAt(b.position() + j + 1) == st)
                    ++j;
                for (const QGlyphRun& gr : line.glyphRuns(i, j - i)) {
                    const QList<quint32> idx = gr.glyphIndexes();
                    const QList<QPointF> ps = gr.positions();
                    const QRawFont rf = gr.rawFont();
                    const QList<QPointF> adv = rf.advancesForGlyphIndexes(idx);
                    for (int k = 0; k < idx.size() && k < ps.size(); ++k)
                        m_pglyphs.push_back({rf, idx[k], xBase + ps[k].x(), k < adv.size() ? adv[k].x() : 0.0, ps[k].y() - baseY,
                                             raiseOf(st), st.color, st.fauxBold});
                }
                i = j;
            }
            blockW = std::max(blockW, line.naturalTextWidth());
        }
        // A new paragraph continues after a space's width.
        xBase += blockW + (b.next().isValid() ? QFontMetricsF(fontFor(m_data.styleAt(b.position() + 1)), &m_device).horizontalAdvance(' ') : 0);
        if (b.next().isValid()) {
            // The paragraph break itself, so the caret can sit there.
            PChar brk{b.position() + b.length() - 1, xBase - 1, xBase, 0, QFont(), QColor(), QChar('\n'), false};
            m_pchars.push_back(brk);
        }
    }
    if (asc <= 0) {
        const QFontMetricsF fm(fontFor(m_data.styleAt(0)), &m_device);
        asc = fm.ascent();
        desc = fm.descent();
    }
    m_pathAscent = asc;
    m_pathDescent = desc;
    // Alignment around the start point.
    double shift = m_data.pathStart;
    switch (m_data.para(0).align) {
    case 1: case 4: shift -= xBase / 2; break;
    case 2: case 5: shift -= xBase; break;
    default: break;
    }
    for (PChar& c : m_pchars) {
        c.x0 += shift;
        c.x1 += shift;
    }
    for (PGlyph& g : m_pglyphs)
        g.x += shift;
    m_pathEnd = shift + xBase;
}

bool TextLayout::pathPose(double s, QPointF* pt, double* rot, bool clampEnds) const
{
    if (m_pathLen <= 0)
        return false;
    const QPainterPath& P = m_data.path;
    const bool closed = P.elementCount() > 1 &&
                        QLineF(QPointF(P.elementAt(0)), QPointF(P.elementAt(P.elementCount() - 1))).length() < 0.01;
    if (m_data.pathFlip)
        s = m_pathLen - s;
    if (closed) {
        s = std::fmod(s, m_pathLen);
        if (s < 0)
            s += m_pathLen;
    } else if (s < 0 || s > m_pathLen) {
        if (!clampEnds)
            return false;
        s = std::clamp(s, 0.0, m_pathLen);
    }
    const double t = P.percentAtLength(s);
    *pt = P.pointAtPercent(t);
    *rot = -P.angleAtPercent(t) + (m_data.pathFlip ? 180.0 : 0.0);
    return true;
}

QPolygonF TextLayout::charQuad(const PChar& c) const
{
    QPointF pt;
    double rot = 0;
    const double mid = (c.x0 + c.x1) / 2;
    if (!pathPose(mid, &pt, &rot, true))
        return {};
    QTransform t;
    t.translate(pt.x(), pt.y());
    t.rotate(rot);
    const double hw = (c.x1 - c.x0) / 2;
    return t.map(QPolygonF(QRectF(-hw, -m_pathAscent - c.shift, hw * 2, m_pathAscent + m_pathDescent)));
}

TextLayout::~TextLayout() = default;

namespace {
// Measurements Qt doesn't give, as a share of the type size.
struct FontNumbers {
    double lowest = 0.2;                      // how far the lowest letter reaches below the baseline
    double underline = 0.106, thick = 0.073;  // middle of the underline below the baseline, and its thickness
};

FontNumbers fontNumbers(const QFont& f)
{
    static QHash<QString, FontNumbers> cache;
    static QMutex mutex;
    QMutexLocker lock(&mutex);
    const QString key = f.family() + '|' + f.styleName() + '|' + QString::number(f.weight()) + (f.italic() ? "i" : "");
    auto it = cache.find(key);
    if (it != cache.end())
        return *it;
    FontNumbers n;
    const QRawFont raw = QRawFont::fromFont(f);
    const QByteArray head = raw.fontTable("head"), post = raw.fontTable("post");
    auto num = [](const QByteArray& t, int at) { return qFromBigEndian<qint16>(reinterpret_cast<const uchar*>(t.constData() + at)); };
    if (head.size() >= 44) {
        const double em = std::max<int>(16, quint16(num(head, 18)));
        n.lowest = std::clamp(-num(head, 38) / em, 0.0, 1.0);
        if (post.size() >= 12 && num(post, 10) > 0) {
            n.underline = std::clamp(-num(post, 8) / em, 0.0, 0.5);
            n.thick = std::clamp(num(post, 10) / em, 0.01, 0.3);
        }
    }
    return *cache.insert(key, n);
}

// Whether the font has its own letters for an OpenType feature ("smcp" = real small capitals).
[[maybe_unused]] bool hasFeature(const QFont& f, const char* tag)
{
    static QHash<QString, bool> cache;
    static QMutex mutex;
    QMutexLocker lock(&mutex);
    const QString key = f.family() + '|' + f.styleName() + '|' + QString::number(f.weight()) + (f.italic() ? "i|" : "|") + tag;
    auto it = cache.find(key);
    if (it != cache.end())
        return *it;
    const QByteArray t = QRawFont::fromFont(f).fontTable("GSUB");
    bool found = false;
    if (t.size() >= 10) {
        auto u16 = [&t](int at) { return at + 2 <= t.size() ? int(qFromBigEndian<quint16>(reinterpret_cast<const uchar*>(t.constData() + at))) : 0; };
        const int list = u16(6), count = u16(list);
        for (int i = 0; i < count && !found; ++i)
            found = t.mid(list + 2 + i * 6, 4) == QByteArray(tag);
    }
    cache.insert(key, found);
    return found;
}
} // namespace

// The gap after each letter: thousandths of the type size, stretched along with the letters.
double TextLayout::trackingOf(const CharStyle& s) const
{
    return (s.tracking / 1000.0 + (s.fauxBold ? kFauxBold : 0)) * pointsToPixels(s.size) * s.hScale / 100.0;
}

// How far letters are raised, in pixels: the baseline shift plus super- or subscript.
double TextLayout::raiseOf(const CharStyle& s) const
{
    const double script = s.superscript ? kScriptShift : s.subscript ? -kScriptShift : 0.0;
    return pointsToPixels(s.baselineShift + s.size * script);
}

QFont TextLayout::fontFor(const CharStyle& s) const
{
    QFont f = QFontDatabase::font(s.family, s.style, 12);
    if (f.family().compare(s.family, Qt::CaseInsensitive) != 0) {
        f = QFont(s.family);
        // Another font stands in: it should at least be as heavy and as slanted.
        f.setBold(s.style.contains("Bold", Qt::CaseInsensitive) || s.style.contains("Black", Qt::CaseInsensitive));
        f.setItalic(s.style.contains("Italic", Qt::CaseInsensitive) || s.style.contains("Oblique", Qt::CaseInsensitive));
    }
    if (s.fauxItalic) {
        f.setStyleName(QString());
        f.setItalic(true);
    }
    const double small = s.superscript || s.subscript ? kScriptSize : 1.0;
    f.setPointSizeF(std::max(0.1, s.size * small * s.vScale / 100.0) * m_dpi / TextEngine::kDeviceDpi);
    f.setStretch(std::clamp(int(std::lround(100.0 * s.hScale / std::max(1.0, s.vScale))), 1, 4000));
    f.setKerning(s.kerning != 0);
    if (trackingOf(s) != 0)
        f.setLetterSpacing(QFont::AbsoluteSpacing, trackingOf(s));
    f.setCapitalization(s.allCaps ? QFont::AllUppercase : s.smallCaps ? QFont::SmallCaps : QFont::MixedCase);
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
    {
        static const char* names[] = {"liga", "calt", "dlig", "swsh", "salt", "titl", "ordn", "frac", "onum"};
        for (int i = 0; i < 9; ++i) {
            const bool on = s.openType & (1 << i);
            const bool defOn = i < 2;
            if (on != defOn)
                if (const auto tag = QFont::Tag::fromString(QLatin1String(names[i])))
                    f.setFeature(*tag, on ? 1 : 0);
        }
        if (s.stylisticSet > 0)
            if (const auto tag = QFont::Tag::fromString(QString("ss%1").arg(s.stylisticSet, 2, 10, QChar('0'))))
                f.setFeature(*tag, 1);
        // Real small capitals where the font has them; a little air between all capitals where it asks for it.
        if (s.smallCaps && !s.allCaps && hasFeature(f, "smcp")) {
            f.setCapitalization(QFont::MixedCase);
            f.setFeature(QFont::Tag("smcp"), 1);
        } else if (s.allCaps) {
            f.setFeature(QFont::Tag("cpsp"), 1);
        }
        const QMap<QString, double> ax = parseAxes(s.axes);
        for (auto it = ax.begin(); it != ax.end(); ++it)
            if (const auto tag = QFont::Tag::fromString(it.key()))
                f.setVariableAxis(*tag, float(it.value()));
    }
#endif
    switch (m_data.antiAlias) {
    case 0: f.setStyleStrategy(QFont::NoAntialias); break;
    case 1: f.setHintingPreference(QFont::PreferFullHinting); break;
    case 3: f.setHintingPreference(QFont::PreferVerticalHinting); break;
    case 4: f.setHintingPreference(QFont::PreferNoHinting); break;
    default: break;
    }
    return f;
}

// Upright letters in a column are stretched the other way around: their height runs along the text there.
QFont TextLayout::verticalFont(CharStyle s, bool lying) const
{
    s.tracking = 0; // added between the cells instead
    s.fauxBold = false;
    if (!lying)
        std::swap(s.hScale, s.vScale);
    return fontFor(s);
}

void TextLayout::layoutHorizontal()
{
    m_doc = std::make_unique<QTextDocument>();
    m_doc->setUndoRedoEnabled(false);
    m_doc->setDocumentMargin(0);
    m_doc->documentLayout()->setPaintDevice(&m_device);
    m_doc->setDefaultFont(fontFor(m_data.styleAt(0)));

    auto charFormat = [this](const CharStyle& s) {
        QTextCharFormat f;
        const QFont font = fontFor(s);
        f.setFont(font, QTextCharFormat::FontPropertiesAll);
        f.setForeground(s.color);
        f.setFontStrikeOut(s.strike);
        if (const double raise = raiseOf(s); raise != 0) // Qt wants it as a share of the font's height
            f.setBaselineOffset(raise / std::max(0.1, QFontMetricsF(font, &m_device).height()) * 100.0);
        if (s.fauxBold)
            f.setTextOutline(QPen(s.color, std::max(0.5, pointsToPixels(s.size) * kFauxBold), Qt::SolidLine, Qt::RoundCap,
                                  Qt::RoundJoin));
        return f;
    };

    // The text layout scales block lengths by the device resolution relative to the
    // platform's default; undo that so lengths are document pixels.
#ifdef Q_OS_MACOS
    constexpr double kDefaultDpi = 72.0;
#else
    constexpr double kDefaultDpi = 96.0;
#endif
    const double devScale = m_device.logicalDpiY() / kDefaultDpi;
    auto dev = [devScale](double px) { return px / devScale; };

    QTextCursor c(m_doc.get());
    const int nParas = m_data.paragraphCount();
    // Text inside a shape, hyphenation and looser Asian line breaks need our own line layout.
    bool flow = m_data.boxText && !m_data.onPath && m_data.inShape;
    auto leadingOf = [](const CharStyle& s) { return s.leading > 0 ? s.leading : s.size * s.vScale / 100.0 * 1.2; };
    bool mixedLeading = false;
    for (const StyleRun& run : m_data.runs)
        mixedLeading |= std::abs(leadingOf(run.style) - leadingOf(m_data.runs.front().style)) > 0.01;
    if (m_data.boxText && !m_data.onPath)
        for (int p = 0; p < nParas; ++p) {
            const int end = m_data.paragraphRange(p).second;
            const bool centered = m_data.para(p).align == 1 || m_data.para(p).align == 2;
            flow |= centered && end > 0 && m_data.text[end - 1] == ' ';
            flow |= m_data.para(p).hyphenate || m_data.para(p).kinsoku < 2 || m_data.para(p).align >= 3 || mixedLeading;
        }
    std::vector<TextFlow::Para> flowParas;
    int number = 0;
    const std::vector<double> spacing = asianSpacing();
    QTextList* listForBlock = nullptr;
    {
        // List markers sit in an indent about twice the type size.
        double sz = 12;
        if (!m_data.runs.empty())
            sz = m_data.runs.front().style.size;
        m_doc->setIndentWidth(dev(pointsToPixels(std::max(4.0, sz * 1.8))));
    }
    for (int p = 0; p < nParas; ++p) {
        const auto [start, end] = m_data.paragraphRange(p);
        const ParaStyle& ps = m_data.para(p);
        QTextBlockFormat bf;
        static const Qt::Alignment aligns[] = {Qt::AlignLeft, Qt::AlignHCenter, Qt::AlignRight, Qt::AlignJustify,
                                               Qt::AlignJustify, Qt::AlignJustify, Qt::AlignJustify};
        // Qt only justifies when Justify stands alone.
        const Qt::Alignment align = aligns[std::clamp(ps.align, 0, 6)];
        bf.setAlignment(align == Qt::AlignJustify ? align : align | Qt::AlignAbsolute);
        // Text is shaped by HarfBuzz inside Qt (joined Arabic, Indic clusters, ligatures); the paragraph
        // direction decides the order of words and where a line starts.
        if (ps.direction == 1)
            bf.setLayoutDirection(Qt::LeftToRight);
        else if (ps.direction == 2)
            bf.setLayoutDirection(Qt::RightToLeft);
        bf.setLeftMargin(dev(pointsToPixels(ps.indentLeft)));
        bf.setRightMargin(dev(pointsToPixels(ps.indentRight)));
        bf.setTextIndent(dev(pointsToPixels(ps.indentFirst)));
        // The two spaces add up (Qt alone would take the larger one).
        bf.setTopMargin(p == 0 ? 0 : dev(pointsToPixels(ps.spaceBefore + m_data.para(p - 1).spaceAfter)));
        // Leading: the largest in the paragraph (boxes with several sizes lay out line by line instead).
        double leading = 0;
        for (int i = start; i <= std::max(start, end - 1); ++i)
            leading = std::max(leading, leadingOf(m_data.styleAt(i + 1)));
        if (leading > 0)
            bf.setLineHeight(dev(pointsToPixels(leading)), QTextBlockFormat::FixedHeight);
        const QTextCharFormat first = charFormat(m_data.styleAt(start + 1));
        if (flow) {
            TextFlow::Para fp;
            fp.left = pointsToPixels(ps.indentLeft);
            fp.right = pointsToPixels(ps.indentRight);
            fp.first = pointsToPixels(ps.indentFirst);
            fp.before = pointsToPixels(ps.spaceBefore);
            fp.after = pointsToPixels(ps.spaceAfter);
            fp.leading = pointsToPixels(leading);
            fp.align = bf.alignment();
            fp.last = ps.align == 4 ? Qt::AlignHCenter : ps.align == 5 ? Qt::AlignRight : ps.align == 6 ? Qt::AlignJustify : Qt::AlignLeft;
            fp.lineLeading = [this, leadingOf](int from, int to) {
                double most = 0;
                for (int i = from; i < std::max(to, from + 1); ++i)
                    most = std::max(most, leadingOf(m_data.styleAt(i + 1)));
                return pointsToPixels(most);
            };
            fp.kinsoku = ps.kinsoku;
            fp.hyphenate = ps.hyphenate;
            number = ps.list == 2 ? number + 1 : 0;
            if (ps.list > 0) {
                fp.marker = ps.list == 1 ? QString(QChar(0x2022)) : QString::number(number) + '.';
                fp.markerWidth = pointsToPixels(std::max(4.0, m_data.styleAt(0).size * 1.8));
            }
            flowParas.push_back(fp);
        }
        if (p == 0) {
            c.setBlockFormat(bf);
            c.setBlockCharFormat(first);
        } else {
            c.insertBlock(bf, first);
        }
        // Lists: neighbouring paragraphs of the same kind share one list (so numbers count up).
        if (ps.list > 0 && !m_data.vertical && !flow) {
            const bool cont = p > 0 && m_data.para(p - 1).list == ps.list && listForBlock;
            if (cont) {
                listForBlock->add(c.block());
            } else {
                QTextListFormat lf;
                lf.setStyle(ps.list == 1 ? QTextListFormat::ListDisc : QTextListFormat::ListDecimal);
                lf.setIndent(1);
                listForBlock = c.createList(lf);
            }
        } else {
            listForBlock = nullptr;
        }
        // Insert the paragraph's text run by run.
        int acc = 0;
        for (const StyleRun& r : m_data.runs) {
            const int a = std::max(acc, start), b = std::min(acc + r.length, end);
            acc += r.length;
            for (int i = a; i < b;) {
                // One piece per change of the Asian spacing (usually the whole run).
                const double extra = spacing.empty() ? 0 : spacing[size_t(i)];
                int j = i + 1;
                while (j < b && (spacing.empty() || spacing[size_t(j)] == extra))
                    ++j;
                QTextCharFormat f = charFormat(r.style);
                if (extra != 0) {
                    QFont sf = f.font();
                    sf.setLetterSpacing(QFont::AbsoluteSpacing,
                                        trackingOf(r.style) + extra);
                    f.setFont(sf, QTextCharFormat::FontPropertiesAll);
                }
                c.insertText(m_data.text.mid(i, j - i), f);
                i = j;
            }
        }
    }

    if (flow) {
        auto* layout = new TextFlow(m_doc.get(), flowParas, m_data.box, m_data.inShape ? m_data.path : QPainterPath(),
                                    m_data.language.isEmpty() ? Spell::defaultLanguage() : m_data.language);
        layout->setPaintDevice(&m_device);
        m_doc->setDocumentLayout(layout);
        layout->relayout();
        m_docOffset = QPointF(0, 0);
    } else if (m_data.boxText) {
        m_doc->setTextWidth(std::max(1.0, m_data.box.width()));
    }
    if (m_data.boxText && !m_data.onPath && !m_data.inShape) {
        // The tall letters of the first line touch the top of the box (as in Photoshop), without the line's extra room.
        double y = 0;
        const QTextBlock b = m_doc->begin();
        if (b.layout() && b.layout()->lineCount() > 0) {
            const QTextLine line = b.layout()->lineAt(0);
            const int from = b.position() + line.textStart();
            double tall = 0;
            for (int i = from; i < from + std::max(1, line.textLength()); ++i)
                tall = std::max(tall, -QFontMetricsF(fontFor(m_data.styleAt(i + 1)), &m_device).tightBoundingRect("d").top());
            if (tall > 0)
                y = tall - (b.layout()->position().y() + line.y() + line.ascent());
        }
        m_docOffset = QPointF(0, std::min(0.0, y));
    } else if (!flow) {
        m_doc->setTextWidth(-1);
        const double w = m_doc->idealWidth();
        m_doc->setTextWidth(w + 1);
        double x = 0;
        switch (m_data.para(0).align) {
        case 1: case 4: x = -(w + 1) / 2; break;
        case 2: case 5: x = -(w + 1); break;
        default: break;
        }
        double y = 0;
        const QTextBlock b = m_doc->begin();
        if (b.layout() && b.layout()->lineCount() > 0) {
            const QTextLine line = b.layout()->lineAt(0);
            y = -(b.layout()->position().y() + line.y() + line.ascent());
        }
        m_docOffset = QPointF(x, y);
    }
}

std::vector<double> TextLayout::asianSpacing() const
{
    bool any = false;
    for (const StyleRun& r : m_data.runs)
        any |= r.style.tsume > 0;
    for (const ParaStyle& p : m_data.paras)
        any |= p.mojikumi > 0;
    if (!any)
        return {};
    static const QString closers = QString::fromUtf8("、。，．」』）】〕〉》］｝・：；");
    static const QString openers = QString::fromUtf8("「『（【〔〈《［｛");
    const int n = int(m_data.text.size());
    std::vector<double> out(size_t(n), 0.0);
    int para = 0;
    for (int i = 0; i < n; ++i) {
        const QChar c = m_data.text[i];
        if (c == '\n') {
            ++para;
            continue;
        }
        const CharStyle s = m_data.styleAt(i + 1);
        const double em = pointsToPixels(s.size);
        const bool half = m_data.para(para).mojikumi == 1;
        if (half && closers.contains(c))
            out[size_t(i)] -= em * 0.5;
        else if (half && openers.contains(c) && i > 0 && m_data.text[i - 1] != '\n')
            out[size_t(i - 1)] -= em * 0.5;
        else if (s.tsume > 0 && AsianType::isCjk(c)) {
            // The empty space at both sides of the character, closed up by the chosen share.
            const QFontMetricsF fm(fontFor(s), &m_device);
            const double gap = m_data.vertical ? std::max(0.0, em - fm.tightBoundingRect(c).height())
                                               : std::max(0.0, fm.leftBearing(c)) + std::max(0.0, fm.rightBearing(c));
            out[size_t(i)] -= std::min(gap, em * 0.6) * s.tsume / 100.0;
        }
    }
    return out;
}

// A letter lying on its side is followed by its own width, closed up with the next letter as in a normal line.
double TextLayout::lyingAdvance(int i, const QFontMetricsF& fm, QChar ch) const
{
    const CharStyle s = m_data.styleAt(i + 1);
    if (s.kerning != 0 && i + 1 < int(m_data.text.size()) && m_data.text[i + 1] != '\n' && m_data.styleAt(i + 2) == s) {
        QChar next = m_data.text[i + 1];
        if (s.allCaps || s.smallCaps)
            next = next.toUpper();
        if (!AsianType::isCjk(next))
            return fm.horizontalAdvance(QString(ch) + next) - fm.horizontalAdvance(next);
    }
    return fm.horizontalAdvance(ch);
}

void TextLayout::layoutVertical()
{
    const int nParas = m_data.paragraphCount();
    const std::vector<double> spacing = asianSpacing();
    static const QString turned = QString::fromUtf8("「」『』（）【】〔〕〈〉《》［］｛｝ー〜～…‥—–―＝：；()[]{}<>-=~");
    static const QString corner = QString::fromUtf8("、。，．");
    static const QString smallKana = QString::fromUtf8("ァィゥェォッャュョヮヵヶぁぃぅぇぉっゃゅょゎ");
    double colX = m_data.boxText ? m_data.box.width() : 0;
    bool firstColumn = true;
    int column = 0;
    for (int p = 0; p < nParas; ++p) {
        const auto [start, end] = m_data.paragraphRange(p);
        double maxSize = m_data.styleAt(start + 1).size, leading = 0;
        for (int i = start; i < end; ++i) {
            maxSize = std::max(maxSize, m_data.styleAt(i + 1).size);
            leading = std::max(leading, m_data.styleAt(i + 1).leading);
        }
        const double advance = leading > 0 ? pointsToPixels(leading) : pointsToPixels(maxSize) * 1.2;
        auto newColumn = [&] {
            if (firstColumn)
                colX -= m_data.boxText ? pointsToPixels(maxSize) * 0.358 : 0; // half a capital from the edge
            else
                colX -= advance;
            firstColumn = false;
            ++column;
        };
        newColumn();
        const size_t colStart = m_vchars.size();
        double y = pointsToPixels(m_data.para(p).indentFirst);
        const double colW = pointsToPixels(maxSize);
        auto align = [&](size_t from, double length) {
            const int a = m_data.para(p).align;
            double shift = 0;
            const double room = m_data.boxText ? m_data.box.height() : 0;
            if (a == 1 || a == 4)
                shift = m_data.boxText ? (room - length) / 2 : -length / 2;
            else if (a == 2 || a == 5)
                shift = m_data.boxText ? room - length : -length;
            for (size_t k = from; k < m_vchars.size(); ++k)
                m_vchars[k].rect.translate(0, shift);
        };
        size_t segStart = colStart;
        for (int i = start; i <= end; ++i) {
            if (i == end) {
                m_vchars.push_back({QRectF(colX - colW / 2, y, colW, 0), i, QFont(), QColor(), QChar(), false, 0, {}, false});
                break;
            }
            const CharStyle s = m_data.styleAt(i + 1);
            QChar ch = m_data.text[i];
            if (s.allCaps || s.smallCaps)
                ch = ch.toUpper();
            const double em = pointsToPixels(s.size) * s.hScale / 100.0; // along the column
            const double track = s.tracking / 1000.0 * pointsToPixels(s.size) + (spacing.empty() ? 0 : spacing[size_t(i)]);
            const double shift = raiseOf(s);
            const bool cjk = AsianType::isCjk(ch);
            // Tate-Chu-Yoko: neighbouring characters share one cell, side by side.
            int group = 1;
            if (s.tcy)
                while (i + group < end && m_data.styleAt(i + group + 1).tcy)
                    ++group;
            const bool lying = !s.tcy && (turned.contains(ch) ? cjk || s.rotateRoman || ch.unicode() > 0x2000 : !cjk && s.rotateRoman);
            const QFont f = verticalFont(s, lying);
            const QFontMetricsF fm(f, &m_device);
            const double adv = (lying ? lyingAdvance(i, fm, ch) : ch == ' ' ? fm.horizontalAdvance(ch) : em) + track;
            if (m_data.boxText && ch != ' ' && y + adv > m_data.box.height() && i > start && m_vchars.size() > segStart) {
                // Words stay whole: back to the last space of this column, if there is one.
                size_t keep = m_vchars.size();
                if (!cjk)
                    for (size_t k = m_vchars.size(); k-- > segStart + 1 && !AsianType::isCjk(m_vchars[k].ch);)
                        if (m_vchars[k].ch == ' ') {
                            keep = k + 1;
                            break;
                        }
                if (keep < m_vchars.size()) {
                    i = m_vchars[keep].pos - 1;
                    y = m_vchars[keep].rect.top();
                    m_vchars.resize(keep);
                } else {
                    --i;
                }
                align(segStart, y);
                newColumn();
                segStart = m_vchars.size();
                y = 0;
                continue;
            }
            if (s.tcy) {
                double total = 0;
                std::vector<double> ws;
                for (int k = 0; k < group; ++k) {
                    const QFontMetricsF gm(verticalFont(m_data.styleAt(i + k + 1), false), &m_device);
                    ws.push_back(gm.horizontalAdvance(m_data.text[i + k]));
                    total += ws.back();
                }
                double x = colX - total / 2 + shift;
                for (int k = 0; k < group; ++k) {
                    const CharStyle ks = m_data.styleAt(i + k + 1);
                    VChar vc{QRectF(x, y, ws[size_t(k)], adv), i + k, verticalFont(ks, false), ks.color, m_data.text[i + k], ks.fauxBold, 0, {0, -track / 2}, true};
                    m_vchars.push_back(vc);
                    x += ws[size_t(k)];
                }
                i += group - 1;
                y += adv;
                continue;
            }
            const double w = lying ? pointsToPixels(s.size) * s.vScale / 100.0 : fm.horizontalAdvance(ch);
            VChar vc{QRectF(colX - w / 2 + shift, y, w, adv), i, f, s.color, ch, s.fauxBold, 0, {0, -track / 2}, false};
            if (lying)
                vc.rot = 90;
            else if (corner.contains(ch))
                vc.shift += QPointF(em * 0.55, -em * 0.55);
            else if (smallKana.contains(ch))
                vc.shift += QPointF(em * 0.12, -em * 0.12);
            m_vchars.push_back(vc);
            y += adv;
        }
        align(segStart, y);
    }
    Q_UNUSED(column);
    QRectF r;
    for (const VChar& v : m_vchars)
        r = r.united(v.rect.adjusted(-1, 0, 1, 1));
    m_vframe = m_data.boxText ? QRectF(QPointF(0, 0), m_data.box) : r;
}

QRectF TextLayout::frame() const
{
    if (m_data.onPath) {
        QRectF r;
        for (const PChar& c : m_pchars) {
            const QRectF q = charQuad(c).boundingRect();
            r = r.isNull() ? q : r.united(q);
        }
        if (r.isNull()) {
            QPointF pt;
            double rot;
            if (pathPose(m_data.pathStart, &pt, &rot, true))
                r = QRectF(pt - QPointF(2, m_pathAscent), QSizeF(4, m_pathAscent + m_pathDescent));
        }
        return r;
    }
    if (m_data.boxText)
        return QRectF(QPointF(0, 0), m_data.box);
    if (m_data.vertical)
        return m_vframe;
    return QRectF(m_docOffset, m_doc->size());
}

QRectF TextLayout::paintBounds() const
{
    double maxSize = m_data.typingStyle.size;
    for (const StyleRun& r : m_data.runs)
        maxSize = std::max(maxSize, r.style.size * std::max(r.style.vScale, r.style.hScale) / 100.0 +
                                        std::abs(r.style.baselineShift));
    const double m = pointsToPixels(maxSize) * 0.5 + 2;
    if (m_data.onPath)
        return frame().adjusted(-m, -m, m, m);
    if (m_data.boxText)
        return frame().adjusted(-2, -2, 2, 2);
    return frame().adjusted(-m, -m, m, m);
}

QRectF TextLayout::warpBounds() const
{
    // Photoshop's box around the letters: from 0.858 em above the first baseline to the font's lowest point under the last.
    QRectF box = frame();
    if (m_data.onPath || m_data.vertical || !m_doc)
        return box.isEmpty() ? QRectF(box.topLeft(), QSizeF(1, 1)) : box;
    double top = 1e9, bottom = -1e9, left = 1e9, right = -1e9;
    for (QTextBlock b = m_doc->begin(); b.isValid(); b = b.next())
        for (int li = 0; li < b.layout()->lineCount(); ++li) {
            const QTextLine line = b.layout()->lineAt(li);
            const QPointF at = b.layout()->position() + line.position() + m_docOffset;
            const double base = at.y() + line.ascent();
            const double x0 = b.layout()->position().x() + m_docOffset.x() + line.cursorToX(line.textStart());
            const double x1 = b.layout()->position().x() + m_docOffset.x() + line.cursorToX(line.textStart() + line.textLength());
            left = std::min({left, x0, x1});
            right = std::max({right, x0, x1});
            for (int i = 0; i < std::max(1, line.textLength()); ++i) {
                const CharStyle s = m_data.styleAt(b.position() + line.textStart() + i + 1);
                const double em = pointsToPixels(s.size) * s.vScale / 100.0, raise = raiseOf(s);
                top = std::min(top, base - raise - em * 0.858);
                bottom = std::max(bottom, base - raise + em * fontNumbers(fontFor(s)).lowest);
            }
        }
    if (m_data.boxText) {
        top = std::min(top, 0.0);
        left = 0;
        right = m_data.box.width();
        bottom = m_data.box.height();
    }
    if (right - left < 1 || bottom - top < 1)
        return QRectF(box.topLeft(), box.size().expandedTo(QSizeF(1, 1)));
    return QRectF(left, top, right - left, bottom - top);
}

QLineF TextLayout::caret(int pos) const
{
    pos = std::clamp(pos, 0, int(m_data.text.size()));
    if (m_data.onPath) {
        double s = m_pathEnd;
        for (const PChar& c : m_pchars)
            if (c.pos == pos) {
                s = c.x0;
                break;
            }
        if (m_pchars.empty())
            s = m_pathEnd;
        QPointF pt;
        double rot = 0;
        if (!pathPose(s, &pt, &rot, true))
            return QLineF();
        QTransform t;
        t.translate(pt.x(), pt.y());
        t.rotate(rot);
        return QLineF(t.map(QPointF(0, -m_pathAscent)), t.map(QPointF(0, m_pathDescent)));
    }
    if (m_data.vertical) {
        for (const VChar& v : m_vchars)
            if (v.pos == pos) {
                const double w = std::max(v.rect.width(), 6.0);
                const double cx = v.rect.center().x();
                return QLineF(cx - w / 2 - 2, v.rect.top(), cx + w / 2 + 2, v.rect.top());
            }
        return QLineF();
    }
    const QTextBlock block = m_doc->findBlock(pos);
    QTextLayout* tl = block.layout();
    if (!tl || tl->lineCount() == 0)
        return QLineF();
    const int rel = pos - block.position();
    QTextLine line = tl->lineForTextPosition(rel);
    if (!line.isValid())
        line = tl->lineAt(tl->lineCount() - 1);
    const double x = line.cursorToX(rel);
    const QPointF base = tl->position() + m_docOffset;
    return QLineF(base.x() + x, base.y() + line.y(), base.x() + x, base.y() + line.y() + line.height());
}

int TextLayout::hitTest(const QPointF& p) const
{
    if (m_data.onPath) {
        int best = int(m_data.text.size());
        double bestD = 1e18;
        for (const PChar& c : m_pchars) {
            const QPolygonF q = charQuad(c);
            if (q.isEmpty())
                continue;
            const QPointF ctr = q.boundingRect().center();
            const double d = QLineF(ctr, p).length();
            if (d < bestD) {
                bestD = d;
                // Which half: compare with the left and right edge midpoints.
                const QPointF left = (q[0] + q[3]) / 2, right = (q[1] + q[2]) / 2;
                best = QLineF(p, left).length() <= QLineF(p, right).length() ? c.pos : c.pos + 1;
            }
        }
        return std::clamp(best, 0, int(m_data.text.size()));
    }
    if (m_data.vertical) {
        int best = 0;
        double bestD = 1e18;
        for (const VChar& v : m_vchars) {
            const double dx = std::abs(p.x() - v.rect.center().x());
            const double dy = p.y() < v.rect.top() ? v.rect.top() - p.y() : p.y() > v.rect.bottom() ? p.y() - v.rect.bottom() : 0;
            const double d = dx * 4 + dy;
            if (d < bestD) {
                bestD = d;
                best = v.ch.isNull() ? v.pos
                       : v.tcy       ? (p.x() > v.rect.center().x() ? v.pos + 1 : v.pos)
                                     : (p.y() > v.rect.center().y() ? v.pos + 1 : v.pos);
            }
        }
        return std::clamp(best, 0, int(m_data.text.size()));
    }
    const QRectF f = frame();
    QPointF q = p - m_docOffset;
    if (p.y() < f.top())
        return 0;
    if (p.y() > f.bottom())
        return int(m_data.text.size());
    int pos = m_doc->documentLayout()->hitTest(q, Qt::FuzzyHit);
    if (pos < 0)
        pos = int(m_data.text.size());
    return std::clamp(pos, 0, int(m_data.text.size()));
}

QPainterPath TextLayout::selection(int from, int to) const
{
    QPainterPath path;
    if (from > to)
        std::swap(from, to);
    if (from == to)
        return path;
    if (m_data.onPath) {
        for (const PChar& c : m_pchars)
            if (c.pos >= from && c.pos < to) {
                const QPolygonF q = charQuad(c);
                if (!q.isEmpty())
                    path.addPolygon(q);
            }
        path.setFillRule(Qt::WindingFill);
        return path.simplified();
    }
    if (m_data.vertical) {
        for (const VChar& v : m_vchars)
            if (v.pos >= from && v.pos < to && !v.ch.isNull())
                path.addRect(v.rect.adjusted(-2, 0, 2, 0));
        return path.simplified();
    }
    for (QTextBlock b = m_doc->findBlock(from); b.isValid() && b.position() <= to; b = b.next()) {
        QTextLayout* tl = b.layout();
        if (!tl)
            continue;
        const QPointF base = tl->position() + m_docOffset;
        for (int i = 0; i < tl->lineCount(); ++i) {
            const QTextLine line = tl->lineAt(i);
            const int ls = b.position() + line.textStart(), le = ls + line.textLength();
            const int s = std::max(from, ls), e = std::min(to, le);
            if (s > e || (s == e && to <= le))
                continue;
            const double x1 = line.cursorToX(s - b.position());
            double x2 = line.cursorToX(e - b.position());
            if (to > le)
                x2 += line.height() * 0.25; // the selection continues past the line end
            path.addRect(QRectF(base.x() + std::min(x1, x2), base.y() + line.y(), std::abs(x2 - x1), line.height()));
        }
    }
    return path;
}

int TextLayout::lineStart(int pos) const
{
    if (m_data.onPath)
        return 0;
    if (m_data.vertical) {
        double x = 0;
        for (const VChar& v : m_vchars)
            if (v.pos == pos)
                x = v.rect.center().x();
        int best = pos;
        for (const VChar& v : m_vchars)
            if (std::abs(v.rect.center().x() - x) < 0.5)
                best = std::min(best, v.pos);
        return best;
    }
    const QTextBlock b = m_doc->findBlock(pos);
    if (!b.layout())
        return pos;
    const QTextLine line = b.layout()->lineForTextPosition(pos - b.position());
    return line.isValid() ? b.position() + line.textStart() : b.position();
}

int TextLayout::lineEnd(int pos) const
{
    if (m_data.onPath)
        return int(m_data.text.size());
    if (m_data.vertical) {
        double x = 0;
        for (const VChar& v : m_vchars)
            if (v.pos == pos)
                x = v.rect.center().x();
        int best = pos;
        for (const VChar& v : m_vchars)
            if (std::abs(v.rect.center().x() - x) < 0.5)
                best = std::max(best, v.ch.isNull() ? v.pos : v.pos + 1);
        return std::min(best, int(m_data.text.size()));
    }
    const QTextBlock b = m_doc->findBlock(pos);
    if (!b.layout())
        return pos;
    const QTextLine line = b.layout()->lineForTextPosition(pos - b.position());
    if (!line.isValid())
        return b.position() + b.length() - 1;
    int e = b.position() + line.textStart() + line.textLength();
    // A wrapped line ends with the space that caused the wrap: stay before it.
    if (line.lineNumber() + 1 < b.layout()->lineCount() && e > 0 && m_data.text.at(e - 1).isSpace())
        --e;
    return std::min(e, b.position() + b.length() - 1);
}

int TextLayout::moveVertical(int pos, int lines) const
{
    if (m_data.onPath)
        return lines < 0 ? 0 : int(m_data.text.size());
    const QLineF c = caret(pos);
    if (c.isNull())
        return pos;
    if (m_data.vertical) {
        // Columns run right to left: "down" a line means the next column to the left.
        double colW = 0;
        for (const VChar& v : m_vchars)
            colW = std::max(colW, v.rect.width());
        const QPointF target(c.center().x() - lines * std::max(colW * 1.3, 4.0), c.y1() + 1);
        const int r = hitTest(target);
        return r;
    }
    const double h = c.length();
    const QPointF target(c.x1(), c.center().y() + lines * h);
    const QRectF f = frame();
    if (target.y() < f.top())
        return 0;
    if (target.y() > f.bottom())
        return int(m_data.text.size());
    return hitTest(target);
}

void TextLayout::paint(QPainter& p) const
{
    p.save();
    if (m_data.boxText && !m_data.onPath)
        p.setClipRect(QRectF(QPointF(0, 0), m_data.box).adjusted(-1, -1, 1, 1), Qt::IntersectClip);
    if (m_data.onPath) {
        for (const PGlyph& g : m_pglyphs) {
            QPointF pt;
            double rot = 0;
            if (!pathPose(g.x + g.advance / 2, &pt, &rot, false))
                continue; // runs off the end of an open path
            p.save();
            p.translate(pt);
            p.rotate(rot);
            const QPointF at(-g.advance / 2, -g.shift + g.dy);
            if (g.outline) {
                const QPainterPath gp = g.font.pathForGlyph(g.index).translated(at);
                p.setPen(QPen(g.color, std::max(0.5, g.font.pixelSize() * 0.035)));
                p.setBrush(g.color);
                p.drawPath(gp);
            } else {
                QGlyphRun run;
                run.setRawFont(g.font);
                run.setGlyphIndexes({g.index});
                run.setPositions({at});
                p.setPen(g.color);
                p.drawGlyphRun(QPointF(0, 0), run);
            }
            p.restore();
        }
    } else if (m_data.vertical) {
        for (const VChar& v : m_vchars) {
            if (v.ch.isNull() || v.ch == '\n')
                continue;
            const QFontMetricsF fm(v.font, p.device());
            QPointF at(v.rect.left(), v.rect.top() + (v.rect.height() - fm.ascent() - fm.descent()) / 2 + fm.ascent());
            at += v.shift;
            p.save();
            if (v.rot != 0) {
                p.translate(v.rect.center());
                p.rotate(v.rot);
                at = QPointF(-v.rect.height() / 2, (fm.ascent() - fm.descent()) / 2);
            }
            if (v.outline) {
                QPainterPath path;
                path.addText(at, v.font, QString(v.ch));
                p.setPen(QPen(v.color, std::max(0.5, v.font.pointSizeF() * m_dpi / 72.0 * kFauxBold)));
                p.setBrush(v.color);
                p.drawPath(path);
            } else {
                p.setFont(v.font);
                p.setPen(v.color);
                p.drawText(at, QString(v.ch));
            }
            p.restore();
        }
    } else {
        p.translate(m_docOffset);
        QAbstractTextDocumentLayout::PaintContext ctx;
        ctx.palette.setColor(QPalette::Text, Qt::black);
        m_doc->documentLayout()->draw(&p, ctx);
        // Underlines, where the font wants them (Qt squeezes them right under the letters).
        int from = 0;
        for (const StyleRun& run : m_data.runs) {
            const int to = from + run.length;
            const CharStyle& s = run.style;
            for (QTextBlock b = m_doc->findBlock(from); s.underline && b.isValid() && b.position() < to; b = b.next())
                for (int li = 0; li < b.layout()->lineCount(); ++li) {
                    const QTextLine line = b.layout()->lineAt(li);
                    const int first = b.position() + line.textStart();
                    const int a = std::max(from, first), z = std::min(to, first + line.textLength());
                    if (a >= z)
                        continue;
                    const FontNumbers n = fontNumbers(fontFor(s));
                    const double em = pointsToPixels(s.size) * s.vScale / 100.0, thick = n.thick * em;
                    const double x0 = line.cursorToX(a - b.position()), x1 = line.cursorToX(z - b.position());
                    const QPointF at = b.layout()->position() + QPointF(std::min(x0, x1), line.y() + line.ascent() - raiseOf(s) +
                                                                                              n.underline * em + thick / 2);
                    p.fillRect(QRectF(at, QSizeF(std::abs(x1 - x0), thick)), s.color);
                }
            from = to;
        }
    }
    p.restore();
}

// ================================================================ outlines

namespace {
// Collects what a painter draws as filled outlines instead of pixels.
class OutlineEngine : public QPaintEngine
{
public:
    OutlineEngine() : QPaintEngine(QPaintEngine::PaintEngineFeatures(QPaintEngine::AllFeatures)) {}
    bool begin(QPaintDevice*) override { return true; }
    bool end() override { return true; }
    void updateState(const QPaintEngineState& s) override
    {
        if (s.state() & DirtyTransform)
            m_xf = s.transform();
        if (s.state() & DirtyPen)
            m_pen = s.pen();
        if (s.state() & DirtyBrush)
            m_brush = s.brush();
    }
    void drawPath(const QPainterPath& path) override
    {
        QPainterPath all;
        QColor color;
        if (m_brush.style() != Qt::NoBrush) {
            all = path;
            color = m_brush.color();
        }
        if (m_pen.style() != Qt::NoPen) {
            QPainterPathStroker st(m_pen);
            if (m_pen.widthF() <= 0)
                st.setWidth(1);
            const QPainterPath edge = st.createStroke(path);
            all = all.isEmpty() ? edge : all.united(edge);
            color = m_pen.color();
        }
        if (!all.isEmpty())
            add(all, color);
    }
    void drawPolygon(const QPointF* pts, int n, PolygonDrawMode mode) override
    {
        QPainterPath p;
        for (int i = 0; i < n; ++i)
            i ? p.lineTo(pts[i]) : p.moveTo(pts[i]);
        if (mode != PolylineMode)
            p.closeSubpath();
        p.setFillRule(mode == WindingMode ? Qt::WindingFill : Qt::OddEvenFill);
        drawPath(p);
    }
    void drawPixmap(const QRectF&, const QPixmap&, const QRectF&) override {}
    Type type() const override { return QPaintEngine::User; }
    std::vector<std::pair<QPainterPath, QColor>> result;

private:
    void add(const QPainterPath& p, const QColor& c)
    {
        const QPainterPath m = m_xf.map(p);
        if (!result.empty() && result.back().second == c && result.back().first.fillRule() == m.fillRule())
            result.back().first.addPath(m);
        else
            result.push_back({m, c});
    }
    QTransform m_xf;
    QPen m_pen;
    QBrush m_brush;
};

class OutlineDevice : public QPaintDevice
{
public:
    explicit OutlineDevice(const QImage& like) : m_like(like) {}
    QPaintEngine* paintEngine() const override { return &m_engine; }
    const OutlineEngine& engine() const { return m_engine; }

protected:
    int metric(PaintDeviceMetric m) const override
    {
        switch (m) {
        case PdmWidth: case PdmHeight: return 30000;
        case PdmDpiX: case PdmPhysicalDpiX: return m_like.logicalDpiX();
        case PdmDpiY: case PdmPhysicalDpiY: return m_like.logicalDpiY();
        case PdmDepth: return 32;
        default: return QPaintDevice::metric(m);
        }
    }

private:
    QImage m_like;
    mutable OutlineEngine m_engine;
};
} // namespace

std::vector<std::pair<QPainterPath, QColor>> TextLayout::outlines() const
{
    OutlineDevice dev(m_device);
    {
        QPainter p(&dev);
        paint(p);
    }
    auto out = dev.engine().result;
    if (m_data.boxText && !m_data.onPath) {
        // Lines that don't fit in the box don't show.
        QPainterPath box;
        box.addRect(QRectF(QPointF(0, 0), m_data.box).adjusted(-1, -1, 1, 1));
        for (auto& o : out)
            if (!box.boundingRect().contains(o.first.boundingRect()))
                o.first = o.first.intersected(box);
    }
    return out;
}

// ================================================================ rendering

namespace TextEngine {

QStringList dynamicCodes()
{
    return {"{date}", "{time}", "{file}", "{width}", "{height}", "{dpi}", "{page}", "{pages}"};
}

bool hasDynamic(const TextData& data)
{
    for (const QString& code : dynamicCodes())
        if (data.text.contains(code))
            return true;
    return false;
}

TextData expandDynamic(const TextData& data, const DynamicContext& ctx)
{
    if (!hasDynamic(data))
        return data;
    const QDateTime now = QDateTime::currentDateTime();
    auto value = [&](const QString& code) -> QString {
        if (code == "{date}") return QLocale().toString(now.date(), QLocale::ShortFormat);
        if (code == "{time}") return QLocale().toString(now.time(), QLocale::ShortFormat);
        if (code == "{file}") return ctx.fileName.isEmpty() ? QStringLiteral("Untitled") : ctx.fileName;
        if (code == "{width}") return QString::number(ctx.width);
        if (code == "{height}") return QString::number(ctx.height);
        if (code == "{dpi}") return QString::number(ctx.dpi, 'g', 4);
        if (code == "{page}") return QString::number(ctx.page);
        if (code == "{pages}") return QString::number(ctx.pages);
        return code;
    };
    // Rebuild the text and the style run lengths around each code.
    TextData out = data;
    out.text.clear();
    out.runs.clear();
    const QStringList codes = dynamicCodes();
    int pos = 0;
    for (const StyleRun& r : data.runs) {
        const QString part = data.text.mid(pos, r.length);
        pos += r.length;
        QString expanded;
        int i = 0;
        while (i < part.size()) {
            bool matched = false;
            if (part[i] == '{') {
                for (const QString& code : codes) {
                    if (part.mid(i, code.size()) == code) {
                        expanded += value(code);
                        i += int(code.size());
                        matched = true;
                        break;
                    }
                }
            }
            if (!matched)
                expanded += part[i++];
        }
        out.text += expanded;
        out.runs.push_back({int(expanded.size()), r.style});
    }
    return out;
}

QImage makeDevice(const QSize& size)
{
    QImage img(size.expandedTo(QSize(1, 1)), QImage::Format_ARGB32_Premultiplied);
    const int dpm = int(std::lround(kDeviceDpi / 0.0254));
    img.setDotsPerMeterX(dpm);
    img.setDotsPerMeterY(dpm);
    img.fill(Qt::transparent);
    return img;
}

namespace {
void setupPainter(QPainter& p, int antiAlias)
{
    p.setRenderHint(QPainter::Antialiasing, antiAlias != 0);
    p.setRenderHint(QPainter::TextAntialiasing, antiAlias != 0);
    p.setRenderHint(QPainter::SmoothPixmapTransform, antiAlias != 0);
}

QRgb sample(const QImage& img, double x, double y)
{
    x -= 0.5;
    y -= 0.5;
    const int x0 = int(std::floor(x)), y0 = int(std::floor(y));
    const double fx = x - x0, fy = y - y0;
    double acc[4] = {0, 0, 0, 0};
    for (int j = 0; j < 2; ++j)
        for (int i = 0; i < 2; ++i) {
            const int sx = x0 + i, sy = y0 + j;
            if (sx < 0 || sy < 0 || sx >= img.width() || sy >= img.height())
                continue;
            const double w = (i ? fx : 1 - fx) * (j ? fy : 1 - fy);
            const QRgb c = reinterpret_cast<const QRgb*>(img.constScanLine(sy))[sx];
            acc[0] += qAlpha(c) * w;
            acc[1] += qRed(c) * w;
            acc[2] += qGreen(c) * w;
            acc[3] += qBlue(c) * w;
        }
    auto c8 = [](double v) { return std::clamp(int(v + 0.5), 0, 255); };
    const int a = c8(acc[0]);
    return qRgba(std::min(c8(acc[1]), a), std::min(c8(acc[2]), a), std::min(c8(acc[3]), a), a);
}
} // namespace

// Photoshop's warp styles are one Bezier patch each: 4 x 4 points over a W x H box, row by row. These follow what it does
// to a measured picture (all 15 styles, both bend directions, both distortions).
std::array<QPointF, 16> warpGrid(const TextWarp& warp, double boxW, double boxH)
{
    const double b = std::clamp(warp.bend / 100.0, -1.0, 1.0), a = std::abs(b);
    const double W = warp.vertical ? boxH : boxW, H = warp.vertical ? boxW : boxH;
    std::array<QPointF, 16> g;
    for (int j = 0; j < 4; ++j)
        for (int i = 0; i < 4; ++i)
            g[size_t(j * 4 + i)] = QPointF(W * i / 3, H * j / 3);
    auto at = [&g](int row, int col) -> QPointF& { return g[size_t(row * 4 + col)]; };

    // A ring segment whose inner edge ends at the box's bottom corners, bulging up.
    std::array<QPointF, 16> ring = g;
    if (a > 1e-4) {
        const double half = a * kPi / 2, R = W / 2 / std::sin(half), k = 4.0 / 3 * std::tan(half / 2);
        for (int j = 0; j < 4; ++j) {
            const double rad = R + H * (3 - j) / 3;
            const QPointF end(W / 2 - rad * std::sin(half), H + (R - rad) * std::cos(half));
            const QPointF next = end + QPointF(std::cos(half), -std::sin(half)) * rad * k;
            ring[size_t(j * 4)] = end;
            ring[size_t(j * 4 + 1)] = next;
            ring[size_t(j * 4 + 2)] = QPointF(W - next.x(), next.y());
            ring[size_t(j * 4 + 3)] = QPointF(W - end.x(), end.y());
        }
    }
    auto ringAt = [&](bool flipped, int row, int col) {
        const QPointF p = ring[size_t((flipped ? 3 - row : row) * 4 + col)];
        return flipped ? QPointF(p.x(), H - p.y()) : p;
    };
    // The box's own edge bent into that inner arc, up or down.
    auto edge = [&](double y, bool up, int col) {
        const QPointF p = ring[size_t(12 + col)];
        return QPointF(p.x(), up ? y - (H - p.y()) : y + (H - p.y()));
    };
    auto between = [&](auto top, auto bottom) {
        for (int i = 0; i < 4; ++i) {
            const QPointF t = top(i), d = bottom(i);
            for (int j = 0; j < 4; ++j)
                at(j, i) = t + (d - t) * j / 3.0;
        }
    };
    auto flat = [&](double y) { return [=](int col) { return QPointF(W * col / 3, y); }; };
    auto bent = [&](double y, bool up) { return [=, &edge](int col) { return edge(y, up, col); }; };
    const bool up = b > 0;
    switch (warp.style) {
    case WarpStyle::Arc:
        for (int j = 0; j < 4; ++j)
            for (int i = 0; i < 4; ++i)
                at(j, i) = ringAt(!up, j, i);
        break;
    case WarpStyle::ArcLower: between(flat(0), bent(H, !up)); break;
    case WarpStyle::ArcUpper: between(bent(0, up), flat(H)); break;
    case WarpStyle::Arch: between(bent(0, up), bent(H, up)); break;
    case WarpStyle::Bulge: between(bent(0, up), bent(H, !up)); break;
    case WarpStyle::ShellLower:
        for (int i = 0; i < 4; ++i)
            at(3, i) = ringAt(up, 3, i);
        at(2, 0) = ringAt(up, 2, 0);
        at(2, 3) = ringAt(up, 2, 3);
        break;
    case WarpStyle::ShellUpper:
        for (int i = 0; i < 4; ++i)
            at(0, i) = ringAt(!up, 0, i);
        at(1, 0) = ringAt(!up, 1, 0);
        at(1, 3) = ringAt(!up, 1, 3);
        break;
    case WarpStyle::Flag:
        for (int j = 0; j < 4; ++j) {
            at(j, 1).ry() -= 2 * b * H;
            at(j, 2).ry() += 2 * b * H;
        }
        break;
    case WarpStyle::Wave:
        for (int j = 1; j < 3; ++j) {
            at(j, 1).ry() += b * H * 4 / 3;
            at(j, 2).ry() -= b * H * 4 / 3;
        }
        break;
    case WarpStyle::Fish:
        for (int j = 0; j < 4; ++j) {
            const double k = 2 * b * H * (1 - 2 * j / 3.0);
            at(j, 1).ry() -= k;
            at(j, 2).ry() += k;
        }
        break;
    case WarpStyle::Rise:
        for (int j = 0; j < 4; ++j)
            for (int i = 0; i < 2; ++i)
                at(j, i).ry() += 2 * b * H;
        break;
    case WarpStyle::Fisheye:
        for (int j = 1; j < 3; ++j)
            for (int i = 1; i < 3; ++i)
                at(j, i) += QPointF((i == 1 ? -1 : 1) * W, (j == 1 ? -1 : 1) * H) * b * 2 / 3;
        break;
    case WarpStyle::Inflate:
    case WarpStyle::Squeeze: {
        const double side = warp.style == WarpStyle::Inflate ? 1 : -1;
        for (int j = 0; j < 4; ++j)
            for (int i = 0; i < 4; ++i) {
                const bool innerRow = j == 1 || j == 2, innerCol = i == 1 || i == 2;
                if (innerRow)
                    at(j, i).rx() += side * (i < 2 ? -1 : 1) * b * W / (innerCol ? 9 : 3);
                if (innerCol)
                    at(j, i).ry() += (j < 2 ? -1 : 1) * b * H / (innerRow ? 9 : 3);
            }
        break;
    }
    case WarpStyle::Twist:
        at(1, 1).rx() += b * W;
        at(1, 2).ry() += b * H;
        at(2, 1).ry() -= b * H;
        at(2, 2).rx() -= b * W;
        break;
    case WarpStyle::None: break;
    }
    if (warp.vertical) { // the same along the other axis
        std::array<QPointF, 16> t;
        for (int j = 0; j < 4; ++j)
            for (int i = 0; i < 4; ++i)
                t[size_t(j * 4 + i)] = at(i, j).transposed();
        g = t;
    }
    // Distortion: rows, then columns, get wider toward one side, each around its own middle.
    auto scale = [&g](std::array<size_t, 4> line, double k) {
        const QPointF mid = (g[line[0]] + g[line[3]]) / 2;
        for (size_t i : line)
            g[i] = mid + (g[i] - mid) * k;
    };
    for (size_t j = 0; j < 4 && warp.vDistort != 0; ++j)
        scale({j * 4, j * 4 + 1, j * 4 + 2, j * 4 + 3}, 1 + warp.vDistort / 100.0 * (2 * double(j) / 3 - 1));
    for (size_t i = 0; i < 4 && warp.hDistort != 0; ++i)
        scale({i, i + 4, i + 8, i + 12}, 1 + warp.hDistort / 100.0 * (2 * double(i) / 3 - 1));
    return g;
}

QPointF warpPoint(const std::array<QPointF, 16>& g, double u, double v)
{
    auto basis = [](double t, double* o) {
        const double s = 1 - t;
        o[0] = s * s * s;
        o[1] = 3 * s * s * t;
        o[2] = 3 * s * t * t;
        o[3] = t * t * t;
    };
    double bu[4], bv[4];
    basis(u, bu);
    basis(v, bv);
    QPointF p;
    for (int j = 0; j < 4; ++j)
        for (int i = 0; i < 4; ++i)
            p += g[size_t(j * 4 + i)] * (bu[i] * bv[j]);
    return p;
}

QImage warpImage(const QImage& src, const TextWarp& warp, const QRectF& box, QPointF* offset)
{
    const double W = src.width(), H = src.height();
    const auto patch = warpGrid(warp, box.width(), box.height());
    auto fwd = [&](double x, double y) {
        return warpPoint(patch, (x - box.left()) / box.width(), (y - box.top()) / box.height()) + box.topLeft();
    };

    const int N = std::clamp(int(std::max(W, H) / 6), 8, 160);
    std::vector<QPointF> grid(size_t((N + 1) * (N + 1)));
    QRectF bounds;
    for (int j = 0; j <= N; ++j)
        for (int i = 0; i <= N; ++i) {
            const QPointF q = fwd(W * i / N, H * j / N);
            grid[size_t(j * (N + 1) + i)] = q;
            bounds = bounds.isNull() ? QRectF(q, QSizeF(0.001, 0.001)) : bounds.united(QRectF(q, QSizeF(0.001, 0.001)));
        }
    const QRect ir = bounds.toAlignedRect().adjusted(-1, -1, 1, 1);
    if (offset)
        *offset = ir.topLeft();
    QImage out(ir.size().boundedTo(QSize(20000, 20000)), QImage::Format_ARGB32_Premultiplied);
    out.setDotsPerMeterX(src.dotsPerMeterX());
    out.setDotsPerMeterY(src.dotsPerMeterY());
    out.fill(Qt::transparent);

    auto tri = [&](QPointF d0, QPointF d1, QPointF d2, QPointF s0, QPointF s1, QPointF s2) {
        d0 -= ir.topLeft();
        d1 -= ir.topLeft();
        d2 -= ir.topLeft();
        const double den = (d1.y() - d2.y()) * (d0.x() - d2.x()) + (d2.x() - d1.x()) * (d0.y() - d2.y());
        if (std::abs(den) < 1e-9)
            return;
        const int x0 = std::max(0, int(std::floor(std::min({d0.x(), d1.x(), d2.x()}))));
        const int x1 = std::min(out.width() - 1, int(std::ceil(std::max({d0.x(), d1.x(), d2.x()}))));
        const int y0 = std::max(0, int(std::floor(std::min({d0.y(), d1.y(), d2.y()}))));
        const int y1 = std::min(out.height() - 1, int(std::ceil(std::max({d0.y(), d1.y(), d2.y()}))));
        for (int y = y0; y <= y1; ++y) {
            QRgb* row = reinterpret_cast<QRgb*>(out.scanLine(y));
            for (int x = x0; x <= x1; ++x) {
                const double px = x + 0.5, py = y + 0.5;
                const double l0 = ((d1.y() - d2.y()) * (px - d2.x()) + (d2.x() - d1.x()) * (py - d2.y())) / den;
                const double l1 = ((d2.y() - d0.y()) * (px - d2.x()) + (d0.x() - d2.x()) * (py - d2.y())) / den;
                const double l2 = 1 - l0 - l1;
                if (l0 < -1e-6 || l1 < -1e-6 || l2 < -1e-6)
                    continue;
                const QPointF s = s0 * l0 + s1 * l1 + s2 * l2;
                const QRgb c = sample(src, s.x(), s.y());
                if (qAlpha(c) > qAlpha(row[x]))
                    row[x] = c;
            }
        }
    };
    for (int j = 0; j < N; ++j)
        for (int i = 0; i < N; ++i) {
            const QPointF s00(W * i / N, H * j / N), s10(W * (i + 1) / N, H * j / N);
            const QPointF s01(W * i / N, H * (j + 1) / N), s11(W * (i + 1) / N, H * (j + 1) / N);
            const QPointF d00 = grid[size_t(j * (N + 1) + i)], d10 = grid[size_t(j * (N + 1) + i + 1)];
            const QPointF d01 = grid[size_t((j + 1) * (N + 1) + i)], d11 = grid[size_t((j + 1) * (N + 1) + i + 1)];
            tri(d00, d10, d11, s00, s10, s11);
            tri(d00, d11, d01, s00, s11, s01);
        }
    return out;
}

static TextRaster rasterizeSharp(const TextData& data, double dpi)
{
    TextRaster r;
    if (data.text.isEmpty())
        return r;
    TextLayout L(data, dpi);
    const QRectF wb = L.warpBounds();
    QRectF tb = L.paintBounds();
    if (tb.isEmpty())
        return r;
    if (data.onPath || data.warp.style == WarpStyle::None || (data.warp.bend == 0 && data.warp.hDistort == 0 && data.warp.vDistort == 0)) {
        const QRect ir = data.transform.mapRect(tb).toAlignedRect().adjusted(-1, -1, 1, 1);
        if (ir.width() > 30000 || ir.height() > 30000)
            return r;
        r.image = makeDevice(ir.size());
        QPainter p(&r.image);
        setupPainter(p, data.antiAlias);
        p.setTransform(data.transform * QTransform::fromTranslate(-ir.left(), -ir.top()));
        L.paint(p);
        r.offset = ir.topLeft();
        return r;
    }
    // Only a little more than the warped box: points far outside it would swing wide.
    const double spare = wb.height() * 0.15 + 2;
    tb = tb.intersected(wb.adjusted(-spare, -spare, spare, spare));
    if (tb.isEmpty())
        return r;
    const double det = std::abs(data.transform.m11() * data.transform.m22() - data.transform.m12() * data.transform.m21());
    const double s = std::clamp(std::sqrt(det), 0.05, 20.0);
    const QSize fs(int(std::ceil(tb.width() * s)) + 2, int(std::ceil(tb.height() * s)) + 2);
    if (fs.width() > 20000 || fs.height() > 20000)
        return r;
    QImage flat = makeDevice(fs);
    {
        QPainter p(&flat);
        setupPainter(p, data.antiAlias);
        p.scale(s, s);
        p.translate(-tb.topLeft());
        L.paint(p);
    }
    QPointF woff;
    const QImage w = warpImage(flat, data.warp, QRectF((wb.topLeft() - tb.topLeft()) * s, wb.size() * s), &woff);
    const QTransform wToText = QTransform::fromTranslate(woff.x(), woff.y()) * QTransform::fromScale(1 / s, 1 / s) *
                               QTransform::fromTranslate(tb.left(), tb.top());
    const QTransform wToDoc = wToText * data.transform;
    const QRect ir = wToDoc.mapRect(QRectF(w.rect())).toAlignedRect().adjusted(-1, -1, 1, 1);
    r.image = makeDevice(ir.size());
    QPainter p(&r.image);
    setupPainter(p, data.antiAlias);
    p.setTransform(wToDoc * QTransform::fromTranslate(-ir.left(), -ir.top()));
    p.drawImage(QPointF(0, 0), w);
    r.offset = ir.topLeft();
    return r;
}

TextRaster rasterize(const TextData& data, double dpi)
{
    TextRaster r = rasterizeSharp(data, dpi);
    if (data.soften <= 0 || r.image.isNull())
        return r;
    const int room = int(std::ceil(data.soften * 3)) + 1;
    QImage wide = makeDevice(r.image.size() + QSize(2 * room, 2 * room));
    {
        QPainter p(&wide);
        p.setCompositionMode(QPainter::CompositionMode_Source);
        p.drawImage(room, room, r.image);
    }
    Filters::util::FImg f = Filters::util::toF(wide);
    Filters::util::blurF(f, data.soften);
    Filters::util::fromF(f, wide);
    r.image = wide;
    r.offset -= QPoint(room, room);
    return r;
}

std::vector<std::pair<VectorPath, QColor>> letterPaths(const TextData& data, double dpi)
{
    std::vector<std::pair<VectorPath, QColor>> out;
    for (const auto& [path, color] : outlines(data, dpi)) {
        const VectorPath vp = VectorPath::fromGlyphs(path);
        if (vp.isEmpty())
            continue;
        auto it = std::find_if(out.begin(), out.end(), [c = color](const auto& o) { return o.second == c; });
        if (it == out.end())
            out.push_back({vp, color});
        else
            it->first.subs.insert(it->first.subs.end(), vp.subs.begin(), vp.subs.end());
    }
    return out;
}

std::vector<std::pair<QPainterPath, QColor>> outlines(const TextData& data, double dpi)
{
    if (data.text.isEmpty())
        return {};
    TextLayout L(data, dpi);
    auto out = L.outlines();
    const bool warped = !data.onPath && data.warp.style != WarpStyle::None &&
                        (data.warp.bend != 0 || data.warp.hDistort != 0 || data.warp.vDistort != 0);
    const QRectF tb = L.warpBounds();
    const auto patch = warpGrid(data.warp, tb.width(), tb.height());
    auto bend = [&](const QPointF& p) {
        return warpPoint(patch, (p.x() - tb.left()) / tb.width(), (p.y() - tb.top()) / tb.height()) + tb.topLeft();
    };
    for (auto& [path, color] : out) {
        Q_UNUSED(color);
        if (warped) {
            // Cut every piece into short curves and bend their points.
            QPainterPath w;
            w.setFillRule(path.fillRule());
            QPointF cur;
            auto curve = [&](QPointF a, QPointF b, QPointF c, QPointF d, int n) {
                auto at = [&](double t) {
                    const double u = 1 - t;
                    return a * (u * u * u) + b * (3 * u * u * t) + c * (3 * u * t * t) + d * (t * t * t);
                };
                auto slope = [&](double t) {
                    const double u = 1 - t;
                    return (b - a) * (3 * u * u) + (c - b) * (6 * u * t) + (d - c) * (3 * t * t);
                };
                for (int i = 0; i < n; ++i) {
                    const double t0 = double(i) / n, t1 = double(i + 1) / n, k = (t1 - t0) / 3;
                    const QPointF p0 = at(t0), p3 = at(t1);
                    w.cubicTo(bend(p0 + slope(t0) * k), bend(p3 - slope(t1) * k), bend(p3));
                }
            };
            for (int i = 0; i < path.elementCount(); ++i) {
                const QPainterPath::Element e = path.elementAt(i);
                const QPointF p(e);
                if (e.isMoveTo()) {
                    w.moveTo(bend(p));
                    cur = p;
                } else if (e.isLineTo()) {
                    curve(cur, cur + (p - cur) / 3, cur + (p - cur) * 2 / 3, p,
                          std::clamp(int(QLineF(cur, p).length() / std::max(4.0, tb.height() / 12)) + 1, 1, 24));
                    cur = p;
                } else if (e.isCurveTo() && i + 2 < path.elementCount()) {
                    const QPointF c2(path.elementAt(i + 1)), d(path.elementAt(i + 2));
                    curve(cur, p, c2, d, 3);
                    cur = d;
                    i += 2;
                }
            }
            path = w;
        }
        path = data.transform.map(path);
    }
    return out;
}

QImage rasterizeMask(const TextData& data, double dpi, const QSize& docSize)
{
    QImage mask(docSize, QImage::Format_Grayscale8);
    mask.fill(0);
    const TextRaster r = rasterize(data, dpi);
    const QRect area = QRect(r.offset, r.image.size()).intersected(mask.rect());
    for (int y = area.top(); y <= area.bottom(); ++y) {
        const QRgb* s = reinterpret_cast<const QRgb*>(r.image.constScanLine(y - r.offset.y()));
        uchar* o = mask.scanLine(y);
        for (int x = area.left(); x <= area.right(); ++x)
            o[x] = uchar(qAlpha(s[x - r.offset.x()]));
    }
    return mask;
}

// ================================================================ Photoshop type layers

namespace {

using DescReader = PsdDescReader;

// Reads the PostScript-like "EngineData" text of a type layer into maps and lists.
struct EngineReader {
    const QByteArray& d;
    int pos = 0;

    void skipSpace()
    {
        while (pos < d.size() && (uchar(d[pos]) <= ' '))
            ++pos;
    }
    QVariant parse(int depth = 0)
    {
        skipSpace();
        if (pos >= d.size() || depth > 200)
            return {};
        if (d.mid(pos, 2) == "<<") {
            pos += 2;
            QVariantMap m;
            while (true) {
                skipSpace();
                if (pos >= d.size())
                    break;
                if (d.mid(pos, 2) == ">>") {
                    pos += 2;
                    break;
                }
                if (d[pos] != '/') {
                    ++pos;
                    continue;
                }
                ++pos;
                const int s = pos;
                while (pos < d.size() && !strchr(" \t\r\n/[]<>()", d[pos]))
                    ++pos;
                const QString key = QString::fromLatin1(d.mid(s, pos - s));
                m.insert(key, parse(depth + 1));
            }
            return m;
        }
        if (d[pos] == '[') {
            ++pos;
            QVariantList l;
            while (true) {
                skipSpace();
                if (pos >= d.size())
                    break;
                if (d[pos] == ']') {
                    ++pos;
                    break;
                }
                const int before = pos;
                l << parse(depth + 1);
                if (pos == before)
                    ++pos;
            }
            return l;
        }
        if (d[pos] == '(') {
            ++pos;
            QByteArray raw;
            while (pos < d.size() && d[pos] != ')') {
                if (d[pos] == '\\' && pos + 1 < d.size()) {
                    raw += d[pos + 1];
                    pos += 2;
                    continue;
                }
                raw += d[pos++];
            }
            ++pos;
            if (raw.startsWith("\xfe\xff")) {
                QString s;
                for (int i = 2; i + 1 < raw.size(); i += 2)
                    s += QChar((uchar(raw[i]) << 8) | uchar(raw[i + 1]));
                return s;
            }
            return QString::fromLatin1(raw);
        }
        if (d[pos] == '/') {
            ++pos;
            const int s = pos;
            while (pos < d.size() && !strchr(" \t\r\n/[]<>()", d[pos]))
                ++pos;
            return QString::fromLatin1(d.mid(s, pos - s));
        }
        const int s = pos;
        while (pos < d.size() && !strchr(" \t\r\n/[]<>()", d[pos]))
            ++pos;
        const QByteArray tok = d.mid(s, pos - s);
        if (tok == "true")
            return true;
        if (tok == "false")
            return false;
        bool ok = false;
        const double v = tok.toDouble(&ok);
        return ok ? QVariant(v) : QVariant(QString::fromLatin1(tok));
    }
};

QVariant path(const QVariant& v, const QStringList& keys)
{
    QVariant cur = v;
    for (const QString& k : keys) {
        bool isIndex = false;
        const int i = k.toInt(&isIndex);
        if (isIndex)
            cur = cur.toList().value(i);
        else
            cur = cur.toMap().value(k);
    }
    return cur;
}

// "Arial-BoldMT" -> family "Arial", style "Bold".
void fontFromPostScript(const QString& ps, CharStyle& s)
{
    QString base = ps, style;
    const int dash = int(ps.indexOf('-'));
    if (dash > 0) {
        base = ps.left(dash);
        style = ps.mid(dash + 1);
    }
    s.psName = ps;
    for (const char* suffix : {"PSMT", "MT", "PS"}) {
        if (style.endsWith(suffix))
            style.chop(int(strlen(suffix)));
        if (base.endsWith(suffix)) // "TimesNewRomanPS-BoldMT" too
            base.chop(int(strlen(suffix)));
    }
    const QString key = base.toLower();
    QString found;
    for (const QString& fam : QFontDatabase::families()) {
        QString f = fam.toLower();
        f.remove(' ');
        if (f == key) {
            found = fam;
            break;
        }
    }
    if (found.isEmpty() && key.size() >= 4) {
        // The PostScript name can differ from the family name ("MyriadPro-Light"): ask the likely fonts.
        for (const QString& fam : QFontDatabase::families()) {
            QString f = fam.toLower();
            f.remove(' ');
            if (f.left(4) != key.left(4))
                continue;
            for (const QString& st : QFontDatabase::styles(fam)) {
                CharStyle probe;
                probe.family = fam;
                probe.style = st;
                if (PsdNative::postScriptName(probe).compare(ps, Qt::CaseInsensitive) == 0) {
                    s.family = fam;
                    s.style = st;
                    return;
                }
            }
        }
    }
    s.family = found.isEmpty() ? base : found;
    // Split "BoldItalic" into "Bold Italic".
    QString pretty;
    for (int i = 0; i < style.size(); ++i) {
        if (i > 0 && style[i].isUpper() && style[i - 1].isLower())
            pretty += ' ';
        pretty += style[i];
    }
    s.style = pretty.isEmpty() ? "Regular" : pretty;
}

void applyStyleSheet(const QVariantMap& m, const QStringList& fonts, double dpi, CharStyle& s)
{
    const double toPt = 72.0 / dpi;
    if (m.contains("Font"))
        fontFromPostScript(fonts.value(m["Font"].toInt()), s);
    if (m.contains("FontSize"))
        s.size = m["FontSize"].toDouble() * toPt;
    if (m.contains("AutoLeading") && m["AutoLeading"].toBool())
        s.leading = 0;
    else if (m.contains("Leading"))
        s.leading = m["Leading"].toDouble() * toPt;
    if (m.contains("Tracking"))
        s.tracking = m["Tracking"].toInt();
    if (m.contains("AutoKerning"))
        s.kerning = m["AutoKerning"].toBool() ? 1 : 0;
    if (m.contains("HorizontalScale"))
        s.hScale = m["HorizontalScale"].toDouble() * 100;
    if (m.contains("VerticalScale"))
        s.vScale = m["VerticalScale"].toDouble() * 100;
    if (m.contains("BaselineShift"))
        s.baselineShift = m["BaselineShift"].toDouble() * toPt;
    if (m.contains("FauxBold"))
        s.fauxBold = m["FauxBold"].toBool();
    if (m.contains("FauxItalic"))
        s.fauxItalic = m["FauxItalic"].toBool();
    if (m.contains("Underline"))
        s.underline = m["Underline"].toBool();
    if (m.contains("Strikethrough"))
        s.strike = m["Strikethrough"].toBool();
    if (m.contains("FontCaps")) {
        s.smallCaps = m["FontCaps"].toInt() == 1;
        s.allCaps = m["FontCaps"].toInt() == 2;
    }
    if (m.contains("FontBaseline")) {
        s.superscript = m["FontBaseline"].toInt() == 1;
        s.subscript = m["FontBaseline"].toInt() == 2;
    }
    if (m.contains("BaselineDirection")) { // vertical type: 1 upright, 2 lying on its side, 3 across the line
        s.rotateRoman = m["BaselineDirection"].toInt() == 2;
        s.tcy = m["BaselineDirection"].toInt() == 3;
    }
    const QVariantList c = path(m, {"FillColor", "Values"}).toList();
    if (c.size() == 4)
        s.color = QColor::fromRgbF(float(c[1].toDouble()), float(c[2].toDouble()), float(c[3].toDouble()),
                                   float(c[0].toDouble()));
}

} // namespace

int warpStyleFromPsd(const QString& name)
{
    static const QStringList keys = {"warpNone", "warpArc", "warpArcLower", "warpArcUpper", "warpArch",
                                     "warpBulge", "warpShellLower", "warpShellUpper", "warpFlag", "warpWave",
                                     "warpFish", "warpRise", "warpFisheye", "warpInflate", "warpSqueeze",
                                     "warpTwist"};
    return std::max(0, int(keys.indexOf(name)));
}

bool parsePsdText(const QByteArray& tysh, TextData& out, double dpi)
{
    DescReader r{tysh};
    if (r.u16() != 1)
        return false;
    double m[6];
    for (double& v : m)
        v = r.f64();
    if (r.u16() != 50 || r.u32() != 16)
        return false;
    const QVariantMap text = r.descriptor();
    if (!r.ok)
        return false;
    TextData d;
    d.transform = QTransform(m[0], m[1], m[2], m[3], m[4], m[5]);
    d.vertical = text.value("Ornt").toString() == "Vrtc";
    const QString aa = text.value("AntA").toString();
    d.antiAlias = aa == "Anno" ? 0 : aa.contains("Sh") ? 1 : aa.contains("St") ? 3 : aa.contains("Sm") ? 4 : 2;

    // Warp settings follow the text descriptor.
    if (r.u16() == 1 && r.u32() == 16) {
        const QVariantMap w = r.descriptor();
        if (r.ok) {
            d.warp.style = WarpStyle(warpStyleFromPsd(w.value("warpStyle").toString()));
            d.warp.bend = int(std::lround(w.value("warpValue").toDouble()));
            d.warp.hDistort = int(std::lround(w.value("warpPerspective").toDouble()));
            d.warp.vDistort = int(std::lround(w.value("warpPerspectiveOther").toDouble()));
            d.warp.vertical = w.value("warpRotate").toString() == "Vrtc";
        }
    }

    const QByteArray engine = text.value("EngineData").toByteArray();
    QString str = text.value("Txt ").toString();
    if (!engine.isEmpty()) {
        EngineReader er{engine};
        const QVariant root = er.parse();
        const QString etext = path(root, {"EngineDict", "Editor", "Text"}).toString();
        if (!etext.isEmpty())
            str = etext;
        QStringList fonts;
        for (const QVariant& f : path(root, {"ResourceDict", "FontSet"}).toList())
            fonts << f.toMap().value("Name").toString();
        CharStyle normal;
        normal.family.clear();
        const QVariant normalSheet = path(root, {"ResourceDict", "StyleSheetSet", "0", "StyleSheetData"});
        applyStyleSheet(normalSheet.toMap(), fonts, dpi, normal);
        if (normal.family.isEmpty())
            normal.family = "Arial";
        // Style runs.
        const QVariantList runArray = path(root, {"EngineDict", "StyleRun", "RunArray"}).toList();
        const QVariantList runLengths = path(root, {"EngineDict", "StyleRun", "RunLengthArray"}).toList();
        str.replace('\r', '\n');
        const bool trailing = str.endsWith('\n');
        for (int i = 0; i < runArray.size(); ++i) {
            CharStyle s = normal;
            applyStyleSheet(path(runArray[i], {"StyleSheet", "StyleSheetData"}).toMap(), fonts, dpi, s);
            d.runs.push_back({runLengths.value(i).toInt(), s});
        }
        // Paragraph runs.
        const QVariantList pArray = path(root, {"EngineDict", "ParagraphRun", "RunArray"}).toList();
        const QVariantList pLengths = path(root, {"EngineDict", "ParagraphRun", "RunLengthArray"}).toList();
        if (trailing)
            str.chop(1);
        d.text = str;
        int acc = 0;
        for (int i = 0; i < pArray.size(); ++i) {
            const QVariantMap props = path(pArray[i], {"ParagraphSheet", "Properties"}).toMap();
            ParaStyle ps;
            static const int justMap[] = {0, 2, 1, 3, 5, 4, 6};
            ps.align = justMap[std::clamp(props.value("Justification").toInt(), 0, 6)];
            const double toPt = 72.0 / dpi;
            ps.indentFirst = props.value("FirstLineIndent").toDouble() * toPt;
            ps.indentLeft = props.value("StartIndent").toDouble() * toPt;
            ps.indentRight = props.value("EndIndent").toDouble() * toPt;
            ps.spaceBefore = props.value("SpaceBefore").toDouble() * toPt;
            ps.spaceAfter = props.value("SpaceAfter").toDouble() * toPt;
            const int len = pLengths.value(i).toInt();
            const int paras = std::max(1, int(QStringView(d.text).mid(acc, len).count('\n')) + (acc + len >= d.text.size() ? 1 : 0));
            for (int k = 0; k < paras; ++k)
                d.paras.push_back(ps);
            acc += len;
        }
        // Box (paragraph) text.
        const QVariantList box = path(root, {"EngineDict", "Rendered", "Shapes", "Children", "0", "Cookie", "Photoshop", "BoxBounds"}).toList();
        const int shapeType = path(root, {"EngineDict", "Rendered", "Shapes", "Children", "0", "Cookie", "Photoshop", "ShapeType"}).toInt();
        if (shapeType == 1 && box.size() == 4) {
            d.boxText = true;
            d.box = QSizeF(box[2].toDouble() - box[0].toDouble(), box[3].toDouble() - box[1].toDouble());
            d.transform = QTransform::fromTranslate(box[0].toDouble(), box[1].toDouble()) * d.transform;
        }
        if (!d.vertical)
            for (StyleRun& r : d.runs)
                r.style.rotateRoman = r.style.tcy = false;
        if (!d.runs.empty())
            d.typingStyle = d.runs.front().style;
    } else {
        str.replace('\r', '\n');
        if (str.endsWith('\n'))
            str.chop(1);
        d.text = str;
    }
    if (d.text.isEmpty())
        return false;
    d.normalize();
    out = d;
    return true;
}

} // namespace TextEngine
