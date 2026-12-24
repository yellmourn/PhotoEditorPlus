#pragma once

#include <QColor>
#include <QImage>
#include <QPixmap>
#include <QWidget>

#include <functional>
#include <vector>

// A zoomable picture with a mask over it, for the selection windows (Select and Mask, Focus Area,
// Content-Aware Fill, Find Distractions, Sky Replacement). Wheel or Ctrl +/- zooms, Space or the middle
// button drags the picture; everything else goes to whoever owns the canvas as strokes in picture
// coordinates.
class MaskCanvas : public QWidget
{
    Q_OBJECT
public:
    enum View { Onion, Ants, Overlay, OnBlack, OnWhite, BlackWhite, OnLayers, Picture };
    explicit MaskCanvas(QWidget* parent = nullptr);

    void setPicture(const QImage& img);
    const QImage& picture() const { return m_levels.empty() ? m_none : m_levels.front(); }
    void setMask(const QImage& mask);               // Grayscale8, same size (null = none)
    void setBackdrop(const QImage& img); // for OnLayers
    void setView(View v) { m_view = v; update(); }
    View view() const { return m_view; }
    void setStrength(double v) { m_strength = v; update(); } // onion / overlay strength, 0..1
    void setOverlayColor(const QColor& c, bool showsSelected = false) { m_overlay = c; m_overlaySelected = showsSelected; update(); }

    double zoom() const { return m_zoom; }
    void setZoom(double z, QPointF about = QPointF(-1, -1)); // about: widget position that stays put
    void fit();
    void pan(QPointF widgetPixels);                 // moves the view by that much
    void setPanMode(bool on);                       // Hand tool: a plain drag moves the picture
    void setZoomMode(bool on);                      // Zoom tool: a click zooms (Alt = out)

    void setBrush(double diameter);                 // round cursor in picture pixels, 0 = none
    double brush() const { return m_brush; }
    void setBrushSign(int s) { m_sign = s; update(); } // draws + or - in the brush
    void setPainter(std::function<void(QPainter&)> f) { m_extra = std::move(f); } // drawn on top (widget coords)

    QPointF toPicture(QPointF widget) const;
    QPointF toWidget(QPointF picture) const;

signals:
    void pressed(QPointF at, Qt::KeyboardModifiers mods);
    void dragged(QPointF at);
    void released(QPointF at);
    void hovered(QPointF at);
    void left();
    void zoomChanged(double z);

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void wheelEvent(QWheelEvent* e) override;
    void leaveEvent(QEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    void timerEvent(QTimerEvent*) override;
    bool eventFilter(QObject* o, QEvent* e) override;

private:
    double fitZoom() const;
    void clampCentre();
    void updateCursor();

    QImage m_none;
    std::vector<QImage> m_levels, m_maskLevels, m_backLevels; // full size, then halves
    View m_view = Overlay;
    double m_strength = 0.5;
    QColor m_overlay{255, 0, 0};
    bool m_overlaySelected = false;
    double m_zoom = 1;
    bool m_fitted = true;
    QPointF m_centre;               // picture point in the middle of the widget
    double m_brush = 0;
    int m_sign = 0;
    bool m_pan = false, m_zoomTool = false, m_space = false;
    bool m_panning = false, m_stroking = false;
    QPointF m_last, m_hover{-1e9, -1e9};
    int m_ants = 0, m_timer = 0;
    std::function<void(QPainter&)> m_extra;
};
