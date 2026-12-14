#include "panels/LayerCompsPanel.h"

#include "Document.h"
#include "LayerComps.h"

#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QToolButton>
#include <QVBoxLayout>

LayerCompsPanel::LayerCompsPanel(QWidget* parent)
    : QWidget(parent)
{
    m_list = new QListWidget(this);
    m_list->setStyleSheet("QListWidget { background: #262626; border: none; } QListWidget::item { padding: 4px; }");
    auto mk = [this](const QString& text, const QString& tip) {
        auto* b = new QToolButton(this);
        b->setText(text);
        b->setToolTip(tip);
        b->setAutoRaise(true);
        return b;
    };
    m_prev = mk("◀", "Apply the previous layer comp");
    m_next = mk("▶", "Apply the next layer comp");
    m_update = mk("⟳", "Update the selected layer comp from the document as it is now");
    m_new = mk("+", "Create a new layer comp from the document as it is now");
    m_delete = mk("🗑", "Delete the selected layer comp");

    auto* bottom = new QHBoxLayout;
    bottom->setContentsMargins(4, 2, 4, 2);
    bottom->addWidget(m_prev);
    bottom->addWidget(m_next);
    bottom->addWidget(m_update);
    bottom->addStretch();
    bottom->addWidget(m_new);
    bottom->addWidget(m_delete);
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(0);
    lay->addWidget(m_list, 1);
    lay->addLayout(bottom);

    connect(m_list, &QListWidget::itemClicked, this, [this](QListWidgetItem*) {
        if (!m_doc || m_updating)
            return;
        const int c = currentComp();
        if (c >= 0)
            LayerComps::apply(m_doc, c);
        rebuild();
    });
    connect(m_list, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem*) {
        const int c = currentComp();
        if (!m_doc || c < 0)
            return;
        const QJsonObject o = LayerComps::at(m_doc, c);
        QString name = o.value("name").toString(), comment = o.value("comment").toString();
        int flags = o.value("flags").toInt(7);
        if (editDialog(name, comment, flags, false)) {
            LayerComps::setInfo(m_doc, c, name, comment, flags);
            rebuild();
        }
    });
    connect(m_new, &QToolButton::clicked, this, [this] {
        if (!m_doc)
            return;
        QString name = QString("Layer Comp %1").arg(LayerComps::count(m_doc) + 1), comment;
        int flags = LayerComps::Visibility | LayerComps::Position | LayerComps::Appearance;
        if (editDialog(name, comment, flags, true)) {
            LayerComps::create(m_doc, name, comment, flags);
            rebuild();
        }
    });
    connect(m_update, &QToolButton::clicked, this, [this] {
        if (m_doc && currentComp() >= 0)
            LayerComps::update(m_doc, currentComp());
    });
    connect(m_delete, &QToolButton::clicked, this, [this] {
        if (m_doc && currentComp() >= 0) {
            LayerComps::remove(m_doc, currentComp());
            rebuild();
        }
    });
    auto step = [this](int dir) {
        if (!m_doc || LayerComps::count(m_doc) == 0)
            return;
        const int n = LayerComps::count(m_doc);
        int c = LayerComps::lastApplied(m_doc);
        c = c < 0 ? (dir > 0 ? 0 : n - 1) : (c + dir + n) % n;
        LayerComps::apply(m_doc, c);
        rebuild();
    };
    connect(m_prev, &QToolButton::clicked, this, [step] { step(-1); });
    connect(m_next, &QToolButton::clicked, this, [step] { step(1); });
    rebuild();
}

void LayerCompsPanel::setDocument(Document* doc)
{
    m_doc = doc;
    rebuild();
}

int LayerCompsPanel::currentComp() const
{
    const int row = m_list->currentRow();
    return row <= 0 ? -1 : row - 1;
}

void LayerCompsPanel::rebuild()
{
    m_updating = true;
    const int keep = m_list->currentRow();
    m_list->clear();
    const bool has = m_doc;
    for (QToolButton* b : {m_prev, m_next, m_update, m_new, m_delete})
        b->setEnabled(has);
    if (m_doc) {
        auto* last = new QListWidgetItem("Last Document State", m_list);
        last->setToolTip("The document as you left it. Layer comps below are saved layouts; click one to apply it.");
        const int applied = LayerComps::lastApplied(m_doc);
        for (int i = 0; i < LayerComps::count(m_doc); ++i) {
            const QJsonObject o = LayerComps::at(m_doc, i);
            QString text = (i == applied ? QString::fromUtf8("▸ ") : QString("   ")) + o.value("name").toString();
            auto* it = new QListWidgetItem(text, m_list);
            QStringList what;
            const int f = o.value("flags").toInt(7);
            if (f & LayerComps::Visibility) what << "visibility";
            if (f & LayerComps::Position) what << "position";
            if (f & LayerComps::Appearance) what << "appearance (layer style)";
            QString tip = "Remembers " + what.join(", ") + ". Click to apply, double-click to edit.";
            if (!o.value("comment").toString().isEmpty())
                tip += "\n\n" + o.value("comment").toString();
            it->setToolTip(tip);
        }
        m_list->setCurrentRow(std::clamp(keep, 0, m_list->count() - 1));
    }
    m_updating = false;
}

bool LayerCompsPanel::editDialog(QString& name, QString& comment, int& flags, bool isNew)
{
    QDialog dlg(this);
    dlg.setWindowTitle(isNew ? "New Layer Comp" : "Layer Comp Options");
    auto* nameEdit = new QLineEdit(name, &dlg);
    auto* vis = new QCheckBox("Visibility", &dlg);
    auto* pos = new QCheckBox("Position", &dlg);
    auto* app = new QCheckBox("Appearance (Layer Style)", &dlg);
    vis->setChecked(flags & LayerComps::Visibility);
    pos->setChecked(flags & LayerComps::Position);
    app->setChecked(flags & LayerComps::Appearance);
    auto* commentEdit = new QPlainTextEdit(comment, &dlg);
    commentEdit->setFixedHeight(70);
    auto* form = new QFormLayout;
    form->addRow("Name:", nameEdit);
    auto* applyTo = new QVBoxLayout;
    applyTo->addWidget(vis);
    applyTo->addWidget(pos);
    applyTo->addWidget(app);
    form->addRow("Apply To Layers:", applyTo);
    form->addRow("Comment:", commentEdit);
    auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(box, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(box, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    auto* lay = new QVBoxLayout(&dlg);
    lay->addLayout(form);
    lay->addWidget(box);
    if (dlg.exec() != QDialog::Accepted)
        return false;
    name = nameEdit->text().trimmed().isEmpty() ? name : nameEdit->text().trimmed();
    comment = commentEdit->toPlainText();
    flags = (vis->isChecked() ? LayerComps::Visibility : 0) | (pos->isChecked() ? LayerComps::Position : 0)
            | (app->isChecked() ? LayerComps::Appearance : 0);
    return true;
}
