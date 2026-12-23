// Checks for presets from other programs, the brush engine, version history, templates and guides.
#include "BrushLibrary.h"
#include "CanvasView.h"
#include "Document.h"
#include "Patterns.h"
#include "PsPresets.h"
#include "tools/PaintTool.h"

#include <QDirIterator>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QPainter>
#include <QTextStream>

#include <algorithm>
#include <cmath>

namespace {
int s_failed = 0;
}
#define CHECK(cond)                                                                      \
    do {                                                                                 \
        if (!(cond)) {                                                                   \
            QTextStream(stderr) << "FAILED " << __LINE__ << ": " #cond "\n";             \
            ++s_failed;                                                                  \
        }                                                                                \
    } while (0)

// Reads every preset file under a folder (PEP_PS_FILES=<folder>) and says what came out.
static void tryRealFiles(const QString& folder)
{
    QTextStream out(stdout);
    QDirIterator it(folder, QDir::Files, QDirIterator::Subdirectories);
    std::vector<BrushPreset> all;
    while (it.hasNext()) {
        const QString f = it.next();
        if (!PsPresets::kindOf(f))
            continue;
        QElapsedTimer t;
        t.start();
        const PsPresets::Loaded l = PsPresets::read({f});
        out << QFileInfo(f).fileName() << ": " << l.brushes.size() << " brushes, " << l.patterns.size() << " patterns, " << l.styles.size()
            << " styles, " << l.gradients.size() << " gradients, " << l.actions.size() << " action sets (" << l.unsupportedSteps
            << " steps unknown), " << t.elapsed() << " ms" << (l.problems.isEmpty() ? "" : "  PROBLEM " + l.problems.join("; ")) << "\n";
        all.insert(all.end(), l.brushes.begin(), l.brushes.end());
        for (const auto& p : l.patterns)
            if (Patterns::find(p.id, {}) < 0)
                Patterns::add(p.name, p.image, p.id);
    }
    const QString sheet = qEnvironmentVariable("PEP_SHEET");
    if (sheet.isEmpty() || all.empty())
        return;
    const int cols = 5, w = 300, h = 62, rows = int((all.size() + cols - 1) / cols);
    QImage img(cols * w, rows * h, QImage::Format_ARGB32_Premultiplied);
    img.fill(QColor(40, 40, 40));
    QPainter p(&img);
    p.setPen(Qt::white);
    for (size_t i = 0; i < all.size(); ++i) {
        const QPoint at(int(i % cols) * w, int(i / cols) * h);
        p.drawImage(at + QPoint(2, 2), BrushLibrary::thumbnail(all[i], 44));
        p.drawImage(at + QPoint(50, 0), BrushLibrary::strokePreview(all[i], QSize(w - 56, 46)));
        p.drawText(at + QPoint(4, 58), (all[i].group.right(14) + ": " + all[i].name + " " + QString::number(all[i].size)).left(44));
    }
    p.end();
    img.save(sheet);
}

// Paints one wavy stroke with every brush of the library, with the real engine (PEP_STROKES=<picture to write>).
static void paintSheet(const QString& file, const QString& only)
{
    std::vector<BrushPreset> use;
    for (const BrushPreset& p : BrushLibrary::instance()->presets())
        if (only.isEmpty() || p.group.contains(only))
            use.push_back(p);
    const int cols = 4, w = 420, h = 170, rows = int((use.size() + cols - 1) / cols);
    QImage paper(cols * w, std::max(1, rows) * h, QImage::Format_ARGB32_Premultiplied);
    paper.fill(Qt::white);
    Document doc(paper);
    ToolSettings st;
    CanvasView view(&doc, &st);
    PaintTool tool(&view, &st, ToolId::Brush);
    QTextStream out(stdout);
    for (size_t i = 0; i < use.size(); ++i) {
        st.pressureSize = st.pressureOpacity = false;
        BrushLibrary::apply(use[i], st, &st.brush);
        st.brush.size = std::min(st.brush.size, 90);
        const QPointF at(double(i % cols) * w, double(i / cols) * h);
        for (int pass = 0; pass < 2; ++pass) {
            st.foreground = pass ? QColor(200, 60, 40) : QColor(30, 80, 170);
            st.background = QColor(240, 200, 60);
            QPolygonF line;
            for (int k = 0; k <= 40; ++k)
                line << (pass ? at + QPointF(290 + k * 1.5, 20 + k * 3.2) : at + QPointF(50 + k * 8, 85 - std::sin(k / 40.0 * 6.283) * 30));
            QElapsedTimer t;
            t.start();
            tool.strokeLines({line}, true, "Brush Tool");
            if (!pass)
                out << use[i].name << " " << st.brush.size << " px: " << t.elapsed() << " ms\n";
        }
    }
    QImage result = doc.image().copy();
    QPainter p(&result);
    p.setPen(Qt::black);
    for (size_t i = 0; i < use.size(); ++i)
        p.drawText(QPointF(double(i % cols) * w + 6, double(i / cols) * h + 14), use[i].name);
    p.end();
    result.save(file);
}

int runPolishChecks()
{
    s_failed = 0;
    if (qEnvironmentVariableIsSet("PEP_PS_FILES"))
        tryRealFiles(qEnvironmentVariable("PEP_PS_FILES"));
    CHECK(BrushLibrary::instance()->presets().size() > 20);
    if (qEnvironmentVariableIsSet("PEP_STROKES"))
        paintSheet(qEnvironmentVariable("PEP_STROKES"), qEnvironmentVariable("PEP_STROKES_GROUP"));
    return s_failed;
}
