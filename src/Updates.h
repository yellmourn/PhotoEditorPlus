#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QUrl>

class QFile;
class QNetworkAccessManager;
class QNetworkReply;

// New versions: asks the public release page on GitHub once a day (Preferences > General), downloads the
// installer, checks it and hands it to the person. Nothing about the person or the PC is sent.
class Updates : public QObject
{
    Q_OBJECT
public:
    struct Release {
        QString version, notes;
        QUrl page, file;
        QString fileName;
        qint64 size = 0;
        QByteArray sha256;          // hex, lower case
        bool isValid() const { return !version.isEmpty(); }
    };
    enum State { Idle, Checking, Current, Available, Downloading, Ready, Failed };

    static Updates& get();
    static int compare(const QString& a, const QString& b);        // "0.1.9" < "0.1.10"
    static Release parse(const QByteArray& json);                  // GitHub's description of a release
    static bool installed();                                       // false = the portable copy

    void checkDaily();                                             // at start; quiet, at most once a day
    void check();
    void download();
    void cancel();
    void skip();                                                   // don't mention this version again
    bool startInstaller();                                         // call when the program is about to close
    State state() const { return m_state; }
    const Release& release() const { return m_release; }
    QString problem() const { return m_problem; }
    double progress() const { return m_progress; }

    // For checks: another place to ask, and another version to be.
    void setSource(const QUrl& url, const QString& version, const QString& folder);
    QString installer() const { return m_path; }

signals:
    void changed();

private:
    Updates();
    void set(State s, const QString& problem = {});
    void finishDownload();

    QNetworkAccessManager* m_net;
    QNetworkReply* m_reply = nullptr;
    QFile* m_file = nullptr;
    QUrl m_source;
    QString m_version, m_folder, m_path, m_problem;
    bool m_test = false, m_quiet = false;
    State m_state = Idle;
    Release m_release;
    double m_progress = 0;
};
