// Developer check tool: loads an image or .psd, prints its layers, and writes
// the composite as PNG (and optionally re-saves as .psd).
//   psdtool <input> <composite.png> [resaved.psd]
#include "Document.h"
#include "Layer.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QTextStream>

#include <functional>

int main(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
    QTextStream out(stdout);
    if (argc < 3) {
        out << "usage: psdtool <input> <composite.png> [resaved.psd]\n";
        return 2;
    }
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
                << l->bounds().height() << (l->mask.isNull() ? "" : " mask") << (l->isBackground ? " BG" : "")
                << (l->unsupportedNote.isEmpty() ? "" : " UNSUPPORTED(" + l->unsupportedNote + ")") << "\n";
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
