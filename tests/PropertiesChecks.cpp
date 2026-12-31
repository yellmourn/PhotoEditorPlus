// Self-checks for the Properties panel: size, position and angle of every kind of layer as numbers, undo,
// and the panel's own fields.
#include "Document.h"
#include "Layer.h"
#include "LayerGeometry.h"
#include "ScrubField.h"
#include "SmartObject.h"
#include "TextEngine.h"
#include "VectorPath.h"
#include "panels/PropertiesPanel.h"
#include "tools/TextTool.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QEventLoop>
#include <QImage>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QTextStream>
#include <QTimer>

#include <cmath>
#include <memory>

namespace {
int failures = 0;
#define CHECK(cond) do { if (!(cond)) { QTextStream(stdout) << "FAIL PropertiesChecks line " << __LINE__ << ": " #cond "\n"; ++failures; } } while (0)

bool within(double a, double b, double tol = 0.51) { return std::abs(a - b) <= tol; }

std::unique_ptr<Document> blank()
{
    return std::unique_ptr<Document>(Document::createBlank(400, 300, Qt::white, 72, "t"));
}

LayerPtr pixels(const QString& name, const QRect& r, const QColor& c = Qt::red)
{
    QImage img(r.size(), QImage::Format_ARGB32_Premultiplied);
    img.fill(c);
    return Layer::createPixelLayer(name, img, r.topLeft());
}

LayerPtr type(Document* d)
{
    auto l = std::make_shared<Layer>();
    l->name = "Hello";
    TextData t;
    CharStyle s;
    s.family = "DejaVu Sans";
    s.size = 40;
    t.insert(0, "Hello", s);
    t.transform = QTransform::fromTranslate(80, 150);
    TextTool::renderInto(d, l.get(), t);
    l->text = std::make_shared<TextData>(t);
    return l;
}

LayerPtr shape(Document* d, int kind, const QRectF& box)
{
    auto l = std::make_shared<Layer>();
    l->name = "Shape";
    ShapeData s;
    s.kind = kind;
    s.box = box;
    s.radius = 8;
    s.path = kind == 1 ? Shapes::rectangle(box, 8) : Shapes::ellipse(box);
    s.fill.color = Qt::blue;
    Shapes::render(l.get(), s, d->size());
    return l;
}

LayerGeometry::Info change(Document* d, Layer* l, const LayerGeometry::Change& c)
{
    LayerGeometry::apply(d, {l}, LayerGeometry::measure(d, {l}), c, false);
    return LayerGeometry::measure(d, {l});
}

void geometry()
{
    auto d = blank();
    LayerGeometry::Change size, move, turn;
    size.w = 90;
    size.h = 40;
    move.x = 12;
    move.y = 34;
    turn.angle = 30;
    {
        Layer* l = d->insertLayer(pixels("P", {100, 50, 60, 20}));
        CHECK(LayerGeometry::measure(d.get(), {l}).box == QRectF(100, 50, 60, 20));
        const auto s = change(d.get(), l, size);
        CHECK(s.box == QRectF(100, 50, 90, 40));
        const auto m = change(d.get(), l, move);
        CHECK(m.box == QRectF(12, 34, 90, 40));
        CHECK(change(d.get(), l, turn).angle == 0); // pixels don't remember
    }
    {
        Layer* l = d->insertLayer(type(d.get()));
        const auto s = change(d.get(), l, size);
        CHECK(l->text && within(s.box.width(), 90, 1) && within(s.box.height(), 40, 1));
        const auto m = change(d.get(), l, move);
        CHECK(l->text && within(m.box.left(), 12, 1) && within(m.box.top(), 34, 1));
        const auto a = change(d.get(), l, turn);
        CHECK(l->text && within(a.angle, 30, 0.01) && within(a.box.width(), 90, 2) && within(a.box.height(), 40, 2));
        LayerGeometry::Change wider;
        wider.w = 120;
        const auto w = change(d.get(), l, wider);
        CHECK(within(w.angle, 30, 0.01) && within(w.box.width(), 120, 1.1) && within(w.box.height(), 40, 2));
        CHECK(within(w.bounds().left(), a.bounds().left(), 2) && within(w.bounds().top(), a.bounds().top(), 2));
        LayerGeometry::Change back;
        back.angle = 0;
        CHECK(change(d.get(), l, back).angle == 0);
    }
    for (int kind : {1, 2}) {
        Layer* l = d->insertLayer(shape(d.get(), kind, {40, 60, 100, 50}));
        const auto s = change(d.get(), l, size);
        CHECK(s.box == QRectF(40, 60, 90, 40) && l->shape->kind == kind && l->shape->radius == 8);
        const auto m = change(d.get(), l, move);
        CHECK(m.box == QRectF(12, 34, 90, 40) && l->shape->kind == kind);
    }
    {
        Layer* l = d->insertLayer(pixels("S", {100, 50, 60, 20}));
        auto data = std::make_shared<SmartObjectData>();
        data->source = l->image;
        data->quad = QPolygonF({{100, 50}, {160, 50}, {160, 70}, {100, 70}});
        SmartObjects::apply(l, data, d->size());
        change(d.get(), l, size);
        change(d.get(), l, turn);
        const auto g = change(d.get(), l, move);
        CHECK(l->smart && within(g.box.width(), 90, 0.01) && within(g.box.height(), 40, 0.01) && within(g.angle, 30, 0.01));
        CHECK(within(g.bounds().left(), 12, 0.01) && within(g.bounds().top(), 34, 0.01));
    }
    {
        // Two layers together keep their arrangement.
        Layer* a = d->insertLayer(pixels("A", {100, 100, 20, 20}));
        Layer* b = d->insertLayer(pixels("B", {140, 120, 20, 20}));
        LayerGeometry::Change dbl;
        dbl.w = 120;
        dbl.h = 80;
        LayerGeometry::apply(d.get(), {a, b}, LayerGeometry::measure(d.get(), {a, b}), dbl, false);
        CHECK(LayerGeometry::measure(d.get(), {a}).box == QRectF(100, 100, 40, 40));
        CHECK(LayerGeometry::measure(d.get(), {b}).box == QRectF(180, 140, 40, 40));
    }
    {
        Layer* g = d->addGroup("Board");
        g->artboard = QRect(10, 10, 100, 80);
        g->addChild(pixels("In", {20, 20, 30, 30}));
        change(d.get(), g, size);
        CHECK(g->artboard == QRect(10, 10, 90, 40) && g->children[0]->image.size() == QSize(30, 30));
        change(d.get(), g, move);
        CHECK(g->artboard == QRect(12, 34, 90, 40) && g->children[0]->offset == QPoint(22, 44));
    }
}

void wait(int ms)
{
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

void typeInto(PropertiesPanel& p, const char* name, const QString& text)
{
    auto* f = p.findChild<ScrubField*>(name);
    CHECK(f != nullptr);
    if (!f)
        return;
    auto* e = f->findChild<QLineEdit*>();
    e->setText(text);
    QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
    QApplication::sendEvent(e, &enter);
    QApplication::processEvents();
}

int shown(PropertiesPanel& p, const char* name)
{
    auto* f = p.findChild<ScrubField*>(name);
    return f ? f->value() : -99999;
}

void panel()
{
    auto d = blank();
    PropertiesPanel p;
    p.resize(300, 700);
    p.setDocument(d.get());
    p.show();
    CHECK(p.findChild<ScrubField*>("propsX") == nullptr); // the Background shows the document's settings
    {
        // Constrain proportions for the canvas: off, then on.
        const QSize size = d->size();
        QSize asked;
        const auto conn = QObject::connect(&p, &PropertiesPanel::canvasSizeRequested, &p, [&asked](const QSize& s) { asked = s; });
        auto* box = p.findChild<QCheckBox*>("propsConstrain");
        CHECK(box != nullptr);
        box->setChecked(false);
        typeInto(p, "propsCanvasW", QString::number(size.width() * 2));
        CHECK(asked == QSize(size.width() * 2, size.height()));
        box->setChecked(true);
        typeInto(p, "propsCanvasW", QString::number(size.width() * 3));
        CHECK(asked == size * 3 && shown(p, "propsCanvasH") == size.height() * 3);
        typeInto(p, "propsCanvasH", QString::number(size.height() * 2));
        CHECK(asked == size * 2 && shown(p, "propsCanvasW") == size.width() * 2);
        if (const QString shots = qEnvironmentVariable("PEP_SIZE_SHOTS"); !shots.isEmpty())
            p.grab().save(shots + "/properties-canvas.png");
        box->setChecked(false);
        QObject::disconnect(conn);
    }
    Layer* l = d->insertLayer(pixels("P", {100, 50, 60, 20}));
    d->resetHistory("New");
    d->setActiveLayer(l);
    CHECK(shown(p, "propsW") == 60 && shown(p, "propsX") == 100);
    const int before = d->historyIndex();
    auto* field = p.findChild<ScrubField*>("propsW");
    typeInto(p, "propsW", "120"); // in proportion
    CHECK(shown(p, "propsW") == 120 && shown(p, "propsH") == 40);
    CHECK(d->historyIndex() == before + 1);
    CHECK(field == p.findChild<ScrubField*>("propsW")); // the same field, so Tab goes on to the next one
    if (const QString shots = qEnvironmentVariable("PEP_SIZE_SHOTS"); !shots.isEmpty())
        p.grab().save(shots + "/properties-layer.png");
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete); // the document page is still around otherwise
    if (auto* box = p.findChild<QCheckBox*>("propsConstrain")) {
        CHECK(box->isChecked());
        box->setChecked(false);
        typeInto(p, "propsH", "50");
        CHECK(shown(p, "propsW") == 120 && shown(p, "propsH") == 50);
        d->undo();
        wait(250);
        CHECK(shown(p, "propsH") == 40 && d->historyIndex() == before + 1);
        box = p.findChild<QCheckBox*>("propsConstrain");
        box->setChecked(true);
    }
    typeInto(p, "propsX", "-15");
    CHECK(shown(p, "propsX") == -15 && LayerGeometry::measure(d.get(), {d->activeLayer()}).box.left() == -15);
    typeInto(p, "propsX", "-15");
    CHECK(d->historyIndex() == before + 2); // nothing changed: no extra step
    if (auto* a = p.findChild<QDoubleSpinBox*>("propsAngle"))
        a->setValue(90);
    CHECK(d->historyIndex() == before + 3 && shown(p, "propsW") == 40 && shown(p, "propsH") == 120);
    d->undo();
    d->undo();
    d->undo();
    wait(250);
    CHECK(shown(p, "propsW") == 60 && shown(p, "propsH") == 20 && shown(p, "propsX") == 100);
    // The Document button, and back when another layer is chosen.
    p.showDocumentPage();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    CHECK(p.findChild<ScrubField*>("propsX") == nullptr);
    Layer* t = d->insertLayer(type(d.get()));
    d->commit("Type");
    d->setActiveLayer(d->root()->children.front().get());
    d->setActiveLayer(t);
    CHECK(p.findChild<ScrubField*>("propsX") != nullptr);
    // A locked layer can't be moved from here either.
    d->setSelectedLocks(Layer::LockPosition, true);
    wait(250);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    if (auto* x = p.findChild<ScrubField*>("propsX"))
        CHECK(!x->isEnabled());
}
} // namespace

int runPropertiesChecks()
{
    geometry();
    panel();
    QTextStream(stdout) << (failures ? "PropertiesChecks: " + QString::number(failures) + " failed\n" : QString("PropertiesChecks OK\n"));
    return failures;
}
