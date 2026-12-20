#pragma once

#include <QObject>
#include <QPointer>
#include <functional>
#include <map>

class Document;
class QTimer;
class QWidget;

// Auto-save of recovery information (Preferences > File Handling: "Automatically save recovery
// information every N minutes"). Changed, unsaved documents are written in the background as PSD
// files to the AutoRecover folder. Saving or closing a document removes its recovery copy; after a
// crash or power loss, the next start offers to open the copies.
class AutoSave : public QObject
{
    Q_OBJECT
public:
    explicit AutoSave(QObject* parent = nullptr);
    static QString folder();

    void watch(Document* doc);     // start tracking an open document
    void forget(Document* doc);    // closed: remove its recovery copy
    void saveNow();                // write every changed document now (Help/test)
    void cleanupOnExit();          // normal quit: nothing to recover
    // Recovery copies left by a run that ended unexpectedly (not by another running copy of the app).
    static QStringList pendingRecoveries();
    // Asks the user, then hands each recovered document to `open`.
    static void offerRecovery(QWidget* parent, const std::function<void(Document*)>& open);
    int savesInFlight() const { return m_inFlight; }

signals:
    void saved(const QString& name);

private:
    struct Entry {
        QPointer<Document> doc;
        QString id;
        qint64 lastChange = 0;
        qint64 lastSave = 0;
        bool writing = false;
        bool hasFile = false;
    };
    void tick();
    void write(Entry& e);
    void removeFiles(const QString& id);

    QTimer* m_timer = nullptr;
    std::map<Document*, Entry> m_entries;
    int m_inFlight = 0;
};
