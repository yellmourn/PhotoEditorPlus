// Developer tool: runs one offline AI job through the real worker.
// aitool <task> <image> <out.png> [mask.png] [params json] [model id] [second image]
#include "Filters.h"
#include "Gmic.h"
#include "ai/AiCatalog.h"
#include "ai/AiClient.h"

#include <QApplication>
#include <QColor>
#include <QElapsedTimer>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTextStream>

int main(int argc, char* argv[])
{
    QApplication app(argc, argv);
    QApplication::setOrganizationName("PhotoEditorPlus");
    QApplication::setApplicationName("PhotoEditorPlus");
    QTextStream out(stdout);
    const QStringList a = app.arguments();
    if (a.size() == 2 && a[1] == "--gmic") {
        // Build-machine check of the G'MIC helper: filters that need its parts (Fourier, fonts, color tables, networks).
        QImage img(160, 120, QImage::Format_ARGB32_Premultiplied);
        for (int y = 0; y < img.height(); ++y)
            for (int x = 0; x < img.width(); ++x)
                img.setPixel(x, y, qRgb(x * 255 / 160, y * 255 / 120, (x / 10 + y / 10) % 2 ? 200 : 60));
        Gmic::addFilters();
        int fails = 0, ran = 0;
        for (const char* id : {"fx_freaky_bw", "fx_unsharp", "fx_painting", "fx_scale2x_cnn", "fx_watermark_fourier", "fx_smooth_haar", "fx_apply_haldclut", "fx_vintage_bw", "fx_tk_vintage",
                               "fx_watermark_visible", "fx_old_photo", "fx_light_leaks", "fx_mosaic"}) {
            if (!Filters::find(QString("gmic:") + id))
                continue; // (not in this version of the list)
            QElapsedTimer t;
            t.start();
            QImage b = img;
            Filters::run(QString("gmic:") + id, b, {}, {});
            const bool ok = Gmic::lastError().isEmpty() && !b.isNull();
            fails += !ok;
            ++ran;
            out << (ok ? "ok    " : "FAIL  ") << id << "  " << t.elapsed() << " ms  " << Gmic::lastError() << Qt::endl;
        }
        out << ran << " G'MIC filters, " << fails << " failed" << Qt::endl;
        return fails || ran < 8 ? 1 : 0;
    }
    if (a.size() == 2 && a[1] == "--selftest") {
        // Build-machine check: every installed task once on a made-up picture (PEP_AI_ENGINE picks the engine).
        QImage img(96, 64, QImage::Format_RGBA8888);
        img.fill(QColor(20, 40, 200));
        for (int y = 16; y < 48; ++y)
            for (int x = 32; x < 64; ++x)
                img.setPixelColor(x, y, QColor(240, 200, 30));
        QImage hole(img.size(), QImage::Format_Grayscale8);
        hole.fill(0);
        for (int y = 20; y < 30; ++y)
            for (int x = 5; x < 15; ++x)
                hole.setPixel(x, y, 255);
        int fails = 0, ran = 0;
        for (const QString& name : {QString(AiCatalog::kSubject), QString(AiCatalog::kUpscale), QString(AiCatalog::kInpaint), QString(AiCatalog::kDepth),
                                    QString(AiCatalog::kScene), QString(AiCatalog::kDenoise), QString(AiCatalog::kHarmonize), QString(AiCatalog::kFaces), QString(AiCatalog::kPlates),
                                    QString(AiCatalog::kColorize), QString(AiCatalog::kJpeg), QString(AiCatalog::kStyle), QString(AiCatalog::kNames), QString(AiCatalog::kSearch), QString("words"),
                                    QString(AiCatalog::kRestoreFace), QString(AiCatalog::kObject), QString(AiCatalog::kFind), QString(AiCatalog::kGenerate), QString(AiCatalog::kEdit), QString(AiCatalog::kLayers),
                                    QString("reference"), QString("references")}) { // the last two = Describe a Change with one and with three reference pictures
            const bool withReference = name.startsWith("reference");
            const QString task = withReference ? QString(AiCatalog::kEdit) : name == "words" ? QString(AiCatalog::kSearch) : name;
            if (!AiCatalog::bestModel(task, 3))
                continue;
            QElapsedTimer t;
            t.start();
            const bool wantsHole = task == AiCatalog::kInpaint || task == AiCatalog::kHarmonize || task == AiCatalog::kGenerate;
            QJsonObject params;
            if (task == AiCatalog::kUpscale)
                params = {{"scale", 2}};
            else if (task == AiCatalog::kRestoreFace)
                params = {{"points", QJsonArray{30, 20, 60, 20, 45, 32, 34, 44, 56, 44}}};
            else if (task == AiCatalog::kFind)
                params = {{"phrases", QJsonArray{"a", "z"}}};
            else if (task == AiCatalog::kObject)
                params = {{"points", QJsonArray{QJsonArray{48, 32, 1}}}, {"box", QJsonArray{30, 14, 36, 36}}};
            else if (task == AiCatalog::kGenerate || task == AiCatalog::kEdit)
                params = {{"prompt", "abc def"}};
            else if (name == "words")
                params = {{"text", "a red boat"}};
            const AiResult r = AiClient::runWithProgress(nullptr, task, task, img, wantsHole ? hole : QImage(), params, QString(),
                                                         name == "references" ? QList<QImage>{img, img, img} : task == AiCatalog::kStyle || withReference ? QList<QImage>{img} : QList<QImage>());
            ++ran;
            const bool moved = r.info.value("ranOnProcessor").toBool(); // the card failed and the processor took over
            fails += !r.ok || moved || (r.image.isNull() && r.info.isEmpty());
            if (task == AiCatalog::kFind) { // the yellow square, once, and nothing for the word that isn't there
                const QJsonArray found = r.info.value("found").toArray();
                fails += found.size() < 1 || found.size() > 2 || found[0].toObject().value("phrase").toString() != "a" || r.image.height() != r.image.width() * found.size()
                         || qGray(r.image.pixel(r.image.width() / 2, r.image.width() / 2)) < 200 || qGray(r.image.pixel(1, 1)) > 50;
            }
            out << (r.ok ? "ok   " : "FAIL ") << name << " in " << t.elapsed() << " ms, engine " << AiClient::instance()->engineInUse()
                << (r.ok ? QString(moved ? " (the graphics card failed, done on the processor)" : "") : " (" + r.error + ")") << "\n";
            out.flush();
        }
        // Every image model the person can choose, one after the other: the engines have to make room for each other.
        for (const char* task : {AiCatalog::kGenerate, AiCatalog::kEdit})
            for (const AiCatalog::Model* m : AiClient::modelChoices(task)) {
                const AiResult r = AiClient::runWithProgress(nullptr, task, task, img, task == AiCatalog::kGenerate ? hole : QImage(), {{"prompt", "abc def"}}, m->id);
                ++ran;
                fails += !r.ok || r.image.isNull();
                out << (r.ok ? "ok   " : "FAIL ") << m->id << (r.ok ? QString() : " (" + r.error + ")") << "\n";
                out.flush();
            }
        AiClient::instance()->stop();
        out << (ran && !fails ? "AI CHECK PASSED\n" : "AI CHECK FAILED\n");
        return ran && !fails ? 0 : 1;
    }
    if (a.size() < 4) {
        out << "aitool <task> <image> <out.png> [mask.png] [params json] [model id] [second image]\n";
        return 2;
    }
    const QImage img(a[2]);
    const QImage mask = a.size() > 4 && !a[4].isEmpty() ? QImage(a[4]) : QImage();
    const QJsonObject params = a.size() > 5 ? QJsonDocument::fromJson(a[5].toUtf8()).object() : QJsonObject();
    const QString model = a.size() > 6 ? a[6] : QString();
    QElapsedTimer t;
    t.start();
    const AiResult r = AiClient::runWithProgress(nullptr, a[1], a[1], img, mask, params, model, a.size() > 7 ? QList<QImage>{QImage(a[7])} : QList<QImage>());
    out << (r.ok ? "ok" : "error: " + r.error) << " in " << t.elapsed() << " ms, engine " << AiClient::instance()->engineInUse()
        << ", rect " << r.rect.x() << "," << r.rect.y() << " " << r.rect.width() << "x" << r.rect.height() << "\n";
    if (!r.info.isEmpty())
        out << QJsonDocument(r.info).toJson(QJsonDocument::Compact) << "\n";
    if (r.ok)
        r.image.save(a[3]);
    AiClient::instance()->stop();
    return r.ok ? 0 : 1;
}
