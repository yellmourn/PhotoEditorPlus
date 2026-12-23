#pragma once

// The canvas drawn by the graphics card. A window of its own sits over the canvas area, so
// only it is redrawn on each brush dab (the rest of the app window is left alone). The
// document is kept on the card as 2048 px tiles (smaller copies when zoomed out) and only
// the parts that change are sent again. Guides, selection outlines and tool handles are
// still drawn with QPainter into an "overlay" picture that is laid over the image.
// Mouse, pen and wheel input that reaches this window is passed on to the canvas widget.

#include <QColor>
#include <QImage>
#include <QPointer>
#include <QRect>
#include <QTransform>
#include <QWindow>

#include <map>
#include <memory>

class QWidget;

// Only valid during render(): the images are read, never kept (keeping a reference to the
// document image would make every later brush dab copy the whole image).
struct GpuFrame {
    const QImage* image = nullptr; // document composite (premultiplied ARGB)
    bool drawImage = true;         // false: the overlay already holds everything (split view, proofing...)
    QPointF origin;                // view position of the image's top-left corner
    double zoom = 1.0;
    QTransform turn;               // Rotate View: from flat view positions to the screen
    QRect dirty;                   // part of the image that changed since the last frame
    bool dirtyAll = false;         // the whole image may have changed
    const QImage* overlay = nullptr; // viewport-sized, device pixels
    QRect overlayDirty;            // in overlay (device) pixels
    QColor pasteboard;
    QColor checkerLight, checkerDark;
    int checkerCell = 8;           // logical pixels
};

class GpuCanvasWindow : public QWindow
{
    Q_OBJECT
public:
    explicit GpuCanvasWindow(QWidget* inputTarget);
    ~GpuCanvasWindow() override;

    // Draws a frame now (if the window is on screen). When the window is uncovered, the
    // canvas widget is asked to repaint, which calls render() again.
    void render(const GpuFrame& frame);
    bool hasFailed() const { return m_failed; }
    // Time the last frame took on the processor side (ms), for the PEP_BENCH_PAINT timing.
    double lastFrameMs() const { return m_lastMs; }

signals:
    void failed(const QString& why); // the canvas can't draw with the card: switch to the processor

protected:
    bool event(QEvent* e) override;
    void exposeEvent(QExposeEvent* e) override;

private:
    struct Impl;
    void releaseResources();
    bool renderNow(const GpuFrame& f);
    void fail(const QString& why);

    QPointer<QWidget> m_target;
    std::unique_ptr<Impl> m_d;
    bool m_failed = false;
    double m_lastMs = 0;
};
