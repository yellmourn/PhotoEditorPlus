#pragma once

#include "Cutout.h"
#include "SkyReplace.h"
#include "ai/AiEdit.h"

#include <QDialog>
#include <QFutureWatcher>
#include <QImage>
#include <QRect>

#include <vector>

class Document;
class MaskCanvas;
class QCheckBox;
class QComboBox;
class QLabel;
class QListWidget;
class QListWidgetItem;
class QPushButton;
class QSpinBox;
class QTimer;
class QToolButton;
class SliderRow;

// Select > Focus Area: selects what's sharp. A brush adds or takes away areas by hand.
class FocusAreaDialog : public QDialog
{
    Q_OBJECT
public:
    // scene (may be empty): things the AI found; the ones that are mostly sharp are taken whole.
    FocusAreaDialog(Document* doc, const AiEdit::Scene& scene, QWidget* parent = nullptr);
    ~FocusAreaDialog() override;
    QImage mask() const { return m_final; }
    Cutout::Output output() const;
    bool wantsRefine() const { return m_refine; } // "Select and Mask…" was pressed
    void waitForTest();

protected:
    void accept() override;

private:
    void compute();
    void combine();

    AiEdit::Scene m_scene;
    QImage m_picture;
    QImage m_focus;    // found by the computer
    QImage m_touch;    // brush: 128 = leave, 255 = add, 0 = take away
    QImage m_final;
    MaskCanvas* m_canvas;
    SliderRow* m_range;
    QCheckBox* m_auto;
    SliderRow* m_noise;
    SliderRow* m_size;
    QComboBox* m_mode;
    QCheckBox* m_soften;
    QComboBox* m_output;
    QLabel* m_status;
    QTimer* m_timer;
    QTimer* m_live;
    QPointF m_last;
    bool m_sub = false, m_dirty = false, m_refine = false;
    struct Result {
        QImage mask;
        double range = 0;
    };
    QFutureWatcher<Result> m_watch;
};

// Edit > Sky Replacement.
class SkyDialog : public QDialog
{
    Q_OBJECT
public:
    // mask: the sky, Grayscale8, document size.
    SkyDialog(Document* doc, const QImage& mask, QWidget* parent = nullptr);
    ~SkyDialog() override;
    QImage mask() const { return m_mask; }
    SkyReplace::Settings settings() const;
    void setSkyForTest(const QString& id);
    const QImage& previewForTest() const { return m_shown; }

protected:
    void accept() override;

private:
    void fillSkies(const QString& select);
    void update();
    void dab(QPointF at);

    Document* m_doc;
    QImage m_mask;            // full size
    QImage m_small, m_smallMask; // for the preview
    double m_k = 1;           // preview size / full size
    QImage m_sky;             // chosen sky, preview size
    QString m_skyId;
    QImage m_shown;
    MaskCanvas* m_canvas;
    QListWidget* m_list;
    QComboBox* m_tool;
    SliderRow *m_brush, *m_shift, *m_fade, *m_bright, *m_temp, *m_scale, *m_light, *m_color;
    QCheckBox *m_flip, *m_preview;
    QComboBox* m_output;
    QTimer* m_timer;
    QPointF m_offset, m_last;
    bool m_erase = false;
};

// Edit > Find Distractions: lists what could be taken out of the picture; tick or click, then remove.
class DistractionsDialog : public QDialog
{
    Q_OBJECT
public:
    // scene may be empty (no AI): then only wires and things clicked by hand are offered.
    DistractionsDialog(Document* doc, const AiEdit::Scene& scene, QWidget* parent = nullptr);
    QList<QImage> holes() const; // full-size masks, a little wider than the things
    int countForTest() const { return int(m_pieces.size()); }

private:
    struct Piece {
        QString name;
        int group = 0;   // 0 people, 1 vehicles, 2 other things, 3 wires, 4 added by hand
        QImage small;    // Grayscale8, overlay size
        QImage full;     // only for wires and pieces added by hand
        bool on = false;
        QListWidgetItem* item = nullptr;
    };
    void addPiece(Piece p);
    void findWires();
    void click(QPointF at);
    void redraw();
    int pieceAt(QPointF at) const;

    Document* m_doc;
    QImage m_picture;
    QSize m_overlaySize;
    QImage m_overlay;
    std::vector<Piece> m_pieces;
    int m_hover = -1;
    MaskCanvas* m_canvas;
    QListWidget* m_list;
    QLabel* m_status;
    SliderRow* m_grow;
    QPushButton* m_ok;
};

// Edit > Content-Aware Fill: the picture with the area that may be copied from on the left, the result
// on the right.
class ContentFillDialog : public QDialog
{
    Q_OBJECT
public:
    // layer: the pixels to fill, everything: all visible layers (both ARGB32 premultiplied, document size).
    ContentFillDialog(const QImage& layer, const QImage& everything, const QImage& hole, QWidget* parent = nullptr);
    ~ContentFillDialog() override;
    const QImage& result() const { return m_result; } // document size; null = nothing to copy from
    bool allLayers() const;
    int output() const;                               // 0 current layer, 1 new layer, 2 duplicate layer
    void setAllowedForTest(const QImage& allowed);
    void waitForTest();

protected:
    void accept() override;

private:
    void presetArea(int kind);
    void start();
    void showArea();

    QImage m_layer, m_all, m_hole, m_allowed, m_result, m_outline;
    MaskCanvas *m_canvas, *m_after;
    QComboBox *m_sampling, *m_detail, *m_output, *m_brushMode;
    SliderRow* m_brush;
    QCheckBox *m_adapt, *m_mirror, *m_allLayers, *m_showArea;
    QSpinBox* m_seed;
    QLabel* m_status;
    QTimer* m_timer;
    QPointF m_last;
    bool m_sub = false, m_dirty = false;
    QFutureWatcher<QImage> m_watch;
};
