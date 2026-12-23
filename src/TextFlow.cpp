#include "TextFlow.h"
#include "Spell.h"

#include <QFontMetricsF>
#include <QPainter>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextLayout>

#include <algorithm>
#include <cmath>

namespace AsianType {

bool isCjk(QChar c)
{
    const ushort u = c.unicode();
    return (u >= 0x2E80 && u <= 0x9FFF) || (u >= 0xAC00 && u <= 0xD7AF) || (u >= 0xF900 && u <= 0xFAFF) ||
           (u >= 0xFE30 && u <= 0xFE4F) || (u >= 0xFF00 && u <= 0xFFEF) || c.isSurrogate();
}

bool cannotStartLine(QChar c, int kinsoku)
{
    static const QString weak = QString::fromUtf8("、。，．・：；？！゛゜」』）】〕〉》］｝’”)]},.:;?!");
    static const QString strong = QString::fromUtf8("ヽヾーァィゥェォッャュョヮヵヶぁぃぅぇぉっゃゅょゎゝゞ々‐～…‥％℃");
    return kinsoku > 0 && (weak.contains(c) || (kinsoku > 1 && strong.contains(c)));
}

bool cannotEndLine(QChar c)
{
    static const QString open = QString::fromUtf8("「『（【〔〈《［｛‘“([{￥＄");
    return open.contains(c);
}

} // namespace AsianType

TextFlow::TextFlow(QTextDocument* doc, std::vector<Para> paras, const QSizeF& box, const QPainterPath& shape,
                   const QString& language)
    : QAbstractTextDocumentLayout(doc), m_paras(std::move(paras)), m_box(box), m_size(box), m_language(language)
{
    if (m_paras.empty())
        m_paras.resize(1);
    if (!shape.isEmpty()) {
        for (const QPolygonF& poly : shape.simplified().toSubpathPolygons()) {
            for (int i = 0; i < poly.size(); ++i) {
                QLineF e(poly[i], poly[(i + 1) % poly.size()]);
                if (e.y1() == e.y2())
                    continue;
                if (e.y1() > e.y2())
                    e.setPoints(e.p2(), e.p1());
                m_edges.push_back(e);
            }
        }
    }
}

std::vector<TextFlow::Span> TextFlow::spansAt(double y) const
{
    std::vector<double> xs;
    for (const QLineF& e : m_edges)
        if (y >= e.y1() && y < e.y2())
            xs.push_back(e.x1() + (e.x2() - e.x1()) * (y - e.y1()) / (e.y2() - e.y1()));
    std::sort(xs.begin(), xs.end());
    std::vector<Span> out;
    for (size_t i = 0; i + 1 < xs.size(); i += 2)
        if (xs[i + 1] - xs[i] > 0.5)
            out.push_back({xs[i], xs[i + 1]});
    return out;
}

std::vector<TextFlow::Span> TextFlow::spansIn(double top, double bottom) const
{
    if (m_edges.isEmpty())
        return {{0.0, m_box.width()}};
    const int n = std::clamp(int((bottom - top) / 2), 6, 60);
    std::vector<Span> acc;
    for (int i = 0; i <= n; ++i) {
        const double y = std::clamp(top + (bottom - top) * i / n, top + 0.01, bottom - 0.01);
        const std::vector<Span> row = spansAt(y);
        if (i == 0) {
            acc = row;
        } else {
            std::vector<Span> both;
            for (const Span& a : acc)
                for (const Span& b : row) {
                    const Span s{std::max(a.a, b.a), std::min(a.b, b.b)};
                    if (s.b - s.a > 0.5)
                        both.push_back(s);
                }
            acc = both;
        }
        if (acc.empty())
            break;
    }
    return acc;
}

void TextFlow::documentChanged(int, int, int)
{
    relayout();
}

void TextFlow::relayout()
{
    m_extras.clear();
    m_overflow = false;
    double y = 0;
    double under = -1; // room below every baseline, the same for all lines so their distances are exactly the leading
    const double bottom = m_box.height();
    for (QTextBlock b = document()->begin(); b.isValid(); b = b.next()) {
        const Para& p = m_paras[std::min(size_t(b.blockNumber()), m_paras.size() - 1)];
        QTextLayout* tl = b.layout();
        const QString text = b.text();
        const bool rtl = b.textDirection() == Qt::RightToLeft;
        QTextOption opt = document()->defaultTextOption();
        opt.setTextDirection(b.textDirection());
        // Qt only justifies when Justify stands alone.
        opt.setAlignment(p.align & Qt::AlignJustify ? Qt::Alignment(Qt::AlignJustify) : p.align);
        opt.setWrapMode(QTextOption::WordWrap);
        if (!tl->formats().isEmpty())
            tl->clearFormats();
        tl->setTextOption(opt);
        tl->setPosition(QPointF(0, 0));
        if (b.blockNumber() > 0)
            y += p.before;
        const bool justify = p.align & Qt::AlignJustify;
        double lead = std::max(1.0, p.leading);
        const bool trailing = !justify && !text.isEmpty() && text.back().isSpace(); // spaces at the end don't count
        const bool ownLeading = p.lineLeading && m_edges.isEmpty(); // line by line
        struct Placed {
            int length;
            double x, width, baseline, space; // space: added to every word space
        };
        std::vector<Placed> placed;
        bool spaced = false;

        // The free stretches of the line at `top`, after indents.
        bool firstLine = true;
        auto stretches = [&](double top) {
            std::vector<Span> s = top + lead > bottom + lead * 0.35 || (!m_edges.isEmpty() && top + lead > bottom + 0.5)
                                      ? std::vector<Span>{{0.0, m_box.width()}}
                                      : spansIn(top, top + lead);
            for (Span& q : s) {
                q.a += p.left + p.markerWidth;
                q.b -= p.right;
            }
            if (!s.empty() && firstLine) {
                if (rtl)
                    s.back().b -= p.first;
                else
                    s.front().a += p.first;
            }
            s.erase(std::remove_if(s.begin(), s.end(), [&](const Span& q) { return q.b - q.a < lead * 0.3; }), s.end());
            if (s.empty() && top + lead > bottom)
                s = {{0.0, std::max(10.0, m_box.width())}};
            if (rtl)
                std::reverse(s.begin(), s.end());
            return s;
        };
        const double step = std::max(1.0, lead / 8);
        std::vector<Span> spans = stretches(y);
        size_t next = 0;
        auto advance = [&] { // to the next free stretch
            if (++next < spans.size())
                return;
            y += lead;
            next = 0;
            spans = stretches(y);
            while (spans.empty()) {
                y += step;
                spans = stretches(y);
            }
        };
        while (spans.empty()) {
            y += step;
            spans = stretches(y);
        }

        tl->beginLayout();
        int lineNo = 0;
        while (true) {
            QTextLine line = tl->createLine();
            if (!line.isValid())
                break;
            const int start = line.textStart();
            // Find a stretch the next word fits in; a word too long for all of them is cut.
            const double startY = y;
            const size_t startNext = next;
            const std::vector<Span> startSpans = spans;
            bool fits = false;
            for (int tries = 0; tries < 4000; ++tries) {
                const double w = spans[next].b - spans[next].a;
                line.setLineWidth(w);
                if (line.naturalTextWidth() <= w + 0.5) {
                    fits = true;
                    break;
                }
                if (m_edges.isEmpty() || y > bottom)
                    break;
                advance();
            }
            if (!fits) {
                y = startY;
                next = startNext;
                spans = startSpans;
            }
            const double w = spans[next].b - spans[next].a;
            const int rest = int(text.size()) - start;
            int natural = fits ? line.textLength() : 0;
            double space = 0;
            if (justify && fits && natural < rest) {
                // Word spaces may shrink to 80% to get one more word in.
                int wordEnd = start + natural;
                while (wordEnd < text.size() && !text[wordEnd].isSpace())
                    ++wordEnd;
                opt.setWrapMode(QTextOption::WrapAnywhere);
                opt.setAlignment(Qt::AlignLeft);
                tl->setTextOption(opt);
                line.setNumColumns(std::min(rest, wordEnd - start + 1), 1e6);
                double spaces = 0;
                int count = 0;
                for (int i = start; i < wordEnd; ++i)
                    if (text[i] == ' ') {
                        spaces += std::abs(line.cursorToX(i + 1) - line.cursorToX(i));
                        ++count;
                    }
                const double full = std::abs(line.cursorToX(wordEnd) - line.cursorToX(start));
                opt.setAlignment(Qt::AlignJustify);
                tl->setTextOption(opt);
                if (count > 0 && full > w && full - spaces * 0.2 <= w) {
                    while (wordEnd < text.size() && text[wordEnd].isSpace())
                        ++wordEnd; // spaces after it hang over the edge
                    natural = wordEnd - start;
                    space = (w - full) / count;
                    spaced = true;
                }
                line.setNumColumns(natural, space < 0 ? full + 100 : w); // (a line never gets longer than its width)
                opt.setWrapMode(QTextOption::WordWrap);
                tl->setTextOption(opt);
            }
            QString hyphen;
            double hyphenWidth = 0;
            QFont hyphenFont;
            QColor hyphenColor;
            if (!fits || (space == 0 && natural < rest && (p.hyphenate || p.kinsoku < 2))) {
                // Measure further than the natural break to see what else would fit.
                const int look = std::min(rest, natural + 200);
                opt.setWrapMode(QTextOption::WrapAnywhere); // so a line can end where it's told to
                const Qt::Alignment align = opt.alignment();
                opt.setAlignment(Qt::AlignLeft); // measured as it is, not justified
                tl->setTextOption(opt);
                line.setNumColumns(look, 1e6);
                const double x0 = line.cursorToX(start);
                auto widthTo = [&](int n) { return std::abs(line.cursorToX(start + n) - x0); };
                int best = natural;
                if (!fits) {
                    best = 1;
                    while (best < look && widthTo(best + 1) <= w)
                        ++best;
                } else if (p.kinsoku < 2) {
                    for (int n = natural + 1; n < look && widthTo(n) <= w; ++n) {
                        const QChar before = text[start + n - 1], after = text[start + n];
                        if (!AsianType::isCjk(before) && !AsianType::isCjk(after))
                            continue;
                        if (p.kinsoku == 0 || (!AsianType::cannotEndLine(before) && !AsianType::cannotStartLine(after, 1)))
                            best = n;
                    }
                }
                if (fits && p.hyphenate && best == natural) {
                    int ws = start + natural, we = ws;
                    while (we < text.size() && text[we].isLetter())
                        ++we;
                    if (we > ws && !AsianType::isCjk(text[ws])) {
                        const auto formats = b.textFormats();
                        QTextCharFormat cf = b.charFormat();
                        for (const auto& f : formats)
                            if (ws >= f.start && ws < f.start + f.length)
                                cf = f.format;
                        hyphenFont = cf.font();
                        hyphenColor = cf.foreground().color();
                        hyphenWidth = QFontMetricsF(hyphenFont, paintDevice()).horizontalAdvance('-');
                        const QVector<int> pts = Spell::hyphenPoints(text.mid(ws, we - ws), m_language);
                        for (int k : pts)
                            if (widthTo(natural + k) + hyphenWidth <= w) {
                                best = natural + k;
                                hyphen = "-";
                            }
                    }
                }
                opt.setAlignment(align);
                tl->setTextOption(opt);
                line.setNumColumns(best, hyphen.isEmpty() ? w : w - hyphenWidth);
                opt.setWrapMode(QTextOption::WordWrap);
                tl->setTextOption(opt);
            }
            if (ownLeading)
                lead = std::max(1.0, p.lineLeading(b.position() + start, b.position() + start + line.textLength()));
            if (under < 0)
                under = line.height() - line.ascent();
            const double lineTop = y + lead - under - line.ascent();
            double x = spans[next].a + (rtl && !hyphen.isEmpty() ? hyphenWidth : 0);
            if (justify && start + line.textLength() >= text.size() && p.last != Qt::AlignLeft) {
                int wordEnd = int(text.size());
                while (wordEnd > start && text[wordEnd - 1].isSpace())
                    --wordEnd;
                const double room = w - std::abs(line.cursorToX(wordEnd) - line.cursorToX(start));
                const int gaps = int(QStringView(text).mid(start, wordEnd - start).count(QChar(' ')));
                if (p.last == Qt::AlignJustify && gaps > 0 && room > 0) {
                    space = room / gaps;
                    spaced = true;
                } else if (p.last != Qt::AlignJustify) {
                    x += (rtl ? -1 : 1) * room / (p.last == Qt::AlignHCenter ? 2 : 1);
                }
            }
            if (trailing && (p.align & (Qt::AlignHCenter | Qt::AlignRight)) && start + line.textLength() >= text.size()) {
                int wordEnd = int(text.size());
                while (wordEnd > start && text[wordEnd - 1].isSpace())
                    --wordEnd;
                x += std::abs(line.cursorToX(int(text.size())) - line.cursorToX(wordEnd)) / (p.align & Qt::AlignHCenter ? 2 : 1);
            }
            line.setPosition(QPointF(x, lineTop));
            placed.push_back({line.textLength(), x, space < 0 ? w + 0.5 : line.width(), lineTop + line.ascent(), space});
            if (y + lead > bottom + 0.5)
                m_overflow = true;
            if (!hyphen.isEmpty()) {
                const double x = line.cursorToX(line.textStart() + line.textLength());
                m_extras.push_back({QPointF(rtl ? x - hyphenWidth : x, lineTop + line.ascent()), hyphen, hyphenFont, hyphenColor});
            }
            if (lineNo == 0 && !p.marker.isEmpty()) {
                const QTextCharFormat cf = b.charFormat();
                const double mw = QFontMetricsF(cf.font(), paintDevice()).horizontalAdvance(p.marker);
                m_extras.push_back({QPointF(spans[next].a - mw - p.markerWidth * 0.25, lineTop + line.ascent()), p.marker,
                                    cf.font(), cf.foreground().color()});
            }
            ++lineNo;
            const int end = line.textStart() + line.textLength();
            firstLine = false;
            if (end >= text.size()) {
                y += lead;
                break;
            }
            advance();
        }
        tl->endLayout();
        if (spaced) {
            // Again with the word spaces changed, every line ending where it was found to.
            QList<QTextLayout::FormatRange> ranges;
            int at = 0;
            for (const Placed& l : placed) {
                if (l.space != 0) {
                    QTextLayout::FormatRange f;
                    f.start = at;
                    f.length = l.length;
                    f.format.setFontWordSpacing(l.space);
                    ranges.push_back(f);
                }
                at += l.length;
            }
            tl->setFormats(ranges);
            opt.setAlignment(Qt::AlignJustify);
            opt.setWrapMode(QTextOption::WrapAnywhere);
            tl->setTextOption(opt);
            tl->beginLayout();
            for (const Placed& l : placed) {
                QTextLine line = tl->createLine();
                if (!line.isValid())
                    break;
                line.setNumColumns(l.length, l.width);
                line.setPosition(QPointF(l.x, l.baseline - line.ascent()));
            }
            tl->endLayout();
        }
        y += p.after;
    }
    m_size = QSizeF(m_box.width(), std::max(y, m_box.height()));
}

void TextFlow::draw(QPainter* p, const PaintContext& ctx)
{
    p->save();
    p->setPen(ctx.palette.color(QPalette::Text));
    for (QTextBlock b = document()->begin(); b.isValid(); b = b.next())
        b.layout()->draw(p, QPointF(0, 0));
    for (const Extra& e : m_extras) {
        p->setFont(e.font);
        p->setPen(e.color);
        p->drawText(e.pos, e.text);
    }
    p->restore();
}

int TextFlow::hitTest(const QPointF& pt, Qt::HitTestAccuracy) const
{
    int best = 0;
    double bestD = 1e18;
    for (QTextBlock b = document()->begin(); b.isValid(); b = b.next()) {
        const QTextLayout* tl = b.layout();
        for (int i = 0; i < tl->lineCount(); ++i) {
            const QTextLine l = tl->lineAt(i);
            const QRectF r(l.x(), l.y(), l.width(), l.height());
            const double dx = pt.x() < r.left() ? r.left() - pt.x() : pt.x() > r.right() ? pt.x() - r.right() : 0;
            const double dy = pt.y() < r.top() ? r.top() - pt.y() : pt.y() > r.bottom() ? pt.y() - r.bottom() : 0;
            const double d = dy * 4 + dx;
            if (d < bestD) {
                bestD = d;
                best = b.position() + l.xToCursor(pt.x());
            }
        }
    }
    return best;
}

QRectF TextFlow::blockBoundingRect(const QTextBlock& block) const
{
    return block.layout()->boundingRect();
}
