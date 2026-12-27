#include "tools/PluginTool.h"

#include "CanvasView.h"
#include "Document.h"
#include "dialogs/StopWindow.h"

#include <QApplication>
#include <QHash>
#include <QKeyEvent>
#include <QLineF>
#include <QPainter>
#include <QTimer>

#include <array>

PluginTool::~PluginTool() { end(true); }

const PyPlugins::Item* PluginTool::item() const { return PyPlugins::Catalog::get().item(PyPlugins::currentTool()); }

void PluginTool::end(bool keep)
{
    m_pressed = false;
    m_waiting = false;
    if (m_bridge) {
        const PyPlugins::Item* i = PyPlugins::Catalog::get().item(m_id);
        m_bridge->finish(i ? i->name : QString("Plug-in"), keep);
    }
}

bool PluginTool::send(const QString& kind, const ToolEvent& e, const QString& key)
{
    const PyPlugins::Item* now = item();
    PyPlugins::Window& w = PyPlugins::window();
    if (!now || !doc() || m_running || !w.app)
        return false;
    const PyPlugins::Item it = *now; // (the list may change meanwhile)
    const PyPlugins::Plugin* plugin = PyPlugins::Catalog::get().find(it.plugin);
    m_running = true;
    if (!m_bridge)
        m_bridge = std::make_unique<Script::Bridge>(w.app());
    const bool fresh = !m_host || m_host->dead() || m_id != it.id || m_hash != plugin->hash;
    if (!m_host || m_host->dead())
        m_host = PyPlugins::borrowHost();
    m_id = it.id;
    m_hash = plugin->hash;
    StopWindow wait(m_view->window(), "Plug-in", it.name, 1500);
    const PyPlugins::Host::Handlers handlers = {[&](const QString& fn, const QVariantList& args, QString* error) {
                                                    if (PyPlugins::opensWindow(fn))
                                                        wait.finish();
                                                    return m_bridge->call(fn, args, error);
                                                }, wait.asker()};
    auto job = [&](const QString& what) {
        QVariantMap j = PyPlugins::jobFor(it, PyPlugins::toolSettings(it.id));
        j["doc"] = m_bridge->idOf(doc());
        j["zoom"] = m_view->zoom();
        j["event"] = QVariantMap{{"kind", what}, {"x", e.pos.x()}, {"y", e.pos.y()}, {"sx", m_start.x()}, {"sy", m_start.y()},
                                 {"lx", m_last.x()}, {"ly", m_last.y()}, {"p", e.pressure}, {"shift", bool(e.modifiers & Qt::ShiftModifier)},
                                 {"ctrl", bool(e.modifiers & Qt::ControlModifier)}, {"alt", bool(e.modifiers & Qt::AltModifier)},
                                 {"right", e.button == Qt::RightButton || bool(e.buttons & Qt::RightButton)}, {"key", key}};
        return j;
    };
    if (w.quiet)
        w.quiet(true);
    QVariantMap a{{"ok", true}};
    if (fresh)
        a = m_host->run(job("start"), handlers);
    if (a.value("ok").toBool())
        a = m_host->run(job(kind), handlers);
    wait.finish();
    if (w.quiet)
        w.quiet(false);
    m_running = false;
    m_last = e.pos;
    if (a.value("ok").toBool()) {
        m_failed = false;
        m_overlay = a.value("overlay").toList();
        updateView();
        return a.value("used").toBool();
    }
    m_failed = true;
    m_overlay.clear();
    end(false);
    updateView();
    if (w.problem && !a.value("stopped").toBool()) // (not from inside a mouse event: a window may open)
        QTimer::singleShot(0, qApp, [it, a, show = w.problem] { show(it, a); });
    return false;
}

void PluginTool::flush()
{
    if (!m_waiting)
        return;
    m_waiting = false;
    send(m_pressed ? "drag" : "hover", m_next);
}

void PluginTool::press(const ToolEvent& e)
{
    const PyPlugins::Item* i = item();
    if (!i) {
        status("This plug-in is turned off. Pick another tool.");
        return;
    }
    if (m_running)
        return;
    flush();
    end(true);
    const bool twice = m_click.isValid() && m_click.elapsed() < QApplication::doubleClickInterval()
                       && QLineF(m_start, e.pos).length() * m_view->zoom() < QApplication::startDragDistance();
    if (twice)
        m_click.invalidate(); // (a third one starts anew)
    else
        m_click.start();
    m_start = m_last = e.pos;
    m_pressed = true;
    send(twice ? "double_click" : "press", e);
}

void PluginTool::move(const ToolEvent& e)
{
    const PyPlugins::Item* i = item();
    if (!i || m_running || (!m_pressed && (!i->hover || m_failed)))
        return;
    m_next = e;
    if (!m_waiting) {
        m_waiting = true;
        QTimer::singleShot(0, &m_context, [this] { flush(); });
    }
}

void PluginTool::release(const ToolEvent& e)
{
    if (!m_pressed || m_running)
        return;
    flush();
    if (!m_pressed) // it failed just now
        return;
    send("release", e);
    if (m_pressed)
        end(true);
}

void PluginTool::leave()
{
    if (m_pressed || m_running)
        return;
    m_waiting = false;
    m_overlay.clear();
    updateView();
}

bool PluginTool::key(QKeyEvent* e)
{
    if (m_running)
        return true;
    if (m_pressed && e->key() == Qt::Key_Escape) {
        end(false);
        m_overlay.clear();
        updateView();
        return true;
    }
    const PyPlugins::Item* i = item();
    if (!i || !i->keys || e->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))
        return false;
    static const QHash<int, QString> names = {{Qt::Key_Return, "enter"}, {Qt::Key_Enter, "enter"}, {Qt::Key_Escape, "escape"}, {Qt::Key_Backspace, "backspace"},
                                              {Qt::Key_Delete, "delete"}, {Qt::Key_Left, "left"}, {Qt::Key_Right, "right"}, {Qt::Key_Up, "up"},
                                              {Qt::Key_Down, "down"}, {Qt::Key_Tab, "tab"}, {Qt::Key_Space, "space"}};
    const QString name = names.value(e->key(), e->text().toLower());
    if (name.isEmpty())
        return false;
    ToolEvent at;
    at.pos = m_last;
    at.modifiers = e->modifiers();
    const bool used = send("key", at, name);
    if (used && !m_pressed)
        end(true);
    return used;
}

void PluginTool::deactivate()
{
    if (m_running) // the plug-in's own commands ask for this
        return;
    end(true);
    m_overlay.clear();
}

void PluginTool::paintOverlay(QPainter& p)
{
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    const double zoom = m_view->zoom();
    auto at = [this](const QVariant& x, const QVariant& y) { return m_view->imageToView(QPointF(x.toDouble(), y.toDouble())); };
    auto pen = [&p](const QVariantList& i, int color) { // a dark edge keeps it visible on every picture
        p.setBrush(Qt::NoBrush);
        const double w = i.value(color + 1).toDouble();
        return std::array<QPen, 2>{QPen(QColor(0, 0, 0, 130), w + 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin),
                                   QPen(QColor(i.value(color).toString()), w, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin)};
    };
    for (const QVariant& v : m_overlay) {
        const QVariantList i = v.toList();
        const QString kind = i.value(0).toString();
        if (kind == "line") {
            for (const QPen& q : pen(i, 5)) {
                p.setPen(q);
                p.drawLine(at(i.value(1), i.value(2)), at(i.value(3), i.value(4)));
            }
        } else if (kind == "circle") {
            const double r = i.value(3).toDouble() * zoom;
            for (const QPen& q : pen(i, 4)) {
                p.setPen(q);
                p.drawEllipse(at(i.value(1), i.value(2)), r, r);
            }
        } else if (kind == "box" || kind == "path") {
            QPolygonF line;
            const bool box = kind == "box";
            if (box) {
                line << at(i.value(1), i.value(2)) << at(i.value(3), i.value(2)) << at(i.value(3), i.value(4)) << at(i.value(1), i.value(4));
            } else {
                for (const QVariant& q : i.value(1).toList())
                    line << at(q.toList().value(0), q.toList().value(1));
            }
            const bool closed = box || i.value(2).toBool();
            for (const QPen& q : pen(i, box ? 5 : 3)) {
                p.setPen(q);
                closed ? p.drawPolygon(line) : p.drawPolyline(line);
            }
        } else if (kind == "text") {
            const QPointF pos = at(i.value(1), i.value(2));
            p.setPen(QColor(0, 0, 0, 170));
            p.drawText(pos + QPointF(1, 1), i.value(3).toString());
            p.setPen(QColor(i.value(4).toString()));
            p.drawText(pos, i.value(3).toString());
        } else if (kind == "picture") {
            const QImage img = i.value(4).value<QImage>();
            p.setOpacity(i.value(3).toDouble());
            p.setRenderHint(QPainter::SmoothPixmapTransform);
            p.drawImage(QRectF(at(i.value(1), i.value(2)), QSizeF(img.size()) * zoom), img);
            p.setOpacity(1);
        }
    }
    p.restore();
}

QCursor PluginTool::cursor() const
{
    const PyPlugins::Item* i = item();
    const QString c = i ? i->cursor : QString();
    return c == "arrow" ? Qt::ArrowCursor : c == "hand" ? Qt::PointingHandCursor : c == "none" ? Qt::BlankCursor : Qt::CrossCursor;
}

bool PluginTool::hidesCursor() const
{
    const PyPlugins::Item* i = item();
    return i && i->cursor == "none";
}
