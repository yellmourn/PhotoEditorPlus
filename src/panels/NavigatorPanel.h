#pragma once

#include <QPointer>
#include <QWidget>

class CanvasView;
class QSlider;
class QLabel;

class NavigatorThumbnail : public QWidget
{
    Q_OBJECT
public:
    explicit NavigatorThumbnail(QWidget* parent = nullptr);
    void setView(CanvasView* view);
    void refresh();
    void refreshSoon(); // after a short pause: brush strokes change the image many times a second

protected:
    void paintEvent(QPaintEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    QRectF thumbRect() const;
    void moveTo(const QPointF& pos);

    QPointer<CanvasView> m_view;
    QImage m_thumb;
    class QTimer* m_timer = nullptr;
    bool m_stale = false;
};

// Small overview of the whole image with a red box showing the visible area.
class NavigatorPanel : public QWidget
{
    Q_OBJECT
public:
    explicit NavigatorPanel(QWidget* parent = nullptr);
    void setView(CanvasView* view);

private:
    void syncZoom();

    QPointer<CanvasView> m_view;
    NavigatorThumbnail* m_thumb = nullptr;
    QSlider* m_slider = nullptr;
    QLabel* m_zoomLabel = nullptr;
    QList<QMetaObject::Connection> m_connections;
    bool m_updating = false;
};
