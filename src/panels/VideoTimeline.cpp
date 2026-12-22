#include "panels/VideoTimeline.h"

#include "Document.h"
#include "Layer.h"

#include <QActionGroup>
#include <QColorDialog>
#include <QContextMenuEvent>
#include <QInputDialog>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <functional>

namespace {
constexpr int kNameW = 150;
constexpr int kRulerH = 24;
constexpr int kTrackH = 30;
constexpr double kEdge = 6;

QString timeText(double t, double fps)
{
    const int total = int(std::floor(t + 1e-6));
    const int frame = int(std::lround((t - total) * fps));
    return QString("%1:%2:%3").arg(total / 60).arg(total % 60, 2, 10, QLatin1Char('0')).arg(frame, 2, 10, QLatin1Char('0'));
}
} // namespace

VideoTimeline::VideoTimeline(QWidget* parent)
    : QWidget(parent)
{
    setMouseTracking(true);
    setMinimumHeight(kRulerH + kTrackH * 2);
}

void VideoTimeline::setDocument(Document* doc)
{
    m_doc = doc;
    m_drag = None;
    update();
}

void VideoTimeline::setZoom(double z)
{
    m_zoom = std::clamp(z, 1.0, 64.0);
    if (m_doc) {
        const double visible = (width() - kNameW) / pxPerSec();
        m_scroll = std::clamp(m_scroll, 0.0, std::max(0.0, Video::duration(m_doc) - visible));
    }
    update();
}

std::vector<Layer*> VideoTimeline::tracks() const
{
    std::vector<Layer*> out;
    if (!m_doc)
        return out;
    const auto& ch = m_doc->root()->children;
    for (auto it = ch.rbegin(); it != ch.rend(); ++it)
        out.push_back(it->get());
    return out;
}

double VideoTimeline::pxPerSec() const
{
    const double dur = m_doc ? Video::duration(m_doc) : 5;
    return std::max(1.0, (width() - kNameW - 16) / dur * m_zoom);
}

double VideoTimeline::timeToX(double t) const { return kNameW + 8 + (t - m_scroll) * pxPerSec(); }
double VideoTimeline::xToTime(double x) const { return (x - kNameW - 8) / pxPerSec() + m_scroll; }

QRectF VideoTimeline::clipRect(int track, const Video::Clip& c, double end) const
{
    const double x0 = timeToX(c.start), x1 = timeToX(end);
    return QRectF(x0, kRulerH + track * kTrackH + 3, std::max(2.0, x1 - x0), kTrackH - 6);
}

int VideoTimeline::trackAt(double y) const
{
    if (y < kRulerH)
        return -1;
    const int t = int((y - kRulerH) / kTrackH);
    return t < int(tracks().size()) ? t : -1;
}

// Snaps a time to whole frames, and to the playhead when within a few pixels.
double VideoTimeline::snap(double t, double px) const
{
    const double fps = Video::fps(m_doc);
    double s = std::round(t * fps) / fps;
    const double head = Video::time(m_doc);
    if (std::abs(t - head) * pxPerSec() < px)
        s = head;
    if (std::abs(t) * pxPerSec() < px)
        s = 0;
    return s;
}

void VideoTimeline::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.fillRect(rect(), QColor(38, 38, 38));
    if (!m_doc || !Video::has(m_doc))
        return;
    const double fps = Video::fps(m_doc), dur = Video::duration(m_doc);
    const double pps = pxPerSec();

    // Ruler: a tick every frame when there is room, labels at a readable spacing.
    p.fillRect(QRect(0, 0, width(), kRulerH), QColor(46, 46, 46));
    p.setPen(QColor(150, 150, 150));
    QFont f = font();
    f.setPointSizeF(f.pointSizeF() * 0.85);
    p.setFont(f);
    double labelStep = 1;
    for (double s : {1.0 / fps, 0.25, 0.5, 1.0, 2.0, 5.0, 10.0, 30.0, 60.0}) {
        labelStep = s;
        if (s * pps >= 70)
            break;
    }
    p.save();
    p.setClipRect(QRect(kNameW, 0, width() - kNameW, height()));
    const double tickStep = 1.0 / fps * pps >= 6 ? 1.0 / fps : labelStep / 5;
    for (double t = std::floor(m_scroll / tickStep) * tickStep; t <= dur + 1e-9; t += tickStep) {
        const double x = timeToX(t);
        if (x > width())
            break;
        const bool label = std::abs(std::remainder(t, labelStep)) < 1e-6;
        p.drawLine(QPointF(x, kRulerH - (label ? 10 : 4)), QPointF(x, kRulerH));
        if (label)
        {
            // Whole seconds as 01:00f, frames in between as 15f (the familiar timeline labels).
            const int whole = int(std::floor(t + 1e-6));
            const int fr = int(std::lround((t - whole) * fps));
            const QString text = fr == 0 ? QString("%1:00f").arg(whole, 2, 10, QLatin1Char('0')) : QString("%1f").arg(fr);
            p.drawText(QPointF(x + 3, 12), text);
        }
    }
    // Past the end of the timeline.
    const double endX = timeToX(dur);
    if (endX < width())
        p.fillRect(QRectF(endX, kRulerH, width() - endX, height()), QColor(30, 30, 30));
    p.restore();

    const std::vector<Layer*> tr = tracks();
    for (int i = 0; i < int(tr.size()); ++i) {
        Layer* l = tr[size_t(i)];
        const QRect row(0, kRulerH + i * kTrackH, width(), kTrackH);
        const bool active = m_doc->activeLayer() == l;
        p.fillRect(row, active ? QColor(50, 56, 66) : (i % 2 ? QColor(40, 40, 40) : QColor(43, 43, 43)));
        p.setPen(QColor(30, 30, 30));
        p.drawLine(row.bottomLeft(), row.bottomRight());
        p.setPen(l->visible ? QColor(220, 220, 220) : QColor(120, 120, 120));
        p.drawText(QRect(8, row.top(), kNameW - 12, kTrackH), Qt::AlignVCenter | Qt::AlignLeft,
                   p.fontMetrics().elidedText(l->name, Qt::ElideRight, kNameW - 12));

        Video::Clip c = Video::clip(m_doc, l);
        double end = Video::clipEnd(m_doc, l);
        if (m_drag != None && m_drag != Scrub && l->id() == m_dragLayer) {
            c = m_dragClip;
            end = m_dragEnd;
        }
        p.save();
        p.setClipRect(QRect(kNameW, row.top(), width() - kNameW, kTrackH));
        const QRectF r = clipRect(i, c, end);
        const QColor base = c.sequence ? QColor(52, 120, 140) : QColor(110, 82, 160);
        QPainterPath path;
        path.addRoundedRect(r, 4, 4);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.fillPath(path, active ? base.lighter(125) : base);
        p.setPen(QPen(active ? QColor(235, 235, 235) : base.lighter(150), 1));
        p.drawPath(path);
        // Fades: a dark wedge at the start / end.
        // Transitions: a wedge at the start / end, coloured by kind.
        auto wedge = [&](double x0, double x1, bool in, Video::Transition type) {
            QPolygonF poly;
            if (in)
                poly << QPointF(x0, r.top()) << QPointF(x1, r.top()) << QPointF(x0, r.bottom());
            else
                poly << QPointF(x0, r.top()) << QPointF(x1, r.top()) << QPointF(x1, r.bottom());
            QColor col(0, 0, 0, 110);
            switch (type) {
            case Video::Transition::White: col = QColor(255, 255, 255, 120); break;
            case Video::Transition::Color: col = QColor(c.color); col.setAlpha(150); break;
            case Video::Transition::CrossFade: col = QColor(240, 190, 60, 130); break;
            case Video::Transition::Fade:
            case Video::Transition::Black: break;
            default: col = QColor(90, 200, 230, 130); break; // wipes and iris
            }
            p.setPen(Qt::NoPen);
            p.setBrush(col);
            p.drawPolygon(poly);
            if (type != Video::Transition::Fade && std::abs(x1 - x0) > 40) {
                p.setPen(QColor(255, 255, 255, 200));
                QFont tf = p.font();
                tf.setPointSizeF(tf.pointSizeF() * 0.8);
                p.save();
                p.setFont(tf);
                const QRectF tr = in ? QRectF(x0 + 2, r.top(), x1 - x0 - 4, r.height() / 2)
                                     : QRectF(x0 + 2, r.center().y(), x1 - x0 - 4, r.height() / 2);
                p.drawText(tr, (in ? Qt::AlignLeft : Qt::AlignRight) | Qt::AlignVCenter,
                           p.fontMetrics().elidedText(Video::transitionName(type), Qt::ElideRight, int(tr.width())));
                p.restore();
            }
        };
        if (c.fadeIn > 0)
            wedge(r.left(), r.left() + c.fadeIn * pps, true, c.inType);
        if (c.fadeOut > 0)
            wedge(r.right() - c.fadeOut * pps, r.right(), false, c.outType);
        p.setRenderHint(QPainter::Antialiasing, false);
        p.setPen(QColor(240, 240, 240));
        p.drawText(r.adjusted(6, 0, -4, 0), Qt::AlignVCenter | Qt::AlignLeft,
                   p.fontMetrics().elidedText((c.sequence ? "▶ " : "") + l->name, Qt::ElideRight, int(r.width()) - 10));
        p.restore();
    }
    // Name column edge.
    p.setPen(QColor(25, 25, 25));
    p.drawLine(kNameW, 0, kNameW, height());
    p.setPen(QColor(170, 170, 170));
    p.drawText(QRect(8, 0, kNameW - 12, kRulerH), Qt::AlignVCenter | Qt::AlignLeft,
               timeText(Video::time(m_doc), fps) + QString("  (%1 fps)").arg(fps, 0, 'g', 4));

    // Playhead.
    const double hx = timeToX(Video::time(m_doc));
    if (hx >= kNameW) {
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(QPen(QColor(230, 90, 60), 1));
        p.drawLine(QPointF(hx, kRulerH - 2), QPointF(hx, height()));
        QPolygonF head;
        head << QPointF(hx - 6, 2) << QPointF(hx + 6, 2) << QPointF(hx + 6, 12) << QPointF(hx, kRulerH - 2) << QPointF(hx - 6, 12);
        p.setBrush(QColor(230, 90, 60));
        p.drawPolygon(head);
    }
}

void VideoTimeline::mousePressEvent(QMouseEvent* e)
{
    if (!m_doc || !Video::has(m_doc) || e->button() != Qt::LeftButton)
        return;
    const QPointF pos = e->position();
    if (pos.x() < kNameW) {
        const int t = trackAt(pos.y());
        if (t >= 0)
            m_doc->setActiveLayer(tracks()[size_t(t)]);
        update();
        return;
    }
    const int t = trackAt(pos.y());
    if (pos.y() < kRulerH || t < 0) {
        m_drag = Scrub;
        Video::setTime(m_doc, xToTime(pos.x()));
        emit timeScrubbed();
        update();
        return;
    }
    Layer* l = tracks()[size_t(t)];
    m_doc->setActiveLayer(l);
    const Video::Clip c = Video::clip(m_doc, l);
    const double end = Video::clipEnd(m_doc, l);
    const QRectF r = clipRect(t, c, end);
    if (pos.x() < r.left() - kEdge || pos.x() > r.right() + kEdge) {
        m_drag = Scrub;
        Video::setTime(m_doc, xToTime(pos.x()));
        emit timeScrubbed();
        update();
        return;
    }
    m_dragLayer = l->id();
    m_origClip = m_dragClip = c;
    m_origEnd = m_dragEnd = end;
    m_pressTime = xToTime(pos.x());
    if (std::abs(pos.x() - r.left()) <= kEdge)
        m_drag = TrimStart;
    else if (std::abs(pos.x() - r.right()) <= kEdge)
        m_drag = TrimEnd;
    else
        m_drag = Move;
    update();
}

void VideoTimeline::mouseMoveEvent(QMouseEvent* e)
{
    if (!m_doc || !Video::has(m_doc))
        return;
    const QPointF pos = e->position();
    if (m_drag == None) {
        Qt::CursorShape shape = Qt::ArrowCursor;
        const int t = trackAt(pos.y());
        if (t >= 0 && pos.x() > kNameW) {
            Layer* l = tracks()[size_t(t)];
            const QRectF r = clipRect(t, Video::clip(m_doc, l), Video::clipEnd(m_doc, l));
            if (std::abs(pos.x() - r.left()) <= kEdge || std::abs(pos.x() - r.right()) <= kEdge)
                shape = Qt::SizeHorCursor;
            else if (r.contains(pos))
                shape = Qt::OpenHandCursor;
        }
        setCursor(shape);
        return;
    }
    const double tNow = xToTime(pos.x());
    const double fps = Video::fps(m_doc);
    const double minLen = 1.0 / fps;
    Layer* l = m_doc->findLayer(m_dragLayer);
    const double maxLen = l ? Video::maxLength(m_doc, l) : 0;
    switch (m_drag) {
    case Scrub:
        Video::setTime(m_doc, tNow);
        emit timeScrubbed();
        break;
    case Move: {
        const double len = m_origEnd - m_origClip.start;
        double s = snap(m_origClip.start + (tNow - m_pressTime), 6);
        // Also snap the clip's end to the playhead.
        const double e2 = snap(s + len, 6);
        if (std::abs(e2 - (s + len)) > 1e-9 && std::abs(e2 - Video::time(m_doc)) < 1e-9)
            s = e2 - len;
        s = std::max(0.0, s);
        m_dragClip.start = s;
        m_dragClip.length = len;
        m_dragEnd = s + len;
        break;
    }
    case TrimStart: {
        double s = std::clamp(snap(tNow, 6), 0.0, m_origEnd - minLen);
        if (m_origClip.sequence) // can't start before the first frame of the video
            s = std::max(s, m_origClip.start - m_origClip.inPoint);
        m_dragClip.start = s;
        m_dragClip.length = m_origEnd - s;
        if (m_origClip.sequence)
            m_dragClip.inPoint = std::max(0.0, m_origClip.inPoint + (s - m_origClip.start));
        m_dragEnd = m_origEnd;
        break;
    }
    case TrimEnd: {
        double en = std::max(m_origClip.start + minLen, snap(tNow, 6));
        if (maxLen > 0)
            en = std::min(en, m_origClip.start + maxLen);
        m_dragClip.length = en - m_origClip.start;
        m_dragEnd = en;
        break;
    }
    default:
        break;
    }
    update();
}

void VideoTimeline::mouseReleaseEvent(QMouseEvent*)
{
    if (!m_doc)
        return;
    const Drag d = m_drag;
    m_drag = None;
    if (d == Move || d == TrimStart || d == TrimEnd) {
        Layer* l = m_doc->findLayer(m_dragLayer);
        const bool changed = std::abs(m_dragClip.start - m_origClip.start) > 1e-9 || std::abs(m_dragEnd - m_origEnd) > 1e-9;
        if (l && changed) {
            // A clip that reaches past the end makes the timeline longer.
            if (m_dragEnd > Video::duration(m_doc) + 1e-9)
                Video::setDuration(m_doc, m_dragEnd);
            Video::setClip(m_doc, l, m_dragClip, d == Move ? "Move Clip" : "Trim Clip");
        }
    }
    update();
}

void VideoTimeline::wheelEvent(QWheelEvent* e)
{
    if (!m_doc || !Video::has(m_doc))
        return;
    const double steps = e->angleDelta().y() / 120.0;
    if (e->modifiers() & (Qt::ControlModifier | Qt::AltModifier)) {
        const double anchor = xToTime(e->position().x());
        setZoom(m_zoom * std::pow(1.25, steps));
        m_scroll = std::max(0.0, anchor - (e->position().x() - kNameW - 8) / pxPerSec());
    } else {
        const double visible = (width() - kNameW) / pxPerSec();
        m_scroll = std::clamp(m_scroll - steps * visible * 0.1, 0.0, std::max(0.0, Video::duration(m_doc) - visible));
    }
    update();
    e->accept();
}

void VideoTimeline::addTransitionMenus(QMenu* menu, Document* docIn, quint64 id, QWidget* dialogParent)
{
    QPointer<Document> doc = docIn;
    Layer* l = doc ? doc->findLayer(id) : nullptr;
    if (!l)
        return;
    const Video::Clip c = Video::clip(doc, l);
    auto change = [doc, id](const QString& history, const std::function<void(Video::Clip&)>& f) {
        Layer* layer = doc ? doc->findLayer(id) : nullptr;
        if (!layer)
            return;
        Video::Clip c2 = Video::clip(doc, layer);
        if (!Video::hasClip(doc, layer))
            c2.length = 0;
        f(c2);
        Video::setClip(doc, layer, c2, history);
    };
    for (bool in : {true, false}) {
        QMenu* sub = menu->addMenu(in ? "Start Transition" : "End Transition");
        const Video::Transition cur = in ? c.inType : c.outType;
        const double len = in ? c.fadeIn : c.fadeOut;
        auto* types = new QActionGroup(sub);
        for (int t = 0; t < int(Video::Transition::Count); ++t) {
            const auto type = Video::Transition(t);
            QAction* a = sub->addAction(Video::transitionName(type), sub, [change, type, in] {
                change(in ? "Start Transition" : "End Transition", [type, in](Video::Clip& c2) {
                    (in ? c2.inType : c2.outType) = type;
                    double& d = in ? c2.fadeIn : c2.fadeOut;
                    if (d <= 0)
                        d = 1;
                });
            });
            a->setCheckable(true);
            a->setChecked(len > 0 && cur == type);
            types->addAction(a);
        }
        sub->addSeparator();
        QMenu* dur = sub->addMenu("Duration");
        for (double s : {0.0, 0.25, 0.5, 1.0, 2.0, 3.0}) {
            QAction* a = dur->addAction(s == 0 ? QString("None") : QString("%1 sec").arg(s), dur, [change, s, in] {
                change(in ? "Fade In" : "Fade Out", [s, in](Video::Clip& c2) { (in ? c2.fadeIn : c2.fadeOut) = s; });
            });
            a->setCheckable(true);
            a->setChecked(std::abs(len - s) < 1e-6);
        }
        dur->addAction("Custom…", dur, [change, len, in, dialogParent] {
            bool ok = false;
            const double s = QInputDialog::getDouble(dialogParent, in ? "Start Transition" : "End Transition",
                                                     "Duration (seconds):", len > 0 ? len : 1.0, 0, 60, 2, &ok);
            if (ok)
                change(in ? "Fade In" : "Fade Out", [s, in](Video::Clip& c2) { (in ? c2.fadeIn : c2.fadeOut) = s; });
        });
        sub->addAction("Transition Color…", sub, [change, c, dialogParent] {
            const QColor col = QColorDialog::getColor(QColor(c.color), dialogParent, "Transition Color");
            if (col.isValid())
                change("Transition Color", [col](Video::Clip& c2) { c2.color = col.rgb(); });
        })->setEnabled(cur == Video::Transition::Color);
        sub->addAction("Remove", sub, [change, in] {
            change(in ? "Fade In" : "Fade Out", [in](Video::Clip& c2) {
                (in ? c2.fadeIn : c2.fadeOut) = 0;
                (in ? c2.inType : c2.outType) = Video::Transition::Fade;
            });
        })->setEnabled(len > 0);
    }
}

void VideoTimeline::contextMenuEvent(QContextMenuEvent* e)
{
    if (!m_doc || !Video::has(m_doc))
        return;
    const int t = trackAt(e->pos().y());
    if (t < 0)
        return;
    Layer* l = tracks()[size_t(t)];
    m_doc->setActiveLayer(l);
    const quint64 id = l->id();
    QPointer<Document> doc = m_doc;
    QMenu menu(this);
    addTransitionMenus(&menu, m_doc, id, this);
    menu.addAction("Split at Playhead", this, [doc, id] {
        if (Layer* layer = doc ? doc->findLayer(id) : nullptr)
            Video::splitAt(doc, layer, Video::time(doc));
    })->setEnabled(Video::time(m_doc) > Video::clip(m_doc, l).start && Video::time(m_doc) < Video::clipEnd(m_doc, l));
    menu.addAction("Move Clip to Playhead", this, [doc, id] {
        Layer* layer = doc ? doc->findLayer(id) : nullptr;
        if (!layer)
            return;
        Video::Clip c = Video::clip(doc, layer);
        const double len = Video::clipEnd(doc, layer) - c.start;
        c.start = Video::time(doc);
        c.length = len;
        if (c.start + len > Video::duration(doc))
            Video::setDuration(doc, c.start + len);
        Video::setClip(doc, layer, c, "Move Clip");
    });
    menu.exec(e->globalPos());
    update();
}
