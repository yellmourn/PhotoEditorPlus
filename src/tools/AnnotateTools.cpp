#include "tools/AnnotateTools.h"

#include "Annotations.h"
#include "CanvasView.h"
#include "Document.h"
#include "ImageOps.h"
#include "Layer.h"

#include "tools/PathTools.h"

#include <QDateTime>
#include <QJsonObject>
#include <QKeyEvent>
#include <QPainter>
#include <QPainterPath>
#include <QTransform>

#include <algorithm>
#include <cmath>

namespace {

constexpr double kPiA = 3.14159265358979323846;

// Index of the point within `radius` view pixels of `at`, or -1.
int nearest(const CanvasView* view, const std::vector<QPointF>& pts, const QPointF& at, double radius = 8)
{
    const QPointF v = view->imageToView(at);
    for (int i = int(pts.size()) - 1; i >= 0; --i)
        if (QLineF(view->imageToView(pts[size_t(i)]), v).length() <= radius)
            return i;
    return -1;
}

QPointF clampToDoc(const Document* d, const QPointF& p)
{
    return {std::clamp(p.x(), 0.0, double(d->width() - 1)), std::clamp(p.y(), 0.0, double(d->height() - 1))};
}

} // namespace

// ------------------------------------------------------------------ Color Sampler

void ColorSamplerTool::press(const ToolEvent& e)
{
    if (e.button != Qt::LeftButton)
        return;
    Annotations::Data a = Annotations::load(doc());
    std::vector<QPointF> centres;
    for (const QPointF& s : a.samplers)
        centres.push_back(s + QPointF(0.5, 0.5));
    const int hit = nearest(m_view, centres, e.pos);
    if (e.modifiers & Qt::AltModifier) {
        if (hit >= 0) {
            a.samplers.erase(a.samplers.begin() + hit);
            Annotations::save(doc(), a);
        }
        return;
    }
    if (hit >= 0) {
        m_drag = hit;
        return;
    }
    if (a.samplers.size() >= 10) {
        status("Up to 10 color samplers. Alt+click one to delete it.");
        return;
    }
    const QPointF p = clampToDoc(doc(), e.pos);
    a.samplers.push_back(QPointF(std::floor(p.x()), std::floor(p.y())));
    m_drag = int(a.samplers.size()) - 1;
    Annotations::save(doc(), a);
}

void ColorSamplerTool::move(const ToolEvent& e)
{
    if (m_drag < 0 || !(e.buttons & Qt::LeftButton))
        return;
    Annotations::Data a = Annotations::load(doc());
    if (m_drag >= int(a.samplers.size()))
        return;
    const QPointF p = clampToDoc(doc(), e.pos);
    a.samplers[size_t(m_drag)] = QPointF(std::floor(p.x()), std::floor(p.y()));
    Annotations::save(doc(), a);
}

void ColorSamplerTool::release(const ToolEvent&) { m_drag = -1; }

// ------------------------------------------------------------------ Ruler

void RulerTool::press(const ToolEvent& e)
{
    if (e.button != Qt::LeftButton)
        return;
    Annotations::Data a = Annotations::load(doc());
    m_last = e.pos;
    if (a.hasRuler) {
        std::vector<QPointF> ends{a.r0, a.r1};
        if (a.protractor)
            ends.push_back(a.r2);
        const int hit = nearest(m_view, ends, e.pos);
        if (hit == 0 && (e.modifiers & Qt::AltModifier) && !a.protractor) {
            // Alt-drag from the start point: a second arm, measuring the angle between them.
            a.protractor = true;
            a.r2 = e.pos;
            Annotations::save(doc(), a);
            m_drag = 2;
            return;
        }
        if (hit >= 0) {
            m_drag = hit;
            return;
        }
    }
    a.hasRuler = true;
    a.protractor = false;
    a.r0 = a.r1 = a.r2 = e.pos;
    Annotations::save(doc(), a);
    m_drag = 1;
}

void RulerTool::move(const ToolEvent& e)
{
    if (m_drag < 0 || !(e.buttons & Qt::LeftButton))
        return;
    Annotations::Data a = Annotations::load(doc());
    QPointF p = e.pos;
    const QPointF from = m_drag == 0 ? a.r1 : a.r0;
    if (e.modifiers & Qt::ShiftModifier) {
        // Shift: 45° steps.
        const QPointF d = p - from;
        const double ang = std::round(std::atan2(d.y(), d.x()) / (kPiA / 4)) * (kPiA / 4);
        const double len = std::hypot(d.x(), d.y());
        p = from + QPointF(std::cos(ang), std::sin(ang)) * len;
    }
    if (m_drag == 0) a.r0 = p;
    else if (m_drag == 1) a.r1 = p;
    else if (m_drag == 2) a.r2 = p;
    Annotations::save(doc(), a);
    const double len = Annotations::rulerLength(a);
    status(QString("Ruler: %1 px, angle %2°").arg(len, 0, 'f', 1).arg(Annotations::rulerAngle(a), 0, 'f', 1));
}

void RulerTool::release(const ToolEvent&)
{
    m_drag = -1;
    Annotations::Data a = Annotations::load(doc());
    if (a.hasRuler && Annotations::rulerLength(a) < 0.5 && !a.protractor) {
        a.hasRuler = false;
        Annotations::save(doc(), a);
    }
    emit m_view->toolSettingsChanged(); // options bar readouts
}

void RulerTool::paintOverlay(QPainter&) {}

// ------------------------------------------------------------------ Note

void NoteTool::press(const ToolEvent& e)
{
    if (e.button != Qt::LeftButton)
        return;
    Annotations::Data a = Annotations::load(doc());
    std::vector<QPointF> anchors;
    for (const auto& n : a.notes)
        anchors.push_back(n.pos + QPointF(8 / m_view->zoom(), -9 / m_view->zoom()));
    const int hit = nearest(m_view, anchors, e.pos, 11);
    if (hit >= 0 && (e.modifiers & Qt::AltModifier)) {
        a.notes.erase(a.notes.begin() + hit);
        a.currentNote = -1;
        Annotations::save(doc(), a);
        return;
    }
    if (hit >= 0) {
        a.currentNote = hit;
        m_drag = hit;
    } else {
        Annotations::Note n;
        n.pos = clampToDoc(doc(), e.pos);
        n.author = m_settings->noteAuthor;
        n.color = m_settings->noteColor;
        a.notes.push_back(n);
        a.currentNote = int(a.notes.size()) - 1;
        m_drag = a.currentNote;
    }
    Annotations::save(doc(), a);
    emit m_view->panelRequested("Notes");
}

void NoteTool::move(const ToolEvent& e)
{
    if (m_drag < 0 || !(e.buttons & Qt::LeftButton))
        return;
    Annotations::Data a = Annotations::load(doc());
    if (m_drag >= int(a.notes.size()))
        return;
    a.notes[size_t(m_drag)].pos = clampToDoc(doc(), e.pos);
    Annotations::save(doc(), a);
}

void NoteTool::release(const ToolEvent&) { m_drag = -1; }

// ------------------------------------------------------------------ Count

void CountTool::press(const ToolEvent& e)
{
    if (e.button != Qt::LeftButton)
        return;
    Annotations::Data a = Annotations::load(doc());
    auto& g = a.counts[size_t(std::clamp(a.currentCount, 0, int(a.counts.size()) - 1))];
    const int hit = nearest(m_view, g.points, e.pos);
    if (e.modifiers & Qt::AltModifier) {
        if (hit >= 0) {
            g.points.erase(g.points.begin() + hit);
            Annotations::save(doc(), a);
        }
        return;
    }
    if (hit >= 0) {
        m_drag = hit;
        return;
    }
    g.points.push_back(clampToDoc(doc(), e.pos));
    Annotations::save(doc(), a);
    status(QString("%1: %2").arg(g.name).arg(g.points.size()));
    emit m_view->toolSettingsChanged();
}

void CountTool::move(const ToolEvent& e)
{
    if (m_drag < 0 || !(e.buttons & Qt::LeftButton))
        return;
    Annotations::Data a = Annotations::load(doc());
    auto& g = a.counts[size_t(std::clamp(a.currentCount, 0, int(a.counts.size()) - 1))];
    if (m_drag < int(g.points.size())) {
        g.points[size_t(m_drag)] = clampToDoc(doc(), e.pos);
        Annotations::save(doc(), a);
    }
}

void CountTool::release(const ToolEvent&) { m_drag = -1; }

// ------------------------------------------------------------------ Perspective Crop

void PerspectiveCropTool::press(const ToolEvent& e)
{
    if (e.button != Qt::LeftButton)
        return;
    m_last = e.pos;
    if (m_active) {
        std::vector<QPointF> corners(m_quad.begin(), m_quad.end());
        m_drag = nearest(m_view, corners, e.pos, 9);
        if (m_drag < 0 && m_quad.containsPoint(e.pos, Qt::OddEvenFill))
            m_drag = 4; // move the whole box
        if (m_drag >= 0)
            return;
    }
    m_active = true;
    m_drawing = true;
    m_start = e.pos;
    m_quad = QPolygonF({e.pos, e.pos, e.pos, e.pos});
}

void PerspectiveCropTool::move(const ToolEvent& e)
{
    if (!(e.buttons & Qt::LeftButton))
        return;
    if (m_drawing) {
        const QRectF r = QRectF(m_start, e.pos).normalized();
        m_quad = QPolygonF({r.topLeft(), r.topRight(), r.bottomRight(), r.bottomLeft()});
        updateView();
        return;
    }
    if (m_drag == 4) {
        m_quad.translate(e.pos - m_last);
        m_last = e.pos;
        updateView();
    } else if (m_drag >= 0) {
        m_quad[m_drag] = e.pos;
        updateView();
    }
}

void PerspectiveCropTool::release(const ToolEvent&)
{
    if (m_drawing) {
        m_drawing = false;
        const QRectF r = m_quad.boundingRect();
        if (r.width() < 3 || r.height() < 3) {
            cancel();
            return;
        }
        status("Drag the corners onto the edges of something that should be rectangular, then press Enter.");
    }
    m_drag = -1;
    updateView();
}

bool PerspectiveCropTool::key(QKeyEvent* e)
{
    if (!m_active)
        return false;
    if (e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) {
        commit();
        return true;
    }
    if (e->key() == Qt::Key_Escape) {
        cancel();
        return true;
    }
    return false;
}

void PerspectiveCropTool::commit()
{
    if (!m_active)
        return;
    m_active = false;
    // Output size from the average lengths of opposite edges, or the options bar's W x H.
    const auto len = [this](int a, int b) { return QLineF(m_quad[a], m_quad[b]).length(); };
    int w = int(std::round((len(0, 1) + len(3, 2)) / 2)), h = int(std::round((len(0, 3) + len(1, 2)) / 2));
    if (m_settings->cropW >= 1 && m_settings->cropH >= 1 && m_settings->cropRatioMode == 1) {
        w = int(m_settings->cropW);
        h = int(m_settings->cropH);
    }
    if (w >= 1 && h >= 1)
        ImageOps::perspectiveCrop(doc(), m_quad, QSize(w, h));
    updateView();
}

void PerspectiveCropTool::cancel()
{
    m_active = false;
    m_drawing = false;
    m_drag = -1;
    updateView();
}

void PerspectiveCropTool::paintOverlay(QPainter& p)
{
    if (!m_active)
        return;
    QPolygonF v;
    for (const QPointF& q : m_quad)
        v << m_view->imageToView(q);
    QPainterPath outside;
    outside.addRect(m_view->flatRect());
    QPainterPath inside;
    inside.addPolygon(v);
    inside.closeSubpath();
    p.fillPath(outside.subtracted(inside), QColor(0, 0, 0, 120));
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(Qt::white, 1));
    p.setBrush(Qt::NoBrush);
    p.drawPolygon(v);
    // Grid inside the box shows the perspective.
    QTransform t;
    if (QTransform::quadToQuad(QPolygonF({QPointF(0, 0), QPointF(1, 0), QPointF(1, 1), QPointF(0, 1)}), v, t)) {
        p.setPen(QPen(QColor(255, 255, 255, 90), 1));
        for (int i = 1; i < 3; ++i) {
            p.drawLine(t.map(QPointF(i / 3.0, 0)), t.map(QPointF(i / 3.0, 1)));
            p.drawLine(t.map(QPointF(0, i / 3.0)), t.map(QPointF(1, i / 3.0)));
        }
    }
    p.setPen(QPen(Qt::black, 1));
    p.setBrush(Qt::white);
    for (const QPointF& q : v)
        p.drawRect(QRectF(q.x() - 3.5, q.y() - 3.5, 7, 7));
}

// ------------------------------------------------------------------ Frame

QImage FrameTool::placeholder(const QSize& size)
{
    QImage img(size.expandedTo(QSize(1, 1)), QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    return img;
}

void FrameTool::makeFrame(Layer* layer, const VectorPath& path)
{
    layer->text.reset();
    layer->shape.reset();
    layer->hi = QImage();
    layer->image = placeholder(QSize(1, 1));
    layer->frameShape = 3;
    layer->frameRect = path.bounds().toAlignedRect();
    layer->offset = layer->frameRect.topLeft();
    layer->vmask = VectorMask::make(path, false);
}

void FrameTool::fillFrame(Layer* frame, const QImage& image)
{
    const QRect r = frame->frameRect;
    if (r.isEmpty() || image.isNull())
        return;
    const QImage scaled = image.scaled(r.size(), Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation)
                              .convertToFormat(QImage::Format_ARGB32_Premultiplied);
    frame->image = scaled;
    frame->offset = r.center() - QPoint(scaled.width() / 2, scaled.height() / 2) + QPoint(1, 1);
}

Layer* FrameTool::frameAt(Document* doc, const QPointF& pos, bool inSight)
{
    const QPoint at(int(std::floor(pos.x())), int(std::floor(pos.y())));
    Layer* hit = nullptr;
    std::function<void(Layer*, bool)> walk = [&](Layer* g, bool visible) { // later = higher in the stack
        for (const auto& c : g->children) {
            const bool vis = visible && c->visible && c->opacity > 25;
            if (c->isGroup)
                walk(c.get(), vis);
            else if (vis && c->frameShape && c->frameRect.contains(at))
                hit = c.get();
            else if (inSight && vis && !c->isSpecial() && c->bounds().contains(at) && qAlpha(c->image.pixel(at - c->offset)) > 40 &&
                     c->mask.valueAt(at.x(), at.y()) > 40)
                hit = nullptr;
        }
    };
    walk(doc->root(), true);
    return hit;
}

void FrameTool::press(const ToolEvent& e)
{
    if (e.button != Qt::LeftButton)
        return;
    m_dragging = true;
    m_start = m_end = e.pos;
}

void FrameTool::move(const ToolEvent& e)
{
    if (!m_dragging)
        return;
    m_end = e.pos;
    if (e.modifiers & Qt::ShiftModifier) {
        const double s = std::max(std::fabs(m_end.x() - m_start.x()), std::fabs(m_end.y() - m_start.y()));
        m_end = m_start + QPointF(m_end.x() < m_start.x() ? -s : s, m_end.y() < m_start.y() ? -s : s);
    }
    updateView();
}

void FrameTool::release(const ToolEvent&)
{
    if (!m_dragging)
        return;
    m_dragging = false;
    const QRect r = QRectF(m_start, m_end).normalized().toRect();
    updateView();
    if (r.width() < 4 || r.height() < 4)
        return;
    Document* d = doc();
    int n = 1;
    std::function<void(Layer*)> walk = [&](Layer* l) {
        for (const auto& c : l->children) {
            if (c->frameShape && c->name.startsWith("Frame "))
                n = std::max(n, c->name.mid(6).toInt() + 1);
            walk(c.get());
        }
    };
    walk(d->root());
    auto layer = Layer::createPixelLayer(QString("Frame %1").arg(n), placeholder(QSize(1, 1)), r.topLeft());
    layer->frameShape = m_settings->frameShape == 1 ? 2 : 1;
    layer->frameRect = r;
    // The frame's shape is a layer mask, so whatever is placed inside is cut to it.
    QImage m(r.size(), QImage::Format_Grayscale8);
    m.fill(0);
    {
        QImage argb(r.size(), QImage::Format_ARGB32_Premultiplied);
        argb.fill(Qt::black);
        QPainter p(&argb);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(Qt::white);
        if (layer->frameShape == 2)
            p.drawEllipse(QRectF(0, 0, r.width(), r.height()));
        else
            p.drawRect(QRectF(0, 0, r.width(), r.height()));
        p.end();
        m = argb.convertToFormat(QImage::Format_Grayscale8);
    }
    layer->mask.image = m;
    layer->mask.offset = r.topLeft();
    layer->mask.defaultColor = 0;
    Layer* active = d->activeLayer();
    Layer* parent = active && active->parent ? active->parent : d->root();
    const int index = active && active->parent ? active->indexInParent() + 1 : int(parent->children.size());
    parent->addChild(layer, index);
    d->setActiveLayer(layer.get());
    d->commit("Frame Tool");
    status("Frame made. Paste (Ctrl+V) or File > Place > Place Embedded to put a picture inside it.");
}

void FrameTool::paintOverlay(QPainter& p)
{
    // Outlines of every frame, plus the one being drawn.
    p.setRenderHint(QPainter::Antialiasing);
    std::function<void(Layer*)> walk = [&](Layer* l) {
        for (const auto& c : l->children) {
            if (c->frameShape && c->visible) {
                const QRectF v(m_view->imageToView(c->frameRect.topLeft()), m_view->imageToView(c->frameRect.bottomRight() + QPoint(1, 1)));
                p.setPen(QPen(QColor(0x2d, 0x8c, 0xeb), c.get() == doc()->activeLayer() ? 2 : 1));
                p.setBrush(Qt::NoBrush);
                if (c->frameShape == 3 && c->vmask) {
                    PathEdit::draw(p, m_view, c->vmask->path, {}, false);
                    continue;
                }
                if (c->frameShape == 2) p.drawEllipse(v); else p.drawRect(v);
                if (c->image.width() <= 1) {
                    // Empty frame: a cross like a placeholder.
                    p.setPen(QPen(QColor(0x2d, 0x8c, 0xeb, 120), 1));
                    p.drawLine(v.topLeft(), v.bottomRight());
                    p.drawLine(v.topRight(), v.bottomLeft());
                }
            }
            walk(c.get());
        }
    };
    walk(doc()->root());
    if (m_dragging) {
        const QRectF v(m_view->imageToView(m_start), m_view->imageToView(m_end));
        p.setPen(QPen(QColor(0x2d, 0x8c, 0xeb), 1, Qt::DashLine));
        p.setBrush(Qt::NoBrush);
        if (m_settings->frameShape == 1) p.drawEllipse(v.normalized()); else p.drawRect(v.normalized());
    }
}

// ------------------------------------------------------------------ Art History Brush

void ArtHistoryBrushTool::press(const ToolEvent& e)
{
    if (e.button != Qt::LeftButton)
        return;
    Document* d = doc();
    Layer* layer = ToolUtil::paintableLayer(m_view, d);
    if (!layer)
        return;
    const Layer* src = d->historySourceLayer(layer->id());
    if (!src || src->image.isNull()) {
        status("Set the history state to paint from in the History panel first (the brush box beside a state).");
        return;
    }
    ToolUtil::ensureCoversCanvas(layer, d->size());
    m_source = QImage(d->size(), QImage::Format_ARGB32_Premultiplied);
    m_source.fill(Qt::transparent);
    {
        QPainter p(&m_source);
        p.drawImage(src->offset, src->image);
    }
    m_layer = layer;
    m_painting = true;
    m_last = e.pos;
    m_seed = quint32(QDateTime::currentMSecsSinceEpoch());
    dab(e.pos);
}

void ArtHistoryBrushTool::move(const ToolEvent& e)
{
    if (!m_painting)
        return;
    const BrushParams& b = m_settings->brushFor(int(ToolId::ArtHistoryBrush));
    const double spacing = std::max(2.0, b.size * 0.5);
    QPointF d = e.pos - m_last;
    double len = std::hypot(d.x(), d.y());
    while (len >= spacing) {
        m_last += d / len * spacing;
        dab(m_last);
        d = e.pos - m_last;
        len = std::hypot(d.x(), d.y());
    }
}

void ArtHistoryBrushTool::release(const ToolEvent&)
{
    if (!m_painting)
        return;
    m_painting = false;
    m_layer = nullptr;
    m_source = QImage();
    doc()->commit("Art History Brush");
}

void ArtHistoryBrushTool::dab(const QPointF& at)
{
    if (!m_layer)
        return;
    const BrushParams& b = m_settings->brushFor(int(ToolId::ArtHistoryBrush));
    const int style = m_settings->artStyle;
    const double area = std::max(1, m_settings->artArea);
    const double size = std::max(1, b.size);
    // Style table: stroke length (x brush size), curl, number per dab.
    static const struct { double len; double curl; int count; } styles[] = {
        {0.8, 0.0, 6},  // Tight Short
        {1.6, 0.0, 6},  // Tight Medium
        {3.0, 0.0, 6},  // Tight Long
        {1.5, 0.0, 4},  // Loose Medium
        {3.0, 0.0, 4},  // Loose Long
        {0.3, 0.0, 10}, // Dab
        {1.6, 1.0, 6},  // Tight Curl
        {3.0, 1.0, 6},  // Tight Curl Long
        {1.6, 1.0, 4},  // Loose Curl
        {3.0, 1.0, 4},  // Loose Curl Long
    };
    const auto& st = styles[std::clamp(style, 0, 9)];
    const bool loose = style == 3 || style == 4 || style >= 8;
    const ImageOps::KeepTransparency keep(m_layer); // (ends after the painter)
    QPainter p(&m_layer->image);
    p.translate(-m_layer->offset);
    p.setRenderHint(QPainter::Antialiasing);
    p.setOpacity(b.opacity / 100.0);
    const int n = std::max(1, int(st.count * area / 50.0));
    const double tol = m_settings->artTolerance / 100.0 * 255;
    for (int i = 0; i < n; ++i) {
        m_seed = m_seed * 1664525u + 1013904223u;
        const double r1 = (m_seed >> 8) / 16777216.0;
        m_seed = m_seed * 1664525u + 1013904223u;
        const double r2 = (m_seed >> 8) / 16777216.0;
        m_seed = m_seed * 1664525u + 1013904223u;
        const double r3 = (m_seed >> 8) / 16777216.0;
        const QPointF s = at + QPointF((r1 - 0.5) * area, (r2 - 0.5) * area);
        const QPoint sp = s.toPoint();
        if (!QRect(QPoint(), m_source.size()).contains(sp))
            continue;
        const QRgb src = m_source.pixel(sp);
        if (qAlpha(src) == 0)
            continue;
        if (tol > 0) {
            // Only paint where the picture differs from the history state by more than the tolerance.
            const QPoint lp = sp - m_layer->offset;
            if (QRect(QPoint(), m_layer->image.size()).contains(lp)) {
                const QRgb cur = m_layer->image.pixel(lp);
                const int diff = std::abs(qRed(cur) - qRed(src)) + std::abs(qGreen(cur) - qGreen(src)) + std::abs(qBlue(cur) - qBlue(src));
                if (diff / 3.0 < tol)
                    continue;
            }
        }
        // Follow the picture's edges: strokes run along the direction of least change.
        auto lum = [this](int x, int y) {
            x = std::clamp(x, 0, m_source.width() - 1);
            y = std::clamp(y, 0, m_source.height() - 1);
            return qGray(m_source.pixel(x, y));
        };
        const double gx = lum(sp.x() + 2, sp.y()) - lum(sp.x() - 2, sp.y());
        const double gy = lum(sp.x(), sp.y() + 2) - lum(sp.x(), sp.y() - 2);
        double ang = (gx == 0 && gy == 0) ? r3 * 2 * kPiA : std::atan2(gy, gx) + kPiA / 2;
        if (loose)
            ang += (r3 - 0.5) * 1.2;
        const double len = st.len * size;
        QPainterPath path(s);
        QPointF cur = s;
        const int segs = 6;
        for (int k = 1; k <= segs; ++k) {
            ang += st.curl * 0.45;
            cur += QPointF(std::cos(ang), std::sin(ang)) * (len / segs);
            path.lineTo(cur);
        }
        QColor c = QColor::fromRgba(qUnpremultiply(src));
        c.setAlpha(255);
        p.setPen(QPen(c, std::max(1.0, size * (style == 5 ? 0.5 : 0.22)), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPath(path);
    }
    p.end();
    const int reach = int(area + st.len * size * 2 + size);
    doc()->refresh(QRect(at.toPoint() - QPoint(reach, reach), QSize(reach * 2, reach * 2)));
}
