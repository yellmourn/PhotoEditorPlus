// Checks for presets from other programs, the brush engine, version history, templates and guides.
#include "Actions.h"
#include "BrushLibrary.h"
#include "CanvasView.h"
#include "DocArea.h"
#include "Document.h"
#include "MainWindow.h"
#include "Patterns.h"
#include "PsPresets.h"
#include "TextEngine.h"
#include "tools/PaintTool.h"
#include "tools/TextTool.h"

#include <QApplication>
#include <QDialog>
#include <QDirIterator>
#include <QMessageBox>
#include <QPushButton>
#include <QTimer>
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
// Plays every action of the .atn / Actions Palette.psp files under PEP_PS_ACTIONS=<folder> on a small picture with a
// type layer and says what each one left behind; PEP_ACTION_SHOTS=<folder> keeps the results.
class MainWindowChecks // (a friend of MainWindow)
{
public:
    static void playActions(const QString& folder);
};

void MainWindowChecks::playActions(const QString& folder)
{
    QTextStream out(stdout);
    const QString shots = qEnvironmentVariable("PEP_ACTION_SHOTS"), only = qEnvironmentVariable("PEP_ACTION");
    MainWindow w;
    w.resize(1300, 800);
    w.show();
    ++w.m_unattended;
    ActionManager::get().setPlaying(true);
    QTimer watch; // a window nobody would answer
    QObject::connect(&watch, &QTimer::timeout, &w, [&] {
        if (auto* dlg = qobject_cast<QDialog*>(QApplication::activeModalWidget())) {
            auto* box = qobject_cast<QMessageBox*>(dlg);
            out << "    window: " << dlg->windowTitle() << (box ? ": " + box->text().left(90) : QString()) << "\n";
            if (box && box->defaultButton())
                box->defaultButton()->click();
            else
                dlg->accept();
        }
    });
    watch.start(20);
    int fine = 0, broken = 0;
    QDirIterator it(folder, {"*.atn", "Actions*.psp"}, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString f = it.next();
        const PsPresets::Loaded l = PsPresets::read({f});
        for (const ActionSet& set : l.actions)
            for (size_t a = 0; a < set.actions.size(); ++a) {
                const ActionItem& act = set.actions[a];
                if (!only.isEmpty() && !act.name.contains(only, Qt::CaseInsensitive))
                    continue;
                QImage pic(480, 360, QImage::Format_ARGB32_Premultiplied);
                QPainter p(&pic);
                QLinearGradient g(0, 0, 480, 360);
                g.setColorAt(0, QColor(250, 190, 90));
                g.setColorAt(1, QColor(40, 90, 170));
                p.fillRect(pic.rect(), g);
                p.setBrush(QColor(200, 50, 60));
                p.drawEllipse(QRect(120, 80, 200, 180));
                p.end();
                w.addDocument(new Document(pic), true);
                Document* d = w.currentView()->document();
                if (act.name.contains("type", Qt::CaseInsensitive) || act.name.contains("text", Qt::CaseInsensitive)) {
                    TextData t;
                    CharStyle s;
                    s.family = "DejaVu Sans";
                    s.size = 90;
                    t.typingStyle = s;
                    t.paras.resize(1);
                    t.insert(0, "Text", s);
                    t.transform = QTransform::fromTranslate(90, 220);
                    Layer* n = d->addLayer("Text");
                    TextTool::renderInto(d, n, t);
                    n->text = std::make_shared<TextData>(t);
                    d->commit("Type");
                }
                QElapsedTimer time;
                time.start();
                QString why;
                size_t i = 0;
                int off = 0;
                for (; i < act.steps.size() && why.isEmpty(); ++i) {
                    if (!act.steps[i].enabled) {
                        ++off;
                        continue;
                    }
                    why = w.playStep(act.steps[i], &set);
                    QApplication::processEvents();
                }
                (why.isEmpty() ? fine : broken)++;
                out << (why.isEmpty() ? "ok    " : "STOPS ") << QFileInfo(f).completeBaseName() << " / " << act.name << ": " << act.steps.size() << " steps, " << off << " off, "
                    << time.elapsed() << " ms";
                if (!why.isEmpty())
                    out << "  at " << i << " (" << act.steps[i - 1].name << "): " << why;
                out << "\n";
                out.flush();
                if (!shots.isEmpty() && w.currentView())
                    w.currentView()->document()->composite8().scaled(480, 480, Qt::KeepAspectRatio, Qt::SmoothTransformation)
                        .save(shots + "/" + QString("%1").arg(fine + broken, 3, 10, QChar('0')) + ".png");
                while (CanvasView* v = w.currentView()) {
                    v->document()->setModified(false);
                    w.closeTab(w.m_tabs->indexOf(v));
                    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
                }
            }
    }
    out << fine << " actions play to the end, " << broken << " stop\n";
}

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
    if (qEnvironmentVariableIsSet("PEP_PS_ACTIONS"))
        MainWindowChecks::playActions(qEnvironmentVariable("PEP_PS_ACTIONS"));
    CHECK(BrushLibrary::instance()->presets().size() > 20);
    if (qEnvironmentVariableIsSet("PEP_STROKES"))
        paintSheet(qEnvironmentVariable("PEP_STROKES"), qEnvironmentVariable("PEP_STROKES_GROUP"));
    return s_failed;
}
