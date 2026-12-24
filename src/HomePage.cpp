#include "HomePage.h"
#include "looks/Look.h"
#include "looks/Icons.h"

#include "PsdFormat.h"
#include "cloud/CloudSync.h"

#include <QApplication>
#include <QComboBox>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QImageReader>
#include <QKeyEvent>
#include <QLabel>
#include <QScrollBar>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtConcurrent>
#include <algorithm>

namespace {
constexpr int kThumb = 160;

QIcon framedIcon(const QImage& thumb, int box, qreal dpr)
{
    QPixmap pm(QSize(box, box) * dpr);
    pm.setDevicePixelRatio(dpr);
    pm.fill(Look::ui(QColor(0x30, 0x30, 0x30)));
    QPainter p(&pm);
    if (thumb.isNull()) {
        // Plain page outline while loading or if there is no preview.
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(Look::ui(QColor(150, 150, 150)), 1.5));
        p.drawRect(QRectF(box * 0.33, box * 0.25, box * 0.34, box * 0.5));
        return QIcon(pm);
    }
    const int inner = box - 16;
    QImage scaled = thumb.scaled(QSize(inner, inner) * dpr, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    scaled.setDevicePixelRatio(dpr);
    const QSizeF s = QSizeF(scaled.size()) / dpr;
    const QPointF at((box - s.width()) / 2, (box - s.height()) / 2);
    // Checkerboard behind transparent images.
    if (scaled.hasAlphaChannel()) {
        const int c = 6;
        for (int y = 0; y < int(s.height()); y += c)
            for (int x = 0; x < int(s.width()); x += c)
                p.fillRect(QRectF(at.x() + x, at.y() + y, std::min<qreal>(c, s.width() - x), std::min<qreal>(c, s.height() - y)),
                           ((x / c + y / c) % 2) ? QColor(200, 200, 200) : QColor(245, 245, 245));
    }
    p.drawImage(at, scaled);
    return QIcon(pm);
}

QToolButton* modeButton(const QString& text, const QString& tip, QWidget* parent)
{
    auto* b = new QToolButton(parent);
    b->setText(text);
    b->setToolTip(tip);
    b->setCheckable(true);
    b->setFixedSize(30, 30);
    b->setStyleSheet("QToolButton { border: none; border-radius: 3px; font-size: 16px; color: #cfcfcf; }"
                     "QToolButton:checked { background: #3d3d3d; color: white; }"
                     "QToolButton:hover { background: #353535; }");
    return b;
}
} // namespace

HomePage::HomePage(QWidget* parent)
    : QWidget(parent)
{
    setObjectName("home");
    setAttribute(Qt::WA_StyledBackground);
    setStyleSheet("#home { background: #1e1e1e; }");

    // ---------------------------------------------------------------- top band
    auto* band = new QFrame(this);
    band->setObjectName("homeBand");
    band->setFixedHeight(64);
    band->setStyleSheet("#homeBand { background: #262626; border-bottom: 1px solid #151515; }");
    auto* bandLay = new QHBoxLayout(band);
    bandLay->setContentsMargins(28, 0, 28, 0);
    auto* logo = new QLabel(band);
    logo->setPixmap(QIcon(":/icons/app.png").pixmap(QSize(38, 38), devicePixelRatioF()));
    bandLay->addWidget(logo);
    bandLay->addStretch();
    m_update = new QPushButton(band);
    m_update->setCursor(Qt::PointingHandCursor);
    m_update->setStyleSheet("QPushButton { background: #1473e6; color: white; border: none; border-radius: 13px; padding: 5px 14px; font-weight: 600; }"
                            "QPushButton:hover { background: #0d66d0; }");
    m_update->hide();
    connect(m_update, &QPushButton::clicked, this, &HomePage::updateRequested);
    bandLay->addWidget(m_update);

    // ---------------------------------------------------------------- sidebar
    auto* side = new QWidget(this);
    side->setFixedWidth(230);
    auto* sideLay = new QVBoxLayout(side);
    sideLay->setContentsMargins(28, 36, 12, 20);
    sideLay->setSpacing(8);
    auto* newBtn = new QPushButton("New file", side);
    newBtn->setCursor(Qt::PointingHandCursor);
    newBtn->setStyleSheet("QPushButton { background: #1473e6; color: white; border: none; border-radius: 15px; min-height: 18px;"
                          " padding: 7px 16px; font-size: 13px; font-weight: 600; }"
                          "QPushButton:hover { background: #0d66d0; }");
    newBtn->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    auto* openBtn = new QPushButton("Open", side);
    openBtn->setCursor(Qt::PointingHandCursor);
    openBtn->setStyleSheet("QPushButton { background: transparent; color: #e8e8e8; border: none; text-align: left;"
                           " padding: 7px 18px; font-size: 13px; font-weight: 600; }"
                           "QPushButton:hover { color: white; text-decoration: underline; }");
    auto* templatesBtn = new QPushButton("Templates", side);
    templatesBtn->setCursor(Qt::PointingHandCursor);
    templatesBtn->setToolTip("Start from a ready-made design: posts, posters, cards and more");
    templatesBtn->setStyleSheet(openBtn->styleSheet());
    connect(templatesBtn, &QPushButton::clicked, this, &HomePage::templatesRequested);
    auto* cloudBtn = new QPushButton("Open from cloud", side);
    cloudBtn->setCursor(Qt::PointingHandCursor);
    cloudBtn->setToolTip("Google Drive, Dropbox, OneDrive and iCloud");
    cloudBtn->setStyleSheet(openBtn->styleSheet());
    connect(cloudBtn, &QPushButton::clicked, this, &HomePage::cloudRequested);
    auto* browseBtn = new QPushButton("Browse photos", side);
    browseBtn->setCursor(Qt::PointingHandCursor);
    browseBtn->setToolTip("Look through folders, give stars and search");
    browseBtn->setStyleSheet(openBtn->styleSheet());
    connect(browseBtn, &QPushButton::clicked, this, &HomePage::browseRequested);
    auto* lessonsBtn = new QPushButton("Lessons", side);
    lessonsBtn->setCursor(Qt::PointingHandCursor);
    lessonsBtn->setToolTip("Short lessons, and a walkthrough for every tool");
    lessonsBtn->setStyleSheet(openBtn->styleSheet());
    connect(lessonsBtn, &QPushButton::clicked, this, &HomePage::lessonsRequested);
    m_back = new QPushButton("Back to documents", side);
    m_back->setCursor(Qt::PointingHandCursor);
    m_back->setStyleSheet(openBtn->styleSheet());
    m_back->hide();
    connect(newBtn, &QPushButton::clicked, this, &HomePage::newFileRequested);
    connect(openBtn, &QPushButton::clicked, this, &HomePage::openRequested);
    connect(m_back, &QPushButton::clicked, this, &HomePage::backRequested);
    sideLay->addWidget(newBtn, 0, Qt::AlignLeft);
    sideLay->addWidget(templatesBtn, 0, Qt::AlignLeft);
    sideLay->addWidget(openBtn, 0, Qt::AlignLeft);
    sideLay->addWidget(browseBtn, 0, Qt::AlignLeft);
    sideLay->addWidget(lessonsBtn, 0, Qt::AlignLeft);
    sideLay->addWidget(cloudBtn, 0, Qt::AlignLeft);
    sideLay->addWidget(m_back, 0, Qt::AlignLeft);
    sideLay->addSpacing(14);
    auto* line = new QFrame(side);
    line->setFrameShape(QFrame::HLine);
    line->setStyleSheet("color: #3a3a3a;");
    sideLay->addWidget(line);
    sideLay->addSpacing(10);
    auto* home = new QPushButton(Icons::get(":/icons/home.svg"), "  Home", side);
    home->setIconSize(QSize(18, 18));
    home->setStyleSheet("QPushButton { background: #2f2f2f; color: white; border: none; border-radius: 3px;"
                        " text-align: left; padding: 7px 12px; font-size: 13px; font-weight: 600; }");
    sideLay->addWidget(home);
    sideLay->addStretch();

    // ---------------------------------------------------------------- main area
    auto* mainArea = new QWidget(this);
    auto* m = new QVBoxLayout(mainArea);
    m->setContentsMargins(40, 28, 40, 10);
    m->setSpacing(12);
    auto* title = new QLabel("Welcome to PhotoEditorPlus", mainArea);
    title->setAlignment(Qt::AlignCenter);
    title->setStyleSheet("color: #e8e8e8; font-size: 28px; font-weight: 300;");
    m->addWidget(title);
    m->addSpacing(14);

    auto* head = new QHBoxLayout;
    auto* recentLabel = new QLabel("Recent", mainArea);
    recentLabel->setStyleSheet("color: #ececec; font-size: 17px; font-weight: 600;");
    head->addWidget(recentLabel);
    head->addStretch();
    m_listMode = modeButton("☰", "Show as a list", mainArea);
    m_gridMode = modeButton("▦", "Show as thumbnails", mainArea);
    head->addWidget(m_listMode);
    head->addWidget(m_gridMode);
    m->addLayout(head);

    auto* tools = new QHBoxLayout;
    tools->setSpacing(8);
    auto* sortLabel = new QLabel("Sort", mainArea);
    sortLabel->setStyleSheet("color: #a8a8a8;");
    m_sort = new QComboBox(mainArea);
    m_sort->addItems({"Recent", "Name", "Size", "Type"});
    m_sort->setStyleSheet("QComboBox { background: transparent; border: none; color: #e0e0e0; padding: 2px 4px; }");
    m_order = new QToolButton(mainArea);
    m_order->setText("↓");
    m_order->setToolTip("Change the sort direction");
    m_order->setAutoRaise(true);
    tools->addWidget(sortLabel);
    tools->addWidget(m_sort);
    tools->addWidget(m_order);
    tools->addStretch();
    auto* filterLabel = new QLabel("Filter", mainArea);
    filterLabel->setStyleSheet("color: #a8a8a8;");
    m_filter = new QLineEdit(mainArea);
    m_filter->setPlaceholderText("Filter Recent Files");
    m_filter->setClearButtonEnabled(true);
    m_filter->setFixedWidth(220);
    m_filter->setStyleSheet("QLineEdit { background: transparent; border: none; border-bottom: 1px solid #555;"
                            " padding: 3px; color: #e0e0e0; }");
    m_clearAll = new QPushButton("Clear All Recent", mainArea);
    m_clearAll->setCursor(Qt::PointingHandCursor);
    m_clearAll->setToolTip("Empties this list. The files themselves stay where they are.");
    m_clearAll->setStyleSheet("QPushButton { background: transparent; border: none; color: #a8a8a8; padding: 2px 6px; }"
                              "QPushButton:hover { color: white; text-decoration: underline; }");
    connect(m_clearAll, &QPushButton::clicked, this, &HomePage::clearRecentRequested);
    tools->addWidget(m_clearAll);
    tools->addSpacing(14);
    tools->addWidget(filterLabel);
    tools->addWidget(m_filter);
    m->addLayout(tools);

    m_list = new QListWidget(mainArea);
    m_list->setMovement(QListView::Static);
    m_list->setResizeMode(QListView::Adjust);
    m_list->setSelectionMode(QAbstractItemView::SingleSelection);
    m_list->setContextMenuPolicy(Qt::CustomContextMenu);
    m_list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_list->setStyleSheet("QListWidget { background: transparent; border: none; font-size: 13px; outline: 0; }"
                          "QListWidget::item { color: #e0e0e0; border-radius: 3px; }"
                          "QListWidget::item:hover { background: #2a2a2a; }"
                          "QListWidget::item:selected { background: #333; color: white; }");
    m->addWidget(m_list, 1);
    m_empty = new QLabel("Files you open will show up here.", mainArea);
    m_empty->setStyleSheet("color: #8c8c8c; font-size: 14px; padding: 40px;");
    m_empty->hide();
    m->addWidget(m_empty, 1, Qt::AlignTop | Qt::AlignHCenter);

    auto* body = new QHBoxLayout;
    body->setContentsMargins(0, 0, 0, 0);
    body->setSpacing(0);
    body->addWidget(side);
    body->addWidget(mainArea, 1);
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);
    outer->addWidget(band);
    outer->addLayout(body, 1);

    // ---------------------------------------------------------------- behaviour
    m_gridMode->setChecked(true);
    connect(m_listMode, &QToolButton::clicked, this, [this] { m_listMode->setChecked(true); m_gridMode->setChecked(false); rebuild(); });
    connect(m_gridMode, &QToolButton::clicked, this, [this] { m_gridMode->setChecked(true); m_listMode->setChecked(false); rebuild(); });
    connect(m_sort, &QComboBox::currentIndexChanged, this, [this] { rebuild(); });
    connect(m_order, &QToolButton::clicked, this, [this] {
        m_descending = !m_descending;
        m_order->setText(m_descending ? "↓" : "↑");
        rebuild();
    });
    connect(m_filter, &QLineEdit::textChanged, this, [this] { rebuild(); });
    connect(m_list, &QListWidget::itemActivated, this, [this](QListWidgetItem* it) {
        emit openFileRequested(it->data(Qt::UserRole).toString());
    });
    connect(m_list, &QListWidget::itemClicked, this, [this](QListWidgetItem* it) {
        emit openFileRequested(it->data(Qt::UserRole).toString());
    });
    connect(m_list, &QListWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        QMenu menu(this);
        QListWidgetItem* it = m_list->itemAt(pos);
        QAction* open = it ? menu.addAction("Open") : nullptr;
        QAction* versions = it ? menu.addAction("Version History…") : nullptr;
        menu.addSeparator();
        QAction* remove = it ? menu.addAction("Remove from Recent") : nullptr;
        QAction* clear = menu.addAction("Clear All Recent…");
        const QString path = it ? it->data(Qt::UserRole).toString() : QString();
        QAction* chosen = menu.exec(m_list->viewport()->mapToGlobal(pos));
        if (chosen && chosen == open)
            emit openFileRequested(path);
        else if (chosen && chosen == versions)
            emit versionsRequested(path);
        else if (chosen && chosen == remove)
            emit removeRecentRequested(path);
        else if (chosen == clear)
            emit clearRecentRequested();
    });
    // A small × on the file under the pointer; Delete does the same for the chosen one.
    m_remove = new QToolButton(m_list->viewport());
    m_remove->setText("×");
    m_remove->setToolTip("Remove from Recent (the file itself stays)");
    m_remove->setCursor(Qt::ArrowCursor);
    m_remove->setFixedSize(24, 24);
    m_remove->setStyleSheet("QToolButton { background: #1b1b1b; color: #dcdcdc; border: 1px solid #4a4a4a; border-radius: 12px; font-size: 15px; padding: 0 0 2px 0; }"
                            "QToolButton:hover { background: #c23b3b; color: white; border-color: #c23b3b; }");
    m_remove->hide();
    connect(m_remove, &QToolButton::clicked, this, [this] {
        if (m_removeItem)
            emit removeRecentRequested(m_removeItem->data(Qt::UserRole).toString());
    });
    m_list->setMouseTracking(true);
    connect(m_list, &QListWidget::itemEntered, this, &HomePage::showRemove);
    connect(m_list, &QListWidget::viewportEntered, this, [this] { showRemove(nullptr); });
    connect(m_list->verticalScrollBar(), &QScrollBar::valueChanged, this, [this] { showRemove(nullptr); });
    m_list->viewport()->installEventFilter(this);
    m_list->installEventFilter(this);
}

void HomePage::showRemove(QListWidgetItem* item)
{
    m_removeItem = item;
    m_remove->setVisible(item);
    if (!item)
        return;
    const QRect r = m_list->visualItemRect(item);
    m_remove->move(m_gridMode->isChecked() ? QPoint(r.right() - 32, r.top() + 8) : QPoint(r.right() - 32, r.center().y() - 11));
    m_remove->raise();
}

bool HomePage::eventFilter(QObject* o, QEvent* e)
{
    if (o == m_list->viewport() && e->type() == QEvent::Leave)
        showRemove(nullptr);
    if (o == m_list && e->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(e)->key() == Qt::Key_Delete) {
        if (const QListWidgetItem* it = m_list->currentItem())
            emit removeRecentRequested(it->data(Qt::UserRole).toString());
        return true;
    }
    return QWidget::eventFilter(o, e);
}

void HomePage::setHasDocuments(bool has)
{
    m_back->setVisible(has);
}

void HomePage::setRecentFiles(const QStringList& paths, const QHash<QString, QDateTime>& times)
{
    m_entries.clear();
    for (const QString& path : paths) {
        QFileInfo fi(path);
        if (!fi.exists())
            continue;
        Entry e;
        e.path = path;
        e.name = fi.fileName();
        e.opened = times.value(path, fi.lastModified());
        e.size = fi.size();
        m_entries.push_back(e);
    }
    rebuild();
    loadThumbnails();
}

QString HomePage::relativeTime(const QDateTime& t)
{
    if (!t.isValid())
        return {};
    const qint64 secs = t.secsTo(QDateTime::currentDateTime());
    const qint64 days = secs / 86400;
    if (secs < 60) return "just now";
    if (secs < 3600) return secs / 60 == 1 ? "a minute ago" : QString("%1 minutes ago").arg(secs / 60);
    if (secs < 86400) return secs / 3600 == 1 ? "an hour ago" : QString("%1 hours ago").arg(secs / 3600);
    if (days < 2) return "yesterday";
    if (days < 30) return QString("%1 days ago").arg(days);
    if (days < 60) return "last month";
    if (days < 365) return QString("%1 months ago").arg(days / 30);
    if (days < 730) return "last year";
    return QString("%1 years ago").arg(days / 365);
}

void HomePage::rebuild()
{
    showRemove(nullptr); // (its item is about to go)
    QVector<Entry> shown;
    const QString f = m_filter->text().trimmed();
    for (const Entry& e : m_entries)
        if (f.isEmpty() || e.name.contains(f, Qt::CaseInsensitive))
            shown.push_back(e);
    const int key = m_sort->currentIndex();
    std::stable_sort(shown.begin(), shown.end(), [&](const Entry& a, const Entry& b) {
        switch (key) {
        case 1: return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
        case 2: return a.size < b.size;
        case 3: return QFileInfo(a.name).suffix().compare(QFileInfo(b.name).suffix(), Qt::CaseInsensitive) < 0;
        default: return a.opened < b.opened;
        }
    });
    // Down arrow = newest / Z / largest first.
    if (m_descending)
        std::reverse(shown.begin(), shown.end());

    const bool grid = m_gridMode->isChecked();
    const qreal dpr = devicePixelRatioF();
    m_list->clear();
    if (grid) {
        m_list->setViewMode(QListView::IconMode);
        m_list->setIconSize(QSize(kThumb, kThumb));
        m_list->setGridSize(QSize(kThumb + 44, kThumb + 72));
        m_list->setSpacing(0);
        m_list->setWordWrap(true);
    } else {
        m_list->setViewMode(QListView::ListMode);
        m_list->setIconSize(QSize(40, 40));
        m_list->setGridSize(QSize());
        m_list->setSpacing(2);
        m_list->setWordWrap(false);
    }
    for (const Entry& e : shown) {
        const QImage thumb = m_thumbs.value(e.path);
        const QString inCloud = CloudSync::instance()->label(e.path);
        const QString when = relativeTime(e.opened) + (grid && !inCloud.isEmpty() ? " · " + inCloud.section(" / ", 0, 0) : QString());
        auto* it = new QListWidgetItem(framedIcon(thumb, grid ? kThumb : 40, dpr),
                                       grid ? QString("%1\n%2").arg(e.name, when)
                                            : QString("%1      %2      %3").arg(e.name, inCloud.isEmpty() ? QFileInfo(e.path).absolutePath() : inCloud, when));
        it->setData(Qt::UserRole, e.path);
        it->setToolTip(inCloud.isEmpty() ? e.path : inCloud);
        if (grid)
            it->setTextAlignment(Qt::AlignLeft | Qt::AlignTop);
        m_list->addItem(it);
    }
    m_list->setVisible(!m_entries.isEmpty());
    m_empty->setVisible(m_entries.isEmpty());
    m_clearAll->setVisible(!m_entries.isEmpty());
}

void HomePage::setUpdate(const QString& text)
{
    m_update->setText(text);
    m_update->setVisible(!text.isEmpty());
}

QImage HomePage::makeThumbnail(const QString& path, int box)
{
    QImage img;
    const QString suffix = QFileInfo(path).suffix().toLower();
    if (suffix == "psd" || suffix == "psb") {
        img = Psd::readThumbnail(path);
    } else {
        QImageReader reader(path);
        reader.setAutoTransform(true);
        const QSize s = reader.size();
        if (s.isValid() && (s.width() > box || s.height() > box))
            reader.setScaledSize(s.scaled(box, box, Qt::KeepAspectRatio));
        img = reader.read();
    }
    if (img.isNull())
        return img;
    return img.scaled(box, box, Qt::KeepAspectRatio, Qt::SmoothTransformation);
}

void HomePage::loadThumbnails()
{
    QStringList todo;
    for (const Entry& e : m_entries)
        if (!m_thumbs.contains(e.path))
            todo << e.path;
    if (todo.isEmpty())
        return;
    const int box = int(kThumb * devicePixelRatioF());
    QPointer<HomePage> self(this);
    (void)QtConcurrent::run([self, todo, box] {
        for (const QString& path : todo) {
            const QImage thumb = makeThumbnail(path, box);
            QMetaObject::invokeMethod(qApp, [self, path, thumb] {
                if (!self)
                    return;
                self->m_thumbs.insert(path, thumb);
                // Update just this item's icon.
                for (int i = 0; i < self->m_list->count(); ++i) {
                    QListWidgetItem* it = self->m_list->item(i);
                    if (it->data(Qt::UserRole).toString() == path) {
                        const bool grid = self->m_gridMode->isChecked();
                        it->setIcon(framedIcon(thumb, grid ? kThumb : 40, self->devicePixelRatioF()));
                    }
                }
            }, Qt::QueuedConnection);
        }
    });
}
