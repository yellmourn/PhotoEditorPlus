#pragma once

#include "Tools.h"

#include <QAbstractScrollArea>
#include <QPointer>

class Document;

// Shows one document on a grey pasteboard with zoom, scroll and pan.
class CanvasView : public QAbstractScrollArea
{
    Q_OBJECT
public:
    explicit CanvasView(Document* doc, QWidget* parent = nullptr);

    Document* document() const { return m_doc; }

    double zoom() const { return m_zoom; }
    void setZoom(double zoom, const QPointF& anchorViewPos);
    void setZoomCentered(double zoom);
    void zoomIn();
    void zoomOut();
    void fitOnScreen();
    void fillScreen();
    void actualPixels();

    void setTool(ToolId tool);
    void setEyedropperRadius(int radius) { m_sampleRadius = radius; }
    void setPixelGridVisible(bool visible);

    // Area of the image (in image pixels) currently visible.
    QRectF visibleImageRect() const;
    void centerOn(const QPointF& imagePos);

    QPointF viewToImage(const QPointF& viewPos) const;
    QPointF imageToView(const QPointF& imagePos) const;

    static double minZoom() { return 0.01; }
    static double maxZoom() { return 64.0; }

signals:
    void zoomChanged(double zoom);
    void viewChanged();
    void cursorMoved(const QPoint& imagePos, bool insideImage);
    void cursorLeft();
    void colorPicked(const QColor& color, bool foreground);

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void scrollContentsBy(int dx, int dy) override;
    void wheelEvent(QWheelEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void keyReleaseEvent(QKeyEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;

private:
    QPointF origin() const;
    QSizeF scaledSize() const;
    void updateScrollBars();
    void updateCursor();
    ToolId effectiveTool() const;
    double fitZoom() const;
    bool initialFit();
    void pickColor(const QPointF& viewPos, bool foreground);

    QPointer<Document> m_doc;
    double m_zoom = 1.0;
    ToolId m_tool = ToolId::Hand;
    int m_sampleRadius = 0;
    bool m_pixelGrid = true;

    bool m_spaceHeld = false;
    bool m_panning = false;
    bool m_picking = false;
    QPoint m_lastPanPos;
    bool m_hasBeenShown = false;
};
