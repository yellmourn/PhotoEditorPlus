#pragma once

#include "Cutout.h"

#include <QDialog>
#include <QFutureWatcher>
#include <QImage>
#include <QRect>

class Document;
class MaskCanvas;
class QCheckBox;
class QComboBox;
class QLabel;
class QTimer;
class QToolButton;
class SliderRow;

// Select and Mask: a window for cutting things out cleanly. The left column changes the selection
// (Quick Selection, Refine Edge for hair and fur, a plain brush); the right side finds the edge and
// polishes it, and chooses where the result goes.
class SelectAndMaskDialog : public QDialog
{
    Q_OBJECT
public:
    SelectAndMaskDialog(Document* doc, QWidget* parent = nullptr);
    ~SelectAndMaskDialog() override;
    QImage mask() const { return m_final; } // refined, document size
    Cutout::Output output() const;
    double decontaminate() const;           // 0..1 (0 = off)

    enum ToolKind { Quick, Refine, Brush, Hand, Zoom };
    void setTool(ToolKind t);
    void strokeForTest(const QList<QPointF>& points, bool subtract, int size = 0); // self-checks
    void setValuesForTest(double radius, bool smart, int shift);
    void waitForTest();

protected:
    void accept() override;
    void keyPressEvent(QKeyEvent* e) override;

private:
    struct Snapshot {
        QImage base, painted;
    };
    void press(QPointF at, bool subtract);
    void drag(QPointF at);
    void release();
    void dab(QPointF at);
    void changed(const QRect& area = QRect()); // recompute edges in `area` (empty = everything)
    void compute();
    void computed();
    void showLive();
    void pushUndo();
    void restore(const Snapshot& s);
    void selectSubject();
    void refineHair();

    Document* m_doc;
    MaskCanvas* m_canvas;
    QImage m_picture;        // what's visible, 8 bits
    QImage m_edges;          // for Quick Selection
    QImage m_base;           // the selection being edited, before edge detection
    QImage m_painted;        // Refine Edge strokes
    QImage m_edge;           // after edge detection
    QImage m_final;          // after the global refinements
    QImage m_stroke;         // Quick Selection stroke in progress
    QImage m_strokeBefore;
    std::vector<Snapshot> m_undo, m_redo;

    ToolKind m_tool = Quick;
    bool m_subtract = false, m_down = false;
    QPointF m_last;
    QRect m_strokeRect;
    int m_sizes[3] = {40, 60, 30};
    QToolButton* m_toolButtons[5] = {};
    SliderRow* m_size;
    QComboBox* m_mode;

    QComboBox* m_view;
    SliderRow* m_strength;
    SliderRow* m_radius;
    QCheckBox* m_smart;
    SliderRow* m_smooth;
    SliderRow* m_feather;
    SliderRow* m_contrast;
    SliderRow* m_shift;
    QCheckBox* m_decon;
    SliderRow* m_deconAmount;
    QComboBox* m_output;
    QCheckBox* m_remember;
    QLabel* m_status;
    QTimer* m_timer;
    QTimer* m_live;

    // Work in the background: edges for m_area, then the refinements on the whole mask.
    struct Result {
        QImage edge, final;
    };
    QFutureWatcher<Result> m_watch;
    QRect m_area;            // still to do (null = only the refinements)
    bool m_all = true;
    bool m_dirty = false;
};
