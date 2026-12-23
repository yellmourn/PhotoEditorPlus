#include "Pdf.h"

#include <QColor>
#include <QCoreApplication>
#include <QFile>
#include <QLibrary>
#include <QMutex>

#include <algorithm>
#include <cmath>

namespace {
// The few functions we need, by their published names (fpdfview.h, fpdf_text.h).
struct Lib {
    void (*init)() = nullptr;
    void* (*load)(const void*, int, const char*) = nullptr;
    unsigned long (*lastError)() = nullptr;
    int (*count)(void*) = nullptr;
    int (*pageSize)(void*, int, double*, double*) = nullptr;
    void* (*page)(void*, int) = nullptr;
    void (*closePage)(void*) = nullptr;
    void (*close)(void*) = nullptr;
    void* (*bitmap)(int, int, int, void*, int) = nullptr;
    int (*fill)(void*, int, int, int, int, unsigned long) = nullptr;
    void (*draw)(void*, void*, int, int, int, int, int, int) = nullptr;
    void (*freeBitmap)(void*) = nullptr;
    void* (*textPage)(void*) = nullptr;
    int (*textCount)(void*) = nullptr;
    int (*textGet)(void*, int, int, unsigned short*) = nullptr;
    void (*closeText)(void*) = nullptr;
    bool ok = false;
};

QMutex& lock() // PDFium does one thing at a time
{
    static QMutex m;
    return m;
}

const Lib& lib()
{
    static const Lib l = [] {
        Lib r;
        const QString dir = QCoreApplication::applicationDirPath();
        QStringList names{dir + "/pdfium/pdfium"};
        if (const QString given = qEnvironmentVariable("PEP_PDFIUM"); !given.isEmpty())
            names.prepend(given);
        static QLibrary q;
        for (const QString& n : names) {
            q.setFileName(n);
            if (q.load())
                break;
        }
        if (!q.isLoaded())
            return r;
        bool all = true;
        auto get = [&](auto& f, const char* name) {
            f = reinterpret_cast<std::remove_reference_t<decltype(f)>>(q.resolve(name));
            all = all && f;
        };
        get(r.init, "FPDF_InitLibrary");
        get(r.load, "FPDF_LoadMemDocument");
        get(r.lastError, "FPDF_GetLastError");
        get(r.count, "FPDF_GetPageCount");
        get(r.pageSize, "FPDF_GetPageSizeByIndex");
        get(r.page, "FPDF_LoadPage");
        get(r.closePage, "FPDF_ClosePage");
        get(r.close, "FPDF_CloseDocument");
        get(r.bitmap, "FPDFBitmap_CreateEx");
        get(r.fill, "FPDFBitmap_FillRect");
        get(r.draw, "FPDF_RenderPageBitmap");
        get(r.freeBitmap, "FPDFBitmap_Destroy");
        get(r.textPage, "FPDFText_LoadPage");
        get(r.textCount, "FPDFText_CountChars");
        get(r.textGet, "FPDFText_GetText");
        get(r.closeText, "FPDFText_ClosePage");
        if (all)
            r.init();
        r.ok = all;
        return r;
    }();
    return l;
}
} // namespace

bool Pdf::available()
{
    // Only whether the file is there: loading it can wait until there is a PDF.
    static const bool there = [] {
        const QString dir = QCoreApplication::applicationDirPath() + "/pdfium/";
        return QFile::exists(dir + "pdfium.dll") || QFile::exists(dir + "libpdfium.so") || !qEnvironmentVariable("PEP_PDFIUM").isEmpty();
    }();
    return there;
}

std::shared_ptr<Pdf> Pdf::open(const QByteArray& file, const QString& password, Result* result)
{
    if (result)
        *result = Broken;
    if (!available())
        return nullptr;
    QMutexLocker g(&lock());
    if (!lib().ok)
        return nullptr;
    std::shared_ptr<Pdf> p(new Pdf, [](Pdf* d) { delete d; });
    p->m_data = file;
    p->m_doc = lib().load(p->m_data.constData(), int(p->m_data.size()), password.isEmpty() ? nullptr : password.toUtf8().constData());
    if (!p->m_doc) {
        if (result && lib().lastError() == 4)
            *result = NeedsPassword;
        g.unlock(); // (p's end takes the lock again)
        return nullptr;
    }
    p->m_pages = lib().count(p->m_doc);
    if (result)
        *result = p->m_pages > 0 ? Ok : Broken;
    return p;
}

Pdf::~Pdf()
{
    if (!m_doc)
        return;
    QMutexLocker g(&lock());
    lib().close(m_doc);
}

QSizeF Pdf::size(int page) const
{
    QMutexLocker g(&lock());
    double w = 0, h = 0;
    lib().pageSize(m_doc, page, &w, &h);
    return {w, h};
}

QImage Pdf::render(int page, double dpi, const QColor& background) const
{
    const QSizeF s = size(page) * (dpi / 72);
    const int w = std::max(1, int(std::lround(s.width()))), h = std::max(1, int(std::lround(s.height())));
    if (double(w) * h > 1.2e9 || w > 60000 || h > 60000)
        return {};
    QImage img(w, h, QImage::Format_ARGB32);
    if (img.isNull())
        return {};
    QMutexLocker g(&lock());
    void* p = lib().page(m_doc, page);
    if (!p)
        return {};
    // 4 = BGRA, which is how ARGB32 lies in memory.
    void* b = lib().bitmap(w, h, 4, img.bits(), int(img.bytesPerLine()));
    if (b) {
        lib().fill(b, 0, 0, w, h, background.rgba());
        lib().draw(b, p, 0, 0, w, h, 0, 0x01 | 0x800); // with notes and filled forms, as when printing
        lib().freeBitmap(b);
    }
    lib().closePage(p);
    return b ? img.convertToFormat(QImage::Format_ARGB32_Premultiplied) : QImage();
}

QString Pdf::text(int page) const
{
    QMutexLocker g(&lock());
    void* p = lib().page(m_doc, page);
    if (!p)
        return {};
    QString out;
    if (void* t = lib().textPage(p)) {
        const int n = lib().textCount(t);
        if (n > 0) {
            QVector<unsigned short> buffer(n + 1);
            const int got = lib().textGet(t, 0, n, buffer.data());
            out = QString::fromUtf16(reinterpret_cast<const char16_t*>(buffer.constData()), std::max(0, got - 1));
        }
        lib().closeText(t);
    }
    lib().closePage(p);
    return out;
}
