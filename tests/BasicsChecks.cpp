// Self-checks for the everyday basics: several layers at once, transforms of groups, locks, soft masks,
// Hue/Saturation ranges, Image Size and the small commands around them.
#include "Adjustments.h"
#include "CanvasView.h"
#include "Clones.h"
#include "Document.h"
#include "Fade.h"
#include "HighBit.h"
#include "ImageOps.h"
#include "Layer.h"
#include "LayerStyle.h"
#include "LayerTransform.h"
#include "Resample.h"
#include "SmartObject.h"
#include "TextEngine.h"
#include "ToolSettings.h"
#include "VectorPath.h"
#include "panels/AdjustmentEditor.h"
#include "panels/LayersPanel.h"
#include "tools/PaintTool.h"
#include "tools/TextTool.h"
#include "tools/TransformTool.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QImage>
#include <QMouseEvent>
#include <QPainter>
#include <QTest>
#include <QTextStream>
#include <QTreeWidget>

#include <cmath>
#include <memory>

namespace {

int failures = 0;
#define CHECK(cond) do { if (!(cond)) { QTextStream(stdout) << "FAIL BasicsChecks line " << __LINE__ << ": " #cond "\n"; ++failures; } } while (0)

QImage box(const QSize& size, const QRect& r, const QColor& c)
{
    QImage img(size, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    QPainter p(&img);
    p.fillRect(r, c);
    return img;
}

// Background + three named layers.
std::unique_ptr<Document> sample()
{
    std::unique_ptr<Document> d(Document::createBlank(200, 160, Qt::white, 72, "t"));
    d->insertLayer(Layer::createPixelLayer("A", box({40, 30}, {0, 0, 40, 30}, Qt::red), {20, 20}));
    d->insertLayer(Layer::createPixelLayer("B", box({20, 20}, {0, 0, 20, 20}, Qt::green), {80, 40}));
    d->insertLayer(Layer::createPixelLayer("C", box({30, 10}, {0, 0, 30, 10}, Qt::blue), {60, 100}));
    d->resetHistory("New");
    return d;
}

Layer* named(Layer* g, const QString& name)
{
    for (const auto& c : g->children) {
        if (c->name == name)
            return c.get();
        if (Layer* l = named(c.get(), name))
            return l;
    }
    return nullptr;
}

QStringList order(Layer* g)
{
    QStringList out;
    for (const auto& c : g->children)
        out << c->name;
    return out;
}

void select(Document* d, const QStringList& names)
{
    std::vector<Layer*> l;
    for (const QString& n : names)
        l.push_back(named(d->root(), n));
    d->setActiveLayer(l.back());
    d->setSelectedLayers(l);
}

void severalLayers()
{
    auto d = sample();
    Layer* bg = d->root()->children.front().get();
    const QString back = bg->name;
    select(d.get(), {"A", "C"});
    const int before = d->historyIndex();
    d->previewSelectedOpacity(128, false);
    d->commit("Layer Opacity");
    CHECK(named(d->root(), "A")->opacity == 128 && named(d->root(), "C")->opacity == 128 && named(d->root(), "B")->opacity == 255);
    CHECK(d->historyIndex() == before + 1);
    d->setSelectedBlendMode(BlendMode::Multiply);
    CHECK(named(d->root(), "A")->blend == BlendMode::Multiply && named(d->root(), "C")->blend == BlendMode::Multiply);
    CHECK(named(d->root(), "B")->blend == BlendMode::Normal);
    d->undo();
    CHECK(named(d->root(), "A")->blend == BlendMode::Normal);

    select(d.get(), {"A", "B"});
    d->duplicateSelectedLayers();
    CHECK(order(d->root()) == QStringList({back, "A", "B", "A copy", "B copy", "C"}));
    CHECK(d->selectedLayers().size() == 2 && d->activeLayer()->name == "B copy");
    d->deleteSelectedLayers();
    CHECK(order(d->root()) == QStringList({back, "A", "B", "C"}));

    // Order: forward, backward, front, back; the Background stays put.
    select(d.get(), {"A", "B"});
    d->arrangeSelected(Document::Arrange::Forward);
    CHECK(order(d->root()) == QStringList({back, "C", "A", "B"}));
    d->arrangeSelected(Document::Arrange::Forward);
    CHECK(order(d->root()) == QStringList({back, "C", "A", "B"}));
    d->arrangeSelected(Document::Arrange::Backward);
    CHECK(order(d->root()) == QStringList({back, "A", "B", "C"}));
    d->arrangeSelected(Document::Arrange::Backward);
    CHECK(order(d->root()) == QStringList({back, "A", "B", "C"}));
    d->arrangeSelected(Document::Arrange::Front);
    CHECK(order(d->root()) == QStringList({back, "C", "A", "B"}));
    d->arrangeSelected(Document::Arrange::Back);
    CHECK(order(d->root()) == QStringList({back, "A", "B", "C"}));

    // Group, move several into the group, ungroup.
    select(d.get(), {"A", "B"});
    Layer* g = d->groupSelectedLayers();
    CHECK(g && order(g) == QStringList({"A", "B"}));
    select(d.get(), {"C"});
    d->moveLayers({named(d->root(), "A"), named(d->root(), "C")}, g, 2);
    CHECK(order(g) == QStringList({"B", "A", "C"}));
    d->setActiveLayer(g);
    d->ungroupSelected();
    CHECK(order(d->root()) == QStringList({back, "B", "A", "C"}));
    CHECK(d->selectedLayers().size() == 3);
    d->setSelectedVisible(false);
    CHECK(!named(d->root(), "A")->visible && !named(d->root(), "C")->visible);
    d->undo();
    CHECK(named(d->root(), "A")->visible);
}

void transforms()
{
    auto d = sample();
    ToolSettings settings;
    CanvasView view(d.get(), &settings);
    // Masks: a pixel mask on A, a vector mask on B, and the two in a group with an empty-looking adjustment.
    Layer* a = named(d->root(), "A");
    a->mask.image = QImage(40, 30, QImage::Format_Grayscale8);
    a->mask.image.fill(255);
    for (int y = 0; y < 30; ++y)
        for (int x = 0; x < 20; ++x)
            a->mask.image.scanLine(y)[x] = 0;
    a->mask.offset = {20, 20};
    Layer* b = named(d->root(), "B");
    b->vmask = VectorMask::make(Shapes::rectangle(QRectF(80, 40, 10, 20), 0), false);
    d->commit("Masks");
    const QImage start = d->image().copy();
    select(d.get(), {"A", "B"});
    TransformTool* t = view.transformTool();
    CHECK(t->begin(TransformTool::Mode::Free, false));
    // The box is A and B together: x 20..100, y 20..60. Twice the size around its middle.
    auto v = t->values();
    CHECK(std::abs(v.x - 60) < 0.01 && std::abs(v.y - 40) < 0.01);
    t->setValues({60, 40, 200, 200, 0});
    t->commit();
    a = named(d->root(), "A");
    b = named(d->root(), "B");
    CHECK(d->image().pixelColor(5, 30) == QColor(Qt::white));   // still masked away
    CHECK(d->image().pixelColor(40, 30) == QColor(Qt::red));
    CHECK(d->image().pixelColor(105, 60) == QColor(Qt::green));
    CHECK(d->image().pixelColor(130, 60) == QColor(Qt::white)); // cut by the vector mask
    CHECK(LayerTransform::contentRect(a) == QRect(-20, 0, 80, 60));
    d->undo();
    CHECK(d->image() == start);

    // Cancel puts everything back.
    select(d.get(), {"A", "B"});
    CHECK(t->begin(TransformTool::Mode::Free, false));
    t->rotateBy(30);
    CHECK(d->image() != start);
    t->cancel();
    CHECK(d->image() == start);

    // A group: type, a shape and a smart object inside stay editable.
    TextData td;
    td.text = "Hi";
    CharStyle cs;
    cs.size = 24;
    td.runs = {StyleRun{2, cs}};
    td.paras = {ParaStyle()};
    td.transform = QTransform::fromTranslate(100, 80);
    auto type = Layer::createPixelLayer("Type", QImage(1, 1, QImage::Format_ARGB32_Premultiplied));
    d->insertLayer(type);
    TextTool::renderInto(d.get(), type.get(), td);
    type->text = std::make_shared<TextData>(td);
    auto shape = Layer::createPixelLayer("Shape", QImage(1, 1, QImage::Format_ARGB32_Premultiplied));
    ShapeData sd;
    sd.path = Shapes::rectangle(QRectF(10, 100, 20, 20), 0);
    sd.fill.color = Qt::magenta;
    d->insertLayer(shape);
    Shapes::render(shape.get(), sd, d->size());
    auto smart = Layer::createPixelLayer("Smart", box({20, 20}, {0, 0, 20, 20}, Qt::cyan), {150, 100});
    d->insertLayer(smart);
    d->commit("Add");
    QString why;
    CHECK(SmartObjects::convert(d.get(), named(d->root(), "Smart"), &why));
    select(d.get(), {"Type", "Shape", "Smart"});
    Layer* g = d->groupSelectedLayers();
    CHECK(g && g->children.size() == 3);
    const QRect was = LayerTransform::contentRect(g);
    CHECK(t->begin(TransformTool::Mode::Free, false));
    const auto gv = t->values();
    t->setValues({gv.x, gv.y, 50, 50, 0});
    t->commit();
    g = named(d->root(), g->name);
    g = d->activeLayer();
    CHECK(g->isGroup);
    const QRect now = LayerTransform::contentRect(g);
    CHECK(std::abs(now.width() - was.width() / 2.0) <= 3 && std::abs(now.height() - was.height() / 2.0) <= 3);
    CHECK(named(g, "Type")->text && std::abs(named(g, "Type")->text->transform.m11() - 0.5) < 1e-6);
    CHECK(named(g, "Shape")->shape && std::abs(named(g, "Shape")->shape->path.bounds().width() - 10) < 0.01);
    CHECK(named(g, "Smart")->smart && named(g, "Smart")->smart->source.width() == 20);

    // One layer with a mask: the mask follows.
    d->setActiveLayer(named(d->root(), "A"));
    CHECK(t->begin(TransformTool::Mode::Free, false));
    auto one = t->values();
    t->setValues({one.x + 50, one.y, one.w, one.h, 0});
    t->commit();
    CHECK(named(d->root(), "A")->mask.offset == QPoint(70, 20));

    // Clones keep their place next to the source.
    auto c = sample();
    CanvasView cv(c.get(), &settings);
    Layer* clone = Clones::create(c.get(), named(c->root(), "A"));
    clone->offset = {120, 20};
    c->commit("Move");
    select(c.get(), {"A", clone->name});
    CHECK(cv.transformTool()->begin(TransformTool::Mode::Free, false));
    auto two = cv.transformTool()->values();
    cv.transformTool()->setValues({two.x, two.y, 50, 50, 0});
    cv.transformTool()->commit();
    const QRect ra = LayerTransform::contentRect(named(c->root(), "A")), rc = LayerTransform::contentRect(named(c->root(), "A clone"));
    CHECK(rc.x() - ra.x() == 50 && ra.width() == 20);
}

void locks()
{
    auto d = sample();
    ToolSettings settings;
    settings.foreground = Qt::black;
    settings.background = Qt::yellow;
    CanvasView view(d.get(), &settings);
    Layer* a = named(d->root(), "A");
    a->image = box({40, 30}, {10, 0, 20, 30}, QColor(255, 0, 0, 128));
    d->commit("Soft");
    d->setActiveLayer(a);
    d->setSelectedLocks(Layer::LockTransparency, true);
    CHECK(a->isLocked(Layer::LockTransparency) && !a->isLocked(Layer::LockPixels));
    CHECK(ImageOps::fillSelection(d.get(), Qt::blue, 1.0, "Fill"));
    a = named(d->root(), "A");
    auto at = [&](int x, int y) { return a->image.pixelColor(QPoint(x, y) - a->offset); };
    CHECK(at(40, 30) == QColor(0, 0, 255, 128));
    CHECK(at(22, 30).alpha() == 0);

    // Brush and eraser: only colours change; the eraser leaves the background colour.
    auto stroke = [&](ToolId id) {
        view.setTool(id);
        PaintTool::paramsFor(&settings, id).size = 12;
        PaintTool::paramsFor(&settings, id).hardness = 100;
        PaintTool::paramsFor(&settings, id).opacity = 100;
        PaintTool::paramsFor(&settings, id).flow = 100;
        Tool* tool = view.currentTool();
        ToolEvent e;
        e.button = Qt::LeftButton;
        e.buttons = Qt::LeftButton;
        e.pos = {22, 34};
        tool->press(e);
        e.pos = {58, 34};
        tool->move(e);
        tool->release(e);
        a = named(d->root(), "A");
    };
    stroke(ToolId::Brush);
    CHECK(at(40, 34).alpha() == 128 && at(40, 34).blue() < 10);
    CHECK(at(22, 34).alpha() == 0);
    CHECK(at(40, 22) == QColor(0, 0, 255, 128));
    stroke(ToolId::Eraser);
    CHECK(at(40, 34).alpha() == 128 && at(40, 34).red() > 245 && at(40, 34).green() > 245);
    stroke(ToolId::Smudge);
    CHECK(at(22, 34).alpha() == 0 && at(40, 34).alpha() == 128);

    // Pixels locked: nothing paints. Position locked: nothing moves.
    d->setSelectedLocks(Layer::LockTransparency, false);
    d->setSelectedLocks(Layer::LockPixels, true);
    a = named(d->root(), "A");
    const QImage before = a->image.copy();
    stroke(ToolId::Brush);
    CHECK(a->image == before);
    CHECK(!ImageOps::fillSelection(d.get(), Qt::blue, 1.0, "Fill"));
    d->setSelectedLocks(Layer::LockPixels, false);
    d->setSelectedLocks(Layer::LockPosition, true);
    a = named(d->root(), "A");
    const QPoint where = a->offset;
    stroke(ToolId::Move);
    CHECK(a->offset == where);
    CHECK(!view.transformTool()->begin(TransformTool::Mode::Free, false));
    // All: can't be deleted, even through a locked group.
    d->setSelectedLocks(Layer::LockAll, true);
    const int n = d->layerCount();
    d->deleteSelectedLayers();
    CHECK(d->layerCount() == n);
    d->setSelectedLocks(0xff, false);
    CHECK(named(d->root(), "A")->locks == 0);
}

// "Lock all" means nothing can change the layer, the Background included.
void lockedCompletely()
{
    auto d = sample();
    ToolSettings settings;
    settings.foreground = Qt::black;
    CanvasView view(d.get(), &settings);
    QString said;
    QObject::connect(d.get(), &Document::notice, [&](const QString& m) { said = m; });
    auto stroke = [&](ToolId id) {
        view.setTool(id);
        ToolEvent e;
        e.button = Qt::LeftButton;
        e.buttons = Qt::LeftButton;
        e.pos = {25, 25};
        view.currentTool()->press(e);
        e.pos = {90, 60};
        view.currentTool()->move(e);
        view.currentTool()->release(e);
    };
    for (const QString& name : {QString("Background"), QString("A")}) {
        Layer* l = named(d->root(), name);
        d->setActiveLayer(l);
        // Unlocked, the brush paints (also on the Background).
        const QImage clean = l->image.copy();
        const QPoint at = l->offset;
        stroke(ToolId::Brush);
        CHECK(l->image != clean);
        d->undo();
        l = named(d->root(), name);
        d->setActiveLayer(l);
        d->setSelectedLocks(Layer::LockAll, true);
        CHECK(l->isLocked(Layer::LockAll));
        const int steps = d->historyIndex();
        for (ToolId id : {ToolId::Brush, ToolId::Pencil, ToolId::Eraser, ToolId::Smudge, ToolId::PaintBucket, ToolId::Gradient, ToolId::Move,
                          ToolId::MagicEraser}) {
            said.clear();
            stroke(id);
            CHECK(l->image == clean && l->offset == at && !said.isEmpty());
        }
        CHECK(d->historyIndex() == steps);
        CHECK(!ImageOps::fillSelection(d.get(), Qt::blue, 1.0, "Fill"));
        CHECK(!view.transformTool()->begin(TransformTool::Mode::Free, false));
        // Whatever slips past the tools is put back when it is recorded.
        said.clear();
        l->image.fill(Qt::green);
        l->opacity = 100;
        l->offset += QPoint(5, 5);
        l->style = std::make_shared<LayerStyle>();
        d->commit("Some command");
        CHECK(l->image == clean && l->opacity == 255 && l->offset == at && !l->style && !said.isEmpty());
        // Other layers can still be changed, and hiding a locked layer is fine.
        Layer* b = named(d->root(), "B");
        b->opacity = 90;
        l->visible = false;
        said.clear();
        d->commit("Other layer");
        CHECK(b->opacity == 90 && !l->visible && said.isEmpty());
        l->visible = true;
        d->commit("Show");
        d->undo();
        d->undo();
        d->redo();
        d->redo();
        l = named(d->root(), name);
        CHECK(l->isLocked(Layer::LockAll) && l->image == clean);
        // Unlocking brings the brush back.
        d->setActiveLayer(l);
        d->setSelectedLocks(Layer::LockAll, false);
        stroke(ToolId::Brush);
        CHECK(l->image != clean);
    }
    // Merging onto a locked layer is refused; a mask on it can't be painted.
    Layer* a = named(d->root(), "A");
    a->mask.image = QImage(d->size(), QImage::Format_Grayscale8);
    a->mask.image.fill(255);
    d->commit("Mask");
    d->setActiveLayer(a);
    d->setSelectedLocks(Layer::LockAll, true);
    d->setMaskEditing(true);
    const QImage mask = a->mask.image.copy();
    stroke(ToolId::Brush);
    CHECK(a->mask.image == mask);
    d->setMaskEditing(false);
    CHECK(!d->mergeDown(named(d->root(), "B")) && !d->mergeDown(a));
    // Turning the whole picture also turns locked layers.
    const QImage before = a->image.copy();
    ImageOps::flipCanvas(d.get(), true);
    a = named(d->root(), "A");
    CHECK(a->image == before.mirrored(true, false) && a->isLocked(Layer::LockAll));
    ImageOps::rotateCanvas(d.get(), 180);
    CHECK(named(d->root(), "A")->image == before.mirrored(false, true));
    // A locked group protects what is inside it.
    Layer* c = named(d->root(), "C");
    d->setActiveLayer(c);
    Layer* g = d->groupLayers(c);
    d->setSelectedLocks(Layer::LockAll, true);
    d->setActiveLayer(c);
    const QImage was = c->image.copy();
    stroke(ToolId::Brush);
    CHECK(c->image == was && said.contains(g->name));
    c->image.fill(Qt::red);
    d->commit("Some command");
    CHECK(c->image == was);
}

void imageSize()
{
    // A flat colour stays exact with every method, up and down, at every depth.
    for (int m = 0; m < Resample::MethodCount; ++m)
        for (QImage::Format f : {QImage::Format_ARGB32_Premultiplied, QImage::Format_Grayscale8, QImage::Format_RGBA64_Premultiplied,
                                 QImage::Format_RGBA32FPx4_Premultiplied}) {
            QImage img(37, 23, f);
            img.fill(QColor(90, 90, 90));
            for (const QSize& s : {QSize(80, 90), QSize(11, 9), QSize(37, 60)}) {
                const QImage r = Resample::scale(img, s, Resample::Method(m), 30);
                CHECK(r.size() == s && r.format() == f);
                CHECK(std::abs(r.pixelColor(s.width() / 2, s.height() / 2).red() - 90) <= 1 && std::abs(r.pixelColor(0, 0).red() - 90) <= 1);
            }
        }
    // Preserve Details keeps an edge crisper than the smooth method, without halos.
    QImage edge(64, 64, QImage::Format_ARGB32_Premultiplied);
    edge.fill(QColor(60, 60, 60));
    {
        QPainter p(&edge);
        p.fillRect(32, 0, 32, 64, QColor(200, 200, 200));
    }
    auto steep = [](const QImage& i) {
        int best = 0;
        for (int x = 1; x < i.width(); ++x)
            best = std::max(best, std::abs(qRed(i.pixel(x, 20)) - qRed(i.pixel(x - 1, 20))));
        return best;
    };
    const QImage crisp = Resample::scale(edge, {256, 256}, Resample::PreserveDetails), soft = Resample::scale(edge, {256, 256}, Resample::BicubicSmoother);
    CHECK(steep(crisp) > steep(soft));
    int lo = 255, hi = 0;
    for (int x = 0; x < 256; ++x) {
        lo = std::min(lo, qRed(crisp.pixel(x, 20)));
        hi = std::max(hi, qRed(crisp.pixel(x, 20)));
    }
    CHECK(lo >= 40 && hi <= 220);
    // Fine stripes average out when reducing (no stray patterns).
    QImage stripes(400, 40, QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < 40; ++y)
        for (int x = 0; x < 400; ++x)
            stripes.setPixel(x, y, x % 2 ? qRgb(255, 255, 255) : qRgb(0, 0, 0));
    const QImage small = Resample::scale(stripes, {130, 13}, Resample::Automatic);
    CHECK(std::abs(qRed(small.pixel(60, 6)) - 128) < 12);

    auto d = sample();
    Layer* a = named(d->root(), "A");
    LayerStyle st;
    st.dropShadow.on = true;
    st.dropShadow.size = 10;
    st.dropShadow.distance = 4;
    a->style = std::make_shared<LayerStyle>(st);
    a->mask.image = QImage(40, 30, QImage::Format_Grayscale8);
    a->mask.image.fill(200);
    a->mask.offset = {20, 20};
    a->mask.feather = 3;
    TextData td;
    td.text = "Size";
    CharStyle cs;
    cs.size = 20;
    td.runs = {StyleRun{4, cs}};
    td.paras = {ParaStyle()};
    td.transform = QTransform::fromTranslate(100, 60);
    auto type = Layer::createPixelLayer("Type", QImage(1, 1, QImage::Format_ARGB32_Premultiplied));
    d->insertLayer(type);
    TextTool::renderInto(d.get(), type.get(), td);
    type->text = std::make_shared<TextData>(td);
    d->setGuides({{true, 50}});
    d->commit("Setup");
    const QRect textWas = LayerTransform::contentRect(named(d->root(), "Type"));
    // Only the print size: pixels and the look of the text stay.
    const QImage look = d->image().copy();
    ImageOps::changeResolution(d.get(), 144);
    CHECK(d->dpi() == 144 && std::abs(named(d->root(), "Type")->text->runs[0].style.size - 10) < 1e-9);
    {
        TextData again = *named(d->root(), "Type")->text;
        TextTool::renderInto(d.get(), named(d->root(), "Type"), again);
        const QRect r = LayerTransform::contentRect(named(d->root(), "Type"));
        CHECK(std::abs(r.width() - textWas.width()) <= 2 && std::abs(r.height() - textWas.height()) <= 2);
    }
    d->undo();
    CHECK(d->dpi() == 72 && d->image() == look);
    ImageOps::ResizeOptions o;
    o.method = Resample::PreserveDetails;
    o.dpi = 300;
    ImageOps::resizeImage(d.get(), {400, 320}, o);
    a = named(d->root(), "A");
    CHECK(d->size() == QSize(400, 320) && d->dpi() == 300);
    CHECK(a->bounds() == QRect(40, 40, 80, 60) && a->mask.bounds() == QRect(40, 40, 80, 60) && a->mask.feather == 6);
    CHECK(a->style->dropShadow.size == 20 && a->style->dropShadow.distance == 8);
    CHECK(d->guides().size() == 1 && d->guides()[0].pos == 100);
    const QRect textNow = LayerTransform::contentRect(named(d->root(), "Type"));
    CHECK(named(d->root(), "Type")->text && std::abs(textNow.width() - textWas.width() * 2) <= 4);
    // Turning the canvas keeps type editable and in place.
    ImageOps::rotateCanvas(d.get(), 90);
    const QRect turned = LayerTransform::contentRect(named(d->root(), "Type"));
    CHECK(named(d->root(), "Type")->text && std::abs(turned.height() - textNow.width()) <= 3);
    CHECK(std::abs(turned.x() - (320 - textNow.bottom() - 1)) <= 3 && std::abs(turned.y() - textNow.x()) <= 3);

    // 16-bit layers are scaled at 16 bits.
    QImage deep(20, 20, QImage::Format_RGBA64_Premultiplied);
    for (int y = 0; y < 20; ++y)
        for (int x = 0; x < 20; ++x)
            reinterpret_cast<QRgba64*>(deep.scanLine(y))[x] = qRgba64(20001, 30003, 40007, 65535);
    const QImage big = Resample::scale(deep, {60, 60}, Resample::Automatic);
    const QRgba64 q = reinterpret_cast<const QRgba64*>(big.constScanLine(30))[30];
    CHECK(std::abs(int(q.red()) - 20001) < 4 && std::abs(int(q.blue()) - 40007) < 4);

    QElapsedTimer timer;
    timer.start();
    QImage photo(3000, 2000, QImage::Format_ARGB32_Premultiplied);
    photo.fill(Qt::gray);
    Resample::scale(photo, {6000, 4000}, Resample::PreserveDetails);
    QTextStream(stdout) << "enlarge 6 MP to 24 MP: " << timer.elapsed() << " ms\n";
}

void smallCommands()
{
    // Fade: half of a fill.
    auto d = sample();
    Layer* a = named(d->root(), "A");
    d->setActiveLayer(a);
    CHECK(!Fade::find(d.get()).ok);
    a->image = a->image.copy();
    a->image.fill(Qt::blue);
    d->commit("Gaussian Blur");
    Fade::State s = Fade::find(d.get());
    CHECK(s.ok && s.step == "Gaussian Blur" && !s.mask);
    Fade::show(d.get(), s, 0.5, int(BlendMode::Normal));
    d->commit("Fade Gaussian Blur");
    const QColor c = named(d->root(), "A")->image.pixelColor(5, 5);
    CHECK(std::abs(c.red() - 128) <= 1 && std::abs(c.blue() - 128) <= 1 && c.alpha() == 255);
    CHECK(!Fade::find(d.get()).ok); // once
    d->undo();
    s = Fade::find(d.get());
    CHECK(s.ok);
    CHECK(Fade::mix(s, 1.0, int(BlendMode::Multiply)).pixelColor(5, 5) == QColor(0, 0, 0));
    CHECK(Fade::mix(s, 1.0, int(BlendMode::Screen)).pixelColor(5, 5) == QColor(255, 0, 255));

    // Revert: the other document's layers arrive as one undoable step.
    auto fresh = sample();
    const int step = d->historyIndex();
    d->deleteLayer(named(d->root(), "B"));
    d->replaceWith(fresh.get(), "Revert");
    CHECK(named(d->root(), "B") && !d->isModified() && d->historyIndex() == step + 2);
    d->undo();
    CHECK(!named(d->root(), "B"));

    LayerStyle st;
    st.stroke.on = true;
    st.stroke.size = 4;
    st.dropShadow.size = 1;
    const LayerStyle half = st.scaled(0.5);
    CHECK(half.stroke.size == 2 && half.dropShadow.size == 1);

    // Soft masks: density thins, feather widens.
    LayerMask m;
    m.image = QImage(40, 10, QImage::Format_Grayscale8);
    m.image.fill(255);
    for (int y = 0; y < 10; ++y)
        std::fill_n(m.image.scanLine(y), 20, uchar(0));
    m.density = 128;
    m.prepareSoft();
    CHECK(std::abs(m.shownAt(5, 5) - 0.5f) < 0.01f && m.shownAt(30, 5) == 1.f);
}

void panels()
{
    // Hue/Saturation: the Reds slider leaves blue alone.
    QJsonObject p = Adjustments::defaults(AdjKind::HueSaturation);
    QJsonArray reds = p["reds"].toArray();
    reds[0] = 120;
    p["reds"] = reds;
    const Adjustments::Processor proc(AdjustmentData{AdjKind::HueSaturation, p});
    float r = 1, g = 0, b = 0;
    proc.apply(r, g, b);
    CHECK(g > 0.95f && r < 0.05f);
    r = 0, g = 0, b = 1;
    proc.apply(r, g, b);
    CHECK(b > 0.99f && r < 0.01f);
    AdjustmentEditor editor(AdjKind::HueSaturation, p, QImage());
    CHECK(editor.params().value("reds").toArray()[0].toDouble() == 120);

    // The Layers panel follows the selection and hides what the filter leaves out.
    auto d = sample();
    LayersPanel panel;
    panel.setDocument(d.get());
    auto* tree = panel.findChild<QTreeWidget*>();
    select(d.get(), {"A", "B"});
    CHECK(tree && tree->selectedItems().size() == 2);
    panel.toggleIsolate();
    int shown = 0;
    for (int i = 0; i < tree->topLevelItemCount(); ++i)
        shown += !tree->topLevelItem(i)->isHidden();
    CHECK(panel.isolating() && shown == 2);
    panel.toggleIsolate();
    CHECK(!panel.isolating() && !tree->topLevelItem(0)->isHidden());
}

// Double-clicks in the Layers panel, with real clicks: the first one fills the list anew.
void doubleClicks()
{
    auto d = sample();
    Layer* made = d->insertLayer(Layer::createPixelLayer("Made", QImage(20, 20, QImage::Format_ARGB32_Premultiplied), {}));
    made->recipe = std::make_shared<const QJsonObject>(QJsonObject{{"kind", "pose"}});
    d->insertLayer(Layer::createPixelLayer("Plain", QImage(20, 20, QImage::Format_ARGB32_Premultiplied), {}));
    d->commit("Test");
    LayersPanel panel;
    panel.resize(320, 500);
    panel.setDocument(d.get());
    panel.show();
    auto* tree = panel.findChild<LayerTree*>();
    int recipes = 0, styles = 0;
    Layer* opened = nullptr;
    QObject::connect(&panel, &LayersPanel::editRecipeRequested, &panel, [&](Layer* l) { ++recipes, opened = l; });
    QObject::connect(&panel, &LayersPanel::layerStyleRequested, &panel, [&] { ++styles; });
    auto twice = [&](const QString& name) {
        const auto found = tree->findItems(name, Qt::MatchExactly | Qt::MatchRecursive, 1);
        CHECK(found.size() == 1);
        if (found.isEmpty())
            return;
        const QRect cell = tree->cellRect(found.first(), 1);
        const QPoint at(cell.left() + 14, cell.center().y()); // on the small picture
        QWidget* w = tree->viewport();
        // As Windows sends them: down, up, the double-click instead of the second down, up.
        for (QEvent::Type type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease, QEvent::MouseButtonDblClick, QEvent::MouseButtonRelease}) {
            QMouseEvent e(type, at, w->mapToGlobal(at), Qt::LeftButton, type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(w, &e);
        }
    };
    twice("Made"); // not the active layer yet
    CHECK(recipes == 1 && styles == 0 && opened && opened->name == "Made" && d->activeLayer() == opened);
    twice("Made"); // now it is
    CHECK(recipes == 2 && styles == 0);
    twice("Plain");
    CHECK(recipes == 2 && styles == 1);
}

// The Background shows a padlock like every locked layer, and a click on it makes it a normal layer.
void backgroundPadlock()
{
    auto d = sample();
    LayersPanel panel;
    panel.resize(320, 500);
    panel.setDocument(d.get());
    panel.show();
    auto* tree = panel.findChild<LayerTree*>();
    int styles = 0;
    QObject::connect(&panel, &LayersPanel::layerStyleRequested, &panel, [&] { ++styles; });
    auto padlock = [&](const QString& name) {
        const auto found = tree->findItems(name, Qt::MatchExactly, 1);
        return found.isEmpty() ? -1 : found.first()->data(1, Qt::UserRole + 50).toInt();
    };
    auto click = [&](const QString& name, bool twice) {
        const QRect cell = tree->cellRect(tree->findItems(name, Qt::MatchExactly, 1).value(0), 1);
        const QPoint at(cell.right() - 9, cell.center().y());
        QWidget* w = tree->viewport();
        QList<QEvent::Type> types{QEvent::MouseButtonPress, QEvent::MouseButtonRelease};
        if (twice)
            types << QEvent::MouseButtonDblClick << QEvent::MouseButtonRelease;
        for (QEvent::Type type : types) {
            QMouseEvent e(type, at, w->mapToGlobal(at), Qt::LeftButton, type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(w, &e);
        }
    };
    auto pause = [] { QTest::qWait(QApplication::doubleClickInterval() * 2 + 50); };
    if (const QString shots = qEnvironmentVariable("PEP_BASICS_SHOTS"); !shots.isEmpty())
        panel.grab().save(shots + "/background-padlock.png");
    CHECK(padlock("Background") == 1 && padlock("A") == 0);
    // Locked completely: a double-click only takes that lock away.
    d->setActiveLayer(named(d->root(), "Background"));
    d->setSelectedLocks(Layer::LockAll, true);
    CHECK(padlock("Background") == 2);
    d->layerFromBackground(named(d->root(), "Background"));
    CHECK(named(d->root(), "Background")); // refused
    click("Background", true);
    CHECK(padlock("Background") == 1 && named(d->root(), "Background") && named(d->root(), "Background")->isBackground);
    pause();
    click("Background", true);
    CHECK(padlock("Layer 0") == 0 && named(d->root(), "Layer 0") && !named(d->root(), "Layer 0")->isBackground && styles == 0);
    d->undo();
    CHECK(padlock("Background") == 1 && named(d->root(), "Background")->isBackground);
}

} // namespace

int runBasicsChecks()
{
    severalLayers();
    transforms();
    locks();
    lockedCompletely();
    imageSize();
    smallCommands();
    panels();
    doubleClicks();
    backgroundPadlock();
    QTextStream(stdout) << (failures ? "BasicsChecks: " + QString::number(failures) + " failed\n" : QString("BasicsChecks OK\n"));
    return failures;
}
