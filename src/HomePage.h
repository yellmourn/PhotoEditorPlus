#pragma once

#include <QDateTime>
#include <QHash>
#include <QImage>
#include <QWidget>

class QComboBox;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QPushButton;
class QToolButton;

// The start screen: New file / Open on the left, and a grid (or list) of recent
// files with thumbnails that can be sorted and filtered.
class HomePage : public QWidget
{
    Q_OBJECT
public:
    explicit HomePage(QWidget* parent = nullptr);

    // paths newest first; times = when each was last opened (may be missing)
    void setRecentFiles(const QStringList& paths, const QHash<QString, QDateTime>& times);
    void setHasDocuments(bool has);
    void setUpdate(const QString& text); // a button in the top band; empty = none

signals:
    void newFileRequested();
    void templatesRequested();
    void openRequested();
    void cloudRequested();
    void browseRequested();
    void lessonsRequested();
    void updateRequested();
    void openFileRequested(const QString& path);
    void backRequested();
    void clearRecentRequested();
    void removeRecentRequested(const QString& path); // only from the list, never the file
    void versionsRequested(const QString& path);

protected:
    bool eventFilter(QObject* o, QEvent* e) override;

private:
    friend class StudioChecks;
    void showRemove(QListWidgetItem* item);
    struct Entry {
        QString path;
        QString name;
        QDateTime opened;
        qint64 size = 0;
    };
    void rebuild();
    void loadThumbnails();
    static QImage makeThumbnail(const QString& path, int box);
    static QString relativeTime(const QDateTime& t);

    QPushButton* m_back = nullptr;
    QPushButton* m_update = nullptr;
    QPushButton* m_clearAll = nullptr;
    QToolButton* m_remove = nullptr;        // the × on the file under the pointer
    QListWidgetItem* m_removeItem = nullptr;
    QComboBox* m_sort = nullptr;
    QToolButton* m_order = nullptr;
    QToolButton* m_listMode = nullptr;
    QToolButton* m_gridMode = nullptr;
    QLineEdit* m_filter = nullptr;
    QListWidget* m_list = nullptr;
    QWidget* m_empty = nullptr;
    QVector<Entry> m_entries;
    QHash<QString, QImage> m_thumbs; // cache for this session
    bool m_descending = true;
};
