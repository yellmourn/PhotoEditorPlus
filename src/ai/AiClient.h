// Talks to PhotoEditorPlus.AIWorker (started on first use, stopped when the app quits). Never loads any
// AI library into the editor itself. When the AI add-on isn't installed, available() is false and the
// callers use their classic (non-AI) versions.
#pragma once

#include <QElapsedTimer>
#include <QImage>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QProcess>
#include <QRect>

#include <functional>
#include <map>

class QLocalServer;
class QLocalSocket;
class QWidget;

namespace AiCatalog {
struct Model;
}
namespace AiProtocol {
class Reader;
}

struct AiResult {
    bool ok = false;
    QString error;
    QImage image;   // RGBA8888 / Grayscale8 / Grayscale16
    QRect rect;     // place in the input image (empty = the whole image)
    QJsonObject info;
};

class AiClient : public QObject
{
    Q_OBJECT
public:
    static AiClient* instance();
    static bool available();                    // worker + engine + at least one model installed
    static bool hasTask(const QString& task);   // an installed model can do this task
    // The model a task uses when nothing else is asked for: the one the person chose last, or the best one.
    static const AiCatalog::Model* chosenModel(const QString& task);
    static QList<const AiCatalog::Model*> modelChoices(const QString& task);
    static void chooseModel(const QString& task, const QString& modelId);

    using Callback = std::function<void(const AiResult&)>;
    // extras: more pictures for tasks that look at some (a style, references), each at its own size.
    // Starts a job; the callback runs on the main thread. Returns a job id.
    int run(const QString& task, const QImage& image, const QImage& mask, const QJsonObject& params, Callback done,
            const QString& modelId = QString(), const QList<QImage>& extras = {});
    void cancel(int id);
    // Nothing is running, and nothing has for `ms`, except jobs of the task `besides` (work in the background asks first).
    bool isQuiet(int ms, const QString& besides) const;
    void stop();                                // ends the worker (it restarts on the next job)
    QString engineInUse() const { return m_engine; }
    QString cudaProblem() const { return m_cudaProblem; } // why the helper couldn't use CUDA (empty = it could, or wasn't asked to)
    qint64 workerPid() const;                              // the running helper (0 = none), for the checks

    // Runs a job with a progress window (Cancel works). Returns the result; a cancelled job has
    // ok=false and error "Cancelled.".
    static AiResult runWithProgress(QWidget* parent, const QString& title, const QString& task, const QImage& image,
                                    const QImage& mask = QImage(), const QJsonObject& params = {},
                                    const QString& modelId = QString(), const QList<QImage>& extras = {});

signals:
    void progress(int id, double value);
    void workerChanged(); // started, stopped or crashed

private:
    AiClient();
    ~AiClient() override;
    bool ensureWorker(QString* why);
    void onData();
    void failAll(const QString& why);
    void send(int id);
    bool retryAnotherWay(bool cardLost); // after the helper crashed or the graphics card stopped responding
    void resendAll();        // to a new helper
    void workerGone();       // forgets the connection to a helper that has ended
    void endWorker();        // stops the helper without giving up its jobs

    struct Pending {
        Callback done;
        QJsonObject json;         // the job, kept until its answer so it can be tried again
        QList<QByteArray> blobs;
        QString model;
        bool sent = false;
    };
    QLocalServer* m_server = nullptr;
    QLocalSocket* m_sock = nullptr;
    QProcess* m_proc = nullptr;
    AiProtocol::Reader* m_reader = nullptr;
    std::map<int, Pending> m_pending;
    QList<int> m_queue;   // waiting for the connection
    QDateTime m_started;             // the helper that runs now
    bool m_ready = false;
    bool m_stopping = false; // we ended this helper ourselves: no crash report, no second try
    bool m_cardLost = false; // the graphics card stopped responding in this helper
    QStringList m_workerSettings; // what the running helper was started with
    QString m_engine;
    QString m_cudaProblem;
    std::map<QString, QElapsedTimer> m_lastUse; // task -> its last job came or ended
    int m_nextId = 1;
};
