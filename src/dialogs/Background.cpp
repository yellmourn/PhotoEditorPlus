#include "Background.h"

#include "../model/ModelImport.h"

#include <QEventLoop>
#include <QFutureWatcher>
#include <QProgressDialog>
#include <QTimer>
#include <QtConcurrent>

namespace Background {

bool run(QWidget* parent, const QString& text, const std::function<void(const std::shared_ptr<Progress>&)>& work)
{
    auto progress = std::make_shared<Progress>();
    QProgressDialog box(text, "Cancel", 0, 0, parent);
    box.setWindowModality(Qt::WindowModal);
    box.setMinimumDuration(400);
    box.setAutoClose(false);
    box.setAutoReset(false);
    QFutureWatcher<void> watch;
    QEventLoop loop;
    QObject::connect(&watch, &QFutureWatcher<void>::finished, &loop, &QEventLoop::quit);
    QTimer tick;
    QObject::connect(&tick, &QTimer::timeout, &loop, [&] {
        if (const int v = progress->value; v >= 0 && box.maximum() == 0)
            box.setMaximum(100);
        box.setValue(std::max(0, progress->value.load()));
        if (box.wasCanceled()) {
            progress->stop = true;
            loop.quit();
        }
    });
    tick.start(60);
    watch.setFuture(QtConcurrent::run([work, progress] { work(progress); }));
    if (!watch.isFinished())
        loop.exec();
    return !progress->stop;
}

std::shared_ptr<Model3d> readModel(QWidget* parent, const QString& path, QString* error, bool* stopped)
{
    struct Result {
        std::shared_ptr<Model3d> model;
        QString error;
    };
    auto r = std::make_shared<Result>();
    *stopped = !run(parent, "Reading the model…", [r, path](const std::shared_ptr<Progress>&) { r->model = ModelImport::read(path, &r->error); });
    if (*stopped)
        return nullptr;
    *error = r->error;
    return r->model;
}

} // namespace Background
