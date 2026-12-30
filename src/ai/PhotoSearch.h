// Search by Content in Browse Photos: finds photos by what they show ("dog on a beach"), offline. Every photo is looked at
// once, in the background; what the AI made of it (a row of numbers, no picture and no name) is kept in a file of our own.
#pragma once

#include <QByteArray>
#include <QHash>
#include <QImage>
#include <QObject>
#include <QSet>
#include <QString>
#include <QThreadPool>

#include <vector>

class PhotoSearch : public QObject
{
    Q_OBJECT
public:
    struct Photo {
        QString path;
        QByteArray key; // keyOf()
    };
    static PhotoSearch& get();
    static bool available(); // the helper and the model are installed

    // Another one when the photo was changed, the same when only its folder was moved.
    static QByteArray keyOf(const QString& name, qint64 bytes, qint64 changedMs);

    enum Pace { Stopped, Gentle, Full }; // Gentle: the person is working in another window
    void setPace(Pace p);
    void prepare(const std::vector<Photo>& photos); // these, instead of the ones asked for before
    int left() const { return int(m_queue.size()) - m_at; }  // still to be looked at
    QString problem() const { return m_problem; }

    void find(const QString& text);     // found() comes when the scores for it are ready
    bool isReady(const QString& text) const { return m_words.contains(plain(text)); }
    // How well each photo fits: 0 = not at all, or not looked at yet.
    std::vector<float> scores(const QString& text, const std::vector<QByteArray>& keys) const;

    void setFile(const QString& file);  // for checks
    int known() const { return int(m_index.size()); }

signals:
    void progressed();
    void found();

private:
    PhotoSearch();
    static QString plain(const QString& text) { return text.simplified().toLower(); }
    void next();
    void later(int ms);
    void sendWords();
    bool keep(const std::vector<Photo>& photos, const QJsonArray& vectors);
    void load();
    bool startFile(int size);

    QString m_file, m_model;
    int m_size = 0;                     // bytes in a row
    QHash<QByteArray, int> m_index;     // key -> row
    QByteArray m_rows;
    std::vector<float> m_lengths;

    std::vector<Photo> m_queue;
    int m_at = 0;
    QSet<QByteArray> m_hopeless;        // no picture could be made of these
    Pace m_pace = Stopped;
    bool m_working = false, m_waiting = false;
    int m_failed = 0;
    QString m_problem;
    QThreadPool m_pool;

    QHash<QString, QByteArray> m_words; // what was typed since the start, never written to disk
    QString m_wanted;
    bool m_asking = false;
};
