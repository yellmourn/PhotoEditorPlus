#pragma once

#include <QColor>
#include <QDialog>

class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;

class NewDocumentDialog : public QDialog
{
    Q_OBJECT
public:
    NewDocumentDialog(const QString& defaultName, const QColor& backgroundColor, QWidget* parent = nullptr);

    QString documentName() const;
    int pixelWidth() const;
    int pixelHeight() const;
    double resolution() const;
    QColor fillColor() const;

private:
    void applyPreset(int index);
    void unitsChanged();
    double toPixels(double value) const;
    double fromPixels(double px) const;
    void updateSizeLabel();

    QLineEdit* m_name = nullptr;
    QComboBox* m_preset = nullptr;
    QDoubleSpinBox* m_width = nullptr;
    QDoubleSpinBox* m_height = nullptr;
    QComboBox* m_units = nullptr;
    QDoubleSpinBox* m_resolution = nullptr;
    QComboBox* m_background = nullptr;
    QLabel* m_sizeLabel = nullptr;
    QColor m_bgColor;
    int m_currentUnit = 0;
    bool m_updating = false;
};
