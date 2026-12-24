#pragma once

#include "Panorama360.h"
#include "StarStack.h"

#include <QDialog>

#include <functional>

class MaskCanvas;
class QCheckBox;
class QComboBox;
class QLabel;
class QListWidget;
class QPushButton;
class QSlider;
class QTimer;

// File > Automate > Stack Night Sky Photos.
class StarStackDialog : public QDialog
{
    Q_OBJECT
public:
    explicit StarStackDialog(QWidget* parent = nullptr);
    void addPhotos(const QStringList& files);
    bool stackNow();                                    // the Stack button
    // After Accepted: the finished pictures at full depth.
    QImage sky() const { return m_sky; }
    QImage ground() const { return m_ground; }          // null = there is only sky
    QImage groundMask() const { return m_result.groundMask; }
    bool trails() const;

private:
    void refresh();
    void preview();
    void finishAndClose();
    StarStack::Finish finishing() const;

    QListWidget *m_lights, *m_darks;
    QComboBox* m_mode;
    QCheckBox* m_keepGround;
    QPushButton *m_stack, *m_open;
    QSlider *m_glow, *m_brighten, *m_saturation;
    QLabel* m_state;
    MaskCanvas* m_canvas;
    QTimer* m_timer;
    StarStack::Result m_result;
    StarStack::Frame m_smallSky, m_smallGround;         // for the preview
    QImage m_smallMask;
    QImage m_sky, m_ground;
};

// The picture of a 360-degree photo that can be dragged around.
class PanoramaView : public QWidget
{
    Q_OBJECT
public:
    explicit PanoramaView(QWidget* parent = nullptr);
    void setPicture(const QImage& img);
    const Panorama360::View& view() const { return m_view; }
    void setView(const Panorama360::View& v);

signals:
    void viewChanged();

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void wheelEvent(QWheelEvent* e) override;
    void keyPressEvent(QKeyEvent* e) override;
    void resizeEvent(QResizeEvent*) override { m_shown = QImage(); }

private:
    QImage m_full, m_small, m_shown;
    Panorama360::View m_view;
    QPointF m_last;
    QTimer* m_sharpen;
    bool m_moving = false, m_drag = false;
};

// View > 360° Photo.
class PanoramaDialog : public QDialog
{
    Q_OBJECT
public:
    enum Wish { Nothing, Retouch, NewPicture, Planet };
    PanoramaDialog(const QImage& picture, const Panorama360::View& start, bool marked, QWidget* parent = nullptr);
    Wish wish() const { return m_wish; }
    Panorama360::View view() const { return m_canvas->view(); }
    double aspect() const { return double(m_canvas->width()) / m_canvas->height(); }
    bool marked() const;
    bool tunnel() const { return m_tunnel; }

private:
    PanoramaView* m_canvas;
    QCheckBox* m_marked;
    Wish m_wish = Nothing;
    bool m_tunnel = false;
};
