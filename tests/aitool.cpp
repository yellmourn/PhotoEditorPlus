// Developer tool: runs one offline AI job through the real worker.
// aitool <task> <image> <out.png> [mask.png] [params json] [model id]
#include "ai/AiCatalog.h"
#include "ai/AiClient.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QImage>
#include <QJsonDocument>
#include <QTextStream>

int main(int argc, char* argv[])
{
    QApplication app(argc, argv);
    QApplication::setOrganizationName("PhotoEditorPlus");
    QApplication::setApplicationName("PhotoEditorPlus");
    QTextStream out(stdout);
    const QStringList a = app.arguments();
    if (a.size() < 4) {
        out << "aitool <task> <image> <out.png> [mask.png] [params json] [model id]\n";
        return 2;
    }
    const QImage img(a[2]);
    const QImage mask = a.size() > 4 && !a[4].isEmpty() ? QImage(a[4]) : QImage();
    const QJsonObject params = a.size() > 5 ? QJsonDocument::fromJson(a[5].toUtf8()).object() : QJsonObject();
    const QString model = a.size() > 6 ? a[6] : QString();
    QElapsedTimer t;
    t.start();
    const AiResult r = AiClient::runWithProgress(nullptr, a[1], a[1], img, mask, params, model);
    out << (r.ok ? "ok" : "error: " + r.error) << " in " << t.elapsed() << " ms, engine " << AiClient::instance()->engineInUse()
        << ", rect " << r.rect.x() << "," << r.rect.y() << " " << r.rect.width() << "x" << r.rect.height() << "\n";
    if (r.ok)
        r.image.save(a[3]);
    AiClient::instance()->stop();
    return r.ok ? 0 : 1;
}
