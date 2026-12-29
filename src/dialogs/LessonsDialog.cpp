#include "dialogs/LessonsDialog.h"

#include "../Document.h"
#include "../Tools.h"
#include "looks/Icons.h"

#include <QCheckBox>
#include <QHBoxLayout>
#include <QHash>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSettings>
#include <QVBoxLayout>

namespace {

QIcon iconOf(const Lesson& l)
{
    if (l.tool.isEmpty())
        return Icons::get(":/icons/info.svg");
    for (const ToolGroup& g : defaultToolGroups())
        for (const ToolVariant& v : g.items)
            if (v.name == l.tool)
                return Icons::get(v.iconPath);
    for (const ToolInfo& t : allTools())
        if (t.name == l.tool)
            return Icons::get(t.iconPath);
    return {};
}

} // namespace

LessonsDialog::LessonsDialog(bool canUseOwn, const QString& select, QWidget* parent)
    : QDialog(parent)
{
    setWindowTitle("Lessons");
    resize(820, 560);
    auto* lay = new QHBoxLayout(this);
    lay->setSpacing(18);
    auto* left = new QVBoxLayout;
    m_search = new QLineEdit(this);
    m_search->setPlaceholderText("Search lessons and tools");
    m_search->setClearButtonEnabled(true);
    m_list = new QListWidget(this);
    m_list->setIconSize(QSize(18, 18));
    m_list->setFixedWidth(330);
    m_search->setFixedWidth(330);
    left->addWidget(m_search);
    left->addWidget(m_list, 1);
    lay->addLayout(left);

    auto header = [&](const QString& t) {
        auto* i = new QListWidgetItem(t, m_list);
        i->setFlags(Qt::NoItemFlags);
        QFont f = font();
        f.setBold(true);
        i->setFont(f);
        i->setForeground(QColor(170, 170, 170));
    };
    auto add = [&](const Lesson& l) {
        auto* i = new QListWidgetItem(iconOf(l), Lessons::isDone(l.id) ? l.title + "   ✓" : l.title, m_list);
        i->setData(Qt::UserRole, l.id);
    };
    QString group;
    for (const Lesson& l : Lessons::lessons()) {
        if (l.group != group)
            header(group = l.group);
        add(l);
    }
    header("One tool at a time");
    for (const Lesson& l : Lessons::tools())
        add(l);

    auto* right = new QVBoxLayout;
    m_picture = new QLabel(this);
    m_picture->setFixedSize(420, 280);
    m_picture->setAlignment(Qt::AlignCenter);
    m_title = new QLabel(this);
    m_title->setStyleSheet("font-size: 18px; font-weight: 600;");
    m_title->setWordWrap(true);
    m_about = new QLabel(this);
    m_about->setWordWrap(true);
    m_about->setStyleSheet("font-size: 13px;");
    m_info = new QLabel(this);
    m_info->setStyleSheet("color: #a0a0a0;");
    m_practice = new QCheckBox("Use a practice picture", this);
    m_practice->setToolTip("Opens a picture made for this lesson in a new tab. Without it, the lesson runs on the picture that is open now.");
    m_practice->setChecked(!canUseOwn || QSettings().value("lessons/practice", true).toBool());
    m_practice->setVisible(canUseOwn);
    right->addWidget(m_picture);
    right->addWidget(m_title);
    right->addWidget(m_about);
    right->addWidget(m_info);
    right->addStretch(1);
    right->addWidget(m_practice);
    auto* buttons = new QHBoxLayout;
    buttons->addStretch(1);
    auto* cancel = new QPushButton("Close", this);
    m_start = new QPushButton("Start", this);
    m_start->setDefault(true);
    buttons->addWidget(cancel);
    buttons->addWidget(m_start);
    right->addLayout(buttons);
    lay->addLayout(right, 1);

    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(m_start, &QPushButton::clicked, this, [this, canUseOwn] {
        if (canUseOwn)
            QSettings().setValue("lessons/practice", m_practice->isChecked());
        accept();
    });
    connect(m_list, &QListWidget::itemDoubleClicked, m_start, &QPushButton::click);
    connect(m_list, &QListWidget::currentItemChanged, this, [this] { showCurrent(); });
    connect(m_search, &QLineEdit::textChanged, this, &LessonsDialog::filter);

    // The one asked for, or else the first one not done yet.
    QListWidgetItem* pick = nullptr;
    for (int r = 0; r < m_list->count(); ++r) {
        QListWidgetItem* i = m_list->item(r);
        const QString id = i->data(Qt::UserRole).toString();
        if (!id.isEmpty() && (select.isEmpty() ? !pick && !Lessons::isDone(id) : id == select))
            pick = i;
    }
    m_list->setCurrentItem(pick ? pick : m_list->item(1));
    m_list->scrollToItem(m_list->currentItem());
    showCurrent();
}

const Lesson* LessonsDialog::chosen() const
{
    const QListWidgetItem* i = m_list->currentItem();
    return i && !i->isHidden() ? Lessons::find(i->data(Qt::UserRole).toString()) : nullptr;
}

bool LessonsDialog::practice() const { return m_practice->isChecked(); }

void LessonsDialog::filter(const QString& words)
{
    const QStringList want = words.simplified().split(' ', Qt::SkipEmptyParts);
    QListWidgetItem *header = nullptr, *first = nullptr;
    for (int r = 0; r < m_list->count(); ++r) {
        QListWidgetItem* i = m_list->item(r);
        const Lesson* l = Lessons::find(i->data(Qt::UserRole).toString());
        if (!l) {
            header = i;
            header->setHidden(true);
            continue;
        }
        bool fits = true;
        for (const QString& w : want)
            fits = fits && (l->title + " " + l->about).contains(w, Qt::CaseInsensitive);
        i->setHidden(!fits);
        if (fits) {
            header->setHidden(false);
            if (!first || (!want.isEmpty() && !Lessons::find(first->data(Qt::UserRole).toString())->title.contains(words, Qt::CaseInsensitive)
                           && l->title.contains(words, Qt::CaseInsensitive)))
                first = i; // a match in the name comes before one in the description
        }
    }
    if (first)
        m_list->setCurrentItem(first);
    showCurrent();
}

void LessonsDialog::showCurrent()
{
    const Lesson* l = chosen();
    m_start->setEnabled(l);
    if (!l) {
        m_title->setText("Nothing found");
        m_about->clear();
        m_info->clear();
        m_picture->clear();
        return;
    }
    m_title->setText(l->title);
    m_about->setText(l->about);
    m_info->setText(QString("%1 steps, about %2 minute%3%4").arg(l->steps.size()).arg(l->minutes).arg(l->minutes == 1 ? "" : "s",
                                                             Lessons::isDone(l->id) ? ". Done before." : "."));
    static QHash<QString, QPixmap> previews;
    if (!previews.contains(l->picture))
        previews.insert(l->picture, QPixmap::fromImage(Lessons::practice(l->picture)->composite8().scaled(420, 280, Qt::KeepAspectRatio,
            l->picture == "pixels" || l->picture == "tiles" ? Qt::FastTransformation : Qt::SmoothTransformation)));
    m_picture->setPixmap(previews.value(l->picture));
}
