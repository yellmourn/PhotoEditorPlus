// Self-checks for crash reports: a second copy of this program crashes and leaves a report, names of files and people are
// taken out of it, and what is sent (to a stand-in for Sentry) is what was shown. Run alone with PEP_ONLY_CRASH=1 layerops;
// CI runs it on real Windows as lookscheck --crash. Pictures of the window: PEP_CRASH_SHOTS=<dir>.
#include "CrashHandler.h"
#include "CrashLog.h"
#include "CrashSend.h"
#include "dialogs/CrashReportDialog.h"

#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTextStream>

#include <functional>
#include <memory>

namespace {
int failures = 0;
#define CHECK(cond) do { if (!(cond)) { QTextStream(stdout) << "FAIL CrashChecks line " << __LINE__ << ": " #cond "\n"; ++failures; } } while (0)

bool waitFor(const std::function<bool()>& done, int ms = 8000)
{
    QElapsedTimer t;
    t.start();
    while (!done() && t.elapsed() < ms)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    return done();
}

class Inbox : public QTcpServer
{
public:
    QList<QByteArray> got;          // whole requests
    int status = 200;
    Inbox()
    {
        listen(QHostAddress::LocalHost);
        connect(this, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket* s = nextPendingConnection()) {
                auto buf = std::make_shared<QByteArray>();
                connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
                connect(s, &QTcpSocket::readyRead, this, [this, s, buf] {
                    *buf += s->readAll();
                    const int end = int(buf->indexOf("\r\n\r\n"));
                    const int at = int(buf->toLower().indexOf("content-length:"));
                    if (end < 0 || at < 0 || buf->size() < end + 4 + buf->mid(at + 15, buf->indexOf('\r', at) - at - 15).trimmed().toInt())
                        return;
                    got << *buf;
                    s->write("HTTP/1.1 " + QByteArray::number(status) + " X\r\nConnection: close\r\nContent-Length: 2\r\n\r\n{}");
                    s->disconnectFromHost();
                });
            }
        });
    }
};

const char* kReport = R"(PhotoEditorPlus crash report
============================
Program: Editor
Version: 0.1.200
System:  Windows 11 Version 24H2 (x86_64), Qt 6.8.3
Time:    2026-12-28 20:15:01
Problem: The program crashed - Access violation (the program used memory it should not have) (code 0xC0000005)
Where:   PhotoEditorPlus.exe+0x1234
Detail:  writing address 0x0
Thread:  4711 (main)

Call stack (module + offset; the .dmp file has the full detail):
  #00 PhotoEditorPlus.exe+0x1234
  #01 Qt6Core.dll+0x20  (QObject::event+0x10)

Program files in the call stack:
  PhotoEditorPlus.exe  base 0x7ff600000000 size 0x5f2000 code 65f0c1a25f2000 debug 9c2a902b-6fdf-40ad-8308-588a41d572a0-1 PhotoEditorPlus.pdb
  Qt6Core.dll  base 0x7ff700000000 size 0x9000 code 5ab380779000

Recent commands and messages (oldest first):
  2026-12-28 20:14:01.123  did  Open: Marguerite wedding.psd
  2026-12-28 20:14:02.123  did  Open: Marguerite.secretplan
  2026-12-28 20:14:03.123  did  Auto-save: Marguerite wedding.psd
  2026-12-28 20:14:04.123  did  Menu: File/Open Recent/Marguerite wedding.psd
  2026-12-28 20:14:05.123  did  Menu: Window/Workspace/Marguerite's desk
  2026-12-28 20:14:06.123  did  Menu: Filter/Blur/Gaussian Blur…
  2026-12-28 20:14:07.123  did  Script: Marguerite.jsx
  2026-12-28 20:14:08.123  did  Plug-in process ended: File "C:\Users\Marguerite\x.py", line 3
  2026-12-28 20:14:09.123  warning  QImage: cannot open C:\Users\Marguerite\My Pictures\cat.png
  2026-12-28 20:14:10.123  warning  cannot read Marguerite and me.png
  2026-12-28 20:14:11.123  warning  can't find "Marguerite" or 'Marguerite' or marguerite@example.com
  2026-12-28 20:14:12.123  warning  saving /home/Marguerite/a b c
  2026-12-28 20:14:13.123  did  AI job generate (flux2-klein-4b)
  2026-12-28 20:14:14.123  warning  qt.text.font.db: no fonts
  2026-12-28 20:14:15.123  did  Something new: Marguerite
Marguerite was here

A .dmp file with the same name was saved next to this report (if it could be written).
)";

void texts()
{
    const QString shown = CrashSend::shareable(kReport);
    CHECK(!shown.contains("Marguerite", Qt::CaseInsensitive));
    for (const char* keep : {"Open: a .psd file", "Open: a file", "Menu: File/Open Recent\n", "Gaussian Blur", "AI job generate (flux2-klein-4b)", "qt.text.font.db: no fonts",
                             "QImage: cannot open (path)", "#01 Qt6Core.dll+0x20  (QObject::event+0x10)", "Version: 0.1.200", "Something new\n", "Access violation"})
        CHECK(shown.contains(keep));
    CHECK(CrashSend::shareable(shown.toUtf8()).contains("PhotoEditorPlus.exe+0x1234"));
    // The person's own name on this PC.
    const QString me = QDir::home().dirName();
    if (me.size() >= 2)
        CHECK(!CrashSend::shareable("Problem: hello " + me + " there\n").contains(me));

    const QJsonObject e = QJsonDocument::fromJson(CrashSend::event(shown, "I pressed blur", QByteArray(32, 'a'))).object();
    const QJsonObject x = e["exception"]["values"][0].toObject();
    CHECK(x["type"].toString() == "Access violation");
    const QJsonArray frames = x["stacktrace"]["frames"].toArray();
    CHECK(frames.size() == 2 && frames[1]["instruction_addr"].toString() == "0x7ff600001234" && frames[1]["in_app"].toBool());
    CHECK(frames[0]["function"].toString() == "QObject::event");
    const QJsonArray images = e["debug_meta"]["images"].toArray();
    CHECK(images.size() == 1 && images[0]["debug_id"].toString() == "9c2a902b-6fdf-40ad-8308-588a41d572a0-1" && images[0]["image_size"].toInt() == 0x5f2000);
    CHECK(e["release"].toString() == "photoeditorplus@0.1.200" && e["breadcrumbs"]["values"].toArray().size() == 15);
    CHECK(!e.contains("user") && !e.contains("server_name"));
}

// A real crash in a program of its own, as the helper writes it (no memory file) and as the editor does.
void crashes()
{
    for (const char* prefix : {"helper", "crash"}) {
        QTemporaryDir dir;
        QProcess p;
        p.start(QCoreApplication::applicationFilePath(), {"--crash-now", dir.path(), prefix});
        CHECK(p.waitForFinished(60000));
        const QStringList files = QDir(dir.path()).entryList(QDir::Files);
        const QStringList texts = files.filter(".txt");
        CHECK(texts.size() == 1 && texts.first().startsWith(prefix));
        if (texts.isEmpty())
            continue;
        QFile f(dir.filePath(texts.first()));
        CHECK(f.open(QIODevice::ReadOnly));
        const QString raw = QString::fromUtf8(f.readAll()), shown = CrashSend::shareable(raw);
        CHECK(shown.contains("Call stack:") && shown.contains("#02") && shown.contains("AI job generate (test)"));
#ifdef Q_OS_WIN
        CHECK(files.filter(".dmp").size() == (QByteArray(prefix) == "crash" ? 1 : 0));
        CHECK(shown.contains("Access violation") && shown.contains("Detail:  writing address 0x0"));
        // The first line is where it happened, not the crash handler: the same place as "Where".
        const QString where = shown.section("Where:   ", 1).section('\n', 0, 0);
        CHECK(!where.isEmpty() && shown.contains("  #00 " + where));
        CHECK(shown.contains("Program files in the call stack:") && shown.contains(" debug "));
        const QJsonObject e = QJsonDocument::fromJson(CrashSend::event(shown, {}, QByteArray(32, 'a'))).object();
        CHECK(!e["debug_meta"]["images"].toArray().isEmpty());
#endif
        if (failures)
            QTextStream(stdout) << raw << "\n---\n" << shown << "\n";
    }
}

void window()
{
    Inbox inbox;
    qputenv("PEP_CRASH_INBOX", "http://key123@127.0.0.1:" + QByteArray::number(inbox.serverPort()) + "/42");
    QTemporaryDir dir;
    QStringList files;
    for (const char* name : {"crash-20261228-201501.txt", "helper-20261228-201400.txt"}) {
        QFile f(dir.filePath(name));
        CHECK(f.open(QIODevice::WriteOnly));
        f.write(kReport);
        files << f.fileName();
    }
    CrashReportDialog d(files, "PhotoEditorPlus closed unexpectedly last time", true);
    d.show();
    auto* text = d.findChild<QPlainTextEdit*>("crashText");
    auto* send = d.findChild<QPushButton*>("crashSend");
    auto* state = d.findChild<QLabel*>("crashState");
    CHECK(text->isReadOnly() && text->toPlainText().contains("Gaussian") && d.findChild<QComboBox*>("crashWhich")->count() == 2);
    CHECK(!send->isDefault() && !send->autoDefault());
    if (const QString shots = qEnvironmentVariable("PEP_CRASH_SHOTS"); !shots.isEmpty())
        d.grab().save(shots + "/crash-report.png");
    d.findChild<QPlainTextEdit*>("crashComment")->setPlainText("I blurred a photo");
    waitFor([] { return false; }, 300);
    CHECK(inbox.got.isEmpty()); // nothing before the button
    inbox.status = 429;
    send->click();
    CHECK(waitFor([&] { return state->text().contains("no more reports"); }) && send->isEnabled());
    inbox.status = 200;
    send->click();
    CHECK(waitFor([&] { return state->text().startsWith("Sent."); }) && !send->isEnabled());
    CHECK(inbox.got.size() == 2);
    const QByteArray r = inbox.got.value(1);
    CHECK(r.startsWith("POST /api/42/envelope/ ") && r.contains("sentry_key=key123") && r.contains("I blurred a photo"));
    CHECK(r.contains(text->toPlainText().toUtf8()) && !r.contains("Marguerite"));
    // Each part says how long it is: walk through them as the receiver does.
    QByteArray body = r.mid(r.indexOf("\r\n\r\n") + 4);
    body = body.mid(body.indexOf('\n') + 1);
    int parts = 0;
    while (!body.isEmpty()) {
        const int nl = int(body.indexOf('\n'));
        const int len = QJsonDocument::fromJson(body.left(nl)).object()["length"].toInt(-1);
        CHECK(len > 0 && body.size() > nl + 1 + len && body[nl + 1 + len] == '\n');
        if (len <= 0)
            break;
        body = body.mid(nl + 2 + len);
        ++parts;
    }
    CHECK(parts == 2);
    inbox.close();
    d.findChild<QComboBox*>("crashWhich")->setCurrentIndex(1);
    CHECK(send->isEnabled());
    send->click();
    CHECK(waitFor([&] { return state->text().contains("could not be reached"); }, 25000));
    qunsetenv("PEP_CRASH_INBOX");
}
} // namespace

// The copy that crashes.
int runCrashNow(const QString& folder, const QString& prefix)
{
    CrashHandler::install({folder, prefix, prefix == "helper" ? "AI helper" : "Editor", prefix != "helper"});
    CrashHandler::push("2026-12-28 20:14:13.123  did  AI job generate (test)");
    volatile int* p = nullptr;
    *p = 1;
    return 0;
}

int runCrashChecks()
{
    failures = 0;
    texts();
    crashes();
    window();
    QTextStream(stdout) << "CrashChecks: " << (failures ? "FAILED" : "passed") << "\n";
    return failures;
}
