#include "PagesDialogs.h"

#include "Document.h"

#include <QButtonGroup>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QSettings>
#include <QSpinBox>
#include <QVBoxLayout>

AddPagesDialog::AddPagesDialog(const Document* d, QWidget* parent) : QDialog(parent), m_doc(d)
{
    setWindowTitle("Add Pages");
    m_count = new QSpinBox(this);
    m_count->setRange(1, 200);
    m_count->setValue(2);
    m_where = new QComboBox(this);
    m_where->addItems({"After page", "Before page", "At the end"});
    m_page = new QSpinBox(this);
    m_page->setRange(1, Pages::count(d));
    m_page->setValue(std::max(0, Pages::current(d)) + 1);
    m_master = new QComboBox(this);
    m_master->addItem("None", 0);
    if (d->hasPages())
        for (const DocPagePtr& m : d->pageList()->masters)
            m_master->addItem(m->name, QVariant::fromValue(m->id));
    m_master->setEnabled(m_master->count() > 1);
    auto* place = new QHBoxLayout;
    place->addWidget(m_where, 1);
    place->addWidget(m_page);
    auto* form = new QFormLayout;
    form->addRow("Pages:", m_count);
    form->addRow("Insert:", place);
    form->addRow("Master page:", m_master);
    auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(box, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(box, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_where, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int i) { m_page->setEnabled(i < 2); });
    auto* lay = new QVBoxLayout(this);
    lay->addLayout(form);
    lay->addSpacing(8);
    lay->addWidget(box);
    m_count->selectAll();
}

int AddPagesDialog::howMany() const { return m_count->value(); }

int AddPagesDialog::at() const
{
    return m_where->currentIndex() == 2 ? Pages::count(m_doc) : m_page->value() - (m_where->currentIndex() == 1 ? 1 : 0);
}

quint64 AddPagesDialog::master() const { return m_master->currentData().toULongLong(); }

ExportPagesDialog::ExportPagesDialog(const Document* d, QWidget* parent) : QDialog(parent), m_doc(d)
{
    setWindowTitle("Export Pages");
    setMinimumWidth(400);
    QSettings s;
    m_format = new QComboBox(this);
    m_format->addItems({"PDF, one file with all pages", "PNG, a picture for each page", "JPEG, a picture for each page"});
    m_format->setCurrentIndex(std::clamp(s.value("pages/format", 0).toInt(), 0, 2));

    m_which = new QButtonGroup(this);
    auto* all = new QRadioButton(QString("All %1 pages").arg(Pages::count(d)), this);
    const int now = Pages::current(d);
    auto* one = new QRadioButton(now < 0 ? QString("This page") : QString("This page (%1)").arg(now + 1), this);
    one->setEnabled(now >= 0);
    auto* some = new QRadioButton("Pages:", this);
    m_which->addButton(all, 0);
    m_which->addButton(one, 1);
    m_which->addButton(some, 2);
    all->setChecked(true);
    m_range = new QLineEdit(this);
    m_range->setPlaceholderText("for example 1-4, 7");
    connect(m_range, &QLineEdit::textEdited, some, [some] { some->setChecked(true); });
    auto* typed = new QHBoxLayout;
    typed->addWidget(some);
    typed->addWidget(m_range, 1);
    auto* which = new QVBoxLayout;
    which->addWidget(all);
    which->addWidget(one);
    which->addLayout(typed);

    m_layout = new QComboBox(this);
    m_layout->addItems({"One page at a time", "Facing pages side by side", "Booklet, ready to fold and staple"});
    m_quality = new QSpinBox(this);
    m_quality->setRange(1, 100);
    m_quality->setValue(s.value("jpegQuality", 92).toInt());
    m_qualityLabel = new QLabel("Quality:", this);
    m_note = new QLabel(this);
    m_note->setWordWrap(true);
    m_note->setStyleSheet("color: #a0a0a0;");
    m_note->setMinimumHeight(m_note->fontMetrics().height() * 3);
    m_note->setAlignment(Qt::AlignTop | Qt::AlignLeft);

    auto* form = new QFormLayout;
    form->addRow("Format:", m_format);
    form->addRow("Pages:", which);
    form->addRow("Layout:", m_layout);
    form->addRow(m_qualityLabel, m_quality);
    auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_ok = box->button(QDialogButtonBox::Ok);
    m_ok->setText("Export…");
    connect(box, &QDialogButtonBox::accepted, this, [this] {
        QSettings().setValue("pages/format", m_format->currentIndex());
        if (format() == Jpeg)
            QSettings().setValue("jpegQuality", m_quality->value());
        accept();
    });
    connect(box, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto* lay = new QVBoxLayout(this);
    lay->addLayout(form);
    lay->addWidget(m_note);
    lay->addWidget(box);
    connect(m_format, qOverload<int>(&QComboBox::currentIndexChanged), this, &ExportPagesDialog::update);
    connect(m_layout, qOverload<int>(&QComboBox::currentIndexChanged), this, &ExportPagesDialog::update);
    connect(m_which, &QButtonGroup::idToggled, this, &ExportPagesDialog::update);
    connect(m_range, &QLineEdit::textChanged, this, &ExportPagesDialog::update);
    update();
}

ExportPagesDialog::Format ExportPagesDialog::format() const { return Format(m_format->currentIndex()); }
Pages::Layout ExportPagesDialog::layout() const { return Pages::Layout(m_layout->currentIndex()); }
int ExportPagesDialog::quality() const { return m_quality->value(); }

std::vector<int> ExportPagesDialog::pages() const
{
    if (m_which->checkedId() == 1)
        return {std::max(0, Pages::current(m_doc))};
    return Pages::parseRange(m_which->checkedId() == 2 ? m_range->text() : QString("1-"), Pages::count(m_doc));
}

void ExportPagesDialog::choose(Format f, Pages::Layout l, const QString& range)
{
    m_format->setCurrentIndex(f);
    m_layout->setCurrentIndex(int(l));
    m_range->setText(range);
    m_which->button(range.isEmpty() ? 0 : 2)->setChecked(true);
}

void ExportPagesDialog::update()
{
    const std::vector<int> chosen = pages();
    m_quality->setVisible(format() == Jpeg);
    m_qualityLabel->setVisible(format() == Jpeg);
    m_ok->setEnabled(!chosen.empty());
    QString note;
    if (chosen.empty()) {
        note = QString("Type page numbers between 1 and %1, for example 1-4, 7.").arg(Pages::count(m_doc));
    } else if (layout() == Pages::Layout::Booklet) {
        const int sheets = int(chosen.size() + 3) / 4, blank = sheets * 4 - int(chosen.size());
        note = QString("%1 %2 of paper with two pages on each side. Print on both sides, flipped on the short edge, then fold in the middle.")
                   .arg(sheets).arg(sheets == 1 ? "sheet" : "sheets");
        if (blank)
            note += QString(" %1 %2 at the end stay empty.").arg(blank).arg(blank == 1 ? "page" : "pages").replace("page at the end stay", "page at the end stays");
    } else {
        const size_t n = Pages::sheets(m_doc, chosen, layout()).size();
        note = format() == Pdf ? QString("A PDF with %1 %2.").arg(n).arg(n == 1 ? "page" : "pages")
                               : QString("%1 %2, numbered in order.").arg(n).arg(n == 1 ? "picture" : "pictures");
    }
    m_note->setText(note);
}
