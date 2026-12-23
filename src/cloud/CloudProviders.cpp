#include "cloud/CloudProviders.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSettings>
#include <QStorageInfo>
#include <QUrlQuery>

namespace {
using Pairs = QList<QPair<QString, QString>>;

QUrl withQuery(QUrl u, const Pairs& fields)
{
    QByteArray q;
    for (const auto& f : fields)
        q += (q.isEmpty() ? "" : "&") + QUrl::toPercentEncoding(f.first) + "=" + QUrl::toPercentEncoding(f.second);
    u.setQuery(QString::fromLatin1(q), QUrl::StrictMode);
    return u;
}

QByteArray bytesRange(qint64 from, qint64 size, qint64 total)
{
    return "bytes " + QByteArray::number(from) + "-" + QByteArray::number(from + size - 1) + "/" + QByteArray::number(total);
}

QString enc(const QString& s) { return QString::fromLatin1(QUrl::toPercentEncoding(s)); }

// ================================================================== Google Drive

class GoogleDrive : public CloudService
{
public:
    using CloudService::CloudService;
    QString id() const override { return "gdrive"; }
    QString title() const override { return "Google Drive"; }
    QList<Place> places() const override { return {{"root", "My Drive"}, {"@shared", "Shared with me"}}; }
    bool needsSecret() const override { return true; }

    QString authUrl() const override { return "https://accounts.google.com/o/oauth2/v2/auth"; }
    QString tokenUrl() const override { return "https://oauth2.googleapis.com/token"; }
    Pairs authExtras() const override
    {
        return {{"scope", "https://www.googleapis.com/auth/drive"}, {"access_type", "offline"}, {"prompt", "consent"}};
    }
    QString redirectHost() const override { return "127.0.0.1"; }

    void whoAmI(std::function<void(const QString&, const QString&, const QString&)> cb) override
    {
        Request r;
        r.url = withQuery(address(kApi + "/about"), {{"fields", "user(emailAddress,permissionId)"}});
        send(r, [cb](const Answer& a) {
            const QJsonObject u = a.json().value("user").toObject();
            cb(u.value("permissionId").toString(), u.value("emailAddress").toString(), a.error);
        });
    }

    void revoke(const QString&, const QString& refresh) override
    {
        Request r;
        r.method = "POST";
        r.url = address("https://oauth2.googleapis.com/revoke");
        r.type = "application/x-www-form-urlencoded";
        r.body = "token=" + QUrl::toPercentEncoding(refresh);
        r.auth = false;
        send(r, [](const Answer&) {});
    }

    void list(const QString& folder, const QString& next, ListCb cb) override
    {
        query(folder == "@shared" ? QString("sharedWithMe = true and trashed = false")
                                  : QString("'%1' in parents and trashed = false").arg(quoted(folder)), next, cb);
    }
    void search(const QString& text, const QString& next, ListCb cb) override
    {
        query(QString("name contains '%1' and trashed = false").arg(quoted(text)), next, cb);
    }

    void item(const QString& id, ItemCb cb) override
    {
        Request r;
        r.url = withQuery(address(kApi + "/files/" + enc(id)), {{"fields", kFields + ",trashed"}, {"supportsAllDrives", "true"}});
        send(r, [cb](const Answer& a) {
            if (a.status == 404 || (a.ok() && a.json().value("trashed").toBool()))
                cb(Lookup::Missing, {}, {});
            else
                cb(a.ok() ? Lookup::Found : Lookup::Failed, read(a.json()), a.error);
        });
    }

    void createFolder(const QString& parent, const QString& name, ItemCb cb) override
    {
        Request r = jsonPost(kApi + "/files", {{"name", name}, {"mimeType", kFolder}, {"parents", QJsonArray{parent}}});
        r.url = withQuery(r.url, {{"fields", kFields}, {"supportsAllDrives", "true"}});
        r.tries = 1; // twice would make two folders
        send(r, [cb](const Answer& a) { cb(a.ok() ? Lookup::Found : Lookup::Failed, read(a.json()), a.error); });
    }

    void thumbnail(const CloudItem& it, std::function<void(const QImage&)> cb) override
    {
        if (it.thumb.isEmpty())
            return cb({});
        Request r;
        r.url = address(it.thumb);
        const QUrl u(it.thumb); // private pictures want the sign-in, which goes to Google's own addresses only
        r.auth = u.scheme() == "https" && (u.host().endsWith(".googleusercontent.com") || u.host().endsWith(".google.com"));
        r.tries = 1;
        send(r, [cb](const Answer& a) { cb(a.ok() ? QImage::fromData(a.body) : QImage()); });
    }

    Request downloadRequest(const CloudItem& it) const override
    {
        Request r;
        r.url = withQuery(address(kApi + "/files/" + enc(it.id)), {{"alt", "media"}, {"supportsAllDrives", "true"}});
        return r;
    }

    void startSession(SessionPtr s, std::function<void(const Answer&)> cb) override
    {
        const bool fresh = s->target.itemId.isEmpty();
        QJsonObject meta;
        if (fresh)
            meta = {{"name", s->target.name}, {"parents", QJsonArray{s->target.parentId}}};
        Request r = jsonPost(kUpload + "/files" + (fresh ? QString() : "/" + enc(s->target.itemId)), meta);
        if (!fresh)
            r.method = "PATCH";
        r.url = withQuery(r.url, {{"uploadType", "resumable"}, {"supportsAllDrives", "true"}, {"fields", kFields}});
        r.headers = {{"X-Upload-Content-Length", QByteArray::number(s->size)}, {"X-Upload-Content-Type", "application/octet-stream"}};
        if (s->target.name.endsWith(".psd", Qt::CaseInsensitive))
            r.headers[1].second = "image/vnd.adobe.photoshop";
        r.job = s->job;
        send(r, [s, cb](const Answer& a) {
            s->url = QString::fromLatin1(a.location);
            cb(a);
        });
    }

    Request chunkRequest(const Session& s, qint64 offset, const QByteArray& data) const override
    {
        Request r;
        r.method = "PUT";
        r.url = address(s.url);
        r.type = "application/octet-stream";
        r.body = data;
        r.headers = {{"Content-Range", bytesRange(offset, data.size(), s.size)}};
        r.auth = false; // the address itself is the permission
        return r;
    }

    qint64 chunkAnswer(const Session&, const Answer& a, qint64, CloudItem* finished) const override
    {
        if (a.status == 308) // "go on": tells how much has arrived
            return a.range.isEmpty() ? 0 : a.range.mid(a.range.lastIndexOf('-') + 1).toLongLong() + 1;
        if (a.ok())
            *finished = read(a.json());
        return -1;
    }

    Request statusRequest(const Session& s) const override
    {
        Request r;
        r.method = "PUT";
        r.url = address(s.url);
        r.type = "application/octet-stream";
        r.headers = {{"Content-Range", "bytes */" + QByteArray::number(s.size)}};
        r.auth = false;
        return r;
    }

    QString syncedFolder() const override
    {
        for (const QStorageInfo& v : QStorageInfo::mountedVolumes()) // Drive for desktop makes a drive of its own
            if (v.isReady() && v.name() == "Google Drive")
                return QFileInfo::exists(v.rootPath() + "/My Drive") ? QDir::cleanPath(v.rootPath() + "/My Drive") : v.rootPath();
        return {};
    }

private:
    inline static const QString kApi = "https://www.googleapis.com/drive/v3";
    inline static const QString kUpload = "https://www.googleapis.com/upload/drive/v3";
    inline static const QString kFolder = "application/vnd.google-apps.folder";
    inline static const QString kFields =
        "id,name,mimeType,size,modifiedTime,md5Checksum,thumbnailLink,parents,shortcutDetails(targetId,targetMimeType)";

    static QString quoted(QString s) { return s.replace("\\", "\\\\").replace("'", "\\'"); }

    static CloudItem read(const QJsonObject& o)
    {
        CloudItem it;
        const QJsonObject shortcut = o.value("shortcutDetails").toObject();
        const QString mime = shortcut.isEmpty() ? o.value("mimeType").toString() : shortcut.value("targetMimeType").toString();
        it.id = shortcut.isEmpty() ? o.value("id").toString() : shortcut.value("targetId").toString();
        it.name = o.value("name").toString();
        it.parentId = o.value("parents").toArray().first().toString();
        it.folder = mime == kFolder;
        it.rev = o.value("md5Checksum").toString();
        it.size = o.value("size").toString().toLongLong();
        it.modified = QDateTime::fromString(o.value("modifiedTime").toString(), Qt::ISODateWithMs);
        it.thumb = o.value("thumbnailLink").toString();
        return it;
    }

    void query(const QString& what, const QString& next, ListCb cb)
    {
        Pairs f{{"q", what}, {"fields", "nextPageToken,files(" + kFields + ")"}, {"pageSize", "200"}, {"orderBy", "folder,name_natural"},
                {"supportsAllDrives", "true"}, {"includeItemsFromAllDrives", "true"}};
        if (!next.isEmpty())
            f << qMakePair(QString("pageToken"), next);
        Request r;
        r.url = withQuery(address(kApi + "/files"), f);
        send(r, [cb](const Answer& a) {
            QVector<CloudItem> items;
            for (const QJsonValue& v : a.json().value("files").toArray()) {
                const CloudItem it = read(v.toObject());
                const QString mime = v.toObject().value("mimeType").toString();
                // Google's own documents aren't files that can be downloaded.
                if (!it.folder && mime.startsWith("application/vnd.google-apps.") && !mime.endsWith(".shortcut"))
                    continue;
                items << it;
            }
            cb(items, a.json().value("nextPageToken").toString(), a.error);
        });
    }
};

// ================================================================== Dropbox

class Dropbox : public CloudService
{
public:
    using CloudService::CloudService;
    QString id() const override { return "dropbox"; }
    QString title() const override { return "Dropbox"; }
    QList<Place> places() const override { return {{"", "Dropbox"}}; }

    QString authUrl() const override { return "https://www.dropbox.com/oauth2/authorize"; }
    QString tokenUrl() const override { return "https://api.dropboxapi.com/oauth2/token"; }
    Pairs authExtras() const override
    {
        return {{"token_access_type", "offline"},
                {"scope", "account_info.read files.metadata.read files.content.read files.content.write"}};
    }
    QString redirectHost() const override { return "localhost"; }
    quint16 redirectPort() const override { return kDropboxPort; }

    void whoAmI(std::function<void(const QString&, const QString&, const QString&)> cb) override
    {
        Request r = jsonPost(kApi + "/users/get_current_account", {});
        r.body = "null";
        send(r, [cb](const Answer& a) { cb(a.json().value("account_id").toString(), a.json().value("email").toString(), a.error); });
    }

    void revoke(const QString& access, const QString&) override
    {
        if (access.isEmpty())
            return;
        Request r = jsonPost(kApi + "/auth/token/revoke", {});
        r.body = "null";
        r.auth = false;
        r.headers = {{"Authorization", "Bearer " + access.toUtf8()}};
        send(r, [](const Answer&) {});
    }

    void list(const QString& folder, const QString& next, ListCb cb) override
    {
        const Request r = next.isEmpty() ? jsonPost(kApi + "/files/list_folder", {{"path", folder}, {"limit", 1000}})
                                         : jsonPost(kApi + "/files/list_folder/continue", {{"cursor", next}});
        send(r, [cb](const Answer& a) {
            QVector<CloudItem> items;
            const QJsonObject o = a.json();
            for (const QJsonValue& v : o.value("entries").toArray())
                if (v.toObject().value(".tag").toString() != "deleted")
                    items << read(v.toObject());
            cb(items, o.value("has_more").toBool() ? o.value("cursor").toString() : QString(), a.error);
        });
    }

    void search(const QString& text, const QString& next, ListCb cb) override
    {
        const Request r = next.isEmpty()
            ? jsonPost(kApi + "/files/search_v2", {{"query", text}, {"options", QJsonObject{{"max_results", 200}, {"filename_only", true}}}})
            : jsonPost(kApi + "/files/search/continue_v2", {{"cursor", next}});
        send(r, [cb](const Answer& a) {
            QVector<CloudItem> items;
            const QJsonObject o = a.json();
            for (const QJsonValue& v : o.value("matches").toArray()) {
                const QJsonObject m = v.toObject().value("metadata").toObject().value("metadata").toObject();
                if (!m.isEmpty())
                    items << read(m);
            }
            cb(items, o.value("has_more").toBool() ? o.value("cursor").toString() : QString(), a.error);
        });
    }

    void item(const QString& id, ItemCb cb) override
    {
        send(jsonPost(kApi + "/files/get_metadata", {{"path", id}}), [cb](const Answer& a) {
            if (a.status == 409 && a.body.contains("not_found"))
                cb(Lookup::Missing, {}, {});
            else
                cb(a.ok() ? Lookup::Found : Lookup::Failed, read(a.json()), a.error);
        });
    }

    void createFolder(const QString& parent, const QString& name, ItemCb cb) override
    {
        Request r = jsonPost(kApi + "/files/create_folder_v2", {{"path", parent + "/" + name}, {"autorename", false}});
        send(r, [cb](const Answer& a) {
            QJsonObject m = a.json().value("metadata").toObject();
            m[".tag"] = "folder";
            cb(a.ok() ? Lookup::Found : Lookup::Failed, read(m), a.status == 409 ? QString("There already is something with that name.") : a.error);
        });
    }

    void thumbnail(const CloudItem& it, std::function<void(const QImage&)> cb) override
    {
        static const QStringList kinds{"jpg", "jpeg", "png", "tiff", "tif", "gif", "webp", "ppm", "bmp"};
        if (!kinds.contains(QFileInfo(it.name).suffix().toLower()) || it.size > 20 * 1024 * 1024)
            return cb({});
        Request r = content("/files/get_thumbnail_v2", {{"resource", QJsonObject{{".tag", "path"}, {"path", it.id}}}, {"size", "w256h256"}});
        r.tries = 1;
        send(r, [cb](const Answer& a) { cb(a.ok() ? QImage::fromData(a.body) : QImage()); });
    }

    Request downloadRequest(const CloudItem& it) const override { return content("/files/download", {{"path", it.id}}); }

    void startSession(SessionPtr s, std::function<void(const Answer&)> cb) override
    {
        Request r = content("/files/upload_session/start", {{"close", false}});
        r.job = s->job;
        send(r, [s, cb](const Answer& a) {
            s->url = a.json().value("session_id").toString();
            cb(a);
        });
    }

    Request chunkRequest(const Session& s, qint64 offset, const QByteArray& data) const override
    {
        const QJsonObject cursor{{"session_id", s.url}, {"offset", offset}};
        if (offset + data.size() < s.size) {
            Request r = content("/files/upload_session/append_v2", {{"cursor", cursor}, {"close", false}});
            r.body = data;
            return r;
        }
        QJsonObject commit{{"autorename", false}, {"mute", true}};
        if (s.target.itemId.isEmpty()) {
            commit["path"] = s.target.parentId + "/" + s.target.name;
            commit["mode"] = "add";
        } else {
            commit["path"] = s.target.itemId;
            if (s.target.rev.isEmpty())
                commit["mode"] = "overwrite";
            else
                commit["mode"] = QJsonObject{{".tag", "update"}, {"update", s.target.rev}};
        }
        Request r = content("/files/upload_session/finish", {{"cursor", cursor}, {"commit", commit}});
        r.body = data;
        return r;
    }

    qint64 chunkAnswer(const Session&, const Answer& a, qint64 sentTo, CloudItem* finished) const override
    {
        if (a.status == 409 && a.body.contains("incorrect_offset")) { // also the answer to "how much have you got?"
            qint64 have = -1;
            findOffset(a.json(), &have);
            return have;
        }
        if (!a.ok())
            return -1;
        if (a.json().contains("rev")) {
            *finished = read(a.json());
            return -1;
        }
        return sentTo;
    }

    Request statusRequest(const Session& s) const override
    {
        // There's no question for this: an empty piece at an impossible place is answered with the right one.
        return content("/files/upload_session/append_v2",
                       {{"cursor", QJsonObject{{"session_id", s.url}, {"offset", s.size + 1}}}, {"close", false}});
    }

    bool isConflict(const Answer& a) const override { return a.status == 409 && a.body.contains("conflict"); }

    QString syncedFolder() const override
    {
        for (const char* var : {"APPDATA", "LOCALAPPDATA"}) {
            QFile f(qEnvironmentVariable(var) + "/Dropbox/info.json");
            if (qEnvironmentVariableIsEmpty(var) || !f.open(QIODevice::ReadOnly))
                continue;
            const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
            for (const char* kind : {"personal", "business"}) {
                const QString p = o.value(kind).toObject().value("path").toString();
                if (!p.isEmpty() && QFileInfo(p).isDir())
                    return p;
            }
        }
        return {};
    }

private:
    inline static const QString kApi = "https://api.dropboxapi.com/2";

    static void findOffset(const QJsonObject& o, qint64* out)
    {
        if (o.contains("correct_offset"))
            *out = o.value("correct_offset").toInteger(-1);
        for (const QJsonValue& v : o)
            if (v.isObject())
                findOffset(v.toObject(), out);
    }

    // Requests whose body is file data carry their settings in a header, which has to be plain ASCII.
    static Request content(const QString& what, const QJsonObject& arg)
    {
        QByteArray ascii;
        for (const QChar c : QString::fromUtf8(QJsonDocument(arg).toJson(QJsonDocument::Compact)))
            ascii += c.unicode() < 0x7f ? QByteArray(1, char(c.unicode()))
                                        : "\\u" + QByteArray::number(c.unicode(), 16).rightJustified(4, '0');
        Request r;
        r.method = "POST";
        r.url = address("https://content.dropboxapi.com/2" + what);
        r.type = "application/octet-stream";
        r.headers = {{"Dropbox-API-Arg", ascii}};
        return r;
    }

    static CloudItem read(const QJsonObject& o)
    {
        CloudItem it;
        it.folder = o.value(".tag").toString() == "folder";
        const QString path = o.value("path_display").toString();
        it.id = it.folder ? path : o.value("id").toString();
        it.name = o.value("name").toString();
        it.parentId = path.left(qMax(0, int(path.lastIndexOf('/'))));
        it.rev = o.value("rev").toString();
        it.size = o.value("size").toInteger();
        it.modified = QDateTime::fromString(o.value("server_modified").toString(), Qt::ISODate);
        return it;
    }
};

// ================================================================== OneDrive

class OneDrive : public CloudService
{
public:
    using CloudService::CloudService;
    QString id() const override { return "onedrive"; }
    QString title() const override { return "OneDrive"; }
    QList<Place> places() const override { return {{"root", "My files"}}; }

    QString authUrl() const override { return "https://login.microsoftonline.com/consumers/oauth2/v2.0/authorize"; }
    QString tokenUrl() const override { return "https://login.microsoftonline.com/consumers/oauth2/v2.0/token"; }
    Pairs authExtras() const override
    {
        return {{"scope", "offline_access User.Read Files.ReadWrite"}, {"response_mode", "query"}, {"prompt", "select_account"}};
    }
    QString redirectHost() const override { return "localhost"; } // Microsoft ignores the port for this name

    void whoAmI(std::function<void(const QString&, const QString&, const QString&)> cb) override
    {
        Request r;
        r.url = withQuery(address(kApi + "/me"), {{"$select", "id,mail,userPrincipalName"}});
        send(r, [cb](const Answer& a) {
            const QJsonObject o = a.json();
            const QString mail = o.value("mail").toString();
            cb(o.value("id").toString(), mail.isEmpty() ? o.value("userPrincipalName").toString() : mail, a.error);
        });
    }

    void revoke(const QString&, const QString&) override {} // Microsoft has none; forgetting the keys is what there is

    void list(const QString& folder, const QString& next, ListCb cb) override
    {
        fetch(next, place(folder) + "/children", {{"$top", "200"}, {"$expand", "thumbnails"}, {"$orderby", "name"}}, cb);
    }
    void search(const QString& text, const QString& next, ListCb cb) override
    {
        fetch(next, kApi + "/me/drive/root/search(q='" + enc(QString(text).replace("'", "''")) + "')", {{"$top", "200"}, {"$expand", "thumbnails"}}, cb);
    }

    void item(const QString& id, ItemCb cb) override
    {
        Request r;
        r.url = address(place(id));
        send(r, [cb](const Answer& a) {
            if (a.status == 404)
                cb(Lookup::Missing, {}, {});
            else
                cb(a.ok() ? Lookup::Found : Lookup::Failed, read(a.json()), a.error);
        });
    }

    void createFolder(const QString& parent, const QString& name, ItemCb cb) override
    {
        send(jsonPost(place(parent) + "/children", {{"name", name}, {"folder", QJsonObject()}, {"@microsoft.graph.conflictBehavior", "fail"}}),
             [cb](const Answer& a) {
                 cb(a.ok() ? Lookup::Found : Lookup::Failed, read(a.json()),
                    a.status == 409 ? QString("There already is something with that name.") : a.error);
             });
    }

    void thumbnail(const CloudItem& it, std::function<void(const QImage&)> cb) override
    {
        if (it.thumb.isEmpty())
            return cb({});
        Request r;
        r.url = address(it.thumb);
        r.auth = false;
        r.tries = 1;
        send(r, [cb](const Answer& a) { cb(a.ok() ? QImage::fromData(a.body) : QImage()); });
    }

    Request downloadRequest(const CloudItem& it) const override
    {
        Request r;
        r.url = address(place(it.id) + "/content"); // answers with a one-time address
        return r;
    }

    void startSession(SessionPtr s, std::function<void(const Answer&)> cb) override
    {
        const bool fresh = s->target.itemId.isEmpty();
        const QString where = fresh ? place(s->target.parentId) + ":/" + enc(s->target.name) + ":" : place(s->target.itemId);
        Request r = jsonPost(where + "/createUploadSession",
                             {{"item", QJsonObject{{"@microsoft.graph.conflictBehavior", fresh ? "fail" : "replace"}}}});
        if (!fresh && !s->target.rev.isEmpty() && s->restarts == 0) // (a restart may follow an upload that did arrive)
            r.headers = {{"If-Match", s->target.rev.toUtf8()}};
        r.job = s->job;
        send(r, [s, cb](const Answer& a) {
            s->url = a.json().value("uploadUrl").toString();
            cb(a);
        });
    }

    Request chunkRequest(const Session& s, qint64 offset, const QByteArray& data) const override
    {
        Request r;
        r.method = "PUT";
        r.url = address(s.url);
        r.type = "application/octet-stream";
        r.body = data;
        r.headers = {{"Content-Range", bytesRange(offset, data.size(), s.size)}};
        r.auth = false; // the address itself is the permission
        return r;
    }

    qint64 chunkAnswer(const Session&, const Answer& a, qint64, CloudItem* finished) const override
    {
        if (!a.ok())
            return -1;
        const QJsonObject o = a.json();
        if (o.contains("id")) {
            *finished = read(o);
            return -1;
        }
        const QJsonArray missing = o.value("nextExpectedRanges").toArray(); // "10485760-"
        return missing.isEmpty() ? -1 : missing.first().toString().section('-', 0, 0).toLongLong();
    }

    Request statusRequest(const Session& s) const override
    {
        Request r;
        r.url = address(s.url);
        r.auth = false;
        return r;
    }

    QString syncedFolder() const override
    {
        for (const char* var : {"OneDriveConsumer", "OneDrive"}) {
            const QString p = qEnvironmentVariable(var);
            if (!p.isEmpty() && QFileInfo(p).isDir())
                return QDir::cleanPath(p);
        }
        return {};
    }

private:
    inline static const QString kApi = "https://graph.microsoft.com/v1.0";
    static QString place(const QString& id) { return kApi + (id == "root" ? QString("/me/drive/root") : "/me/drive/items/" + enc(id)); }

    static CloudItem read(const QJsonObject& o)
    {
        CloudItem it;
        it.id = o.value("id").toString();
        it.name = o.value("name").toString();
        it.parentId = o.value("parentReference").toObject().value("id").toString();
        it.folder = o.contains("folder");
        it.rev = o.value("cTag").toString(); // the contents' tag (the eTag also changes on a rename)
        it.size = o.value("size").toInteger();
        it.modified = QDateTime::fromString(o.value("lastModifiedDateTime").toString(), Qt::ISODateWithMs);
        it.thumb = o.value("thumbnails").toArray().first().toObject().value("medium").toObject().value("url").toString();
        return it;
    }

    void fetch(const QString& next, const QString& url, const Pairs& options, ListCb cb)
    {
        Request r;
        r.url = next.isEmpty() ? withQuery(address(url), options) : address(next);
        send(r, [cb](const Answer& a) {
            QVector<CloudItem> items;
            const QJsonObject o = a.json();
            for (const QJsonValue& v : o.value("value").toArray())
                if (v.toObject().contains("folder") || v.toObject().contains("file"))
                    items << read(v.toObject());
            cb(items, o.value("@odata.nextLink").toString(), a.error);
        });
    }
};

// ================================================================== iCloud

// Only stands in the list: there is nothing to sign in to, the files are in Apple's own folder on the PC.
class ICloud : public CloudService
{
public:
    using CloudService::CloudService;
    QString id() const override { return "icloud"; }
    QString title() const override { return "iCloud"; }
    QList<Place> places() const override { return {{"", "iCloud Drive"}}; }
    bool folderOnly() const override { return true; }
    QString syncedFolder() const override { return ICloudFolders::onThisPc().drive; }

    void list(const QString&, const QString&, ListCb cb) override { cb({}, {}, kNo); }
    void search(const QString&, const QString&, ListCb cb) override { cb({}, {}, kNo); }
    void item(const QString&, ItemCb cb) override { cb(Lookup::Failed, {}, kNo); }
    void createFolder(const QString&, const QString&, ItemCb cb) override { cb(Lookup::Failed, {}, kNo); }
    void thumbnail(const CloudItem&, std::function<void(const QImage&)> cb) override { cb({}); }

protected:
    QString authUrl() const override { return {}; }
    QString tokenUrl() const override { return {}; }
    Pairs authExtras() const override { return {}; }
    QString redirectHost() const override { return "127.0.0.1"; }
    void whoAmI(std::function<void(const QString&, const QString&, const QString&)> cb) override { cb({}, {}, kNo); }
    void revoke(const QString&, const QString&) override {}
    Request downloadRequest(const CloudItem&) const override { return {}; }
    void startSession(SessionPtr, std::function<void(const Answer&)> cb) override
    {
        Answer a;
        a.error = kNo;
        cb(a);
    }
    Request chunkRequest(const Session&, qint64, const QByteArray&) const override { return {}; }
    qint64 chunkAnswer(const Session&, const Answer&, qint64, CloudItem*) const override { return -1; }
    Request statusRequest(const Session&) const override { return {}; }

private:
    inline static const QString kNo = "iCloud works through its folder on this PC.";
};
} // namespace

ICloudFolders ICloudFolders::find(const QString& home, const QList<QPair<QString, QString>>& syncRoots, const QString& chosen)
{
    ICloudFolders f;
    auto there = [](const QString& p) { return !p.isEmpty() && QFileInfo(p).isDir(); };
    if (there(chosen))
        f.drive = QDir::cleanPath(chosen);
    const QString me = QDir::cleanPath(home) + "/";
    const QString everyone = me.left(me.lastIndexOf('/', -2) + 1); // C:/Users/
    for (const auto& r : syncRoots) {
        const QString p = QDir::cleanPath(QDir::fromNativeSeparators(r.second));
        // Windows lists every person on the PC: leave the others' folders alone.
        if (!r.first.startsWith("iCloud", Qt::CaseInsensitive) || !there(p)
            || (p.startsWith(everyone, Qt::CaseInsensitive) && !p.startsWith(me, Qt::CaseInsensitive)))
            continue;
        const bool photo = r.first.section('!', 0, 0).contains("photo", Qt::CaseInsensitive) || p.contains("/iCloud Photos", Qt::CaseInsensitive);
        QString& to = photo ? f.photos : f.drive;
        if (to.isEmpty())
            to = p;
    }
    for (const char* name : {"iCloudDrive", "iCloud Drive"}) // the usual places
        if (f.drive.isEmpty() && there(me + name))
            f.drive = me + name;
    for (const char* name : {"Pictures/iCloud Photos/Photos", "Pictures/iCloud Photos"})
        if (f.photos.isEmpty() && there(me + name))
            f.photos = me + name;
    return f;
}

ICloudFolders ICloudFolders::onThisPc()
{
    QList<QPair<QString, QString>> roots;
#ifdef Q_OS_WIN
    QSettings reg("HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Explorer\\SyncRootManager", QSettings::Registry64Format);
    for (const QString& name : reg.childGroups()) {
        reg.beginGroup(name + "/UserSyncRoots");
        for (const QString& user : reg.childKeys())
            roots << qMakePair(name, reg.value(user).toString());
        reg.endGroup();
    }
#endif
    return find(QDir::homePath(), roots, QSettings().value("cloud/icloud/folder").toString());
}

void ICloudFolders::choose(const QString& folder) { QSettings().setValue("cloud/icloud/folder", folder); }

QList<CloudService*> makeCloudServices(QObject* parent)
{
    return {new GoogleDrive(parent), new Dropbox(parent), new OneDrive(parent), new ICloud(parent)};
}
