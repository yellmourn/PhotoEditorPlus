#pragma once

#include <QImage>
#include <QPainterPath>
#include <QRectF>
#include <QWidget>

#include <functional>
#include <vector>

// Photos on a page (collages, print layouts). Dragging inside a photo moves it in its frame, the wheel makes it larger,
// dragging it onto another one swaps the two.
namespace Sheet {

struct Photo {
    QString path, name;
    QImage preview;   // up to about 1600 pixels
    QImage full;      // only when there is no file (an open document)
    QImage load() const;
};
struct View {         // which part of a photo shows
    double zoom = 1;  // 1 = just fills its frame
    QPointF at{0.5, 0.5}; // the photo's point in the middle of the frame, 0..1
};
struct Cell {
    QRectF rect;      // on the page
    double angle = 0; // degrees
    bool turned = false; // the photo lies on its side in the frame
    int photo = -1, view = -1;
    double radius = 0;   // rounded corners
    double border = 0;   // white edge inside the frame
};
// The part of the photo that fills this frame (photo pixels), and the frame without its border.
QRectF source(const Cell& c, const View& v, const QSize& photo);
QRectF inner(const Cell& c);
void draw(QPainter& p, const Cell& c, const View& v, const QImage& photo); // page coordinates
Photo load(const QString& path); // reads the preview; null preview = can't be read

} // namespace Sheet

class SheetCanvas : public QWidget
{
    Q_OBJECT
public:
    explicit SheetCanvas(QWidget* parent = nullptr);
    QSizeF page{1000, 1000};
    QColor paper = Qt::white;
    std::vector<Sheet::Cell> cells;
    std::vector<Sheet::View> views;
    const std::vector<Sheet::Photo>* photos = nullptr;
    std::function<void(QPainter&)> extra; // drawn on the page (page coordinates)
    int selected = -1;

    QRectF pageRect() const; // on the widget

signals:
    void viewChanged(int view);
    void swapped(int a, int b);       // cells; the photos were exchanged already
    void selectedChanged(int cell);
    void filesDropped(const QStringList& files);

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void wheelEvent(QWheelEvent* e) override;
    void dragEnterEvent(QDragEnterEvent* e) override;
    void dropEvent(QDropEvent* e) override;

private:
    int cellAt(const QPointF& widget) const;
    QPointF m_last;
    int m_grab = -1, m_over = -1;
};
