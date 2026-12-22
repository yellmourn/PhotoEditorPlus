#include "tools/AiTools.h"

#include "CanvasView.h"
#include "Document.h"
#include "ToolSettings.h"
#include "ai/AiEdit.h"

#include <QMessageBox>
#include <QPainter>

void ObjectSelectTool::press(const ToolEvent& e)
{
    if (e.button != Qt::LeftButton)
        return;
    m_dragging = true;
    m_start = m_end = e.pos;
    m_mode = ToolUtil::modeFromModifiers(e.modifiers, m_settings->selectionMode);
    updateView();
}

void ObjectSelectTool::move(const ToolEvent& e)
{
    if (!m_dragging)
        return;
    m_end = e.pos;
    updateView();
}

void ObjectSelectTool::release(const ToolEvent& e)
{
    if (!m_dragging)
        return;
    m_dragging = false;
    m_end = e.pos;
    updateView();
    Document* d = doc();
    QRect box = QRectF(m_start, m_end).normalized().toAlignedRect() & QRect(QPoint(), d->size());
    QList<QPointF> points;
    QList<int> labels;
    if (box.width() < 4 || box.height() < 4) {
        // A click: the object under the pointer (AI only).
        box = QRect();
        points << m_end;
        labels << 1;
    }
    QString why;
    bool usedAi = false;
    const QImage mask = AiEdit::objectMask(d, box, points, labels, m_view, &why, &usedAi);
    if (mask.isNull()) {
        if (why != "Cancelled.")
            QMessageBox::information(m_view, "Object Selection", why.isEmpty() ? QString("Nothing was found there.") : why);
        return;
    }
    d->setSelection(ToolUtil::combineSelection(d->selection(), mask, m_mode), "Object Selection");
    updateView();
}

void ObjectSelectTool::paintOverlay(QPainter& p)
{
    if (!m_dragging)
        return;
    const QRectF r(m_view->imageToView(m_start), m_view->imageToView(m_end));
    p.setRenderHint(QPainter::Antialiasing, false);
    p.setBrush(QColor(30, 140, 235, 40));
    p.setPen(QPen(QColor(30, 140, 235), 1, Qt::DashLine));
    p.drawRect(r.normalized());
}

void RemoveTool::press(const ToolEvent& e)
{
    if (e.button != Qt::LeftButton)
        return;
    Document* d = doc();
    m_mask = QImage(d->size(), QImage::Format_Grayscale8);
    m_mask.fill(0);
    m_overlay = QImage(d->size(), QImage::Format_ARGB32_Premultiplied);
    m_overlay.fill(Qt::transparent);
    m_erase = false;
    beginStroke(e.pos);
    updateView();
}

void RemoveTool::stamp(const QPointF& at)
{
    const BrushParams& b = m_settings->brushFor(int(ToolId::RemoveTool));
    const QRect r = MaskBrush::dab(m_mask, QPoint(), at, diameter(), std::max(0.6, b.hardness / 100.0), 1.0, false);
    for (int y = r.top(); y <= r.bottom(); ++y) {
        const uchar* s = m_mask.constScanLine(y);
        QRgb* o = reinterpret_cast<QRgb*>(m_overlay.scanLine(y));
        for (int x = r.left(); x <= r.right(); ++x) {
            const int a = s[x] * 130 / 255;
            o[x] = qRgba(235 * a / 255, 40 * a / 255, 170 * a / 255, a);
        }
    }
}

void RemoveTool::release(const ToolEvent&)
{
    if (!m_painting)
        return;
    m_painting = false;
    const QImage hole = m_mask;
    m_mask = QImage();
    updateView();
    QString why;
    if (!AiEdit::removeArea(doc(), hole, m_view, &why) && why != "Cancelled.")
        QMessageBox::information(m_view, "Remove Tool", why);
    m_overlay = QImage();
    updateView();
}

void RemoveTool::deactivate()
{
    m_painting = false;
    m_mask = QImage();
    m_overlay = QImage();
    m_hoverValid = false;
}

void RemoveTool::paintOverlay(QPainter& p)
{
    if (!m_overlay.isNull()) {
        const QRectF r(m_view->imageToView(QPointF(0, 0)), m_view->imageToView(QPointF(m_overlay.width(), m_overlay.height())));
        p.drawImage(r, m_overlay);
    }
    MaskBrushBase::paintOverlay(p);
}
