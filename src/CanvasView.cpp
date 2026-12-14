#include "CanvasView.h"
#include "Document.h"

#include <QApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmapCache>
#include <QScrollBar>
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

CanvasView::CanvasView(Document* doc, QWidget* parent)
    : QAbstractScrollArea(parent)
    , m_doc(doc)
{
    setFrameShape(QFrame::NoFrame);
    viewport()->setMouseTracking(true);
    viewport()->setAttribute(Qt::WA_OpaquePaintEvent);
    setFocusPolicy(Qt::StrongFocus);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    connect(doc, &Document::imageChanged, viewport(), qOverload<>(&QWidget::update));
    updateCursor();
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
    m_tool = tool;
    updateCursor();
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
    const QColor c = m_doc->sampleColor(int(std::floor(ip.x())), int(std::floor(ip.y())), m_sampleRadius);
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
    }

    const QPointF ip = viewToImage(event->position());
    const QPoint px(int(std::floor(ip.x())), int(std::floor(ip.y())));
    emit cursorMoved(px, QRect(0, 0, m_doc->width(), m_doc->height()).contains(px));
}

void CanvasView::mouseReleaseEvent(QMouseEvent*)
{
    m_panning = false;
    m_picking = false;
    updateCursor();
}

void CanvasView::keyPressEvent(QKeyEvent* event)
{
    if (event->key() == Qt::Key_Space && !event->isAutoRepeat()) {
        m_spaceHeld = true;
        updateCursor();
        return;
    }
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
