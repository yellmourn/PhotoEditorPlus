#include "dialogs/MissingFontsDialog.h"

#include "Document.h"
#include "Layer.h"
#include "TextEngine.h"
#include "tools/TextTool.h"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QFontComboBox>
#include <QFontDatabase>
#include <QGridLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>

#include <functional>

namespace {

void eachTextLayer(Layer* g, const std::function<void(Layer*)>& f)
{
    for (const auto& c : g->children) {
        if (c->text)
            f(c.get());
        if (c->isGroup)
            eachTextLayer(c.get(), f);
    }
}

} // namespace

QStringList MissingFontsDialog::missing(const Document* doc)
{
    QStringList out;
    eachTextLayer(doc->root(), [&](Layer* l) {
        for (const StyleRun& r : l->text->runs)
            if (r.length > 0 && !out.contains(r.style.family) && !QFontDatabase::hasFamily(r.style.family))
                out << r.style.family;
    });
    out.sort(Qt::CaseInsensitive);
    return out;
}

MissingFontsDialog::MissingFontsDialog(const QString& fileName, const QStringList& fonts, QWidget* parent) : QDialog(parent)
{
    setWindowTitle("Missing Fonts");
    auto* lay = new QVBoxLayout(this);
    auto* intro = new QLabel(QString("\"%1\" uses fonts that aren't installed on this computer. The text looks right until you "
                                     "edit it. Tick a font to use another one in its place.").arg(fileName), this);
    intro->setWordWrap(true);
    lay->addWidget(intro);
    auto* area = new QWidget(this);
    auto* grid = new QGridLayout(area);
    grid->setContentsMargins(0, 6, 0, 6);
    grid->addWidget(new QLabel("Missing font", area), 0, 0);
    grid->addWidget(new QLabel("Replace with", area), 0, 1);
    int row = 1;
    for (const QString& f : fonts) {
        auto* on = new QCheckBox(f, area);
        auto* box = new QFontComboBox(area);
        box->setCurrentFont(QFont("Arial"));
        box->setEnabled(false);
        connect(on, &QCheckBox::toggled, box, &QWidget::setEnabled);
        grid->addWidget(on, row, 0);
        grid->addWidget(box, row++, 1);
        m_boxes.insert(f, box);
    }
    grid->setColumnStretch(1, 1);
    if (fonts.size() > 8) {
        auto* scroll = new QScrollArea(this);
        scroll->setWidget(area);
        scroll->setWidgetResizable(true);
        scroll->setMinimumHeight(260);
        lay->addWidget(scroll);
    } else {
        lay->addWidget(area);
    }
    auto* note = new QLabel("You can do this later with Type > Fonts > Replace Missing Fonts.", this);
    note->setEnabled(false);
    lay->addWidget(note);
    auto* buttons = new QDialogButtonBox(this);
    auto* ok = buttons->addButton("Replace Ticked Fonts", QDialogButtonBox::AcceptRole);
    auto* keep = buttons->addButton("Keep As They Are", QDialogButtonBox::RejectRole);
    ok->setEnabled(false);
    keep->setDefault(true);
    for (QCheckBox* c : area->findChildren<QCheckBox*>())
        connect(c, &QCheckBox::toggled, this, [this, ok] { ok->setEnabled(!choices().isEmpty()); });
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    lay->addWidget(buttons);
    resize(480, sizeHint().height());
}

QMap<QString, QString> MissingFontsDialog::choices() const
{
    QMap<QString, QString> out;
    for (auto it = m_boxes.begin(); it != m_boxes.end(); ++it)
        if (it.value()->isEnabled())
            out.insert(it.key(), it.value()->currentFont().family());
    return out;
}

bool MissingFontsDialog::ask(Document* doc, QWidget* parent)
{
    const QStringList fonts = missing(doc);
    if (fonts.isEmpty())
        return false;
    MissingFontsDialog dlg(doc->displayName(), fonts, parent);
    return dlg.exec() == QDialog::Accepted && replace(doc, dlg.choices());
}

bool MissingFontsDialog::replace(Document* doc, const QMap<QString, QString>& fonts)
{
    bool any = false;
    eachTextLayer(doc->root(), [&](Layer* l) {
        TextData d = TextTool::currentData(l);
        bool changed = false;
        for (StyleRun& r : d.runs) {
            const auto it = fonts.constFind(r.style.family);
            if (it == fonts.constEnd())
                continue;
            applyCharField(r.style, CharField::Family, it.value());
            changed = true;
        }
        if (!changed)
            return;
        d.normalize();
        TextTool::renderInto(doc, l, d);
        l->text = std::make_shared<TextData>(d);
        any = true;
    });
    if (any) {
        doc->refresh();
        doc->commit("Replace Missing Fonts");
    }
    return any;
}
