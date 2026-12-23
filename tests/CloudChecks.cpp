// Self-checks for cloud storage against a small stand-in for Google Drive, Dropbox and Microsoft Graph that runs
// inside this program. Run alone with PEP_ONLY_CLOUD=1 layerops. PEP_CLOUD_SHOTS=<dir> also writes pictures of the window.
#include "Document.h"
#include "cloud/CloudProviders.h"
#include "cloud/CloudSync.h"
#include "cloud/Vault.h"
#include "dialogs/CloudDialog.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QListWidget>
#include <QLineEdit>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPainter>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTextStream>
#include <QTimer>
#include <QUrlQuery>

#include <map>

namespace {
int failures = 0;
#define CHECK(cond) do { if (!(cond)) { QTextStream(stdout) << "FAIL CloudChecks line " << __LINE__ << " [" << g_now << "]: " #cond "\n"; ++failures; } } while (0)
QString g_now;

bool waitFor(const std::function<bool()>& done, int ms = 15000)
{
    QElapsedTimer t;
    t.start();
    while (!done() && t.elapsed() < ms)
        QCoreApplication::processEvents(QEventLoop::AllEvents | QEventLoop::WaitForMoreEvents, 20);
    return done();
}

struct Node {
    QString id, name, parent;
    bool folder = false;
    QByteArray data;
    int rev = 1;
};

struct Req {
    QByteArray method;
    QUrl url;
    QUrlQuery q;
    QMap<QByteArray, QByteArray> h; // lower case names
    QByteArray body;
};
struct Resp {
    int status = 200;
    QByteArray body;
    QList<QPair<QByteArray, QByteArray>> headers;
};

class FakeCloud : public QTcpServer
{
public:
    std::map<QString, Node> nodes; // one store, seen through each service's own way of speaking
    struct Up { QByteArray data; Node target; bool fresh = false; QString mode, rev; qint64 size = 0; };
    std::map<QString, Up> ups;
    int nextId = 100;
    // troubles to cause
    int busyAnswers = 0, dropPieces = 0, loseLast = 0;
    bool rejectRefresh = false, expire = false, down = false, cutDownload = false;
    // what was seen
    int refreshes = 0, uploads = 0, downloads = 0;
    QStringList problems;
    QString challenge, access = "at-1";
    QString base;

    FakeCloud()
    {
        listen(QHostAddress::LocalHost);
        base = QString("http://127.0.0.1:%1").arg(serverPort());
        connect(this, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket* s = nextPendingConnection()) {
                auto buf = std::make_shared<QByteArray>();
                connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
                connect(s, &QTcpSocket::readyRead, this, [this, s, buf] {
                    *buf += s->readAll();
                    const int end = int(buf->indexOf("\r\n\r\n"));
                    if (end < 0)
                        return;
                    Req r;
                    const QList<QByteArray> lines = buf->left(end).split('\n');
                    r.method = lines.first().split(' ').value(0);
                    r.url = QUrl::fromEncoded("http://x" + lines.first().split(' ').value(1));
                    r.q = QUrlQuery(r.url);
                    for (int i = 1; i < lines.size(); ++i)
                        r.h[lines[i].left(lines[i].indexOf(':')).toLower()] = lines[i].mid(lines[i].indexOf(':') + 1).trimmed();
                    const int len = r.h.value("content-length").toInt();
                    if (buf->size() < end + 4 + len)
                        return;
                    r.body = buf->mid(end + 4, len);
                    buf->clear();
                    if (down) {
                        s->abort();
                        return;
                    }
                    const Resp a = answer(r);
                    if (a.status == 0) {
                        s->abort();
                        return;
                    }
                    QByteArray out = "HTTP/1.1 " + QByteArray::number(a.status) + " X\r\nConnection: close\r\nContent-Length: "
                        + QByteArray::number(a.body.size()) + "\r\n";
                    for (const auto& h : a.headers)
                        out += h.first + ": " + h.second + "\r\n";
                    QByteArray body = a.body;
                    if (cutDownload && a.status == 200 && body.size() > 5000 && !body.startsWith('{')) {
                        body.truncate(3000); // the line goes dead halfway
                        cutDownload = false;
                    }
                    s->write(out + "\r\n" + body);
                    s->disconnectFromHost();
                });
            }
        });
    }

    QString put(const QString& parent, const QString& name, const QByteArray& data, bool folder = false)
    {
        Node n{"n" + QString::number(++nextId), name, parent, folder, data, 1};
        nodes[n.id] = n;
        return n.id;
    }
    Node* find(const QString& parent, const QString& name)
    {
        for (auto& [k, n] : nodes)
            if (n.parent == parent && n.name.compare(name, Qt::CaseInsensitive) == 0)
                return &n;
        return nullptr;
    }

private:
    static Resp json(const QJsonObject& o, int status = 200)
    {
        return {status, QJsonDocument(o).toJson(QJsonDocument::Compact), {{"Content-Type", "application/json"}}};
    }
    void must(bool ok, const QString& what)
    {
        if (!ok)
            problems << what;
    }

    Resp answer(const Req& r)
    {
        const QString p = r.url.path(QUrl::FullyDecoded);
        if (busyAnswers > 0) {
            --busyAnswers;
            return json({{"error", QJsonObject{{"message", "slow down"}}}}, 429);
        }
        if (p.endsWith("/token") && !p.contains("revoke"))
            return token(r, p);
        if (p.contains("/revoke"))
            return json({});
        if (p.startsWith("/session/"))
            return piece(r, p.mid(9));
        if (p.startsWith("/blob/")) { // one-time addresses
            must(!r.h.contains("authorization"), "sign-in sent to a download address");
            ++downloads;
            return {200, nodes[p.mid(6)].data, {}};
        }
        if (p.startsWith("/thumb/")) {
            QImage img;
            img.loadFromData(nodes[p.mid(7)].data);
            QByteArray png;
            QBuffer b(&png);
            b.open(QIODevice::WriteOnly);
            img.scaled(200, 200, Qt::KeepAspectRatio, Qt::SmoothTransformation).save(&b, "PNG");
            return {200, png, {}};
        }
        if (r.h.value("authorization") != "Bearer " + access.toLatin1())
            return json({{"error", QJsonObject{{"message", "expired"}}}}, 401);
        if (expire) {
            expire = false;
            access += "x";
            return json({{"error", QJsonObject{{"message", "expired"}}}}, 401);
        }
        if (p.startsWith("/lh3.googleusercontent.com/")) // (private pictures want the sign-in)
            return {200, nodes[p.section('/', -1)].data, {}};
        if (p.startsWith("/www.googleapis.com/"))
            return google(r, p.mid(20));
        if (p.startsWith("/api.dropboxapi.com/2") || p.startsWith("/content.dropboxapi.com/2"))
            return dropbox(r, p.section("/2", 1));
        if (p.startsWith("/graph.microsoft.com/v1.0/"))
            return graph(r, p.mid(26));
        problems << "unknown address " + p;
        return json({}, 404);
    }

    Resp token(const Req& r, const QString& p)
    {
        const QUrlQuery f(QString::fromUtf8(r.body));
        must(f.queryItemValue("client_id") == "key", "client id");
        must(f.hasQueryItem("client_secret") == p.contains("googleapis"), "client secret only for Google");
        if (f.queryItemValue("grant_type") == "authorization_code") {
            const QByteArray v = f.queryItemValue("code_verifier").toLatin1();
            must(v.size() >= 43, "verifier length");
            must(QCryptographicHash::hash(v, QCryptographicHash::Sha256).toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals)
                     == challenge.toLatin1(), "PKCE challenge");
            if (f.queryItemValue("code") != "good")
                return json({{"error", "invalid_grant"}, {"error_description", "bad code"}}, 400);
        } else {
            ++refreshes;
            if (rejectRefresh)
                return json({{"error", "invalid_grant"}}, 400);
        }
        return json({{"access_token", access}, {"refresh_token", "rt"}, {"expires_in", 3600}});
    }

    // Pieces for Google and Microsoft: PUT with Content-Range.
    Resp piece(const Req& r, const QString& id)
    {
        must(!r.h.contains("authorization"), "sign-in sent to an upload address");
        if (!ups.count(id))
            return json({}, 404);
        Up& u = ups[id];
        const bool g = id.startsWith('g');
        auto going = [&] {
            if (!g)
                return json({{"nextExpectedRanges", QJsonArray{QString::number(u.data.size()) + "-"}}}, r.method == "GET" ? 200 : 202);
            Resp a{308, {}, {}};
            if (!u.data.isEmpty())
                a.headers << qMakePair(QByteArray("Range"), "bytes=0-" + QByteArray::number(u.data.size() - 1));
            return a;
        };
        const QByteArray range = r.h.value("content-range");
        if (r.method == "GET" || range.startsWith("bytes */")) {
            if (g && u.data.size() == u.size)
                return json(gfile(nodes[u.target.id]));
            return going();
        }
        const qint64 from = range.mid(6, range.indexOf('-') - 6).toLongLong();
        u.size = range.mid(range.indexOf('/') + 1).toLongLong();
        if (from != u.data.size()) // sent twice (the network layer repeats by itself when a line drops)
            return g ? going() : json({{"error", QJsonObject{{"message", "range"}}}}, 416);
        if (dropPieces > 0) {
            --dropPieces;
            u.data += r.body.left(r.body.size() / 2 / 327680 * 327680); // part of it arrived
            return {0, {}, {}};
        }
        u.data += r.body;
        if (u.data.size() < u.size) {
            must(r.body.size() % 327680 == 0 && r.body.size() % 262144 == 0, "piece size");
            return going();
        }
        const Node n = commit(u);
        if (!g)
            ups.erase(id);
        if (loseLast > 0) {
            --loseLast;
            return {0, {}, {}};
        }
        return json(g ? gfile(n) : mfile(n), 201);
    }

    Node commit(Up& u)
    {
        ++uploads;
        if (u.fresh) {
            u.target.id = put(u.target.parent, u.target.name, u.data);
        } else {
            nodes[u.target.id].data = u.data;
            ++nodes[u.target.id].rev;
        }
        return nodes[u.target.id];
    }

    // ---- Google
    static QJsonObject gfile(const Node& n)
    {
        QJsonObject o{{"id", n.id}, {"name", n.name}, {"mimeType", n.folder ? "application/vnd.google-apps.folder" : "image/x"},
                      {"parents", QJsonArray{n.parent}}, {"modifiedTime", "2026-12-20T10:00:00.000Z"}};
        if (!n.folder) {
            o["size"] = QString::number(n.data.size());
            o["md5Checksum"] = QString::fromLatin1(QCryptographicHash::hash(n.data, QCryptographicHash::Md5).toHex());
            if (QImage::fromData(n.data).isNull() == false)
                o["thumbnailLink"] = "https://lh3.googleusercontent.com/" + n.id;
        }
        return o;
    }
    Resp google(const Req& r, const QString& p)
    {
        if (p == "drive/v3/about")
            return json({{"user", QJsonObject{{"emailAddress", "cat@example.com"}, {"permissionId", "p1"}}}});
        if (p.startsWith("upload/")) {
            const QString id = "g" + QString::number(++nextId);
            Up u;
            const QJsonObject m = QJsonDocument::fromJson(r.body).object();
            u.fresh = r.method == "POST";
            if (u.fresh) {
                u.target.name = m.value("name").toString();
                u.target.parent = m.value("parents").toArray().first().toString();
            } else {
                must(r.method == "PATCH", "PATCH to replace");
                u.target.id = p.section('/', -1);
            }
            u.size = -1;
            ups[id] = u;
            return {200, {}, {{"Location", (base + "/session/" + id).toLatin1()}}};
        }
        if (p == "drive/v3/files" && r.method == "POST") {
            const QJsonObject m = QJsonDocument::fromJson(r.body).object();
            return json(gfile(nodes[put(m.value("parents").toArray().first().toString(), m.value("name").toString(), {}, true)]));
        }
        if (p == "drive/v3/files") {
            const QString q = r.q.queryItemValue("q", QUrl::FullyDecoded);
            QJsonArray files;
            if (q.startsWith("sharedWithMe"))
                return json({{"files", files}});
            const bool search = q.startsWith("name contains '");
            QString what = q.mid(q.indexOf('\'') + 1);
            what = what.left(what.lastIndexOf('\'')).replace("\\'", "'");
            const bool second = r.q.queryItemValue("pageToken") == "p2";
            int i = 0;
            for (const auto& [k, n] : nodes)
                if ((search ? n.name.contains(what, Qt::CaseInsensitive) : n.parent == what) && (++i > 3) == second)
                    files << gfile(n);
            if (!second)
                files << QJsonObject{{"id", "doc"}, {"name", "Letter"}, {"mimeType", "application/vnd.google-apps.document"}};
            QJsonObject o{{"files", files}};
            if (!second && i > 3)
                o["nextPageToken"] = "p2";
            return json(o);
        }
        const QString id = p.section('/', -1);
        if (!nodes.count(id))
            return json({{"error", QJsonObject{{"message", "not found"}}}}, 404);
        if (r.q.queryItemValue("alt") == "media") {
            ++downloads;
            return {200, nodes[id].data, {}};
        }
        return json(gfile(nodes[id]));
    }

    // ---- Dropbox
    QString pathOf(const QString& id)
    {
        if (id == "root")
            return {};
        return pathOf(nodes[id].parent) + "/" + nodes[id].name;
    }
    QString idOf(const QString& path)
    {
        if (path.isEmpty())
            return "root";
        if (path.startsWith("id:"))
            return nodes.count(path.mid(3)) ? path.mid(3) : QString();
        for (const auto& [k, n] : nodes)
            if (pathOf(k).compare(path, Qt::CaseInsensitive) == 0)
                return k;
        return {};
    }
    QJsonObject dfile(const Node& n)
    {
        QJsonObject o{{".tag", n.folder ? "folder" : "file"}, {"id", "id:" + n.id}, {"name", n.name}, {"path_display", pathOf(n.id)}};
        if (!n.folder) {
            o["size"] = n.data.size();
            o["rev"] = "r" + QString::number(n.rev);
            o["server_modified"] = "2026-12-20T10:00:00Z";
        }
        return o;
    }
    static Resp dropError(const QString& summary, const QJsonObject& e = {})
    {
        return json({{"error_summary", summary}, {"error", e}}, 409);
    }
    Resp dropbox(const Req& r, const QString& p)
    {
        const bool content = r.h.contains("dropbox-api-arg");
        for (const char c : r.h.value("dropbox-api-arg"))
            must(uchar(c) < 0x7f, "plain ASCII header");
        const QJsonObject a = QJsonDocument::fromJson(content ? r.h.value("dropbox-api-arg") : r.body).object();
        if (p == "/users/get_current_account") {
            must(r.body == "null", "null body");
            return json({{"account_id", "p1"}, {"email", "cat@example.com"}});
        }
        if (p.startsWith("/files/list_folder")) {
            const bool second = p.endsWith("continue");
            static QString folder;
            if (!second)
                folder = idOf(a.value("path").toString());
            QJsonArray l;
            int i = 0;
            for (const auto& [k, n] : nodes)
                if (n.parent == folder && (++i > 3) == second)
                    l << dfile(n);
            return json({{"entries", l}, {"has_more", !second && i > 3}, {"cursor", "c"}});
        }
        if (p == "/files/search_v2") {
            QJsonArray l;
            for (const auto& [k, n] : nodes)
                if (n.name.contains(a.value("query").toString(), Qt::CaseInsensitive))
                    l << QJsonObject{{"metadata", QJsonObject{{".tag", "metadata"}, {"metadata", dfile(n)}}}};
            return json({{"matches", l}, {"has_more", false}});
        }
        if (p == "/files/create_folder_v2") {
            const QString path = a.value("path").toString();
            QJsonObject m = dfile(nodes[put(idOf(path.left(path.lastIndexOf('/'))), path.section('/', -1), {}, true)]);
            m.remove(".tag");
            return json({{"metadata", m}});
        }
        const QString id = idOf(a.value("path").toString());
        if (p == "/files/get_metadata")
            return id.isEmpty() ? dropError("path/not_found/") : json(dfile(nodes[id]));
        if (p == "/files/download") {
            ++downloads;
            return {200, nodes[id].data, {}};
        }
        if (p == "/files/get_thumbnail_v2")
            return {200, nodes[idOf(a.value("resource").toObject().value("path").toString())].data, {}};
        if (p == "/files/upload_session/start") {
            const QString s = "d" + QString::number(++nextId);
            ups[s] = {};
            return json({{"session_id", s}});
        }
        const QJsonObject cur = a.value("cursor").toObject();
        const QString s = cur.value("session_id").toString();
        if (!ups.count(s))
            return dropError("not_found/");
        Up& u = ups[s];
        if (cur.value("offset").toInteger() != u.data.size())
            return dropError("incorrect_offset/", {{".tag", "incorrect_offset"}, {"correct_offset", u.data.size()}});
        if (p.endsWith("append_v2")) {
            u.data += r.body;
            if (dropPieces > 0) { // arrived, but the answer got lost
                --dropPieces;
                return {0, {}, {}};
            }
            return {200, "null", {}};
        }
        const QJsonObject c = a.value("commit").toObject();
        const QString path = c.value("path").toString();
        const QByteArray whole = u.data + r.body;
        const QString there = idOf(path);
        const QJsonObject mode = c.value("mode").toObject();
        if (!there.isEmpty() && nodes[there].data != whole
            && (c.value("mode").toString() == "add" || (!mode.isEmpty() && mode.value("update").toString() != "r" + QString::number(nodes[there].rev))))
            return dropError("path/conflict/file/");
        u.data = whole;
        u.fresh = there.isEmpty();
        u.target.id = there;
        if (u.fresh) {
            u.target.name = path.section('/', -1);
            u.target.parent = idOf(path.left(path.lastIndexOf('/')));
        }
        const Node n = nodes.count(there) && nodes[there].data == whole ? nodes[there] : commit(u);
        ups.erase(s);
        if (loseLast > 0) {
            --loseLast;
            return {0, {}, {}};
        }
        QJsonObject o = dfile(n);
        o.remove(".tag");
        return json(o);
    }

    // ---- Microsoft
    static QJsonObject mfile(const Node& n)
    {
        QJsonObject o{{"id", n.id}, {"name", n.name}, {"parentReference", QJsonObject{{"id", n.parent}}},
                      {"lastModifiedDateTime", "2026-12-20T10:00:00Z"}, {"cTag", "c" + QString::number(n.rev)}, {"size", n.data.size()}};
        if (n.folder)
            o["folder"] = QJsonObject{{"childCount", 0}};
        else
            o["file"] = QJsonObject{{"mimeType", "image/x"}};
        return o;
    }
    Resp graph(const Req& r, QString p)
    {
        if (p == "me")
            return json({{"id", "p1"}, {"mail", QJsonValue()}, {"userPrincipalName", "cat@example.com"}});
        must(p.startsWith("me/drive/"), "drive address " + p);
        p = p.mid(9);
        auto listing = [&](const std::function<bool(const Node&)>& want) {
            QJsonArray l;
            const bool second = r.q.queryItemValue("$skiptoken") == "2";
            int i = 0;
            for (const auto& [k, n] : nodes)
                if (want(n) && (++i > 3) == second) {
                    QJsonObject o = mfile(n);
                    if (!QImage::fromData(n.data).isNull())
                        o["thumbnails"] = QJsonArray{QJsonObject{{"medium", QJsonObject{{"url", base + "/thumb/" + n.id}}}}};
                    l << o;
                }
            QJsonObject o{{"value", l}};
            if (!second && i > 3)
                o["@odata.nextLink"] = "https://graph.microsoft.com/v1.0/me/drive/" + QString::fromLatin1(QUrl::toPercentEncoding(p, "/")) + "?$skiptoken=2";
            return json(o);
        };
        if (p.startsWith("root/search(q='")) {
            const QString t = p.mid(15, p.lastIndexOf("')") - 15).replace("''", "'");
            return listing([t](const Node& n) { return n.name.contains(t, Qt::CaseInsensitive); });
        }
        QString id = p.startsWith("root") ? QString("root") : p.section('/', 1, 1).section(':', 0, 0);
        const QString rest = p.mid(p.startsWith("root") ? 4 : 6 + id.size());
        if (id != "root" && !nodes.count(id))
            return json({{"error", QJsonObject{{"message", "gone"}}}}, 404);
        if (rest == "/children" && r.method == "POST")
            return json(mfile(nodes[put(id, QJsonDocument::fromJson(r.body).object().value("name").toString(), {}, true)]), 201);
        if (rest == "/children")
            return listing([id](const Node& n) { return n.parent == id; });
        if (rest == "/content")
            return {302, {}, {{"Location", (base + "/blob/" + id).toLatin1()}}};
        if (rest.endsWith("/createUploadSession")) {
            Up u;
            u.fresh = rest.startsWith(":/");
            if (u.fresh) {
                u.target.parent = id;
                u.target.name = rest.mid(2, rest.lastIndexOf(':') - 2);
                if (find(id, u.target.name))
                    return json({{"error", QJsonObject{{"message", "exists"}}}}, 409);
            } else {
                u.target.id = id;
                if (r.h.contains("if-match") && r.h.value("if-match") != "c" + QByteArray::number(nodes[id].rev))
                    return json({{"error", QJsonObject{{"message", "changed"}}}}, 412);
            }
            const QString s = "m" + QString::number(++nextId);
            ups[s] = u;
            return json({{"uploadUrl", base + "/session/" + s}});
        }
        return json(mfile(nodes[id]));
    }
};

QByteArray photo(int seed)
{
    QImage img(480, 320, QImage::Format_RGB32);
    QPainter p(&img);
    QLinearGradient g(0, 0, 0, 320);
    g.setColorAt(0, QColor::fromHsv((seed * 47) % 360, 150, 240));
    g.setColorAt(1, QColor::fromHsv((seed * 47 + 40) % 360, 200, 90));
    p.fillRect(img.rect(), g);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(255, 240, 200));
    p.drawEllipse(QPoint(100 + seed * 60 % 300, 90), 36, 36);
    p.setBrush(QColor(30, 40, 50));
    p.drawPolygon(QPolygon({{0, 320}, {160, 150 + seed * 13 % 60}, {300, 260}, {400, 190}, {480, 320}}));
    p.end();
    QByteArray b;
    QBuffer buf(&b);
    buf.open(QIODevice::WriteOnly);
    img.save(&buf, "PNG");
    return b;
}

QByteArray fileData(const QString& path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}
void writeFile(const QString& path, const QByteArray& d)
{
    QFile f(path);
    if (f.open(QIODevice::WriteOnly))
        f.write(d);
}

void checkService(CloudService* s, FakeCloud& fake, const QString& dir, const QString& shots)
{
    g_now = s->id();
    CloudSync* sync = CloudSync::instance();
    sync->reload(dir + "/" + s->id());
    fake.nodes.clear();
    const QByteArray cat = photo(1);
    const QString photos = fake.put("root", "Photos", {}, true);
    const QString catId = fake.put("root", QString::fromUtf8("Kätzchen's day.png"), cat);
    fake.put("root", "notes.txt", "hello");
    fake.put("root", "mountain.png", photo(2));
    fake.put("root", "sunset.png", photo(3));
    fake.put(photos, "lake.png", photo(4));

    // ---- signing in: refused, forged and good answers
    s->setKeys("key", s->needsSecret() ? "shh" : "");
    CHECK(s->hasKeys() && !s->signedIn());
    QNetworkAccessManager browser;
    QString code = "good", stateChange;
    CloudService::setTestHooks(fake.base, [&](const QUrl& page) {
        const QUrlQuery q(page);
        fake.challenge = q.queryItemValue("code_challenge");
        CHECK(q.queryItemValue("code_challenge_method") == "S256" && q.queryItemValue("client_id") == "key");
        const QString back = q.queryItemValue("redirect_uri", QUrl::FullyDecoded);
        CHECK(back.startsWith(s->id() == "gdrive" ? "http://127.0.0.1:" : "http://localhost:"));
        if (s->id() == "dropbox")
            CHECK(back == QString("http://localhost:%1/").arg(kDropboxPort));
        QUrl u(back + (back.endsWith('/') ? "" : "/"));
        u.setHost("127.0.0.1");
        auto go = [&browser](const QUrl& to) {
            QNetworkReply* r = browser.get(QNetworkRequest(to));
            QObject::connect(r, &QNetworkReply::finished, r, &QObject::deleteLater);
        };
        QUrl forged = u;
        forged.setQuery("code=evil&state=guess");
        go(forged); // must be ignored
        u.setQuery((code.isEmpty() ? QString("error=access_denied") : "code=" + code) + "&state=" + q.queryItemValue("state"));
        QTimer::singleShot(60, &browser, [go, u] { go(u); });
    });
    auto signIn = [&] {
        QString result = "waiting";
        s->signIn([&](const QString& e) { result = e; });
        CHECK(waitFor([&] { return result != "waiting"; }));
        return result;
    };
    code.clear();
    CHECK(signIn().contains("allowed") && !s->signedIn());
    code = "bad";
    CHECK(signIn().contains("bad code") && !s->signedIn());
    code = "good";
    CHECK(signIn().isEmpty() && s->signedIn());
    CHECK(s->account() == "cat@example.com" && s->accountId() == "p1");

    // ---- lists come in pages; names with accents and quotes
    auto listAll = [&](const QString& folder) {
        QVector<CloudItem> all;
        bool done = false;
        std::function<void(const QString&)> page = [&](const QString& next) {
            s->list(folder, next, [&](const QVector<CloudItem>& l, const QString& more, const QString& e) {
                CHECK(e.isEmpty());
                all += l;
                more.isEmpty() ? void(done = true) : page(more);
            });
        };
        page({});
        CHECK(waitFor([&] { return done; }));
        return all;
    };
    auto named = [](const QVector<CloudItem>& l, const QString& n) {
        for (const CloudItem& i : l)
            if (i.name == n)
                return i;
        return CloudItem{};
    };
    const QString root = s->places().first().id;
    QVector<CloudItem> top = listAll(root);
    CHECK(top.size() == 5); // (Google's own "Letter" isn't a file)
    const CloudItem kitten = named(top, QString::fromUtf8("Kätzchen's day.png"));
    CHECK(kitten.size == cat.size() && !kitten.rev.isEmpty() && !kitten.folder && kitten.modified.isValid());
    CHECK(named(top, "Photos").folder);
    CHECK(named(listAll(named(top, "Photos").id), "lake.png").size > 0);
    {
        QVector<CloudItem> hits;
        bool done = false;
        s->search("day", {}, [&](const QVector<CloudItem>& l, const QString&, const QString&) { hits = l; done = true; });
        CHECK(waitFor([&] { return done; }) && hits.size() == 1 && hits.first().id == kitten.id);
        done = false;
        s->search("n's d", {}, [&](const QVector<CloudItem>& l, const QString&, const QString&) { hits = l; done = true; });
        CHECK(waitFor([&] { return done; }) && hits.size() == 1);
    }

    // ---- an old sign-in is renewed, a busy service is asked again
    fake.expire = true;
    const int refreshed = fake.refreshes;
    CHECK(listAll(root).size() == 5 && fake.refreshes == refreshed + 1);
    fake.busyAnswers = 2;
    CHECK(listAll(root).size() == 5);

    // ---- opening
    const CloudSync::Trail trail{s->places().first()};
    auto open = [&](const CloudItem& i, QString* error = nullptr) {
        QString path, why = "waiting";
        sync->open(s, i, trail, nullptr, nullptr, [&](const QString& p, const QString& e) { path = p; why = e; });
        CHECK(waitFor([&] { return why != "waiting"; }));
        if (error)
            *error = why;
        return path;
    };
    fake.cutDownload = true;
    QString error;
    QString path = open(kitten, &error);
    CHECK(error.isEmpty() && fileData(path) == cat); // cut off once, fetched again
    CHECK(QFileInfo(path).fileName() == QString::fromUtf8("Kätzchen's day.png") && sync->isLinked(path));
    CHECK(sync->label(path).startsWith(s->title() + " / "));
    int before = fake.downloads;
    CHECK(open(kitten) == path && fake.downloads == before); // current: not downloaded again

    // ---- saving sends the new version up, twice in a row too
    QStringList sent, failed;
    int conflicts = 0;
    bool deleted = false;
    QObject watch;
    QObject::connect(sync, &CloudSync::sent, &watch, [&](const QString& p) { sent << p; });
    QObject::connect(sync, &CloudSync::failed, &watch, [&](const QString&, const QString& e) { failed << e; });
    QObject::connect(sync, &CloudSync::conflict, &watch, [&](const QString&, bool d) { ++conflicts; deleted = d; });
    auto settle = [&] { CHECK(waitFor([&] { return !sync->busy() && sync->pending().isEmpty(); })); };
    std::unique_ptr<Document> doc(Document::load(path, &error));
    CHECK(doc != nullptr);
    if (!doc)
        return;
    doc->setLayerOpacity(doc->activeLayer(), 200);
    CHECK(doc->save(doc->filePath(), 92, &error));
    sync->saved(doc->filePath());
    const QByteArray first = fileData(path);
    writeFile(path, first + "more"); // saved again while the first is on its way
    sync->saved(path);
    settle();
    CHECK(fake.nodes[catId].data == first + "more" && failed.isEmpty() && conflicts == 0 && !sent.isEmpty());

    // ---- big files go in pieces and survive lost connections and lost answers
    QByteArray big(23 * 1024 * 1024 + 123, 'x');
    for (int i = 0; i < big.size(); i += 4099)
        big[i] = char(i / 4099);
    fake.dropPieces = 2;
    writeFile(path, big);
    sync->saved(path);
    settle();
    CHECK(fake.nodes[catId].data == big && fake.dropPieces == 0);
    fake.loseLast = 1;
    big[5] = 'q';
    writeFile(path, big);
    sync->saved(path);
    settle();
    CHECK(fake.nodes[catId].data == big && conflicts == 0 && failed.isEmpty());

    // ---- changed elsewhere: nothing is overwritten unasked
    auto changeThere = [&](const QByteArray& d) {
        fake.nodes[catId].data = d;
        ++fake.nodes[catId].rev;
    };
    changeThere("from the phone");
    writeFile(path, "mine");
    sync->saved(path);
    CHECK(waitFor([&] { return conflicts == 1; }) && !deleted);
    CHECK(fake.nodes[catId].data == "from the phone" && sync->pending() == QStringList{path});
    sync->sendPending(); // not asked again and again
    CHECK(!sync->busy());
    // The answer covers the version that was found: one newer still leads to another question.
    changeThere("from the phone 2");
    sync->resolve(path, CloudSync::Choice::Overwrite);
    CHECK(waitFor([&] { return conflicts == 2; }) && fake.nodes[catId].data == "from the phone 2");
    sync->resolve(path, CloudSync::Choice::Overwrite);
    settle();
    CHECK(fake.nodes[catId].data == "mine");
    changeThere("from the phone 3");
    writeFile(path, "mine 2");
    sync->saved(path);
    CHECK(waitFor([&] { return conflicts == 3; }));
    sync->resolve(path, CloudSync::Choice::KeepBoth);
    settle();
    CHECK(fake.nodes[catId].data == "from the phone 3" && sync->link(path).name.contains("from this PC"));
    CHECK(fake.find("root", sync->link(path).name) && fake.find("root", sync->link(path).name)->data == "mine 2");

    // ---- deleted elsewhere
    const QString copyName = sync->link(path).name;
    fake.nodes.erase(fake.find("root", copyName)->id);
    writeFile(path, "mine 3");
    sync->saved(path);
    CHECK(waitFor([&] { return conflicts == 4; }) && deleted);
    sync->resolve(path, CloudSync::Choice::Overwrite);
    settle();
    CHECK(fake.find("root", copyName) && fake.find("root", copyName)->data == "mine 3");

    // ---- a new file, also without a connection: it goes up later, after a restart too
    const QString lake = sync->newPath("a:b?.psd");
    CHECK(QFileInfo(lake).fileName() == "a_b_.psd");
    const CloudItem folder = named(listAll(root), "Photos");
    const QString fresh = sync->newPath("new.psd");
    writeFile(fresh, "new picture");
    fake.down = true;
    failed.clear();
    sync->added(fresh, s, {{}, {}, folder.id, "new.psd"}, {s->places().first(), {folder.id, "Photos"}});
    CHECK(waitFor([&] { return !failed.isEmpty(); }) && sync->pending() == QStringList{fresh});
    fake.down = false;
    sync->reload(sync->folder());
    CHECK(sync->pending() == QStringList{fresh} && sync->label(fresh).endsWith("Photos / new.psd"));
    sync->sendPending();
    settle();
    CHECK(fake.find(photos, "new.psd") && fake.find(photos, "new.psd")->data == "new picture");
    // The name was taken in the meantime (Google allows twins)
    if (s->id() != "gdrive") {
        const QString twin = sync->newPath("new.psd");
        writeFile(twin, "other picture");
        sync->added(twin, s, {{}, {}, folder.id, "new.psd"}, {});
        settle();
        CHECK(fake.find(photos, "new.psd")->data == "new picture" && sync->link(twin).name != "new.psd"
              && fake.find(photos, sync->link(twin).name));
    }

    // ---- opened again later: a newer version is fetched, unless the file is open
    Node* n = fake.find(photos, "new.psd");
    n->data = "newer picture";
    ++n->rev;
    auto refresh = [&] {
        QString note = "waiting";
        sync->refresh(fresh, nullptr, [&](const QString& t) { note = t; });
        CHECK(waitFor([&] { return note != "waiting"; }));
        return note;
    };
    sync->setInUse([&](const QString& p) { return p == fresh; });
    CHECK(refresh().isEmpty() && fileData(fresh) == "new picture");
    sync->setInUse(nullptr);
    CHECK(refresh().contains("newest") && fileData(fresh) == "newer picture");
    fake.down = true;
    CHECK(refresh().contains("copy on this PC") && fileData(fresh) == "newer picture");
    fake.down = false;

    // ---- folders
    {
        CloudItem made;
        bool done = false;
        s->createFolder(root, "Trips", [&](CloudService::Lookup r, const CloudItem& f, const QString&) {
            CHECK(r == CloudService::Lookup::Found);
            made = f;
            done = true;
        });
        CHECK(waitFor([&] { return done; }) && made.folder && made.name == "Trips" && listAll(made.id).isEmpty());
    }

    // ---- the window
    {
        CloudDialog dlg(CloudDialog::Open, {"png", "psd"});
        dlg.goTo(s, {});
        dlg.show();
        QListWidget* list = nullptr;
        for (QListWidget* l : dlg.findChildren<QListWidget*>())
            if (l->viewMode() == QListView::IconMode)
                list = l;
        CHECK(waitFor([&] { return list->count() >= 4; }));
        CHECK(list->item(0)->text() == "Photos"); // folders first; notes.txt isn't shown
        for (int i = 0; i < list->count(); ++i)
            CHECK(list->item(i)->text() != "notes.txt");
        waitFor([] { return false; }, 400);
        if (!shots.isEmpty())
            dlg.grab().save(shots + "/" + s->id() + "-browse.png");
        for (int i = 0; i < list->count(); ++i)
            if (list->item(i)->text() == "mountain.png" || list->item(i)->text() == "sunset.png")
                list->item(i)->setSelected(true);
        for (QPushButton* b : dlg.findChildren<QPushButton*>())
            if (b->text() == "Open")
                b->click();
        CHECK(waitFor([&] { return dlg.result() == QDialog::Accepted; }));
        CHECK(dlg.opened().size() == 2 && !QImage(dlg.opened().first()).isNull());
    }
    {
        CloudDialog dlg(CloudDialog::Save, {"png", "psd"});
        dlg.setSaveName("Poster", "psd");
        dlg.goTo(s, {s->places().first(), {folder.id, "Photos"}});
        dlg.show();
        QPushButton* save = nullptr;
        for (QPushButton* b : dlg.findChildren<QPushButton*>())
            if (b->text() == "Save")
                save = b;
        CHECK(!save->isEnabled()); // not before the names in the folder are known
        CHECK(waitFor([&] { return save->isEnabled(); }));
        waitFor([] { return false; }, 200);
        if (!shots.isEmpty())
            dlg.grab().save(shots + "/" + s->id() + "-save.png");
        save->click();
        CHECK(dlg.result() == QDialog::Accepted && dlg.target().name == "Poster.psd" && dlg.target().parentId == folder.id
              && dlg.target().itemId.isEmpty());
    }

    // ---- old copies are dropped, unsent ones never
    fake.down = true;
    writeFile(fresh, "unsent");
    failed.clear();
    sync->saved(fresh);
    CHECK(waitFor([&] { return !failed.isEmpty() && !sync->busy(); }));
    fake.down = false;
    sync->cleanUp(-1);
    CHECK(QFileInfo::exists(fresh) && !QFileInfo::exists(path) && !sync->isLinked(path));

    // ---- the service ends the sign-in; signing in again sends what waited
    fake.expire = true;
    fake.rejectRefresh = true;
    bool told = false;
    s->list(root, {}, [&](const QVector<CloudItem>&, const QString&, const QString& e) { told = e.contains("sign in again"); });
    CHECK(waitFor([&] { return told; }) && !s->signedIn());
    fake.rejectRefresh = false;
    CHECK(signIn().isEmpty());
    settle();
    CHECK(fake.find(photos, "new.psd")->data == "unsent");
    s->signOut();
    CHECK(!s->signedIn() && s->hasKeys());
    if (!shots.isEmpty()) {
        s->setKeys({}, {});
        CloudDialog dlg(CloudDialog::Open, {"png", "psd"});
        dlg.goTo(s, {});
        dlg.show();
        waitFor([] { return false; }, 100);
        dlg.grab().save(shots + "/" + s->id() + "-setup.png");
    }
    s->setKeys({}, {});
    CHECK(fake.problems.isEmpty());
    for (const QString& p : std::as_const(fake.problems))
        QTextStream(stdout) << "  " << s->id() << ": " << p << "\n";
    fake.problems.clear();
}

void iCloudChecks(const QString& dir, const QString& shots)
{
    g_now = "icloud";
    const QString me = dir + "/Users/me";
    QDir().mkpath(me);
    CHECK(ICloudFolders::find(me, {}, {}).drive.isEmpty() && ICloudFolders::find(me, {}, {}).photos.isEmpty());
    QDir().mkpath(me + "/Pictures/iCloud Photos/Photos");
    QDir().mkpath(me + "/iCloud Drive");
    QDir().mkpath(dir + "/Users/meg/iCloudDrive");
    QDir().mkpath(dir + "/D/Apple");
    QDir().mkpath(dir + "/chosen");
    const QPair<QString, QString> other{"iCloudDrive!S-2", dir + "/Users/meg/iCloudDrive"}, moved{"iCloudDrive!S-1", dir + "/D/Apple"};
    ICloudFolders f = ICloudFolders::find(me, {other, {"OneDrive!S-1", dir + "/chosen"}}, {});
    CHECK(f.drive == me + "/iCloud Drive" && f.photos == me + "/Pictures/iCloud Photos/Photos"); // someone else's isn't taken
    CHECK(ICloudFolders::find(me, {other, moved}, {}).drive == dir + "/D/Apple");
    CHECK(ICloudFolders::find(me, {moved}, dir + "/chosen").drive == dir + "/chosen");
    CHECK(ICloudFolders::find(me, {moved}, dir + "/gone").drive == dir + "/D/Apple");

    CloudService* s = CloudService::byId("icloud");
    CHECK(s && !s->signedIn());
    for (const bool found : {false, true}) {
        ICloudFolders::choose(found ? dir + "/chosen" : QString());
        CloudDialog dlg(CloudDialog::Open, {"png"});
        dlg.goTo(CloudService::byId("gdrive"), {});
        dlg.goTo(s, {});
        dlg.show();
        waitFor([] { return false; }, 50);
        QStringList shown;
        QPushButton* use = nullptr;
        for (QPushButton* b : dlg.findChildren<QPushButton*>())
            if (b->isVisible()) {
                shown << b->text();
                if (b->text() == "Open from iCloud Drive")
                    use = b;
            }
        CHECK(!shown.contains("Connect") && (use != nullptr) == found);
        if (!shots.isEmpty())
            dlg.grab().save(shots + (found ? "/icloud-found.png" : "/icloud-missing.png"));
        if (use) {
            use->click();
            CHECK(dlg.result() == QDialog::Accepted && dlg.localFolder() == dir + "/chosen");
        }
        dlg.goTo(CloudService::byId("dropbox"), {}); // the others get their page back
    }
    ICloudFolders::choose({});
}
} // namespace

int runCloudChecks()
{
    // Settings of their own: a developer's real sign-ins stay out of it.
    const QString app = QCoreApplication::applicationName();
    QCoreApplication::setApplicationName("PhotoEditorPlus-cloud-check");
    QStandardPaths::setTestModeEnabled(true);
    QSettings().clear();
    g_now = "names";
    CHECK(CloudSync::safeName("../../evil.psd") == ".._.._evil.psd" && CloudSync::safeName("..") == "_");
    CHECK(CloudSync::safeName("con.png") == "_con.png" && CloudSync::safeName("a. ") == "a");
    CHECK(CloudSync::safeName(QString(300, 'a') + ".psd").endsWith(".psd") && CloudSync::safeName(QString(300, 'a') + ".psd").size() <= 120);
    CHECK(Vault::unlock(Vault::lock("secret")) == "secret");
    QTemporaryDir tmp;
    {
        FakeCloud fake;
        for (CloudService* s : CloudService::all())
            if (!s->folderOnly())
                checkService(s, fake, tmp.path(), qEnvironmentVariable("PEP_CLOUD_SHOTS"));
    }
    CloudService::setTestHooks({}, nullptr);
    iCloudChecks(tmp.path(), qEnvironmentVariable("PEP_CLOUD_SHOTS"));
    CloudSync::instance()->reload(tmp.path() + "/none");
    QSettings().clear();
    QStandardPaths::setTestModeEnabled(false);
    QCoreApplication::setApplicationName(app);
    QTextStream(stdout) << "cloud checks done, " << failures << " failed\n";
    return failures;
}
