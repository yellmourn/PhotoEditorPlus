#include "dialogs/SheetCanvas.h"

#include "Document.h"
#include "PhotoLibrary.h"

#include <QDragEnterEvent>
#include <QFileInfo>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <memory>

namespace Sheet {

QImage Photo::load() const
{
    if (!full.isNull())
        return full;
    QString why;
    const std::unique_ptr<Document> d(Document::load(path, &why));
    return d ? d->composite8() : preview;
}

Photo load(const QString& path)
{
    Photo p;
    p.path = path;
    p.name = QFileInfo(path).fileName();
    p.preview = PhotoLibrary::thumbnail(path, 1600);
    return p;
}

QRectF inner(const Cell& c) { return c.rect.adjusted(c.border, c.border, -c.border, -c.border); }

QRectF source(const Cell& c, const View& v, const QSize& photo)
{
    QSizeF frame = inner(c).size();
    if (c.turned)
        frame.transpose();
    if (photo.isEmpty() || frame.isEmpty())
        return {};
    const double k = std::min(photo.width() / frame.width(), photo.height() / frame.height()) / std::max(1.0, v.zoom);
    const QSizeF s = frame * k;
    const double x = std::clamp(v.at.x() * photo.width() - s.width() / 2, 0.0, photo.width() - s.width());
    const double y = std::clamp(v.at.y() * photo.height() - s.height() / 2, 0.0, photo.height() - s.height());
    return QRectF(QPointF(x, y), s);
}

void draw(QPainter& p, const Cell& c, const View& v, const QImage& photo)
{
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    p.translate(c.rect.center());
    p.rotate(c.angle);
    const QRectF frame = c.rect.translated(-c.rect.center());
    if (c.border > 0) {
        QPainterPath path;
        path.addRoundedRect(frame, c.radius, c.radius);
        p.fillPath(path, Qt::white);
    }
    const QRectF in = inner(c).translated(-c.rect.center());
    if (c.radius > 0 && c.border <= 0) {
        QPainterPath path;
        path.addRoundedRect(in, c.radius, c.radius);
        p.setClipPath(path, Qt::IntersectClip);
    }
    QRectF to = in;
    if (c.turned) {
        p.rotate(90);
        to = QRectF(-in.height() / 2, -in.width() / 2, in.height(), in.width());
    }
    if (photo.isNull())
        p.fillRect(to, QColor(190, 190, 190));
    else
        p.drawImage(to, photo, source(c, v, photo.size()));
    p.restore();
}

} // namespace Sheet

SheetCanvas::SheetCanvas(QWidget* parent) : QWidget(parent)
{
    setMouseTracking(true);
    setMinimumSize(360, 300);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setAcceptDrops(true);
}

QRectF SheetCanvas::pageRect() const
{
    const double k = std::min((width() - 24.0) / page.width(), (height() - 24.0) / page.height());
    const QSizeF s = page * k;
    return QRectF(QPointF((width() - s.width()) / 2, (height() - s.height()) / 2), s);
}

void SheetCanvas::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.fillRect(rect(), QColor(38, 38, 38));
    const QRectF r = pageRect();
    p.fillRect(r, paper);
    p.save();
    p.translate(r.topLeft());
    p.scale(r.width() / page.width(), r.width() / page.width());
    p.setClipRect(QRectF(QPointF(), page));
    for (const Sheet::Cell& c : cells) {
        const bool has = photos && c.photo >= 0 && c.photo < int(photos->size());
        const Sheet::View v = c.view >= 0 && c.view < int(views.size()) ? views[size_t(c.view)] : Sheet::View();
        Sheet::draw(p, c, v, has ? (*photos)[size_t(c.photo)].preview : QImage());
    }
    if (extra)
        extra(p);
    const double px = page.width() / r.width();
    p.setBrush(Qt::NoBrush);
    for (const int i : {selected, m_over}) {
        if (i < 0 || i >= int(cells.size()))
            continue;
        const Sheet::Cell& c = cells[size_t(i)];
        p.save();
        p.translate(c.rect.center());
        p.rotate(c.angle);
        p.setPen(QPen(i == m_over ? QColor(255, 200, 60) : QColor("#4a9eff"), 2 * px));
        p.drawRect(c.rect.translated(-c.rect.center()));
        p.restore();
    }
    p.restore();
    if (!photos || photos->empty()) {
        p.setPen(QColor(130, 130, 130));
        p.drawText(r, Qt::AlignCenter, "Add photos, or drop them here");
    }
}

int SheetCanvas::cellAt(const QPointF& w) const
{
    const QRectF r = pageRect();
    const QPointF q = (w - r.topLeft()) * (page.width() / r.width());
    for (int i = int(cells.size()) - 1; i >= 0; --i) {
        const Sheet::Cell& c = cells[size_t(i)];
        const QPointF t = QTransform().rotate(-c.angle).map(q - c.rect.center());
        if (std::abs(t.x()) <= c.rect.width() / 2 && std::abs(t.y()) <= c.rect.height() / 2)
            return i;
    }
    return -1;
}

void SheetCanvas::mousePressEvent(QMouseEvent* e)
{
    if (e->button() != Qt::LeftButton)
        return;
    m_grab = selected = cellAt(e->position());
    m_last = e->position();
    emit selectedChanged(selected);
    update();
}

void SheetCanvas::mouseMoveEvent(QMouseEvent* e)
{
    if (m_grab < 0 || m_grab >= int(cells.size())) {
        setCursor(cellAt(e->position()) >= 0 ? Qt::OpenHandCursor : Qt::ArrowCursor);
        return;
    }
    const int over = cellAt(e->position());
    const int now = over >= 0 && over != m_grab ? over : -1;
    if (now != m_over) {
        m_over = now;
        update();
    }
    const Sheet::Cell& c = cells[size_t(m_grab)];
    const QPointF by = QTransform().rotate(-c.angle - (c.turned ? 90 : 0)).map(e->position() - m_last) * (page.width() / pageRect().width());
    m_last = e->position();
    if (m_over >= 0 || !photos || c.photo < 0 || c.photo >= int(photos->size()) || c.view < 0 || c.view >= int(views.size()))
        return;
    const QSize s = (*photos)[size_t(c.photo)].preview.size();
    Sheet::View& v = views[size_t(c.view)];
    const QRectF src = Sheet::source(c, v, s);
    const QSizeF frame = c.turned ? Sheet::inner(c).size().transposed() : Sheet::inner(c).size();
    const double k = src.width() / std::max(1e-6, frame.width());
    const QPointF mid = src.center() - by * k;
    v.at = QPointF(std::clamp(mid.x(), src.width() / 2, s.width() - src.width() / 2) / s.width(),
                   std::clamp(mid.y(), src.height() / 2, s.height() - src.height() / 2) / s.height());
    emit viewChanged(c.view);
    update();
}

void SheetCanvas::mouseReleaseEvent(QMouseEvent*)
{
    if (m_grab >= 0 && m_over >= 0 && m_grab < int(cells.size()) && m_over < int(cells.size())) {
        std::swap(cells[size_t(m_grab)].photo, cells[size_t(m_over)].photo);
        std::swap(cells[size_t(m_grab)].view, cells[size_t(m_over)].view);
        selected = m_over;
        emit swapped(m_grab, m_over);
    }
    m_grab = m_over = -1;
    update();
}

void SheetCanvas::wheelEvent(QWheelEvent* e)
{
    const int i = cellAt(e->position());
    if (i < 0 || cells[size_t(i)].view < 0 || cells[size_t(i)].view >= int(views.size()))
        return;
    Sheet::View& v = views[size_t(cells[size_t(i)].view)];
    v.zoom = std::clamp(v.zoom * std::pow(1.0015, e->angleDelta().y()), 1.0, 12.0);
    emit viewChanged(cells[size_t(i)].view);
    e->accept();
    update();
}

void SheetCanvas::dragEnterEvent(QDragEnterEvent* e)
{
    if (e->mimeData()->hasUrls())
        e->acceptProposedAction();
}

void SheetCanvas::dropEvent(QDropEvent* e)
{
    QStringList files;
    for (const QUrl& u : e->mimeData()->urls())
        if (u.isLocalFile())
            files << u.toLocalFile();
    if (!files.isEmpty())
        emit filesDropped(files);
}
