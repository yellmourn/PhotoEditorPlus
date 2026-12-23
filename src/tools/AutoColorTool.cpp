#include "tools/AutoColorTool.h"

#include "CanvasView.h"
#include "Compositor.h"
#include "Document.h"
#include "ImageOps.h"
#include "Layer.h"

#include <QGuiApplication>
#include <QPainter>

#include <cstring>

namespace {
const char* const kStrokes = "Color Strokes";
const char* const kColors = "Colors (Auto)";

Layer* named(const Document* d, const char* name)
{
    Layer* found = nullptr;
    if (d)
        ImageOps::forEachLayer(d->root(), [&](Layer* l) {
            if (!l->isGroup && l->name == QLatin1String(name))
                found = l;
        });
    return found;
}

QImage canvasPart(const Layer* l, const QSize& size)
{
    QImage out(size, QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    if (l && !l->image.isNull()) {
        QPainter p(&out);
        p.drawImage(l->offset, l->image);
    }
    return out;
}
} // namespace

Layer* AutoColorTool::strokesLayer(const Document* d) { return named(d, kStrokes); }
Layer* AutoColorTool::colorsLayer(const Document* d) { return named(d, kColors); }

bool AutoColorTool::apply(Document* d, int lines, double gap, Cache* cache)
{
    Layer* strokes = strokesLayer(d);
    if (!strokes)
        return false;
    Layer* colors = colorsLayer(d);
    if (colors && d->refusesEdit(colors))
        return false;
    // The drawing: everything that shows, without our own two layers.
    const bool was = colors && colors->visible;
    if (colors)
        colors->visible = false;
    const bool strokesWere = strokes->visible;
    strokes->visible = false;
    QImage drawing(d->size(), QImage::Format_ARGB32_Premultiplied);
    drawing.fill(Qt::transparent);
    Compositor::render(*d->root(), drawing, drawing.rect());
    if (colors)
        colors->visible = was;
    strokes->visible = strokesWere;
    Cache local;
    Cache& c = cache ? *cache : local;
    if (c.areas.count == 0 || c.lines != lines || c.gap != gap || c.drawing != drawing) {
        c.drawing = drawing;
        c.lines = lines;
        c.gap = gap;
        c.areas = LineArt::areas(LineArt::openParts(drawing, lines), d->width(), d->height(), gap);
    }
    QImage result = LineArt::colored(c.areas, canvasPart(strokes, d->size()));
    if (!colors) {
        auto l = Layer::createPixelLayer(kColors, result);
        l->blend = BlendMode::Multiply;
        // On top of the drawing, right under the strokes.
        Layer* parent = strokes->parent;
        parent->addChild(l, strokes->indexInParent());
    } else {
        colors->image = result;
        colors->offset = QPoint();
        colors->hi = QImage();
        colors->visible = true;
    }
    return true;
}

void AutoColorTool::press(const ToolEvent& e)
{
    if (e.button != Qt::LeftButton)
        return;
    Document* d = doc();
    Layer* strokes = strokesLayer(d);
    if (strokes && d->refusesEdit(strokes))
        return;
    m_strokes = canvasPart(strokes, d->size());
    m_erase = bool(e.modifiers & Qt::AltModifier);
    beginStroke(e.pos);
    updateView();
}

void AutoColorTool::stamp(const QPointF& at)
{
    if (m_strokes.isNull())
        return;
    QPainter p(&m_strokes);
    p.setCompositionMode(QPainter::CompositionMode_Source);
    p.setPen(Qt::NoPen);
    QColor c = m_settings->foreground;
    if (m_settings->autoColorEmpty)
        c = QColor(255, 0, 255, kKeepEmpty);
    p.setBrush(m_erase ? QColor(0, 0, 0, 0) : c);
    const double r = std::max(0.6, diameter() / 2.0);
    p.drawEllipse(at, r, r); // hard edges on purpose
}

void AutoColorTool::release(const ToolEvent&)
{
    if (!m_painting)
        return;
    m_painting = false;
    Document* d = doc();
    Layer* strokes = strokesLayer(d);
    if (!strokes) {
        if (m_erase) {
            m_strokes = QImage();
            updateView();
            return;
        }
        auto l = Layer::createPixelLayer(kStrokes, m_strokes);
        l->visible = false;
        d->root()->addChild(l, int(d->root()->children.size()));
        strokes = l.get();
    }
    strokes->image = m_strokes;
    strokes->offset = QPoint();
    m_strokes = QImage();
    update();
}

void AutoColorTool::update()
{
    Document* d = doc();
    if (!strokesLayer(d))
        return;
    QGuiApplication::setOverrideCursor(Qt::WaitCursor);
    const bool done = apply(d, m_settings->autoColorLines, m_settings->autoColorGap, &m_cache);
    QGuiApplication::restoreOverrideCursor();
    if (done)
        d->commit("Auto Color");
    updateView();
}

void AutoColorTool::clearStrokes()
{
    Document* d = doc();
    Layer* s = strokesLayer(d);
    if (!s)
        return;
    s->image.fill(Qt::transparent);
    update();
}

void AutoColorTool::finish()
{
    Document* d = doc();
    Layer* s = strokesLayer(d);
    if (!s) {
        status("Paint a few strokes first.");
        return;
    }
    if (d->refusesEdit(s))
        return;
    if (Layer* c = colorsLayer(d)) {
        c->name = "Colors";
        d->setActiveLayer(c);
    }
    d->deleteLayer(s);
    m_cache = Cache();
    updateView();
    status("The colors are a normal layer now.");
}

void AutoColorTool::deactivate()
{
    m_painting = false;
    m_strokes = QImage();
    m_cache = Cache();
    m_hoverValid = false;
}

void AutoColorTool::paintOverlay(QPainter& p)
{
    if (m_settings->autoColorShow || m_painting) {
        const Layer* l = strokesLayer(doc());
        const QImage& img = m_painting && !m_strokes.isNull() ? m_strokes : l ? l->image : m_strokes;
        if (!img.isNull()) {
            p.save();
            p.setOpacity(0.85);
            const QPointF a = m_view->imageToView(QPointF(0, 0)), b = m_view->imageToView(QPointF(img.width(), img.height()));
            p.drawImage(QRectF(a, b), img);
            p.restore();
        }
    }
    MaskBrushBase::paintOverlay(p);
}
