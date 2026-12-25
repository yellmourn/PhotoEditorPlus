// 3D models: another version of the model or another texture layout under the same paint, and detail from a finer model.
#include "MainWindow.h"

#include "CanvasView.h"
#include "Document.h"
#include "Layer.h"
#include "Pages.h"
#include "dialogs/Background.h"
#include "dialogs/ModelDialogs.h"
#include "model/ModelBake.h"
#include "model/ModelTransfer.h"
#include "model/ModelView.h"
#include "model/ModelDoc.h"
#include "model/ModelUnwrap.h"

#include <QFileInfo>
#include <QMessageBox>
#include <QSettings>
#include <QStatusBar>

namespace {

std::function<bool(int)> tell(const std::shared_ptr<Background::Progress>& p, int from = 0, int to = 100)
{
    return [p, from, to](int v) {
        p->value = from + v * (to - from) / 100;
        return !p->stop;
    };
}

} // namespace

bool MainWindow::carryPaint(const std::shared_ptr<Model3d>& to, const QString& step)
{
    CanvasView* v = currentView();
    if (!v || !v->document()->model())
        return false;
    v->finishTool();
    auto job = std::make_shared<ModelTransfer::Job>(ModelTransfer::plan(v->document(), to));
    auto ok = std::make_shared<bool>(false);
    if (!Background::run(this, "Carrying your paint over…", [job, ok](const std::shared_ptr<Background::Progress>& p) { *ok = ModelTransfer::run(*job, tell(p)); }) || !*ok)
        return false;
    Document* made = ModelTransfer::finish(*job);
    if (!made) {
        QMessageBox::warning(this, step, "There is not enough memory for the textures of this model.");
        return false;
    }
    const ModelView* before = ModelView::of(v);
    ModelCamera camera = before ? before->stage()->camera() : ModelCamera();
    addDocument(made, true);
    const QVector3D x = job->fit.mapVector(QVector3D(1, 0, 0)), y = job->fit.mapVector(QVector3D(0, 1, 0));
    const float size = x.length();
    if (ModelView* side = ModelView::of(currentView()); side && before && x.x() > size * 0.999f && y.y() > size * 0.999f) { // seen from the same place
        camera.target = job->fit.map(camera.target);
        camera.distance *= double(size);
        side->stage()->setCamera(camera);
    }
    QString text = "The model with your paint is in a tab of its own; the other one stayed as it was.";
    if (job->fresh > 0)
        text += job->fresh == 1 ? " One material is new and has no paint yet." : QString(" %1 materials are new and have no paint yet.").arg(job->fresh);
    if (!job->left.isEmpty())
        text += QString(" No place was found for the paint of %1.").arg(job->left.join(", "));
    statusBar()->showMessage(text, 15000);
    return true;
}

bool MainWindow::replaceModel(const QString& path)
{
    CanvasView* v = currentView();
    const ModelPtr old = v ? v->document()->model() : nullptr;
    if (!old)
        return false;
    const bool ask = m_quietOpen == 0 && m_unattended == 0;
    auto refuse = [&](const QString& why) {
        if (ask)
            QMessageBox::warning(this, "Replace Model", QString("Could not use \"%1\".\n\n%2").arg(QFileInfo(path).fileName(), why));
        return false;
    };
    QString error;
    bool stopped = false;
    const std::shared_ptr<Model3d> model = Background::readModel(this, path, &error, &stopped);
    if (stopped)
        return false;
    if (!model)
        return refuse(error);
    QSettings().setValue("model/dir", QFileInfo(path).absolutePath());
    bool tiles = false;
    for (int m = 0; m < old->materials.size(); ++m)
        tiles |= old->tileOf(m) > 0;
    if (tiles)
        model->splitTiles();
    QSet<int> fresh;
    for (int m = 0; m < model->materials.size(); ++m)
        if (!model->materials[m].hasUv)
            fresh << m;
    if (!fresh.isEmpty()) {
        const int size = std::max(v->document()->width(), v->document()->height());
        auto ok = std::make_shared<bool>(false);
        if (!Background::run(this, "Making the texture layout…", [model, fresh, size, ok](const std::shared_ptr<Background::Progress>& p) { *ok = ModelUnwrap::unwrap(*model, fresh, size, tell(p)); }))
            return false;
        if (!*ok)
            return refuse("No texture layout could be made for this model.");
    }
    const ModelPtr now = model;
    auto apart = std::make_shared<float>(0.f);
    if (!Background::run(this, "Comparing the models…", [now, old, apart](const std::shared_ptr<Background::Progress>&) {
            *apart = ModelBake::distance(now, ModelBake::moved(*old, ModelBake::align(*now, *old)));
        }))
        return false;
    if (*apart > 0.15f && ask &&
        QMessageBox::question(this, "Replace Model", "The two models have quite different shapes. The paint goes to the places that come closest. Go on?") != QMessageBox::Yes)
        return false;
    return carryPaint(model, "Replace Model");
}

bool MainWindow::newModelLayout(const QSet<int>& materials)
{
    CanvasView* v = currentView();
    if (!v || !v->document()->model() || materials.isEmpty())
        return false;
    auto model = std::make_shared<Model3d>(*v->document()->model());
    const int size = std::max(v->document()->width(), v->document()->height());
    auto ok = std::make_shared<bool>(false);
    if (!Background::run(this, "Making the texture layout…", [model, materials, size, ok](const std::shared_ptr<Background::Progress>& p) { *ok = ModelUnwrap::unwrap(*model, materials, size, tell(p)); }))
        return false;
    if (!*ok) {
        QMessageBox::warning(this, "New Texture Layout", "No texture layout could be made for this model.");
        return false;
    }
    for (int m : materials) // (pictures for the old layout: the paint of the pages takes their place)
        model->materials[m].maps = {};
    return carryPaint(model, "New Texture Layout");
}

bool MainWindow::addModelDetail(const QString& path)
{
    CanvasView* v = currentView();
    if (!v || !v->document()->model())
        return false;
    const bool ask = m_quietOpen == 0 && m_unattended == 0;
    QString error;
    bool stopped = false;
    const std::shared_ptr<Model3d> fine = Background::readModel(this, path, &error, &stopped);
    if (stopped)
        return false;
    if (!fine) {
        if (ask)
            QMessageBox::warning(this, "Detail from a Finer Model", QString("Could not use \"%1\".\n\n%2").arg(QFileInfo(path).fileName(), error));
        return false;
    }
    QSettings().setValue("model/dir", QFileInfo(path).absolutePath());

    struct Work {
        ModelPtr simple, fine;
        float apart = 0;
        ModelBake::Options options;
        QVector<int> materials;
        QVector<QSize> sizes;
        QVector<ModelBake::Result> results;
        bool ok = false;
    };
    auto work = std::make_shared<Work>();
    work->simple = v->document()->model();
    if (!Background::run(this, "Comparing the models…", [work, fine](const std::shared_ptr<Background::Progress>&) {
            work->fine = ModelBake::moved(*fine, ModelBake::align(*work->simple, *fine));
            work->apart = ModelBake::distance(work->simple, work->fine);
        }))
        return false;
    ModelDetailDialog dlg(*work->simple, *fine, work->apart, ModelDoc::current(v->document()).material, this);
    if (ask && dlg.exec() != QDialog::Accepted)
        return false;
    work->options.reach = dlg.reach();
    work->options.color = ask ? dlg.color() : true;
    work->options.fine = ask && dlg.smooth();
    if (currentView() != v)
        return false;
    v->finishTool();
    Document* d = v->document();
    const std::shared_ptr<PageSet> set = ModelDoc::editable(d);
    QVector<quint64> normals, colors;
    const QSet<int> materials = dlg.materials();
    for (int m = 0; m < work->simple->materials.size(); ++m) {
        if (!materials.contains(m) || !work->simple->materials[m].hasUv)
            continue;
        work->materials << m;
        normals << ModelDoc::ensure(d, *set, m, Model3d::Normal, false);
        colors << (work->options.color ? ModelDoc::ensure(d, *set, m, Model3d::Color, false) : 0);
        for (const DocPagePtr& p : set->pages)
            if (p->id == normals.last())
                work->sizes << p->size;
    }
    if (!Background::run(this, "Taking the detail over…", [work](const std::shared_ptr<Background::Progress>& p) {
            QVector<QImage> pictures;
            if (work->options.color)
                for (const Model3d::Material& m : work->fine->materials)
                    pictures << ModelDoc::picture(m.maps[Model3d::Color]);
            const int count = int(work->materials.size());
            for (int i = 0; i < count; ++i) {
                work->results << ModelBake::bake(work->simple, work->materials[i], work->sizes[i], work->fine, pictures, work->options, tell(p, i * 100 / count, (i + 1) * 100 / count));
                if (work->results.last().normal.isNull())
                    return;
            }
            work->ok = true;
        }) || !work->ok)
        return false;
    int found = 0;
    for (const ModelBake::Result& r : std::as_const(work->results))
        found += r.found;
    if (!found) {
        if (ask)
            QMessageBox::information(this, "Detail from a Finer Model", "Nothing was found close enough to your model. Try a larger distance, or a model that has the same shape.");
        return false;
    }
    const QString name = "Detail from " + fine->name;
    auto put = [&](quint64 id, const QImage& picture) {
        for (DocPagePtr& p : set->pages) {
            if (p->id != id)
                continue;
            const LayerPtr was = p->tree();
            if (!was)
                return;
            const LayerPtr root = was->shallowClone();
            QImage img = picture.convertToFormat(QImage::Format_ARGB32_Premultiplied);
            if (img.size() != p->size)
                img = img.scaled(p->size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_ARGB32_Premultiplied);
            const LayerPtr layer = Layer::createPixelLayer(name, img);
            int at = int(root->children.size());
            for (int i = 0; i < int(root->children.size()); ++i) // done again: takes the place of the last one
                if (root->children[size_t(i)]->name == name) {
                    root->takeChild(root->children[size_t(i)].get());
                    at = i;
                    break;
                }
            root->addChild(layer, at);
            auto now = std::make_shared<DocPage>(*p);
            now->activePath = {at};
            now->setTree(root);
            p = now;
            return;
        }
    };
    for (int i = 0; i < work->results.size(); ++i) {
        put(normals[i], work->results[i].normal);
        if (work->options.color)
            put(colors[i], work->results[i].color);
    }
    d->setPages(set, d->livePage(), "Detail from a Finer Model"); // (stays where one paints)
    statusBar()->showMessage("The detail is on the model now. It is a layer of its normal map: choose Normal in the 3D view to change it.", 12000);
    return true;
}
