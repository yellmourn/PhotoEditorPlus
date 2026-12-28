#include "dialogs/AboutDialog.h"

#include "Licenses.h"
#include "looks/Look.h"

#include <QDialogButtonBox>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSplitter>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

static QString link(const QString& target, const QString& text)
{
    return QString("<a href=\"%1\" style=\"color: %2;\">%3</a>").arg(target.toHtmlEscaped(), Look::light() ? "#0a5cad" : "#6cb0ff", text.toHtmlEscaped());
}

AboutDialog::AboutDialog(QWidget* parent) : QDialog(parent, Qt::Dialog | Qt::FramelessWindowHint)
{
    setObjectName("About");
    setWindowTitle("About PhotoEditorPlus");
    setAttribute(Qt::WA_TranslucentBackground); // for the round corners
    setStyleSheet("QDialog#About { background: transparent; }");
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSizeConstraint(QLayout::SetFixedSize);
    auto* card = new QFrame(this);
    card->setObjectName("AboutCard");
    card->setFixedWidth(560);
    card->setStyleSheet("QFrame#AboutCard { background: #2b2b2b; border: 1px solid #4a4a4a; border-radius: 12px; }");
    outer->addWidget(card);
    auto* all = new QVBoxLayout(card);
    all->setContentsMargins(28, 24, 28, 26);
    all->setSpacing(0);

    auto label = [&](const QString& text, const QString& sheet = QString()) {
        auto* l = new QLabel(text, card);
        l->setWordWrap(true);
        l->setStyleSheet("QLabel { font-size: 13px; " + sheet + " }");
        return l;
    };
    auto* top = new QHBoxLayout;
    top->setSpacing(16);
    auto* icon = new QLabel(card);
    icon->setPixmap(QIcon(":/icons/app.png").pixmap(QSize(72, 72), devicePixelRatioF()));
    top->addWidget(icon);
    auto* names = new QVBoxLayout;
    names->setSpacing(3);
    names->addStretch();
    names->addWidget(label("PhotoEditorPlus", "font-size: 25px; font-weight: 600;"));
    names->addWidget(label(QString("%1 Release").arg(APP_VERSION), "color: #a8a8a8;"));
    names->addStretch();
    top->addLayout(names, 1);
    auto* close = new QToolButton(card);
    close->setText("✕");
    close->setToolTip("Close");
    close->setAccessibleName("Close");
    close->setAutoRaise(true);
    close->setFixedSize(28, 28);
    connect(close, &QToolButton::clicked, this, &QDialog::accept);
    top->addWidget(close, 0, Qt::AlignTop);
    all->addLayout(top);

    all->addSpacing(30);
    all->addWidget(label("Created by <b>Jason Pieper</b>", "font-size: 15px;"));
    all->addSpacing(6);
    all->addWidget(label("Coding by <b>Claude</b>, the AI made by Anthropic", "font-size: 15px;"));
    all->addSpacing(26);
    all->addWidget(label(QString("Built with Qt %1 and the work of many open-source projects: Little CMS, LibRaw, FFmpeg, PDFium, G'MIC, "
                                 "libmypaint, Hunspell, ONNX Runtime, stable-diffusion.cpp and more.").arg(qVersion()), "color: #a8a8a8;"));
    all->addSpacing(6);
    auto* others = label(link("others", "Click here for the licenses of everything used in this program"));
    all->addWidget(others);
    all->addSpacing(26);
    all->addWidget(label("© 2026 Jason Pieper. Free software under the GNU General Public License, version 3 (GPL 3.0). "
                         "You may use, share and change it under the terms of that license. It comes without any warranty."));
    all->addSpacing(6);
    auto* own = label(link("own", "Click here for the program's license"));
    all->addWidget(own);
    all->addSpacing(4);
    auto* source = label(link("https://github.com/yellmourn/PhotoEditorPlus", "Source code"));
    source->setOpenExternalLinks(true);
    all->addWidget(source);
    for (QLabel* l : {others, own})
        connect(l, &QLabel::linkActivated, this, [this](const QString& what) { showLicenses(what == "others"); });
    for (QLabel* l : {others, own, source}) // also with the Tab key
        l->setTextInteractionFlags(Qt::LinksAccessibleByMouse | Qt::LinksAccessibleByKeyboard);
}

void AboutDialog::showLicenses(bool others)
{
    LicensesDialog dlg(this);
    dlg.showItem(others ? 1 : 0);
    dlg.exec();
}

// No title bar: the card itself moves the window.
void AboutDialog::mousePressEvent(QMouseEvent* e) { m_grab = e->globalPosition().toPoint() - pos(); }

void AboutDialog::mouseMoveEvent(QMouseEvent* e)
{
    if (e->buttons() & Qt::LeftButton)
        move(e->globalPosition().toPoint() - m_grab);
}

LicensesDialog::LicensesDialog(QWidget* parent) : QDialog(parent)
{
    setWindowTitle("Licenses");
    resize(980, 660);
    setMinimumSize(560, 360);
    auto* all = new QVBoxLayout(this);
    all->setContentsMargins(14, 14, 14, 12);
    all->setSpacing(10);
    auto* split = new QSplitter(this);
    split->setChildrenCollapsible(false);
    all->addWidget(split, 1);
    m_list = new QTreeWidget(split);
    m_list->setHeaderHidden(true);
    m_list->setAccessibleName("Everything with a license");
    m_list->setStyleSheet("QTreeWidget::item { padding: 3px 0; }");
    auto* side = new QWidget(split);
    auto* v = new QVBoxLayout(side);
    v->setContentsMargins(8, 0, 0, 0);
    v->setSpacing(10);
    m_about = new QLabel(side);
    m_about->setWordWrap(true);
    m_about->setTextFormat(Qt::RichText);
    m_about->setOpenExternalLinks(true);
    m_about->setTextInteractionFlags(Qt::TextBrowserInteraction);
    v->addWidget(m_about);
    m_text = new QPlainTextEdit(side);
    m_text->setReadOnly(true);
    m_text->setAccessibleName("License text");
    QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont); // (many of the texts are laid out with spaces)
    mono.setPointSize(9);
    m_text->setFont(mono);
    v->addWidget(m_text, 1);
    split->setStretchFactor(1, 1);
    split->setSizes({320, 640});

    QTreeWidgetItem* group = nullptr;
    int index = 0;
    for (const Licenses::Item& i : Licenses::items()) {
        if (!group || group->text(0) != i.group) {
            group = new QTreeWidgetItem(m_list, {i.group});
            group->setFlags(Qt::ItemIsEnabled);
            QFont bold = group->font(0);
            bold.setBold(true);
            group->setFont(0, bold);
        }
        auto* it = new QTreeWidgetItem(group, {i.name});
        it->setToolTip(0, i.name + ": " + i.license);
        it->setData(0, Qt::UserRole, index++);
    }
    m_list->expandAll();
    connect(m_list, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* it) {
        if (!it || !it->data(0, Qt::UserRole).isValid())
            return;
        const Licenses::Item& i = Licenses::items()[size_t(it->data(0, Qt::UserRole).toInt())];
        m_about->setText(QString("<p style=\"font-size: 17px; font-weight: 600; margin: 0 0 6px 0;\">%1</p><p style=\"margin: 0 0 6px 0;\">%2</p>"
                                 "<p style=\"margin: 0;\"><b>License:</b> %3<br>%4</p>")
                             .arg(i.name.toHtmlEscaped(), i.what.toHtmlEscaped(), i.license.toHtmlEscaped(), link(i.url, i.url)));
        const QString text = Licenses::text(i);
        m_text->setPlainText(text.isEmpty() ? "The license is on the web page above." : text);
    });
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    all->addWidget(buttons);
    showItem(0);
}

void LicensesDialog::showItem(int index)
{
    for (QTreeWidgetItemIterator it(m_list); *it; ++it)
        if ((*it)->data(0, Qt::UserRole).isValid() && (*it)->data(0, Qt::UserRole).toInt() == index) {
            m_list->setCurrentItem(*it);
            m_list->scrollToItem((*it)->parent());
        }
}
