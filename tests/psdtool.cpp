// Developer check tool: loads an image or .psd, prints its layers, and writes
// the composite as PNG (and optionally re-saves as .psd).
//   psdtool <input> <composite.png> [resaved.psd]
// A 3D model is described and drawn instead (PEP_VIEW=<yaw>,<pitch>).
#include "Filters.h"
#include "Adjustments.h"
#include "LayerStyle.h"
#include "VectorPath.h"
#include "TextEngine.h"
#include "tools/TextTool.h"
#include "Document.h"
#include "Layer.h"
#include "PsdFormat.h"
#include "SmartObject.h"
#include "model/ModelImport.h"
#include "model/ModelRender.h"

#include <QGuiApplication>
#include <QElapsedTimer>
#include <QTextStream>

#include <functional>

static int drawModel(const QString& path, const QString& png, QTextStream& out)
{
    QElapsedTimer timer;
    timer.start();
    QString error;
    const auto m = ModelImport::read(path, &error);
    if (!m) {
        out << "ERROR: " << error << "\n";
        return 1;
    }
    out << m->parts.size() << " parts, " << m->points.size() << " points, " << m->triangles.size() << " triangles, " << timer.elapsed() << " ms, size "
        << m->high.x() - m->low.x() << " x " << m->high.y() - m->low.y() << " x " << m->high.z() - m->low.z() << "\n";
    QVector<ModelRender::Surface> surfaces;
    for (const Model3d::Material& k : m->materials) {
        out << "  material " << k.name << " " << k.color.name() << " rough " << k.roughness << " metal " << k.metal << ", " << k.triangles << " triangles"
            << (k.hasUv ? "" : ", no layout") << "\n";
        ModelRender::Surface s;
        for (int i = 0; i < Model3d::MapCount; ++i) {
            const Model3d::Picture& p = k.maps[size_t(i)];
            if (p.empty())
                continue;
            out << "    " << Model3d::mapName(i) << ": " << p.path << (p.found ? "" : " (missing)") << " channel " << p.channel << "\n";
            const QImage img = p.data.isEmpty() ? QImage(p.path) : QImage::fromData(p.data);
            if (!img.isNull()) {
                s.maps[size_t(i)] = std::make_shared<MipImage>();
                s.maps[size_t(i)]->set(img.convertToFormat(QImage::Format_ARGB32_Premultiplied));
                s.channel[size_t(i)] = p.channel;
                s.inverted[size_t(i)] = p.inverted;
            }
        }
        surfaces << s;
    }
    for (const QString& n : m->notes)
        out << "  note: " << n << "\n";
    ModelRender r;
    r.setModel(m);
    ModelCamera camera;
    const QStringList view = qEnvironmentVariable("PEP_VIEW", "30,15").split(',');
    camera.yaw = view.value(0).toDouble();
    camera.pitch = view.value(1).toDouble();
    camera.frame(*m);
    QImage img(700, 700, QImage::Format_RGB32);
    r.trace(ModelProjection(camera, img.size()));
    r.shade(img, surfaces, {}, img.rect());
    return img.save(png) ? 0 : 1;
}

int main(int argc, char* argv[])
{
    QGuiApplication app(argc, argv);
    Filters::installSmartFilterRunner();
    QTextStream out(stdout);
    if (argc < 3) {
        out << "usage: psdtool <input> <composite.png> [resaved.psd]\n";
        return 2;
    }
    if (const QString in = QString::fromLocal8Bit(argv[1]); ModelImport::canRead(in))
        return drawModel(in, QString::fromLocal8Bit(argv[2]), out);
    // PEP_FOREIGN=1: read the file without our own data blocks, as another program would.
    Psd::setIgnoreOwnData(qEnvironmentVariableIsSet("PEP_FOREIGN"));
    QString error;
    QElapsedTimer timer;
    timer.start();
    Document* doc = Document::load(QString::fromLocal8Bit(argv[1]), &error);
    const qint64 loadMs = timer.elapsed();
    if (!doc) {
        out << "ERROR: " << error << "\n";
        return 1;
    }
    timer.restart();
    if (qEnvironmentVariableIsSet("PEP_RERENDER")) {
        // Re-render type layers with our text engine (to compare with the saved pixels).
        std::function<void(Layer*)> walk = [&](Layer* g) {
            for (auto& c : g->children) {
                if (c->text) {
                    TextData d = TextTool::currentData(c.get());
                    TextTool::renderInto(doc, c.get(), d);
                }
                if (c->shape)
                    Shapes::render(c.get(), Shapes::current(*c), doc->size());
                if (c->smart)
                    SmartObjects::refresh(c.get(), doc->size());
                walk(c.get());
            }
        };
        walk(doc->root());
    }
    if (qEnvironmentVariableIsSet("PEP_NATIVE")) {
        // Forget how the file stored its layers, so that saving writes everything anew.
        std::function<void(Layer*)> walk = [&](Layer* g) {
            g->psdKeep.reset();
            for (auto& c : g->children)
                walk(c.get());
        };
        walk(doc->root());
    }
    doc->refresh();
    out << "load " << loadMs << " ms, render " << timer.elapsed() << " ms\n";
    out << "size " << doc->width() << "x" << doc->height() << " dpi " << doc->dpi() << "\n";
    std::function<void(const Layer*, int)> dump = [&](const Layer* g, int depth) {
        for (auto it = g->children.rbegin(); it != g->children.rend(); ++it) {
            const Layer* l = it->get();
            out << QString(depth * 2, ' ') << (l->isGroup ? "[G] " : "") << l->name
                << " vis=" << l->visible << " op=" << l->opacity << " fill=" << l->fillOpacity
                << " blend=" << blendModeInfo(l->blend).name << " clip=" << l->clipped
                << " rect=" << l->bounds().x() << "," << l->bounds().y() << "," << l->bounds().width() << "x"
                << l->bounds().height() << (l->mask.isNull() ? "" : " mask") << (l->isBackground ? " BG" : "") << (l->adjustment ? " ADJ" : "") << (l->fill ? " FILL" : "") << (l->smart ? " SMART" : "") << (l->shape ? " SHAPE" : "") << (l->style ? (" FX[" + l->style->activeNames().join(",") + "]") : QString())
                << (l->unsupportedNote.isEmpty() ? "" : " UNSUPPORTED(" + l->unsupportedNote + ")") << "\n";
            if (l->text) {
                const CharStyle cs = l->text->styleAt(1);
                out << QString(depth * 2 + 2, ' ') << "TEXT \"" << QString(l->text->text).replace('\n', "\\n") << "\" font="
                    << cs.family << " " << cs.style << " " << cs.size << "pt color=" << cs.color.name()
                    << " runs=" << l->text->runs.size() << " box=" << l->text->boxText << " vertical=" << l->text->vertical
                    << " warp=" << int(l->text->warp.style) << " xf=" << l->text->transform.m11() << ","
                    << l->text->transform.dx() << "," << l->text->transform.dy() << "\n";
                TextLayout lay(*l->text, doc->dpi());
                out << QString(depth * 2 + 2, ' ') << "lines:";
                for (int p = 0; p < l->text->paragraphCount(); ++p) {
                    const QLineF c = lay.caret(l->text->paragraphRange(p).first);
                    out << " y=" << c.y1() << "-" << c.y2();
                }
                out << "\n";
            }
            if (l->isGroup)
                dump(l, depth + 1);
        }
    };
    dump(doc->root(), 0);
    for (const QString& w : doc->loadWarnings())
        out << "WARNING: " << w << "\n";
    if (!doc->image().convertToFormat(QImage::Format_ARGB32).save(QString::fromLocal8Bit(argv[2]))) {
        out << "ERROR: could not write composite\n";
        return 1;
    }
    if (argc >= 4 && !doc->save(QString::fromLocal8Bit(argv[3]), 90, &error)) {
        out << "ERROR: " << error << "\n";
        return 1;
    }
    return 0;
}
