#include "LayersPanel.h"
#include "Document.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QListWidget>
#include <QPainter>
#include <QVBoxLayout>

LayersPanel::LayersPanel(QWidget* parent)
    : QWidget(parent)
{
    m_blend = new QComboBox(this);
    m_blend->addItems({"Normal", "Dissolve", "Darken", "Multiply", "Color Burn", "Lighten", "Screen",
                       "Color Dodge", "Overlay", "Soft Light", "Hard Light", "Difference", "Exclusion",
                       "Hue", "Saturation", "Color", "Luminosity"});
    m_blend->setEnabled(false);
    m_blend->setToolTip("Blend modes arrive with layers in Step 2");
    m_opacity = new QLabel("Opacity: 100%", this);
    m_opacity->setEnabled(false);

    auto* top = new QHBoxLayout;
    top->addWidget(m_blend, 1);
    top->addWidget(m_opacity);

    m_list = new QListWidget(this);
    m_list->setIconSize(QSize(40, 40));
    m_list->setSpacing(1);
    m_list->setStyleSheet("QListWidget { background: #262626; border: none; }"
                          "QListWidget::item { padding: 4px; }"
                          "QListWidget::item:selected { background: #4a4a4a; color: white; }");

    auto* note = new QLabel("Full layer support arrives in Step 2.", this);
    note->setStyleSheet("color: #7c7c7c; padding: 2px;");

    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(6, 6, 6, 6);
    lay->addLayout(top);
    lay->addWidget(m_list, 1);
    lay->addWidget(note);
}

void LayersPanel::setDocument(Document* doc)
{
    disconnect(m_conn);
    m_doc = doc;
    if (doc)
        m_conn = connect(doc, &Document::imageChanged, this, &LayersPanel::rebuild);
    rebuild();
}

void LayersPanel::rebuild()
{
    m_list->clear();
    if (!m_doc)
        return;
    // Thumbnail on a checkerboard so transparency is visible.
    QImage thumb(40, 40, QImage::Format_ARGB32_Premultiplied);
    thumb.fill(QColor(0x3a, 0x3a, 0x3a));
    QPainter p(&thumb);
    const QImage scaled = m_doc->image().scaled(38, 38, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    const QRect r((40 - scaled.width()) / 2, (40 - scaled.height()) / 2, scaled.width(), scaled.height());
    for (int y = 0; y < r.height(); y += 4)
        for (int x = 0; x < r.width(); x += 4)
            p.fillRect(r.x() + x, r.y() + y, 4, 4, ((x + y) / 4) % 2 ? QColor(0xcc, 0xcc, 0xcc) : Qt::white);
    p.drawImage(r.topLeft(), scaled);
    p.end();

    auto* item = new QListWidgetItem(QIcon(QPixmap::fromImage(thumb)), "Background", m_list);
    item->setToolTip("Locked background layer");
    m_list->setCurrentItem(item);
}
