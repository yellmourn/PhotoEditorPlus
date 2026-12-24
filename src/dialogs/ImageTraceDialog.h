#pragma once

#include "ImageTrace.h"

#include <QDialog>
#include <QFutureWatcher>
#include <QImage>

#include <atomic>
#include <memory>

class MaskCanvas;
class QCheckBox;
class QComboBox;
class QLabel;
class QTimer;
class SliderRow;

// Layer > Image Trace: settings on the right, the traced picture (or the original) on the left. The preview is the
// real result, drawn from its curves: zooming in shows how sharp the shapes are.
class ImageTraceDialog : public QDialog
{
    Q_OBJECT
public:
    enum Output { LayerPerColor, LayerPerPiece, OnePath };
    static constexpr int kMostLayers = 400; // for LayerPerPiece

    ImageTraceDialog(const QImage& picture, const QString& svgPath, QWidget* parent = nullptr);
    ~ImageTraceDialog() override;

    const ImageTrace::Result& result() const { return m_result; }
    ImageTrace::Options options() const;
    int output() const;
    bool hideOriginal() const;

    void setOptionsForTest(const ImageTrace::Options& o) { show(o); }
    void waitForTest();

protected:
    void accept() override;

private:
    void show(const ImageTrace::Options& o); // puts the settings into the controls
    void changed();
    void start();
    void finished();
    void showResult();
    void paintShapes(QPainter& p);
    void saveSvg();
    void updateRows();

    QImage m_picture;
    QString m_svgPath;
    ImageTrace::Result m_result;
    std::vector<QPainterPath> m_paths; // of the result's shapes
    ImageTrace::Options m_shown;       // what m_result was made with
    std::shared_ptr<std::atomic<bool>> m_stop;
    QFutureWatcher<ImageTrace::Result> m_watch;
    bool m_dirty = false, m_filling = false;

    MaskCanvas* m_canvas;
    QComboBox *m_preset, *m_mode, *m_view, *m_background, *m_output;
    QCheckBox *m_auto, *m_overlap, *m_regular, *m_hide;
    SliderRow *m_colors, *m_threshold, *m_thickest, *m_detail, *m_corners, *m_noise, *m_smooth;
    QWidget* m_swatches;
    QLabel* m_status;
    QTimer* m_timer;
};
