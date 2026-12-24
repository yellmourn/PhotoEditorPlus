#include "tools/BalloonTool.h"

#include "CanvasView.h"
#include "Document.h"
#include "Layer.h"
#include "Templates.h"
#include "TextEngine.h"

#include <QApplication>
#include <QKeyEvent>
#include <QLineF>
#include <QPainter>

#include <cmath>

Layer* BalloonTool::current() const
{
    Document* d = doc();
    return d ? Balloon::shapeOf(d->activeLayer()) : nullptr;
}

CharStyle BalloonTool::letters(const ToolSettings& s, const Document* d)
{
    Templates::loadFonts();
    CharStyle c;
    c.family = "Comic Neue";
    c.style = "Bold";
    c.color = s.balloonInk;
    // About 45 lines on a page as high as the picture.
    c.size = std::clamp(std::round(d->height() / 42.0 * 72 / std::max(1.0, d->dpi())), 4.0, 400.0);
    return c;
}

BalloonTool::Hit BalloonTool::hit(const QPointF& pos) const
{
    const Layer* s = current();
    if (!s)
        return {};
    const Balloon::Data d = Balloon::data(s);
    const double near = 9 / m_view->zoom();
    if (d.style != Balloon::Caption) {
        for (size_t i = 0; i < d.tails.size(); ++i)
            if (QLineF(pos, d.tails[i].tip).length() < near)
                return {Tip, int(i)};
        for (size_t i = 0; i < d.tails.size(); ++i)
            if (d.style != Balloon::Radio && QLineF(pos, Balloon::bendPoint(d, i)).length() < near)
                return {Bend, int(i)};
    }
    const QPointF corners[] = {d.rect.topLeft(), d.rect.topRight(), d.rect.bottomRight(), d.rect.bottomLeft()};
    for (int i = 0; i < 4; ++i)
        if (QLineF(pos, corners[i]).length() < near)
            return {Corner, i};
    return Balloon::outline(d).contains(pos) ? Hit{Body, 0} : Hit{};
}

void BalloonTool::sync()
{
    const Layer* s = current();
    if (!s)
        return;
    const Balloon::Data d = Balloon::data(s);
    m_settings->balloonStyle = d.style;
    m_settings->balloonLine = int(std::lround(d.line));
    m_settings->balloonFill = d.fill;
    m_settings->balloonInk = d.ink;
    emit m_view->toolSettingsChanged();
}

void BalloonTool::press(const ToolEvent& e)
{
    if (e.button != Qt::LeftButton)
        return;
    Document* d = doc();
    const bool twice = m_clicked.isValid() && m_clicked.elapsed() < QApplication::doubleClickInterval()
                       && QLineF(m_clickPos, e.pos).length() * m_view->zoom() < 6;
    m_clicked.start();
    m_clickPos = e.pos;
    m_start = m_end = e.pos;
    m_changed = false;
    Hit h = hit(e.pos);
    if (h.mode == None) {
        // Another balloon under the pointer?
        const std::vector<Layer*> all = Balloon::all(d);
        for (auto it = all.rbegin(); it != all.rend(); ++it)
            if (Balloon::outline(Balloon::data(*it)).contains(e.pos)) {
                d->setActiveLayer(*it);
                h = {Body, 0};
                sync();
                break;
            }
    }
    if (h.mode == Body && twice) {
        m_clicked.invalidate();
        emit m_view->toolCommand("balloon:text");
        return;
    }
    if (h.mode == None) {
        m_mode = Draw;
        return;
    }
    Layer* s = current();
    if (!s || d->refusesEdit(s))
        return;
    m_mode = h.mode;
    m_index = h.index;
    if (h.mode == Tip || h.mode == Bend)
        m_tail = h.index;
    m_shape = s->id();
    m_old = m_now = Balloon::data(s);
}

void BalloonTool::move(const ToolEvent& e)
{
    if (m_mode == None) {
        m_hover = hit(e.pos);
        m_view->viewport()->setCursor(cursor());
        return;
    }
    m_end = e.pos;
    if (m_mode == Draw) {
        updateView();
        return;
    }
    Document* d = doc();
    Layer* s = d->findLayer(m_shape);
    if (!s)
        return;
    if (!m_changed && QLineF(m_start, e.pos).length() * m_view->zoom() < 3)
        return;
    m_changed = true;
    const QPointF by = e.pos - m_start;
    Balloon::Data n = m_old;
    switch (m_mode) {
    case Body:
        // The tail keeps pointing at the one who speaks; Shift takes it along.
        n.rect.translate(by);
        if (e.modifiers & Qt::ShiftModifier)
            for (Balloon::Tail& t : n.tails)
                t.tip += by;
        break;
    case Corner: {
        const QPointF fixed[] = {m_old.rect.bottomRight(), m_old.rect.bottomLeft(), m_old.rect.topLeft(), m_old.rect.topRight()};
        QRectF r = QRectF(fixed[m_index], e.pos).normalized();
        r.setWidth(std::max(r.width(), 12.0));
        r.setHeight(std::max(r.height(), 12.0));
        n.rect = r;
        break;
    }
    case Tip: n.tails[size_t(m_index)].tip = m_old.tails[size_t(m_index)].tip + by; break;
    case Bend: n.tails[size_t(m_index)].bend = Balloon::bendFor(m_old, size_t(m_index), e.pos); break;
    default: break;
    }
    m_now = n;
    Balloon::apply(d, s, n);
    updateView();
}

void BalloonTool::release(const ToolEvent&)
{
    const Mode mode = m_mode;
    m_mode = None;
    Document* d = doc();
    if (mode == None)
        return;
    if (mode == Draw) {
        QRectF r = QRectF(m_start, m_end).normalized();
        updateView();
        if (r.width() * m_view->zoom() < 8 || r.height() * m_view->zoom() < 8) {
            status("Drag to draw a speech balloon.");
            return;
        }
        Balloon::Data n;
        n.style = m_settings->balloonStyle;
        n.rect = r;
        n.line = m_settings->balloonLine;
        n.fill = m_settings->balloonFill;
        n.ink = m_settings->balloonInk;
        if (n.style != Balloon::Caption) {
            // Down to the left, or up when there is no room under it.
            const bool up = r.bottom() + r.height() * 0.6 > d->height();
            n.tails.push_back({QPointF(r.center().x() - r.width() * 0.22, up ? r.top() - r.height() * 0.5 : r.bottom() + r.height() * 0.5), 0.12});
        }
        m_tail = 0;
        Balloon::add(d, n, QString(), letters(*m_settings, d));
        d->commit("Speech Balloon");
        updateView();
        emit m_view->toolCommand("balloon:text");
        return;
    }
    if (m_changed)
        d->commit(mode == Body ? "Move Balloon" : mode == Corner ? "Resize Balloon" : "Balloon Tail");
    else
        sync();
    updateView();
}

void BalloonTool::command(const QString& what)
{
    Document* d = doc();
    Layer* s = current();
    if (!s) {
        if (what != "look")
            status("Click a speech balloon first, or drag to draw one.");
        return;
    }
    if (d->refusesEdit(s))
        return;
    Balloon::Data b = Balloon::data(s);
    if (what == "look") {
        b.style = m_settings->balloonStyle;
        b.line = m_settings->balloonLine;
        b.fill = m_settings->balloonFill;
        b.ink = m_settings->balloonInk;
        if (Balloon::Data::fromJson(b.toJson()).toJson() == Balloon::Data::fromJson(Balloon::data(s).toJson()).toJson())
            return;
        Balloon::apply(d, s, b);
        d->commit("Balloon Style");
    } else if (what == "tail+") {
        // To the side where there is no tail yet.
        const double side = b.tails.size() % 2 ? 1 : -1;
        b.tails.push_back({QPointF(b.rect.center().x() + side * b.rect.width() * 0.3, b.rect.bottom() + b.rect.height() * 0.5), -side * 0.12});
        m_tail = int(b.tails.size()) - 1;
        if (b.style == Balloon::Caption)
            b.style = m_settings->balloonStyle = Balloon::Box;
        Balloon::apply(d, s, b);
        d->commit("Add Tail");
        sync();
    } else if (what == "tail-") {
        if (b.tails.empty())
            return;
        const int i = m_tail >= 0 && m_tail < int(b.tails.size()) ? m_tail : int(b.tails.size()) - 1;
        b.tails.erase(b.tails.begin() + i);
        m_tail = -1;
        Balloon::apply(d, s, b);
        d->commit("Remove Tail");
    } else if (what == "fit") {
        Balloon::fitToText(d, s);
        d->commit("Fit Balloon to Text");
    }
    updateView();
}

bool BalloonTool::key(QKeyEvent* e)
{
    if (e->key() == Qt::Key_Escape && m_mode != None) {
        if (Layer* s = doc()->findLayer(m_shape); s && m_changed)
            Balloon::apply(doc(), s, m_old);
        m_mode = None;
        updateView();
        return true;
    }
    if ((e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) && current()) {
        emit m_view->toolCommand("balloon:text");
        return true;
    }
    if ((e->key() == Qt::Key_Delete || e->key() == Qt::Key_Backspace) && current()) {
        Layer* s = current();
        if (!doc()->refusesEdit(s))
            doc()->deleteLayer(s->parent && s->parent->parent ? s->parent : s);
        updateView();
        return true;
    }
    return false;
}

void BalloonTool::deactivate()
{
    m_mode = None;
    m_hover = {};
    m_clicked.invalidate();
}

QCursor BalloonTool::cursor() const
{
    switch (m_mode != None ? m_mode : m_hover.mode) {
    case Body: return Qt::SizeAllCursor;
    case Corner: return (m_mode != None ? m_index : m_hover.index) % 2 ? Qt::SizeBDiagCursor : Qt::SizeFDiagCursor;
    case Tip:
    case Bend: return Qt::PointingHandCursor;
    default: return Qt::CrossCursor;
    }
}

void BalloonTool::paintOverlay(QPainter& p)
{
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    const QColor blue(0x3d, 0xa5, 0xff), yellow(0xff, 0xc8, 0x3d);
    if (m_mode == Draw && m_start != m_end) {
        Balloon::Data n;
        n.style = m_settings->balloonStyle;
        n.rect = QRectF(m_view->imageToView(m_start), m_view->imageToView(m_end)).normalized();
        if (n.rect.width() > 4 && n.rect.height() > 4) {
            p.setPen(QPen(blue, 1.5));
            p.setBrush(QColor(255, 255, 255, 60));
            p.drawPath(Balloon::body(n));
        }
    }
    if (const Layer* s = m_mode == Draw ? nullptr : current()) {
        const Balloon::Data d = m_mode != None ? m_now : Balloon::data(s);
        const QPointF c[] = {m_view->imageToView(d.rect.topLeft()), m_view->imageToView(d.rect.topRight()), m_view->imageToView(d.rect.bottomRight()),
                             m_view->imageToView(d.rect.bottomLeft())};
        p.setPen(QPen(blue, 1, Qt::DashLine));
        p.setBrush(Qt::NoBrush);
        p.drawPolygon(c, 4);
        p.setPen(QPen(blue, 1.5));
        p.setBrush(Qt::white);
        for (const QPointF& q : c)
            p.drawRect(QRectF(q.x() - 4, q.y() - 4, 8, 8));
        if (d.style != Balloon::Caption)
            for (size_t i = 0; i < d.tails.size(); ++i) {
                p.setPen(QPen(Qt::black, 1));
                if (d.style != Balloon::Radio) {
                    p.setBrush(Qt::white);
                    p.drawEllipse(m_view->imageToView(Balloon::bendPoint(d, i)), 4, 4);
                }
                p.setBrush(yellow);
                p.drawEllipse(m_view->imageToView(d.tails[i].tip), 5.5, 5.5);
            }
    }
    p.restore();
}
