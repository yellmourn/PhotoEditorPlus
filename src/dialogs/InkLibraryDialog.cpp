#include "dialogs/InkLibraryDialog.h"

#include "Channels.h"

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QSettings>
#include <QVBoxLayout>

#include <algorithm>
#include <climits>

namespace InkLibraryDialog {

namespace {
QIcon chip(const QColor& c)
{
    QPixmap pm(44, 20);
    pm.fill(c);
    QPainter p(&pm);
    p.setPen(QColor(0x11, 0x11, 0x11));
    p.drawRect(0, 0, pm.width() - 1, pm.height() - 1);
    p.end();
    QIcon icon(pm);
    icon.addPixmap(pm, QIcon::Selected);
    return icon;
}
} // namespace

bool pick(QWidget* parent, const QColor& current, InkLibraries::Ink& chosen)
{
    QDialog dlg(parent);
    dlg.setWindowTitle("Color Libraries");
    dlg.resize(460, 480);
    auto* outer = new QHBoxLayout(&dlg);
    auto* lay = new QVBoxLayout;
    outer->addLayout(lay, 1);
    auto* books = new QComboBox(&dlg);
    books->setObjectName("inkBook");
    auto* find = new QLineEdit(&dlg);
    find->setObjectName("inkFind");
    find->setPlaceholderText("Type an ink's number or name");
    find->setClearButtonEnabled(true);
    auto* inks = new QListWidget(&dlg);
    inks->setObjectName("inkList");
    inks->setIconSize(QSize(44, 20));
    inks->setUniformItemSizes(true);
    auto* empty = new QLabel("No ink libraries were found. Photoshop's color books are used when Photoshop is on this PC. "
                             "With Load Library you can add a color book (.acb), a swatch exchange file (.ase) or a named "
                             "color profile (.icc) from your ink maker or printer.", &dlg);
    empty->setWordWrap(true);
    empty->setAlignment(Qt::AlignTop);
    auto* info = new QLabel(&dlg);
    lay->addWidget(books);
    lay->addWidget(find);
    lay->addWidget(inks, 1);
    lay->addWidget(empty, 1);
    lay->addWidget(info);

    auto* side = new QDialogButtonBox(Qt::Vertical, &dlg);
    auto* ok = side->addButton(QDialogButtonBox::Ok);
    side->addButton(QDialogButtonBox::Cancel);
    auto* load = side->addButton("Load Library…", QDialogButtonBox::ActionRole);
    outer->addWidget(side);
    QObject::connect(side, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    QObject::connect(side, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    QObject::connect(inks, &QListWidget::itemDoubleClicked, &dlg, &QDialog::accept);

    InkLibraries::Book book;
    auto filter = [&] {
        const QString want = find->text().simplified();
        QListWidgetItem* first = nullptr;
        for (int i = 0; i < inks->count(); ++i) {
            QListWidgetItem* it = inks->item(i);
            it->setHidden(!want.isEmpty() && !it->text().contains(want, Qt::CaseInsensitive));
            if (!it->isHidden() && !first)
                first = it;
        }
        if (!inks->currentItem() || inks->currentItem()->isHidden())
            inks->setCurrentItem(first);
        if (inks->currentItem())
            inks->scrollToItem(inks->currentItem(), QAbstractItemView::PositionAtCenter);
    };
    auto showInk = [&] {
        const QListWidgetItem* it = inks->currentItem();
        ok->setEnabled(it != nullptr);
        if (!it) {
            info->clear();
            return;
        }
        const QColor c = book.inks[size_t(it->data(Qt::UserRole).toInt())].color;
        double L, a, b;
        Channels::rgbToLab(c.red(), c.green(), c.blue(), L, a, b);
        info->setText(QString("Lab %1, %2, %3     RGB %4, %5, %6").arg(qRound(L)).arg(qRound(a)).arg(qRound(b))
                          .arg(c.red()).arg(c.green()).arg(c.blue()));
    };
    auto open = [&] {
        inks->clear();
        InkLibraries::read(books->currentData().toString(), book);
        int nearest = -1, best = INT_MAX;
        for (int i = 0; i < int(book.inks.size()); ++i) {
            const auto& ink = book.inks[size_t(i)];
            auto* it = new QListWidgetItem(chip(ink.color), ink.name, inks);
            it->setData(Qt::UserRole, i);
            const int dr = ink.color.red() - current.red(), dg = ink.color.green() - current.green(),
                      db = ink.color.blue() - current.blue();
            if (const int d = dr * dr * 3 + dg * dg * 6 + db * db; current.isValid() && d < best) {
                best = d;
                nearest = i;
            }
        }
        inks->setCurrentRow(std::max(0, nearest)); // like Photoshop: start at the closest ink
        filter();
        showInk();
    };
    auto refill = [&](const QString& path) {
        books->clear();
        for (const InkLibraries::Entry& e : InkLibraries::list())
            books->addItem(e.title, e.path);
        const bool any = books->count() > 0;
        books->setVisible(any);
        find->setVisible(any);
        inks->setVisible(any);
        info->setVisible(any);
        empty->setVisible(!any);
        books->setCurrentIndex(std::max(0, books->findData(path)));
        open();
    };
    QObject::connect(books, qOverload<int>(&QComboBox::activated), &dlg, open);
    QObject::connect(find, &QLineEdit::textChanged, &dlg, filter);
    QObject::connect(inks, &QListWidget::currentItemChanged, &dlg, showInk);
    QObject::connect(load, &QPushButton::clicked, &dlg, [&] {
        const QStringList files = QFileDialog::getOpenFileNames(&dlg, "Load Library", QString(), InkLibraries::fileFilter());
        if (files.isEmpty())
            return;
        QStringList errors;
        InkLibraries::importFiles(files, &errors);
        refill(InkLibraries::userFolder() + "/" + QFileInfo(files.last()).fileName());
        if (!errors.isEmpty())
            QMessageBox::information(&dlg, "Load Library", "These files are not ink or color libraries:\n" + errors.join("\n"));
    });
    refill(QSettings().value("color/inkLibrary").toString());
    find->setFocus();

    if (dlg.exec() != QDialog::Accepted || !inks->currentItem())
        return false;
    chosen = book.inks[size_t(inks->currentItem()->data(Qt::UserRole).toInt())];
    QSettings().setValue("color/inkLibrary", books->currentData().toString());
    return true;
}

} // namespace InkLibraryDialog
