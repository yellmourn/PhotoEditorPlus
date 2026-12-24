#pragma once

#include <QColor>
#include <QDialog>
#include <QVector>

class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QTabBar;
class QToolButton;
class QWidget;

// File > New: a gallery of document presets on the left (recent sizes, your saved
// presets and ready-made sizes by category) and the details on the right.
class NewDocumentDialog : public QDialog
{
    Q_OBJECT
public:
    NewDocumentDialog(const QString& defaultName, const QColor& backgroundColor, QWidget* parent = nullptr);

    enum { BrowseTemplates = 2 }; // exec() result: the person wants a ready-made design instead

    QString documentName() const;
    int pixelWidth() const;
    int pixelHeight() const;
    double resolution() const; // pixels per inch
    QColor fillColor() const;
    int colorMode() const;      // ColorMode value
    QByteArray profile() const; // ICC data, empty = sRGB
    int pages() const;
    bool facingPages() const;
    int panels() const { return m_panels; } // > 1: guides where the paper is folded

    struct Preset {
        QString name;
        double w = 1920, h = 1080; // in `unit`
        int unit = 0;              // Unit enum in the .cpp
        double dpi = 72;
        int icon = 0;     // PresetIcon enum in the .cpp
        QString badge;    // small label drawn on the icon (e.g. "4K")
        bool clipboard = false;
        int pages = 1;             // documents with several pages (Pages.h)
        bool facing = false;
        int panels = 1;            // parts between folds: fold lines as guides
    };

private:
    void showCategory(int index);
    void applyPreset(const Preset& p);
    void unitsChanged();
    void resolutionUnitChanged();
    void sizeEdited();
    void updateOrientation();
    void updateSizeLabel();
    void updateBackgroundSwatch();
    void savePreset();
    void rememberRecent();
    double toUnit(double px, int unit) const;
    double fromUnit(double v, int unit) const;

    QTabBar* m_tabs = nullptr;
    QLabel* m_header = nullptr;
    QListWidget* m_list = nullptr;
    QVector<Preset> m_shown;

    QLineEdit* m_name = nullptr;
    QDoubleSpinBox* m_width = nullptr;
    QDoubleSpinBox* m_height = nullptr;
    QComboBox* m_units = nullptr;
    QToolButton* m_portrait = nullptr;
    QToolButton* m_landscape = nullptr;
    QDoubleSpinBox* m_resolution = nullptr;
    QComboBox* m_resUnits = nullptr;
    QComboBox* m_mode = nullptr;
    QComboBox* m_depth = nullptr;
    QComboBox* m_profile = nullptr;
    QComboBox* m_background = nullptr;
    QToolButton* m_bgSwatch = nullptr;
    QWidget* m_advanced = nullptr;
    QLabel* m_sizeLabel = nullptr;

    QColor m_bgColor;     // the app's current background colour
    QColor m_customColor = Qt::white;
    double m_wPx = 1920, m_hPx = 1080, m_dpi = 72;
    int m_unit = 0;
    int m_panels = 1;
    class QSpinBox* m_pages = nullptr;
    class QCheckBox* m_facing = nullptr;
    bool m_updating = false;
};
