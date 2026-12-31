// File menu: Export submenu (Quick Export, Save for Web, artboards/layers/comps to files),
// Save a Copy, and printing.
#include "MainWindow.h"
#include "Watermark.h"
#include "cloud/CloudSync.h"

#include "BoxFormats.h"
#include "ExportFiles.h"
#include "Pages.h"
#include "PhotoInfo.h"
#include "dialogs/FileInfoDialog.h"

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
#include "SafeFile.h"

#include <QBuffer>
#include <QHeaderView>
#include <QLabel>
#include <QBoxLayout>
#include <QTableWidget>
#include <QTimer>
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
#include <numeric>

namespace ExportFiles {

QString docBase(Document* d)
{
    if (!d->isUntitled())
        return QFileInfo(d->filePath()).completeBaseName();
    return QFileInfo(d->displayName()).completeBaseName();
}

QString docDir(Document* d)
{
    if (!d->isUntitled() && !CloudSync::instance()->isLinked(d->filePath())) // (a cloud file's working copy lives out of sight)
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
bool writeImage(QImage img, const QString& path, int quality, double dpi, QString* why, const std::vector<PsdKeep::Resource>& info)
{
    const QString suffix = QFileInfo(path).suffix().toLower();
    if (BoxFormats::handles(suffix))
        return BoxFormats::write(img, path, quality, {{}, PhotoInfo::exif(info, img.size()), PhotoInfo::xmp(info)}, why);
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
    return SafeFile::replace(path, [&](const QString& file) {
        {
            QImageWriter w(file);
            w.setQuality(quality);
            if (!w.write(out)) {
                if (why)
                    *why = w.errorString();
                return false;
            }
        }
        if (!info.empty() && PhotoInfo::canHold(suffix))
            PhotoInfo::embed(file, info, img.size());
        return true;
    }, why);
}

} // namespace ExportFiles

using namespace ExportFiles;

namespace {

// Which of the photo's notes go along: 0 none, 1 author and copyright, 2 everything.
std::vector<PsdKeep::Resource> infoFor(Document* d, int level)
{
    if (!d->root()->psdKeep || level <= 0)
        return {};
    return level == 1 ? PhotoInfo::copyrightOnly(d->root()->psdKeep->resources) : d->root()->psdKeep->resources;
}

} // namespace

namespace ExportFiles {
QRect visibleRect(const QImage& img)
{
    int x0 = img.width(), y0 = -1, x1 = -1, y1 = -1;
    for (int y = 0; y < img.height(); ++y) {
        const QRgb* l = reinterpret_cast<const QRgb*>(img.constScanLine(y));
        int a = 0, b = img.width() - 1;
        while (a <= b && !qAlpha(l[a]))
            ++a;
        if (a > b)
            continue;
        while (!qAlpha(l[b]))
            --b;
        x0 = std::min(x0, a);
        x1 = std::max(x1, b);
        y0 = y0 < 0 ? y : y0;
        y1 = y;
    }
    return x1 < 0 ? QRect() : QRect(QPoint(x0, y0), QPoint(x1, y1));
}

QImage trimmed(const QImage& img)
{
    const QRect r = visibleRect(img);
    return r.isEmpty() ? img : img.copy(r);
}

} // namespace ExportFiles

namespace {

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
    QStringList exts = {"png", "jpg", "tif", "webp", "tga", "bmp", "pdf"};
    format->addItems({"PNG", "JPEG", "TIFF", "WebP", "Targa", "BMP", "PDF"});
    if (BoxFormats::canWrite()) {
        exts << "avif" << "heic" << "jxl";
        format->addItems({"AVIF", "HEIC", "JPEG XL"});
    }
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
    form->addRow("Quality:", quality);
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

} // namespace

namespace ExportFiles {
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

} // namespace ExportFiles

namespace {
struct WaitCursor {
    WaitCursor() { QApplication::setOverrideCursor(Qt::WaitCursor); }
    ~WaitCursor() { QApplication::restoreOverrideCursor(); }
};

} // namespace

void MainWindow::createExportMenu(QMenu* file)
{
    auto doc = [this](QAction* a) { m_docActions << a; return a; };
    QMenu* exp = file->addMenu("Expor&t");
    doc(exp->addAction("Quick Export as PNG", QKeySequence("Shift+Ctrl+'"), this, [this] { quickExport(); }));
    exp->addAction("&Watermark…", this, [this] { watermarkDialog(); })->setToolTip("A text or logo to put on exported pictures");
    doc(exp->addAction("&Export As…", QKeySequence("Alt+Shift+Ctrl+W"), this, [this] { exportAs(); }));
    doc(exp->addAction("HDR Photo for Phones…", this, [this] { makerCommand("phoneHdr"); }))->setToolTip("A JPEG whose bright parts glow on newer phones and screens");
    doc(exp->addAction("Save as SVG…", this, [this] { saveAsSvg(); }))->setProperty("pepSelfRecord", true);
    exp->addSeparator();
    doc(exp->addAction("Artboards to Files…", this, [this] { exportToFiles(0); }));
    doc(exp->addAction("Layer Comps to Files…", this, [this] { exportToFiles(1); }));
    doc(exp->addAction("Layers to Files…", this, [this] { exportToFiles(2); }));
    doc(exp->addAction("Tile Map for Games…", this, [this] { pixelCommand("tileExport"); }))->setProperty("pepSelfRecord", true);
    doc(exp->addAction("Slices as Web Page…", this, [this] { exportSlices(); }));
    exp->addSeparator();
    doc(exp->addAction("Save for &Web (Legacy)…", QKeySequence("Alt+Shift+Ctrl+S"), this, [this] { saveForWeb(); }));
    doc(exp->addAction("&Render Video…", this, [this] { renderVideo(); }));
}

void MainWindow::createPrintMenu(QMenu* file)
{
    m_docActions << file->addAction("File &Info…", QKeySequence("Alt+Shift+Ctrl+I"), this, [this] { fileInfo(); });
    file->addSeparator();
    file->addAction("Print &Layout…", this, [this] { makerCommand("printLayout"); })->setToolTip("ID photos, or several photos and sizes on one sheet");
    m_docActions << file->addAction("&Print…", QKeySequence("Ctrl+P"), this, [this] { printDocument(false); });
    m_docActions << file->addAction("Print One Cop&y", QKeySequence("Alt+Shift+Ctrl+P"), this, [this] { printDocument(true); });
}

void MainWindow::fileInfo()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    const std::vector<PsdKeep::Resource> before = d->root()->psdKeep ? d->root()->psdKeep->resources : std::vector<PsdKeep::Resource>();
    FileInfoDialog dlg(before, d->displayName(), this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    const std::vector<PsdKeep::Resource> after = dlg.result();
    if (std::equal(before.begin(), before.end(), after.begin(), after.end(), [](const auto& a, const auto& b) { return a.id == b.id && a.data == b.data; }))
        return;
    auto keep = d->root()->psdKeep ? std::make_shared<PsdKeep>(*d->root()->psdKeep) : std::make_shared<PsdKeep>();
    if (!d->root()->psdKeep)
        keep->docSize = d->size();
    keep->resources = after;
    d->root()->psdKeep = keep;
    d->commit("File Info");
}

// File > Export > Export As: format, quality, size, and several scales at once (e.g. 1x and @2x).
void MainWindow::exportAs()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    const QImage full = d->image().copy();
    QSettings st;

    QDialog dlg(this);
    dlg.setWindowTitle("Export As");
    dlg.resize(820, 520);
    auto* preview = new QLabel(&dlg);
    preview->setAlignment(Qt::AlignCenter);
    preview->setMinimumSize(360, 360);
    preview->setStyleSheet("background: #1e1e1e; border: 1px solid #3a3a3a;");
    auto* info = new QLabel(&dlg);
    info->setStyleSheet("color: #9a9a9a;");

    auto* format = new QComboBox(&dlg);
    QStringList formats = {"PNG", "JPG", "GIF"};
    const auto supported = QImageWriter::supportedImageFormats();
    if (supported.contains("webp"))
        formats << "WEBP";
    if (supported.contains("tiff"))
        formats << "TIFF";
    if (BoxFormats::canWrite())
        formats << "AVIF" << "HEIC" << "JXL";
    format->addItems(formats);
    format->setCurrentText(st.value("exportAs/format", "PNG").toString());
    auto* quality = new QSpinBox(&dlg);
    quality->setRange(1, 100);
    quality->setSuffix(" %");
    quality->setValue(st.value("exportAs/quality", 85).toInt());
    auto* transparency = new QCheckBox("Transparency", &dlg);
    transparency->setChecked(st.value("exportAs/transparency", true).toBool());
    auto* scale = new QSpinBox(&dlg);
    scale->setRange(1, 1000);
    scale->setSuffix(" %");
    scale->setValue(100);
    auto* width = new QSpinBox(&dlg);
    width->setRange(1, 100000);
    width->setSuffix(" px");
    width->setValue(full.width());
    auto* height = new QSpinBox(&dlg);
    height->setRange(1, 100000);
    height->setSuffix(" px");
    height->setValue(full.height());
    auto* resample = new QComboBox(&dlg);
    resample->addItems({"Bicubic (smooth)", "Nearest Neighbor (hard edges)"});

    auto* metadata = new QComboBox(&dlg);
    metadata->addItems({"None", "Author and Copyright", "All"});
    metadata->setCurrentIndex(std::clamp(st.value("exportAs/metadata", 1).toInt(), 0, 2));
    metadata->setToolTip("Which of the photo's notes go into the file. \"All\" includes camera details and, if noted, where it was taken.");

    // Scale All: one row per extra file.
    auto* scales = new QTableWidget(0, 2, &dlg);
    scales->setHorizontalHeaderLabels({"Size", "Suffix"});
    scales->horizontalHeader()->setStretchLastSection(true);
    scales->verticalHeader()->hide();
    scales->setMinimumHeight(120);
    auto addRow = [scales](double factor, const QString& suffix) {
        const int r = scales->rowCount();
        scales->insertRow(r);
        auto* box = new QComboBox(scales);
        for (const char* f : {"0.5x", "0.75x", "1x", "1.5x", "2x", "3x", "4x"})
            box->addItem(f, QString(f).chopped(1).toDouble());
        box->setEditable(true);
        const int idx = box->findData(factor);
        if (idx >= 0)
            box->setCurrentIndex(idx);
        else
            box->setEditText(QString::number(factor) + "x");
        scales->setCellWidget(r, 0, box);
        scales->setItem(r, 1, new QTableWidgetItem(suffix));
    };
    const QStringList saved = st.value("exportAs/scales").toStringList();
    if (saved.isEmpty()) {
        addRow(1.0, "");
    } else {
        for (const QString& e : saved) {
            const QStringList parts = e.split('|');
            addRow(parts.value(0).toDouble(), parts.value(1));
        }
    }
    auto* plus = new QPushButton("+ Add Scale", &dlg);
    auto* minus = new QPushButton("Remove", &dlg);
    QObject::connect(plus, &QPushButton::clicked, &dlg, [scales, addRow] {
        const double next = scales->rowCount() + 1.0;
        addRow(next, QString("@%1x").arg(next));
    });
    QObject::connect(minus, &QPushButton::clicked, &dlg, [scales] {
        if (scales->rowCount() > 1)
            scales->removeRow(scales->currentRow() >= 0 ? scales->currentRow() : scales->rowCount() - 1);
    });

    auto* form = new QFormLayout;
    form->addRow("Format:", format);
    form->addRow("Quality:", quality);
    form->addRow("", transparency);
    form->addRow("Scale:", scale);
    form->addRow("Width:", width);
    form->addRow("Height:", height);
    form->addRow("Resample:", resample);
    form->addRow("Metadata:", metadata);
    auto* watermark = new QCheckBox("Watermark", &dlg);
    watermark->setToolTip("Puts your watermark on the picture (set it up in File > Export > Watermark)");
    watermark->setChecked(Watermark::onExports());
    form->addRow("", watermark);
    auto* right = new QVBoxLayout;
    right->addLayout(form);
    right->addWidget(new QLabel("Scale All (one file each):", &dlg));
    right->addWidget(scales, 1);
    auto* rowButtons = new QHBoxLayout;
    rowButtons->addWidget(plus);
    rowButtons->addWidget(minus);
    rowButtons->addStretch();
    right->addLayout(rowButtons);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, &dlg);
    QPushButton* exportBtn = buttons->addButton("Export", QDialogButtonBox::AcceptRole);
    exportBtn->setDefault(true);
    right->addWidget(buttons);
    auto* left = new QVBoxLayout;
    left->addWidget(preview, 1);
    left->addWidget(info);
    auto* lay = new QHBoxLayout(&dlg);
    lay->addLayout(left, 3);
    lay->addLayout(right, 2);

    auto sizedImage = [=](double factor) {
        const QSize s(std::max(1, int(std::lround(width->value() * factor))), std::max(1, int(std::lround(height->value() * factor))));
        QImage img = s == full.size() ? full : full.scaled(s, Qt::IgnoreAspectRatio,
                                                           resample->currentIndex() == 0 ? Qt::SmoothTransformation : Qt::FastTransformation);
        if (!transparency->isChecked() || format->currentText() == "JPG") {
            QImage flat(img.size(), QImage::Format_ARGB32_Premultiplied);
            flat.fill(Qt::white);
            QPainter p(&flat);
            p.drawImage(0, 0, img);
            p.end();
            img = flat;
        }
        if (watermark->isChecked())
            img = Watermark::apply(img, Watermark::settings());
        return img;
    };
    auto refresh = [=] {
        const QString fmt = format->currentText();
        const bool boxed = BoxFormats::handles(fmt);
        quality->setEnabled(fmt == "JPG" || fmt == "WEBP" || boxed);
        metadata->setEnabled(PhotoInfo::canHold(fmt == "TIFF" ? "tif" : fmt));
        transparency->setEnabled(fmt != "JPG");
        const QImage img = sizedImage(1.0);
        // Estimated size: encode the 1x file in memory.
        QByteArray bytes;
        QBuffer buf(&bytes);
        buf.open(QIODevice::WriteOnly);
        if (boxed) { // squeezing takes too long to do on every change
            info->setText(QString("%1 x %2 px").arg(img.width()).arg(img.height()));
        } else {
            QImageWriter w(&buf, fmt == "JPG" ? QByteArray("jpg") : fmt.toLower().toLatin1());
            w.setQuality(quality->value());
            w.write(fmt == "JPG" ? img.convertToFormat(QImage::Format_RGB32) : img);
            info->setText(QString("%1 x %2 px   about %3 KB").arg(img.width()).arg(img.height())
                              .arg(std::max<qint64>(1, bytes.size() / 1024)));
        }
        const QPixmap pm = QPixmap::fromImage(img);
        preview->setPixmap(pm.scaled(preview->size() - QSize(8, 8), Qt::KeepAspectRatio, Qt::SmoothTransformation));
    };
    bool linking = false;
    QObject::connect(scale, &QSpinBox::valueChanged, &dlg, [=, &linking](int pct) {
        if (linking)
            return;
        linking = true;
        width->setValue(std::max(1, int(std::lround(full.width() * pct / 100.0))));
        height->setValue(std::max(1, int(std::lround(full.height() * pct / 100.0))));
        linking = false;
        refresh();
    });
    QObject::connect(width, &QSpinBox::valueChanged, &dlg, [=, &linking](int w) {
        if (linking)
            return;
        linking = true;
        height->setValue(std::max(1, int(std::lround(double(w) * full.height() / full.width()))));
        scale->setValue(std::max(1, int(std::lround(100.0 * w / full.width()))));
        linking = false;
        refresh();
    });
    QObject::connect(height, &QSpinBox::valueChanged, &dlg, [=, &linking](int h) {
        if (linking)
            return;
        linking = true;
        width->setValue(std::max(1, int(std::lround(double(h) * full.width() / full.height()))));
        scale->setValue(std::max(1, int(std::lround(100.0 * h / full.height()))));
        linking = false;
        refresh();
    });
    QObject::connect(format, &QComboBox::currentTextChanged, &dlg, refresh);
    QObject::connect(quality, &QSpinBox::valueChanged, &dlg, refresh);
    QObject::connect(transparency, &QCheckBox::toggled, &dlg, refresh);
    QObject::connect(watermark, &QCheckBox::toggled, &dlg, [this, watermark, refresh](bool on) {
        if (on && Watermark::settings().isEmpty() && !watermarkDialog())
            watermark->setChecked(false);
        refresh();
    });
    QObject::connect(resample, &QComboBox::currentIndexChanged, &dlg, refresh);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    QTimer::singleShot(0, &dlg, refresh);
    if (dlg.exec() != QDialog::Accepted)
        return;

    const QString fmt = format->currentText();
    const QString ext = fmt == "JPG" ? "jpg" : fmt == "TIFF" ? "tif" : fmt.toLower();
    st.setValue("exportAs/format", fmt);
    st.setValue("exportAs/quality", quality->value());
    st.setValue("exportAs/transparency", transparency->isChecked());
    st.setValue("exportAs/metadata", metadata->currentIndex());
    std::vector<std::pair<double, QString>> rows;
    QStringList keep;
    for (int r = 0; r < scales->rowCount(); ++r) {
        auto* box = static_cast<QComboBox*>(scales->cellWidget(r, 0));
        QString t = box->currentText().trimmed();
        if (t.endsWith('x'))
            t.chop(1);
        const double f = std::clamp(t.toDouble(), 0.01, 20.0);
        const QString suffix = scales->item(r, 1) ? scales->item(r, 1)->text().trimmed() : QString();
        rows.push_back({f, suffix});
        keep << QString("%1|%2").arg(f).arg(suffix);
    }
    st.setValue("exportAs/scales", keep);
    const QString base = QFileDialog::getSaveFileName(this, "Export As", QDir(docDir(d)).filePath(docBase(d) + "." + ext),
                                                      fmt + " (*." + ext + ")");
    if (base.isEmpty())
        return;
    const QFileInfo fi(base);
    int written = 0;
    const auto notes = infoFor(d, metadata->currentIndex());
    const WaitCursor wait;
    for (const auto& [factor, suffix] : rows) {
        const QString path = fi.absoluteDir().filePath(fi.completeBaseName() + suffix + "." + ext);
        QString why;
        if (!writeImage(sizedImage(factor), path, quality->value(), d->dpi() * factor, &why, notes)) {
            QMessageBox::warning(this, "Export As", "Couldn't export " + QFileInfo(path).fileName() + ": " + why);
            return;
        }
        ++written;
    }
    statusBar()->showMessage(QString("Exported %1 file(s) to %2").arg(written).arg(QDir::toNativeSeparators(fi.absolutePath())), 6000);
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
    if (!writeImage(Watermark::forExport(d->image()), path, 92, d->dpi(), &why, infoFor(d, 1))) {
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
    std::vector<QImage> frames = Anim::renderAll(d, &delays);
    if (Watermark::onExports())
        for (QImage& f : frames)
            f = Watermark::forExport(f);
    SaveForWebDialog dlg(frames, delays, Anim::loops(d), QDir(docDir(d)).filePath(docBase(d)), this);
    dlg.setPhotoInfo(infoFor(d, 1));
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
    // Documents with several pages: one after the other, spreads, or sheets to fold into a booklet.
    enum What { ThisPage, AllPages, Spreads, Booklet };
    const bool many = d->hasPages() && Pages::current(d) >= 0;
    int what = many ? std::clamp(s.value("print/pages", int(AllPages)).toInt(), 0, 3) : int(ThisPage);
    int sides = 0; // booklets: 0 = both, 1 = only the fronts, 2 = only the backs
    const auto sheets = [&]() -> std::vector<Pages::Sheet> {
        std::vector<int> all(size_t(Pages::count(d)));
        std::iota(all.begin(), all.end(), 0);
        std::vector<Pages::Sheet> list = Pages::sheets(d, all, what == Booklet ? Pages::Layout::Booklet : what == Spreads ? Pages::Layout::Spreads : Pages::Layout::Single);
        if (what == Booklet && sides) {
            std::vector<Pages::Sheet> half;
            for (size_t i = size_t(sides - 1); i < list.size(); i += 2)
                half.push_back(list[i]);
            list = half;
        }
        return list;
    };
    const auto turn = [&](QPrinter* p, const QSizeF& size) {
        p->setPageOrientation(size.width() > size.height() ? QPageLayout::Landscape : QPageLayout::Portrait);
    };
    const auto setUp = [&](QPrinter* p) {
        turn(p, what == ThisPage ? QSizeF(img.size()) : sheets().front().inches);
        if (many)
            p->setDuplex(what == Booklet && !sides ? QPrinter::DuplexShortSide : QPrinter::DuplexNone);
    };
    setUp(&printer);
    // Print size from the document resolution, or scaled to fit the page.
    const auto place = [&fit](QPrinter* p, const QSizeF& inches) {
        const QRectF page = p->pageLayout().paintRectPixels(p->resolution());
        QSizeF size = inches * p->resolution();
        if (fit || size.width() > page.width() || size.height() > page.height())
            size.scale(page.size(), Qt::KeepAspectRatio);
        return QRectF(QPointF((page.width() - size.width()) / 2, (page.height() - size.height()) / 2), size);
    };
    auto paint = [&](QPrinter* p) {
        QApplication::setOverrideCursor(Qt::WaitCursor);
        if (what == ThisPage) {
            QPainter painter(p);
            painter.setRenderHint(QPainter::SmoothPixmapTransform);
            painter.drawImage(place(p, QSizeF(img.size()) / dpi), img);
        } else {
            const std::vector<Pages::Sheet> list = sheets();
            turn(p, list.front().inches);
            QPainter painter(p);
            for (size_t i = 0; i < list.size(); ++i) {
                if (i) {
                    turn(p, list[i].inches);
                    p->newPage();
                }
                Pages::paint(d, list[i], painter, place(p, list[i].inches));
            }
        }
        QApplication::restoreOverrideCursor();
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
        const auto again = [&preview] {
            if (auto* w = preview.findChild<QPrintPreviewWidget*>())
                w->updatePreview();
        };
        bar->addSeparator();
        QAction* fitAction = bar->addAction("Scale to Fit Media");
        fitAction->setCheckable(true);
        fitAction->setChecked(fit);
        connect(fitAction, &QAction::toggled, &preview, [&fit, again](bool on) {
            fit = on;
            again();
        });
        if (many) {
            auto* row = new QWidget(&preview);
            auto* lay = new QHBoxLayout(row);
            lay->setContentsMargins(8, 4, 8, 4);
            auto* pages = new QComboBox(row);
            pages->addItems({QString("This page (%1)").arg(Pages::current(d) + 1), "All pages", "Facing pages side by side", "Booklet, to fold and staple"});
            pages->setCurrentIndex(what);
            auto* side = new QComboBox(row);
            side->addItems({"Both sides", "Front sides only", "Back sides only"});
            side->setToolTip("For printers that print on one side: print the fronts, put the paper back in, then print the backs");
            auto* tip = new QLabel(row);
            tip->setStyleSheet("color: #a0a0a0;");
            const auto explain = [=, &what] {
                side->setVisible(what == Booklet);
                tip->setText(what == Booklet ? "Print on both sides, flipped on the short edge, then fold in the middle." : "");
            };
            explain();
            lay->addWidget(new QLabel("Print:", row));
            lay->addWidget(pages);
            lay->addWidget(side);
            lay->addWidget(tip);
            lay->addStretch();
            connect(pages, qOverload<int>(&QComboBox::currentIndexChanged), &preview, [=, &what, &printer, &setUp](int i) {
                what = i;
                explain();
                setUp(&printer);
                again();
            });
            connect(side, qOverload<int>(&QComboBox::currentIndexChanged), &preview, [=, &sides, &printer, &setUp](int i) {
                sides = i;
                setUp(&printer);
                again();
            });
            if (auto* window = qobject_cast<QDialog*>(&preview); window && window->layout()) {
                if (auto* box = qobject_cast<QBoxLayout*>(window->layout()))
                    box->insertWidget(1, row);
                else
                    bar->addWidget(row);
            }
        }
    }
    preview.exec();
    s.setValue("print/fit", fit);
    if (many)
        s.setValue("print/pages", what);
}
