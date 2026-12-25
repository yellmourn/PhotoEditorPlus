#pragma once

#include <QDateTime>
#include <QImage>
#include <QObject>
#include <QSize>
#include <QString>
#include <QStringList>

#include <vector>

class Document;

// Version history: every time a file is saved over, a copy of it is kept on this PC, so File > Version History
// can bring back any earlier save, also after the file was closed, changed by another program or deleted.
// Copies live in AppLocalData/Versions (one folder per file); older ones are thinned out and the whole
// collection stays below the size chosen in Preferences > File Handling.
class Versions : public QObject
{
    Q_OBJECT
public:
    struct Version {
        QString id;         // names the files of this version
        QString file;       // the copy itself (full path)
        QDateTime when;
        qint64 bytes = 0;
        QSize size;         // of the picture, in pixels
        int layers = 0;
        QString note;       // the person's own name for it
        bool keep = false;  // never thinned out
        qint64 source = 0;  // when the original was last written (ms), to recognise it again
        bool found = false; // the file as it was before the first save made here
    };

    static Versions* instance();
    static QString folder();

    // Around every save over `path`: the first keeps what is on disk when it isn't known yet (an original, or
    // something another program wrote), the second adds the new state. Copying happens in the background.
    // False: the copy of the old file could not be written (no room), so saving now would leave no way back.
    bool beforeSave(const QString& path);
    void afterSave(const Document* doc, const QString& path);
    void waitForCopies(); // before quitting, and in checks

    std::vector<Version> list(const QString& path) const; // newest first
    QStringList files() const;                            // every file that has versions, last saved first
    QImage preview(const Version& v) const;
    void setNote(const QString& path, const QString& id, const QString& note);
    void setKeep(const QString& path, const QString& id, bool keep);
    void remove(const QString& path, const QString& id);
    void removeAll(const QString& path);
    void removeEverything();
    qint64 totalBytes() const;

    // Which of the versions (newest first) to let go: everything of the last day stays, then one per day, after
    // two months one per week, at most `most` in all.
    static QStringList thinned(const std::vector<Version>& v, const QDateTime& now, int most);

signals:
    void changed(const QString& path);

private:
    Versions();
    struct Store;
    bool add(const QString& path, const QImage& preview, const QSize& size, int layers, bool found);
    void tidy(const QString& path);
    class QThreadPool* m_pool;
};
