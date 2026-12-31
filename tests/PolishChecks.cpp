// Checks for presets from other programs, the brush engine, version history, templates and guides.
#include "Adjustments.h"
#include "LayerStyle.h"
#include "Channels.h"
#include "dialogs/AdjustmentDialogs.h"
#include "Actions.h"
#include "BrushLibrary.h"
#include "CanvasView.h"
#include "DocArea.h"
#include "Document.h"
#include "MainWindow.h"
#include "Patterns.h"
#include "PsPresets.h"
#include "PsdFormat.h"
#include "Perspective.h"
#include "PsEvents.h"
#include "Preferences.h"
#include "Templates.h"
#include "Filters.h"
#include "Theme.h"
#include "Versions.h"
#include "TextEngine.h"
#include "dialogs/EditDialogs.h"
#include "dialogs/SizeDialogs.h"
#include "panels/AdjustmentEditor.h"
#include "tools/PaintTool.h"
#include "tools/TextTool.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QJsonArray>
#include <QDirIterator>
#include <QFileDialog>
#include <QJsonDocument>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QRegularExpression>
#include <QPushButton>
#include <QTimer>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QFontInfo>
#include <QMouseEvent>
#include <QScrollBar>
#include <QThread>
#include <QTouchEvent>
#include <QtTest/QTest>
#include <QTemporaryDir>
#include <QPainter>
#include <QTextStream>

#include <algorithm>
#include <cmath>
#include <functional>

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
    static void windows();
    static void windowTour(const QString& folder, const QString& only);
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
            else if (qobject_cast<QFileDialog*>(dlg))
                dlg->reject(); // (a file left by an earlier run would lead to "replace it?" again and again)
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
                QImage pic(480, 360, QImage::Format_RGB32); // (a photo: it has a Background layer)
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
                        if (!only.isEmpty())
                            out << "        off: " << act.steps[i].name << "\n";
                        continue;
                    }
                    why = w.playStep(act.steps[i], &set);
                    QApplication::processEvents();
                    if (!only.isEmpty() && w.currentView()) { // one action: every step and the layers after it
                        Document* now = w.currentView()->document();
                        if (!shots.isEmpty())
                            now->composite8().save(shots + QString("/step%1.png").arg(i + 1, 2, 10, QChar('0')));
                        out << "        " << act.steps[i].name << " " << act.steps[i].id << " " << QString::fromUtf8(QJsonDocument(act.steps[i].params).toJson(QJsonDocument::Compact)).left(420) << " ->";
                        for (const auto& l : now->root()->children)
                            out << (l.get() == now->activeLayer() ? " [" : " ") << l->name << (l.get() == now->activeLayer() ? "]" : "");
                        out << "\n";
                    }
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

// Every ready-made design: builds, has type and frames that can be edited, its typefaces are there, and its words fit.
static void templates()
{
    QTextStream out(stdout);
    Templates::loadFonts();
    const QString previews = qEnvironmentVariable("PEP_TEMPLATE_PREVIEWS");
    const auto all = Templates::all();
    int made = 0;
    for (const Templates::Info& t : all) {
        if (t.own)
            continue;
        std::unique_ptr<Document> doc(Templates::create(t));
        CHECK(doc != nullptr);
        if (!doc)
            continue;
        ++made;
        CHECK(doc->size() == t.size && doc->isUntitled());
        std::function<void(Layer*)> look = [&](Layer* l) {
            for (const auto& c : l->children)
                look(c.get());
            if (l->frameShape)
                CHECK(!l->frameRect.isEmpty() && !l->image.isNull());
            if (!l->text)
                return;
            CharStyle s = l->text->styleAt(1);
            const TextLayout layout(*l->text, doc->dpi());
            const QFontInfo fi(layout.fontFor(s));
            if (fi.family() != s.family) {
                out << t.id << ": typeface " << s.family << " is shown as " << fi.family() << "\n";
                ++s_failed;
            }
            // The layout grows past the box when the words don't fit; no word may be cut in two.
            const double bottom = layout.caret(int(l->text->text.size())).y2();
            if (bottom > l->text->box.height() * 1.12) {
                out << t.id << ": \"" << l->name << "\" needs " << bottom << " of " << l->text->box.height() << " px\n";
                ++s_failed;
            }
        };
        look(doc->root());
        if (!previews.isEmpty())
            doc->composite8().convertToFormat(QImage::Format_RGB32)
                .scaled(440, 440, Qt::KeepAspectRatio, Qt::SmoothTransformation)
                .save(previews + "/" + t.id + ".jpg", "JPG", 86);
        else
            CHECK(!Templates::preview(t).isNull());
        if (made % 9 == 1) { // a few of them through a Photoshop file
            QTemporaryDir tmp;
            QString why;
            CHECK(Psd::write(*doc, tmp.filePath("t.psd"), &why));
            std::unique_ptr<Document> back(Psd::read(tmp.filePath("t.psd"), &why));
            CHECK(back != nullptr);
            if (back) {
                int text[2] = {0, 0}, frames[2] = {0, 0};
                std::function<void(Layer*, int)> count = [&](Layer* l, int i) {
                    text[i] += l->text != nullptr;
                    frames[i] += l->frameShape != 0;
                    for (const auto& c : l->children)
                        count(c.get(), i);
                };
                count(doc->root(), 0);
                count(back->root(), 1);
                CHECK(text[0] == text[1] && frames[0] == frames[1]);
            }
        }
    }
    CHECK(made >= 25);

    // The person's own.
    Document mine(QImage(300, 200, QImage::Format_ARGB32_Premultiplied));
    QString why;
    CHECK(Templates::saveOwn(&mine, "Check: my/template", &why));
    bool found = false;
    for (const Templates::Info& t : Templates::all())
        if (t.own && t.name == "Check- my-template") {
            found = true;
            CHECK(t.size == QSize(300, 200) && !Templates::preview(t).isNull());
            std::unique_ptr<Document> d(Templates::create(t));
            CHECK(d && d->isUntitled() && d->size() == QSize(300, 200));
            CHECK(Templates::removeOwn(t));
        }
    CHECK(found);
    CHECK(!Templates::saveOwn(&mine, " .. ", &why));
}

// Rotate View, Flip View and fingers: what lands where.
// Black & White must leave greys alone (their three channels are equal, so none is the strongest).
static void greysStayGrey()
{
    AdjustmentData d;
    d.kind = AdjKind::BlackWhite;
    d.params = QJsonObject{{"reds", 55}, {"blues", 12}};
    const Adjustments::Processor proc(d);
    for (const float grey : {0.0f, 0.25f, 0.5f, 1.0f}) {
        float r = grey, g = grey, b = grey;
        proc.apply(r, g, b);
        CHECK(qAbs(r - grey) < 0.002f && qAbs(g - grey) < 0.002f && qAbs(b - grey) < 0.002f);
    }
}

// Recorded Photoshop steps on a plain photo (one Background layer).
static void recordedSteps()
{
    QImage pic(60, 40, QImage::Format_RGB32);
    pic.fill(QColor(200, 100, 50));
    QPainter(&pic).fillRect(0, 0, 10, 40, Qt::blue);
    Document doc(pic);
    PsEvents::Host host;
    host.doc = &doc;
    host.color = [](bool fg) { return fg ? QColor(Qt::black) : QColor(Qt::white); };
    const QVariantList layer{QVariantMap{{"class", "Lyr "}, {"form", "Enmr"}, {"value", "Trgt"}}};
    CHECK(PsEvents::play("Flip", {{"null", layer}, {"Axis", "Hrzn"}}, host).isEmpty());
    CHECK(doc.image().pixelColor(55, 20) == QColor(Qt::blue) && doc.image().pixelColor(5, 20) != QColor(Qt::blue));

    // A channel in front: "move the layer" moves the channel, and what it leaves behind is black.
    AlphaChannel c;
    c.name = "edge";
    c.image = QImage(doc.size(), QImage::Format_Grayscale8);
    c.image.fill(255);
    ChannelList list = Channels::list(&doc);
    list.list.push_back(c);
    Channels::setList(&doc, list);
    doc.commit("Channel");
    doc.setActiveChannel(Channels::kAlphaBase);
    const QImage before = doc.image().copy();
    const QVariantMap by{{"_class", "Pnt "}, {"Hrzn", 10}, {"_uHrzn", "#Pxl"}, {"Vrtc", 0}, {"_uVrtc", "#Pxl"}};
    CHECK(PsEvents::play("Trnf", {{"null", layer}, {"Pstn", by}, {"Rltv", true}}, host).isEmpty());
    const QImage moved = Channels::list(&doc).list[0].image;
    CHECK(moved.pixelColor(5, 20).red() == 0 && moved.pixelColor(12, 20).red() == 255);
    CHECK(doc.image() == before);
    doc.setActiveChannel(Channels::kComposite);

    // A new layer the way very old actions say it, and a shadow that only gives its size.
    const QVariantMap make{{"Nw  ", QVariantMap{{"_class", "Lyr "}, {"Md  ", "Lghn"}}}};
    CHECK(PsEvents::knows("Mk  ", make) && PsEvents::play("Mk  ", make, host).isEmpty());
    CHECK(doc.root()->children.size() == 2 && doc.activeLayer()->blend == BlendMode::Lighten);
    LayerStyle s;
    CHECK(LayerStyles::fromDescriptor({{"_class", "Lefx"}, {"DrSh", QVariantMap{{"_class", "DrSh"}, {"Dstn", 16}, {"blur", 15}}}}, s));
    CHECK(s.dropShadow.on && s.dropShadow.distance == 16);
    LayerStyle off;
    CHECK(LayerStyles::fromDescriptor({{"_class", "Lefx"}, {"DrSh", QVariantMap{{"_class", "DrSh"}, {"enab", false}}}}, off) && !off.dropShadow.on);
}

static void turnedView()
{
    QImage white(600, 400, QImage::Format_ARGB32_Premultiplied);
    white.fill(Qt::white);
    Document doc(white);
    ToolSettings st;
    CanvasView view(&doc, &st);
    view.resize(500, 500);
    view.show();
    QApplication::processEvents();
    view.setZoomCentered(1.0);
    view.centerOn(QPointF(300, 200));
    auto screenOf = [&](const QPointF& image) { return view.toScreen(view.imageToView(image)); };
    auto middle = [&] { return QPointF(view.viewport()->width() / 2.0, view.viewport()->height() / 2.0); }; // (scroll bars come and go)
    for (double turn : {0.0, 30.0, 90.0, -135.0, 180.0})
        for (bool flip : {false, true}) {
            view.setFlipped(flip);
            view.setRotation(turn);
            for (const QPointF& at : {QPointF(10, 10), QPointF(300, 200), QPointF(590, 380)}) {
                const QPointF back = view.viewToImage(view.toFlat(screenOf(at)));
                CHECK(QLineF(back, at).length() < 0.01);
            }
            CHECK(QLineF(screenOf(QPointF(300, 200)), middle()).length() < 3); // turned around the middle
            // What is in the corner of the picture shows up where the mapping says, and every corner can be reached.
            view.centerOn(QPointF(600, 400));
            CHECK(view.viewport()->rect().contains(screenOf(QPointF(599, 399)).toPoint()));
            view.centerOn(QPointF(300, 200));
        }
    view.setFlipped(false);
    view.setRotation(90);
    CHECK(QLineF(screenOf(QPointF(400, 200)), middle() + QPointF(0, 100)).length() < 3); // right of the picture points down

    // A stroke lands under the pointer.
    view.setTool(ToolId::Brush);
    st.brush = BrushParams();
    st.brush.size = 12;
    st.brush.hardness = 100;
    st.foreground = Qt::red;
    st.dyn = BrushDynamics();
    auto mouse = [&](QEvent::Type type, const QPointF& p) {
        QMouseEvent e(type, p, view.viewport()->mapToGlobal(p), type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                      type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(view.viewport(), &e);
    };
    const int before = doc.historyIndex();
    mouse(QEvent::MouseButtonPress, screenOf(QPointF(250, 150)));
    mouse(QEvent::MouseMove, screenOf(QPointF(350, 150)));
    mouse(QEvent::MouseButtonRelease, screenOf(QPointF(350, 150)));
    CHECK(doc.historyIndex() == before + 1);
    CHECK(doc.image().pixelColor(300, 150) == QColor(Qt::red) && doc.image().pixelColor(300, 220) == QColor(Qt::white));
    // The second of two quick strokes arrives as a double-click: it paints as well.
    mouse(QEvent::MouseButtonDblClick, screenOf(QPointF(300, 220)));
    mouse(QEvent::MouseButtonRelease, screenOf(QPointF(300, 220)));
    CHECK(doc.image().pixelColor(300, 220) == QColor(Qt::red));
    // On screen the red is where it should be, turned.
    const QImage shot = view.viewport()->grab().toImage();
    CHECK(shot.pixelColor((screenOf(QPointF(300, 150)) * shot.devicePixelRatio()).toPoint()).red() > 200 &&
          shot.pixelColor((screenOf(QPointF(300, 150)) * shot.devicePixelRatio()).toPoint()).green() < 60);
    view.setRotation(0);

    // Fingers.
    Prefs keep = Preferences::get();
    Prefs pr = keep;
    pr.touchGestures = pr.touchRotate = pr.touchUndo = true;
    pr.fingerMoves = false;
    Preferences::instance()->set(pr);
    static QPointingDevice* screen = QTest::createTouchDevice();
    int down = 0;
    auto fingers = [&](QEvent::Type type, const QList<QPointF>& at) {
        QTest::QTouchEventWidgetSequence q = QTest::touchEvent(&view, screen, false);
        for (int i = 0; i < std::max(down, int(at.size())); ++i) {
            const QPoint p = view.viewport()->mapTo(&view, at[std::min<int>(i, int(at.size()) - 1)].toPoint());
            if (type == QEvent::TouchEnd)
                q.release(i, p, &view);
            else if (i >= down)
                q.press(i, p, &view);
            else
                q.move(i, p, &view);
        }
        q.commit(true);
        down = type == QEvent::TouchEnd ? 0 : int(at.size());
    };
    int undos = 0, redos = 0;
    QObject::connect(&view, &CanvasView::undoRequested, &view, [&](bool redo) { ++(redo ? redos : undos); });
    int steps = doc.historyIndex();
    fingers(QEvent::TouchBegin, {QPointF(200, 100)}); // one finger paints
    fingers(QEvent::TouchUpdate, {QPointF(240, 100)});
    fingers(QEvent::TouchEnd, {QPointF(280, 100)});
    CHECK(doc.historyIndex() == steps + 1);
    steps = doc.historyIndex();
    fingers(QEvent::TouchBegin, {QPointF(200, 250)}); // two fingers zoom in and turn, without painting
    fingers(QEvent::TouchUpdate, {QPointF(200, 250), QPointF(300, 250)});
    fingers(QEvent::TouchUpdate, {QPointF(175, 250), QPointF(325, 250)});
    fingers(QEvent::TouchUpdate, {QPointF(150, 250), QPointF(350, 250)});
    CHECK(view.zoom() > 1.5 && view.zoom() < 2.1 && view.rotation() == 0);
    for (int a = 5; a <= 60; a += 5) {
        const double r = a * 3.14159265 / 180;
        const QPointF d(100 * std::cos(r), 100 * std::sin(r));
        fingers(QEvent::TouchUpdate, {QPointF(250, 250) - d, QPointF(250, 250) + d});
    }
    CHECK(view.rotation() > 35 && view.rotation() < 62); // clockwise, like the fingers
    fingers(QEvent::TouchEnd, {QPointF(200, 163), QPointF(300, 337)});
    CHECK(doc.historyIndex() == steps && undos == 0);
    for (int n : {2, 3}) { // taps
        QList<QPointF> at;
        for (int i = 0; i < n; ++i)
            at << QPointF(150 + 60 * i, 200);
        fingers(QEvent::TouchBegin, {at[0]});
        fingers(QEvent::TouchUpdate, at);
        fingers(QEvent::TouchEnd, at);
    }
    CHECK(undos == 1 && redos == 1 && doc.historyIndex() == steps);
    pr.fingerMoves = true;
    Preferences::instance()->set(pr);
    view.setRotation(0);
    view.setZoomCentered(3);
    const QPointF was = view.viewToImage(QPointF(0, 0));
    fingers(QEvent::TouchBegin, {QPointF(200, 100)});
    fingers(QEvent::TouchUpdate, {QPointF(140, 100)});
    fingers(QEvent::TouchEnd, {QPointF(140, 100)});
    CHECK(std::fabs(view.viewToImage(QPointF(0, 0)).x() - was.x() - 20) < 1 && doc.historyIndex() == steps);
    Preferences::instance()->set(keep);
}

static void perspective()
{
    QImage white(400, 300, QImage::Format_ARGB32_Premultiplied);
    white.fill(Qt::white);
    Document doc(white);
    CHECK(Perspective::load(&doc).points == 0);
    Perspective::Guide g = Perspective::standard(&doc, 1);
    g.vp[0] = QPointF(200, 100);
    Perspective::save(&doc, g);
    CHECK(Perspective::load(&doc) == g);
    // A shaky stroke towards the point ends up exactly on the line to it.
    Perspective::Follower f;
    f.begin(&doc, QPointF(50, 250), true);
    CHECK(f.active() && !f.at(QPointF(52, 248), 1.0));
    const auto end = f.at(QPointF(118, 188), 1.0);
    CHECK(end && std::fabs((end->x() - 50) + (end->y() - 250)) < 0.01 && std::fabs(end->x() - 115) < 0.5);
    f.begin(&doc, QPointF(50, 250), true); // nearly level: level
    CHECK(f.at(QPointF(150, 243), 1.0)->y() == 250);
    f.begin(&doc, QPointF(50, 250), true); // nearly upright: upright
    CHECK(std::fabs(f.at(QPointF(55, 150), 1.0)->x() - 50) < 1e-6);
    f.begin(&doc, QPointF(50, 250), false);
    CHECK(*f.at(QPointF(51, 250), 1.0) == QPointF(51, 250));
    // It comes back from a saved file, and with a real brush.
    QTemporaryDir tmp;
    QString why;
    CHECK(Psd::write(doc, tmp.filePath("p.psd"), &why));
    std::unique_ptr<Document> back(Psd::read(tmp.filePath("p.psd"), &why));
    CHECK(back && Perspective::load(back.get()) == g);
    ToolSettings st;
    CanvasView view(&doc, &st);
    PaintTool brush(&view, &st, ToolId::Brush);
    st.brush.size = 6;
    st.brush.hardness = 100;
    st.foreground = Qt::black;
    ToolEvent e;
    e.button = Qt::LeftButton;
    e.pos = QPointF(50, 250);
    brush.press(e);
    e.pos = QPointF(130, 185);
    brush.move(e);
    e.pos = QPointF(160, 120);
    brush.release(e);
    CHECK(doc.image().pixelColor(100, 200).red() < 40 && doc.image().pixelColor(130, 185).red() > 200);
}

static void versionHistory()
{
    QTemporaryDir tmp;
    const QString file = tmp.filePath("holiday.png");
    QImage img(80, 60, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::red);
    CHECK(img.save(file)); // made by another program
    Versions* v = Versions::instance();
    auto save = [&](const QColor& c) {
        img.fill(c);
        Document d(img);
        v->beforeSave(file);
        v->waitForCopies();
        CHECK(img.save(file));
        v->afterSave(&d, file);
        v->waitForCopies();
        QApplication::processEvents();
    };
    save(Qt::green);
    save(Qt::blue);
    auto all = v->list(file);
    CHECK(all.size() == 3 && v->files().contains(QFileInfo(file).absoluteFilePath()));
    if (all.size() == 3) {
        CHECK(QImage(all[0].file).pixelColor(5, 5) == QColor(Qt::blue) && QImage(all[1].file).pixelColor(5, 5) == QColor(Qt::green));
        CHECK(QImage(all[2].file).pixelColor(5, 5) == QColor(Qt::red) && all[2].found && !all[0].found);
        CHECK(!v->preview(all[0]).isNull() && all[0].size == QSize(80, 60));
        v->setNote(file, all[1].id, "the green one");
        v->setKeep(file, all[1].id, true);
        v->remove(file, all[0].id);
        all = v->list(file);
        CHECK(all.size() == 2 && all[0].note == "the green one" && all[0].keep);
    }
    CHECK(QFile::exists(file));
    v->removeAll(file);
    CHECK(v->list(file).empty() && !v->files().contains(QFileInfo(file).absoluteFilePath()));

    // Thinning out: today's all stay, then one a day, later one a week; kept and named ones always stay.
    std::vector<Versions::Version> many;
    const QDateTime now(QDate(2026, 12, 23), QTime(12, 0));
    for (int i = 0; i < 400; ++i) {
        Versions::Version x;
        x.id = QString::number(i);
        x.when = now.addSecs(-i * 6 * 3600);
        x.keep = i == 399;
        many.push_back(x);
    }
    const QStringList gone = Versions::thinned(many, now, 1000);
    CHECK(!gone.contains("0") && !gone.contains("1") && !gone.contains("399"));
    const int left = 400 - int(gone.size());
    CHECK(left > 60 && left < 90);
    CHECK(400 - Versions::thinned(many, now, 20).size() <= 21);
}

// PEP_TOUR=<folder>: opens every window the menus can open, keeps a picture of each and closes it again
// (PEP_TOUR_ONLY=<menu path part> for some of them, PEP_TOUR_STYLE=<1 to 4> in another workspace style). For looking at them side by side.
void MainWindowChecks::windowTour(const QString& folder, const QString& only)
{
    QTextStream out(stdout);
    QDir().mkpath(folder);
    Theme::apply(*qApp);
    Filters::installSmartFilterRunner();
    Templates::loadFonts();
    if (qEnvironmentVariableIsSet("PEP_TOUR_STYLE")) { // one of the other workspace styles (1 to 4)
        Prefs p = Preferences::get();
        p.uiStyle = qEnvironmentVariableIntValue("PEP_TOUR_STYLE");
        Preferences::instance()->set(p);
    }
    MainWindow w;
    w.resize(1500, 900);
    w.show();
    QImage pic(900, 600, QImage::Format_ARGB32_Premultiplied);
    if (QImage given(qEnvironmentVariable("PEP_TOUR_PICTURE")); !given.isNull())
        pic = given.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    else
        pic.fill(QColor(120, 160, 200));
    QString name;
    int shot = 0;
    QTimer watch;
    QObject::connect(&watch, &QTimer::timeout, &w, [&] {
        QWidget* top = QApplication::activeModalWidget();
        if (!top)
            top = QApplication::activePopupWidget();
        if (!top)
            return;
        QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
        QString file = name;
        file.replace(QRegularExpression("[^A-Za-z0-9]+"), "-");
        const bool message = qobject_cast<QMessageBox*>(top);
        top->grab().save(folder + "/" + file + (shot++ ? QString("-%1").arg(shot) : QString()) + ".png");
        out << name << ": " << top->windowTitle() << " " << top->width() << "x" << top->height()
            << (message ? " MESSAGE " + static_cast<QMessageBox*>(top)->text().left(100).replace('\n', ' ') : QString()) << "\n";
        out.flush();
        if (auto* d = qobject_cast<QDialog*>(top))
            d->reject();
        else
            top->close();
    });
    std::function<void(QMenu*, const QString&)> walk = [&](QMenu* menu, const QString& path) {
        const QList<QAction*> actions = menu->actions();
        for (QAction* a : actions) {
            const QString full = path + "/" + QString(a->text()).remove('&');
            if (a->menu()) {
                emit a->menu()->aboutToShow();
                walk(a->menu(), full);
                continue;
            }
            if (!(full.endsWith("...") || full.endsWith(QChar(0x2026))) || (!only.isEmpty() && !full.contains(only, Qt::CaseInsensitive)))
                continue;
            while (w.m_tabs->count()) {
                QWidget* old = w.m_tabs->widget(0);
                w.m_tabs->removeTab(0);
                delete old;
            }
            w.addDocument(new Document(pic), true);
            Document* d = w.currentView()->document();
            Layer* copy = d->duplicateLayer(d->activeLayer());
            d->setActiveLayer(copy);
            QImage sel(pic.size(), QImage::Format_Grayscale8);
            sel.fill(0);
            QPainter(&sel).fillRect(QRect(150, 100, 400, 300), Qt::white);
            d->setSelection(sel);
            d->setModified(false);
            QApplication::processEvents();
            if (!a->isEnabled()) {
                out << full << ": off\n";
                continue;
            }
            name = full.mid(1);
            shot = 0;
            watch.start(400);
            a->trigger();
            for (int i = 0; i < 6; ++i) {
                QThread::msleep(20);
                QApplication::processEvents();
            }
            watch.stop();
            if (!shot)
                out << name << ": no window\n";
            out.flush();
        }
    };
    for (QAction* a : w.menuBar()->actions())
        if (a->menu())
            walk(a->menu(), "/" + QString(a->text()).remove('&'));
}

void MainWindowChecks::windows()
{
    // Canvas Size: units, "Relative" and the color of new areas.
    CanvasSizeDialog c(QSize(600, 400), 100, Qt::red, Qt::blue, nullptr);
    CHECK(c.newSize() == QSize(600, 400) && c.extension() == QColor(Qt::blue));
    auto boxes = c.findChildren<QDoubleSpinBox*>();
    CHECK(boxes.size() == 2);
    auto* relative = c.findChild<QCheckBox*>("canvasRelative");
    c.findChild<QCheckBox*>("canvasConstrain")->setChecked(false);
    relative->setChecked(true);
    CHECK(boxes[0]->value() == 0);
    boxes[0]->setValue(-100);
    boxes[1]->setValue(50);
    CHECK(c.newSize() == QSize(500, 450));
    auto* unit = c.findChildren<QComboBox*>().first();
    unit->setCurrentIndex(2); // inches at 100 per inch
    CHECK(std::abs(boxes[0]->value() + 1) < 1e-6 && std::abs(boxes[1]->value() - 0.5) < 1e-6);
    relative->setChecked(false);
    CHECK(std::abs(boxes[0]->value() - 5) < 1e-6 && c.newSize() == QSize(500, 450));
    unit->setCurrentIndex(1);
    boxes[1]->setValue(200);
    CHECK(c.newSize().height() == 800);
    unit->setCurrentIndex(0);
    // Constrain proportions: the other side follows, in every unit, also with "Relative".
    {
        auto* constrain = c.findChild<QCheckBox*>("canvasConstrain");
        boxes[0]->setValue(300);
        CHECK(c.newSize() == QSize(300, 800));
        constrain->setChecked(true);
        CHECK(c.newSize() == QSize(300, 200) && boxes[1]->value() == 200);
        boxes[1]->setValue(800);
        CHECK(c.newSize() == QSize(1200, 800) && boxes[0]->value() == 1200);
        unit->setCurrentIndex(1);
        boxes[0]->setValue(50);
        CHECK(c.newSize() == QSize(300, 200) && boxes[1]->value() == 50);
        unit->setCurrentIndex(2);
        boxes[0]->setValue(9);
        CHECK(c.newSize() == QSize(900, 600) && std::abs(boxes[1]->value() - 6) < 1e-6);
        unit->setCurrentIndex(0);
        relative->setChecked(true);
        boxes[0]->setValue(60);
        CHECK(c.newSize() == QSize(660, 440) && boxes[1]->value() == 40);
        boxes[1]->setValue(-200);
        CHECK(c.newSize() == QSize(300, 200) && boxes[0]->value() == -300);
        relative->setChecked(false);
        CanvasSizeDialog tall(QSize(400, 600), 100, Qt::red, Qt::blue, nullptr);
        CHECK(tall.findChild<QCheckBox*>("canvasConstrain")->isChecked()); // remembered
        auto sides = tall.findChildren<QDoubleSpinBox*>();
        sides[0]->setValue(30000); // the height would be too large
        CHECK(tall.newSize() == QSize(20000, 30000) && sides[0]->value() == 20000);
        constrain->setChecked(false);
        boxes[0]->setValue(500);
        CHECK(c.newSize() == QSize(500, 200));
        const QString shots = qEnvironmentVariable("PEP_SIZE_SHOTS");
        if (!shots.isEmpty())
            tall.grab().save(shots + "/canvas-size.png");
    }

    // Image > Adjustments on a layer mask and on an alpha channel; the picture itself stays.
    {
        MainWindow w;
        QImage pic(80, 60, QImage::Format_RGB32);
        pic.fill(QColor(90, 140, 200));
        w.addDocument(new Document(pic), true);
        Document* d = w.currentView()->document();
        Layer* l = d->addLayer("L");
        l->image = pic.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        l->mask.image = QImage(80, 60, QImage::Format_Grayscale8);
        l->mask.image.fill(100);
        d->commit("Mask");
        d->setMaskEditing(true);
        const QJsonObject levels{{"rgb", QJsonArray{0, 200, 1.0, 0, 255}}};
        w.applyAdjustmentStep(int(AdjKind::Levels), levels, false);
        l = d->activeLayer();
        CHECK(std::abs(l->mask.valueAt(20, 20) - 128) <= 1 && l->image.pixelColor(20, 20) == QColor(90, 140, 200));
        {
            AdjustmentEditDialog dlg(d, AdjKind::Threshold, nullptr);
            dlg.reject(); // Cancel puts the mask back
        }
        CHECK(std::abs(d->activeLayer()->mask.valueAt(20, 20) - 128) <= 1);
        d->setMaskEditing(false);
        AlphaChannel c;
        c.name = "A";
        c.image = QImage(80, 60, QImage::Format_Grayscale8);
        c.image.fill(60);
        ChannelList list = Channels::list(d);
        list.list.push_back(c);
        Channels::setList(d, list);
        d->commit("Channel");
        d->setActiveChannel(Channels::kAlphaBase);
        w.applyAdjustmentStep(int(AdjKind::Invert), {}, false);
        CHECK(std::abs(Channels::list(d).list[0].image.pixelColor(5, 5).red() - 195) <= 1);
        CHECK(d->activeLayer()->image.pixelColor(20, 20) == QColor(90, 140, 200));
        d->undo();
        CHECK(Channels::list(d).list[0].image.pixelColor(5, 5).red() == 60);
        d->setModified(false);
    }

    // Levels: dragging the triangles under the histogram.
    QImage grey(64, 64, QImage::Format_ARGB32_Premultiplied);
    grey.fill(QColor(128, 128, 128));
    AdjustmentEditor levels(AdjKind::Levels, {}, grey);
    levels.resize(300, 500);
    levels.show();
    QApplication::processEvents();
    QWidget* in = nullptr;
    for (QWidget* w : levels.findChildren<QWidget*>())
        if (w->size() == QSize(270, 13))
            in = w;
    CHECK(in);
    if (in) {
        QTest::mousePress(in, Qt::LeftButton, {}, QPoint(7, 6));
        QMouseEvent m(QEvent::MouseMove, QPointF(47, 6), in->mapToGlobal(QPointF(47, 6)), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(in, &m);
        QTest::mouseRelease(in, Qt::LeftButton, {}, QPoint(47, 6));
        const QJsonArray a = levels.params().value("rgb").toArray();
        CHECK(a.at(0).toDouble() == 40 && a.at(1).toDouble() == 255);
        const int mid = 7 + 40 + int(215 * std::pow(0.5, a.at(2).toDouble()));
        QTest::mousePress(in, Qt::LeftButton, {}, QPoint(mid, 6));
        QMouseEvent m2(QEvent::MouseMove, QPointF(mid - 40, 6), in->mapToGlobal(QPointF(mid - 40, 6)), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(in, &m2);
        QTest::mouseRelease(in, Qt::LeftButton, {}, QPoint(mid - 40, 6));
        CHECK(levels.params().value("rgb").toArray().at(2).toDouble() > 1.2); // to the left = brighter
    }

    // Fill and Stroke with a blend mode.
    MainWindow w;
    w.addDocument(new Document(grey.copy()), true);
    Document* d = w.currentView()->document();
    QTimer::singleShot(0, [] {
        auto* dlg = qobject_cast<FillDialog*>(QApplication::activeModalWidget());
        CHECK(dlg);
        if (dlg) {
            dlg->setValues({{"contents", int(FillDialog::Gray)}, {"opacity", 100}, {"mode", "Multiply"}});
            dlg->accept();
        }
    });
    w.editFill();
    CHECK(std::abs(qRed(d->image().pixel(30, 30)) - 64) <= 1);
    CHECK(d->isModified());
}

int runPolishChecks()
{
    s_failed = 0;
    if (qEnvironmentVariableIsSet("PEP_TOUR")) {
        MainWindowChecks::windowTour(qEnvironmentVariable("PEP_TOUR"), qEnvironmentVariable("PEP_TOUR_ONLY"));
        return 0;
    }
    if (qEnvironmentVariableIsSet("PEP_PS_FILES"))
        tryRealFiles(qEnvironmentVariable("PEP_PS_FILES"));
    if (qEnvironmentVariableIsSet("PEP_PS_ACTIONS"))
        MainWindowChecks::playActions(qEnvironmentVariable("PEP_PS_ACTIONS"));
    CHECK(BrushLibrary::instance()->presets().size() > 20);
    greysStayGrey();
    recordedSteps();
    templates();
    turnedView();
    perspective();
    versionHistory();
    MainWindowChecks::windows();
    if (qEnvironmentVariableIsSet("PEP_STROKES"))
        paintSheet(qEnvironmentVariable("PEP_STROKES"), qEnvironmentVariable("PEP_STROKES_GROUP"));
    return s_failed;
}
