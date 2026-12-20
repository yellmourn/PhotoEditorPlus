#pragma once

#include <QImage>
#include <QPointF>
#include <QWidget>

class QSlider;
class QLabel;

// A small floating window that shows a reference picture next to the canvas.
// Wheel = zoom, drag = pan, double-click = fit, I or Alt+click = pick its colour as the foreground
// (Ctrl+Alt+click = background). Drop an image file on it to swap the picture.
class ReferenceImageWindow : public QWidget
{
    Q_OBJECT
public:
    explicit ReferenceImageWindow(QWidget* parent = nullptr);
    bool loadFile(const QString& path);
    void setImage(const QImage& img, const QString& title);
    QImage image() const { return m_image; }

protected:
    void dragEnterEvent(class QDragEnterEvent* e) override;
    void dropEvent(class QDropEvent* e) override;

signals:
    void foregroundPicked(const QColor& c);
    void backgroundPicked(const QColor& c);

private:
    class RefView* m_view;
    QSlider* m_opacity;
    QLabel* m_info;
    QImage m_image;
    friend class RefView;
};
