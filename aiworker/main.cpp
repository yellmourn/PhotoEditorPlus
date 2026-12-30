// PhotoEditorPlus.AIWorker: runs the offline AI models in their own process, so a model or graphics
// driver failure can never take the editor (or the open documents) down with it.
// Usage: PhotoEditorPlus.AIWorker --connect <socket name> [--engine auto|dml|cuda|cpu] [--device N] [--idle seconds]
//        PhotoEditorPlus.AIWorker --probe   (prints which engines load, as JSON)
#include "ImageEngine.h"
#include "OrtRuntime.h"
#include "Tasks.h"

#include "../src/ai/AiCatalog.h"
#include "../src/ai/AiProtocol.h"
#include "../src/CrashHandler.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QElapsedTimer>
#include <QImage>
#include <QJsonArray>
#include <QLocalSocket>
#include <QPointer>
#include <QTextStream>
#include <QTimer>

#include <atomic>
#include <thread>

namespace {

QStringList engineSearchDirs()
{
    return AiCatalog::engineDirs();
}

class Server : public QObject {
public:
    Server(Ai::Runtime* rt, int idleSeconds) : m_rt(rt), m_worker(rt)
    {
        m_idle.setSingleShot(true);
        m_idle.setInterval(idleSeconds * 1000);
        QObject::connect(&m_idle, &QTimer::timeout, this, [this] {
            if (!m_busy)
                m_worker.unloadAll();
        });
    }

    bool connectTo(const QString& name)
    {
        m_sock.connectToServer(name);
        if (!m_sock.waitForConnected(10000))
            return false;
        QObject::connect(&m_sock, &QLocalSocket::readyRead, this, [this] { onRead(); });
        QObject::connect(&m_sock, &QLocalSocket::disconnected, qApp, &QCoreApplication::quit);
        return true;
    }

    void send(const QJsonObject& o, const QList<QByteArray>& blobs = {})
    {
        m_sock.write(AiProtocol::encode(o, blobs));
        m_sock.flush();
    }

private:
    void onRead()
    {
        m_reader.feed(m_sock.readAll());
        AiProtocol::Message msg;
        while (m_reader.next(msg))
            handle(msg);
    }

    void handle(const AiProtocol::Message& msg)
    {
        const QString cmd = msg.json.value("cmd").toString();
        if (cmd == "hello") {
            QJsonObject o{{"type", "hello"}, {"engine", Ai::engineName(m_rt->engine())}, {"version", m_rt->runtimeVersion()},
                          {"library", m_rt->libraryPath()}, {"cudaProblem", m_rt->cudaProblem()}};
            send(o);
        } else if (cmd == "cancel") {
            const int id = msg.json.value("id").toInt();
            for (int i = 0; i < m_waiting.size(); ++i)
                if (m_waiting[i].json.value("id").toInt() == id) {
                    m_waiting.removeAt(i);
                    send({{"type", "result"}, {"id", id}, {"ok", false}, {"error", "Cancelled."}});
                    return;
                }
            if (m_busy && id != 0 && id != m_running)
                return; // already finished
            m_cancel = true;
            m_worker.cancel();
        } else if (cmd == "unload") {
            if (!m_busy)
                m_worker.unloadAll();
        } else if (cmd == "quit") {
            qApp->quit();
        } else if (cmd == "run") {
            if (m_busy) {
                m_waiting << msg;
                return;
            }
            start(msg);
        }
    }

    void start(const AiProtocol::Message& msg)
    {
        auto job = std::make_shared<Ai::Job>();
        const QJsonObject j = msg.json;
        const int id = j.value("id").toInt();
        job->task = j.value("task").toString();
        job->modelId = j.value("model").toString();
        job->onProcessor = j.value("cpu").toBool();
        job->careful = j.value("careful").toInt();
        job->params = j.value("params").toObject();
        const int w = j.value("w").toInt(), h = j.value("h").toInt();
        if (!msg.blobs.isEmpty())
            job->image = AiProtocol::blobImage(msg.blobs[0], w, h, j.value("fmt").toString("rgba8"));
        int next = 1;
        if (j.value("mask").toBool() && msg.blobs.size() > next)
            job->mask = AiProtocol::blobImage(msg.blobs[next++], w, h, "gray8");
        const QJsonArray extras = j.value("extras").toArray();
        for (const QJsonValue& s : extras)
            if (msg.blobs.size() > next)
                job->extras << AiProtocol::blobImage(msg.blobs[next++], s[0].toInt(), s[1].toInt(), "rgba8");
        // (Only what kind of job: never the text typed for it.)
        CrashHandler::push((QDateTime::currentDateTime().toString("yyyy-MM-dd hh:mm:ss.zzz") + "  did  AI job " + job->task + " (" + job->modelId + ") with "
                            + Ai::engineName(m_rt->engine()) + (job->onProcessor ? ", on the processor" : "")).toUtf8());
        m_busy = true;
        m_running = id;
        m_cancel = false;
        m_idle.stop();
        job->cancelled = &m_cancel;
        QPointer<Server> self(this);
        job->progress = [self, id](double v) {
            QMetaObject::invokeMethod(qApp, [self, id, v] {
                if (self)
                    self->send({{"type", "progress"}, {"id", id}, {"value", v}});
            });
        };
        std::thread([self, job, id, worker = &m_worker] {
            CrashHandler::watchThread();
            Ai::Result res = worker->run(*job);
            QMetaObject::invokeMethod(qApp, [self, id, res] {
                if (!self)
                    return;
                self->m_busy = false;
                self->m_idle.start();
                if (!self->m_waiting.isEmpty())
                    QTimer::singleShot(0, self, [self] {
                        if (self && !self->m_busy && !self->m_waiting.isEmpty())
                            self->start(self->m_waiting.takeFirst());
                    });
                if (!res.error.isEmpty() || res.image.isNull()) {
                    self->send({{"type", "result"}, {"id", id}, {"ok", false},
                                {"error", res.error.isEmpty() ? QString("The AI gave no result.") : res.error}, {"cardLost", res.cardLost}});
                    return;
                }
                QString fmt;
                const QByteArray blob = AiProtocol::imageBlob(res.image, &fmt);
                QJsonObject o{{"type", "result"}, {"id", id}, {"ok", true}, {"w", res.image.width()}, {"h", res.image.height()},
                              {"fmt", fmt}, {"info", res.info}, {"cardLost", res.cardLost}};
                if (!res.rect.isEmpty())
                    o["rect"] = QJsonArray{res.rect.x(), res.rect.y(), res.rect.width(), res.rect.height()};
                self->send(o, {blob});
            });
        }).detach();
    }

    Ai::Runtime* m_rt;
    Ai::Worker m_worker;
    QLocalSocket m_sock;
    AiProtocol::Reader m_reader;
    QTimer m_idle;
    bool m_busy = false;
    int m_running = 0;
    QList<AiProtocol::Message> m_waiting;
    std::atomic<bool> m_cancel{false};
};

// Runs one image model on a picture and says how it went, for finding out what a graphics card can do.
int tryModel(Ai::Runtime& rt, const QString& model, const QString& picture, const QString& outFile, int size, int steps, bool processor, const QString& prompt,
             const QStringList& references, int seed, QTextStream& out)
{
    const AiCatalog::Model* m = AiCatalog::findModel(model);
    if (!m) {
        out << "No model called " << model << "\n";
        return 2;
    }
    Ai::Job job;
    job.task = m->task;
    job.modelId = model;
    job.onProcessor = processor;
    QImage img(picture);
    if (img.isNull()) { // a sky over a field
        img = QImage(1024, 768, QImage::Format_RGBA8888);
        for (int y = 0; y < img.height(); ++y)
            for (int x = 0; x < img.width(); ++x)
                img.setPixelColor(x, y, y < 400 ? QColor(90 + y / 5, 140 + y / 5, 230) : QColor(60 + (x * 7 + y * 13) % 30, 130 + (x * 5 + y * 3) % 40, 50));
    }
    job.image = img.convertToFormat(QImage::Format_RGBA8888);
    job.mask = QImage(img.size(), QImage::Format_Grayscale8); // the right quarter is new, as in Generative Expand
    for (int y = 0; y < img.height(); ++y)
        for (int x = 0; x < img.width(); ++x)
            job.mask.scanLine(y)[x] = x > img.width() * 3 / 4 ? 255 : 0;
    job.params = {{"size", size}, {"seed", seed}, {"prompt", !prompt.isEmpty() ? prompt : QString(m->task == "edit" ? "Make it sunset." : "")}};
    if (steps > 0)
        job.params["steps"] = steps;
    for (const QString& r : references)
        job.extras << QImage(r).convertToFormat(QImage::Format_RGBA8888);
    QElapsedTimer t;
    t.start();
    Ai::Worker worker(&rt);
    const Ai::Result r = worker.run(job);
    out << (r.error.isEmpty() ? "OK" : "FAILED") << " " << model << " size " << size << " engine " << Ai::engineName(rt.engine())
        << (processor ? " (processor)" : "") << " in " << t.elapsed() / 1000.0 << " s " << r.error << "\n";
    out.flush();
    if (!r.image.isNull() && !outFile.isEmpty())
        r.image.save(outFile);
    return r.error.isEmpty() ? 0 : 1;
}

} // namespace

int main(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setOrganizationName("PhotoEditorPlus");
    QCoreApplication::setApplicationName("PhotoEditorPlus");
    const QStringList args = app.arguments();
    auto arg = [&](const QString& name, const QString& def) {
        const int i = args.indexOf(name);
        return i >= 0 && i + 1 < args.size() ? args[i + 1] : def;
    };
    // A crash leaves a report beside the editor's own. No memory file: it would hold bits of pictures and prompts.
    if (const QString reports = arg("--reports", QString()); !reports.isEmpty())
        CrashHandler::install({reports, "helper", "AI helper", false});
    QTextStream out(stdout);
    if (args.contains("--probe")) {
        // Which engines load on this PC (used by Local Models > Re-detect Hardware).
        QJsonObject o;
        for (const QString& e : {QString("cuda"), QString("dml"), QString("cpu")}) {
            Ai::Runtime rt;
            QString why;
            const bool ok = rt.load(Ai::engineFromName(e), engineSearchDirs(), &why);
            o[e] = ok ? QJsonObject{{"ok", true}, {"version", rt.runtimeVersion()}} : QJsonObject{{"ok", false}, {"why", why}};
        }
        Ai::ImageEngine images; // Z-Image and Qwen
        QString why;
        o["images"] = images.load(&why) ? QJsonObject{{"ok", true}, {"version", images.version()}, {"cards", QJsonArray::fromStringList(images.cards())}}
                                        : QJsonObject{{"ok", false}, {"why", why}};
        out << QJsonDocument(o).toJson(QJsonDocument::Compact) << "\n";
        return 0;
    }
    Ai::Runtime rt;
    rt.deviceId = arg("--device", "0").toInt();
    rt.threads = arg("--threads", "0").toInt();
    QString why;
    const Ai::Engine wanted = Ai::engineFromName(arg("--engine", "auto"));
    bool loaded = rt.load(wanted, engineSearchDirs(), &why);
    if (!loaded && wanted == Ai::Engine::Cuda) // the card can do it with DirectML too, much faster than the processor
        loaded = rt.load(Ai::Engine::DirectML, engineSearchDirs(), &why) || rt.load(Ai::Engine::Cpu, engineSearchDirs(), &why);
    else if (!loaded && wanted != Ai::Engine::Auto)
        loaded = rt.load(Ai::Engine::Auto, engineSearchDirs(), &why); // the chosen engine is missing: use what's there
    if (const QString model = arg("--try", QString()); !model.isEmpty())
        return loaded ? tryModel(rt, model, arg("--picture", QString()), arg("--out", QString()), arg("--size", "768").toInt(), arg("--steps", "0").toInt(), args.contains("--processor"),
                                 arg("--prompt", QString()), arg("--references", QString()).split(',', Qt::SkipEmptyParts), arg("--seed", "7").toInt(), out)
                      : (out << why << "\n", 2);
    Server server(&rt, std::max(30, arg("--idle", "180").toInt()));
    const QString name = arg("--connect", QString());
    if (name.isEmpty()) {
        out << "PhotoEditorPlus.AIWorker: start it from PhotoEditorPlus (needs --connect).\n";
        return 2;
    }
    if (!server.connectTo(name))
        return 3;
    if (!loaded) {
        server.send({{"type", "hello"}, {"error", why}});
        QTimer::singleShot(500, &app, &QCoreApplication::quit);
    }
    return app.exec();
}
