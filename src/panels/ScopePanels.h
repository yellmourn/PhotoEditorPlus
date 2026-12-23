#pragma once

#include "Scopes.h"

#include <QColor>
#include <QPointer>
#include <QWidget>

class Document;
class QCheckBox;
class QComboBox;
class QLabel;
class QMenu;
class QSlider;
class QTimer;

// Window > Histogram: the brightness of the whole picture (or the selection) while you work.
class HistogramPanel : public QWidget
{
    Q_OBJECT
public:
    explicit HistogramPanel(QWidget* parent = nullptr);
    void setDocument(Document* doc);
    const Scopes::Histogram& histogram() const { return m_h; }
    void refresh();

protected:
    void showEvent(QShowEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;
    bool eventFilter(QObject* o, QEvent* e) override;

private:
    void later();
    void paintGraph(class QPainter& p, const QRect& r);
    void numbers(int level);
    QPointer<Document> m_doc;
    QComboBox* m_show;
    QWidget* m_graph;
    QLabel* m_text;
    QTimer* m_timer;
    Scopes::Histogram m_h;
    QImage m_scope;
    int m_level = -1;
    bool m_stale = true;
};

// Window > Color Wheel: pick a color and get others that go with it.
class ColorWheelPanel : public QWidget
{
    Q_OBJECT
public:
    explicit ColorWheelPanel(QWidget* parent = nullptr);
    void setColor(const QColor& c);
    QList<QColor> colors() const { return m_colors; }
    void setRule(int rule);

signals:
    void colorEdited(const QColor& c);      // the main color was moved
    void backgroundPicked(const QColor& c);

private:
    friend class HarmonyWheel;
    friend class HarmonyRow;
    void rebuild();
    void pick(const QColor& c);
    QColor m_color = Qt::red;               // carries a hue, also for greys
    QList<QColor> m_colors;
    class HarmonyWheel* m_wheel;
    class HarmonyRow* m_row;
    QComboBox* m_rule;
    QCheckBox* m_painter;
    QSlider* m_value;
};
