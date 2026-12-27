#include "gpu/GpuCanvas.h"

#include "gpu/GpuDevice.h"

#include <QElapsedTimer>
#include <QEnterEvent>
#include <QKeyEvent>
#include <QFile>
#include <QApplication>
#include <QMouseEvent>
#include <QTabletEvent>
#include <QWheelEvent>
#include <QWidget>

#include <algorithm>
#include <cstdio>
#include <cmath>
#include <vector>

#ifdef PEP_HAVE_RHI
#include <rhi/qrhi.h>
#include <rhi/qshader.h>
#include <qpa/qwindowsysteminterface.h>
#endif

namespace {
constexpr int kTex = 2048;            // texture size
constexpr int kBorder = 8;            // pixels shared with the neighbour tiles (smooth zoomed-out edges)
constexpr int kStride = kTex - 2 * kBorder;
constexpr int kMaxTiles = 24;         // kept on the card (16 MB each)
constexpr int kFloatsPerVertex = 9;   // x y u v | r g b a | mode
} // namespace

#ifdef PEP_HAVE_RHI

namespace {
QShader loadShader(const QString& name)
{
    QFile f(name);
    if (!f.open(QIODevice::ReadOnly))
        return QShader();
    return QShader::fromSerialized(f.readAll());
}
} // namespace

struct GpuCanvasWindow::Impl {
    struct Tile {
        std::unique_ptr<QRhiTexture> tex;
        std::unique_ptr<QRhiShaderResourceBindings> srbNearest, srbLinear;
        quint64 lastUsed = 0;
        bool mipsStale = true;
        bool uploaded = false; // this frame
    };
    QRhi* rhi = nullptr;
    std::unique_ptr<QRhiSwapChain> sc;
    std::unique_ptr<QRhiRenderPassDescriptor> rp;
    std::unique_ptr<QRhiBuffer> vbuf, ubuf;
    int vbufQuads = 0;
    std::unique_ptr<QRhiSampler> nearest, linear;
    std::unique_ptr<QRhiTexture> overlay;
    std::unique_ptr<QRhiShaderResourceBindings> overlaySrb;
    std::unique_ptr<QRhiGraphicsPipeline> ps;
    std::map<quint64, Tile> tiles;
    QSize docSize;
    quint64 frameNo = 0;
    bool mipmaps = true;
    bool bgra = true; // texture format matches QImage's ARGB32 byte order
    bool scReady = false;

    // Changes that arrived while the window couldn't draw.
    QRect pendingDirty;
    bool pendingAll = false;
    QRect pendingOverlay;

    static quint64 key(int level, int tx, int ty) { return (quint64(level) << 56) | (quint64(ty) << 28) | quint64(tx); }
    static int keyLevel(quint64 k) { return int(k >> 56); }
    static int keyTy(quint64 k) { return int((k >> 28) & 0xfffffff); }
    static int keyTx(quint64 k) { return int(k & 0xfffffff); }
    // Image area (document pixels) held by a tile's texture, borders included.
    static QRect texDocRect(int level, int tx, int ty)
    {
        const int s = 1 << level;
        return QRect((tx * kStride - kBorder) * s, (ty * kStride - kBorder) * s, kTex * s, kTex * s);
    }
    // Image area the tile draws (its inside part).
    static QRect drawDocRect(int level, int tx, int ty)
    {
        const int s = 1 << level;
        return QRect(tx * kStride * s, ty * kStride * s, kStride * s, kStride * s);
    }

    QImage forUpload(QImage img) const
    {
        if (img.format() != QImage::Format_ARGB32_Premultiplied)
            img = img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        if (!bgra)
            img = img.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
        return img;
    }

    // Uploads the part `area` (document pixels, inside the tile's texture area) of the image.
    void uploadPart(QRhiResourceUpdateBatch* u, Tile& t, int level, int tx, int ty, const QImage& img, QRect area)
    {
        const int s = 1 << level;
        const QRect tr = texDocRect(level, tx, ty);
        area &= tr;
        if (area.isEmpty())
            return;
        QImage part;
        QPoint dest;
        if (s == 1) {
            part = img.copy(area); // outside the image: transparent
            dest = area.topLeft() - tr.topLeft();
        } else {
            // Smaller copy for zoomed-out views: whole blocks of s x s pixels.
            const int x0 = int(std::floor(double(area.left()) / s)) * s, y0 = int(std::floor(double(area.top()) / s)) * s;
            const int x1 = int(std::ceil(double(area.right() + 1) / s)) * s, y1 = int(std::ceil(double(area.bottom() + 1) / s)) * s;
            const QRect al(x0, y0, x1 - x0, y1 - y0);
            part = img.copy(al).scaled(al.width() / s, al.height() / s, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
            dest = QPoint((al.left() - tr.left()) / s, (al.top() - tr.top()) / s);
        }
        part = forUpload(part);
        QRhiTextureSubresourceUploadDescription desc(part);
        desc.setDestinationTopLeft(dest);
        u->uploadTexture(t.tex.get(), QRhiTextureUploadDescription({0, 0, desc}));
        t.uploaded = true;
        t.mipsStale = true;
    }

    std::unique_ptr<QRhiShaderResourceBindings> makeSrb(QRhiTexture* tex, QRhiSampler* sampler)
    {
        std::unique_ptr<QRhiShaderResourceBindings> srb(rhi->newShaderResourceBindings());
        srb->setBindings({QRhiShaderResourceBinding::uniformBuffer(0, QRhiShaderResourceBinding::FragmentStage, ubuf.get()),
                          QRhiShaderResourceBinding::sampledTexture(1, QRhiShaderResourceBinding::FragmentStage, tex, sampler)});
        if (!srb->create())
            return nullptr;
        return srb;
    }

    bool makeTile(Tile& t)
    {
        QRhiTexture::Flags fl = {};
        if (mipmaps)
            fl |= QRhiTexture::MipMapped | QRhiTexture::UsedWithGenerateMips;
        t.tex.reset(rhi->newTexture(bgra ? QRhiTexture::BGRA8 : QRhiTexture::RGBA8, QSize(kTex, kTex), 1, fl));
        if (!t.tex->create())
            return false;
        t.srbNearest = makeSrb(t.tex.get(), nearest.get());
        t.srbLinear = makeSrb(t.tex.get(), linear.get());
        return t.srbNearest && t.srbLinear;
    }

    bool makeOverlay(const QSize& size)
    {
        overlaySrb.reset();
        overlay.reset(rhi->newTexture(bgra ? QRhiTexture::BGRA8 : QRhiTexture::RGBA8, size.expandedTo(QSize(1, 1))));
        if (!overlay->create())
            return false;
        overlaySrb = makeSrb(overlay.get(), nearest.get());
        return overlaySrb != nullptr;
    }

    bool init(QWindow* w, QString* why)
    {
        bgra = rhi->isTextureFormatSupported(QRhiTexture::BGRA8);
        mipmaps = true;
        sc.reset(rhi->newSwapChain());
        sc->setWindow(w);
        if (qEnvironmentVariableIsEmpty("PEP_GPU_VSYNC"))
            sc->setFlags(QRhiSwapChain::NoVSync); // never make the app wait for the screen while painting
        rp.reset(sc->newCompatibleRenderPassDescriptor());
        sc->setRenderPassDescriptor(rp.get());
        ubuf.reset(rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, 48));
        if (!ubuf->create()) {
            *why = "uniform buffer";
            return false;
        }
        nearest.reset(rhi->newSampler(QRhiSampler::Nearest, QRhiSampler::Nearest, QRhiSampler::None,
                                      QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge));
        linear.reset(rhi->newSampler(QRhiSampler::Linear, QRhiSampler::Linear, mipmaps ? QRhiSampler::Linear : QRhiSampler::None,
                                     QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge));
        if (!nearest->create() || !linear->create()) {
            *why = "samplers";
            return false;
        }
        if (!makeOverlay(QSize(1, 1))) {
            *why = "overlay texture";
            return false;
        }
        const QShader vs = loadShader(":/shaders/canvas.vert.qsb"), fs = loadShader(":/shaders/canvas.frag.qsb");
        if (!vs.isValid() || !fs.isValid()) {
            *why = "shaders missing";
            return false;
        }
        ps.reset(rhi->newGraphicsPipeline());
        QRhiGraphicsPipeline::TargetBlend blend;
        blend.enable = true;
        blend.srcColor = QRhiGraphicsPipeline::One;
        blend.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
        blend.srcAlpha = QRhiGraphicsPipeline::One;
        blend.dstAlpha = QRhiGraphicsPipeline::OneMinusSrcAlpha;
        ps->setTargetBlends({blend});
        ps->setShaderStages({{QRhiShaderStage::Vertex, vs}, {QRhiShaderStage::Fragment, fs}});
        QRhiVertexInputLayout il;
        il.setBindings({{kFloatsPerVertex * sizeof(float)}});
        il.setAttributes({{0, 0, QRhiVertexInputAttribute::Float4, 0},
                          {0, 1, QRhiVertexInputAttribute::Float4, 4 * sizeof(float)},
                          {0, 2, QRhiVertexInputAttribute::Float, 8 * sizeof(float)}});
        ps->setVertexInputLayout(il);
        ps->setShaderResourceBindings(overlaySrb.get());
        ps->setRenderPassDescriptor(rp.get());
        if (!ps->create()) {
            *why = "pipeline";
            return false;
        }
        return true;
    }
};

GpuCanvasWindow::GpuCanvasWindow(QWidget* inputTarget)
    : m_target(inputTarget)
{
    setFlags(Qt::Window | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus);
    Gpu::prepareWindow(this);
    connect(Gpu::Notifier::instance(), &Gpu::Notifier::aboutToReset, this, [this] { releaseResources(); });
}

GpuCanvasWindow::~GpuCanvasWindow()
{
    releaseResources();
}

void GpuCanvasWindow::releaseResources()
{
    m_d.reset();
}

void GpuCanvasWindow::fail(const QString& why)
{
    if (m_failed)
        return;
    m_failed = true;
    releaseResources();
    emit failed(why);
}

void GpuCanvasWindow::exposeEvent(QExposeEvent*)
{
    if (isExposed() && m_target)
        m_target->update(); // the canvas widget paints and calls render()
}

void GpuCanvasWindow::render(const GpuFrame& f)
{
    if (m_failed)
        return;
    if (!m_d) {
        m_d = std::make_unique<Impl>();
        m_d->pendingAll = true;
    }
    if (f.dirtyAll)
        m_d->pendingAll = true;
    else
        m_d->pendingDirty |= f.dirty;
    m_d->pendingOverlay |= f.overlayDirty;
    if (!isExposed() || size().isEmpty())
        return;
    QElapsedTimer t;
    t.start();
    if (renderNow(f))
        Gpu::frameShown();
    m_lastMs = t.nsecsElapsed() / 1e6;
}

bool GpuCanvasWindow::renderNow(const GpuFrame& f)
{
    Impl& d = *m_d;
    if (!d.rhi) {
        d.rhi = Gpu::rhi();
        if (!d.rhi) {
            fail("no graphics device");
            return false;
        }
        QString why;
        if (!d.init(this, &why)) {
            fail("could not set up the canvas (" + why + ")");
            return false;
        }
    }
    QRhi* rhi = d.rhi;
    if (!d.scReady || d.sc->currentPixelSize() != d.sc->surfacePixelSize()) {
        if (d.sc->surfacePixelSize().isEmpty())
            return false;
        if (!d.sc->createOrResize()) {
            fail("could not create the swap chain");
            return false;
        }
        d.scReady = true;
    }
    QElapsedTimer spent;
    spent.start();
    QRhi::FrameOpResult fr = rhi->beginFrame(d.sc.get());
    const qint64 began = spent.elapsed();
    if (fr == QRhi::FrameOpSwapChainOutOfDate) {
        if (!d.sc->createOrResize())
            return false;
        fr = rhi->beginFrame(d.sc.get());
    }
    if (fr == QRhi::FrameOpDeviceLost) {
        Gpu::deviceLost("device lost");
        return false;
    }
    if (fr != QRhi::FrameOpSuccess)
        return false;
    ++d.frameNo;
    QRhiResourceUpdateBatch* u = rhi->nextResourceUpdateBatch();

    const QSize px = d.sc->currentPixelSize();
    const QSizeF vp = size();
    const qreal dpr = devicePixelRatio();

    // Checker colours and size.
    {
        float ub[12] = {float(f.checkerLight.redF()), float(f.checkerLight.greenF()), float(f.checkerLight.blueF()), 1.0f,
                        float(f.checkerDark.redF()), float(f.checkerDark.greenF()), float(f.checkerDark.blueF()), 1.0f,
                        float(std::max(1.0, f.checkerCell * dpr)), 0, 0, 0};
        u->updateDynamicBuffer(d.ubuf.get(), 0, sizeof(ub), ub);
    }

    // Overlay: only the part that was repainted is sent.
    bool overlayOk = f.overlay && !f.overlay->isNull();
    if (overlayOk) {
        const QImage& ov = *f.overlay;
        if (!d.overlay || d.overlay->pixelSize() != ov.size()) {
            if (!d.makeOverlay(ov.size())) {
                rhi->endFrame(d.sc.get());
                fail("overlay texture");
                return false;
            }
            d.pendingOverlay = ov.rect();
        }
        const QRect r = d.pendingOverlay & ov.rect();
        if (!r.isEmpty()) {
            QImage part = d.forUpload(ov.copy(r)); // a copy: painting the next frame must not copy the whole overlay
            QRhiTextureSubresourceUploadDescription desc(part);
            desc.setDestinationTopLeft(r.topLeft());
            u->uploadTexture(d.overlay.get(), QRhiTextureUploadDescription({0, 0, desc}));
        }
        d.pendingOverlay = QRect();
    }

    // Document tiles.
    std::vector<float> verts;
    verts.reserve(64 * 6 * kFloatsPerVertex);
    const bool yUp = rhi->isYUpInNDC();
    const bool turned = !f.turn.isIdentity();
    auto quad = [&](const QRectF& r, const QRectF& uv, const QColor& c, float mode) {
        const float u0 = float(uv.left()), u1 = float(uv.right()), v0 = float(uv.top()), v1 = float(uv.bottom());
        const float a = float(c.alphaF());
        const float cr = float(c.redF()) * a, cg = float(c.greenF()) * a, cb = float(c.blueF()) * a;
        QPointF k[4] = {r.topLeft(), r.bottomLeft(), r.topRight(), r.bottomRight()};
        float x[4], y[4];
        for (int i = 0; i < 4; ++i) {
            if (turned && mode != 2.0f) // (the overlay is painted turned already)
                k[i] = f.turn.map(k[i]);
            x[i] = float(2.0 * k[i].x() / vp.width() - 1.0);
            y[i] = float(2.0 * k[i].y() / vp.height() - 1.0) * (yUp ? -1.0f : 1.0f);
        }
        const float pts[6][4] = {{x[0], y[0], u0, v0}, {x[1], y[1], u0, v1}, {x[2], y[2], u1, v0},
                                 {x[2], y[2], u1, v0}, {x[1], y[1], u0, v1}, {x[3], y[3], u1, v1}};
        for (const auto& p : pts) {
            verts.insert(verts.end(), {p[0], p[1], p[2], p[3], cr, cg, cb, a, mode});
        }
    };
    struct Draw { QRhiShaderResourceBindings* srb; };
    std::vector<Draw> draws;

    const QImage* img = f.image;
    const bool haveImage = img && !img->isNull();
    if (haveImage && img->size() != d.docSize) {
        d.tiles.clear();
        d.docSize = img->size();
        d.pendingAll = false;
        d.pendingDirty = QRect();
    }
    if (d.pendingAll) {
        d.tiles.clear();
        d.pendingAll = false;
        d.pendingDirty = QRect();
    }
    if (!f.drawImage && !d.pendingDirty.isEmpty()) {
        d.tiles.clear(); // not drawn now: send fresh copies when they are needed again
        d.pendingDirty = QRect();
    }
    if (haveImage && f.drawImage && f.zoom > 0) {
        const double z = f.zoom;
        const double onScreen = z * dpr; // screen pixels for one image pixel
        const int level = std::clamp(int(std::floor(std::log2(1.0 / onScreen) + 1e-9)), 0, 8);
        const int s = 1 << level;
        const double eff = onScreen * s;
        const bool smooth = eff < 0.999 || (turned && onScreen < 4);
        const QRect docRect(QPoint(0, 0), img->size());
        // Changed parts of tiles already on the card.
        if (!d.pendingDirty.isEmpty()) {
            const QRect dirty = d.pendingDirty & docRect;
            for (auto it = d.tiles.begin(); it != d.tiles.end();) {
                const int l = Impl::keyLevel(it->first), tx = Impl::keyTx(it->first), ty = Impl::keyTy(it->first);
                const QRect tr = Impl::texDocRect(l, tx, ty);
                if (!tr.intersects(dirty)) {
                    ++it;
                } else if (l != level) {
                    it = d.tiles.erase(it);
                } else {
                    d.uploadPart(u, it->second, l, tx, ty, *img, dirty & tr);
                    ++it;
                }
            }
            d.pendingDirty = QRect();
        }
        // Visible part of the image.
        const QRectF visView = f.turn.inverted().mapRect(QRectF(QPointF(0, 0), vp));
        const QRectF visDoc = QRectF((visView.topLeft() - f.origin) / z, visView.size() / z).intersected(QRectF(docRect));
        const QRectF imgView(f.origin, QSizeF(img->width() * z, img->height() * z));
        // Shadow under the canvas edge.
        quad(imgView.translated(2, 2), QRectF(0, 0, 0, 0), QColor(0, 0, 0, 90), 0.0f);
        draws.push_back({d.overlaySrb.get()});
        if (!visDoc.isEmpty()) {
            const int span = kStride * s;
            const int tx0 = int(visDoc.left()) / span, tx1 = int(std::ceil(visDoc.right()) - 1) / span;
            const int ty0 = int(visDoc.top()) / span, ty1 = int(std::ceil(visDoc.bottom()) - 1) / span;
            for (int ty = ty0; ty <= ty1; ++ty)
                for (int tx = tx0; tx <= tx1; ++tx) {
                    const quint64 k = Impl::key(level, tx, ty);
                    auto it = d.tiles.find(k);
                    if (it == d.tiles.end()) {
                        Impl::Tile t;
                        if (!d.makeTile(t)) {
                            rhi->endFrame(d.sc.get());
                            fail("tile texture (out of graphics memory?)");
                            return false;
                        }
                        it = d.tiles.emplace(k, std::move(t)).first;
                        d.uploadPart(u, it->second, level, tx, ty, *img, Impl::texDocRect(level, tx, ty));
                    }
                    Impl::Tile& t = it->second;
                    t.lastUsed = d.frameNo;
                    if (smooth && d.mipmaps && t.mipsStale) {
                        u->generateMips(t.tex.get());
                        t.mipsStale = false;
                    }
                    const QRect dr = Impl::drawDocRect(level, tx, ty) & docRect;
                    const QRect tr = Impl::texDocRect(level, tx, ty);
                    const QRectF view(f.origin + QPointF(dr.topLeft()) * z, QSizeF(dr.size()) * z);
                    const QRectF uv(double(dr.left() - tr.left()) / s / kTex, double(dr.top() - tr.top()) / s / kTex,
                                    double(dr.width()) / s / kTex, double(dr.height()) / s / kTex);
                    quad(view, uv, Qt::white, 1.0f);
                    draws.push_back({smooth ? t.srbLinear.get() : t.srbNearest.get()});
                }
        }
        // Forget tiles that haven't been on screen for a while.
        while (int(d.tiles.size()) > kMaxTiles) {
            auto oldest = d.tiles.end();
            for (auto it = d.tiles.begin(); it != d.tiles.end(); ++it)
                if (it->second.lastUsed != d.frameNo && (oldest == d.tiles.end() || it->second.lastUsed < oldest->second.lastUsed))
                    oldest = it;
            if (oldest == d.tiles.end())
                break;
            d.tiles.erase(oldest);
        }
    }
    if (overlayOk) {
        quad(QRectF(QPointF(0, 0), vp), QRectF(0, 0, 1, 1), Qt::white, 2.0f);
        draws.push_back({d.overlaySrb.get()});
    }

    const int quads = int(draws.size());
    if (quads > d.vbufQuads) {
        d.vbufQuads = std::max(quads, 64);
        d.vbuf.reset(rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::VertexBuffer,
                                    quint32(d.vbufQuads * 6 * kFloatsPerVertex * sizeof(float))));
        if (!d.vbuf->create()) {
            rhi->endFrame(d.sc.get());
            fail("vertex buffer");
            return false;
        }
    }
    if (quads)
        u->updateDynamicBuffer(d.vbuf.get(), 0, quint32(verts.size() * sizeof(float)), verts.data());

    QRhiCommandBuffer* cb = d.sc->currentFrameCommandBuffer();
    cb->beginPass(d.sc->currentFrameRenderTarget(), f.pasteboard, {1.0f, 0}, u);
    if (quads) {
        cb->setGraphicsPipeline(d.ps.get());
        cb->setViewport(QRhiViewport(0, 0, px.width(), px.height()));
        const QRhiCommandBuffer::VertexInput vin(d.vbuf.get(), 0);
        cb->setVertexInput(0, 1, &vin);
        for (int i = 0; i < quads; ++i) {
            cb->setShaderResources(draws[size_t(i)].srb);
            cb->draw(6, 1, quint32(i * 6), 0);
        }
    }
    cb->endPass();
    const qint64 drawn = spent.elapsed();
    fr = rhi->endFrame(d.sc.get());
    static const bool trace = qEnvironmentVariableIsSet("PEP_GPU_TRACE"); // frames that take long, and with what
    if (trace && spent.elapsed() > 200) {
        fprintf(stderr, "[canvas] slow frame: %lld ms to begin, %lld to draw, %lld to show (%d x %d)\n", began, drawn - began,
                spent.elapsed() - drawn, width(), height());
        fflush(stderr);
    }
    if (fr == QRhi::FrameOpDeviceLost) {
        Gpu::deviceLost("device lost");
        return false;
    }
    return fr == QRhi::FrameOpSuccess;
}

#else // no RHI: never used (Gpu::activeApi() is always Off)

struct GpuCanvasWindow::Impl {
    QRect pendingDirty, pendingOverlay;
    bool pendingAll = false;
};

GpuCanvasWindow::GpuCanvasWindow(QWidget* inputTarget)
    : m_target(inputTarget)
{
}

GpuCanvasWindow::~GpuCanvasWindow() = default;

void GpuCanvasWindow::releaseResources()
{
    m_d.reset();
}

void GpuCanvasWindow::fail(const QString& why)
{
    m_failed = true;
    emit failed(why);
}

void GpuCanvasWindow::exposeEvent(QExposeEvent*)
{
}

void GpuCanvasWindow::render(const GpuFrame&)
{
    fail("built without GPU drawing");
}

bool GpuCanvasWindow::renderNow(const GpuFrame&)
{
    return false;
}

#endif

// Input that lands on this window goes to the canvas widget below it, as if the window weren't there.
bool GpuCanvasWindow::event(QEvent* e)
{
    QWidget* t = m_target;
    if (!t)
        return QWindow::event(e);
    static const bool s_debug = qEnvironmentVariableIsSet("PEP_GPU_DEBUG");
    if (s_debug && e->type() != QEvent::MouseMove && e->type() != QEvent::UpdateRequest)
        qInfo("GPU window event %d", int(e->type()));
    auto scenePos = [t](const QPointF& local) { return QPointF(t->mapTo(t->window(), local.toPoint())) + (local - local.toPoint()); };
    switch (e->type()) {
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonRelease:
    case QEvent::MouseButtonDblClick:
    case QEvent::MouseMove: {
        auto* me = static_cast<QMouseEvent*>(e);
        if (me->type() == QEvent::MouseButtonPress && !t->window()->isActiveWindow())
            t->window()->activateWindow(); // a click on the canvas activates the app window, as usual
        QMouseEvent copy(me->type(), me->position(), scenePos(me->position()), me->globalPosition(), me->button(), me->buttons(),
                         me->modifiers(), me->pointingDevice());
        copy.setTimestamp(me->timestamp());
        QCoreApplication::sendEvent(t, &copy);
        e->setAccepted(copy.isAccepted());
        return true;
    }
    case QEvent::Wheel: {
        auto* we = static_cast<QWheelEvent*>(e);
        QWheelEvent copy(we->position(), we->globalPosition(), we->pixelDelta(), we->angleDelta(), we->buttons(), we->modifiers(),
                         we->phase(), we->inverted(), Qt::MouseEventNotSynthesized, we->pointingDevice());
        copy.setTimestamp(we->timestamp());
        QCoreApplication::sendEvent(t, &copy);
        e->setAccepted(copy.isAccepted());
        return true;
    }
    case QEvent::TabletPress:
    case QEvent::TabletMove:
    case QEvent::TabletRelease: {
        auto* te = static_cast<QTabletEvent*>(e);
        QTabletEvent copy(te->type(), te->pointingDevice(), te->position(), te->globalPosition(), te->pressure(), te->xTilt(),
                          te->yTilt(), te->tangentialPressure(), te->rotation(), te->z(), te->modifiers(), te->button(),
                          te->buttons());
        copy.setTimestamp(te->timestamp());
        copy.setAccepted(false);
        QCoreApplication::sendEvent(t, &copy);
        e->setAccepted(copy.isAccepted()); // not accepted: Qt sends the matching mouse event next
        return true;
    }
    case QEvent::TouchBegin:
    case QEvent::TouchUpdate:
    case QEvent::TouchEnd:
    case QEvent::TouchCancel: {
        auto* te = static_cast<QTouchEvent*>(e); // the window covers the canvas exactly: the positions stay the same
        QTouchEvent copy(te->type(), te->pointingDevice(), te->modifiers(), te->points());
        copy.setTimestamp(te->timestamp());
        copy.setAccepted(false);
        QCoreApplication::sendEvent(t, &copy);
        e->setAccepted(copy.isAccepted()); // not accepted: Qt sends mouse events next
        return true;
    }
    case QEvent::Enter: {
        auto* ee = static_cast<QEnterEvent*>(e);
        QEnterEvent copy(ee->position(), scenePos(ee->position()), ee->globalPosition());
        QCoreApplication::sendEvent(t, &copy);
        return true;
    }
    case QEvent::Leave: {
        QEvent copy(QEvent::Leave);
        QCoreApplication::sendEvent(t, &copy);
        return true;
    }
    case QEvent::ContextMenu: {
        auto* ce = static_cast<QContextMenuEvent*>(e);
        QContextMenuEvent copy(ce->reason(), ce->pos(), ce->globalPos(), ce->modifiers());
        QCoreApplication::sendEvent(t, &copy);
        e->setAccepted(copy.isAccepted());
        return true;
    }
    case QEvent::KeyPress:
    case QEvent::KeyRelease: {
        // The window shouldn't get the keyboard (it never takes the focus), but some systems send keys to
        // whatever is under the mouse: hand them to the app window as if typed there, shortcuts included.
        auto* ke = static_cast<QKeyEvent*>(e);
#ifdef PEP_HAVE_RHI
        if (QWindow* top = t->window()->windowHandle()) {
            QWindowSystemInterface::handleExtendedKeyEvent(top, ulong(ke->timestamp()), ke->type(), ke->key(), ke->modifiers(),
                                                           ke->nativeScanCode(), ke->nativeVirtualKey(), ke->nativeModifiers(),
                                                           ke->text(), ke->isAutoRepeat(), ushort(ke->count()));
            return true;
        }
#endif
        QCoreApplication::sendEvent(QApplication::focusWidget() ? QApplication::focusWidget() : t, ke);
        return true;
    }
    default:
        break;
    }
    return QWindow::event(e);
}
