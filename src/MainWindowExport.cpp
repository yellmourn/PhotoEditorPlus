// File menu: Export submenu (Quick Export, Save for Web, artboards/layers/comps to files),
// Save a Copy, and printing.
#include "MainWindow.h"

#include "Animation.h"
#include "CanvasView.h"
#include "Compositor.h"
#include "Document.h"
#include "FileFormats.h"
#include "GifWriter.h"
#include "ImageOps.h"
#include "Layer.h"
#include "LayerComps.h"
#include "dialogs/SaveForWebDialog.h"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPrintDialog>
#include <QImageWriter>
#include <QPrintPreviewDialog>
#include <QPrintPreviewWidget>
#include <QPrinter>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QStandardPaths>
#include <QStatusBar>
#include <QToolBar>
#include <QVBoxLayout>

#include <cmath>

namespace {

QString docBase(Document* d)
{
    if (!d->isUntitled())
        return QFileInfo(d->filePath()).completeBaseName();
    return QFileInfo(d->displayName()).completeBaseName();
}

QString docDir(Document* d)
{
    if (!d->isUntitled())
        return QFileInfo(d->filePath()).absolutePath();
    return QSettings().value("lastSaveDir", QStandardPaths::writableLocation(QStandardPaths::PicturesLocation)).toString();
}

QString safeName(QString n)
{
    static const QString bad = "\\/:*?\"<>|";
    for (QChar& c : n)
        if (bad.contains(c) || c < QChar(32))
            c = '_';
    return n.trimmed().isEmpty() ? QString("Untitled") : n.trimmed();
}

// Writes one image in the chosen format (PNG, JPEG, TIFF, WebP, Targa, PDF, BMP, GIF).
bool writeImage(QImage img, const QString& path, int quality, double dpi, QString* why)
{
    const QString suffix = QFileInfo(path).suffix().toLower();
    if (suffix == "tga")
        return FileFormats::writeTga(img, path, why);
    if (suffix == "pdf")
        return FileFormats::writePdf(img, dpi, path, why);
    if (suffix == "jpg" || suffix == "jpeg" || suffix == "bmp") {
        QImage flat(img.size(), QImage::Format_RGB32);
        flat.fill(Qt::white);
        QPainter p(&flat);
        p.drawImage(0, 0, img);
        p.end();
        img = flat;
    } else {
        img = img.convertToFormat(QImage::Format_ARGB32);
    }
    QImage out = img;
    const int dpm = qRound(dpi / 0.0254);
    out.setDotsPerMeterX(dpm);
    out.setDotsPerMeterY(dpm);
    if (suffix == "gif")
        return Gif::write(path, {out}, {0}, Gif::Options(), why);
    QImageWriter w(path);
    w.setQuality(quality);
    if (!w.write(out)) {
        if (why)
            *why = w.errorString();
        return false;
    }
    return true;
}

QImage trimmed(const QImage& img)
{
    QRect r;
    for (int y = 0; y < img.height(); ++y) {
        const QRgb* l = reinterpret_cast<const QRgb*>(img.constScanLine(y));
        for (int x = 0; x < img.width(); ++x)
            if (qAlpha(l[x]))
                r |= QRect(x, y, 1, 1);
    }
    return r.isEmpty() ? img : img.copy(r);
}

// The folder / prefix / format dialog shared by the "… to Files" commands.
struct ToFilesOptions {
    QString folder, prefix, ext = "png";
    int quality = 90;
    bool visibleOnly = true;
    bool trim = false;
};

bool askToFiles(QWidget* parent, const QString& title, const QString& defaultPrefix, ToFilesOptions& o, bool layerOptions)
{
    QSettings s;
    QDialog dlg(parent);
    dlg.setWindowTitle(title);
    auto* folder = new QLineEdit(s.value("toFiles/folder", o.folder).toString(), &dlg);
    auto* browse = new QPushButton("Browse…", &dlg);
    auto* frow = new QHBoxLayout;
    frow->addWidget(folder, 1);
    frow->addWidget(browse);
    QObject::connect(browse, &QPushButton::clicked, &dlg, [&dlg, folder] {
        const QString d = QFileDialog::getExistingDirectory(&dlg, "Destination", folder->text());
        if (!d.isEmpty())
            folder->setText(d);
    });
    auto* prefix = new QLineEdit(defaultPrefix, &dlg);
    auto* format = new QComboBox(&dlg);
    const QStringList exts = {"png", "jpg", "tif", "webp", "tga", "bmp", "pdf"};
    format->addItems({"PNG", "JPEG", "TIFF", "WebP", "Targa", "BMP", "PDF"});
    format->setCurrentIndex(std::max(0, int(exts.indexOf(s.value("toFiles/ext", "png").toString()))));
    auto* quality = new QSpinBox(&dlg);
    quality->setRange(1, 100);
    quality->setValue(s.value("toFiles/quality", 90).toInt());
    auto* visible = new QCheckBox("Visible Layers Only", &dlg);
    visible->setChecked(true);
    auto* trim = new QCheckBox("Trim Layers (cut away empty edges)", &dlg);
    trim->setChecked(s.value("toFiles/trim", false).toBool());
    auto* form = new QFormLayout;
    form->addRow("Destination:", frow);
    form->addRow("File Name Prefix:", prefix);
    form->addRow("File Type:", format);
    form->addRow("Quality (JPEG/WebP):", quality);
    if (layerOptions) {
        form->addRow("", visible);
        form->addRow("", trim);
    }
    auto* box = new QDialogButtonBox(QDialogButtonBox::Cancel, &dlg);
    box->addButton("Run", QDialogButtonBox::AcceptRole);
    QObject::connect(box, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    QObject::connect(box, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    auto* lay = new QVBoxLayout(&dlg);
    lay->addLayout(form);
    lay->addWidget(box);
    dlg.resize(520, dlg.sizeHint().height());
    if (dlg.exec() != QDialog::Accepted)
        return false;
    o.folder = folder->text();
    o.prefix = prefix->text();
    o.ext = exts[format->currentIndex()];
    o.quality = quality->value();
    o.visibleOnly = visible->isChecked();
    o.trim = trim->isChecked();
    if (!QDir().mkpath(o.folder)) {
        QMessageBox::warning(parent, title, "The destination folder can't be created.");
        return false;
    }
    s.setValue("toFiles/folder", o.folder);
    s.setValue("toFiles/ext", o.ext);
    s.setValue("toFiles/quality", o.quality);
    s.setValue("toFiles/trim", o.trim);
    return true;
}

// Renders the document with only `keep` (and its parents) visible.
QImage renderAlone(Document* d, const Layer* keep, bool forceVisible)
{
    LayerPtr tree = d->root()->shallowClone();
    Layer* target = nullptr;
    ImageOps::forEachLayer(tree.get(), [&](Layer* l) {
        if (l->id() == keep->id())
            target = l;
    });
    if (!target)
        return {};
    std::function<void(Layer*)> hideOthers = [&](Layer* parent) {
        for (const LayerPtr& c : parent->children) {
            bool contains = false;
            for (const Layer* p = target; p; p = p->parent)
                if (p == c.get())
                    contains = true;
            if (c.get() == target) {
                if (forceVisible)
                    c->visible = true;
            } else if (contains) {
                c->visible = true;
                hideOthers(c.get());
            } else {
                c->visible = false;
            }
        }
    };
    hideOthers(tree.get());
    return Compositor::render(*tree, d->size());
}

} // namespace

void MainWindow::createExportMenu(QMenu* file)
{
    auto doc = [this](QAction* a) { m_docActions << a; return a; };
    QMenu* exp = file->addMenu("Expor&t");
    doc(exp->addAction("Quick Export as PNG", QKeySequence("Shift+Ctrl+'"), this, [this] { quickExport(); }));
    doc(exp->addAction("&Export As…", QKeySequence("Alt+Shift+Ctrl+W"), this, [this] { saveDocumentAs(currentView(), true); }));
    exp->addSeparator();
    doc(exp->addAction("Artboards to Files…", this, [this] { exportToFiles(0); }));
    doc(exp->addAction("Layer Comps to Files…", this, [this] { exportToFiles(1); }));
    doc(exp->addAction("Layers to Files…", this, [this] { exportToFiles(2); }));
    exp->addSeparator();
    doc(exp->addAction("Save for &Web (Legacy)…", QKeySequence("Alt+Shift+Ctrl+S"), this, [this] { saveForWeb(); }));
    doc(exp->addAction("&Render Video…", this, [this] { renderVideo(); }));
}

void MainWindow::createPrintMenu(QMenu* file)
{
    m_docActions << file->addAction("&Print…", QKeySequence("Ctrl+P"), this, [this] { printDocument(false); });
    m_docActions << file->addAction("Print One Cop&y", QKeySequence("Alt+Shift+Ctrl+P"), this, [this] { printDocument(true); });
}

void MainWindow::quickExport()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    Document* d = v->document();
    QString path = QDir(docDir(d)).filePath(docBase(d) + ".png");
    if (QFileInfo::exists(path) && d->isUntitled())
        path = QDir(docDir(d)).filePath(docBase(d) + " copy.png");
    QString why;
    if (!writeImage(d->image(), path, 92, d->dpi(), &why)) {
        QMessageBox::warning(this, "Quick Export", "Couldn't export: " + why);
        return;
    }
    statusBar()->showMessage("Exported " + QDir::toNativeSeparators(path), 6000);
}

void MainWindow::saveForWeb()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    std::vector<double> delays;
    const std::vector<QImage> frames = Anim::renderAll(d, &delays);
    SaveForWebDialog dlg(frames, delays, Anim::loops(d), QDir(docDir(d)).filePath(docBase(d)), this);
    if (dlg.exec() == QDialog::Accepted)
        statusBar()->showMessage("Saved for web", 4000);
}

void MainWindow::exportToFiles(int what)
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    const QString titles[] = {"Export Artboards to Files", "Export Layer Comps to Files", "Export Layers to Files"};
    const QString title = titles[what];

    // What gets exported: name + image.
    std::vector<std::pair<QString, std::function<QImage()>>> items;
    if (what == 0) {
        ImageOps::forEachLayer(d->root(), [&](Layer* l) {
            if (!l->isArtboard())
                return;
            const Layer* ab = l;
            const QRect frame = l->artboard;
            items.push_back({l->name, [d, ab, frame] { return renderAlone(d, ab, true).copy(frame); }});
        });
        if (items.empty()) {
            QMessageBox::information(this, title, "This document has no artboards. Make one with Layer › New › Artboard.");
            return;
        }
    } else if (what == 1) {
        for (int i = 0; i < LayerComps::count(d); ++i)
            items.push_back({LayerComps::at(d, i).value("name").toString(), [d, i] { return LayerComps::render(d, i); }});
        if (items.empty()) {
            QMessageBox::information(this, title, "This document has no layer comps (Window › Layer Comps).");
            return;
        }
    }

    ToFilesOptions o;
    o.folder = docDir(d);
    if (!askToFiles(this, title, docBase(d), o, what == 2))
        return;
    if (what == 2) {
        ImageOps::forEachLayer(d->root(), [&](Layer* l) {
            if (l->isGroup || (o.visibleOnly && !l->visible))
                return;
            for (const Layer* p = l->parent; p && p != d->root(); p = p->parent)
                if (o.visibleOnly && !p->visible)
                    return;
            const Layer* layer = l;
            const bool trim = o.trim;
            items.push_back({l->name, [d, layer, trim] {
                                 QImage img = renderAlone(d, layer, true);
                                 return trim ? trimmed(img) : img;
                             }});
        });
    }

    QApplication::setOverrideCursor(Qt::WaitCursor);
    int done = 0;
    QStringList failed;
    QSet<QString> used;
    for (size_t i = 0; i < items.size(); ++i) {
        QString name = safeName(QString("%1_%2_%3").arg(o.prefix).arg(i, 4, 10, QChar('0')).arg(items[i].first));
        if (what == 0)
            name = safeName(o.prefix.isEmpty() ? items[i].first : o.prefix + "_" + items[i].first);
        while (used.contains(name.toLower()))
            name += "_";
        used.insert(name.toLower());
        const QString path = QDir(o.folder).filePath(name + "." + o.ext);
        QString why;
        if (writeImage(items[i].second(), path, o.quality, d->dpi(), &why))
            ++done;
        else
            failed << items[i].first + ": " + why;
        QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
    }
    QApplication::restoreOverrideCursor();
    if (!failed.isEmpty())
        QMessageBox::warning(this, title, QString("%1 files saved. These failed:\n\n%2").arg(done).arg(failed.join("\n")));
    else
        statusBar()->showMessage(QString("%1 files saved to %2").arg(done).arg(QDir::toNativeSeparators(o.folder)), 6000);
}

void MainWindow::printDocument(bool oneCopy)
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    const QImage img = d->image();
    const double dpi = d->dpi() > 0 ? d->dpi() : 72;
    QSettings s;
    bool fit = s.value("print/fit", false).toBool();

    QPrinter printer(QPrinter::HighResolution);
    printer.setDocName(d->displayName());
    printer.setPageOrientation(img.width() > img.height() ? QPageLayout::Landscape : QPageLayout::Portrait);
    auto paint = [&img, dpi, &fit](QPrinter* p) {
        QPainter painter(p);
        const QRectF page = p->pageLayout().paintRectPixels(p->resolution());
        // Print size from the document resolution, or scaled to fit the page.
        QSizeF size(img.width() / dpi * p->resolution(), img.height() / dpi * p->resolution());
        if (fit || size.width() > page.width() || size.height() > page.height())
            size.scale(page.size(), Qt::KeepAspectRatio);
        const QRectF target(QPointF((page.width() - size.width()) / 2, (page.height() - size.height()) / 2), size);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.drawImage(target, img);
    };
    if (oneCopy) {
        paint(&printer);
        statusBar()->showMessage("Sent to " + printer.printerName(), 5000);
        return;
    }
    QPrintPreviewDialog preview(&printer, this);
    preview.setWindowTitle("Print – " + d->displayName());
    preview.resize(1000, 760);
    connect(&preview, &QPrintPreviewDialog::paintRequested, this, paint);
    if (QToolBar* bar = preview.findChild<QToolBar*>()) {
        bar->addSeparator();
        QAction* fitAction = bar->addAction("Scale to Fit Media");
        fitAction->setCheckable(true);
        fitAction->setChecked(fit);
        connect(fitAction, &QAction::toggled, &preview, [&fit, &preview](bool on) {
            fit = on;
            if (auto* w = preview.findChild<QPrintPreviewWidget*>())
                w->updatePreview();
        });
    }
    preview.exec();
    s.setValue("print/fit", fit);
}
