// Self-checks for type and shapes: text inside a shape, hyphenation, spelling, letters as outlines, vertical
// Asian type, find and replace, matching fonts and the user's own shapes.
// PEP_TYPE_SHOTS=<folder> writes pictures of the results to look at.
#include "Document.h"
#include "GradientDef.h"
#include "Layer.h"
#include "PsdFormat.h"
#include "MatchFont.h"
#include "Spell.h"
#include "TextEngine.h"
#include "TextFlow.h"
#include "VectorPath.h"
#include "dialogs/TextSearchDialogs.h"
#include "tools/AnnotateTools.h"
#include "tools/PathTools.h"
#include "tools/TextTool.h"

#include <QFontDatabase>
#include <QImage>
#include <QPainter>
#include <QTemporaryDir>
#include <QTextStream>

#include <cmath>
#include <memory>

namespace {
int failures = 0;
#define CHECK(cond) do { if (!(cond)) { QTextStream(stdout) << "FAIL TypeChecks line " << __LINE__ << ": " #cond "\n"; ++failures; } } while (0)

TextData makeText(const QString& s, double size, const QString& family = "Liberation Sans")
{
    TextData d;
    CharStyle c;
    c.family = family;
    c.style = "Regular";
    c.size = size;
    c.color = Qt::black;
    d.typingStyle = c;
    d.insert(0, s, c);
    d.normalize();
    return d;
}

QImage onWhite(const TextData& d, const QSize& size, const QPainterPath& frame = {})
{
    QImage img(size, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::white);
    QPainter p(&img);
    const TextRaster r = TextEngine::rasterize(d, 72);
    p.drawImage(r.offset, r.image);
    if (!frame.isEmpty()) {
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QColor(90, 170, 255));
        p.drawPath(frame);
    }
    return img;
}

void shot(const QString& name, const QImage& img)
{
    const QString dir = qEnvironmentVariable("PEP_TYPE_SHOTS");
    if (!dir.isEmpty())
        img.save(dir + "/" + name + ".png");
}

// Dark pixels of `img` that fall outside `area` (grown by a pixel or two).
int inkOutside(const QImage& img, const QPainterPath& area)
{
    QImage in(img.size(), QImage::Format_ARGB32_Premultiplied);
    in.fill(Qt::black);
    QPainter p(&in);
    p.setPen(QPen(Qt::white, 4));
    p.setBrush(Qt::white);
    p.drawPath(area);
    p.end();
    int n = 0;
    for (int y = 0; y < img.height(); ++y)
        for (int x = 0; x < img.width(); ++x)
            n += qGray(img.pixel(x, y)) < 128 && qGray(in.pixel(x, y)) < 128;
    return n;
}

double difference(const QImage& a, const QImage& b)
{
    double ink = 0, diff = 0;
    for (int y = 0; y < a.height(); ++y)
        for (int x = 0; x < a.width(); ++x) {
            ink += 255 - qGray(a.pixel(x, y));
            diff += std::abs(qGray(a.pixel(x, y)) - qGray(b.pixel(x, y)));
        }
    return ink > 0 ? diff / ink : 1;
}

const char* const kLorem = "Typography is the craft of arranging letters so that written language is readable and appealing "
                           "when displayed. Good typesetting balances extraordinary characteristics of individual letterforms "
                           "with comfortable measurements, considerate hyphenation and sensible spacing throughout.";

void shapeText()
{
    QPainterPath circle;
    circle.addEllipse(QRectF(20, 20, 360, 360));
    TextData d = makeText(kLorem, 20);
    d.setShape(circle);
    CHECK(d.inShape && d.boxText);
    QImage img = onWhite(d, QSize(400, 400), circle);
    shot("shape-circle", img);
    CHECK(inkOutside(onWhite(d, QSize(400, 400)), circle) == 0);
    // The caret stays inside, and clicking at it finds the same place.
    {
        TextLayout lay(d, 72);
        const QPainterPath local = d.transform.inverted().map(circle);
        for (int pos = 0; pos < d.text.size(); pos += 17) {
            const QLineF c = lay.caret(pos);
            CHECK(local.boundingRect().adjusted(-2, -2, 2, 2).contains(c.center()));
            CHECK(std::abs(lay.hitTest(c.center() + QPointF(0.5, 0)) - pos) <= 1);
        }
        CHECK(!lay.selection(3, 60).isEmpty());
    }
    // Keeps its shape through the file format, and stretches with its box.
    TextData back = TextData::fromJson(d.toJson());
    CHECK(back.inShape && back.path.boundingRect().toRect() == d.path.boundingRect().toRect());
    CHECK(difference(onWhite(d, QSize(400, 400)), onWhite(back, QSize(400, 400))) < 0.001);
    back.resizeBox(QSizeF(500, 200));
    CHECK(std::abs(back.path.boundingRect().width() - 500) < 0.5 && std::abs(back.path.boundingRect().height() - 200) < 0.5);
    // Justified in a triangle with hyphens.
    QPainterPath tri;
    tri.addPolygon(QPolygonF({QPointF(20, 380), QPointF(380, 380), QPointF(200, 10), QPointF(20, 380)}));
    TextData t = makeText(kLorem, 14);
    t.setShape(tri);
    t.applyPara(0, int(t.text.size()), [](ParaStyle& p) { p.align = 3; p.hyphenate = true; });
    shot("shape-triangle", onWhite(t, QSize(400, 400), tri));
    CHECK(inkOutside(onWhite(t, QSize(400, 400)), tri) < 8);
    // An empty or tiny shape must not hang or crash.
    TextData tiny = makeText(kLorem, 40);
    QPainterPath dot;
    dot.addRect(QRectF(5, 5, 3, 3));
    tiny.setShape(dot);
    onWhite(tiny, QSize(50, 50));
}

void hyphens()
{
    CHECK(Spell::hyphenPoints("typography", "en-us").contains(2) || !Spell::hyphenPoints("typography", "en-us").isEmpty());
    CHECK(Spell::hyphenPoints("cat", "en-us").isEmpty());
    TextData d = makeText(kLorem, 18);
    d.boxText = true;
    d.box = QSizeF(200, 500);
    d.transform = QTransform::fromTranslate(20, 20);
    const QImage plain = onWhite(d, QSize(240, 540));
    d.applyPara(0, int(d.text.size()), [](ParaStyle& p) { p.hyphenate = true; });
    const QImage hy = onWhite(d, QSize(240, 540));
    shot("hyphen-off", plain);
    shot("hyphen-on", hy);
    CHECK(difference(plain, hy) > 0.05);
    CHECK(TextLayout(d, 72).caret(int(d.text.size())).y2() <= 500);
}

void tracking()
{
    // Letter spacing is in 1/1000 of the type size, whatever the document's resolution.
    for (double dpi : {72.0, 96.0, 150.0, 300.0}) {
        TextData d = makeText("spacing", 20);
        const double plain = TextLayout(d, dpi).caret(6).x1();
        d.applyChar(0, int(d.text.size()), [](CharStyle& c) { c.tracking = 100; });
        const double add = TextLayout(d, dpi).caret(6).x1() - plain, want = 6 * 2 * dpi / 72;
        CHECK(std::abs(add - want) < want * 0.1);
        d.box = QSizeF(2000, 2000);
        CHECK(std::abs(TextLayout(d, dpi).frame().height() - 24 * dpi / 72) < 1.5);
    }
}

void spelling()
{
    CHECK(Spell::languages().contains("en-us") && Spell::languages().size() >= 8);
    CHECK(Spell::check("typography", "en-us"));
    CHECK(!Spell::check("typografy", "en-us"));
    CHECK(Spell::suggest("typografy", "en-us").contains("typography"));
    CHECK(Spell::check("don't", "en-us"));
    CHECK(Spell::check("colour", "en-gb") && !Spell::check("colour", "en-us"));
    CHECK(Spell::check(QString::fromUtf8("Straße"), "de") && Spell::check(QString::fromUtf8("été"), "fr"));
    const QString s = "Hello {date} wrold at www.example.com 42nd";
    const Spell::Word w = Spell::findMistake(s, 0, "en-us");
    CHECK(s.mid(w.start, w.length) == "wrold");
    CHECK(Spell::findMistake(s, w.start + w.length, "en-us").length == 0);
    Spell::ignore("wrold");
    CHECK(Spell::findMistake(s, 0, "en-us").length == 0);
}

void outlines()
{
    TextData d = makeText("Shape & Bezier 8%", 60);
    d.transform = QTransform().translate(20, 90).rotate(3);
    d.applyChar(0, 5, [](CharStyle& c) { c.fauxBold = true; });
    d.warp.style = WarpStyle::Arc;
    d.warp.bend = 20;
    const QImage raster = onWhite(d, QSize(620, 200));
    const auto parts = TextEngine::outlines(d, 72);
    CHECK(TextEngine::letterPaths(d, 72).size() == 1);
    QImage drawn(raster.size(), QImage::Format_ARGB32_Premultiplied), shape = drawn;
    drawn.fill(Qt::white);
    shape.fill(Qt::white);
    {
        QPainter p(&drawn), q(&shape);
        p.setRenderHint(QPainter::Antialiasing);
        q.setRenderHint(QPainter::Antialiasing);
        for (const auto& [path, color] : parts)
            p.fillPath(path, color);
        for (const auto& [path, color] : TextEngine::letterPaths(d, 72))
            q.fillPath(path.toPainterPath(), color);
    }
    shot("outline-text", raster);
    shot("outline-shape", shape);
    CHECK(difference(raster, drawn) < 0.25);
    CHECK(difference(drawn, shape) < 0.06);
}

void replacing()
{
    using O = TextSearch::Options;
    CHECK(TextSearch::find("One two one", "one", 0, true, O{}) == 0);
    CHECK(TextSearch::find("One two one", "one", 0, true, O{true, false, false}) == 8);
    CHECK(TextSearch::find("One two one", "one", 8, false, O{}) == 0);
    CHECK(TextSearch::find("cone one", "one", 0, true, O{false, true, false}) == 5);
    CHECK(TextSearch::find(QString::fromUtf8("un café"), "cafe", 0, true, O{false, false, true}) == 3);
    CHECK(TextSearch::find(QString::fromUtf8("un café"), "cafe", 0, true, O{}) == -1);
    CHECK(TextSearch::find("abc", "abcd", 0, true, O{}) == -1);

    std::unique_ptr<Document> doc(Document::createBlank(300, 200, Qt::white, 72, "t"));
    TextData d = makeText("red fish, Red car", 20);
    d.applyChar(10, 13, [](CharStyle& c) { c.color = Qt::red; });
    d.transform = QTransform::fromTranslate(10, 50);
    LayerPtr l = Layer::createPixelLayer("red fish, Red car", QImage());
    TextTool::renderInto(doc.get(), l.get(), d);
    l->text = std::make_shared<TextData>(d);
    Layer* in = doc->insertLayer(l);
    doc->commit("add");
    const quint64 id = in->id();
    CHECK(FindReplaceDialog::changeAll(doc.get(), {id}, "red", "green", {}) == 2);
    CHECK(doc->findLayer(id)->text->text == "green fish, green car");
    CHECK(doc->findLayer(id)->text->styleAt(14).color == QColor(Qt::red));
    doc->undo();
    CHECK(doc->findLayer(id)->text->text == "red fish, Red car");
}

void asian()
{
    const QStringList cjk = QFontDatabase::families(QFontDatabase::Japanese);
    if (cjk.isEmpty()) {
        QTextStream(stdout) << "TypeChecks: no Japanese font here, vertical type not checked\n";
        return;
    }
    TextData d = makeText(QString::fromUtf8("「吾輩は猫である。」名前はまだ無い。\n平成12年3月、ABCデー（笑）っ"), 28, cjk.first());
    d.vertical = true;
    d.boxText = true;
    d.box = QSizeF(200, 340);
    d.transform = QTransform::fromTranslate(20, 20);
    const int y = int(d.text.indexOf("12"));
    d.applyChar(y, y + 2, [](CharStyle& c) { c.tcy = true; });
    shot("vertical", onWhite(d, QSize(240, 380)));
    d.applyChar(0, int(d.text.size()), [](CharStyle& c) { c.rotateRoman = true; });
    d.applyPara(0, int(d.text.size()), [](ParaStyle& p) { p.mojikumi = 1; });
    shot("vertical-rotated", onWhite(d, QSize(240, 380)));
    const TextData back = TextData::fromJson(d.toJson());
    CHECK(back.styleAt(y + 1).tcy && back.styleAt(1).rotateRoman && back.para(0).mojikumi == 1);
    // Japanese lines never start with closing punctuation.
    TextData h = makeText(QString::fromUtf8("あいうえおかきくけ。さしすせそたちつて、なにぬねの"), 20, cjk.first());
    h.boxText = true;
    h.box = QSizeF(182, 200);
    const TextData plain = h;
    TextLayout lay(plain, 72);
    for (int i = 1; i < h.text.size(); ++i)
        CHECK(!(AsianType::cannotStartLine(h.text[i], 2) && lay.lineStart(i) == i));
    shot("kinsoku", onWhite(h, QSize(200, 120)));
    h.applyChar(0, int(h.text.size()), [](CharStyle& c) { c.tsume = 50; });
    CHECK(TextLayout(h, 72).caret(6).x1() < lay.caret(6).x1() - 3);
    shot("tsume", onWhite(h, QSize(200, 120)));
}

void fonts()
{
    // The font a word was set in comes out on top.
    for (const char* fam : {"DejaVu Serif", "Liberation Mono"}) {
        if (!QFontDatabase::families().contains(fam))
            continue;
        TextData d = makeText("Handgloves", 40, fam);
        d.transform = QTransform::fromTranslate(20, 60);
        const auto m = MatchFont::find(MatchFont::ink(onWhite(d, QSize(360, 90))), "Handgloves", 5);
        // (another font may have the very same letters)
        bool near = false;
        for (int i = 0; i < std::min(3, int(m.size())); ++i)
            near |= m[i].family == fam && m[i].score > 80 && m[i].score > m[0].score - 1;
        CHECK(near);
    }
    QImage blank(50, 50, QImage::Format_RGB32);
    blank.fill(Qt::gray);
    CHECK(MatchFont::ink(blank).isNull());
}

void shapes()
{
    const int before = int(Shapes::customNames().size());
    QPainterPath ring;
    ring.addEllipse(QRectF(0, 0, 100, 50));
    ring.addEllipse(QRectF(25, 12, 50, 25));
    const int i = Shapes::addCustom("My ring", VectorPath::fromGlyphs(ring));
    CHECK(i == before && Shapes::isUserCustom(i) && Shapes::customNames().value(i) == "My ring");
    CHECK(std::abs(Shapes::customAspect(i) - 2) < 0.02);
    const QPainterPath p = Shapes::custom(i, QRectF(10, 10, 200, 100)).toPainterPath();
    CHECK((p.boundingRect().toRect() == QRect(10, 10, 200, 100)));
    CHECK(!p.contains(QPointF(110, 60)) && p.contains(QPointF(25, 60)));
    Shapes::renameCustom(i, "Ring 2");
    CHECK(Shapes::customNames().value(i) == "Ring 2");
    Shapes::removeCustom(i);
    CHECK(Shapes::customNames().size() == before);
    CHECK(!Shapes::isUserCustom(0));

    // Text as a frame: a picture placed in it only shows inside the letters.
    std::unique_ptr<Document> doc(Document::createBlank(200, 100, Qt::white, 72, "t"));
    LayerPtr l = Layer::createPixelLayer("frame", QImage());
    FrameTool::makeFrame(l.get(), VectorPath::fromGlyphs(ring));
    Layer* in = doc->insertLayer(l);
    QImage red(300, 300, QImage::Format_ARGB32_Premultiplied);
    red.fill(Qt::red);
    FrameTool::fillFrame(in, red);
    doc->commit("frame");
    CHECK(doc->image().pixelColor(10, 25) == QColor(Qt::red));
    CHECK(doc->image().pixelColor(50, 25) == QColor(Qt::white));
    CHECK(doc->image().pixelColor(150, 25) == QColor(Qt::white));

    // Curvature: a square of smooth points becomes round.
    SubPath sq;
    sq.closed = true;
    for (const QPointF& q : {QPointF(50, 0), QPointF(100, 50), QPointF(50, 100), QPointF(0, 50)})
        sq.pts.push_back({q, q, q, true});
    PathEdit::autoCurve(sq);
    VectorPath vp;
    vp.subs.push_back(sq);
    const QPainterPath round = vp.toPainterPath();
    CHECK(round.contains(QPointF(83, 17)) && !round.contains(QPointF(92, 8)));
}

QColor colorAt(const QGradientStops& s, double t)
{
    for (int i = 0; i + 1 < s.size(); ++i)
        if (t <= s[i + 1].first) {
            const double f = std::clamp((t - s[i].first) / std::max(1e-9, s[i + 1].first - s[i].first), 0.0, 1.0);
            const QColor a = s[i].second, b = s[i + 1].second;
            return QColor(qRound(a.red() + (b.red() - a.red()) * f), qRound(a.green() + (b.green() - a.green()) * f),
                          qRound(a.blue() + (b.blue() - a.blue()) * f), qRound(a.alpha() + (b.alpha() - a.alpha()) * f));
        }
    return s.last().second;
}

void gradients()
{
    // A plain gradient is just its two colours; the midpoint moves the half-way colour.
    GradientDef d;
    CHECK(std::abs(colorAt(d.stops(), 0.5).red() - 128) <= 2);
    CHECK(d.stops(Qt::red, Qt::blue).first().second == QColor(Qt::red) && d.stops(Qt::red, Qt::blue).last().second == QColor(Qt::blue));
    d.colors[0].mid = 0.25;
    CHECK(std::abs(colorAt(d.stops(), 0.25).red() - 128) <= 2);
    // Smoothness: passes through every stop, never overshoots, and differs from straight blends.
    GradientDef m = GradientDef::fromStops({{0, Qt::black}, {0.3, QColor(200, 200, 200)}, {1, Qt::white}});
    const QGradientStops straight = m.stops();
    CHECK(straight.size() <= 7);
    m.smoothness = 1;
    int far = 0, last = -1;
    for (int i = 0; i <= 100; ++i) {
        const int v = colorAt(m.stops(), i / 100.0).red();
        CHECK(v >= last);
        last = v;
        far = std::max(far, std::abs(v - colorAt(straight, i / 100.0).red()));
    }
    CHECK(far > 5 && std::abs(colorAt(m.stops(), 0.3).red() - 200) <= 2);
    // Opacity stops are separate from the colours, and two stops in one place are a hard edge.
    d.alphas = {{0, 1, 0.5}, {0.5, 0, 0.5}, {0.5, 1, 0.5}, {1, 1, 0.5}};
    CHECK(colorAt(d.stops(), 0.49).alpha() < 30 && colorAt(d.stops(), 0.51).alpha() > 225);
    // Noise: the same seed gives the same colours, inside the limits.
    GradientDef n;
    n.noise = true;
    n.restrictColors = false;
    n.low[0] = 0.5;
    n.high[1] = 0.25;
    CHECK(n.stops() == n.stops());
    for (const auto& s : n.stops())
        CHECK(s.second.red() >= 127 && s.second.green() <= 64);
    GradientDef other = n;
    other.seed = 2;
    CHECK(other.stops() != n.stops());
    CHECK(GradientDef::fromJson(n.toJson()).stops() == n.stops());
    CHECK(GradientDef::fromJson(m.toJson()).stops() == m.stops());

    // Through a PSD file: ours, and what other programs would read.
    for (bool own : {true, false}) {
        std::unique_ptr<Document> doc(Document::createBlank(100, 20, Qt::white, 72, "t"));
        auto l = std::make_shared<Layer>();
        l->name = "Gradient";
        FillData f;
        f.type = FillData::Gradient;
        f.angle = 0;
        GradientDef g = GradientDef::fromStops({{0, Qt::red}, {0.4, Qt::green}, {1, Qt::blue}});
        g.smoothness = 0.5;
        g.colors[0].mid = 0.3;
        f.setGradient(g);
        l->fill = std::make_shared<FillData>(f);
        doc->insertLayer(l);
        doc->commit("fill");
        QTemporaryDir tmp;
        QString why;
        CHECK(Psd::write(*doc, tmp.filePath("g.psd"), &why));
        Psd::setIgnoreOwnData(!own);
        std::unique_ptr<Document> back(Psd::read(tmp.filePath("g.psd"), &why));
        Psd::setIgnoreOwnData(false);
        CHECK(back != nullptr);
        if (!back)
            continue;
        Layer* b = back->root()->children.back().get();
        CHECK(b->fill && b->fill->gradient);
        if (!b->fill || !b->fill->gradient)
            continue;
        CHECK(std::abs(b->fill->gradient->colors[0].mid - 0.3) < 0.01 && std::abs(b->fill->gradient->smoothness - 0.5) < 0.01);
        for (int x = 0; x < 100; x += 7)
            CHECK(std::abs(qRed(back->image().pixel(x, 10)) - qRed(doc->image().pixel(x, 10))) <= 3);
    }
}
} // namespace

// Type and warps next to Photoshop's own (the numbers were read off its pictures of the same files).
void likePhotoshop()
{
    auto near = [](const QPointF& p, double x, double y) { return std::hypot(p.x() - x * 400, p.y() - y * 240) < 1.0; };
    auto grid = [](WarpStyle style, int bend, int h = 0, int v = 0, bool vertical = false) {
        TextWarp w;
        w.style = style;
        w.bend = bend;
        w.hDistort = h;
        w.vDistort = v;
        w.vertical = vertical;
        return TextEngine::warpGrid(w, 400, 240);
    };
    auto g = grid(WarpStyle::Arc, 50);
    CHECK(near(g[0], -0.424, 0.294) && near(g[1], 0.086, -0.556) && near(g[13], 0.276, 0.541) && near(g[15], 1, 1));
    g = grid(WarpStyle::Arc, -30);
    CHECK(near(g[0], 0, 0) && near(g[1], 0.314, 0.266) && near(g[4], -0.09, 0.296) && near(g[12], -0.272, 0.89));
    g = grid(WarpStyle::Arc, 100);
    CHECK(near(g[0], -0.6, 1) && near(g[1], -0.6, -1.444) && near(g[13], 0, -0.111));
    g = grid(WarpStyle::Bulge, 50);
    CHECK(near(g[1], 0.276, -0.46) && near(g[13], 0.276, 1.46));
    g = grid(WarpStyle::ShellLower, 50);
    CHECK(near(g[4], 0, 0.333) && near(g[8], -0.283, 0.471) && near(g[12], -0.424, 0.707) && near(g[13], 0.086, 1.556));
    g = grid(WarpStyle::ShellLower, -30);
    CHECK(near(g[8], -0.09, 0.704) && near(g[12], 0, 1) && near(g[13], 0.314, 0.734));
    g = grid(WarpStyle::Flag, 50);
    CHECK(near(g[1], 0.333, -1) && near(g[2], 0.667, 1));
    g = grid(WarpStyle::Rise, -30);
    CHECK(near(g[0], 0, -0.6) && near(g[1], 0.333, -0.6) && near(g[2], 0.667, 0));
    g = grid(WarpStyle::Fisheye, 50);
    CHECK(near(g[5], 0, 0) && near(g[10], 1, 1));
    g = grid(WarpStyle::Squeeze, 50);
    CHECK(near(g[4], 0.167, 0.333) && near(g[5], 0.389, 0.278));
    g = grid(WarpStyle::Twist, 50);
    CHECK(near(g[5], 0.833, 0.333) && near(g[6], 0.667, 0.833));
    g = grid(WarpStyle::Arc, 50, 50);
    CHECK(near(g[0], -0.318, 0.471) && near(g[3], 1.529, 0.118));
    g = grid(WarpStyle::Flag, 50, 30, -40);
    CHECK(near(g[0], -0.14, 0.15) && near(g[1], 0.273, -1.31));
    g = grid(WarpStyle::Arc, 50, 0, 0, true);
    CHECK(near(g[0], 0.293, -1.178) && near(g[15], 1, 1));
    CHECK(std::hypot(TextEngine::warpPoint(g, 1, 1).x() - 400, TextEngine::warpPoint(g, 1, 1).y() - 240) < 0.01);

    // First and last dark column of the lines between two heights.
    auto ink = [](const QImage& img, int y0, int y1) {
        int a = img.width(), b = -1;
        for (int y = y0; y < y1; ++y)
            for (int x = 0; x < img.width(); ++x)
                if (qGray(img.pixel(x, y)) < 140) {
                    a = std::min(a, x);
                    b = std::max(b, x);
                }
        return QPoint(a, b);
    };
    // Justified lines fill the box; the last line goes where its button says.
    TextData d = makeText("The quick brown fox jumps over the lazy dog and keeps running through the forest until night.", 24);
    d.boxText = true;
    d.box = QSizeF(300, 200);
    for (int align : {3, 4, 5, 6}) {
        d.para(0).align = align;
        const QImage img = onWhite(d, QSize(320, 220));
        for (int line = 0; line < 3; ++line) {
            const QPoint x = ink(img, int(line * 28.8) + 4, int(line * 28.8) + 16);
            CHECK(x.x() <= 6 && std::abs(x.y() - 299) <= 5);
        }
        const QPoint last = ink(img, 90, 104);
        CHECK(align == 3 ? last.x() <= 4 && last.y() < 150 : align == 4 ? std::abs(last.x() + last.y() - 300) <= 6 : last.y() >= 285);
        CHECK(align != 6 || last.x() <= 4);
        // One more word fits into the second line when the spaces shrink a little.
        CHECK(TextLayout(d, 72).lineEnd(30) >= 53);
    }
    // Lines are as far apart as their own largest letters ask for.
    auto base = [](const TextData& t, int pos) { return TextLayout(t, 72).caret(pos).y2(); };
    d = makeText("Big one and then more small words that wrap to other lines", 20);
    d.applyChar(0, 3, [](CharStyle& c) { c.size = 40; });
    d.boxText = true;
    d.box = QSizeF(200, 200);
    const int second = TextLayout(d, 72).lineEnd(1) + 2, third = TextLayout(d, 72).lineEnd(second) + 2;
    CHECK(std::abs(base(d, third) - base(d, second) - 24) < 1);
    // Space after one paragraph and before the next add up.
    d = makeText("One\nTwo", 20);
    const double plain = base(d, 5) - base(d, 1);
    d.para(0).spaceAfter = 6;
    d.para(1).spaceBefore = 5;
    CHECK(std::abs(base(d, 5) - base(d, 1) - plain - 11) < 0.6);
    // Upright letters in a column are one em apart, and words stay whole.
    d = makeText("Vertical box", 20);
    d.vertical = true;
    CHECK(std::abs(base(d, 3) - base(d, 2) - 20) < 0.1);
    d.boxText = true;
    d.box = QSizeF(100, 190);
    const TextLayout col(d, 72);
    CHECK(col.caret(9).x1() < col.caret(8).x1() - 10 && std::abs(col.caret(9).x1() - col.caret(11).x1()) < 14);
    // Tracking grows with the horizontal scale.
    d = makeText("HHHHHHHHHHH", 20);
    auto width = [&] { return TextLayout(d, 72).caret(10).x1() - TextLayout(d, 72).caret(0).x1(); };
    d.applyChar(0, 11, [](CharStyle& c) { c.hScale = 200; });
    const double before = width();
    d.applyChar(0, 11, [](CharStyle& c) { c.tracking = 100; });
    CHECK(std::abs(width() - before - 40) < 1.5);
}

int runTypeChecks()
{
    failures = 0;
    shapeText();
    hyphens();
    tracking();
    spelling();
    outlines();
    replacing();
    asian();
    fonts();
    shapes();
    gradients();
    likePhotoshop();
    QTextStream(stdout) << "TypeChecks: " << (failures ? "FAILED" : "passed") << "\n";
    return failures;
}
