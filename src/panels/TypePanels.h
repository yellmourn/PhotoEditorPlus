#pragma once

#include "TextEngine.h"

#include <QWidget>

#include <vector>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QFontComboBox;
class QToolButton;

namespace TypeUi {
// Fills a combo with the faces (Regular, Bold...) of a font family.
void fillStyles(QComboBox* combo, const QString& family, const QString& current);
// Editable size combo ("12 pt") helpers.
QComboBox* makeSizeCombo(QWidget* parent);
void setSizeText(QComboBox* combo, double pt);
double sizeFromText(const QString& text, double fallback);
QIcon colorIcon(const QColor& c, const QSize& size = QSize(30, 16));
QStringList antiAliasNames();
}

// Window > Character: font, size, leading, tracking, scaling, color and styles for type.
class CharacterPanel : public QWidget
{
    Q_OBJECT
public:
    explicit CharacterPanel(QWidget* parent = nullptr);
    void setState(const CharStyle& s, int antiAlias);
    // Shorter version for the Properties panel: without the rarely used rows (scale, OpenType, anti-aliasing...).
    void setCompact(bool compact);

signals:
    void charEdited(int field, const QVariant& value); // CharField
    void antiAliasEdited(int antiAlias);

private:
    QFontComboBox* m_family;
    QComboBox* m_style;
    QComboBox* m_size;
    QComboBox* m_leading;
    QComboBox* m_kerning;
    QComboBox* m_tracking;
    QDoubleSpinBox* m_vScale;
    QDoubleSpinBox* m_hScale;
    QDoubleSpinBox* m_baseline;
    QToolButton* m_color;
    QToolButton* m_flags[8];
    QToolButton* m_ot[9];
    QComboBox* m_ss;
    QToolButton* m_axesBtn;
    QToolButton* m_browse;
    QComboBox* m_aa;
    QComboBox* m_tsume;
    QToolButton* m_tcy;
    QToolButton* m_rotate;
    std::vector<QWidget*> m_more; // hidden in the compact version
    CharStyle m_state;
    void showAxesPopup();
};

// Window > Paragraph: alignment, indents and spacing.
class ParagraphPanel : public QWidget
{
    Q_OBJECT
public:
    explicit ParagraphPanel(QWidget* parent = nullptr);
    void setState(const ParaStyle& s);
    void setCompact(bool compact); // alignment and lists only

signals:
    void paraEdited(int field, const QVariant& value); // ParaField

private:
    QToolButton* m_align[7];
    QDoubleSpinBox* m_left;
    QDoubleSpinBox* m_right;
    QDoubleSpinBox* m_first;
    QDoubleSpinBox* m_before;
    QDoubleSpinBox* m_after;
    QCheckBox* m_hyphenate;
    QComboBox* m_list;
    QComboBox* m_direction;
    QComboBox* m_kinsoku;
    QComboBox* m_mojikumi;
    std::vector<QWidget*> m_more;
};
