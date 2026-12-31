#include "dialogs/PhotoBrowser.h"

#include "ExtraFormats.h"
#include "PsdFormat.h"
#include "ai/AiCatalog.h"
#include "ai/PhotoSearch.h"
#include "formats/LayeredFiles.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QRegularExpression>
#include <QScrollBar>
#include <QThread>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QCloseEvent>
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QDirIterator>
#include <QFileDialog>
#include <QFileInfo>
#include <QFileSystemModel>
#include <QFileSystemWatcher>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QPainter>
#include <QPointer>
#include <QProcess>
#include <QPushButton>
#include <QSettings>
#include <QSlider>
#include <QSplitter>
#include <QStandardPaths>
#include <QStyledItemDelegate>
#include <QThreadPool>
#include <QTimer>
#include <QToolButton>
#include <QTreeView>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <cmath>

using PhotoLibrary::Mark;
using PhotoLibrary::Marks;

namespace {
const QColor kLabels[6] = {QColor(), QColor(214, 70, 70), QColor(226, 184, 60), QColor(90, 170, 90), QColor(80, 130, 220), QColor(150, 100, 200)};
constexpr int kThumb = 320;

// "photo 2" before "photo 10"
int natural(const QString& a, const QString& b)
{
    int i = 0, j = 0;
    while (i < a.size() && j < b.size()) {
        if (a[i].isDigit() && b[j].isDigit()) {
            while (i < a.size() && a[i] == '0')
                ++i;
            while (j < b.size() && b[j] == '0')
                ++j;
            int x = i, y = j;
            while (x < a.size() && a[x].isDigit())
                ++x;
            while (y < b.size() && b[y].isDigit())
                ++y;
            if (x - i != y - j)
                return x - i < y - j ? -1 : 1;
            for (; i < x; ++i, ++j)
                if (a[i] != b[j])
                    return a[i] < b[j] ? -1 : 1;
            continue;
        }
        const QChar p = a[i++].toLower(), q = b[j++].toLower();
        if (p != q)
            return QString::localeAwareCompare(QString(p), QString(q)) < 0 ? -1 : 1;
    }
    return a.size() - i < b.size() - j ? -1 : a.size() - i > b.size() - j ? 1 : a.compare(b);
}

void drawStars(QPainter& p, const QRectF& r, int stars, const QColor& on, const QColor& off)
{
    const double s = r.height();
    p.setPen(Qt::NoPen);
    for (int i = 0; i < 5; ++i) {
        const QPointF c(r.left() + s * (i + 0.5) * 1.12, r.center().y());
        QPolygonF star;
        for (int k = 0; k < 10; ++k) {
            const double a = k * 0.6283185307 - 1.5707963268, d = k % 2 ? s * 0.2 : s * 0.48;
            star << c + QPointF(std::cos(a) * d, std::sin(a) * d);
        }
        p.setBrush(i < stars ? on : off);
        p.drawPolygon(star);
    }
}

class ThumbDelegate : public QStyledItemDelegate
{
public:
    ThumbDelegate(PhotoModel* m, PhotoFilter* f, QObject* parent) : QStyledItemDelegate(parent), m_model(m), m_filter(f) {}
    int size = 180;
    QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex&) const override { return {size + 16, size + 52}; }
    static QRectF starRect(const QRect& cell) { return {double(cell.center().x()) - 38, double(cell.bottom()) - 21, 78, 14}; }
    void paint(QPainter* p, const QStyleOptionViewItem& o, const QModelIndex& i) const override
    {
        const PhotoModel::Item& it = m_model->item(m_filter->mapToSource(i).row());
        const bool picked = o.state & QStyle::State_Selected, over = o.state & QStyle::State_MouseOver;
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        p->setRenderHint(QPainter::SmoothPixmapTransform);
        const QRectF cell = QRectF(o.rect).adjusted(3, 3, -3, -3);
        p->setPen(picked ? QPen(QColor("#1473e6"), 2) : QPen(Qt::NoPen));
        p->setBrush(picked ? QColor(62, 74, 92) : over ? QColor(58, 58, 58) : QColor(46, 46, 46));
        p->drawRoundedRect(cell, 4, 4);
        const QRectF box(cell.left() + 5, cell.top() + 5, cell.width() - 10, cell.height() - 47);
        bool hopeless = false;
        const QPixmap pm = m_model->thumbnail(m_filter->mapToSource(i).row(), &hopeless);
        if (it.mark.flag < 0)
            p->setOpacity(0.35);
        if (!pm.isNull()) {
            const QSizeF s = QSizeF(pm.size()).scaled(box.size(), Qt::KeepAspectRatio);
            const double k = std::min({1.0, s.width() / pm.width()});
            const QSizeF t = QSizeF(pm.size()) * k;
            p->drawPixmap(QRectF(box.center() - QPointF(t.width() / 2, t.height() / 2), t), pm, QRectF(pm.rect()));
        } else {
            p->setPen(QColor(140, 140, 140));
            p->drawText(box, Qt::AlignCenter, hopeless ? QFileInfo(it.path).suffix().toUpper() : "…");
        }
        p->setOpacity(1);
        QRectF name(cell.left() + 6, cell.bottom() - 40, cell.width() - 12, 18);
        if (it.mark.label) {
            p->setPen(Qt::NoPen);
            p->setBrush(kLabels[it.mark.label]);
            p->drawRoundedRect(name, 3, 3);
        }
        p->setPen(it.mark.label ? Qt::white : QColor(220, 220, 220));
        p->drawText(name.adjusted(3, 0, -3, 0), Qt::AlignCenter, o.fontMetrics.elidedText(it.name, Qt::ElideMiddle, int(name.width()) - 6));
        const QRectF stars = starRect(o.rect);
        if (it.mark.stars || over || picked)
            drawStars(*p, stars, it.mark.stars, QColor(240, 200, 80), QColor(90, 90, 90));
        if (it.mark.flag) {
            p->setPen(it.mark.flag > 0 ? QColor(120, 210, 120) : QColor(230, 90, 90));
            p->drawText(QRectF(cell.left() + 6, stars.top() - 2, 18, 18), Qt::AlignCenter, it.mark.flag > 0 ? "✓" : "✕");
        }
        p->restore();
    }

private:
    PhotoModel* m_model;
    PhotoFilter* m_filter;
};
} // namespace

// ------------------------------------------------------------------ the list

PhotoModel::PhotoModel(QObject* parent) : QAbstractListModel(parent), m_round(std::make_shared<std::atomic<int>>(0))
{
    m_pool = new QThreadPool(this);
    m_pool->setMaxThreadCount(std::clamp(QThread::idealThreadCount() - 1, 1, 6));
    m_lookPool = new QThreadPool(this);
    m_lookPool->setMaxThreadCount(1);
    m_thumbs.setMaxCost(700 << 10); // in KB
    connect(&Marks::get(), &Marks::changed, this, &PhotoModel::applyMarks);
}

PhotoModel::~PhotoModel()
{
    ++*m_round;
    m_pool->clear();
    m_lookPool->clear();
    m_pool->waitForDone();
    m_lookPool->waitForDone();
}

void PhotoModel::setFolder(const QString& folder, bool deep)
{
    const int round = ++*m_round;
    m_pool->clear();
    m_lookPool->clear();
    m_wanted.clear();
    beginResetModel();
    m_items.clear();
    m_rows.clear();
    m_folder = folder;
    m_reading = true;
    endResetModel();
    QPointer<PhotoModel> self(this);
    m_lookPool->start([self, folder, deep, round, now = m_round] {
        QDirIterator it(folder, QDir::Files | QDir::Readable, deep ? QDirIterator::Subdirectories : QDirIterator::NoIteratorFlags);
        std::vector<Item> found;
        while (it.hasNext() && *now == round && found.size() < 100000) {
            it.next();
            const QFileInfo f = it.fileInfo();
            if (!PhotoLibrary::isPhoto(f.filePath()))
                continue;
            Item i;
            i.path = f.absoluteFilePath();
            i.name = f.fileName();
            i.bytes = f.size();
            i.changed = f.lastModified();
            i.key = PhotoSearch::keyOf(i.name, i.bytes, i.changed.toMSecsSinceEpoch());
            found.push_back(i);
        }
        QMetaObject::invokeMethod(qApp, [self, found = std::move(found), round]() mutable {
            if (!self || *self->m_round != round)
                return;
            self->beginResetModel();
            self->m_items = std::move(found);
            self->m_rows.clear();
            for (size_t k = 0; k < self->m_items.size(); ++k) {
                Item& i = self->m_items[k];
                i.mark = Marks::get().of(i.path, &i.marked);
                self->m_rows.insert(i.path, int(k));
            }
            self->m_reading = false;
            self->endResetModel();
            self->startFacts();
            emit self->listed();
        }, Qt::QueuedConnection);
    });
}

// The notes inside the photos (stars, keywords, date taken), a batch at a time.
void PhotoModel::startFacts()
{
    QStringList paths;
    for (const Item& i : m_items)
        if (!ExtraFormats::isRaw(QFileInfo(i.path).suffix()) || QFile::exists(QFileInfo(i.path).absolutePath() + "/" + QFileInfo(i.path).completeBaseName() + ".xmp"))
            paths << i.path;
    const int round = *m_round;
    QPointer<PhotoModel> self(this);
    m_lookPool->start([self, paths, round, now = m_round] {
        std::vector<std::pair<QString, PhotoLibrary::Facts>> batch;
        for (int k = 0; k < paths.size() && *now == round; ++k) {
            batch.push_back({paths[k], PhotoLibrary::facts(paths[k])});
            if (batch.size() < 60 && k + 1 < paths.size())
                continue;
            QMetaObject::invokeMethod(qApp, [self, batch, round] {
                if (!self || *self->m_round != round)
                    return;
                for (const auto& b : batch) {
                    const int r = self->rowOf(b.first);
                    if (r < 0)
                        continue;
                    Item& i = self->m_items[size_t(r)];
                    i.facts = b.second;
                    if (!i.marked)
                        i.mark.stars = b.second.stars;
                }
                if (!self->m_items.empty())
                    emit self->dataChanged(self->index(0), self->index(int(self->m_items.size()) - 1));
                emit self->factsRead();
            }, Qt::QueuedConnection);
            batch.clear();
        }
    });
}

void PhotoModel::applyMarks(const QStringList& paths)
{
    for (const QString& p : paths)
        if (const int r = rowOf(p); r >= 0) {
            Item& i = m_items[size_t(r)];
            i.mark = Marks::get().of(p, &i.marked);
            emit dataChanged(index(r), index(r));
        }
}

void PhotoModel::removeRowsOf(const QStringList& paths)
{
    beginResetModel();
    const QSet<QString> gone(paths.begin(), paths.end());
    m_items.erase(std::remove_if(m_items.begin(), m_items.end(), [&](const Item& i) { return gone.contains(i.path); }), m_items.end());
    m_rows.clear();
    for (size_t k = 0; k < m_items.size(); ++k)
        m_rows.insert(m_items[k].path, int(k));
    endResetModel();
}

bool PhotoModel::setMatches(const std::vector<float>& matches)
{
    bool changed = false;
    for (size_t k = 0; k < m_items.size(); ++k) {
        const float v = k < matches.size() ? matches[k] : 0.f;
        changed |= m_items[k].match != v;
        m_items[k].match = v;
    }
    return changed;
}

QVariant PhotoModel::data(const QModelIndex& i, int role) const
{
    if (!i.isValid())
        return {};
    const Item& it = m_items[size_t(i.row())];
    if (role == Qt::DisplayRole)
        return it.name;
    if (role == PathRole)
        return it.path;
    if (role == Qt::ToolTipRole)
        return QDir::toNativeSeparators(it.path);
    return {};
}

Qt::ItemFlags PhotoModel::flags(const QModelIndex& i) const
{
    return i.isValid() ? Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDragEnabled : Qt::NoItemFlags;
}

QMimeData* PhotoModel::mimeData(const QModelIndexList& l) const
{
    QList<QUrl> urls;
    for (const QModelIndex& i : l)
        urls << QUrl::fromLocalFile(i.data(PathRole).toString());
    auto* m = new QMimeData;
    m->setUrls(urls);
    return m;
}

QPixmap PhotoModel::thumbnail(int row, bool* hopeless) const
{
    const QString path = m_items[size_t(row)].path;
    if (const QPixmap* p = m_thumbs.object(path))
        return *p;
    if (hopeless)
        *hopeless = m_hopeless.contains(path);
    if (m_wanted.contains(path) || m_hopeless.contains(path))
        return {};
    m_wanted.insert(path);
    static int turn = 0; // what was asked for last is on screen now: it goes first
    QPointer<PhotoModel> self(const_cast<PhotoModel*>(this));
    const int round = *m_round;
    m_pool->start([self, path, round, now = m_round] {
        if (*now != round)
            return;
        const QImage img = PhotoLibrary::thumbnail(path, kThumb);
        QMetaObject::invokeMethod(qApp, [self, path, img] {
            if (!self)
                return;
            self->m_wanted.remove(path);
            if (img.isNull())
                self->m_hopeless.insert(path);
            else
                self->m_thumbs.insert(path, new QPixmap(QPixmap::fromImage(img)), std::max(1, int(img.sizeInBytes() >> 10)));
            if (const int r = self->rowOf(path); r >= 0)
                emit self->dataChanged(self->index(r), self->index(r), {Qt::DecorationRole});
        }, Qt::QueuedConnection);
    }, ++turn);
    return {};
}

// ------------------------------------------------------------------ sorting and filtering

void PhotoFilter::refresh(bool down)
{
    invalidate();
    QSortFilterProxyModel::sort(0, down ? Qt::DescendingOrder : Qt::AscendingOrder);
}

bool PhotoFilter::filterAcceptsRow(int row, const QModelIndex&) const
{
    const PhotoModel::Item& i = static_cast<const PhotoModel*>(sourceModel())->item(row);
    if (i.mark.stars < stars || (label >= 0 && i.mark.label != label) || (flag < 2 && i.mark.flag != flag))
        return false;
    if (kind) {
        const QString s = QFileInfo(i.name).suffix().toLower();
        const bool raw = ExtraFormats::isRaw(s), layered = s == "psd" || s == "psb" || s == "xcf" || LayeredFiles::handles(i.name);
        const bool photo = s == "jpg" || s == "jpeg" || s == "heic" || s == "heif" || s == "avif" || s == "jxl";
        if ((kind == 1 && !raw) || (kind == 2 && !photo) || (kind == 3 && !layered))
            return false;
    }
    return i.match > 0 || fitsWords(i);
}

bool PhotoFilter::fitsWords(const PhotoModel::Item& i) const
{
    if (text.trimmed().isEmpty())
        return true;
    const QString all = i.name + " " + i.facts.title + " " + i.facts.words + " " + i.facts.author + " " + i.facts.camera + " " +
                        PhotoLibrary::labelNames().value(i.mark.label ? i.mark.label : -1);
    for (const QString& w : text.split(' ', Qt::SkipEmptyParts))
        if (!all.contains(w, Qt::CaseInsensitive))
            return false;
    return true;
}

bool PhotoFilter::lessThan(const QModelIndex& a, const QModelIndex& b) const
{
    const auto* m = static_cast<const PhotoModel*>(sourceModel());
    const PhotoModel::Item &x = m->item(a.row()), &y = m->item(b.row());
    const auto taken = [](const PhotoModel::Item& i) { return i.facts.taken.isValid() ? i.facts.taken : i.changed; };
    switch (sort) {
    case Taken: if (taken(x) != taken(y)) return taken(x) < taken(y); break;
    case Changed: if (x.changed != y.changed) return x.changed < y.changed; break;
    case Size: if (x.bytes != y.bytes) return x.bytes < y.bytes; break;
    case Stars: if (x.mark.stars != y.mark.stars) return x.mark.stars < y.mark.stars; break;
    case Kind: if (const int c = QFileInfo(x.name).suffix().compare(QFileInfo(y.name).suffix(), Qt::CaseInsensitive)) return c < 0; break;
    case Match: // those with the words in their name or notes first, then the pictures that show it best
        if (const bool p = fitsWords(x), q = fitsWords(y); p != q)
            return p;
        if (x.match != y.match)
            return x.match > y.match;
        break;
    default: break;
    }
    return natural(x.name, y.name) < 0;
}

// ------------------------------------------------------------------ the window

PhotoBrowser::PhotoBrowser(QWidget* parent) : QWidget(parent, Qt::Window)
{
    setWindowTitle("Browse Photos");
    resize(1280, 800);
    QSettings st;
    auto* all = new QVBoxLayout(this);
    all->setContentsMargins(6, 6, 6, 6);

    auto* top = new QHBoxLayout;
    all->addLayout(top);
    auto* up = new QToolButton(this);
    up->setText("↑");
    up->setToolTip("The folder above this one");
    connect(up, &QToolButton::clicked, this, [this] { showFolder(QFileInfo(m_model->folder()).absolutePath()); });
    top->addWidget(up);
    m_path = new QLabel(this);
    m_path->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_path->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    top->addWidget(m_path, 1);
    m_deep = new QCheckBox("Include folders inside", this);
    m_deep->setObjectName("deep");
    m_deep->setToolTip("Also shows and searches the photos in all folders below this one");
    top->addWidget(m_deep);
    m_search = new QLineEdit(this);
    m_search->setObjectName("search");
    m_search->setClearButtonEnabled(true);
    m_search->setFixedWidth(300);
    top->addWidget(m_search);
    m_getContent = new QToolButton(this);
    m_getContent->setText("Search by Content…");
    m_getContent->setToolTip("Find photos by what they show, for example \"dog on a beach\", without keywords. Needs a download of about 360 MB, "
                             "then it works offline");
    connect(m_getContent, &QToolButton::clicked, this, &PhotoBrowser::contentPackRequested);
    top->addWidget(m_getContent);

    auto* second = new QHBoxLayout;
    all->addLayout(second);
    auto combo = [&](const QString& name, const QStringList& items, const QString& tip) {
        second->addWidget(new QLabel(name, this));
        auto* c = new QComboBox(this);
        c->addItems(items);
        c->setToolTip(tip);
        second->addWidget(c);
        second->addSpacing(6);
        return c;
    };
    m_stars = combo("Stars:", {"Any", "★ or more", "★★ or more", "★★★ or more", "★★★★ or more", "★★★★★"}, "Only photos with at least this many stars");
    m_label = combo("Label:", QStringList{"Any"} + PhotoLibrary::labelNames(), "Only photos with this color label");
    m_flag = combo("Show:", {"All", "Picks", "Without a flag", "Rejected"}, "P marks a pick, X rejects a photo");
    m_kind = combo("Kind:", {"All", "Camera RAW", "JPEG and HEIC", "With layers"}, "Only files of this kind");
    second->addStretch();
    m_sort = combo("Sort by:", {"Name", "Date taken", "Date changed", "File size", "Stars", "Kind"}, "Order of the photos");
    m_sort->setObjectName("sort");
    auto* dir = new QToolButton(this);
    dir->setText("↑");
    dir->setToolTip("Turn the order around");
    second->addWidget(dir);
    second->addSpacing(8);
    m_size = new QSlider(Qt::Horizontal, this);
    m_size->setRange(90, 320);
    m_size->setFixedWidth(120);
    m_size->setToolTip("Size of the thumbnails");
    second->addWidget(m_size);

    m_split = new QSplitter(this);
    all->addWidget(m_split, 1);
    auto* left = new QSplitter(Qt::Vertical, m_split);
    m_places = new QListWidget(left);
    m_places->setContextMenuPolicy(Qt::CustomContextMenu);
    m_tree = new QTreeView(left);
    m_tree->setHeaderHidden(true);
    m_model = new PhotoModel(this);
    m_filter = new PhotoFilter(this);
    m_filter->setSourceModel(m_model);
    m_view = new QListView(m_split);
    m_view->setObjectName("photos");
    m_view->setModel(m_filter);
    m_view->setViewMode(QListView::IconMode);
    m_view->setMovement(QListView::Static);
    m_view->setResizeMode(QListView::Adjust);
    m_view->setUniformItemSizes(true);
    m_view->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_view->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_view->setContextMenuPolicy(Qt::CustomContextMenu);
    m_view->setDragEnabled(true);
    m_view->setMouseTracking(true);
    m_view->setLayoutMode(QListView::Batched);
    m_view->setBatchSize(400);
    auto* cells = new ThumbDelegate(m_model, m_filter, this);
    m_view->setItemDelegate(cells);
    m_view->installEventFilter(this);
    m_view->viewport()->installEventFilter(this);

    auto* right = new QWidget(m_split);
    auto* rl = new QVBoxLayout(right);
    rl->setContentsMargins(4, 0, 0, 0);
    m_preview = new QLabel(right);
    m_preview->setMinimumHeight(220);
    m_preview->setAlignment(Qt::AlignCenter);
    rl->addWidget(m_preview);
    m_info = new QLabel(right);
    m_info->setWordWrap(true);
    m_info->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    m_info->setTextInteractionFlags(Qt::TextSelectableByMouse);
    rl->addWidget(m_info, 1);
    m_split->setSizes({220, 780, 280});
    m_split->setStretchFactor(1, 1);

    auto* bottom = new QHBoxLayout;
    all->addLayout(bottom);
    m_state = new QLabel(this);
    bottom->addWidget(m_state, 1);
    auto button = [&](const QString& text, const QString& tip) {
        auto* b = new QPushButton(text, this);
        b->setToolTip(tip);
        b->setFocusPolicy(Qt::NoFocus);
        bottom->addWidget(b);
        return b;
    };
    connect(button("Camera Raw", "Develop the chosen photos together"), &QPushButton::clicked, this, [this] { if (!selected().isEmpty()) emit cameraRawRequested(selected()); });
    connect(button("Open", "Open the chosen photos in the editor (Enter)"), &QPushButton::clicked, this, [this] { if (!selected().isEmpty()) emit openRequested(selected()); });

    m_infoTimer = new QTimer(this);
    m_infoTimer->setSingleShot(true);
    m_infoTimer->setInterval(120);
    connect(m_infoTimer, &QTimer::timeout, this, &PhotoBrowser::showInfo);
    m_refilter = new QTimer(this);
    m_refilter->setSingleShot(true);
    m_refilter->setInterval(150);
    connect(m_refilter, &QTimer::timeout, this, &PhotoBrowser::refilter);
    m_watcher = new QFileSystemWatcher(this);
    auto* again = new QTimer(this);
    again->setSingleShot(true);
    again->setInterval(1500);
    connect(m_watcher, &QFileSystemWatcher::directoryChanged, again, qOverload<>(&QTimer::start));
    connect(again, &QTimer::timeout, this, [this] {
        const QStringList keep = selected();
        const int scroll = m_view->verticalScrollBar()->value();
        connect(m_model, &PhotoModel::listed, this, [this, keep, scroll] {
            for (const QString& p : keep)
                if (const int r = m_model->rowOf(p); r >= 0)
                    m_view->selectionModel()->select(m_filter->mapFromSource(m_model->index(r)), QItemSelectionModel::Select);
            m_view->verticalScrollBar()->setValue(scroll);
        }, Qt::SingleShotConnection);
        m_model->setFolder(m_model->folder(), m_deep->isChecked());
    });

    for (QComboBox* c : {m_stars, m_label, m_flag, m_kind, m_sort})
        connect(c, &QComboBox::activated, this, &PhotoBrowser::refilter);
    connect(m_search, &QLineEdit::textChanged, m_refilter, qOverload<>(&QTimer::start));
    connect(dir, &QToolButton::clicked, this, [this, dir] {
        m_down = !m_down;
        dir->setText(m_down ? "↓" : "↑");
        refilter();
    });
    connect(m_deep, &QCheckBox::toggled, this, [this](bool on) { m_model->setFolder(m_model->folder(), on); });
    connect(m_size, &QSlider::valueChanged, this, [this, cells](int v) {
        cells->size = v;
        m_view->setGridSize(QSize(v + 20, v + 56));
        QSettings().setValue("browser/size", v);
    });
    m_size->setValue(st.value("browser/size", 180).toInt());
    connect(m_model, &PhotoModel::listed, this, [this] {
        contentPrepare();
        refilter();
    });
    // While photos are still being looked at, new finds come in every second.
    m_matchTimer = new QTimer(this);
    m_matchTimer->setSingleShot(true);
    m_matchTimer->setInterval(1000);
    connect(m_matchTimer, &QTimer::timeout, this, [this] {
        if (contentSearch())
            applyMatches(true);
        else
            count();
    });
    connect(&PhotoSearch::get(), &PhotoSearch::progressed, this, [this] {
        if (!m_matchTimer->isActive())
            m_matchTimer->start();
    });
    connect(&PhotoSearch::get(), &PhotoSearch::found, this, [this] {
        if (contentSearch())
            applyMatches();
    });
    connect(m_model, &PhotoModel::factsRead, m_refilter, qOverload<>(&QTimer::start));
    connect(m_model, &QAbstractItemModel::modelReset, this, &PhotoBrowser::count);
    connect(m_view->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this] {
        m_infoTimer->start();
        count();
    });
    connect(m_view->selectionModel(), &QItemSelectionModel::currentChanged, m_infoTimer, qOverload<>(&QTimer::start));
    connect(m_view, &QListView::doubleClicked, this, [this] { if (!selected().isEmpty()) emit openRequested(selected()); });
    connect(m_view, &QWidget::customContextMenuRequested, this, [this](const QPoint& p) { contextMenu(m_view->viewport()->mapToGlobal(p)); });
    connect(m_places, &QListWidget::itemClicked, this, [this](QListWidgetItem* i) { showFolder(i->data(Qt::UserRole).toString()); });
    connect(m_places, &QWidget::customContextMenuRequested, this, [this](const QPoint& p) {
        QListWidgetItem* i = m_places->itemAt(p);
        if (!i || !i->data(Qt::UserRole + 1).toBool())
            return;
        QMenu m(this);
        QAction* remove = m.addAction("Remove From Favorites");
        if (m.exec(m_places->viewport()->mapToGlobal(p)) == remove) {
            QStringList l = QSettings().value("browser/favorites").toStringList();
            l.removeAll(i->data(Qt::UserRole).toString());
            QSettings().setValue("browser/favorites", l);
            places();
        }
    });
    contentSetup();
    places();
    QThreadPool::globalInstance()->start([] { PhotoLibrary::tidyThumbnails(); });
}

void PhotoBrowser::places()
{
    m_places->clear();
    auto add = [this](const QString& name, const QString& path, bool own) {
        if (path.isEmpty() || !QDir(path).exists())
            return;
        auto* i = new QListWidgetItem((own ? "★ " : "") + name, m_places);
        i->setData(Qt::UserRole, path);
        i->setData(Qt::UserRole + 1, own);
        i->setToolTip(QDir::toNativeSeparators(path));
    };
    add("Pictures", QStandardPaths::writableLocation(QStandardPaths::PicturesLocation), false);
    add("Desktop", QStandardPaths::writableLocation(QStandardPaths::DesktopLocation), false);
    add("Downloads", QStandardPaths::writableLocation(QStandardPaths::DownloadLocation), false);
    for (const QString& f : QSettings().value("browser/favorites").toStringList())
        add(QFileInfo(f).fileName(), f, true);
}

void PhotoBrowser::showEvent(QShowEvent* e)
{
    if (!m_dirs) {
        m_dirs = new QFileSystemModel(this);
        m_dirs->setFilter(QDir::Dirs | QDir::NoDotAndDotDot | QDir::Drives);
        m_dirs->setRootPath({});
        m_tree->setModel(m_dirs);
        for (int c = 1; c < 4; ++c)
            m_tree->hideColumn(c);
        connect(m_tree, &QTreeView::clicked, this, [this](const QModelIndex& i) { showFolder(m_dirs->filePath(i)); });
        m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(m_tree, &QWidget::customContextMenuRequested, this, [this](const QPoint& p) {
            const QString path = m_dirs->filePath(m_tree->indexAt(p));
            if (path.isEmpty())
                return;
            QMenu m(this);
            QAction* fav = m.addAction("Add to Favorites");
            if (m.exec(m_tree->viewport()->mapToGlobal(p)) == fav) {
                QStringList l = QSettings().value("browser/favorites").toStringList();
                l.removeAll(path);
                QSettings().setValue("browser/favorites", l << path);
                places();
            }
        });
        if (m_model->folder().isEmpty()) {
            const QString last = QSettings().value("browser/folder").toString();
            showFolder(!last.isEmpty() && QDir(last).exists() ? last : QStandardPaths::writableLocation(QStandardPaths::PicturesLocation));
        } else {
            showFolder(m_model->folder());
        }
        m_view->setFocus();
    }
    QWidget::showEvent(e);
    contentSetup();
    contentPace();
}

void PhotoBrowser::hideEvent(QHideEvent* e)
{
    QWidget::hideEvent(e);
    contentPace();
}

void PhotoBrowser::changeEvent(QEvent* e)
{
    QWidget::changeEvent(e);
    if (e->type() == QEvent::ActivationChange && isActiveWindow())
        contentSetup(); // the model may have been installed or removed meanwhile
    if (e->type() == QEvent::ActivationChange || e->type() == QEvent::WindowStateChange)
        contentPace();
}

void PhotoBrowser::closeEvent(QCloseEvent* e)
{
    bigView(false);
    Marks::get().flush();
    QWidget::closeEvent(e);
}

void PhotoBrowser::showFolder(const QString& folder)
{
    if (folder.isEmpty() || !QDir(folder).exists())
        return;
    m_path->setText(QDir::toNativeSeparators(folder));
    if (m_dirs) {
        const QModelIndex i = m_dirs->index(folder);
        if (m_tree->currentIndex() != i) {
            m_tree->setCurrentIndex(i);
            m_tree->scrollTo(i);
        }
        m_tree->expand(i);
    }
    if (!m_watcher->directories().isEmpty())
        m_watcher->removePaths(m_watcher->directories());
    m_watcher->addPath(folder);
    QSettings().setValue("browser/folder", folder);
    m_model->setFolder(folder, m_deep->isChecked());
}

QStringList PhotoBrowser::selected() const
{
    QModelIndexList l = m_view->selectionModel()->selectedIndexes();
    std::sort(l.begin(), l.end(), [](const QModelIndex& a, const QModelIndex& b) { return a.row() < b.row(); });
    QStringList out;
    for (const QModelIndex& i : l)
        out << i.data(PhotoModel::PathRole).toString();
    return out;
}

void PhotoBrowser::refilter()
{
    m_filter->text = m_search->text();
    m_filter->stars = m_stars->currentIndex();
    m_filter->label = m_label->currentIndex() - 1;
    m_filter->flag = std::array<int, 4>{2, 1, 0, -1}[size_t(std::max(0, m_flag->currentIndex()))];
    m_filter->kind = m_kind->currentIndex();
    // "Best match" is there, and chosen, for as long as pictures are searched.
    const bool search = contentSearch();
    if (search && m_sortBefore < 0) {
        m_sortBefore = m_sort->currentIndex();
        m_sort->addItem("Best match");
        m_sort->setCurrentIndex(PhotoFilter::Match);
    } else if (!search && m_sortBefore >= 0) {
        if (m_sort->currentIndex() == PhotoFilter::Match)
            m_sort->setCurrentIndex(m_sortBefore);
        m_sort->removeItem(PhotoFilter::Match);
        m_sortBefore = -1;
    }
    m_filter->sort = PhotoFilter::Sort(m_sort->currentIndex());
    if (search) {
        PhotoSearch::get().find(m_search->text()); // applyMatches() follows, at once when these words are known
        if (!PhotoSearch::get().isReady(m_search->text()))
            applyMatches();
        return;
    }
    m_model->setMatches({});
    m_filter->refresh(m_down);
    count();
}

// ------------------------------------------------------------------ search by content

bool PhotoBrowser::looksAtPhotos()
{
    return QSettings().value("browser/content", true).toBool();
}

bool PhotoBrowser::contentSearch() const
{
    return m_content && m_search->text().trimmed().size() > 1;
}

void PhotoBrowser::contentSetup()
{
    const bool there = PhotoSearch::available(), on = there && looksAtPhotos();
    m_getContent->setVisible(!there && AiCatalog::runtimeInstalled());
    m_search->setPlaceholderText(on ? "Search, for example: dog on a beach" : "Search names, titles, keywords, cameras");
    m_search->setToolTip(on ? "Finds photos that show what you type, and those with the words in their name, title, keywords or camera"
                            : "Finds photos with these words in their name, title, keywords or camera");
    if (on == m_content)
        return;
    m_content = on;
    contentPrepare();
    refilter();
}

void PhotoBrowser::contentPrepare()
{
    std::vector<PhotoSearch::Photo> photos;
    if (m_content && !m_model->isReading())
        for (int i = 0; i < m_model->rowCount(); ++i)
            photos.push_back({m_model->item(i).path, m_model->item(i).key});
    PhotoSearch::get().prepare(photos);
    contentPace();
}

void PhotoBrowser::contentPace()
{
    PhotoSearch::get().setPace(!m_content || !isVisible() || isMinimized() ? PhotoSearch::Stopped : isActiveWindow() ? PhotoSearch::Full : PhotoSearch::Gentle);
}

void PhotoBrowser::applyMatches(bool onlyNew)
{
    std::vector<QByteArray> keys;
    keys.reserve(size_t(m_model->rowCount()));
    for (int i = 0; i < m_model->rowCount(); ++i)
        keys.push_back(m_model->item(i).key);
    if (m_model->setMatches(PhotoSearch::get().scores(m_search->text(), keys)) || !onlyNew)
        m_filter->refresh(m_down);
    count();
}

void PhotoBrowser::count()
{
    const int all = m_model->rowCount(), shown = m_filter->rowCount(), chosen = int(m_view->selectionModel()->selectedIndexes().size());
    QString t = m_model->isReading() ? "Looking for photos…"
                : all == 0           ? "No photos in this folder. Tick \"Include folders inside\" to look further."
                : shown < all        ? QString("%1 of %2 photos").arg(shown).arg(all)
                                     : QString(all == 1 ? "%1 photo" : "%1 photos").arg(all);
    if (chosen)
        t += QString(", %1 chosen").arg(chosen);
    if (m_content && all) {
        const PhotoSearch& s = PhotoSearch::get();
        if (!s.problem().isEmpty())
            t += ".   Search by content doesn't work right now: " + s.problem().section('\n', 0, 0);
        else if (contentSearch() && !s.isReady(m_search->text()))
            t += ".   Searching…";
        else if (s.left() > 0)
            t += QString(s.left() == 1 ? ".   Still looking at %1 photo for the search" : ".   Still looking at %1 photos for the search").arg(s.left());
    }
    m_state->setText(t + (all ? ".   1 to 5 = stars, 6 to 9 = label, P = pick, X = reject, Space = large" : ""));
}

void PhotoBrowser::showInfo()
{
    const QModelIndex cur = m_view->currentIndex();
    const QString path = cur.isValid() && !selected().isEmpty() ? cur.data(PhotoModel::PathRole).toString() : QString();
    m_shownInfo = path;
    if (path.isEmpty()) {
        m_preview->setPixmap({});
        m_info->clear();
        return;
    }
    const int row = m_filter->mapToSource(cur).row();
    const QSize box(std::max(100, m_preview->width()), 230);
    if (const QPixmap p = m_model->thumbnail(row); !p.isNull())
        m_preview->setPixmap(p.scaled(box, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    else
        QTimer::singleShot(300, this, [this, path] { if (m_shownInfo == path) m_infoTimer->start(); });
    if (m_info->property("of").toString() == path)
        return;
    m_info->setText("<b>" + QFileInfo(path).fileName().toHtmlEscaped() + "</b>");
    QPointer<PhotoBrowser> self(this);
    QThreadPool::globalInstance()->start([self, path] {
        const QStringList lines = PhotoLibrary::picture(path);
        QMetaObject::invokeMethod(qApp, [self, path, lines] {
            if (!self || self->m_shownInfo != path)
                return;
            QString t = "<b>" + QFileInfo(path).fileName().toHtmlEscaped() + "</b><table cellpadding=2>";
            for (const QString& l : lines)
                t += "<tr><td style='color:#9a9a9a'>" + l.section('\t', 0, 0).toHtmlEscaped() + "&nbsp;</td><td>" + l.section('\t', 1).toHtmlEscaped() + "</td></tr>";
            self->m_info->setText(t + "</table>");
            self->m_info->setProperty("of", path);
        }, Qt::QueuedConnection);
    });
}

void PhotoBrowser::setMark(int stars, int label, int flag)
{
    // Every photo keeps what isn't being set.
    const QStringList paths = selected();
    QHash<QString, Mark> before;
    for (const QString& p : paths)
        if (const int r = m_model->rowOf(p); r >= 0)
            before.insert(p, m_model->item(r).mark);
    // Pressing the same key again takes it off.
    const bool same = !before.isEmpty() && std::all_of(before.begin(), before.end(), [&](const Mark& m) {
        return (stars < 0 || m.stars == stars) && (label < 0 || m.label == label) && (flag > 1 || m.flag == flag);
    });
    const int row = m_view->currentIndex().row();
    for (const QString& p : paths) {
        Mark m = before.value(p);
        if (stars >= 0)
            m.stars = same && stars > 0 ? 0 : stars;
        if (label >= 0)
            m.label = same && label > 0 ? 0 : label;
        if (flag <= 1)
            m.flag = same ? 0 : flag;
        Marks::get().set({p}, m);
    }
    m_filter->refresh(m_down);
    // The photo may have left the list because of a filter: go on with the next one.
    if (selected().isEmpty() && m_filter->rowCount() > 0)
        m_view->setCurrentIndex(m_filter->index(std::clamp(row, 0, m_filter->rowCount() - 1), 0));
    count();
}

bool PhotoBrowser::eventFilter(QObject* o, QEvent* e)
{
    if (o == m_view->viewport() && e->type() == QEvent::MouseButtonPress) {
        // A click on the stars under a photo.
        auto* me = static_cast<QMouseEvent*>(e);
        const QModelIndex i = m_view->indexAt(me->pos());
        if (i.isValid() && me->button() == Qt::LeftButton && me->modifiers() == Qt::NoModifier) {
            const QRectF r = ThumbDelegate::starRect(m_view->visualRect(i));
            if (r.contains(me->pos())) {
                if (!m_view->selectionModel()->isSelected(i))
                    m_view->setCurrentIndex(i);
                setMark(std::clamp(int((me->pos().x() - r.left()) / (r.height() * 1.12)) + 1, 1, 5), -1, 9);
                return true;
            }
        }
    }
    if ((o == m_view || o == m_big) && e->type() == QEvent::KeyPress) {
        auto* k = static_cast<QKeyEvent*>(e);
        const int key = k->key();
        if (o == m_big && (key == Qt::Key_Left || key == Qt::Key_Right || key == Qt::Key_Up || key == Qt::Key_Down)) {
            step(key == Qt::Key_Left || key == Qt::Key_Up ? -1 : 1);
            return true;
        }
        if (key == Qt::Key_Space || (o == m_big && key == Qt::Key_Escape)) {
            bigView(!m_big || !m_big->isVisible());
            return true;
        }
        if (!(k->modifiers() & ~(Qt::KeypadModifier | Qt::ControlModifier))) {
            if (key >= Qt::Key_0 && key <= Qt::Key_5)
                return setMark(key - Qt::Key_0, -1, 9), true;
            if (key >= Qt::Key_6 && key <= Qt::Key_9)
                return setMark(-1, key - Qt::Key_5, 9), true;
        }
        if (k->modifiers() == Qt::NoModifier) {
            switch (key) {
            case Qt::Key_P: return setMark(-1, -1, 1), true;
            case Qt::Key_X: return setMark(-1, -1, -1), true;
            case Qt::Key_U: return setMark(-1, -1, 0), true;
            case Qt::Key_Return:
            case Qt::Key_Enter:
                bigView(false);
                if (!selected().isEmpty())
                    emit openRequested(selected());
                return true;
            case Qt::Key_F2: return renameSelected(), true;
            case Qt::Key_Delete: return trashSelected(), true;
            case Qt::Key_Backspace: return showFolder(QFileInfo(m_model->folder()).absolutePath()), true;
            default: break;
            }
        }
        if (k->matches(QKeySequence::Copy)) {
            if (const QModelIndexList l = m_view->selectionModel()->selectedIndexes(); !l.isEmpty())
                QApplication::clipboard()->setMimeData(m_filter->mimeData(l));
            return true;
        }
        if (k->matches(QKeySequence::Find))
            return m_search->setFocus(), true;
    }
    if (o == m_big && e->type() == QEvent::MouseButtonPress)
        return bigView(false), true;
    if (o == m_big && e->type() == QEvent::Wheel)
        return step(static_cast<QWheelEvent*>(e)->angleDelta().y() > 0 ? -1 : 1), true;
    return QWidget::eventFilter(o, e);
}

void PhotoBrowser::step(int by)
{
    const int r = m_view->currentIndex().row() + by;
    if (r < 0 || r >= m_filter->rowCount())
        return;
    m_view->setCurrentIndex(m_filter->index(r, 0));
    if (m_big && m_big->isVisible())
        bigView(true);
}

// The chosen photo over the whole window.
void PhotoBrowser::bigView(bool on)
{
    if (!on) {
        if (m_big) {
            m_big->hide();
            m_view->setFocus();
        }
        return;
    }
    const QModelIndex i = m_view->currentIndex();
    if (!i.isValid())
        return;
    if (!m_big) {
        m_big = new QLabel(this);
        m_big->setAlignment(Qt::AlignCenter);
        m_big->setStyleSheet("background: #161616; color: #aaa;");
        m_big->setFocusPolicy(Qt::StrongFocus);
        m_big->installEventFilter(this);
    }
    m_big->setGeometry(rect());
    const QString path = i.data(PhotoModel::PathRole).toString();
    m_big->setProperty("of", path);
    const QSize box = size() * devicePixelRatioF();
    if (const QPixmap p = m_model->thumbnail(m_filter->mapToSource(i).row()); !p.isNull())
        m_big->setPixmap(p.scaled(size(), Qt::KeepAspectRatio, Qt::SmoothTransformation));
    else
        m_big->setText("…");
    m_big->show();
    m_big->raise();
    m_big->setFocus();
    QPointer<PhotoBrowser> self(this);
    QThreadPool::globalInstance()->start([self, path, box] {
        const QString s = QFileInfo(path).suffix().toLower();
        QString why;
        QImage img = s == "psd" || s == "psb" ? Psd::readThumbnail(path) : ExtraFormats::thumbnail(path, box);
        if (img.isNull())
            img = ExtraFormats::read(path, &why);
        if (img.width() > box.width() || img.height() > box.height())
            img = img.scaled(box, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        QMetaObject::invokeMethod(qApp, [self, path, img] {
            if (!self || !self->m_big || self->m_big->property("of").toString() != path || img.isNull())
                return;
            QPixmap p = QPixmap::fromImage(img);
            p.setDevicePixelRatio(self->devicePixelRatioF());
            self->m_big->setPixmap(p);
        }, Qt::QueuedConnection);
    });
}

void PhotoBrowser::renameSelected()
{
    const QStringList files = selected();
    if (files.isEmpty())
        return;
    bool ok = false;
    const QFileInfo first(files.first());
    const QString name = QInputDialog::getText(this, "Rename", files.size() == 1 ? "New name:" : QString("New name for %1 photos (a number is added to each):").arg(files.size()),
                                               QLineEdit::Normal, first.completeBaseName(), &ok).trimmed();
    if (!ok || name.isEmpty())
        return;
    static const QRegularExpression bad("[\\\\/:*?\"<>|]");
    if (name.contains(bad)) {
        QMessageBox::warning(this, "Rename", "A name can't contain any of these: \\ / : * ? \" < > |");
        return;
    }
    QStringList failed;
    int n = 0;
    const int digits = std::max(2, int(QString::number(files.size()).size()));
    for (const QString& f : files) {
        const QFileInfo i(f);
        const QString to = i.absolutePath() + "/" + (files.size() == 1 ? name : QString("%1 %2").arg(name).arg(++n, digits, 10, QChar('0'))) + (i.suffix().isEmpty() ? "" : "." + i.suffix());
        if (to == f)
            continue;
        if (QFile::exists(to) && to.compare(f, Qt::CaseInsensitive) != 0) {
            failed << i.fileName() + ": that name is taken";
            continue;
        }
        if (!QFile::rename(f, to)) {
            failed << i.fileName();
            continue;
        }
        Marks::get().moved(f, to);
        const QString side = i.absolutePath() + "/" + i.completeBaseName() + ".xmp";
        if (QFile::exists(side))
            QFile::rename(side, i.absolutePath() + "/" + QFileInfo(to).completeBaseName() + ".xmp");
    }
    if (!failed.isEmpty())
        QMessageBox::warning(this, "Rename", "These could not be renamed:\n\n" + failed.mid(0, 10).join("\n"));
    m_model->setFolder(m_model->folder(), m_deep->isChecked());
}

void PhotoBrowser::trashSelected()
{
    const QStringList files = selected();
    if (files.isEmpty())
        return;
    if (QMessageBox::question(this, "Delete", files.size() == 1 ? "Move \"" + QFileInfo(files.first()).fileName() + "\" to the Recycle Bin?"
                                                                : QString("Move %1 photos to the Recycle Bin?").arg(files.size())) != QMessageBox::Yes)
        return;
    QStringList gone, failed;
    for (const QString& f : files)
        (QFile::moveToTrash(f) ? gone : failed) << f;
    for (const QString& f : gone)
        Marks::get().removed(f);
    m_model->removeRowsOf(gone);
    refilter();
    if (!failed.isEmpty())
        QMessageBox::warning(this, "Delete", QString("%1 could not be moved to the Recycle Bin and are still there.").arg(failed.size() == 1 ? "One photo" : QString("%1 photos").arg(failed.size())));
}

void PhotoBrowser::transfer(bool move)
{
    const QStringList files = selected();
    const QString title = move ? "Move to Folder" : "Copy to Folder";
    const QString to = files.isEmpty() ? QString() : QFileDialog::getExistingDirectory(this, title, QSettings().value("browser/target", m_model->folder()).toString());
    if (to.isEmpty())
        return;
    QSettings().setValue("browser/target", to);
    QApplication::setOverrideCursor(Qt::WaitCursor);
    QStringList failed;
    for (const QString& f : files) {
        const QFileInfo i(f);
        if (QDir(to) == i.absoluteDir())
            continue;
        // Never over another file: "name (2)".
        QString target = to + "/" + i.fileName();
        for (int n = 2; QFile::exists(target); ++n)
            target = QString("%1/%2 (%3).%4").arg(to, i.completeBaseName()).arg(n).arg(i.suffix());
        if (!(move ? QFile::rename(f, target) : QFile::copy(f, target))) {
            failed << i.fileName();
            continue;
        }
        move ? Marks::get().moved(f, target) : Marks::get().copied(f, target);
        const QString side = i.absolutePath() + "/" + i.completeBaseName() + ".xmp";
        const QString sideTo = to + "/" + QFileInfo(target).completeBaseName() + ".xmp";
        if (QFile::exists(side) && !QFile::exists(sideTo))
            move ? QFile::rename(side, sideTo) : QFile::copy(side, sideTo);
    }
    QApplication::restoreOverrideCursor();
    if (!failed.isEmpty())
        QMessageBox::warning(this, title, "These didn't work and are still where they were:\n\n" + failed.mid(0, 10).join("\n"));
    m_model->setFolder(m_model->folder(), m_deep->isChecked());
}

void PhotoBrowser::contextMenu(const QPoint& global)
{
    const QStringList files = selected();
    QMenu m(this);
    if (!files.isEmpty()) {
        m.addAction("Open", this, [this, files] { emit openRequested(files); });
        m.addAction("Open in Camera Raw", this, [this, files] { emit cameraRawRequested(files); });
        if (files.size() > 1)
            m.addAction("Sort a Photo Shoot…", this, [this, files] { emit sortRequested(files); });
        if (files.size() > 1)
            m.addAction("Best Faces for Group Photo…", this, [this, files] { emit groupRequested(files); });
        if (files.size() > 1)
            m.addAction("Stack as Night Sky Photos…", this, [this, files] { emit stackRequested(files); });
        m.addSeparator();
        QMenu* stars = m.addMenu("Stars");
        for (int i = 0; i <= 5; ++i)
            stars->addAction(i ? QString(i, QChar(0x2605)) : "No Stars", this, [this, i] { setMark(i, -1, 9); });
        QMenu* label = m.addMenu("Label");
        const QStringList names = PhotoLibrary::labelNames();
        for (int i = 0; i < names.size(); ++i) {
            QAction* a = label->addAction(names[i], this, [this, i] { setMark(-1, i, 9); });
            if (i) {
                QPixmap p(12, 12);
                p.fill(kLabels[i]);
                a->setIcon(p);
            }
        }
        m.addAction("Pick", this, [this] { setMark(-1, -1, 1); });
        m.addAction("Reject", this, [this] { setMark(-1, -1, -1); });
        m.addSeparator();
        m.addAction("Rename…", this, &PhotoBrowser::renameSelected);
        m.addAction("Copy to Folder…", this, [this] { transfer(false); });
        m.addAction("Move to Folder…", this, [this] { transfer(true); });
        m.addAction("Delete…", this, &PhotoBrowser::trashSelected);
        m.addAction("Show in Folder", this, [files] {
#ifdef Q_OS_WIN
            QProcess p;
            p.setProgram("explorer.exe");
            p.setNativeArguments("/select,\"" + QDir::toNativeSeparators(files.first()) + "\"");
            p.startDetached();
#else
            QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(files.first()).absolutePath()));
#endif
        });
        m.addSeparator();
    }
    m.addAction("Add This Folder to Favorites", this, [this] {
        QStringList l = QSettings().value("browser/favorites").toStringList();
        l.removeAll(m_model->folder());
        QSettings().setValue("browser/favorites", l << m_model->folder());
        places();
    });
    QAction* side = m.addAction("Also Write Stars Into .xmp Files", this, [](bool on) { Marks::setWritesSidecars(on); });
    side->setCheckable(true);
    side->setChecked(Marks::writesSidecars());
    if (PhotoSearch::available()) {
        QAction* look = m.addAction("Search by Content", this, [this](bool on) {
            QSettings().setValue("browser/content", on);
            contentSetup();
        });
        look->setCheckable(true);
        look->setChecked(looksAtPhotos());
        look->setToolTip("Looks at the photos of every folder you open here, so that you can find them by what they show. Everything stays on this PC");
    }
    side->setToolTip("Puts a small file beside each photo you give stars, so that other photo programs see them too");
    m.setToolTipsVisible(true);
    m.exec(global);
}
