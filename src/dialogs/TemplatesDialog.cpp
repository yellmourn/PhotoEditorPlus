#include "dialogs/TemplatesDialog.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QSettings>
#include <QVBoxLayout>

namespace {

const QSize kTile(160, 160);

QIcon tile(const QImage& img, qreal dpr)
{
    QPixmap pm(kTile * dpr);
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    const QSizeF s = QSizeF(img.size()).scaled(QSizeF(kTile), Qt::KeepAspectRatio);
    if (!img.isNull())
        p.drawImage(QRectF((kTile.width() - s.width()) / 2, (kTile.height() - s.height()) / 2, s.width(), s.height()), img);
    p.end();
    QIcon icon(pm);
    icon.addPixmap(pm, QIcon::Selected); // not tinted blue
    return icon;
}

} // namespace

TemplatesDialog::TemplatesDialog(QWidget* parent) : QDialog(parent)
{
    setWindowTitle("New from Template");
    resize(1130, 720);
    auto* all = new QHBoxLayout(this);
    all->setContentsMargins(0, 0, 0, 0);
    all->setSpacing(0);

    m_kinds = new QListWidget(this);
    m_kinds->setFixedWidth(190);
    m_kinds->setStyleSheet("QListWidget { background: #2b2b2b; border: none; font-size: 13px; padding: 14px 6px; outline: 0; }"
                           "QListWidget::item { color: #d0d0d0; padding: 8px 12px; border-radius: 4px; }"
                           "QListWidget::item:hover { background: #353535; }"
                           "QListWidget::item:selected { background: #1473e6; color: white; }");
    all->addWidget(m_kinds);

    auto* mid = new QVBoxLayout;
    mid->setContentsMargins(18, 16, 12, 12);
    mid->setSpacing(10);
    m_search = new QLineEdit(this);
    m_search->setPlaceholderText("Search templates");
    m_search->setClearButtonEnabled(true);
    mid->addWidget(m_search);
    m_list = new QListWidget(this);
    m_list->setViewMode(QListView::IconMode);
    m_list->setMovement(QListView::Static);
    m_list->setResizeMode(QListView::Adjust);
    m_list->setIconSize(kTile);
    m_list->setGridSize(QSize(181, 212));
    m_list->setUniformItemSizes(true);
    m_list->setWordWrap(true);
    m_list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_list->setContextMenuPolicy(Qt::CustomContextMenu);
    m_list->setStyleSheet("QListWidget { background: transparent; border: none; font-size: 12px; outline: 0; }"
                          "QListWidget::item { color: #d8d8d8; border: 2px solid transparent; border-radius: 4px; padding: 6px 2px; }"
                          "QListWidget::item:hover { background: #3a3a3a; }"
                          "QListWidget::item:selected { background: #3a3a3a; border: 2px solid #2d7de0; color: white; }");
    mid->addWidget(m_list, 1);
    m_none = new QLabel("No templates here yet. Open a picture or design of yours and choose File > Templates > Save as Template.", this);
    m_none->setWordWrap(true);
    m_none->setAlignment(Qt::AlignHCenter | Qt::AlignTop);
    m_none->setStyleSheet("color: #a0a0a0; font-size: 13px; padding: 60px;");
    m_none->hide();
    mid->addWidget(m_none, 1);
    all->addLayout(mid, 1);

    auto* side = new QWidget(this);
    side->setObjectName("details");
    side->setFixedWidth(330);
    side->setStyleSheet("#details { background: #323232; }");
    auto* r = new QVBoxLayout(side);
    r->setContentsMargins(20, 20, 20, 18);
    r->setSpacing(8);
    m_preview = new QLabel(side);
    m_preview->setAlignment(Qt::AlignCenter);
    m_preview->setMinimumSize(290, 200);
    m_preview->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Expanding);
    r->addWidget(m_preview, 1);
    m_name = new QLabel(side);
    m_name->setStyleSheet("font-size: 17px; font-weight: 600; color: white;");
    m_name->setWordWrap(true);
    m_size = new QLabel(side);
    m_size->setStyleSheet("color: #a8a8a8;");
    m_about = new QLabel(side);
    m_about->setWordWrap(true);
    r->addWidget(m_name);
    r->addWidget(m_size);
    r->addWidget(m_about);
    auto* tip = new QLabel("Everything stays editable. Double-click a picture with the Move tool to put your own photo in, "
                           "and double-click words with the Type tool to change them.", side);
    tip->setWordWrap(true);
    tip->setStyleSheet("color: #a8a8a8; font-size: 11px;");
    r->addSpacing(4);
    r->addWidget(tip);
    r->addSpacing(8);
    auto* buttons = new QHBoxLayout;
    m_delete = new QPushButton("Delete", side);
    m_delete->setAutoDefault(false);
    auto* cancel = new QPushButton("Cancel", side);
    cancel->setAutoDefault(false);
    m_create = new QPushButton("Create", side);
    m_create->setDefault(true);
    buttons->addWidget(m_delete);
    buttons->addStretch();
    buttons->addWidget(cancel);
    buttons->addWidget(m_create);
    r->addLayout(buttons);
    all->addWidget(side);

    connect(m_kinds, &QListWidget::currentRowChanged, this, &TemplatesDialog::refill);
    connect(m_search, &QLineEdit::textChanged, this, &TemplatesDialog::refill);
    connect(m_list, &QListWidget::currentRowChanged, this, &TemplatesDialog::show);
    connect(m_list, &QListWidget::itemDoubleClicked, this, [this] { accept(); });
    connect(m_list, &QListWidget::customContextMenuRequested, this, &TemplatesDialog::menu);
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(m_create, &QPushButton::clicked, this, &QDialog::accept);
    connect(m_delete, &QPushButton::clicked, this, [this] {
        if (QMessageBox::question(this, "Delete Template", QString("Delete your template \"%1\"?").arg(m_chosen.name)) != QMessageBox::Yes)
            return;
        Templates::removeOwn(m_chosen);
        reload();
    });
    connect(this, &QDialog::accepted, this, [this] {
        if (m_kinds->currentItem())
            QSettings().setValue("templates/kind", m_kinds->currentItem()->text());
    });

    m_kinds->addItems(QStringList{"All"} + Templates::categories() + QStringList{"My Templates"});
    const auto last = m_kinds->findItems(QSettings().value("templates/kind").toString(), Qt::MatchExactly);
    m_all = Templates::all();
    m_kinds->setCurrentItem(last.isEmpty() ? m_kinds->item(0) : last.first());
    m_list->setFocus();
}

void TemplatesDialog::reload()
{
    m_all = Templates::all();
    refill();
}

void TemplatesDialog::refill()
{
    const QString kind = m_kinds->currentItem() ? m_kinds->currentItem()->text() : "All";
    const QStringList words = m_search->text().split(' ', Qt::SkipEmptyParts);
    m_shown.clear();
    for (const Templates::Info& t : m_all) {
        const QString about = t.name + " " + t.category + " " + t.about;
        bool ok = !words.isEmpty() || kind == "All" || t.category == kind; // searching looks everywhere
        for (const QString& w : words)
            ok = ok && about.contains(w, Qt::CaseInsensitive);
        if (ok)
            m_shown.push_back(t);
    }
    QSignalBlocker block(m_list);
    m_list->clear();
    for (const Templates::Info& t : m_shown) {
        auto* it = new QListWidgetItem(tile(Templates::preview(t), devicePixelRatioF()), t.name + "\n" + t.sizeText, m_list);
        it->setTextAlignment(Qt::AlignHCenter | Qt::AlignTop);
        it->setToolTip(t.about);
    }
    m_none->setText(words.isEmpty() ? "No templates here yet. Open a picture or design of yours and choose File > Templates > Save as Template."
                                    : "Nothing found.");
    m_none->setVisible(m_shown.empty());
    m_list->setVisible(!m_shown.empty());
    if (!m_shown.empty())
        m_list->setCurrentRow(0);
    show(m_shown.empty() ? -1 : 0);
}

void TemplatesDialog::show(int row)
{
    const bool on = row >= 0 && row < int(m_shown.size());
    m_chosen = on ? m_shown[size_t(row)] : Templates::Info();
    m_picture = on ? Templates::preview(m_chosen) : QImage();
    m_name->setText(m_chosen.name);
    m_size->setText(m_chosen.sizeText);
    m_about->setText(m_chosen.about);
    m_create->setEnabled(on);
    m_delete->setVisible(on && m_chosen.own);
    drawPreview();
}

void TemplatesDialog::drawPreview()
{
    if (m_picture.isNull()) {
        m_preview->clear();
        return;
    }
    const qreal dpr = devicePixelRatioF();
    QPixmap pm = QPixmap::fromImage(m_picture.scaled(m_preview->size() * dpr, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    pm.setDevicePixelRatio(dpr);
    m_preview->setPixmap(pm);
}

void TemplatesDialog::resizeEvent(QResizeEvent* e)
{
    QDialog::resizeEvent(e);
    QMetaObject::invokeMethod(this, [this] { drawPreview(); }, Qt::QueuedConnection);
}

void TemplatesDialog::menu(const QPoint& at)
{
    if (!m_list->itemAt(at))
        return;
    QMenu m(this);
    m.addAction("Create", this, &QDialog::accept);
    if (m_chosen.own)
        m.addAction("Delete…", m_delete, &QPushButton::click);
    m.exec(m_list->viewport()->mapToGlobal(at));
}
