#include "cloud/CloudService.h"

#include "cloud/CloudProviders.h"
#include "cloud/Vault.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QRandomGenerator>
#include <QSettings>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUrlQuery>

namespace {
constexpr qint64 kChunk = 10 * 1024 * 1024; // a multiple of both 256 KiB (Google) and 320 KiB (Microsoft)
constexpr int kIdleTimeout = 60000;         // ms without any data
constexpr int kSignInMinutes = 5;

QString g_testBase;
std::function<void(const QUrl&)> g_browser;

QNetworkAccessManager* net()
{
    static QPointer<QNetworkAccessManager> n;
    if (!n)
        n = new QNetworkAccessManager(qApp);
    return n;
}

QByteArray randomText(int bytes)
{
    QByteArray b(bytes, Qt::Uninitialized);
    for (char& c : b)
        c = char(QRandomGenerator::system()->bounded(256));
    return b.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
}

QByteArray formBody(const QList<QPair<QString, QString>>& fields)
{
    QByteArray b;
    for (const auto& f : fields) {
        if (!b.isEmpty())
            b += '&';
        b += QUrl::toPercentEncoding(f.first) + '=' + QUrl::toPercentEncoding(f.second);
    }
    return b;
}

// The services put their explanation in different places.
QString explanation(const QByteArray& body)
{
    const QJsonObject o = QJsonDocument::fromJson(body).object();
    const QJsonValue e = o.value("error");
    if (e.isObject() && !e.toObject().value("message").toString().isEmpty())
        return e.toObject().value("message").toString();
    if (!o.value("error_description").toString().isEmpty())
        return o.value("error_description").toString().section('\n', 0, 0).trimmed();
    if (!o.value("error_summary").toString().isEmpty())
        return o.value("error_summary").toString();
    return e.toString();
}
} // namespace

void CloudJob::cancel()
{
    cancelled = true;
    if (reply)
        reply->abort();
}

QJsonObject CloudService::Answer::json() const { return QJsonDocument::fromJson(body).object(); }

const QList<CloudService*>& CloudService::all()
{
    static const QList<CloudService*> list = makeCloudServices(qApp);
    return list;
}

CloudService* CloudService::byId(const QString& id)
{
    for (CloudService* s : all())
        if (s->id() == id)
            return s;
    return nullptr;
}

void CloudService::setTestHooks(const QString& base, std::function<void(const QUrl&)> browser)
{
    g_testBase = base;
    g_browser = std::move(browser);
}

QUrl CloudService::address(const QString& url)
{
    if (g_testBase.isEmpty() || url.startsWith(g_testBase))
        return QUrl(url, QUrl::StrictMode);
    return QUrl(g_testBase + "/" + url.mid(8), QUrl::StrictMode); // "https://"
}

// ------------------------------------------------------------------ keys and account

QString CloudService::clientId() const { return QSettings().value("cloud/" + id() + "/clientId").toString(); }

QString CloudService::secret() const
{
    return QString::fromUtf8(Vault::unlock(QSettings().value("cloud/" + id() + "/secret").toByteArray()));
}

bool CloudService::hasKeys() const { return !clientId().isEmpty() && (!needsSecret() || !secret().isEmpty()); }

void CloudService::setKeys(const QString& clientId, const QString& newSecret)
{
    if (clientId == this->clientId() && newSecret == secret())
        return;
    dropAccount();
    QSettings s;
    s.setValue("cloud/" + id() + "/clientId", clientId);
    s.setValue("cloud/" + id() + "/secret", Vault::lock(newSecret.toUtf8()));
    emit accountChanged();
}

bool CloudService::signedIn() const { return hasKeys() && QSettings().contains("cloud/" + id() + "/token"); }
QString CloudService::account() const { return QSettings().value("cloud/" + id() + "/account").toString(); }
QString CloudService::accountId() const { return QSettings().value("cloud/" + id() + "/accountId").toString(); }

void CloudService::dropAccount()
{
    m_access.clear();
    QSettings s;
    for (const char* k : {"token", "account", "accountId"})
        s.remove("cloud/" + id() + "/" + k);
}

void CloudService::signOut()
{
    if (!signedIn())
        return;
    const QString refresh = QString::fromUtf8(Vault::unlock(QSettings().value("cloud/" + id() + "/token").toByteArray()));
    revoke(m_access, refresh);
    dropAccount();
    emit accountChanged();
}

void CloudService::takeTokens(const QJsonObject& o)
{
    m_access = o.value("access_token").toString();
    m_expires = QDateTime::currentDateTimeUtc().addSecs(qMax(30, o.value("expires_in").toInt(3600) - 120));
    const QString refresh = o.value("refresh_token").toString(); // Microsoft sends a new one every time
    if (!refresh.isEmpty())
        QSettings().setValue("cloud/" + id() + "/token", Vault::lock(refresh.toUtf8()));
}

// ------------------------------------------------------------------ signing in

void CloudService::signIn(DoneCb done)
{
    cancelSignIn();
    if (!hasKeys()) {
        done("The keys for " + title() + " haven't been filled in yet.");
        return;
    }
    m_server = new QTcpServer(this);
    if (!m_server->listen(QHostAddress::LocalHost, redirectPort())) {
        delete m_server;
        m_server = nullptr;
        done(QString("Another program is using the address needed for signing in (port %1). Close it, or restart the PC, and try again.")
                 .arg(redirectPort()));
        return;
    }
    m_signInDone = std::move(done);
    m_verifier = randomText(48);
    m_state = randomText(24);
    m_redirect = QString("http://%1:%2").arg(redirectHost()).arg(m_server->serverPort());
    if (redirectPort())
        m_redirect += "/";

    connect(m_server, &QTcpServer::newConnection, this, [this, server = m_server] {
        while (QTcpSocket* sock = server->nextPendingConnection()) {
            connect(sock, &QTcpSocket::disconnected, sock, &QObject::deleteLater);
            auto buffer = std::make_shared<QByteArray>();
            connect(sock, &QTcpSocket::readyRead, this, [this, sock, buffer] {
                if (buffer->contains("\r\n\r\n"))
                    return;
                *buffer += sock->readAll();
                if (buffer->size() > 32768) {
                    sock->abort();
                    return;
                }
                if (!buffer->contains("\r\n\r\n"))
                    return;
                const QByteArray target = buffer->left(buffer->indexOf('\r')).split(' ').value(1);
                const QUrl url = QUrl::fromEncoded("http://localhost" + target);
                const QUrlQuery q(url);
                const bool ours = m_server && !m_state.isEmpty() && q.queryItemValue("state").toLatin1() == m_state
                    && (q.hasQueryItem("code") || q.hasQueryItem("error"));
                const bool good = ours && q.hasQueryItem("code");
                const QByteArray page = "<!DOCTYPE html><meta charset=utf-8><title>PhotoEditorPlus</title>"
                    "<body style='font:18px Segoe UI,sans-serif;background:#1e1e1e;color:#e8e8e8;text-align:center;padding-top:18vh'><p>"
                    + QByteArray(good   ? "All set. You can close this tab and go back to PhotoEditorPlus."
                                 : ours ? "Signing in was stopped. You can close this tab."
                                        : "Nothing to see here.")
                    + "</p></body>";
                sock->write(QByteArray(ours ? "HTTP/1.1 200 OK" : "HTTP/1.1 404 Not Found")
                            + "\r\nContent-Type: text/html; charset=utf-8\r\nCache-Control: no-store\r\nConnection: close\r\nContent-Length: "
                            + QByteArray::number(page.size()) + "\r\n\r\n" + page);
                sock->disconnectFromHost();
                if (ours)
                    handleRedirect(url);
            });
        }
    });

    QList<QPair<QString, QString>> f{{"client_id", clientId()}, {"response_type", "code"}, {"redirect_uri", m_redirect},
                                     {"state", QString::fromLatin1(m_state)}, {"code_challenge_method", "S256"},
                                     {"code_challenge", QString::fromLatin1(QCryptographicHash::hash(m_verifier, QCryptographicHash::Sha256)
                                                            .toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals))}};
    f += authExtras();
    const QUrl page(address(authUrl()).toString(QUrl::FullyEncoded) + "?" + QString::fromLatin1(formBody(f)), QUrl::StrictMode);
    const int round = ++m_signInRound;
    QTimer::singleShot(kSignInMinutes * 60000, this, [this, round] {
        if (m_signInDone && round == m_signInRound)
            finishSignIn("Nobody finished signing in, so PhotoEditorPlus stopped waiting. Try again when you're ready.");
    });
    if (g_browser)
        g_browser(page);
    else if (!QDesktopServices::openUrl(page))
        finishSignIn("The web browser could not be opened.");
}

void CloudService::cancelSignIn()
{
    if (m_signInDone)
        finishSignIn("Signing in was cancelled.");
}

void CloudService::finishSignIn(const QString& error)
{
    ++m_signInRound;
    m_state.clear();
    m_verifier.clear();
    if (m_server) {
        m_server->close();
        m_server->deleteLater();
        m_server = nullptr;
    }
    const DoneCb done = std::move(m_signInDone);
    m_signInDone = nullptr;
    if (done)
        done(error);
    if (error.isEmpty())
        emit accountChanged();
}

void CloudService::handleRedirect(const QUrl& url)
{
    const QUrlQuery q(url);
    m_state.clear(); // an answer counts once
    if (!q.hasQueryItem("code")) {
        QString why = q.queryItemValue("error_description", QUrl::FullyDecoded).replace('+', ' ');
        if (q.queryItemValue("error") == "access_denied")
            why = "Access wasn't allowed in the browser.";
        finishSignIn(why.isEmpty() ? title() + " refused the sign-in: " + q.queryItemValue("error") : why);
        return;
    }
    QList<QPair<QString, QString>> f{{"grant_type", "authorization_code"}, {"code", q.queryItemValue("code", QUrl::FullyDecoded)},
                                     {"client_id", clientId()}, {"redirect_uri", m_redirect},
                                     {"code_verifier", QString::fromLatin1(m_verifier)}};
    if (needsSecret())
        f << qMakePair(QString("client_secret"), secret());
    Request r;
    r.method = "POST";
    r.url = address(tokenUrl());
    r.type = "application/x-www-form-urlencoded";
    r.body = formBody(f);
    r.auth = false;
    r.tries = 1; // a code works once
    const int round = m_signInRound;
    send(r, [this, round](const Answer& a) {
        if (round != m_signInRound)
            return;
        const QJsonObject o = a.json();
        if (!a.ok() || o.value("access_token").toString().isEmpty() || o.value("refresh_token").toString().isEmpty()) {
            finishSignIn(a.ok() ? title() + " didn't send back a lasting sign-in. Try again." : a.error);
            return;
        }
        // Kept for good only once the account is known.
        QJsonObject brief = o;
        brief.remove("refresh_token");
        takeTokens(brief);
        whoAmI([this, round, o](const QString& accId, const QString& email, const QString& error) {
            if (round != m_signInRound || !error.isEmpty()) {
                m_access.clear();
                if (round == m_signInRound)
                    finishSignIn(error);
                return;
            }
            takeTokens(o);
            QSettings s;
            s.setValue("cloud/" + id() + "/account", email);
            s.setValue("cloud/" + id() + "/accountId", accId);
            finishSignIn({});
        });
    });
}

// ------------------------------------------------------------------ access tokens

void CloudService::withToken(std::function<void(const QString&, const QString&)> cb)
{
    if (!m_access.isEmpty() && QDateTime::currentDateTimeUtc() < m_expires) {
        cb(m_access, {});
        return;
    }
    if (!signedIn()) {
        cb({}, "You're not signed in to " + title() + ".");
        return;
    }
    m_waiting << std::move(cb);
    if (!m_refreshing)
        refreshToken();
}

void CloudService::refreshToken()
{
    m_refreshing = true;
    const QByteArray stored = QSettings().value("cloud/" + id() + "/token").toByteArray();
    QList<QPair<QString, QString>> f{{"grant_type", "refresh_token"}, {"client_id", clientId()},
                                     {"refresh_token", QString::fromUtf8(Vault::unlock(stored))}};
    if (needsSecret())
        f << qMakePair(QString("client_secret"), secret());
    Request r;
    r.method = "POST";
    r.url = address(tokenUrl());
    r.type = "application/x-www-form-urlencoded";
    r.body = formBody(f);
    r.auth = false;
    send(r, [this, stored](const Answer& a) {
        m_refreshing = false;
        QString error;
        const QJsonObject o = a.json();
        if (QSettings().value("cloud/" + id() + "/token").toByteArray() != stored) {
            error = "The " + title() + " account changed in the meantime.";
        } else if (a.ok() && !o.value("access_token").toString().isEmpty()) {
            takeTokens(o);
        } else if (o.value("error").toString() == "invalid_grant") {
            dropAccount();
            error = title() + " ended the sign-in. Please sign in again.";
            emit accountChanged();
        } else {
            error = a.ok() ? title() + " sent an answer that makes no sense." : a.error;
        }
        const auto waiting = m_waiting;
        m_waiting.clear();
        for (const auto& w : waiting)
            w(error.isEmpty() ? m_access : QString(), error);
    });
}

// ------------------------------------------------------------------ requests

CloudService::Request CloudService::jsonPost(const QString& url, const QJsonObject& body)
{
    Request r;
    r.method = "POST";
    r.url = address(url);
    r.type = "application/json";
    r.body = QJsonDocument(body).toJson(QJsonDocument::Compact);
    return r;
}

void CloudService::send(const Request& r, AnswerCb cb)
{
    attempt(std::make_shared<Request>(r), std::move(cb), r.tries, true);
}

void CloudService::attempt(std::shared_ptr<Request> r, AnswerCb cb, int triesLeft, bool mayRefresh)
{
    auto stopped = [r] { return r->job && r->job->cancelled; };
    auto go = [this, r, cb, triesLeft, mayRefresh, stopped](const QString& token, const QString& tokenError) {
        Answer a;
        if (stopped() || !tokenError.isEmpty()) {
            a.error = stopped() ? QString("Stopped.") : tokenError;
            cb(a);
            return;
        }
        QNetworkRequest q(r->url);
        q.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
        q.setTransferTimeout(kIdleTimeout);
        if (!r->type.isEmpty())
            q.setHeader(QNetworkRequest::ContentTypeHeader, r->type);
        for (const auto& h : r->headers)
            q.setRawHeader(h.first, h.second);
        if (r->auth)
            q.setRawHeader("Authorization", "Bearer " + token.toUtf8());
        QNetworkReply* reply = net()->sendCustomRequest(q, r->method, r->body);
        if (r->job)
            r->job->reply = reply;
        auto status = [reply] { return reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(); };
        auto diskFull = std::make_shared<bool>(false);
        if (r->out) {
            r->out->resize(0);
            r->out->seek(0);
            connect(reply, &QNetworkReply::readyRead, this, [r, reply, status, diskFull] {
                if (status() / 100 != 2)
                    return;
                const QByteArray data = reply->readAll();
                if (r->out->write(data) != data.size()) {
                    *diskFull = true;
                    reply->abort();
                }
            });
        }
        if (r->down)
            connect(reply, &QNetworkReply::downloadProgress, this, [r, status](qint64 done, qint64 total) {
                if (status() / 100 == 2)
                    r->down(done, total);
            });
        if (r->up)
            connect(reply, &QNetworkReply::uploadProgress, this, [r](qint64 done, qint64 total) {
                if (total > 0)
                    r->up(done, total);
            });
        connect(reply, &QNetworkReply::finished, this, [=] {
            reply->deleteLater();
            Answer a;
            a.status = status();
            // A connection that broke halfway still carries the good status it started with.
            const auto err = reply->error();
            const bool broken = err != QNetworkReply::NoError && (a.status == 0 || a.status / 100 == 2);
            if (r->out && a.status / 100 == 2) {
                const QByteArray rest = reply->readAll();
                if (r->out->write(rest) != rest.size() || !r->out->flush())
                    *diskFull = true;
            } else {
                a.body = reply->readAll();
            }
            a.location = reply->rawHeader("Location");
            a.range = reply->rawHeader("Range");
            if (stopped() || *diskFull) {
                a.status = 0;
                a.error = *diskFull ? QString("The file could not be written. Is the disk full?") : QString("Stopped.");
                cb(a);
                return;
            }
            if (broken)
                a.status = 0;
            if (a.ok()) {
                cb(a);
                return;
            }
            // Downloads are often handed on to another address; that one mustn't get our sign-in.
            if (r->method == "GET" && (a.status == 301 || a.status == 302 || a.status == 303 || a.status == 307) && !a.location.isEmpty()) {
                auto next = std::make_shared<Request>(*r);
                next->url = r->url.resolved(QUrl::fromEncoded(a.location));
                next->auth = false;
                next->headers.clear();
                if (triesLeft > 0 && (next->url.scheme() == "https" || !g_testBase.isEmpty())) {
                    attempt(next, cb, triesLeft - 1, false);
                    return;
                }
            }
            if (a.status == 401 && r->auth && mayRefresh) {
                if (m_access == token)
                    m_access.clear(); // run out early: get a new one, once
                attempt(r, cb, triesLeft, false);
                return;
            }
            const bool busy = a.status == 0 || a.status == 429 || a.status == 408 || a.status >= 500
                || (a.status == 403 && a.body.contains("ateLimitExceeded")); // Google's way of saying 429
            if (busy && triesLeft > 1) {
                int wait = (r->tries - triesLeft + 1) * (g_testBase.isEmpty() ? 1500 : 20);
                const int asked = reply->rawHeader("Retry-After").toInt();
                if (asked > 0)
                    wait = qMin(asked, 30) * 1000;
                QTimer::singleShot(wait, this, [=] { attempt(r, cb, triesLeft - 1, mayRefresh); });
                return;
            }
            const QString detail = explanation(a.body);
            if (a.status == 0)
                a.error = title() + " can't be reached. Check the internet connection.";
            else if (a.status == 401)
                a.error = title() + " didn't accept the sign-in. Sign out and in again.";
            else if (a.status == 429 || a.status >= 500)
                a.error = title() + " is busy right now. Try again in a minute.";
            else if (a.status == 507 || a.body.contains("storageQuotaExceeded") || a.body.contains("insufficient_space")
                     || a.body.contains("quotaLimitReached"))
                a.error = "Your " + title() + " is full.";
            else
                a.error = title() + " refused: " + (detail.isEmpty() ? QString("error %1").arg(a.status) : detail);
            cb(a);
        });
    };
    if (r->auth)
        withToken(go);
    else
        go({}, {});
}

// ------------------------------------------------------------------ downloads

void CloudService::download(const CloudItem& item, const QString& path, CloudJobPtr job, Progress progress, DoneCb cb)
{
    Request r = downloadRequest(item);
    r.out = std::make_shared<QFile>(path + ".part");
    if (!r.out->open(QIODevice::WriteOnly)) {
        cb("The file could not be written to this PC: " + r.out->errorString());
        return;
    }
    r.job = job;
    const qint64 size = item.size;
    if (progress)
        r.down = [progress, size](qint64 done, qint64 total) { progress(done, total > 0 ? total : size); };
    send(r, [this, out = r.out, path, size, cb](const Answer& a) {
        const qint64 got = out->size();
        out->close();
        QString error = a.error;
        if (a.ok() && size > 0 && got != size)
            error = title() + " sent only part of the file. Try again.";
        if (a.ok() && error.isEmpty()) {
            QFile::remove(path);
            if (!out->rename(path))
                error = "The file could not be written to this PC: " + out->errorString();
        }
        if (!error.isEmpty())
            QFile::remove(path + ".part");
        cb(error);
    });
}

// ------------------------------------------------------------------ uploads (in pieces, so a hiccup costs little)

void CloudService::upload(const QString& path, const Target& target, CloudJobPtr job, Progress progress, UploadCb cb)
{
    auto s = std::make_shared<Session>();
    s->path = path;
    s->target = target;
    s->size = QFileInfo(path).size();
    s->job = job ? job : std::make_shared<CloudJob>();
    s->progress = std::move(progress);
    s->cb = std::move(cb);
    if (s->size <= 0) {
        s->cb(Upload::Failed, {}, "The file could not be read.");
        return;
    }
    beginUpload(s);
}

void CloudService::beginUpload(SessionPtr s)
{
    startSession(s, [this, s](const Answer& a) {
        if (a.ok() && !s->url.isEmpty())
            sendChunk(s, 0);
        else if (isConflict(a))
            s->cb(Upload::Conflict, {}, a.error);
        else
            s->cb(Upload::Failed, {}, a.error.isEmpty() ? title() + " didn't accept the upload." : a.error);
    });
}

void CloudService::sendChunk(SessionPtr s, qint64 offset)
{
    QFile f(s->path);
    QByteArray data;
    if (f.open(QIODevice::ReadOnly) && f.size() == s->size && f.seek(offset))
        data = f.read(kChunk);
    if (data.isEmpty() && offset < s->size) {
        s->cb(Upload::Failed, {}, "The file could not be read.");
        return;
    }
    const qint64 to = offset + data.size();
    Request r = chunkRequest(*s, offset, data);
    r.job = s->job;
    r.tries = 1; // trouble is handled below: ask what arrived first
    if (s->progress)
        r.up = [s, offset, to](qint64 done, qint64) { s->progress(qMin(offset + done, to), s->size); };
    send(r, [this, s, offset, to](const Answer& a) {
        CloudItem finished;
        const qint64 next = chunkAnswer(*s, a, to, &finished);
        if (!finished.id.isEmpty())
            s->cb(Upload::Done, finished, {});
        else if (next > offset) {
            s->stalls = 0;
            sendChunk(s, next);
        } else
            uploadTrouble(s, offset, a);
    });
}

void CloudService::uploadTrouble(SessionPtr s, qint64 offset, const Answer& a)
{
    if (s->job->cancelled) {
        s->cb(Upload::Failed, {}, "Stopped.");
        return;
    }
    if (isConflict(a)) {
        s->cb(Upload::Conflict, {}, a.error);
        return;
    }
    const QString error = a.error.isEmpty() ? title() + " didn't accept the upload." : a.error;
    const bool lasting = a.status >= 400 && a.status < 500 && a.status != 408 && a.status != 429 && a.status != 404 && a.status != 410 && a.status != 416 // (416: that piece is there already)
        && !a.body.contains("not_found"); // Dropbox's word for a session that is over
    if (lasting || ++s->stalls > 4) {
        s->cb(Upload::Failed, {}, error);
        return;
    }
    QTimer::singleShot(g_testBase.isEmpty() ? s->stalls * 2000 : 20, this, [this, s, offset, error] {
        Request q = statusRequest(*s);
        q.job = s->job;
        send(q, [this, s, offset, error](const Answer& st) {
            CloudItem finished;
            const qint64 have = chunkAnswer(*s, st, -1, &finished);
            if (!finished.id.isEmpty())
                s->cb(Upload::Done, finished, {});
            else if (have >= 0)
                sendChunk(s, have);
            else if (st.status == 0)
                s->cb(Upload::Failed, {}, error);
            else if (++s->restarts <= 2) {
                s->url.clear(); // the session is gone: start over
                beginUpload(s);
            } else
                s->cb(Upload::Failed, {}, error);
        });
    });
}
