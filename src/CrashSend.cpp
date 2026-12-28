#include "CrashSend.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSysInfo>
#include <QUrl>
#include <QUuid>

namespace CrashSend {
namespace {

using Re = QRegularExpression;

// The address of our inbox at Sentry. It is no secret: it can only hand in reports, never read them. If someone sends junk
// with it, make a new one at Sentry (Project Settings > Client Keys) and put it here.
constexpr const char* kInbox = "https://3f58e1706eccd32f2de35c0031a84285@o4512681249800192.ingest.us.sentry.io/4512681259827200";

QUrl inbox()
{
    return QUrl(qEnvironmentVariableIsSet("PEP_CRASH_INBOX") ? qEnvironmentVariable("PEP_CRASH_INBOX") : QString(kInbox)); // (checks: a stand-in)
}

// Words of others (Qt, drivers, errors) without what could name a person, a file or a folder. When in doubt it goes.
QString clean(QString t)
{
    static const QStringList own = [] {
        QStringList l;
        for (const QString& s : {QDir::home().dirName(), qEnvironmentVariable("USERNAME"), qEnvironmentVariable("USER"), qEnvironmentVariable("COMPUTERNAME"),
                                 QSysInfo::machineHostName()})
            if (s.size() >= 2)
                l << s;
        return l;
    }();
    static const Re mail("\\S+@\\S+"), quoted("\"[^\"]*\"|\u201c[^\u201d]*\u201d|(?<!\\w)'[^']*'"),
        path("(?:\\w+://|[A-Za-z]:[\\\\/]|\\\\\\\\|~[\\\\/]|(?<![\\w.])/(?=\\S)).*$", Re::DotMatchesEverythingOption),
        category("^qt(?:\\.\\w+)+:?"), file("[^\\s.]\\.(\\w{2,8})(?=$|[^\\w.])");
    t.replace(path, "(path)");
    t.replace(quoted, "(name)");
    t.replace(mail, "(address)");
    for (const QString& s : own)
        t.replace(Re("(?<!\\w)" + Re::escape(s) + "(?!\\w)", Re::CaseInsensitiveOption), "(user)");
    static const QStringList ours{"dll", "exe", "cpp", "hpp", "pdb", "so"};
    QString rest = t;
    rest.remove(category);
    for (auto it = file.globalMatch(rest); it.hasNext();) {
        const QString suffix = it.next().captured(1).toLower();
        static const Re letter("[a-z]");
        if (suffix.contains(letter) && !ours.contains(suffix))
            return "(left out: names a file)";
    }
    return t;
}

// One of our own notes about what was done.
QString cleanNote(const QString& t)
{
    const QString head = t.section(": ", 0, 0), rest = t.section(": ", 1);
    if (head == "Open") {
        static const Re known("\\.(psd|psb|png|jpe?g|webp|tiff?|bmp|gif|heic|heif|avif|jxl|svg|pdf|eps|xcf|kra|ora|pdn|clip|raw|dng|cr2|cr3|nef|arw|orf|rw2|raf|exr|hdr|"
                              "tga|dds|ico|jp2|mp4|mov|webm|avi|mkv|fbx|obj|glb|gltf|blend|max|usdz?|mcpack|mcaddon)$", Re::CaseInsensitiveOption);
        const auto m = known.match(rest);
        return m.hasMatch() ? "Open: a ." + m.captured(1).toLower() + " file" : QString("Open: a file");
    }
    if (head == "Menu") { // menus also hold names the person gave
        static const Re named("^(File/Open Recent|Window/Workspace|Plug-ins|Filter/Plug-ins|File/Scripts)/.*$");
        QString id = rest;
        return "Menu: " + id.replace(named, "\\1");
    }
    static const QStringList plain{"Tool", "Graphics", "Canvas", "AI runs with", "Version history", "AI helper starts again"};
    if (!t.contains(": ") || plain.contains(head) || head.startsWith("CUDA can't be used") || head.startsWith("The graphics card stopped responding"))
        return clean(t);
    return clean(head); // Script, Plug-in, G'MIC, Auto-save...: whatever follows may name something
}

struct Part {
    QString name, code, debug, pdb;
    quint64 base = 0, size = 0;
};
const Re& stackLine()
{
    static const Re re("^  #(\\d\\d) ([^\\s/\\\\]+)\\+0x([0-9a-f]+)(?:  \\(([^/\\\\]+)\\+0x[0-9a-f]+\\))?$");
    return re;
}
const Re& partLine()
{
    static const Re re("^  ([^/\\\\]+?)  base 0x([0-9a-f]+) size 0x([0-9a-f]+) code ([0-9a-f]+)(?: debug ([0-9a-f-]+) ([^/\\\\]+))?$");
    return re;
}

} // namespace

bool available() { return inbox().isValid() && !inbox().host().isEmpty(); }

QString shareable(const QString& report)
{
    static const Re field("^(Program|Version|System|Time|Problem|Where|Detail|Thread|Screen|Threads):\\s*(.*)$"),
        event("^  (\\d{4}-\\d\\d-\\d\\d) (\\d\\d:\\d\\d:\\d\\d)\\.\\d+  (\\w+)  (.*)$");
    QStringList head, stack, parts, recent;
    for (QString line : report.split('\n')) {
        while (line.endsWith('\r'))
            line.chop(1);
        if (const auto e = event.match(line); e.hasMatch()) {
            const QString kind = e.captured(3), text = e.captured(4);
            recent << "  " + e.captured(2) + "  " + kind + "  " + (kind == "did" ? cleanNote(text) : clean(text));
        } else if (const auto m = field.match(line); m.hasMatch()) {
            head << QString(m.captured(1) + ":").leftJustified(9) + clean(m.captured(2));
        } else if (stackLine().match(line).hasMatch()) {
            stack << line;
        } else if (partLine().match(line).hasMatch()) {
            parts << line;
        } // anything else stays here
    }
    QString s = head.join('\n') + "\n";
    if (!stack.isEmpty())
        s += "\nCall stack:\n" + stack.join('\n') + "\n";
    if (!parts.isEmpty())
        s += "\nProgram files in the call stack:\n" + parts.join('\n') + "\n";
    if (!recent.isEmpty())
        s += "\nRecent commands and messages (oldest first):\n" + recent.join('\n') + "\n";
    return s;
}

QByteArray event(const QString& shown, const QString& comment, const QByteArray& id)
{
    static const Re field("^(\\w+):\\s*(.*)$"), did("^  \\d\\d:\\d\\d:\\d\\d  (\\w+)  (.*)$");
    QHash<QString, QString> head;
    QHash<QString, Part> parts;
    QJsonArray crumbs, frames;
    const QStringList lines = shown.split('\n');
    for (const QString& l : lines) {
        if (const auto m = partLine().match(l); m.hasMatch())
            parts[m.captured(1).toLower()] = {m.captured(1), m.captured(4), m.captured(5), m.captured(6), m.captured(2).toULongLong(nullptr, 16),
                                              m.captured(3).toULongLong(nullptr, 16)};
        else if (const auto d = did.match(l); d.hasMatch())
            crumbs << QJsonObject{{"category", d.captured(1)}, {"message", l.trimmed()}};
        else if (const auto f = field.match(l); f.hasMatch())
            head.insert(f.captured(1), f.captured(2));
    }
    for (const QString& l : lines) {
        const auto m = stackLine().match(l);
        if (!m.hasMatch())
            continue;
        const quint64 off = m.captured(3).toULongLong(nullptr, 16);
        QJsonObject f{{"package", m.captured(2)}};
        const auto p = parts.constFind(m.captured(2).toLower());
        if (p != parts.cend()) {
            f["instruction_addr"] = "0x" + QString::number(p->base + off, 16);
            f["image_addr"] = "0x" + QString::number(p->base, 16);
        } else {
            f["function"] = m.captured(2) + "+0x" + m.captured(3);
        }
        if (!m.captured(4).isEmpty())
            f["function"] = m.captured(4);
        f["in_app"] = m.captured(2).startsWith("PhotoEditorPlus", Qt::CaseInsensitive);
        frames.prepend(f); // the crash itself comes last
    }
    QJsonArray images;
    for (const Part& p : std::as_const(parts))
        if (!p.debug.isEmpty())
            images << QJsonObject{{"type", "pe"}, {"code_file", p.name}, {"code_id", p.code}, {"debug_file", p.pdb}, {"debug_id", p.debug},
                                  {"image_addr", "0x" + QString::number(p.base, 16)}, {"image_size", qint64(p.size)}};
    // "The program crashed - Access violation (the program used...) (code 0xC0000005)" -> type + the whole line.
    const QString problem = head.value("Problem");
    static const Re code("\\s*\\(code 0x\\w+\\)$");
    QString type = problem.contains(" - ") ? problem.section(" - ", 1) : problem.section(": ", 0, 0);
    type = type.remove(code).section(" (", 0, 0);
    QJsonObject problemO{{"type", type.isEmpty() ? QString("Crash") : type}, {"value", problem},
                         {"mechanism", QJsonObject{{"type", "crash_report"}, {"handled", !shown.contains("\nCall stack:")}}}};
    if (!frames.isEmpty())
        problemO["stacktrace"] = QJsonObject{{"frames", frames}};
    const QString program = head.value("Program", "Editor");
    QJsonObject o{{"event_id", QString::fromLatin1(id)},
                  {"timestamp", QDateTime::currentDateTimeUtc().toString(Qt::ISODate)},
                  {"platform", "native"},
                  {"level", frames.isEmpty() ? "error" : "fatal"},
                  {"release", "photoeditorplus@" + head.value("Version")},
                  {"tags", QJsonObject{{"program", program}}},
                  {"contexts", QJsonObject{{"os", QJsonObject{{"name", head.value("System").section(' ', 0, 0)}, {"raw_description", head.value("System")}}}}},
                  {"exception", QJsonObject{{"values", QJsonArray{problemO}}}},
                  {"breadcrumbs", QJsonObject{{"values", crumbs}}}};
    if (!images.isEmpty())
        o["debug_meta"] = QJsonObject{{"images", images}};
    QJsonObject extra;
    for (const char* k : {"Where", "Detail", "Thread", "Screen", "Threads"})
        if (head.contains(k))
            extra[k] = head.value(k);
    if (!comment.trimmed().isEmpty())
        extra["What the person was doing"] = comment.trimmed();
    o["extra"] = extra;
    return QJsonDocument(o).toJson(QJsonDocument::Compact);
}

QByteArray envelope(const QString& shown, const QString& comment, const QByteArray& id)
{
    const QByteArray e = event(shown, comment, id), text = shown.toUtf8();
    return "{\"event_id\":\"" + id + "\"}\n"
         + "{\"type\":\"event\",\"content_type\":\"application/json\",\"length\":" + QByteArray::number(e.size()) + "}\n" + e + "\n"
         + "{\"type\":\"attachment\",\"filename\":\"report.txt\",\"content_type\":\"text/plain\",\"length\":" + QByteArray::number(text.size()) + "}\n" + text + "\n";
}

Sender::Sender(QObject* parent) : QObject(parent), m_net(new QNetworkAccessManager(this)) {}

void Sender::send(const QString& shown, const QString& comment)
{
    if (m_reply)
        return;
    const QUrl to = inbox();
    QUrl url;
    url.setScheme(to.scheme());
    url.setHost(to.host());
    url.setPort(to.port());
    url.setPath("/api/" + to.path().mid(1) + "/envelope/");
    const QByteArray id = QUuid::createUuid().toByteArray(QUuid::Id128);
    QNetworkRequest q(url);
    q.setHeader(QNetworkRequest::UserAgentHeader, "PhotoEditorPlus");
    q.setHeader(QNetworkRequest::ContentTypeHeader, "application/x-sentry-envelope");
    q.setRawHeader("X-Sentry-Auth", "Sentry sentry_version=7, sentry_client=photoeditorplus/1.0, sentry_key=" + to.userName().toLatin1());
    q.setTransferTimeout(20000);
    m_reply = m_net->post(q, envelope(shown, comment, id));
    connect(m_reply, &QNetworkReply::finished, this, [this, id] {
        QNetworkReply* r = std::exchange(m_reply, nullptr);
        r->deleteLater();
        const int status = r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status == 200)
            emit finished(true, QString::fromLatin1(id.left(8)));
        else if (status == 429)
            emit finished(false, "The inbox takes no more reports at the moment. Please try again later.");
        else if (status)
            emit finished(false, QString("The inbox didn't take the report (answer %1).").arg(status));
        else
            emit finished(false, "The inbox could not be reached. Check the internet connection and try again.");
    });
}

} // namespace CrashSend
