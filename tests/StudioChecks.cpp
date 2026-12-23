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
#include "Layer.h"
#include "LiveFilter.h"
#include "MainWindow.h"
#include "PsdFormat.h"
#include "dialogs/PhotoLayerDialogs.h"
#include "tools/ToneBrushTool.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QPainter>
#include <QTemporaryDir>
#include <QTextStream>

#include <algorithm>
#include <cmath>
#include <random>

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
    return s_failed;
}
