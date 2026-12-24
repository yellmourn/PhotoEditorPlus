#pragma once

#include "Pages.h"

#include <QDialog>

class QButtonGroup;
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;

// Image > Pages > Add Pages.
class AddPagesDialog : public QDialog
{
    Q_OBJECT
public:
    explicit AddPagesDialog(const Document* d, QWidget* parent = nullptr);
    int howMany() const;
    int at() const;             // the place the first of them gets
    quint64 master() const;     // 0 = none

private:
    const Document* m_doc;
    QSpinBox* m_count;
    QComboBox* m_where;
    QSpinBox* m_page;
    QComboBox* m_master;
};

// Image > Pages > Export Pages: which pages, side by side or not, as a PDF or as pictures.
class ExportPagesDialog : public QDialog
{
    Q_OBJECT
public:
    enum Format { Pdf, Png, Jpeg };
    explicit ExportPagesDialog(const Document* d, QWidget* parent = nullptr);
    Format format() const;
    std::vector<int> pages() const; // empty = what is typed makes no sense
    Pages::Layout layout() const;
    int quality() const;

    // For checks.
    void choose(Format f, Pages::Layout l, const QString& range);

private:
    void update();
    const Document* m_doc;
    QComboBox* m_format;
    QButtonGroup* m_which;
    QLineEdit* m_range;
    QComboBox* m_layout;
    QSpinBox* m_quality;
    QLabel* m_qualityLabel;
    QLabel* m_note;
    QPushButton* m_ok;
};
