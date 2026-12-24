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
#include <vector>

class QCheckBox;
class QComboBox;
class QLabel;
class QListWidget;
class QTreeWidget;
class QPushButton;
class QStackedWidget;
class QTimer;
class QToolButton;
class QVBoxLayout;

// The Camera Raw window: big preview (fit or 100%, drag to pan, before/after), histogram, and the
// Basic / Curve / Detail / Color Mixer / Color Grading / Optics / Effects sections on the right.
// A tool column switches between Edit, Crop & Rotate (when a photo opens), Spots, Masking and Presets.
// With several photos a filmstrip under the preview switches between them and copies settings across.
// The newer parts live in CameraRawExtras.cpp.
class CameraRawDialog : public QDialog
{
    Q_OBJECT
public:
    // src: the pixels to develop (8 or 16 bit); offset/docSize place them in the document.
    CameraRawDialog(const QImage& src, QPoint offset, QSize docSize, const QJsonObject& params, const QString& info,
                    QWidget* parent = nullptr);
    QJsonObject params() const { return m_params; }
    ~CameraRawDialog() override;

    // Several photos at once: each file's pixels are read when it is first shown.
    using Loader = std::function<QImage(const QString& path, QString* info, QString* why)>;
    static CameraRawDialog* forFiles(const QStringList& files, const Loader& load, QWidget* parent);
    struct Photo {
        QString path;
        QJsonObject params;
        QString info;
        LensProfiles::Shot shot;
        QImage src;           // only the photos looked at last
        bool seen = false;    // its settings were shown (and may have changed)
    };
    // The photos to open (the selected ones; empty after "Done"), and all of them.
    QList<Photo> chosen() const;
    const QList<Photo>& photos() const { return m_photos; }
    // Smart filters keep the settings and run again later, without the AI's clean picture.
    void setAiDenoiseAllowed(bool on);

    // For checks and screenshots.
    void waitForTest();
    void showPageForTest(int mode) { setMode(Mode(mode)); }
    void setParamsForTest(const QJsonObject& p) { setAll(p); }
    void addMaskForTest(const QString& type) { addMask(type); }
    void openSectionForTest(const QString& title);
    QStringList settingKeys() const;
    QWidget* pictureWidget() const { return m_view; }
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
    enum Mode { EditMode, CropMode, MaskMode, SpotMode, PresetMode };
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
    void setPicture(const QImage& src, QPoint offset, QSize docSize, const QString& info);
    // The picture that the tone settings, masks and colour picks work on (spots, lens... done).
    QImage base(bool full) const;
    QColor pickColor(QPointF widgetPos) const;
    // m_params, or those of the preset under the pointer.
    const QJsonObject& effective() const { return m_try.isEmpty() ? m_params : m_try; }

    // Geometry, fringes, noise, colour (CameraRawExtras.cpp)
    void buildNoise(QVBoxLayout* l);
    void buildPointColor(QVBoxLayout* l);
    void buildFringes(QVBoxLayout* l);
    void buildGeometry(QVBoxLayout* l);
    void buildCalibration(QVBoxLayout* l);
    QWidget* buildSpotPanel();
    QWidget* buildPresetPanel();
    void syncExtras();
    void straighten(const QString& mode);
    void aiDenoise();
    void syncNoise();
    QJsonArray points() const { return m_params.value("pointColors").toArray(); }
    void setPoint(const QString& key, double v);
    void syncPoints();
    QJsonArray spots() const { return m_params.value("spots").toArray(); }
    void setSpots(const QJsonArray& a);
    void setSpot(const QString& key, const QJsonValue& v);
    void syncSpots();
    // Spots and guides live in the picture as it is before straightening.
    QPointF toFlat(QPointF widgetPos) const;
    QPointF fromFlat(QPointF frac) const;
    QPolygonF spotOutline(double x, double y, double r) const;
    bool extraPress(QMouseEvent* e);
    bool extraMove(QMouseEvent* e);
    bool extraRelease(QMouseEvent* e);
    bool extraKey(QKeyEvent* e);
    void paintExtras(QPainter& p);
    void fillPresets();
    void fillSnapshots();
    void savePreset();
    // Asks which kinds of settings; false when cancelled.
    bool askGroups(const QString& title, const QString& ok, QStringList* groups, QString* name = nullptr, QString* group = nullptr);
    void placeRasterMask(QJsonObject c, const QImage& part, const QString& name, bool newMask);
    void addAiMask(const QString& type, const QString& op, bool newMask);
    bool eventFilter(QObject* o, QEvent* e) override;

    // Filmstrip
    void buildStrip(QVBoxLayout* left);
    void showPhoto(int i);
    void keepPhoto();
    void syncPhotos();
    void updateOpenText();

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
    QWidget* m_view = nullptr;  // the same, for CameraRawExtras.cpp
    class CrHistogram* m_hist;
    QComboBox* m_wb = nullptr;
    QToolButton* m_beforeBtn = nullptr;
    QComboBox* m_zoom = nullptr;
    class QDialogButtonBox* m_buttons = nullptr;
    std::map<QString, std::function<void(double)>> m_setters;
    bool m_loading = false;

    Mode m_mode = EditMode;
    QStackedWidget* m_panels = nullptr;
    QToolButton* m_modeBtns[5] = {};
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

    // Extras
    QLabel* m_infoLabel = nullptr;
    QJsonObject m_try;
    QLabel* m_noiseLabel = nullptr;
    QPushButton* m_noiseAi = nullptr;
    bool m_aiDenoiseOk = true;
    int m_point = -1;
    QWidget* m_pointRow = nullptr;
    QToolButton* m_pointPick = nullptr;
    QCheckBox* m_pointShow = nullptr;
    QWidget* m_pointBox = nullptr;
    QComboBox* m_upright = nullptr;
    QToolButton* m_guideBtn = nullptr;
    QCheckBox* m_fill = nullptr;
    QLabel* m_uprightNote = nullptr;
    int m_spot = -1;
    int m_spotDrag = -1;     // 0 the spot, 1 its source, 2 a guide being drawn
    QPointF m_spotGrab;
    QComboBox* m_spotType = nullptr;
    QCheckBox* m_spotShow = nullptr;
    double m_spotSize = 40, m_spotFeather = 40, m_spotOpacity = 100, m_spotThreshold = 50;
    std::map<QString, std::function<void(double)>> m_extraSetters;
    QTreeWidget* m_presets = nullptr;
    QListWidget* m_snapshots = nullptr;
    QList<Photo> m_photos;
    int m_photo = -1;
    Loader m_loader;
    QListWidget* m_strip = nullptr;
    QWidget* m_stripBox = nullptr;
    QList<int> m_seenOrder;
    bool m_done = false;
};
