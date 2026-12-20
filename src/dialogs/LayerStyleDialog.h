#pragma once

#include <array>

#include "LayerStyle.h"

#include <QDialog>

#include <functional>
#include <memory>
#include <vector>

class Document;
class QCheckBox;
class QGridLayout;
class QLabel;
class QLineEdit;
class QStackedWidget;
class QTimer;
class QToolButton;
class QVBoxLayout;

// Layer > Layer Style, laid out like the 2023 editor's window: the effect list on the left (with
// Contour/Texture under Bevel & Emboss and + buttons for effects that can be added more than once),
// grouped settings in the middle, OK / Cancel / New Style / Preview on the right. Previewed live.
class LayerStyleDialog : public QDialog
{
    Q_OBJECT
public:
    // page: 0 Blending Options, then the effects in pageNames() order.
    LayerStyleDialog(Document* doc, int page, QWidget* parent);
    static QStringList pageNames();

    enum Kind { Styles, Blending, Bevel, Contour, Texture, Stroke, InnerShadow, InnerGlow, Satin, ColorOverlay,
                GradientOverlay, PatternOverlay, OuterGlow, DropShadow, KindCount };

protected:
    void done(int result) override;

private:
    // Settings are reached through getters, so one page can edit whichever copy of an effect is selected.
    template <class T> using Get = std::function<T*()>;

    QGridLayout* group(QVBoxLayout* page, const QString& title);
    void sliderRow(QGridLayout* g, const QString& label, const Get<int>& v, int min, int max, const QString& unit);
    void comboRow(QGridLayout* g, const QString& label, const Get<int>& v, const QStringList& items);
    void blendColorRow(QGridLayout* g, const QString& label, const Get<BlendMode>& mode, const Get<QColor>& color);
    void colorRow(QGridLayout* g, const QString& label, const Get<QColor>& color);
    void angleRow(QGridLayout* g, const QString& label, const Get<double>& angle, const Get<bool>& global);
    void doubleRow(QGridLayout* g, const QString& label, const Get<double>& v, double min, double max, const QString& unit);
    void checkRow(QGridLayout* g, const QString& label, const Get<bool>& v, int column = 1);
    void contourRow(QGridLayout* g, const QString& label, const Get<int>& contour, const Get<bool>& antiAliased);
    void patternRow(QGridLayout* g, const QString& label, const Get<QImage>& image, const Get<QString>& name);
    void gradientRow(QGridLayout* g, const QString& label, const Get<FillData>& fill);
    void defaultButtons(QVBoxLayout* page, Kind kind);
    QVBoxLayout* addPage(Kind kind, const QString& title);

    void buildList();
    void select(Kind kind, int instance, bool turnOn);
    bool* toggle(Kind kind, int instance);
    int count(Kind kind) const;       // copies of an effect (1 for most)
    void addCopy(Kind kind);
    void removeSelected();
    void moveSelected(int dir);
    void saveDefault(Kind kind);
    void resetDefault(Kind kind);

    ShadowFx& drop();
    ShadowFx& inner();
    OverlayFx& colorOv();
    OverlayFx& gradOv();
    StrokeFx& strokeFx();

    void changed();
    void preview();
    void reload();
    void updateSwatch();

    Document* m_doc;
    quint64 m_layerId;
    LayerStyle m_style;
    std::shared_ptr<const LayerStyle> m_original;
    int m_opacity, m_fill, m_origOpacity, m_origFill;
    BlendMode m_blend, m_origBlend;
    std::array<std::array<unsigned char, 4>, 4> m_blendThis, m_blendUnder, m_origThis, m_origUnder; // Blend If
    QString m_origName;
    bool m_isGroup = false;

    QLineEdit* m_name;
    QWidget* m_listHost;
    QStackedWidget* m_pages;
    QLabel* m_swatch;
    QCheckBox* m_preview;
    QToolButton* m_up;
    QToolButton* m_down;
    QToolButton* m_trash;
    QTimer* m_timer;
    int m_pageOf[KindCount] = {};
    int m_inst[KindCount] = {};       // selected copy per effect
    Kind m_kind = Blending;
    bool m_showAll = true;
    std::vector<std::function<void()>> m_loaders;
    bool m_loading = false;
};
