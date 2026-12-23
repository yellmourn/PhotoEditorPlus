// Cloud storage: one CloudService per provider (Google Drive, Dropbox, OneDrive). Signs in through the person's
// own browser (OAuth 2 with PKCE and a one-time local address), lists folders, downloads and uploads.
// Everything runs on the main thread without blocking; results arrive through callbacks.
#pragma once

#include <QDateTime>
#include <QImage>
#include <QJsonObject>
#include <QNetworkRequest>
#include <QObject>
#include <QPointer>
#include <QUrl>
#include <QVector>

#include <functional>
#include <memory>

class QFile;
class QNetworkReply;
class QTcpServer;

struct CloudItem {
    QString id;       // what the service calls it (Dropbox folders: their path)
    QString name;
    QString parentId; // may be empty when the service doesn't say
    QString rev;      // changes whenever the file's contents change
    QString thumb;    // address of a preview picture, if the service gave one
    qint64 size = 0;
    QDateTime modified;
    bool folder = false;
};

// Handed to a transfer so that it can be stopped.
struct CloudJob {
    bool cancelled = false;
    QPointer<QNetworkReply> reply;
    void cancel();
};
using CloudJobPtr = std::shared_ptr<CloudJob>;

class CloudService : public QObject
{
    Q_OBJECT
public:
    struct Place {
        QString id, title;
    };
    struct Target {
        QString itemId;   // replace this file…
        QString rev;      // …which must still be this version
        QString parentId; // or make a new file here
        QString name;
    };
    using Progress = std::function<void(qint64 done, qint64 total)>;
    using ListCb = std::function<void(const QVector<CloudItem>& items, const QString& next, const QString& error)>;
    enum class Lookup { Found, Missing, Failed };
    using ItemCb = std::function<void(Lookup, const CloudItem&, const QString& error)>;
    using DoneCb = std::function<void(const QString& error)>;
    enum class Upload { Done, Conflict, Failed };
    using UploadCb = std::function<void(Upload, const CloudItem&, const QString& error)>;

    explicit CloudService(QObject* parent) : QObject(parent) {}
    static const QList<CloudService*>& all();
    static CloudService* byId(const QString& id);

    virtual QString id() const = 0;    // "gdrive", "dropbox", "onedrive"
    virtual QString title() const = 0; // "Google Drive"
    virtual QList<Place> places() const = 0; // where browsing can start; the first is the person's own files

    // The person's own app registration with the service (nothing is built into the program).
    virtual bool needsSecret() const { return false; }
    QString clientId() const;
    void setKeys(const QString& clientId, const QString& secret); // signs out when they change
    bool hasKeys() const;

    bool signedIn() const;
    QString account() const;   // e-mail address, to show
    QString accountId() const;
    void signIn(DoneCb done);  // opens the browser; one at a time
    void cancelSignIn();
    void signOut();

    virtual void list(const QString& folderId, const QString& next, ListCb cb) = 0;
    virtual void search(const QString& text, const QString& next, ListCb cb) = 0;
    virtual void item(const QString& id, ItemCb cb) = 0;
    virtual void createFolder(const QString& parentId, const QString& name, ItemCb cb) = 0;
    virtual void thumbnail(const CloudItem& item, std::function<void(const QImage&)> cb) = 0;
    // The file at `path` only appears once the download is complete.
    void download(const CloudItem& item, const QString& path, CloudJobPtr job, Progress progress, DoneCb cb);
    void upload(const QString& path, const Target& target, CloudJobPtr job, Progress progress, UploadCb cb);

    // The folder this service's own Windows app keeps in step on this PC (empty = not installed).
    virtual QString syncedFolder() const { return {}; }

    // No sign-in at all: only that folder can be used (Apple lets no other program sign in to iCloud Drive).
    virtual bool folderOnly() const { return false; }

    // Tests: every address goes to `base` instead, and `browser` gets the sign-in page's address.
    static void setTestHooks(const QString& base, std::function<void(const QUrl&)> browser);

signals:
    void accountChanged();

protected:
    struct Request {
        QByteArray method = "GET";
        QUrl url;
        QByteArray body;
        QByteArray type;
        QList<QPair<QByteArray, QByteArray>> headers;
        bool auth = true;
        int tries = 3;              // network trouble and "busy" answers
        std::shared_ptr<QFile> out; // write a good answer here instead of to `body`
        CloudJobPtr job;
        Progress down;
        Progress up;
    };
    struct Answer {
        int status = 0; // 0 = no answer at all
        QByteArray body;
        QByteArray location;
        QByteArray range;
        QString error;  // for people; empty when status is 2xx
        bool ok() const { return status >= 200 && status < 300; }
        QJsonObject json() const;
    };
    using AnswerCb = std::function<void(const Answer&)>;
    struct Session {
        QString path;
        Target target;
        qint64 size = 0;
        QString url; // upload address or session id
        CloudJobPtr job;
        Progress progress;
        UploadCb cb;
        int restarts = 0;
        int stalls = 0;
    };
    using SessionPtr = std::shared_ptr<Session>;

    void send(const Request& r, AnswerCb cb);
    static Request jsonPost(const QString& url, const QJsonObject& body);
    static QUrl address(const QString& url); // applies the test address

    // Sign-in details
    virtual QString authUrl() const = 0;
    virtual QString tokenUrl() const = 0;
    virtual QList<QPair<QString, QString>> authExtras() const = 0; // scope and so on
    virtual QString redirectHost() const = 0;                      // "127.0.0.1" or "localhost"
    virtual quint16 redirectPort() const { return 0; }             // 0 = any free one
    virtual void whoAmI(std::function<void(const QString& id, const QString& email, const QString& error)> cb) = 0;
    virtual void revoke(const QString& accessToken, const QString& refreshToken) = 0;

    // Transfers
    virtual Request downloadRequest(const CloudItem& item) const = 0;
    virtual void startSession(SessionPtr s, std::function<void(const Answer&)> cb) = 0; // sets s->url
    virtual Request chunkRequest(const Session& s, qint64 offset, const QByteArray& data) const = 0;
    // Reads the answer to a piece: next offset, or a finished item, or -1 when it isn't usable.
    virtual qint64 chunkAnswer(const Session& s, const Answer& a, qint64 sentTo, CloudItem* finished) const = 0;
    virtual Request statusRequest(const Session& s) const = 0; // "how much have you got?"
    virtual bool isConflict(const Answer& a) const { return a.status == 409 || a.status == 412; }

    QString secret() const;

private:
    void withToken(std::function<void(const QString& token, const QString& error)> cb);
    void refreshToken();
    void takeTokens(const QJsonObject& o);
    void dropAccount();
    void attempt(std::shared_ptr<Request> r, AnswerCb cb, int triesLeft, bool mayRefresh);
    void beginUpload(SessionPtr s);
    void sendChunk(SessionPtr s, qint64 offset);
    void uploadTrouble(SessionPtr s, qint64 offset, const Answer& a);
    void handleRedirect(const QUrl& url);
    void finishSignIn(const QString& error);

    QString m_access;
    QDateTime m_expires;
    bool m_refreshing = false;
    QList<std::function<void(const QString&, const QString&)>> m_waiting;
    QTcpServer* m_server = nullptr;
    DoneCb m_signInDone;
    QByteArray m_verifier, m_state;
    QString m_redirect;
    int m_signInRound = 0;
};
