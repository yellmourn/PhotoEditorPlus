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

bool AiClient::ensureWorker(QString* why)
{
    if (m_proc && m_proc->state() != QProcess::NotRunning)
        return true;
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
        const bool unexpected = st == QProcess::CrashExit || !m_pending.empty();
        if (unexpected) {
            CrashLog::note(QString("AI helper stopped (exit %1, %2)").arg(code).arg(st == QProcess::CrashExit ? "crash" : "normal"));
            QTimer::singleShot(0, this, [this] {
                if (retryOnProcessor())
                    return;
                failAll("The AI helper stopped unexpectedly (it may have run out of graphics memory). Your document is safe; "
                    "try again, or pick a smaller tier or the Processor engine in Preferences > Local Models.");
            });
        }
        m_ready = false;
        m_engine.clear();
        if (m_sock) {
            m_sock->deleteLater();
            m_sock = nullptr;
        }
        emit workerChanged();
    });
    static const char* engines[] = {"auto", "dml", "cuda", "cpu"};
    const Prefs& p = Preferences::get();
    const QStringList args = {"--connect", m_server->fullServerName(), "--engine", qEnvironmentVariable("PEP_AI_ENGINE", engines[std::clamp(p.aiEngine, 0, 3)]),
                              "--device", QString::number(p.aiDevice), "--idle", QString::number(std::max(1, p.aiIdleMinutes) * 60)};
    m_ready = false;
    m_proc->start(exe, args);
    if (!m_proc->waitForStarted(10000)) {
        *why = "The AI helper didn't start: " + m_proc->errorString();
        return false;
    }
    CrashLog::note("AI helper started");
    emit workerChanged();
    return true;
}

// Models that brought the helper down on this PC's graphics card: they run on the processor from then on (until the
// engine is changed in Preferences, or the app is updated).
static QString processorKey()
{
    const Prefs& p = Preferences::get();
    return QString("%1/%2/%3").arg(QCoreApplication::applicationVersion()).arg(p.aiEngine).arg(p.aiDevice);
}

static QStringList processorModels()
{
    QSettings s;
    return s.value("ai/processorFor").toString() == processorKey() ? s.value("ai/processorModels").toStringList() : QStringList();
}

void AiClient::send(int id)
{
    const auto it = m_pending.find(id);
    if (it == m_pending.end() || !m_sock)
        return;
    m_sock->write(AiProtocol::encode(it->second.json, it->second.blobs));
    it->second.sent = true;
}

bool AiClient::retryOnProcessor()
{
    // The oldest job sent was the one running.
    auto running = m_pending.end();
    for (auto it = m_pending.begin(); it != m_pending.end(); ++it)
        if (it->second.sent) {
            running = it;
            break;
        }
    if (running == m_pending.end() || running->second.json.value("cpu").toBool())
        return false;
    const AiCatalog::Model* m = AiCatalog::findModel(running->second.model);
    if (!m || m->spec.value("vramMB").toInt() > 2500) // the big ones would take many minutes there
        return false;
    QStringList list = processorModels();
    list << running->second.model;
    QSettings s;
    s.setValue("ai/processorFor", processorKey());
    s.setValue("ai/processorModels", list);
    CrashLog::note(QString("AI model %1 runs on the processor from now on").arg(running->second.model));
    m_queue.clear();
    for (auto& [id, p] : m_pending) {
        if (list.contains(p.model))
            p.json["cpu"] = true;
        p.sent = false;
        m_queue << id;
    }
    QString why;
    return ensureWorker(&why);
}

int AiClient::run(const QString& task, const QImage& image, const QImage& mask, const QJsonObject& params, Callback done,
                  const QString& modelId, const QImage& extra)
{
    const int id = m_nextId++;
    QString model = modelId;
    if (model.isEmpty()) {
        if (const AiCatalog::Model* m = AiCatalog::bestModel(task, Preferences::get().aiMaxTier))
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
    if (!extra.isNull()) {
        QString extraFmt;
        blobs << AiProtocol::imageBlob(extra.convertToFormat(QImage::Format_RGBA8888), &extraFmt);
        msg["extraW"] = extra.width();
        msg["extraH"] = extra.height();
    }
    if (processorModels().contains(model))
        msg["cpu"] = true;
    Pending p;
    p.done = std::move(done);
    p.json = msg;
    p.blobs = blobs;
    p.model = model;
    m_pending.emplace(id, std::move(p));
    if (m_ready && m_sock)
        send(id);
    else
        m_queue << id;
    CrashLog::note(QString("AI job %1 (%2)").arg(task, model));
    return id;
}

void AiClient::cancel(int id)
{
    if (m_sock && m_pending.count(id))
        m_sock->write(AiProtocol::encode({{"cmd", "cancel"}, {"id", id}}));
}

void AiClient::stop()
{
    if (!m_proc)
        return;
    if (m_sock && m_sock->state() == QLocalSocket::ConnectedState) {
        m_sock->write(AiProtocol::encode({{"cmd", "quit"}}));
        m_sock->flush();
    }
    if (!m_proc->waitForFinished(1500))
        m_proc->kill();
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
            Callback done = std::move(it->second.done);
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
            if (done)
                done(r);
        }
    }
}

AiResult AiClient::runWithProgress(QWidget* parent, const QString& title, const QString& task, const QImage& image,
                                   const QImage& mask, const QJsonObject& params, const QString& modelId, const QImage& extra)
{
    AiClient* c = instance();
    AiResult result;
    bool finished = false;
    QEventLoop loop;
    const int id = c->run(task, image, mask, params, [&](const AiResult& r) {
        result = r;
        finished = true;
        loop.quit();
    }, modelId, extra);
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
