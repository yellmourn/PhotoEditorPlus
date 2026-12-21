#pragma once

#include "LensProfiles.h"

#include <QDialog>
#include <QFutureWatcher>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QTransform>
#include <functional>
#include <map>

class QCheckBox;
class QComboBox;
class QLabel;
class QListWidget;
class QStackedWidget;
class QTimer;
class QToolButton;
class QVBoxLayout;

// The Camera Raw window: big preview (fit or 100%, drag to pan, before/after), histogram, and the
// Basic / Curve / Detail / Color Mixer / Color Grading / Optics / Effects sections on the right.
// A tool column switches between Edit, Crop & Rotate (RAW files only) and Masking.
class CameraRawDialog : public QDialog
{
    Q_OBJECT
public:
    // src: the pixels to develop (8 or 16 bit); offset/docSize place them in the document.
    CameraRawDialog(const QImage& src, QPoint offset, QSize docSize, const QJsonObject& params, const QString& info,
                    QWidget* parent = nullptr);
    QJsonObject params() const { return m_params; }
    void setOkText(const QString& t);
    // What the camera recorded (lens, focal length...): picks the lens profile.
    void setShot(const LensProfiles::Shot& shot);
    // Crop & Rotate is offered only when a RAW file opens (the crop then sizes the document).
    void setCropAllowed(bool on);

protected:
    void keyPressEvent(QKeyEvent* e) override;
    void keyReleaseEvent(QKeyEvent* e) override;

private:
    friend class CrPreview;
    friend class CrHistogram;
    enum Mode { EditMode, CropMode, MaskMode };
    void changed();
    void render();
    void rendered();
    void showRendered(const QImage& img);
    void setAll(const QJsonObject& p);
    QWidget* section(QVBoxLayout* into, const QString& title, bool open);
    void slider(QVBoxLayout* into, const QString& key, const QString& label, double min, double max, double def,
                int decimals = 0, const QString& gradient = {});
    std::function<void(double)> makeSlider(QVBoxLayout* into, const QString& label, double min, double max, double def,
                                           int decimals, const QString& gradient, std::function<void(double)> onChange);
    void setMode(Mode m);

    // Preview geometry: full-size picture pixels -> preview widget.
    QTransform viewTransform() const;
    QPointF toDocFraction(QPointF widgetPos) const;
    QPointF fromDocFraction(QPointF frac) const;
    void paintPreview(class QPainter& p);
    void previewPress(QMouseEvent* e);
    void previewMove(QMouseEvent* e);
    void previewRelease(QMouseEvent* e);

    // Optics
    void buildLensControls(QVBoxLayout* l);
    void fillLensModels();
    void syncLensControls();
    // Crop
    QWidget* buildCropPanel();
    void setCrop(QRectF r, bool fit = true);
    void setAngle(double a);
    double cropAspect() const;
    // Masks
    QWidget* buildMaskPanel();
    QJsonArray masks() const { return m_params.value("masks").toArray(); }
    void setMasks(const QJsonArray& a);
    QJsonObject currentComp() const;
    void setCurrentComp(const QJsonObject& c);
    void addMask(const QString& type);
    void addComponent(const QString& type, const QString& op);
    void refreshMaskList();
    void refreshMaskControls();
    void updateOverlay();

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

    Mode m_mode = EditMode;
    QStackedWidget* m_panels = nullptr;
    QToolButton* m_modeBtns[3] = {nullptr, nullptr, nullptr};
    bool m_cropAllowed = false;

    // Optics
    LensProfiles::Shot m_shot;
    QCheckBox* m_lensOn = nullptr;
    QCheckBox* m_caOn = nullptr;
    QComboBox* m_lensMake = nullptr;
    QComboBox* m_lensModel = nullptr;
    QLabel* m_lensStatus = nullptr;
    class QDoubleSpinBox* m_lensFocal = nullptr;
    class QDoubleSpinBox* m_lensAperture = nullptr;

    // Crop
    QComboBox* m_aspect = nullptr;
    QCheckBox* m_constrain = nullptr;
    QToolButton* m_straighten = nullptr;
    std::function<void(double)> m_angleSetter;
    int m_cropDrag = -1;    // 0..7 handles, 8 move, 9 rotate, 10 straighten line
    QRectF m_cropStart;     // fractions at the start of a drag
    QPointF m_pressPos, m_lastPos;
    double m_angleStart = 0;

    // Masks
    QListWidget* m_maskList = nullptr;
    QListWidget* m_compList = nullptr;
    int m_mask = -1, m_comp = -1;
    QString m_pending;      // component type waiting for a drag on the picture ("linear", "radial")
    QString m_pendingOp;
    bool m_newMaskPending = false;
    QCheckBox* m_overlayOn = nullptr;
    QCheckBox* m_invert = nullptr;
    QStackedWidget* m_compSettings = nullptr;
    QWidget* m_maskAdjBox = nullptr;
    std::map<QString, std::function<void(double)>> m_maskSetters; // "adj:<key>", "comp:<key>", "amount"
    QCheckBox* m_brushErase = nullptr;
    double m_brushSize = 80, m_brushFeather = 50, m_brushFlow = 100;
    QImage m_overlay;       // weights of the current mask for m_shown
    int m_maskDrag = -1;    // what a drag moves: 0 start/centre, 1 end, 2 whole gradient, 3..6 radial edges, 7 brush
    QJsonObject m_dragStartComp;
    QPointF m_hover;
    bool m_hoverIn = false;
};
