// File > Automate > Contact Sheet, File > Scripts > Image Processor / Browse (script files),
// and Image > Variables > Data Sets (fill type layers, layer visibility and pictures from a CSV file).
#include "MainWindow.h"
#include "Watermark.h"
#include "DocArea.h"
#include "Actions.h"
#include "AtnImport.h"
#include "CanvasView.h"
#include "Document.h"
#include "ImageOps.h"
#include "Layer.h"
#include "Shortcuts.h"
#include "TextEngine.h"
#include "tools/TextTool.h"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontComboBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPainter>
#include <QProgressDialog>
#include <QPushButton>
#include <QRadioButton>
#include <QSettings>
#include <QSpinBox>
#include <QStatusBar>
#include <QTabWidget>
#include <QTextStream>
#include <QVBoxLayout>

#include <functional>

namespace {

const QStringList kImageFilters = {"*.psd", "*.psb", "*.png", "*.jpg", "*.jpeg", "*.bmp", "*.gif", "*.tif",
                                   "*.tiff", "*.webp", "*.tga", "*.dds", "*.blp", "*.ppm", "*.pgm", "*.pbm",
                                   "*.heic", "*.heif", "*.avif", "*.jxr", "*.wdp", "*.svg", "*.ico",
                                   "*.dng", "*.cr2", "*.cr3", "*.nef", "*.arw", "*.orf", "*.rw2", "*.raf"};

QStringList collectImages(const QString& dir, bool subfolders)
{
    QStringList files;
    if (dir.isEmpty())
        return files;
    QDirIterator it(dir, kImageFilters, QDir::Files,
                    subfolders ? QDirIterator::Subdirectories : QDirIterator::NoIteratorFlags);
    while (it.hasNext())
        files << it.next();
    files.sort(Qt::CaseInsensitive);
    return files;
}

QWidget* pathRow(QWidget* parent, QLineEdit* edit, const QString& title, bool folder)
{
    auto* w = new QWidget(parent);
    auto* h = new QHBoxLayout(w);
    h->setContentsMargins(0, 0, 0, 0);
    auto* b = new QPushButton("Choose…", w);
    h->addWidget(edit, 1);
    h->addWidget(b);
    QObject::connect(b, &QPushButton::clicked, w, [w, edit, title, folder] {
        const QString p = folder ? QFileDialog::getExistingDirectory(w, title, edit->text())
                                 : QFileDialog::getOpenFileName(w, title, edit->text());
        if (!p.isEmpty())
            edit->setText(p);
    });
    return w;
}

// Splits one CSV line (quotes, doubled quotes and commas inside quotes are handled).
QStringList splitCsv(const QString& line, QChar sep)
{
    QStringList out;
    QString cur;
    bool quoted = false;
    for (int i = 0; i < line.size(); ++i) {
        const QChar c = line[i];
        if (quoted) {
            if (c == '"') {
                if (i + 1 < line.size() && line[i + 1] == '"') {
                    cur += '"';
                    ++i;
                } else {
                    quoted = false;
                }
            } else {
                cur += c;
            }
        } else if (c == '"') {
            quoted = true;
        } else if (c == sep) {
            out << cur;
            cur.clear();
        } else {
            cur += c;
        }
    }
    out << cur;
    return out;
}

void forEachLayer(Layer* l, const std::function<void(Layer*)>& f)
{
    if (!l)
        return;
    for (const LayerPtr& c : l->children) {
        f(c.get());
        forEachLayer(c.get(), f);
    }
}

QString cleanName(const QString& s)
{
    return s.trimmed().toLower();
}

} // namespace

// ------------------------------------------------------------------ Contact Sheet

void MainWindow::contactSheet()
{
    QSettings s;
    QDialog dlg(this);
    dlg.setWindowTitle("Contact Sheet");
    auto* source = new QComboBox(&dlg);
    source->addItems({"Folder", "Open Documents"});
    auto* folder = new QLineEdit(s.value("contact/folder").toString(), &dlg);
    auto* subfolders = new QCheckBox("Include Subfolders", &dlg);
    auto* width = new QSpinBox(&dlg);
    width->setRange(100, 20000);
    width->setValue(s.value("contact/w", 2550).toInt());
    auto* height = new QSpinBox(&dlg);
    height->setRange(100, 20000);
    height->setValue(s.value("contact/h", 3300).toInt());
    auto* dpi = new QSpinBox(&dlg);
    dpi->setRange(10, 2400);
    dpi->setValue(s.value("contact/dpi", 300).toInt());
    auto* cols = new QSpinBox(&dlg);
    cols->setRange(1, 30);
    cols->setValue(s.value("contact/cols", 5).toInt());
    auto* rows = new QSpinBox(&dlg);
    rows->setRange(1, 30);
    rows->setValue(s.value("contact/rows", 6).toInt());
    auto* across = new QComboBox(&dlg);
    across->addItems({"Across First", "Down First"});
    auto* spacing = new QSpinBox(&dlg);
    spacing->setRange(0, 1000);
    spacing->setValue(s.value("contact/gap", 24).toInt());
    auto* rotate = new QCheckBox("Rotate For Best Fit", &dlg);
    auto* captions = new QCheckBox("Use Filename as Caption", &dlg);
    captions->setChecked(s.value("contact/captions", true).toBool());
    auto* font = new QFontComboBox(&dlg);
    font->setCurrentFont(QFont(s.value("contact/font", "Arial").toString()));
    auto* fontSize = new QSpinBox(&dlg);
    fontSize->setRange(4, 200);
    fontSize->setValue(s.value("contact/fontSize", 12).toInt());
    fontSize->setSuffix(" pt");

    auto* form = new QFormLayout;
    form->addRow("Use:", source);
    form->addRow("Folder:", pathRow(&dlg, folder, "Choose Folder", true));
    form->addRow("", subfolders);
    form->addRow("Width (px):", width);
    form->addRow("Height (px):", height);
    form->addRow("Resolution:", dpi);
    form->addRow("Columns:", cols);
    form->addRow("Rows:", rows);
    form->addRow("Place:", across);
    form->addRow("Spacing (px):", spacing);
    form->addRow("", rotate);
    form->addRow("", captions);
    form->addRow("Font:", font);
    form->addRow("Font size:", fontSize);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    auto* lay = new QVBoxLayout(&dlg);
    lay->addLayout(form);
    lay->addWidget(buttons);
    if (dlg.exec() != QDialog::Accepted)
        return;
    s.setValue("contact/folder", folder->text());
    s.setValue("contact/w", width->value());
    s.setValue("contact/h", height->value());
    s.setValue("contact/dpi", dpi->value());
    s.setValue("contact/cols", cols->value());
    s.setValue("contact/rows", rows->value());
    s.setValue("contact/gap", spacing->value());
    s.setValue("contact/captions", captions->isChecked());
    s.setValue("contact/font", font->currentFont().family());
    s.setValue("contact/fontSize", fontSize->value());

    // Gather the pictures as (name, loader) so big folders aren't all held in memory.
    struct Item {
        QString name;
        std::function<QImage()> load;
    };
    std::vector<Item> items;
    if (source->currentIndex() == 1) {
        for (int i = 0; i < m_tabs->count(); ++i)
            if (auto* v = qobject_cast<CanvasView*>(m_tabs->widget(i))) {
                const QImage img = v->document()->image();
                items.push_back({m_tabs->tabText(i).remove('*').trimmed(), [img] { return img; }});
            }
    } else {
        for (const QString& f : collectImages(folder->text(), subfolders->isChecked()))
            items.push_back({QFileInfo(f).completeBaseName(), [f] {
                                 QString why;
                                 std::unique_ptr<Document> d(Document::load(f, &why));
                                 return d ? d->image() : QImage();
                             }});
    }
    if (items.empty()) {
        QMessageBox::information(this, "Contact Sheet", "No images were found.");
        return;
    }

    const int W = width->value(), H = height->value(), C = cols->value(), R = rows->value(), gap = spacing->value();
    const double ppi = dpi->value();
    QFont f = font->currentFont();
    f.setPixelSize(qMax(4, int(fontSize->value() * ppi / 72.0 + 0.5)));
    const QFontMetrics fm(f);
    const int capH = captions->isChecked() ? fm.height() + gap / 3 : 0;
    const double cellW = double(W - gap * (C + 1)) / C;
    const double cellH = double(H - gap * (R + 1)) / R;
    if (cellW < 4 || cellH - capH < 4) {
        QMessageBox::warning(this, "Contact Sheet", "The pages are too small for that many columns and rows.");
        return;
    }
    const int perPage = C * R;
    const int pages = int((items.size() + size_t(perPage) - 1) / size_t(perPage));
    QProgressDialog progress("Building contact sheet…", "Stop", 0, int(items.size()), this);
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(0);
    int done = 0;
    for (int page = 0; page < pages && !progress.wasCanceled(); ++page) {
        QImage sheet(W, H, QImage::Format_ARGB32_Premultiplied);
        sheet.fill(Qt::white);
        QPainter p(&sheet);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.setRenderHint(QPainter::Antialiasing);
        p.setFont(f);
        p.setPen(Qt::black);
        for (int k = 0; k < perPage; ++k) {
            const size_t idx = size_t(page * perPage + k);
            if (idx >= items.size())
                break;
            progress.setValue(done++);
            QApplication::processEvents();
            if (progress.wasCanceled())
                break;
            const int c = across->currentIndex() == 0 ? k % C : k / R;
            const int r = across->currentIndex() == 0 ? k / C : k % R;
            const QRectF cell(gap + c * (cellW + gap), gap + r * (cellH + gap), cellW, cellH);
            QImage img = items[idx].load();
            if (img.isNull())
                continue;
            const QRectF box(cell.left(), cell.top(), cell.width(), cell.height() - capH);
            if (rotate->isChecked() && ((img.width() > img.height()) != (box.width() > box.height())))
                img = img.transformed(QTransform().rotate(90), Qt::SmoothTransformation);
            QSizeF sz = QSizeF(img.size()).scaled(box.size(), Qt::KeepAspectRatio);
            const QRectF target(box.center().x() - sz.width() / 2, box.center().y() - sz.height() / 2, sz.width(), sz.height());
            p.drawImage(target, img);
            if (capH) {
                const QString cap = fm.elidedText(items[idx].name, Qt::ElideMiddle, int(cell.width()));
                p.drawText(QRectF(cell.left(), cell.bottom() - capH, cell.width(), capH), Qt::AlignHCenter | Qt::AlignBottom, cap);
            }
        }
        p.end();
        auto* doc = new Document(sheet, this);
        doc->setDpi(ppi);
        addDocument(doc, true);
    }
    progress.setValue(int(items.size()));
    statusBar()->showMessage(QString("Contact sheet: %1 images on %2 page(s)").arg(items.size()).arg(pages), 5000);
}

// ------------------------------------------------------------------ Image Processor

void MainWindow::imageProcessor()
{
    QSettings s;
    QDialog dlg(this);
    dlg.setWindowTitle("Image Processor");
    auto* useOpen = new QRadioButton("Use Open Images", &dlg);
    auto* useFolder = new QRadioButton("Select Folder:", &dlg);
    (m_tabs->count() > 0 && !s.value("improc/useFolder", false).toBool() ? useOpen : useFolder)->setChecked(true);
    auto* src = new QLineEdit(s.value("improc/src").toString(), &dlg);
    auto* subfolders = new QCheckBox("Include All sub-folders", &dlg);
    auto* sameLoc = new QRadioButton("Save in Same Location", &dlg);
    auto* otherLoc = new QRadioButton("Select Folder:", &dlg);
    (s.value("improc/same", true).toBool() ? sameLoc : otherLoc)->setChecked(true);
    auto* dst = new QLineEdit(s.value("improc/dst").toString(), &dlg);

    struct Fmt {
        QCheckBox* on;
        QSpinBox* q;
        QCheckBox* fit;
        QSpinBox* w;
        QSpinBox* h;
        QString folder, ext;
    };
    auto makeFmt = [&](const QString& label, const QString& key, const QString& ext, bool quality) {
        Fmt f;
        f.on = new QCheckBox("Save as " + label, &dlg);
        f.on->setChecked(s.value("improc/" + key, key == "jpeg").toBool());
        f.q = new QSpinBox(&dlg);
        f.q->setRange(1, 12);
        f.q->setValue(s.value("improc/" + key + "Q", 10).toInt());
        f.q->setPrefix("Quality: ");
        f.q->setVisible(quality);
        f.fit = new QCheckBox("Resize to Fit", &dlg);
        f.fit->setChecked(s.value("improc/" + key + "Fit", false).toBool());
        f.w = new QSpinBox(&dlg);
        f.w->setRange(1, 30000);
        f.w->setValue(s.value("improc/" + key + "W", 1920).toInt());
        f.w->setPrefix("W: ");
        f.w->setSuffix(" px");
        f.h = new QSpinBox(&dlg);
        f.h->setRange(1, 30000);
        f.h->setValue(s.value("improc/" + key + "H", 1080).toInt());
        f.h->setPrefix("H: ");
        f.h->setSuffix(" px");
        f.folder = label;
        f.ext = ext;
        return f;
    };
    std::vector<std::pair<QString, Fmt>> fmts = {
        {"jpeg", makeFmt("JPEG", "jpeg", "jpg", true)},
        {"psd", makeFmt("PSD", "psd", "psd", false)},
        {"tiff", makeFmt("TIFF", "tiff", "tif", false)},
        {"png", makeFmt("PNG", "png", "png", false)},
    };
    auto* convertSrgb = new QCheckBox("Convert Profile to sRGB", &dlg);
    convertSrgb->setChecked(true);
    convertSrgb->setEnabled(false); // documents are kept in sRGB already
    auto* runAction = new QCheckBox("Run Action:", &dlg);
    auto* setCombo = new QComboBox(&dlg);
    auto* actCombo = new QComboBox(&dlg);
    ActionManager& am = ActionManager::get();
    for (const ActionSet& set : am.sets)
        setCombo->addItem(set.name);
    auto fillActions = [&] {
        actCombo->clear();
        const int i = setCombo->currentIndex();
        if (i >= 0)
            for (const ActionItem& a : am.sets[size_t(i)].actions)
                actCombo->addItem(a.name);
    };
    fillActions();
    connect(setCombo, qOverload<int>(&QComboBox::currentIndexChanged), &dlg, [&] { fillActions(); });
    runAction->setEnabled(!am.sets.empty());

    auto* lay = new QVBoxLayout(&dlg);
    auto* g1 = new QGroupBox("1  Select the images to process", &dlg);
    auto* l1 = new QVBoxLayout(g1);
    l1->addWidget(useOpen);
    l1->addWidget(useFolder);
    l1->addWidget(pathRow(g1, src, "Source Folder", true));
    l1->addWidget(subfolders);
    auto* g2 = new QGroupBox("2  Select location to save processed images", &dlg);
    auto* l2 = new QVBoxLayout(g2);
    l2->addWidget(sameLoc);
    l2->addWidget(otherLoc);
    l2->addWidget(pathRow(g2, dst, "Destination Folder", true));
    auto* g3 = new QGroupBox("3  File Type", &dlg);
    auto* l3 = new QVBoxLayout(g3);
    for (auto& [key, f] : fmts) {
        auto* row = new QHBoxLayout;
        row->addWidget(f.on);
        row->addWidget(f.q);
        row->addStretch();
        row->addWidget(f.fit);
        row->addWidget(f.w);
        row->addWidget(f.h);
        l3->addLayout(row);
    }
    l3->addWidget(convertSrgb);
    auto* g4 = new QGroupBox("4  Preferences", &dlg);
    auto* l4 = new QHBoxLayout(g4);
    l4->addWidget(runAction);
    l4->addWidget(setCombo, 1);
    l4->addWidget(actCombo, 1);
    lay->addWidget(g1);
    lay->addWidget(g2);
    lay->addWidget(g3);
    lay->addWidget(g4);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    buttons->button(QDialogButtonBox::Ok)->setText("Run");
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    lay->addWidget(buttons);
    dlg.setMinimumWidth(620);
    if (dlg.exec() != QDialog::Accepted)
        return;
    s.setValue("improc/useFolder", useFolder->isChecked());
    s.setValue("improc/src", src->text());
    s.setValue("improc/same", sameLoc->isChecked());
    s.setValue("improc/dst", dst->text());
    for (auto& [key, f] : fmts) {
        s.setValue("improc/" + key, f.on->isChecked());
        s.setValue("improc/" + key + "Q", f.q->value());
        s.setValue("improc/" + key + "Fit", f.fit->isChecked());
        s.setValue("improc/" + key + "W", f.w->value());
        s.setValue("improc/" + key + "H", f.h->value());
    }
    bool any = false;
    for (auto& kv : fmts)
        any = any || kv.second.on->isChecked();
    if (!any) {
        QMessageBox::information(this, "Image Processor", "Choose at least one file type to save.");
        return;
    }

    // Work list: open documents (by view) or files.
    QList<CanvasView*> views;
    QStringList files;
    if (useOpen->isChecked()) {
        for (int i = 0; i < m_tabs->count(); ++i)
            if (auto* v = qobject_cast<CanvasView*>(m_tabs->widget(i)))
                views << v;
    } else {
        files = collectImages(src->text(), subfolders->isChecked());
    }
    const int total = useOpen->isChecked() ? int(views.size()) : int(files.size());
    if (total == 0) {
        QMessageBox::information(this, "Image Processor", "There are no images to process.");
        return;
    }
    if (otherLoc->isChecked() && (dst->text().isEmpty() || !QDir(dst->text()).exists())) {
        QMessageBox::warning(this, "Image Processor", "Choose a destination folder that exists.");
        return;
    }
    const bool doAction = runAction->isChecked() && actCombo->currentIndex() >= 0;
    QStringList problems;
    QProgressDialog progress("Processing images…", "Stop", 0, total, this);
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(0);
    ++m_quietOpen;
    struct QuietGuard {
        int& n;
        ~QuietGuard() { --n; }
    } quietGuard{m_quietOpen};
    for (int i = 0; i < total; ++i) {
        progress.setValue(i);
        QApplication::processEvents();
        if (progress.wasCanceled())
            break;
        Document* d = nullptr;
        CanvasView* openedView = nullptr;
        std::unique_ptr<Document> owned;
        QString baseName, baseDir;
        if (useOpen->isChecked()) {
            CanvasView* v = views[i];
            m_tabs->setCurrentWidget(v);
            d = v->document();
            const QString fp = d->filePath();
            baseName = fp.isEmpty() ? m_tabs->tabText(m_tabs->indexOf(v)).remove('*').trimmed() : QFileInfo(fp).completeBaseName();
            baseDir = fp.isEmpty() ? QDir::homePath() : QFileInfo(fp).absolutePath();
            if (doAction)
                playAction(setCombo->currentIndex(), actCombo->currentIndex(), 0);
        } else {
            const QFileInfo fi(files[i]);
            baseName = fi.completeBaseName();
            baseDir = fi.absolutePath();
            progress.setLabelText(QString("Processing %1 of %2: %3").arg(i + 1).arg(total).arg(fi.fileName()));
            if (doAction) {
                const int before = m_tabs->count();
                if (!openFile(files[i]) || m_tabs->count() == before) {
                    problems << "Could not open " + files[i];
                    continue;
                }
                openedView = currentView();
                playAction(setCombo->currentIndex(), actCombo->currentIndex(), 0);
                d = openedView ? openedView->document() : nullptr;
            } else {
                QString why;
                owned.reset(Document::load(files[i], &why));
                d = owned.get();
                if (!d)
                    problems << QString("Could not open %1: %2").arg(files[i], why);
            }
        }
        if (!d)
            continue;
        const QString outRoot = sameLoc->isChecked() ? baseDir : dst->text();
        for (auto& [key, f] : fmts) {
            if (!f.on->isChecked())
                continue;
            QDir od(outRoot);
            od.mkpath(f.folder);
            const QString target = od.filePath(f.folder + "/" + baseName + "." + f.ext);
            QString why;
            bool ok = false;
            const int quality = qBound(1, int(f.q->value() * 100 / 12.0 + 0.5), 100);
            if (key == "psd" && !f.fit->isChecked()) {
                ok = d->save(target, quality, &why, true);
            } else if (key == "psd") {
                // Resize a layered copy: reload what we just saved isn't possible, so save then resize the copy.
                const QString tmp = target;
                ok = d->save(tmp, quality, &why, true);
                if (ok) {
                    std::unique_ptr<Document> copy(Document::load(tmp, &why));
                    if (copy) {
                        const QSize sz = copy->size().scaled(QSize(f.w->value(), f.h->value()), Qt::KeepAspectRatio);
                        if (sz.width() < copy->size().width() || sz.height() < copy->size().height())
                            ImageOps::resizeImage(copy.get(), sz, true);
                        ok = copy->save(tmp, quality, &why, true);
                    }
                }
            } else {
                QImage img = d->image();
                if (f.fit->isChecked()) {
                    const QSize sz = img.size().scaled(QSize(f.w->value(), f.h->value()), Qt::KeepAspectRatio);
                    if (sz.width() < img.width() || sz.height() < img.height())
                        img = img.scaled(sz, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
                }
                if (key == "jpeg") {
                    // JPEG has no transparency: put it on white.
                    QImage flat(img.size(), QImage::Format_RGB32);
                    flat.fill(Qt::white);
                    QPainter p(&flat);
                    p.drawImage(0, 0, img);
                    p.end();
                    img = flat;
                }
                Document tmp(Watermark::forExport(img));
                tmp.setDpi(d->dpi());
                ok = tmp.save(target, quality, &why, true);
            }
            if (!ok)
                problems << QString("Could not save %1: %2").arg(target, why);
        }
        if (openedView) {
            openedView->document()->setModified(false);
            closeTab(m_tabs->indexOf(openedView));
        }
    }
    progress.setValue(total);
    if (!problems.isEmpty())
        QMessageBox::warning(this, "Image Processor", problems.mid(0, 15).join("\n"));
    statusBar()->showMessage(QString("Image Processor finished: %1 image(s)%2")
                                 .arg(total)
                                 .arg(problems.isEmpty() ? "" : QString(", %1 problem(s)").arg(problems.size())),
                             6000);
}

// ------------------------------------------------------------------ Scripts

// Runs a script file:
//  .json  - an action set (imported into the Actions panel and its first action played)
//  .atn   - a Photoshop action file (same)
//  .jsx / .js - a Photoshop-style script (Script.h)
//  .txt / .pepscript - one menu command per line, e.g. "Image/Adjustments/Invert" or
//           "Filter/Blur/Gaussian Blur…" (lines starting with # are comments; "open <path>" and
//           "save <path>" open and save files; "action <set>/<name>" plays an action).
void MainWindow::runScriptFile(const QString& pathIn)
{
    QString path = pathIn;
    QSettings s;
    if (path.isEmpty()) {
        path = QFileDialog::getOpenFileName(this, "Run Script", s.value("scripts/dir").toString(),
                                            "Scripts (*.jsx *.js *.pepscript *.txt *.json *.atn);;All files (*)");
        if (path.isEmpty())
            return;
        s.setValue("scripts/dir", QFileInfo(path).absolutePath());
    }
    const QString ext = QFileInfo(path).suffix().toLower();
    ActionManager& am = ActionManager::get();
    if (ext == "jsx" || ext == "js" || ext == "jsxinc") {
        const QString why = runJsx(path);
        if (why.isEmpty())
            statusBar()->showMessage("Script finished: " + QFileInfo(path).fileName(), 5000);
        else if (why != kStopped)
            QMessageBox::warning(this, "Run Script", why);
        else
            statusBar()->showMessage("Script stopped", 5000);
        am.record({"script", path, "Script: " + QFileInfo(path).completeBaseName(), {}, true, false});
        return;
    }
    if (ext == "json" || ext == "atn") {
        const size_t before = am.sets.size();
        QString why;
        bool ok = false;
        if (ext == "json") {
            ok = am.importFile(path, &why);
        } else {
            QFile f(path);
            ActionSet set;
            if (f.open(QIODevice::ReadOnly) && Atn::read(f.readAll(), &set, &why)) {
                am.sets.push_back(set);
                am.save();
                ok = true;
            }
        }
        if (!ok || am.sets.size() == before || am.sets.back().actions.empty()) {
            QMessageBox::warning(this, "Run Script", why.isEmpty() ? QString("The file has no actions.") : why);
            return;
        }
        emit am.changed();
        if (currentView())
            playAction(int(am.sets.size() - 1), 0, 0);
        statusBar()->showMessage("Script loaded into the Actions panel: " + am.sets.back().name, 5000);
        return;
    }

    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        QMessageBox::warning(this, "Run Script", "Could not read " + path);
        return;
    }
    const QStringList lines = QString::fromUtf8(f.readAll()).split('\n');
    QHash<QString, QAction*> byId;
    for (const Shortcuts::MenuCommand& c : Shortcuts::menuCommands())
        byId.insert(cleanName(c.id), c.action);
    int lineNo = 0;
    for (QString line : lines) {
        ++lineNo;
        line = line.trimmed();
        if (line.isEmpty() || line.startsWith('#'))
            continue;
        QString err;
        const QString lower = line.toLower();
        if (lower.startsWith("open ")) {
            if (!openFile(line.mid(5).trimmed()))
                err = "could not open the file";
        } else if (lower.startsWith("save ")) {
            CanvasView* v = currentView();
            QString why;
            if (!v || !v->document()->save(line.mid(5).trimmed(), 90, &why, true))
                err = why.isEmpty() ? QString("no document to save") : why;
        } else if (lower.startsWith("close")) {
            if (CanvasView* v = currentView()) {
                v->document()->setModified(false);
                closeTab(m_tabs->indexOf(v));
            }
        } else if (lower.startsWith("action ")) {
            const QString spec = line.mid(7).trimmed();
            const int slash = spec.indexOf('/');
            bool found = false;
            for (size_t si = 0; si < am.sets.size() && !found; ++si) {
                if (slash >= 0 && cleanName(am.sets[si].name) != cleanName(spec.left(slash)))
                    continue;
                const QString an = cleanName(slash >= 0 ? spec.mid(slash + 1) : spec);
                for (size_t ai = 0; ai < am.sets[si].actions.size(); ++ai)
                    if (cleanName(am.sets[si].actions[ai].name) == an) {
                        playAction(int(si), int(ai), 0);
                        found = true;
                        break;
                    }
            }
            if (!found)
                err = "no such action";
        } else {
            QString id = line;
            id.replace(" > ", "/").replace('>', '/');
            QAction* a = byId.value(cleanName(id));
            if (!a) {
                QString noDots = cleanName(id);
                noDots.remove(QChar(0x2026)).remove("...");
                for (auto it = byId.begin(); it != byId.end(); ++it) {
                    QString k = it.key();
                    k.remove(QChar(0x2026)).remove("...");
                    if (k == noDots) {
                        a = it.value();
                        break;
                    }
                }
            }
            if (!a)
                err = "unknown menu command";
            else if (!a->isEnabled())
                err = "the command is not available right now";
            else
                a->trigger();
        }
        QApplication::processEvents();
        if (!err.isEmpty()) {
            if (QMessageBox::warning(this, "Run Script", QString("Line %1: %2\n(%3)\n\nContinue?").arg(lineNo).arg(line, err),
                                     QMessageBox::Yes | QMessageBox::No)
                != QMessageBox::Yes)
                return;
        }
    }
    statusBar()->showMessage("Script finished: " + QFileInfo(path).fileName(), 5000);
}

// ------------------------------------------------------------------ Variables / Data Sets

namespace {

struct DataSets {
    QStringList names;               // column headers (= layer names)
    std::vector<QStringList> rows;   // values
};

bool readCsv(const QString& path, DataSets* out, QString* why)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        *why = "Could not read the file.";
        return false;
    }
    QStringList lines = QString::fromUtf8(f.readAll()).split('\n');
    for (QString& l : lines)
        if (l.endsWith('\r'))
            l.chop(1);
    while (!lines.isEmpty() && lines.last().trimmed().isEmpty())
        lines.removeLast();
    if (lines.size() < 2) {
        *why = "The file needs a header row with layer names and at least one data row.";
        return false;
    }
    const QChar sep = path.endsWith(".txt", Qt::CaseInsensitive) || lines[0].contains('\t') ? QChar('\t') : QChar(',');
    out->names = splitCsv(lines[0], sep);
    for (int i = 1; i < lines.size(); ++i)
        if (!lines[i].trimmed().isEmpty())
            out->rows.push_back(splitCsv(lines[i], sep));
    return true;
}

struct Saved {
    Layer* layer;
    std::shared_ptr<const TextData> text;
    QImage image;
    QPoint offset;
    bool visible;
};

// Applies one data set to the document. Columns match layer names (case-insensitive):
//  type layer  -> its text is replaced;
//  other layer -> "true"/"false"/"visible"/"hidden" set visibility; a picture file path replaces the pixels
//                 (scaled to fit the layer's current area).
int applyDataSet(Document* doc, const DataSets& ds, size_t row, std::vector<Saved>* saved, const QString& baseDir)
{
    if (row >= ds.rows.size())
        return 0;
    int changed = 0;
    QHash<QString, Layer*> byName;
    forEachLayer(doc->root(), [&byName](Layer* l) {
        if (!byName.contains(cleanName(l->name)))
            byName.insert(cleanName(l->name), l);
    });
    const QStringList& vals = ds.rows[row];
    for (int c = 0; c < ds.names.size() && c < vals.size(); ++c) {
        Layer* l = byName.value(cleanName(ds.names[c]));
        if (!l)
            continue;
        const QString v = vals[c];
        if (saved)
            saved->push_back({l, l->text, l->image, l->offset, l->visible});
        const QString lv = v.trimmed().toLower();
        if (lv == "true" || lv == "visible" || lv == "false" || lv == "hidden") {
            l->visible = lv == "true" || lv == "visible";
            ++changed;
        } else if (l->text) {
            TextData d = TextTool::currentData(l);
            CharStyle first = d.runs.empty() ? d.typingStyle : d.runs.front().style;
            QString t = v;
            t.replace("\\n", "\n");
            d.text = t;
            d.runs.clear();
            d.runs.push_back({int(t.size()), first});
            d.normalize();
            TextTool::renderInto(doc, l, d);
            l->text = std::make_shared<TextData>(d);
            ++changed;
        } else if (!l->isGroup) {
            QString p = v.trimmed();
            if (QFileInfo(p).isRelative())
                p = QDir(baseDir).filePath(p);
            QImage img(p);
            if (img.isNull())
                continue;
            const QRect area = l->image.isNull() ? QRect(QPoint(), doc->size()) : l->bounds();
            img = img.convertToFormat(QImage::Format_ARGB32_Premultiplied)
                      .scaled(area.size(), Qt::KeepAspectRatio, Qt::SmoothTransformation);
            QImage out(area.size(), QImage::Format_ARGB32_Premultiplied);
            out.fill(Qt::transparent);
            QPainter pp(&out);
            pp.drawImage((area.width() - img.width()) / 2, (area.height() - img.height()) / 2, img);
            pp.end();
            l->image = out;
            l->offset = area.topLeft();
            ++changed;
        }
    }
    doc->refresh();
    return changed;
}

void restore(Document* doc, std::vector<Saved>& saved)
{
    for (auto it = saved.rbegin(); it != saved.rend(); ++it) {
        it->layer->text = it->text;
        it->layer->image = it->image;
        it->layer->offset = it->offset;
        it->layer->visible = it->visible;
    }
    saved.clear();
    doc->refresh();
}

} // namespace

void MainWindow::variablesDialog()
{
    CanvasView* view = currentView();
    if (!view)
        return;
    Document* doc = view->document();
    QSettings s;
    QDialog dlg(this);
    dlg.setWindowTitle("Variables — Data Sets");
    auto* info = new QLabel("Load a CSV (comma) or tab-separated text file. The first row names the layers to change:\n"
                            "• type layers get the cell's text (use \\n for a new line)\n"
                            "• any layer: true/false (or visible/hidden) shows or hides it\n"
                            "• pixel layers: a picture file path replaces the layer's picture, fitted to its area",
                            &dlg);
    info->setWordWrap(true);
    auto* file = new QLineEdit(s.value("vars/file").toString(), &dlg);
    auto* load = new QPushButton("Import…", &dlg);
    auto* list = new QListWidget(&dlg);
    auto* preview = new QCheckBox("Preview", &dlg);
    preview->setChecked(true);
    auto* status = new QLabel(&dlg);
    auto* exportDir = new QLineEdit(s.value("vars/exportDir").toString(), &dlg);
    auto* exportFmt = new QComboBox(&dlg);
    exportFmt->addItems({"PSD", "PNG", "JPEG", "TIFF"});
    exportFmt->setCurrentIndex(s.value("vars/exportFmt", 0).toInt());
    auto* exportPrefix = new QLineEdit(s.value("vars/prefix", QFileInfo(doc->filePath()).completeBaseName()).toString(), &dlg);
    auto* exportBtn = new QPushButton("Export All Data Sets as Files", &dlg);
    auto* applyBtn = new QPushButton("Apply", &dlg);
    applyBtn->setToolTip("Keep the selected data set in the document (can be undone)");

    auto fileRow = new QHBoxLayout;
    fileRow->addWidget(file, 1);
    fileRow->addWidget(load);
    auto* exportForm = new QFormLayout;
    exportForm->addRow("Folder:", pathRow(&dlg, exportDir, "Export Folder", true));
    exportForm->addRow("Format:", exportFmt);
    exportForm->addRow("File name prefix:", exportPrefix);
    auto* lay = new QVBoxLayout(&dlg);
    lay->addWidget(info);
    lay->addLayout(fileRow);
    lay->addWidget(new QLabel("Data sets:", &dlg));
    lay->addWidget(list, 1);
    lay->addWidget(preview);
    lay->addWidget(status);
    auto* eg = new QGroupBox("Export", &dlg);
    auto* el = new QVBoxLayout(eg);
    el->addLayout(exportForm);
    el->addWidget(exportBtn);
    lay->addWidget(eg);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dlg);
    buttons->addButton(applyBtn, QDialogButtonBox::ActionRole);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    lay->addWidget(buttons);
    dlg.resize(560, 560);

    DataSets ds;
    std::vector<Saved> saved;
    QString baseDir;
    auto reload = [&] {
        restore(doc, saved);
        ds = DataSets();
        list->clear();
        QString why;
        if (file->text().isEmpty())
            return;
        if (!readCsv(file->text(), &ds, &why)) {
            status->setText(why);
            return;
        }
        baseDir = QFileInfo(file->text()).absolutePath();
        for (size_t i = 0; i < ds.rows.size(); ++i) {
            QStringList bits;
            for (int c = 0; c < qMin(3, int(ds.rows[i].size())); ++c)
                bits << ds.rows[i][c].left(24);
            list->addItem(QString("Data Set %1   %2").arg(i + 1).arg(bits.join(" | ")));
        }
        int matched = 0;
        QSet<QString> names;
        forEachLayer(doc->root(), [&names](Layer* l) { names.insert(cleanName(l->name)); });
        for (const QString& n : ds.names)
            matched += names.contains(cleanName(n)) ? 1 : 0;
        status->setText(QString("%1 data set(s); %2 of %3 columns match layer names.").arg(ds.rows.size()).arg(matched).arg(ds.names.size()));
        if (!ds.rows.empty())
            list->setCurrentRow(0);
    };
    connect(load, &QPushButton::clicked, &dlg, [&] {
        const QString p = QFileDialog::getOpenFileName(&dlg, "Import Data Set", file->text(), "Data sets (*.csv *.txt);;All files (*)");
        if (p.isEmpty())
            return;
        file->setText(p);
        s.setValue("vars/file", p);
        reload();
    });
    auto showRow = [&] {
        restore(doc, saved);
        if (preview->isChecked() && list->currentRow() >= 0)
            applyDataSet(doc, ds, size_t(list->currentRow()), &saved, baseDir);
    };
    connect(list, &QListWidget::currentRowChanged, &dlg, [&](int) { showRow(); });
    connect(preview, &QCheckBox::toggled, &dlg, [&](bool) { showRow(); });
    connect(applyBtn, &QPushButton::clicked, &dlg, [&] {
        if (list->currentRow() < 0)
            return;
        restore(doc, saved);
        if (applyDataSet(doc, ds, size_t(list->currentRow()), nullptr, baseDir) > 0)
            doc->commit("Apply Data Set");
        showRow();
    });
    connect(exportBtn, &QPushButton::clicked, &dlg, [&] {
        if (ds.rows.empty() || exportDir->text().isEmpty() || !QDir(exportDir->text()).exists()) {
            QMessageBox::information(&dlg, "Export", "Import a data set and choose an export folder first.");
            return;
        }
        s.setValue("vars/exportDir", exportDir->text());
        s.setValue("vars/exportFmt", exportFmt->currentIndex());
        s.setValue("vars/prefix", exportPrefix->text());
        static const char* exts[] = {"psd", "png", "jpg", "tif"};
        restore(doc, saved);
        QStringList problems;
        QProgressDialog progress("Exporting data sets…", "Stop", 0, int(ds.rows.size()), &dlg);
        progress.setWindowModality(Qt::WindowModal);
        for (size_t i = 0; i < ds.rows.size(); ++i) {
            progress.setValue(int(i));
            QApplication::processEvents();
            if (progress.wasCanceled())
                break;
            applyDataSet(doc, ds, i, &saved, baseDir);
            const QString target = QDir(exportDir->text())
                                        .filePath(QString("%1_%2.%3").arg(exportPrefix->text().isEmpty() ? QString("Data Set") : exportPrefix->text())
                                                      .arg(i + 1, 2, 10, QChar('0'))
                                                      .arg(exts[exportFmt->currentIndex()]));
            QString why;
            if (!doc->save(target, 92, &why, true))
                problems << QString("%1: %2").arg(target, why);
            restore(doc, saved);
        }
        progress.setValue(int(ds.rows.size()));
        if (problems.isEmpty())
            QMessageBox::information(&dlg, "Export", QString("Saved %1 file(s).").arg(ds.rows.size()));
        else
            QMessageBox::warning(&dlg, "Export", problems.mid(0, 10).join("\n"));
        showRow();
    });
    if (!file->text().isEmpty() && QFileInfo::exists(file->text()))
        reload();
    dlg.exec();
    restore(doc, saved);
}
