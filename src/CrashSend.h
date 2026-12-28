#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>

class QNetworkAccessManager;
class QNetworkReply;

// Sending a crash report, only after the person has seen the text and pressed Send (dialogs/CrashReportDialog).
// `shareable` turns the report on the disk into what may leave the PC: lines it knows, without names of files, folders and
// people. `event` is made from that text and nothing else, so what is shown is what is sent.
namespace CrashSend {

QString shareable(const QString& report);
QByteArray event(const QString& shown, const QString& comment, const QByteArray& id); // JSON as Sentry wants it
QByteArray envelope(const QString& shown, const QString& comment, const QByteArray& id);
bool available();                   // there is an inbox to send to

// One report on its way.
class Sender : public QObject
{
    Q_OBJECT
public:
    explicit Sender(QObject* parent = nullptr);
    void send(const QString& shown, const QString& comment);
    bool busy() const { return m_reply; }

signals:
    void finished(bool ok, const QString& text); // the report's number, or what went wrong

private:
    QNetworkAccessManager* m_net;
    QNetworkReply* m_reply = nullptr;
};

} // namespace CrashSend
