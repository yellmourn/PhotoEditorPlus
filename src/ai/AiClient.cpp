#include "AiClient.h"

#include "AiCatalog.h"
#include "AiProtocol.h"
#include "CrashLog.h"
#include "Preferences.h"

#include <QCoreApplication>
#include <QEventLoop>
#include <QFileInfo>
#include <QJsonArray>
#include <QLocalServer>
#include <QLocalSocket>
#include <QProgressDialog>
#include <QRandomGenerator>
#include <QSettings>
#include <QTimer>

#include <utility>

AiClient* AiClient::instance()
{
    static AiClient* c = new AiClient;
    return c;
}

AiClient::AiClient()
{
    m_reader = new AiProtocol::Reader;
    connect(qApp, &QCoreApplication::aboutToQuit, this, &AiClient::stop);
}

AiClient::~AiClient()
{
    delete m_reader;
}

bool AiClient::available()
{
    return AiCatalog::aiAvailable();
}

bool AiClient::hasTask(const QString& task)
{
    return AiCatalog::runtimeInstalled() && AiCatalog::bestModel(task, Preferences::get().aiMaxTier) != nullptr;
}

QList<const AiCatalog::Model*> AiClient::modelChoices(const QString& task)
{
    return AiCatalog::modelChoices(task, Preferences::get().aiMaxTier);
}

// Kept by name, so a finer version of the chosen model takes its place by itself.
void AiClient::chooseModel(const QString& task, const QString& modelId)
{
    if (const AiCatalog::Model* m = AiCatalog::findModel(modelId))
        QSettings().setValue("ai/model/" + task, AiCatalog::modelName(*m));
}

const AiCatalog::Model* AiClient::chosenModel(const QString& task)
{
    const QList<const AiCatalog::Model*> all = modelChoices(task);
    const QString name = QSettings().value("ai/model/" + task).toString();
    for (const AiCatalog::Model* m : all)
        if (!name.isEmpty() && AiCatalog::modelName(*m) == name)
            return m;
    return all.value(0);
}

// What the helper is told when it starts; it can't change its engine afterwards.
static QStringList workerSettings()
{
    static const char* engines[] = {"auto", "dml", "cuda", "cpu"};
    const Prefs& p = Preferences::get();
    return {"--engine", qEnvironmentVariable("PEP_AI_ENGINE", engines[std::clamp(p.aiEngine, 0, 3)]),
            "--device", QString::number(p.aiDevice), "--idle", QString::number(std::max(1, p.aiIdleMinutes) * 60)};
}

qint64 AiClient::workerPid() const
{
    return m_proc ? m_proc->processId() : 0;
}

void AiClient::workerGone()
{
    m_ready = false;
    m_engine.clear();
    m_cudaProblem.clear();
    delete m_reader; // half a message may be left in it
    m_reader = new AiProtocol::Reader;
    if (m_sock) {
        m_sock->deleteLater();
        m_sock = nullptr;
    }
    emit workerChanged();
}

bool AiClient::ensureWorker(QString* why)
{
    if (m_proc && m_proc->state() != QProcess::NotRunning) {
        // "Run AI with" was changed in Preferences: a new helper, unless this one still has work to do.
        if (!m_pending.empty() || m_workerSettings == workerSettings())
            return true;
        CrashLog::note("AI helper starts again: its settings were changed");
        m_proc->disconnect(this); // stopped on purpose, and its end must not touch the jobs of the new one
        stop();
        m_proc->waitForFinished(3000);
        workerGone();
    }
    const QString exe = AiCatalog::workerPath();
    if (!QFileInfo::exists(exe)) {
        *why = "The offline AI add-on isn't installed.";
        return false;
    }
    if (!m_server) {
        m_server = new QLocalServer(this);
        connect(m_server, &QLocalServer::newConnection, this, [this] {
            QLocalSocket* s = m_server->nextPendingConnection();
            if (!s)
                return;
            if (m_sock)
                m_sock->deleteLater();
            m_sock = s;
            connect(s, &QLocalSocket::readyRead, this, &AiClient::onData);
            s->write(AiProtocol::encode({{"cmd", "hello"}}));
        });
    }
    if (!m_server->isListening()) {
        const QString name = QString("pep-ai-%1-%2").arg(QCoreApplication::applicationPid()).arg(QRandomGenerator::global()->generate(), 0, 16);
        QLocalServer::removeServer(name);
        m_server->setSocketOptions(QLocalServer::UserAccessOption);
        if (!m_server->listen(name)) {
            *why = "The AI helper's connection couldn't be opened: " + m_server->errorString();
            return false;
        }
    }
    delete m_proc;
    m_proc = new QProcess(this);
    m_proc->setProcessChannelMode(QProcess::ForwardedChannels);
    connect(m_proc, &QProcess::finished, this, [this](int code, QProcess::ExitStatus st) {
        const bool unexpected = !m_stopping && (st == QProcess::CrashExit || !m_pending.empty());
        if (m_cardLost && m_pending.empty()) {
            m_cardLost = false; // stopped on purpose, nothing was waiting
        } else if (unexpected) {
            CrashLog::note(QString("AI helper stopped (exit %1, %2)").arg(code).arg(st == QProcess::CrashExit ? "crash" : "normal"));
            if (!m_cardLost) {
                QStringList jobs;
                for (const auto& [id, p] : m_pending)
                    if (p.sent)
                        jobs << p.json.value("task").toString() + " (" + p.model + ")";
                CrashLog::writeHelperReport(m_started, code, "engine " + m_engine + ", working on " + (jobs.isEmpty() ? QString("nothing") : jobs.join(", ")));
            }
            QTimer::singleShot(0, this, [this] {
                const bool lost = std::exchange(m_cardLost, false);
                if (retryAnotherWay(lost))
                    return;
                if (lost)
                    failAll("Your graphics card stopped responding while the AI was working, also when tried again at a "
                        "smaller size. Your document is safe.\n\nA newer graphics driver often helps. You can also choose another engine "
                        "in Preferences > Local Models.");
                else
                    failAll("The AI helper stopped unexpectedly (it may have run out of graphics memory). Your document is safe; "
                    "try again, or pick a smaller tier or the Processor engine in Preferences > Local Models.");
            });
        }
        workerGone();
    });
    m_workerSettings = workerSettings();
    const QStringList args = QStringList{"--connect", m_server->fullServerName()} + m_workerSettings
        + (CrashLog::folder().isEmpty() ? QStringList() : QStringList{"--reports", CrashLog::folder()});
    m_started = QDateTime::currentDateTime();
    m_ready = false;
    m_stopping = false;
    m_proc->start(exe, args);
    if (!m_proc->waitForStarted(10000)) {
        *why = "The AI helper didn't start: " + m_proc->errorString();
        return false;
    }
    CrashLog::note("AI helper started");
    emit workerChanged();
    return true;
}

// Models that brought the helper or the graphics card down on this PC: from then on the small ones run on the processor
// and the big ones on smaller pictures (768 pixels, after a second time 512; until the engine is changed in Preferences, or the app is updated).
constexpr int kCancelMs = 6000; // how long the helper may take to answer Cancel

static QString processorKey()
{
    const Prefs& p = Preferences::get();
    return QString("%1/%2/%3").arg(QCoreApplication::applicationVersion()).arg(p.aiEngine).arg(p.aiDevice);
}

static QStringList modelList(const char* key)
{
    QSettings s;
    return s.value("ai/processorFor").toString() == processorKey() ? s.value(key).toStringList() : QStringList();
}

static QStringList processorModels()
{
    return modelList("ai/processorModels");
}

static QStringList carefulModels()
{
    return modelList("ai/carefulModels");
}

void AiClient::send(int id)
{
    const auto it = m_pending.find(id);
    if (it == m_pending.end() || !m_sock)
        return;
    m_sock->write(AiProtocol::encode(it->second.json, it->second.blobs));
    it->second.sent = true;
}

void AiClient::resendAll()
{
    m_queue.clear();
    for (auto& [id, p] : m_pending) {
        p.sent = false;
        m_queue << id;
    }
}

void AiClient::endWorker()
{
    m_ready = false; // new jobs wait for the next helper
    if (m_proc)
        m_proc->kill();
}

bool AiClient::retryAnotherWay(bool cardLost)
{
    // The oldest job sent was the one running.
    auto running = m_pending.end();
    for (auto it = m_pending.begin(); it != m_pending.end(); ++it)
        if (it->second.sent) {
            running = it;
            break;
        }
    if (running == m_pending.end() && cardLost) { // that job is done already, these only waited behind it
        resendAll();
        QString why;
        return ensureWorker(&why);
    }
    if (running == m_pending.end() || running->second.json.value("cpu").toBool())
        return false;
    const AiCatalog::Model* m = AiCatalog::findModel(running->second.model);
    if (!m)
        return false;
    const bool big = m->spec.value("vramMB").toInt() > 2500; // would take many minutes on the processor
    if (big && running->second.json.value("careful").toInt() >= 2)
        return false;
    QStringList onProcessor = processorModels(), careful = carefulModels();
    (big ? careful : onProcessor) << running->second.model;
    QSettings s;
    s.setValue("ai/processorFor", processorKey());
    s.setValue("ai/processorModels", onProcessor);
    s.setValue("ai/carefulModels", careful);
    CrashLog::note(QString("AI model %1 runs %2 from now on").arg(running->second.model, big ? "at a smaller size" : "on the processor"));
    for (auto& [id, p] : m_pending) {
        if (onProcessor.contains(p.model))
            p.json["cpu"] = true;
        if (const int times = int(careful.count(p.model)))
            p.json["careful"] = times;
    }
    resendAll();
    QString why;
    return ensureWorker(&why);
}

int AiClient::run(const QString& task, const QImage& image, const QImage& mask, const QJsonObject& params, Callback done,
                  const QString& modelId, const QList<QImage>& extras)
{
    const int id = m_nextId++;
    QString model = modelId;
    if (model.isEmpty()) {
        if (const AiCatalog::Model* m = chosenModel(task))
            model = m->id;
    }
    auto fail = [done](const QString& why) {
        QTimer::singleShot(0, qApp, [done, why] {
            AiResult r;
            r.error = why;
            done(r);
        });
    };
    if (model.isEmpty()) {
        fail("No AI model for this is installed (see Preferences > Local Models).");
        return id;
    }
    QString why;
    if (!ensureWorker(&why)) {
        fail(why);
        return id;
    }
    QString fmt;
    QList<QByteArray> blobs{AiProtocol::imageBlob(image, &fmt)};
    if (!mask.isNull())
        blobs << AiProtocol::imageBlob(mask.convertToFormat(QImage::Format_Grayscale8).scaled(image.size()), &why);
    QJsonObject msg{{"cmd", "run"}, {"id", id}, {"task", task}, {"model", model}, {"params", params},
                    {"w", image.width()}, {"h", image.height()}, {"fmt", fmt}, {"mask", !mask.isNull()}};
    QJsonArray sizes;
    for (const QImage& extra : extras) {
        QString extraFmt;
        blobs << AiProtocol::imageBlob(extra.convertToFormat(QImage::Format_RGBA8888), &extraFmt);
        sizes << QJsonArray{extra.width(), extra.height()};
    }
    if (!sizes.isEmpty())
        msg["extras"] = sizes;
    if (processorModels().contains(model))
        msg["cpu"] = true;
    if (const int times = int(carefulModels().count(model)))
        msg["careful"] = times;
    Pending p;
    p.done = std::move(done);
    p.json = msg;
    p.blobs = blobs;
    p.model = model;
    m_pending.emplace(id, std::move(p));
    m_lastUse[task].start();
    if (m_ready && m_sock)
        send(id);
    else
        m_queue << id;
    CrashLog::note(QString("AI job %1 (%2)").arg(task, model));
    return id;
}

bool AiClient::isQuiet(int ms, const QString& besides) const
{
    for (const auto& [id, p] : m_pending)
        if (p.json.value("task").toString() != besides)
            return false;
    for (const auto& [task, clock] : m_lastUse)
        if (task != besides && !clock.hasExpired(ms))
            return false;
    return true;
}

void AiClient::cancel(int id)
{
    const auto it = m_pending.find(id);
    if (it == m_pending.end())
        return;
    if (!m_ready || !it->second.sent) { // no helper has it (it may be starting again)
        const Callback done = std::move(it->second.done);
        m_pending.erase(it);
        m_queue.removeAll(id);
        QTimer::singleShot(0, this, [done] {
            AiResult r;
            r.error = "Cancelled.";
            if (done)
                done(r);
        });
        return;
    }
    if (m_sock)
        m_sock->write(AiProtocol::encode({{"cmd", "cancel"}, {"id", id}}));
    // A model can be in the middle of one long step, or stuck on the graphics card: then the helper is ended, so that Cancel always works.
    QTimer::singleShot(kCancelMs, this, [this, id] {
        const auto job = m_pending.find(id);
        if (job == m_pending.end() || !job->second.sent || m_pending.size() > 1)
            return;
        CrashLog::note("AI helper ended: it didn't answer Cancel");
        stop();
    });
}

void AiClient::stop()
{
    if (!m_proc)
        return;
    m_stopping = m_proc->state() != QProcess::NotRunning;
    if (m_sock && m_sock->state() == QLocalSocket::ConnectedState) {
        m_sock->write(AiProtocol::encode({{"cmd", "quit"}}));
        m_sock->flush();
    }
    if (m_stopping && !m_proc->waitForFinished(1500)) {
        m_proc->kill();
        m_proc->waitForFinished(3000); // its end must not be taken for that of the next one
    }
    failAll("Cancelled.");
}

void AiClient::failAll(const QString& why)
{
    auto pending = std::move(m_pending);
    m_pending.clear();
    m_queue.clear();
    for (auto& [id, p] : pending) {
        AiResult r;
        r.error = why;
        if (p.done)
            p.done(r);
    }
}

void AiClient::onData()
{
    if (!m_sock)
        return;
    AiProtocol::Message msg;
    // Handling a message can run the event loop (the progress window does). Data that arrives meanwhile
    // sends no new readyRead(), so look again after each message or the answer would be left lying.
    auto next = [&] {
        if (m_sock && m_sock->bytesAvailable() > 0)
            m_reader->feed(m_sock->readAll());
        return m_reader->next(msg);
    };
    while (next()) {
        const QString type = msg.json.value("type").toString();
        if (type == "hello") {
            if (msg.json.contains("error")) {
                failAll(msg.json.value("error").toString());
                continue;
            }
            m_engine = msg.json.value("engine").toString();
            m_cudaProblem = msg.json.value("cudaProblem").toString();
            if (!m_cudaProblem.isEmpty())
                CrashLog::note(QString("CUDA can't be used, %1 is: %2").arg(m_engine, m_cudaProblem.left(300)));
            CrashLog::note("AI runs with: " + m_engine);
            m_ready = true;
            for (int id : std::as_const(m_queue))
                send(id);
            m_queue.clear();
            emit workerChanged();
        } else if (type == "progress") {
            emit progress(msg.json.value("id").toInt(), msg.json.value("value").toDouble());
        } else if (type == "result") {
            const int id = msg.json.value("id").toInt();
            auto it = m_pending.find(id);
            if (it == m_pending.end())
                continue;
            if (msg.json.value("cardLost").toBool()) { // nothing works on the card in this helper any more
                CrashLog::note(QString("The graphics card stopped responding (%1): %2").arg(it->second.model, msg.json.value("error").toString().left(300)));
                m_cardLost = true;
                endWorker();
                if (!msg.json.value("ok").toBool())
                    return; // the job is still waiting: retryAnotherWay() goes on with it
            }
            Callback done = std::move(it->second.done);
            m_lastUse[it->second.json.value("task").toString()].start();
            m_pending.erase(it);
            AiResult r;
            r.ok = msg.json.value("ok").toBool();
            r.error = msg.json.value("error").toString();
            r.info = msg.json.value("info").toObject();
            if (r.ok && !msg.blobs.isEmpty())
                r.image = AiProtocol::blobImage(msg.blobs[0], msg.json.value("w").toInt(), msg.json.value("h").toInt(),
                                                msg.json.value("fmt").toString());
            const QJsonArray ra = msg.json.value("rect").toArray();
            if (ra.size() == 4)
                r.rect = QRect(ra[0].toInt(), ra[1].toInt(), ra[2].toInt(), ra[3].toInt());
            if (r.ok && r.image.isNull()) {
                r.ok = false;
                r.error = "The AI result couldn't be read.";
            }
            const bool ended = msg.json.value("cardLost").toBool();
            if (ended) // the processor finished this one; jobs waiting behind it go to a new helper
                for (auto& [other, p] : m_pending)
                    p.sent = false;
            if (done)
                done(r);
            if (ended)
                return;
        }
    }
}

AiResult AiClient::runWithProgress(QWidget* parent, const QString& title, const QString& task, const QImage& image,
                                   const QImage& mask, const QJsonObject& params, const QString& modelId, const QList<QImage>& extras)
{
    AiClient* c = instance();
    AiResult result;
    bool finished = false;
    QEventLoop loop;
    const int id = c->run(task, image, mask, params, [&](const AiResult& r) {
        result = r;
        finished = true;
        loop.quit();
    }, modelId, extras);
    QProgressDialog dlg(title + "…", "Cancel", 0, 1000, parent);
    dlg.setWindowTitle(title);
    dlg.setWindowModality(Qt::WindowModal);
    dlg.setMinimumDuration(400);
    dlg.setAutoClose(false);
    dlg.setAutoReset(false);
    QObject::connect(c, &AiClient::progress, &dlg, [&dlg, id](int jid, double v) {
        if (jid == id)
            dlg.setValue(int(v * 1000));
    });
    QObject::connect(&dlg, &QProgressDialog::canceled, c, [c, id] { c->cancel(id); });
    dlg.setValue(0);
    if (!finished)
        loop.exec();
    return result;
}
