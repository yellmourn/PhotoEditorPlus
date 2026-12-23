#include "dialogs/VersionsDialog.h"

#include "Preferences.h"
#include "dialogs/MaskCanvas.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QListWidget>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QToolButton>
#include <QVBoxLayout>

namespace {

QString dayName(const QDate& d)
{
    const qint64 ago = d.daysTo(QDate::currentDate());
    if (ago == 0)
        return "Today";
    if (ago == 1)
        return "Yesterday";
    return QLocale().toString(d, ago < 300 ? "dddd, MMMM d" : "MMMM d, yyyy");
}

QIcon rowIcon(const QImage& img, const QSize& box, qreal dpr)
{
    QPixmap pm(box * dpr);
    pm.setDevicePixelRatio(dpr);
    pm.fill(QColor(38, 38, 38));
    if (!img.isNull()) {
        QPainter p(&pm);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        QSizeF s = QSizeF(img.size()).scaled(box, Qt::KeepAspectRatio);
        const QRectF r((box.width() - s.width()) / 2, (box.height() - s.height()) / 2, s.width(), s.height());
        p.fillRect(r, QColor(200, 200, 200));
        p.drawImage(r, img);
    }
    return QIcon(pm);
}

} // namespace

VersionsDialog::VersionsDialog(const QString& path, const QImage& current, QWidget* parent)
    : QDialog(parent), m_first(path), m_current(current)
{
    setWindowTitle("Version History");
    resize(1040, 680);
    auto* all = new QVBoxLayout(this);

    auto* top = new QHBoxLayout;
    top->addWidget(new QLabel("File:"));
    m_files = new QComboBox;
    m_files->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    QStringList files = Versions::instance()->files();
    if (!path.isEmpty()) {
        const QString clean = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
        files.removeAll(clean);
        files.prepend(clean);
    }
    for (const QString& f : files) {
        m_files->addItem(QFileInfo(f).fileName() + (QFileInfo::exists(f) ? "" : "  (file no longer there)"), f);
        m_files->setItemData(m_files->count() - 1, QDir::toNativeSeparators(f), Qt::ToolTipRole);
    }
    top->addWidget(m_files, 1);
    all->addLayout(top);

    auto* mid = new QHBoxLayout;
    m_list = new QListWidget;
    m_list->setFixedWidth(290);
    m_list->setIconSize(QSize(72, 54));
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_list->setContextMenuPolicy(Qt::CustomContextMenu);
    mid->addWidget(m_list);
    auto* right = new QVBoxLayout;
    m_canvas = new MaskCanvas;
    m_canvas->setView(MaskCanvas::Picture);
    m_canvas->setPanMode(true);
    right->addWidget(m_canvas, 1);
    m_info = new QLabel;
    m_info->setWordWrap(true);
    right->addWidget(m_info);
    auto* row = new QHBoxLayout;
    m_name = new QPushButton("Name…");
    m_keep = new QCheckBox("Keep for good");
    m_keep->setToolTip("This version is never cleaned up on its own");
    m_delete = new QPushButton("Delete");
    m_compare = new QPushButton("Hold to See the File Now");
    m_compare->setVisible(!current.isNull());
    row->addWidget(m_name);
    row->addWidget(m_keep);
    row->addWidget(m_delete);
    row->addStretch();
    row->addWidget(m_compare);
    right->addLayout(row);
    mid->addLayout(right, 1);
    all->addLayout(mid, 1);

    auto* bottom = new QHBoxLayout;
    m_use = new QLabel;
    m_use->setEnabled(false);
    bottom->addWidget(m_use);
    auto* cleanUp = new QToolButton;
    cleanUp->setText("Clean Up…");
    cleanUp->setAutoRaise(true);
    bottom->addWidget(cleanUp);
    bottom->addStretch();
    m_copy = new QPushButton("Open as a Copy");
    m_copy->setToolTip("Opens this version as a new document beside the file");
    m_back = new QPushButton("Go Back to This Version");
    m_back->setDefault(true);
    auto* close = new QPushButton("Close");
    bottom->addWidget(m_copy);
    bottom->addWidget(m_back);
    bottom->addWidget(close);
    all->addLayout(bottom);

    connect(close, &QPushButton::clicked, this, &QDialog::reject);
    connect(m_back, &QPushButton::clicked, this, [this] { finish(GoBack); });
    connect(m_copy, &QPushButton::clicked, this, [this] { finish(OpenCopy); });
    connect(m_files, &QComboBox::activated, this, [this](int i) { showFile(m_files->itemData(i).toString()); });
    connect(m_list, &QListWidget::currentRowChanged, this, [this] { showVersion(); });
    connect(m_list, &QListWidget::itemActivated, this, [this] { finish(OpenCopy); });
    connect(m_compare, &QPushButton::pressed, this, [this] { m_canvas->setPicture(m_current); });
    connect(m_compare, &QPushButton::released, this, [this] { showVersion(); });
    connect(cleanUp, &QToolButton::clicked, this, [this, cleanUp] { clean(cleanUp->mapToGlobal(QPoint(0, 0))); });
    connect(m_name, &QPushButton::clicked, this, [this] {
        const Versions::Version v = version();
        bool ok = false;
        const QString n = QInputDialog::getText(this, "Name This Version", "Name (a version with a name is kept for good):",
                                                QLineEdit::Normal, v.note, &ok);
        if (ok && !v.id.isEmpty())
            Versions::instance()->setNote(m_path, v.id, n.trimmed());
    });
    connect(m_keep, &QCheckBox::clicked, this, [this](bool on) {
        if (const auto v = version(); !v.id.isEmpty())
            Versions::instance()->setKeep(m_path, v.id, on);
    });
    connect(m_delete, &QPushButton::clicked, this, [this] {
        const auto v = version();
        if (v.id.isEmpty() || QMessageBox::question(this, "Version History", "Delete this version? This can't be undone.",
                                                    QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes)
            return;
        Versions::instance()->remove(m_path, v.id);
        refill();
    });
    connect(m_list, &QListWidget::customContextMenuRequested, this, [this](const QPoint& at) {
        if (!m_list->itemAt(at) || version().id.isEmpty())
            return;
        QMenu menu(this);
        menu.addAction(m_back->text(), m_back, &QPushButton::click);
        menu.addAction(m_copy->text(), m_copy, &QPushButton::click);
        menu.addSeparator();
        menu.addAction("Name…", m_name, &QPushButton::click);
        menu.addAction("Delete", m_delete, &QPushButton::click);
        menu.exec(m_list->viewport()->mapToGlobal(at));
    });
    connect(Versions::instance(), &Versions::changed, this, [this](const QString& p) {
        if (QDir::cleanPath(QFileInfo(p).absoluteFilePath()) == m_path)
            refill();
    });
    showFile(m_files->currentData().toString());
}

Versions::Version VersionsDialog::version() const
{
    const QListWidgetItem* it = m_list->currentItem();
    const int i = it ? it->data(Qt::UserRole).toInt() - 1 : -1;
    return i >= 0 && i < int(m_versions.size()) ? m_versions[size_t(i)] : Versions::Version{};
}

void VersionsDialog::showFile(const QString& path)
{
    m_path = path;
    m_compare->setVisible(!m_current.isNull() && !m_first.isEmpty()
                          && path == QDir::cleanPath(QFileInfo(m_first).absoluteFilePath()));
    m_list->clear();
    refill();
    m_canvas->fit();
}

void VersionsDialog::refill()
{
    const QString was = version().id;
    m_versions = m_path.isEmpty() ? std::vector<Versions::Version>{} : Versions::instance()->list(m_path);
    QSignalBlocker block(m_list);
    m_list->clear();
    QString day;
    int select = -1;
    for (size_t i = 0; i < m_versions.size(); ++i) {
        const Versions::Version& v = m_versions[i];
        if (const QString d = dayName(v.when.date()); d != day) {
            day = d;
            auto* head = new QListWidgetItem(day);
            head->setFlags(Qt::NoItemFlags);
            QFont f = font();
            f.setBold(true);
            head->setFont(f);
            m_list->addItem(head);
        }
        QString text = QLocale().toString(v.when.time(), QLocale::ShortFormat);
        if (!v.note.isEmpty())
            text = v.note + "\n" + text;
        else if (i == 0)
            text += "  (last save)";
        if (v.found)
            text += "\nbefore the first save here";
        if (v.keep)
            text += "\nkept for good";
        auto* it = new QListWidgetItem(rowIcon(Versions::instance()->preview(v), m_list->iconSize(), devicePixelRatioF()), text);
        it->setData(Qt::UserRole, int(i) + 1);
        m_list->addItem(it);
        if (select < 0 || v.id == was)
            select = m_list->count() - 1;
    }
    if (m_versions.empty()) {
        auto* none = new QListWidgetItem(!Preferences::get().keepVersions
                                             ? "Version history is turned off in\nPreferences > File Handling."
                                             : "No earlier versions yet.\nEvery save from now on is kept here.");
        none->setFlags(Qt::NoItemFlags);
        m_list->addItem(none);
    }
    m_list->setCurrentRow(select);
    showVersion();
    showUse();
}

void VersionsDialog::showVersion()
{
    const Versions::Version v = version();
    const bool any = !v.id.isEmpty();
    for (QWidget* w : std::initializer_list<QWidget*>{m_back, m_copy, m_name, m_keep, m_delete, m_compare})
        w->setEnabled(any);
    m_keep->setChecked(v.keep);
    if (!any) {
        m_canvas->setPicture(QImage());
        m_info->clear();
        return;
    }
    const QSize before = m_canvas->picture().size();
    const QImage img = Versions::instance()->preview(v);
    m_canvas->setPicture(img);
    if (img.size() != before)
        m_canvas->fit();
    QStringList about{QLocale().toString(v.when.date(), QLocale::LongFormat) + ", " + QLocale().toString(v.when.time(), QLocale::ShortFormat)};
    if (v.size.isValid() && !v.size.isEmpty())
        about << QString("%1 × %2 pixels").arg(v.size.width()).arg(v.size.height());
    if (v.layers > 0)
        about << (v.layers == 1 ? QString("1 layer") : QString("%1 layers").arg(v.layers));
    about << QLocale().formattedDataSize(v.bytes, 1, QLocale::DataSizeTraditionalFormat);
    m_info->setText(about.join("   ·   "));
}

void VersionsDialog::showUse()
{
    m_use->setText(QString("All versions together use %1 of %2 GB")
                       .arg(QLocale().formattedDataSize(Versions::instance()->totalBytes(), 1, QLocale::DataSizeTraditionalFormat))
                       .arg(Preferences::get().versionsMaxGB));
}

void VersionsDialog::clean(const QPoint& at)
{
    QMenu menu(this);
    QAction* one = menu.addAction("Delete All Versions of This File…");
    one->setEnabled(!m_versions.empty());
    QAction* every = menu.addAction("Delete All Versions of Every File…");
    QAction* chosen = menu.exec(at);
    if (!chosen)
        return;
    if (QMessageBox::question(this, "Version History",
                              (chosen == one ? QString("Delete every earlier version of \"%1\"?").arg(QFileInfo(m_path).fileName())
                                             : QString("Delete the earlier versions of every file?"))
                                  + "\n\nThe files themselves stay as they are. This can't be undone.",
                              QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes)
        return;
    if (chosen == every)
        Versions::instance()->removeEverything();
    else
        Versions::instance()->removeAll(m_path);
    refill();
}

void VersionsDialog::finish(Choice c)
{
    if (version().id.isEmpty())
        return;
    m_choice = c;
    accept();
}
