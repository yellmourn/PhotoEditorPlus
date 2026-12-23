#include "InfoPanel.h"

#include "Channels.h"

#include <QColor>
#include <QGridLayout>
#include <QLabel>
#include <QSize>

InfoPanel::InfoPanel(QWidget* parent)
    : QWidget(parent)
{
    auto* grid = new QGridLayout(this);
    grid->setContentsMargins(10, 10, 10, 10);
    m_swatch = new QLabel(this);
    m_swatch->setFixedSize(22, 22);
    m_rgb = new QLabel(this);
    m_pos = new QLabel(this);
    m_doc = new QLabel(this);
    m_doc->setStyleSheet("color: #9a9a9a;");
    for (QLabel* l : {m_rgb, m_pos})
        l->setStyleSheet("font-family: Consolas, 'Courier New', monospace;");
    m_cmyk = new QLabel(this);
    m_cmyk->setStyleSheet("font-family: Consolas, 'Courier New', monospace;");
    grid->addWidget(m_swatch, 0, 0, Qt::AlignTop);
    grid->addWidget(m_rgb, 0, 1);
    grid->addWidget(m_cmyk, 0, 2);
    grid->addWidget(m_pos, 1, 1);
    grid->addWidget(m_doc, 2, 0, 1, 3);
    m_samplers = new QLabel(this);
    m_samplers->setStyleSheet("font-family: Consolas, 'Courier New', monospace;");
    m_samplers->hide();
    grid->addWidget(m_samplers, 3, 0, 1, 3);
    grid->setColumnStretch(1, 1);
    grid->setColumnStretch(2, 1);
    grid->setRowStretch(4, 1);
    clearPixel();
    clearDocumentInfo();
}

void InfoPanel::setPixel(const QPoint& pos, const QColor& c)
{
    m_rgb->setText(QString("R: %1\nG: %2\nB: %3\nA: %4")
                       .arg(c.red(), 3).arg(c.green(), 3).arg(c.blue(), 3).arg(c.alpha(), 3));
    m_pos->setText(QString("X: %1\nY: %2").arg(pos.x(), 5).arg(pos.y(), 5));
    int cc, mm, yy, kk;
    Channels::rgbToCmyk(c.red(), c.green(), c.blue(), cc, mm, yy, kk);
    auto pct = [](int v) { return QString("%1%").arg(qRound(v * 100 / 255.0), 3); };
    m_cmyk->setText(QString("C: %1\nM: %2\nY: %3\nK: %4").arg(pct(cc), pct(mm), pct(yy), pct(kk)));
    m_swatch->setStyleSheet(QString("/*color*/background: %1; border: 1px solid #111;").arg(c.name()));
}

void InfoPanel::clearPixel()
{
    m_rgb->setText("R:\nG:\nB:\nA:");
    m_pos->setText("X:\nY:");
    m_cmyk->setText("C:\nM:\nY:\nK:");
    m_swatch->setStyleSheet("background: transparent; border: 1px solid #111;");
}

void InfoPanel::setDocumentInfo(const QSize& size, double dpi)
{
    m_doc->setText(QString("Document: %1 x %2 px at %3 ppi")
                       .arg(size.width()).arg(size.height()).arg(qRound(dpi)));
}

void InfoPanel::clearDocumentInfo()
{
    m_doc->setText("No document open");
}

void InfoPanel::setSamplers(const QStringList& lines)
{
    m_samplers->setText(lines.join('\n'));
    m_samplers->setVisible(!lines.isEmpty());
}
