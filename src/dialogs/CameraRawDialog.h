#pragma once

#include <QDialog>
#include <QFutureWatcher>
#include <QImage>
#include <QJsonObject>
#include <functional>
#include <map>

class QComboBox;
class QLabel;
class QTimer;
class QToolButton;
class QVBoxLayout;

// The Camera Raw window: big preview (fit or 100%, drag to pan, before/after), histogram, and the
// Basic / Curve / Detail / Color Mixer / Color Grading / Optics / Effects sections on the right.
class CameraRawDialog : public QDialog
{
    Q_OBJECT
public:
    // src: the pixels to develop (8 or 16 bit); offset/docSize place them in the document.
    CameraRawDialog(const QImage& src, QPoint offset, QSize docSize, const QJsonObject& params, const QString& info,
                    QWidget* parent = nullptr);
    QJsonObject params() const { return m_params; }
    void setOkText(const QString& t);

protected:
    void keyPressEvent(QKeyEvent* e) override;
    void keyReleaseEvent(QKeyEvent* e) override;

private:
    friend class CrPreview;
    friend class CrHistogram;
    void changed();
    void render();
    void rendered();
    void showRendered(const QImage& img);
    void setAll(const QJsonObject& p);
    QWidget* section(QVBoxLayout* into, const QString& title, bool open);
    void slider(QVBoxLayout* into, const QString& key, const QString& label, double min, double max, double def,
                int decimals = 0, const QString& gradient = {});

    QImage m_src;          // full size
    QImage m_small;        // fitted preview source
    double m_smallScale = 1;
    QPoint m_offset;
    QSize m_docSize;
    QJsonObject m_params;
    QJsonObject m_start;
    QImage m_shown;        // developed preview (small or the 100% crop)
    QRect m_shownRect;     // part of the full image that m_shown covers (100% view)
    bool m_actual = false; // 100% view
    QPointF m_center;      // 100% view: image point in the middle
    bool m_before = false;
    bool m_dirty = false;
    QFutureWatcher<QImage> m_watch;
    QRect m_pendingRect;
    QTimer* m_timer;
    class CrPreview* m_preview;
    class CrHistogram* m_hist;
    QComboBox* m_wb = nullptr;
    QToolButton* m_beforeBtn = nullptr;
    QComboBox* m_zoom = nullptr;
    class QDialogButtonBox* m_buttons = nullptr;
    std::map<QString, std::function<void(double)>> m_setters;
    bool m_loading = false;
};
