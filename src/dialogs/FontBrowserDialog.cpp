#include "dialogs/FontBrowserDialog.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QSettings>
#include <QSlider>
#include <QVBoxLayout>

namespace {
QStringList favourites()
{
    return QSettings().value("type/favouriteFonts").toStringList();
}

// Rough grouping from the name and the font database (fonts don't say what they are).
int kindOf(const QString& family)
{
    if (QFontDatabase::isFixedPitch(family))
        return 3; // monospaced
    const QString f = family.toLower();
    for (const char* w : {"script", "hand", "brush", "comic", "display", "decor", "stencil", "black", "gothic",
                          "symbol", "dings", "emoji"})
        if (f.contains(QLatin1String(w)))
            return 4; // script / display
    for (const char* w : {"serif", "times", "georgia", "garamond", "book", "roman", "cambria", "baskerville",
                          "palatino", "minion", "caslon", "bodoni", "didot", "century", "constantia"})
        if (f.contains(QLatin1String(w)) && !f.contains(QLatin1String("sans")))
            return 1; // serif
    return 2; // sans
}
} // namespace

FontBrowserDialog::FontBrowserDialog(const QString& current, QWidget* parent) : QDialog(parent), m_chosen(current)
{
    setWindowTitle("Font Browser");
    resize(560, 560);
    m_search = new QLineEdit(this);
    m_search->setPlaceholderText("Search fonts");
    m_search->setClearButtonEnabled(true);
    m_filter = new QComboBox(this);
    m_filter->addItems({"All Fonts", "Favourites", "Serif", "Sans Serif", "Monospaced", "Script & Display"});
    m_sample = new QLineEdit(QSettings().value("type/fontSample", "The quick brown fox").toString(), this);
    m_sample->setToolTip("Sample text shown in each font");
    m_size = new QSlider(Qt::Horizontal, this);
    m_size->setRange(10, 48);
    m_size->setValue(QSettings().value("type/fontSampleSize", 20).toInt());
    m_size->setFixedWidth(110);
    m_size->setToolTip("Sample size");
    m_list = new QListWidget(this);
    m_list->setUniformItemSizes(false);
    m_list->setStyleSheet("QListWidget::item { padding: 4px 6px; }");

    auto* top = new QHBoxLayout;
    top->addWidget(m_search, 1);
    top->addWidget(m_filter);
    auto* sample = new QHBoxLayout;
    sample->addWidget(new QLabel("Sample:", this));
    sample->addWidget(m_sample, 1);
    sample->addWidget(m_size);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    auto* hint = new QLabel(QString::fromUtf8("Press F (or double-click \u2606) to add a font to Favourites."), this);
    hint->setStyleSheet("color: #9a9a9a;");
    auto* lay = new QVBoxLayout(this);
    lay->addLayout(top);
    lay->addLayout(sample);
    lay->addWidget(m_list, 1);
    lay->addWidget(hint);
    lay->addWidget(buttons);

    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_search, &QLineEdit::textChanged, this, &FontBrowserDialog::refill);
    connect(m_filter, &QComboBox::currentIndexChanged, this, &FontBrowserDialog::refill);
    connect(m_sample, &QLineEdit::textChanged, this, [this](const QString& t) {
        QSettings().setValue("type/fontSample", t);
        refill();
    });
    connect(m_size, &QSlider::valueChanged, this, [this](int v) {
        QSettings().setValue("type/fontSampleSize", v);
        refill();
    });
    connect(m_list, &QListWidget::currentItemChanged, this, [this](QListWidgetItem* it) {
        if (it)
            m_chosen = it->data(Qt::UserRole).toString();
    });
    connect(m_list, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* it) {
        // Double-click: the star area toggles the favourite, anywhere else picks the font.
        const QRect r = m_list->visualItemRect(it);
        if (m_list->mapFromGlobal(QCursor::pos()).x() < r.left() + 28)
            toggleFavourite();
        else
            accept();
    });
    m_list->installEventFilter(this);
    refill();
}

bool FontBrowserDialog::eventFilter(QObject* o, QEvent* e)
{
    if (o == m_list && e->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(e)->key() == Qt::Key_F) {
        toggleFavourite();
        return true;
    }
    return QDialog::eventFilter(o, e);
}

void FontBrowserDialog::refill()
{
    const QString keep = m_chosen;
    const QString q = m_search->text().trimmed();
    const int filter = m_filter->currentIndex();
    const QStringList fav = favourites();
    const QString sample = m_sample->text().isEmpty() ? QStringLiteral("Aa") : m_sample->text();
    m_list->clear();
    QListWidgetItem* select = nullptr;
    for (const QString& family : QFontDatabase::families()) {
        if (QFontDatabase::isPrivateFamily(family))
            continue;
        if (!q.isEmpty() && !family.contains(q, Qt::CaseInsensitive))
            continue;
        const bool isFav = fav.contains(family);
        if (filter == 1 && !isFav)
            continue;
        if (filter >= 2 && kindOf(family) != filter - 1)
            continue;
        auto* it = new QListWidgetItem(QString::fromUtf8(isFav ? "\u2605  " : "\u2606  ") + family + "   \u2014   " + sample, m_list);
        QFont f(family);
        f.setPixelSize(m_size->value());
        it->setFont(f);
        it->setData(Qt::UserRole, family);
        it->setToolTip(family);
        if (family == keep)
            select = it;
    }
    if (select) {
        m_list->setCurrentItem(select);
        m_list->scrollToItem(select, QAbstractItemView::PositionAtCenter);
    }
}

void FontBrowserDialog::toggleFavourite()
{
    QListWidgetItem* it = m_list->currentItem();
    if (!it)
        return;
    const QString family = it->data(Qt::UserRole).toString();
    QStringList fav = favourites();
    if (fav.contains(family))
        fav.removeAll(family);
    else
        fav << family;
    QSettings().setValue("type/favouriteFonts", fav);
    refill();
}

QString FontBrowserDialog::pick(const QString& current, QWidget* parent)
{
    FontBrowserDialog dlg(current, parent);
    if (dlg.exec() != QDialog::Accepted)
        return {};
    return dlg.family();
}
