// Photo helpers, print and share, textures and pixel art, and the drawing tools that came with them: the commands behind
// their menu entries. The windows live in dialogs/, the work itself in modules of their own (see CLAUDE.md, "Makers").
#include "MainWindow.h"

#include "CanvasView.h"
#include "ContentAware.h"
#include "Document.h"
#include "Layer.h"
#include "PhotoRepair.h"
#include "Portrait.h"
#include "ai/AiCatalog.h"
#include "ai/AiClient.h"
#include "ai/AiEdit.h"
#include "ai/AiMake.h"
#include "dialogs/PhotoHelpers.h"
#include "dialogs/PhotoSortDialog.h"

#include <QApplication>
#include <QMessageBox>
#include <QPainter>
#include <QStatusBar>

namespace {

// A new layer above everything else, as one history step. A selection becomes its mask.
Layer* putOnTop(Document* d, const QImage& img, QPoint at, const QString& name, const QString& step, bool selection = true)
{
    LayerPtr l = Layer::createPixelLayer(name, img, at);
    if (selection && d->hasSelection()) {
        l->mask.image = d->selection().convertToFormat(QImage::Format_Grayscale8);
        l->mask.defaultColor = 0;
    }
    d->root()->addChild(l);
    d->setActiveLayer(l.get());
    d->setMaskEditing(false);
    d->commit(step);
    return l.get();
}

} // namespace

void MainWindow::makerCommand(const QString& what)
{
    if (what == "sort") {
        sortShoot();
        return;
    }
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();

    if (what == "portrait") {
        const QImage pic = d->composite8();
        std::vector<Portrait::Marks> faces;
        if (AiClient::hasTask(AiCatalog::kFaces)) {
            QString why;
            const auto found = AiMake::findFaces(pic, AiMake::withProgress(this, "Looking for faces"), &why, true);
            if (why == "Cancelled.")
                return;
            for (const AiMake::Face& f : found)
                faces.push_back(f.mesh.empty() ? Portrait::fromPoints(f.points) : Portrait::fromMesh(f.mesh, f.points));
            if (found.isEmpty())
                statusBar()->showMessage("No face was found by itself. Mark one by hand.", 8000);
        }
        PortraitDialog dlg(pic, faces, this);
        if (dlg.exec() != QDialog::Accepted)
            return;
        QApplication::setOverrideCursor(Qt::WaitCursor);
        QRect r;
        const QImage img = dlg.result(&r);
        QApplication::restoreOverrideCursor();
        if (img.isNull())
            statusBar()->showMessage("Nothing had to be changed.", 5000);
        else
            putOnTop(d, img, r.topLeft(), "Portrait Touch-Up", "Portrait Touch-Up");
    } else if (what == "fog") {
        const Layer* l = d->activeLayer();
        FogDialog dlg(d->composite8(), [&](const QString& source, QWidget* parent, QString* why) { return lensDepth(d, l, source, parent, why); },
                      AiClient::hasTask(AiCatalog::kDepth), this);
        if (dlg.exec() != QDialog::Accepted)
            return;
        QApplication::setOverrideCursor(Qt::WaitCursor);
        const QImage img = dlg.result();
        QApplication::restoreOverrideCursor();
        putOnTop(d, img, {}, "Fog", "Fog with Depth");
    } else if (what == "repair") {
        repairPhoto();
    }
}

void MainWindow::repairPhoto()
{
    Document* d = currentView()->document();
    const QImage pic = d->composite8().convertToFormat(QImage::Format_ARGB32_Premultiplied);
    RepairDialog dlg(pic, this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    QString why;
    const QImage img = repaired(pic, dlg.damage(), dlg.unfade(), &why);
    if (img.isNull()) {
        if (!why.isEmpty() && why != "Cancelled.")
            QMessageBox::information(this, "Repair Old Photo", why);
        return;
    }
    putOnTop(d, img, {}, "Repaired", "Repair Old Photo");
}

// The picture with its damage filled; without changed colors only the filled places have pixels.
QImage MainWindow::repaired(const QImage& pic, const QImage& damage, int unfade, QString* why)
{
    QImage wide, img = pic;
    if (!damage.isNull()) {
        QApplication::setOverrideCursor(Qt::WaitCursor);
        img = PhotoRepair::fillNarrow(pic, damage, PhotoRepair::narrowReach(pic.size()), &wide);
        QApplication::restoreOverrideCursor();
        bool any = false;
        for (int y = 0; y < wide.height() && !any; ++y)
            any = std::any_of(wide.constScanLine(y), wide.constScanLine(y) + wide.width(), [](uchar v) { return v > 0; });
        if (any) {
            const AiEdit::Patch p = AiEdit::removalPatch(img, wide, this, why);
            if (p.image.isNull())
                return {};
            QPainter painter(&img);
            painter.drawImage(p.rect, p.image);
        }
    }
    if (unfade > 0)
        return PhotoRepair::unfade(img, unfade, damage);
    QImage out(img.size(), QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    bool any = false;
    for (int y = 0; y < img.height(); ++y) {
        const QRgb *a = reinterpret_cast<const QRgb*>(pic.constScanLine(y)), *b = reinterpret_cast<const QRgb*>(img.constScanLine(y));
        QRgb* o = reinterpret_cast<QRgb*>(out.scanLine(y));
        for (int x = 0; x < img.width(); ++x)
            if (a[x] != b[x]) {
                o[x] = b[x];
                any = true;
            }
    }
    if (!any)
        *why = "No damage is marked. Raise Sensitivity, or paint over the damage.";
    return any ? out : QImage();
}

void MainWindow::sortShoot(const QStringList& files)
{
    PhotoSortDialog dlg(this);
    if (!files.isEmpty())
        dlg.setPhotos(files);
    if (dlg.exec() == QDialog::Accepted && dlg.wantsOpen())
        openFiles(dlg.chosen(1));
}

bool MainWindow::editRecipe(Layer* l)
{
    if (!l || !l->recipe)
        return false;
    return false;
}
