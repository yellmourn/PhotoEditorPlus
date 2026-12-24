#include "panels/VideoTimeline.h"
#include "looks/Look.h"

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
constexpr double kKeyY = 9; // middle of the keyframes, from the bottom of a track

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

int VideoTimeline::audioRowCount() const
{
    return m_doc && Video::has(m_doc) ? int(Audio::clips(m_doc).size()) + 1 : 0; // + an empty row for adding sound
}

int VideoTimeline::audioRowAt(double y) const
{
    if (y < kRulerH)
        return -1;
    const int r = int((y - kRulerH) / kTrackH) - int(tracks().size());
    return r >= 0 && r < audioRowCount() ? r : -1;
}

QRectF VideoTimeline::audioRect(int row, const Audio::Clip& c) const
{
    const double len = std::max(1.0 / Video::fps(m_doc), Audio::clipLength(m_doc, c));
    const double x0 = timeToX(c.start), x1 = timeToX(c.start + len);
    return QRectF(x0, kRulerH + (int(tracks().size()) + row) * kTrackH + 3, std::max(2.0, x1 - x0), kTrackH - 6);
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

int VideoTimeline::keyframeAt(const QPointF& pos, int track) const
{
    if (track < 0 || track >= int(tracks().size()))
        return -1;
    const Video::Clip c = Video::clip(m_doc, tracks()[size_t(track)]);
    const double y = kRulerH + track * kTrackH + kTrackH - kKeyY;
    int best = -1;
    double near = 7;
    for (size_t i = 0; i < c.keys.size(); ++i) {
        const double d = std::hypot(pos.x() - timeToX(c.start + c.keys[i].t), pos.y() - y);
        if (d < near) {
            near = d;
            best = int(i);
        }
    }
    return best;
}

void VideoTimeline::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.fillRect(rect(), Look::ui(QColor(38, 38, 38)));
    if (!m_doc || !Video::has(m_doc))
        return;
    const double fps = Video::fps(m_doc), dur = Video::duration(m_doc);
    const double pps = pxPerSec();

    // Ruler: a tick every frame when there is room, labels at a readable spacing.
    p.fillRect(QRect(0, 0, width(), kRulerH), Look::ui(QColor(46, 46, 46)));
    p.setPen(Look::ui(QColor(150, 150, 150)));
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
        p.fillRect(QRectF(endX, kRulerH, width() - endX, height()), Look::ui(QColor(30, 30, 30)));
    p.restore();

    const std::vector<Layer*> tr = tracks();
    for (int i = 0; i < int(tr.size()); ++i) {
        Layer* l = tr[size_t(i)];
        const QRect row(0, kRulerH + i * kTrackH, width(), kTrackH);
        const bool active = m_doc->activeLayer() == l;
        p.fillRect(row, active ? QColor(50, 56, 66) : (i % 2 ? Look::ui(QColor(40, 40, 40)) : Look::ui(QColor(43, 43, 43))));
        p.setPen(Look::ui(QColor(30, 30, 30)));
        p.drawLine(row.bottomLeft(), row.bottomRight());
        p.setPen(l->visible ? Look::ui(QColor(220, 220, 220)) : Look::ui(QColor(120, 120, 120)));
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
        p.setPen(QPen(active ? Look::ui(QColor(235, 235, 235)) : base.lighter(150), 1));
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
        for (size_t k = 0; k < c.keys.size(); ++k) {
            const QPointF at(timeToX(c.start + c.keys[k].t), row.top() + kTrackH - kKeyY);
            const bool held = m_drag == KeyMove && l->id() == m_dragLayer && m_dragKey == int(k);
            const bool here = std::abs(c.start + c.keys[k].t - Video::time(m_doc)) < 0.5 / fps;
            p.setPen(QPen(QColor(20, 20, 20), 1));
            p.setBrush(held || here ? QColor(255, 120, 90) : QColor(255, 200, 61));
            p.drawPolygon(QPolygonF{at + QPointF(0, -5), at + QPointF(5, 0), at + QPointF(0, 5), at + QPointF(-5, 0)});
        }
        p.setRenderHint(QPainter::Antialiasing, false);
        p.setPen(Look::ui(QColor(240, 240, 240)));
        // The name starts after a labelled start transition, so the two don't overlap.
        const double nameLeft = c.fadeIn > 0 && c.inType != Video::Transition::Fade && c.fadeIn * pps > 40 ? c.fadeIn * pps + 4 : 6;
        p.drawText(r.adjusted(nameLeft, c.keys.empty() ? 0 : -9, -4, 0), Qt::AlignVCenter | Qt::AlignLeft,
                   p.fontMetrics().elidedText((c.sequence ? "▶ " : "") + l->name, Qt::ElideRight, int(r.width() - nameLeft) - 4));
        p.restore();
    }
    // Sound rows: one per audio clip, with its waveform.
    {
        const std::vector<Audio::Clip> audio = Audio::clips(m_doc);
        const int base = int(tr.size());
        for (int i = 0; i < audioRowCount(); ++i) {
            const QRect row(0, kRulerH + (base + i) * kTrackH, width(), kTrackH);
            p.fillRect(row, (base + i) % 2 ? QColor(36, 42, 38) : QColor(39, 45, 41));
            p.setPen(Look::ui(QColor(30, 30, 30)));
            p.drawLine(row.bottomLeft(), row.bottomRight());
            if (i >= int(audio.size())) {
                p.setPen(QColor(130, 150, 135));
                p.drawText(QRect(8, row.top(), kNameW - 12, kTrackH), Qt::AlignVCenter | Qt::AlignLeft, "♪ Audio Track");
                p.drawText(QRect(kNameW + 10, row.top(), width() - kNameW - 20, kTrackH), Qt::AlignVCenter | Qt::AlignLeft,
                           audio.empty() ? "Right-click to add sound" : "Right-click to add more sound");
                continue;
            }
            Audio::Clip c = audio[size_t(i)];
            if (m_dragAudio == i && m_drag != None && m_drag != Scrub)
                c = m_audioDrag;
            p.setPen(c.mute ? Look::ui(QColor(120, 120, 120)) : QColor(210, 225, 212));
            p.drawText(QRect(8, row.top(), kNameW - 12, kTrackH), Qt::AlignVCenter | Qt::AlignLeft,
                       p.fontMetrics().elidedText("♪ " + c.name, Qt::ElideRight, kNameW - 12));
            p.save();
            p.setClipRect(QRect(kNameW, row.top(), width() - kNameW, kTrackH));
            const QRectF r = audioRect(i, c);
            const Audio::SamplesPtr smp = Audio::load(Audio::resolvePath(m_doc, c.path));
            const QColor col = !smp ? QColor(150, 60, 60) : c.mute ? QColor(80, 90, 82) : QColor(48, 130, 80);
            QPainterPath path;
            path.addRoundedRect(r, 4, 4);
            p.setRenderHint(QPainter::Antialiasing, true);
            p.fillPath(path, col);
            p.setPen(QPen(col.lighter(150), 1));
            p.drawPath(path);
            p.setRenderHint(QPainter::Antialiasing, false);
            if (smp && !smp->peaks.empty()) {
                p.setPen(QColor(170, 230, 190, c.mute ? 90 : 200));
                const double mid = r.center().y(), half = r.height() / 2 - 2;
                const int x0 = std::max(kNameW, int(r.left())), x1 = std::min(width(), int(r.right()));
                for (int x = x0; x < x1; ++x) {
                    const double ta = xToTime(x) - c.start + c.inPoint, tb = xToTime(x + 1) - c.start + c.inPoint;
                    const int ia = std::max(0, int(ta * 100)), ib = std::min(int(smp->peaks.size()), std::max(ia + 1, int(tb * 100)));
                    float pk = 0;
                    for (int k = ia; k < ib; ++k)
                        pk = std::max(pk, smp->peaks[size_t(k)]);
                    // Square root: quiet sound still shows (closer to how loud it sounds).
                    const double hgt = std::sqrt(std::min(1.f, pk * float(c.volume))) * half;
                    p.drawLine(QPointF(x + 0.5, mid - hgt), QPointF(x + 0.5, mid + hgt));
                }
            }
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(0, 0, 0, 110));
            if (c.fadeIn > 0) {
                QPolygonF w;
                w << r.topLeft() << QPointF(r.left() + c.fadeIn * pps, r.top()) << r.bottomLeft();
                p.drawPolygon(w);
            }
            if (c.fadeOut > 0) {
                QPolygonF w;
                w << QPointF(r.right() - c.fadeOut * pps, r.top()) << r.topRight() << r.bottomRight();
                p.drawPolygon(w);
            }
            p.setPen(Look::ui(QColor(240, 240, 240)));
            QString label = c.name;
            if (!smp)
                label += "  (file missing)";
            else if (c.mute)
                label += "  (muted)";
            else if (std::abs(c.volume - 1) > 1e-6)
                label += QString("  %1%").arg(int(std::lround(c.volume * 100)));
            if (c.link)
                label = "🔗 " + label;
            p.drawText(r.adjusted(6, 0, -4, 0), Qt::AlignTop | Qt::AlignLeft,
                       p.fontMetrics().elidedText(label, Qt::ElideRight, int(r.width()) - 10));
            p.restore();
        }
        const int needed = kRulerH + kTrackH * (base + audioRowCount()) + 4;
        if (minimumHeight() != needed)
            const_cast<VideoTimeline*>(this)->setMinimumHeight(needed);
    }

    // Name column edge.
    p.setPen(Look::ui(QColor(25, 25, 25)));
    p.drawLine(kNameW, 0, kNameW, height());
    p.setPen(Look::ui(QColor(170, 170, 170)));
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
    const int ar = audioRowAt(pos.y());
    if (ar >= 0) {
        const std::vector<Audio::Clip> audio = Audio::clips(m_doc);
        if (ar < int(audio.size())) {
            const QRectF r = audioRect(ar, audio[size_t(ar)]);
            if (pos.x() >= r.left() - kEdge && pos.x() <= r.right() + kEdge) {
                m_dragAudio = ar;
                m_audioOrig = m_audioDrag = audio[size_t(ar)];
                const Audio::SamplesPtr smp = Audio::load(Audio::resolvePath(m_doc, m_audioOrig.path));
                m_audioMax = smp ? smp->seconds() : 0;
                m_pressTime = xToTime(pos.x());
                if (std::abs(pos.x() - r.left()) <= kEdge)
                    m_drag = TrimStart;
                else if (std::abs(pos.x() - r.right()) <= kEdge)
                    m_drag = TrimEnd;
                else
                    m_drag = Move;
                update();
                return;
            }
        }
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
    m_dragKey = keyframeAt(pos, t);
    if (m_dragKey >= 0)
        m_drag = KeyMove;
    else if (std::abs(pos.x() - r.left()) <= kEdge)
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
            if (keyframeAt(pos, t) >= 0)
                shape = Qt::PointingHandCursor;
            else if (std::abs(pos.x() - r.left()) <= kEdge || std::abs(pos.x() - r.right()) <= kEdge)
                shape = Qt::SizeHorCursor;
            else if (r.contains(pos))
                shape = Qt::OpenHandCursor;
        }
        const int ar = audioRowAt(pos.y());
        if (ar >= 0 && pos.x() > kNameW) {
            const std::vector<Audio::Clip> audio = Audio::clips(m_doc);
            if (ar < int(audio.size())) {
                const QRectF r = audioRect(ar, audio[size_t(ar)]);
                if (std::abs(pos.x() - r.left()) <= kEdge || std::abs(pos.x() - r.right()) <= kEdge)
                    shape = Qt::SizeHorCursor;
                else if (r.contains(pos))
                    shape = Qt::OpenHandCursor;
            }
        }
        setCursor(shape);
        return;
    }
    const double tNow = xToTime(pos.x());
    const double fps = Video::fps(m_doc);
    const double minLen = 1.0 / fps;
    if (m_dragAudio >= 0 && m_drag != Scrub) {
        const Audio::Clip& o = m_audioOrig;
        const double origLen = Audio::clipLength(m_doc, o);
        const double origEnd = o.start + origLen;
        Audio::Clip& c = m_audioDrag;
        if (m_drag == Move) {
            c.start = std::max(0.0, snap(o.start + (tNow - m_pressTime), 6));
        } else if (m_drag == TrimStart) {
            // Can't start before the beginning of the sound.
            const double s0 = std::clamp(snap(tNow, 6), std::max(0.0, o.start - o.inPoint), origEnd - minLen);
            c.start = s0;
            c.inPoint = std::max(0.0, o.inPoint + (s0 - o.start));
            c.length = origEnd - s0;
        } else if (m_drag == TrimEnd) {
            double en = std::max(o.start + minLen, snap(tNow, 6));
            if (m_audioMax > 0)
                en = std::min(en, o.start + (m_audioMax - o.inPoint));
            c.length = en - o.start;
        }
        update();
        return;
    }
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
        m_dragClip.keys = m_origClip.keys; // the movement stays where it was
        for (Video::Key& k : m_dragClip.keys)
            k.t -= s - m_origClip.start;
        m_dragEnd = m_origEnd;
        break;
    }
    case KeyMove: {
        // Between its neighbors, never on top of one.
        const std::vector<Video::Key>& keys = m_origClip.keys;
        const size_t i = size_t(m_dragKey);
        double at = std::max(0.0, snap(m_origClip.start + keys[i].t + (tNow - m_pressTime), 6) - m_origClip.start);
        if (i > 0)
            at = std::max(at, keys[i - 1].t + minLen);
        if (i + 1 < keys.size())
            at = std::min(at, keys[i + 1].t - minLen);
        m_dragClip.keys[i].t = at;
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
    if (m_dragAudio >= 0) {
        const int idx = m_dragAudio;
        m_dragAudio = -1;
        std::vector<Audio::Clip> audio = Audio::clips(m_doc);
        const Audio::Clip& c = m_audioDrag;
        const bool changed = std::abs(c.start - m_audioOrig.start) > 1e-9 || std::abs(c.length - m_audioOrig.length) > 1e-9
                             || std::abs(c.inPoint - m_audioOrig.inPoint) > 1e-9;
        if (idx < int(audio.size()) && changed && (d == Move || d == TrimStart || d == TrimEnd)) {
            audio[size_t(idx)] = c;
            const double end = c.start + Audio::clipLength(m_doc, c);
            if (end > Video::duration(m_doc) + 1e-9)
                Video::setDuration(m_doc, end);
            Audio::setClips(m_doc, audio, d == Move ? "Move Audio" : "Trim Audio");
        }
        update();
        return;
    }
    if (d == KeyMove) {
        Layer* l = m_doc->findLayer(m_dragLayer);
        const size_t i = size_t(m_dragKey);
        m_dragKey = -1;
        if (l && i < m_dragClip.keys.size()) {
            const double at = m_dragClip.keys[i].t;
            if (std::abs(at - m_origClip.keys[i].t) > 1e-9)
                Video::setKeys(m_doc, l, m_dragClip.keys, "Move Keyframe in Time");
            Video::setTime(m_doc, m_dragClip.start + at);
            emit timeScrubbed();
        }
        update();
        return;
    }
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
    const int ar = audioRowAt(e->pos().y());
    if (ar >= 0) {
        audioMenu(e->globalPos(), ar);
        return;
    }
    const int t = trackAt(e->pos().y());
    if (t < 0)
        return;
    Layer* l = tracks()[size_t(t)];
    m_doc->setActiveLayer(l);
    const quint64 id = l->id();
    QPointer<Document> doc = m_doc;
    QMenu menu(this);
    if (!l->adjustment) {
        const int under = keyframeAt(e->pos(), t);
        const double head = Video::time(m_doc);
        const bool inside = head >= Video::clip(m_doc, l).start - 1e-6 && head <= Video::clipEnd(m_doc, l) + 1e-6;
        auto with = [doc, id](const std::function<void(Layer*)>& f) {
            return [doc, id, f] {
                if (Layer* layer = doc ? doc->findLayer(id) : nullptr)
                    if (!doc->refusesEdit(layer))
                        f(layer);
            };
        };
        menu.addAction("Animate on Canvas", this, [this] { emit animateRequested(); });
        if (under >= 0) {
            menu.addAction("Delete This Keyframe", this, with([doc, under](Layer* layer) { Video::removeKey(doc, layer, under); }));
            QMenu* ease = menu.addMenu("Movement After It");
            for (int i = 0; i < int(Video::Ease::Count); ++i) {
                QAction* a = ease->addAction(Video::easeName(Video::Ease(i)), this, with([doc, under, i](Layer* layer) {
                    std::vector<Video::Key> keys = Video::clip(doc, layer).keys;
                    if (under < int(keys.size())) {
                        keys[size_t(under)].ease = Video::Ease(i);
                        Video::setKeys(doc, layer, keys, "Keyframe Movement");
                    }
                }));
                a->setCheckable(true);
                a->setChecked(int(Video::clip(m_doc, l).keys[size_t(under)].ease) == i);
            }
        } else {
            menu.addAction("Add Keyframe at Playhead", this, with([doc, head](Layer* layer) {
                Video::setKey(doc, layer, head, Video::motion(doc, layer, head), "Add Keyframe");
            }))->setEnabled(inside);
        }
        QMenu* moves = menu.addMenu("Ready-Made Movements");
        const QStringList names = Video::presetNames();
        for (int i = 0; i < names.size(); ++i)
            moves->addAction(names[i], this, with([doc, i](Layer* layer) { Video::applyPreset(doc, layer, i); }));
        menu.addAction("Clear Keyframes", this, with([doc](Layer* layer) { Video::setKeys(doc, layer, {}, "Clear Keyframes"); }))
            ->setEnabled(!Video::clip(m_doc, l).keys.empty());
        menu.addSeparator();
    }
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

void VideoTimeline::audioMenu(const QPoint& globalPos, int index)
{
    QPointer<Document> doc = m_doc;
    const std::vector<Audio::Clip> audio = Audio::clips(doc);
    QMenu menu(this);
    menu.addAction("Add Audio…", this, [this] { emit addAudioRequested(); });
    if (index < int(audio.size())) {
        const Audio::Clip c = audio[size_t(index)];
        const QString id = c.id;
        auto change = [doc, id](const QString& history, const std::function<void(Audio::Clip&)>& f) {
            if (!doc)
                return;
            std::vector<Audio::Clip> list = Audio::clips(doc);
            for (Audio::Clip& a : list)
                if (a.id == id)
                    f(a);
            Audio::setClips(doc, list, history);
        };
        menu.addSeparator();
        menu.addAction(QString("Volume (%1%)…").arg(int(std::lround(c.volume * 100))), this, [this, change, c] {
            bool ok = false;
            const int v = QInputDialog::getInt(this, "Audio Volume", "Volume (%):", int(std::lround(c.volume * 100)), 0, 200, 5, &ok);
            if (ok)
                change("Audio Volume", [v](Audio::Clip& a) { a.volume = v / 100.0; });
        });
        for (bool in : {true, false}) {
            QMenu* sub = menu.addMenu(in ? "Fade In" : "Fade Out");
            for (double s : {0.0, 0.25, 0.5, 1.0, 2.0, 3.0}) {
                QAction* a = sub->addAction(s == 0 ? QString("None") : QString("%1 sec").arg(s), this, [change, s, in] {
                    change(in ? "Audio Fade In" : "Audio Fade Out", [s, in](Audio::Clip& a2) { (in ? a2.fadeIn : a2.fadeOut) = s; });
                });
                a->setCheckable(true);
                a->setChecked(std::abs((in ? c.fadeIn : c.fadeOut) - s) < 1e-6);
            }
        }
        QAction* mute = menu.addAction("Mute", this, [change, c] {
            change(c.mute ? "Unmute Audio" : "Mute Audio", [](Audio::Clip& a) { a.mute = !a.mute; });
        });
        mute->setCheckable(true);
        mute->setChecked(c.mute);
        menu.addAction("Split at Playhead", this, [doc, id] {
            if (!doc)
                return;
            std::vector<Audio::Clip> list = Audio::clips(doc);
            const double t = Video::time(doc);
            for (size_t i = 0; i < list.size(); ++i) {
                if (list[i].id != id)
                    continue;
                const Audio::Clip a = list[i];
                const double len = Audio::clipLength(doc, a);
                if (t <= a.start + 1e-3 || t >= a.start + len - 1e-3)
                    return;
                Audio::Clip first = a, second = a;
                first.length = t - a.start;
                first.fadeOut = 0;
                second.start = t;
                second.inPoint = a.inPoint + (t - a.start);
                second.length = len - (t - a.start);
                second.fadeIn = 0;
                int n = 1;
                QStringList ids;
                for (const Audio::Clip& o : list)
                    ids << o.id;
                while (ids.contains(QString("a%1").arg(n)))
                    ++n;
                second.id = QString("a%1").arg(n);
                list[i] = first;
                list.insert(list.begin() + long(i) + 1, second);
                Audio::setClips(doc, list, "Split Audio");
                return;
            }
        });
        menu.addAction("Move to Playhead", this, [change, doc] {
            const double t = doc ? Video::time(doc) : 0;
            change("Move Audio", [t](Audio::Clip& a) { a.start = t; });
        });
        if (c.link)
            menu.addAction("Unlink From Video", this, [change] { change("Unlink Audio", [](Audio::Clip& a) { a.link = 0; }); });
        menu.addSeparator();
        menu.addAction("Delete Audio", this, [doc, id] {
            if (!doc)
                return;
            std::vector<Audio::Clip> list = Audio::clips(doc);
            list.erase(std::remove_if(list.begin(), list.end(), [&id](const Audio::Clip& a) { return a.id == id; }), list.end());
            Audio::setClips(doc, list, "Delete Audio");
        });
    }
    menu.exec(globalPos);
    update();
}
