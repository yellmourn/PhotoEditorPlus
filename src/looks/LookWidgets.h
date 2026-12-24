#pragma once

#include <QAbstractScrollArea>
#include <QColor>
#include <QHash>
#include <QPointer>
#include <QToolButton>
#include <QWidget>

#include <functional>
#include <vector>

class QMenu;
class Document;

// Parts that only the other workspace styles show (looks/Look.h): color dials, brush tiles, the strip of open
// pictures, small dials and buttons for their tool rows and status bars.

// Picks a color.
//   Triangle: hue ring with a triangle in it, black at the top, and three strips of shades below (Krita style)
//   Turned:   hue ring with a triangle that turns with the hue's place on the ring, red at the right (Affinity style)
//   Disc:     a disc of hues, white in the middle (Paint.NET style)
class ColorDial : public QWidget
{
    Q_OBJECT
public:
    enum Kind { Triangle, Turned, Disc };
    explicit ColorDial(QWidget* parent = nullptr);
    void setKind(Kind k);
    void setColor(const QColor& c); // keeps the hue it had for blacks, whites and grays
    QColor color() const;

signals:
    void colorEdited(const QColor& c);

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent*) override { m_part = None; }
    void resizeEvent(QResizeEvent*) override { m_cache = {}; }

private:
    enum Part { None, Ring, Inside, Strip0, Strip1, Strip2 };
    QRectF dial() const;
    double ringWidth() const;
    void corners(QPointF* hue, QPointF* white, QPointF* black) const;
    QRect stripRect(int i) const;
    QColor stripColor(int i, double t) const;
    void pick(const QPointF& p);
    QImage draw(qreal dpr) const;

    Kind m_kind = Triangle;
    double m_h = 0, m_s = 0, m_v = 0;
    Part m_part = None;
    QImage m_cache;
    double m_cacheHue = -1;
    double m_mark[3] = {0.5, 0.5, 0.5}; // where each strip was last clicked
};

// Brush presets as a wall of tiles: a sample of the stroke (Krita style) or the tip in black on white (GIMP style).
class BrushTiles : public QAbstractScrollArea
{
    Q_OBJECT
public:
    explicit BrushTiles(QWidget* parent = nullptr);
    void setLook(int columns, bool tipsOnly);
    void setFilter(const QString& group, const QString& words); // empty = everything
    int current() const { return m_current; }
    void setCurrent(int preset);
    void reload();

signals:
    void chosen(int preset);
    void hovered(int preset); // -1 = none
    void menuRequested(const QPoint& global);

protected:
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void leaveEvent(QEvent*) override { emit hovered(-1); }
    void contextMenuEvent(QContextMenuEvent* e) override;
    bool viewportEvent(QEvent* e) override;

private:
    int tile() const;
    int at(const QPoint& p) const; // index in m_shown
    void layoutBars();
    QPixmap picture(int preset, int size) const;

    int m_columns = 4;
    bool m_tips = false;
    int m_current = -1;
    QString m_group, m_words;
    std::vector<int> m_shown;
    mutable QHash<int, QPixmap> m_pictures;
    mutable int m_pictureSize = 0;
};

// Small pictures of the open documents (Paint.NET style's top bar, GIMP style's Images panel).
class PictureStrip : public QWidget
{
    Q_OBJECT
public:
    PictureStrip(bool list, QWidget* parent = nullptr);
    // Called when shown pictures may have changed: names, thumbnails and which one is in front.
    struct Item {
        QPointer<Document> doc;
        QString text;
        bool current = false;
    };
    std::function<std::vector<Item>()> items;
    void refresh(bool pictures = true);

signals:
    void picked(int index);
    void closeRequested(int index);

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void leaveEvent(QEvent*) override;
    void resizeEvent(QResizeEvent*) override;

private:
    QRect itemRect(int i) const;
    QRect closeRect(int i) const;
    bool m_list;
    std::vector<Item> m_items;
    QHash<const void*, QPixmap> m_thumbs;
    QToolButton* m_more = nullptr;
    int m_hot = -1;
};

// Turns the view: a little dial with the angle beside it.
class AngleDial : public QWidget
{
    Q_OBJECT
public:
    explicit AngleDial(QWidget* parent = nullptr);
    void setAngle(double degrees);
    QSize sizeHint() const override { return QSize(66, 20); }

signals:
    void angleEdited(double degrees);

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseDoubleClickEvent(QMouseEvent*) override { emit angleEdited(0); }

private:
    double m_angle = 0;
};

// What stands in the middle of the GIMP style's window while no picture is open: our own mark, large and faint.
class EmptyPage : public QWidget
{
public:
    explicit EmptyPage(QWidget* parent = nullptr);

protected:
    void paintEvent(QPaintEvent*) override;
};

// The faint band above the GIMP style's tools.
class ToolHeader : public QWidget
{
    Q_OBJECT
public:
    explicit ToolHeader(QWidget* parent = nullptr);

protected:
    void paintEvent(QPaintEvent*) override;
};
