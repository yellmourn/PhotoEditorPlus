#include "CanvasView.h"
#include "Document.h"
#include "ToolSettings.h"
#include "tools/PaintTool.h"
#include "tools/RetouchTools.h"
#include "tools/TransformTool.h"
#include "tools/CropTool.h"
#include "tools/FillTools.h"
#include "tools/MoveTool.h"
#include "tools/SelectionTools.h"
#include "tools/Tool.h"

#include <QApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmapCache>
#include <QScrollBar>
#include <QTabletEvent>
#include <QTimer>
#include <QWheelEvent>
#include <QtMath>

#include <algorithm>
#include <cmath>

namespace {
constexpr int kMargin = 120;                 // pasteboard around the image when zoomed in
const QColor kPasteboard(0x28, 0x28, 0x28);

const std::vector<double>& zoomSteps()
{
    static const std::vector<double> steps = {
        0.01, 0.015, 0.02, 0.03, 0.04, 0.05, 0.0625, 0.0833, 0.125, 0.1667, 0.25, 0.3333,
        0.5, 0.6667, 1.0, 1.5, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 12.0, 16.0, 24.0, 32.0, 64.0};
    return steps;
}

QPixmap checkerTile()
{
    QPixmap tile;
    if (!QPixmapCache::find("pep_checker", &tile)) {
        tile = QPixmap(16, 16);
        tile.fill(Qt::white);
        QPainter p(&tile);
        const QColor grey(0xcc, 0xcc, 0xcc);
        p.fillRect(0, 0, 8, 8, grey);
        p.fillRect(8, 8, 8, 8, grey);
        p.end();
        QPixmapCache::insert("pep_checker", tile);
    }
    return tile;
}
} // namespace

CanvasView::CanvasView(Document* doc, ToolSettings* settings, QWidget* parent)
    : QAbstractScrollArea(parent)
    , m_doc(doc)
    , m_settings(settings)
{
    setFrameShape(QFrame::NoFrame);
    viewport()->setMouseTracking(true);
    viewport()->setAttribute(Qt::WA_OpaquePaintEvent);
    setFocusPolicy(Qt::StrongFocus);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    connect(doc, &Document::imageChanged, viewport(), qOverload<>(&QWidget::update));
    connect(doc, &Document::selectionChanged, this, &CanvasView::rebuildSelectionPath);
    connect(doc, &Document::selectionPixelsChanged, this, [this](const QRect& r) {
        updateQuickMaskOverlay(r);
        viewport()->update();
    });
    connect(doc, &Document::sizeChanged, this, [this] {
        updateScrollBars();
        viewport()->update();
        emit viewChanged();
    });
    viewport()->setAttribute(Qt::WA_TabletTracking);
    m_antsTimer = new QTimer(this);
    m_antsTimer->setInterval(160);
    connect(m_antsTimer, &QTimer::timeout, this, [this] {
        m_antsOffset = (m_antsOffset + 1) % 8;
        viewport()->update();
    });
    rebuildSelectionPath();
    updateCursor();
}

CanvasView::~CanvasView() = default;

bool CanvasView::isViewTool(ToolId id) const
{
    return id == ToolId::Hand || id == ToolId::Zoom || id == ToolId::Eyedropper || id == ToolId::Type;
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
    case ToolId::Patch: t = std::make_unique<PatchTool>(this, m_settings); break;
    case ToolId::PaintBucket: t = std::make_unique<BucketTool>(this, m_settings); break;
    case ToolId::Gradient: t = std::make_unique<GradientTool>(this, m_settings); break;
    case ToolId::Transform: t = std::make_unique<TransformTool>(this, m_settings); break;
    case ToolId::PolyLasso: t = std::make_unique<PolygonLassoTool>(this, m_settings, false); break;
    case ToolId::MagneticLasso: t = std::make_unique<PolygonLassoTool>(this, m_settings, true); break;
    case ToolId::MagicWand: t = std::make_unique<MagicWandTool>(this, m_settings); break;
    case ToolId::QuickSelect: t = std::make_unique<QuickSelectTool>(this, m_settings); break;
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
        m_antsTimer->stop();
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
        m_antsTimer->start();
    } else {
        m_antsTimer->stop();
    }
    viewport()->update();
}

QSizeF CanvasView::scaledSize() const
{
    if (!m_doc)
        return {};
    return QSizeF(m_doc->width() * m_zoom, m_doc->height() * m_zoom);
}

QPointF CanvasView::origin() const
{
    const QSizeF s = scaledSize();
    const QSize vp = viewport()->size();
    double x, y;
    if (s.width() <= vp.width())
        x = (vp.width() - s.width()) / 2.0;
    else
        x = kMargin - horizontalScrollBar()->value();
    if (s.height() <= vp.height())
        y = (vp.height() - s.height()) / 2.0;
    else
        y = kMargin - verticalScrollBar()->value();
    return QPointF(std::round(x), std::round(y));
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
    const QSizeF s = scaledSize();
    const QSize vp = viewport()->size();
    const int contentW = int(std::ceil(s.width())) + 2 * kMargin;
    const int contentH = int(std::ceil(s.height())) + 2 * kMargin;

    horizontalScrollBar()->setRange(0, s.width() <= vp.width() ? 0 : std::max(0, contentW - vp.width()));
    horizontalScrollBar()->setPageStep(vp.width());
    horizontalScrollBar()->setSingleStep(std::max(1, vp.width() / 20));
    verticalScrollBar()->setRange(0, s.height() <= vp.height() ? 0 : std::max(0, contentH - vp.height()));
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
    horizontalScrollBar()->setValue(int(std::round(kMargin - desiredOrigin.x())));
    verticalScrollBar()->setValue(int(std::round(kMargin - desiredOrigin.y())));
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
        if (s > m_zoom * 1.001) {
            setZoomCentered(s);
            return;
        }
}

void CanvasView::zoomOut()
{
    const auto& steps = zoomSteps();
    for (auto it = steps.rbegin(); it != steps.rend(); ++it)
        if (*it < m_zoom * 0.999) {
            setZoomCentered(*it);
            return;
        }
}

double CanvasView::fitZoom() const
{
    if (!m_doc || m_doc->width() == 0 || m_doc->height() == 0)
        return 1.0;
    const QSize vp = viewport()->size();
    const double zx = (vp.width() - 40) / double(m_doc->width());
    const double zy = (vp.height() - 40) / double(m_doc->height());
    return std::clamp(std::min(zx, zy), minZoom(), maxZoom());
}

void CanvasView::fitOnScreen()
{
    setZoomCentered(fitZoom());
    centerOn(QPointF(m_doc->width() / 2.0, m_doc->height() / 2.0));
}

void CanvasView::fillScreen()
{
    const QSize vp = viewport()->size();
    const double z = std::max(vp.width() / double(m_doc->width()), vp.height() / double(m_doc->height()));
    setZoomCentered(std::clamp(z, minZoom(), maxZoom()));
    centerOn(QPointF(m_doc->width() / 2.0, m_doc->height() / 2.0));
}

void CanvasView::actualPixels()
{
    setZoomCentered(1.0);
}

void CanvasView::centerOn(const QPointF& imagePos)
{
    const QPointF desiredOrigin = QPointF(viewport()->width() / 2.0, viewport()->height() / 2.0) - imagePos * m_zoom;
    horizontalScrollBar()->setValue(int(std::round(kMargin - desiredOrigin.x())));
    verticalScrollBar()->setValue(int(std::round(kMargin - desiredOrigin.y())));
    viewport()->update();
    emit viewChanged();
}

QRectF CanvasView::visibleImageRect() const
{
    if (!m_doc)
        return {};
    const QRectF r(viewToImage(QPointF(0, 0)), viewToImage(QPointF(viewport()->width(), viewport()->height())));
    return r.intersected(QRectF(0, 0, m_doc->width(), m_doc->height()));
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

void CanvasView::updateCursor()
{
    switch (effectiveTool()) {
    case ToolId::Hand:
        viewport()->setCursor(m_panning ? Qt::ClosedHandCursor : Qt::OpenHandCursor);
        break;
    case ToolId::Zoom:
    case ToolId::Eyedropper:
        viewport()->setCursor(Qt::CrossCursor);
        break;
    default:
        if (Tool* t = const_cast<CanvasView*>(this)->currentTool())
            viewport()->setCursor(t->hidesCursor() ? QCursor(Qt::BlankCursor) : t->cursor());
        else
            viewport()->setCursor(Qt::ArrowCursor);
        break;
    }
}

void CanvasView::paintEvent(QPaintEvent* event)
{
    QPainter p(viewport());
    p.fillRect(event->rect(), kPasteboard);
    if (!m_doc)
        return;

    const QPointF o = origin();
    const QRectF imgRect(o, scaledSize());
    const QRectF target = imgRect.intersected(QRectF(event->rect()));

    // Soft drop shadow around the canvas edge.
    p.fillRect(imgRect.translated(2, 2), QColor(0, 0, 0, 90));

    if (!target.isEmpty()) {
        if (m_doc->hasAlpha())
            p.fillRect(target, QBrush(checkerTile()));

        // Only draw the part of the image that is on screen.
        const QRectF src((target.topLeft() - o) / m_zoom, target.size() / m_zoom);
        p.setRenderHint(QPainter::SmoothPixmapTransform, m_zoom < 1.0);
        p.drawImage(target, m_doc->image(), src);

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

    if (!m_quickMaskOverlay.isNull() && !target.isEmpty()) {
        const QRectF src((target.topLeft() - o) / m_zoom, target.size() / m_zoom);
        p.drawImage(target, m_quickMaskOverlay, src);
    }

    // Marching ants around the selection.
    if (!m_selectionPath.isEmpty()) {
        QTransform t;
        t.translate(o.x(), o.y());
        t.scale(m_zoom, m_zoom);
        const QPainterPath vp = t.map(m_selectionPath);
        p.setRenderHint(QPainter::Antialiasing, false);
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(Qt::white, 1));
        p.drawPath(vp);
        QPen dash(Qt::black, 1, Qt::CustomDashLine);
        dash.setDashPattern({4, 4});
        dash.setDashOffset(m_antsOffset);
        p.setPen(dash);
        p.drawPath(vp);
    }

    if (Tool* tool = const_cast<CanvasView*>(this)->currentTool()) {
        p.save();
        tool->paintOverlay(p);
        p.restore();
    }
}

bool CanvasView::initialFit()
{
    if (m_hasBeenShown || !m_doc || !isVisible() || viewport()->width() < 50 || viewport()->height() < 50)
        return false;
    m_hasBeenShown = true;
    // Open documents fitted to the window, but never enlarged past 100%.
    m_zoom = std::min(1.0, fitZoom());
    updateScrollBars();
    centerOn(QPointF(m_doc->width() / 2.0, m_doc->height() / 2.0));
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
    updateScrollBars();
    emit viewChanged();
}

void CanvasView::scrollContentsBy(int, int)
{
    viewport()->update();
    emit viewChanged();
}

void CanvasView::wheelEvent(QWheelEvent* event)
{
    const bool zoomModifier = event->modifiers() & (Qt::ControlModifier | Qt::AltModifier);
    if (zoomModifier) {
        const double steps = event->angleDelta().y() / 120.0;
        if (steps != 0.0)
            setZoom(m_zoom * std::pow(1.2, steps), event->position());
        event->accept();
        return;
    }
    if (event->modifiers() & Qt::ShiftModifier) {
        const int delta = event->angleDelta().y() != 0 ? event->angleDelta().y() : event->angleDelta().x();
        horizontalScrollBar()->setValue(horizontalScrollBar()->value() - delta);
        event->accept();
        return;
    }
    QAbstractScrollArea::wheelEvent(event);
}

void CanvasView::pickColor(const QPointF& viewPos, bool foreground)
{
    const QPointF ip = viewToImage(viewPos);
    const QColor c = m_doc->sampleColor(int(std::floor(ip.x())), int(std::floor(ip.y())), m_settings ? m_settings->sampleRadius : 0);
    if (c.isValid())
        emit colorPicked(c, foreground);
}

void CanvasView::mousePressEvent(QMouseEvent* event)
{
    setFocus();
    if (!m_doc)
        return;

    if (event->button() == Qt::MiddleButton
        || (event->button() == Qt::LeftButton && effectiveTool() == ToolId::Hand)) {
        m_panning = true;
        m_lastPanPos = event->position().toPoint();
        updateCursor();
        return;
    }

    if (event->button() != Qt::LeftButton)
        return;

    if (Tool* t = currentTool()) {
        if (!m_tabletDown)
            t->press(makeEvent(event->position(), event->modifiers(), event->button(), event->buttons(), 1.0));
        return;
    }

    switch (m_tool) {
    case ToolId::Zoom: {
        const bool out = event->modifiers() & Qt::AltModifier;
        setZoom(m_zoom * (out ? 1.0 / 1.5 : 1.5), event->position());
        break;
    }
    case ToolId::Eyedropper:
        m_picking = true;
        pickColor(event->position(), !(event->modifiers() & Qt::AltModifier));
        break;
    default:
        break;
    }
}

void CanvasView::mouseMoveEvent(QMouseEvent* event)
{
    if (!m_doc)
        return;
    if (m_panning) {
        const QPoint pos = event->position().toPoint();
        const QPoint delta = pos - m_lastPanPos;
        m_lastPanPos = pos;
        horizontalScrollBar()->setValue(horizontalScrollBar()->value() - delta.x());
        verticalScrollBar()->setValue(verticalScrollBar()->value() - delta.y());
    } else if (m_picking) {
        pickColor(event->position(), !(event->modifiers() & Qt::AltModifier));
    } else if (Tool* t = currentTool(); t && !m_tabletDown) {
        t->move(makeEvent(event->position(), event->modifiers(), Qt::NoButton, event->buttons(), 1.0));
    }

    const QPointF ip = viewToImage(event->position());
    const QPoint px(int(std::floor(ip.x())), int(std::floor(ip.y())));
    emit cursorMoved(px, QRect(0, 0, m_doc->width(), m_doc->height()).contains(px));
}

void CanvasView::mouseReleaseEvent(QMouseEvent* event)
{
    const bool wasPanning = m_panning;
    m_panning = false;
    m_picking = false;
    if (!wasPanning && !m_tabletDown)
        if (Tool* t = currentTool())
            t->release(makeEvent(event->position(), event->modifiers(), event->button(), event->buttons(), 1.0));
    updateCursor();
}

bool CanvasView::viewportEvent(QEvent* event)
{
    // Pen tablets: pass pressure to the tools.
    if (event->type() == QEvent::TabletPress || event->type() == QEvent::TabletMove
        || event->type() == QEvent::TabletRelease) {
        auto* te = static_cast<QTabletEvent*>(event);
        Tool* t = currentTool();
        if (!t || m_spaceHeld || m_panning || effectiveTool() == ToolId::Hand) {
            event->ignore(); // let Qt turn it into mouse events
            return false;
        }
        const qreal pressure = std::clamp<qreal>(te->pressure(), 0.0, 1.0);
        if (event->type() == QEvent::TabletPress && te->button() == Qt::LeftButton) {
            setFocus();
            m_tabletDown = true;
            t->press(makeEvent(te->position(), te->modifiers(), Qt::LeftButton, te->buttons(), pressure));
        } else if (event->type() == QEvent::TabletMove) {
            t->move(makeEvent(te->position(), te->modifiers(), Qt::NoButton, te->buttons(), m_tabletDown ? pressure : 1.0));
            const QPointF ip = viewToImage(te->position());
            const QPoint px(int(std::floor(ip.x())), int(std::floor(ip.y())));
            emit cursorMoved(px, QRect(0, 0, m_doc->width(), m_doc->height()).contains(px));
        } else if (event->type() == QEvent::TabletRelease && m_tabletDown) {
            m_tabletDown = false;
            t->release(makeEvent(te->position(), te->modifiers(), Qt::LeftButton, te->buttons(), pressure));
        }
        event->accept();
        return true;
    }
    return QAbstractScrollArea::viewportEvent(event);
}

void CanvasView::keyPressEvent(QKeyEvent* event)
{
    if (event->key() == Qt::Key_Space && !event->isAutoRepeat()) {
        if (Tool* t = currentTool(); t && t->isBusy())
            return; // don't switch to panning in the middle of a stroke
        m_spaceHeld = true;
        updateCursor();
        return;
    }
    if (Tool* t = currentTool(); t && t->key(event))
        return;
    QAbstractScrollArea::keyPressEvent(event);
}

void CanvasView::keyReleaseEvent(QKeyEvent* event)
{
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
