// Checks for live filters and masks, Frequency Separation, the Tone Brush, star stacking, 360-degree photos, the
// photo browser, updates, PDF, the color wheel, lessons, and the drawing and comic tools.
#include "Adjustments.h"
#include "CanvasView.h"
#include "Compositor.h"
#include "Document.h"
#include "FilterUtil.h"
#include "Filters.h"
#include "FrequencySplit.h"
#include "HighBit.h"
#include "HomePage.h"
#include "ColorSwatches.h"
#include "ToolBox.h"
#include "Layer.h"
#include "LiveFilter.h"
#include "Audio.h"
#include "Balloon.h"
#include "Perspective.h"
#include "PyPlugins.h"
#include "Video.h"
#include "minecraft/Addon.h"
#include "model/ModelView.h"
#include "panels/VideoTimeline.h"
#include "dialogs/GroupShotDialog.h"
#include "dialogs/LithophaneDialog.h"
#include "dialogs/PhoneHdrDialog.h"
#include "dialogs/PaperModelDialog.h"
#include "dialogs/CraftDialog.h"
#include "dialogs/ShareDialogs.h"
#include "dialogs/StickerDialog.h"
#include "dialogs/TemplatesDialog.h"
#include "ImageOps.h"
#include <QClipboard>
#include <QFileDialog>
#include <QMessageBox>
#include <QWindow>
#include "MainWindow.h"
#include "PsdFormat.h"
#include "dialogs/PhotoLayerDialogs.h"
#include "tools/PhotoTextTool.h"
#include "tools/TextTool.h"
#include "tools/ToneBrushTool.h"
#include "Panorama360.h"
#include "PhotoLibrary.h"
#include "Updates.h"
#include "dialogs/PhotoBrowser.h"
#include "dialogs/UpdateDialog.h"
#include "ColorHarmony.h"
#include "SpriteAnim.h"
#include "Scopes.h"
#include "Pdf.h"
#include "Comic.h"
#include "DrawGuides.h"
#include "LineArt.h"
#include "LessonCoach.h"
#include "Animation.h"
#include "PixelArt.h"
#include "ToolSettings.h"
#include "dialogs/CameraRawDialog.h"
#include "dialogs/MaskCanvas.h"
#include <QSlider>
#include "panels/LayersPanel.h"
#include "tools/PaintTool.h"
#include "panels/TimelinePanel.h"
#include <QFormLayout>
#include <QMouseEvent>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include "Gmic.h"
#include "Help.h"
#include <QMenu>
#include <QTextBrowser>
#include "UiStyle.h"
#include "Preferences.h"
#include "Lessons.h"
#include "OptionsBar.h"
#include "PanelArea.h"
#include "Shortcuts.h"
#include "Licenses.h"
#include "dialogs/AboutDialog.h"
#include "dialogs/HelpWindow.h"
#include "dialogs/LessonsDialog.h"
#include <QStackedWidget>
#include <QRegularExpression>
#include "TimeLapse.h"
#include "Actions.h"
#include "ImageAssets.h"
#include "ImageTrace.h"
#include "VectorPath.h"
#include "dialogs/ImageTraceDialog.h"
#include <QSvgRenderer>
#include <QBuffer>
#include "Theme.h"
#include <QScreen>
#include <QScrollBar>
#include <QProgressDialog>
#include <QPushButton>
#include "VideoFFmpeg.h"
#include "dialogs/TimeLapseDialog.h"
#include "MyPaint.h"
#include "LayerStyle.h"
#include "tools/AutoColorTool.h"
#include "tools/ComicPanelTool.h"
#include "SmartObject.h"
#include "ExtraFormats.h"
#include "dialogs/PdfDialog.h"
#include <QPdfWriter>
#include <QTimer>
#include "panels/ScopePanels.h"
#include "PhotoInfo.h"
#include "StarStack.h"
#include "dialogs/SkyDialogs.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDir>
#include <QLabel>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPlainTextEdit>
#include <QDoubleSpinBox>
#include <QLineEdit>
#include <QSettings>
#include <QToolButton>
#include <QListView>
#include <QListWidget>
#include <QThread>
#include <QtTest/QTest>
#include <QElapsedTimer>
#include <QPainter>
#include <QTemporaryDir>
#include <QTextStream>

#include <algorithm>
#include <cmath>
#include <random>
#include <utility>
#ifdef __GLIBC__
#include <malloc.h>
#endif

namespace {
int s_failed = 0;

// A picture with soft areas, edges and fine detail.
QImage scene(int w, int h)
{
    QImage img(w, h, QImage::Format_ARGB32_Premultiplied);
    std::mt19937 rng(7);
    for (int y = 0; y < h; ++y) {
        QRgb* l = reinterpret_cast<QRgb*>(img.scanLine(y));
        for (int x = 0; x < w; ++x) {
            const int n = x > w / 2 ? int(rng() % 40) : 0;
            l[x] = qRgb(std::min(255, x * 200 / w + n), std::min(255, y * 200 / h + n), (x / 16 + y / 16) % 2 ? 40 : 180);
        }
    }
    return img;
}

int worst(const QImage& a, const QImage& b, const QRect& in = {})
{
    if (a.size() != b.size())
        return 999;
    int m = 0;
    const QRect r = in.isNull() ? a.rect() : in;
    for (int y = r.top(); y <= r.bottom(); ++y)
        for (int x = r.left(); x <= r.right(); ++x) {
            const QRgb p = a.pixel(x, y), q = b.pixel(x, y);
            m = std::max({m, std::abs(qRed(p) - qRed(q)), std::abs(qGreen(p) - qGreen(q)), std::abs(qBlue(p) - qBlue(q)),
                          std::abs(qAlpha(p) - qAlpha(q))});
        }
    return m;
}
} // namespace

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        if (!(cond)) {                                                                   \
            QTextStream(stderr) << "FAILED " << __FILE__ << ":" << __LINE__ << ": " #cond "\n"; \
            ++s_failed;                                                                  \
        }                                                                                \
    } while (0)

class StudioChecks // (a friend of MainWindow)
{
public:
    static void liveFilters();
    static void liveMasks();
    static void retouch();
    static void stars();
    static void sphere();
    static void browser();
    static void updates();
    static void updateWindow();
    static void home();
    static void panels();
    static void pdf();
    static void lessons();
    static void playLessons();
    static void help();
    static void about();
    static void trace();
};

void StudioChecks::liveFilters()
{
    const QImage pic = scene(700, 500);
    Document d(pic);
    auto blur = std::make_shared<Layer>();
    blur->adjustment = LiveFilter::make("gaussianBlur", {{"radius", 5.0}}, Qt::black, Qt::white);
    d.root()->addChild(blur);
    d.commit("blur");
    QImage want = pic;
    Filters::run("gaussianBlur", want, {{"radius", 5.0}}, {pic.size(), QPoint(), Qt::black, Qt::white});
    CHECK(worst(d.image(), want, QRect(30, 30, 600, 400)) <= 1);
    CHECK(qAlpha(d.image().pixel(0, 0)) == 255 && qAlpha(d.image().pixel(699, 250)) == 255); // no fading at the canvas edges
    CHECK(Compositor::liveReach(*d.root()) > 10);
    // Painting below: only part of it is redone, with the same result as doing it all again.
    Layer* bg = d.root()->children.front().get();
    const QRect spot(300, 200, 30, 20);
    {
        QPainter p(&bg->image);
        p.fillRect(spot, Qt::red);
    }
    d.refresh(spot);
    const QImage part = d.image().copy();
    CHECK(part.pixel(315, 210) != want.pixel(315, 210) && part.pixel(20, 20) == want.pixel(20, 20));
    CHECK(part.pixel(315, 195) != want.pixel(315, 195)); // the blur spreads it
    blur->live = QImage();
    d.refresh();
    CHECK(worst(part, d.image()) <= 1);
    // Mask, opacity, hidden.
    blur->mask.image = QImage(700, 500, QImage::Format_Grayscale8);
    blur->mask.image.fill(0);
    d.refresh();
    CHECK(worst(d.image(), bg->image) == 0);
    blur->mask.image.fill(255);
    // Clipped to a small layer: the picture around it stays sharp, the layer keeps its shape.
    auto small = Layer::createPixelLayer("small", scene(120, 90), QPoint(50, 60));
    d.root()->addChild(small, 1);
    blur->clipped = true;
    d.commit("clip");
    CHECK(worst(d.image(), bg->image, QRect(200, 0, 400, 400)) == 0);
    CHECK(worst(d.image(), small->image.copy(), QRect(0, 0, 1, 1)) >= 0 && d.image().pixel(110, 100) != small->image.pixel(60, 40));
    CHECK(d.image().pixel(49, 80) == bg->image.pixel(49, 80));
    // A filter that looks at the whole picture waits for a pause while something is painted.
    blur->clipped = false;
    blur->adjustment = LiveFilter::make("twirl", {{"angle", 120.0}}, Qt::black, Qt::white);
    d.commit("twirl");
    CHECK(Compositor::liveReach(*d.root()) == -1);
    const QImage before = d.image().copy();
    {
        QPainter p(&bg->image);
        p.fillRect(QRect(400, 260, 60, 60), Qt::green);
    }
    d.refresh(QRect(400, 260, 60, 60));
    CHECK(worst(before, d.image()) == 0);
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < 1500 && worst(before, d.image()) == 0)
        QApplication::processEvents(QEventLoop::AllEvents, 50);
    CHECK(worst(before, d.image()) > 0);
    // Two settings changes between two redraws.
    for (double r : {20.0, 35.0, 50.0}) {
        blur->adjustment = LiveFilter::make("gaussianBlur", {{"radius", r - 1}}, Qt::black, Qt::white);
        blur->adjustment = LiveFilter::make("gaussianBlur", {{"radius", r}}, Qt::black, Qt::white);
        d.refresh();
        const QImage now = d.image().copy();
        blur->live = QImage();
        d.refresh();
        CHECK(worst(now, d.image()) == 0);
    }
    // Inside a group that stands alone, it works on that group only.
    LayerPtr g = Layer::createGroup("g");
    g->blend = BlendMode::Normal;
    LayerPtr b2 = d.root()->takeChild(blur.get());
    LayerPtr s2 = d.root()->takeChild(small.get());
    g->addChild(s2);
    g->addChild(b2);
    d.root()->addChild(g);
    b2->adjustment = LiveFilter::make("gaussianBlur", {{"radius", 6.0}}, Qt::black, Qt::white);
    d.commit("group");
    CHECK(worst(d.image(), bg->image, QRect(300, 200, 300, 250)) == 0);
    CHECK(d.image().pixel(46, 100) != bg->image.pixel(46, 100)); // it spreads beyond the small layer's edge

    // PSD: here it stays a live filter, elsewhere it is the filtered picture; 16 bits too.
    QTemporaryDir tmp;
    for (int bits : {8, 16}) {
        Document e(pic);
        if (bits == 16)
            HighBit::convert(&e, 16);
        auto f = std::make_shared<Layer>();
        f->name = "Live";
        f->adjustment = LiveFilter::make("gaussianBlur", {{"radius", 7.0}}, Qt::black, Qt::white);
        f->opacity = 200;
        e.root()->addChild(f);
        e.commit("f");
        const QString path = tmp.path() + QString("/live%1.psd").arg(bits);
        QString err;
        CHECK(e.save(path, 90, &err));
        std::unique_ptr<Document> own(Document::load(path, &err));
        CHECK(own && own->root()->children.size() == 2 && own->root()->children[1]->adjustment
              && own->root()->children[1]->adjustment->kind == AdjKind::LiveFilter
              && LiveFilter::params(*own->root()->children[1]->adjustment).value("radius").toDouble() == 7.0);
        CHECK(own && worst(own->image(), e.image()) <= 1);
        Psd::setIgnoreOwnData(true);
        std::unique_ptr<Document> other(Document::load(path, &err));
        Psd::setIgnoreOwnData(false);
        CHECK(other && other->root()->children.size() == 2 && !other->root()->children[1]->adjustment
              && !other->root()->children[1]->image.isNull());
        CHECK(other && worst(other->image(), e.image()) <= 2);
    }
    // Every filter offered runs.
    if (qEnvironmentVariableIsSet("PEP_ALL_LIVE")) {
        Document e(scene(160, 120));
        auto f = std::make_shared<Layer>();
        e.root()->addChild(f);
        for (const LiveFilter::Choice& c : LiveFilter::choices()) {
            f->adjustment = LiveFilter::make(c.id, {}, Qt::black, Qt::white);
            e.refresh();
            if (f->live.isNull() || worst(e.image(), e.root()->children[0]->image) == 0)
                QTextStream(stdout) << "live filter does nothing: " << c.id << "\n";
        }
    }
}

void StudioChecks::liveMasks()
{
    // Dark left half, light right half; an Invert layer that only shows on the highlights.
    QImage pic(400, 200, QImage::Format_ARGB32_Premultiplied);
    pic.fill(qRgb(30, 30, 30));
    {
        QPainter p(&pic);
        p.fillRect(200, 0, 200, 200, QColor(220, 220, 220));
        p.fillRect(0, 100, 100, 100, QColor(20, 40, 230));
    }
    Document d(pic);
    auto inv = std::make_shared<Layer>();
    inv->adjustment = std::make_shared<AdjustmentData>(AdjustmentData{AdjKind::Invert, {}});
    inv->liveMask = std::make_shared<LiveMask>(LiveMask::highlights());
    d.root()->addChild(inv);
    d.commit("m");
    CHECK(qRed(d.image().pixel(50, 50)) == 30 && qRed(d.image().pixel(300, 50)) == 35);
    // It follows the picture.
    Layer* bg = d.root()->children[0].get();
    {
        QPainter p(&bg->image);
        p.fillRect(20, 20, 30, 30, Qt::white);
    }
    d.refresh(QRect(20, 20, 30, 30));
    CHECK(qRed(d.image().pixel(35, 35)) == 0 && qRed(d.image().pixel(60, 35)) == 30);
    // By color.
    LiveMask m;
    m.lumOn = false;
    m.hueOn = true;
    m.hue = 234;
    inv->liveMask = std::make_shared<LiveMask>(m);
    d.refresh();
    CHECK(qBlue(d.image().pixel(50, 150)) == 25 && qRed(d.image().pixel(300, 50)) == 220);
    // By detail: the smooth area is left alone, the noisy one isn't.
    Document n(scene(400, 300));
    LiveMask det;
    det.lumOn = false;
    det.detailOn = true;
    auto i2 = std::make_shared<Layer>();
    i2->adjustment = inv->adjustment;
    i2->liveMask = std::make_shared<LiveMask>(det);
    QImage half = n.root()->children[0]->image;
    {
        QPainter p(&half);
        p.fillRect(0, 0, 180, 300, QColor(90, 90, 90));
    }
    n.root()->children[0]->image = half;
    n.root()->addChild(i2);
    n.commit("d");
    CHECK(qRed(n.image().pixel(60, 100)) == 90 && worst(n.image(), half, QRect(250, 50, 100, 100)) > 60);
    // A pixel layer masked by its own brightness; together with a painted mask; PSD round trip.
    auto top = Layer::createPixelLayer("top", pic);
    LiveMask own = LiveMask::highlights();
    own.source = 1;
    top->liveMask = std::make_shared<LiveMask>(own);
    top->mask.image = QImage(400, 200, QImage::Format_Grayscale8);
    top->mask.image.fill(255);
    {
        QPainter p(&top->mask.image);
        p.fillRect(300, 0, 100, 200, Qt::black);
    }
    QImage green(400, 200, QImage::Format_ARGB32_Premultiplied);
    green.fill(Qt::green);
    Document e(green);
    e.root()->addChild(top);
    e.commit("own");
    CHECK(e.image().pixel(250, 50) == qRgb(220, 220, 220) && e.image().pixel(50, 50) == qRgb(0, 255, 0)
          && e.image().pixel(350, 50) == qRgb(0, 255, 0));
    QTemporaryDir tmp;
    QString err;
    CHECK(e.save(tmp.path() + "/m.psd", 90, &err));
    std::unique_ptr<Document> back(Document::load(tmp.path() + "/m.psd", &err));
    CHECK(back && back->root()->children[1]->liveMask && back->root()->children[1]->mask.valueAt(50, 50) == 255
          && worst(back->image(), e.image()) == 0);
    Psd::setIgnoreOwnData(true);
    std::unique_ptr<Document> other(Document::load(tmp.path() + "/m.psd", &err));
    Psd::setIgnoreOwnData(false);
    CHECK(other && !other->root()->children[1]->liveMask && worst(other->image(), e.image()) <= 1);
    // As an ordinary mask it looks the same.
    top->mask = LiveMasks::baked(*top, e.size());
    top->liveMask.reset();
    const QImage was = e.image().copy();
    e.refresh();
    CHECK(worst(was, e.image()) <= 1);
}

void StudioChecks::retouch()
{
    // Frequency Separation gives back the original exactly.
    const QImage pic = scene(300, 200);
    for (int method : {0, 1, 2}) {
        const FrequencySplit::Result r = FrequencySplit::split(pic, QImage(), 6, method);
        Document d(r.tones);
        auto t = Layer::createPixelLayer("t", r.texture);
        t->blend = BlendMode::LinearLight;
        t->clipped = true;
        d.root()->addChild(t);
        d.refresh();
        CHECK(worst(d.image(), pic) <= 1);
    }
    // Tone Brush: a bright, reddish object over a dark blue backdrop takes on its light, detail stays.
    QImage back(300, 200, QImage::Format_ARGB32_Premultiplied);
    back.fill(qRgb(40, 50, 90));
    QImage obj(120, 100, QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < 100; ++y)
        for (int x = 0; x < 120; ++x)
            obj.setPixel(x, y, (x / 3) % 2 ? qRgb(230, 170, 150) : qRgb(200, 140, 120));
    const QImage m = ToneBrushTool::matched(obj, QPoint(80, 40), back, 60, true);
    long sum[3] = {0, 0, 0};
    for (int y = 40; y < 60; ++y)
        for (int x = 40; x < 80; ++x) {
            sum[0] += qRed(m.pixel(x, y));
            sum[1] += qGreen(m.pixel(x, y));
            sum[2] += qBlue(m.pixel(x, y));
        }
    CHECK(std::abs(sum[0] / 800 - 40) < 8 && std::abs(sum[1] / 800 - 50) < 8 && std::abs(sum[2] / 800 - 90) < 8);
    CHECK(qRed(m.pixel(60, 50)) != qRed(m.pixel(63, 50)));
    MainWindow w;
    w.addDocument(new Document(back), true);
    CanvasView* v = w.currentView();
    Document* d = v->document();
    d->root()->addChild(Layer::createPixelLayer("obj", obj, QPoint(80, 40)));
    d->setActiveLayer(d->root()->children[1].get());
    d->commit("paste");
    ToneBrushTool tool(v, &w.m_settings);
    ToolEvent e;
    e.pos = QPointF(140, 90);
    e.button = Qt::LeftButton;
    tool.press(e);
    tool.release(e);
    CHECK(d->root()->children.size() == 3 && d->root()->children[2]->clipped);
    CHECK(qRed(d->image().pixel(140, 90)) < 80 && d->image().pixel(90, 45) == obj.pixel(10, 5));
    tool.press(e);
    tool.release(e);
    CHECK(d->root()->children.size() == 3);
}

void StudioChecks::stars()
{
    // A sky that turns behind a dark hill, with noise, town glow, one plane and one hot pixel.
    const int w = 900, h = 600, n = 8;
    std::mt19937 rng(3);
    std::uniform_real_distribution<double> u(0, 1);
    struct S {
        double x, y, f;
    };
    std::vector<S> sky;
    for (int i = 0; i < 900; ++i)
        sky.push_back({u(rng) * 1400 - 250, u(rng) * 1000 - 250, 0.02 + 0.5 * std::pow(u(rng), 6)});
    auto frame = [&](int k, bool noisy) {
        StarStack::Frame f;
        f.w = w;
        f.h = h;
        f.d.assign(size_t(w) * h * 3, 0.f);
        std::mt19937 r(unsigned(100 + k));
        std::normal_distribution<float> g(0.f, 0.012f);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                for (size_t c = 0; c < 3; ++c)
                    f.d[(size_t(y) * w + x) * 3 + c] = 0.02f + 0.04f * float(y) / h * (c == 0 ? 1.3f : 1.f);
        const double a = k * 0.6 * 3.14159265 / 180, cx = 450, cy = -300;
        for (const S& s : sky) {
            const double dx = s.x - cx, dy = s.y - cy;
            const double x = cx + dx * std::cos(a) - dy * std::sin(a), y = cy + dx * std::sin(a) + dy * std::cos(a);
            for (int j = int(y) - 4; j <= int(y) + 5; ++j)
                for (int i = int(x) - 4; i <= int(x) + 5; ++i)
                    if (i >= 0 && j >= 0 && i < w && j < h)
                        for (size_t c = 0; c < 3; ++c)
                            f.d[(size_t(j) * w + i) * 3 + c] += float(s.f * std::exp(-((i - x) * (i - x) + (j - y) * (j - y)) / 2.4));
        }
        if (k == 3 && noisy)
            for (int x = 0; x < w; ++x)
                for (size_t c = 0; c < 3; ++c)
                    f.d[(size_t(150 + x / 9) * w + x) * 3 + c] = 0.8f;
        for (int y = 440; y < h; ++y)
            for (int x = 0; x < w; ++x)
                for (size_t c = 0; c < 3; ++c)
                    f.d[(size_t(y) * w + x) * 3 + c] = (x / 10 + y / 10) % 2 ? 0.03f : 0.005f;
        if (noisy)
            for (float& v : f.d)
                v = std::max(0.f, v + g(r));
        return f;
    };
    const auto found = StarStack::findStars(frame(0, true));
    CHECK(found.size() > 60);
    const StarStack::Warp warp = StarStack::match(found, StarStack::findStars(frame(6, true)), w, h);
    CHECK(warp.matched > 20);
    // A star of the first photo is where the turn puts it.
    const double a = 6 * 0.6 * 3.14159265 / 180;
    const QPointF p = warp.map(500, 200), q(450 + 50 * std::cos(a) - 500 * std::sin(a), -300 + 50 * std::sin(a) + 500 * std::cos(a));
    QTextStream(stdout) << "stars " << found.size() << " matched " << warp.matched << " off " << std::hypot(p.x() - q.x(), p.y() - q.y()) << "\n";
    CHECK(std::hypot(p.x() - q.x(), p.y() - q.y()) < 0.5);
    StarStack::Options o;
    StarStack::Result r = StarStack::runFrames(n, [&](int k) { return frame(k, true); }, {}, o, {}, nullptr);
    CHECK(r.used == n && r.skipped.empty() && !r.ground.isNull());
    // Less noise, and no trace of the plane.
    const StarStack::Frame clean = frame(0, false);
    auto error = [&](const StarStack::Frame& f, int y0, int y1) {
        double s = 0;
        int m = 0;
        for (int y = y0; y < y1; ++y)
            for (int x = 60; x < w - 60; ++x, ++m)
                s += std::pow(f.d[(size_t(y) * w + x) * 3 + 1] - clean.d[(size_t(y) * w + x) * 3 + 1], 2.0);
        return std::sqrt(s / m);
    };
    const double one = error(frame(0, true), 60, 300), many = error(r.sky, 60, 300), hill = error(r.ground, 500, 590);
    QTextStream(stdout) << "noise " << one << " -> " << many << " ground " << hill << "\n";
    CHECK(many < one * 0.55 && hill < one * 0.55);
    CHECK(qGray(r.groundMask.pixel(450, 590)) > 250 && qGray(r.groundMask.pixel(450, 300)) < 5);
    CHECK(StarStack::match(found, {}, w, h).matched == 0);
    StarStack::finish(r.sky, r.ground, r.groundMask, {});
    const QImage out = StarStack::toImage(r.sky).convertToFormat(QImage::Format_ARGB32);
    // An even sky: top and bottom, red and blue differ far less than before.
    auto mean = [&](int x0, int y0) {
        std::vector<int> v, b;
        for (int y = y0; y < y0 + 40; ++y)
            for (int x = x0; x < x0 + 40; ++x) {
                v.push_back(qRed(out.pixel(x, y)));
                b.push_back(qBlue(out.pixel(x, y)));
            }
        std::sort(v.begin(), v.end());
        std::sort(b.begin(), b.end());
        return QPoint(v[v.size() / 2], b[b.size() / 2]);
    };
    const QPoint top = mean(400, 40), low = mean(400, 380);
    QTextStream(stdout) << "sky " << top.x() << "," << top.y() << " / " << low.x() << "," << low.y() << "\n";
    CHECK(std::abs(top.x() - low.x()) < 12 && std::abs(low.x() - low.y()) < 12 && top.x() > 10 && top.x() < 90);
    if (const QString dir = qEnvironmentVariable("PEP_STUDIO_SHOTS"); !dir.isEmpty()) {
        StarStack::toImage(frame(0, true)).save(dir + "/stars-one.png");
        out.save(dir + "/stars-stacked.png");
    }
}

void StudioChecks::sphere()
{
    const QImage pic = Panorama360::look(scene(1024, 512), {0, 0, 0, 90}, {8, 8}); // (any picture works)
    CHECK(pic.size() == QSize(8, 8));
    QImage ball(1024, 512, QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < 512; ++y)
        for (int x = 0; x < 1024; ++x)
            ball.setPixel(x, y, qRgb(int(127 + 120 * std::sin(x * 2 * 3.14159265 / 1024)), y / 2, 90));
    CHECK(Panorama360::looksLikeOne(ball.size()) && !Panorama360::looksLikeOne({1000, 700}));
    // Straight ahead is the middle; a quarter to the right is three quarters across.
    const QImage a = Panorama360::look(ball, {0, 0, 0, 60}, {201, 151}), b = Panorama360::look(ball, {90, 0, 0, 60}, {201, 151}), c = Panorama360::look(ball, {0, 90, 0, 60}, {201, 151});
    CHECK(std::abs(qRed(a.pixel(100, 75)) - 127) < 4 && std::abs(qRed(b.pixel(100, 75)) - 7) < 4 && qGreen(c.pixel(100, 75)) < 3);
    CHECK(std::abs(qGreen(a.pixel(100, 75)) - 128) < 3 && qRed(a.pixel(150, 75)) < 110);
    // Retouching a view across the seam changes only that spot.
    const Panorama360::View v{175, 30, 0, 70};
    const QImage flat = Panorama360::look(ball, v, Panorama360::fullSize(ball.size(), v));
    QImage done = flat;
    const QPoint m(flat.width() / 2, flat.height() / 2);
    QPainter p(&done);
    p.fillRect(QRect(m - QPoint(20, 20), QSize(40, 40)), Qt::white);
    p.end();
    QPoint at;
    const QImage patch = Panorama360::putBack(flat, done, v, ball.size(), &at);
    CHECK(!patch.isNull());
    QImage back = ball;
    QPainter g(&back);
    g.drawImage(at, patch);
    g.end();
    const QImage again = Panorama360::look(back, v, flat.size());
    CHECK(qBlue(again.pixel(m)) > 250 && worst(again, flat, QRect(0, 0, flat.width() / 4, flat.height())) <= 1);
    CHECK(Panorama360::putBack(flat, flat, v, ball.size(), &at).isNull());
    // Turning there and back again.
    const QImage t = Panorama360::turn(Panorama360::turn(ball, 40, 0, 0), -40, 0, 0);
    CHECK(worst(t, ball, QRect(0, 60, 1024, 390)) <= 3);
    CHECK(Panorama360::littlePlanet(ball, 300, 1, 0, false).size() == QSize(300, 300));
    // The note in the file.
    auto info = PhotoInfo::with360({}, ball.size(), true);
    CHECK(PhotoInfo::is360(info) && !PhotoInfo::is360(PhotoInfo::with360(info, ball.size(), false)));
    PhotoInfo::Details det;
    det.author = "Someone";
    CHECK(PhotoInfo::is360(PhotoInfo::withDetails(info, det)));
    QTemporaryDir dir;
    ball.save(dir.filePath("a.jpg"), nullptr, 95);
    CHECK(PhotoInfo::embed(dir.filePath("a.jpg"), info, ball.size()) && PhotoInfo::is360(PhotoInfo::read(dir.filePath("a.jpg"))));
    // The whole way through the window.
    MainWindow w;
    w.addDocument(new Document(ball), true);
    Document* d = w.currentView()->document();
    auto* f = new Document(flat);
    w.addDocument(f, true);
    w.m_panoViews.insert(f, {d, v, f->composite8()});
    f->root()->children[0]->image = done;
    f->refresh(QRect(QPoint(), flat.size()));
    f->commit("paint");
    CHECK(w.saveDocument(w.currentView()));
    CHECK(d->root()->children.size() == 2 && d->root()->children[1]->name == "360° Retouch" && !f->isModified());
    CHECK(w.saveDocument(w.currentView()) && d->root()->children.size() == 2);
}

static bool waitFor(const std::function<bool()>& f, int ms = 8000)
{
    QElapsedTimer t;
    t.start();
    while (!f() && t.elapsed() < ms) {
        QApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(2);
    }
    return f();
}

void StudioChecks::browser()
{
    using namespace PhotoLibrary;
    QTemporaryDir dir;
    QDir().mkpath(dir.filePath("in/deeper"));
    const QString in = dir.filePath("in");
    const QImage pic = scene(400, 300);
    for (int i = 1; i <= 12; ++i)
        pic.save(QString("%1/photo %2.jpg").arg(in).arg(i));
    pic.save(in + "/deeper/lake.png");
    PhotoInfo::Details d;
    d.rating = 4;
    d.keywords = {"harbor", "boats"};
    PhotoInfo::embed(in + "/photo 3.jpg", PhotoInfo::withDetails({}, d), pic.size());
    QFile(in + "/notes.txt").open(QIODevice::WriteOnly);
    Marks::get().setFile(dir.filePath("marks.json"));
    CHECK(isPhoto("a.CR2") && isPhoto("b.psd") && !isPhoto("notes.txt"));
    PhotoBrowser b;
    b.resize(1100, 700);
    b.showFolder(in);
    b.show();
    CHECK(waitFor([&] { return b.m_model->rowCount() == 12 && b.m_model->item(b.m_model->rowOf(in + "/photo 3.jpg")).facts.read; }));
    // Numbers in order, the stars that are in a file, words in it.
    CHECK(b.m_filter->index(1, 0).data().toString() == "photo 2.jpg" && b.m_filter->index(11, 0).data().toString() == "photo 12.jpg");
    b.m_search->setText("harbor");
    b.refilter();
    CHECK(b.m_filter->rowCount() == 1);
    b.m_search->clear();
    b.m_stars->setCurrentIndex(4);
    b.refilter();
    CHECK(b.m_filter->rowCount() == 1);
    b.m_stars->setCurrentIndex(0);
    b.refilter();
    // Keys give stars, a second press takes them off; labels and picks leave the stars alone.
    b.m_view->setCurrentIndex(b.m_filter->index(4, 0));
    QTest::keyClick(b.m_view, Qt::Key_3);
    QTest::keyClick(b.m_view, Qt::Key_7);
    QTest::keyClick(b.m_view, Qt::Key_P);
    const Mark m = Marks::get().of(in + "/photo 5.jpg");
    CHECK(m.stars == 3 && m.label == 2 && m.flag == 1);
    QTest::keyClick(b.m_view, Qt::Key_3);
    CHECK(Marks::get().of(in + "/photo 5.jpg").stars == 0 && Marks::get().of(in + "/photo 5.jpg").label == 2);
    // Kept in the file, follows a rename.
    Marks::get().moved(in + "/photo 5.jpg", in + "/boat.jpg");
    Marks::get().setFile(dir.filePath("other.json"));
    Marks::get().setFile(dir.filePath("marks.json"));
    CHECK(Marks::get().of(in + "/boat.jpg").label == 2 && Marks::get().of(in + "/photo 5.jpg").isEmpty());
    // Stars for other programs.
    Marks::setWritesSidecars(true);
    Marks::get().set({in + "/photo 7.jpg"}, {5, 0, 0});
    Marks::setWritesSidecars(false);
    CHECK(QFile::exists(in + "/photo 7.xmp") && facts(in + "/photo 7.jpg").stars == 5);
    b.m_deep->setChecked(true);
    CHECK(waitFor([&] { return b.m_model->rowCount() == 13; }));
    CHECK(thumbnail(in + "/deeper/lake.png").width() == 320);
    CHECK(waitFor([&] { return !b.m_model->thumbnail(0).isNull(); }));
    const QStringList info = picture(in + "/photo 3.jpg");
    CHECK(info.contains("Keywords\tharbor, boats") || info.join("|").contains("harbor"));
    b.m_view->setCurrentIndex(b.m_filter->index(2, 0));
    QTest::keyClick(b.m_view, Qt::Key_Space);
    CHECK(b.m_big && b.m_big->isVisible());
    QTest::keyClick(b.m_big, Qt::Key_Right);
    CHECK(b.m_view->currentIndex().row() == 3);
    QTest::keyClick(b.m_big, Qt::Key_Escape);
    CHECK(!b.m_big->isVisible());
}

void StudioChecks::updates()
{
    CHECK(Updates::compare("0.1.9", "0.1.10") < 0 && Updates::compare("0.2", "0.1.300") > 0 && Updates::compare("1.0.0", "1.0") == 0);
    QTemporaryDir dir;
    const QByteArray setup = QByteArray(300000, 'x') + "setup";
    QFile f(dir.filePath("setup.bin"));
    CHECK(f.open(QIODevice::WriteOnly) && f.write(setup) == setup.size());
    f.close();
    auto page = [&](const QByteArray& version, const QByteArray& sha) {
        QFile j(dir.filePath("latest.json"));
        if (j.open(QIODevice::WriteOnly))
            j.write("{\"tag_name\":\"v" + version + "\",\"html_url\":\"https://github.com/x\",\"body\":\"<!-- new -->\\n- Better\\n<!-- /new -->\\nmore\",\"assets\":["
                    "{\"name\":\"PhotoEditorPlus-Setup-Classic-" + version + ".exe\",\"size\":1,\"browser_download_url\":\"https://github.com/no\"},"
                    "{\"name\":\"PhotoEditorPlus-Setup-" + version + ".exe\",\"size\":" + QByteArray::number(setup.size()) + ",\"digest\":\"sha256:" + sha +
                    "\",\"browser_download_url\":\"" + QUrl::fromLocalFile(dir.filePath("setup.bin")).toEncoded() + "\"}]}");
    };
    const QByteArray sha = QCryptographicHash::hash(setup, QCryptographicHash::Sha256).toHex();
    Updates& u = Updates::get();
    u.setSource(QUrl::fromLocalFile(dir.filePath("latest.json")), "0.1.120", dir.filePath("dl"));
    page("0.1.120", sha);
    u.check();
    CHECK(waitFor([&] { return u.state() == Updates::Current; }));
    page("0.1.121", QByteArray(64, '0'));
    u.check();
    CHECK(waitFor([&] { return u.state() == Updates::Available; }) && u.release().notes == "- Better" && u.release().size == setup.size());
    // A file that isn't what the page says is thrown away.
    u.download();
    CHECK(waitFor([&] { return u.state() == Updates::Failed; }) && QDir(dir.filePath("dl")).isEmpty());
    page("0.1.121", sha);
    u.check();
    CHECK(waitFor([&] { return u.state() == Updates::Available; }));
    u.download();
    CHECK(waitFor([&] { return u.state() == Updates::Ready; }) && QFile::exists(u.installer()));
    // Still there after a restart.
    u.check();
    CHECK(waitFor([&] { return u.state() == Updates::Ready; }));
    u.setSource(QUrl::fromLocalFile(dir.filePath("nothing.json")), "0.1.120", dir.filePath("dl"));
    u.check();
    CHECK(waitFor([&] { return u.state() == Updates::Failed; }));
}

// However much is new, the window fits on the screen with all its buttons.
void StudioChecks::updateWindow()
{
    Theme::apply(*qApp);
    QTemporaryDir dir;
    QString notes;
    for (int i = 0; i < 40; ++i)
        notes += QString("**New: part %1**\n- Something that takes a whole line and then some more words, so it goes on in the next one\n- And more\n\n").arg(i);
    auto page = [&](const QString& body) {
        const QJsonObject asset{{"name", "PhotoEditorPlus-Setup-0.1.121.exe"}, {"size", 180000000}, {"digest", "sha256:" + QString(64, '0')},
                                {"browser_download_url", "https://github.com/x.exe"}};
        const QJsonObject o{{"tag_name", "v0.1.121"}, {"html_url", "https://github.com/x"}, {"body", "<!-- new -->\n" + body + "\n<!-- /new -->"},
                            {"assets", QJsonArray{asset}}};
        QFile j(dir.filePath("latest.json"));
        CHECK(j.open(QIODevice::WriteOnly) && j.write(QJsonDocument(o).toJson()) > 0);
    };
    Updates& u = Updates::get();
    u.setSource(QUrl::fromLocalFile(dir.filePath("latest.json")), "0.1.120", dir.filePath("dl"));
    auto shot = [&](UpdateDialog& d, const char* name) {
        if (const QString to = qEnvironmentVariable("PEP_STUDIO_SHOTS"); !to.isEmpty())
            d.grab().save(to + "/" + name + ".png");
    };
    auto buttonsShown = [](UpdateDialog& d) {
        for (QPushButton* b : {d.m_main, d.m_close, d.m_skip})
            if (!b->isVisible() || !d.rect().contains(QRect(b->mapTo(&d, QPoint(0, 0)), b->size())) || b->height() < b->minimumSizeHint().height())
                return false;
        return d.m_text->height() >= d.m_text->heightForWidth(d.m_text->width());
    };
    page(notes);
    {
        // As on the PC: the window is open while it looks for a new version, then the list comes.
        UpdateDialog d;
        d.show();
        QTest::qWait(150);
        u.check();
        CHECK(waitFor([&] { return u.state() == Updates::Available; }));
        QTest::qWait(50);
        CHECK(d.screenArea().contains(d.frameGeometry()) && buttonsShown(d));
        CHECK(d.m_notes->isVisible() && d.m_notes->verticalScrollBar()->maximum() > 0);
        shot(d, "update-long");
        // Screens from big to small; 683 x 352 = 1024 x 600 at 150%, with the taskbar.
        for (const QSize s : {QSize(1920, 1040), QSize(1366, 728), QSize(911, 472), QSize(683, 352)}) {
            const QRect screen(QPoint(0, 0), s);
            d.fit(screen);
            QTest::qWait(20);
            CHECK(screen.contains(d.geometry()) && d.height() + 40 <= s.height() && buttonsShown(d));
            CHECK(d.m_notes->height() >= d.m_notes->minimumHeight() && d.m_notes->verticalScrollBar()->maximum() > 0);
        }
        shot(d, "update-small-screen");
        // The list stays where the person scrolled to, and so does a size they chose.
        d.m_notes->verticalScrollBar()->setValue(100);
        d.resize(700, 400);
        d.m_shownState = Updates::Downloading; // as if the state had changed
        d.refresh();
        CHECK(d.m_notes->verticalScrollBar()->value() == 100 && d.size() == QSize(700, 400));
    }
    page("- Better");
    u.check();
    CHECK(waitFor([&] { return u.state() == Updates::Available; }));
    {
        UpdateDialog d;
        d.show();
        QTest::qWait(50);
        CHECK(buttonsShown(d) && d.m_notes->verticalScrollBar()->maximum() == 0 && d.height() < 320); // no empty room
        shot(d, "update-short");
    }
    u.setSource(QUrl::fromLocalFile(dir.filePath("nothing.json")), "0.1.120", dir.filePath("dl"));
    u.check();
    CHECK(waitFor([&] { return u.state() == Updates::Failed; }));
}

void StudioChecks::home()
{
    QTemporaryDir dir;
    const QString a = dir.filePath("one.png"), b = dir.filePath("two.png");
    scene(80, 60).save(a);
    scene(80, 60).save(b);
    const QStringList before = QSettings().value("recentFiles").toStringList();
    QSettings().setValue("recentFiles", QStringList{a, b});
    MainWindow w;
    w.rebuildRecentMenus();
    CHECK(w.m_home->m_list->count() == 2);
    w.m_home->showRemove(w.m_home->m_list->item(0));
    const QString gone = w.m_home->m_list->item(0)->data(Qt::UserRole).toString();
    w.m_home->m_remove->click();
    CHECK(waitFor([&] { return w.m_home->m_list->count() == 1; }) && QFile::exists(gone));
    CHECK(!QSettings().value("recentFiles").toStringList().contains(gone) && !w.m_home->m_removeItem);
    w.m_home->m_list->setCurrentRow(0);
    QTest::keyClick(w.m_home->m_list, Qt::Key_Delete);
    CHECK(waitFor([&] { return w.m_home->m_list->count() == 0; }) && QFile::exists(a) && QFile::exists(b));
    QSettings().setValue("recentFiles", before);
}

void StudioChecks::panels()
{
    QImage half(200, 100, QImage::Format_ARGB32_Premultiplied);
    half.fill(qRgb(0, 0, 0));
    QPainter p(&half);
    p.fillRect(100, 0, 100, 100, QColor(200, 100, 50));
    p.end();
    const Scopes::Histogram h = Scopes::histogram(half);
    CHECK(h.count == 20000 && h.r[0] == 10000 && h.r[200] == 10000 && h.b[50] == 10000);
    CHECK(std::abs(h.numbers(h.r).mean - 100) < 0.01 && std::abs(h.numbers(h.r).black - 0.5) < 1e-6);
    QImage m(200, 100, QImage::Format_Grayscale8);
    m.fill(0);
    for (int y = 0; y < 100; ++y)
        for (int x = 150; x < 200; ++x)
            m.scanLine(y)[x] = 255;
    CHECK(Scopes::histogram(half, m).r[0] == 0 && Scopes::histogram(half, m).count == 5000);
    CHECK(qRed(Scopes::draw(Scopes::Parade, half, {}, {300, 128}).pixel(90, 127 - 200 * 127 / 255)) > 60);
    // Opposites: cyan on the screen's wheel, green on the painter's.
    CHECK(ColorHarmony::colors(Qt::red, ColorHarmony::Complementary, false)[1].hsvHue() == 180);
    const int g = ColorHarmony::colors(Qt::red, ColorHarmony::Complementary, true)[1].hsvHue();
    CHECK(g > 110 && g < 140);
    for (int a = 0; a < 360; a += 7)
        CHECK(std::fabs(ColorHarmony::fromPainter(ColorHarmony::toPainter(a)) - a) < 1e-6);
    CHECK(ColorHarmony::colors(Qt::red, ColorHarmony::Square, true).size() == 4 && ColorHarmony::colors(Qt::white, ColorHarmony::Shades, true).size() == 5);
    MainWindow w;
    w.addDocument(new Document(half), true);
    w.m_histogram->setDocument(w.currentView()->document());
    w.m_histogram->refresh();
    CHECK(w.m_histogram->histogram().r[200] == 10000);
    w.m_toolBox->swatches()->setForeground(QColor(200, 100, 50));
    w.m_colorWheel->setRule(ColorHarmony::Triad);
    CHECK(w.m_colorWheel->colors().size() == 3 && w.m_colorWheel->colors()[0].rgb() == qRgb(200, 100, 50));
}

void StudioChecks::pdf()
{
    if (!Pdf::available()) {
        QTextStream(stdout) << "pdf: no PDFium here (PEP_PDFIUM=<library>), left out\n";
        return;
    }
    QTemporaryDir dir;
    const QString file = dir.filePath("two.pdf");
    {
        QPdfWriter pw(file);
        pw.setPageSize(QPageSize(QSizeF(360, 216), QPageSize::Point));
        pw.setPageMargins(QMarginsF(0, 0, 0, 0));
        pw.setResolution(72);
        QPainter p(&pw);
        p.fillRect(100, 50, 100, 60, QColor(200, 30, 40));
        pw.newPage();
        p.fillRect(0, 0, 360, 216, QColor(20, 60, 200));
    }
    QFile f(file);
    CHECK(f.open(QIODevice::ReadOnly));
    Pdf::Result r;
    const auto p = Pdf::open(f.readAll(), {}, &r);
    CHECK(p && r == Pdf::Ok && p->pages() == 2 && std::abs(p->size(0).width() - 360) < 0.5);
    const QImage a = p->render(0, 144), t = p->render(0, 72, Qt::transparent);
    CHECK(a.size() == QSize(720, 432) && qRed(a.pixel(300, 160)) == 200 && a.pixel(10, 10) == qRgb(255, 255, 255));
    CHECK(qAlpha(t.pixel(5, 5)) == 0 && qAlpha(t.pixel(150, 80)) == 255);
    CHECK(qBlue(p->render(1, 72).pixel(100, 100)) == 200);
    Pdf::open("%PDF-1.4 nonsense", {}, &r);
    CHECK(r == Pdf::Broken);
    QString why;
    CHECK(ExtraFormats::read(file, &why).width() == 1500 && !ExtraFormats::thumbnail(file, {200, 200}).isNull());
    Document d(scene(400, 300));
    CHECK(SmartObjects::placeFile(&d, file, &why, false) && d.root()->children.size() == 2);
    // Through the window: both pages as layers, and never saved over the PDF.
    MainWindow w;
    QTimer::singleShot(50, [] {
        auto* dlg = qobject_cast<PdfDialog*>(QApplication::activeModalWidget());
        CHECK(dlg);
        if (!dlg)
            return;
        dlg->findChild<QListWidget*>()->selectAll();
        dlg->findChild<QDoubleSpinBox*>()->setValue(72);
        dlg->findChild<QComboBox*>()->setCurrentIndex(1);
        static_cast<QDialog*>(dlg)->accept();
    });
    CHECK(w.openFile(file));
    Document* o = w.currentView() ? w.currentView()->document() : nullptr;
    CHECK(o && o->root()->children.size() == 2 && o->isUntitled() && o->size() == QSize(360, 216) && o->root()->children[1]->name == "Page 1");
}

static void s_shot(const QImage& img, const char* name)
{
    if (const QString dir = qEnvironmentVariable("PEP_STUDIO_SHOTS"); !dir.isEmpty())
        img.save(dir + "/" + name + ".png");
}

// A circle and a box with openings in their lines.
static QImage lineDrawing()
{
    QImage img(600, 400, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::white);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(Qt::black, 4, Qt::SolidLine, Qt::FlatCap));
    p.drawEllipse(QPointF(150, 200), 100, 100);
    p.drawRect(320, 100, 220, 200);
    p.drawLine(430, 100, 430, 300);
    p.setPen(Qt::NoPen);
    p.setBrush(Qt::white);
    p.drawRect(245, 194, 12, 12);  // openings: circle to the outside, 12 px
    p.drawRect(424, 190, 12, 14);  // between the halves of the box, 14 px
    return img;
}

static void mouse(CanvasView& v, const QPointF& from, const QPointF& to, Qt::KeyboardModifiers m = {}, int steps = 12)
{
    Tool* t = v.currentTool();
    ToolEvent e;
    e.modifiers = m;
    e.button = Qt::LeftButton;
    e.buttons = Qt::LeftButton;
    e.pos = from;
    t->press(e);
    for (int i = 1; i <= steps; ++i) {
        e.pos = from + (to - from) * double(i) / steps;
        t->move(e);
    }
    t->release(e);
}

static void colorChecks()
{
    // Paint Bucket: with Close Gaps the circle fills, without it everything does.
    const QImage art = lineDrawing();
    auto filled = [](const QImage& m, int x, int y) { return m.constScanLine(y)[x] > 0; };
    const QImage open = LineArt::floodMask(art, {150, 200}, 40, 0), closed = LineArt::floodMask(art, {150, 200}, 40, 20);
    CHECK(filled(open, 150, 200) && filled(open, 20, 20));
    CHECK(filled(closed, 150, 200) && filled(closed, 60, 200) && filled(closed, 150, 104) && !filled(closed, 20, 20) && !filled(closed, 280, 200));
    CHECK(filled(LineArt::floodMask(art, {350, 150}, 40, 20), 422, 110) && !filled(LineArt::floodMask(art, {350, 150}, 40, 20), 500, 200));
    // The outside, which is narrow in places, stays in one piece.
    const QImage out = LineArt::floodMask(art, {5, 5}, 40, 20);
    CHECK(filled(out, 595, 395) && filled(out, 285, 200) && filled(out, 40, 390));

    Document d(art);
    ToolSettings s;
    s.foreground = QColor(220, 60, 40);
    s.brushFor(int(ToolId::AutoColor)).size = 12;
    s.autoColorGap = 20;
    CanvasView v(&d, &s);
    v.setTool(ToolId::AutoColor);
    auto* t = dynamic_cast<AutoColorTool*>(v.currentTool());
    CHECK(t);
    if (!t)
        return;
    mouse(v, {110, 180}, {190, 230});
    s.foreground = QColor(40, 90, 220);
    mouse(v, {350, 150}, {390, 260});
    s.foreground = QColor(50, 180, 70);
    mouse(v, {470, 150}, {426, 250}); // slips over the line
    const Layer* c = AutoColorTool::colorsLayer(&d);
    CHECK(c && c->blend == BlendMode::Multiply && AutoColorTool::strokesLayer(&d) && !AutoColorTool::strokesLayer(&d)->visible);
    if (!c)
        return;
    s_shot(c->image, "autocolor-colors");
    s_shot(d.image(), "autocolor");
    CHECK(c->image.pixel(150, 110) == qRgb(220, 60, 40) && qAlpha(c->image.pixel(20, 20)) == 0);
    CHECK(c->image.pixel(330, 290) == qRgb(40, 90, 220) && c->image.pixel(530, 290) == qRgb(50, 180, 70) && c->image.pixel(420, 270) == qRgb(40, 90, 220));
    CHECK(qRed(d.image().pixel(320, 200)) < 40); // the line is still black
    // Painting a new color over a stroke changes it; two colors in one area meet halfway.
    s.foreground = QColor(250, 220, 40);
    mouse(v, {190, 160}, {200, 170});
    c = AutoColorTool::colorsLayer(&d);
    CHECK(c->image.pixel(215, 150) == qRgb(250, 220, 40) && c->image.pixel(80, 200) == qRgb(220, 60, 40));
    s.autoColorEmpty = true;
    mouse(v, {470, 150}, {470, 160});
    CHECK(qAlpha(AutoColorTool::colorsLayer(&d)->image.pixel(480, 140)) == 0);
    d.undo();
    CHECK(AutoColorTool::colorsLayer(&d)->image.pixel(480, 140) == qRgb(50, 180, 70));
    t->finish();
    CHECK(!AutoColorTool::strokesLayer(&d) && d.activeLayer()->name == "Colors");
    QElapsedTimer time;
    time.start();
    const QImage big = art.scaled(4000, 2667, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    const auto a = LineArt::areas(LineArt::openParts(big, 50), big.width(), big.height(), 130);
    QTextStream(stdout) << "  areas of 10.7 MP: " << time.elapsed() << " ms, " << a.count << "\n";
    CHECK(a.count >= 4);
}

static void myPaintChecks()
{
    const auto& all = MyPaint::presets();
    CHECK(all.size() >= 196 && !all[0].preview.isNull() && all[0].size() > 0);
    // Every brush paints without trouble; most leave a mark on white paper.
    int marks = 0;
    QImage sheet(14 * 96, 14 * 96, QImage::Format_ARGB32_Premultiplied);
    sheet.fill(Qt::white);
    QPainter p(&sheet);
    for (size_t i = 0; i < 196 && i < all.size(); ++i) {
        const QImage s = MyPaint::sample(all[i].settings, {96, 96});
        QImage white(96, 96, QImage::Format_ARGB32_Premultiplied);
        white.fill(Qt::white);
        marks += s != white;
        p.drawImage(int(i % 14) * 96, int(i / 14) * 96, s);
    }
    p.end();
    s_shot(sheet, "mypaint-samples");
    QTextStream(stdout) << "  brushes that leave a mark: " << marks << "\n";
    CHECK(marks > 150);
    QJsonObject old;
    QString why;
    CHECK(MyPaint::read("version 2\nopaque 0.8 | pressure 0.0 0.0, 1.0 0.5\nradius_logarithmic 1.5\nhardness 0.3\n", &old, &why) && old.size() == 3);
    CHECK(!MyPaint::read("hello", &old, &why) && !why.isEmpty());

#ifdef __GLIBC__
    // A brush paints the same, whatever it finds in the memory it gets.
    for (size_t i = 0; i < all.size(); i += 20) {
        const QImage usual = MyPaint::sample(all[i].settings, {96, 96});
        mallopt(M_PERTURB, 1); // new memory is full of odd numbers
        const QImage odd = MyPaint::sample(all[i].settings, {96, 96});
        mallopt(M_PERTURB, 0);
        CHECK(odd == usual);
    }
#endif

    Document d(QSize(600, 400));
    ToolSettings s;
    CanvasView v(&d, &s);
    v.setTool(ToolId::MyPaint);
    s.myPaintBrush = "Classic/Brush";
    CHECK(MyPaint::preset(s.myPaintBrush).name == "Brush");
    s.brushFor(int(ToolId::MyPaint)).size = 30;
    s.foreground = QColor(200, 30, 30);
    d.addLayer("Paint");
    d.setSelection([] {
        QImage m(600, 400, QImage::Format_Grayscale8);
        m.fill(0);
        QPainter q(&m);
        q.fillRect(0, 0, 300, 400, Qt::white);
        return m;
    }());
    const int steps = d.historyIndex();
    mouse(v, {50, 200}, {550, 200}, {}, 60);
    CHECK(d.historyIndex() == steps + 1);
    const QImage img = d.image();
    CHECK(qAlpha(img.pixel(200, 200)) > 200 && qRed(img.pixel(200, 200)) > 150 && qAlpha(img.pixel(400, 200)) == 0);
    d.undo();
    CHECK(qAlpha(d.image().pixel(200, 200)) == 0);
}

static void timeLapseChecks()
{
    TimeLapse::Options o;
    o.seconds = 2, o.hold = 1, o.fps = 10;
    QImage blank800(800, 600, QImage::Format_ARGB32_Premultiplied);
    blank800.fill(Qt::white);
    const auto plan = TimeLapse::plan(100, o);
    CHECK(plan.size() == 30 && plan[0] == 0 && plan[19] == 99 && plan[29] == 99);
    CHECK(TimeLapse::plan(3, o).size() == 30 && TimeLapse::plan(0, o).empty());
    Document d(blank800);
    TimeLapse& t = TimeLapse::instance();
    CHECK(!t.recording(&d));
    t.start(&d);
    CHECK(t.recording(&d));
    for (int i = 0; i < 4; ++i) {
        QPainter p(&d.activeLayer()->image);
        p.fillRect(i * 150, 100, 120, 300, QColor(200, 40 * i, 60));
        p.end();
        d.commit("Paint");
        QTest::qWait(420);
    }
    d.commit("Nothing"); // looks the same: doesn't count
    QTest::qWait(420);
    t.finish();
    const QStringList files = TimeLapse::frames(&d);
    CHECK(files.size() == 5);
    // Goes on after closing and opening.
    QString why;
    CHECK(Psd::write(d, "/tmp/lapse.psd", &why));
    std::unique_ptr<Document> back(Psd::read("/tmp/lapse.psd", &why));
    CHECK(back);
    t.resume(back.get());
    CHECK(t.recording(back.get()) && TimeLapse::folder(back.get()) == TimeLapse::folder(&d));
    CHECK(TimeLapse::filmSize(files, 401) == QSize(400, 300));
    o.side = 400;
    for (const char* kind : {"gif", "h264"}) {
        if (qstrcmp(kind, "gif") && !VideoFFmpeg::available()) {
            QTextStream(stdout) << "  (no FFmpeg here: video not tried)\n";
            continue;
        }
        o.format = kind;
        const QString path = qstrcmp(kind, "gif") ? "/tmp/lapse.mp4" : "/tmp/lapse.gif";
        QFile::remove(path);
        CHECK(TimeLapse::save(files, path, o, [](int) { return true; }, &why) && QFileInfo(path).size() > 1000);
        if (!why.isEmpty()) QTextStream(stdout) << "  " << kind << ": " << why << "\n";
        CHECK(!TimeLapse::save(files, path + "x", o, [](int p) { return p < 40; }, &why) && !QFile::exists(path + "x"));
    }
    TimeLapseDialog dlg(files);
    s_shot(dlg.grab().toImage(), "timelapse");
    const QString dir = TimeLapse::folder(&d);
    t.stop(back.get());
    t.discard(&d);
    CHECK(!QFile::exists(dir) && !t.recording(&d) && TimeLapse::folder(&d).isEmpty());
}

void StudioChecks::lessons()
{
    // Every tool of the tool bar has a walkthrough, and all the words lead somewhere.
    for (const ToolGroup& g : defaultToolGroups())
        for (const ToolVariant& v : g.items)
            if (!Lessons::forTool(v.name)) {
                QTextStream(stdout) << "  no walkthrough: " << v.name << "\n";
                CHECK(false);
            }
    CHECK(Lessons::lessons().size() >= 12);
    if (QGuiApplication::platformName() == "xcb")
        Theme::apply(*qApp);
    MainWindow w;
    w.resize(1500, 950);
    w.show();
    for (const QString& p : Lessons::pictures()) {
        std::unique_ptr<Document> d = Lessons::practice(p);
        CHECK(d && (d->model() ? d->size() == QSize(1024, 1024) : d->size() == (p == "pixels" || p == "sprite" ? QSize(32, 32) : p == "tiles" ? QSize(320, 192) : QSize(1200, 800))));
        s_shot(d->composite8(), qPrintable("lesson-" + p));
    }
    for (const QString& set : Lessons::fileSets())
        CHECK(!Lessons::practiceFolder(set).isEmpty() && !QDir(Lessons::practiceFolder(set)).entryList(QDir::Files).isEmpty());
    w.startLesson(*Lessons::find("first"), true);
    QTest::qWait(50);
    LessonCoach* c = w.m_coach;
    CHECK(c && c->running() && c->step() == 0);
    auto* bar = w.m_optionsBar;
    int missing = 0;
    auto word = [&](const QString& what, const QString& where) {
        QTextStream(stdout) << "  not found: " << what << " (" << where << ")\n";
        ++missing;
    };
    const QRegularExpression re("\\{(\\w+):([^}]*)\\}");
    for (const QList<Lesson>* list : {&Lessons::lessons(), &Lessons::tools()})
        for (const Lesson& l : *list) {
            CHECK(!l.title.isEmpty() && !l.about.isEmpty() && l.steps.size() >= 2 && Lessons::pictures().contains(l.picture) && (l.files.isEmpty() || Lessons::fileSets().contains(l.files)));
            if (!l.tool.isEmpty() && !w.m_toolBox->selectTool(l.tool))
                for (const ToolInfo& t : allTools())
                    if (t.name == l.tool)
                        bar->setTool(t.id);
            for (const LessonStep& s : l.steps) {
                if (s.spot.startsWith("tool:") && l.tool.isEmpty())
                    w.m_toolBox->selectTool(s.spot.mid(5));
                QStringList refs;
                for (auto it = re.globalMatch(s.text); it.hasNext();) {
                    const auto m = it.next();
                    refs << m.captured(1) + ":" + m.captured(2);
                }
                if (s.spot.contains(':'))
                    refs << s.spot;
                for (const QString& r : refs) {
                    const QString kind = r.section(':', 0, 0), what = r.section(':', 1);
                    if (((kind == "menu" || kind == "keys") && !Shortcuts::findCommand(what)) || ((kind == "tool" || kind == "key") && !w.m_toolBox->slotOf(what))
                        || (kind == "panel" && what != "Timeline" && !w.m_panelArea->panelNames().contains(what)))
                        word(r, l.title);
                    if (kind == "option" && l.tool != "Free Transform" && l.tool != "Relight") {
                        bool found = what == "0";
                        for (QWidget* o : bar->findChild<QStackedWidget*>()->currentWidget()->findChildren<QWidget*>()) {
                            if (auto* lab = qobject_cast<QLabel*>(o))
                                found |= lab->text().startsWith(what);
                            if (auto* b = qobject_cast<QAbstractButton*>(o))
                                found |= b->text().startsWith(what) || b->toolTip().startsWith(what);
                        }
                        if (!found)
                            word(r, l.title);
                    }
                }
            }
        }
    CHECK(missing == 0);

    // It notices what the person does and goes on.
    CanvasView* v = w.currentView();
    c->go(1);
    v->setZoom(v->zoom() * 2, QPointF(200, 200));
    c->look();
    QTest::qWait(1200);
    CHECK(c->step() == 2);
    c->go(4);
    CHECK(c->text(c->lesson().steps[4].text).contains("(its key is B)"));
    w.m_toolBox->selectTool(ToolId::Brush);
    QTest::qWait(1500);
    CHECK(c->step() == 5);
    v->document()->commit("Paint");
    QTest::qWait(1500);
    CHECK(c->step() == 6);
    s_shot(c->grab().toImage(), "lesson-card");
    if (QGuiApplication::platformName() == "xcb") // (a real screen: the card and the ring on the program)
        s_shot(w.screen()->grabWindow(0).toImage(), "lesson-screen");
    v->document()->undo();
    QTest::qWait(1500);
    CHECK(c->step() == 7);
    c->go(int(c->lesson().steps.size()));
    CHECK(Lessons::isDone("first"));
    c->stop();
    CHECK(!c->running());
    // Show Me opens a menu that lies deeper.
    w.startLesson(*Lessons::find("pop"), true);
    QTest::qWait(50);
    CHECK(c->running() && c->text(c->lesson().steps[0].text).contains("Layer &gt; New Adjustment Layer &gt; Levels"));
    c->stop();
    {
        LessonsDialog all(true, "cutout");
        all.show();
        s_shot(all.grab().toImage(), "lessons-topics");
    }
    LessonsDialog dlg(true, "tool:Clone Stamp Tool");
    CHECK(dlg.chosen() && dlg.chosen()->tool == "Clone Stamp Tool");
    dlg.show();
    s_shot(dlg.grab().toImage(), "lessons");
    dlg.findChild<QLineEdit*>()->setText("comic");
    CHECK(dlg.chosen() && dlg.chosen()->id == "comic");
    dlg.findChild<QLineEdit*>()->setText("qqqq");
    CHECK(!dlg.chosen());
}

// Lessons played the way a person does it: every step that waits for something must notice that it was done.
// PEP_LESSON=<id> plays just one; with PEP_STUDIO_SHOTS there is a picture after every step and of every window.
void StudioChecks::playLessons()
{
    using Do = std::function<void()>;
    Theme::apply(*qApp);
    MainWindow w;
    w.resize(1500, 950);
    w.show();
    const LessonCoach::Host host = w.lessonHost();
    QString shot;
    auto view = [&] { return w.currentView(); };
    auto at = [&](QPointF p) { return view()->imageToView(p).toPoint(); };
    // Drags over the picture, through these places.
    auto drag = [&](QList<QPointF> places, Qt::KeyboardModifiers mods = {}) {
        QWidget* c = view()->viewport();
        QTest::mousePress(c, Qt::LeftButton, mods, at(places.first()));
        for (int i = 1; i < places.size(); ++i)
            for (int k = 1; k <= 6; ++k) {
                const QPoint pos = at(places[i - 1] + (places[i] - places[i - 1]) * k / 6.0);
                QMouseEvent e(QEvent::MouseMove, pos, c->mapToGlobal(pos), Qt::NoButton, Qt::LeftButton, mods);
                QApplication::sendEvent(c, &e);
            }
        QTest::mouseRelease(c, Qt::LeftButton, mods, at(places.last()));
    };
    auto brush = [&](int px) { w.m_settings.brushFor(int(view()->toolId())).size = px; PaintTool::paramsFor(&w.m_settings, view()->toolId()).size = px; };
    auto click = [&](QPointF p) { QTest::mouseClick(view()->viewport(), Qt::LeftButton, {}, at(p)); };
    auto keys = [&](Qt::Key k, Qt::KeyboardModifiers mods = {}) { QTest::keyClick(view()->viewport(), k, mods); };
    // What to do in the window that a command opens; it is closed with OK afterwards.
    std::function<void()> afterwards; // when the window has closed: another one follows
    auto answer = [&](std::function<void(QDialog*)> fn = {}) {
        auto* t = new QTimer(&w);
        QObject::connect(t, &QTimer::timeout, &w, [&, t, fn] {
            auto* dlg = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (!dlg || qobject_cast<QProgressDialog*>(dlg)) // (a slow machine shows how far it is first)
                return;
            t->stop();
            QTest::qWait(400);
            if (fn)
                fn(dlg);
            QTest::qWait(700);
            s_shot(dlg->grab().toImage(), qPrintable(shot + "-window"));
            if (afterwards)
                std::exchange(afterwards, {})();
            dlg->accept();
            t->deleteLater(); // (last: it owns this function)
        });
        t->start(50);
    };
    auto run = [&](const QString& id) {
        QAction* a = Shortcuts::findCommand(id);
        CHECK(a && a->isEnabled());
        if (a)
            a->trigger();
    };
    auto cmd = [&](const QString& id) -> Do { return [&, id] { run(id); }; };
    auto ask = [&](const QString& id, std::function<void(QDialog*)> fn = {}) -> Do { return [&, id, fn] { answer(fn); run(id); }; };
    auto tool = [&](const QString& name) -> Do { return [&, name] { CHECK(w.m_toolBox->selectTool(name)); }; };
    auto field = [](QWidget* in, const QString& label) -> QWidget* { // the control in the row of these words
        for (QFormLayout* f : in->findChildren<QFormLayout*>())
            for (int r = 0; r < f->rowCount(); ++r) {
                auto* i = f->itemAt(r, QFormLayout::LabelRole);
                auto* l = i ? qobject_cast<QLabel*>(i->widget()) : nullptr;
                if (l && l->text().startsWith(label))
                    return f->itemAt(r, QFormLayout::FieldRole)->widget();
            }
        return nullptr;
    };
    auto button = [](QWidget* in, const QString& words) {
        for (auto* b : in->findChildren<QAbstractButton*>())
            if (b->isVisible() && (b->text().startsWith(words) || b->toolTip().startsWith(words))) {
                b->click();
                return true;
            }
        QTextStream(stdout) << "  no button: " << words << "\n";
        return false;
    };
    auto top = [&] { return view()->document()->root()->children.back().get(); };
    auto active = [&] { return view()->document()->activeLayer(); };
    auto pixel = [&](int x, int y) { return view()->document()->composite8().pixelColor(x, y); };
    auto params = [&](const QString& key, double v) { // as a slider in Properties does it
        active()->adjustment->params[key] = v;
        view()->document()->refresh();
        view()->document()->commit("Modify " + active()->name);
    };
    auto lesson = [&](const QString& id, const QList<Do>& steps) {
        if (const QString only = qEnvironmentVariable("PEP_LESSON"); !only.isEmpty() && only != id)
            return;
        const Lesson* l = Lessons::find(id);
        CHECK(l && l->steps.size() == steps.size());
        if (!l || l->steps.size() != steps.size())
            return;
        w.startLesson(*l, true);
        QTest::qWait(60);
        for (int i = 0; i < steps.size(); ++i) {
            w.m_coach->go(i);
            QTest::qWait(20);
            shot = QString("play-%1-%2").arg(id).arg(i + 1);
            QTextStream(stdout) << "  " << id << " " << i + 1 << "\n";
            const LessonCoach::State before = host.state();
            const int clicks = w.m_coach->m_clicks;
            if (steps[i])
                steps[i]();
            QTest::qWait(450); // (sliders make their history step a moment later)
            const QString done = l->steps[i].done;
            if (!done.isEmpty() && !LessonCoach::isDone(done, before, host.state(), w.m_coach->m_clicks - clicks)) {
                QTextStream(stdout) << "  " << id << ", step " << i + 1 << " isn't noticed (" << done << ")\n";
                CHECK(false);
            }
            if (!qEnvironmentVariable("PEP_STUDIO_SHOTS").isEmpty())
                s_shot(QGuiApplication::platformName() == "xcb" ? w.screen()->grabWindow(0).toImage() : w.grab().toImage(), qPrintable(shot)); // (with the card)
        }
        w.m_coach->stop();
    };

    // The words on the poster, without the AI pack: a stand-in knows where they are.
    if (!PhotoTextTool::ready()) // (with PEP_AI_WORKER and its friends the real one reads it)
        PhotoTextTool::setReader([](const QImage&) {
        AiResult r;
        r.ok = true;
        QFont f = QApplication::font();
        f.setPixelSize(84);
        f.setBold(true);
        QTransform t;
        QTransform::quadToQuad(QPolygonF({{0, 0}, {500, 0}, {500, 640}, {0, 640}}), QPolygonF({{360, 100}, {830, 190}, {800, 640}, {330, 730}}), t);
        const double half = QFontMetricsF(f).horizontalAdvance("SUMMER") / 2 + 8;
        QJsonArray q;
        for (const QPointF& p : {QPointF(250 - half, 32), QPointF(250 + half, 32), QPointF(250 + half, 118), QPointF(250 - half, 118)})
            q << t.map(p).x() << t.map(p).y();
        r.info["lines"] = QJsonArray{QJsonObject{{"text", "SUMMER"}, {"score", 1}, {"quad", q}}};
        return r;
    });
    lesson("tool:Edit Photo Text Tool", {tool("Edit Photo Text Tool"), {}, [&] { QTest::qWait(500); click({600, 200}); QTest::qWait(300); }, [&] {
                                             CHECK(view()->textTool()->isEditing());
                                             QTest::keyClicks(view()->viewport(), "WINTER");
                                             keys(Qt::Key_Return, Qt::ControlModifier);
                                             CHECK(active()->text && active()->text->text == "WINTER");
                                         }, {}, {}});
    PhotoTextTool::setReader({});
    const QList<QPointF> onBalloon{{720, 140}, {690, 180}, {750, 200}, {720, 260}, {720, 285}, {720, 335}};
    lesson("cutout", {tool("Quick Selection Tool"), [&] { drag(onBalloon); }, cmd("Layer/Layer Mask/Reveal Selection"),
                      {}, cmd("Layer/New Fill Layer/Gradient"), cmd("Layer/Arrange/Send to Back"), [&] {
                          CHECK(view()->document()->root()->children.front()->fill && !top()->mask.isNull());
                          CHECK(pixel(720, 180).red() > 180 && pixel(720, 180).blue() < 120);          // the balloon is still there
                          CHECK(std::abs(pixel(300, 700).red() - pixel(300, 700).green()) < 3);        // and the grass isn't
                      }});
    lesson("onecolor", {cmd("Layer/New Adjustment Layer/Black  White"), [&] { params("blues", -40); }, tool("Brush Tool"), [&] {
                            keys(Qt::Key_D);
                            w.m_settings.foreground = Qt::black;
                            w.m_settings.background = Qt::white;
                            brush(90);
                            drag(onBalloon);
                            CHECK(pixel(720, 180).red() - pixel(720, 180).blue() > 80);
                            CHECK(std::abs(pixel(520, 640).red() - pixel(520, 640).blue()) < 3);
                        }, {}, {}});
    lesson("sky", {tool("Magic Wand Tool"), [&] { click({300, 300}); CHECK(qGray(view()->document()->selection().pixel(300, 100)) == 255 && qGray(view()->document()->selection().pixel(520, 640)) == 0); },
                   ask("Edit/Sky Replacement", [](QDialog* d) { d->findChild<QListWidget*>()->setCurrentRow(1); }), {}, {}});
    auto exposure = [&](QDialog* d, int to) {
        for (auto* one : d->findChildren<QSlider*>())
            if (one->isVisible() && one->minimum() == -500 && one->maximum() == 500) { // -5 to 5 in steps of 0.01
                one->setValue(to);
                return;
            }
        CHECK(false);
    };
    lesson("develop", {cmd("Filter/Convert for Smart Filters"), ask("Filter/Camera Raw Filter", [&](QDialog* d) { exposure(d, 120); }),
                       ask("Filter/Smart Filters/Smart Filter Inspector", [&](QDialog* d) {
                           d->findChild<QListWidget*>()->setCurrentRow(0);
                           const QString outer = shot;
                           shot += "-inner";
                           answer([&](QDialog* raw) {
                               CHECK(static_cast<CameraRawDialog*>(raw)->params().value("exposure").toDouble() == 1.2); // as it was left
                               exposure(raw, 80);
                               static_cast<CameraRawDialog*>(raw)->showPageForTest(2);
                           });
                           CHECK(button(d, "Edit Settings"));
                           shot = outer;
                       }), {}});
    CHECK(!qEnvironmentVariable("PEP_LESSON").isEmpty() || (active()->smart && active()->smart->filters.size() == 1
                                                                 && active()->smart->filters.at(0).toObject()["params"].toObject()["exposure"].toDouble() == 0.8));
    lesson("portrait", {tool("Red Eye Tool"), [&] { click({512, 410}); click({688, 410}); CHECK(pixel(512, 420).red() < 120); },
                        tool("Spot Healing Brush Tool"), [&] {
                            brush(26);
                            for (const QPointF& p : {QPointF(560, 300), QPointF(645, 282), QPointF(480, 520), QPointF(735, 500), QPointF(610, 640)})
                                click(p);
                            CHECK(pixel(560, 300).green() > 150 && pixel(735, 500).green() > 130);
                        },
                        ask("Filter/Portrait Touch-Up", [&](QDialog* d) { 
                            auto* c = d->findChild<MaskCanvas*>();
                            QTest::qWait(600);
                            const QPointF m = c->toPicture(QPointF(c->width() / 2.0, c->height() / 2.0));
                            const double s = 800 * 0.09, k = 1 / (c->toPicture(QPointF(1, 0)).x() - c->toPicture(QPointF(0, 0)).x());
                            const QPointF from[5] = {m + QPointF(-s, -s * 0.8), m + QPointF(s, -s * 0.8), m + QPointF(0, s * 0.3), m + QPointF(-s * 0.75, s * 1.2),
                                                     m + QPointF(s * 0.75, s * 1.2)};
                            const QPointF to[5] = {{512, 410}, {688, 410}, {600, 490}, {535, 580}, {665, 580}};
                            for (int i = 0; i < 5; ++i) {
                                auto pos = [&](QPointF p) { return ((p - c->toPicture(QPointF(0, 0))) * k).toPoint(); };
                                QTest::mousePress(c, Qt::LeftButton, {}, pos(from[i]));
                                QMouseEvent e(QEvent::MouseMove, pos(to[i]), c->mapToGlobal(pos(to[i])), Qt::NoButton, Qt::LeftButton, {});
                                QApplication::sendEvent(c, &e);
                                QTest::mouseRelease(c, Qt::LeftButton, {}, pos(to[i]));
                            }
                        }), [&] {
                            CHECK(view()->document()->root()->children.size() == 2);
                            active()->opacity = 150;
                            view()->document()->commit("Opacity");
                        }});
    lesson("oldphoto", {ask("Filter/Repair Old Photo"), {}, tool("Remove Tool"), [&] {
                            brush(60);
                            drag({{850, 350}, {910, 350}, {920, 420}, {850, 425}, {840, 370}, {900, 380}});
                            QTest::qWait(1500);
                        }, cmd("Layer/New Adjustment Layer/Black  White"), [&] {
                            w.m_toolBox->selectTool("Crop Tool");
                            drag({{50, 50}, {1150, 750}});
                            keys(Qt::Key_Return);
                            CHECK(view()->document()->width() > 1000 && view()->document()->width() < 1200);
                        }, {}});
    lesson("phototext", {tool("Horizontal Type Tool"), [&] { w.m_settings.typeStyle.size = 300; }, [&] {
                             click({60, 480});
                             for (Qt::Key k : {Qt::Key_H, Qt::Key_I})
                                 QTest::keyClick(view()->viewport(), k, Qt::ShiftModifier);
                             keys(Qt::Key_Return, Qt::ControlModifier);
                             CHECK(active()->text);
                         }, cmd("Layer/Arrange/Send to Back"), [&] { view()->document()->setActiveLayer(top()); }, cmd("Layer/Create/Release Clipping Mask"), [&] {
                             w.m_toolBox->selectTool("Move Tool");
                             drag({{300, 400}, {340, 440}});
                         }, [&] { ask("Layer/New Fill Layer/Solid Color")(); run("Layer/Arrange/Send to Back"); CHECK(top()->clipped); }});
    lesson("badge", {tool("Ellipse Tool"), [&] { drag({{350, 150}, {850, 650}}, Qt::ShiftModifier); }, [&] {
                         ShapeData d = Shapes::current(*active());
                         d.fill.color = QColor(28, 92, 126);
                         Shapes::render(active(), d, view()->document()->size());
                         view()->document()->refresh();
                         view()->document()->commit("Modify Shape");
                     }, [&] {
                         w.m_toolBox->selectTool("Polygon Tool");
                         w.m_settings.starRatio = 50;
                         w.m_settings.pathOp = 1;
                     }, [&] {
                         drag({{480, 280}, {720, 520}}, Qt::ShiftModifier);
                         CHECK(view()->document()->root()->children.size() == 2 && pixel(600, 400) == QColor(Qt::white) && pixel(600, 200) == QColor(28, 92, 126));
                     }, [&] {
                         w.m_settings.pathOp = 0;
                         w.m_toolBox->selectTool("Horizontal Type Tool");
                         w.m_settings.typeStyle.size = 60;
                         click({600 - 250 * std::cos(0.6), 400 - 250 * std::sin(0.6)});
                         for (Qt::Key k : {Qt::Key_B, Qt::Key_A, Qt::Key_L, Qt::Key_L, Qt::Key_O, Qt::Key_O, Qt::Key_N})
                             keys(k);
                         keys(Qt::Key_Return, Qt::ControlModifier);
                         CHECK(active()->text && !active()->text->path.isEmpty());
                     }, {}});
    lesson("blend", {ask("Layer/New Fill Layer/Solid Color", [](QDialog* d) { 
                         for (auto* hex : d->findChildren<QLineEdit*>())
                             if (hex->text().size() == 6) {
                                 hex->setText("ff8214");
                                 emit hex->editingFinished();
                             }
                      }), [&] {
                         active()->blend = BlendMode::SoftLight;
                         view()->document()->refresh();
                         view()->document()->commit("Blend Mode");
                     }, {}, [&] { active()->opacity = 180; view()->document()->refresh(); view()->document()->commit("Opacity"); },
                     cmd("Layer/Create/Release Clipping Mask"), [&] { CHECK(active()->clipped); }});
    auto resize = [&](double k) {
        run("Edit/Free Transform");
        const QRectF b = active()->bounds();
        drag({b.bottomRight() + QPointF(1, 1), b.topLeft() + QPointF(b.width() * k, b.height() * k)});
        keys(Qt::Key_Return);
        return active()->bounds().width() / b.width();
    };
    lesson("smart", {cmd("Layer/Smart Objects/Convert to Smart Object"), [&] { CHECK(resize(0.25) < 0.4); }, [&] { CHECK(resize(4) > 2.5); },
                     ask("Filter/Blur/Gaussian Blur"), ask("Filter/Smart Filters/Smart Filter Inspector"), [&] { CHECK(active()->smart); }});
    lesson("pen", {[&] { view()->setZoom(view()->zoom() * 1.5, at({525, 560})); }, tool("Pen Tool"), [&] { w.m_settings.shapeMode = 1; }, [&] {
                       for (const QPointF& p : {QPointF(396, 546), QPointF(525, 452), QPointF(654, 546), QPointF(630, 547), QPointF(630, 670), QPointF(420, 670),
                                                QPointF(420, 547), QPointF(396, 546)})
                           click(p);
                   }, tool("Direct Selection Tool"), [&] {
                       w.showPanelByName("Paths");
                       CHECK(button(w.m_panelArea->content("Paths"), "Load path as a selection"));
                   }, cmd("Layer/New/Layer via Copy"), [&] {
                       w.m_toolBox->selectTool("Move Tool");
                       drag({{500, 600}, {760, 620}});
                       CHECK(active()->image.pixelColor(QPoint(785, 620) - active()->offset).alpha() == 255); // just the house
                       CHECK(active()->image.pixelColor(QPoint(525, 620) - active()->offset).alpha() == 0);
                   }});
    w.m_settings.shapeMode = 0;
    lesson("pattern", {[&] { run("View/Pattern Preview"); CHECK(CanvasView::viewOptions().patternPreview); }, tool("Brush Tool"), [&] {
                           CHECK(CanvasView::viewOptions().patternPreview);
                           w.m_settings.foreground = QColor(200, 60, 40);
                           brush(60);
                           drag({{1100, 300}, {1260, 360}});
                           CHECK(pixel(20, 340).green() < 150); // it came in again on the left
                       }, [&] { drag({{300, 200}, {700, 600}, {500, 700}}); },
                       [&] { ask("Edit/Define Pattern")(); run("View/Pattern Preview"); }, cmd("Layer/New Fill Layer/Pattern"), [&] {
                           QWidget* props = w.m_panelArea->content("Properties");
                           auto* pat = qobject_cast<QComboBox*>(field(props, "Pattern:"));
                           auto* scale = qobject_cast<QSpinBox*>(field(props, "Scale:"));
                           CHECK(pat && scale && pat->findText("Pattern") >= 0);
                           if (pat && scale) {
                               pat->setCurrentIndex(pat->findText("Pattern"));
                               scale->setValue(20);
                               QTest::qWait(600);
                           }
                       }});
    CHECK(!CanvasView::viewOptions().patternPreview);
    lesson("pixels", {cmd("View/Fit on Screen"), [&] {
                          int n = 0;
                          while (PixelArt::palettes()[size_t(n)].name != "Adventure 16")
                              ++n;
                          w.pixelCommand(QString("palette:%1").arg(n));
                      }, [&] { w.pixelCommand("lock"); }, [&] { w.m_settings.foreground = QColor(0xc9, 0x4a, 0x3d); }, [&] {
                          w.m_toolBox->selectTool("Paint Bucket Tool");
                          click({16.5, 10.5});
                          CHECK(pixel(16, 10) == QColor(0xc9, 0x4a, 0x3d) && pixel(1, 1) != pixel(16, 10));
                      }, [&] {
                          w.m_toolBox->selectTool("Pencil Tool");
                          brush(1);
                          w.m_settings.foreground = Qt::white;
                          click({12.5, 9.5});
                          CHECK(pixel(12, 9).green() > 200 && pixel(13, 9).green() < 100);
                      }, ask("Image/Image Size", [&](QDialog* d) {
                          for (auto* box : d->findChildren<QComboBox*>())
                              for (const char* words : {"Percent", "Nearest Neighbor"})
                                  if (const int i = box->findText(words, Qt::MatchStartsWith); i >= 0 && box->findText("Pixels/Inch") < 0)
                                      box->setCurrentIndex(i);
                          d->findChildren<QDoubleSpinBox*>().first()->setValue(1000);
                      }), [&] { CHECK(view()->document()->size() == QSize(320, 320) && pixel(125, 95) == pixel(121, 91)); }});
    TimelinePanel* line = w.m_timeline;
    lesson("gif", {[&] { CHECK(button(line, "Create Frame Animation")); }, [&] { CHECK(button(line, "Duplicate selected frame")); }, [&] {
                       w.m_toolBox->selectTool("Move Tool");
                       drag({{700, 200}, {300, 240}});
                   }, [&] {
                       Anim::select(view()->document(), 0);
                       QTest::qWait(200);
                       answer();
                       CHECK(button(line, "Add in-between frames"));
                       CHECK(Anim::count(view()->document()) == 7);
                   }, {}, {}});
    ActionManager& am = ActionManager::get();
    const auto sets = am.sets;
    lesson("actions", {[&] {
                           w.showPanelByName("Actions");
                           answer();
                           CHECK(button(w.m_panelArea->content("Actions"), "Begin recording"));
                           CHECK(am.recording());
                       }, cmd("Image/Auto Tone"), ask("Image/Image Size", [](QDialog* d) {
                           for (auto* box : d->findChildren<QComboBox*>())
                               if (box->findText("Percent") >= 0)
                                   box->setCurrentText("Pixels");
                           d->findChildren<QDoubleSpinBox*>().first()->setValue(600); }),
                       [&] { CHECK(button(w.m_panelArea->content("Actions"), "Stop playing") && !am.recording()); },
                       [&] { view()->document()->jumpToHistory(0); CHECK(view()->document()->width() == 1200); },
                       [&] { 
                           auto* tree = w.m_panelArea->content("Actions")->findChild<QTreeWidget*>();
                           QTreeWidgetItem* step = tree->currentItem();
                           for (QTreeWidgetItemIterator it(tree); *it; ++it)
                               if (const auto path = (*it)->data(0, Qt::UserRole).toList(); path.size() == 2 && am.sets[size_t(path[0].toInt())].actions[size_t(path[1].toInt())].name.startsWith("Action"))
                                   step = *it;
                           tree->setCurrentItem(step);
                           CHECK(button(w.m_panelArea->content("Actions"), "Play selection")); QTest::qWait(300); CHECK(view()->document()->width() == 600); }, {}});
    am.sets = sets;
    am.notifyChanged();
    // ---- lessons with practice files, or with something of their own
    // Chooses files in a file window, which has to stand in the folder of the practice files.
    auto files = [&](const QStringList& names, std::function<void()> next = {}) {
        return [&, names, next](QDialog* d) {
            auto* f = qobject_cast<QFileDialog*>(d);
            CHECK(f && f->directory().absolutePath().contains("/Lessons/"));
            if (!f)
                return;
            QStringList quoted;
            for (const QString& n : names) {
                CHECK(QFileInfo::exists(f->directory().filePath(n)));
                quoted << '"' + n + '"';
            }
            f->findChild<QLineEdit*>()->setText(names.size() == 1 ? names.first() : quoted.join(' '));
            afterwards = next;
        };
    };
    auto type = [&](const QList<Qt::Key>& all) {
        for (Qt::Key k : all)
            keys(k);
    };
    auto tick = [&](const QString& words, bool on) {
        for (auto* b : w.m_optionsBar->findChildren<QCheckBox*>())
            if (b->isVisible() && b->text() == words) {
                b->setChecked(on);
                return true;
            }
        return false;
    };
    const QString dirBefore = QSettings().value("lastDir").toString();
    lesson("background", {tool("Quick Selection Tool"), [&] { drag(onBalloon); }, cmd("Select/Inverse"), ask("Filter/Blur/Lens Blur"), cmd("Select/Deselect"), [&] {
                              const std::unique_ptr<Document> was = Lessons::practice("scene");
                              const QImage a = was->composite8(), b = view()->document()->composite8();
                              CHECK(worst(a, b, QRect(700, 170, 40, 60)) == 0);   // the balloon
                              CHECK(worst(a, b, QRect(410, 530, 240, 140)) > 40); // the house
                          }});
    lesson("straighten", {tool("Perspective Crop Tool"), [&] {
                              drag({{360, 100}, {820, 700}});
                              for (const auto& [from, to] : std::initializer_list<std::pair<QPointF, QPointF>>{{{820, 100}, {830, 190}}, {{820, 700}, {800, 640}}, {{360, 700}, {330, 730}}})
                                  drag({from, to});
                          }, [&] { keys(Qt::Key_Return); CHECK(view()->document()->width() < 700 && pixel(8, 8).blue() > pixel(8, 8).red()); },
                          {}, cmd("Image/Auto Tone"), {}});
    lesson("panorama", {[&] { ask("File/Automate/Photomerge", files({"Wide view 1.jpg", "Wide view 2.jpg", "Wide view 3.jpg"}, [&] { answer(); }))(); QTest::qWait(300);
                              CHECK(view()->document()->width() > 2380 && view()->document()->width() < 2420 && view()->document()->root()->children.size() == 3); },
                        {}, [&] { w.m_toolBox->selectTool("Crop Tool"); drag({{20, 60}, {2380, 1430}}); keys(Qt::Key_Return); CHECK(view()->document()->height() < 1420); },
                        [&] { ask("File/Automate/Merge to HDR", files({"Light 1 dark.jpg", "Light 2 normal.jpg", "Light 3 bright.jpg"}, [&] { answer(); }))(); QTest::qWait(300);
                              const QColor sky = pixel(300, 60), grass = pixel(800, 740);
                              CHECK(sky.blue() - sky.red() > 25 && grass.green() > 60); },
                        {}, {}});
    lesson("groupfaces", {[&] { ask("File/Automate/Best Faces for Group Photo", files({"Group 1.jpg", "Group 2.jpg", "Group 3.jpg"}, [&] {
                                    answer([&](QDialog* d) {
                                        auto* g = qobject_cast<GroupShotDialog*>(d);
                                        CHECK(g && g->people() == 3);
                                        if (!g)
                                            return;
                                        for (int i = 0; i < 3; ++i) // the best ones: awake and smiling
                                            CHECK(g->chosen(i) == g->mainPhoto() || !g->parts().empty());
                                        g->pick(0, (g->mainPhoto() + 1) % 3);
                                        g->waitForTest();
                                    });
                                }))();
                                QTest::qWait(300);
                                CHECK(view()->document()->root()->children.size() >= 2 && view()->document()->activeLayer()->mask.image.isNull() == false); },
                          {}, {}, {}});
    lesson("browse", {[&] { run("File/Browse Photos"); QTest::qWait(1500); CHECK(w.m_coach && w.m_browser); },
                      [&] {
                          auto* b = static_cast<PhotoBrowser*>(w.m_browser.data());
                          CHECK(b->m_filter->rowCount() == 7 && w.m_coach->m_onBrowser);
                          b->m_view->setCurrentIndex(b->m_filter->index(1, 0));
                          QTest::keyClick(b->m_view, Qt::Key_4);
                          QTest::keyClick(b->m_view, Qt::Key_Left);
                          CHECK(b->m_view->currentIndex().row() == 0);
                          s_shot(b->grab().toImage(), "play-browse-window");
                      },
                      [&] {
                          auto* b = static_cast<PhotoBrowser*>(w.m_browser.data());
                          QTest::keyClick(b->m_view, Qt::Key_Space);
                          QTest::qWait(300);
                          CHECK(b->m_big && b->m_big->isVisible());
                          QTest::keyClick(b->m_big, Qt::Key_Space);
                          CHECK(b->selected().size() == 1 && b->selected().first().contains("blurry"));
                          QTest::keyClick(b->m_view, Qt::Key_X);
                      },
                      [&] {
                          auto* b = static_cast<PhotoBrowser*>(w.m_browser.data());
                          b->m_stars->setCurrentIndex(3);
                          b->refilter();
                          CHECK(b->m_filter->rowCount() == 1);
                          b->m_stars->setCurrentIndex(0);
                          b->refilter();
                      },
                      [&] {
                          auto* b = static_cast<PhotoBrowser*>(w.m_browser.data());
                          b->m_search->setText("sunset");
                          QTest::qWait(400);
                          CHECK(b->m_filter->rowCount() == 1);
                          b->m_search->clear();
                          QTest::qWait(300);
                      },
                      [&] {
                          auto* b = static_cast<PhotoBrowser*>(w.m_browser.data());
                          b->m_view->setCurrentIndex(b->m_filter->index(0, 0));
                          emit b->openRequested(b->selected());
                          b->close();
                          CHECK(view()->document()->filePath().contains("/Lessons/"));
                      }});
    lesson("template", {ask("File/New from Template", [&](QDialog* d) {
                            auto* t = static_cast<TemplatesDialog*>(d);
                            for (auto* list : t->findChildren<QListWidget*>())
                                if (!list->findItems("Social Posts", Qt::MatchExactly).isEmpty())
                                    list->setCurrentItem(list->findItems("Social Posts", Qt::MatchExactly).first());
                            QTest::qWait(300);
                            bool found = false;
                            for (auto* list : t->findChildren<QListWidget*>())
                                for (auto* i : list->findItems("Photo with Title", Qt::MatchStartsWith)) {
                                    list->setCurrentItem(i);
                                    found = true;
                                }
                            CHECK(found);
                        }), [&] {
                            const Layer* words = nullptr;
                            ImageOps::forEachLayer(view()->document()->root(), [&](Layer* l) { if (l->text && (!words || l->bounds().height() > words->bounds().height())) words = l; });
                            CHECK(words);
                            w.m_toolBox->selectTool("Horizontal Type Tool");
                            const quint64 id = words->id();
                            const QString was = words->text->text;
                            click(QRectF(words->bounds()).center());
                            keys(Qt::Key_A, Qt::ControlModifier);
                            type({Qt::Key_H, Qt::Key_I});
                            keys(Qt::Key_Return, Qt::ControlModifier);
                            CHECK(view()->document()->findLayer(id) && view()->document()->findLayer(id)->text->text == "hi" && was != "hi");
                        }, [&] {
                            w.m_toolBox->selectTool("Move Tool");
                            const QImage before = view()->document()->composite8();
                            answer(files({"Sunset.jpg"}));
                            click({540, 500});
                            click({540, 500});
                            QTest::qWait(300);
                            CHECK(worst(before, view()->document()->composite8()) > 40);
                        }, [&] { view()->document()->setActiveLayer(view()->document()->root()->children.front().get()); if (true) QTest::qWait(50); }, {}, {}});
    lesson("lithophane", {{}, ask("File/3D Model/Photo to 3D Print (Lithophane)", [&](QDialog* d) {
                              static_cast<LithophaneDialog*>(d)->waitForTest();
                              const QString to = QDir::temp().filePath("pep-lesson-lithophane.stl");
                              QFile::remove(to);
                              afterwards = [&, to] { answer([to](QDialog* f) { f->findChild<QLineEdit*>()->setText(to); }); };
                          }), [&] {
                              const QString to = QDir::temp().filePath("pep-lesson-lithophane.stl");
                              CHECK(QFileInfo(to).size() > 1000000);
                              QFile::remove(to);
                          }});
    lesson("phonehdr", {{}, ask("File/Export/HDR Photo for Phones", [&](QDialog* d) {
                            auto* h = static_cast<PhoneHdrDialog*>(d);
                            h->waitForTest();
                            const QString to = QDir::temp().filePath("pep-lesson-hdr.jpg");
                            QFile::remove(to);
                            afterwards = [&, to] { answer([to](QDialog* f) { f->findChild<QLineEdit*>()->setText(to); }); };
                        }), [&] {
                            const QString to = QDir::temp().filePath("pep-lesson-hdr.jpg");
                            QFile f(to);
                            CHECK(f.open(QIODevice::ReadOnly) && UltraHdr::read(f.readAll()).glows());
                            f.remove();
                        }});
    lesson("papermodel", {{}, ask("File/3D Model/Paper Model", [&](QDialog* d) {
                              auto* c = static_cast<PaperModelDialog*>(d);
                              c->set("show", 1);
                              c->set("faces", 120);
                              c->waitForTest();
                              c->showPage(0);
                              c->waitForTest();
                              CHECK(c->plan() && c->plan()->parts > 3);
                          }), {}, ask("File/Print")});
    lesson("craft", {ask("File/Automate/Craft Pattern", [&](QDialog* d) {
                         auto* c = static_cast<CraftDialog*>(d);
                         c->set("kind", 0);
                         c->waitForTest();
                         CHECK(c->pattern()->areas > 3);
                     }), {}, ask("File/Print"), {}});
    lesson("collage", {ask("File/Automate/Collage", [&](QDialog* d) {
                           answer(files({"Balloon.jpg", "Portrait.jpg", "Sunset.jpg", "Gray day.jpg"}));
                           CHECK(button(d, "Add Photos"));
                           CHECK(static_cast<CollageDialog*>(d)->photoCount() == 4);
                       }), {}, [&] {
                           CHECK(view()->document()->root()->children.size() >= 4);
                           w.m_toolBox->selectTool("Horizontal Type Tool");
                           click({200, 200});
                           type({Qt::Key_H, Qt::Key_I});
                           keys(Qt::Key_Return, Qt::ControlModifier);
                       }, ask("File/Print Layout"), {}});
    lesson("stickers", {ask("File/Automate/Sticker Maker", [&](QDialog* d) {
                            CHECK(button(d, "Each Layer Is a Sticker"));
                            CHECK(static_cast<StickerDialog*>(d)->stickerCount() == 2);
                            static_cast<StickerDialog*>(d)->waitForTest();
                        }), [&] { CHECK(top()->name == "Cut Lines"); }, ask("File/Automate/Sticker Maker"), {}});
    lesson("street", {tool("Perspective Guide Tool"), [&] {
                          for (auto* c : w.m_optionsBar->findChildren<QComboBox*>())
                              if (c->isVisible() && c->findText("1 Point") >= 0) {
                                  c->setCurrentIndex(c->findText("1 Point"));
                                  emit c->activated(c->currentIndex());
                              }
                          CHECK(Perspective::load(view()->document()).points == 1);
                      }, [&] { const QPointF p = Perspective::load(view()->document()).vp[0]; drag({p, {600, 300}}); CHECK(QLineF(Perspective::load(view()->document()).vp[0], {600, 300}).length() < 4); },
                      [&] { CHECK(tick("Strokes follow the lines", true)); },
                      [&] {
                          w.m_toolBox->selectTool("Brush Tool");
                          w.m_settings.foreground = Qt::black;
                          brush(8);
                          drag({{200, 790}, {440, 540}, {560, 350}});
                          drag({{1000, 790}, {780, 560}, {640, 350}});
                          CHECK(qGray(pixel(400, 545).rgb()) < 128 || qGray(pixel(400, 546).rgb()) < 128); // exactly on the way to the point
                      }, [&] {
                          drag({{850, 520}, {857, 200}});
                          drag({{1050, 640}, {1040, 60}});
                          drag({{850, 200}, {1050, 115}});
                          drag({{850, 520}, {1050, 700}});
                          CHECK(qGray(pixel(850, 300).rgb()) < 128 && qGray(pixel(1050, 300).rgb()) < 128);
                      }, [&] { run("View/Show/Perspective Guides"); CHECK(!CanvasView::viewOptions().perspective); run("View/Show/Perspective Guides"); }, {}});
    lesson("mandala", {tool("Brush Tool"), [&] {
                           bool found = false;
                           for (auto* b : w.m_optionsBar->findChildren<QToolButton*>())
                               if (b->isVisible() && b->toolTip().startsWith("Paint Symmetry"))
                                   for (QAction* a : b->menu()->actions())
                                       if (a->text() == "Mandala") {
                                           a->trigger();
                                           found = true;
                                       }
                           CHECK(found && w.m_settings.symmetry == 10);
                       }, [&] { w.m_settings.foreground = QColor(190, 40, 70); brush(16); drag({{640, 380}, {720, 330}, {760, 360}}); CHECK(pixel(480, 330) != QColor(Qt::white) || pixel(480, 470) != QColor(Qt::white)); },
                       [&] { w.m_settings.foreground = QColor(30, 110, 160); },
                       [&] { drag({{800, 330}, {860, 300}, {830, 250}}); click({700, 200}); }, [&] { w.m_settings.symmetry = 0; }});
    lesson("balloon", {tool("Speech Balloon Tool"), [&] {
                           answer([&](QDialog* d) { d->findChild<QPlainTextEdit*>()->setPlainText("What a view!"); });
                           drag({{840, 80}, {1100, 200}});
                           CHECK(Balloon::all(view()->document()).size() == 1);
                       }, [&] { const Balloon::Data b = Balloon::data(Balloon::all(view()->document()).front()); CHECK(!b.tails.empty()); drag({b.tails[0].tip, {745, 330}}); },
                       [&] {
                           answer([&](QDialog* d) { d->findChild<QPlainTextEdit*>()->setPlainText("Who said that?"); });
                           drag({{300, 300}, {520, 400}});
                           for (auto* c : w.m_optionsBar->findChildren<QComboBox*>())
                               if (c->isVisible() && c->findText("Thought") >= 0) {
                                   c->setCurrentIndex(c->findText("Thought"));
                                   emit c->activated(c->currentIndex());
                               }
                           CHECK(Balloon::all(view()->document()).size() == 2 && Balloon::data(Balloon::shapeOf(active())).style == Balloon::Thought);
                       }, [&] { CHECK(button(w.m_optionsBar, "Fit to Text")); }, {}});
    {
        QWidget* sprites = w.m_panelArea->content("Sprite Animation");
        auto frames = [&] { return Sprites::frames(Sprites::current(view()->document()).anim); };
        lesson("sprite", {cmd("View/Fit on Screen"), [&] { CHECK(button(sprites, "Every layer becomes a frame")); CHECK(frames().size() == 1); },
                          [&] { CHECK(button(sprites, "An empty frame after")); CHECK(frames().size() == 2 && Sprites::showsBehind(view()->document())); },
                          [&] {
                              w.m_toolBox->selectTool("Pencil Tool");
                              brush(3);
                              w.m_settings.foreground = QColor(92, 190, 106);
                              drag({{6, 26}, {26, 26}});
                              CHECK(!Sprites::isEmpty(frames()[1]) && pixel(16, 26) == QColor(92, 190, 106) && view()->document()->image().pixelColor(16, 20).alpha() == 0);
                          },
                          [&] { w.spriteCommand("frame:0"); QTest::qWait(120); CHECK(button(sprites, "A copy of the selected")); CHECK(frames().size() == 3); },
                          [&] {
                              w.m_toolBox->selectTool("Move Tool");
                              drag({{16, 24}, {16, 16}});
                              CHECK(frames()[1]->contentBounds() != frames()[0]->contentBounds());
                          },
                          [&] { w.spriteCommand("play"); QTest::qWait(400); s_shot(w.grab().toImage(), "play-sprite-window"); w.spriteCommand("play"); },
                          [&] { CHECK(button(sprites, "Another animation for")); CHECK(Sprites::all(view()->document()).size() == 2); }, {}});
    }
    lesson("tiles", {cmd("View/Fit on Screen"), [&] { CHECK(button(w.m_panelArea->content("Pixel Art"), "From Layer")); CHECK(PixelArt::of(view()->document()).tiles.size() == 9); },
                     tool("Tile Map Tool"), [&] {
                         w.m_settings.tiles = {PixelArt::mapOf(active()).at(8, 5)};
                         w.m_settings.tilesWide = 1;
                         drag({{232, 72}, {296, 72}});
                         CHECK(pixel(264, 70) == pixel(136, 86));
                     }, [&] {
                         w.m_toolBox->selectTool("Pencil Tool");
                         brush(1);
                         w.m_settings.foreground = Qt::black;
                         const QColor was = pixel(8 + 32, 8 * 16 + 9);
                         click({8.5, 8 * 16 + 9.5});
                         CHECK(was != QColor(Qt::black) && pixel(8, 8 * 16 + 9) == QColor(Qt::black) && pixel(8 + 32, 8 * 16 + 9) == QColor(Qt::black));
                     }, {}});
    auto clipEnd = [&](const QString& name, double to) { // drags the right end of a clip in the Timeline
        VideoTimeline* t = line->findChild<VideoTimeline*>();
        Document* d = view()->document();
        Layer* l = nullptr;
        for (const auto& c : d->root()->children)
            l = c->name == name ? c.get() : l;
        CHECK(l && t);
        const int row = int(std::find(t->tracks().begin(), t->tracks().end(), l) - t->tracks().begin());
        Q_UNUSED(row);
        int track = 0;
        const auto all = t->tracks();
        while (all[size_t(track)] != l)
            ++track;
        const double y = t->clipRect(track, Video::clip(d, l), Video::clipEnd(d, l)).center().y();
        const QPoint from(int(t->timeToX(Video::clipEnd(d, l))) - 2, int(y)), end(int(t->timeToX(to)) - 2, int(y));
        QTest::mousePress(t, Qt::LeftButton, {}, from);
        for (int k = 1; k <= 5; ++k) {
            const QPoint p = from + (end - from) * k / 5;
            QMouseEvent e(QEvent::MouseMove, p, t->mapToGlobal(p), Qt::NoButton, Qt::LeftButton, {});
            QApplication::sendEvent(t, &e);
        }
        QTest::mouseRelease(t, Qt::LeftButton, {}, end);
        CHECK(std::abs(Video::clipEnd(d, l) - to) < 0.1);
    };
    lesson("film", {[&] { CHECK(button(line, "Create Video Timeline")); QTest::qWait(200); }, [&] { clipEnd("Morning", 1.5); }, [&] { clipEnd("Noon", 3); }, [&] {
                        Document* d = view()->document();
                        for (int i : {2, 1}) {
                            Layer* l = d->root()->children[size_t(i)].get();
                            Video::Clip c = Video::clip(d, l);
                            c.outType = i == 2 ? Video::Transition::Fade : Video::Transition::Iris;
                            c.fadeOut = 1;
                            Video::setClip(d, l, c, "End Transition");
                        }
                        auto look = [&](double t) { Video::setTime(d, t); Video::apply(d); d->refresh(); return d->composite8(); };
                        const QImage one = look(0.2), mix = look(1.1), two = look(1.9), three = look(4);
                        s_shot(mix, "play-film-mix");
                        CHECK(worst(one, two) > 60 && worst(two, three) > 60 && worst(mix, one) > 20 && worst(mix, two) > 20);
                        Video::setTime(d, 0);
                    }, ask("File/Import/Audio", files({"Practice Tune.wav"})), [&] {
                        CHECK(Audio::clips(view()->document()).size() == 1);
                        CHECK(std::abs(Video::duration(view()->document()) - 5) < 0.05);
                    }, {}});
    lesson("addon", {[&] { ask("File/Minecraft/Open Addon, Resource Pack or Mod", files({"Berry Crate.mcaddon"}))(); QTest::qWait(400); CHECK(view()->document()->model() && ModelView::of(view())); },
                     {}, [&] { w.m_settings.foreground = QColor(255, 0, 255); }, [&] {
                         w.m_toolBox->selectTool("Pencil Tool");
                         brush(1);
                         click({5.5, 5.5});
                         CHECK(pixel(5, 5) == QColor(255, 0, 255));
                     }, [&] {
                         auto* list = w.m_panelArea->content("Minecraft Addon")->findChild<QListWidget*>("AddonTextures");
                         CHECK(list && list->count() >= 2);
                     }, [&] {
                         run("File/Save");
                         QString why;
                         const auto a = Addon::open(w.m_lessonFolder + "/Berry Crate.mcaddon", &why);
                         CHECK(a && a->changed().size() == 1 && a->picture(a->changed().first()).pixelColor(5, 5) == QColor(255, 0, 255));
                     }, {}});
    const QString clipboard = QApplication::clipboard()->text();
    if (PyPlugins::available())
        lesson("plugin", {{}, ask("Plug-ins/Make a Plug-in", [&](QDialog* d) {
                              d->findChild<QPlainTextEdit*>()->setPlainText("A filter that turns the picture into round colored dots, with a slider for their size.");
                              CHECK(button(d, "Copy Request") && QApplication::clipboard()->text().contains("round colored dots"));
                          }), {}, ask("Plug-ins/Make a Plug-in", [&](QDialog* d) {
                              QApplication::clipboard()->setText("Here it is:\n```python\nimport pep\nimport numpy as np\n\npep.plugin(\"Play Dots\", author=\"Test\", about=\"A check\")\n\n\n@pep.filter(\"Play Dots\", settings=[pep.slider(\"size\", \"Size\", 4, 100, 12)])\ndef dots(image, s):\n    a = image.rgba.copy()\n    a[..., 0] = 1 - a[..., 0]\n    return a\n```\n");
                              auto* yes = new QTimer(d);
                              QObject::connect(yes, &QTimer::timeout, d, [] {
                                  if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))
                                      for (QAbstractButton* b : box->buttons())
                                          if (b->text() == "Turn On" || b->text() == "Use New Version")
                                              b->click();
                              });
                              yes->start(100);
                              CHECK(button(d, "Paste Plug-in"));
                              QTest::qWait(200);
                              yes->stop();
                          }), [&] { ask("Plug-ins/Play Dots")(); QTest::qWait(500); }, {}});
    else
        QTextStream(stdout) << "  plugin: not played, there is no Python here (PEP_PYTHON)\n";
    QApplication::clipboard()->setText(clipboard);
    // (What the AI does itself is in AiChecks; here only the way to it.)
    lesson("aifill", {{}, [&] { w.m_toolBox->selectTool("Lasso Tool"); drag({{720, 640}, {860, 600}, {940, 660}, {860, 730}, {730, 710}, {720, 640}}); },
                      [&] { view()->document()->commit("Generative Fill"); }, {}, cmd("Select/Deselect"), [&] { view()->document()->commit("Describe a Change"); }, {}});
    lesson("private", {ask("Edit/Hide Private Things", [&](QDialog* d) {
                           auto* c = d->findChild<MaskCanvas*>();
                           emit c->pressed({200, 150}, Qt::NoModifier);
                           emit c->dragged({700, 450});
                           emit c->released({700, 450});
                       }), [&] { CHECK(top()->name == "Hidden"); }, {}});
    lesson("split", {{}, [&] { view()->document()->commit("Split into Layers"); }, {}, [&] { view()->document()->commit("Move"); }, {}});
    lesson("aidraw", {{}, [&] { view()->document()->commit("Draw a Change"); }, {}, [&] { view()->document()->commit("Draw a Change"); }, {}});
    CHECK(QSettings().value("lastDir").toString() == dirBefore); // file windows open where they did before
}

// F1: general help for the whole program. Every page must be complete, and every link must lead somewhere.
// The About window, and that everything by others in the program is in its list of licenses.
void StudioChecks::about()
{
    const std::vector<Licenses::Item>& all = Licenses::items();
    CHECK(all.size() > 40);
    if (all.empty())
        return;
    CHECK(all[0].name == "PhotoEditorPlus" && Licenses::text(all[0]).trimmed().startsWith("GNU GENERAL PUBLIC LICENSE"));
    QStringList folders, packs, models;
    for (const Licenses::Item& i : all) {
        const bool ok = !i.group.isEmpty() && !i.what.isEmpty() && !i.license.isEmpty() && i.url.startsWith("https://");
        bool texts = !i.texts.isEmpty() || i.license.startsWith("Microsoft");
        for (const QString& t : i.texts)
            texts = texts && QFileInfo(":/licenses/" + t).size() > 300;
        if (!ok || !texts || Licenses::text(i).contains(QChar::ReplacementCharacter))
            qWarning("license entry: %s", qPrintable(i.name));
        CHECK(ok && texts && !Licenses::text(i).contains(QChar::ReplacementCharacter));
        folders << i.folders;
        packs << i.packs;
        models << i.models;
    }
    for (const QString& dir : QDir(QString(PEP_FIXTURES) + "/../../third_party").entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        if (!folders.contains(dir))
            qWarning("no license entry for third_party/%s", qPrintable(dir));
        CHECK(folders.contains(dir));
    }
    QFile catalog(":/ai/models.json");
    CHECK(catalog.open(QIODevice::ReadOnly));
    const QJsonObject ai = QJsonDocument::fromJson(catalog.readAll()).object();
    CHECK(ai["models"].toArray().size() > 20 && packs.contains("cuda"));
    for (const QJsonValue& m : ai["models"].toArray()) {
        const QString id = m.toObject()["id"].toString();
        const bool found = std::any_of(models.begin(), models.end(), [&](const QString& s) { return id.startsWith(s); });
        if (!found)
            qWarning("no license entry for the AI model %s", qPrintable(id));
        CHECK(found);
    }

    Theme::apply(*qApp);
    const int before = Preferences::get().uiStyle;
    for (int style = 0; style < UiStyle::kCount; ++style) {
        MainWindow w;
        Prefs p = Preferences::get();
        p.uiStyle = style;
        Preferences::instance()->set(p);
        w.applyUiStyle(style, true);
        QAction* a = Shortcuts::findCommand("Help/About PhotoEditorPlus");
        CHECK(a);
        bool seen = false;
        QTimer::singleShot(100, [&] {
            auto* about = qobject_cast<AboutDialog*>(QApplication::activeModalWidget());
            CHECK(about);
            if (!about)
                return;
            QString said;
            QLabel* others = nullptr;
            for (QLabel* l : about->findChildren<QLabel*>()) {
                said += l->text();
                if (l->text().contains("href=\"others\""))
                    others = l;
            }
            CHECK(said.contains("Created by <b>Jason P</b>") && said.contains("Coding by <b>Claude AI</b> by Anthropic") && said.contains("GPL 3.0") && said.contains(APP_VERSION) && others);
            s_shot(about->grab().toImage(), qPrintable(QString("about-%1").arg(style)));
            QTimer::singleShot(100, [&] {
                auto* l = qobject_cast<LicensesDialog*>(QApplication::activeModalWidget());
                CHECK(l);
                if (!l)
                    return;
                for (int i = 0; i < int(all.size()); ++i) {
                    l->showItem(i);
                    CHECK(l->findChild<QLabel*>()->text().contains(all[size_t(i)].name.toHtmlEscaped()));
                }
                l->showItem(1);
                CHECK(l->findChild<QPlainTextEdit*>()->toPlainText().contains("LESSER GENERAL PUBLIC LICENSE"));
                s_shot(l->grab().toImage(), qPrintable(QString("licenses-%1").arg(style)));
                seen = true;
                l->reject();
            });
            if (others)
                emit others->linkActivated("others");
            about->accept();
        });
        if (a)
            a->trigger();
        CHECK(seen);
    }
    Prefs p = Preferences::get();
    p.uiStyle = before;
    Preferences::instance()->set(p);
    Shortcuts::setStyle(before);
}

void StudioChecks::help()
{
    Theme::apply(*qApp);
    MainWindow w;
    w.resize(1500, 950);
    w.show();
    CHECK(QTest::qWaitForWindowExposed(&w));
    QAction* f1 = Shortcuts::findCommand("Help/PhotoEditorPlus Help");
    QAction* tool = Shortcuts::findCommand("Help/Show Me This Tool");
    CHECK(f1 && tool);
    if (!f1 || !tool)
        return;
    for (int style = 0; style < UiStyle::kCount; ++style) {
        Shortcuts::setStyle(style);
        CHECK(f1->shortcut() == QKeySequence("F1") && tool->shortcut().isEmpty());
    }
    Shortcuts::setStyle(0);

    // F1 opens the start page, also after a lesson and while typing text.
    w.startLesson(*Lessons::forTool("Horizontal Type Tool"), true);
    QTest::qWait(50);
    w.m_coach->stop();
    CanvasView* v = w.currentView();
    w.m_toolBox->selectTool("Horizontal Type Tool");
    QTest::mouseClick(v->viewport(), Qt::LeftButton, {}, QPoint(300, 200));
    v->setFocus();
    QKeyEvent f1Key(QEvent::ShortcutOverride, Qt::Key_F1, Qt::NoModifier), letter(QEvent::ShortcutOverride, Qt::Key_B, Qt::NoModifier, "b");
    f1Key.ignore();
    letter.ignore();
    QApplication::sendEvent(v, &f1Key);
    QApplication::sendEvent(v, &letter);
    CHECK(!f1Key.isAccepted() && letter.isAccepted());
    v->finishTool();
    w.activateWindow();
    (void)QTest::qWaitForWindowActive(&w);
    QTest::keyClick(&w, Qt::Key_F1);
    HelpWindow* h = w.m_help;
    CHECK(h && h->isVisible() && !h->isModal() && h->page() == "start" && !w.m_coach->running());
    if (!h)
        return;
    h->openPage("crop");
    h->close();
    f1->trigger();
    CHECK(h->isVisible() && h->page() == "start");

    // Show Me This Tool takes the tool in use, not the one of the last lesson.
    for (const char* name : {"Crop Tool", "Brush Tool", "Zoom Tool"}) {
        w.m_toolBox->selectTool(name);
        tool->trigger();
        QTest::qWait(30);
        CHECK(w.m_coach->running() && w.m_coach->lesson().tool == name);
        w.m_coach->stop();
    }

    int bad = 0;
    auto complain = [&](const QString& what, const QString& where) {
        QTextStream(stdout) << "  help: " << what << " (" << where << ")\n";
        ++bad;
    };
    QStringList ids;
    const QRegularExpression re("\\{(\\w+):([^}]*)\\}");
    for (const Help::Topic& t : Help::topics()) {
        if (ids.contains(t.id) || t.section.isEmpty() || t.title.isEmpty() || t.body.trimmed().isEmpty())
            complain("incomplete page", t.id);
        ids << t.id;
        for (auto it = re.globalMatch(t.body); it.hasNext();) {
            const auto m = it.next();
            const QString kind = m.captured(1), what = m.captured(2);
            const QAction* a = Shortcuts::findCommand(what);
            const bool fine = kind == "menu"    ? a || (what.startsWith("Filter/G'MIC/") && !Gmic::available())
                              : kind == "keys"  ? a && !a->shortcut().isEmpty()
                              : kind == "tool" || kind == "key" ? w.m_toolBox->slotOf(what) && Lessons::forTool(what)
                              : kind == "panel" ? what == "Timeline" || w.m_panelArea->panelNames().contains(what)
                              : kind == "topic" ? Help::find(what) || what.startsWith("keys:")
                              : kind == "lesson" ? Lessons::find(what) != nullptr
                                                : false;
            if (!fine)
                complain(m.captured(0), t.id);
        }
        if (h->html(t.id).contains('{') || h->html(t.id).contains("**"))
            complain("leftover marks", t.id);
    }
    CHECK(ids.size() >= 45);
    for (const QString& name : w.m_panelArea->panelNames() + QStringList{"Timeline"}) // a new panel needs a line on the page about panels
        if (!QStringList{"Tools", "Tool Options", "Images", "Document History"}.contains(name) // (only other workspace styles have these)
            && (!Help::find("panels") || !Help::find("panels")->body.contains("{panel:" + name + "}")))
            complain("not on the page about panels: " + name, "panels");
    for (const QString& id : h->results()) // (without a search: every page there is)
        if (h->html(id).size() < 80 || h->html(id).contains("doesn't exist"))
            complain("empty page", id);
    CHECK(bad == 0);
    if (!qEnvironmentVariable("PEP_STUDIO_SHOTS").isEmpty())
        for (const Help::Topic& t : Help::topics()) {
            h->openPage(t.id);
            s_shot(h->grab().toImage(), qPrintable("help-page-" + t.id));
        }
    CHECK(h->html("keys:Edit").contains("Free Transform") && h->html("keys:Tools").contains("Lasso Tool") && h->html("keys:Other").contains("Command Search"));

    // What people type leads to the right page.
    const QList<std::pair<const char*, const char*>> asks = {{"crop", "crop"}, {"remove background", "cutout"}, {"resize", "size"}, {"undo", "undo"},
                                                             {"can't paint", "trouble"}, {"print", "pages"}, {"autosave", "crash"}, {"jpg", "save"},
                                                             {"cuda", "aimodels"}, {"reference", "ai"}, {"panorama", "combine"}, {"pixel art", "games"},
                                                             {"mockup", "designs"}, {"lithophane", "print3d"}, {"ultra hdr", "phonehdr"}, {"cross stitch", "crafts"}, {"coloring page", "crafts"}, {"cmyk", "color"}, {"ruler", "measure"}, {"dropbox", "cloud"}, {"papercraft", "papermodel"},
                                                             {"speech bubble", "drawing"}, {"smart object", "layerplus"}, {"stars", "combine"}};
    for (const auto& [words, page] : asks) {
        h->search(words);
        if (h->page() != page)
            complain(QString("\"%1\" leads to %2").arg(words, h->page()), page);
    }
    h->search("gaussian blur");
    CHECK(h->results().contains("cmd:Filter/Blur/Gaussian Blur"));
    CHECK(h->html("cmd:Filter/Blur/Gaussian Blur").contains("Filter &gt; Blur &gt; Gaussian Blur"));
    s_shot(h->grab().toImage(), "help-search");
    h->search("qqqq");
    CHECK(h->results().isEmpty());
    h->openHome();
    CHECK(h->page() == "start" && h->results().size() > 100);
    CHECK(bad == 0);

    // A link picks the tool, opens the panel.
    w.showHome(false);
    auto* text = h->findChild<QTextBrowser*>();
    emit text->anchorClicked(QUrl("show%3Atool%3ABrush%20Tool"));
    emit text->anchorClicked(QUrl("show%3Apanel%3AHistory"));
    QTest::qWait(200);
    CHECK(w.m_toolBox->currentEntry().name == "Brush Tool" && w.m_panelArea->isPanelVisible("History"));
    emit text->anchorClicked(QUrl("show%3Amenu%3ALayer%2FNew%2FLayer"));
    CHECK(QTest::qWaitFor([] { return QApplication::activePopupWidget() != nullptr; }, 2000));
    QTest::qWait(900); // (and the menu inside it)
    CHECK(qobject_cast<QMenu*>(QApplication::activePopupWidget()) && static_cast<QMenu*>(QApplication::activePopupWidget())->activeAction() == Shortcuts::findCommand("Layer/New/Layer"));
    while (QWidget* open = QApplication::activePopupWidget())
        open->close();
    emit text->anchorClicked(QUrl("tool%3ACrop%20Tool"));
    CHECK(h->page() == "tool:Crop Tool");
    s_shot(h->grab().toImage(), "help-tool");
    for (int style = 0; style < UiStyle::kCount; ++style) {
        w.applyUiStyle(style, true);
        Prefs p = Preferences::get();
        p.uiStyle = style;
        Preferences::instance()->set(p);
        h->openHome();
        QTest::qWait(50);
        s_shot(h->grab().toImage(), qPrintable(QString("help-style%1").arg(style)));
    }
    Prefs p = Preferences::get();
    p.uiStyle = 0;
    Preferences::instance()->set(p);
}

static void comicChecks()
{
    QImage paper(1000, 1400, QImage::Format_ARGB32_Premultiplied);
    paper.fill(QColor(180, 200, 220));
    Document d(paper);
    ToolSettings s;
    for (int i = 0; i < Comic::layouts().size(); ++i) {
        const auto l = Comic::layout(i, d.size(), {});
        CHECK(!l.empty());
        for (size_t a = 0; a < l.size(); ++a)
            for (size_t b = a + 1; b < l.size(); ++b)
                CHECK(l[a].intersected(l[b]).isEmpty() || l[a].intersected(l[b]).boundingRect().width() < 0.1);
    }
    CanvasView v(&d, &s);
    v.setTool(ToolId::ComicPanel);
    CHECK(Comic::addPage(&d, 3, {24, 60, 6}) && Comic::panels(&d).size() == 4);
    const QImage page = d.image();
    CHECK(page.pixel(30, 30) == qRgb(180, 200, 220) && page.pixel(62, 300) == qRgb(0, 0, 0) && page.pixel(300, 300) == qRgb(255, 255, 255));
    CHECK(page.pixel(500, 300) == qRgb(180, 200, 220)); // the gutter
    CHECK(d.activeLayer()->name == "Drawing" && d.activeLayer()->parent->name == "Panel 1");
    // Cut the first panel across, move the gutter, join again.
    mouse(v, {100, 300}, {400, 305});
    CHECK(Comic::panels(&d).size() == 5 && d.image().pixel(300, 300) == qRgb(180, 200, 220));
    mouse(v, {488, 200}, {588, 200}); // the edge beside the upper left panel: the right one follows
    CHECK(d.image().pixel(500, 200) != qRgb(180, 200, 220) && d.image().pixel(600, 200) == qRgb(180, 200, 220) && d.image().pixel(660, 200) == qRgb(255, 255, 255));
    CHECK(d.image().pixel(560, 500) == qRgb(255, 255, 255)); // and the lower half beside it comes along
    s_shot(d.image(), "comic-cut");
    d.undo();
    mouse(v, {300, 300}, {300, 300}, Qt::AltModifier, 1);
    CHECK(Comic::panels(&d).size() == 4 && d.image().pixel(300, 300) == qRgb(255, 255, 255));
    // A slanted cut through two panels at once, exactly as drawn.
    mouse(v, {80, 1000}, {920, 1200}, Qt::ControlModifier);
    CHECK(Comic::panels(&d).size() == 6);
    // Drawing stays inside its panel, and it all survives a PSD file.
    Layer* draw = Comic::drawing(Comic::panels(&d).back());
    draw->image.fill(QColor(200, 40, 40));
    d.commit("Fill");
    const QImage before = d.image();
    s_shot(before, "comic-page");
    CHECK(before.pixel(30, 1390) == qRgb(180, 200, 220));
    QString why;
    CHECK(Psd::write(d, "/tmp/comic.psd", &why));
    std::unique_ptr<Document> back(Psd::read("/tmp/comic.psd", &why));
    CHECK(back && Comic::panels(back.get()).size() == 6);
    if (back) {
        int off = 0;
        for (int y = 0; y < before.height(); y += 3)
            for (int x = 0; x < before.width(); x += 3)
                off = std::max(off, std::abs(qGreen(before.pixel(x, y)) - qGreen(back->image().pixel(x, y))));
        CHECK(off <= 2);
    }
    // Effects on a whole group (these used to prepare themselves without end).
    Document fx(paper);
    fx.root()->addChild(Layer::createGroup("G"));
    Layer* g = fx.root()->children.back().get();
    QImage dot(100, 100, QImage::Format_ARGB32_Premultiplied);
    dot.fill(Qt::white);
    g->addChild(Layer::createPixelLayer("Dot", dot, {200, 200}));
    auto style = std::make_shared<LayerStyle>();
    style->stroke.on = true;
    style->stroke.size = 10;
    style->stroke.fill.color = Qt::red;
    g->style = style;
    fx.commit("Effects");
    CHECK(fx.image().pixel(195, 250) == qRgb(255, 0, 0) && fx.image().pixel(250, 250) == qRgb(255, 255, 255));

    Document e(paper);
    CanvasView w(&e, &s);
    w.setTool(ToolId::ComicPanel);
    mouse(w, {100, 100}, {600, 500});
    CHECK(Comic::panels(&e).size() == 1 && e.image().pixel(300, 300) == qRgb(255, 255, 255));
}

static void guideChecks()
{
    using namespace DrawGuides;
    Document d(QSize(800, 600));
    ToolSettings s;
    CanvasView v(&d, &s);
    v.setTool(ToolId::DrawingGuide);
    s.guideKind = DrawGuides::Ruler;
    mouse(v, {100, 100}, {700, 300});
    Set set = load(&d);
    CHECK(set.list.size() == 1 && set.list[0].pts[1] == QPointF(700, 300));
    Follower f;
    auto stroke = [&](const std::vector<QPointF>& pts) {
        std::vector<QPointF> out{f.begin(&d, pts[0], 1, true)};
        for (size_t i = 1; i < pts.size(); ++i) {
            const auto way = f.to(pts[i], 1);
            out.insert(out.end(), way.begin(), way.end());
        }
        return out;
    };
    auto most = [](const std::vector<QPointF>& pts, auto off) {
        double m = 0;
        for (const QPointF& p : pts)
            m = std::max<double>(m, std::fabs(off(p)));
        return m;
    };
    auto way = stroke({{200, 145}, {300, 150}, {500, 260}});
    CHECK(way.size() == 3 && most(way, [](const QPointF& p) { return (p.y() - 100) - (p.x() - 100) / 3; }) < 1e-6);
    stroke({{200, 400}, {300, 500}});
    CHECK(!f.active()); // too far from the ruler: free
    auto only = [&](const DrawGuides::Guide& g) {
        Set o;
        o.list = {g};
        save(&d, o);
    };
    only(make(Ellipse, {200, 200}, {600, 400}));
    auto onEllipse = [](const QPointF& p) { return std::hypot((p.x() - 400) / 200, (p.y() - 300) / 100) - 1; };
    way = stroke({{395, 205}, {620, 290}, {400, 420}, {210, 290}});
    CHECK(way.size() > 100 && most(way, onEllipse) < 0.01 && way.back().x() < 210);
    only(make(Concentric, {200, 200}, {600, 400}));
    way = stroke({{400, 250}, {520, 300}, {400, 380}});
    CHECK(most(way, [&](const QPointF& p) { return onEllipse(p) + 0.5; }) < 0.01 && f.active());
    only(make(Curve, {100, 300}, {700, 300}));
    way = stroke({{100, 305}, {400, 200}, {690, 290}});
    CHECK(way.size() > 100 && most(way, [&](const QPointF& p) { return distance(load(&d).list[0], p); }) < 0.01);
    only(make(Isometric, {100, 100}, {180, 100}));
    way = stroke({{300, 300}, {303, 302}, {400, 350}, {480, 410}});
    CHECK(way.size() == 3 && std::fabs((way[2].y() - 300) / (way[2].x() - 300) - std::tan(std::acos(-1.0) / 6)) < 1e-6);
    only(make(FishEye, {400, 300}, {600, 300}));
    way = stroke({{400, 200}, {450, 203}, {560, 250}});
    // An arc from pole to pole (200, 300), (600, 300): it is lower further out.
    CHECK(way.size() > 10 && way.back().y() > 230 && way.back().y() < 262 && std::fabs(way.front().y() - 200) < 1e-6);
    // Through the brush: a wobbly stroke comes out as a clean ellipse.
    only(make(Ellipse, {200, 200}, {600, 400}));
    v.setTool(ToolId::Brush);
    s.brushFor(int(ToolId::Brush)).size = 6;
    s.foreground = Qt::black;
    d.addLayer("Ink");
    ToolEvent e;
    e.button = Qt::LeftButton;
    e.buttons = Qt::LeftButton;
    for (int i = 0; i <= 60; ++i) {
        const double a = i * std::acos(-1.0) / 30, r = 1 + (i % 3 - 1) * 0.05;
        e.pos = QPointF(400 + 200 * r * std::cos(a), 300 + 100 * r * std::sin(a));
        i ? v.currentTool()->move(e) : v.currentTool()->press(e);
    }
    v.currentTool()->release(e);
    const QImage ink = d.activeLayer()->image;
    const QPoint at = d.activeLayer()->offset;
    int off = 0, on = 0;
    for (int y = 0; y < ink.height(); ++y)
        for (int x = 0; x < ink.width(); ++x)
            if (qAlpha(ink.pixel(x, y)) > 100)
                (std::fabs(onEllipse(QPointF(x + at.x() + 0.5, y + at.y() + 0.5))) < 0.15 ? on : off)++;
    QTextStream(stdout) << "  ink on " << on << " off " << off << " zoom " << v.zoom() << "\n";
    s_shot(ink, "guide-ink");
    CHECK(off == 0 && on > 3000);
    // All kinds drawn, for a look.
    Set all;
    for (int k = 0; k < KindCount; ++k)
        all.list.push_back(make(k, {100.0 + k * 20, 100}, {500, 300.0 + k * 20}));
    save(&d, all);
    v.setTool(ToolId::DrawingGuide);
    v.resize(900, 700);
    for (int k = 0; k < KindCount; ++k) {
        only(make(k, {200, 150}, {600, 420}));
        s_shot(v.grab().toImage(), qPrintable(QString("guide-%1").arg(k)));
    }
    QString why;
    CHECK(Psd::write(d, "/tmp/guides.psd", &why));
    std::unique_ptr<Document> back(Psd::read("/tmp/guides.psd", &why));
    CHECK(back && load(back.get()) == load(&d));
}

// A logo with flat colors, soft edges and a see-through hole nowhere.
static QImage traceLogo(double k = 1)
{
    QImage img(int(400 * k), int(300 * k), QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::white);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    p.scale(k, k);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(20, 60, 140));
    p.drawEllipse(QPointF(100, 100), 70, 70);
    p.setBrush(QColor(250, 190, 30));
    p.drawEllipse(QPointF(100, 100), 40, 25);
    p.setBrush(QColor(200, 30, 40));
    p.drawRect(QRectF(200.5, 30.5, 150, 90));
    p.setBrush(QColor(30, 30, 30));
    p.drawPolygon(QPolygonF({{60, 280}, {160, 190}, {260, 280}}));
    return img;
}

static QImage drawn(const ImageTrace::Result& r, const QColor& back = Qt::transparent)
{
    QImage img(r.size, QImage::Format_ARGB32_Premultiplied);
    img.fill(back);
    QPainter p(&img);
    ImageTrace::draw(p, r);
    return img;
}

void StudioChecks::trace()
{
    using namespace ImageTrace;
    const QImage logo = traceLogo();
    const Result r = ImageTrace::trace(logo, Options());
    CHECK(r.shapes.size() == 5 && r.pieces == 5);
    CHECK(worst(logo, drawn(r)) < 40);
    // The very colors, exact circles and corners.
    auto find = [](const Result& res, const QColor& c) -> const Shape* {
        for (const Shape& s : res.shapes)
            if (s.color == c)
                return &s;
        return nullptr;
    };
    const Shape *disc = find(r, QColor(20, 60, 140)), *box = find(r, QColor(200, 30, 40)), *hill = find(r, QColor(30, 30, 30));
    CHECK(disc && disc->path.subs.size() == 1 && disc->path.subs[0].pts.size() == 4); // (the yellow one lies on top, no hole)
    CHECK(box && box->path.subs[0].pts.size() == 4);
    CHECK(hill && hill->path.subs[0].pts.size() == 3);
    if (disc && box) {
        const QRectF a = disc->path.toPainterPath().boundingRect(), b = box->path.toPainterPath().boundingRect();
        CHECK(std::abs(a.left() - 30) < 0.15 && std::abs(a.right() - 170) < 0.15 && std::abs(a.bottom() - 170) < 0.15);
        CHECK(std::abs(b.left() - 200.5) < 0.15 && std::abs(b.right() - 350.5) < 0.15 && std::abs(b.bottom() - 120.5) < 0.15);
    }
    // Side by side: the same picture, and neighbors share their edge exactly.
    Options o;
    o.overlap = false;
    const Result side = ImageTrace::trace(logo, o);
    const Shape* ring = find(side, QColor(20, 60, 140));
    const Shape* yolk = find(side, QColor(250, 190, 30));
    CHECK(ring && yolk && ring->path.subs.size() == 2 && yolk->path.subs.size() == 1);
    if (ring && yolk && ring->path.subs.size() == 2)
        CHECK((ring->path.outline(1).boundingRect().center() - yolk->path.outline(0).boundingRect().center()).manhattanLength() < 0.01
              && std::abs(ring->path.outline(1).boundingRect().width() - yolk->path.outline(0).boundingRect().width()) < 0.01);
    // Leaving out the background.
    o = Options();
    o.background = Options::LeaveOutAround;
    const QImage cut = drawn(ImageTrace::trace(logo, o));
    CHECK(qAlpha(cut.pixel(5, 5)) == 0 && qAlpha(cut.pixel(100, 60)) == 255);
    // A blurry enlargement and a JPEG still give five clean colors and few points.
    const Result blurry = ImageTrace::trace(logo.scaled(1600, 1200, Qt::IgnoreAspectRatio, Qt::SmoothTransformation), Options());
    CHECK(blurry.shapes.size() == 5 && blurry.points < 60);
    QByteArray jpg;
    QBuffer buf(&jpg);
    buf.open(QIODevice::WriteOnly);
    logo.save(&buf, "JPG", 80);
    CHECK(ImageTrace::trace(QImage::fromData(jpg, "JPG"), Options()).shapes.size() == 5);
    // See-through pictures stay see-through, tiny and empty ones are no trouble.
    QImage glass(200, 200, QImage::Format_ARGB32_Premultiplied);
    glass.fill(Qt::transparent);
    CHECK(ImageTrace::trace(glass, Options()).isEmpty());
    {
        QPainter p(&glass);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(Qt::black, 8));
        p.setBrush(QColor(0, 150, 90));
        p.drawEllipse(QPointF(100, 100), 60, 40);
    }
    const Result clear = ImageTrace::trace(glass, Options());
    CHECK(clear.shapes.size() == 2 && worst(glass, drawn(clear)) < 60);
    for (int n : {1, 2, 3, 5})
        for (int mode = 0; mode < 4; ++mode) {
            QImage dot(n, n + 1, QImage::Format_ARGB32_Premultiplied);
            dot.fill(Qt::black);
            dot.setPixelColor(0, 0, Qt::white);
            Options t;
            t.mode = mode;
            t.noise = 1;
            ImageTrace::trace(dot, t);
        }
    // Every preset on a busy picture, and stopping halfway.
    const QImage busy = scene(320, 240);
    for (const Preset& p : presets()) {
        const Result b = ImageTrace::trace(busy, p.options);
        CHECK(b.size == busy.size() && p.options == Options::fromJson(p.options.toJson()));
        for (const Shape& s : b.shapes) {
            const QRectF at = s.path.bounds();
            CHECK(at.left() > -12 && at.top() > -12 && at.right() < 332 && at.bottom() < 252);
            CHECK(s.piece.size() == s.path.subs.size());
        }
    }
    const std::atomic<bool> stopped{true};
    CHECK(ImageTrace::trace(busy, Options(), &stopped).isEmpty());
    // Single lines: a cross and a ring, with their widths.
    QImage pen(300, 200, QImage::Format_ARGB32_Premultiplied);
    pen.fill(Qt::white);
    {
        QPainter p(&pen);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(QColor(20, 30, 120), 4, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(20, 100, 140, 100);
        p.drawLine(80, 40, 80, 160);
        p.drawEllipse(QPointF(220, 100), 50, 50);
    }
    o = Options();
    o.mode = Options::Lines;
    const Result lines = ImageTrace::trace(pen, o);
    CHECK(lines.shapes.size() == 1 && lines.pieces == 3 && lines.points <= 8);
    CHECK(!lines.isEmpty() && std::abs(lines.shapes[0].stroke - 4) < 0.4 && worst(pen, drawn(lines, Qt::white)) < 110);
    // SVG files show the same.
    QSvgRenderer svg(ImageTrace::svg(r));
    CHECK(svg.isValid() && svg.defaultSize() == logo.size());
    QImage page(logo.size(), QImage::Format_ARGB32_Premultiplied);
    page.fill(Qt::transparent);
    {
        QPainter p(&page);
        p.setRenderHint(QPainter::Antialiasing);
        svg.render(&p);
    }
    CHECK(worst(page, logo) < 45);

    // In the program: the window, recording, playing, undo, files.
    Theme::apply(*qApp);
    QSettings().remove("imageTrace");
    MainWindow w;
    w.resize(1400, 900);
    w.show();
    w.addDocument(new Document(logo), true);
    Document* d = w.currentView()->document();
    const quint64 first = d->activeLayer()->id();
    QTimer::singleShot(100, &w, [&] {
        auto* dlg = qobject_cast<ImageTraceDialog*>(QApplication::activeModalWidget());
        CHECK(dlg);
        if (!dlg)
            return;
        dlg->waitForTest();
        s_shot(dlg->grab().toImage(), "trace-window");
        CHECK(dlg->result().shapes.size() == 5);
        static_cast<QDialog*>(dlg)->accept();
    });
    QAction* a = Shortcuts::findCommand("Layer/Image Trace");
    CHECK(a);
    if (!a)
        return;
    a->trigger();
    Layer* g = d->activeLayer();
    CHECK(g->isGroup && g->children.size() == 5 && g->children[0]->shape);
    CHECK(!d->findLayer(first)->visible && worst(d->composite8(), logo) < 40);
    // Photoshop's own shape data (without ours) gives the same picture back.
    QString why;
    CHECK(Psd::write(*d, "/tmp/trace.psd", &why));
    Psd::setIgnoreOwnData(true);
    std::unique_ptr<Document> back(Psd::read("/tmp/trace.psd", &why));
    Psd::setIgnoreOwnData(false);
    CHECK(back && worst(back->composite8(), d->composite8()) < 12);
    QSvgRenderer whole(ImageAssets::svg(d, d->root(), true));
    CHECK(whole.isValid() && whole.defaultSize() == logo.size());
    d->undo();
    CHECK(d->findLayer(first)->visible && d->root()->children.size() == 1);
    // As an action step, only inside the selection, one layer for each shape.
    QImage sel(logo.size(), QImage::Format_Grayscale8);
    sel.fill(0);
    QPainter(&sel).fillRect(QRect(0, 0, 200, 180), Qt::white);
    d->setActiveLayer(d->findLayer(first));
    d->setSelection(sel);
    ActionStep step;
    step.type = "menu";
    step.id = "Layer/Image Trace";
    step.name = "Image Trace";
    o = Options();
    o.background = Options::LeaveOutAround;
    step.params = {{"options", o.toJson()}, {"output", 1}, {"hide", true}};
    ActionManager::get().setPlaying(true);
    CHECK(w.playStep(step, nullptr).isEmpty());
    step.params["output"] = 2;
    d->setActiveLayer(d->findLayer(first));
    CHECK(w.playStep(step, nullptr).isEmpty());
    ActionManager::get().setPlaying(false);
    CHECK(d->root()->children.size() == 2 && d->root()->children[1]->children.size() == 2);
    CHECK(d->root()->paths && d->root()->paths->paths.back().name == "Image Trace");
    const QRect made = d->root()->children[1]->contentBounds();
    CHECK(std::abs(made.left() - 28) < 4 && std::abs(made.bottom() - 171) < 4);
    // A locked layer is traced too, but isn't hidden or changed.
    d->deselect();
    d->findLayer(first)->visible = true;
    d->findLayer(first)->isBackground = false;
    d->findLayer(first)->locks = Layer::LockAll;
    d->commit("Lock");
    d->setActiveLayer(d->findLayer(first));
    w.placeTrace(d, d->findLayer(first), r, {0, 0}, 0, true);
    CHECK(d->findLayer(first)->visible && d->root()->children.size() == 3);
}

int runStudioChecks()
{
    s_failed = 0;
    const QString only = qEnvironmentVariable("PEP_STUDIO"); // just one part, while working on it
    auto part = [&](const char* name, void (*fn)()) {
        if (!only.isEmpty() && only != name)
            return;
        QElapsedTimer t;
        t.start();
        fn();
        QTextStream(stdout) << "studio " << name << ": " << t.elapsed() << " ms\n";
    };
    part("live", StudioChecks::liveFilters);
    part("masks", StudioChecks::liveMasks);
    part("retouch", StudioChecks::retouch);
    part("stars", StudioChecks::stars);
    part("sphere", StudioChecks::sphere);
    part("browser", StudioChecks::browser);
    part("updates", StudioChecks::updates);
    part("updatewindow", StudioChecks::updateWindow);
    part("home", StudioChecks::home);
    part("panels", StudioChecks::panels);
    part("pdf", StudioChecks::pdf);
    part("color", colorChecks);
    part("mypaint", myPaintChecks);
    part("lapse", timeLapseChecks);
    part("trace", StudioChecks::trace);
    part("lessons", StudioChecks::lessons);
    part("play", StudioChecks::playLessons);
    part("help", StudioChecks::help);
    part("about", StudioChecks::about);
    part("comic", comicChecks);
    part("guides", guideChecks);
    return s_failed;
}
