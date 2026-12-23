#include "tools/AiTools.h"

#include "CanvasView.h"
#include "Document.h"
#include "Matting.h"
#include "SelectOps.h"
#include "ToolSettings.h"
#include "ai/AiCatalog.h"
#include "ai/AiClient.h"
#include "ai/AiEdit.h"

#include <QApplication>
#include <QJsonArray>
#include <QJsonObject>
#include <QMessageBox>
#include <QPainter>

ObjectSelectTool::ObjectSelectTool(CanvasView* view, ToolSettings* settings) : Tool(view, settings)
{
    m_wait.setSingleShot(true);
    m_wait.setInterval(90);
    QObject::connect(&m_wait, &QTimer::timeout, &m_wait, [this] { look(); });
}

ObjectSelectTool::~ObjectSelectTool() { *m_alive = false; }

void ObjectSelectTool::deactivate()
{
    m_dragging = false;
    forget();
}

void ObjectSelectTool::forget()
{
    m_wait.stop();
    m_at = QPointF(-1, -1);
    m_found = m_glow = QImage();
    updateView();
}

bool ObjectSelectTool::lit(const QPointF& at) const
{
    if (m_found.isNull() || m_smallKey != doc()->image().cacheKey())
        return false;
    const int x = int(at.x() * m_found.width() / doc()->width()), y = int(at.y() * m_found.height() / doc()->height());
    return m_found.rect().contains(x, y) && m_found.constScanLine(y)[x] > 100;
}

void ObjectSelectTool::look()
{
    Document* d = doc();
    if (m_asking || m_dragging || !m_settings->objectFinder || !AiClient::hasTask(AiCatalog::kObject) ||
        !QRectF(QPointF(), QSizeF(d->size())).contains(m_at))
        return;
    if (m_smallKey != d->image().cacheKey()) {
        m_smallKey = d->image().cacheKey();
        m_found = m_glow = QImage();
        const QImage pic = d->composite8();
        m_small = std::max(pic.width(), pic.height()) > 1024 ? pic.scaled(1024, 1024, Qt::KeepAspectRatio, Qt::SmoothTransformation) : pic;
    }
    const QPointF asked = m_at;
    const qint64 key = m_smallKey;
    const QJsonObject params{{"points", QJsonArray{QJsonArray{asked.x() * m_small.width() / d->width(), asked.y() * m_small.height() / d->height(), 1}}}};
    m_asking = true;
    std::weak_ptr<bool> alive = m_alive;
    // The worker remembers what it saw in the last picture, so only the first look takes long.
    AiClient::instance()->run(AiCatalog::kObject, m_small, QImage(), params, [this, alive, asked, key](const AiResult& r) {
        if (!alive.lock())
            return;
        m_asking = false;
        if (key == m_smallKey && r.ok && !m_dragging && m_at.x() >= 0) {
            QImage m(m_small.size(), QImage::Format_Grayscale8);
            m.fill(0);
            {
                QPainter p(&m);
                p.drawImage(r.rect.isEmpty() ? QPoint() : r.rect.topLeft(), r.image.convertToFormat(QImage::Format_Grayscale8));
            }
            // The whole picture isn't an object.
            qint64 n = 0;
            for (int y = 0; y < m.height(); ++y)
                for (int x = 0; x < m.width(); ++x)
                    n += m.constScanLine(y)[x] > 127;
            const bool sensible = n > 30 && n < qint64(m.width()) * m.height() * 9 / 10;
            m_found = sensible ? m : QImage();
            m_glow = QImage();
            if (sensible) {
                m_glow = QImage(m.size(), QImage::Format_ARGB32_Premultiplied);
                const QImage wide = SelectOps::expand(SelectOps::threshold(m), 2);
                for (int y = 0; y < m.height(); ++y) {
                    const uchar* s = m.constScanLine(y);
                    const uchar* o = wide.constScanLine(y);
                    QRgb* g = reinterpret_cast<QRgb*>(m_glow.scanLine(y));
                    for (int x = 0; x < m.width(); ++x)
                        g[x] = s[x] > 127 ? qRgba(22, 60, 110, 115) : o[x] > 127 ? qRgba(110, 190, 255, 255) : 0;
                }
            }
            updateView();
        }
        // The pointer went on while the AI was looking.
        if (m_at != asked && !lit(m_at))
            m_wait.start();
    });
}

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
    if (!m_dragging) {
        if (e.buttons != Qt::NoButton)
            return;
        m_at = e.pos;
        if (!lit(m_at))
            m_wait.start();
        return;
    }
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
    if ((box.width() < 4 || box.height() < 4) && lit(m_end)) {
        // Take what's lit, with its outline fitted to the full-size picture.
        QImage mask = m_found;
        if (mask.size() != d->size()) {
            QApplication::setOverrideCursor(Qt::WaitCursor);
            const double scale = double(d->width()) / mask.width();
            mask = Matting::snapToPicture(d->composite8(), mask.scaled(d->size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_Grayscale8),
                                          std::max(3.0, scale * 2));
            QApplication::restoreOverrideCursor();
        }
        const SelectionMode mode = m_mode;
        forget();
        d->setSelection(ToolUtil::combineSelection(d->selection(), mask, mode), "Object Selection");
        return;
    }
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
    if (!m_dragging && !m_glow.isNull() && m_smallKey == doc()->image().cacheKey()) {
        p.save();
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        const QSize s = doc()->size();
        const QPolygonF to{{m_view->imageToView(QPointF(0, 0)), m_view->imageToView(QPointF(s.width(), 0)),
                            m_view->imageToView(QPointF(s.width(), s.height())), m_view->imageToView(QPointF(0, s.height()))}};
        const QPolygonF from{{QPointF(0, 0), QPointF(m_glow.width(), 0), QPointF(m_glow.width(), m_glow.height()), QPointF(0, m_glow.height())}};
        QTransform t;
        if (QTransform::quadToQuad(from, to, t)) {
            p.setTransform(t, true);
            p.drawImage(0, 0, m_glow);
        }
        p.restore();
    }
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
