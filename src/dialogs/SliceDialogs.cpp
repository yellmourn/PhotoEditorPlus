#include "dialogs/SliceDialogs.h"

#include "CanvasView.h"
#include "Document.h"
#include "ExportFiles.h"
#include "Layer.h"
#include "dialogs/ColorPickerDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QImageWriter>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QStackedWidget>
#include <QVBoxLayout>

#include <algorithm>

namespace SliceDialogs {

namespace {
QStringList formats()
{
    QStringList l{"PNG", "JPG", "GIF"};
    if (QImageWriter::supportedImageFormats().contains("webp"))
        l << "WEBP";
    return l;
}

QDialogButtonBox* buttons(QDialog* dlg, const QString& ok)
{
    auto* box = new QDialogButtonBox(QDialogButtonBox::Cancel, dlg);
    box->addButton(ok, QDialogButtonBox::AcceptRole);
    QObject::connect(box, &QDialogButtonBox::accepted, dlg, &QDialog::accept);
    QObject::connect(box, &QDialogButtonBox::rejected, dlg, &QDialog::reject);
    return box;
}
} // namespace

QVector<int> promote(CanvasView* view, SliceList* list)
{
    const auto cells = Slices::cells(view->document());
    QVector<int> out;
    for (int id : view->selectedSlices()) {
        if (id > 0) {
            out << id;
            continue;
        }
        for (const Slices::Cell& c : cells)
            if (c.slice < 0 && c.number == -id) {
                Slice s;
                s.id = list->nextId();
                s.rect = c.rect;
                list->items.push_back(s);
                out << s.id;
            }
    }
    return out;
}

void options(CanvasView* view, int id)
{
    Document* doc = view->document();
    SliceList l = Slices::list(doc);
    if (id < 0) {
        view->setSelectedSlices({id});
        const QVector<int> now = promote(view, &l);
        if (now.isEmpty())
            return;
        id = now.first();
    }
    const int at = l.indexOf(id);
    if (at < 0)
        return;
    Slice s = l.items[size_t(at)];
    const QRect r = Slices::rect(doc, s);

    QDialog dlg(view->window());
    dlg.setWindowTitle("Slice Options");
    auto* type = new QComboBox(&dlg);
    type->addItems({"Image", "No Image"});
    type->setCurrentIndex(s.image ? 0 : 1);
    auto* name = new QLineEdit(s.name, &dlg);
    name->setPlaceholderText("Made from the page's name and the slice's number");
    auto* url = new QLineEdit(s.url, &dlg);
    url->setPlaceholderText("Where a click goes, e.g. https://example.com");
    auto* target = new QComboBox(&dlg);
    target->setEditable(true);
    target->addItems({"", "_blank", "_self", "_parent", "_top"});
    target->setCurrentText(s.target);
    target->setToolTip("_blank opens the link in a new tab");
    auto* message = new QLineEdit(s.message, &dlg);
    message->setToolTip("Shown when the pointer rests on the picture");
    auto* alt = new QLineEdit(s.alt, &dlg);
    alt->setToolTip("Describes the picture for people who can't see it");
    auto* text = new QPlainTextEdit(s.text, &dlg);
    text->setPlaceholderText("Text shown in this part of the page (HTML works too)");
    text->setFixedHeight(90);
    auto* format = new QComboBox(&dlg);
    format->addItem("Same as the Page");
    format->addItems(formats());
    if (!s.format.isEmpty())
        format->setCurrentText(s.format.toUpper());
    auto* quality = new QSpinBox(&dlg);
    quality->setRange(0, 100);
    quality->setSpecialValueText("Same as the Page");
    quality->setSuffix("%");
    quality->setValue(s.quality);
    auto* x = new QSpinBox(&dlg);
    auto* y = new QSpinBox(&dlg);
    auto* w = new QSpinBox(&dlg);
    auto* h = new QSpinBox(&dlg);
    x->setRange(0, std::max(0, doc->width() - 1));
    y->setRange(0, std::max(0, doc->height() - 1));
    w->setRange(1, doc->width());
    h->setRange(1, doc->height());
    x->setValue(r.x());
    y->setValue(r.y());
    w->setValue(r.width());
    h->setValue(r.height());
    for (QSpinBox* b : {x, y, w, h}) {
        b->setSuffix(" px");
        b->setEnabled(!s.layer);
    }
    auto* bg = new QPushButton(&dlg);
    QColor color = s.background;
    auto show = [bg, &color] {
        bg->setText(color.isValid() ? color.name().toUpper() : "None");
        bg->setStyleSheet(color.isValid() ? QString("/*color*/background: %1; color: %2;").arg(color.name(), color.lightness() > 130 ? "#000" : "#fff") : QString());
    };
    show();
    auto* none = new QPushButton("Clear", &dlg);
    QObject::connect(bg, &QPushButton::clicked, &dlg, [&] {
        const QColor c = ColorPickerDialog::getColor(color.isValid() ? color : QColor(Qt::white), &dlg, "Slice Background");
        if (c.isValid())
            color = c;
        show();
    });
    QObject::connect(none, &QPushButton::clicked, &dlg, [&] {
        color = QColor();
        show();
    });

    auto* form = new QFormLayout;
    form->addRow("Slice Type:", type);
    auto* image = new QWidget(&dlg);
    auto* imageForm = new QFormLayout(image);
    imageForm->setContentsMargins(0, 0, 0, 0);
    imageForm->addRow("Name:", name);
    imageForm->addRow("URL:", url);
    imageForm->addRow("Target:", target);
    imageForm->addRow("Message Text:", message);
    imageForm->addRow("Alt Tag:", alt);
    imageForm->addRow("Format:", format);
    imageForm->addRow("Quality:", quality);
    auto* words = new QWidget(&dlg);
    auto* wordsLay = new QVBoxLayout(words);
    wordsLay->setContentsMargins(0, 0, 0, 0);
    wordsLay->addWidget(new QLabel("Text in this part of the page:", words));
    wordsLay->addWidget(text);
    wordsLay->addStretch();
    auto* pages = new QStackedWidget(&dlg);
    pages->addWidget(image);
    pages->addWidget(words);
    pages->setCurrentIndex(type->currentIndex());
    QObject::connect(type, &QComboBox::currentIndexChanged, pages, &QStackedWidget::setCurrentIndex);
    auto* size = new QFormLayout;
    auto pair = [&](QWidget* a, QWidget* b) {
        auto* row = new QHBoxLayout;
        row->addWidget(a);
        row->addWidget(b);
        return row;
    };
    size->addRow("X, Y:", pair(x, y));
    size->addRow("W, H:", pair(w, h));
    size->addRow("Background:", pair(bg, none));
    auto* lay = new QVBoxLayout(&dlg);
    lay->addLayout(form);
    lay->addWidget(pages);
    lay->addLayout(size);
    if (s.layer)
        lay->addWidget(new QLabel("This slice follows its layer. Promote it to change its size by hand.", &dlg));
    lay->addWidget(buttons(&dlg, "OK"));
    dlg.resize(460, dlg.sizeHint().height());
    if (dlg.exec() != QDialog::Accepted)
        return;
    s.image = type->currentIndex() == 0;
    s.name = name->text().trimmed();
    s.url = url->text().trimmed();
    s.target = target->currentText().trimmed();
    s.message = message->text();
    s.alt = alt->text();
    s.text = text->toPlainText();
    s.format = format->currentIndex() ? format->currentText().toLower() : QString();
    s.quality = quality->value();
    s.background = color;
    if (!s.layer)
        s.rect = QRect(x->value(), y->value(), w->value(), h->value()).intersected(QRect(QPoint(0, 0), doc->size()));
    l.items[size_t(at)] = s;
    view->setSelectedSlices({s.id});
    Slices::set(doc, l, "Slice Options");
}

void divide(CanvasView* view)
{
    Document* doc = view->document();
    SliceList l = Slices::list(doc);
    const QVector<int> sel = promote(view, &l);
    if (sel.isEmpty())
        return;
    QDialog dlg(view->window());
    dlg.setWindowTitle("Divide Slice");
    auto* down = new QSpinBox(&dlg);
    auto* across = new QSpinBox(&dlg);
    for (QSpinBox* b : {down, across})
        b->setRange(1, 200);
    down->setValue(2);
    auto* form = new QFormLayout;
    form->addRow("Slices Down (one below the other):", down);
    form->addRow("Slices Across (side by side):", across);
    auto* lay = new QVBoxLayout(&dlg);
    lay->addLayout(form);
    lay->addWidget(buttons(&dlg, "Divide"));
    if (dlg.exec() != QDialog::Accepted)
        return;
    for (int id : sel)
        if (const int at = l.indexOf(id); at >= 0)
            Slices::divide(l, id, Slices::rect(doc, l.items[size_t(at)]), down->value(), across->value());
    view->setSelectedSlices({});
    Slices::set(doc, l, "Divide Slice");
}

bool exportOptions(QWidget* parent, const Document* doc, bool hasSelected, Slices::WebOptions* o, bool* open)
{
    QSettings st;
    QDialog dlg(parent);
    dlg.setWindowTitle("Export Slices as Web Page");
    auto* folder = new QLineEdit(QDir::toNativeSeparators(o->folder), &dlg);
    auto* browse = new QPushButton("Browse…", &dlg);
    QObject::connect(browse, &QPushButton::clicked, &dlg, [&] {
        const QString f = QFileDialog::getExistingDirectory(&dlg, "Choose a Folder", folder->text());
        if (!f.isEmpty())
            folder->setText(QDir::toNativeSeparators(f));
    });
    auto* row = new QHBoxLayout;
    row->addWidget(folder, 1);
    row->addWidget(browse);
    auto* base = new QLineEdit(o->base, &dlg);
    auto* what = new QComboBox(&dlg);
    what->addItems({"Web Page and Pictures", "Pictures Only"});
    what->setCurrentIndex(st.value("slices/what", 0).toInt() == 1 ? 1 : 0);
    auto* layout = new QComboBox(&dlg);
    layout->addItems({"Modern (placed boxes)", "Table (for e-mail)"});
    layout->setCurrentIndex(st.value("slices/layout", 0).toInt() == 1 ? 1 : 0);
    auto* which = new QComboBox(&dlg);
    which->addItems({"All Slices", "Only the Slices I Made"});
    if (hasSelected)
        which->addItem("Selected Slices");
    auto* format = new QComboBox(&dlg);
    format->addItems(formats());
    format->setCurrentText(st.value("slices/format", "PNG").toString());
    auto* quality = new QSpinBox(&dlg);
    quality->setRange(1, 100);
    quality->setSuffix("%");
    quality->setValue(st.value("slices/quality", 80).toInt());
    auto* show = new QCheckBox("Open the page in the browser when it's done", &dlg);
    show->setChecked(st.value("slices/open", true).toBool());
    auto* info = new QLabel(&dlg);
    info->setStyleSheet("color: #9a9a9a;");
    auto refresh = [&] {
        const bool page = what->currentIndex() == 0;
        layout->setEnabled(page);
        show->setEnabled(page);
        quality->setEnabled(format->currentText() == "JPG" || format->currentText() == "WEBP");
        int n = 0, mine = 0;
        for (const Slices::Cell& c : Slices::cells(doc)) {
            ++n;
            mine += c.slice >= 0;
        }
        info->setText(QString(n == 1 ? "%1 slice on this page, %2 of them made by you." : "%1 slices on this page, %2 of them made by you.").arg(n).arg(mine));
    };
    for (QComboBox* c : {what, format})
        QObject::connect(c, &QComboBox::currentIndexChanged, &dlg, refresh);
    refresh();
    auto* form = new QFormLayout;
    form->addRow("Folder:", row);
    form->addRow("Name:", base);
    form->addRow("Save:", what);
    form->addRow("Layout:", layout);
    form->addRow("Slices:", which);
    form->addRow("Picture Format:", format);
    form->addRow("Quality:", quality);
    form->addRow("", show);
    auto* lay = new QVBoxLayout(&dlg);
    lay->addLayout(form);
    lay->addWidget(info);
    lay->addWidget(buttons(&dlg, "Export"));
    dlg.resize(520, dlg.sizeHint().height());
    if (dlg.exec() != QDialog::Accepted)
        return false;
    o->folder = QDir::fromNativeSeparators(folder->text().trimmed());
    o->base = ExportFiles::safeName(base->text().trimmed().isEmpty() ? QString("index") : base->text().trimmed());
    o->html = what->currentIndex() == 0;
    o->table = layout->currentIndex() == 1;
    o->which = which->currentIndex();
    o->format = format->currentText().toLower();
    o->quality = quality->value();
    *open = show->isChecked() && o->html;
    st.setValue("slices/what", what->currentIndex());
    st.setValue("slices/layout", layout->currentIndex());
    st.setValue("slices/format", format->currentText());
    st.setValue("slices/quality", quality->value());
    st.setValue("slices/open", show->isChecked());
    return !o->folder.isEmpty();
}

} // namespace SliceDialogs
