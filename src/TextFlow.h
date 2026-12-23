#pragma once

#include <QAbstractTextDocumentLayout>
#include <QColor>
#include <QFont>
#include <QLineF>
#include <QPainterPath>
#include <QVector>

#include <functional>
#include <vector>

// Lays out paragraph text inside any closed shape, and handles what Qt's own document layout can't:
// hyphenation and the Asian line-break rules (kinsoku). Used by TextLayout in place of the normal layout.
class TextFlow : public QAbstractTextDocumentLayout
{
public:
    struct Para { // lengths in document pixels
        double left = 0, right = 0, first = 0, before = 0, after = 0, leading = 14;
        Qt::Alignment align = Qt::AlignLeft;
        int kinsoku = 2;      // 0 none, 1 weak, 2 strong
        bool hyphenate = false;
        QString marker;       // bullet or number in front of the first line
        double markerWidth = 0;
        Qt::Alignment last = Qt::AlignLeft; // the last line of a justified paragraph
        std::function<double(int from, int to)> lineLeading; // leading of a line, by document positions (optional)
    };
    // An empty shape means the plain box.
    TextFlow(QTextDocument* doc, std::vector<Para> paras, const QSizeF& box, const QPainterPath& shape, const QString& language);

    void draw(QPainter* p, const PaintContext& ctx) override;
    int hitTest(const QPointF& point, Qt::HitTestAccuracy accuracy) const override;
    int pageCount() const override { return 1; }
    QSizeF documentSize() const override { return m_size; }
    QRectF frameBoundingRect(QTextFrame*) const override { return QRectF(QPointF(0, 0), m_size); }
    QRectF blockBoundingRect(const QTextBlock& block) const override;
    void relayout();
    // Text that didn't fit inside the shape or box.
    bool overflows() const { return m_overflow; }

protected:
    void documentChanged(int from, int charsRemoved, int charsAdded) override;

private:
    struct Span {
        double a, b;
    };
    std::vector<Span> spansAt(double y) const;
    std::vector<Span> spansIn(double top, double bottom) const; // free across the whole band
    struct Extra {     // hyphens at line ends, list markers
        QPointF pos;   // baseline start
        QString text;
        QFont font;
        QColor color;
    };

    std::vector<Para> m_paras;
    QSizeF m_box, m_size;
    QVector<QLineF> m_edges; // the shape's outline, top to bottom; empty = plain box
    QString m_language;
    std::vector<Extra> m_extras;
    bool m_overflow = false;
};

namespace AsianType {
bool isCjk(QChar c);
bool cannotStartLine(QChar c, int kinsoku); // closing brackets, small kana, long marks...
bool cannotEndLine(QChar c);                // opening brackets
}
