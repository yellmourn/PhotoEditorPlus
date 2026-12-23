#include "NavigatorPanel.h"
#include "CanvasView.h"
#include "Document.h"
#include "QuickThumb.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QSlider>
#include <QTimer>
#include <QVBoxLayout>

#include <cmath>

NavigatorThumbnail::NavigatorThumbnail(QWidget* parent)
    : QWidget(parent)
{
    setMinimumHeight(140);
    setCursor(Qt::PointingHandCursor);
    m_timer = new QTimer(this);
    m_timer->setSingleShot(true);
    m_timer->setInterval(150);
    connect(m_timer, &QTimer::timeout, this, &NavigatorThumbnail::refresh);
}

void NavigatorThumbnail::refreshSoon()
{
    if (!isVisible()) {
        m_stale = true; // done when the panel is shown again
        return;
    }
    if (!m_timer->isActive())
        m_timer->start();
}

void NavigatorThumbnail::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    if (m_stale)
        refresh();
}

void NavigatorThumbnail::setView(CanvasView* view)
{
    m_view = view;
    refresh();
}

void NavigatorThumbnail::refresh()
{
    m_stale = false;
    m_timer->stop();
    m_thumb = QImage();
    if (m_view && m_view->document() && width() > 16 && height() > 16) {
        const QImage& img = m_view->document()->image();
        const QSize box = QSize(width() - 8, height() - 8) * devicePixelRatioF();
        m_thumb = quickThumb(img, img.size().scaled(box, Qt::KeepAspectRatio).expandedTo(QSize(1, 1)));
        m_thumb.setDevicePixelRatio(devicePixelRatioF());
    }
    update();
}

QRectF NavigatorThumbnail::thumbRect() const
{
    const QSizeF s = m_thumb.deviceIndependentSize();
    return QRectF((width() - s.width()) / 2.0, (height() - s.height()) / 2.0, s.width(), s.height());
}

void NavigatorThumbnail::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.fillRect(rect(), QColor(0x26, 0x26, 0x26));
    if (m_thumb.isNull() || !m_view)
        return;
    const QRectF tr = thumbRect();
    p.drawImage(tr.topLeft(), m_thumb);

    const QSize docSize = m_view->document()->size();
    const QRectF vis = m_view->visibleImageRect();
    const double sx = tr.width() / docSize.width();
    const double sy = tr.height() / docSize.height();
    const QRectF box(tr.left() + vis.left() * sx, tr.top() + vis.top() * sy, vis.width() * sx, vis.height() * sy);
    p.setPen(QPen(QColor(0xff, 0x33, 0x33), 2));
    p.setBrush(Qt::NoBrush);
    p.drawRect(box.adjusted(1, 1, -1, -1));
}

void NavigatorThumbnail::moveTo(const QPointF& pos)
{
    if (!m_view || m_thumb.isNull())
        return;
    const QRectF tr = thumbRect();
    const QSize docSize = m_view->document()->size();
    const QPointF imagePos((pos.x() - tr.left()) / tr.width() * docSize.width(),
                           (pos.y() - tr.top()) / tr.height() * docSize.height());
    m_view->centerOn(imagePos);
}

void NavigatorThumbnail::mousePressEvent(QMouseEvent* e) { moveTo(e->position()); }
void NavigatorThumbnail::mouseMoveEvent(QMouseEvent* e)
{
    if (e->buttons() & Qt::LeftButton)
        moveTo(e->position());
}
void NavigatorThumbnail::resizeEvent(QResizeEvent*) { refresh(); }

NavigatorPanel::NavigatorPanel(QWidget* parent)
    : QWidget(parent)
{
    m_thumb = new NavigatorThumbnail(this);
    m_slider = new QSlider(Qt::Horizontal, this);
    // Slider works on a log scale so it feels even from 1% to 6400%.
    m_slider->setRange(0, 1000);
    m_zoomLabel = new QLabel("—", this);
    m_zoomLabel->setFixedWidth(56);

    auto* row = new QHBoxLayout;
    row->addWidget(m_zoomLabel);
    row->addWidget(m_slider);

    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(6, 6, 6, 6);
    lay->addWidget(m_thumb, 1);
    lay->addLayout(row);

    connect(m_slider, &QSlider::valueChanged, this, [this](int v) {
        if (m_updating || !m_view)
            return;
        const double lo = std::log(CanvasView::minZoom()), hi = std::log(CanvasView::maxZoom());
        m_view->setScreenZoom(std::exp(lo + (hi - lo) * v / 1000.0));
    });
    setView(nullptr);
}

void NavigatorPanel::setView(CanvasView* view)
{
    for (const auto& c : m_connections)
        disconnect(c);
    m_connections.clear();
    m_view = view;
    m_thumb->setView(view);
    m_slider->setEnabled(view != nullptr);
    if (view) {
        m_connections << connect(view, &CanvasView::viewChanged, m_thumb, qOverload<>(&QWidget::update));
        m_connections << connect(view, &CanvasView::zoomChanged, this, &NavigatorPanel::syncZoom);
        m_connections << connect(view->document(), &Document::imageChanged, m_thumb, &NavigatorThumbnail::refreshSoon);
    }
    syncZoom();
}

void NavigatorPanel::syncZoom()
{
    if (!m_view) {
        m_zoomLabel->setText("—");
        return;
    }
    m_updating = true;
    const double lo = std::log(CanvasView::minZoom()), hi = std::log(CanvasView::maxZoom());
    m_slider->setValue(int(std::round((std::log(m_view->screenZoom()) - lo) / (hi - lo) * 1000.0)));
    m_updating = false;
    m_zoomLabel->setText(QString::number(m_view->screenZoom() * 100.0, 'f', m_view->screenZoom() < 0.1 ? 1 : 0) + "%");
}
