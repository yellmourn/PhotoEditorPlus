#pragma once

#include <QHash>
#include <QImage>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>

#include <functional>
#include <vector>

class Document;

// Time-lapse of a painting: while a document is being recorded, a small picture of it is kept after every step
// (AppLocalData/TimeLapse/<id>/000001.jpg ...). The id stays with the document, so a recording goes on after the file
// was closed and opened again.
class TimeLapse : public QObject
{
    Q_OBJECT
public:
    static TimeLapse& instance();

    bool recording(const Document* d) const;
    void start(Document* d);
    void stop(Document* d);
    void resume(Document* d);            // a file was opened: goes on when it was being recorded
    void discard(Document* d);           // stops and deletes the pictures
    static QStringList frames(const Document* d); // files, in order
    static QString folder(const Document* d);     // empty = never recorded
    void finish();                       // waits until everything is written

    struct Options {
        double seconds = 30;             // the whole film, without the pause at the end
        double hold = 2;                 // how long the finished picture stays
        double fps = 30;
        int side = 1280;                 // longer side
        QString format = "h264";         // a VideoFFmpeg codec, "mp4" (Windows' own) or "gif"
    };
    // Which picture each frame of the film shows.
    static std::vector<int> plan(int pictures, const Options& o);
    static QSize filmSize(const QStringList& files, int side);
    static QImage filmFrame(const QString& file, const QSize& size);
    static bool save(const QStringList& files, const QString& path, const Options& o, const std::function<bool(int percent)>& progress,
                     QString* why);

    static constexpr int kSide = 1920;   // kept pictures
    static constexpr int kMost = 6000;   // then every other one goes

signals:
    void changed();                      // recording began or ended

private:
    TimeLapse();
    void watch(Document* d);
    void capture(Document* d);
    struct State {
        bool waiting = false;
        qint64 last = 0;                 // key of the picture that was kept last
        int number = 0;
    };
    QHash<const Document*, State> m_on;
};
