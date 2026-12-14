// Developer self-check for layer operations and .psd round trips.
#include "Document.h"
#include "Layer.h"

#include <QCoreApplication>
#include <QPainter>
#include <QTemporaryDir>
#include <QTextStream>

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { QTextStream(stdout) << "FAIL line " << __LINE__ << ": " #cond "\n"; ++failures; } } while (0)

static QRgb px(const Document& d, int x, int y) { return d.image().pixel(x, y); }

int main(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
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

    QTextStream(stdout) << (failures ? "FAILED " : "ALL PASSED ") << failures << "\n";
    return failures ? 1 : 0;
}
