#include "dialogs/PdfDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileInfo>
#include <QFormLayout>
#include <QInputDialog>
#include <QLabel>
#include <QListWidget>
#include <QPainter>
#include <QPushButton>
#include <QSettings>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

std::shared_ptr<Pdf> PdfDialog::load(const QString& path, QWidget* parent, QString* why)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly) || f.size() > (1ll << 30)) {
        *why = "The file could not be read.";
        return nullptr;
    }
    const QByteArray data = f.readAll();
    QString password;
    for (int i = 0; i < 6; ++i) {
        Pdf::Result r;
        if (auto p = Pdf::open(data, password, &r); p && r == Pdf::Ok)
            return p;
        if (r != Pdf::NeedsPassword) {
            *why = QFileInfo(path).suffix().toLower() == "ai" ? "This .ai file has no PDF inside, so only the program that made it can open it."
                                                              : "This isn't a PDF that can be read. It may be damaged.";
            return nullptr;
        }
        if (!parent) {
            *why = "The PDF is protected by a password.";
            return nullptr;
        }
        bool ok = false;
        password = QInputDialog::getText(parent, "Open PDF", i ? "That wasn't the right password. Try again:" : "This PDF is protected. Password:", QLineEdit::Password, {}, &ok);
        if (!ok)
            return nullptr;
    }
    *why = "The password wasn't right.";
    return nullptr;
}

PdfDialog::PdfDialog(std::shared_ptr<Pdf> pdf, const QString& name, QWidget* parent) : QDialog(parent), m_pdf(std::move(pdf))
{
    setWindowTitle("Open PDF: " + name);
    resize(720, 560);
    auto* all = new QVBoxLayout(this);
    m_list = new QListWidget(this);
    m_list->setViewMode(QListView::IconMode);
    m_list->setMovement(QListView::Static);
    m_list->setResizeMode(QListView::Adjust);
    m_list->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_list->setIconSize(QSize(130, 160));
    m_list->setGridSize(QSize(154, 194));
    m_list->setUniformItemSizes(true);
    for (int i = 0; i < m_pdf->pages(); ++i) {
        auto* it = new QListWidgetItem(QString("Page %1").arg(i + 1), m_list);
        it->setTextAlignment(Qt::AlignHCenter);
    }
    m_list->setCurrentRow(0);
    all->addWidget(m_list, 1);
    QSettings st;
    auto* form = new QFormLayout;
    all->addLayout(form);
    m_dpi = new QDoubleSpinBox(this);
    m_dpi->setRange(18, 2400);
    m_dpi->setDecimals(0);
    m_dpi->setSuffix(" pixels per inch");
    m_dpi->setValue(st.value("pdf/dpi", 300).toDouble());
    m_dpi->setToolTip("300 for printing, 150 for the screen");
    m_size = new QLabel(this);
    auto* row = new QHBoxLayout;
    row->addWidget(m_dpi);
    row->addWidget(m_size, 1);
    form->addRow("Resolution:", row);
    m_as = new QComboBox(this);
    m_as->addItems({"A document for each page", "One document with a layer for each page", "One document with all the pages"});
    m_as->setCurrentIndex(std::clamp(st.value("pdf/as", 2).toInt(), 0, 2));
    form->addRow("Open as:", m_as);
    m_clear = new QCheckBox("Transparent paper", this);
    m_clear->setToolTip("Leaves out the white of the page, so only what is printed on it comes in");
    m_clear->setChecked(st.value("pdf/clear", false).toBool());
    form->addRow("", m_clear);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_ok = buttons->button(QDialogButtonBox::Ok);
    m_ok->setText("Open");
    all->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        QSettings s;
        s.setValue("pdf/dpi", m_dpi->value());
        s.setValue("pdf/as", m_as->currentIndex());
        s.setValue("pdf/clear", m_clear->isChecked());
        accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_list, &QListWidget::itemSelectionChanged, this, &PdfDialog::refresh);
    connect(m_list, &QListWidget::itemDoubleClicked, this, [this] { m_ok->click(); });
    connect(m_dpi, &QDoubleSpinBox::valueChanged, this, &PdfDialog::refresh);
    refresh();
    drawNext();
}

// The little pages, one after the other so that the window stays quick.
void PdfDialog::drawNext()
{
    if (m_next >= m_list->count())
        return;
    const QSizeF s = m_pdf->size(m_next);
    const double k = devicePixelRatioF();
    const double dpi = 72 * k * std::min(130 / std::max(1.0, s.width()), 160 / std::max(1.0, s.height()));
    QPixmap p = QPixmap::fromImage(m_pdf->render(m_next, dpi));
    p.setDevicePixelRatio(k);
    m_list->item(m_next)->setIcon(QIcon(p));
    ++m_next;
    QTimer::singleShot(0, this, &PdfDialog::drawNext);
}

void PdfDialog::refresh()
{
    const QList<int> l = pages();
    m_ok->setEnabled(!l.isEmpty());
    if (l.isEmpty()) {
        m_size->setText("Choose at least one page");
        return;
    }
    const QSizeF s = m_pdf->size(l.first()) * dpi() / 72;
    m_size->setText(QString("%1 × %2 pixels%3").arg(std::lround(s.width())).arg(std::lround(s.height())).arg(l.size() > 1 ? QString(", %1 pages").arg(l.size()) : QString()));
}

QList<int> PdfDialog::pages() const
{
    QList<int> l;
    for (int i = 0; i < m_list->count(); ++i)
        if (m_list->item(i)->isSelected())
            l << i;
    return l;
}

double PdfDialog::dpi() const { return m_dpi->value(); }
bool PdfDialog::asLayers() const { return m_as->currentIndex() == 1; }
bool PdfDialog::asPages() const { return m_as->currentIndex() == 2; }
bool PdfDialog::transparent() const { return m_clear->isChecked(); }
