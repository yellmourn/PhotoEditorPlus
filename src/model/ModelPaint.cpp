#include "ModelPaint.h"

#include "../CanvasView.h"
#include "../Compositor.h"
#include "../Document.h"
#include "../HighBit.h"
#include "../ImageOps.h"
#include "../Layer.h"
#include "../MyPaint.h"
#include "../Parallel.h"
#include "../tools/FillTools.h"
#include "../tools/PaintTool.h"

#include "ModelDoc.h"

#include <QHash>
#include <QJsonArray>
#include <QPainter>

#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>

namespace {

// Tiles shown around the canvas are for the flat texture: on the sheet the brush must not come back at the other side.
struct NoTiles {
    bool was = CanvasView::viewOptions().patternPreview;
    NoTiles() { CanvasView::viewOptions().patternPreview = false; }
    ~NoTiles() { CanvasView::viewOptions().patternPreview = was; }
};

inline int inside(int v, int n)
{
    const int m = v % n;
    return m < 0 ? m + n : m;
}

} // namespace

// ------------------------------------------------------------------ texture

template <class F>
void TextureSpots::walk(const Model3d& model, int triangle, const QSize& size, int top, int bottom, F&& spot)
{
    const QVector2D* uv = &model.uvs[qsizetype(triangle) * 3];
    const int w = size.width(), h = size.height();
    double x[3], y[3];
    for (int k = 0; k < 3; ++k) {
        x[k] = double(uv[k].x()) * w;
        y[k] = double(uv[k].y()) * h;
    }
    const double area = (x[1] - x[0]) * (y[2] - y[0]) - (y[1] - y[0]) * (x[2] - x[0]);
    if (std::abs(area) < 1e-9)
        return;
    const double lowX = std::min({x[0], x[1], x[2]}), highX = std::max({x[0], x[1], x[2]});
    const double lowY = std::min({y[0], y[1], y[2]}), highY = std::max({y[0], y[1], y[2]});
    if (highX - lowX > w * 64.0 || highY - lowY > h * 64.0)
        return;
    const int x0 = int(std::ceil(lowX - 0.501)), x1 = int(std::floor(highX - 0.499));
    int y0 = int(std::ceil(lowY - 0.501)), y1 = int(std::floor(highY - 0.499));
    const bool tiled = x0 < 0 || y0 < 0 || x1 >= w || y1 >= h;
    if (!tiled) {
        y0 = std::max(y0, top);
        y1 = std::min(y1, bottom);
    }
    const double bx = (y[2] - y[0]) / area, by = -(x[2] - x[0]) / area, cx = -(y[1] - y[0]) / area, cy = (x[1] - x[0]) / area;
    const double slack = 0.02 * (std::abs(bx) + std::abs(by) + std::abs(cx) + std::abs(cy)) + 1e-9;
    for (int py = y0; py <= y1; ++py) {
        const int ty = tiled ? inside(py, h) : py;
        if (ty < top || ty > bottom)
            continue;
        const double dy = py + 0.5 - y[0];
        for (int px = x0; px <= x1; ++px) {
            const double dx = px + 0.5 - x[0];
            const double b = dx * bx + dy * by, c = dx * cx + dy * cy;
            if (b < -slack || c < -slack || b + c > 1 + slack)
                continue;
            spot(tiled ? inside(px, w) : px, ty, float(b), float(c));
        }
    }
}

void TextureSpots::set(const ModelPtr& model, int material, const QSize& size)
{
    m_model = model;
    m_material = material;
    m_size = size;
    m_seams.clear();
    m_rows.clear();
    const int w = size.width(), h = size.height();
    QVector<int> from(qsizetype(w) * h, -1);
    int* f = from.data();
    parallelBands(0, h - 1, w * 4, [&](int top, int bottom) {
        for (int t = 0; t < model->triangles.size(); ++t)
            if (model->triangles[t].material == material)
                walk(*model, t, size, top, bottom, [&](int x, int y, float, float) { f[y * w + x] = y * w + x; });
    });
    // Ring after ring around everything that is used.
    const int rings = model->pixelated ? 0 : reach(size); // (there every texel around it may belong to something else)
    QVector<Seam> ring;
    std::mutex lock;
    for (int r = 0; r < rings; ++r) {
        ring.clear();
        parallelBands(0, h - 1, w * 2, [&](int top, int bottom) {
            QVector<Seam> mine;
            for (int y = top; y <= bottom; ++y)
                for (int x = 0; x < w; ++x) {
                    const int i = y * w + x;
                    if (f[i] >= 0)
                        continue;
                    int best = -1, distance = INT_MAX;
                    for (int dy = -1; dy <= 1; ++dy)
                        for (int dx = -1; dx <= 1; ++dx) {
                            const int nx = x + dx, ny = y + dy;
                            if (nx < 0 || ny < 0 || nx >= w || ny >= h)
                                continue;
                            const int s = f[ny * w + nx];
                            if (s < 0)
                                continue;
                            const int ex = s % w - x, ey = s / w - y, d = ex * ex + ey * ey;
                            if (d < distance) {
                                distance = d;
                                best = s;
                            }
                        }
                    if (best >= 0)
                        mine.append({i, best});
                }
            const std::lock_guard<std::mutex> guard(lock);
            ring += mine;
        });
        if (ring.isEmpty())
            break;
        for (const Seam& s : ring)
            f[s.to] = s.from;
        m_seams += ring;
    }
    std::sort(m_seams.begin(), m_seams.end(), [](const Seam& a, const Seam& b) { return a.to < b.to; });
    m_rows.resize(h + 1);
    int at = 0;
    for (int y = 0; y <= h; ++y) {
        while (at < m_seams.size() && m_seams[at].to < y * w)
            ++at;
        m_rows[y] = at;
    }
}

// ------------------------------------------------------------------ what is painted

struct ModelPaint::Target {
    Layer* layer = nullptr;
    bool mask = false;
    bool keepAlpha = false;
    QImage base; // as big as the layer (or the document, for a mask)
    QImage baseDeep, deep; // 16 and 32 bits
    QImage grey; // the mask as a picture
    QPoint offset;
    bool hasSelection = false;
};

ModelPaint::ModelPaint(CanvasView* canvas, ToolSettings* settings, QObject* parent) : QObject(parent), m_canvas(canvas), m_settings(settings) {}
ModelPaint::~ModelPaint() = default;

bool ModelPaint::canPaint(ToolId tool)
{
    switch (tool) {
    case ToolId::Brush: case ToolId::Pencil: case ToolId::Eraser: case ToolId::MixerBrush: case ToolId::ColorReplace: case ToolId::CloneStamp:
    case ToolId::PatternStamp: case ToolId::Heal: case ToolId::SpotHeal: case ToolId::Blur: case ToolId::Sharpen: case ToolId::Smudge:
    case ToolId::Dodge: case ToolId::Burn: case ToolId::Sponge: case ToolId::MyPaint: case ToolId::Gradient:
        return true;
    default:
        return false;
    }
}

void ModelPaint::setView(const ModelRender* render, const ModelProjection& projection, const QSize& view)
{
    if (m_busy)
        return;
    m_render = render;
    m_projection = projection;
    m_view = view;
    m_sheetStale = true;
}

ToolEvent ModelPaint::scaled(const ToolEvent& e) const
{
    ToolEvent s = e;
    s.pos = e.pos * m_scale;
    return s;
}

int ModelPaint::under(const QPointF& at, QPointF* uv, QVector3D* place) const
{
    if (!m_render || !m_render->model() || m_view.isEmpty() || m_render->pixels().isEmpty())
        return -1;
    const QSize s = m_render->size();
    const int x = int(std::floor(at.x() * s.width() / m_view.width())), y = int(std::floor(at.y() * s.height() / m_view.height()));
    if (x < 0 || y < 0 || x >= s.width() || y >= s.height())
        return -1;
    const ModelRender::Pixel& p = m_render->at(x, y);
    if (p.triangle < 0)
        return -1;
    const Model3d& model = *m_render->model();
    const float a = 1 - p.b - p.c;
    if (uv) {
        const QVector2D* c = &model.uvs[qsizetype(p.triangle) * 3];
        const QVector2D q = c[0] * a + c[1] * p.b + c[2] * p.c;
        *uv = QPointF(double(q.x()) - std::floor(double(q.x())), double(q.y()) - std::floor(double(q.y())));
    }
    if (place) {
        const int* v = model.triangles[p.triangle].v;
        *place = model.points[v[0]] * a + model.points[v[1]] * p.b + model.points[v[2]] * p.c;
    }
    return p.triangle;
}

// ------------------------------------------------------------------ the sheet

void ModelPaint::copySettings(ToolId tool)
{
    if (!m_own)
        m_own = std::make_unique<ToolSettings>();
    ToolSettings& s = *m_own;
    const auto slot = s.cloneSlots[0];
    s = *m_settings;
    for (BrushParams* b : {&s.brush, &s.eraser})
        b->size = std::max(1, int(std::lround(b->size * m_scale)));
    PaintTool::paramsFor(m_settings, tool); // (makes sure the tool has settings to copy)
    s.toolBrushes = m_settings->toolBrushes;
    for (auto& b : s.toolBrushes)
        b.second.size = std::max(1, int(std::lround(b.second.size * m_scale)));
    s.symmetry = 0;
    // The place to copy from is one on the model, not on this sheet.
    s.cloneSlot = 0;
    s.cloneSlots[0] = m_settings->cloneSlots[m_settings->cloneSlot];
    s.cloneSlots[0].point = slot.point;
    s.cloneSlots[0].set = slot.set;
}

void ModelPaint::prepareSheet(ToolId tool)
{
    // Fine enough for what the screen shows, also on screens with Windows scaling.
    // Twice as fine where that stays quick, because textures often have more detail than the view.
    const double area = double(m_view.width()) * m_view.height();
    const double screen = std::max(std::clamp(m_canvas->devicePixelRatioF(), 1.0, 2.0), std::min(2.0, std::sqrt(5e6 / std::max(1.0, area))));
    const QSize size = (QSizeF(m_view) * screen).toSize().expandedTo(QSize(1, 1));
    if (!m_sheet || m_sheet->size() != size || m_sheetStale) {
        m_scale = screen;
        if (!m_sheet || m_sheet->size() != size) {
            m_sheetView.reset();
            QImage empty(size, QImage::Format_ARGB32_Premultiplied);
            empty.fill(Qt::transparent);
            m_sheet = std::make_unique<Document>(empty);
            Layer* l = m_sheet->activeLayer();
            l->isBackground = false;
            l->name = "Sheet";
            connect(m_sheet.get(), &Document::imageChanged, this, [this] {
                const QRect r = m_sheet->changedRect();
                if (r.isNull())
                    m_changedAll = true;
                else
                    m_changed |= r;
            });
        }
        copySettings(tool);
        m_sheetView = std::make_unique<CanvasView>(m_sheet.get(), m_own.get(), nullptr, true);
        m_sheetView->setAttribute(Qt::WA_DontShowOnScreen);
        m_sheetView->resize(size + QSize(8, 8));
        m_sheetView->setZoomCentered(1);
        connect(m_sheetView.get(), &CanvasView::statusMessage, m_canvas, &CanvasView::statusMessage);
        connect(m_sheetView.get(), &CanvasView::strokeRedrawn, this, [this] {
            // From now on every move draws the shape anew.
            m_changedAll = m_redrawn = true;
            if (m_busy)
                projectChanges();
        });
        m_sheetStale = false;
        // The place to copy from, seen from here.
        if (m_haveSource) {
            m_own->cloneSlots[0].point = m_projection.point(m_source) * m_scale;
            m_own->cloneSlots[0].set = true;
        }
    } else {
        copySettings(tool);
    }
    m_sheetTool = tool;
    if (m_sheetView->tool() != tool)
        m_sheetView->setTool(tool);
}

bool ModelPaint::startSheet(ToolId tool)
{
    Layer* l = m_sheet->activeLayer();
    if (!l)
        return false;
    if (m_kind == Kind::Over) {
        QImage empty(m_sheet->size(), QImage::Format_ARGB32_Premultiplied);
        empty.fill(Qt::transparent);
        l->image = empty;
    } else if (m_kind == Kind::Erase) {
        QImage full(m_sheet->size(), QImage::Format_ARGB32_Premultiplied);
        full.fill(Qt::white);
        l->image = full;
    } else {
        // What the painted layer looks like from here, without light.
        Document* d = m_canvas->document();
        QImage texture;
        if (m_target->mask)
            texture = m_target->base;
        else if (m_settings->sampleAllLayers || ((tool == ToolId::CloneStamp || tool == ToolId::Heal) && m_settings->cloneSampleAll))
            texture = d->image();
        else
            texture = m_target->base.copy(QRect(-m_target->offset, d->size()));
        MipImage mips;
        mips.set(texture.convertToFormat(QImage::Format_ARGB32_Premultiplied));
        l->image = m_render->flat(mips, m_material, m_sheet->size());
    }
    l->offset = QPoint();
    l->hi = QImage();
    m_before = l->image;
    m_sheet->refresh();
    m_sheet->resetHistory("Sheet");
    m_changed = QRect();
    m_changedAll = m_redrawn = false;
    return true;
}

// ------------------------------------------------------------------ strokes

bool ModelPaint::press(const ToolEvent& e, ToolId tool)
{
    if (m_busy || e.button != Qt::LeftButton || !canPaint(tool))
        return false;
    Document* d = m_canvas->document();
    const ModelPtr model = m_render ? m_render->model() : nullptr;
    const int hit = under(e.pos);
    if (!d || !model || hit < 0)
        return false;
    if (d->quickMask() || d->editingAlpha() >= 0) {
        emit m_canvas->statusMessage(d->quickMask() ? "Leave Quick Mask (Q) to paint on the model." : "Choose a layer to paint on the model: an alpha channel is selected.");
        return true;
    }
    if ((tool == ToolId::CloneStamp || tool == ToolId::Heal) && !m_haveSource) {
        emit m_canvas->statusMessage("Hold Alt and click on the model to choose where to copy from first.");
        return true;
    }
    m_material = model->triangles[hit].material;
    auto target = std::make_unique<Target>();
    if (Layer* m = ToolUtil::maskTarget(d)) {
        if (d->refusesEdit(m))
            return true;
        target->layer = m;
        target->mask = true;
        target->base = ToolUtil::maskToGray(m, d->size());
        target->grey = target->base.copy();
    } else {
        Layer* l = ToolUtil::paintableLayer(m_canvas, d);
        if (!l)
            return true;
        ToolUtil::ensureCoversCanvas(l, d->size());
        target->layer = l;
        target->offset = l->offset;
        target->keepAlpha = l->isBackground || l->isLocked(Layer::LockTransparency);
        target->base = d->beginStrokePixels(l);
        if (target->base.constBits() == l->image.constBits())
            l->image = target->base.copy();
        if (HighBit::isDeep(d)) {
            target->baseDeep = HighBit::isFloat(d) ? HighBit::mergedFloat(*l, target->base) : HighBit::merged16(*l, target->base);
            target->deep = target->baseDeep.copy();
        }
    }
    target->hasSelection = d->hasSelection();
    m_target = std::move(target);

    if (wholeTexels(tool)) {
        m_kind = tool == ToolId::Eraser && !m_target->keepAlpha && !m_target->mask ? Kind::Erase : Kind::Over;
        const qsizetype need = qsizetype(d->width()) * d->height() * 4;
        if (m_paint.size() != need) {
            m_paint.fill(0, need);
            m_used = QRect();
        }
        m_touched = QRect();
        m_busy = m_texels = true;
        m_sheetTool = tool;
        m_lastTexel = e.pos;
        paintTexels(e.pos);
        return true;
    }
    const bool plainMode = m_settings->paintMode == int(BlendMode::Normal);
    m_kind = Kind::Change;
    if (tool == ToolId::Eraser)
        m_kind = m_target->keepAlpha || m_target->mask ? Kind::Over : Kind::Erase;
    else if (((tool == ToolId::Brush || tool == ToolId::Pencil) && plainMode) || tool == ToolId::PatternStamp || tool == ToolId::Gradient)
        m_kind = Kind::Over;
    else if (tool == ToolId::MyPaint) {
        const QJsonObject smudge = MyPaint::preset(m_settings->myPaintBrush).settings.value("settings").toObject().value("smudge").toObject();
        const bool mixes = smudge.value("base_value").toDouble() > 0 || !smudge.value("inputs").toObject().isEmpty();
        m_kind = m_settings->myPaintErase || (e.modifiers & Qt::AltModifier) ? Kind::Erase : mixes ? Kind::Change : Kind::Over;
    }
    if (!m_spots.fits(model, m_material, d->size()))
        m_spots.set(model, m_material, d->size());

    const NoTiles guard;
    // The eraser on a layer that stays full paints with the background color: here that is a brush.
    const bool asBrush = tool == ToolId::Eraser && m_kind == Kind::Over;
    prepareSheet(asBrush ? ToolId::Brush : tool);
    if (asBrush) {
        m_own->foreground = m_own->background;
        m_own->brush = m_own->eraser;
        m_own->paintMode = int(BlendMode::Normal);
        m_own->dyn.media = 0;
    }
    if (m_kind == Kind::Change && !m_warnedEmpty && !m_target->mask && !m_settings->sampleAllLayers && tool != ToolId::Brush && tool != ToolId::Pencil && tool != ToolId::MyPaint) {
        QPointF uv;
        under(e.pos, &uv);
        const QPoint at(int(uv.x() * d->width()) - m_target->offset.x(), int(uv.y() * d->height()) - m_target->offset.y());
        if (m_target->base.rect().contains(at) && qAlpha(m_target->base.pixel(at)) == 0)
            emit m_canvas->statusMessage("This layer is empty here, so there is nothing for this tool to change. Choose the layer below it in the Layers panel.");
    }
    if (!startSheet(tool)) {
        m_target.reset();
        return true;
    }
    const qsizetype need = qsizetype(d->width()) * d->height() * 4;
    if (m_paint.size() != need) {
        m_paint.fill(0, need);
        m_used = QRect();
    }
    m_touched = QRect();
    findFaces();
    m_busy = true;
    m_sheetView->currentTool()->press(scaled(e));
    projectChanges();
    return true;
}

void ModelPaint::move(const ToolEvent& e)
{
    m_hover = e.pos;
    if (!m_busy)
        return;
    if (m_texels) {
        paintTexels(e.pos);
        return;
    }
    const NoTiles guard;
    m_sheetView->currentTool()->move(scaled(e));
    projectChanges();
}

void ModelPaint::release(const ToolEvent& e)
{
    if (!m_busy)
        return;
    const NoTiles guard;
    Tool* tool = nullptr;
    if (m_texels) {
        paintTexels(e.pos);
    } else {
        tool = m_sheetView->currentTool();
        tool->release(scaled(e));
        projectChanges();
    }
    m_texels = false;
    Document* d = m_canvas->document();
    // Leave the buffer empty for the next stroke.
    const int w = d->width();
    for (int y = m_used.top(); y <= m_used.bottom(); ++y)
        std::fill_n(m_paint.begin() + (qsizetype(y) * w + m_used.left()) * 4, qsizetype(m_used.width()) * 4, quint16(0));
    m_used = QRect();
    m_busy = false;
    if (dynamic_cast<GradientTool*>(tool))
        tool->deactivate();
    const auto target = std::move(m_target);
    m_faces.clear();
    m_boxes.clear();
    if (m_touched.isEmpty())
        return;
    const QString name = m_sheetTool == ToolId::Gradient ? QStringLiteral("Gradient")
                         : m_sheetTool == ToolId::MyPaint ? QStringLiteral("MyPaint Brush") : PaintTool::historyName(m_sheetTool);
    if (target->mask) {
        d->commit(name);
        return;
    }
    if (!target->deep.isNull())
        HighBit::setHi(target->layer, target->deep, HighBit::depth(d));
    d->commitRegion(name, m_touched.adjusted(-2, -2, 2, 2), true);
}

void ModelPaint::cancel()
{
    if (m_busy) {
        ToolEvent e;
        e.button = Qt::LeftButton;
        release(e);
    }
}

void ModelPaint::setSource(const QPointF& at)
{
    QVector3D place;
    if (under(at, nullptr, &place) < 0) {
        emit m_canvas->statusMessage("Alt-click on the model to choose where to copy from.");
        return;
    }
    m_haveSource = true;
    m_source = place;
    m_sheetStale = true;
    emit m_canvas->statusMessage("Source set. Paint to copy from it.");
}

void ModelPaint::hover(const ToolEvent& e, ToolId tool)
{
    m_hover = e.pos;
    if (m_busy || !canPaint(tool) || m_view.isEmpty() || wholeTexels(tool))
        return;
    const NoTiles guard;
    prepareSheet(tool);
    if (Tool* t = m_sheetView->currentTool())
        t->move(scaled(e));
}

void ModelPaint::leave()
{
    m_hover = QPointF(-1, -1);
    if (m_sheetView && !m_busy)
        if (Tool* t = m_sheetView->currentTool())
            t->leave();
}

// ------------------------------------------------------------------ whole texels

bool ModelPaint::wholeTexels(ToolId tool) const
{
    return m_render && m_render->model() && m_render->model()->pixelated && (tool == ToolId::Pencil || tool == ToolId::Eraser);
}

// The square of texels the tool covers at a place of the texture: as big as its size says, but it stays on this side of the box.
QRect ModelPaint::texelsAt(int triangle, const QPointF& uv, ToolId tool) const
{
    const Document* d = m_canvas->document();
    const Model3d& model = *m_render->model();
    const int w = d->width(), h = d->height();
    const QVector2D* c = &model.uvs[qsizetype(triangle) * 3];
    // Two triangles make a side, and either one reaches to all its edges.
    const double l = std::min({c[0].x(), c[1].x(), c[2].x()}), r = std::max({c[0].x(), c[1].x(), c[2].x()});
    const double t = std::min({c[0].y(), c[1].y(), c[2].y()}), b = std::max({c[0].y(), c[1].y(), c[2].y()});
    const double u = uv.x() + std::floor(l), v = uv.y() + std::floor(t); // (a repeated texture: the copy that is here)
    const double x = (u < l - 1e-4 ? u + 1 : u) * w, y = (v < t - 1e-4 ? v + 1 : v) * h;
    const int n = std::clamp(PaintTool::paramsFor(m_settings, tool).size, 1, 512);
    const QRect whole(QPoint(int(std::floor(l * w + 0.01)), int(std::floor(t * h + 0.01))), QPoint(int(std::ceil(r * w - 0.01)) - 1, int(std::ceil(b * h - 0.01)) - 1));
    return QRect(int(std::floor(x - (n - 1) / 2.0)), int(std::floor(y - (n - 1) / 2.0)), n, n) & whole;
}

int ModelPaint::nearest(const QVector3D& place, int material, QPointF* uv) const
{
    const Model3d& model = *m_render->model();
    int best = -1;
    float distance = model.radius() * 0.002f;
    for (int i = 0; i < model.triangles.size(); ++i) {
        const Model3d::Triangle& t = model.triangles[i];
        if (t.material != material)
            continue;
        const QVector3D a = model.points[t.v[0]], e1 = model.points[t.v[1]] - a, e2 = model.points[t.v[2]] - a, q = place - a;
        const QVector3D n = QVector3D::crossProduct(e1, e2);
        const float nn = n.lengthSquared();
        if (nn <= 0)
            continue;
        const float off = std::abs(QVector3D::dotProduct(q, n)) / std::sqrt(nn);
        const float b = QVector3D::dotProduct(QVector3D::crossProduct(q, e2), n) / nn, c = QVector3D::dotProduct(QVector3D::crossProduct(e1, q), n) / nn;
        if (off >= distance || b < -1e-3f || c < -1e-3f || b + c > 1.001f)
            continue;
        distance = off;
        best = i;
        const QVector2D* v = &model.uvs[qsizetype(i) * 3];
        const QVector2D at = v[0] * (1 - b - c) + v[1] * b + v[2] * c;
        *uv = QPointF(double(at.x()) - std::floor(double(at.x())), double(at.y()) - std::floor(double(at.y())));
    }
    return best;
}

QVector<QPair<int, QRect>> ModelPaint::texelsUnder(const QPointF& at, ToolId tool) const
{
    QVector<QPair<int, QRect>> out;
    QPointF uv;
    QVector3D place;
    const int hit = under(at, &uv, &place);
    if (hit < 0)
        return out;
    const Model3d& model = *m_render->model();
    const int material = model.triangles[hit].material;
    if (m_busy ? material != m_material : material != ModelDoc::current(m_canvas->document()).material)
        return out;
    out.append({hit, texelsAt(hit, uv, tool)});
    for (int m = 1; m < 8; ++m) {
        QVector3D q = place;
        bool used = true;
        for (int axis = 0; axis < 3; ++axis)
            if (m & (1 << axis)) {
                used &= options.mirror[axis];
                q[axis] = 2 * options.middle[axis] - q[axis];
            }
        if (!used)
            continue;
        if (const int other = nearest(q, material, &uv); other >= 0)
            out.append({other, texelsAt(other, uv, tool)});
    }
    return out;
}

void ModelPaint::paintTexels(const QPointF& to)
{
    Document* d = m_canvas->document();
    const int w = d->width(), h = d->height();
    const bool erase = m_sheetTool == ToolId::Eraser;
    const float alpha = std::clamp(float(PaintTool::paramsFor(m_settings, m_sheetTool).opacity) / 100, 0.f, 1.f);
    const QColor color = erase ? m_settings->background : m_settings->foreground;
    const quint16 paint[4] = {quint16(std::lround(color.redF() * alpha * 65535)), quint16(std::lround(color.greenF() * alpha * 65535)),
                              quint16(std::lround(color.blueF() * alpha * 65535)), quint16(std::lround(alpha * 65535))};
    const QPointF from = m_lastTexel;
    const int steps = std::clamp(int(std::ceil(QLineF(from, to).length() / 1.5)), 1, 4000);
    QRect changed;
    for (int i = 0; i <= steps; ++i)
        for (const auto& [triangle, r] : texelsUnder(from + (to - from) * (double(i) / steps), m_sheetTool))
            for (int y = r.top(); y <= r.bottom(); ++y)
                for (int x = r.left(); x <= r.right(); ++x) {
                    const int px = inside(x, w), py = inside(y, h);
                    quint16* o = m_paint.data() + (qsizetype(py) * w + px) * 4;
                    if (!paint[3] || o[3] == paint[3])
                        continue;
                    std::memcpy(o, paint, sizeof(paint));
                    changed |= QRect(px, py, 1, 1);
                }
    m_lastTexel = to;
    if (changed.isEmpty())
        return;
    m_used |= changed;
    m_touched |= changed;
    apply(changed);
}

void ModelPaint::outlineTexels(QPainter& p, ToolId tool) const
{
    if (m_hover.x() < 0)
        return;
    const Model3d& model = *m_render->model();
    const Document* d = m_canvas->document();
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    p.setBrush(Qt::NoBrush);
    for (const auto& [triangle, r] : texelsUnder(m_hover, tool)) {
        const QVector2D* c = &model.uvs[qsizetype(triangle) * 3];
        const QVector2D e1 = c[1] - c[0], e2 = c[2] - c[0];
        const float area = e1.x() * e2.y() - e1.y() * e2.x();
        if (std::abs(area) < 1e-12f || r.isEmpty())
            continue;
        const int* v = model.triangles[triangle].v;
        QPolygonF shape;
        for (const QPoint& k : {r.topLeft(), QPoint(r.right() + 1, r.top()), QPoint(r.right() + 1, r.bottom() + 1), QPoint(r.left(), r.bottom() + 1)}) {
            const QVector2D q = QVector2D(float(k.x()) / float(d->width()), float(k.y()) / float(d->height())) - c[0];
            const float b = (q.x() * e2.y() - q.y() * e2.x()) / area, s = (e1.x() * q.y() - e1.y() * q.x()) / area;
            shape << m_projection.point(model.points[v[0]] * (1 - b - s) + model.points[v[1]] * b + model.points[v[2]] * s);
        }
        for (const QPen& pen : {QPen(QColor(0, 0, 0, 170), 3), QPen(Qt::white, 1.2)}) {
            p.setPen(pen);
            p.drawPolygon(shape);
        }
    }
    p.restore();
}

void ModelPaint::paintOverlay(QPainter& p, ToolId tool)
{
    if (wholeTexels(tool)) {
        outlineTexels(p, tool);
        return;
    }
    if (!m_sheetView || !canPaint(tool) || m_sheetView->tool() == ToolId::Move)
        return;
    if (!m_busy)
        copySettings(tool);
    Tool* t = m_sheetView->currentTool();
    if (!t)
        return;
    p.save();
    p.scale(1 / m_scale, 1 / m_scale);
    p.translate(-m_sheetView->imageToView(QPointF(0, 0)));
    t->paintOverlay(p);
    p.restore();
}

// ------------------------------------------------------------------ from the sheet to the texture

void ModelPaint::findFaces()
{
    const Model3d& model = *m_render->model();
    m_mirrors = {QMatrix4x4()};
    for (int axis = 0; axis < 3; ++axis) {
        if (!options.mirror[axis])
            continue;
        QMatrix4x4 m;
        QVector3D way, flip(1, 1, 1);
        flip[axis] = -1;
        way[axis] = 2 * options.middle[axis];
        m.translate(way);
        m.scale(flip);
        for (int i = int(m_mirrors.size()) - 1; i >= 0; --i)
            m_mirrors.append(m * m_mirrors[i]);
    }
    // Triangles that look away only count where they can be seen all the same (the inside of an open shape).
    QVector<bool> shown;
    if (!options.through) {
        shown.fill(false, model.triangles.size());
        for (const ModelRender::Pixel& p : m_render->pixels())
            if (p.triangle >= 0)
                shown[p.triangle] = true;
    }
    const QVector3D eye = m_projection.eye;
    const Box view{0, 0, float(m_view.width()), float(m_view.height())};
    const int mirrors = int(m_mirrors.size());
    struct Part {
        int first;
        QVector<Face> faces;
        QVector<Box> boxes;
    };
    QVector<Part> parts;
    std::mutex lock;
    parallelBands(0, int(model.triangles.size()) - 1, 60, [&](int first, int last) {
        Part mine{first, {}, {}};
        Box box[8];
        for (int t = first; t <= last; ++t) {
            if (model.triangles[t].material != m_material)
                continue;
            const QVector3D p[3] = {model.points[model.triangles[t].v[0]], model.points[model.triangles[t].v[1]], model.points[model.triangles[t].v[2]]};
            const QVector3D normal = QVector3D::crossProduct(p[1] - p[0], p[2] - p[0]);
            bool wanted = false;
            for (int m = 0; m < mirrors; ++m) {
                box[m] = Box();
                const QVector3D n = m ? m_mirrors[m].mapVector(normal) : normal;
                if (!options.through && !(!m && shown[t]) && QVector3D::dotProduct(n, eye - (m ? m_mirrors[m].map(p[0]) : p[0])) <= 0)
                    continue;
                float l = 1e30f, r = -1e30f, u = 1e30f, b = -1e30f;
                bool behind = false;
                for (const QVector3D& c : p) {
                    double v[3];
                    m_projection.map(m ? m_mirrors[m].map(c) : c, v);
                    if (v[2] <= 1e-9) {
                        behind = true;
                        continue;
                    }
                    const float x = float(v[0] / v[2]), y = float(v[1] / v[2]);
                    l = std::min(l, x);
                    r = std::max(r, x);
                    u = std::min(u, y);
                    b = std::max(b, y);
                }
                if (r < l)
                    continue;
                box[m] = behind ? view : Box{l - 1, u - 1, r + 1, b + 1};
                if (!box[m].meets(view))
                    box[m] = Box();
                else
                    wanted = true;
            }
            if (wanted) {
                mine.faces.append({t, normal.normalized()});
                for (int m = 0; m < mirrors; ++m)
                    mine.boxes.append(box[m]);
            }
        }
        const std::lock_guard<std::mutex> guard(lock);
        parts.append(std::move(mine));
    });
    // (the same order every time, whichever thread was first)
    std::sort(parts.begin(), parts.end(), [](const Part& a, const Part& b) { return a.first < b.first; });
    m_faces.clear();
    m_boxes.clear();
    for (const Part& p : std::as_const(parts)) {
        m_faces += p.faces;
        m_boxes += p.boxes;
    }
}

void ModelPaint::projectChanges()
{
    m_changedAll |= m_redrawn && !m_changed.isEmpty();
    if (m_changedAll)
        m_changed = QRect(QPoint(0, 0), m_sheet->size());
    m_changed &= QRect(QPoint(0, 0), m_sheet->size());
    if (m_changed.isEmpty())
        return;
    Document* d = m_canvas->document();
    const Model3d& model = *m_render->model();
    const Layer* sheet = m_sheet->activeLayer();
    const QImage& now = sheet->image;
    const QImage& before = m_before;
    const QPoint sheetOffset = sheet->offset;
    const int w = d->width(), h = d->height();
    // (one more pixel around it: samples reach over the edge)
    const QRectF part(QPointF(m_changed.topLeft() - QPoint(2, 2)) / m_scale, QPointF(m_changed.bottomRight() + QPoint(3, 3)) / m_scale);

    QRect again; // painted before, but the stroke was drawn anew
    if (m_changedAll && m_kind != Kind::Change && !m_used.isEmpty()) {
        again = m_used;
        for (int y = m_used.top(); y <= m_used.bottom(); ++y)
            std::fill_n(m_paint.begin() + (qsizetype(y) * w + m_used.left()) * 4, qsizetype(m_used.width()) * 4, quint16(0));
        m_used = QRect();
    }
    m_changed = QRect();
    m_changedAll = false;

    const Box near{float(part.left()), float(part.top()), float(part.right()), float(part.bottom())};
    QVector<int> hit;
    for (int i = 0; i < m_faces.size(); ++i)
        for (int m = 0; m < m_mirrors.size(); ++m)
            if (m_boxes[i * m_mirrors.size() + m].meets(near)) {
                hit << i;
                break;
            }
    const QVector3D eye = m_projection.eye;
    const QSize traced = m_render->size();
    const double toTraceX = double(traced.width()) / m_view.width(), toTraceY = double(traced.height()) / m_view.height();
    const float traceStep = float(m_projection.pixel / toTraceY);
    quint16* paint = m_paint.data();
    const int tile = 64, across = (w + tile - 1) / tile, down = (h + tile - 1) / tile;
    QVector<uchar> touched(across * down, 0);
    uchar* marks = touched.data();
    const bool change = m_kind == Kind::Change, erase = m_kind == Kind::Erase;

    // A spot of the sheet: 0..1 for paint, -1..1 for changes.
    auto sample = [&](double sx, double sy, float* out) {
        const float x = float(sx) - 0.5f - float(sheetOffset.x()), y = float(sy) - 0.5f - float(sheetOffset.y());
        const int x0 = int(std::floor(x)), y0 = int(std::floor(y));
        const float fx = x - float(x0), fy = y - float(y0);
        const float k[4] = {(1 - fx) * (1 - fy), fx * (1 - fy), (1 - fx) * fy, fx * fy};
        for (int i = 0; i < 4; ++i) {
            const int px = std::clamp(x0 + (i & 1), 0, now.width() - 1), py = std::clamp(y0 + (i >> 1), 0, now.height() - 1);
            const QRgb c = reinterpret_cast<const QRgb*>(now.constScanLine(py))[px];
            int v[4] = {qRed(c), qGreen(c), qBlue(c), qAlpha(c)};
            if (change) {
                const QRgb b = reinterpret_cast<const QRgb*>(before.constScanLine(py))[px];
                v[0] -= qRed(b);
                v[1] -= qGreen(b);
                v[2] -= qBlue(b);
                v[3] -= qAlpha(b);
            } else if (erase) {
                v[0] = v[1] = v[2] = 0;
                v[3] = 255 - v[3];
            }
            for (int q = 0; q < 4; ++q)
                out[q] += float(v[q]) * k[i] / 255;
        }
    };

    if (!hit.isEmpty())
        parallelBands(0, h - 1, w * 2, [&](int top, int bottom) {
            for (int index : hit) {
                const Face& f = m_faces[index];
                const Model3d::Triangle& t = model.triangles[f.triangle];
                const bool twoSided = model.materials[t.material].twoSided;
                const QVector3D p[3] = {model.points[t.v[0]], model.points[t.v[1]], model.points[t.v[2]]};
                for (int m = 0; m < m_mirrors.size(); ++m) {
                    if (!m_boxes[index * m_mirrors.size() + m].meets(near))
                        continue;
                    QVector3D q[3];
                    double v[3][3];
                    for (int k = 0; k < 3; ++k) {
                        q[k] = m ? m_mirrors[m].map(p[k]) : p[k];
                        m_projection.map(q[k], v[k]);
                    }
                    const QVector3D normal = m ? m_mirrors[m].mapVector(f.normal) : f.normal;
                    // How far one texel is on the sheet decides how many samples it takes.
                    const QVector2D* uv = &model.uvs[qsizetype(f.triangle) * 3];
                    const double texels = std::abs(double(uv[1].x() - uv[0].x()) * double(uv[2].y() - uv[0].y()) - double(uv[1].y() - uv[0].y()) * double(uv[2].x() - uv[0].x())) * w * h;
                    double sheetArea = 0;
                    if (v[0][2] > 0 && v[1][2] > 0 && v[2][2] > 0) {
                        const double x[3] = {v[0][0] / v[0][2], v[1][0] / v[1][2], v[2][0] / v[2][2]}, y[3] = {v[0][1] / v[0][2], v[1][1] / v[1][2], v[2][1] / v[2][2]};
                        sheetArea = std::abs((x[1] - x[0]) * (y[2] - y[0]) - (y[1] - y[0]) * (x[2] - x[0])) * m_scale * m_scale;
                    }
                    const int samples = texels > 0 ? std::clamp(int(std::lround(std::sqrt(sheetArea / texels))), 1, 4) : 1;
                    // How the corners' shares change from one texel to the next.
                    const double ux[3] = {double(uv[0].x()) * w, double(uv[1].x()) * w, double(uv[2].x()) * w}, uy[3] = {double(uv[0].y()) * h, double(uv[1].y()) * h, double(uv[2].y()) * h};
                    const double area = (ux[1] - ux[0]) * (uy[2] - uy[0]) - (uy[1] - uy[0]) * (ux[2] - ux[0]);
                    const double bx = (uy[2] - uy[0]) / area, by = -(ux[2] - ux[0]) / area, cx = -(uy[1] - uy[0]) / area, cy = (ux[1] - ux[0]) / area;

                    TextureSpots::walk(model, f.triangle, QSize(w, h), top, bottom, [&](int x, int y, float b, float c) {
                        const double a = 1.0 - double(b) - double(c);
                        const double z = v[0][2] * a + v[1][2] * double(b) + v[2][2] * double(c);
                        if (z <= 1e-9)
                            return;
                        const double sx = (v[0][0] * a + v[1][0] * double(b) + v[2][0] * double(c)) / z, sy = (v[0][1] * a + v[1][1] * double(b) + v[2][1] * double(c)) / z;
                        if (!part.contains(QPointF(sx, sy)) || sx < 0 || sy < 0 || sx >= m_view.width() || sy >= m_view.height())
                            return;
                        float weight = 1;
                        if (!options.through) {
                            const QVector3D place = q[0] * float(a) + q[1] * b + q[2] * c;
                            const QVector3D look = (eye - place).normalized();
                            const float facing = QVector3D::dotProduct(normal, look), slope = std::abs(facing);
                            // Paint fades out where the surface turns away: there it would be stretched to long streaks.
                            const float s = std::clamp((slope - 0.04f) / 0.16f, 0.f, 1.f);
                            weight = s * s * (3 - 2 * s);
                            if (weight <= 0)
                                return;
                            const float slack = float(z) * traceStep * (1.5f + 1.5f * std::sqrt(1 - slope * slope) / std::max(0.05f, slope)) + float(z) * 4e-4f;
                            const int tx = int(sx * toTraceX - 0.5), ty = int(sy * toTraceY - 0.5);
                            bool seen = false;
                            for (int k = 0; !seen && k < 4; ++k) {
                                const int px = tx + (k & 1), py = ty + (k >> 1);
                                if (px < 0 || py < 0 || px >= traced.width() || py >= traced.height())
                                    continue;
                                const ModelRender::Pixel& s0 = m_render->at(px, py);
                                if (s0.triangle < 0)
                                    continue;
                                if (s0.triangle == f.triangle && !m) {
                                    seen = true;
                                    continue;
                                }
                                if (std::abs(float(z) - s0.w) > slack)
                                    continue;
                                // The inside of a thin wall isn't painted along with its outside.
                                if (facing < 0 && !twoSided) {
                                    const Model3d::Triangle& o = model.triangles[s0.triangle];
                                    const QVector3D on = QVector3D::crossProduct(model.points[o.v[1]] - model.points[o.v[0]], model.points[o.v[2]] - model.points[o.v[0]]);
                                    if (QVector3D::dotProduct(on, look) > 0)
                                        continue;
                                }
                                seen = true;
                            }
                            if (!seen)
                                return;
                        }
                        float s[4] = {0, 0, 0, 0};
                        if (samples == 1) {
                            sample(sx * m_scale, sy * m_scale, s);
                        } else {
                            for (int j = 0; j < samples; ++j)
                                for (int i = 0; i < samples; ++i) {
                                    const double ox = (i + 0.5) / samples - 0.5, oy = (j + 0.5) / samples - 0.5;
                                    const double b2 = double(b) + ox * bx + oy * by, c2 = double(c) + ox * cx + oy * cy, a2 = 1 - b2 - c2;
                                    const double z2 = std::max(1e-9, v[0][2] * a2 + v[1][2] * b2 + v[2][2] * c2);
                                    sample((v[0][0] * a2 + v[1][0] * b2 + v[2][0] * c2) / z2 * m_scale, (v[0][1] * a2 + v[1][1] * b2 + v[2][1] * c2) / z2 * m_scale, s);
                                }
                            for (float& k : s)
                                k /= float(samples * samples);
                        }
                        quint16* o = paint + (qsizetype(y) * w + x) * 4;
                        if (change) {
                            // Where the texture shows up in several places, the biggest change counts.
                            qint16 n[4];
                            int size = 0, had = 0;
                            for (int k = 0; k < 4; ++k) {
                                n[k] = qint16(std::lround(std::clamp(s[k] * weight, -1.f, 1.f) * 32767));
                                size += std::abs(int(n[k]));
                                had += std::abs(int(qint16(o[k])));
                            }
                            if ((m > 0 && size <= had) || (!size && !had))
                                return;
                            for (int k = 0; k < 4; ++k)
                                o[k] = quint16(n[k]);
                        } else {
                            const quint16 alpha = quint16(std::lround(std::clamp(s[3] * weight, 0.f, 1.f) * 65535));
                            if (alpha < o[3] || !alpha)
                                return;
                            for (int k = 0; k < 3; ++k)
                                o[k] = quint16(std::min<long>(alpha, std::lround(std::clamp(s[k] * weight, 0.f, 1.f) * 65535)));
                            o[3] = alpha;
                        }
                        marks[(y / tile) * across + x / tile] = 1;
                    });
                }
            }
        });

    // The texels around the pieces follow the ones inside.
    if (touched.contains(1)) {
        const int reach = TextureSpots::reach(QSize(w, h));
        int firstRow = down, lastRow = -1;
        for (int i = 0; i < touched.size(); ++i)
            if (touched[i]) {
                firstRow = std::min(firstRow, i / across);
                lastRow = std::max(lastRow, i / across);
            }
        const QVector<uchar> was = touched;
        const QVector<TextureSpots::Seam>& seams = m_spots.seams();
        const int from = std::max(0, firstRow * tile - reach), to = std::min(h - 1, (lastRow + 1) * tile + reach);
        std::vector<std::atomic<uchar>> more(size_t(across * down));
        parallelBands(from, to, 256, [&](int top, int bottom) {
            for (int i = m_spots.firstSeam(top); i < m_spots.firstSeam(bottom + 1); ++i) {
                const TextureSpots::Seam s = seams[i];
                if (!was[(s.from / w / tile) * across + s.from % w / tile])
                    continue;
                std::memcpy(paint + qsizetype(s.to) * 4, paint + qsizetype(s.from) * 4, 8);
                more[size_t((s.to / w / tile) * across + s.to % w / tile)] = 1;
            }
        });
        for (int i = 0; i < touched.size(); ++i)
            touched[i] |= more[size_t(i)];
    }

    // Neighbouring tiles go together; far apart ones are redrawn on their own.
    QVector<QRect> parts;
    QVector<uchar> left = touched;
    for (int i = 0; i < left.size(); ++i) {
        if (!left[i])
            continue;
        QVector<int> group = {i};
        left[i] = 0;
        QRect r;
        for (int g = 0; g < group.size(); ++g) {
            const int gx = group[g] % across, gy = group[g] / across;
            r |= QRect(gx, gy, 1, 1);
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    const int nx = gx + dx, ny = gy + dy;
                    if (nx >= 0 && ny >= 0 && nx < across && ny < down && left[ny * across + nx]) {
                        left[ny * across + nx] = 0;
                        group << ny * across + nx;
                    }
                }
        }
        parts << (QRect(r.left() * tile, r.top() * tile, r.width() * tile, r.height() * tile) & QRect(0, 0, w, h));
    }
    if (!again.isEmpty())
        parts = {again};
    if (!again.isEmpty())
        for (int i = 0; i < touched.size(); ++i)
            if (touched[i])
                parts[0] |= QRect(i % across * tile, i / across * tile, tile, tile) & QRect(0, 0, w, h);
    if (parts.size() > 6) {
        QRect all;
        for (const QRect& r : parts)
            all |= r;
        parts = {all};
    }
    for (const QRect& r : parts) {
        m_used |= r;
        m_touched |= r;
        apply(r);
    }
}

void ModelPaint::apply(const QRect& r)
{
    Document* d = m_canvas->document();
    Target& t = *m_target;
    const int w = d->width();
    const quint16* paint = m_paint.constData();
    const bool deep = !t.deep.isNull(), floats = deep && HighBit::isFloatImage(t.deep);
    QImage& out = t.mask ? t.grey : t.layer->image;
    uchar* bits = out.bits();
    uchar* deepBits = deep ? t.deep.bits() : nullptr;
    const auto stride = out.bytesPerLine(), deepStride = deep ? t.deep.bytesPerLine() : 0;
    const float top = floats ? 1e30f : 1.f;
    parallelBands(r.top(), r.bottom(), r.width() * 6, [&](int first, int last) {
        for (int y = first; y <= last; ++y) {
            const int ly = y - t.offset.y();
            if (ly < 0 || ly >= out.height())
                continue;
            const QRgb* base = reinterpret_cast<const QRgb*>(t.base.constScanLine(ly));
            QRgb* o = reinterpret_cast<QRgb*>(bits + ly * stride);
            for (int x = r.left(); x <= r.right(); ++x) {
                const int lx = x - t.offset.x();
                if (lx < 0 || lx >= out.width())
                    continue;
                const quint16* s = paint + (qsizetype(y) * w + x) * 4;
                const float chosen = t.hasSelection ? float(d->selectionAt(x, y)) / 255 : 1.f;
                const bool nothing = !(s[0] | s[1] | s[2] | s[3]) || chosen <= 0;
                if (nothing) {
                    o[lx] = base[lx];
                    if (deep) {
                        const int k = floats ? 16 : 8;
                        std::memcpy(deepBits + ly * deepStride + qsizetype(lx) * k, t.baseDeep.constScanLine(ly) + qsizetype(lx) * k, size_t(k));
                    }
                    continue;
                }
                float b[4], p[4];
                if (floats) {
                    std::memcpy(b, t.baseDeep.constScanLine(ly) + qsizetype(lx) * 16, 16);
                } else if (deep) {
                    const quint16* v = reinterpret_cast<const quint16*>(t.baseDeep.constScanLine(ly)) + qsizetype(lx) * 4;
                    for (int k = 0; k < 4; ++k)
                        b[k] = float(v[k]) / 65535;
                } else {
                    b[0] = float(qRed(base[lx])) / 255;
                    b[1] = float(qGreen(base[lx])) / 255;
                    b[2] = float(qBlue(base[lx])) / 255;
                    b[3] = float(qAlpha(base[lx])) / 255;
                }
                const bool change = m_kind == Kind::Change;
                for (int k = 0; k < 4; ++k)
                    p[k] = (change ? float(qint16(s[k])) / 32767 : float(s[k]) / 65535) * chosen;
                if (t.mask) { // black and white
                    const float g = p[0] * 0.299f + p[1] * 0.587f + p[2] * 0.114f;
                    p[0] = p[1] = p[2] = g;
                }
                float n[4];
                if (change) {
                    for (int k = 0; k < 4; ++k)
                        n[k] = b[k] + p[k];
                    if (t.keepAlpha) { // (what was mixed in from see-through parts counts for their share)
                        n[3] = b[3];
                    }
                } else if (m_kind == Kind::Erase) {
                    for (int k = 0; k < 4; ++k)
                        n[k] = b[k] * (1 - p[3]);
                } else if (t.keepAlpha) {
                    for (int k = 0; k < 3; ++k)
                        n[k] = b[k] * (1 - p[3]) + p[k] * b[3];
                    n[3] = b[3];
                } else {
                    for (int k = 0; k < 4; ++k)
                        n[k] = b[k] * (1 - p[3]) + p[k];
                }
                n[3] = std::clamp(n[3], 0.f, 1.f);
                for (int k = 0; k < 3; ++k)
                    n[k] = std::clamp(n[k], 0.f, floats ? top : n[3]);
                if (floats) {
                    std::memcpy(deepBits + ly * deepStride + qsizetype(lx) * 16, n, 16);
                    o[lx] = HighBit::to8(n);
                } else if (deep) {
                    const QRgba64 v = HighBit::to16(n);
                    std::memcpy(deepBits + ly * deepStride + qsizetype(lx) * 8, &v, 8);
                    o[lx] = HighBit::to8(v);
                } else {
                    o[lx] = HighBit::to8(n);
                }
            }
        }
    });
    if (t.mask)
        ToolUtil::grayToMask(t.layer, t.grey, r);
    d->refresh(r);
}

// ------------------------------------------------------------------ filling

void ModelPaint::fill(const QPointF& at, Fill how)
{
    Document* d = m_canvas->document();
    const ModelPtr model = m_render ? m_render->model() : nullptr;
    QPointF uv;
    const int hit = under(at, &uv);
    if (!d || !model || hit < 0 || m_busy)
        return;
    const int material = model->triangles[hit].material;
    if (how == Fill::Similar) { // the ordinary paint bucket, at this place of the texture
        ToolEvent e;
        e.pos = QPointF(uv.x() * d->width(), uv.y() * d->height());
        e.button = Qt::LeftButton;
        e.buttons = Qt::LeftButton;
        e.modifiers = Qt::NoModifier;
        const ToolId was = m_canvas->tool();
        m_canvas->setTool(ToolId::PaintBucket);
        m_canvas->currentTool()->press(e);
        m_canvas->currentTool()->release(e);
        m_canvas->setTool(was);
        return;
    }
    QVector<int> chosen;
    if (how == Fill::Triangle) {
        chosen << hit;
        if (model->pixelated) { // two triangles make one side of a box
            const QVector2D* a = &model->uvs[qsizetype(hit) * 3];
            for (int t : {hit - 1, hit + 1}) {
                if (t < 0 || t >= model->triangles.size() || model->triangles[t].material != material || model->normals[qsizetype(t) * 3] != model->normals[qsizetype(hit) * 3])
                    continue;
                const QVector2D* b = &model->uvs[qsizetype(t) * 3];
                int shared = 0;
                for (int i = 0; i < 3; ++i)
                    for (int k = 0; k < 3; ++k)
                        shared += a[i] == b[k] && model->triangles[hit].v[i] == model->triangles[t].v[k];
                if (shared == 2) {
                    chosen << t;
                    break;
                }
            }
        }
    } else if (how == Fill::Island) {
        // Triangles whose corners meet in the texture belong to one piece of the layout.
        QHash<QPair<int, int>, int> places;
        QVector<int> group;
        std::function<int(int)> top = [&](int i) {
            while (group[i] != i)
                i = group[i] = group[group[i]];
            return i;
        };
        for (int t = 0; t < model->triangles.size(); ++t) {
            group << t;
            if (model->triangles[t].material != material)
                continue;
            for (int k = 0; k < 3; ++k) {
                const QVector2D p = model->uvs[t * 3 + k];
                const QPair<int, int> key(int(std::lround(double(p.x()) * 100000)), int(std::lround(double(p.y()) * 100000)));
                const auto it = places.constFind(key);
                if (it == places.constEnd())
                    places.insert(key, t);
                else
                    group[top(t)] = top(*it);
            }
        }
        for (int t = 0; t < model->triangles.size(); ++t)
            if (model->triangles[t].material == material && top(t) == top(hit))
                chosen << t;
    } else {
        for (int t = 0; t < model->triangles.size(); ++t)
            if (model->triangles[t].material == material && (how == Fill::Material || model->triangles[t].part == model->triangles[hit].part))
                chosen << t;
    }
    Layer* layer = ToolUtil::maskTarget(d);
    const bool mask = layer;
    if (mask ? d->refusesEdit(layer) : !(layer = ToolUtil::paintableLayer(m_canvas, d)))
        return;
    QImage image;
    if (mask) {
        image = ToolUtil::maskToGray(layer, d->size());
    } else {
        ToolUtil::ensureCoversCanvas(layer, d->size());
        image = layer->image;
    }
    const QPoint offset = mask ? QPoint() : layer->offset;
    const int w = d->width(), h = d->height();
    if (!m_spots.fits(model, material, d->size()))
        m_spots.set(model, material, d->size());
    QVector<uchar> cover(qsizetype(w) * h, 0);
    uchar* c = cover.data();
    parallelBands(0, h - 1, w * 2, [&](int top, int bottom) {
        for (int t : chosen)
            TextureSpots::walk(*model, t, QSize(w, h), top, bottom, [&](int x, int y, float, float) { c[qsizetype(y) * w + x] = 1; });
    });
    for (const TextureSpots::Seam& s : m_spots.seams())
        if (c[s.from])
            c[s.to] = 1;
    QColor color = m_settings->foreground;
    if (mask)
        color = QColor(qGray(color.rgb()), qGray(color.rgb()), qGray(color.rgb()));
    const float opacity = float(m_settings->fillOpacity) / 100;
    const bool keep = mask || layer->isBackground || layer->isLocked(Layer::LockTransparency);
    for (int y = 0; y < h; ++y) {
        const int ly = y - offset.y();
        if (ly < 0 || ly >= image.height())
            continue;
        QRgb* o = reinterpret_cast<QRgb*>(image.scanLine(ly));
        for (int x = 0; x < w; ++x) {
            const int lx = x - offset.x();
            if (!c[qsizetype(y) * w + x] || lx < 0 || lx >= image.width())
                continue;
            const float a = opacity * (d->hasSelection() ? float(d->selectionAt(x, y)) / 255 : 1.f), under = float(qAlpha(o[lx])) / 255;
            auto mix = [&](int v, int b) { return int(std::lround(float(b) * (1 - a) + float(v) * a * (keep ? under : 1.f))); };
            const int alpha = keep ? qAlpha(o[lx]) : int(std::lround(255 * (under * (1 - a) + a)));
            o[lx] = qRgba(std::min(alpha, mix(color.red(), qRed(o[lx]))), std::min(alpha, mix(color.green(), qGreen(o[lx]))), std::min(alpha, mix(color.blue(), qBlue(o[lx]))), alpha);
        }
    }
    if (mask)
        ToolUtil::grayToMask(layer, image, image.rect());
    else
        layer->image = image;
    d->commit("Paint Bucket");
}

void ModelPaint::project(const QImage& sheet, const QString& layerName)
{
    Document* d = m_canvas->document();
    const ModelPtr model = m_render ? m_render->model() : nullptr;
    if (!d || !model || m_busy || sheet.isNull())
        return;
    const ModelDoc::Place here = ModelDoc::current(d);
    if (!here.valid())
        return;
    m_material = here.material;
    QImage empty(d->size(), QImage::Format_ARGB32_Premultiplied);
    empty.fill(Qt::transparent);
    const LayerPtr made = Layer::createPixelLayer(layerName, empty);
    Layer* l = d->insertLayer(made);
    m_target = std::make_unique<Target>();
    m_target->layer = l;
    m_target->base = empty;
    m_target->hasSelection = d->hasSelection();
    l->image = empty.copy();
    m_kind = Kind::Over;
    if (!m_spots.fits(model, m_material, d->size()))
        m_spots.set(model, m_material, d->size());
    prepareSheet(ToolId::Brush);
    startSheet(ToolId::Brush);
    m_sheet->activeLayer()->image = sheet.scaled(m_sheet->size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_ARGB32_Premultiplied);
    m_paint.fill(0, qsizetype(d->width()) * d->height() * 4);
    m_used = m_touched = QRect();
    findFaces();
    m_changedAll = true;
    projectChanges();
    m_paint.fill(0);
    m_used = QRect();
    m_target.reset();
    m_faces.clear();
    d->commit("Place Picture on Model");
}
