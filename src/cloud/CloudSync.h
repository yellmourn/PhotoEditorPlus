// Files opened from or saved to cloud storage. Each has a working copy on this PC that the editor opens and saves
// like any other file; saving it sends the new version up in the background. A copy that couldn't be sent stays
// marked and is tried again (also after a restart), and a newer version in the cloud is never overwritten unasked.
#pragma once

#include "cloud/CloudService.h"

#include <QHash>
#include <QStringList>

class QTimer;

class CloudSync : public QObject
{
    Q_OBJECT
public:
    using Trail = QVector<CloudService::Place>; // the folders leading to a file, outermost first

    struct Link {
        QString service, accountId, itemId, rev, parentId, name;
        Trail trail;
        bool pending = false;   // saved here, not sent yet
        qint64 lastUsed = 0;    // seconds since 1970
    };

    static CloudSync* instance();

    bool isLinked(const QString& path) const { return m_links.contains(key(path)); }
    Link link(const QString& path) const { return m_links.value(key(path)); }
    QString label(const QString& path) const; // "Dropbox / Photos / cat.psd"
    static QString safeName(const QString& name); // usable as a Windows file name

    // Downloads the file (unless the copy here is current or has unsent changes) and gives the working copy's path.
    void open(CloudService* s, const CloudItem& item, const Trail& trail, CloudJobPtr job, CloudService::Progress progress,
              std::function<void(const QString& path, const QString& error)> cb);
    // Gets the newest version of a working copy opened again later. No error when offline: `note` says so.
    void refresh(const QString& path, CloudJobPtr job, std::function<void(const QString& note)> cb);

    // Saving something new: write the file to newPath(), then call added().
    QString newPath(const QString& name) const;
    void added(const QString& path, CloudService* s, const CloudService::Target& target, const Trail& trail);

    void saved(const QString& path); // the editor saved a working copy (other files are ignored)
    enum class Choice { Overwrite, KeepBoth, Later };
    void resolve(const QString& path, Choice c); // answer to conflict()

    bool busy() const { return !m_active.isEmpty(); }
    QStringList pending() const;
    void sendPending();   // tries the unsent ones again
    void cleanUp(int days); // drops working copies that were sent and not used for so long
    QString folder() const { return m_dir; }

    // Files open in the editor are never replaced by a newer version underneath it.
    void setInUse(std::function<bool(const QString& path)> f) { m_inUse = std::move(f); }

    void reload(const QString& dir); // tests

signals:
    void progress(const QString& path, int percent);
    void sent(const QString& path);
    void failed(const QString& path, const QString& error);
    void conflict(const QString& path, bool deletedThere);
    void idle(); // nothing left on its way

private:
    explicit CloudSync(QObject* parent);
    static QString key(const QString& path);
    void load();
    void store();
    void run(const QString& k);
    void transfer(const QString& k);
    void done(const QString& k);

    QString m_dir;
    QHash<QString, Link> m_links;
    QHash<QString, CloudJobPtr> m_active;
    QStringList m_again;   // saved once more while on their way
    QStringList m_asking;  // waiting for an answer to conflict()
    QHash<QString, QString> m_seen; // the version found in the cloud when asking (empty = deleted there)
    std::function<bool(const QString&)> m_inUse;
    QTimer* m_retry;
};
