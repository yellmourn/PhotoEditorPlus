#pragma once

#include <QRawFont>

#include <QMap>

#include <QColor>
#include <QFont>
#include <QFontMetricsF>
#include <QImage>
#include <QJsonObject>
#include <QLineF>
#include <QPainterPath>
#include <QPolygonF>
#include <QRectF>
#include <QString>
#include <QTransform>
#include <QVariant>

#include <array>
#include <functional>
#include <memory>
#include <vector>

class QPainter;
class QTextDocument;

// ---------------------------------------------------------------- type styles

// Character panel settings for a run of text.
struct CharStyle {
    QString family = "Arial";
    QString style = "Regular";   // font face, e.g. "Bold Italic"
    double size = 12;            // points
    double leading = 0;          // points, 0 = Auto (120% of the size)
    int kerning = 1;             // 0 = 0 (off), 1 = Metrics, 2 = Optical
    int tracking = 0;            // 1/1000 em
    double hScale = 100, vScale = 100; // %
    double baselineShift = 0;    // points, up is positive
    QColor color = Qt::black;
    bool fauxBold = false, fauxItalic = false, allCaps = false, smallCaps = false;
    bool superscript = false, subscript = false, underline = false, strike = false;
    // OpenType features (bits of OpenTypeBit; standard ligatures + contextual alternates on by default),
    // stylistic set 1..20 (0 = none) and variable-font axes ("wght=700;wdth=90"; empty = font default).
    int openType = 3;
    int stylisticSet = 0;
    QString axes;
    // Asian type: Tsume (closes up the space around characters, 0..100 %), Tate-Chu-Yoko (a few characters side by
    // side in a vertical column) and Latin letters lying on their side in vertical type.
    int tsume = 0;
    bool tcy = false, rotateRoman = false;
    QString psName;       // the font's name inside the PSD file it came from (kept for fonts that aren't installed)

    bool operator==(const CharStyle& o) const;
    bool operator!=(const CharStyle& o) const { return !(*this == o); }
    QJsonObject toJson() const;
    static CharStyle fromJson(const QJsonObject& o);
};

enum class CharField {
    Family, Style, Size, Leading, Kerning, Tracking, HScale, VScale, Baseline, Color,
    FauxBold, FauxItalic, AllCaps, SmallCaps, Superscript, Subscript, Underline, Strike,
    OpenType, StylisticSet, Axes, Tsume, TateChuYoko, RotateRoman
};
enum OpenTypeBit {
    OtLigatures = 1, OtContextual = 2, OtDiscretionary = 4, OtSwash = 8, OtStylistic = 16, OtTitling = 32,
    OtOrdinals = 64, OtFractions = 128, OtOldstyle = 256
};
// True when this build can show OpenType features and variable font axes (Qt 6.7 or newer).
bool openTypeSupported();
// "wght=700;wdth=90" <-> map
QMap<QString, double> parseAxes(const QString& s);
QString formatAxes(const QMap<QString, double>& m);
void applyCharField(CharStyle& s, CharField f, const QVariant& v);

// Paragraph panel settings.
struct ParaStyle {
    int align = 0;   // 0 left, 1 center, 2 right, 3 justify last left, 4 last centered, 5 last right, 6 justify all
    double indentLeft = 0, indentRight = 0, indentFirst = 0, spaceBefore = 0, spaceAfter = 0; // points
    bool hyphenate = false;
    int list = 0;    // 0 none, 1 bullets, 2 numbers (1. 2. 3. across neighbouring numbered paragraphs)
    int direction = 0; // 0 automatic (from the first letters), 1 left to right, 2 right to left (Arabic, Hebrew)

    int kinsoku = 2;   // which characters may not start or end a line in Japanese and Chinese: 0 none, 1 weak, 2 strong
    int mojikumi = 0;  // Asian punctuation: 0 full width, 1 half width

    bool operator==(const ParaStyle& o) const;
    QJsonObject toJson() const;
    static ParaStyle fromJson(const QJsonObject& o);
};

enum class ParaField { Align, IndentLeft, IndentRight, IndentFirst, SpaceBefore, SpaceAfter, Hyphenate, List, Direction, Kinsoku, Mojikumi };
void applyParaField(ParaStyle& s, ParaField f, const QVariant& v);

// Warp Text dialog.
enum class WarpStyle { None, Arc, ArcLower, ArcUpper, Arch, Bulge, ShellLower, ShellUpper, Flag, Wave, Fish, Rise,
                       Fisheye, Inflate, Squeeze, Twist };
QStringList warpStyleNames();

struct TextWarp {
    WarpStyle style = WarpStyle::None;
    bool vertical = false;  // bend along the vertical axis
    int bend = 50;          // -100..100 %
    int hDistort = 0, vDistort = 0; // -100..100 %
    bool operator==(const TextWarp& o) const
    {
        return style == o.style && vertical == o.vertical && bend == o.bend && hDistort == o.hDistort && vDistort == o.vDistort;
    }
};

// ---------------------------------------------------------------- type layer data

struct VectorPath;

struct StyleRun {
    int length = 0;
    CharStyle style;
};

// The editable contents of a type layer. Text space: for point text (0,0) is the start of
// the first baseline; for paragraph text it is the top-left corner of the text box.
struct TextData {
    QString text;                    // paragraphs are separated by '\n'
    std::vector<StyleRun> runs;      // lengths add up to text.size()
    std::vector<ParaStyle> paras;    // one per paragraph
    CharStyle typingStyle;           // used while the text is empty
    bool boxText = false;            // paragraph (box) text instead of point text
    QSizeF box;                      // text box size (text space units = document pixels)
    bool vertical = false;
    int antiAlias = 2;               // 0 none, 1 sharp, 2 crisp, 3 strong, 4 smooth
    double soften = 0;               // blurs the letters (document pixels), to sit in a photo that isn't sharp
    QTransform transform;            // text space -> document
    TextWarp warp;
    QPoint rasterOffset;             // where the layer pixels were put by the last render
    // Type on a path: the text runs along `path` (text space), starting `pathStart` pixels along it.
    bool onPath = false;
    QPainterPath path;
    double pathStart = 0;
    bool pathFlip = false;           // on the other side of the path, running the other way

    // Type inside a shape: `path` is the shape (text space, its bounds are the text box). Box text only.
    bool inShape = false;
    QString language;                // hyphenation and spelling ("en-us"); empty = the default language

    int paragraphCount() const { return int(text.count('\n')) + 1; }
    int paragraphAt(int pos) const;
    std::pair<int, int> paragraphRange(int index) const; // [start, end) without the '\n'
    CharStyle styleAt(int pos) const;      // style of the character before pos (or after at the start)
    ParaStyle& para(int index);
    const ParaStyle& para(int index) const;

    void insert(int pos, const QString& s, const CharStyle& style);
    void remove(int pos, int length);
    // Swaps a stretch of text for another, keeping the style of its first character.
    void replace(int pos, int length, const QString& s);
    void setShape(const QPainterPath& shape); // text space; moves the text box onto it
    void resizeBox(const QSizeF& size);       // the shape stretches along
    void applyChar(int from, int to, const std::function<void(CharStyle&)>& f);
    void applyPara(int from, int to, const std::function<void(ParaStyle&)>& f);
    void normalize();

    QString layerName() const;
    QJsonObject toJson() const;
    static TextData fromJson(const QJsonObject& o);
};

// ---------------------------------------------------------------- layout and rendering

// Lays out a TextData for a document resolution, for drawing and for the caret / hit tests.
class TextLayout
{
public:
    TextLayout(const TextData& data, double dpi);
    ~TextLayout();

    QRectF frame() const;          // point text: the lines' box; box text: the box (text space)
    // Paragraph type: how far the lines sit above the usual place, so the first tall letters touch the box.
    double boxLift() const { return m_data.boxText && !m_data.vertical ? -m_docOffset.y() : 0; }
    QRectF paintBounds() const;    // area the drawing can touch (text space)
    QLineF caret(int pos) const;   // from top to bottom of the line (text space)
    int hitTest(const QPointF& p) const;
    QPainterPath selection(int from, int to) const;
    int lineStart(int pos) const;
    int lineEnd(int pos) const;
    int moveVertical(int pos, int lines) const; // up (-1) / down (+1) a line
    void paint(QPainter& p) const;              // in text space
    // The letters as outlines (text space) with their colours, bottom to top.
    std::vector<std::pair<QPainterPath, QColor>> outlines() const;
    double pointsToPixels(double pt) const { return pt * m_dpi / 72.0; }

    QFont fontFor(const CharStyle& s) const;
    // Superscript and subscript: size and shift as a share of the type size (Photoshop's usual values).
    static constexpr double kScriptSize = 0.583, kScriptShift = 0.333;
    static constexpr double kFauxBold = 0.027; // how much wider faux bold makes each stem and letter
    QFont verticalFont(CharStyle s, bool lying) const;
    QRectF warpBounds() const; // the box Warp Text bends (text space)
    double trackingOf(const CharStyle& s) const;
    double raiseOf(const CharStyle& s) const;
    double lyingAdvance(int i, const QFontMetricsF& fm, QChar ch) const;

private:
    struct VChar {
        QRectF rect;   // character cell (text space)
        int pos;
        QFont font;
        QColor color;
        QChar ch;
        bool outline;
        double rot = 0;      // degrees (brackets and rotated Latin letters)
        QPointF shift;       // from the usual place (small kana, commas)
        bool tcy = false;    // one of several characters side by side
    };
    std::vector<double> asianSpacing() const; // extra space after each character (pixels), empty = none
    void layoutHorizontal();
    void layoutVertical();
    void layoutPath();
    struct PChar {
        int pos;
        double x0, x1;   // along the path (pixels from its start)
        double shift;    // baseline shift (up)
        QFont font;
        QColor color;
        QChar ch;
        bool outline;
    };
    // Point and direction (degrees, painter rotation) at distance s along the path.
    bool pathPose(double s, QPointF* pt, double* rot, bool clampEnds) const;
    QPolygonF charQuad(const PChar& c) const;
    std::vector<PChar> m_pchars;
    // Shaped glyphs along the path (from the HarfBuzz-shaped lines, so joined scripts and ligatures stay intact).
    struct PGlyph {
        QRawFont font;
        quint32 index;
        double x, advance; // along the path
        double dy;         // offset from the baseline (marks, diacritics)
        double shift;      // baseline shift (up)
        QColor color;
        bool outline;
    };
    std::vector<PGlyph> m_pglyphs;
    double m_pathLen = 0, m_pathAscent = 0, m_pathDescent = 0, m_pathEnd = 0;

    const TextData& m_data;
    double m_dpi;
    QImage m_device;                 // the device fonts are measured on
    std::unique_ptr<QTextDocument> m_doc;
    QPointF m_docOffset;             // where the text document sits in text space
    std::vector<VChar> m_vchars;     // vertical type: one cell per character (plus paragraph ends)
    QRectF m_vframe;
};

struct TextRaster {
    QImage image;    // ARGB32 premultiplied
    QPoint offset;   // document position of the image
};

namespace TextEngine {
// Dynamic text: {date}, {time}, {file}, {width}, {height}, {dpi}, {page}, {pages} in type layers are replaced with the
// document's values when the layer is drawn (the layer keeps the codes, so they stay up to date).
struct DynamicContext {
    QString fileName;
    int width = 0, height = 0;
    double dpi = 72;
    int page = 1, pages = 1;
};
bool hasDynamic(const TextData& data);
TextData expandDynamic(const TextData& data, const DynamicContext& ctx);
QStringList dynamicCodes(); // the codes, for the Type menu
// Renders the text (with its transform and warp) into document pixels.
TextRaster rasterize(const TextData& data, double dpi);
// The letters as outlines in document pixels, with the transform and warp applied.
std::vector<std::pair<QPainterPath, QColor>> outlines(const TextData& data, double dpi);
// The same as editable paths, one for each colour.
std::vector<std::pair<VectorPath, QColor>> letterPaths(const TextData& data, double dpi);
// Renders the text into a selection-shaped mask (Type Mask tools).
QImage rasterizeMask(const TextData& data, double dpi, const QSize& docSize);
// The paint device text is laid out and drawn on. Its resolution is always the same, and font sizes are scaled to
// the document's: Qt drops letter spacing on devices coarser than the screen.
constexpr double kDeviceDpi = 96.0;
QImage makeDevice(const QSize& size);
// Distorts an image with a warp style; returns the result and where its top-left lands
// (relative to the source image); `box` is the part of it the style is made for.
QImage warpImage(const QImage& src, const TextWarp& warp, const QRectF& box, QPointF* offset);
// A warp style as a Bezier patch over a W x H box (4 x 4 points, row by row), and where a point of the box (0..1) lands.
std::array<QPointF, 16> warpGrid(const TextWarp& warp, double W, double H);
QPointF warpPoint(const std::array<QPointF, 16>& grid, double u, double v);
// Parses Photoshop's type layer block (TySh): text, transform and the main style.
// Index of a Photoshop warp style name ("warpArc") in WarpStyle, 0 when unknown.
int warpStyleFromPsd(const QString& name);
bool parsePsdText(const QByteArray& tysh, TextData& out, double dpi);
}
