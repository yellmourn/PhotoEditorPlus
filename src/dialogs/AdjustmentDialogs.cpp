#include "tools/Tool.h"
#include "dialogs/AdjustmentDialogs.h"
#include "HighBit.h"
#include "dialogs/AdjustmentWidgets.h"
#include "panels/AdjustmentEditor.h"

#include <QJsonDocument>
#include <QSettings>

#include "Document.h"
#include "ImageOps.h"
#include "Layer.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QLabel>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSlider>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

// ------------------------------------------------------------------ base

AdjustmentDialog::AdjustmentDialog(Document* doc, const QString& title, QWidget* parent)
    : QDialog(parent)
    , m_doc(doc)
    , m_grey(ToolUtil::greyTarget(doc))
    , m_layer(m_grey ? m_grey.get() : doc->activeLayer())
    , m_base(m_layer->image)
    , m_title(title)
{
    setWindowTitle(title);
    m_timer = new QTimer(this);
    m_timer->setSingleShot(true);
    m_timer->setInterval(40);
    connect(m_timer, &QTimer::timeout, this, &AdjustmentDialog::preview);
    m_previewBox = new QCheckBox("Preview", this);
    m_previewBox->setChecked(true);
    connect(m_previewBox, &QCheckBox::toggled, this, &AdjustmentDialog::schedulePreview);
}

bool AdjustmentDialog::canAdjust(Document* doc, QWidget* parent)
{
    Layer* l = doc ? doc->activeLayer() : nullptr;
    if (ToolUtil::greyTarget(doc))
        return true;
    if (!l || l->isGroup || l->image.isNull() || l->isSpecial()) {
        QMessageBox::information(parent, "Adjustments",
                                 "Select a pixel layer to adjust. To adjust several layers at once without changing "
                                 "their pixels, use Layer › New Adjustment Layer instead.");
        return false;
    }
    if (l->smart || l->text) {
        QMessageBox::information(parent, "Adjustments",
                                 "This layer must be rasterized first (Layer › Rasterize). Or use an adjustment "
                                 "layer clipped to it (Layer › New Adjustment Layer, then Alt+Ctrl+G).");
        return false;
    }
    return true;
}

void AdjustmentDialog::finishLayout(QLayout* controls)
{
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto* bottom = new QHBoxLayout;
    bottom->addWidget(m_previewBox);
    bottom->addStretch();
    bottom->addWidget(buttons);
    auto* lay = new QVBoxLayout(this);
    lay->addLayout(controls);
    lay->addSpacing(8);
    lay->addLayout(bottom);
}

void AdjustmentDialog::schedulePreview()
{
    m_timer->start();
}

void AdjustmentDialog::preview()
{
    put(m_previewBox->isChecked() ? compute(m_base) : m_base);
    m_doc->refresh(m_layer->bounds());
}

void AdjustmentDialog::put(const QImage& img)
{
    if (m_grey)
        ToolUtil::setGreyTarget(m_doc, img);
    else
        m_layer->image = img;
}

void AdjustmentDialog::done(int result)
{
    m_timer->stop();
    if (result == QDialog::Accepted) {
        put(compute(m_base));
        if (!m_grey)
            HighBit::adopt(m_layer);
        m_doc->commit(m_title);
    } else {
        put(m_base);
        m_doc->refresh(m_layer->bounds());
    }
    QDialog::done(result);
}

// ------------------------------------------------------------------ any adjustment

AdjustmentEditDialog::AdjustmentEditDialog(Document* doc, AdjKind kind, QWidget* parent)
    : AdjustmentDialog(doc, Adjustments::name(kind), parent)
{
    // Remember the last settings of each adjustment for next time.
    QSettings s;
    const QJsonObject last = QJsonDocument::fromJson(s.value("adjustments/" + QString::number(int(kind))).toByteArray()).object();
    m_editor = new AdjustmentEditor(kind, last, base(), this);
    m_editor->setMinimumWidth(340);
    connect(m_editor, &AdjustmentEditor::changed, this, [this] { schedulePreview(); });
    auto* lay = new QVBoxLayout;
    lay->addWidget(m_editor);
    auto* reset = new QPushButton("Reset", this);
    connect(reset, &QPushButton::clicked, this, [this, kind] {
        m_editor->setParams(Adjustments::defaults(kind));
        schedulePreview();
    });
    lay->addWidget(reset, 0, Qt::AlignLeft);
    finishLayout(lay);
    schedulePreview();
}

AdjustmentData AdjustmentEditDialog::result() const
{
    return m_editor->data();
}

QImage AdjustmentEditDialog::compute(const QImage& b)
{
    return Adjustments::apply(b, m_editor->data(), layer(), document());
}

void AdjustmentEditDialog::done(int result)
{
    if (result == QDialog::Accepted) {
        QSettings s;
        s.setValue("adjustments/" + QString::number(int(m_editor->kind())),
                   QJsonDocument(m_editor->params()).toJson(QJsonDocument::Compact));
    }
    AdjustmentDialog::done(result);
}
