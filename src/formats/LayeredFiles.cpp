#include "LayeredFiles.h"

#include "../Document.h"
#include "../Layer.h"
#include "DocReader.h"

#include <QFileInfo>
#include <QPainter>

#include <memory>

namespace LayeredFiles {

const QList<Format>& formats()
{
    static const QList<Format> list = {
        {"Krita", {"kra", "krz"}},
        {"Paint.NET", {"pdn"}},
        {"Clip Studio Paint", {"clip"}},
        {"Affinity", {"afphoto", "afdesign", "afpub", "af", "aftemplate"}, true},
        {"InDesign", {"indd", "indt", "idml"}, true},
        {"CorelDRAW", {"cdr", "cdt", "cmx"}, true},
        {"EPS and PostScript", {"eps", "epsf", "epsi", "ps"}, true},
    };
    return list;
}

QStringList suffixes()
{
    QStringList l;
    static const bool helper = DocReader::available();
    for (const Format& f : formats())
        if (helper || !f.needsHelper)
            l += f.suffixes;
    return l;
}

bool handles(const QString& path)
{
    return suffixes().contains(QFileInfo(path).suffix().toLower());
}

bool needsMissingHelper(const QString& suffix)
{
    if (suffixes().contains(suffix))
        return false;
    return std::any_of(formats().begin(), formats().end(), [&](const Format& f) { return f.suffixes.contains(suffix); });
}

QString fileFilter()
{
    QStringList l;
    const QStringList here = suffixes();
    for (const Format& f : formats())
        if (here.contains(f.suffixes[0]))
            l << f.name + " (*." + f.suffixes.join(" *.") + ")";
    return l.join(";;");
}

namespace {

LayerPtr previewLayer(const QImage& img, const QSize& size)
{
    const QImage big = img.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    return Layer::createPixelLayer("Preview from the File", big.convertToFormat(QImage::Format_ARGB32_Premultiplied));
}

// Compares what came in with the small picture the other program kept in the file. When the two look different, that
// picture comes along as a layer: shown when nothing else is there to be seen, hidden otherwise.
void checkAgainstPreview(Document* doc, const QImage& preview, const QString& program)
{
    const QSizeF a = preview.size(), b = doc->size();
    if (preview.width() < 16 || preview.height() < 16 || std::abs(a.width() * b.height() - a.height() * b.width()) > 0.04 * a.width() * b.height())
        return; // (the picture shows something else, such as one of several artboards)
    const QSize small = a.scaled(160, 160, Qt::KeepAspectRatio).toSize().expandedTo(QSize(1, 1));
    const auto onWhite = [&](const QImage& img) {
        QImage out(small, QImage::Format_RGB32);
        out.fill(Qt::white);
        QPainter p(&out);
        // (in two steps: smooth scaling straight to a tiny size skips pixels)
        p.drawImage(0, 0, img.scaled(small * 2, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).scaled(small, Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
        return out;
    };
    const QImage ours = onWhite(doc->composite8()), theirs = onWhite(preview);
    double sum = 0, ink = 0, theirInk = 0;
    for (int y = 0; y < small.height(); ++y) {
        const QRgb *o = reinterpret_cast<const QRgb*>(ours.constScanLine(y)), *t = reinterpret_cast<const QRgb*>(theirs.constScanLine(y));
        for (int x = 0; x < small.width(); ++x) {
            sum += std::abs(qRed(o[x]) - qRed(t[x])) + std::abs(qGreen(o[x]) - qGreen(t[x])) + std::abs(qBlue(o[x]) - qBlue(t[x]));
            ink += 765 - qRed(o[x]) - qGreen(o[x]) - qBlue(o[x]);
            theirInk += 765 - qRed(t[x]) - qGreen(t[x]) - qBlue(t[x]);
        }
    }
    const double n = 3.0 * small.width() * small.height();
    const bool empty = ink / n < 0.2 && theirInk / n > 1;
    if (!empty && sum / n < 10)
        return;
    const LayerPtr l = previewLayer(preview, doc->size());
    l->visible = empty;
    doc->root()->addChild(l);
    doc->loadWarnings() << (empty ? QString("Nothing of this file could be shown as layers, so the small preview %1 keeps in it came in instead.").arg(program)
                                  : QString("Some of this file looks different from how %1 shows it. The preview %1 keeps in the file is there as a hidden "
                                            "layer on top, “Preview from the File”, to compare.").arg(program));
    doc->refresh();
}

Document* withPreview(Document* doc, const QString& path, const QString& program, QString* error, QObject* parent)
{
    const QImage small = preview(path);
    if (small.isNull())
        return doc;
    if (doc) {
        if (!doc->pageList() || doc->pageList()->pages.size() < 2)
            checkAgainstPreview(doc, small, program);
        return doc;
    }
    auto only = std::make_unique<Document>(small.size(), parent);
    const LayerPtr l = previewLayer(small, small.size());
    only->root()->addChild(l);
    only->setActiveLayer(l.get());
    only->loadWarnings() << (error ? *error + " " : QString()) + QString("Only the small preview %1 keeps in the file came in.").arg(program);
    only->refresh();
    return only.release();
}

} // namespace

Document* read(const QString& path, QString* error, QObject* parent)
{
    const QString s = QFileInfo(path).suffix().toLower();
    if (s == "kra" || s == "krz")
        return readKrita(path, error, parent);
    if (s == "pdn")
        return readPaintNet(path, error, parent);
    if (s == "clip")
        return withPreview(readClipStudio(path, error, parent), path, "Clip Studio Paint", error, parent);
    if (s == "eps" || s == "epsf" || s == "epsi" || s == "ps")
        return DocReader::readEps(path, error, parent);
    for (const Format& f : formats())
        if (f.suffixes.contains(s))
            return withPreview(DocReader::read(path, error, parent), path, f.name, error, parent);
    if (error)
        *error = "This kind of file can't be opened.";
    return nullptr;
}

QImage preview(const QString& path)
{
    const QString s = QFileInfo(path).suffix().toLower();
    if (s == "kra" || s == "krz")
        return previewKrita(path);
    if (s == "pdn")
        return previewPaintNet(path);
    if (s == "clip")
        return previewClipStudio(path);
    return suffixes().contains(s) ? DocReader::preview(path) : QImage();
}

} // namespace LayeredFiles
