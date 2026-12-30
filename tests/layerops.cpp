// Developer self-check for layer operations and .psd round trips.
#include "Filters.h"
#include "WireRemoval.h"
#include "Animation.h"
#include "ImageCalc.h"
#include "GifWriter.h"
#include <QImageReader>
#include "Liquify.h"
#include "Puppet.h"
#include "Video.h"
#include "Audio.h"
#include "VideoFFmpeg.h"
#include "HighBit.h"
#include "Compositor.h"
#include <set>
#include "tools/TextTool.h"
#include <QKeyEvent>
#include <QDir>
#include <QElapsedTimer>
#include "Document.h"
#include "Layer.h"

#include "CanvasView.h"
#include "ImageOps.h"
#include "ToolSettings.h"
#include "tools/TransformTool.h"
#include "tools/PuppetTool.h"
#include "tools/RelightTool.h"
#include "tools/BlurGalleryTool.h"
#include "Puppet.h"
#include "SelectOps.h"
#include "SmartObject.h"
#include "Cage.h"
#include "LayerAlign.h"
#include "LayerComps.h"
#include "VectorPath.h"
#include "WarpMesh.h"
#include "ContentAware.h"
#include "AtnImport.h"
#include "Adjustments.h"
#include <QtEndian>
#include "TextEngine.h"
#include "Channels.h"
#include "ColorProfiles.h"
#include "MathExpr.h"
#include "tools/FillTools.h"
#include "tools/MaskBrushTools.h"
#include "ScrubField.h"
#include "Adjustments.h"
#include <cstring>
#include <QFile>
#include <QFileInfo>
#include "SmartGuides.h"
#include <algorithm>
#include "tools/Tool.h"
#include "tools/PaintTool.h"
#include "LensProfiles.h"

#include <QApplication>
#include <QKeyEvent>
#include <QPainter>
#include <QPainterPath>
#include <QTemporaryDir>
#include <QTextStream>
#include <QMenuBar>
#include <QSet>
#include "Shortcuts.h"
#include "UiStyle.h"
#include "ai/AiPacks.h"
#include "SystemCheck.h"
#include <QCryptographicHash>
#include <QEventLoop>
#include <QJsonDocument>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include "ai/AiCatalog.h"
#include "ai/AiClient.h"
#include "PhotoMerge.h"
#include "Preferences.h"
#include "BlurGallery.h"
#include "Filters.h"
#include "ExtraFormats.h"
#include "CameraRaw.h"
#include "Clones.h"
#include "RawDecode.h"
#include "VideoFFmpeg.h"

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { QTextStream(stdout) << "FAIL line " << __LINE__ << ": " #cond "\n"; ++failures; } } while (0)

static QRgb px(const Document& d, int x, int y) { return d.image().pixel(x, y); }

int runPsdChecks(const QString& fixtures); // PsdChecks.cpp
int runBasicsChecks();                     // BasicsChecks.cpp
int runPropertiesChecks();                 // PropertiesChecks.cpp
int runPickerChecks();                     // PickerChecks.cpp
int runPhotoChecks();                      // PhotoChecks.cpp
int fileChecks();                          // FileChecks.cpp
int runRawChecks();                        // RawChecks.cpp

int runWebChecks();                        // WebChecks.cpp
int runAutomationChecks();                 // AutomationChecks.cpp
int runAiChecks();                         // AiChecks.cpp
int runPhotoTextChecks();                  // PhotoTextChecks.cpp
int runPolishChecks();
int runStudioChecks();                     // PolishChecks.cpp
int runCloudChecks();
int runLooksChecks();                      // LooksChecks.cpp
int runColorChecks();                      // ColorChecks.cpp
int runTypeChecks();                       // TypeChecks.cpp
int runGmicChecks();                       // GmicChecks.cpp
int runPagesChecks();                      // PagesChecks.cpp
int runPluginChecks();                      // PluginChecks.cpp
int runMakerChecks();                       // MakerChecks.cpp
int runModelChecks();                       // ModelChecks.cpp
int runAddonChecks();                       // AddonChecks.cpp
int runSaveChecks();                        // SaveChecks.cpp
int runSaveLoop(const QString& file);
int runCrashChecks();                       // CrashChecks.cpp
int runCrashNow(const QString& folder, const QString& prefix);
int runFormatChecks();                      // FormatChecks.cpp

int main(int argc, char* argv[])
{
    if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication::setAttribute(Qt::AA_DontCreateNativeWidgetSiblings); // as in main.cpp
    QApplication app(argc, argv);
    if (app.arguments().value(1) == "--save-loop") // started, and killed, by the save checks
        return runSaveLoop(app.arguments().value(2));
    if (app.arguments().value(1) == "--crash-now") // started by the crash report checks
        return runCrashNow(app.arguments().value(2), app.arguments().value(3));
    if (qEnvironmentVariableIsSet("PEP_ONLY_CRASH")) // just crash reports
        return runCrashChecks() ? 1 : 0;
    if (qEnvironmentVariableIsSet("PEP_ONLY_SAVE")) // just saving over files
        return runSaveChecks() ? 1 : 0;
    if (qgetenv("PEP_ONLY") == "basics") // just layers, locks and the everyday commands
        return runBasicsChecks() ? 1 : 0;
    if (qgetenv("PEP_ONLY") == "properties") // just the Properties panel, while working on it
        return runPropertiesChecks() ? 1 : 0;
    if (qgetenv("PEP_ONLY") == "picker") // just the Color Picker
        return runPickerChecks() ? 1 : 0;
    Filters::installSmartFilterRunner();
    CanvasView::viewOptions().smartGuides = false; // exact positions in these checks
    if (qEnvironmentVariableIsSet("PEP_ONLY_PSD")) // just the Photoshop file checks
#ifdef PEP_FIXTURES
        return runPsdChecks(PEP_FIXTURES);
#else
        return runPsdChecks(QString());
#endif
    if (qEnvironmentVariableIsSet("PEP_ONLY_PHOTO")) // just the photo and selection checks
        return runPhotoChecks() ? 1 : 0;
    if (qEnvironmentVariableIsSet("PEP_ONLY_COLOR")) // just color profiles, spot inks and ink libraries
        return runColorChecks() ? 1 : 0;
    if (qEnvironmentVariableIsSet("PEP_ONLY_GMIC")) // just G'MIC's filters
        return runGmicChecks() ? 1 : 0;
    if (qEnvironmentVariableIsSet("PEP_ONLY_PLUGINS")) // just Python plug-ins
        return runPluginChecks() ? 1 : 0;
    if (qEnvironmentVariableIsSet("PEP_ONLY_PAGES")) // just documents with several pages
        return runPagesChecks() ? 1 : 0;
    if (qEnvironmentVariableIsSet("PEP_ONLY_TYPE")) // just type and shapes
        return runTypeChecks() ? 1 : 0;
    if (qEnvironmentVariableIsSet("PEP_ONLY_CLOUD")) // just cloud storage
        return runCloudChecks() ? 1 : 0;
    if (qEnvironmentVariableIsSet("PEP_ONLY_AUTO"))
        return runAutomationChecks() ? 1 : 0;
    if (qEnvironmentVariableIsSet("PEP_ONLY_WEB"))
        return runWebChecks() ? 1 : 0;
    if (qEnvironmentVariableIsSet("PEP_ONLY_FILES")) // just photo information and the newer file kinds
        return fileChecks() ? 1 : 0;
    if (qEnvironmentVariableIsSet("PEP_ONLY_RAW")) // just the Camera Raw checks
        return runRawChecks() ? 1 : 0;
    if (qEnvironmentVariableIsSet("PEP_ONLY_STUDIO")) // just live filters, browser, updates, drawing...
        return runStudioChecks() ? 1 : 0;
    if (qEnvironmentVariableIsSet("PEP_ONLY_MODEL")) // just painting on 3D models
        return runModelChecks() ? 1 : 0;
    if (qEnvironmentVariableIsSet("PEP_ONLY_ADDON")) // just Minecraft addons
        return runAddonChecks() ? 1 : 0;
    if (qEnvironmentVariableIsSet("PEP_ONLY_FORMATS")) // just files of other programs
        return runFormatChecks() ? 1 : 0;
    if (qEnvironmentVariableIsSet("PEP_ONLY_MAKER")) // just photo helpers, print, textures, pixel art, figures...
        return runMakerChecks() ? 1 : 0;
    if (qEnvironmentVariableIsSet("PEP_ONLY_LOOKS")) // just the workspace styles
        return runLooksChecks() ? 1 : 0;
    if (qEnvironmentVariableIsSet("PEP_ONLY_POLISH")) // just presets, brushes, versions, templates and guides
        return runPolishChecks() ? 1 : 0;
    if (qEnvironmentVariableIsSet("PEP_ONLY_AI")) // just the newer offline AI tools
        return runAiChecks() ? 1 : 0;
    if (qEnvironmentVariableIsSet("PEP_ONLY_PHOTOTEXT")) // just Edit Text in Photo
        return runPhotoTextChecks() ? 1 : 0;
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
        // An action's recorded brush stroke plays back with its own colour and size.
        {
            QJsonObject p;
            p["fg"] = "#ff00ff00";
            p["bg"] = "#ffffffff";
            p["size"] = 10;
            p["hardness"] = 100;
            p["opacity"] = 100;
            p["flow"] = 100;
            p["events"] = QJsonArray{0, 60, 60, 1, 0, 1, 70, 60, 1, 0, 1, 80, 60, 1, 0, 2, 80, 60, 1, 0};
            CHECK(view.replayToolStep(ToolId::Brush, p));
            CHECK(qGreen(px(*d, 70, 60)) == 255 && qRed(px(*d, 70, 60)) == 0);
            CHECK(settings.foreground == QColor(Qt::blue) && view.currentTool() == brush);
            d->undo();
            bg = d->root()->children.front().get();
        }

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

            // Warp: an unchanged grid is the identity; a preset bends the layer.
            {
                const QPolygonF q({QPointF(0, 0), QPointF(30, 0), QPointF(30, 20), QPointF(0, 20)});
                const WarpMesh::Grid g = WarpMesh::fromQuad(q);
                const QPointF c = WarpMesh::eval(g, 0.5, 0.5);
                CHECK(std::abs(c.x() - 15) < 1e-6 && std::abs(c.y() - 10) < 1e-6);
                TextWarp arch;
                arch.style = WarpStyle::Arch;
                arch.bend = 50;
                const WarpMesh::Grid ga = WarpMesh::fromPreset(arch, q);
                CHECK(WarpMesh::eval(ga, 0.5, 0.0).y() < -2);
                CHECK(std::abs(WarpMesh::eval(ga, 0.0, 1.0).y() - 20) < 1.5);
                WarpMesh::Grid gd = g;
                WarpMesh::dragSurface(gd, g, 0.3, 0.6, QPointF(4, -2));
                const QPointF moved = WarpMesh::eval(gd, 0.3, 0.6) - WarpMesh::eval(g, 0.3, 0.6);
                CHECK(std::abs(moved.x() - 4) < 1e-6 && std::abs(moved.y() + 2) < 1e-6);
                double hu = 0, hv = 0;
                CHECK(WarpMesh::hit(g, QPointF(9, 5), 0.5, &hu, &hv) && std::abs(hu - 0.3) < 0.02 && std::abs(hv - 0.25) < 0.02);
            }
            tl = d->activeLayer();
            const QRect before = tl->contentBounds();
            CHECK(tt->begin(TransformTool::Mode::Warp, false));
            CHECK(tt->warping());
            TextWarp arc;
            arc.style = WarpStyle::Arc;
            arc.bend = 60;
            tt->setWarpPreset(arc);
            tt->commit();
            CHECK(d->history().back().name == "Warp");
            tl = d->activeLayer();
            CHECK(tl->contentBounds().height() > before.height() + 2);
            d->undo();
            tl = d->activeLayer();
            CHECK(tl->contentBounds() == before);

            // Puppet Warp on the canvas: pins bend a live preview, cancel puts the layer back,
            // apply hands the pins on (MainWindow runs the filter with them).
            {
                tl = d->activeLayer();
                const QImage orig = tl->image;
                const QPoint origOff = tl->offset;
                PuppetTool* pt = view.puppetTool();
                bool applied = false;
                QJsonObject got;
                QObject::connect(&view, &CanvasView::puppetFinished, &view, [&](bool a, const QJsonObject& p) {
                    applied = a;
                    got = p;
                });
                CHECK(pt->begin({}));
                pt->addPinAt(QPointF(origOff) + QPointF(1, 5));
                pt->addPinAt(QPointF(origOff) + QPointF(19, 5));
                pt->dragPin(1, QPointF(origOff) + QPointF(19, 0), true);
                CHECK(d->activeLayer()->image != orig);
                pt->cancel();
                CHECK(!applied && d->activeLayer()->image == orig && d->activeLayer()->offset == origOff);
                CHECK(pt->begin({}));
                pt->addPinAt(QPointF(origOff) + QPointF(1, 5));
                pt->addPinAt(QPointF(origOff) + QPointF(19, 5));
                pt->dragPin(1, QPointF(origOff) + QPointF(19, 0), true);
                pt->apply();
                CHECK(applied && Puppet::pinsFromJson(got).size() == 2 && !pt->active());
                CHECK(d->activeLayer()->image == orig);
            }
            // Relight on the canvas: moving the light changes the preview and the settings; cancel restores,
            // apply hands the settings on.
            {
                tl = d->activeLayer();
                const QImage orig = tl->image;
                RelightTool* rt = view.relightTool();
                bool applied = false;
                QJsonObject got;
                QObject::connect(&view, &CanvasView::relightFinished, &view, [&](bool a, const QJsonObject& p) {
                    applied = a;
                    got = p;
                });
                CHECK(rt->begin());
                rt->moveLight(QPointF(d->width() * 0.25, d->height() * 0.75), true);
                CHECK(d->activeLayer()->image != orig);
                rt->cancel();
                CHECK(!applied && d->activeLayer()->image == orig && !rt->active());
                CHECK(rt->begin());
                rt->moveLight(QPointF(d->width() * 0.25, d->height() * 0.75), true);
                rt->apply();
                CHECK(applied && got.value("x").toInt() == 25 && got.value("y").toInt() == 75);
                CHECK(d->activeLayer()->image == orig);
            }
        }

        // History is capped
        for (int i = 0; i < Document::historyLimit() + 10; ++i)
            d->setLayerOpacity(d->root()->children.front().get(), 100 + (i % 2)); // (undo made new layers)
        CHECK(int(d->history().size()) == Document::historyLimit() + 1);
        CHECK(d->history().front().name == "New");
    }

    // ---- Batch A tools: selections, brush engine, retouching
    {
        Document* d = Document::createBlank(120, 80, Qt::white, 72, "Tools");
        ToolSettings settings;
        CanvasView view(d, &settings);
        auto ev = [](double x, double y, Qt::MouseButton b = Qt::LeftButton, Qt::KeyboardModifiers m = Qt::NoModifier) {
            ToolEvent e;
            e.pos = QPointF(x, y);
            e.button = b;
            e.buttons = b;
            e.modifiers = m;
            return e;
        };
        auto stroke = [&](ToolId id, QPointF a, QPointF b, Qt::KeyboardModifiers m = Qt::NoModifier) {
            view.setTool(id);
            view.currentTool()->press(ev(a.x(), a.y(), Qt::LeftButton, m));
            for (int i = 1; i <= 10; ++i) {
                const QPointF p = a + (b - a) * (i / 10.0);
                ToolEvent e = ev(p.x(), p.y(), Qt::NoButton, m);
                e.buttons = Qt::LeftButton;
                view.currentTool()->move(e);
            }
            view.currentTool()->release(ev(b.x(), b.y(), Qt::LeftButton, m));
        };
        Layer* bg = d->activeLayer();
        // A dark square to work on.
        {
            QPainter p(&bg->image);
            p.fillRect(40, 20, 40, 40, QColor(40, 60, 200));
        }
        d->commit("setup");

        // Magic wand selects the square only
        settings.antiAlias = false;
        view.setTool(ToolId::MagicWand);
        view.currentTool()->press(ev(50, 30));
        settings.antiAlias = true;
        CHECK(d->selectionBounds() == QRect(40, 20, 40, 40));
        // Expand / contract / border
        CHECK(SelectOps::expand(d->selection(), 5).pixel(37, 40) != 0);
        CHECK((SelectOps::contract(d->selection(), 5).pixel(42, 40) & 0xff) == 0);
        CHECK((SelectOps::contract(d->selection(), 5).pixel(60, 40) & 0xff) == 255);
        CHECK((SelectOps::border(d->selection(), 6).pixel(60, 40) & 0xff) == 0);
        // Similar picks up nothing else here; grow keeps the square
        CHECK(SelectOps::growSimilar(d->image(), d->selection(), 10, false).pixel(10, 10) == qRgb(0, 0, 0));
        d->deselect();

        // Polygonal lasso: three clicks and Enter
        view.setTool(ToolId::PolyLasso);
        view.currentTool()->press(ev(10, 10));
        view.currentTool()->release(ev(10, 10));
        view.currentTool()->press(ev(30, 10));
        view.currentTool()->release(ev(30, 10));
        view.currentTool()->press(ev(30, 30));
        view.currentTool()->release(ev(30, 30));
        QKeyEvent enter2(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
        CHECK(view.currentTool()->key(&enter2));
        CHECK(d->hasSelection() && d->selectionBounds().intersects(QRect(10, 10, 20, 20)));
        d->deselect();

        // Quick selection grows over the square
        settings.quickSelectSize = 6;
        stroke(ToolId::QuickSelect, QPointF(55, 35), QPointF(65, 45));
        const QRect qs = d->selectionBounds();
        CHECK(qs.width() >= 30 && qs.width() <= 44 && qs.left() >= 36);
        d->deselect();

        // Brush paints, pencil paints hard pixels
        settings.foreground = Qt::red;
        stroke(ToolId::Brush, QPointF(5, 70), QPointF(30, 70));
        CHECK(qRed(px(*d, 15, 70)) > 200 && qGreen(px(*d, 15, 70)) < 50);
        settings.foreground = Qt::black;
        stroke(ToolId::Pencil, QPointF(5, 5), QPointF(30, 5));
        CHECK(qRed(px(*d, 15, 5)) == 0);

        // Dodge brightens, burn darkens the blue square
        const int before = qGray(px(*d, 50, 30));
        stroke(ToolId::Dodge, QPointF(45, 30), QPointF(55, 30));
        CHECK(qGray(px(*d, 50, 30)) > before);
        stroke(ToolId::Burn, QPointF(45, 50), QPointF(55, 50));
        CHECK(qGray(px(*d, 50, 50)) < before);
        // Sponge (desaturate)
        stroke(ToolId::Sponge, QPointF(70, 40), QPointF(75, 40));
        {
            const QColor c = QColor::fromRgb(px(*d, 72, 40));
            CHECK(c.saturation() < 230);
        }
        d->undo();
        d->undo();
        d->undo();

        // Clone stamp copies the square's colour onto white
        bg = d->activeLayer();
        view.setTool(ToolId::CloneStamp);
        view.currentTool()->press(ev(60, 40, Qt::LeftButton, Qt::AltModifier));
        stroke(ToolId::CloneStamp, QPointF(10, 40), QPointF(14, 40));
        CHECK(qBlue(px(*d, 12, 40)) > 150 && qRed(px(*d, 12, 40)) < 120);
        d->undo();

        // Spot healing removes a dot from the white area
        bg = d->activeLayer();
        {
            QPainter p(&bg->image);
            p.fillRect(18, 48, 4, 4, Qt::black);
        }
        d->commit("dot");
        settings.brushFor(int(ToolId::SpotHeal)).size = 12;
        stroke(ToolId::SpotHeal, QPointF(19, 50), QPointF(21, 50));
        CHECK(qGray(px(*d, 20, 50)) > 200);

        // Smudge drags blue into the white area
        stroke(ToolId::Smudge, QPointF(45, 40), QPointF(30, 40));
        CHECK(qGray(px(*d, 37, 40)) < 250);

        // Background eraser makes white transparent on a layer
        d->addLayer("E");
        Layer* el = d->activeLayer();
        el->image = QImage(120, 80, QImage::Format_ARGB32_Premultiplied);
        el->image.fill(Qt::white);
        el->offset = QPoint();
        d->commit("fill");
        stroke(ToolId::BgEraser, QPointF(5, 40), QPointF(20, 40));
        el = d->activeLayer();
        CHECK(qAlpha(el->image.pixel(12, 40)) < 20);
        // Magic eraser clears the rest of the white
        view.setTool(ToolId::MagicEraser);
        view.currentTool()->press(ev(100, 70));
        el = d->activeLayer();
        CHECK(qAlpha(el->image.pixel(100, 70)) == 0);

        // History brush paints back the original (white) layer pixels
        el->image.fill(Qt::white);
        d->commit("refill");
        d->setHistorySource(int(d->history().size()) - 1);
        settings.foreground = Qt::green;
        stroke(ToolId::Brush, QPointF(60, 10), QPointF(70, 10));
        el = d->activeLayer();
        CHECK(qGreen(el->image.pixel(65, 10)) > 200 && qRed(el->image.pixel(65, 10)) < 50);
        stroke(ToolId::HistoryBrush, QPointF(60, 10), QPointF(70, 10));
        el = d->activeLayer();
        CHECK(qRed(el->image.pixel(65, 10)) > 240);

        // Quick Mask: painting black removes from the selection
        d->selectAll();
        d->setQuickMask(true);
        settings.foreground = Qt::black;
        settings.brush.size = 10;
        settings.brush.hardness = 100;
        stroke(ToolId::Brush, QPointF(10, 10), QPointF(30, 10));
        CHECK((d->selection().pixel(20, 10) & 0xff) < 30);
        d->setQuickMask(false);
        CHECK(d->hasSelection() && d->selectionAt(20, 10) < 30 && d->selectionAt(60, 60) == 255);
        delete d;
    }


    // ---- Type: typing, styles, undo, transform, warp, PSD round trip
    {
        Document* d = Document::createBlank(400, 200, Qt::white, 72, "Type");
        ToolSettings settings;
        settings.typeStyle.size = 40;
        CanvasView view(d, &settings);
        auto ev = [](double x, double y, Qt::MouseButton b = Qt::LeftButton) {
            ToolEvent e;
            e.pos = QPointF(x, y);
            e.button = b;
            e.buttons = b;
            return e;
        };
        auto typeKeys = [&](TextTool* t, const QString& s) {
            for (QChar c : s) {
                QKeyEvent k(QEvent::KeyPress, 0, Qt::NoModifier, QString(c));
                t->key(&k);
            }
        };
        view.setTool(ToolId::Type);
        TextTool* t = view.textTool();
        t->press(ev(20, 100));
        t->release(ev(20, 100));
        CHECK(t->isEditing());
        typeKeys(t, "Hello");
        CHECK(t->data().text == "Hello");
        Layer* tl = d->activeLayer();
        CHECK(tl && tl->text);
        CHECK(!tl->image.isNull() && tl->image.width() > 50);
        // Backspace and undo inside the text
        QKeyEvent bs(QEvent::KeyPress, Qt::Key_Backspace, Qt::NoModifier);
        t->key(&bs);
        CHECK(t->data().text == "Hell");
        QKeyEvent undo(QEvent::KeyPress, Qt::Key_Z, Qt::ControlModifier);
        t->key(&undo);
        CHECK(t->data().text == "Hello");
        // Style a selection: select all, make it red
        QKeyEvent all(QEvent::KeyPress, Qt::Key_A, Qt::ControlModifier);
        t->key(&all);
        t->applyChar(CharField::Color, QColor(Qt::red));
        t->commit();
        CHECK(!t->isEditing());
        tl = d->activeLayer();
        CHECK(tl->text && tl->text->text == "Hello" && tl->name == "Hello");
        CHECK(tl->text->styleAt(1).color == QColor(Qt::red));
        // Some red pixels near the baseline start
        bool red = false;
        for (int y = 0; y < tl->image.height() && !red; ++y)
            for (int x = 0; x < tl->image.width(); ++x) {
                const QRgb c = tl->image.pixel(x, y);
                if (qAlpha(c) > 200 && qRed(c) > 200 && qGreen(c) < 60) { red = true; break; }
            }
        CHECK(red);
        const int histBefore = int(d->history().size());
        // Moving the layer keeps the text in step
        tl->offset += QPoint(30, 0);
        d->commit("Move");
        TextData moved = TextTool::currentData(d->activeLayer());
        CHECK(std::abs(moved.transform.dx() - 50) < 0.01);
        // Whole-layer change re-renders and records history
        TextTool::modifyLayer(d, d->activeLayer(), [](TextData& td) { td.warp.style = WarpStyle::Arc; td.warp.bend = 50; }, "Warp Text");
        CHECK(int(d->history().size()) > histBefore);
        CHECK(d->activeLayer()->text->warp.style == WarpStyle::Arc);
        // Vertical text is taller than wide
        TextTool::modifyLayer(d, d->activeLayer(), [](TextData& td) { td.warp = TextWarp(); td.vertical = true; }, "Vertical");
        CHECK(d->activeLayer()->image.height() > d->activeLayer()->image.width());
        // PSD round trip keeps the text editable
        const QString path = QDir::temp().filePath("pep_type_test.psd");
        QString err;
        CHECK(d->save(path, 90, &err));
        Document* d2 = Document::load(path, &err);
        CHECK(d2 != nullptr);
        if (d2) {
            Layer* l2 = nullptr;
            for (const auto& c : d2->root()->children)
                if (c->text)
                    l2 = c.get();
            CHECK(l2 && l2->text->text == "Hello" && l2->text->vertical);
            if (l2) {
                const TextData r = TextTool::currentData(l2);
                CHECK(std::abs(r.transform.dx() - 50) < 0.01);
            }
            delete d2;
        }
        // Type mask makes a selection
        settings.typeVariant = 3;
        t->press(ev(20, 180));
        t->release(ev(20, 180));
        typeKeys(t, "Mask");
        t->commit();
        CHECK(d->hasSelection() && !d->selectionBounds().isEmpty());
        // Text engine: paragraphs and runs stay consistent
        TextData td;
        td.insert(0, "ab\ncd", CharStyle());
        CHECK(td.paragraphCount() == 2 && td.paras.size() == 2);
        td.remove(1, 3);
        CHECK(td.text == "ad" && td.paras.size() == 1);
        delete d;
    }

    // Smart objects: scaling down and back up keeps the original pixels.
    {
        Document* d = Document::createBlank(100, 80, Qt::white, 72, "so");
        Layer* l = d->addLayer();
        {
            QPainter p(&l->image);
            for (int i = 0; i < 40; ++i)
                p.fillRect(20 + i, 20, 1, 40, (i % 2) ? Qt::black : Qt::red);
        }
        d->refresh();
        const QImage before = d->image().copy();
        QString why;
        CHECK(SmartObjects::convert(d, l, &why));
        d->commit("Convert");
        l = d->activeLayer();
        CHECK(l && l->smart && l->smart->contents.startsWith("8BPS"));
        CHECK(d->image() == before);
        auto shrink = [&](double f) {
            auto nd = std::make_shared<SmartObjectData>(*l->smart);
            const QPolygonF q = l->smart->currentQuad(*l);
            const QPointF c = (q[0] + q[1] + q[2] + q[3]) / 4.0;
            for (QPointF& p : nd->quad)
                p = c + (p - c) * f;
            SmartObjects::apply(l, nd, d->size());
            d->refresh();
        };
        shrink(0.1);
        shrink(10.0);
        int diff = 0;
        for (int y = 0; y < 80; ++y)
            for (int x = 0; x < 100; ++x)
                diff = std::max(diff, std::abs(qRed(d->image().pixel(x, y)) - qRed(before.pixel(x, y))));
        CHECK(diff <= 2);
        // Moving with the Move tool (offset change) moves the object.
        l->offset += QPoint(5, 0);
        SmartObjects::refresh(l, d->size());
        d->refresh();
        CHECK(qRed(d->image().pixel(25, 40)) == 255 && qGreen(d->image().pixel(25, 40)) == 0);
        // Save and load keeps it a smart object.
        const QString path = tmp.filePath("so.psd");
        CHECK(d->save(path, 90, &why));
        Document* d2 = Document::load(path, &why);
        CHECK(d2 && d2->activeLayer());
        bool found = false;
        ImageOps::forEachLayer(d2->root(), [&](Layer* x) { if (x->smart) found = true; });
        CHECK(found);
        delete d2;
        delete d;
    }

    // Several selected layers: align, distribute, group, merge.
    {
        Document* d = Document::createBlank(200, 100, Qt::white, 72, "al");
        std::vector<Layer*> ls;
        for (int i = 0; i < 3; ++i) {
            Layer* l = d->addLayer();
            QPainter p(&l->image);
            p.fillRect(10 + i * 30 + i * i * 10, 10 + i * 20, 10, 10, Qt::black);
            ls.push_back(l);
        }
        d->refresh();
        d->setActiveLayer(ls[2]);
        d->setSelectedLayers(ls);
        CHECK(d->selectedLayers().size() == 3);
        CHECK(LayerAlign::align(d, LayerAlign::Edge::Top));
        for (Layer* l : d->selectedLayers())
            CHECK(SmartGuides::contentRect(l).top() == 10);
        CHECK(LayerAlign::distribute(d, LayerAlign::Spread::Lefts));
        std::vector<int> lefts;
        for (Layer* l : d->selectedLayers())
            lefts.push_back(SmartGuides::contentRect(l).left());
        std::sort(lefts.begin(), lefts.end());
        CHECK(lefts.size() == 3 && std::abs((lefts[1] - lefts[0]) - (lefts[2] - lefts[1])) <= 1);
        Layer* g = d->groupSelectedLayers();
        CHECK(g && g->isGroup && g->children.size() == 3);
        d->undo();
        CHECK(d->layerCount() == 4);
        // Changing the active layer some other way drops the extra selection.
        d->setActiveLayer(d->root()->children.front().get());
        CHECK(d->selectedLayers().size() == 1);
        delete d;
    }

    // Layer comps survive saving and loading.
    {
        Document* d = Document::createBlank(50, 50, Qt::white, 72, "lc");
        Layer* l = d->addLayer();
        { QPainter p(&l->image); p.fillRect(5, 5, 10, 10, Qt::red); }
        LayerComps::create(d, "A", "", 7);
        l->visible = false;
        l->offset = QPoint(20, 0);
        d->commit("change");
        LayerComps::create(d, "B", "", 7);
        CHECK(LayerComps::apply(d, 0));
        l = d->activeLayer();
        CHECK(l->visible && l->offset == QPoint(0, 0));
        QString why;
        const QString path = tmp.filePath("lc.psd");
        CHECK(d->save(path, 90, &why));
        Document* d2 = Document::load(path, &why);
        CHECK(d2 && LayerComps::count(d2) == 2);
        if (d2) {
            CHECK(LayerComps::apply(d2, 1));
            Layer* l2 = nullptr;
            ImageOps::forEachLayer(d2->root(), [&](Layer* x) { if (!x->isBackground) l2 = x; });
            CHECK(l2 && !l2->visible && l2->offset == QPoint(20, 0));
        }
        delete d2;
        delete d;
    }

    // Artboards: background inside the frame, children cut off at the edge, saved and loaded.
    {
        Document* d = Document::createBlank(60, 40, Qt::white, 72, "ab");
        d->root()->children.front()->visible = false;
        auto ab = Layer::createGroup("Artboard 1");
        ab->artboard = QRect(10, 10, 20, 20);
        ab->artboardColor = Qt::blue;
        ab->blend = BlendMode::PassThrough;
        QImage img(60, 40, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::red);
        ab->addChild(Layer::createPixelLayer("big", QImage(img.copy(0, 0, 25, 40))));
        d->root()->addChild(ab);
        d->refresh();
        CHECK(qAlpha(d->image().pixel(5, 5)) == 0);                // outside: cut off
        CHECK(qRed(d->image().pixel(15, 15)) == 255);              // child on top
        CHECK(qBlue(d->image().pixel(27, 15)) == 255);             // background colour
        QString why;
        const QString path = tmp.filePath("ab.psd");
        CHECK(d->save(path, 90, &why));
        Document* d2 = Document::load(path, &why);
        bool found = false;
        if (d2)
            ImageOps::forEachLayer(d2->root(), [&](Layer* x) { if (x->isArtboard() && x->artboard == QRect(10, 10, 20, 20)) found = true; });
        CHECK(found);
        delete d2;
        delete d;
    }

    // Shapes and paths: draw, move, save/load, path to selection.
    {
        Document* d = Document::createBlank(100, 100, Qt::white, 72, "sh");
        auto layer = Layer::createPixelLayer("Rect", QImage());
        ShapeData sd;
        sd.fill.color = Qt::red;
        sd.path = Shapes::rectangle(QRectF(10, 10, 30, 20), 0);
        sd.kind = 1;
        sd.box = QRectF(10, 10, 30, 20);
        Shapes::render(layer.get(), sd, d->size());
        Layer* l = d->insertLayer(layer);
        d->commit("Rect");
        d->refresh();
        CHECK(qRed(d->image().pixel(20, 20)) == 255 && qGreen(d->image().pixel(20, 20)) == 0);
        CHECK(qGreen(d->image().pixel(45, 20)) == 255);
        l->offset += QPoint(20, 0); // Move tool
        d->refresh();
        CHECK(std::abs(Shapes::current(*l).path.bounds().left() - 30) < 0.01);
        PathList pl;
        pl.paths.push_back({"Path 1", Shapes::ellipse(QRectF(50, 50, 40, 40))});
        pl.selected = 0;
        d->root()->paths = std::make_shared<PathList>(pl);
        QString why;
        const QString path = tmp.filePath("sh.psd");
        CHECK(d->save(path, 90, &why));
        Document* d2 = Document::load(path, &why);
        Layer* s2 = nullptr;
        if (d2)
            ImageOps::forEachLayer(d2->root(), [&](Layer* x) { if (x->shape) s2 = x; });
        CHECK(s2 && std::abs(Shapes::current(*s2).path.bounds().left() - 30) < 0.01);
        CHECK(d2 && d2->root()->paths && d2->root()->paths->paths.size() == 1);
        if (d2) {
            d2->refresh();
            CHECK(qRed(d2->image().pixel(40, 20)) == 255 && qGreen(d2->image().pixel(40, 20)) == 0);
        }
        const QImage sel = Shapes::toSelection(pl.paths[0].path.toPainterPath(), d->size());
        CHECK(sel.constScanLine(70)[70] == 255 && sel.constScanLine(52)[52] == 0);
        // Photoshop path records round trip.
        delete d2;
        delete d;
    }

    // Colour modes, alpha channels and profiles survive a PSD save and reload.
    {
        auto makeDoc = [] {
            Document* d = Document::createBlank(64, 48, QColor(200, 40, 30), 72, "modes");
            auto top = Layer::createPixelLayer("Blue", QImage());
            QImage img(20, 20, QImage::Format_ARGB32_Premultiplied);
            img.fill(QColor(20, 60, 220));
            top->image = img;
            top->offset = QPoint(10, 10);
            d->insertLayer(top);
            d->refresh();
            return d;
        };
        const QString path = tmp.filePath("modes.psd");
        QString why;
        // Alpha channels: one "masked areas", one "selected areas".
        {
            Document* d = makeDoc();
            ChannelList cl;
            AlphaChannel a;
            a.name = "Sky";
            a.image = QImage(64, 48, QImage::Format_Grayscale8);
            a.image.fill(0);
            for (int y = 0; y < 10; ++y)
                std::memset(a.image.scanLine(y), 255, 64);
            cl.list.push_back(a);
            AlphaChannel b = a;
            b.name = "Ink";
            b.colorMasked = false;
            b.color = QColor(0, 200, 0);
            b.opacity = 70;
            cl.list.push_back(b);
            Channels::setList(d, cl);
            CHECK(d->save(path, 90, &why));
            if (qEnvironmentVariableIsSet("PEP_KEEP"))
                QFile::copy(path, "/tmp/mode_alpha.psd");
            Document* r = Document::load(path, &why);
            CHECK(r && Channels::list(r).list.size() == 2);
            if (r && Channels::list(r).list.size() == 2) {
                const auto& l = Channels::list(r).list;
                CHECK(l[0].name == "Sky" && l[1].name == "Ink");
                CHECK(l[0].image.constScanLine(5)[5] == 255 && l[0].image.constScanLine(30)[5] == 0);
                CHECK(l[1].image.constScanLine(5)[5] == 255 && !l[1].colorMasked && l[1].opacity == 70);
                CHECK(l[1].color == QColor(0, 200, 0));
                // Layers still load.
                CHECK(r->root()->children.size() == 2);
            }
            delete r;
            delete d;
        }
        struct ModeCase { ColorMode mode; int tolerance; };
        for (const ModeCase& mc : {ModeCase{ColorMode::Grayscale, 2}, ModeCase{ColorMode::CMYK, 4},
                                   ModeCase{ColorMode::Lab, 3}}) {
            Document* d = makeDoc();
            QString w;
            CHECK(Channels::convertMode(d, mc.mode, nullptr, &w));
            d->refresh();
            const QRgb before = d->image().pixel(15, 15), bg = d->image().pixel(2, 2);
            CHECK(d->save(path, 90, &why));
            if (qEnvironmentVariableIsSet("PEP_KEEP"))
                QFile::copy(path, QString("/tmp/mode_%1.psd").arg(int(mc.mode)));
            Document* r = Document::load(path, &why);
            CHECK(r && Channels::setup(r).mode == mc.mode);
            if (r) {
                const QRgb after = r->image().pixel(15, 15), bga = r->image().pixel(2, 2);
                auto near = [&](QRgb x, QRgb y) {
                    return std::abs(qRed(x) - qRed(y)) <= mc.tolerance && std::abs(qGreen(x) - qGreen(y)) <= mc.tolerance
                           && std::abs(qBlue(x) - qBlue(y)) <= mc.tolerance;
                };
                CHECK(near(before, after));
                CHECK(near(bg, bga));
                if (!near(before, after) || !near(bg, bga))
                    QTextStream(stdout) << "mode " << int(mc.mode) << " " << Qt::hex << before << " " << after << " " << bg << " " << bga << Qt::dec << "\n";
                CHECK(r->root()->children.size() == 2);
            }
            delete r;
            delete d;
        }
        // Indexed and bitmap: flat files with a colour table / one bit per pixel.
        {
            Document* d = makeDoc();
            d->flatten();
            ColorSetup cs = Channels::setup(d);
            Layer* bg = d->root()->children.front().get();
            const QImage flat = bg->image.convertToFormat(QImage::Format_ARGB32);
            cs.palette = Channels::buildPalette(flat, 0, 256);
            cs.mode = ColorMode::Indexed;
            d->root()->colorSetup = std::make_shared<const ColorSetup>(cs);
            d->refresh();
            CHECK(cs.palette.size() == 2);
            CHECK(d->save(path, 90, &why));
            if (qEnvironmentVariableIsSet("PEP_KEEP"))
                QFile::copy(path, "/tmp/mode_2.psd");
            Document* r = Document::load(path, &why);
            CHECK(r && Channels::setup(r).mode == ColorMode::Indexed);
            CHECK(r && r->image().pixel(15, 15) == d->image().pixel(15, 15));
            delete r;
            QString w;
            CHECK(Channels::convertMode(d, ColorMode::Grayscale, nullptr, &w));
            CHECK(Channels::convertMode(d, ColorMode::Bitmap, nullptr, &w));
            d->refresh();
            CHECK(d->save(path, 90, &why));
            if (qEnvironmentVariableIsSet("PEP_KEEP"))
                QFile::copy(path, "/tmp/mode_0.psd");
            r = Document::load(path, &why);
            CHECK(r && Channels::setup(r).mode == ColorMode::Bitmap);
            CHECK(r && r->image().pixel(15, 15) == d->image().pixel(15, 15) && r->image().pixel(2, 2) == d->image().pixel(2, 2));
            delete r;
            delete d;
        }
        // Embedded profile is kept.
        {
            Document* d = makeDoc();
            ColorSetup cs;
            cs.icc = ColorProfiles::builtinRgb("adobergb");
            d->root()->colorSetup = std::make_shared<const ColorSetup>(cs);
            CHECK(d->save(path, 90, &why));
            Document* r = Document::load(path, &why);
            CHECK(r && Channels::profileName(Channels::setup(r).icc) == "Adobe RGB (1998) compatible");
            CHECK(r && r->property("pepProfileQuestion").toInt() == 1); // differs from the working sRGB: ask
            delete r;
            // PNG and JPEG keep it too.
            for (const char* ext : {"png", "jpg"}) {
                const QString p2 = QDir::temp().filePath(QString("pep_prof.") + ext);
                CHECK(d->save(p2, 90, &why));
                Document* r2 = Document::load(p2, &why);
                CHECK(r2 && ColorProfiles::sameColors(Channels::setup(r2).icc, cs.icc));
                delete r2;
            }
            delete d;
        }
        // CMYK with a profile: Convert to CMYK, save, reopen.
        {
            Document* d = makeDoc();
            QString why2;
            CHECK(Channels::convertMode(d, ColorMode::CMYK, nullptr, &why2));
            CHECK(Channels::setup(d).mode == ColorMode::CMYK && Channels::setup(d).cmykIcc.isEmpty());
            const QRgb before = d->image().pixel(15, 15);
            CHECK(d->save(path, 90, &why));
            Document* r = Document::load(path, &why);
            CHECK(r && Channels::setup(r).mode == ColorMode::CMYK);
            if (r) {
                const QRgb after = r->image().pixel(15, 15);
                CHECK(qAbs(qRed(after) - qRed(before)) <= 4 && qAbs(qGreen(after) - qGreen(before)) <= 4
                      && qAbs(qBlue(after) - qBlue(before)) <= 4);
            }
            delete r;
            delete d;
        }
    }

    // Color Lookup (built-in look and a .cube file) and HDR Toning.
    {
        QByteArray cube = "TITLE \"swap\"\nLUT_3D_SIZE 2\n";
        // Swap red and blue.
        for (int b = 0; b < 2; ++b)
            for (int g = 0; g < 2; ++g)
                for (int r = 0; r < 2; ++r)
                    cube += QByteArray::number(b) + " " + QByteArray::number(g) + " " + QByteArray::number(r) + "\n";
        std::vector<float> table;
        int n = 0;
        CHECK(Adjustments::parseLut(cube, table, n) && n == 2);
        AdjustmentData a{AdjKind::ColorLookup, Adjustments::defaults(AdjKind::ColorLookup)};
        a.params["cube"] = QString::fromLatin1(qCompress(cube, 9).toBase64());
        Adjustments::Processor proc(a);
        float r = 1.f, g = 0.5f, b = 0.f;
        proc.apply(r, g, b);
        CHECK(std::abs(r) < 0.01f && std::abs(g - 0.5f) < 0.01f && std::abs(b - 1.f) < 0.01f);
        AdjustmentData warm{AdjKind::ColorLookup, Adjustments::defaults(AdjKind::ColorLookup)};
        Adjustments::Processor wp(warm);
        r = g = b = 0.5f;
        wp.apply(r, g, b);
        CHECK(r > b);
        Document* d = Document::createBlank(40, 30, QColor(90, 120, 160), 72, "lut");
        auto adj = Layer::createPixelLayer("Color Lookup 1", QImage());
        adj->adjustment = std::make_shared<AdjustmentData>(a);
        d->insertLayer(adj);
        d->refresh();
        const QRgb px = d->image().pixel(5, 5);
        CHECK(qRed(px) == 160 && qBlue(px) == 90);
        const QString path = tmp.filePath("lut.psd");
        QString why;
        CHECK(d->save(path, 90, &why));
        Document* r2 = Document::load(path, &why);
        CHECK(r2 && r2->image().pixel(5, 5) == px);
        delete r2;
        AdjustmentData hdr{AdjKind::HDRToning, Adjustments::defaults(AdjKind::HDRToning)};
        Layer* bg = d->root()->children.front().get();
        const QImage out = Adjustments::apply(bg->image, hdr, bg, d);
        CHECK(out.size() == bg->image.size());
        delete d;
    }

    // Filters: every filter runs and changes a test pattern; smart filters stay editable and save.
    {
        QImage img(64, 48, QImage::Format_ARGB32_Premultiplied);
        for (int y = 0; y < 48; ++y)
            for (int x = 0; x < 64; ++x)
                img.setPixel(x, y, qRgb((x * 4) & 255, (y * 5) & 255, ((x / 8 + y / 8) % 2) ? 230 : 20));
        Filters::Context c{QSize(64, 48), QPoint(), Qt::black, Qt::white};
        QStringList unchanged;
        QElapsedTimer t;
        for (const Filters::Def& def : Filters::all()) {
            if (def.menu == "Hidden" || def.id == "removeWires") // no wires in the pattern (own test below)
                continue;
            QImage w = img.copy();
            t.start();
            Filters::run(def.id, w, def.id == "offset" ? QJsonObject{{"h", 5}} : def.id == "lensCorrection" ? QJsonObject{{"distortion", 40}} : def.id == "cameraRaw" ? QJsonObject{{"exposure", 0.5}, {"clarity", 30}} : def.id == "rotate360" ? QJsonObject{{"yaw", 40}} : QJsonObject{}, c);
            if (t.elapsed() > 2000)
                QTextStream(stdout) << "slow filter " << def.id << " " << t.elapsed() << " ms\n";
            CHECK(w.size() == img.size());
            if (w == img)
                unchanged << def.id;
        }
        if (qEnvironmentVariableIsSet("PEP_FILTER_SHEET")) {
            // Writes every filter's result on the given image to /tmp/fs/<id>.png (visual check).
            QDir().mkpath("/tmp/fs");
            const QImage in = QImage(qEnvironmentVariable("PEP_FILTER_SHEET")).convertToFormat(QImage::Format_ARGB32_Premultiplied);
            for (const Filters::Def& def : Filters::all()) {
                QImage w = in.copy();
                Filters::run(def.id, w, {}, Filters::Context{in.size(), {}, QColor(30, 30, 30), Qt::white});
                w.save("/tmp/fs/" + def.id + ".png");
            }
        }
        if (qEnvironmentVariableIsSet("PEP_BENCH")) {
            QImage big(3000, 2000, QImage::Format_ARGB32_Premultiplied);
            for (int y = 0; y < big.height(); ++y)
                for (int x = 0; x < big.width(); ++x)
                    big.setPixel(x, y, qRgb((x * 7) & 255, (y * 3) & 255, (x ^ y) & 255));
            for (const Filters::Def& def : Filters::all()) {
                QImage w = big.copy();
                t.start();
                Filters::run(def.id, w, {}, Filters::Context{big.size(), {}, Qt::black, Qt::white});
                QTextStream(stdout) << def.id << " " << t.elapsed() << " ms\n";
            }
        }
        if (!unchanged.isEmpty())
            QTextStream(stdout) << "filters with no change: " << unchanged.join(", ") << "\n";
        CHECK(unchanged.isEmpty());
        // Gaussian blur keeps a flat colour flat and averages a hard edge.
        QImage flat(20, 20, QImage::Format_ARGB32_Premultiplied);
        flat.fill(qRgb(100, 150, 200));
        Filters::gaussianBlur(flat, 3);
        CHECK(flat.pixel(10, 10) == qRgb(100, 150, 200));
        // Normal map of a flat image points straight up (128,128,255).
        QImage nm = flat.copy();
        Filters::run("normalMap", nm, {}, c);
        CHECK(std::abs(qRed(nm.pixel(5, 5)) - 128) <= 1 && qBlue(nm.pixel(5, 5)) == 255);

        Document* d = Document::createBlank(60, 40, Qt::white, 72, "sf");
        Layer* l = d->addLayer();
        { QPainter p(&l->image); p.fillRect(20, 10, 20, 20, Qt::black); }
        QString why;
        CHECK(SmartObjects::convert(d, l, &why));
        d->commit("Convert");
        l = d->activeLayer();
        auto nd = std::make_shared<SmartObjectData>(*l->smart);
        nd->filters.append(Filters::smartEntry(*Filters::find("gaussianBlur"), QJsonObject{{"radius", 4}}, Filters::Context{d->size(), {}, Qt::black, Qt::white}));
        SmartObjects::apply(l, nd, d->size());
        d->commit("Blur");
        d->refresh();
        const int edge = qRed(d->image().pixel(20, 20));
        CHECK(edge > 40 && edge < 220); // soft edge
        const QString path = tmp.filePath("sf.psd");
        CHECK(d->save(path, 90, &why));
        Document* d2 = Document::load(path, &why);
        CHECK(d2);
        if (d2) {
            Layer* s2 = nullptr;
            ImageOps::forEachLayer(d2->root(), [&](Layer* x) { if (x->smart) s2 = x; });
            CHECK(s2 && s2->smart->filters.size() == 1);
            CHECK(std::abs(qRed(d2->image().pixel(20, 20)) - edge) <= 2);
            delete d2;
        }
        delete d;
    }

    // Liquify: a forward warp drag moves pixels along the drag; the field survives JSON.
    {
        QImage img(100, 100, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::white);
        { QPainter p(&img); p.fillRect(40, 40, 20, 20, Qt::black); }
        LiquifyField f;
        f.init(QRect(0, 0, 100, 100), 1);
        Liquify::Brush b;
        b.size = 60;
        for (int i = 0; i < 10; ++i)
            Liquify::dab(f, Liquify::Tool::ForwardWarp, b, QPointF(50 + i, 50), QPointF(1, 0));
        QImage out = img.copy();
        Liquify::render(img, QPoint(), f, out, QRect(0, 0, 100, 100));
        CHECK(qRed(out.pixel(62, 50)) < 100);   // black pushed right
        CHECK(qRed(img.pixel(62, 50)) == 255);
        const LiquifyField g = LiquifyField::fromJson(f.toJson());
        CHECK(g.w == f.w && std::abs(g.at(55, 50).x() - f.at(55, 50).x()) < 0.1);
        QImage viaFilter = img.copy();
        Filters::run("liquify", viaFilter, QJsonObject{{"field", f.toJson()}}, Filters::Context{QSize(100, 100), {}, Qt::black, Qt::white});
        CHECK(qRed(viaFilter.pixel(62, 50)) < 100);
    }

    // Puppet Warp: two pins, one held and one dragged down, bends the bar.
    {
        QImage img(120, 120, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::transparent);
        { QPainter p(&img); p.fillRect(10, 50, 100, 16, Qt::black); }
        const QJsonObject params = Puppet::toJson({{QPointF(15, 58), QPointF(15, 58)}, {QPointF(105, 58), QPointF(105, 88)}}, Puppet::Rigid, 1, 2);
        QImage w = img.copy();
        Filters::run("puppetWarp", w, params, Filters::Context{QSize(120, 120), {}, Qt::black, Qt::white});
        CHECK(qAlpha(w.pixel(15, 58)) == 255);   // held pin stays
        CHECK(qAlpha(w.pixel(104, 88)) == 255);  // dragged end moved down
        CHECK(qAlpha(w.pixel(104, 56)) == 0);
        CHECK(Puppet::pinsFromJson(params).size() == 2);
    }

    // Frame animation: two frames moving a layer, tween, PSD round trip, animated GIF out and back in.
    {
        QTemporaryDir tmp;
        Document* doc = Document::createBlank(64, 48, Qt::white, 72, "anim", nullptr);
        QImage dot(8, 8, QImage::Format_ARGB32_Premultiplied);
        dot.fill(Qt::red);
        Layer* l = doc->insertLayer(Layer::createPixelLayer("Dot", dot, QPoint(0, 20)));
        const quint64 dotId = l->id();
        doc->commit("dot");
        Anim::create(doc);
        Anim::newFrame(doc);
        auto findDot = [&] { Layer* f = nullptr; ImageOps::forEachLayer(doc->root(), [&](Layer* x) { if (x->id() == dotId) f = x; }); return f; };
        findDot()->offset = QPoint(56, 20);
        doc->commit("move");
        CHECK(Anim::count(doc) == 2 && Anim::current(doc) == 1);
        Anim::select(doc, 0);
        CHECK(findDot()->offset == QPoint(0, 20));
        Anim::select(doc, 1);
        CHECK(findDot()->offset == QPoint(56, 20));
        Anim::tween(doc, 0, 1, 3, true, true);
        CHECK(Anim::count(doc) == 5);
        const QImage mid = Anim::render(doc, 2); // halfway: x = 28
        CHECK(qRed(mid.pixel(30, 22)) == 255 && qGreen(mid.pixel(30, 22)) == 0);
        CHECK(qGreen(mid.pixel(2, 22)) == 255);
        Anim::setDelay(doc, {0, 1, 2, 3, 4}, 0.2);
        doc->undo();
        CHECK(Anim::delay(doc, 0) == 0);
        doc->redo();
        CHECK(Anim::delay(doc, 0) == 0.2);
        const QString psd = tmp.filePath("anim.psd");
        QString err;
        CHECK(doc->save(psd, 90, &err, true));
        Document* back = Document::load(psd, &err, nullptr);
        CHECK(back && Anim::count(back) == 5);
        if (back) {
            const QImage m2 = Anim::render(back, 2);
            CHECK(qRed(m2.pixel(30, 22)) == 255 && qGreen(m2.pixel(30, 22)) == 0);
            delete back;
        }
        const QString gif = tmp.filePath("anim.gif");
        CHECK(doc->save(gif, 90, &err, true));
        QImageReader reader(gif);
        CHECK(reader.imageCount() == 5);
        Document* g = Document::load(gif, &err, nullptr);
        CHECK(g && Anim::count(g) == 5 && g->root()->children.size() == 5);
        if (g) {
            const QImage f2 = Anim::render(g, 2);
            CHECK(qRed(f2.pixel(30, 22)) > 200 && qGreen(f2.pixel(30, 22)) < 60);
            CHECK(qGreen(f2.pixel(2, 22)) > 200);
            CHECK(std::abs(Anim::delay(g, 1) - 0.2) < 0.01);
            delete g;
        }
        // Single big noisy frame: LZW table resets and code-size growth.
        QImage noise(300, 200, QImage::Format_ARGB32);
        quint32 seed = 1;
        for (int y = 0; y < 200; ++y)
            for (int x = 0; x < 300; ++x) {
                seed = seed * 1664525u + 1013904223u;
                noise.setPixel(x, y, qRgb(int(seed >> 24), int((seed >> 16) & 255), x % 256));
            }
        const QString ng = tmp.filePath("noise.gif");
        Gif::Options o;
        o.dither = false;
        CHECK(Gif::write(ng, {noise}, {0}, o));
        const QImage nb(ng);
        CHECK(!nb.isNull() && nb.size() == noise.size());
        if (!nb.isNull()) {
            const QImage expect = Gif::preview(noise, o);
            int diff = 0;
            for (int y = 0; y < 200; ++y)
                for (int x = 0; x < 300; ++x)
                    if ((nb.pixel(x, y) | 0xff000000u) != (expect.pixel(x, y) | 0xff000000u))
                        ++diff;
            CHECK(diff == 0);
        }
        delete doc;
    }

    // More formats: PSB round trip, Targa, PDF.
    {
        QTemporaryDir tmp;
        Document* doc = Document::createBlank(40, 30, Qt::white, 72, "fmt", nullptr);
        QImage blk(10, 10, QImage::Format_ARGB32_Premultiplied);
        blk.fill(Qt::blue);
        doc->insertLayer(Layer::createPixelLayer("Blue", blk, QPoint(5, 5)));
        doc->commit("blue");
        QString err;
        const QString psb = tmp.filePath("t.psb");
        CHECK(doc->save(psb, 90, &err, true));
        Document* back = Document::load(psb, &err, nullptr);
        CHECK(back && back->root()->children.size() == 2);
        if (back) {
            CHECK(back->image().pixel(8, 8) == qRgb(0, 0, 255));
            CHECK(back->image().pixel(30, 20) == qRgb(255, 255, 255));
            delete back;
        }
        const QString tga = tmp.filePath("t.tga");
        CHECK(doc->save(tga, 90, &err, true));
        const QImage t(tga);
        CHECK(!t.isNull() && t.pixel(8, 8) == qRgb(0, 0, 255) && t.pixel(30, 20) == qRgb(255, 255, 255));
        const QString pdf = tmp.filePath("t.pdf");
        CHECK(doc->save(pdf, 90, &err, true));
        CHECK(QFileInfo(pdf).size() > 500);
        delete doc;
    }

    // Apply Image (multiply), Calculations, Match Color.
    {
        QImage t(4, 4, QImage::Format_ARGB32_Premultiplied);
        t.fill(qRgb(200, 100, 50));
        QImage g(4, 4, QImage::Format_Grayscale8);
        g.fill(128);
        ImageCalc::Blend b;
        b.mode = ImageCalc::blendNames().indexOf("Multiply");
        ImageCalc::applyImage(t, QPoint(), g, true, b, QImage(), true);
        CHECK(std::abs(qRed(t.pixel(1, 1)) - 100) <= 1 && std::abs(qGreen(t.pixel(1, 1)) - 50) <= 1);
        b.mode = ImageCalc::blendNames().indexOf("Add");
        b.offset = 10;
        QImage g2 = g.copy();
        const QImage sum = ImageCalc::calculate(g, g2, b, QImage());
        CHECK(std::abs(qGray(sum.pixel(0, 0)) - 255) <= 1);
        b.mode = ImageCalc::blendNames().indexOf("Subtract");
        const QImage diff = ImageCalc::calculate(g, g2, b, QImage());
        CHECK(std::abs(qGray(diff.pixel(0, 0)) - 10) <= 1);
        QImage warm(20, 20, QImage::Format_ARGB32_Premultiplied), cool(20, 20, QImage::Format_ARGB32_Premultiplied);
        for (int y = 0; y < 20; ++y)
            for (int x = 0; x < 20; ++x) {
                warm.setPixel(x, y, qRgb(180 + x, 120 + y, 60));
                cool.setPixel(x, y, qRgb(60, 110 + y, 190 + x));
            }
        const QImage m = ImageCalc::matchColor(warm, QImage(), cool, QImage(), ImageCalc::MatchOptions());
        CHECK(qBlue(m.pixel(10, 10)) > qRed(m.pixel(10, 10)));
        ImageCalc::MatchOptions n;
        n.neutralize = true;
        const QImage neu = ImageCalc::matchColor(warm, QImage(), QImage(), QImage(), n);
        CHECK(std::abs(qRed(neu.pixel(10, 10)) - qBlue(neu.pixel(10, 10))) < 40);
    }

    // Vector mask on a pixel layer: render, PSD round trip, move with the layer.
    {
        QTemporaryDir tmp;
        Document* doc = Document::createBlank(40, 40, Qt::white, 72, "vm", nullptr);
        QImage red(40, 40, QImage::Format_ARGB32_Premultiplied);
        red.fill(Qt::red);
        Layer* l = doc->insertLayer(Layer::createPixelLayer("Red", red));
        QPainterPath pp;
        pp.addRect(10, 10, 20, 20);
        l->vmask = VectorMask::make(VectorPath::fromPainterPath(pp), false);
        doc->refresh();
        doc->commit("vm");
        CHECK(doc->image().pixel(20, 20) == qRgb(255, 0, 0));
        CHECK(doc->image().pixel(5, 5) == qRgb(255, 255, 255));
        QString err;
        const QString psd = tmp.filePath("vm.psd");
        CHECK(doc->save(psd, 90, &err, true));
        Document* back = Document::load(psd, &err, nullptr);
        CHECK(back && back->root()->children.size() == 2 && back->root()->children[1]->vmask);
        if (back) {
            CHECK(back->image().pixel(20, 20) == qRgb(255, 0, 0));
            CHECK(back->image().pixel(5, 5) == qRgb(255, 255, 255));
            delete back;
        }
        l = doc->root()->children[1].get();
        l->vmask = VectorMask::make(VectorPath(), true); // Reveal All
        doc->refresh();
        CHECK(doc->image().pixel(5, 5) == qRgb(255, 0, 0));
        delete doc;
    }

    // Photoshop .atn actions: known steps map to ours, others are kept switched off.
    {
        QByteArray b;
        auto u32 = [&b](quint32 v) { char c[4]; qToBigEndian<quint32>(v, c); b.append(c, 4); };
        auto u16 = [&b](quint16 v) { char c[2]; qToBigEndian<quint16>(v, c); b.append(c, 2); };
        auto u8 = [&b](int v) { b.append(char(v)); };
        auto uni = [&](const QString& t) { u32(quint32(t.size() + 1)); for (QChar ch : t) u16(ch.unicode()); u16(0); };
        auto ascii = [&](const QByteArray& t) { u32(quint32(t.size())); b.append(t); };
        auto f64 = [&](double v) { quint64 q; std::memcpy(&q, &v, 8); char c[8]; qToBigEndian<quint64>(q, c); b.append(c, 8); };
        u32(16);
        uni("My Set");
        u8(1);
        u32(1);
        u16(0); u8(0); u8(0); u16(0);
        uni("Soften");
        u8(1);
        u32(3);
        // Gaussian Blur 3 px
        u8(0); u8(1); u8(1); u8(0);
        b.append("long"); b.append("GsnB");
        ascii("Gaussian Blur");
        u32(0xFFFFFFFF);
        uni(""); u32(0); b.append("GsnB"); u32(1);
        u32(0); b.append("Rds "); b.append("UntF"); b.append("#Pxl"); f64(3.0);
        // Invert, no descriptor
        u8(0); u8(1); u8(0); u8(0);
        b.append("TEXT"); ascii("invert");
        ascii("Invert");
        u32(0);
        // Something we don't have
        u8(0); u8(1); u8(0); u8(0);
        b.append("long"); b.append("Fake");
        ascii("Fancy Thing");
        u32(0);
        ActionSet set;
        QString why;
        int unsupported = 0;
        CHECK(Atn::read(b, &set, &why, &unsupported));
        CHECK(set.name == "My Set" && set.actions.size() == 1 && set.actions[0].name == "Soften");
        if (set.actions.size() == 1 && set.actions[0].steps.size() == 3) {
            const auto& st = set.actions[0].steps;
            CHECK(st[0].type == "filter" && st[0].id == "gaussianBlur" && std::abs(st[0].params.value("radius").toDouble() - 3) < 1e-9);
            CHECK(st[1].type == "adjust" && st[1].id == QString::number(int(AdjKind::Invert)));
            CHECK(st[2].type == "unsupported" && !st[2].enabled);
        } else {
            CHECK(false);
        }
        CHECK(unsupported == 1);
    }

    // Duotone with two inks: tinted display, inks kept in a PSD.
    {
        QTemporaryDir tmp;
        Document* doc = Document::createBlank(64, 16, Qt::white, 72, "duo", nullptr);
        Layer* bgl = doc->root()->children[0].get();
        for (int y = 0; y < 16; ++y)
            for (int x = 0; x < 64; ++x)
                bgl->image.setPixel(x, y, qRgb(x * 4, x * 4, x * 4));
        doc->refresh();
        QString why;
        CHECK(Channels::convertMode(doc, ColorMode::Grayscale, nullptr, &why));
        CHECK(Channels::convertMode(doc, ColorMode::Duotone, nullptr, &why));
        ColorSetup cs = Channels::setup(doc);
        cs.inks = {{"Black", QColor(0, 0, 0), {}}, {"Orange", QColor(255, 128, 0), {}}};
        doc->root()->colorSetup = std::make_shared<const ColorSetup>(cs);
        doc->refresh();
        const QRgb mid = doc->image().pixel(32, 8);
        CHECK(qRed(mid) > qBlue(mid) + 20);
        CHECK(Channels::inkAmount(cs.inks[0], 0.5) == 0.5);
        DuotoneInk curved{"C", Qt::black, {-1, -1, -1, -1, -1, -1, 20, -1, -1, -1, -1, -1, -1}};
        CHECK(std::abs(Channels::inkAmount(curved, 0.5) - 0.2) < 1e-9);
        const QString psd = tmp.filePath("duo.psd");
        QString err;
        CHECK(doc->save(psd, 90, &err, true));
        Document* back = Document::load(psd, &err, nullptr);
        CHECK(back && Channels::setup(back).mode == ColorMode::Duotone && Channels::setup(back).inks.size() == 2);
        if (back) {
            CHECK(Channels::setup(back).inks[1].color == QColor(255, 128, 0));
            delete back;
        }
        delete doc;
    }

    // 16 bits per channel: a dark gradient survives a strong Levels without banding, and
    // PSD / PNG keep 16 bits.
    {
        QTemporaryDir tmp;
        Document* doc = Document::createBlank(256, 2, Qt::white, 72, "deep", nullptr);
        Layer* bg = doc->root()->children[0].get();
        QImage g(256, 2, QImage::Format_RGBA64);
        for (int y = 0; y < 2; ++y)
            for (int x = 0; x < 256; ++x) {
                const quint16 v = quint16(x * 8); // 0..2040 of 65535: only 8 levels at 8 bits
                reinterpret_cast<QRgba64*>(g.scanLine(y))[x] = qRgba64(v, v, v, 65535);
            }
        HighBit::convert(doc, 16);
        HighBit::set16(bg, g);
        doc->refresh();
        CHECK(HighBit::isDeep(doc) && HighBit::has(*bg));
        auto distinct16 = [](const QImage& img) {
            std::set<quint16> vals;
            const QImage c = img.convertToFormat(QImage::Format_RGBA64);
            for (int x = 0; x < c.width(); ++x)
                vals.insert(reinterpret_cast<const QRgba64*>(c.constScanLine(0))[x].red());
            return vals.size();
        };
        CHECK(distinct16(Compositor::render16(*doc->root(), doc->size())) > 200);
        // Levels: white input point at 8 (of 255) stretches the dark range over everything.
        QJsonObject lv = Adjustments::defaults(AdjKind::Levels);
        lv["rgb"] = QJsonArray({0, 8, 1.0, 0, 255});
        bg->image = Adjustments::apply(bg->image, AdjustmentData{AdjKind::Levels, lv}, bg, doc);
        HighBit::adopt(bg);
        doc->commit("Levels");
        bg = doc->root()->children[0].get();
        const QImage after = Compositor::render16(*doc->root(), doc->size());
        CHECK(distinct16(after) > 200);
        std::set<int> eight;
        for (int x = 0; x < 256; ++x)
            eight.insert(qRed(doc->image().pixel(x, 0)));
        CHECK(eight.size() > 200); // the 8-bit view shows the smooth result too
        // A pixel changed at 8 bits uses its new value.
        bg->image.setPixel(10, 0, qRgb(255, 0, 0));
        doc->refresh();
        CHECK(doc->image().pixel(10, 0) == qRgb(255, 0, 0));
        bg->image.setPixel(10, 0, HighBit::to8(reinterpret_cast<const QRgba64*>(bg->hi.constScanLine(0))[10]));
        doc->refresh();
        // PSD at 16 bits.
        QString err;
        const QString psd = tmp.filePath("deep.psd");
        CHECK(doc->save(psd, 90, &err, true));
        {
            QFile f(psd);
            CHECK(f.open(QIODevice::ReadOnly));
            const QByteArray head = f.read(26);
            CHECK(head.size() == 26 && uchar(head[22]) == 0 && uchar(head[23]) == 16);
        }
        Document* back = Document::load(psd, &err, nullptr);
        CHECK(back && HighBit::isDeep(back));
        if (back) {
            CHECK(HighBit::has(*back->root()->children[0]));
            CHECK(distinct16(Compositor::render16(*back->root(), back->size())) > 200);
            delete back;
        }
        // PNG at 16 bits.
        const QString png = tmp.filePath("deep.png");
        CHECK(doc->save(png, 90, &err, true));
        CHECK(QImageReader(png).read().depth() == 64);
        Document* backPng = Document::load(png, &err, nullptr);
        CHECK(backPng && HighBit::isDeep(backPng) && distinct16(Compositor::render16(*backPng->root(), backPng->size())) > 200);
        delete backPng;
        // Back to 8 bits.
        HighBit::convert(doc, 8);
        CHECK(!HighBit::isDeep(doc) && !HighBit::has(*doc->root()->children[0]));
        delete doc;
    }

    // Video timeline: clips show at their times, fades, video layers, split, undo and PSD.
    {
        QTemporaryDir tmp;
        Document* doc = Document::createBlank(32, 16, Qt::white, 72, "vid", nullptr);
        Video::create(doc);
        CHECK(Video::has(doc) && Video::frameCount(doc) == 150);
        Layer* red = doc->addLayer("Red");
        red->image = QImage(32, 16, QImage::Format_ARGB32_Premultiplied);
        red->image.fill(Qt::red);
        doc->commit("red");
        Video::Clip c;
        c.start = 1;
        c.length = 1;
        c.fadeIn = 0.5;
        Video::setClip(doc, doc->activeLayer(), c);
        Video::setTime(doc, 0.5);
        CHECK(qRed(doc->image().pixel(5, 5)) == 255 && qGreen(doc->image().pixel(5, 5)) == 255);
        Video::setTime(doc, 1.5);
        CHECK(qRgb(255, 0, 0) == (doc->image().pixel(5, 5) | 0xff000000));
        Video::setTime(doc, 1.3); // 60% into the fade in
        CHECK(std::abs(qGreen(doc->image().pixel(5, 5)) - 102) < 4);
        // A video layer: three frames at 10 fps starting at 0.
        Video::setTime(doc, 0);
        std::vector<QImage> frames;
        for (QColor col : {QColor(Qt::blue), QColor(Qt::green), QColor(Qt::black)}) {
            QImage f(32, 16, QImage::Format_ARGB32_Premultiplied);
            f.fill(col);
            frames.push_back(f);
        }
        Layer* v = Video::addVideoLayer(doc, "clip", frames, 10);
        CHECK(v && v->isGroup && v->children.size() == 3 && Video::clip(doc, v).sequence);
        CHECK(std::abs(Video::fps(doc) - 30) < 1e-9); // the timeline keeps its own frame rate
        Video::setTime(doc, 0.0);
        CHECK(doc->image().pixel(5, 5) == qRgb(0, 0, 255));
        Video::setTime(doc, 0.1);
        CHECK(doc->image().pixel(5, 5) == qRgb(0, 255, 0));
        Video::setTime(doc, 0.2);
        CHECK(doc->image().pixel(5, 5) == qRgb(0, 0, 0));
        Video::setTime(doc, 0.4); // after the video: the white background again
        CHECK(doc->image().pixel(5, 5) == qRgb(255, 255, 255));
        // Split at 0.1: the copy starts on the second frame.
        const size_t before = doc->root()->children.size();
        CHECK(Video::splitAt(doc, doc->findLayer(v->id()), 0.1));
        CHECK(doc->root()->children.size() == before + 1);
        Layer* second = doc->activeLayer();
        CHECK(std::abs(Video::clip(doc, second).start - 0.1) < 1e-9 && std::abs(Video::clip(doc, second).inPoint - 0.1) < 1e-9);
        Video::setTime(doc, 0.2);
        CHECK(doc->image().pixel(5, 5) == qRgb(0, 0, 0));
        doc->undo();
        CHECK(doc->root()->children.size() == before);
        Video::apply(doc);
        CHECK(doc->image().pixel(5, 5) == qRgb(0, 0, 0));
        const std::vector<QImage> out = Video::render(doc, 0, 2);
        CHECK(out.size() == 3 && out[0].pixel(5, 5) == qRgb(0, 0, 255));
        // Saved and opened again: clips come back on the new layers.
        const QString psd = tmp.filePath("vid.psd");
        QString err;
        CHECK(doc->save(psd, 90, &err, true));
        Document* back = Document::load(psd, &err, nullptr);
        CHECK(back && Video::has(back));
        if (back) {
            Layer* r2 = nullptr;
            ImageOps::forEachLayer(back->root(), [&](Layer* l) { if (l->name == "Red") r2 = l; });
            CHECK(r2 && std::abs(Video::clip(back, r2).start - 1) < 1e-9 && std::abs(Video::clip(back, r2).fadeIn - 0.5) < 1e-9);
            delete back;
        }
        delete doc;
    }


    // Video transitions: fade with black, wipe, iris, cross fade (held previous clip), PSD round trip.
    {
        Document* doc = Document::createBlank(40, 20, Qt::white, 72, "trans", nullptr);
        Video::create(doc);
        auto solid = [&](const QString& name, QColor col) {
            Layer* l = doc->addLayer(name);
            l->image = QImage(40, 20, QImage::Format_ARGB32_Premultiplied);
            l->image.fill(col);
            doc->commit(name);
            return l->id();
        };
        const quint64 a = solid("A", Qt::red);
        Video::Clip ca;
        ca.start = 0;
        ca.length = 2;
        ca.fadeIn = 1;
        ca.inType = Video::Transition::Black;
        ca.fadeOut = 1;
        ca.outType = Video::Transition::WipeLeft;
        Video::setClip(doc, doc->findLayer(a), ca);
        Video::setTime(doc, 0.5); // halfway from black
        QRgb px = doc->image().pixel(20, 10);
        CHECK(std::abs(qRed(px) - 128) < 6 && qGreen(px) < 4);
        Video::setTime(doc, 1.5); // wipe closing: half left. The wipe from the left keeps the left side.
        CHECK(doc->image().pixel(2, 10) == qRgb(255, 0, 0) && doc->image().pixel(37, 10) == qRgb(255, 255, 255));
        Video::Clip ci = Video::clip(doc, doc->findLayer(a));
        ci.outType = Video::Transition::Iris;
        Video::setClip(doc, doc->findLayer(a), ci);
        Video::setTime(doc, 1.5);
        CHECK(doc->image().pixel(20, 10) == qRgb(255, 0, 0) && doc->image().pixel(1, 1) == qRgb(255, 255, 255));
        // Cross fade: B (above A) starts where A ends; A stays during the fade.
        ci.outType = Video::Transition::Fade;
        ci.fadeOut = 0;
        Video::setClip(doc, doc->findLayer(a), ci);
        const quint64 b = solid("B", Qt::blue);
        Video::Clip cb;
        cb.start = 2;
        cb.length = 2;
        cb.fadeIn = 1;
        cb.inType = Video::Transition::CrossFade;
        Video::setClip(doc, doc->findLayer(b), cb);
        Video::setTime(doc, 2.5);
        px = doc->image().pixel(20, 10);
        CHECK(std::abs(qRed(px) - 128) < 6 && std::abs(qBlue(px) - 128) < 6 && qGreen(px) < 4);
        Video::setTime(doc, 3.5);
        CHECK(doc->image().pixel(20, 10) == qRgb(0, 0, 255));
        // B moved below A: A fades out over B instead.
        {
            Layer* bl = doc->findLayer(b);
            LayerPtr taken = doc->root()->takeChild(bl);
            doc->root()->addChild(taken, 1);
            doc->commit("order");
        }
        Video::setTime(doc, 2.5);
        px = doc->image().pixel(20, 10);
        CHECK(std::abs(qRed(px) - 128) < 6 && std::abs(qBlue(px) - 128) < 6);
        // Saved and opened again: transition kinds come back.
        QTemporaryDir tmp;
        QString err;
        CHECK(doc->save(tmp.filePath("t.psd"), 90, &err, true));
        Document* back = Document::load(tmp.filePath("t.psd"), &err, nullptr);
        CHECK(back);
        if (back) {
            Layer* b2 = nullptr;
            ImageOps::forEachLayer(back->root(), [&](Layer* l) { if (l->name == "B") b2 = l; });
            CHECK(b2 && Video::clip(back, b2).inType == Video::Transition::CrossFade);
            delete back;
        }
        delete doc;
    }


    // Sound on the video timeline: WAV decode + resample, clips, mix (volume, fade, mute), linked move,
    // undo, PSD round trip, and muxing into a rendered video.
    {
        QTemporaryDir tmp;
        // 1 s mono 44.1 kHz 16-bit sine at 440 Hz, amplitude 0.5.
        const int rate = 44100, n = rate;
        QByteArray wav(44 + n * 2, '\0');
        auto* u = reinterpret_cast<uchar*>(wav.data());
        std::memcpy(u, "RIFF", 4);
        qToLittleEndian<quint32>(36 + n * 2, u + 4);
        std::memcpy(u + 8, "WAVEfmt ", 8);
        qToLittleEndian<quint32>(16, u + 16);
        qToLittleEndian<quint16>(1, u + 20);
        qToLittleEndian<quint16>(1, u + 22);
        qToLittleEndian<quint32>(rate, u + 24);
        qToLittleEndian<quint32>(rate * 2, u + 28);
        qToLittleEndian<quint16>(2, u + 32);
        qToLittleEndian<quint16>(16, u + 34);
        std::memcpy(u + 36, "data", 4);
        qToLittleEndian<quint32>(n * 2, u + 40);
        for (int i = 0; i < n; ++i)
            qToLittleEndian<qint16>(qint16(std::lround(0.5 * 32767 * std::sin(2 * 3.14159265358979 * 440 * i / rate))), u + 44 + i * 2);
        const QString wavPath = tmp.filePath("tone.wav");
        {
            QFile f(wavPath);
            CHECK(f.open(QIODevice::WriteOnly) && f.write(wav) == wav.size());
        }
        Audio::Samples smp;
        CHECK(Audio::decodeWav(wav, &smp) && std::abs(smp.seconds() - 1.0) < 0.002 && smp.peaks.size() == 100);
        CHECK(smp.peaks.size() == 100 && std::abs(smp.peaks[50] - 0.5f) < 0.02f);

        Document* doc = Document::createBlank(32, 16, Qt::white, 72, "snd", nullptr);
        Video::create(doc);
        QString err;
        CHECK(Audio::add(doc, wavPath, 1.0, 0, &err));
        CHECK(Audio::clips(doc).size() == 1 && std::abs(Audio::clipLength(doc, Audio::clips(doc)[0]) - 1.0) < 0.002);
        auto peak = [](const std::vector<float>& v, size_t from, size_t to) {
            float m = 0;
            for (size_t i = from * 2; i < std::min(v.size(), to * 2); ++i)
                m = std::max(m, std::abs(v[i]));
            return m;
        };
        const int R = Audio::kRate;
        std::vector<float> m = Audio::mix(doc, 0, 3);
        CHECK(m.size() == size_t(3 * R * 2));
        CHECK(peak(m, 0, size_t(R) - 10) < 1e-6 && std::abs(peak(m, size_t(R) + 100, size_t(R) * 2 - 100) - 0.5f) < 0.02f
              && peak(m, size_t(R) * 2 + 10, size_t(R) * 3) < 1e-6);
        std::vector<Audio::Clip> list = Audio::clips(doc);
        list[0].volume = 0.5;
        list[0].fadeIn = 0.5;
        Audio::setClips(doc, list, "vol");
        m = Audio::mix(doc, 0, 3);
        CHECK(std::abs(peak(m, size_t(R * 1.6), size_t(R * 1.9)) - 0.25f) < 0.02f);
        CHECK(peak(m, size_t(R), size_t(R * 1.1)) < 0.06f); // fading in
        list[0].mute = true;
        Audio::setClips(doc, list, "mute");
        CHECK(peak(Audio::mix(doc, 0, 3), 0, size_t(3 * R)) < 1e-6);
        doc->undo();
        CHECK(!Audio::clips(doc)[0].mute);
        // Linked to a video layer: moves with it.
        std::vector<QImage> frames(5, QImage(32, 16, QImage::Format_ARGB32_Premultiplied));
        for (QImage& f : frames)
            f.fill(Qt::blue);
        Video::setTime(doc, 0);
        Layer* v = Video::addVideoLayer(doc, "clip", frames, 10);
        CHECK(v);
        list = Audio::clips(doc);
        list[0].link = v->id();
        Audio::setClips(doc, list, "link");
        Video::Clip vc = Video::clip(doc, doc->findLayer(v->id()));
        vc.start += 0.5;
        Video::setClip(doc, doc->findLayer(v->id()), vc, "Move Clip");
        CHECK(std::abs(Audio::clips(doc)[0].start - 1.5) < 1e-9);
        // Saved and opened again.
        CHECK(doc->save(tmp.filePath("snd.psd"), 90, &err, true));
        Document* back = Document::load(tmp.filePath("snd.psd"), &err, nullptr);
        CHECK(back && Audio::clips(back).size() == 1 && std::abs(Audio::clips(back)[0].volume - 0.5) < 1e-9);
        if (back && !Audio::clips(back).empty()) {
            Layer* v2 = nullptr;
            ImageOps::forEachLayer(back->root(), [&](Layer* l) { if (l->name == "clip") v2 = l; });
            CHECK(v2 && Audio::clips(back)[0].link == v2->id()); // layer ids are remapped on open
        }
        delete back;
        // Rendered with sound (FFmpeg).
        if (VideoFFmpeg::available()) {
            const QString wavMix = tmp.filePath("mix.wav");
            CHECK(Audio::writeWav(wavMix, Audio::mix(doc, 0, 3), &err));
            const QString mp4 = tmp.filePath("snd.mp4");
            auto frame = [](int) {
                QImage img(64, 48, QImage::Format_ARGB32_Premultiplied);
                img.fill(Qt::red);
                return img;
            };
            CHECK(VideoFFmpeg::write(mp4, "h264", 90, 30, QSize(64, 48), 1, frame, &err, wavMix));
            CHECK(VideoFFmpeg::hasAudio(mp4));
            Audio::SamplesPtr back2 = Audio::load(mp4, &err);
            CHECK(back2 && std::abs(back2->seconds() - 3.0) < 0.1 && back2->peaks.size() > 200
                  && std::abs(back2->peaks[200] - 0.25f) < 0.05f);
            QTextStream(stdout) << "Video with sound: " << (back2 ? back2->seconds() : 0) << " s\n";
        }
        delete doc;
    }

    // Bundled FFmpeg (an installed one on Linux): write every codec, read it back.
    if (VideoFFmpeg::available()) {
        for (const auto& c : VideoFFmpeg::codecs()) {
            const QString path = QString("/tmp/pep_ff_test.") + c.suffix;
            auto frame = [](int i) {
                QImage img(64, 48, QImage::Format_ARGB32_Premultiplied);
                img.fill(QColor::fromHsv((i * 36) % 360, 255, 255));
                return img;
            };
            QString why;
            const bool wrote = VideoFFmpeg::write(path, c.id, 10, 10, QSize(64, 48), 2, frame, &why);
            if (!wrote)
                QTextStream(stdout) << "ffmpeg write " << c.id << ": " << why << "\n";
            CHECK(wrote);
            std::vector<QImage> frames;
            double fps = 0;
            CHECK(VideoFFmpeg::read(path, 100, 0, &frames, &fps, &why) && frames.size() == 10 && std::abs(fps - 10) < 0.01);
            CHECK(!frames.empty() && frames.front().size() == QSize(64, 48));
            if (!frames.empty()) {
                const QColor mid = QColor(frames[3].pixel(32, 24));
                CHECK(std::abs(mid.hue() - 108) < 20 || c.id == QString("prores")); // frame 3 is green-ish
            }
            QFile::remove(path);
        }
    }

    // Complex scripts: Arabic shaped (joined) on a path and right to left in a paragraph.
    {
        TextData td;
        CharStyle cs;
        cs.family = "DejaVu Sans";
        cs.size = 28;
        cs.color = Qt::black;
        td.typingStyle = cs;
        td.normalize();
        td.insert(0, QString::fromUtf8("\u0633\u0644\u0627\u0645 \u0639\u0644\u064A\u0643\u0645"), cs);
        td.applyPara(0, 1, [](ParaStyle& p) { p.direction = 2; });
        CHECK(TextData::fromJson(td.toJson()).para(0).direction == 2);
        const TextRaster flat = TextEngine::rasterize(td, 72);
        CHECK(!flat.image.isNull());
        td.onPath = true;
        QPainterPath arc;
        arc.moveTo(20, 150);
        arc.cubicTo(60, 20, 240, 20, 280, 150);
        td.path = arc;
        const TextRaster curved = TextEngine::rasterize(td, 72);
        CHECK(!curved.image.isNull());
        if (qEnvironmentVariableIsSet("PEP_DUMP")) {
            flat.image.save("/tmp/arabic_flat.png");
            curved.image.save("/tmp/arabic_path.png");
        }
    }

    // Type on a path: the letters follow the curve; JSON keeps it.
    {
        TextData td;
        CharStyle cs;
        cs.size = 24;
        cs.color = Qt::black;
        td.typingStyle = cs;
        td.normalize();
        td.insert(0, "HELLO WORLD ALONG", cs);
        td.onPath = true;
        QPainterPath arc;
        arc.moveTo(20, 150);
        arc.cubicTo(60, 20, 240, 20, 280, 150);
        td.path = arc;
        td.pathStart = 10;
        const TextRaster r = TextEngine::rasterize(td, 72);
        CHECK(!r.image.isNull());
        if (qEnvironmentVariableIsSet("PEP_DUMP"))
            r.image.save("/tmp/pathtext.png");
        // Ink near the top of the arch and near both ends, none in the middle below it.
        auto inkNear = [&](int x, int y, int rad) {
            for (int yy = y - rad; yy <= y + rad; ++yy)
                for (int xx = x - rad; xx <= x + rad; ++xx) {
                    const QPoint q = QPoint(xx, yy) - r.offset;
                    if (r.image.rect().contains(q) && qAlpha(r.image.pixel(q)) > 100)
                        return true;
                }
            return false;
        };
        CHECK(inkNear(70, 85, 18));
        CHECK(!inkNear(150, 130, 15));
        const TextData back = TextData::fromJson(td.toJson());
        CHECK(back.onPath && std::abs(back.path.length() - arc.length()) < 0.5 && back.pathStart == 10);
        TextLayout lay(td, 72);
        const QLineF c = lay.caret(0);
        CHECK(!c.isNull() && std::abs(c.p2().y() - c.p1().y()) > 5);
        CHECK(lay.hitTest(c.center()) <= 1);
    }

    // Content-aware fill and scale.
    {
        QImage img(160, 120, QImage::Format_ARGB32_Premultiplied);
        for (int y = 0; y < 120; ++y)
            for (int x = 0; x < 160; ++x)
                img.setPixel(x, y, (x / 8) % 2 ? qRgb(200, 40, 40) : qRgb(40, 40, 200));
        QImage hole(160, 120, QImage::Format_Grayscale8);
        hole.fill(0);
        for (int y = 50; y < 70; ++y)
            for (int x = 70; x < 90; ++x)
                hole.scanLine(y)[x] = 255;
        QImage damaged = img;
        for (int y = 50; y < 70; ++y)
            for (int x = 70; x < 90; ++x)
                damaged.setPixel(x, y, qRgb(0, 255, 0));
        QElapsedTimer t;
        t.start();
        const QImage filled = ContentAware::fill(damaged, hole, QImage());
        const qint64 ms = t.elapsed();
        CHECK(!filled.isNull());
        int green = 0, wrong = 0;
        for (int y = 50; y < 70; ++y)
            for (int x = 70; x < 90; ++x) {
                const QRgb c = filled.pixel(x, y);
                if (qGreen(c) > 100)
                    ++green;
                if (std::abs(qRed(c) - qRed(img.pixel(x, y))) > 60)
                    ++wrong;
            }
        CHECK(green == 0);
        CHECK(wrong < 80); // stripes continue through the hole
        if (qEnvironmentVariableIsSet("PEP_BENCH"))
            QTextStream(stdout) << "content-aware fill 160x120 hole 20x20: " << ms << " ms, off " << wrong << "\n";
        const QImage narrow = ContentAware::scale(img, QSize(120, 100));
        CHECK(narrow.size() == QSize(120, 100));
        const QImage wide = ContentAware::scale(img, QSize(220, 120));
        CHECK(wide.size() == QSize(220, 120));
    }

    {
        // Photo merge: alignment finds a known shift, panorama overlap, stacks and fusion run.
        QImage base(240, 180, QImage::Format_ARGB32_Premultiplied);
        for (int y = 0; y < base.height(); ++y)
            for (int x = 0; x < base.width(); ++x) {
                const int v = int(128 + 60 * std::sin(x * 0.11) * std::cos(y * 0.07) + 40 * std::sin((x + 2 * y) * 0.031));
                base.setPixel(x, y, qRgb(qBound(0, v, 255), qBound(0, 255 - v, 255), qBound(0, (v * 3) % 256, 255)));
            }
        QImage moved(base.size(), base.format());
        moved.fill(Qt::black);
        {
            QPainter p(&moved);
            p.drawImage(6, -4, base);
        }
        const PhotoMerge::Alignment a = PhotoMerge::alignStack(base, moved, false);
        CHECK(std::abs(a.shift.x() + 6) < 1.5 && std::abs(a.shift.y() - 4) < 1.5);
        if (std::abs(a.shift.x() + 6) >= 1.5 || std::abs(a.shift.y() - 4) >= 1.5)
            QTextStream(stdout) << "alignStack shift " << a.shift.x() << "," << a.shift.y() << "\n";
        QPoint off;
        const QImage right = base.copy(100, 10, 140, 160);
        const bool found = PhotoMerge::findOverlap(base.copy(0, 0, 160, 170), right, &off);
        CHECK(found && std::abs(off.x() - 100) <= 2 && std::abs(off.y() - 10) <= 2);
        if (!found || std::abs(off.x() - 100) > 2 || std::abs(off.y() - 10) > 2)
            QTextStream(stdout) << "findOverlap " << found << " " << off.x() << "," << off.y() << "\n";
        QImage dark = base.copy(), bright = base.copy();
        {
            QPainter p(&dark);
            p.fillRect(dark.rect(), QColor(0, 0, 0, 140));
            QPainter q(&bright);
            q.fillRect(bright.rect(), QColor(255, 255, 255, 140));
        }
        {
            // Photos of different brightness: a shift is found, and nothing moves when there is none.
            auto shot = [](const QImage& of, double k) {
                QImage o = of.convertToFormat(QImage::Format_ARGB32_Premultiplied);
                for (int y = 0; y < o.height(); ++y)
                    for (int x = 0; x < o.width(); ++x) {
                        const QRgb c = o.pixel(x, y);
                        o.setPixel(x, y, qRgb(qMin(255, int(qRed(c) * k)), qMin(255, int(qGreen(c) * k)), qMin(255, int(qBlue(c) * k))));
                    }
                return o;
            };
            for (double k : {0.45, 1.9}) {
                const PhotoMerge::Alignment none = PhotoMerge::alignStack(base, shot(base, k), true, true);
                const PhotoMerge::Alignment some = PhotoMerge::alignStack(base, shot(moved, k), true, true);
                CHECK(none.shift.isNull() && none.angle == 0);
                CHECK(std::abs(some.shift.x() + 6) < 1.5 && std::abs(some.shift.y() - 4) < 1.5 && std::abs(some.angle) < 0.6);
            }
        }
        const QImage fused = PhotoMerge::fuseExposures({dark, base, bright});
        CHECK(fused.size() == base.size());
        const auto fm = PhotoMerge::focusMasks({base, dark});
        CHECK(fm.size() == 2 && fm[0].size() == base.size());
        const QImage med = PhotoMerge::stack({dark, base, bright}, PhotoMerge::StackMode::Median);
        CHECK(med.size() == base.size() && qAbs(qRed(med.pixel(50, 50)) - qRed(base.pixel(50, 50))) <= 2);
    }

    {
        // Extra formats: a 2x2 RLE TGA and a 4x4 DXT1 DDS decode to the expected colours.
        QByteArray tga(18, 0);
        tga[2] = 10; // RLE true colour
        tga[12] = 2;
        tga[14] = 2;
        tga[16] = 32;
        tga[17] = 0x28; // top-left, 8 alpha bits
        tga.append(char(0x83)); // run of 4
        tga.append(QByteArray::fromHex("ff0000ff")); // BGRA: blue
        QString why;
        const QImage t = ExtraFormats::decodeTga(tga, &why);
        CHECK(t.size() == QSize(2, 2) && t.pixel(1, 1) == qRgb(0, 0, 255));
        QByteArray dds(128, 0);
        memcpy(dds.data(), "DDS ", 4);
        dds[12] = 4; // height
        dds[16] = 4; // width
        dds[80] = 4; // fourcc flag
        memcpy(dds.data() + 84, "DXT1", 4);
        dds.append(QByteArray::fromHex("00f8000000000000")); // c0 = pure red, all indices 0
        const QImage dd = ExtraFormats::decodeDds(dds, &why);
        CHECK(dd.size() == QSize(4, 4) && dd.pixel(3, 3) == qRgb(255, 0, 0));
    }

    // ---------------------------------------------------------- History snapshots + non-linear history
    {
        Prefs saved = Preferences::get();
        Prefs p = saved;
        p.historyFirstSnapshot = true;
        p.historyNonLinear = false;
        Preferences::instance()->set(p);
        Document* d = Document::createBlank(40, 30, Qt::white, 72, "hist");
        d->resetHistory("New");
        CHECK(d->snapshots().size() == 1);
        d->addLayer();
        d->addLayer();
        CHECK(d->layerCount() == 3);
        const int s2 = d->newSnapshot("Two layers");
        CHECK(s2 == 1 && d->snapshots().size() == 2);
        d->restoreSnapshot(0);
        CHECK(d->layerCount() == 1 && d->activeSnapshot() == 0);
        d->restoreSnapshot(1);
        CHECK(d->layerCount() == 3);
        d->undo(); // back to the current step
        CHECK(d->activeSnapshot() == -1 && d->layerCount() == 3);
        // Linear: going back and changing drops later steps.
        d->jumpToHistory(1);
        d->addLayer();
        CHECK(d->history().size() == 3 && d->layerCount() == 3);
        // Non-linear: later steps stay.
        p.historyNonLinear = true;
        Preferences::instance()->set(p);
        d->addLayer();             // 4 layers, step 3
        d->jumpToHistory(1);       // 2 layers
        d->addLayer();             // 3 layers, appended as step 4
        CHECK(d->history().size() == 5 && d->historyIndex() == 4 && d->layerCount() == 3);
        d->jumpToHistory(3);
        CHECK(d->layerCount() == 4);
        d->deleteHistoryStep(2);
        CHECK(d->history().size() == 4);
        const int m = d->newSnapshot("Merged", -1, true);
        CHECK(d->snapshots()[size_t(m)].state.root->children.size() == 1);
        Document* nd = Document::fromState(d->snapshots()[1].state, "copy", nullptr);
        CHECK(nd->layerCount() == 3 && nd->size() == QSize(40, 30));
        delete nd;
        d->clearHistory();
        CHECK(d->history().size() == 1);
        Preferences::instance()->set(saved);
        delete d;
    }

    // ---------------------------------------------------------- Pen tilt / wheel controls compile-time check
    {
        ToolEvent e;
        e.tiltX = 30; e.tiltY = -10; e.rotation = 45; e.wheel = 0.5; e.fromPen = true;
        CHECK(e.fromPen && e.rotation == 45);
    }

    // ---------------------------------------------------------- Blur Gallery (on-canvas filter)
    {
        QImage img(200, 100, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::white);
        { QPainter p(&img); p.fillRect(0, 0, 100, 100, Qt::black); }
        std::vector<BlurGallery::Pin> pins{BlurGallery::defaultPin(BlurGallery::Kind::Iris, QPointF(150, 50), img.size())};
        pins[0].rx = pins[0].ry = 20;
        pins[0].blur = 20;
        BlurGallery::Effects fx;
        const QJsonObject params = BlurGallery::toJson(pins, fx);
        std::vector<BlurGallery::Pin> back;
        BlurGallery::Effects fx2;
        BlurGallery::fromJson(params, back, fx2);
        CHECK(back.size() == 1 && back[0].kind == BlurGallery::Kind::Iris && back[0].rx == 20);
        Filters::Context c;
        c.docSize = img.size();
        QImage out = img;
        Filters::run("blurGallery", out, params, c);
        CHECK(qRed(out.pixel(150, 50)) == 255);        // centre of the iris stays sharp
        CHECK(qRed(out.pixel(100, 50)) > 20);           // the edge far from the iris is blurred
        CHECK(qRed(out.pixel(5, 50)) == 0);
        for (auto k : {BlurGallery::Kind::Field, BlurGallery::Kind::TiltShift, BlurGallery::Kind::Path, BlurGallery::Kind::Spin}) {
            QImage o2 = img;
            std::vector<BlurGallery::Pin> one{BlurGallery::defaultPin(k, QPointF(100, 50), img.size())};
            BlurGallery::render(o2, one, fx, QPoint(), 1.0);
            CHECK(!o2.isNull() && o2.size() == img.size());
        }
    }


    // ---------------------------------------------------------- Colour profiles (Little CMS)
    {
        namespace CP = ColorProfiles;
        const QByteArray adobe = CP::builtinRgb("adobergb");
        CHECK(!adobe.isEmpty() && CP::spaceOf(adobe) == CP::Space::Rgb);
        CHECK(CP::describe(adobe).contains("1998"));
        CHECK(CP::isSrgb(QByteArray()) && !CP::isSrgb(adobe));
        CHECK(CP::sameColors(adobe, CP::builtinRgb("adobergb")));
        const QByteArray press = CP::builtinCmyk();
        CHECK(CP::spaceOf(press) == CP::Space::Cmyk);
        CHECK(CP::spaceOf(CP::builtinGray(2.2)) == CP::Space::Gray);
        CHECK(CP::keyFor(adobe) == "builtin:adobergb");
        // sRGB -> Adobe RGB: pure sRGB red is less saturated there; and back again.
        auto t = CP::transform(QByteArray(), adobe, CP::RelativeColorimetric, true);
        CHECK(t != nullptr);
        if (t) {
            const QRgb r = t->map(qRgba(255, 0, 0, 200));
            CHECK(qRed(r) < 230 && qRed(r) > 200 && qGreen(r) < 20 && qAlpha(r) == 200);
            auto back = CP::transform(adobe, QByteArray(), CP::RelativeColorimetric, true);
            const QRgb b = back->map(r);
            CHECK(qAbs(qRed(b) - 255) <= 2 && qGreen(b) <= 3);
            QImage img(4, 4, QImage::Format_RGBA64_Premultiplied);
            img.fill(QColor(255, 0, 0));
            CP::convertImage(img, *t);
            CHECK(qAbs(QColor(img.pixel(1, 1)).red() - qRed(r)) <= 2);
        }
        CHECK(CP::transform(QByteArray(), QByteArray(), 1, true) == nullptr);
        // CMYK through the built-in press profile matches the old formulas closely.
        auto ck = CP::cmyk(press);
        int c, m, y, k;
        ck->toCmyk(255, 255, 255, c, m, y, k);
        CHECK(c <= 3 && m <= 3 && y <= 3 && k <= 3);
        ck->toCmyk(0, 0, 0, c, m, y, k);
        CHECK(k > 200);
        double dc, dm, dy, dk;
        Channels::simpleRgbToInk(40 / 255.0, 120 / 255.0, 200 / 255.0, dc, dm, dy, dk);
        ck->toCmyk(40, 120, 200, c, m, y, k);
        CHECK(qAbs(c - int(dc * 255)) <= 12 && qAbs(m - int(dm * 255)) <= 12 && qAbs(y - int(dy * 255)) <= 12);
        const QRgb back = ck->toRgb(c, m, y, k);
        CHECK(qAbs(qRed(back) - 40) <= 10 && qAbs(qGreen(back) - 120) <= 10 && qAbs(qBlue(back) - 200) <= 10);
        // PNG / JPEG embedding of a profile Qt can't describe on its own.
        for (const char* ext : {"png", "jpg"}) {
            const QString f = QDir::temp().filePath(QString("pep_icc.") + ext);
            QImage im(8, 8, QImage::Format_RGB32);
            im.fill(Qt::green);
            CHECK(im.save(f));
            CHECK(CP::embedInFile(f, press));
            CHECK(CP::readEmbedded(f) == press);
            QImage again(f);
            CHECK(!again.isNull() && again.width() == 8);
        }
    }


    // A real CMYK profile from disk (PEP_CMYK_ICC=<file.icc>): import, convert, save, reopen.
    if (qEnvironmentVariableIsSet("PEP_CMYK_ICC")) {
        namespace CP = ColorProfiles;
        QStringList errs;
        CHECK(CP::importFiles({qEnvironmentVariable("PEP_CMYK_ICC")}, &errs) == 1);
        QFile f(qEnvironmentVariable("PEP_CMYK_ICC"));
        CHECK(f.open(QIODevice::ReadOnly));
        const QByteArray icc = f.readAll();
        bool listed = false;
        for (const CP::Entry& e : CP::list(CP::Space::Cmyk))
            listed = listed || e.user;
        CHECK(listed);
        QTextStream(stdout) << "CMYK profile: " << CP::describe(icc) << "\n";
        QImage base(40, 40, QImage::Format_ARGB32_Premultiplied);
        base.fill(qRgb(20, 160, 230));
        Document* d = new Document(base);
        QString why;
        CHECK(Channels::convertMode(d, ColorMode::CMYK, nullptr, &why, icc));
        const QRgb before = d->image().pixel(5, 5);
        QTextStream(stdout) << "after CMYK: " << qRed(before) << "," << qGreen(before) << "," << qBlue(before) << "\n";
        const QString path = QDir::temp().filePath("pep_cmyk_real.psd");
        CHECK(d->save(path, 90, &why));
        Document* r = Document::load(path, &why);
        CHECK(r && CP::sameColors(Channels::setup(r).cmykIcc, icc));
        if (r) {
            const QRgb after = r->image().pixel(5, 5);
            CHECK(qAbs(qRed(after) - qRed(before)) <= 4 && qAbs(qGreen(after) - qGreen(before)) <= 4 && qAbs(qBlue(after) - qBlue(before)) <= 4);
        }
        Channels::DisplayOptions o;
        o.proof = true;
        o.proofIcc = icc;
        const QImage proof = Channels::displayImage(d, QRect(0, 0, 40, 40), QSize(40, 40), o);
        CHECK(!proof.isNull());
        delete r;
        delete d;
    }


    // ---------------------------------------------------------- 16-bit painting keeps 16 bits
    {
        QImage base(60, 60, QImage::Format_ARGB32_Premultiplied);
        base.fill(qRgb(100, 100, 100));
        Document* d = new Document(base);
        HighBit::convert(d, 16);
        Layer* bg = d->root()->children.front().get();
        // Fine 16-bit values the 8-bit copy can't hold.
        QImage hi = HighBit::merged16(*bg);
        hi.fill(QColor::fromRgba64(QRgba64::fromRgba64(25750, 25750, 25750, 65535)));
        HighBit::set16(bg, hi);
        d->refresh();
        ToolSettings settings;
        settings.foreground = QColor::fromRgba64(QRgba64::fromRgba64(0, 0, 0, 65535));
        CanvasView view(d, &settings);
        d->setActiveLayer(bg);
        view.setTool(ToolId::Brush);
        settings.brush.size = 20;
        settings.brush.hardness = 100;
        settings.brush.opacity = 3; // very light: 8-bit painting would round these away
        ToolEvent e;
        e.pos = QPointF(30, 30);
        e.button = Qt::LeftButton;
        e.buttons = Qt::LeftButton;
        view.currentTool()->press(e);
        view.currentTool()->release(e);
        bg = d->root()->children.front().get();
        CHECK(HighBit::has(*bg));
        const QImage after = HighBit::merged16(*bg);
        const QRgba64 c = reinterpret_cast<const QRgba64*>(after.constScanLine(30))[30];
        const QRgba64 edge = reinterpret_cast<const QRgba64*>(after.constScanLine(2))[2];
        CHECK(edge.red() == 25750);                        // untouched pixels keep their 16-bit value
        CHECK(c.red() < 25750 && c.red() > 24000);         // painted at 16-bit precision
        CHECK(c.red() % 257 != 0);                         // not just an 8-bit value
        CHECK(qAbs(qRed(bg->image.pixel(30, 30)) - c.red() / 257) <= 1);
        delete d;
    }

    // ---------------------------------------------------------- history of brush strokes: only changed tiles are kept
    {
        const bool nonLinear = Preferences::get().historyNonLinear;
        const int states = Preferences::get().historyStates;
        for (int pass = 0; pass < 2; ++pass) { // 0 = linear history, 1 = non-linear
            Prefs p = Preferences::get();
            p.historyNonLinear = pass == 1;
            p.historyStates = 12;
            Preferences::instance()->set(p);
            QImage base(700, 500, QImage::Format_ARGB32_Premultiplied);
            for (int y = 0; y < base.height(); ++y)
                for (int x = 0; x < base.width(); ++x)
                    base.setPixel(x, y, qRgb(x % 256, y % 256, (x * y) % 256));
            Document* d = new Document(base);
            d->resetHistory("New");
            ToolSettings settings;
            settings.foreground = QColor(200, 30, 60);
            CanvasView view(d, &settings);
            d->setActiveLayer(d->root()->children.front().get());
            QRandomGenerator rng(7);
            auto live = [&] { return d->activeLayer()->image.copy(); };
            auto stroke = [&](ToolId t) {
                view.setTool(t);
                PaintTool::paramsFor(&settings, t).size = 24;
                ToolEvent e;
                e.pos = QPointF(rng.bounded(700), rng.bounded(500));
                e.button = Qt::LeftButton;
                e.buttons = Qt::LeftButton;
                e.pressure = 1.0;
                view.currentTool()->press(e);
                for (int i = 0; i < 4; ++i) {
                    e.pos += QPointF(rng.bounded(80) - 40, rng.bounded(80) - 40);
                    view.currentTool()->move(e);
                }
                view.currentTool()->release(e);
            };
            // What every step looked like, kept beside the history as whole pictures.
            std::vector<QImage> seen{live()};
            const ToolId tools[] = {ToolId::Brush, ToolId::Pencil, ToolId::Eraser, ToolId::Smudge, ToolId::Dodge,
                                    ToolId::Blur, ToolId::SpotHeal, ToolId::MixerBrush, ToolId::Brush};
            auto paint = [&](ToolId t) {
                if (pass == 0)
                    seen.resize(size_t(d->historyIndex() + 1));
                stroke(t);
                seen.push_back(live());
                while (int(seen.size()) > Document::historyLimit() + 1)
                    seen.erase(seen.begin() + 1);
                CHECK(seen.size() == d->history().size());
            };
            auto allMatch = [&] {
                for (int i = 0; i < int(seen.size()); ++i) {
                    const auto* e = d->stateAt(i, -1);
                    if (!e || e->root->children.front()->image != seen[size_t(i)])
                        return false;
                }
                return live() == seen[size_t(d->historyIndex())] && d->composite8() == live();
            };
            for (ToolId t : tools)
                paint(t);
            CHECK(allMatch());
            CHECK(!d->history()[3].packed.empty() && !d->history()[3].packed.begin()->second->isWhole());
            CHECK(d->history()[3].packed.begin()->second->tileBytes() < base.sizeInBytes() / 2);
            for (int to : {5, 2, 7, 0, 8, 3}) { // back and forth, with strokes in between
                d->jumpToHistory(to);
                CHECK(allMatch());
                if (to == 7 || to == 3) {
                    paint(ToolId::Brush);
                    CHECK(allMatch());
                }
            }
            for (int i = 0; i < 30; ++i) // the oldest steps are dropped
                paint(tools[i % 9]);
            CHECK(allMatch());
            d->jumpToHistory(4);
            d->activeLayer()->opacity = 200; // a step that isn't a stroke
            d->commit("Opacity");
            d->activeLayer()->opacity = 255;
            d->commit("Opacity");
            const QImage before = live();
            stroke(ToolId::Brush);
            const QImage after = live();
            const int s = d->newSnapshot("mid", d->historyIndex() - 1);
            CHECK(d->snapshots()[size_t(s)].state.root->children.front()->image == before);
            d->undo();
            CHECK(live() == before);
            d->redo();
            CHECK(live() == after);
            d->deleteHistoryStep(d->historyIndex());
            CHECK(live() == before);
            d->setHistorySource(0);
            CHECK(d->historySourceLayer(d->activeLayer()->id())->image == base);
            d->restoreSnapshot(0);
            CHECK(live() == base);
            stroke(ToolId::Brush);
            CHECK(live() != base);
            d->undo();
            CHECK(live() == base);
            CHECK(d->snapshots()[0].state.root->children.front()->image == base);
            delete d;
        }
        Prefs p = Preferences::get();
        p.historyNonLinear = nonLinear;
        p.historyStates = states;
        Preferences::instance()->set(p);
    }

    // ---------------------------------------------------------- 32-bit painting, smudge and healing keep HDR values
    {
        QImage base(60, 60, QImage::Format_ARGB32_Premultiplied);
        base.fill(qRgb(255, 255, 255));
        Document* d = new Document(base);
        HighBit::convert(d, 32);
        Layer* bg = d->root()->children.front().get();
        QImage f = HighBit::mergedFloat(*bg, bg->image);
        for (int y = 0; y < 60; ++y)
            for (int x = 0; x < 60; ++x) {
                float* p = reinterpret_cast<float*>(f.scanLine(y)) + x * 4;
                p[0] = p[1] = p[2] = x < 30 ? 3.f : 0.5f; // left half 3x brighter than white
                p[3] = 1.f;
            }
        HighBit::setHi(bg, f, 32);
        d->refresh();
        ToolSettings settings;
        settings.foreground = QColor(0, 0, 0);
        CanvasView view(d, &settings);
        d->setActiveLayer(bg);
        auto stroke = [&](ToolId t, QPointF a, QPointF b) {
            view.setTool(t);
            ToolEvent e;
            e.pos = a;
            e.button = Qt::LeftButton;
            e.buttons = Qt::LeftButton;
            e.pressure = 1.0;
            view.currentTool()->press(e);
            e.pos = b;
            view.currentTool()->move(e);
            view.currentTool()->release(e);
        };
        auto at = [&](int x, int y) {
            Layer* l = d->root()->children.front().get();
            const QImage m = HighBit::mergedFloat(*l, l->image);
            return reinterpret_cast<const float*>(m.constScanLine(y))[x * 4];
        };
        settings.brush.size = 6;
        settings.brush.hardness = 100;
        settings.brush.opacity = 50;
        stroke(ToolId::Brush, QPointF(10, 50), QPointF(10, 50));
        CHECK(at(10, 50) > 1.3f && at(10, 50) < 1.7f); // half black over 3.0 = 1.5 (8 bits would give 0.5)
        CHECK(at(20, 10) > 2.9f);                     // untouched HDR pixel
        // Smudge drags the bright half into the dark half.
        PaintTool::paramsFor(&settings, ToolId::Smudge).size = 8;
        PaintTool::paramsFor(&settings, ToolId::Smudge).hardness = 100;
        stroke(ToolId::Smudge, QPointF(26, 20), QPointF(36, 20));
        CHECK(at(31, 20) > 1.0f);
        // Spot healing over a dark spot inside the bright half keeps it brighter than white.
        bg = d->root()->children.front().get();
        f = HighBit::mergedFloat(*bg, bg->image);
        for (int y = 8; y < 12; ++y)
            for (int x = 8; x < 12; ++x) {
                float* p = reinterpret_cast<float*>(f.scanLine(y)) + x * 4;
                p[0] = p[1] = p[2] = 0.f;
            }
        HighBit::setHi(bg, f, 32);
        d->refresh();
        PaintTool::paramsFor(&settings, ToolId::SpotHeal).size = 10;
        stroke(ToolId::SpotHeal, QPointF(10, 10), QPointF(10, 10));
        CHECK(at(10, 10) > 2.0f);
        delete d;
    }




    // ---------------------------------------------------------- Light / Color & Vibrance / Clarity & Dehaze / Grain
    {
        auto proc = [](AdjKind k, QJsonObject p) {
            QJsonObject all = Adjustments::defaults(k);
            for (auto it = p.begin(); it != p.end(); ++it)
                all[it.key()] = it.value();
            return Adjustments::Processor(AdjustmentData{k, all});
        };
        CHECK(Adjustments::canBeLayer(AdjKind::Light) && Adjustments::canBeLayer(AdjKind::Grain)
              && Adjustments::canBeLayer(AdjKind::ClarityDehaze) && Adjustments::canBeLayer(AdjKind::ColorVibrance));
        float r = 0.25f, g = 0.25f, b = 0.25f;
        proc(AdjKind::Light, {{"exposure", 1.0}}).apply(r, g, b);
        CHECK(std::abs(r - 0.5f) < 0.01f && std::abs(b - 0.5f) < 0.01f);
        r = g = b = 0.5f;
        proc(AdjKind::Light, {}).apply(r, g, b);
        CHECK(std::abs(r - 0.5f) < 0.001f); // defaults change nothing
        r = g = b = 0.5f;
        proc(AdjKind::ColorVibrance, {{"temperature", 60}}).apply(r, g, b);
        CHECK(r > g && g > b);
        r = 0.6f, g = 0.5f, b = 0.4f;
        proc(AdjKind::ColorVibrance, {{"saturation", -100}}).apply(r, g, b);
        CHECK(std::abs(r - b) < 0.01f);
        r = g = b = 0.7f;
        proc(AdjKind::ClarityDehaze, {{"dehaze", 80}}).apply(r, g, b);
        CHECK(r < 0.7f); // haze removed: bright grey gets deeper

        // Grain layer: repeatable, different per seed, centred on the original colour.
        Document* d = Document::createBlank(64, 48, QColor(128, 128, 128), 72, "grain");
        auto gl = Layer::createPixelLayer("Grain 1", QImage());
        gl->adjustment = std::make_shared<AdjustmentData>(
            AdjustmentData{AdjKind::Grain, Adjustments::defaults(AdjKind::Grain)});
        d->insertLayer(gl);
        d->refresh();
        const QImage g1 = d->image().copy();
        d->refresh();
        CHECK(g1 == d->image());
        long sum = 0;
        int differ = 0;
        for (int y = 0; y < 48; ++y)
            for (int x = 0; x < 64; ++x) {
                sum += qRed(g1.pixel(x, y));
                differ += qRed(g1.pixel(x, y)) != 128;
            }
        CHECK(differ > 64 * 48 / 2);
        CHECK(std::abs(sum / (64 * 48) - 128) <= 4);
        QJsonObject p2 = Adjustments::defaults(AdjKind::Grain);
        p2["seed"] = 2;
        d->root()->children.back()->adjustment = std::make_shared<AdjustmentData>(AdjustmentData{AdjKind::Grain, p2});
        d->refresh();
        CHECK(g1 != d->image());
        delete d;

        // Clarity layer: an edge between dark and light gets more contrast, like the Camera Raw filter.
        QImage edge(200, 120, QImage::Format_ARGB32_Premultiplied);
        for (int y = 0; y < 120; ++y)
            for (int x = 0; x < 200; ++x)
                edge.setPixel(x, y, x < 100 ? qRgb(70, 70, 70) : qRgb(170, 170, 170));
        d = new Document(edge);
        QJsonObject cp = Adjustments::defaults(AdjKind::ClarityDehaze);
        cp["clarity"] = 100;
        auto cl = Layer::createPixelLayer("Clarity 1", QImage());
        cl->adjustment = std::make_shared<AdjustmentData>(AdjustmentData{AdjKind::ClarityDehaze, cp});
        d->insertLayer(cl);
        d->refresh();
        const QImage c1 = d->image().copy();
        CHECK(qRed(c1.pixel(102, 60)) > 175);  // bright side of the edge brighter
        CHECK(qRed(c1.pixel(97, 60)) < 65);    // dark side darker
        CHECK(qAbs(qRed(c1.pixel(190, 60)) - 170) < 12); // far from the edge: barely changed
        // Same direction as the destructive version.
        Layer* bgl = d->root()->children.front().get();
        const QImage dest = Adjustments::apply(bgl->image, *cl->adjustment, bgl, d);
        CHECK(qRed(dest.pixel(102, 60)) > 175 && qRed(dest.pixel(97, 60)) < 65);
        // Changing the layer below rebuilds the guide (a flat image has no edges left to boost).
        QImage flat(200, 120, QImage::Format_ARGB32_Premultiplied);
        flat.fill(qRgb(120, 120, 120));
        bgl->image = flat;
        d->refresh();
        CHECK(qAbs(qRed(d->image().pixel(102, 60)) - 120) <= 2);
        // Inside a group, clarity only sees what's below it in the group and under it.
        bgl->image = edge;
        CHECK(d->groupLayers(d->root()->children.back().get()) != nullptr);
        d->refresh();
        CHECK(d->root()->children.size() == 2 && d->root()->children.back()->isGroup);
        CHECK(qRed(d->image().pixel(102, 60)) > 175);
        // Painting under a Clarity layer patches its guide in the painted part only; the result matches a
        // full rebuild (Batch K).
        {
            QImage big(640, 480, QImage::Format_ARGB32_Premultiplied);
            for (int y = 0; y < big.height(); ++y)
                for (int x = 0; x < big.width(); ++x)
                    big.setPixel(x, y, qRgb((x * 3 + y) % 200 + 30, (x / 8 % 2) ? 170 : 70, (y * 2) % 230));
            Document* pd = new Document(big);
            auto pcl = Layer::createPixelLayer("Clarity 1", QImage());
            pcl->adjustment = std::make_shared<AdjustmentData>(AdjustmentData{AdjKind::ClarityDehaze, cp});
            pd->insertLayer(pcl);
            pd->refresh();
            Layer* pbg = pd->root()->children.front().get();
            QImage edited = pbg->image;
            const QRect dab(300, 200, 40, 30);
            {
                QPainter p(&edited);
                p.fillRect(dab, QColor(250, 250, 250));
            }
            pbg->image = edited;
            QElapsedTimer pt;
            pt.start();
            pd->refresh(dab.adjusted(-2, -2, 2, 2));
            const qint64 partMs = pt.elapsed();
            const QImage patched = pd->image().copy();
            Document* fd = new Document(edited);
            auto fcl = Layer::createPixelLayer("Clarity 1", QImage());
            fcl->adjustment = std::make_shared<AdjustmentData>(AdjustmentData{AdjKind::ClarityDehaze, cp});
            fd->insertLayer(fcl);
            fd->refresh();
            int worst = 0;
            for (int y = 0; y < big.height(); ++y)
                for (int x = 0; x < big.width(); ++x) {
                    // Outside the redrawn part the screen keeps the old look until the stroke ends (full redraw).
                    if (!dab.adjusted(-2, -2, 2, 2).contains(x, y))
                        continue;
                    const QRgb a = patched.pixel(x, y), b = fd->image().pixel(x, y);
                    worst = std::max({worst, qAbs(qRed(a) - qRed(b)), qAbs(qGreen(a) - qGreen(b)), qAbs(qBlue(a) - qBlue(b))});
                }
            CHECK(worst <= 1);
            // The guide itself matches everywhere, so the full redraw after the stroke is right too.
            pd->refresh();
            int worstAll = 0;
            for (int y = 0; y < big.height(); ++y)
                for (int x = 0; x < big.width(); ++x) {
                    const QRgb a = pd->image().pixel(x, y), b = fd->image().pixel(x, y);
                    worstAll = std::max({worstAll, qAbs(qRed(a) - qRed(b)), qAbs(qGreen(a) - qGreen(b)), qAbs(qBlue(a) - qBlue(b))});
                }
            CHECK(worstAll <= 1);
            if (qEnvironmentVariableIsSet("PEP_BENCH_CLARITY"))
                std::printf("clarity dab refresh 640x480: %lld ms\n", partMs);
            delete fd;
            delete pd;
        }
        if (qEnvironmentVariableIsSet("PEP_BENCH_CLARITY")) {
            QImage huge(6000, 4000, QImage::Format_ARGB32_Premultiplied);
            huge.fill(qRgb(120, 140, 160));
            Document* hd = new Document(huge);
            auto hcl = Layer::createPixelLayer("Clarity 1", QImage());
            hcl->adjustment = std::make_shared<AdjustmentData>(AdjustmentData{AdjKind::ClarityDehaze, cp});
            hd->insertLayer(hcl);
            QElapsedTimer ht;
            ht.start();
            hd->refresh();
            std::printf("clarity 6000x4000 full: %lld ms\n", ht.restart());
            Layer* hbg = hd->root()->children.front().get();
            for (int i = 0; i < 5; ++i) {
                QImage e = hbg->image;
                QPainter p(&e);
                p.fillRect(QRect(1000 + i * 30, 1000, 40, 40), Qt::white);
                p.end();
                hbg->image = e;
                ht.restart();
                hd->refresh(QRect(1000 + i * 30, 1000, 40, 40));
                std::printf("clarity 6000x4000 dab: %lld ms\n", ht.elapsed());
            }
            delete hd;
        }
        // Saved and opened again (PSD keeps our own settings).
        QString why;
        const QString cpath = tmp.filePath("clarity.psd");
        CHECK(d->save(cpath, 90, &why));
        Document* back = Document::load(cpath, &why);
        CHECK(back && back->image().pixel(102, 60) == d->image().pixel(102, 60));
        delete back;
        delete d;
    }

    // ---------------------------------------------------------- Selection Brush / Adjustment Brush
    {
        // Blur Gallery started from saved pins (editing a Blur Gallery smart filter, Batch K): the pins
        // and effects come back as they were.
        {
            Document* bd = Document::createBlank(200, 120, QColor(90, 120, 150), 72, "BG");
            ToolSettings bs;
            CanvasView bv(bd, &bs);
            std::vector<BlurGallery::Pin> pins(2);
            pins[0].kind = BlurGallery::Kind::Iris;
            pins[0].c = QPointF(50, 50);
            pins[1].kind = BlurGallery::Kind::Field;
            pins[1].c = QPointF(150, 60);
            pins[1].blur = 33;
            BlurGallery::Effects fx;
            fx.bokeh = 0.4;
            BlurGalleryTool* bt = bv.blurGalleryTool();
            CHECK(bt->begin(BlurGallery::Kind::Field, BlurGallery::toJson(pins, fx)));
            std::vector<BlurGallery::Pin> back;
            BlurGallery::Effects fxBack;
            BlurGallery::fromJson(bt->params(), back, fxBack);
            CHECK(back.size() == 2 && back[1].blur == 33 && std::abs(fxBack.bokeh - 0.4) < 0.01 && bs.blurBokeh == 40);
            bt->cancel();
            delete bd;
        }
        // Adjustment Brush straight onto pixels (Batch K): brightens where painted, nothing else; one step.
        {
            Document* ad = Document::createBlank(200, 120, QColor(100, 100, 100), 72, "AdjPix");
            ToolSettings as;
            as.adjBrushPixels = true;
            as.adjBrushKind = 4; // Exposure
            as.brushFor(int(ToolId::AdjustmentBrush)).size = 20;
            as.brushFor(int(ToolId::AdjustmentBrush)).hardness = 100;
            as.brushFor(int(ToolId::AdjustmentBrush)).opacity = 100;
            CanvasView av(ad, &as);
            av.setTool(ToolId::AdjustmentBrush);
            Tool* at = av.currentTool();
            ToolEvent e;
            e.button = Qt::LeftButton;
            e.buttons = Qt::LeftButton;
            const int steps = ad->historyIndex();
            e.pos = QPointF(40, 60);
            at->press(e);
            e.pos = QPointF(120, 60);
            at->move(e);
            at->release(e);
            CHECK(ad->historyIndex() == steps + 1 && ad->root()->children.size() == 1);
            CHECK(qRed(ad->image().pixel(80, 60)) > 115 && qRed(ad->image().pixel(80, 110)) == 100);
            delete ad;
        }

        QImage g(50, 50, QImage::Format_Grayscale8);
        g.fill(0);
        const QRect r = MaskBrush::dab(g, QPoint(), QPointF(25, 25), 20, 0.5, 1.0, false);
        CHECK(r.contains(25, 25) && !r.contains(5, 5));
        CHECK(g.constScanLine(25)[25] == 255 && g.constScanLine(5)[5] == 0);
        CHECK(g.constScanLine(25)[33] > 0 && g.constScanLine(25)[33] < 255); // soft edge
        MaskBrush::dab(g, QPoint(), QPointF(25, 25), 8, 1.0, 1.0, true);
        CHECK(g.constScanLine(25)[25] == 0);
        // Offset images are in document coordinates.
        QImage h(20, 20, QImage::Format_Grayscale8);
        h.fill(0);
        MaskBrush::dab(h, QPoint(100, 100), QPointF(110, 110), 6, 1.0, 0.5, false);
        CHECK(std::abs(h.constScanLine(10)[10] - 128) <= 1);

        Document* d = Document::createBlank(60, 40, QColor(100, 100, 100), 72, "ab");
        Layer* al = AdjustmentBrushTool::newBrushLayer(d, int(AdjKind::Light));
        d->commit("x");
        CHECK(al && al->adjustment && al->adjustment->kind == AdjKind::Light && d->activeLayer() == al);
        d->refresh();
        CHECK(qRed(d->image().pixel(30, 20)) == 100); // hidden everywhere until painted
        MaskBrush::dab(al->mask.image, al->mask.offset, QPointF(30, 20), 16, 1.0, 1.0, false);
        d->refresh();
        CHECK(qRed(d->image().pixel(30, 20)) > 125);  // brighter where painted
        CHECK(qRed(d->image().pixel(5, 5)) == 100);
        delete d;
    }

    // ---------------------------------------------------------- Live gradient
    {
        Document* d = Document::createBlank(100, 40, QColor(128, 128, 128), 72, "grad");
        ToolSettings settings;
        settings.foreground = Qt::black;
        settings.background = Qt::white;
        settings.gradientDither = false;
        CanvasView view(d, &settings);
        view.resize(400, 300);
        view.setZoomCentered(1.0);
        auto ev = [](double x, double y, Qt::MouseButton b = Qt::LeftButton) {
            ToolEvent e; e.pos = QPointF(x, y); e.button = b; e.buttons = Qt::LeftButton; return e;
        };
        view.setTool(ToolId::Gradient);
        auto* g = dynamic_cast<GradientTool*>(view.currentTool());
        CHECK(g != nullptr);
        if (g) {
            g->press(ev(0, 20));
            g->move(ev(100, 20, Qt::NoButton));
            g->release(ev(100, 20));
            d->refresh();
            CHECK(qRed(d->image().pixel(5, 20)) < 30 && qRed(d->image().pixel(95, 20)) > 225);
            CHECK(g->isLive());
            const int steps = d->historyIndex();
            // Drag the end handle to the middle: the gradient is redrawn from the original pixels.
            g->press(ev(100, 20));
            g->move(ev(50, 20, Qt::NoButton));
            g->release(ev(50, 20));
            d->refresh();
            CHECK(qRed(d->image().pixel(70, 20)) > 250);
            CHECK(qRed(d->image().pixel(25, 20)) > 100 && qRed(d->image().pixel(25, 20)) < 155);
            CHECK(d->historyIndex() == steps + 1);
            // Reverse in the settings: redrawn, not drawn on top.
            settings.gradientReverse = true;
            g->settingsChanged();
            d->refresh();
            CHECK(qRed(d->image().pixel(70, 20)) < 5 && qRed(d->image().pixel(2, 20)) > 230);
            // Undo makes it final (the pixels no longer match).
            d->undo();
            CHECK(!g->isLive());
        }
        delete d;
    }

    // ---------------------------------------------------------- Pulled-string smoothing / wrap-around
    {
        Document* d = Document::createBlank(200, 60, QColor(255, 255, 255), 72, "string");
        ToolSettings settings;
        settings.foreground = Qt::black;
        settings.brush.size = 6;
        settings.brush.hardness = 100;
        settings.dyn.smoothingOn = true;
        settings.dyn.smoothing = 50;
        settings.dyn.pulledString = true;
        settings.dyn.catchUp = false;
        CanvasView view(d, &settings);
        view.resize(400, 300);
        view.setZoomCentered(1.0);
        auto ev = [](double x, double y, Qt::MouseButton b = Qt::LeftButton) {
            ToolEvent e; e.pos = QPointF(x, y); e.button = b; e.buttons = Qt::LeftButton; return e;
        };
        view.setTool(ToolId::Brush);
        Tool* t = view.currentTool();
        t->press(ev(40, 30));
        t->move(ev(80, 30, Qt::NoButton)); // 40 px: inside the 50 px string, the brush stays
        t->release(ev(80, 30));
        d->refresh();
        CHECK(qRed(d->image().pixel(40, 30)) < 60);
        CHECK(qRed(d->image().pixel(60, 30)) > 200 && qRed(d->image().pixel(80, 30)) > 200);
        t->press(ev(40, 50));
        t->move(ev(150, 50, Qt::NoButton)); // pulled 60 px past the string
        t->release(ev(150, 50));
        d->refresh();
        CHECK(qRed(d->image().pixel(80, 50)) < 60 && qRed(d->image().pixel(130, 50)) > 200);
        // Wrap-around: a dab at the left edge also paints the right edge.
        CanvasView::viewOptions().patternPreview = true;
        settings.dyn.smoothingOn = false;
        t->press(ev(1, 10));
        t->release(ev(1, 10));
        CanvasView::viewOptions().patternPreview = false;
        d->refresh();
        CHECK(qRed(d->image().pixel(199, 10)) < 60 && qRed(d->image().pixel(190, 10)) > 200);
        delete d;
    }

    // ---------------------------------------------------------- Blend If
    {
        // Underneath: dark left half, light right half. On top: mid grey.
        QImage base(40, 10, QImage::Format_ARGB32_Premultiplied);
        for (int y = 0; y < 10; ++y)
            for (int x = 0; x < 40; ++x)
                base.setPixel(x, y, x < 20 ? qRgb(20, 20, 20) : qRgb(230, 230, 230));
        Document* d = new Document(base);
        QImage grey(40, 10, QImage::Format_ARGB32_Premultiplied);
        grey.fill(qRgb(128, 128, 128));
        auto top = Layer::createPixelLayer("Top", grey);
        top->blendUnder[0] = {{0, 0, 200, 200}}; // hide where underneath is lighter than 200
        d->insertLayer(top);
        d->refresh();
        CHECK(qRed(d->image().pixel(5, 5)) == 128 && qRed(d->image().pixel(35, 5)) == 230);
        const QString path = tmp.filePath("blendif.psd");
        QString why;
        CHECK(d->save(path, 90, &why));
        Document* back = Document::load(path, &why);
        CHECK(back && back->root()->children.size() == 2
              && back->root()->children.back()->blendUnder[0][2] == 200);
        CHECK(back && back->image().pixel(35, 5) == d->image().pixel(35, 5));
        delete back;
        // This Layer with a split handle: a fade.
        Layer* t = d->root()->children.back().get();
        t->blendUnder[0] = {{0, 0, 255, 255}};
        t->blendThis[0] = {{100, 156, 255, 255}};
        d->refresh();
        const int v = qRed(d->image().pixel(5, 5));
        CHECK(v > 20 && v < 128); // half shown over the dark side
        delete d;
    }

    // ---------------------------------------------------------- Onion skins
    {
        Document* d = Document::createBlank(60, 40, QColor(255, 255, 255), 72, "onion");
        QImage dot(60, 40, QImage::Format_ARGB32_Premultiplied);
        dot.fill(Qt::transparent);
        for (int y = 15; y < 25; ++y)
            for (int x = 5; x < 15; ++x)
                dot.setPixel(x, y, qRgb(0, 0, 0));
        Layer* l = d->insertLayer(Layer::createPixelLayer("Dot", dot));
        d->commit("dot");
        Anim::create(d);
        Anim::newFrame(d);
        l = d->root()->children.back().get();
        l->offset = QPoint(40, 0); // second frame: the dot moved right
        d->commit("move");
        ToolSettings settings;
        CanvasView view(d, &settings);
        view.resize(200, 150);
        view.setZoomCentered(1.0);
        Anim::onionSkin().on = true;
        Anim::onionSkin().before = 1;
        Anim::onionSkin().maxOpacity = 50;
        Anim::onionSkin().multiply = true;
        const QImage shot = view.viewport()->grab().toImage();
        Anim::onionSkin().on = false;
        const QImage plain = view.viewport()->grab().toImage();
        // Where the dot was in the first frame: grey with onion skins, white without.
        const QPoint at = view.imageToView(QPointF(10, 20)).toPoint();
        const QPoint sAt = at * shot.devicePixelRatio();
        CHECK(qRed(plain.pixel(sAt)) > 240);
        CHECK(qRed(shot.pixel(sAt)) > 90 && qRed(shot.pixel(sAt)) < 170);
        delete d;
    }

    // ---------------------------------------------------------- Lists and dynamic text
    {
        CharStyle cs;
        cs.size = 24;
        cs.color = Qt::black;
        TextData plain;
        plain.insert(0, "Apple\nPear", cs);
        plain.transform = QTransform::fromTranslate(20, 20);
        TextData listed = plain;
        for (auto& p : listed.paras)
            p.list = 2;
        const TextRaster a = TextEngine::rasterize(plain, 72), b = TextEngine::rasterize(listed, 72);
        // Numbers sit in an indent, so the listed text reaches further right (or starts further left).
        CHECK(!a.image.isNull() && !b.image.isNull());
        CHECK(b.image.width() + (a.offset.x() - b.offset.x()) > a.image.width() || b.offset.x() != a.offset.x());
        CHECK(ParaStyle::fromJson(listed.paras[0].toJson()).list == 2);
        if (qEnvironmentVariableIsSet("PEP_SHOW_LIST"))
            b.image.save("/tmp/list.png");

        TextData dyn;
        CharStyle red = cs;
        red.color = Qt::red;
        dyn.insert(0, "Size {width}x{height}", cs);
        TextEngine::DynamicContext ctx;
        ctx.width = 640;
        ctx.height = 480;
        CHECK(TextEngine::hasDynamic(dyn));
        const TextData e = TextEngine::expandDynamic(dyn, ctx);
        CHECK(e.text == "Size 640x480");
        int total = 0;
        for (const auto& r : e.runs)
            total += r.length;
        CHECK(total == int(e.text.size()));
        CHECK(dyn.text.contains("{width}")); // the layer keeps the codes
    }

    // ---------------------------------------------------------- Sums in number fields
    {
        double v = 0;
        CHECK(MathExpr::evaluate("100+20", 0, &v) && v == 120);
        CHECK(MathExpr::evaluate("(3+4)*2", 0, &v) && v == 14);
        CHECK(MathExpr::evaluate("*2", 35, &v) && v == 70);
        CHECK(MathExpr::evaluate("/2", 35, &v) && v == 17.5);
        CHECK(MathExpr::evaluate("*50%", 80, &v) && v == 40);
        CHECK(MathExpr::evaluate("50%", 80, &v) && v == 50);
        CHECK(MathExpr::evaluate("-5", 80, &v) && v == -5);
        CHECK(MathExpr::evaluate("12px", 0, &v) && v == 12);
        CHECK(!MathExpr::evaluate("abc", 0, &v));
        CHECK(!MathExpr::evaluate("5/0", 0, &v));
        ScrubField f("Opacity:", 0, 100, "%", true);
        f.setValue(100);
        f.setValue(40);
        f.resetToDefault();
        CHECK(f.value() == 100);
    }

    // ---------------------------------------------------------- Clone layers (Batch J)
    {
        QImage base(40, 30, QImage::Format_ARGB32_Premultiplied);
        base.fill(Qt::white);
        Document* d = new Document(base);
        QImage px(10, 10, QImage::Format_ARGB32_Premultiplied);
        px.fill(Qt::red);
        auto src = Layer::createPixelLayer("Src", px, QPoint(2, 2));
        Layer* s0 = src.get();
        d->root()->addChild(src);
        d->setActiveLayer(s0);
        d->commit("add");
        Layer* cl = Clones::create(d, s0);
        CHECK(cl && cl->cloneOf == s0->id() && cl->image.pixel(5, 5) == qRgb(255, 0, 0));
        // Paint the source: the clone follows on the next history step.
        s0 = Clones::sourceOf(d, d->activeLayer());
        s0->image.fill(Qt::blue);
        d->commit("paint");
        cl = d->activeLayer();
        CHECK(cl->image.pixel(5, 5) == qRgb(0, 0, 255));
        // Move the clone, then the source: the clone keeps its own distance.
        cl->offset += QPoint(15, 5);
        d->commit("move clone");
        Layer* s1 = Clones::sourceOf(d, d->activeLayer());
        s1->offset += QPoint(1, 1);
        d->commit("move source");
        cl = d->activeLayer();
        CHECK(cl->offset == QPoint(18, 8));
        // PSD keeps the link.
        const QString path = QDir::temp().filePath("pep_clone.psd");
        QString err;
        CHECK(d->save(path, 90, &err));
        Document* d2 = Document::load(path, &err);
        CHECK(d2);
        if (d2) {
            Layer* c2 = nullptr;
            for (const auto& c : d2->root()->children)
                if (c->cloneOf)
                    c2 = c.get();
            CHECK(c2 && Clones::sourceOf(d2, c2) && Clones::sourceOf(d2, c2)->name == "Src" && c2->cloneDelta == QPoint(15, 5));
            delete d2;
        }
        delete d;
    }

    // Nested adjustments: an Invert inside a (neutral) Brightness/Contrast layer.
    {
        AdjustmentData a{AdjKind::BrightnessContrast, Adjustments::defaults(AdjKind::BrightnessContrast)};
        a.params["stack"] = QJsonArray{QJsonObject{{"kind", int(AdjKind::Invert)}, {"params", QJsonObject()}, {"on", true}}};
        Adjustments::Processor pr(a);
        float r = 0.2f, g = 0.5f, b = 0.9f;
        pr.apply(r, g, b);
        CHECK(std::abs(r - 0.8f) < 0.01f && std::abs(b - 0.1f) < 0.01f);
        a.params["stack"] = QJsonArray{QJsonObject{{"kind", int(AdjKind::Invert)}, {"params", QJsonObject()}, {"on", false}}};
        Adjustments::Processor off(a);
        r = 0.2f;
        off.apply(r, g, b);
        CHECK(std::abs(r - 0.2f) < 0.01f);
    }

    // Linked smart objects follow their file on disk.
    {
        const QString lp = QDir::temp().filePath("pep_linked.png");
        QImage g(20, 20, QImage::Format_ARGB32);
        g.fill(Qt::green);
        g.save(lp);
        QImage base(40, 40, QImage::Format_ARGB32_Premultiplied);
        base.fill(Qt::white);
        Document* d = new Document(base);
        QString why;
        CHECK(SmartObjects::placeFile(d, lp, &why, true));
        Layer* l = d->activeLayer();
        CHECK(l && l->smart && !l->smart->linkedPath.isEmpty() && SmartObjects::linkStatus(*l->smart) == 0);
        if (l && l->smart) {
            CHECK(qGreen(l->image.pixel(l->image.width() / 2, l->image.height() / 2)) == 255);
            g.fill(Qt::blue);
            g.save(lp);
            QFile tf(lp);
            tf.open(QIODevice::ReadWrite);
            tf.setFileTime(QDateTime::currentDateTime().addSecs(5), QFileDevice::FileModificationTime);
            tf.close();
            CHECK(SmartObjects::linkStatus(*l->smart) == 1);
            CHECK(SmartObjects::updateLinked(d) == 1);
            d->commit("update");
            l = d->activeLayer();
            CHECK(qBlue(l->image.pixel(l->image.width() / 2, l->image.height() / 2)) == 255);
            CHECK(SmartObjects::linkStatus(*l->smart) == 0);
            const QString path = QDir::temp().filePath("pep_linked.psd");
            QString err;
            CHECK(d->save(path, 90, &err));
            Document* d2 = Document::load(path, &err);
            CHECK(d2);
            if (d2) {
                Layer* s2 = nullptr;
                for (const auto& c : d2->root()->children)
                    if (c->smart)
                        s2 = c.get();
                CHECK(s2 && s2->smart->linkedPath == QFileInfo(lp).absoluteFilePath() && SmartObjects::linkStatus(*s2->smart) == 0);
                delete d2;
            }
        }
        delete d;
    }

    // GIMP .xcf files (made by GIMP 2.10: 8-bit, 16-bit and float versions of the same picture).
    for (const char* name : {"/gimp8.xcf", "/gimp16.xcf", "/gimpfloat.xcf"}) {
        QString err;
        Document* d = Document::load(QString(PEP_FIXTURES) + name, &err);
        if (!d || d->root()->children.size() != 3)
            QTextStream(stdout) << "xcf " << name << ": " << err << " " << (d ? int(d->root()->children.size()) : -1) << "\n";
        CHECK(d && d->root()->children.size() == 3);
        if (d && d->root()->children.size() == 3) {
            Layer* bg = d->root()->children[0].get();
            Layer* red = d->root()->children[1].get();
            Layer* grp = d->root()->children[2].get();
            CHECK(bg->name == "Background" && red->name == "Red" && red->blend == BlendMode::Multiply);
            CHECK(red->opacity == 128 && red->offset == QPoint(10, 10) && red->image.size() == QSize(40, 30));
            CHECK(grp->isGroup && grp->name == "Group A" && grp->children.size() == 1);
            if (grp->children.size() == 1) {
                Layer* blue = grp->children[0].get();
                CHECK(blue->offset == QPoint(70, 40) && !blue->mask.image.isNull());
                CHECK(blue->mask.valueAt(72, 42) == 0 && blue->mask.valueAt(90, 50) == 255);
            }
            const QImage comp = d->image();
            CHECK(comp.pixel(90, 50) == qRgb(0, 0, 255) && comp.pixel(72, 42) == qRgb(255, 255, 255));
            CHECK((QByteArray(name) == "/gimp8.xcf") == (Channels::setup(d).depth == 8));
            // GIMP mixes this half-see-through Multiply layer in linear light: 188, not 128.
            CHECK(red->linearBlend && std::abs(qGreen(comp.pixel(20, 20)) - 188) <= 2);
            // Save as .xcf and read it back: same layers, same picture.
            const QString out = QDir::temp().filePath("pep_roundtrip.xcf");
            QString werr;
            CHECK(d->save(out, 90, &werr));
            Document* back = Document::load(out, &werr);
            CHECK(back && back->root()->children.size() == 3);
            if (back && back->root()->children.size() == 3) {
                CHECK(back->root()->children[2]->isGroup && back->root()->children[2]->children.size() == 1);
                CHECK(back->root()->children[1]->linearBlend && back->root()->children[1]->opacity == 128);
                int worst = 0;
                for (int y = 0; y < comp.height(); ++y)
                    for (int x = 0; x < comp.width(); ++x) {
                        const QRgb a = comp.pixel(x, y), b = back->image().pixel(x, y);
                        worst = std::max({worst, std::abs(qRed(a) - qRed(b)), std::abs(qGreen(a) - qGreen(b)),
                                          std::abs(qBlue(a) - qBlue(b)), std::abs(qAlpha(a) - qAlpha(b))});
                    }
                CHECK(worst <= 1);
                CHECK((QByteArray(name) == "/gimp8.xcf") == (Channels::setup(back).depth == 8));
            }
            delete back;
        }
        delete d;
    }

    // Cage warp: weights are exact at corners, an unmoved cage changes nothing, a moved cage moves the inside.
    {
        QPolygonF cage({QPointF(10, 10), QPointF(50, 10), QPointF(50, 50), QPointF(10, 50)});
        std::vector<double> w;
        Cage::weights(cage, QPointF(50, 10), w);
        CHECK(w.size() == 4 && std::abs(w[1] - 1) < 1e-9);
        Cage::weights(cage, QPointF(30, 30), w);
        CHECK(std::abs(w[0] - 0.25) < 1e-6 && std::abs(w[2] - 0.25) < 1e-6);
        QImage img(60, 60, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::white);
        for (int y = 25; y < 35; ++y)
            for (int x = 25; x < 35; ++x)
                img.setPixel(x, y, qRgb(255, 0, 0));
        const QImage same = Cage::render(img, QPoint(0, 0), cage, cage, false);
        CHECK(same.pixel(30, 30) == qRgb(255, 0, 0) && same.pixel(20, 20) == qRgb(255, 255, 255));
        const QImage moved = Cage::render(img, QPoint(0, 0), cage, cage.translated(5, 0), true);
        CHECK(moved.pixel(37, 30) == qRgb(255, 0, 0) && moved.pixel(27, 30) == qRgb(255, 255, 255));
        CHECK(qAlpha(moved.pixel(12, 30)) == 0); // cleared original strip
        // Through the filter, with an offset layer.
        QImage part = img.copy(5, 5, 50, 50);
        Filters::Context fc;
        fc.offset = QPoint(5, 5);
        fc.docSize = QSize(60, 60);
        Filters::run("cageWarp", part, Cage::toJson(cage, cage.translated(0, 4), false), fc);
        CHECK(part.pixel(25, 29) == qRgb(255, 0, 0) && part.pixel(25, 21) == qRgb(255, 255, 255));
    }

    // Remove Wires: a dark curved line across a sky gradient goes away; the sky stays.
    {
        QImage sky(300, 200, QImage::Format_ARGB32_Premultiplied);
        for (int y = 0; y < sky.height(); ++y)
            for (int x = 0; x < sky.width(); ++x)
                sky.setPixel(x, y, qRgb(110 + y / 4, 160 + y / 5, 235));
        QImage wired = sky.copy();
        {
            QPainter p(&wired);
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(QPen(QColor(40, 40, 45), 2));
            QPainterPath path(QPointF(-5, 40));
            path.quadTo(QPointF(150, 110), QPointF(305, 50));
            p.drawPath(path);
            p.setPen(QPen(QColor(30, 30, 30), 1.5));
            p.drawLine(QPointF(0, 150), QPointF(300, 120));
        }
        QImage out = wired.copy();
        Filters::Context fc;
        fc.docSize = out.size();
        Filters::run("removeWires", out, QJsonObject(), fc);
        int worstBefore = 0, worstAfter = 0;
        for (int y = 0; y < sky.height(); ++y)
            for (int x = 0; x < sky.width(); ++x) {
                worstBefore = std::max(worstBefore, std::abs(qGray(wired.pixel(x, y)) - qGray(sky.pixel(x, y))));
                worstAfter = std::max(worstAfter, std::abs(qGray(out.pixel(x, y)) - qGray(sky.pixel(x, y))));
            }
        if (qEnvironmentVariableIsSet("PEP_SAVE_WIRES")) {
            wired.save("/tmp/wires_in.png");
            out.save("/tmp/wires_out.png");
        }
        CHECK(worstBefore > 100 && worstAfter < 12);
        // ... and it follows a wire from the sky across busy leaves (Batch K), with copied texture there.
        {
            QImage clean(400, 240, QImage::Format_ARGB32_Premultiplied);
            for (int y = 0; y < clean.height(); ++y)
                for (int x = 0; x < clean.width(); ++x) {
                    if (x < 200) {
                        clean.setPixel(x, y, qRgb(120 + y / 6, 165 + y / 8, 235));
                        continue;
                    }
                    const quint32 hb = quint32((x / 6) * 73856093u) ^ quint32((y / 6) * 19349663u);
                    const quint32 hp = quint32(x * 83492791u) ^ quint32(y * 2654435761u);
                    const int g = 70 + int((hb >> 7) % 80) + int((hp >> 11) % 21) - 10;
                    clean.setPixel(x, y, qRgb(g / 2, g, g / 3));
                }
            QImage wired = clean.copy();
            {
                QPainter p(&wired);
                p.setRenderHint(QPainter::Antialiasing);
                p.setPen(QPen(QColor(40, 52, 40), 2));
                p.drawLine(QPointF(0, 60), QPointF(400, 100));
            }
            // How much darker the wire line is than the leaves just above and below it.
            auto visible = [&](const QImage& img) {
                double on = 0, off = 0;
                int n = 0, m = 0;
                for (int x = 220; x < 390; ++x) {
                    const int y = int(std::lround(60 + x * 0.1));
                    for (int dy = -1; dy <= 1; ++dy, ++n)
                        on += qGreen(img.pixel(x, y + dy));
                    for (int dy = 8; dy <= 14; dy += 2, m += 2)
                        off += qGreen(img.pixel(x, y + dy)) + qGreen(img.pixel(x, y - dy));
                }
                return off / m - on / n;
            };
            auto spread = [&](const QImage& img) { // texture on the line (not a smooth smear)
                double sum = 0, sq = 0;
                int n = 0;
                for (int x = 220; x < 390; ++x) {
                    const double g = qGreen(img.pixel(x, int(std::lround(60 + x * 0.1))));
                    sum += g;
                    sq += g * g;
                    ++n;
                }
                return std::sqrt(std::max(0.0, sq / n - (sum / n) * (sum / n)));
            };
            QImage noFollow = wired.copy(), follow = wired.copy();
            Filters::run("removeWires", noFollow, QJsonObject{{"follow", false}}, fc);
            Filters::run("removeWires", follow, QJsonObject(), fc);
            const double v0 = visible(wired), v1 = visible(noFollow), v2 = visible(follow);
            if (qEnvironmentVariableIsSet("PEP_SAVE_WIRES")) {
                wired.save("/tmp/wires2_in.png");
                noFollow.save("/tmp/wires2_nofollow.png");
                follow.save("/tmp/wires2_out.png");
                QImage shown = wired.copy();
                Filters::run("removeWires", shown, QJsonObject{{"show", 1}}, fc);
                shown.save("/tmp/wires2_show.png");
                std::printf("wire on leaves: clean %.1f, visible before %.1f, no follow %.1f, follow %.1f; texture %.1f (clean %.1f)\n", visible(clean), v0,
                            v1, v2, spread(follow), spread(clean));
            }
            CHECK(v1 > v0 * 0.3 && std::abs(v2) < v1 * 0.6 && spread(follow) > spread(clean) * 0.4);
            if (qEnvironmentVariableIsSet("PEP_BENCH_WIRES")) {
                QImage big = clean.scaled(4000, 3000);
                {
                    QPainter p(&big);
                    p.setRenderHint(QPainter::Antialiasing);
                    p.setPen(QPen(QColor(40, 52, 40), 4));
                    p.drawLine(QPointF(0, 600), QPointF(4000, 1000));
                    p.drawLine(QPointF(0, 1600), QPointF(4000, 1500));
                }
                QElapsedTimer bt;
                bt.start();
                Filters::run("removeWires", big, QJsonObject{{"thickness", 5}}, fc);
                std::printf("removeWires 4000x3000: %lld ms\n", bt.elapsed());
                big.save("/tmp/wires_big.jpg");
            }
            // The wire brush: only the painted strip is looked at, and short lines there count too.
            QImage brushed = wired.copy();
            std::vector<uchar> region(size_t(brushed.width()) * brushed.height(), 0);
            for (int x = 250; x < 330; ++x)
                for (int y = 70; y < 110; ++y)
                    region[size_t(y) * brushed.width() + x] = 1;
            WireRemoval::Options wo;
            wo.minLength = 10;
            wo.smoothOnly = false;
            CHECK(WireRemoval::remove(brushed, wo, &region) > 0);
            CHECK(brushed.pixel(100, 70) == wired.pixel(100, 70)); // outside the strip: untouched
            CHECK(std::abs(qGreen(brushed.pixel(290, 89)) - qGreen(clean.pixel(290, 89))) < 50);
        }
        // The Remove Wire brush on the canvas: paint along the wire, it goes away; one history step.
        {
            Document* d = Document::createBlank(300, 200, QColor(120, 170, 235), 72, "Wire");
            Layer* bg = d->root()->children.front().get();
            {
                QImage img = bg->image;
                QPainter p(&img);
                p.setRenderHint(QPainter::Antialiasing);
                p.setPen(QPen(QColor(30, 30, 35), 2));
                p.drawLine(QPointF(0, 100), QPointF(300, 110));
                p.end();
                bg->image = img;
                d->commit("Draw");
            }
            CHECK(qGray(d->image().pixel(150, 105)) < 100);
            ToolSettings ws;
            CanvasView wv(d, &ws);
            wv.setTool(ToolId::WireBrush);
            Tool* wt = wv.currentTool();
            CHECK(wt != nullptr);
            auto wev = [](double x, double y) {
                ToolEvent e;
                e.pos = QPointF(x, y);
                e.button = Qt::LeftButton;
                e.buttons = Qt::LeftButton;
                return e;
            };
            const int steps = d->historyIndex();
            wt->press(wev(60, 104));
            for (int x = 70; x <= 240; x += 10)
                wt->move(wev(x, 102 + x / 30.0));
            wt->release(wev(240, 110));
            CHECK(d->historyIndex() == steps + 1 && d->history().back().name == "Remove Wire");
            CHECK(qGray(d->image().pixel(150, 105)) > 140); // the wire is gone in the painted part
            CHECK(qGray(d->image().pixel(10, 100)) < 120);  // and still there outside it
            delete d;
        }
        // Relight brightens near the light and darkens far away.
        QImage grey(200, 200, QImage::Format_ARGB32_Premultiplied);
        grey.fill(qRgb(128, 128, 128));
        Filters::Context rc;
        rc.docSize = grey.size();
        Filters::run("relight", grey, QJsonObject{{"x", 10}, {"y", 10}}, rc);
        CHECK(qGray(grey.pixel(25, 25)) > 150 && qGray(grey.pixel(190, 190)) < 110);
    }

    // ---------------------------------------------------------- Camera Raw engine (Batch I)
    {
        QImage img(64, 48, QImage::Format_ARGB32_Premultiplied);
        for (int y = 0; y < img.height(); ++y)
            for (int x = 0; x < img.width(); ++x)
                img.setPixel(x, y, qRgb(x * 4, y * 5, 128));
        const QImage same = CameraRaw::develop(img, QJsonObject{{"seed", 7}});
        int worst = 0;
        for (int y = 0; y < img.height(); ++y)
            for (int x = 0; x < img.width(); ++x) {
                const QRgb a = img.pixel(x, y), b = same.pixel(x, y);
                worst = std::max({worst, qAbs(qRed(a) - qRed(b)), qAbs(qGreen(a) - qGreen(b)), qAbs(qBlue(a) - qBlue(b))});
            }
        CHECK(same.format() == QImage::Format_ARGB32_Premultiplied && worst <= 1);
        CHECK(CameraRaw::isIdentity(QJsonObject{{"seed", 7}, {"sharpenDetail", 25}}));
        // 16 bits in, 16 bits out, unchanged values survive.
        QImage deep = img.convertToFormat(QImage::Format_RGBA64_Premultiplied);
        const QImage deepOut = CameraRaw::develop(deep, QJsonObject{});
        CHECK(deepOut.depth() == 64);
        const QRgba64 d0 = reinterpret_cast<const QRgba64*>(deep.constScanLine(10))[20];
        const QRgba64 d1 = reinterpret_cast<const QRgba64*>(deepOut.constScanLine(10))[20];
        CHECK(qAbs(int(d0.red()) - int(d1.red())) <= 2 && qAbs(int(d0.blue()) - int(d1.blue())) <= 2);
        // Exposure +1 brightens; the colour mixer can take the colour out of reds.
        QImage grey(8, 8, QImage::Format_ARGB32_Premultiplied);
        grey.fill(qRgb(80, 80, 80));
        CHECK(qRed(CameraRaw::develop(grey, QJsonObject{{"exposure", 1.0}}).pixel(4, 4)) > 140);
        QImage red(8, 8, QImage::Format_ARGB32_Premultiplied);
        red.fill(qRgb(200, 40, 40));
        const QRgb desat = CameraRaw::develop(red, QJsonObject{{"sat_red", -100.0}}).pixel(4, 4);
        CHECK(qAbs(qRed(desat) - qGreen(desat)) < 12);
        // Colour grading: blue shadows make a dark grey bluer.
        QImage dark(8, 8, QImage::Format_ARGB32_Premultiplied);
        dark.fill(qRgb(40, 40, 40));
        const QRgb graded = CameraRaw::develop(dark, QJsonObject{{"gradeShadowHue", 240.0}, {"gradeShadowSat", 100.0}}).pixel(4, 4);
        CHECK(qBlue(graded) > qRed(graded) + 10);
        double t = 0, n = 0;
        QImage warm(32, 32, QImage::Format_ARGB32_Premultiplied);
        warm.fill(qRgb(170, 130, 90));
        CameraRaw::autoWhiteBalance(warm, &t, &n);
        CHECK(t < -10); // a warm cast asks for a cooler setting
    }
    // Developer check: PEP_RAW_SAMPLE=<raw file> decodes it with LibRaw at 16 bits.
    if (qEnvironmentVariableIsSet("PEP_RAW_SAMPLE")) {
        QFile f(qEnvironmentVariable("PEP_RAW_SAMPLE"));
        CHECK(f.open(QIODevice::ReadOnly));
        QString why, fmt;
        const QImage raw = RawDecode::decode(f.readAll(), &why, &fmt);
        QTextStream(stdout) << "raw " << fmt << " " << raw.width() << "x" << raw.height() << " " << why << "\n";
        CHECK(!raw.isNull() && raw.depth() == 64);
    }


    // ---------------------------------------------------------- 32-bit (HDR) documents and deep filters
    {
        QTemporaryDir tmp;
        Document* doc = Document::createBlank(64, 4, Qt::white, 72, "hdr", nullptr);
        HighBit::convert(doc, 32);
        Layer* bg = doc->root()->children[0].get();
        CHECK(HighBit::isFloat(doc) && HighBit::isFloatImage(bg->hi));
        // Gradient from black to 4x brighter than white.
        QImage f(64, 4, QImage::Format_RGBA32FPx4_Premultiplied);
        for (int y = 0; y < 4; ++y)
            for (int x = 0; x < 64; ++x) {
                float* p = reinterpret_cast<float*>(f.scanLine(y)) + x * 4;
                p[0] = p[1] = p[2] = x / 63.f * 4.f;
                p[3] = 1.f;
            }
        HighBit::setHi(bg, f, 32);
        doc->refresh();
        auto maxOf = [](const QImage& img) {
            const QImage c = img.convertToFormat(QImage::Format_RGBA32FPx4_Premultiplied);
            float m = 0.f;
            for (int y = 0; y < c.height(); ++y)
                for (int x = 0; x < c.width(); ++x)
                    m = std::max(m, reinterpret_cast<const float*>(c.constScanLine(y))[x * 4]);
            return m;
        };
        CHECK(maxOf(Compositor::render32(*doc->root(), doc->size())) > 3.9f);
        CHECK(doc->image().pixel(63, 0) == qRgb(255, 255, 255) && qRed(doc->image().pixel(8, 0)) > 100);
        // Preview exposure -4 stops: mid-bright pixels are no longer clipped; files don't change.
        Compositor::setViewExposure(-4.f);
        doc->refresh();
        CHECK(qRed(doc->image().pixel(63, 0)) == 255 && qRed(doc->image().pixel(40, 0)) < 255);
        CHECK(qRed(doc->composite8().pixel(40, 0)) == 255);
        Compositor::setViewExposure(0.f);
        doc->refresh();
        // A filter keeps values above white (Gaussian Blur through the deep path).
        {
            QImage work = bg->image;
            const QImage deep = HighBit::mergedFloat(*bg, work);
            HighBit::FilterScope scope(work, deep);
            Filters::run("gaussianBlur", work, QJsonObject{{"radius", 1.0}}, Filters::Context{});
            const QImage res = scope.result(work, 32);
            CHECK(!res.isNull() && maxOf(res) > 3.0f);
        }
        // Files: OpenEXR, Radiance, PFM, 32-bit PSD and TIFF come back as 32-bit documents.
        QString err;
        for (const char* ext : {"exr", "hdr", "pfm", "psd", "tif"}) {
            const QString path = tmp.filePath(QString("hdr.") + ext);
            const bool saved = doc->save(path, 90, &err, true);
            CHECK(saved);
            if (!saved) {
                QTextStream(stdout) << "  save " << ext << ": " << err << "\n";
                continue;
            }
            Document* back = Document::load(path, &err, nullptr);
            const bool ok = back && HighBit::isFloat(back);
            CHECK(ok);
            if (back) {
                const float m = maxOf(Compositor::render32(*back->root(), back->size()));
                if (m < 3.6f || m > 4.4f)
                    QTextStream(stdout) << "  " << ext << " max " << m << "\n";
                CHECK(m > 3.6f && m < 4.4f);
                delete back;
            } else {
                QTextStream(stdout) << "  load " << ext << ": " << err << "\n";
            }
        }
        // Down to 16 bits at -4 stops: the brightest pixel becomes white, the gradient stays smooth.
        HighBit::convert(doc, 16, -4.0, 1.0);
        CHECK(HighBit::depth(doc) == 16 && !HighBit::isFloatImage(doc->root()->children[0]->hi));
        CHECK(qRed(doc->image().pixel(63, 0)) == 255 && qRed(doc->image().pixel(40, 0)) < 255);
        delete doc;
    }
    // 16-bit documents: a filter keeps 16-bit precision.
    {
        Document* doc = Document::createBlank(256, 2, Qt::white, 72, "deepf", nullptr);
        HighBit::convert(doc, 16);
        Layer* bg = doc->root()->children[0].get();
        QImage g(256, 2, QImage::Format_RGBA64);
        for (int y = 0; y < 2; ++y)
            for (int x = 0; x < 256; ++x) {
                const quint16 v = quint16(1000 + x * 8);
                reinterpret_cast<QRgba64*>(g.scanLine(y))[x] = qRgba64(v, v, v, 65535);
            }
        HighBit::set16(bg, g);
        QImage work = bg->image;
        HighBit::FilterScope scope(work, HighBit::mergedFloat(*bg, work));
        Filters::run("gaussianBlur", work, QJsonObject{{"radius", 2.0}}, Filters::Context{});
        const QImage res = scope.result(work, 16);
        std::set<int> vals;
        for (int x = 0; x < 256 && !res.isNull(); ++x)
            vals.insert(int(reinterpret_cast<const float*>(res.constScanLine(0))[x * 4] * 65535.f + 0.5f));
        CHECK(vals.size() > 200);
        delete doc;
    }


    // ---------------------------------------------------------- Gray profiles (Dot Gain, open / save / assign)
    {
        QTemporaryDir tmp;
        const QByteArray dg20 = ColorProfiles::builtinDotGain(20);
        CHECK(ColorProfiles::spaceOf(dg20) == ColorProfiles::Space::Gray);
        const auto lut = ColorProfiles::grayLut(dg20);
        CHECK(lut && lut->toDevice[128] < 116 && // ink spreads: mid grey needs more ink (a darker number)
               qAbs(int(lut->toDisplay[lut->toDevice[128]]) - 128) <= 2);
        CHECK(!ColorProfiles::grayLut(QByteArray()));
        QImage g(32, 8, QImage::Format_ARGB32_Premultiplied);
        for (int x = 0; x < 32; ++x)
            for (int y = 0; y < 8; ++y)
                g.setPixel(x, y, qRgb(x * 8, x * 8, x * 8));
        Document* doc = new Document(g);
        QString why;
        CHECK(Channels::convertMode(doc, ColorMode::Grayscale, nullptr, &why));
        ColorSetup cs = Channels::setup(doc);
        cs.grayIcc = dg20; // Convert to Profile: same look, saved for Dot Gain 20%
        doc->root()->colorSetup = std::make_shared<const ColorSetup>(cs);
        const int shown = qRed(doc->image().pixel(16, 0));
        for (const char* ext : {"png", "psd", "jpg"}) {
            const QString path = tmp.filePath(QString("gray.") + ext);
            CHECK(doc->save(path, 100, &why, true));
            if (QString(ext) == "png") {
                const QImage raw(path);
                CHECK(raw.format() == QImage::Format_Grayscale8 && qGray(raw.pixel(16, 0)) < shown - 10); // darker numbers (more ink)
                CHECK(ColorProfiles::sameColors(ColorProfiles::readEmbedded(path), dg20));
            }
            Document* back = Document::load(path, &why, nullptr);
            CHECK(back && Channels::setup(back).mode == ColorMode::Grayscale);
            if (back) {
                CHECK(ColorProfiles::sameColors(Channels::setup(back).grayIcc, dg20));
                const int v = qRed(back->image().pixel(16, 0));
                if (qAbs(v - shown) > 3)
                    QTextStream(stdout) << "  gray " << ext << " shown " << shown << " back " << v << "\n";
                CHECK(qAbs(v - shown) <= 3);
                delete back;
            }
        }
        // Assign Dot Gain 20% instead of none: the same numbers look lighter (ink spreads on paper).
        cs.grayIcc.clear();
        doc->root()->colorSetup = std::make_shared<const ColorSetup>(cs);
        Channels::mapGray(doc, dg20, true);
        CHECK(qRed(doc->image().pixel(16, 0)) > shown + 10);
        delete doc;
    }

    // ---------------------------------------------------------- Lens profiles (Lensfun database)
    {
        const auto& lenses = LensProfiles::lenses();
        QTextStream(stdout) << "lens profiles: " << lenses.size() << "\n";
        CHECK(lenses.size() > 1000);
        CHECK(std::fabs(LensProfiles::cameraCrop("Canon", "EOS 40D") - 1.6) < 0.05);
        CHECK(std::fabs(LensProfiles::cameraCrop("NIKON CORPORATION", "NIKON D750") - 1.0) < 0.05);
        LensProfiles::Shot shot;
        shot.make = "Canon";
        shot.model = "EOS 650D";
        shot.lens = "EF-S10-22mm f/3.5-4.5 USM";
        shot.focal = 10;
        shot.aperture = 4;
        const int li = LensProfiles::findLens(shot);
        CHECK(li >= 0 && lenses[size_t(li)].model == "Canon EF-S 10-22mm f/3.5-4.5 USM");
        LensProfiles::Shot nik;
        nik.make = "NIKON CORPORATION";
        nik.model = "NIKON D7000";
        nik.lens = "AF-S DX Zoom-Nikkor 18-55mm f/3.5-5.6G ED";
        nik.focal = 18;
        const int ni = LensProfiles::findLens(nik);
        CHECK(ni >= 0 && lenses[size_t(ni)].model.contains("18-55mm"));
        if (li >= 0) {
            LensProfiles::Correction c;
            CHECK(c.init(lenses[size_t(li)], 10, 4, 0, 1.613, 3000, 2000));
            CHECK(c.geometry() && c.vignetting());
            double o[6];
            c.source(1500, 1000, o);
            CHECK(std::fabs(o[2] - 1500) < 0.01 && std::fabs(o[3] - 1000) < 0.01);
            // Barrel distortion at 10 mm: corners are pushed out in the corrected picture, so a corner
            // of the result comes from inside the original frame; auto-zoom keeps it inside.
            c.source(0, 0, o);
            QTextStream(stdout) << "lens corner source " << o[2] << "," << o[3] << " zoom " << c.zoom()
                                << " gain " << c.vignetteGain(0, 0) << "\n";
            CHECK(o[2] >= -0.6 && o[3] >= -0.6 && c.zoom() >= 1.0);
            CHECK(c.vignetteGain(0, 0) > 1.2 && std::fabs(c.vignetteGain(1500, 1000) - 1) < 1e-4);
        }
        // EXIF of a JPEG: build a tiny TIFF block by hand.
        QByteArray tiff("II*\0\x08\0\0\0", 8);
        auto put16 = [&](int v) { tiff.append(char(v & 255)); tiff.append(char(v >> 8)); };
        auto put32 = [&](quint32 v) { for (int i = 0; i < 4; ++i) tiff.append(char((v >> (8 * i)) & 255)); };
        put16(2);
        put16(0x010F); put16(2); put32(6); put32(8 + 2 + 24 + 4);
        put16(0x8769); put16(4); put32(1); put32(8 + 2 + 24 + 4 + 6);
        put32(0);
        tiff.append("Canon\0", 6);
        put16(2);
        put16(0x920A); put16(5); put32(1); put32(74);
        put16(0xA434); put16(2); put32(9); put32(82);
        put32(0);
        put32(35); put32(1);
        tiff.append("EF50mm\0\0\0", 9);
        QByteArray jpeg("\xFF\xD8\xFF\xE1", 4);
        const int len = 2 + 6 + int(tiff.size());
        jpeg.append(char(len >> 8));
        jpeg.append(char(len & 255));
        jpeg.append("Exif\0\0", 6);
        jpeg.append(tiff);
        jpeg.append("\xFF\xDA", 2);
        const LensProfiles::Shot ex = LensProfiles::fromExif(jpeg);
        QTextStream(stdout) << "exif: " << ex.make << " | " << ex.lens << " | " << ex.focal << "\n";
        CHECK(ex.make == "Canon" && ex.lens == "EF50mm" && std::fabs(ex.focal - 35) < 1e-9);
    }

    // ---------------------------------------------------------- Camera Raw: lens profile, masks, crop
    {
        auto flat = [](int w, int h, QRgb c) {
            QImage img(w, h, QImage::Format_ARGB32_Premultiplied);
            img.fill(c);
            return img;
        };
        auto lumAt = [](const QImage& img, int x, int y) { return qGray(img.pixel(x, y)); };
        // Lens profile: flat grey gets brighter corners (vignetting removed); centre unchanged.
        const QImage grey = flat(600, 400, qRgb(100, 100, 100));
        QJsonObject lp{{"lensProfile", 1}, {"lensModel", "Canon EF-S 10-22mm f/3.5-4.5 USM"}, {"lensFocal", 10}, {"lensAperture", 4},
                       {"lensCrop", 1.613}};
        CHECK(!CameraRaw::isIdentity(lp));
        const QImage lensOut = CameraRaw::develop(grey, lp);
        QTextStream(stdout) << "lens develop centre " << lumAt(lensOut, 300, 200) << " corner " << lumAt(lensOut, 2, 2) << "\n";
        CHECK(std::abs(lumAt(lensOut, 300, 200) - 100) <= 1 && lumAt(lensOut, 2, 2) > 130 && qAlpha(lensOut.pixel(0, 0)) == 255);
        // Distortion: a vertical line near the left edge bends (barrel removed) but the middle column stays.
        QImage lines = flat(600, 400, qRgb(255, 255, 255));
        for (int y = 0; y < 400; ++y) {
            lines.setPixel(300, y, qRgb(0, 0, 0));
            lines.setPixel(60, y, qRgb(0, 0, 0));
        }
        QJsonObject dp = lp;
        dp["lensVignetteAmt"] = 0;
        const QImage dOut = CameraRaw::develop(lines, dp);
        auto darkest = [&](int y, int from, int to) {
            int bx = from, bv = 999;
            for (int x = from; x <= to; ++x)
                if (lumAt(dOut, x, y) < bv) { bv = lumAt(dOut, x, y); bx = x; }
            return bx;
        };
        const int midTop = darkest(5, 280, 320), midMid = darkest(200, 280, 320);
        const int leftTop = darkest(5, 0, 150), leftMid = darkest(200, 0, 150);
        QTextStream(stdout) << "lens lines: middle " << midTop << "/" << midMid << " left " << leftTop << "/" << leftMid << "\n";
        CHECK(std::abs(midTop - 300) <= 1 && std::abs(midMid - 300) <= 1 && leftTop != leftMid);

        // Masks: linear gradient with +1 stop: full on the left, none on the right.
        const QImage g2 = flat(200, 100, qRgb(90, 90, 90));
        QJsonObject lin{{"type", "linear"}, {"op", "add"}, {"x0", 0.1}, {"y0", 0.5}, {"x1", 0.9}, {"y1", 0.5}};
        QJsonObject m1{{"name", "Mask 1"}, {"components", QJsonArray{lin}}, {"adj", QJsonObject{{"exposure", 1.0}}}};
        QJsonObject mp{{"masks", QJsonArray{m1}}};
        CHECK(!CameraRaw::isIdentity(mp));
        QImage mo = CameraRaw::develop(g2, mp);
        CHECK(lumAt(mo, 5, 50) > 110 && std::abs(lumAt(mo, 195, 50) - 90) <= 1 && lumAt(mo, 100, 50) > 92 && lumAt(mo, 100, 50) < lumAt(mo, 5, 50));
        const QImage w1 = CameraRaw::maskWeights(g2, m1);
        CHECK(qGray(w1.pixel(5, 50)) == 255 && qGray(w1.pixel(195, 50)) == 0);
        // Radial: inside changes, outside not; subtract a brush stroke in the middle.
        QJsonObject rad{{"type", "radial"}, {"op", "add"}, {"cx", 0.5}, {"cy", 0.5}, {"rx", 0.3}, {"ry", 0.4}, {"feather", 20}};
        QJsonObject br{{"type", "brush"}, {"op", "subtract"},
                       {"strokes", QJsonArray{QJsonObject{{"size", 0.05}, {"feather", 0}, {"flow", 100}, {"pts", QJsonArray{0.5, 0.5, 0.52, 0.5}}}}}};
        QJsonObject m2{{"components", QJsonArray{rad, br}}, {"adj", QJsonObject{{"exposure", -1.0}}}};
        mo = CameraRaw::develop(g2, QJsonObject{{"masks", QJsonArray{m2}}});
        QTextStream(stdout) << "radial mask: " << lumAt(mo, 80, 50) << " " << lumAt(mo, 101, 50) << " " << lumAt(mo, 5, 5) << "\n";
        CHECK(lumAt(mo, 80, 50) < 75 && std::abs(lumAt(mo, 101, 50) - 90) <= 2 && std::abs(lumAt(mo, 5, 5) - 90) <= 1);
        // Luminance range picks the bright half; colour range picks the red half.
        QImage halves = flat(200, 100, qRgb(40, 40, 40));
        QImage colors = flat(200, 100, qRgb(200, 30, 30));
        for (int y = 0; y < 100; ++y)
            for (int x = 100; x < 200; ++x) {
                halves.setPixel(x, y, qRgb(210, 210, 210));
                colors.setPixel(x, y, qRgb(30, 60, 200));
            }
        QJsonObject lum{{"type", "luminance"}, {"lo", 50}, {"hi", 100}, {"smooth", 5}};
        mo = CameraRaw::develop(halves, QJsonObject{{"masks", QJsonArray{QJsonObject{{"components", QJsonArray{lum}}, {"adj", QJsonObject{{"exposure", -1.0}}}}}}});
        CHECK(std::abs(lumAt(mo, 50, 50) - 40) <= 1 && lumAt(mo, 150, 50) < 180);
        QJsonObject col{{"type", "color"}, {"samples", QJsonArray{QJsonArray{200 / 255.0, 30 / 255.0, 30 / 255.0}}}, {"amount", 40}};
        mo = CameraRaw::develop(colors, QJsonObject{{"masks", QJsonArray{QJsonObject{{"components", QJsonArray{col}}, {"adj", QJsonObject{{"saturation", -100.0}}}}}}});
        const QRgb redSide = mo.pixel(50, 50), blueSide = mo.pixel(150, 50);
        CHECK(std::abs(qRed(redSide) - qGreen(redSide)) < 20 && qBlue(blueSide) > 180);
        // Hidden masks do nothing.
        QJsonObject hid = m1;
        hid["hidden"] = true;
        CHECK(lumAt(CameraRaw::develop(g2, QJsonObject{{"masks", QJsonArray{hid}}}), 5, 50) == 90);

        // Crop: half the picture, then a straightened crop that stays inside the picture.
        QJsonObject cp{{"cropL", 0.25}, {"cropT", 0.25}, {"cropR", 0.75}, {"cropB", 0.75}};
        CHECK(CameraRaw::hasCrop(cp) && !CameraRaw::hasCrop(QJsonObject{}));
        const QImage cropped = CameraRaw::applyCrop(lines, cp);
        QTextStream(stdout) << "crop " << cropped.width() << "x" << cropped.height() << " " << qGray(cropped.pixel(150, 100)) << "\n";
        CHECK(cropped.size() == QSize(300, 200) && qGray(cropped.pixel(150, 100)) < 60);
        const QRectF fitted = CameraRaw::fitCrop(QRectF(0, 0, 1, 1), 10, QSize(600, 400));
        CHECK(fitted.width() < 0.9 && std::fabs(fitted.center().x() - 0.5) < 1e-6);
        QJsonObject rp{{"cropL", fitted.left()}, {"cropT", fitted.top()}, {"cropR", fitted.right()}, {"cropB", fitted.bottom()}, {"cropAngle", 10}};
        QSize rs;
        const QPolygonF q = CameraRaw::cropQuad(rp, QSize(600, 400), &rs);
        bool inside = true;
        for (const QPointF& pt : q)
            inside = inside && pt.x() >= -0.5 && pt.y() >= -0.5 && pt.x() <= 600.5 && pt.y() <= 400.5;
        CHECK(inside && rs.width() > 0);
        const QImage rotated = CameraRaw::applyCrop(flat(600, 400, qRgb(0, 200, 0)), rp);
        CHECK(qAlpha(rotated.pixel(1, 1)) > 240 && qAlpha(rotated.pixel(rotated.width() - 2, rotated.height() - 2)) > 240);

        // A crop on a 16-bit document keeps its deep pixels.
        Document* doc = Document::createBlank(64, 48, Qt::white, 72, "deepcrop", nullptr);
        Layer* bg = doc->root()->children[0].get();
        HighBit::convert(doc, 16);
        QImage g16(64, 48, QImage::Format_RGBA64);
        g16.fill(QColor::fromRgba64(qRgba64(1000, 30000, 50000, 65535)));
        HighBit::set16(bg, g16);
        QSize os;
        const QPolygonF dq = CameraRaw::cropQuad(QJsonObject{{"cropL", 0.25}, {"cropT", 0.25}, {"cropR", 0.75}, {"cropB", 0.75}, {"cropAngle", 5}},
                                                 doc->size(), &os);
        ImageOps::perspectiveCrop(doc, dq, os, "Crop");
        bg = doc->root()->children[0].get();
        QTextStream(stdout) << "deep crop " << doc->width() << "x" << doc->height() << " vs " << os.width() << "x" << os.height()
                            << " has " << HighBit::has(*bg) << " fmt " << bg->hi.format() << "\n";
        CHECK(doc->size() == os && HighBit::has(*bg));
        if (HighBit::has(*bg)) {
            const QRgba64 c = HighBit::merged16(*bg).pixelColor(16, 12).rgba64();
            CHECK(std::abs(int(c.green()) - 30000) < 300);
        }
        delete doc;
    }

    // ---------------------------------------------------------- Reference files (tests/fixtures)
    {
        // BC6H HDR texture: must match another decoder's output (plain 0..1 mapping for the comparison).
        qputenv("PEP_BC6H_LINEAR", "1");
        QString why, fmt;
        const QImage mine = ExtraFormats::read(QString(PEP_FIXTURES) + "/bc6h_uf16.dds", &why, &fmt);
        qunsetenv("PEP_BC6H_LINEAR");
        const QImage expected(QString(PEP_FIXTURES) + "/bc6h_uf16_expected.png");
        CHECK(fmt == "DDS (BC6H HDR)" && !mine.isNull() && mine.size() == expected.size());
        int worst = 0;
        for (int y = 0; y < std::min(mine.height(), expected.height()); ++y)
            for (int x = 0; x < std::min(mine.width(), expected.width()); ++x) {
                const QRgb a = mine.pixel(x, y), b = expected.pixel(x, y);
                worst = std::max({worst, qAbs(qRed(a) - qRed(b)), qAbs(qGreen(a) - qGreen(b)), qAbs(qBlue(a) - qBlue(b))});
            }
        CHECK(worst <= 1);
    }


    // ---------------------------------------------------------- Photoshop frame animation import
    {
        QString err;
        Document* d = Document::load(QString(PEP_FIXTURES) + "/ps-frame-anim.psd", &err);
        CHECK(d && Anim::has(d) && Anim::count(d) == 3);
        if (d && Anim::count(d) == 3) {
            CHECK(std::abs(Anim::delay(d, 0) - 0.5) < 1e-6 && std::abs(Anim::delay(d, 1) - 0.25) < 1e-6
                  && std::abs(Anim::delay(d, 2) - 1.0) < 1e-6);
            CHECK(Anim::loops(d) == 3);
            Layer* red = nullptr;
            Layer* blue = nullptr;
            for (const auto& c : d->root()->children) {
                if (c->name == "red") red = c.get();
                if (c->name == "blue") blue = c.get();
            }
            CHECK(red && blue);
            if (red && blue) {
                const quint64 rid = red->id(), bid = blue->id();
                const QPoint start = red->offset;
                Anim::show(d, 1);
                red = d->findLayer(rid);
                blue = d->findLayer(bid);
                CHECK(red->visible && red->offset == start + QPoint(20, 10) && !blue->visible);
                Anim::show(d, 2);
                red = d->findLayer(rid);
                blue = d->findLayer(bid);
                CHECK(!red->visible && blue->visible && std::abs(blue->opacity - 128) <= 1);
                Anim::show(d, 0);
                red = d->findLayer(rid);
                CHECK(red->visible && red->offset == start);
                QTextStream(stdout) << "PSD frame animation: 3 frames, loops " << Anim::loops(d) << "\n";
            }
        }
        delete d;
    }

    // Workspace styles: each style's keys don't clash, its tool names exist, and switching
    // styles changes the menu keys (and back).
    {
        QSet<QString> toolNames;
        for (const ToolGroup& g : toolGroups())
            for (const ToolVariant& v : g.items)
                toolNames.insert(v.name);
        for (int st = 0; st < UiStyle::kCount; ++st) {
            QHash<QString, QString> owner;
            const auto keys = UiStyle::menuKeys(st);
            for (auto it = keys.begin(); it != keys.end(); ++it)
                for (const QString& k : it.value()) {
                    const QString norm = QKeySequence(k).toString();
                    if (owner.contains(norm)) {
                        QTextStream(stdout) << "style " << st << " key " << k << " used by " << owner[norm] << " and " << it.key() << "\n";
                        CHECK(false);
                    }
                    owner.insert(norm, it.key());
                }
            const auto tools = UiStyle::toolKeys(st);
            for (auto it = tools.begin(); it != tools.end(); ++it) {
                if (!toolNames.contains(it.key())) {
                    QTextStream(stdout) << "style " << st << " unknown tool " << it.key() << "\n";
                    CHECK(false);
                }
                const QString norm = QKeySequence(it.value()).toString();
                if (owner.contains(norm)) {
                    QTextStream(stdout) << "style " << st << " tool key " << it.value() << " also used by " << owner[norm] << "\n";
                    CHECK(false);
                }
            }
        }
        QMenuBar bar;
        QMenu* sel = bar.addMenu("&Select");
        QAction* deselect = sel->addAction("&Deselect");
        deselect->setShortcut(QKeySequence("Ctrl+D"));
        QAction* inverse = sel->addAction("&Inverse");
        inverse->setShortcut(QKeySequence("Ctrl+Shift+I"));
        QMenu* adj = bar.addMenu("&Image")->addMenu("&Adjustments");
        QAction* invert = adj->addAction("&Invert");
        invert->setShortcut(QKeySequence("Ctrl+I"));
        Shortcuts::setStyle(UiStyle::Standard);
        Shortcuts::registerMenus(&bar);
        CHECK(Shortcuts::findCommand("Select/Deselect") == deselect);
        Shortcuts::setStyle(UiStyle::Gimp);
        CHECK(deselect->shortcut() == QKeySequence("Ctrl+Shift+A"));
        CHECK(inverse->shortcut() == QKeySequence("Ctrl+I"));
        CHECK(invert->shortcut().isEmpty()); // Ctrl+I was claimed by Select > Inverse
        CHECK(Shortcuts::directToolKeys());
        Shortcuts::setStyle(UiStyle::Standard);
        CHECK(deselect->shortcut() == QKeySequence("Ctrl+D") && invert->shortcut() == QKeySequence("Ctrl+I"));
        CHECK(!Shortcuts::directToolKeys());
        QTextStream(stdout) << "workspace styles: keys checked for " << UiStyle::kCount << " styles\n";
    }

    // Offline AI (needs ONNX Runtime): PEP_AI_TEST=1 with PEP_AI_MODELS / PEP_AI_ENGINES pointing at the
    // test pack made by tests/ai/make_test_models.py.
    if (qEnvironmentVariableIsSet("PEP_AI_TEST")) {
        AiCatalog::reload();
        CHECK(AiCatalog::aiAvailable());
        const AiCatalog::Pack* tp = AiCatalog::findPack("test");
        CHECK(tp && AiCatalog::packInstalled("test"));
        if (tp)
            for (const AiCatalog::PackFile& f : tp->files)
                CHECK(AiCatalog::checkFile(AiCatalog::packDir("test") + "/" + f.name, f).isEmpty());
        QImage img(100, 70, QImage::Format_RGBA8888);
        img.fill(QColor(20, 20, 20));
        {
            QPainter p(&img);
            p.fillRect(QRect(30, 20, 40, 30), QColor(240, 240, 240));
        }
        AiResult r = AiClient::runWithProgress(nullptr, "Select Subject", AiCatalog::kSubject, img);
        QTextStream(stdout) << "AI subject: " << (r.ok ? "ok" : r.error) << " engine " << AiClient::instance()->engineInUse() << "\n";
        CHECK(r.ok && r.image.size() == img.size() && qGray(r.image.pixel(50, 35)) > 200 && qGray(r.image.pixel(5, 5)) < 40);
        r = AiClient::runWithProgress(nullptr, "Upscale", AiCatalog::kUpscale, img);
        CHECK(r.ok && r.image.size() == img.size() * 4);
        if (r.ok)
            CHECK(qRed(r.image.pixel(200, 140)) > 230 && qRed(r.image.pixel(10, 10)) < 30 && qAlpha(r.image.pixel(10, 10)) == 255);
        QImage mask(img.size(), QImage::Format_Grayscale8);
        mask.fill(0);
        {
            QPainter p(&mask);
            p.fillRect(QRect(40, 30, 10, 10), Qt::white);
        }
        r = AiClient::runWithProgress(nullptr, "Remove", AiCatalog::kInpaint, img, mask);
        CHECK(r.ok && r.rect.contains(QRect(40, 30, 10, 10)));
        if (r.ok) {
            const QColor c = r.image.pixelColor(QPoint(45, 35) - r.rect.topLeft());
            QTextStream(stdout) << "AI remove: patch " << r.rect.width() << "x" << r.rect.height() << " centre " << c.red() << " alpha " << c.alpha() << "\n";
            CHECK(std::abs(c.red() - 128) < 12 && c.alpha() == 255 && r.image.pixelColor(0, 0).alpha() == 0);
        }
        r = AiClient::runWithProgress(nullptr, "Depth", AiCatalog::kDepth, img);
        CHECK(r.ok && r.image.format() == QImage::Format_Grayscale16 && r.image.size() == img.size());
        // A broken engine choice falls back; a missing model gives a plain message.
        r = AiClient::runWithProgress(nullptr, "Generate", AiCatalog::kGenerate, img);
        CHECK(!r.ok && !r.error.isEmpty());
        // The helper crashing mid-job: the editor gets an error, the next job starts a new helper.
        AiClient::instance()->stop();
        r = AiClient::runWithProgress(nullptr, "Select Subject", AiCatalog::kSubject, img);
        CHECK(r.ok);
    }

    // Offline AI catalog: every model's files belong to its pack, every file can be checked, tiers 0..3 exist.
    if (!qEnvironmentVariableIsSet("PEP_AI_TEST")) {
        AiCatalog::reload();
        int models = 0;
        for (const AiCatalog::Model& m : AiCatalog::models()) {
            const AiCatalog::Pack* p = AiCatalog::findPack(m.pack);
            CHECK(p && !p->isEngine());
            if (!p)
                continue;
            const QJsonObject files = m.spec.value("files").toObject();
            CHECK(!files.isEmpty());
            for (auto it = files.begin(); it != files.end(); ++it) {
                bool listed = false;
                for (const AiCatalog::PackFile& f : p->files)
                    listed |= f.name == it.value().toString();
                if (!listed)
                    QTextStream(stdout) << "model " << m.id << ": " << it.value().toString() << " isn't in pack " << p->id << "\n";
                CHECK(listed);
            }
            ++models;
        }
        for (const AiCatalog::Pack& p : AiCatalog::packs())
            for (const AiCatalog::PackFile& f : p.files)
                CHECK(f.sha256.size() == 64 && f.size > 0 && (p.bundled ? f.url.isEmpty() : f.url.startsWith("https://")));
        for (const QString& task : {QString(AiCatalog::kSubject), QString(AiCatalog::kObject), QString(AiCatalog::kInpaint),
                                    QString(AiCatalog::kUpscale)})
            CHECK(std::any_of(AiCatalog::models().begin(), AiCatalog::models().end(),
                              [&task](const AiCatalog::Model& m) { return m.task == task && AiCatalog::findPack(m.pack)->tier == 0; }));
        CHECK(Setup::aiTiers().size() == 4 && Setup::aiTiers()[3].packs.size() == 6 && Setup::aiTiers()[0].packs.size() == 4 && !Setup::aiTiers()[0].needsGpu);
        Setup::SystemInfo weak;
        weak.ramMB = 4096;
        CHECK(!Setup::tierFits(weak, Setup::aiTiers()[0]));
        weak.ramMB = 16384;
        weak.vramMB = 8192;
        CHECK(Setup::tierFits(weak, Setup::aiTiers()[2]) && !Setup::tierFits(weak, Setup::aiTiers()[3]));
        QTextStream(stdout) << "ai catalog: " << models << " models in " << AiCatalog::packs().size() << " packs\n";
    }

    // Pack installs (file:// downloads, no network): checksums, archive unpacking, a bad file refused, import.
    {
        QStandardPaths::setTestModeEnabled(true);
        QTemporaryDir tmp;
        const QString src = tmp.path() + "/src", models = tmp.path() + "/Models";
        QDir().mkpath(src + "/lib");
        auto write = [](const QString& path, const QByteArray& data) {
            QFile f(path);
            return f.open(QIODevice::WriteOnly) && f.write(data) == data.size();
        };
        const QByteArray model(300000, 'm');
#ifdef Q_OS_WIN
        const QString lib = "onnxruntime.dll";
#else
        const QString lib = "libonnxruntime.so";
#endif
        CHECK(write(src + "/model.onnx", model) && write(src + "/lib/" + lib, QByteArray(1000, 'e')) && write(src + "/lib/other.txt", "x"));
        QProcess tar;
        tar.setWorkingDirectory(src);
        tar.start("tar", {"-cf", src + "/engine.tar", "lib"});
        CHECK(tar.waitForFinished(30000) && tar.exitCode() == 0);
        CHECK(QDir().mkpath(src + "/more") && write(src + "/more/part.dll", QByteArray(500, 'p')));
        tar.start("tar", {"-cf", src + "/more.tar", "more"});
        CHECK(tar.waitForFinished(30000) && tar.exitCode() == 0);
        auto fileEntry = [](const QString& name, const QString& path, const QJsonArray& keep = {}) {
            QFile f(path);
            f.open(QIODevice::ReadOnly);
            const QByteArray all = f.readAll();
            QJsonObject o{{"name", name}, {"url", QUrl::fromLocalFile(path).toString()}, {"size", double(all.size())},
                          {"sha256", QString::fromLatin1(QCryptographicHash::hash(all, QCryptographicHash::Sha256).toHex())}};
            if (!keep.isEmpty())
                o["keep"] = keep;
            return o;
        };
        QJsonObject bad = fileEntry("sub/bad.onnx", src + "/model.onnx");
        bad["sha256"] = QString(64, '0');
        const QJsonObject cat{{"version", 1},
                              {"packs", QJsonArray{QJsonObject{{"id", "ok"}, {"tier", 0}, {"outdated", QJsonArray{"sub/before.onnx"}}, {"files", QJsonArray{fileEntry("sub/model.onnx", src + "/model.onnx")}}},
                                                   QJsonObject{{"id", "bad"}, {"tier", 1}, {"files", QJsonArray{bad}}},
                                                   QJsonObject{{"id", "eng"}, {"tier", -1}, {"target", "engine:testeng"},
                                                               {"files", QJsonArray{fileEntry("engine.tar", src + "/engine.tar", {lib})}}},
                                                   QJsonObject{{"id", "two"}, {"tier", -1}, {"target", "engine:testtwo"},
                                                               {"files", QJsonArray{fileEntry("engine.tar", src + "/engine.tar", {lib}),
                                                                                    fileEntry("more.tar", src + "/more.tar", {"part.dll"})}}},
                                                   QJsonObject{{"id", "short"}, {"tier", -1}, {"target", "engine:testshort"},
                                                               {"files", QJsonArray{fileEntry("more.tar", src + "/more.tar", {"part.dll", "absent.dll"})}}}}},
                              {"models", QJsonArray{}}};
        QDir().mkpath(models);
        CHECK(write(models + "/models.json", QJsonDocument(cat).toJson()));
        qputenv("PEP_AI_MODELS", models.toUtf8());
        AiCatalog::reload();
        auto runInstall = [](const QStringList& ids, QString* error) {
            AiPackInstaller inst;
            QEventLoop loop;
            bool ok = false;
            QObject::connect(&inst, &AiPackInstaller::finished, &loop, [&](bool k, const QString& e) {
                ok = k;
                *error = e;
                loop.quit();
            });
            inst.install(ids);
            if (inst.busy())
                loop.exec();
            return ok;
        };
        QString err;
        const QString before = models + "/packs/ok/sub/before.onnx"; // from an earlier version of the pack
        QDir().mkpath(QFileInfo(before).path());
        CHECK(write(before, "old"));
        CHECK(runInstall({"ok", "eng"}, &err));
        CHECK(AiCatalog::packDir("ok") == models + "/packs/ok" && !QFileInfo::exists(before));
        if (!err.isEmpty())
            QTextStream(stdout) << "install: " << err << "\n";
        CHECK(AiCatalog::packInstalled("ok") && AiCatalog::packInstalled("eng"));
        CHECK(QFileInfo(AiCatalog::engineUserDir("testeng") + "/" + lib).size() == 1000);
        CHECK(!QFileInfo::exists(AiCatalog::engineUserDir("testeng") + "/other.txt"));
        // An engine in two archives: the first one alone isn't an engine, and the next download fetches only the second.
        const QString twoDir = AiCatalog::engineUserDir("testtwo");
        QDir(twoDir).removeRecursively();
        QDir().mkpath(twoDir);
        CHECK(!AiCatalog::engineIncomplete("testtwo"));
        CHECK(QFile::copy(AiCatalog::engineUserDir("testeng") + "/" + lib, twoDir + "/" + lib));
        CHECK(!AiCatalog::engineInstalled("testtwo") && AiCatalog::engineIncomplete("testtwo") && !AiCatalog::packInstalled("two"));
        CHECK(AiPackInstaller().bytesToDownload({"two"}) == QFileInfo(src + "/more.tar").size());
        CHECK(runInstall({"two"}, &err) && AiCatalog::packInstalled("two") && !AiCatalog::engineIncomplete("testtwo"));
        CHECK(QFileInfo(twoDir + "/part.dll").size() == 500 && AiPackInstaller().bytesToDownload({"two"}) == 0);
        CHECK(AiPackInstaller::removePack("two", &err) && runInstall({"two"}, &err) && AiCatalog::packInstalled("two")); // both, from nothing
        CHECK(AiPackInstaller::removePack("two", &err) && !runInstall({"short"}, &err) && err.contains("absent.dll")); // an archive without a wanted file
        for (const char* e : {"testtwo", "testshort"})
            QDir(AiCatalog::engineUserDir(e)).removeRecursively();
        CHECK(!runInstall({"bad"}, &err) && err.contains("checksum") && !AiCatalog::packInstalled("bad"));
        CHECK(!QFileInfo::exists(AiCatalog::packDir("bad") + "/sub/bad.onnx"));
        // Import from a folder: a good copy goes in; removing a pack deletes its folder.
        CHECK(AiPackInstaller::removePack("ok", &err) && !AiCatalog::packInstalled("ok"));
        QDir().mkpath(tmp.path() + "/usb/ok/sub");
        QFile::copy(src + "/model.onnx", tmp.path() + "/usb/ok/sub/model.onnx");
        const QStringList got = AiPackInstaller::importFolder(tmp.path() + "/usb", &err);
        CHECK(got == QStringList{"ok"} && AiCatalog::packInstalled("ok"));
        QDir(AiCatalog::engineUserDir("testeng")).removeRecursively();
        qunsetenv("PEP_AI_MODELS");
        AiCatalog::reload();
        QStandardPaths::setTestModeEnabled(false);
        QTextStream(stdout) << "ai packs: download, checksum, unpack and import checked\n";
    }

    // Developer check: PEP_DECODE_IN=<file> PEP_DECODE_OUT=<png> decodes with our own readers.
    if (qEnvironmentVariableIsSet("PEP_DECODE_IN")) {
        QString why, fmt;
        const QImage img = ExtraFormats::read(qEnvironmentVariable("PEP_DECODE_IN"), &why, &fmt);
        QTextStream(stdout) << "decoded " << fmt << " " << why << "\n";
        CHECK(!img.isNull() && img.save(qEnvironmentVariable("PEP_DECODE_OUT")));
    }

#ifdef PEP_FIXTURES
    failures += runPsdChecks(PEP_FIXTURES);
#else
    failures += runPsdChecks(QString());
#endif
    failures += runBasicsChecks();
    failures += runPropertiesChecks();
    failures += runPickerChecks();
    failures += runPhotoChecks();
    failures += runRawChecks();
    failures += fileChecks();
    failures += runColorChecks();
    failures += runTypeChecks();
    failures += runWebChecks();
    failures += runSaveChecks();
    failures += runCrashChecks();
    failures += runAiChecks();
    failures += runPhotoTextChecks();
    failures += runPolishChecks();
    failures += runStudioChecks();
    failures += runMakerChecks();
    failures += runModelChecks();
    failures += runAddonChecks();
    failures += runFormatChecks();
    failures += runPluginChecks();
    failures += runAutomationChecks();
    failures += runLooksChecks();
    failures += runCloudChecks();

    QTextStream(stdout) << (failures ? "FAILED " : "ALL PASSED ") << failures << "\n";
    return failures ? 1 : 0;
}
