#pragma once

#include "PhotoLibrary.h"

#include <QAbstractListModel>
#include <QCache>
#include <QSet>
#include <QSortFilterProxyModel>
#include <QWidget>

#include <atomic>
#include <memory>

class QComboBox;
class QCheckBox;
class QFileSystemModel;
class QFileSystemWatcher;
class QLabel;
class QLineEdit;
class QListView;
class QListWidget;
class QSlider;
class QSplitter;
class QThreadPool;
class QTimer;
class QToolButton;
class QTreeView;

// The files of a folder (and the folders in it, when asked for).
class PhotoModel : public QAbstractListModel
{
    Q_OBJECT
public:
    struct Item {
        QString path, name;
        qint64 bytes = 0;
        QDateTime changed;
        PhotoLibrary::Mark mark;
        bool marked = false;            // the person's own mark, not the file's
        PhotoLibrary::Facts facts;
        QByteArray key;                 // for Search by Content (PhotoSearch)
        float match = 0;                // how well it shows what was typed
    };
    enum { PathRole = Qt::UserRole + 1 };
    explicit PhotoModel(QObject* parent = nullptr);
    ~PhotoModel() override;

    void setFolder(const QString& folder, bool deep);
    QString folder() const { return m_folder; }
    int rowCount(const QModelIndex& = {}) const override { return int(m_items.size()); }
    QVariant data(const QModelIndex& i, int role) const override;
    Qt::ItemFlags flags(const QModelIndex& i) const override;
    QMimeData* mimeData(const QModelIndexList& l) const override;
    QStringList mimeTypes() const override { return {"text/uri-list"}; }
    const Item& item(int row) const { return m_items[size_t(row)]; }
    int rowOf(const QString& path) const { return m_rows.value(path, -1); }
    // Null while it is being made (thumbnailReady tells when).
    QPixmap thumbnail(int row, bool* hopeless = nullptr) const;
    bool isReading() const { return m_reading; }
    void removeRowsOf(const QStringList& paths);
    bool setMatches(const std::vector<float>& matches); // one for each row; true when any changed

signals:
    void listed();                      // the folder has been read
    void factsRead();

private:
    void applyMarks(const QStringList& paths);
    void startFacts();
    std::vector<Item> m_items;
    QHash<QString, int> m_rows;
    QString m_folder;
    bool m_reading = false;
    std::shared_ptr<std::atomic<int>> m_round; // work for an older folder stops when this moves on
    QThreadPool *m_pool, *m_lookPool;
    mutable QCache<QString, QPixmap> m_thumbs;
    mutable QSet<QString> m_wanted, m_hopeless;
};

class PhotoFilter : public QSortFilterProxyModel
{
    Q_OBJECT
public:
    enum Sort { Name, Taken, Changed, Size, Stars, Kind, Match };
    explicit PhotoFilter(QObject* parent = nullptr) : QSortFilterProxyModel(parent) {}
    QString text;
    int stars = 0;          // at least
    int label = -1;         // -1 any
    int flag = 2;           // 2 any but rejected are shown too, 1 picks, 0 without a flag, -1 rejected
    int kind = 0;           // 0 all, 1 camera RAW, 2 JPEG/HEIC, 3 layered (PSD, XCF, Krita...)
    Sort sort = Name;
    void refresh(bool down);
    bool fitsWords(const PhotoModel::Item& i) const; // the text is in its name, notes, camera or label

protected:
    bool filterAcceptsRow(int row, const QModelIndex&) const override;
    bool lessThan(const QModelIndex& a, const QModelIndex& b) const override;
};

// File > Browse Photos: folders on the left, thumbnails in the middle, the chosen photo on the right.
class PhotoBrowser : public QWidget
{
    Q_OBJECT
public:
    explicit PhotoBrowser(QWidget* parent = nullptr);
    void showFolder(const QString& folder);
    QStringList selected() const;
    void setMark(int stars, int label, int flag); // -1 / -1 / 9 = leave as it is

signals:
    void openRequested(const QStringList& paths);
    void cameraRawRequested(const QStringList& paths);
    void sortRequested(const QStringList& paths);
    void groupRequested(const QStringList& paths);
    void stackRequested(const QStringList& paths);
    void contentPackRequested();        // the model for Search by Content is wanted

protected:
    bool eventFilter(QObject* o, QEvent* e) override;
    void closeEvent(QCloseEvent* e) override;
    void showEvent(QShowEvent* e) override;
    void hideEvent(QHideEvent* e) override;
    void changeEvent(QEvent* e) override;

private:
    friend class StudioChecks;
    void refilter();
    // Search by Content: photos that show what was typed are found too (PhotoSearch.h).
    static bool looksAtPhotos();        // the person's switch for it
    void contentSetup();                // after the model was installed or removed, or the switch was used
    void contentPrepare();              // the photos of this folder
    void contentPace();
    bool contentSearch() const;         // what is typed is looked for in the pictures too
    void applyMatches(bool onlyNew = false); // onlyNew: leaves the list alone when nothing more was found
    void count();
    void showInfo();
    void contextMenu(const QPoint& global);
    void bigView(bool on);
    void step(int by);
    void renameSelected();
    void trashSelected();
    void transfer(bool move);
    void places();

    PhotoModel* m_model;
    PhotoFilter* m_filter;
    QListWidget* m_places;
    QFileSystemModel* m_dirs = nullptr;
    QTreeView* m_tree;
    QListView* m_view;
    QLineEdit* m_search;
    QCheckBox* m_deep;
    QComboBox *m_stars, *m_label, *m_flag, *m_kind, *m_sort;
    QSlider* m_size;
    QLabel *m_preview, *m_info, *m_state, *m_path;
    QToolButton* m_getContent;
    QTimer* m_matchTimer;
    bool m_content = false;
    int m_sortBefore = -1;              // the order to go back to after a search by content
    QLabel* m_big = nullptr;
    QSplitter* m_split;
    QTimer *m_infoTimer, *m_refilter;
    QFileSystemWatcher* m_watcher;
    bool m_down = false;
    QString m_shownInfo;
};
