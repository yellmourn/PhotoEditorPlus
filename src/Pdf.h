#pragma once

#include <QByteArray>
#include <QImage>
#include <QSizeF>
#include <QString>

#include <memory>

// Reads PDF files (and .ai files, which hold a PDF) with PDFium, the reader inside Chrome. The library is
// a file beside the program (pdfium/pdfium.dll) that is loaded when it is needed; without it available()
// is false and PDF files are not offered.
class Pdf
{
public:
    static bool available();
    enum Result { Ok, NeedsPassword, Broken };
    static std::shared_ptr<Pdf> open(const QByteArray& file, const QString& password, Result* result);
    ~Pdf();

    int pages() const { return m_pages; }
    QSizeF size(int page) const;                        // in points (1/72 inch)
    // `background` transparent = only what is printed. ARGB32 premultiplied.
    QImage render(int page, double dpi, const QColor& background = Qt::white) const;
    QString text(int page) const;

private:
    Pdf() = default;
    QByteArray m_data;                                  // PDFium reads from it as long as it is open
    void* m_doc = nullptr;
    int m_pages = 0;
};
