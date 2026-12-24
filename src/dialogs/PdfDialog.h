#pragma once

#include "Pdf.h"

#include <QDialog>
#include <QList>

class QButtonGroup;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QListWidget;

// Opening a PDF: which pages, how large, and as what.
class PdfDialog : public QDialog
{
    Q_OBJECT
public:
    PdfDialog(std::shared_ptr<Pdf> pdf, const QString& name, QWidget* parent = nullptr);
    QList<int> pages() const;
    double dpi() const;
    bool asLayers() const;              // one document with a layer for each page
    bool asPages() const;               // one document with the same pages
    bool transparent() const;
    // Asks for the password when there is one. Null when the file can't be read or the person gave up.
    static std::shared_ptr<Pdf> load(const QString& path, QWidget* parent, QString* why);

private:
    void refresh();
    void drawNext();
    std::shared_ptr<Pdf> m_pdf;
    QListWidget* m_list;
    QDoubleSpinBox* m_dpi;
    QComboBox* m_as;
    QCheckBox* m_clear;
    QLabel* m_size;
    QPushButton* m_ok;
    int m_next = 0;
};
