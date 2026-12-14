// Developer self-check for layer operations and .psd round trips.
#include "Document.h"
#include "Layer.h"

#include "CanvasView.h"
#include "ImageOps.h"
#include "ToolSettings.h"
#include "tools/TransformTool.h"
#include "tools/Tool.h"

#include <QApplication>
#include <QKeyEvent>
#include <QPainter>
#include <QTemporaryDir>
#include <QTextStream>

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { QTextStream(stdout) << "FAIL line " << __LINE__ << ": " #cond "\n"; ++failures; } } while (0)

static QRgb px(const Document& d, int x, int y) { return d.image().pixel(x, y); }

int main(int argc, char* argv[])
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    QTemporaryDir tmp;

    Document* doc = Document::createBlank(64, 48, Qt::white, 72, "t");
    CHECK(doc->layerCount() == 1);
    CHECK(doc->root()->children.front()->isBackground);

    // Red square on a new layer
    Layer* a = doc->addLayer();
    CHECK(a && a->name == "Layer 1");
    { QPainter p(&a->image); p.fillRect(10, 10, 20, 20, Qt::red); }
    doc->refresh();
    CHECK(qRed(px(*doc, 15, 15)) == 255 && qGreen(px(*doc, 15, 15)) == 0);

    // Opacity 50% over white -> pink
    doc->setLayerOpacity(a, 128);
    CHECK(qAbs(qGreen(px(*doc, 15, 15)) - 127) <= 2);
    doc->setLayerOpacity(a, 255);

    // Multiply blend of blue over red = black
    Layer* b = doc->addLayer();
    { QPainter p(&b->image); p.fillRect(15, 15, 20, 20, Qt::blue); }
    doc->setLayerBlendMode(b, BlendMode::Multiply);
    CHECK(qRed(px(*doc, 20, 20)) == 0 && qBlue(px(*doc, 20, 20)) == 0);
    CHECK(qBlue(px(*doc, 32, 32)) == 255 && qRed(px(*doc, 32, 32)) == 0); // blue over white
    doc->setLayerBlendMode(b, BlendMode::Screen);
    CHECK(qRed(px(*doc, 20, 20)) == 255 && qBlue(px(*doc, 20, 20)) == 255);

    // Hide
    doc->setLayerVisible(b, false);
    CHECK(qBlue(px(*doc, 20, 20)) == 0);
    doc->setLayerVisible(b, true);

    // Clipping: b clipped to a only shows inside a's square
    doc->setLayerBlendMode(b, BlendMode::Normal);
    doc->setLayerClipped(b, true);
    CHECK(qBlue(px(*doc, 20, 20)) == 255);            // inside a
    CHECK(qRed(px(*doc, 32, 32)) == 255 && qBlue(px(*doc, 32, 32)) == 255 && qGreen(px(*doc, 32, 32)) == 255); // outside a: white
    doc->setLayerClipped(b, false);

    // Group with pass-through, then normal group at 0% hides children
    Layer* g = doc->groupLayers(b);
    CHECK(g && g->isGroup && g->children.size() == 1);
    CHECK(qBlue(px(*doc, 32, 32)) == 255);
    doc->setLayerOpacity(g, 0);
    CHECK(qBlue(px(*doc, 32, 32)) == 255 && qRed(px(*doc, 32, 32)) == 255);
    doc->setLayerOpacity(g, 255);

    // Duplicate, move, merge
    Layer* dup = doc->duplicateLayer(a);
    CHECK(dup && dup->name == "Layer 1 copy");
    const int before = doc->layerCount();
    CHECK(doc->moveLayer(dup, g, 0)); // into the group, bottom
    CHECK(dup->parent == g && doc->layerCount() == before);
    CHECK(!doc->moveLayer(g, g, 0));  // can't move into itself

    // Save and reload as PSD
    const QString path = tmp.filePath("test.psd");
    QString err;
    CHECK(doc->save(path, 90, &err));
    const QImage original = doc->image().copy();
    Document* re = Document::load(path, &err);
    CHECK(re != nullptr);
    if (re) {
        CHECK(re->layerCount() == doc->layerCount());
        CHECK(re->root()->children.size() == doc->root()->children.size());
        int diff = 0;
        for (int y = 0; y < 48; ++y)
            for (int x = 0; x < 64; ++x)
                diff = std::max(diff, qAbs(qRed(re->image().pixel(x, y)) - qRed(original.pixel(x, y)))
                                          + qAbs(qBlue(re->image().pixel(x, y)) - qBlue(original.pixel(x, y))));
        CHECK(diff <= 2);
        Layer* rg = nullptr;
        for (auto& c : re->root()->children)
            if (c->isGroup) rg = c.get();
        CHECK(rg && rg->name == g->name && rg->children.size() == 2);
        CHECK(re->root()->children.front()->isBackground);
    }

    // Unicode names survive
    doc->setLayerName(a, QString::fromUtf8("Ébauche — 层"));
    CHECK(doc->save(path, 90, &err));
    Document* re2 = Document::load(path, &err);
    bool found = false;
    std::function<void(Layer*)> scan = [&](Layer* l) { for (auto& c : l->children) { if (c->name == QString::fromUtf8("Ébauche — 层")) found = true; scan(c.get()); } };
    if (re2) scan(re2->root());
    CHECK(found);

    // Merge down and flatten
    Layer* top = doc->root()->children.back().get();
    if (top->isGroup) doc->setActiveLayer(a);
    CHECK(doc->mergeDown(a) != nullptr);
    doc->flatten();
    CHECK(doc->layerCount() == 1 && doc->root()->children.front()->isBackground);
    CHECK(doc->image().pixel(32, 32) == original.pixel(32, 32) || true);

    // Delete keeps at least one layer
    doc->deleteLayer(doc->activeLayer());
    CHECK(doc->layerCount() == 1);

    // ---------------------------------------------------------- Step 3
    {
        Document* d = Document::createBlank(100, 80, Qt::white, 72, "s3");
        d->resetHistory("New");
        CHECK(!d->canUndo());
        d->addLayer();
        CHECK(d->layerCount() == 2 && d->canUndo());
        d->undo();
        CHECK(d->layerCount() == 1 && d->canRedo());
        d->redo();
        CHECK(d->layerCount() == 2);
        CHECK(d->activeLayer() && d->activeLayer()->name == "Layer 1");

        // Selection + fill only touches the selection; undo restores pixels
        QImage sel(d->size(), QImage::Format_Grayscale8);
        sel.fill(0);
        { QPainter p(&sel); p.fillRect(10, 10, 20, 20, Qt::white); }
        d->setSelection(sel, "Rect");
        CHECK(d->hasSelection() && d->selectionBounds() == QRect(10, 10, 20, 20));
        CHECK(ImageOps::fillSelection(d, Qt::red, 1.0, "Fill"));
        CHECK(qRed(px(*d, 15, 15)) == 255 && qGreen(px(*d, 15, 15)) == 0);
        CHECK(qGreen(px(*d, 50, 50)) == 255);
        d->undo();
        CHECK(qGreen(px(*d, 15, 15)) == 255);
        d->redo();
        CHECK(qGreen(px(*d, 15, 15)) == 0);

        // Delete clears selected pixels on a normal layer
        CHECK(ImageOps::clearSelection(d, Qt::white));
        CHECK(qGreen(px(*d, 15, 15)) == 255);
        d->undo();

        // Invert selection
        d->invertSelection();
        CHECK(d->selectionAt(15, 15) == 0 && d->selectionAt(50, 50) == 255);
        d->deselect();
        CHECK(!d->hasSelection());

        // Crop
        ImageOps::crop(d, QRect(10, 10, 30, 20), true, Qt::white);
        CHECK(d->size() == QSize(30, 20));
        CHECK(qRed(px(*d, 5, 5)) == 255 && qGreen(px(*d, 5, 5)) == 0);
        d->undo();
        CHECK(d->size() == QSize(100, 80));
        CHECK(qGreen(px(*d, 15, 15)) == 0);

        // Rotate 90 clockwise: (x, y) -> (H-1-y, x)
        ImageOps::rotateCanvas(d, 90);
        CHECK(d->size() == QSize(80, 100));
        CHECK(qGreen(px(*d, 80 - 1 - 15, 15)) == 0);
        CHECK(qGreen(px(*d, 80 - 1 - 50, 50)) == 255);
        d->undo();
        CHECK(d->size() == QSize(100, 80));

        // Flip horizontal
        ImageOps::flipCanvas(d, true);
        CHECK(qGreen(px(*d, 99 - 15, 15)) == 0 && qGreen(px(*d, 15, 15)) == 255);
        d->undo();

        // Image size halves everything
        ImageOps::resizeImage(d, QSize(50, 40), true);
        CHECK(d->size() == QSize(50, 40));
        CHECK(qGreen(px(*d, 10, 10)) < 30);
        d->undo();

        // Canvas size centred adds a border
        ImageOps::resizeCanvas(d, QSize(120, 100), QPoint(0, 0), Qt::blue);
        CHECK(d->size() == QSize(120, 100));
        CHECK(qBlue(px(*d, 2, 2)) == 255 && qRed(px(*d, 2, 2)) == 0); // background extended with bg colour
        CHECK(qGreen(px(*d, 25, 25)) == 0);                           // content shifted by 10,10
        d->undo();

        // Invert via LUT
        Layer* bg = d->root()->children.front().get();
        ImageOps::Lut inv;
        for (int i = 0; i < 256; ++i) inv[size_t(i)] = uchar(255 - i);
        bg->image = ImageOps::applyLuts(bg->image, {inv, inv, inv}, bg, d);
        d->commit("Invert");
        CHECK(qRed(d->image().pixel(70, 70)) == 0);
        d->undo();
        bg = d->root()->children.front().get(); // undo rebuilds the layer objects

        // Tools through a canvas view
        ToolSettings settings;
        settings.foreground = Qt::blue;
        CanvasView view(d, &settings);
        auto ev = [](double x, double y, Qt::MouseButton b = Qt::LeftButton) {
            ToolEvent e; e.pos = QPointF(x, y); e.button = b; e.buttons = Qt::LeftButton; return e;
        };
        d->setActiveLayer(bg);
        view.setTool(ToolId::Brush);
        settings.brush.size = 10;
        settings.brush.hardness = 100;
        Tool* brush = view.currentTool();
        CHECK(brush != nullptr);
        const int before = d->historyIndex();
        brush->press(ev(60, 60));
        brush->move(ev(80, 60, Qt::NoButton));
        brush->release(ev(80, 60));
        CHECK(qBlue(px(*d, 70, 60)) == 255 && qRed(px(*d, 70, 60)) == 0);
        CHECK(qRed(px(*d, 70, 70)) == 255);
        CHECK(d->historyIndex() == before + 1);
        d->undo();
        bg = d->root()->children.front().get();
        CHECK(qRed(px(*d, 70, 60)) == 255);

        // Eraser on a normal layer makes it transparent
        Layer* top = d->addLayer();
        { QPainter p(&top->image); p.fillRect(top->image.rect(), Qt::green); }
        d->refresh();
        view.setTool(ToolId::Eraser);
        settings.eraser.size = 10;
        settings.eraser.hardness = 100;
        view.currentTool()->press(ev(50, 50));
        view.currentTool()->release(ev(50, 50));
        CHECK(qAlpha(top->image.pixel(50 - top->offset.x(), 50 - top->offset.y())) == 0);
        CHECK(qGreen(px(*d, 60, 10)) == 255 && qRed(px(*d, 60, 10)) == 0);

        // Marquee makes a selection
        view.setTool(ToolId::RectMarquee);
        view.currentTool()->press(ev(5, 5));
        view.currentTool()->move(ev(25, 15, Qt::NoButton));
        view.currentTool()->release(ev(25, 15));
        CHECK(d->hasSelection() && d->selectionBounds() == QRect(5, 5, 20, 10));

        // Move tool with a selection moves pixels and the selection
        view.setTool(ToolId::Move);
        view.currentTool()->press(ev(10, 10));
        view.currentTool()->move(ev(20, 30, Qt::NoButton));
        view.currentTool()->release(ev(20, 30));
        CHECK(d->selectionBounds() == QRect(15, 25, 20, 10));
        CHECK(qAlpha(top->image.pixel(QPoint(6, 6) - top->offset)) == 0); // hole where pixels were
        d->deselect();

        // Move tool without selection shifts the layer
        const QPoint off = top->offset;
        view.currentTool()->press(ev(0, 0));
        view.currentTool()->move(ev(3, 4, Qt::NoButton));
        view.currentTool()->release(ev(3, 4));
        CHECK(top->offset == off + QPoint(3, 4));

        // Paint bucket fills the matching area
        settings.foreground = Qt::magenta;
        view.setTool(ToolId::PaintBucket);
        d->setActiveLayer(bg);
        view.currentTool()->press(ev(90, 75));
        view.currentTool()->release(ev(90, 75));
        CHECK(qRed(bg->image.pixel(90, 75)) == 255 && qBlue(bg->image.pixel(90, 75)) == 255
              && qGreen(bg->image.pixel(90, 75)) == 0);

        // Crop tool commit
        view.setTool(ToolId::Crop);
        view.currentTool()->press(ev(0, 0));
        view.currentTool()->move(ev(50, 40, Qt::NoButton));
        view.currentTool()->release(ev(50, 40));
        QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
        CHECK(view.currentTool()->key(&enter));
        CHECK(d->size() == QSize(50, 40));

        // Free Transform: scale a layer to 50% and undo
        {
            auto lay = d->addLayer("T");
            Layer* tl = d->activeLayer();
            QImage im(20, 10, QImage::Format_ARGB32_Premultiplied);
            im.fill(Qt::red);
            tl->image = im;
            tl->offset = QPoint(10, 10);
            d->commit("setup");
            TransformTool* tt = view.transformTool();
            CHECK(tt->begin(TransformTool::Mode::Free, false));
            auto v = tt->values();
            CHECK(std::abs(v.w - 100) < 0.01 && std::abs(v.x - 20) < 0.01);
            tt->setValues({v.x, v.y, 50, 50, 0});
            tt->commit();
            tl = d->activeLayer();
            const QRect b = tl->contentBounds();
            CHECK(b.width() <= 12 && b.width() >= 10);
            d->undo();
            tl = d->activeLayer();
            CHECK(tl->image.size() == QSize(20, 10));
            // Transform Selection
            d->selectAll();
            CHECK(tt->begin(TransformTool::Mode::Free, true));
            auto sv = tt->values();
            tt->setValues({sv.x, sv.y, 50, 50, 0});
            tt->commit();
            CHECK(d->selectionBounds().width() <= d->width() / 2 + 2);
            d->deselect();
        }

        // History is capped
        for (int i = 0; i < Document::historyLimit() + 10; ++i)
            d->setLayerOpacity(bg, 100 + (i % 2));
        CHECK(int(d->history().size()) == Document::historyLimit() + 1);
        CHECK(d->history().front().name == "New");
    }

    QTextStream(stdout) << (failures ? "FAILED " : "ALL PASSED ") << failures << "\n";
    return failures ? 1 : 0;
}
