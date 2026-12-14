#include "dialogs/SizeDialogs.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QLabel>
#include <QLocale>
#include <QSpinBox>
#include <QToolButton>
#include <QVBoxLayout>

namespace {
constexpr int kMax = 30000;

QDialogButtonBox* okCancel(QDialog* d)
{
    auto* b = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, d);
    QObject::connect(b, &QDialogButtonBox::accepted, d, &QDialog::accept);
    QObject::connect(b, &QDialogButtonBox::rejected, d, &QDialog::reject);
    return b;
}
} // namespace

ImageSizeDialog::ImageSizeDialog(const QSize& current, QWidget* parent)
    : QDialog(parent)
    , m_current(current)
{
    setWindowTitle("Image Size");
    m_w = new QSpinBox(this);
    m_h = new QSpinBox(this);
    for (auto* s : {m_w, m_h}) {
        s->setRange(1, kMax);
        s->setSuffix(" px");
        s->setMinimumWidth(110);
    }
    m_w->setValue(current.width());
    m_h->setValue(current.height());
    m_constrain = new QCheckBox("Keep proportions", this);
    m_constrain->setChecked(true);
    m_resample = new QComboBox(this);
    m_resample->addItems({"Smooth (best for photos)", "Nearest Neighbor (hard edges, pixel art)"});
    m_info = new QLabel(this);
    m_info->setStyleSheet("color: #9a9a9a;");

    auto update = [this] {
        const qint64 bytes = qint64(m_w->value()) * m_h->value() * 4;
        m_info->setText(QString("Was %1 x %2 px. New size uses about %3 per layer.")
                            .arg(m_current.width()).arg(m_current.height())
                            .arg(QLocale().formattedDataSize(bytes)));
    };
    connect(m_w, &QSpinBox::valueChanged, this, [this, update](int v) {
        if (!m_updating && m_constrain->isChecked()) {
            m_updating = true;
            m_h->setValue(std::max(1, qRound(double(v) * m_current.height() / m_current.width())));
            m_updating = false;
        }
        update();
    });
    connect(m_h, &QSpinBox::valueChanged, this, [this, update](int v) {
        if (!m_updating && m_constrain->isChecked()) {
            m_updating = true;
            m_w->setValue(std::max(1, qRound(double(v) * m_current.width() / m_current.height())));
            m_updating = false;
        }
        update();
    });
    update();

    auto* form = new QFormLayout;
    form->addRow("Width:", m_w);
    form->addRow("Height:", m_h);
    form->addRow("", m_constrain);
    form->addRow("Resample:", m_resample);
    form->addRow("", m_info);
    auto* lay = new QVBoxLayout(this);
    lay->addLayout(form);
    lay->addWidget(okCancel(this));
}

QSize ImageSizeDialog::newSize() const { return QSize(m_w->value(), m_h->value()); }
bool ImageSizeDialog::smooth() const { return m_resample->currentIndex() == 0; }

CanvasSizeDialog::CanvasSizeDialog(const QSize& current, QWidget* parent)
    : QDialog(parent)
{
    setWindowTitle("Canvas Size");
    m_w = new QSpinBox(this);
    m_h = new QSpinBox(this);
    for (auto* s : {m_w, m_h}) {
        s->setRange(1, kMax);
        s->setSuffix(" px");
        s->setMinimumWidth(110);
    }
    m_w->setValue(current.width());
    m_h->setValue(current.height());

    // 3x3 anchor picker
    auto* anchorGrid = new QGridLayout;
    anchorGrid->setSpacing(2);
    auto* group = new QButtonGroup(this);
    for (int y = 0; y < 3; ++y) {
        for (int x = 0; x < 3; ++x) {
            auto* b = new QToolButton(this);
            b->setCheckable(true);
            b->setFixedSize(26, 26);
            b->setStyleSheet("QToolButton { background: #3a3a3a; border: 1px solid #222; }"
                             "QToolButton:checked { background: #2d7de0; }");
            group->addButton(b, y * 3 + x);
            anchorGrid->addWidget(b, y, x);
        }
    }
    group->button(4)->setChecked(true);
    connect(group, &QButtonGroup::idClicked, this, [this](int id) { m_anchor = QPoint(id % 3 - 1, id / 3 - 1); });

    auto* info = new QLabel(QString("Current size: %1 x %2 px. New areas on the Background layer use the background colour.")
                                .arg(current.width()).arg(current.height()), this);
    info->setWordWrap(true);
    info->setStyleSheet("color: #9a9a9a;");

    auto* form = new QFormLayout;
    form->addRow("Width:", m_w);
    form->addRow("Height:", m_h);
    auto* anchorBox = new QWidget(this);
    anchorBox->setLayout(anchorGrid);
    form->addRow("Anchor:", anchorBox);
    auto* lay = new QVBoxLayout(this);
    lay->addLayout(form);
    lay->addWidget(info);
    lay->addWidget(okCancel(this));
}

QSize CanvasSizeDialog::newSize() const { return QSize(m_w->value(), m_h->value()); }
