#include "CanvasView.h"
#include "looks/Look.h"
#include "CrashLog.h"
#include <cstring>
#include <QSettings>
#include <QGuiApplication>
#include "gpu/GpuCanvas.h"
#include "gpu/GpuDevice.h"
#include "Animation.h"
#include "SpriteAnim.h"
#include "Compositor.h"
#include "Annotations.h"
#include "tools/AnnotateTools.h"
#include "Actions.h"
#include "Channels.h"
#include <functional>
#include "Preferences.h"
#include "Document.h"
#include "ToolSettings.h"
#include "tools/PaintTool.h"
#include "tools/PerspectiveTool.h"
#include "Pages.h"
#include "Perspective.h"
#include "tools/RetouchTools.h"
#include "tools/TransformTool.h"
#include "tools/PuppetTool.h"
#include "tools/CageTool.h"
#include "tools/RelightTool.h"
#include "tools/BlurGalleryTool.h"
#include "tools/SliceTools.h"
#include "tools/ArtboardTool.h"
#include "tools/TextTool.h"
#include "tools/PathTools.h"
#include "tools/PluginTool.h"
#include "tools/CropTool.h"
#include "tools/FillTools.h"
#include "tools/MoveTool.h"
#include "tools/MaskBrushTools.h"
#include "tools/ToneBrushTool.h"
#include "tools/AutoColorTool.h"
#include "tools/TileTool.h"
#include "tools/AnimateTool.h"
#include "tools/BalloonTool.h"
#include "tools/PhotoTextTool.h"
#include "tools/MeshTool.h"
#include "tools/MyPaintTool.h"
#include "tools/ComicPanelTool.h"
#include "tools/DrawGuideTool.h"
#include "tools/AiTools.h"
#include "tools/SelectionTools.h"
#include "tools/Tool.h"

#include <QApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmapCache>
#include <QScrollBar>
#include <QTouchEvent>
#include <QContextMenuEvent>
#include <QPointingDevice>
#include <QTabletEvent>
#include <QTimer>
#include <QWheelEvent>
#include <QtMath>

#include <algorithm>
#include <cmath>

namespace {
constexpr int kMargin = 120;                 // pasteboard around the image when zoomed in

const std::vector<double>& zoomSteps()
{
    static const std::vector<double> steps = {
        0.01, 0.015, 0.02, 0.03, 0.04, 0.05, 0.0625, 0.0833, 0.125, 0.1667, 0.25, 0.3333,
        0.5, 0.6667, 1.0, 1.5, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 12.0, 16.0, 24.0, 32.0, 64.0};
    return steps;
}

QPixmap checkerTile()
{
    // Transparency grid from Preferences > Transparency.
    const Prefs& pr = Preferences::get();
    const QString key = QString("pep_checker_%1_%2").arg(pr.checkerSize).arg(pr.checkerColors);
    QPixmap tile;
    if (!QPixmapCache::find(key, &tile)) {
        static const int cells[] = {8, 4, 8, 16};
        static const QColor light[] = {Qt::white, QColor(0x99, 0x99, 0x99), QColor(0x66, 0x66, 0x66)};
        static const QColor dark[] = {QColor(0xcc, 0xcc, 0xcc), QColor(0x66, 0x66, 0x66), QColor(0x33, 0x33, 0x33)};
        const int c = cells[std::clamp(pr.checkerSize, 0, 3)];
        const int ci = std::clamp(pr.checkerColors, 0, 2);
        tile = QPixmap(2 * c, 2 * c);
        tile.fill(light[ci]);
        if (pr.checkerSize != 0) {
            QPainter p(&tile);
            p.fillRect(0, 0, c, c, dark[ci]);
            p.fillRect(c, c, c, c, dark[ci]);
        }
        QPixmapCache::insert(key, tile);
    }
    return tile;
}
} // namespace

// ------------------------------------------------------------------ rulers

constexpr int kRuler = 18;

class Ruler : public QWidget
{
public:
    Ruler(CanvasView* view, bool horizontal) : QWidget(view), m_view(view), m_horizontal(horizontal)
    {
        setMouseTracking(true);
        setCursor(horizontal ? Qt::SplitVCursor : Qt::SplitHCursor);
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.fillRect(rect(), QColor(0x2e, 0x2e, 0x2e));
        p.setPen(QColor(0x1a, 0x1a, 0x1a));
        if (m_horizontal)
            p.drawLine(0, height() - 1, width(), height() - 1);
        else
            p.drawLine(width() - 1, 0, width() - 1, height());
        Document* d = m_view->document();
        if (!d)
            return;
        const int unit = Preferences::get().rulerUnits;
        const double upp = m_view->unitsPerPixel(unit);       // units per image pixel
        const double zoom = m_view->zoom();
        const double pxPerUnit = zoom / upp;                   // screen px per unit
        // Pick a label step of 1, 2 or 5 x 10^n units that is at least 50 px apart.
        double step = 1;
        while (step * pxPerUnit < 50)
            step *= (QString::number(step).startsWith('2') ? 2.5 : 2);
        while (step * pxPerUnit > 140 && step > 1e-6)
            step /= 2;
        const QPointF o = m_view->imageOrigin();
        const double originPx = m_horizontal ? o.x() : o.y();
        const int length = m_horizontal ? width() : height();
        const double firstUnit = std::floor((-originPx) / pxPerUnit / step) * step;
        QFont f = font();
        f.setPixelSize(9);
        p.setFont(f);
        p.setPen(QColor(0xa0, 0xa0, 0xa0));
        for (double u = firstUnit; ; u += step / 10) {
            const double pos = originPx + u * pxPerUnit;
            if (pos > length)
                break;
            if (pos < 0)
                continue;
            const double k = std::round(u / step * 10);
            const bool major = std::fmod(std::fabs(k), 10.0) < 0.5;
            const bool half = std::fmod(std::fabs(k), 5.0) < 0.5;
            const int tick = major ? kRuler - 2 : half ? 6 : 3;
            if (m_horizontal) {
                p.drawLine(QPointF(pos, kRuler - tick), QPointF(pos, kRuler - 1));
                if (major)
                    p.drawText(QPointF(pos + 2, 9), QString::number(std::round(u * 100) / 100));
            } else {
                p.drawLine(QPointF(kRuler - tick, pos), QPointF(kRuler - 1, pos));
                if (major) {
                    p.save();
                    p.translate(9, pos + 2);
                    p.rotate(90);
                    p.drawText(QPointF(0, 0), QString::number(std::round(u * 100) / 100));
                    p.restore();
                }
            }
        }
        // Cursor position marker.
        const QPointF c = m_view->cursorViewPos();
        if (c.x() >= 0) {
            p.setPen(QColor(0xe0, 0xe0, 0xe0));
            if (m_horizontal)
                p.drawLine(QPointF(c.x(), 0), QPointF(c.x(), kRuler));
            else
                p.drawLine(QPointF(0, c.y()), QPointF(kRuler, c.y()));
        }
    }
    // Drag out of a ruler to make a guide (from the top ruler: horizontal guide).
    void mousePressEvent(QMouseEvent* e) override
    {
        if (e->button() == Qt::LeftButton)
            m_dragging = true;
    }
    void mouseMoveEvent(QMouseEvent* e) override
    {
        if (m_dragging)
            m_view->rulerDrag(!m_horizontal ^ bool(e->modifiers() & Qt::AltModifier), e->globalPosition().toPoint(), false);
    }
    void mouseReleaseEvent(QMouseEvent* e) override
    {
        if (m_dragging)
            m_view->rulerDrag(!m_horizontal ^ bool(e->modifiers() & Qt::AltModifier), e->globalPosition().toPoint(), true);
        m_dragging = false;
    }

private:
    CanvasView* m_view;
    bool m_horizontal;
    bool m_dragging = false;
};

ViewOptions& CanvasView::viewOptions()
{
    static ViewOptions opts;
    return opts;
}

double CanvasView::unitsPerPixel(int unit) const
{
    const double dpi = m_doc ? std::max(1.0, m_doc->dpi()) : 72.0;
    switch (unit) {
    case 1: return 1.0 / dpi;           // inches
    case 2: return 2.54 / dpi;          // cm
    case 3: return 25.4 / dpi;          // mm
    case 4: return 72.0 / dpi;          // points
    case 5: return 6.0 / dpi;           // picas
    case 6: return m_doc ? 100.0 / std::max(1, m_doc->width()) : 1.0; // percent
    default: return 1.0;
    }
}

void CanvasView::layoutRulers()
{
    const bool on = viewOptions().rulers && !turned(); // (they would not line up with a turned canvas)
    int left = 0;
    if (m_side) {
        const QRect all = contentsRect();
        const int width = m_sideShare >= 1 ? all.width() : m_sideShare <= 0 ? m_side->minimumWidth()
                                           : std::clamp(int(all.width() * m_sideShare), std::min(220, all.width()), std::max(220, all.width() - 120));
        m_side->setGeometry(all.x(), all.y(), width, all.height());
        left = std::min(width, std::max(0, all.width() - 120)); // (the canvas goes on existing below it)
    }
    setViewportMargins(left + (on ? kRuler : 0), on ? kRuler : 0, 0, 0);
    m_hRuler->setVisible(on);
    m_vRuler->setVisible(on);
    m_rulerCorner->setVisible(on);
    if (!on)
        return;
    const QRect vp = viewport()->geometry();
    m_hRuler->setGeometry(vp.left(), vp.top() - kRuler, vp.width(), kRuler);
    m_vRuler->setGeometry(vp.left() - kRuler, vp.top(), kRuler, vp.height());
    m_rulerCorner->setGeometry(vp.left() - kRuler, vp.top() - kRuler, kRuler, kRuler);
}

void CanvasView::setSide(QWidget* side, double share)
{
    m_side = side;
    m_sideShare = share;
    layoutRulers();
    if (side)
        side->raise();
    updateScrollBars();
    viewport()->update();
    emit viewChanged();
}

void CanvasView::viewOptionsChanged()
{
    layoutRulers();
    viewport()->update();
}

QPointF CanvasView::snapPoint(const QPointF& ip) const
{
    const ViewOptions& o = viewOptions();
    if (!o.snap || !m_doc)
        return ip;
    const double tol = 8.0 / m_zoom;
    double bx = ip.x(), by = ip.y();
    double dx = tol, dy = tol;
    auto tryX = [&](double v) { if (std::fabs(ip.x() - v) < dx) { dx = std::fabs(ip.x() - v); bx = v; } };
    auto tryY = [&](double v) { if (std::fabs(ip.y() - v) < dy) { dy = std::fabs(ip.y() - v); by = v; } };
    if (o.extras && o.guides && o.snapGuides)
        for (const Guide& g : m_doc->guides())
            g.vertical ? tryX(g.pos) : tryY(g.pos);
    if (o.extras && o.grid && o.snapGrid) {
        const Prefs& pr = Preferences::get();
        double every = pr.gridEvery / unitsPerPixel(pr.gridUnits == 4 ? 6 : pr.gridUnits);
        const double sub = every / std::max(1, pr.gridSubdivisions);
        if (sub > 0.5) {
            tryX(std::round(ip.x() / sub) * sub);
            tryY(std::round(ip.y() / sub) * sub);
        }
    }
    if (o.snapBounds) {
        tryX(0);
        tryX(m_doc->width());
        tryY(0);
        tryY(m_doc->height());
    }
    return QPointF(bx, by);
}

int CanvasView::guideAt(const QPointF& viewPos) const
{
    const ViewOptions& o = viewOptions();
    if (!m_doc || !o.extras || !o.guides)
        return -1;
    const QPointF org = origin();
    const auto& gs = m_doc->guides();
    for (int i = int(gs.size()) - 1; i >= 0; --i) {
        const Guide& g = gs[size_t(i)];
        const double v = g.vertical ? org.x() + g.pos * m_zoom : org.y() + g.pos * m_zoom;
        if (std::fabs((g.vertical ? viewPos.x() : viewPos.y()) - v) <= 3.5)
            return i;
    }
    return -1;
}

void CanvasView::rulerDrag(bool vertical, const QPoint& globalPos, bool finished)
{
    if (!m_doc)
        return;
    const QPointF vp = toFlat(viewport()->mapFromGlobal(globalPos));
    const QPointF ip = (QGuiApplication::keyboardModifiers() & Qt::ControlModifier) ? viewToImage(vp)
                                                                                    : snapPoint(viewToImage(vp));
    m_newGuide = !finished;
    m_newGuideVertical = vertical;
    m_newGuidePos = std::round(vertical ? ip.x() : ip.y());
    if (finished && viewport()->rect().contains(vp.toPoint())) {
        viewOptions().guides = true;
        viewOptions().extras = true;
        m_doc->addGuide(vertical, m_newGuidePos);
    }
    m_cursorView = vp;
    viewport()->update();
    if (m_hRuler) { m_hRuler->update(); m_vRuler->update(); }
}

void CanvasView::paintGridAndGuides(QPainter& p, const QRectF& target)
{
    const ViewOptions& o = viewOptions();
    if (!o.extras || !m_doc)
        return;
    const QPointF org = origin();
    const QRectF imgRect(org, scaledSize());
    const Prefs& pr = Preferences::get();
    p.setRenderHint(QPainter::Antialiasing, false);
    if (o.grid && !target.isEmpty()) {
        const double every = pr.gridEvery / unitsPerPixel(pr.gridUnits == 4 ? 6 : pr.gridUnits);
        const int subs = std::max(1, pr.gridSubdivisions);
        const double sub = every / subs;
        if (sub * m_zoom >= 4) {
            QColor major = pr.gridColor, minor = pr.gridColor;
            minor.setAlpha(90);
            const Qt::PenStyle style = pr.gridStyle == 1 ? Qt::DashLine : pr.gridStyle == 2 ? Qt::DotLine : Qt::SolidLine;
            const int x0 = int(std::floor((target.left() - org.x()) / m_zoom / sub));
            const int x1 = int(std::ceil((target.right() - org.x()) / m_zoom / sub));
            for (int i = std::max(0, x0); i <= x1; ++i) {
                const double x = org.x() + i * sub * m_zoom;
                if (x > imgRect.right())
                    break;
                p.setPen(QPen(i % subs ? minor : major, 0, style));
                p.drawLine(QPointF(x, target.top()), QPointF(x, target.bottom()));
            }
            const int y0 = int(std::floor((target.top() - org.y()) / m_zoom / sub));
            const int y1 = int(std::ceil((target.bottom() - org.y()) / m_zoom / sub));
            for (int i = std::max(0, y0); i <= y1; ++i) {
                const double y = org.y() + i * sub * m_zoom;
                if (y > imgRect.bottom())
                    break;
                p.setPen(QPen(i % subs ? minor : major, 0, style));
                p.drawLine(QPointF(target.left(), y), QPointF(target.right(), y));
            }
        }
    }
    QPen gp(pr.guideColor, 0, pr.guideStyle == 1 ? Qt::DashLine : Qt::SolidLine);
    const QRectF vr = flatRect();
    auto drawGuide = [&](bool vertical, double pos) {
        if (vertical) {
            const double x = std::round(org.x() + pos * m_zoom) + 0.5;
            p.drawLine(QPointF(x, vr.top()), QPointF(x, vr.bottom()));
        } else {
            const double y = std::round(org.y() + pos * m_zoom) + 0.5;
            p.drawLine(QPointF(vr.left(), y), QPointF(vr.right(), y));
        }
    };
    p.setPen(gp);
    if (o.guides)
        for (const Guide& g : m_doc->guides())
            drawGuide(g.vertical, g.pos);
    if (m_newGuide)
        drawGuide(m_newGuideVertical, m_newGuidePos);
}

CanvasView::CanvasView(Document* doc, ToolSettings* settings, QWidget* parent, bool hidden)
    : QAbstractScrollArea(parent)
    , m_doc(doc)
    , m_hidden(hidden)
    , m_settings(settings)
{
    setFrameShape(QFrame::NoFrame);
    applyGpuSetting();
    setFocusPolicy(Qt::StrongFocus);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    // (lambdas, not the viewport as receiver: the viewport is replaced when the GPU setting changes)
    auto repaint = [this] { viewport()->update(); };
    connect(doc, &Document::imageChanged, this, [this] {
        // A brush dab changes a few pixels: repaint just that part of the screen.
        const QRect r = m_doc ? m_doc->changedRect() : QRect();
        if (m_gpuWin) {
            // Remember what changed, so only that part is sent to the graphics card again.
            if (r.isNull())
                m_gpuDirtyAll = true;
            else
                m_gpuDirty |= r;
            m_gpuKnownKey = m_doc->image().cacheKey();
        }
        // (only during a brush stroke: other tools draw guides and handles that move with the change)
        auto found = m_tools.find(int(m_tool));
        const Tool* t = found != m_tools.end() ? found->second.get() : nullptr;
        const bool painting = dynamic_cast<const PaintTool*>(t) && t->isBusy();
        if (r.isNull() || !painting || m_split || viewOptions().patternPreview || m_proofColors || m_gamutWarning) {
            viewport()->update();
            return;
        }
        const QPointF o = origin();
        const QRect vr = QRectF(o + QPointF(r.topLeft()) * m_zoom, QSizeF(r.size()) * m_zoom).toAlignedRect().adjusted(-2, -2, 2, 2);
        updateFlat(vr);
    });
    connect(doc, &Document::selectionChanged, this, &CanvasView::rebuildSelectionPath);
    connect(doc, &Document::guidesChanged, this, repaint);
    connect(doc, &Document::annotationsChanged, this, repaint);
    connect(doc, &Document::pathsChanged, this, repaint);
    connect(doc, &Document::channelsChanged, this, repaint);
    connect(doc, &Document::activeLayerChanged, this, repaint);
    // The "not allowed" cursor over a locked layer comes and goes with the lock.
    auto lockCursor = [this] {
        if (lockedForTool() != m_lockedCursor)
            updateCursor();
    };
    connect(doc, &Document::activeLayerChanged, this, lockCursor);
    connect(doc, &Document::layersChanged, this, lockCursor);
    connect(Gpu::Notifier::instance(), &Gpu::Notifier::changed, this, [this] {
        m_gpuFailed = false;
        applyGpuSetting(true);
    });
    m_hRuler = new Ruler(this, true);
    m_vRuler = new Ruler(this, false);
    m_rulerCorner = new QWidget(this);
    m_rulerCorner->setAutoFillBackground(true);
    m_rulerCorner->setStyleSheet("background: #2e2e2e;");
    layoutRulers();
    connect(doc, &Document::selectionPixelsChanged, this, [this](const QRect& r) {
        updateQuickMaskOverlay(r);
        viewport()->update();
    });
    connect(doc, &Document::sizeChanged, this, [this] {
        updateFacing();
        updateScrollBars();
        viewport()->update();
        emit viewChanged();
    });
    connect(doc, &Document::pagesChanged, this, &CanvasView::updateFacing);
    m_facing = Pages::facingRect(doc);
    m_antsTimer = new QTimer(this);
    m_antsTimer->setInterval(160);
    connect(m_antsTimer, &QTimer::timeout, this, [this] {
        m_antsOffset = (m_antsOffset + 1) % 8;
        Tool* t = currentTool();
        if (!m_selectionPath.isEmpty() || (t && t->animatesOverlay()))
            viewport()->update();
    });
    if (!m_hidden)
        m_antsTimer->start();
    rebuildSelectionPath();
    updateCursor();
}

CanvasView::~CanvasView() = default;

bool CanvasView::isViewTool(ToolId id) const
{
    return id == ToolId::Hand || id == ToolId::Zoom || id == ToolId::Eyedropper;
}

Tool* CanvasView::currentTool()
{
    if (isViewTool(m_tool))
        return nullptr;
    auto it = m_tools.find(int(m_tool));
    if (it != m_tools.end())
        return it->second.get();
    std::unique_ptr<Tool> t;
    switch (m_tool) {
    case ToolId::Move: t = std::make_unique<MoveTool>(this, m_settings); break;
    case ToolId::RectMarquee: t = std::make_unique<MarqueeTool>(this, m_settings); break;
    case ToolId::Lasso: t = std::make_unique<LassoTool>(this, m_settings); break;
    case ToolId::Crop: t = std::make_unique<CropTool>(this, m_settings); break;
    case ToolId::Brush:
    case ToolId::Eraser:
    case ToolId::Pencil:
    case ToolId::ColorReplace:
    case ToolId::MixerBrush:
    case ToolId::BgEraser:
    case ToolId::CloneStamp:
    case ToolId::PatternStamp:
    case ToolId::SpotHeal:
    case ToolId::Heal:
    case ToolId::HistoryBrush:
    case ToolId::Blur:
    case ToolId::Sharpen:
    case ToolId::Smudge:
    case ToolId::Dodge:
    case ToolId::Burn:
    case ToolId::Sponge: t = std::make_unique<PaintTool>(this, m_settings, m_tool); break;
    case ToolId::MagicEraser: t = std::make_unique<MagicEraserTool>(this, m_settings); break;
    case ToolId::RedEye: t = std::make_unique<RedEyeTool>(this, m_settings); break;
    case ToolId::WireBrush: t = std::make_unique<WireBrushTool>(this, m_settings); break;
    case ToolId::ContentAwareMove: t = std::make_unique<ContentAwareMoveTool>(this, m_settings); break;
    case ToolId::Patch: t = std::make_unique<PatchTool>(this, m_settings); break;
    case ToolId::PaintBucket: t = std::make_unique<BucketTool>(this, m_settings); break;
    case ToolId::Gradient: t = std::make_unique<GradientTool>(this, m_settings); break;
    case ToolId::Transform: t = std::make_unique<TransformTool>(this, m_settings); break;
    case ToolId::PuppetWarp: t = std::make_unique<PuppetTool>(this, m_settings); break;
    case ToolId::CageWarp: t = std::make_unique<CageTool>(this, m_settings); break;
    case ToolId::Relight: t = std::make_unique<RelightTool>(this, m_settings); break;
    case ToolId::BlurGallery: t = std::make_unique<BlurGalleryTool>(this, m_settings); break;
    case ToolId::PolyLasso: t = std::make_unique<PolygonLassoTool>(this, m_settings, false); break;
    case ToolId::MagneticLasso: t = std::make_unique<PolygonLassoTool>(this, m_settings, true); break;
    case ToolId::MagicWand: t = std::make_unique<MagicWandTool>(this, m_settings); break;
    case ToolId::QuickSelect: t = std::make_unique<QuickSelectTool>(this, m_settings); break;
    case ToolId::ObjectSelect: t = std::make_unique<ObjectSelectTool>(this, m_settings); break;
    case ToolId::ToneBrush: t = std::make_unique<ToneBrushTool>(this, m_settings); break;
    case ToolId::AutoColor: t = std::make_unique<AutoColorTool>(this, m_settings); break;
    case ToolId::TileMap: t = std::make_unique<TileTool>(this, m_settings); break;
    case ToolId::PhotoText: t = std::make_unique<PhotoTextTool>(this, m_settings); break;
    case ToolId::Balloon: t = std::make_unique<BalloonTool>(this, m_settings); break;
    case ToolId::GradientMesh: t = std::make_unique<MeshTool>(this, m_settings); break;
    case ToolId::Animate: t = std::make_unique<AnimateTool>(this, m_settings); break;
    case ToolId::MyPaint: t = std::make_unique<MyPaintTool>(this, m_settings); break;
    case ToolId::ComicPanel: t = std::make_unique<ComicPanelTool>(this, m_settings); break;
    case ToolId::DrawingGuide: t = std::make_unique<DrawGuideTool>(this, m_settings); break;
    case ToolId::RemoveTool: t = std::make_unique<RemoveTool>(this, m_settings); break;
    case ToolId::Type: t = std::make_unique<TextTool>(this, m_settings); break;
    case ToolId::Pen: t = std::make_unique<PenTool>(this, m_settings); break;
    case ToolId::PathSelect: t = std::make_unique<PathSelectTool>(this, m_settings); break;
    case ToolId::Shape: t = std::make_unique<ShapeTool>(this, m_settings); break;
    case ToolId::ColorSampler: t = std::make_unique<ColorSamplerTool>(this, m_settings); break;
    case ToolId::PerspectiveGuide: t = std::make_unique<PerspectiveTool>(this, m_settings); break;
    case ToolId::Ruler: t = std::make_unique<RulerTool>(this, m_settings); break;
    case ToolId::Note: t = std::make_unique<NoteTool>(this, m_settings); break;
    case ToolId::Count: t = std::make_unique<CountTool>(this, m_settings); break;
    case ToolId::PerspectiveCrop: t = std::make_unique<PerspectiveCropTool>(this, m_settings); break;
    case ToolId::Frame: t = std::make_unique<FrameTool>(this, m_settings); break;
    case ToolId::ArtHistoryBrush: t = std::make_unique<ArtHistoryBrushTool>(this, m_settings); break;
    case ToolId::SelectionBrush: t = std::make_unique<SelectionBrushTool>(this, m_settings); break;
    case ToolId::AdjustmentBrush: t = std::make_unique<AdjustmentBrushTool>(this, m_settings); break;
    case ToolId::Slice: t = std::make_unique<SliceTool>(this, m_settings); break;
    case ToolId::SliceSelect: t = std::make_unique<SliceSelectTool>(this, m_settings); break;
    case ToolId::Artboard: t = std::make_unique<ArtboardTool>(this, m_settings); break;
    case ToolId::Plugin: t = std::make_unique<PluginTool>(this, m_settings); break;
    default: return nullptr;
    }
    Tool* raw = t.get();
    m_tools[int(m_tool)] = std::move(t);
    return raw;
}

TransformTool* CanvasView::transformTool()
{
    const ToolId saved = m_tool;
    m_tool = ToolId::Transform;
    Tool* t = currentTool();
    m_tool = saved;
    return static_cast<TransformTool*>(t);
}

PuppetTool* CanvasView::puppetTool()
{
    const ToolId saved = m_tool;
    m_tool = ToolId::PuppetWarp;
    Tool* t = currentTool();
    m_tool = saved;
    return static_cast<PuppetTool*>(t);
}

RelightTool* CanvasView::relightTool()
{
    const ToolId saved = m_tool;
    m_tool = ToolId::Relight;
    Tool* t = currentTool();
    m_tool = saved;
    return static_cast<RelightTool*>(t);
}

CageTool* CanvasView::cageTool()
{
    const ToolId saved = m_tool;
    m_tool = ToolId::CageWarp;
    Tool* t = currentTool();
    m_tool = saved;
    return static_cast<CageTool*>(t);
}

BlurGalleryTool* CanvasView::blurGalleryTool()
{
    const ToolId saved = m_tool;
    m_tool = ToolId::BlurGallery;
    Tool* t = currentTool();
    m_tool = saved;
    return static_cast<BlurGalleryTool*>(t);
}

TextTool* CanvasView::textTool()
{
    const ToolId saved = m_tool;
    m_tool = ToolId::Type;
    Tool* t = currentTool();
    m_tool = saved;
    return static_cast<TextTool*>(t);
}

bool CanvasView::event(QEvent* event)
{
    // While typing, every key goes to the type tool instead of menu and tool shortcuts.
    if (event->type() == QEvent::ShortcutOverride) {
        if (Tool* t = currentTool(); t && t->capturesKeyboard() && static_cast<QKeyEvent*>(event)->key() != Qt::Key_F1) {
            event->accept();
            return true;
        }
    }
    return QAbstractScrollArea::event(event);
}

bool CanvasView::focusNextPrevChild(bool next)
{
    if (Tool* t = currentTool(); t && t->capturesKeyboard())
        return false; // Tab types a tab
    return QAbstractScrollArea::focusNextPrevChild(next);
}

void CanvasView::finishTool()
{
    for (auto& [id, t] : m_tools)
        t->deactivate();
    viewport()->update();
}

ToolEvent CanvasView::makeEvent(const QPointF& viewPos, Qt::KeyboardModifiers mods, Qt::MouseButton button,
                                Qt::MouseButtons buttons, qreal pressure) const
{
    ToolEvent e;
    e.pos = viewToImage(viewPos);
    // Holding Ctrl while dragging turns snapping off for the moment (like the reference app).
    if (mods & Qt::ControlModifier) {
        e.modifiers = mods;
        e.button = button;
        e.buttons = buttons;
        e.pressure = pressure;
        return e;
    }
    switch (m_tool) {
    case ToolId::RectMarquee:
    case ToolId::Crop:
    case ToolId::PolyLasso:
    case ToolId::Gradient:
    case ToolId::Transform:
        e.pos = snapPoint(e.pos);
        break;
    default:
        break;
    }
    e.modifiers = mods;
    e.button = button;
    e.buttons = buttons;
    e.pressure = pressure;
    return e;
}

void CanvasView::updateQuickMaskOverlay(const QRect& rect)
{
    if (!m_doc || !m_doc->quickMask()) {
        m_quickMaskOverlay = QImage();
        return;
    }
    if (m_quickMaskOverlay.size() != m_doc->size()) {
        m_quickMaskOverlay = QImage(m_doc->size(), QImage::Format_ARGB32_Premultiplied);
        m_quickMaskOverlay.fill(Qt::transparent);
    }
    const QImage& sel = m_doc->selection();
    const QRect r = (rect.isNull() ? QRect(QPoint(0, 0), m_doc->size()) : rect) & QRect(QPoint(0, 0), m_doc->size());
    for (int y = r.top(); y <= r.bottom(); ++y) {
        QRgb* o = reinterpret_cast<QRgb*>(m_quickMaskOverlay.scanLine(y));
        const uchar* s = sel.isNull() ? nullptr : sel.constScanLine(y);
        for (int x = r.left(); x <= r.right(); ++x) {
            // Masked (unselected) areas get a 50% red tint.
            const int a = s ? (255 - s[x]) / 2 : 0;
            o[x] = qRgba(a, 0, 0, a);
        }
    }
}

void CanvasView::rebuildSelectionPath()
{
    m_selectionPath = QPainterPath();
    updateQuickMaskOverlay(QRect());
    if (m_doc && m_doc->quickMask()) {
        viewport()->update();
        return;
    }
    if (m_doc && m_doc->hasSelection()) {
        // Outline of the pixels that are at least half selected.
        const QImage& sel = m_doc->selection();
        QRegion region;
        for (int y = 0; y < sel.height(); ++y) {
            const uchar* line = sel.constScanLine(y);
            int x = 0;
            const int w = sel.width();
            while (x < w) {
                while (x < w && line[x] < 128) ++x;
                const int start = x;
                while (x < w && line[x] >= 128) ++x;
                if (x > start)
                    region += QRect(start, y, x - start, 1);
            }
        }
        m_selectionPath.addRegion(region);
        m_selectionPath = m_selectionPath.simplified();
    }
    viewport()->update();
}

QSizeF CanvasView::scaledSize() const
{
    if (!m_doc)
        return {};
    return QSizeF(m_doc->width() * m_zoom, m_doc->height() * m_zoom);
}

// Everything that is laid out in the view, in pixels of the page: the canvas, and the facing page next to it.
QRectF CanvasView::sheet() const
{
    return m_doc ? QRectF(QPointF(0, 0), QSizeF(m_doc->size())).united(m_facing) : QRectF();
}

void CanvasView::updateFacing()
{
    const QRectF now = Pages::facingRect(m_doc);
    if (now != m_facing) {
        const QSizeF before = sheet().size();
        bool wide, high;
        overflow(&wide, &high);
        m_facing = now;
        // A page that was seen as a whole still is when another one lies down next to it.
        if (m_hasBeenShown && !wide && !high && sheet().size() != before) {
            overflow(&wide, &high);
            if (wide || high) {
                m_zoom = std::min(m_zoom, fitZoom());
                emit zoomChanged(m_zoom);
            }
        }
        updateScrollBars();
        emit viewChanged();
    }
    viewport()->update();
}

// Whether the canvas is larger than the view. A turned canvas counts with the box it takes up on screen.
void CanvasView::overflow(bool* wide, bool* high) const
{
    const QSizeF s = sheet().size() * m_zoom;
    const QSize vp = viewport()->size();
    if (!turned()) {
        *wide = s.width() > vp.width();
        *high = s.height() > vp.height();
        return;
    }
    const QSizeF box = viewTransform().mapRect(QRectF(QPointF(0, 0), s)).size();
    *wide = *high = box.width() > vp.width() + 0.5 || box.height() > vp.height() + 0.5;
}

// The origin when the scroll bars are at 0. A turned canvas can be scrolled until any of its edges is in the middle.
QPointF CanvasView::scrollBase() const
{
    return turned() ? QPointF(viewport()->width() / 2.0, viewport()->height() / 2.0) : QPointF(kMargin, kMargin);
}

QPointF CanvasView::origin() const
{
    const QRectF all = sheet();
    const QSizeF s = all.size() * m_zoom;
    bool wide, high;
    overflow(&wide, &high);
    const QPointF base = scrollBase();
    const double x = wide ? base.x() - horizontalScrollBar()->value() : (viewport()->width() - s.width()) / 2.0;
    const double y = high ? base.y() - verticalScrollBar()->value() : (viewport()->height() - s.height()) / 2.0;
    const double dpr = viewport()->devicePixelRatioF(); // on whole screen pixels, so 100% stays sharp
    return QPointF(std::round((x - all.left() * m_zoom) * dpr) / dpr, std::round((y - all.top() * m_zoom) * dpr) / dpr);
}

QTransform CanvasView::viewTransform() const
{
    const QPointF c(viewport()->width() / 2.0, viewport()->height() / 2.0);
    QTransform t;
    t.translate(c.x(), c.y());
    t.rotate(m_rotation);
    if (m_flipped)
        t.scale(-1, 1);
    t.translate(-c.x(), -c.y());
    return t;
}

QRectF CanvasView::flatRect() const
{
    const QRectF r = QRectF(viewport()->rect());
    return turned() ? viewTransform().inverted().mapRect(r) : r;
}

void CanvasView::updateFlat(const QRectF& r)
{
    viewport()->update((turned() ? viewTransform().mapRect(r) : r).toAlignedRect().adjusted(-1, -1, 1, 1));
}

void CanvasView::setRotation(double degrees)
{
    degrees = std::remainder(degrees, 360.0);
    if (std::fabs(degrees) < 0.05)
        degrees = 0;
    if (degrees == m_rotation)
        return;
    const QPointF middle = viewToImage(QPointF(viewport()->width() / 2.0, viewport()->height() / 2.0));
    const bool was = turned();
    m_rotation = degrees;
    if (was != turned())
        layoutRulers();
    updateScrollBars();
    centerOn(middle);
    emit rotationChanged();
}

void CanvasView::setFlipped(bool on)
{
    if (on == m_flipped)
        return;
    const QPointF middle = viewToImage(QPointF(viewport()->width() / 2.0, viewport()->height() / 2.0));
    m_flipped = on;
    m_rotation = -m_rotation; // what was level stays level
    layoutRulers();
    updateScrollBars();
    centerOn(middle);
    emit rotationChanged();
}

void CanvasView::resetRotation()
{
    setRotation(0);
}

QPointF CanvasView::viewToImage(const QPointF& viewPos) const
{
    return (viewPos - origin()) / m_zoom;
}

QPointF CanvasView::imageToView(const QPointF& imagePos) const
{
    return origin() + imagePos * m_zoom;
}

void CanvasView::updateScrollBars()
{
    const QSizeF s = sheet().size() * m_zoom;
    const QSize vp = viewport()->size();
    bool wide, high;
    overflow(&wide, &high);
    const int contentW = int(std::ceil(s.width())) + (turned() ? vp.width() : 2 * kMargin);
    const int contentH = int(std::ceil(s.height())) + (turned() ? vp.height() : 2 * kMargin);

    horizontalScrollBar()->setRange(0, wide ? std::max(0, contentW - vp.width()) : 0);
    horizontalScrollBar()->setPageStep(vp.width());
    horizontalScrollBar()->setSingleStep(std::max(1, vp.width() / 20));
    verticalScrollBar()->setRange(0, high ? std::max(0, contentH - vp.height()) : 0);
    verticalScrollBar()->setPageStep(vp.height());
    verticalScrollBar()->setSingleStep(std::max(1, vp.height() / 20));
}

void CanvasView::setZoom(double zoom, const QPointF& anchorViewPos)
{
    zoom = std::clamp(zoom, minZoom(), maxZoom());
    const QPointF anchorImage = viewToImage(anchorViewPos);
    m_zoom = zoom;
    updateScrollBars();
    // Put the same image point back under the anchor.
    const QPointF desiredOrigin = anchorViewPos - anchorImage * m_zoom;
    const QPointF base = scrollBase() - sheet().topLeft() * m_zoom;
    horizontalScrollBar()->setValue(int(std::round(base.x() - desiredOrigin.x())));
    verticalScrollBar()->setValue(int(std::round(base.y() - desiredOrigin.y())));
    viewport()->update();
    emit zoomChanged(m_zoom);
    emit viewChanged();
}

void CanvasView::setZoomCentered(double zoom)
{
    setZoom(zoom, QPointF(viewport()->width() / 2.0, viewport()->height() / 2.0));
}

void CanvasView::zoomIn()
{
    for (double s : zoomSteps())
        if (s > screenZoom() * 1.001) {
            setScreenZoom(s);
            return;
        }
}

void CanvasView::zoomOut()
{
    const auto& steps = zoomSteps();
    for (auto it = steps.rbegin(); it != steps.rend(); ++it)
        if (*it < screenZoom() * 0.999) {
            setScreenZoom(*it);
            return;
        }
}

double CanvasView::fitZoom() const
{
    if (!m_doc || m_doc->width() == 0 || m_doc->height() == 0)
        return 1.0;
    const QSize vp = viewport()->size();
    const double a = qDegreesToRadians(m_rotation), co = std::fabs(std::cos(a)), si = std::fabs(std::sin(a));
    const QSizeF all = sheet().size();
    const double zx = (vp.width() - 40) / (all.width() * co + all.height() * si);
    const double zy = (vp.height() - 40) / (all.width() * si + all.height() * co);
    return std::clamp(std::min(zx, zy), minZoom(), maxZoom());
}

void CanvasView::fitOnScreen()
{
    setZoomCentered(fitZoom());
    centerOn(sheet().center());
}

void CanvasView::fillScreen()
{
    const QSizeF vp = flatRect().size();
    const double z = std::max(vp.width() / double(m_doc->width()), vp.height() / double(m_doc->height()));
    setZoomCentered(std::clamp(z, minZoom(), maxZoom()));
    centerOn(QPointF(m_doc->width() / 2.0, m_doc->height() / 2.0));
}

void CanvasView::actualPixels()
{
    setScreenZoom(1.0);
}

void CanvasView::centerOn(const QPointF& imagePos)
{
    const QPointF desiredOrigin = QPointF(viewport()->width() / 2.0, viewport()->height() / 2.0) - imagePos * m_zoom;
    const QPointF base = scrollBase() - sheet().topLeft() * m_zoom;
    horizontalScrollBar()->setValue(int(std::round(base.x() - desiredOrigin.x())));
    verticalScrollBar()->setValue(int(std::round(base.y() - desiredOrigin.y())));
    viewport()->update();
    emit viewChanged();
}

QRectF CanvasView::visibleImageRect() const
{
    if (!m_doc)
        return {};
    const QRectF f = flatRect();
    const QRectF r(viewToImage(f.topLeft()), viewToImage(f.bottomRight()));
    return r.intersected(QRectF(0, 0, m_doc->width(), m_doc->height()));
}

// ---------------------------------------------------------------- action recording of tools

namespace {
bool recordableTool(ToolId t)
{
    switch (t) {
    case ToolId::Hand: case ToolId::RotateView: case ToolId::Zoom: case ToolId::Eyedropper: case ToolId::Type: case ToolId::Transform: case ToolId::PuppetWarp: case ToolId::BlurGallery: case ToolId::CageWarp: case ToolId::Relight:
    case ToolId::Pen: case ToolId::PathSelect: case ToolId::Crop: case ToolId::ColorSampler: case ToolId::Ruler: case ToolId::PerspectiveGuide:
    case ToolId::Note: case ToolId::Count: case ToolId::PerspectiveCrop: case ToolId::Frame:
    case ToolId::Slice: case ToolId::SliceSelect: case ToolId::Artboard: case ToolId::AutoColor: case ToolId::ComicPanel: case ToolId::DrawingGuide: case ToolId::TileMap:
    case ToolId::Balloon: case ToolId::GradientMesh: case ToolId::Animate: case ToolId::Plugin: case ToolId::PhotoText:
        return false;
    default:
        return true;
    }
}
} // namespace

void CanvasView::toolPress(Tool* t, const ToolEvent& e)
{
    recordToolEvent(0, e);
    t->press(e);
}

void CanvasView::toolMove(Tool* t, const ToolEvent& e)
{
    if (m_recActive)
        recordToolEvent(1, e);
    t->move(e);
}

void CanvasView::toolRelease(Tool* t, const ToolEvent& e)
{
    t->release(e);
    recordToolEvent(2, e);
}

void CanvasView::recordToolEvent(int phase, const ToolEvent& e)
{
    ActionManager& am = ActionManager::get();
    if (!am.recording() || am.playing() || !am.toolRecording() || !recordableTool(m_tool)) {
        m_recActive = false;
        return;
    }
    if (phase == 0) {
        if (e.button != Qt::LeftButton)
            return;
        m_recActive = true;
        m_recEvents = QJsonArray();
        // The settings the result depends on.
        QJsonObject st;
        st["fg"] = m_settings->foreground.name(QColor::HexArgb);
        st["bg"] = m_settings->background.name(QColor::HexArgb);
        if (dynamic_cast<PaintTool*>(currentTool())) {
            const BrushParams& bp = PaintTool::paramsFor(m_settings, m_tool);
            st["size"] = bp.size;
            st["hardness"] = bp.hardness;
            st["opacity"] = bp.opacity;
            st["flow"] = bp.flow;
        }
        st["selMode"] = int(m_settings->selectionMode);
        st["marquee"] = int(m_settings->marqueeShape);
        st["feather"] = m_settings->feather;
        m_recSettings = st;
    }
    if (!m_recActive)
        return;
    if (m_recEvents.size() < 5 * 20000) {
        m_recEvents.append(phase);
        m_recEvents.append(std::round(e.pos.x() * 100) / 100);
        m_recEvents.append(std::round(e.pos.y() * 100) / 100);
        m_recEvents.append(std::round(e.pressure * 1000) / 1000);
        m_recEvents.append(int(e.modifiers));
    }
    if (phase == 2) {
        m_recActive = false;
        QJsonObject params = m_recSettings;
        params["events"] = m_recEvents;
        const bool click = m_recEvents.size() <= 15;
        am.record({"tool", QString::number(int(m_tool)), toolInfo(m_tool).name + (click ? " click" : " stroke"), params, true, false});
        m_recEvents = QJsonArray();
    }
}

void CanvasView::toolRested()
{
    if (m_recActive)
        recordToolEvent(3, {});
    emit strokeRedrawn();
}

bool CanvasView::replayToolStep(ToolId tool, const QJsonObject& p)
{
    finishTool();
    const ToolId oldTool = m_tool;
    const ToolSettings saved = *m_settings;
    setTool(tool);
    Tool* t = currentTool();
    if (!t) {
        setTool(oldTool);
        return false;
    }
    m_settings->foreground = QColor(p.value("fg").toString());
    m_settings->background = QColor(p.value("bg").toString());
    BrushParams* bp = nullptr;
    BrushParams bpBefore;
    if (dynamic_cast<PaintTool*>(t) && p.contains("size")) {
        bp = &PaintTool::paramsFor(m_settings, tool);
        bpBefore = *bp;
        bp->size = p.value("size").toInt(bp->size);
        bp->hardness = p.value("hardness").toInt(bp->hardness);
        bp->opacity = p.value("opacity").toInt(bp->opacity);
        bp->flow = p.value("flow").toInt(bp->flow);
    }
    m_settings->selectionMode = SelectionMode(p.value("selMode").toInt(int(m_settings->selectionMode)));
    m_settings->marqueeShape = MarqueeShape(p.value("marquee").toInt(int(m_settings->marqueeShape)));
    m_settings->feather = p.value("feather").toInt(m_settings->feather);
    const QJsonArray ev = p.value("events").toArray();
    for (int i = 0; i + 4 < ev.size(); i += 5) {
        ToolEvent e;
        const int phase = ev[i].toInt();
        e.pos = QPointF(ev[i + 1].toDouble(), ev[i + 2].toDouble());
        e.pressure = ev[i + 3].toDouble(1.0);
        e.modifiers = Qt::KeyboardModifiers(ev[i + 4].toInt());
        e.button = phase == 1 ? Qt::NoButton : Qt::LeftButton;
        e.buttons = phase == 2 ? Qt::NoButton : Qt::LeftButton;
        if (phase == 0)
            t->press(e);
        else if (phase == 1)
            t->move(e);
        else if (phase == 3)
            t->rest();
        else
            t->release(e);
    }
    finishTool();
    // Put the user's own settings back (the brush entry too).
    const QColor fg = saved.foreground, bg = saved.background;
    m_settings->foreground = fg;
    m_settings->background = bg;
    if (bp)
        *bp = bpBefore;
    m_settings->selectionMode = saved.selectionMode;
    m_settings->marqueeShape = saved.marqueeShape;
    m_settings->feather = saved.feather;
    setTool(oldTool);
    viewport()->update();
    return true;
}

void CanvasView::setTool(ToolId tool)
{
    if (tool == m_tool)
        return;
    if (Tool* t = currentTool())
        t->deactivate();
    m_tool = tool;
    updateCursor();
    viewport()->update();
}

void CanvasView::setPixelGridVisible(bool visible)
{
    m_pixelGrid = visible;
    viewport()->update();
}

ToolId CanvasView::effectiveTool() const
{
    if (m_spaceHeld || m_panning)
        return ToolId::Hand;
    return m_tool;
}

// The tool in hand changes the active layer, and that layer is locked completely.
bool CanvasView::lockedForTool()
{
    const Layer* l = m_doc ? m_doc->activeLayer() : nullptr;
    if (!l || !l->isLocked(Layer::LockAll))
        return false;
    Tool* t = currentTool();
    if (dynamic_cast<MoveTool*>(t))
        return true;
    return !m_doc->quickMask() && m_doc->editingAlpha() < 0 &&
           (dynamic_cast<PaintTool*>(t) || dynamic_cast<BucketTool*>(t) || dynamic_cast<GradientTool*>(t));
}

void CanvasView::updateCursor()
{
    m_lockedCursor = false;
    switch (effectiveTool()) {
    case ToolId::Hand:
        viewport()->setCursor(m_panning ? Qt::ClosedHandCursor : Qt::OpenHandCursor);
        break;
    case ToolId::RotateView:
        viewport()->setCursor(Qt::PointingHandCursor);
        break;
    case ToolId::Zoom:
    case ToolId::Eyedropper:
        viewport()->setCursor(Qt::CrossCursor);
        break;
    default:
        if (Tool* t = const_cast<CanvasView*>(this)->currentTool(); t && (m_lockedCursor = lockedForTool()))
            viewport()->setCursor(Qt::ForbiddenCursor);
        else if (t)
            viewport()->setCursor(t->hidesCursor() ? QCursor(Qt::BlankCursor) : t->cursor());
        else
            viewport()->setCursor(Qt::ArrowCursor);
        break;
    }
}

bool CanvasView::gpuAvailable()
{
    return Gpu::activeApi() != Gpu::Api::Off;
}

double CanvasView::lastGpuFrameMs() const
{
    return m_gpuWin ? m_gpuWin->lastFrameMs() : 0.0;
}

void CanvasView::applyGpuSetting(bool rebuild)
{
    const bool gpu = !m_gpuFailed && !m_hidden && gpuAvailable();
    if (gpu != m_gpu || (rebuild && !m_hidden) || (!m_hidden && !m_gpuBox && qEnvironmentVariableIsSet("PEP_TEST_NATIVE_CANVAS"))) {
        if (m_gpuBox) {
            delete m_gpuBox; // deletes the window too
            m_gpuBox = nullptr;
            m_gpuWin = nullptr;
            m_overlay = QImage();
        }
        m_gpu = gpu;
        if (gpu) {
            auto* win = new GpuCanvasWindow(viewport());
            m_gpuWin = win;
            m_gpuBox = QWidget::createWindowContainer(win, viewport());
            m_gpuBox->setFocusPolicy(Qt::NoFocus);
            m_gpuBox->setAttribute(Qt::WA_TransparentForMouseEvents);
            m_gpuBox->setGeometry(viewport()->rect());
            m_gpuBox->show();
            m_gpuDirtyAll = true;
            m_gpuSentKey = 0;
            connect(win, &GpuCanvasWindow::failed, this, [this](const QString& why) {
                CrashLog::note("Canvas: graphics card drawing stopped (" + why + "), using the processor");
                m_gpuFailed = true;
                QTimer::singleShot(0, this, [this] { applyGpuSetting(); });
            });
            if (qEnvironmentVariableIsSet("PEP_GPU_DEBUG"))
                qInfo("GPU canvas on (%s)", qPrintable(Gpu::apiName(Gpu::activeApi())));
        }
        // (Checks without a graphics card: a window of its own in the canvas has the same effect on everything around it.)
        if (!gpu && qEnvironmentVariableIsSet("PEP_TEST_NATIVE_CANVAS")) {
            m_gpuBox = QWidget::createWindowContainer(new QWindow, viewport());
            m_gpuBox->setAttribute(Qt::WA_TransparentForMouseEvents);
            m_gpuBox->setGeometry(viewport()->rect().adjusted(0, 0, 0, -viewport()->height() / 2));
            m_gpuBox->show();
        }
        // Widgets floating over the canvas (Contextual Task Bar) need windows of their own to stay above it.
        for (QWidget* w : findChildren<QWidget*>(Qt::FindDirectChildrenOnly))
            if ((w->objectName() == "ContextTaskBar" && gpu) || (w == m_side && m_gpuBox)) {
                w->setAttribute(Qt::WA_NativeWindow);
                w->raise();
            }
    }
    viewport()->setMouseTracking(true);
    viewport()->setAttribute(Qt::WA_OpaquePaintEvent);
    viewport()->setAttribute(Qt::WA_TabletTracking);
    viewport()->setAttribute(Qt::WA_AcceptTouchEvents);
    viewport()->update();
    updateCursor();
}

void CanvasView::drawDocImage(QPainter& p, const QRectF& target, const QRectF& src)
{
    p.drawImage(target, m_doc->image(), src);
}

void CanvasView::paintEvent(QPaintEvent* event)
{
    if (m_gpuWin && !m_gpuFailed) {
        paintGpu(event->rect());
        return;
    }
    QPainter p(viewport());
    paintScene(p, event->rect(), false);
}

void CanvasView::paintGpu(const QRect& rectIn)
{
    QRect rect = rectIn;
    const qreal dpr = viewport()->devicePixelRatioF();
    const QSize px = (QSizeF(viewport()->size()) * dpr).toSize().expandedTo(QSize(1, 1));
    if (m_overlay.size() != px) {
        m_overlay = QImage(px, QImage::Format_ARGB32_Premultiplied);
        m_overlay.setDevicePixelRatio(dpr);
        m_overlay.fill(Qt::transparent);
        rect = viewport()->rect();
    }
    // Split view, proofing, onion skins and Pattern Preview are drawn by the processor into the overlay.
    bool simple = m_doc != nullptr && !m_split && !viewOptions().patternPreview;
    if (simple) {
        const Channels::DisplayOptions dopt{m_proofColors, m_gamutWarning, m_proofIcc};
        const Anim::OnionSkin& onion = Anim::onionSkin();
        simple = !Channels::needsDisplayPass(m_doc, dopt) &&
                 !(onion.on && !Anim::playing() && Anim::has(m_doc) && Anim::count(m_doc) > 1);
    }
    {
        QPainter p(&m_overlay);
        p.setClipRect(rect);
        p.setCompositionMode(QPainter::CompositionMode_Source);
        p.fillRect(rect, Qt::transparent);
        p.setCompositionMode(QPainter::CompositionMode_SourceOver);
        paintScene(p, rect, simple);
    }
    GpuFrame f;
    f.drawImage = simple;
    f.overlay = &m_overlay;
    f.overlayDirty = QRectF(QPointF(rect.topLeft()) * dpr, QSizeF(rect.size()) * dpr).toAlignedRect().adjusted(-1, -1, 1, 1) &
                     m_overlay.rect();
    f.pasteboard = Look::canvas();
    {
        const Prefs& pr = Preferences::get();
        static const int cells[] = {8, 4, 8, 16};
        static const QColor light[] = {Qt::white, QColor(0x99, 0x99, 0x99), QColor(0x66, 0x66, 0x66)};
        static const QColor dark[] = {QColor(0xcc, 0xcc, 0xcc), QColor(0x66, 0x66, 0x66), QColor(0x33, 0x33, 0x33)};
        f.checkerCell = cells[std::clamp(pr.checkerSize, 0, 3)];
        f.checkerLight = light[std::clamp(pr.checkerColors, 0, 2)];
        f.checkerDark = dark[std::clamp(pr.checkerColors, 0, 2)];
        if (m_doc && !m_doc->hasAlpha())
            f.checkerDark = f.checkerLight; // (never seen: the image is opaque)
    }
    if (m_doc) {
        const QImage& img = m_doc->image();
        const qint64 key = img.cacheKey();
        f.image = &img;
        f.origin = origin();
        f.zoom = m_zoom;
        f.turn = turned() ? viewTransform() : QTransform();
        if (key != m_gpuSentKey || m_gpuDirtyAll) {
            if (key == m_gpuKnownKey && !m_gpuDirtyAll)
                f.dirty = m_gpuDirty;
            else
                f.dirtyAll = true; // changed in a way we weren't told about
        }
        m_gpuSentKey = key;
        m_gpuDirty = QRect();
        m_gpuDirtyAll = false;
    }
    m_gpuWin->render(f);
}

// The other page of the spread, next to the one being worked on.
void CanvasView::paintFacing(QPainter& p, const QRectF& rect)
{
    if (m_facing.isEmpty())
        return;
    const QRectF there(imageToView(m_facing.topLeft()), m_facing.size() * m_zoom);
    const QRectF part = there.intersected(rect);
    if (part.isEmpty())
        return;
    const QImage pic = Pages::facingPicture(m_doc);
    if (pic.isNull())
        return;
    p.save();
    if (pic.hasAlphaChannel())
        p.fillRect(part, QBrush(checkerTile()));
    const double sx = pic.width() / there.width(), sy = pic.height() / there.height();
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    p.drawImage(part, pic, QRectF((part.left() - there.left()) * sx, (part.top() - there.top()) * sy, part.width() * sx, part.height() * sy));
    p.fillRect(part, QColor(0, 0, 0, 36)); // a little darker, so it's clear which page is being worked on
    p.restore();
}

// A thin line where the two pages meet.
void CanvasView::paintFold(QPainter& p, const QRectF& page)
{
    if (m_facing.isEmpty())
        return;
    p.setRenderHint(QPainter::Antialiasing, false);
    p.setPen(QPen(QColor(0, 0, 0, 110), 0));
    const double x = m_facing.left() < 0 ? page.left() : page.right();
    p.drawLine(QPointF(x, page.top()), QPointF(x, page.bottom()));
}

// A click on the facing page works on that page. Dragging there still belongs to the tool (handles that stick out).
bool CanvasView::facingPress(const QPointF& at, Qt::KeyboardModifiers mods, Qt::MouseButton button, Qt::MouseButtons buttons)
{
    m_facingHeld = false;
    Tool* t = currentTool();
    if (m_facing.isEmpty() || !t || t->isBusy() || !m_facing.contains(viewToImage(at)))
        return false;
    m_facingHeld = true;
    m_facingAt = at;
    m_facingEvent = std::make_unique<ToolEvent>(makeEvent(at, mods, button, buttons, 1.0));
    return true;
}

// The pointer moved with the button down: past a few pixels it is a drag after all.
bool CanvasView::facingMove(const QPointF& at)
{
    if (!m_facingHeld)
        return false;
    if (QLineF(at, m_facingAt).length() < 5)
        return true;
    m_facingHeld = false;
    if (Tool* t = currentTool())
        toolPress(t, *m_facingEvent);
    return false;
}

bool CanvasView::facingRelease()
{
    if (!m_facingHeld)
        return false;
    m_facingHeld = false;
    quint64 id = 0;
    if (Pages::facingRect(m_doc, &id).isEmpty())
        return true;
    finishTool();
    m_doc->showPage(id);
    emit statusMessage(QString("Working on %1").arg(Pages::label(m_doc, id)));
    return true;
}

void CanvasView::paintScene(QPainter& p, const QRect& screenRect, bool imageOnGpu)
{
    if (!imageOnGpu)
        p.fillRect(screenRect, Look::canvas());
    if (!m_doc)
        return;
    QRectF rect(screenRect);
    const QTransform upright = p.worldTransform();
    if (turned()) { // from here on everything is drawn in flat coordinates
        rect = viewTransform().inverted().mapRect(rect).adjusted(-1, -1, 1, 1);
        p.setWorldTransform(viewTransform(), true);
    }

    const QPointF o = origin();
    const QRectF imgRect(o, scaledSize());
    const QRectF target = imgRect.intersected(rect);

    // Soft drop shadow around the canvas edge.
    if (!imageOnGpu)
        p.fillRect(imgRect.translated(2, 2), QColor(0, 0, 0, 90));
    paintFacing(p, rect); // (covers the shadow that falls on it)

    if (!target.isEmpty()) {
        if (m_doc->hasAlpha() && !imageOnGpu)
            p.fillRect(target, QBrush(checkerTile()));

        // Only draw the part of the image that is on screen.
        const QRectF src((target.topLeft() - o) / m_zoom, target.size() / m_zoom);
        p.setRenderHint(QPainter::SmoothPixmapTransform, screenZoom() < 0.999 || (turned() && screenZoom() < 4));
        const Channels::DisplayOptions dopt{m_proofColors, m_gamutWarning, m_proofIcc};
        if (Channels::needsDisplayPass(m_doc, dopt)) {
            // Channel views, proofing and colour profiles: convert just the part on screen.
            const QRect sr = src.toAlignedRect() & QRect(QPoint(0, 0), m_doc->size());
            const QRectF vr(o + QPointF(sr.topLeft()) * m_zoom, QSizeF(sr.size()) * m_zoom);
            const QSize outSize = m_zoom < 1.0 ? vr.size().toSize().expandedTo(QSize(1, 1)) : sr.size();
            const QImage part = Channels::displayImage(m_doc, sr, outSize, dopt);
            if (!part.isNull())
                p.drawImage(vr, part, QRectF(part.rect()));
        } else if (!imageOnGpu) {
            drawDocImage(p, target, src);
        }
        const Anim::OnionSkin& onion = Anim::onionSkin();
        if (onion.on && !Anim::playing() && Anim::has(m_doc) && Anim::count(m_doc) > 1) {
            // Onion skins: neighbouring frames, fainter the further away.
            const int cur = Anim::current(m_doc), n = Anim::count(m_doc);
            if (m_onionFor != m_doc->image().cacheKey()) {
                m_onion.clear();
                m_onionFor = m_doc->image().cacheKey();
            }
            p.save();
            p.setCompositionMode(onion.multiply ? QPainter::CompositionMode_Multiply : QPainter::CompositionMode_SourceOver);
            for (int side = -1; side <= 1; side += 2) {
                const int count = side < 0 ? onion.before : onion.after;
                for (int k = 1; k <= count; ++k) {
                    const int f = cur + side * k;
                    if (f < 0 || f >= n)
                        continue;
                    auto it = m_onion.find(f);
                    if (it == m_onion.end())
                        it = m_onion.emplace(f, Anim::render(m_doc, f)).first;
                    const double op = count <= 1 ? onion.maxOpacity
                                                 : onion.maxOpacity - (onion.maxOpacity - onion.minOpacity) * (k - 1.0) / (count - 1);
                    p.setOpacity(op / 100.0);
                    p.drawImage(target, it->second, src);
                }
            }
            p.restore();
        }
        if (!m_split && Sprites::showsBehind(m_doc)) {
            // Sprite frames: the one before lies faded behind the one being drawn.
            const QRect sr = src.toAlignedRect().adjusted(-2, -2, 2, 2) & QRect(QPoint(0, 0), m_doc->size());
            const QImage part = Sprites::behindPart(m_doc, sr);
            if (!part.isNull()) {
                p.save();
                p.setClipRect(target, Qt::IntersectClip);
                p.drawImage(QRectF(o + QPointF(sr.topLeft()) * m_zoom, QSizeF(sr.size()) * m_zoom), part, QRectF(part.rect()));
                p.restore();
            }
        }
        if (m_split) {
            // Before (left of the divider) and after (right).
            const double dx = viewport()->width() * m_splitPos;
            const QRectF left = target.intersected(QRectF(0, 0, dx, viewport()->height()));
            const QImage& before = beforeImage();
            if (!left.isEmpty() && !before.isNull()) {
                const double sx = double(before.width()) / m_doc->width(), sy = double(before.height()) / m_doc->height();
                const QRectF bs(((left.topLeft() - o) / m_zoom).x() * sx, ((left.topLeft() - o) / m_zoom).y() * sy,
                                left.width() / m_zoom * sx, left.height() / m_zoom * sy);
                if (m_doc->hasAlpha())
                    p.fillRect(left, QBrush(checkerTile()));
                else
                    p.fillRect(left, Look::canvas());
                p.drawImage(left, before, bs);
            }
        }
        if (viewOptions().patternPreview) {
            // Pattern Preview: the image repeated around itself, to check that it tiles.
            const QSizeF step(m_doc->width() * m_zoom, m_doc->height() * m_zoom);
            for (int ty = -1; ty <= 1; ++ty)
                for (int tx = -1; tx <= 1; ++tx) {
                    if (!tx && !ty)
                        continue;
                    const QRectF tile = imgRect.translated(tx * step.width(), ty * step.height());
                    const QRectF t = tile.intersected(rect);
                    if (t.isEmpty())
                        continue;
                    const QRectF s((t.topLeft() - tile.topLeft()) / m_zoom, t.size() / m_zoom);
                    drawDocImage(p, t, s);
                    p.fillRect(t, QColor(0, 0, 0, 40)); // a little darker than the real canvas
                }
        }

        // Pixel grid when zoomed in a long way, like a pro editor.
        if (m_pixelGrid && m_zoom >= 8.0) {
            p.setPen(QPen(QColor(128, 128, 128, 90), 0));
            const int x0 = int(std::floor(src.left())), x1 = int(std::ceil(src.right()));
            const int y0 = int(std::floor(src.top())), y1 = int(std::ceil(src.bottom()));
            for (int x = x0; x <= x1; ++x) {
                const double vx = o.x() + x * m_zoom;
                p.drawLine(QPointF(vx, target.top()), QPointF(vx, target.bottom()));
            }
            for (int y = y0; y <= y1; ++y) {
                const double vy = o.y() + y * m_zoom;
                p.drawLine(QPointF(target.left(), vy), QPointF(target.right(), vy));
            }
        }
    }

    paintFold(p, imgRect);
    paintGridAndGuides(p, target);

    if (viewOptions().extras && viewOptions().perspective && m_tool != ToolId::PerspectiveGuide)
        Perspective::draw(p, this, Perspective::load(m_doc), false);
    if (viewOptions().extras && viewOptions().drawGuides && m_tool != ToolId::DrawingGuide)
        DrawGuides::draw(p, this, DrawGuides::load(m_doc), false);

    // Artboard names above their frames, plus a thin outline.
    {
        std::function<void(const Layer*)> walk = [&](const Layer* g) {
            for (const auto& c : g->children) {
                if (c->isArtboard() && c->visible) {
                    const QRectF r(imageToView(c->artboard.topLeft()), imageToView(c->artboard.bottomRight() + QPoint(1, 1)));
                    p.setPen(QPen(QColor(0x80, 0x80, 0x80), 1));
                    p.setBrush(Qt::NoBrush);
                    p.drawRect(r.adjusted(-0.5, -0.5, 0.5, 0.5));
                    QFont f = p.font();
                    f.setPixelSize(11);
                    p.setFont(f);
                    p.setPen(c.get() == m_doc->activeLayer() || (m_doc->activeLayer() && c->isAncestorOf(m_doc->activeLayer()))
                                 ? QColor(0xe8, 0xe8, 0xe8) : QColor(0xa0, 0xa0, 0xa0));
                    p.drawText(QPointF(r.left(), r.top() - 5), c->name);
                }
                if (c->isGroup)
                    walk(c.get());
            }
        };
        walk(m_doc->root());
    }

    if (!m_quickMaskOverlay.isNull() && !target.isEmpty()) {
        const QRectF src((target.topLeft() - o) / m_zoom, target.size() / m_zoom);
        p.drawImage(target, m_quickMaskOverlay, src);
    }

    // Marching ants around the selection.
    if (!m_selectionPath.isEmpty()) {
        QTransform t;
        t.translate(o.x(), o.y());
        t.scale(m_zoom, m_zoom);
        t.translate(m_selectionShift.x(), m_selectionShift.y());
        QPainterPath vp = t.map(m_selectionPath);
        for (int i = 0; i < vp.elementCount(); ++i) {
            const QPointF a = pixelAlign(vp.elementAt(i));
            vp.setElementPositionAt(i, a.x(), a.y());
        }
        p.setRenderHint(QPainter::Antialiasing, false);
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(Qt::white, 1));
        p.drawPath(vp);
        // While the outline is being moved, the dashes are twice as long.
        const bool moving = !m_selectionShift.isNull();
        QPen dash(Qt::black, 1, Qt::CustomDashLine);
        dash.setDashPattern(moving ? QVector<qreal>{8, 8} : QVector<qreal>{4, 4});
        dash.setDashOffset(moving ? m_antsOffset * 2 : m_antsOffset);
        p.setPen(dash);
        p.drawPath(vp);
    }

    // The selected path (Paths panel) or the active shape layer's outline, thin, with any tool.
    if (m_tool != ToolId::Pen && m_tool != ToolId::PathSelect && m_tool != ToolId::Shape) {
        const PathEdit::Target t = PathEdit::current(m_doc);
        if (t.valid())
            PathEdit::draw(p, this, t.path, {}, false);
    }

    if (viewOptions().extras || m_tool == ToolId::Ruler || m_tool == ToolId::Count || m_tool == ToolId::Note ||
        m_tool == ToolId::ColorSampler)
        Annotations::draw(p, this, Annotations::load(m_doc), m_tool == ToolId::Ruler);

    if (m_tool == ToolId::Slice || m_tool == ToolId::SliceSelect || (viewOptions().extras && viewOptions().slices))
        SliceSelectTool::draw(p, this);

    if (Tool* tool = const_cast<CanvasView*>(this)->currentTool()) {
        p.save();
        tool->paintOverlay(p);
        p.restore();
    }
    if (m_split) {
        const double dx = std::round(viewport()->width() * m_splitPos) + 0.5;
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(QPen(QColor(0, 0, 0, 160), 3));
        p.drawLine(QPointF(dx, 0), QPointF(dx, viewport()->height()));
        p.setPen(QPen(Qt::white, 1));
        p.drawLine(QPointF(dx, 0), QPointF(dx, viewport()->height()));
        // Handle in the middle, and labels.
        const QPointF h(dx, viewport()->height() / 2.0);
        p.setBrush(QColor(40, 40, 40, 220));
        p.drawEllipse(h, 11, 11);
        p.drawText(QRectF(h.x() - 11, h.y() - 11, 22, 22), Qt::AlignCenter, QString::fromUtf8("\u2194"));
        QFont f = p.font();
        f.setPixelSize(11);
        p.setFont(f);
        auto label = [&](const QString& text, bool leftSide) {
            const QRectF r(leftSide ? dx - 70 : dx + 8, 8, 62, 20);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(30, 30, 30, 200));
            p.drawRoundedRect(r, 4, 4);
            p.setPen(Qt::white);
            p.drawText(r, Qt::AlignCenter, text);
        };
        label("Before", true);
        label("After", false);
    }
    p.setWorldTransform(upright);
    if (m_rotating)
        paintCompass(p);
}

// While turning the canvas: a compass whose needle points to the top of the picture.
void CanvasView::paintCompass(QPainter& p)
{
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    p.translate(viewport()->width() / 2.0, viewport()->height() / 2.0);
    for (int pass = 0; pass < 2; ++pass) {
        const QColor c = pass ? QColor(255, 255, 255, 230) : QColor(0, 0, 0, 130);
        p.setPen(QPen(c, pass ? 1.5 : 4, Qt::SolidLine, Qt::RoundCap));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(QPointF(0, 0), 62, 62);
        p.save();
        p.rotate(m_rotation);
        for (int i = 0; i < 24; ++i) {
            p.drawLine(QPointF(0, -62), QPointF(0, i % 6 ? -57 : -50));
            p.rotate(15);
        }
        QPolygonF needle{QPointF(0, -46), QPointF(-9, 6), QPointF(0, 0), QPointF(9, 6)};
        if (pass) {
            p.setBrush(QColor(0xe5, 0x3b, 0x3b));
            p.setPen(Qt::NoPen);
        }
        p.drawPolygon(needle);
        p.restore();
    }
    const QString t = QString::number(std::round(m_rotation * 10) / 10) + "°";
    QFont f = p.font();
    f.setPixelSize(14);
    f.setBold(true);
    p.setFont(f);
    const QRectF box(-34, 74, 68, 24);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(30, 30, 30, 210));
    p.drawRoundedRect(box, 5, 5);
    p.setPen(Qt::white);
    p.drawText(box, Qt::AlignCenter, t);
    p.restore();
}

bool CanvasView::initialFit()
{
    if (m_hasBeenShown || !m_doc || !isVisible() || viewport()->width() < 50 || viewport()->height() < 50)
        return false;
    m_hasBeenShown = true;
    // Open documents fitted to the window, but never enlarged past 100%.
    m_zoom = std::min(1.0 / viewport()->devicePixelRatioF(), fitZoom());
    updateScrollBars();
    centerOn(sheet().center());
    emit zoomChanged(m_zoom);
    return true;
}

void CanvasView::showEvent(QShowEvent* event)
{
    QAbstractScrollArea::showEvent(event);
    // Wait until the layout has settled so the fit uses the real window size.
    if (!m_hasBeenShown)
        QTimer::singleShot(0, this, [this] { initialFit(); });
}

void CanvasView::resizeEvent(QResizeEvent* event)
{
    QAbstractScrollArea::resizeEvent(event);
    if (m_gpuBox)
        m_gpuBox->setGeometry(viewport()->rect());
    layoutRulers();
    updateScrollBars();
    emit viewChanged();
}

void CanvasView::scrollContentsBy(int, int)
{
    viewport()->update();
    if (viewOptions().rulers) {
        m_hRuler->update();
        m_vRuler->update();
    }
    emit viewChanged();
}

void CanvasView::wheelEvent(QWheelEvent* event)
{
    const Qt::KeyboardModifiers mods = event->modifiers();
    const bool alt = mods & Qt::AltModifier;
    // Qt turns Alt+wheel into a sideways wheel, so read whichever axis moved.
    const int delta = event->angleDelta().y() != 0 ? event->angleDelta().y() : event->angleDelta().x();
    // Alt+wheel zooms. With "Zoom with scroll wheel" the plain wheel zooms and Alt+wheel scrolls instead.
    const bool zoom = Preferences::get().zoomWithWheel ? !alt && !(mods & (Qt::ShiftModifier | Qt::ControlModifier)) : alt;
    if (zoom) {
        const double steps = delta / 120.0;
        if (steps != 0.0)
            setZoom(m_zoom * std::pow(1.1, steps), toFlat(event->position())); // about 5 points a notch near 50%, like the reference app
        event->accept();
        return;
    }
    if (mods & (Qt::ShiftModifier | Qt::ControlModifier)) { // Ctrl or Shift + wheel: scroll sideways
        horizontalScrollBar()->setValue(horizontalScrollBar()->value() - delta);
        event->accept();
        return;
    }
    if (alt) { // Alt+wheel when the plain wheel zooms: scroll up/down
        verticalScrollBar()->setValue(verticalScrollBar()->value() - delta);
        event->accept();
        return;
    }
    if (turned()) { // along the screen, whichever way the canvas is turned
        const QPointF d = viewTransform().inverted().map(QPointF(event->angleDelta())) - viewTransform().inverted().map(QPointF());
        horizontalScrollBar()->setValue(horizontalScrollBar()->value() - int(std::round(d.x())));
        verticalScrollBar()->setValue(verticalScrollBar()->value() - int(std::round(d.y())));
        event->accept();
        return;
    }
    QAbstractScrollArea::wheelEvent(event);
}

void CanvasView::pickColor(const QPointF& viewPos, bool foreground)
{
    const QPointF ip = viewToImage(viewPos);
    const int px = int(std::floor(ip.x())), py = int(std::floor(ip.y()));
    const int radius = m_settings ? m_settings->sampleRadius : 0;
    QColor c;
    const Layer* l = m_doc->activeLayer();
    if (m_settings && m_settings->sampleLayers == 1 && l && !l->isGroup && !l->image.isNull()) {
        // Current Layer: average of the active layer's own pixels.
        double r = 0, g = 0, b = 0, a = 0;
        int n = 0;
        for (int y = py - radius; y <= py + radius; ++y)
            for (int x = px - radius; x <= px + radius; ++x) {
                const QPoint lp(x - l->offset.x(), y - l->offset.y());
                if (!QRect(QPoint(), m_doc->size()).contains(x, y))
                    continue;
                const QRgb p = l->image.rect().contains(lp) ? qUnpremultiply(l->image.pixel(lp)) : 0;
                r += qRed(p); g += qGreen(p); b += qBlue(p); a += qAlpha(p);
                ++n;
            }
        if (n)
            c = QColor(int(r / n), int(g / n), int(b / n), int(a / n));
    } else {
        c = m_doc->sampleColor(px, py, radius);
    }
    if (c.isValid())
        emit colorPicked(c, foreground);
}

void CanvasView::mousePressEvent(QMouseEvent* event)
{
    setFocus();
    if (!m_doc)
        return;

    if (m_split && event->button() == Qt::LeftButton
        && std::abs(toFlat(event->position()).x() - viewport()->width() * m_splitPos) <= 6) {
        m_splitDrag = true;
        return;
    }
    if (event->button() == Qt::MiddleButton
        || (event->button() == Qt::LeftButton && effectiveTool() == ToolId::Hand)) {
        m_panning = true;
        m_lastPanPos = toFlat(event->position()).toPoint();
        updateCursor();
        return;
    }

    if (event->button() != Qt::LeftButton)
        return;

    // Move tool (or Ctrl with any tool) drags guides.
    if (!viewOptions().lockGuides && (m_tool == ToolId::Move || (event->modifiers() & Qt::ControlModifier))) {
        const int g = guideAt(toFlat(event->position()));
        if (g >= 0) {
            m_dragGuide = g;
            return;
        }
    }

    if (Tool* t = currentTool()) {
        if (!m_tabletDown && !facingPress(toFlat(event->position()), event->modifiers(), event->button(), event->buttons()))
            toolPress(t, makeEvent(toFlat(event->position()), event->modifiers(), event->button(), event->buttons(), 1.0));
        return;
    }

    switch (m_tool) {
    case ToolId::RotateView:
        m_rotating = true;
        m_rotateFrom = m_rotation;
        m_rotateAngle = QLineF(QPointF(viewport()->width() / 2.0, viewport()->height() / 2.0), event->position()).angle();
        viewport()->update();
        break;
    case ToolId::Zoom: {
        const bool out = bool(event->modifiers() & Qt::AltModifier) != m_settings->zoomOut;
        setZoom(m_zoom * (out ? 1.0 / 1.5 : 1.5), toFlat(event->position()));
        break;
    }
    case ToolId::Eyedropper:
        m_picking = true;
        pickColor(toFlat(event->position()), !(event->modifiers() & Qt::AltModifier));
        break;
    default:
        break;
    }
}

void CanvasView::mouseMoveEvent(QMouseEvent* event)
{
    if (!m_doc)
        return;
    m_cursorView = toFlat(event->position());
    if (m_rotating) {
        const double now = QLineF(QPointF(viewport()->width() / 2.0, viewport()->height() / 2.0), event->position()).angle();
        double to = m_rotateFrom + m_rotateAngle - now; // (QLineF counts the other way round)
        if (event->modifiers() & Qt::ShiftModifier)
            to = std::round(to / 15) * 15;
        else if (std::fabs(std::remainder(to, 90)) < 1.5)
            to = std::round(to / 90) * 90; // settles on the straight positions
        setRotation(to);
        return;
    }
    if (m_splitDrag) {
        m_splitPos = std::clamp(toFlat(event->position()).x() / std::max(1, viewport()->width()), 0.02, 0.98);
        viewport()->update();
        return;
    }
    if (m_split) {
        const bool near = std::abs(toFlat(event->position()).x() - viewport()->width() * m_splitPos) <= 6;
        if (near)
            viewport()->setCursor(Qt::SplitHCursor);
        else if (viewport()->cursor().shape() == Qt::SplitHCursor)
            updateCursor();
    }
    if (viewOptions().rulers) {
        m_hRuler->update();
        m_vRuler->update();
    }
    if (m_dragGuide >= 0) {
        auto gs = m_doc->guides();
        if (m_dragGuide < int(gs.size())) {
            Guide& g = gs[size_t(m_dragGuide)];
            QPointF ip = viewToImage(toFlat(event->position()));
            // Snap to the grid/edges, but not to the guide itself.
            const double before = g.pos;
            g.pos = -1e9;
            m_doc->setGuides(gs);
            ip = snapPoint(ip);
            g.pos = std::round(g.vertical ? ip.x() : ip.y());
            Q_UNUSED(before);
            m_doc->setGuides(gs);
            emit statusMessage(QString("%1: %2 px").arg(g.vertical ? "X" : "Y").arg(g.pos));
        }
        return;
    }
    if (facingMove(m_cursorView))
        return;
    if (!m_panning && currentTool() && !(currentTool()->isBusy())) {
        const bool overGuide = !viewOptions().lockGuides
            && (m_tool == ToolId::Move || (event->modifiers() & Qt::ControlModifier)) && guideAt(toFlat(event->position())) >= 0;
        if (overGuide) {
            const Guide& g = m_doc->guides()[size_t(guideAt(toFlat(event->position())))];
            viewport()->setCursor(g.vertical ? Qt::SplitHCursor : Qt::SplitVCursor);
        } else if (viewport()->cursor().shape() == Qt::SplitHCursor || viewport()->cursor().shape() == Qt::SplitVCursor) {
            updateCursor();
        }
    }
    if (m_panning) {
        const QPoint pos = toFlat(event->position()).toPoint();
        const QPoint delta = pos - m_lastPanPos;
        m_lastPanPos = pos;
        horizontalScrollBar()->setValue(horizontalScrollBar()->value() - delta.x());
        verticalScrollBar()->setValue(verticalScrollBar()->value() - delta.y());
    } else if (m_picking) {
        pickColor(toFlat(event->position()), !(event->modifiers() & Qt::AltModifier));
    } else if (Tool* t = currentTool(); t && !m_tabletDown) {
        toolMove(t, makeEvent(toFlat(event->position()), event->modifiers(), Qt::NoButton, event->buttons(), 1.0));
    }

    const QPointF ip = viewToImage(toFlat(event->position()));
    const QPoint px(int(std::floor(ip.x())), int(std::floor(ip.y())));
    emit cursorMoved(px, QRect(0, 0, m_doc->width(), m_doc->height()).contains(px));
}

void CanvasView::mouseReleaseEvent(QMouseEvent* event)
{
    if (m_rotating) {
        m_rotating = false;
        viewport()->update();
        return;
    }
    if (m_splitDrag) {
        m_splitDrag = false;
        return;
    }
    if (m_dragGuide >= 0) {
        // Dropping a guide outside the canvas area removes it.
        if (!viewport()->rect().contains(event->position().toPoint())) {
            auto gs = m_doc->guides();
            if (m_dragGuide < int(gs.size()))
                gs.erase(gs.begin() + m_dragGuide);
            m_doc->setGuides(gs);
        }
        m_dragGuide = -1;
        updateCursor();
        return;
    }
    if (facingRelease()) {
        updateCursor();
        return;
    }
    const bool wasPanning = m_panning;
    m_panning = false;
    m_picking = false;
    if (!wasPanning && !m_tabletDown)
        if (Tool* t = currentTool())
            toolRelease(t, makeEvent(toFlat(event->position()), event->modifiers(), event->button(), event->buttons(), 1.0));
    updateCursor();
}

bool CanvasView::viewportEvent(QEvent* event)
{
    if (event->type() == QEvent::CursorChange && m_gpuWin)
        m_gpuWin->setCursor(viewport()->cursor()); // the GPU window is what the mouse is over
    if (event->type() == QEvent::Leave)
        if (Tool* t = currentTool(); t && !t->isBusy()) {
            t->leave();
            viewport()->update();
        }
    // Pen tablets: pass pressure to the tools.
    if (event->type() == QEvent::TabletPress || event->type() == QEvent::TabletMove
        || event->type() == QEvent::TabletRelease) {
        auto* te = static_cast<QTabletEvent*>(event);
        m_lastPen.start();
        Tool* t = currentTool();
        if (!t || m_spaceHeld || m_panning || effectiveTool() == ToolId::Hand) {
            event->ignore(); // let Qt turn it into mouse events
            return false;
        }
        // Pressure response (Preferences > Tools): soft makes light strokes heavier, firm the opposite.
        static const double curves[] = {0.6, 1.0, 1.6};
        const double gamma = curves[std::clamp(Preferences::get().penPressureCurve, 0, 2)];
        const qreal pressure = std::pow(std::clamp<qreal>(te->pressure(), 0.0, 1.0), gamma);
        auto penEvent = [this, te](Qt::MouseButton button, qreal p) {
            ToolEvent e = makeEvent(toFlat(te->position()), te->modifiers(), button, te->buttons(), p);
            e.tiltX = te->xTilt();
            e.tiltY = te->yTilt();
            e.rotation = te->rotation();
            if (turned()) { // the pen leans the way it does over the picture, not over the screen
                const QPointF lean = viewTransform().inverted().map(QPointF(e.tiltX, e.tiltY)) - viewTransform().inverted().map(QPointF());
                e.tiltX = lean.x();
                e.tiltY = lean.y();
                e.rotation = m_flipped ? m_rotation - e.rotation : e.rotation - m_rotation;
            }
            e.wheel = te->tangentialPressure();
            e.fromPen = true;
            return e;
        };
        // Turning the pen over (eraser end) switches to the Eraser tool and back.
        const bool eraserEnd = te->pointerType() == QPointingDevice::PointerType::Eraser;
        if (eraserEnd != m_penEraser && !m_tabletDown) {
            m_penEraser = eraserEnd;
            if (Preferences::get().penEraserSwitch)
                emit penEraserChanged(eraserEnd);
            t = currentTool();
            if (!t) {
                event->ignore();
                return false;
            }
        }
        // Side buttons: let Qt turn them into right/middle clicks (canvas menu, panning).
        if (event->type() == QEvent::TabletPress && te->button() != Qt::LeftButton) {
            if (te->button() == Qt::RightButton && !Preferences::get().penBarrelRightClick) {
                event->accept(); // side button turned off for the canvas menu
                return true;
            }
            event->ignore();
            return false;
        }
        if (event->type() == QEvent::TabletPress && te->button() == Qt::LeftButton) {
            setFocus();
            m_tabletDown = true;
            if (!facingPress(toFlat(te->position()), te->modifiers(), Qt::LeftButton, te->buttons()))
                toolPress(t, penEvent(Qt::LeftButton, pressure));
        } else if (event->type() == QEvent::TabletMove) {
            if (!m_tabletDown && (te->buttons() & (Qt::RightButton | Qt::MiddleButton))) {
                event->ignore();
                return false;
            }
            if (facingMove(toFlat(te->position()))) {
                event->accept();
                return true;
            }
            toolMove(t, penEvent(Qt::NoButton, m_tabletDown ? pressure : 1.0));
            const QPointF ip = viewToImage(toFlat(te->position()));
            const QPoint px(int(std::floor(ip.x())), int(std::floor(ip.y())));
            emit cursorMoved(px, QRect(0, 0, m_doc->width(), m_doc->height()).contains(px));
        } else if (event->type() == QEvent::TabletRelease && m_tabletDown) {
            m_tabletDown = false;
            if (facingRelease()) {
                event->accept();
                return true;
            }
            toolRelease(t, penEvent(Qt::LeftButton, pressure));
        } else if (event->type() == QEvent::TabletRelease) {
            event->ignore();
            return false;
        }
        event->accept();
        return true;
    }
    if (event->type() == QEvent::TouchBegin || event->type() == QEvent::TouchUpdate || event->type() == QEvent::TouchEnd
        || event->type() == QEvent::TouchCancel) {
        if (touch(static_cast<QTouchEvent*>(event))) {
            event->accept();
            return true;
        }
        if (event->type() == QEvent::TouchBegin)
            return false; // Qt sends mouse events instead
    }
    return QAbstractScrollArea::viewportEvent(event);
}

void CanvasView::fingerMouse(QEvent::Type type, const QPointF& pos)
{
    m_fingerLast = pos;
    const bool release = type == QEvent::MouseButtonRelease;
    QMouseEvent me(type, pos, viewport()->mapToGlobal(pos), type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                   release ? Qt::NoButton : Qt::LeftButton, QGuiApplication::keyboardModifiers());
    QCoreApplication::sendEvent(viewport(), &me);
}

bool CanvasView::touch(QTouchEvent* te)
{
    const Prefs& pr = Preferences::get();
    if (!pr.touchGestures || !m_doc || (te->device() && te->device()->type() == QInputDevice::DeviceType::TouchPad))
        return false;
    QVector<QPointF> at;
    for (const QEventPoint& p : te->points())
        if (p.state() != QEventPoint::State::Released)
            at << p.position();
    const QEvent::Type type = te->type();
    if (type == QEvent::TouchBegin) {
        m_finger = Finger::Waiting;
        // A hand resting on the screen while the pen is in use isn't meant for the canvas.
        if (m_tabletDown || (m_lastPen.isValid() && m_lastPen.elapsed() < 500))
            m_finger = Finger::Ignored;
        m_fingerStart = m_fingerLast = at.isEmpty() ? QPointF() : at.first();
        m_fingerTime.start();
        m_fingerCount = 1;
        m_fingerMost = 1;
        m_fingerTravel = 0;
        if (!m_fingerHold) {
            m_fingerHold = new QTimer(this);
            m_fingerHold->setSingleShot(true);
            m_fingerHold->setInterval(650);
            connect(m_fingerHold, &QTimer::timeout, this, [this] {
                Tool* t = currentTool();
                if (m_finger != Finger::Waiting || (t && t->capturesKeyboard()))
                    return;
                m_finger = Finger::Ignored;
                emit canvasMenuRequested(viewport()->mapToGlobal(m_fingerStart).toPoint(), viewToImage(toFlat(m_fingerStart)));
            });
        }
        if (m_finger == Finger::Waiting)
            m_fingerHold->start();
    }
    if (m_finger == Finger::None || m_finger == Finger::Ignored) {
        if (type == QEvent::TouchEnd || type == QEvent::TouchCancel)
            m_finger = Finger::None;
        return true;
    }
    if (at.size() >= 2) {
        m_fingerHold->stop();
        m_fingerMost = std::max(m_fingerMost, int(at.size()));
        if (m_finger == Finger::Working) {
            // The second finger came a moment late: the bit that was painted meanwhile wasn't meant.
            fingerMouse(QEvent::MouseButtonRelease, m_fingerLast);
            if (m_fingerTime.elapsed() < 450 && m_doc->historyIndex() == m_fingerHistory + 1)
                emit undoRequested(false);
        }
        const QPointF center = (at[0] + at[1]) / 2;
        const QLineF line(at[0], at[1]);
        const double dist = std::max(1.0, line.length());
        if (m_finger != Finger::Gesture || m_fingerCount != at.size()) {
            m_finger = Finger::Gesture;
            m_touchTurning = false;
            m_touchTurn = m_rotation;
        } else {
            const QPointF d = toFlat(center) - toFlat(m_touchCenter);
            horizontalScrollBar()->setValue(horizontalScrollBar()->value() - int(std::round(d.x())));
            verticalScrollBar()->setValue(verticalScrollBar()->value() - int(std::round(d.y())));
            const double ratio = dist / m_touchDist;
            m_fingerTravel += QLineF(center, m_touchCenter).length() + std::fabs(dist - m_touchDist);
            if (m_fingerTravel > 16)
                setZoom(m_zoom * ratio, toFlat(center));
            // Turning starts after a clear twist, so zooming alone keeps the canvas straight.
            double turn = std::remainder(m_touchAngle - line.angle(), 360.0);
            if (pr.touchRotate) {
                if (!m_touchTurning) {
                    if (std::fabs(turn) > 9) {
                        m_touchTurning = true;
                        m_touchAngle = line.angle();
                        m_fingerTravel += 100;
                    }
                    turn = 0;
                }
                if (m_touchTurning) {
                    double to = m_touchTurn + turn;
                    if (std::fabs(std::remainder(to, 90)) < 4)
                        to = std::round(to / 90) * 90;
                    setRotation(to);
                }
            }
            m_touchCenter = center;
            m_touchDist = dist;
            m_fingerCount = int(at.size());
            return true;
        }
        m_touchCenter = center;
        m_touchDist = dist;
        m_touchAngle = line.angle();
        m_fingerCount = int(at.size());
        return true;
    }
    const bool ended = type == QEvent::TouchEnd || type == QEvent::TouchCancel;
    if (m_finger == Finger::Gesture) { // until every finger is up
        m_fingerCount = int(at.size());
        if (ended) {
            m_finger = Finger::None;
            if (type == QEvent::TouchEnd && pr.touchUndo && m_fingerTime.elapsed() < 300 && m_fingerTravel < 14 && m_fingerMost <= 3)
                emit undoRequested(m_fingerMost == 3);
        }
        return true;
    }
    const QPointF pos = at.isEmpty() ? (te->points().isEmpty() ? m_fingerLast : te->points().first().position()) : at.first();
    if (m_finger == Finger::Waiting && !ended && QLineF(pos, m_fingerStart).length() > 8) {
        m_fingerHold->stop();
        m_fingerHistory = m_doc->historyIndex();
        if (pr.fingerMoves) {
            m_finger = Finger::Panning;
            m_fingerLast = m_fingerStart;
        } else {
            m_finger = Finger::Working;
            fingerMouse(QEvent::MouseButtonPress, m_fingerStart);
        }
    }
    if (m_finger == Finger::Panning) {
        const QPointF d = toFlat(pos) - toFlat(m_fingerLast);
        horizontalScrollBar()->setValue(horizontalScrollBar()->value() - int(std::round(d.x())));
        verticalScrollBar()->setValue(verticalScrollBar()->value() - int(std::round(d.y())));
        m_fingerLast = pos;
    } else if (m_finger == Finger::Working && type == QEvent::TouchUpdate) {
        fingerMouse(QEvent::MouseMove, pos);
    }
    if (ended) {
        m_fingerHold->stop();
        const Finger was = m_finger;
        m_finger = Finger::None;
        if (was == Finger::Working) {
            fingerMouse(QEvent::MouseButtonRelease, pos);
        } else if (was == Finger::Waiting && type == QEvent::TouchEnd && !pr.fingerMoves) { // a tap is a click
            fingerMouse(QEvent::MouseButtonPress, m_fingerStart);
            fingerMouse(QEvent::MouseButtonRelease, m_fingerStart);
        }
    }
    return true;
}

void CanvasView::contextMenuEvent(QContextMenuEvent* event)
{
    Tool* t = currentTool();
    if ((t && t->capturesKeyboard()) || m_tabletDown || !m_doc)
        return;
    emit canvasMenuRequested(event->globalPos(), viewToImage(toFlat(viewport()->mapFrom(this, event->pos()))));
    event->accept();
}

void CanvasView::keyPressEvent(QKeyEvent* event)
{
    if (event->key() == Qt::Key_Alt)
        viewport()->update(); // tools draw Alt-specific cursors (clone source target)
    if (Tool* t = currentTool(); t && t->capturesKeyboard()) {
        t->key(event);
        return;
    }
    if (event->key() == Qt::Key_Space && !event->isAutoRepeat()) {
        if (Tool* t = currentTool(); t && t->isBusy())
            return; // don't switch to panning in the middle of a stroke
        m_spaceHeld = true;
        updateCursor();
        return;
    }
    if (Tool* t = currentTool(); t && t->key(event))
        return;
    if (event->key() == Qt::Key_Escape && m_tool == ToolId::RotateView && m_rotation != 0) {
        resetRotation();
        return;
    }
    QAbstractScrollArea::keyPressEvent(event);
}

void CanvasView::keyReleaseEvent(QKeyEvent* event)
{
    if (event->key() == Qt::Key_Alt)
        viewport()->update();
    if (event->key() == Qt::Key_Space && !event->isAutoRepeat()) {
        m_spaceHeld = false;
        updateCursor();
        return;
    }
    QAbstractScrollArea::keyReleaseEvent(event);
}

void CanvasView::leaveEvent(QEvent* event)
{
    emit cursorLeft();
    QAbstractScrollArea::leaveEvent(event);
}

void CanvasView::focusOutEvent(QFocusEvent* event)
{
    m_spaceHeld = false;
    updateCursor();
    QAbstractScrollArea::focusOutEvent(event);
}

void CanvasView::setSplitView(bool on)
{
    m_split = on;
    if (!on) {
        m_before = QImage();
        m_beforeKey = nullptr;
    }
    viewport()->update();
}

const QImage& CanvasView::beforeImage()
{
    const Document::HistoryEntry* e = m_doc ? m_doc->stateAt(m_doc->historySource(), m_doc->historySourceSnapshot()) : nullptr;
    if (!e || !e->root) {
        m_before = QImage();
        m_beforeKey = nullptr;
        return m_before;
    }
    if (m_beforeKey != e->root.get()) {
        m_before = Compositor::render(*e->root, e->size);
        m_beforeKey = e->root.get();
    }
    return m_before;
}
