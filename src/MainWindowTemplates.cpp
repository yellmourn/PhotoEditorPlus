// File > New from Template, Save as Template, and putting photos into picture frames.
#include "MainWindow.h"

#include "CanvasView.h"
#include "Document.h"
#include "Layer.h"
#include "Templates.h"
#include "dialogs/TemplatesDialog.h"
#include "tools/AnnotateTools.h"

#include <QApplication>
#include <QFileDialog>
#include <QFileInfo>
#include <QInputDialog>
#include <QMessageBox>
#include <QSettings>
#include <QStatusBar>

#include <memory>

void MainWindow::newFromTemplate()
{
    TemplatesDialog dlg(this);
    if (dlg.exec() != QDialog::Accepted || dlg.chosen().id.isEmpty())
        return;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    QString why;
    Document* doc = Templates::create(dlg.chosen(), &why, this);
    QApplication::restoreOverrideCursor();
    if (!doc) {
        QMessageBox::warning(this, "New from Template", "This template could not be opened.\n\n" + why);
        return;
    }
    addDocument(doc, true);
    statusBar()->showMessage("Double-click a picture with the Move tool to use your own photo.", 8000);
}

void MainWindow::saveAsTemplate()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    bool ok = false;
    const QString name = QInputDialog::getText(this, "Save as Template", "Name:", QLineEdit::Normal,
                                               QFileInfo(v->document()->displayName()).completeBaseName(), &ok);
    if (!ok)
        return;
    for (const Templates::Info& t : Templates::all())
        if (t.own && t.name.compare(name.trimmed(), Qt::CaseInsensitive) == 0 &&
            QMessageBox::question(this, "Save as Template",
                                  QString("You already have a template called \"%1\". Replace it?").arg(t.name)) != QMessageBox::Yes)
            return;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    QString why;
    ok = Templates::saveOwn(v->document(), name, &why);
    QApplication::restoreOverrideCursor();
    if (ok)
        statusBar()->showMessage("Saved. It is under File > Templates > New from Template > My Templates.", 8000);
    else
        QMessageBox::warning(this, "Save as Template", "The template could not be saved.\n\n" + why);
}

QImage MainWindow::readPicture(const QString& path, QString* why)
{
    std::unique_ptr<Document> d(Document::load(path, why));
    return d ? d->composite8() : QImage();
}

bool MainWindow::fillFrameWith(quint64 layerId, const QString& path)
{
    CanvasView* v = currentView();
    if (!v)
        return false;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    QString why;
    const QImage img = readPicture(path, &why);
    QApplication::restoreOverrideCursor();
    if (img.isNull()) {
        QMessageBox::warning(this, "Place into Frame", QString("\"%1\" could not be opened.\n\n%2").arg(QFileInfo(path).fileName(), why));
        return false;
    }
    v->finishTool();
    Layer* frame = v->document()->findLayer(layerId);
    if (!frame)
        return false;
    FrameTool::fillFrame(frame, img);
    v->document()->setActiveLayer(frame);
    v->document()->commit("Place into Frame");
    return true;
}

void MainWindow::chooseFramePicture(quint64 layerId)
{
    QSettings s;
    const QString path = QFileDialog::getOpenFileName(this, "Choose a Picture", s.value("lastDir").toString(), openFilter(), nullptr, QFileDialog::HideNameFilterDetails);
    if (path.isEmpty())
        return;
    s.setValue("lastDir", QFileInfo(path).absolutePath());
    fillFrameWith(layerId, path);
}
