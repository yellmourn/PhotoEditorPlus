#pragma once

#include <QDialog>
#include <QFutureWatcher>
#include <QImage>
#include <QJsonObject>

#include <functional>

class MaskCanvas;
class QCheckBox;
class QComboBox;
class QLabel;
class QTimer;
class QVBoxLayout;

// Filter > Blur > Lens Blur: a large preview where a click sets the focus, a choice of depth maps, and the lens.
class LensBlurDialog : public QDialog
{
    Q_OBJECT
public:
    // Makes the depth map for a source (document-sized Grayscale8, near = bright), or null + *why.
    using DepthFor = std::function<QImage(const QString& source, QWidget* parent, QString* why)>;
    LensBlurDialog(const QImage& src, QPoint offset, QSize docSize, const QJsonObject& params, const DepthFor& depth, QWidget* parent = nullptr);
    ~LensBlurDialog() override;
    QJsonObject params() const;
    bool setSource(const QString& source); // false when that depth map can't be made
    void setFocusAt(QPointF picturePoint);
    void waitForTest();

private:
    void changed();
    void render();
    void showPicture(const QImage& img);
    void slider(QVBoxLayout* l, const QString& key, const QString& label, int min, int max, int def, const QString& suffix = {});

    QImage m_small;
    double m_scale = 1;
    QPoint m_offset;
    QSize m_docSize;
    QJsonObject m_params;
    QImage m_depth;        // as stored
    DepthFor m_depthFor;
    MaskCanvas* m_canvas;
    QComboBox* m_source;
    QComboBox* m_view;
    QLabel* m_note;
    QWidget* m_depthBox;
    QTimer* m_timer;
    QFutureWatcher<QImage> m_watch;
    bool m_dirty = false;
    std::function<void(int)> m_setFocus;
};
