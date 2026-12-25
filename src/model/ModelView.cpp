#include "ModelView.h"

#include "../CanvasView.h"
#include "../Document.h"
#include "../Preferences.h"
#include "../ToolSettings.h"
#include "../looks/Icons.h"
#include "../looks/Look.h"
#include "../tools/PaintTool.h"

#include <QAction>
#include <QAbstractItemView>
#include <QActionGroup>
#include <QComboBox>
#include <QDateTime>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QSet>
#include <QSettings>
#include <QSlider>
#include <QTimer>
#include <QToolButton>
#include <QTouchEvent>
#include <QWidgetAction>

#include <cmath>

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr int kBar = 32, kGrip = 6, kStrip = 30;

// Where the mirror of an axis stands: in the middle of the model, or at the zero point when the model was built around it.
float mirrorPlace(const Model3d& m, int axis)
{
    const float middle = m.center()[axis];
    if (std::abs(middle) < m.radius() * 1e-4f)
        return 0;
    const float step = m.radius() * 0.004f;
    auto key = [&](const QVector3D& p) {
        return (qint64(std::lround(p.x() / step)) & 0xfffff) | (qint64(std::lround(p.y() / step)) & 0xfffff) << 20 | (qint64(std::lround(p.z() / step)) & 0xfffff) << 40;
    };
    QSet<qint64> all;
    all.reserve(m.points.size());
    for (const QVector3D& p : m.points)
        all.insert(key(p));
    const qsizetype every = std::max<qsizetype>(1, m.points.size() / 4000);
    int hits[2] = {0, 0};
    for (qsizetype i = 0; i < m.points.size(); i += every)
        for (int k = 0; k < 2; ++k) {
            QVector3D p = m.points[i];
            p[axis] = (k ? 2 * middle : 0) - p[axis];
            bool found = false;
            for (int n = 0; !found && n < 27; ++n)
                found = all.contains(key(p + QVector3D(float(n % 3 - 1), float(n / 3 % 3 - 1), float(n / 9 - 1)) * step));
            hits[k] += found;
        }
    return hits[0] > hits[1] ? 0 : middle;
}

bool sameCamera(const ModelCamera& a, const ModelCamera& b)
{
    return a.target == b.target && a.distance == b.distance && a.yaw == b.yaw && a.pitch == b.pitch && a.fov == b.fov && a.flat == b.flat;
}

} // namespace

// ------------------------------------------------------------------ stage

ModelStage::ModelStage(CanvasView* canvas, ToolSettings* settings, QWidget* parent)
    : QWidget(parent), m_canvas(canvas), m_settings(settings), m_paint(canvas, settings)
{
    setMouseTracking(true);
    setAttribute(Qt::WA_OpaquePaintEvent);
    setAttribute(Qt::WA_TabletTracking);
    setAttribute(Qt::WA_AcceptTouchEvents);
    setFocusPolicy(Qt::NoFocus); // keys stay with the canvas, so every shortcut works here too
    m_look.light = std::clamp(QSettings().value("model/light", 0).toInt(), 0, int(ModelRender::LightCount) - 1);
    m_fine = new QTimer(this);
    m_fine->setSingleShot(true);
    m_fine->setInterval(160);
    connect(m_fine, &QTimer::timeout, this, [this] {
        if (m_quick && !m_paint.busy()) {
            m_quick = false;
            m_traceStale = m_shadeStale = true;
            update();
        }
    });
    Document* d = canvas->document();
    connect(d, &Document::imageChanged, this, &ModelStage::imageChanged);
    connect(d, &Document::pagesChanged, this, [this] {
        m_shadeStale = true;
        update();
    });
    setAcceptDrops(true);
    connectPaint();
    modelChanged();
}

ModelStage::~ModelStage() = default;

void ModelStage::modelChanged()
{
    m_paint.cancel();
    m_model = m_canvas->document() ? m_canvas->document()->model() : nullptr;
    if (!m_model)
        return;
    m_render.setModel(m_model);
    m_hidden.clear();
    m_render.setHidden({});
    m_surfaces.clear();
    m_keys.clear();
    m_liveKey = 0;
    for (int axis = 0; axis < 3; ++axis)
        m_paint.options.middle[axis] = mirrorPlace(*m_model, axis);
    reset();
}

void ModelStage::setCamera(const ModelCamera& camera)
{
    if (sameCamera(camera, m_camera) && !m_traceStale)
        return;
    m_camera = camera;
    m_traceStale = m_viewStale = true;
    update();
}

void ModelStage::reset()
{
    ModelCamera c;
    c.fov = m_camera.fov;
    c.flat = m_camera.flat;
    if (m_model)
        c.frame(*m_model);
    // A narrow view needs more distance.
    if (width() > 0 && height() > width())
        c.distance *= double(height()) / width();
    setCamera(c);
}

void ModelStage::look(double yaw, double pitch)
{
    ModelCamera c = m_camera;
    c.yaw = yaw;
    c.pitch = pitch;
    setCamera(c);
}

void ModelStage::refresh()
{
    m_shadeStale = true;
    update();
}

void ModelStage::moving()
{
    if (!m_quick) {
        m_quick = true;
        m_traceStale = true;
    }
    m_fine->start();
    update();
}

void ModelStage::finish()
{
    m_fine->stop();
    draw(true);
}

void ModelStage::loadSurfaces()
{
    Document* d = m_canvas->document();
    if (!d || !m_model)
        return;
    m_surfaces.resize(m_model->materials.size());
    const ModelDoc::Place live = ModelDoc::current(d);
    for (int m = 0; m < m_surfaces.size(); ++m)
        for (int map = 0; map < Model3d::MapCount; ++map) {
            ModelRender::Surface& s = m_surfaces[m];
            const int at = m * Model3d::MapCount + map;
            const bool isLive = live.material == m && live.map == map;
            const qint64 key = isLive ? d->image().cacheKey() : ModelDoc::textureKey(d, m, map);
            if (m_keys.contains(at) && m_keys.value(at) == key)
                continue;
            m_keys[at] = key;
            const QImage picture = isLive ? d->image() : ModelDoc::texture(d, m, map);
            if (picture.isNull()) {
                s.maps[size_t(map)] = nullptr;
                continue;
            }
            auto mips = std::make_shared<MipImage>();
            mips->set(picture, isLive);
            s.maps[size_t(map)] = mips;
            // Pages hold the plain values already; pictures of the model file may be mixed ones.
            const bool own = key == -1;
            s.channel[size_t(map)] = own ? m_model->materials[m].maps[size_t(map)].channel : -1;
            s.inverted[size_t(map)] = own && m_model->materials[m].maps[size_t(map)].inverted;
            if (isLive)
                m_liveKey = key;
        }
}

void ModelStage::imageChanged()
{
    Document* d = m_canvas->document();
    if (!d || !m_model)
        return;
    const QImage& now = d->image();
    const ModelDoc::Place live = ModelDoc::current(d);
    const QRect part = d->changedRect();
    if (now.cacheKey() == m_liveKey && part.isNull())
        return;
    // Texels that became empty or full change what can be seen. (A stroke goes on with what was there when it began.)
    if (m_model->pixelated && live.map == Model3d::Color && !m_paint.busy())
        m_traceStale = true;
    const int at = live.material * Model3d::MapCount + live.map;
    if (part.isNull() || !live.valid() || live.material >= m_surfaces.size() || !m_surfaces[live.material].maps[size_t(live.map)] ||
        m_keys.value(at) != m_liveKey || m_traceStale || m_shadeStale || m_image.isNull() || !isVisible() ||
        m_surfaces[live.material].maps[size_t(live.map)]->size() != now.size()) {
        m_shadeStale = true;
        if (part.isNull() && isVisible() && m_image.width() > 1000)
            moving(); // (a slider is being dragged, perhaps)
        update();
        return;
    }
    m_surfaces[live.material].maps[size_t(live.map)]->update(now, part);
    m_keys[at] = m_liveKey = now.cacheKey();
    const QRect r = m_render.shade(m_image, m_surfaces, m_look, m_image.rect(), live.material, part, now.size());
    if (!r.isEmpty()) {
        const double s = double(width()) / m_image.width();
        update(QRectF(r.x() * s, r.y() * s, r.width() * s, r.height() * s).toAlignedRect().adjusted(-2, -2, 2, 2));
    }
}

// Where a pixelated model can be seen through.
QVector<QImage> ModelStage::holes() const
{
    QVector<QImage> out;
    if (m_model && m_model->pixelated && !m_showEmpty)
        for (int i = 0; i < m_surfaces.size(); ++i) {
            const auto& map = m_surfaces[i].maps[Model3d::Color];
            out << (map && !map->isNull() && !m_model->materials[i].solid ? map->level(0) : QImage());
        }
    return out;
}

void ModelStage::setShowEmpty(bool on)
{
    m_showEmpty = on;
    m_traceStale = true;
    update();
}

void ModelStage::draw(bool fine)
{
    if (!m_model || width() < 2 || height() < 2)
        return;
    if (fine && m_quick) {
        m_quick = false;
        m_traceStale = true;
    }
    const double dpr = devicePixelRatioF();
    // Fine: four samples for each pixel of the screen. Coarse: as much as can be drawn while the mouse moves.
    const double area = double(width()) * height();
    double scale = std::min(dpr * 2, std::sqrt(6e6 / area));
    if (m_quick)
        scale = std::min({scale, dpr, std::sqrt(5e5 / area)});
    const QSize size(std::max(1, int(std::lround(width() * scale))), std::max(1, int(std::lround(height() * scale))));
    if (m_traceStale || m_image.size() != size) {
        if (m_model->pixelated)
            loadSurfaces();
        m_render.trace(ModelProjection(m_camera, size), holes());
        m_traceStale = false;
        m_shadeStale = true;
        if (m_image.size() != size)
            m_image = QImage(size, QImage::Format_RGB32);
        if (m_viewStale)
            m_paint.setView(&m_render, ModelProjection(m_camera, this->size()), this->size());
        m_viewStale = false;
        m_bentStale = true;
    }
    if (m_shadeStale) {
        loadSurfaces();
        m_render.shade(m_image, m_surfaces, m_look, m_image.rect());
        m_shadeStale = false;
    }
}

QImage ModelStage::picture(const QSize& size)
{
    if (!m_model || size.isEmpty())
        return {};
    loadSurfaces();
    ModelRender render;
    render.setModel(m_model);
    render.setHidden(m_hidden);
    const QSize big = size * 2;
    render.trace(ModelProjection(m_camera, big), holes());
    QImage out(big, QImage::Format_RGB32);
    render.shade(out, m_surfaces, m_look, out.rect());
    return out.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
}

void ModelStage::paintEvent(QPaintEvent* e)
{
    draw(false);
    QPainter p(this);
    if (m_image.isNull()) {
        p.fillRect(e->rect(), QColor(60, 60, 60));
        return;
    }
    p.setRenderHint(QPainter::SmoothPixmapTransform, m_image.size() != size());
    const double s = double(m_image.width()) / width(), t = double(m_image.height()) / height();
    const QRect r = e->rect();
    p.drawImage(QRectF(r), m_image, QRectF(r.x() * s, r.y() * t, r.width() * s, r.height() * t));
    if (m_stencil.on() && !m_adjust && !m_stencilShade.isNull())
        p.drawImage(QRectF(rect()), m_stencilShade);
    if (const Floating* f = floating()) {
        p.setRenderHints(QPainter::SmoothPixmapTransform | QPainter::Antialiasing);
        p.save();
        if (f == &m_stencil) {
            p.drawImage(QRectF(rect()), m_stencilShade);
        } else if (m_bent) {
            drawBent(p);
        } else {
            p.setOpacity(0.85);
            p.setTransform(f->place(), true);
            p.drawImage(QPointF(0, 0), f->picture);
        }
        p.restore();
        drawHandles(p, *f);
        return;
    }
    if (m_lineOn) {
        drawLine(p);
        return;
    }
    // Where the mirrors paint as well.
    QVector3D place;
    const bool brush = ModelPaint::canPaint(m_canvas->tool()) && !m_canvas->handHeld();
    if (brush && m_pointer.x() >= 0 && (m_drag == Drag::None || m_drag == Drag::Paint)) {
        const bool* mirror = m_paint.options.mirror;
        if ((mirror[0] || mirror[1] || mirror[2]) && m_paint.under(m_pointer, nullptr, &place) >= 0) {
            p.setRenderHint(QPainter::Antialiasing);
            const ModelProjection view(m_camera, size());
            for (int m = 1; m < 8; ++m) {
                QVector3D q = place;
                bool used = true;
                for (int axis = 0; axis < 3; ++axis)
                    if (m & (1 << axis)) {
                        used &= mirror[axis];
                        q[axis] = 2 * m_paint.options.middle[axis] - q[axis];
                    }
                if (!used)
                    continue;
                const QPointF at = view.point(q);
                p.setPen(QPen(QColor(0, 0, 0, 160), 3));
                p.drawEllipse(at, 4, 4);
                p.setPen(QPen(Qt::white, 1.2));
                p.drawEllipse(at, 4, 4);
            }
        }
        m_paint.paintOverlay(p, m_canvas->tool());
    }
}

void ModelStage::resizeEvent(QResizeEvent* e)
{
    m_traceStale = m_viewStale = true;
    m_paint.cancel();
    if (m_stencil.on())
        updateStencil();
    if (e->oldSize().width() < 50) // the first real size
        reset();
    else
        moving();
}

void ModelStage::showEvent(QShowEvent* e)
{
    QWidget::showEvent(e);
    m_shadeStale = true;
}

// ------------------------------------------------------------------ pointer

void ModelStage::startDecal(const QImage& picture, const QString& name)
{
    if (picture.isNull())
        return;
    // (more than the screen shows can't be put on the model anyway)
    const int most = 2048;
    endLine(true);
    if (m_adjust)
        adjustStencil(false);
    m_decal.picture = (std::max(picture.width(), picture.height()) > most ? picture.scaled(most, most, Qt::KeepAspectRatio, Qt::SmoothTransformation) : picture)
                          .convertToFormat(QImage::Format_ARGB32_Premultiplied);
    m_decalName = name;
    m_decal.at = QRectF(rect()).center();
    m_decal.scale = 0.4 * std::min(double(width()) / m_decal.picture.width(), double(height()) / m_decal.picture.height());
    m_decal.angle = 0;
    m_bentStale = true;
    m_canvas->installEventFilter(this); // Enter and Esc
    emit decalChanged();
    update();
}

void ModelStage::moveDecal(const QPointF& at, double scale, double angle)
{
    if (Floating* f = floating()) {
        f->at = at;
        f->scale = scale;
        f->angle = angle;
        m_bentStale = true;
        if (f == &m_stencil)
            updateStencil();
        update();
    }
}

void ModelStage::setDecalBent(bool on)
{
    m_bent = on;
    m_bentStale = true;
    update();
}

ModelStage::Floating* ModelStage::floating() { return m_decal.on() ? &m_decal : m_adjust && m_stencil.on() ? &m_stencil : nullptr; }

QTransform ModelStage::Floating::place() const
{
    QTransform t;
    t.translate(at.x(), at.y());
    t.rotate(angle);
    t.scale(scale, scale);
    t.translate(-picture.width() / 2.0, -picture.height() / 2.0);
    return t;
}

void ModelStage::drawHandles(QPainter& p, const Floating& f) const
{
    const QPolygonF box = f.place().map(QPolygonF(QRectF(f.picture.rect())));
    const QPointF knob = decalKnob(), top = (box[0] + box[1]) / 2;
    for (const QPen& pen : {QPen(QColor(0, 0, 0, 150), 3), QPen(Qt::white, 1)}) {
        p.setPen(pen);
        p.setBrush(Qt::NoBrush);
        p.drawPolygon(box);
        p.drawLine(top, knob);
    }
    p.setPen(QPen(QColor(40, 40, 40), 1));
    p.setBrush(Qt::white);
    for (int i = 0; i < 4; ++i)
        p.drawRect(QRectF(box[i] - QPointF(4, 4), QSizeF(8, 8)));
    p.drawEllipse(knob, 5, 5);
}

void ModelStage::drawBent(QPainter& p)
{
    if (m_bentStale) {
        m_bentView = QImage();
        if (ModelPaint::Bend bend; m_paint.bendAt(m_decal.at, m_decal.scale, m_decal.angle, &bend))
            m_bentView = m_paint.bentPreview(m_decal.picture, bend, m_drag == Drag::None ? size() * devicePixelRatioF() : size());
        m_bentStale = false;
    }
    if (m_bentView.isNull()) { // (beside the model)
        p.setOpacity(0.35);
        p.setTransform(m_decal.place(), true);
        p.drawImage(QPointF(0, 0), m_decal.picture);
    } else {
        p.drawImage(QRectF(rect()), m_bentView);
    }
}

QPointF ModelStage::decalKnob() const
{
    const Floating& f = *floating();
    const QPointF top = f.place().map(QPointF(f.picture.width() / 2.0, 0)), way = top - f.at;
    const double l = std::max(1e-6, std::hypot(way.x(), way.y()));
    return top + way / l * 26;
}

ModelStage::Drag ModelStage::decalHit(const QPointF& at) const
{
    if (QLineF(at, decalKnob()).length() < 11)
        return Drag::DecalTurn;
    const QTransform t = floating()->place();
    const double w = floating()->picture.width(), h = floating()->picture.height();
    for (const QPointF& c : {QPointF(0, 0), QPointF(w, 0), QPointF(w, h), QPointF(0, h)})
        if (QLineF(at, t.map(c)).length() < 11)
            return Drag::DecalSize;
    return QRectF(floating()->picture.rect()).contains(t.inverted().map(at)) ? Drag::DecalMove : Drag::None;
}

void ModelStage::endDecal(bool apply)
{
    if (!decal())
        return;
    const QImage picture = m_decal.picture;
    const QTransform place = m_decal.place();
    m_decal.picture = QImage();
    m_drag = Drag::None;
    m_canvas->removeEventFilter(this);
    if (apply) {
        finish();
        // The material in the middle of the picture gets it.
        const int hit = m_paint.under(m_decal.at);
        Document* d = m_canvas->document();
        const ModelDoc::Place here = ModelDoc::current(d);
        if (hit >= 0 && m_model->triangles[hit].material != here.material) {
            ModelDoc::show(d, m_model->triangles[hit].material, std::max(0, here.map));
            emit placeChanged();
            finish();
        }
        ModelPaint::Bend bend;
        const int step = d->historyIndex();
        if (m_bent && m_paint.bendAt(m_decal.at, m_decal.scale, m_decal.angle, &bend)) {
            m_paint.projectBent(picture, bend, m_decalName);
            if (d->historyIndex() != step)
                m_paint.turnInto(m_decalAs);
            emit decalChanged();
            update();
            updateCursor();
            return;
        }
        if (m_bent)
            emit m_canvas->statusMessage("The middle of the picture lies beside the model, so it was not bent around it.");
        const double dpr = std::clamp(devicePixelRatioF(), 1.0, 2.0) * 2; // (made smaller again: smooth edges)
        QImage sheet((QSizeF(size()) * dpr).toSize(), QImage::Format_ARGB32_Premultiplied);
        sheet.fill(Qt::transparent);
        QPainter p(&sheet);
        p.setRenderHints(QPainter::SmoothPixmapTransform | QPainter::Antialiasing);
        p.setTransform(place * QTransform::fromScale(dpr, dpr));
        p.drawImage(QPointF(0, 0), picture);
        p.end();
        m_paint.project(sheet, m_decalName);
        if (d->historyIndex() != step)
            m_paint.turnInto(m_decalAs);
    }
    emit decalChanged();
    update();
    updateCursor();
}

bool ModelStage::eventFilter(QObject* o, QEvent* e)
{
    if ((floating() || m_lineOn) && (e->type() == QEvent::KeyPress || e->type() == QEvent::ShortcutOverride)) {
        const auto* k = static_cast<QKeyEvent*>(e);
        const int key = k->key();
        const bool ends = key == Qt::Key_Return || key == Qt::Key_Enter || key == Qt::Key_Escape;
        const bool back = m_lineOn && (key == Qt::Key_Backspace || key == Qt::Key_Delete || (key == Qt::Key_Z && k->modifiers() == Qt::ControlModifier));
        if (ends || back) {
            if (e->type() == QEvent::KeyPress) {
                if (decal())
                    endDecal(key != Qt::Key_Escape);
                else if (m_adjust)
                    adjustStencil(false);
                else if (back)
                    removeLastPoint();
                else
                    endLine(key != Qt::Key_Escape);
            }
            e->accept();
            return true;
        }
    }
    return QWidget::eventFilter(o, e);
}

ModelStage::Drag ModelStage::navigation(const ToolEvent& e) const
{
    const bool shift = e.modifiers & Qt::ShiftModifier, ctrl = e.modifiers & Qt::ControlModifier, alt = e.modifiers & Qt::AltModifier;
    if (e.button == Qt::MiddleButton) {
        if (ctrl)
            return Drag::Zoom;
        return ModelView::middlePans() ? (alt ? Drag::Turn : Drag::Pan) : (shift ? Drag::Pan : Drag::Turn);
    }
    if (e.button == Qt::RightButton)
        return shift ? Drag::Light : Drag::Turn;
    if (e.button != Qt::LeftButton)
        return Drag::None;
    if (m_canvas->handHeld())
        return Drag::Pan;
    if (floating()) {
        const Drag d = decalHit(e.pos);
        return d == Drag::None ? Drag::Turn : d;
    }
    if (m_lineOn)
        return linePointAt(e.pos) >= 0 || m_paint.under(e.pos) >= 0 ? Drag::LinePoint : Drag::Turn;
    const ToolId tool = m_canvas->tool();
    if (tool == ToolId::Zoom)
        return Drag::Zoom;
    if (tool == ToolId::RotateView || m_paint.under(e.pos) < 0)
        return Drag::Turn;
    return Drag::None;
}

void ModelStage::navigate(Drag how, const QPointF& by)
{
    ModelCamera c = m_camera;
    if (how == Drag::Light) {
        m_look.turn = std::remainder(m_look.turn + by.x() * 0.5, 360.0);
        m_shadeStale = true;
        moving();
        return;
    }
    if (how == Drag::Turn) {
        c.yaw = std::remainder(c.yaw - by.x() * 0.4, 360.0);
        c.pitch = std::clamp(c.pitch + by.y() * 0.4, -90.0, 90.0);
    } else if (how == Drag::Pan) {
        const double unit = 2 * std::tan(c.fov * kPi / 360) * c.distance / std::max(1, height());
        c.target += (c.right() * float(-by.x()) + c.up() * float(by.y())) * float(unit);
    } else if (how == Drag::Zoom) {
        zoom(std::pow(1.01, -by.y()), QRectF(rect()).center());
        return;
    }
    moving();
    setCamera(c);
}

void ModelStage::zoom(double factor, const QPointF& at)
{
    if (!m_model)
        return;
    ModelCamera c = m_camera;
    const double was = c.distance, radius = m_model->radius();
    c.distance = std::clamp(c.distance / factor, radius * 0.02, radius * 60);
    // What is under the pointer stays there.
    const double k = 2 * std::tan(c.fov * kPi / 360) * (was - c.distance) / std::max(1, height());
    const QPointF off = at - QRectF(rect()).center();
    c.target += (c.right() * float(off.x()) - c.up() * float(off.y())) * float(k);
    moving();
    setCamera(c);
}

void ModelStage::pick(const QPointF& at, bool foreground)
{
    QPointF uv;
    Document* d = m_canvas->document();
    const int hit = m_paint.under(at, &uv);
    if (hit < 0)
        return;
    const int material = m_model->triangles[hit].material;
    const int map = std::max(0, ModelDoc::current(d).map);
    const QImage texture = ModelDoc::texture(d, material, map);
    if (texture.isNull())
        return;
    QColor c = texture.pixelColor(std::min(texture.width() - 1, int(uv.x() * texture.width())), std::min(texture.height() - 1, int(uv.y() * texture.height())));
    c.setAlpha(255);
    emit m_canvas->colorPicked(c, foreground);
}

void ModelStage::press(const ToolEvent& e)
{
    m_canvas->setFocus();
    if (m_drag != Drag::None)
        return;
    m_last = m_pointer = e.pos;
    if (m_quick || m_traceStale || m_shadeStale)
        finish(); // painting needs to know exactly what is seen
    m_drag = navigation(e);
    if (m_drag == Drag::LinePoint) {
        m_linePoint = linePointAt(e.pos);
        m_lineMoved = false;
        m_lineNew = m_linePoint < 0;
        QVector3D place;
        if (m_lineNew && !m_line.closed && m_paint.under(e.pos, nullptr, &place) >= 0) {
            m_line.points << place;
            m_linePoint = int(m_line.points.size()) - 1;
            lineChanged();
        }
        return;
    }
    if (m_hideMode && m_drag == Drag::None && e.button == Qt::LeftButton) {
        hide(Hide::Piece, m_paint.under(e.pos));
        m_drag = Drag::Turn;
        return;
    }
    const ToolId tool = m_canvas->tool();
    if (m_drag == Drag::None && e.button == Qt::LeftButton) {
        Document* d = m_canvas->document();
        const bool alt = e.modifiers & Qt::AltModifier;
        const bool copies = tool == ToolId::CloneStamp || tool == ToolId::Heal;
        const int hit = m_paint.under(e.pos);
        const ModelDoc::Place here = ModelDoc::current(d);
        if (alt && copies) {
            m_paint.setSource(e.pos);
            updateCursor();
            return;
        }
        if (tool == ToolId::Eyedropper || (alt && (tool == ToolId::Brush || tool == ToolId::Pencil || tool == ToolId::PaintBucket || tool == ToolId::Gradient || tool == ToolId::MixerBrush))) {
            m_drag = Drag::Pick;
            pick(e.pos, tool != ToolId::Eyedropper || !alt);
            return;
        }
        const bool paints = ModelPaint::canPaint(tool) || tool == ToolId::PaintBucket;
        if (hit >= 0 && (paints || tool == ToolId::Move)) {
            const int material = m_model->triangles[hit].material;
            if (material != here.material) { // painting goes on with the material that was clicked
                ModelDoc::show(d, material, here.valid() ? here.map : int(Model3d::Color));
                emit m_canvas->statusMessage("Now painting \"" + m_model->materials[material].name + "\".");
                emit placeChanged();
                finish();
            }
        }
        if (tool == ToolId::PaintBucket) {
            m_paint.fill(e.pos, m_fill);
            emit placeChanged(); // (it may have led to another material or map)
            return;
        }
        if (paints && m_paint.press(e, tool)) {
            if (m_paint.busy())
                m_drag = Drag::Paint;
            updateCursor();
            return;
        }
        // The other tools work on the flat texture; here the model turns.
        m_drag = Drag::Turn;
        if (!paints && tool != ToolId::Move)
            emit m_canvas->statusMessage("This tool works on the texture next to the model. Brushes, retouching, Gradient and Paint Bucket also work on the model itself.");
    }
    updateCursor();
}

void ModelStage::move(const ToolEvent& e)
{
    const QPointF by = e.pos - m_last;
    m_last = m_pointer = e.pos;
    switch (m_drag) {
    case Drag::Paint:
        m_paint.move(e);
        update();
        break;
    case Drag::Pick:
        pick(e.pos, m_canvas->tool() != ToolId::Eyedropper || !(e.modifiers & Qt::AltModifier));
        break;
    case Drag::LinePoint: {
        QVector3D place;
        if (m_linePoint >= 0 && m_linePoint < m_line.points.size() && m_paint.under(e.pos, nullptr, &place) >= 0) {
            if (!m_lineMoved && QLineF(ModelProjection(m_camera, size()).point(m_line.points[m_linePoint]), e.pos).length() < 5)
                break;
            m_lineMoved = true;
            if (m_lineNew) { // drawn in one go: a place every now and then
                if (QLineF(ModelProjection(m_camera, size()).point(m_line.points.last()), e.pos).length() >= 16)
                    m_line.points << place;
            } else {
                m_line.points[m_linePoint] = place;
            }
            lineChanged();
        }
        break;
    }
    case Drag::DecalMove:
    case Drag::DecalSize:
    case Drag::DecalTurn: {
        Floating* f = floating();
        if (!f)
            break;
        if (m_drag == Drag::DecalMove) {
            f->at += by;
        } else if (m_drag == Drag::DecalSize) {
            const double was = QLineF(f->at, e.pos - by).length(), now = QLineF(f->at, e.pos).length();
            if (was > 1 && now > 1)
                f->scale = std::clamp(f->scale * now / was, 0.005, 50.0);
        } else {
            f->angle = 90 - QLineF(f->at, e.pos).angle(); // the knob points up at 0
            if (e.modifiers & Qt::ShiftModifier)
                f->angle = std::round(f->angle / 15) * 15;
        }
        m_bentStale = true;
        if (f == &m_stencil)
            updateStencil();
        update();
        break;
    }
    case Drag::None:
        if (!floating() && !m_lineOn && !m_hideMode && ModelPaint::canPaint(m_canvas->tool()) && !m_canvas->handHeld()) {
            m_paint.hover(e, m_canvas->tool());
            update();
        }
        updateCursor();
        break;
    default:
        navigate(m_drag, by);
    }
}

void ModelStage::release(const ToolEvent& e)
{
    if (m_drag == Drag::Paint) {
        m_paint.release(e);
        if (m_model && m_model->pixelated)
            m_traceStale = true;
        update();
    }
    if (m_drag == Drag::LinePoint && !m_lineMoved && !m_lineNew && m_linePoint == 0 && m_line.points.size() > 2) {
        m_line.closed = !m_line.closed; // a click on the first place closes the line
        lineChanged();
    }
    if (m_drag >= Drag::DecalMove)
        m_bentStale = true; // (once more, finer)
    if (m_drag == Drag::Turn || m_drag == Drag::Pan || m_drag == Drag::Zoom || m_drag == Drag::Light)
        m_fine->start();
    m_drag = Drag::None;
    updateCursor();
}

namespace {
ToolEvent fromMouse(const QMouseEvent* m)
{
    ToolEvent e;
    e.pos = m->position();
    e.modifiers = m->modifiers();
    e.button = m->button();
    e.buttons = m->buttons();
    return e;
}
} // namespace

void ModelStage::mousePressEvent(QMouseEvent* e)
{
    if (!m_pen)
        press(fromMouse(e));
}

void ModelStage::mouseMoveEvent(QMouseEvent* e)
{
    if (!m_pen)
        move(fromMouse(e));
}

void ModelStage::mouseReleaseEvent(QMouseEvent* e)
{
    if (!m_pen)
        release(fromMouse(e));
}

void ModelStage::wheelEvent(QWheelEvent* e)
{
    const int delta = e->angleDelta().y() ? e->angleDelta().y() : e->angleDelta().x();
    if (m_drag == Drag::None && delta)
        zoom(std::pow(1.15, delta / 120.0), e->position());
    e->accept();
}

void ModelStage::leaveEvent(QEvent*)
{
    m_pointer = QPointF(-1, -1);
    m_paint.leave();
    update();
}

void ModelStage::contextMenuEvent(QContextMenuEvent* e)
{
    e->accept(); // the right button turns the model
}

bool ModelStage::event(QEvent* event)
{
    if (event->type() == QEvent::TabletPress || event->type() == QEvent::TabletMove || event->type() == QEvent::TabletRelease) {
        auto* te = static_cast<QTabletEvent*>(event);
        m_penTime = QDateTime::currentMSecsSinceEpoch();
        // (side buttons become clicks of the mouse)
        if (!m_pen && (te->button() == Qt::RightButton || te->button() == Qt::MiddleButton || (te->buttons() & (Qt::RightButton | Qt::MiddleButton)))) {
            event->ignore();
            return false;
        }
        const bool eraserEnd = te->pointerType() == QPointingDevice::PointerType::Eraser;
        if (eraserEnd != m_penEraser && !m_pen) {
            m_penEraser = eraserEnd;
            if (Preferences::get().penEraserSwitch)
                emit m_canvas->penEraserChanged(eraserEnd);
        }
        static const double curves[] = {0.6, 1.0, 1.6};
        ToolEvent e;
        e.pos = te->position();
        e.modifiers = te->modifiers();
        e.button = event->type() == QEvent::TabletMove ? Qt::NoButton : Qt::LeftButton;
        e.buttons = te->buttons();
        e.pressure = m_pen || event->type() == QEvent::TabletPress
                         ? std::pow(std::clamp<qreal>(te->pressure(), 0, 1), curves[std::clamp(Preferences::get().penPressureCurve, 0, 2)]) : 1.0;
        e.tiltX = te->xTilt();
        e.tiltY = te->yTilt();
        e.rotation = te->rotation();
        e.wheel = te->tangentialPressure();
        e.fromPen = true;
        if (event->type() == QEvent::TabletPress) {
            m_pen = true;
            press(e);
        } else if (event->type() == QEvent::TabletMove) {
            move(e);
        } else if (m_pen) {
            release(e);
            m_pen = false;
        }
        event->accept();
        return true;
    }
    if (event->type() == QEvent::TouchBegin || event->type() == QEvent::TouchUpdate || event->type() == QEvent::TouchEnd || event->type() == QEvent::TouchCancel) {
        auto* te = static_cast<QTouchEvent*>(event);
        if (!Preferences::get().touchGestures || (te->device() && te->device()->type() == QInputDevice::DeviceType::TouchPad))
            return QWidget::event(event);
        QVector<QPointF> at;
        for (const QEventPoint& p : te->points())
            if (p.state() != QEventPoint::State::Released)
                at << p.position();
        if (event->type() == QEvent::TouchBegin && (m_pen || QDateTime::currentMSecsSinceEpoch() - m_penTime < 500)) {
            event->accept(); // a hand resting on the screen
            return true;
        }
        ToolEvent e;
        e.button = Qt::LeftButton;
        e.buttons = Qt::LeftButton;
        if (at.size() >= 2) { // two fingers move, zoom and turn
            const QPointF center = (at[0] + at[1]) / 2;
            const double distance = std::max(1.0, QLineF(at[0], at[1]).length());
            if (!m_twoFingers) {
                e.pos = m_last;
                release(e);
                m_twoFingers = true;
            } else {
                navigate(Drag::Pan, center - m_touchCenter);
                zoom(distance / m_touchDistance, center);
            }
            m_touchCenter = center;
            m_touchDistance = distance;
        } else if (!at.isEmpty() && !m_twoFingers) {
            e.pos = at.first();
            if (event->type() == QEvent::TouchBegin) {
                press(e);
                if (Preferences::get().fingerMoves && m_drag == Drag::Paint) {
                    m_paint.release(e);
                    m_drag = Drag::Turn;
                }
            } else {
                move(e);
            }
        }
        if (event->type() == QEvent::TouchEnd || event->type() == QEvent::TouchCancel) {
            e.pos = m_last;
            if (!m_twoFingers)
                release(e);
            m_twoFingers = false;
            m_pointer = QPointF(-1, -1);
        }
        event->accept();
        return true;
    }
    return QWidget::event(event);
}

void ModelStage::updateCursor()
{
    Qt::CursorShape shape = Qt::ArrowCursor;
    const ToolId tool = m_canvas->tool();
    if ((m_lineOn || m_hideMode) && (m_drag == Drag::None || m_drag == Drag::LinePoint)) {
        setCursor(m_lineOn && linePointAt(m_pointer) >= 0 ? Qt::SizeAllCursor : m_paint.under(m_pointer) < 0 ? Qt::OpenHandCursor : m_lineOn ? Qt::CrossCursor : Qt::PointingHandCursor);
        return;
    }
    if (floating() && (m_drag == Drag::None || m_drag >= Drag::DecalMove)) {
        const Drag d = m_drag == Drag::None ? decalHit(m_pointer) : m_drag;
        setCursor(d == Drag::DecalMove ? Qt::SizeAllCursor : d == Drag::DecalSize ? Qt::SizeFDiagCursor : d == Drag::DecalTurn ? Qt::PointingHandCursor : Qt::OpenHandCursor);
        return;
    }
    if (m_drag == Drag::Turn || m_drag == Drag::Pan)
        shape = Qt::ClosedHandCursor;
    else if (m_drag == Drag::Zoom)
        shape = Qt::SizeVerCursor;
    else if (m_canvas->handHeld())
        shape = Qt::OpenHandCursor;
    else if (m_drag == Drag::Paint)
        shape = Qt::BlankCursor;
    else if (m_paint.under(m_pointer) < 0)
        shape = Qt::OpenHandCursor;
    else if (ModelPaint::canPaint(tool))
        shape = tool == ToolId::Gradient ? Qt::CrossCursor : Qt::BlankCursor;
    else if (tool == ToolId::PaintBucket || tool == ToolId::Eyedropper || tool == ToolId::Zoom)
        shape = Qt::CrossCursor;
    if (cursor().shape() != shape)
        setCursor(shape);
}

// ------------------------------------------------------------------ view

ModelView* ModelView::of(CanvasView* canvas)
{
    return canvas ? canvas->findChild<ModelView*>(QString(), Qt::FindDirectChildrenOnly) : nullptr;
}

bool ModelView::middlePans() { return QSettings().value("model/middlePans", false).toBool(); }

ModelView::ModelView(CanvasView* canvas, ToolSettings* settings) : QWidget(canvas), m_canvas(canvas)
{
    setObjectName("ModelView");
    if (canvas->hasOwnWindow())
        setAttribute(Qt::WA_NativeWindow); // beside and over a window drawn by the graphics card
    setMinimumWidth(kStrip);
    m_stage = new ModelStage(canvas, settings, this);
    m_bar = new QWidget(this);
    m_bar->setObjectName("ModelBar");
    m_bar->setAttribute(Qt::WA_StyledBackground);
    m_bar->setStyleSheet("QWidget#ModelBar { background: #2b2b2b; border-bottom: 1px solid #1e1e1e; }"
                         "QToolButton { color: #dcdcdc; border: none; border-radius: 3px; padding: 3px 6px; }"
                         "QToolButton:hover { background: #454545; } QToolButton:checked { background: #505050; }"
                         "QToolButton::menu-indicator { image: none; }");
    m_grip = new QWidget(this);
    m_grip->setCursor(Qt::SplitHCursor);
    m_grip->setToolTip("Drag to give the model or the texture more room");
    m_grip->installEventFilter(this);

    auto* rows = new QBoxLayout(QBoxLayout::LeftToRight, m_bar);
    rows->setContentsMargins(6, 3, 4, 3);
    rows->setSpacing(4);
    m_lists = new QWidget(m_bar);
    m_buttons = new QWidget(m_bar);
    rows->addWidget(m_lists, 1);
    rows->addWidget(m_buttons, 0, Qt::AlignLeft);
    auto* lay = new QHBoxLayout(m_lists);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(4);
    auto* row2 = new QHBoxLayout(m_buttons);
    row2->setContentsMargins(0, 0, 0, 0);
    row2->setSpacing(4);
    auto combo = [&](const QString& name, const QString& tip, int width) {
        auto* c = new QComboBox(m_lists);
        c->setObjectName(name);
        c->setToolTip(tip);
        c->setFocusPolicy(Qt::NoFocus);
        c->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        c->setMinimumContentsLength(5);
        c->setMaximumWidth(width);
        lay->addWidget(c, 1);
        return c;
    };
    m_material = combo("ModelMaterial", "The material you paint. Clicking a material on the model chooses it too.", 190);
    m_map = combo("ModelMap", "What you paint: the color, or how rough, metallic, raised or glowing the surface is", 130);
    m_fill = combo("ModelFill", "What a click with the Paint Bucket fills", 140);
    for (const char* t : {"Similar Colors", "Up to Sharp Edges", "Flat Side", "Triangle", "Part", "Texture Piece", "Material", "Whole Model"})
        m_fill->addItem(t);
    lay->addStretch(1);
    auto button = [&](const QString& icon, const QString& tip) {
        auto* b = new QToolButton(m_buttons);
        b->setIcon(Icons::named(icon));
        b->setIconSize(QSize(18, 18));
        b->setToolTip(tip);
        b->setFocusPolicy(Qt::NoFocus);
        b->setPopupMode(QToolButton::InstantPopup);
        row2->addWidget(b);
        return b;
    };
    m_mirror = button("symmetry", "Mirror: paint both sides at once");
    m_light = button("model-light", "Light");
    m_look = button("model-view", "Views");
    m_hide = button("eye", "Hide pieces of the model to reach what is behind them");
    m_add = button("model-add", "Put pictures, text and lines on the model, or paint through a stencil");
    m_add->hide();
    m_layout = button("model-layout", "Model and texture side by side, or only one of them");
    m_more = button("more", "More for 3D models");
    m_more->hide();
    makeFloatingBars();
    m_open = new QToolButton(this);
    m_open->setText("3D");
    m_open->setToolTip("Show the model");
    m_open->setFocusPolicy(Qt::NoFocus);
    m_open->setStyleSheet("QToolButton { color: #dcdcdc; background: #3a3a3a; border: none; border-radius: 3px; } QToolButton:hover { background: #505050; }");
    connect(m_open, &QToolButton::clicked, this, [this] { setMode(Both); });

    // Mirror
    auto* mirror = new QMenu(m_mirror);
    m_mirror->setMenu(mirror);
    const char* sides[] = {"Left and Right (X)", "Top and Bottom (Y)", "Front and Back (Z)"};
    for (int axis = 0; axis < 3; ++axis) {
        QAction* a = mirror->addAction(sides[axis]);
        a->setCheckable(true);
        connect(a, &QAction::toggled, this, [this, axis](bool on) {
            bool* m = m_stage->paint().options.mirror;
            m[axis] = on;
            m_mirror->setDown(false);
            m_mirror->setCheckable(true);
            m_mirror->setChecked(m[0] || m[1] || m[2] || m_stage->paint().options.through);
        });
    }
    mirror->addSeparator();
    QAction* through = mirror->addAction("Paint Through to the Back");
    through->setToolTip("Also paints what is hidden behind or turned away");
    through->setCheckable(true);
    connect(through, &QAction::toggled, this, [this](bool on) {
        m_stage->paint().options.through = on;
        const bool* m = m_stage->paint().options.mirror;
        m_mirror->setCheckable(true);
        m_mirror->setChecked(m[0] || m[1] || m[2] || on);
    });

    m_across = mirror->addAction("Paint Across Materials");
    m_across->setToolTip("A stroke goes on over the border to the next material or texture tile");
    m_across->setCheckable(true);
    connect(m_across, &QAction::toggled, this, [this](bool on) { m_stage->paint().acrossMaterials = on; });
    if (const ModelPtr model = m_canvas->document()->model())
        for (int i = 0; i < model->materials.size() && !m_across->isChecked(); ++i)
            m_across->setChecked(model->tileOf(i) > 0);

    // Hidden pieces
    auto* hidden = new QMenu(m_hide);
    hidden->setToolTipsVisible(true);
    m_hide->setMenu(hidden);
    QAction* click = hidden->addAction("Click to Hide");
    click->setToolTip("Every click on the model hides the piece under it");
    click->setCheckable(true);
    connect(click, &QAction::toggled, m_stage, &ModelStage::setHideMode);
    connect(hidden->addAction("Hide the Other Materials"), &QAction::triggered, this, [this] { m_stage->hide(ModelStage::Hide::OtherMaterials); });
    QAction* swap = hidden->addAction("Swap Hidden and Shown");
    connect(swap, &QAction::triggered, this, [this] { m_stage->hide(ModelStage::Hide::Swap); });
    QAction* all = hidden->addAction("Show Everything");
    connect(all, &QAction::triggered, this, [this] { m_stage->hide(ModelStage::Hide::Nothing); });
    connect(hidden, &QMenu::aboutToShow, this, [this, click, swap, all] {
        const QSignalBlocker b(click);
        click->setChecked(m_stage->hideMode());
        swap->setEnabled(m_stage->anythingHidden());
        all->setEnabled(m_stage->anythingHidden());
    });

    // Light
    auto* light = new QMenu(m_light);
    m_light->setMenu(light);
    auto* lights = new QActionGroup(light);
    for (int i = 0; i < ModelRender::LightCount; ++i) {
        QAction* a = light->addAction(ModelRender::lightName(i));
        a->setCheckable(true);
        a->setChecked(i == m_stage->looks().light);
        lights->addAction(a);
        connect(a, &QAction::triggered, this, [this, i] {
            QSettings().setValue("model/light", i);
            m_stage->looks().light = i;
            m_stage->refresh();
        });
    }
    light->addSeparator();
    auto* turn = new QWidget(light);
    auto* row = new QHBoxLayout(turn);
    row->setContentsMargins(12, 4, 12, 4);
    row->addWidget(new QLabel("Turn Light", turn));
    auto* slider = new QSlider(Qt::Horizontal, turn);
    slider->setRange(-180, 180);
    slider->setMinimumWidth(120);
    row->addWidget(slider);
    auto* turnAction = new QWidgetAction(light);
    turnAction->setDefaultWidget(turn);
    light->addAction(turnAction);
    connect(light, &QMenu::aboutToShow, this, [this, slider] {
        const QSignalBlocker b(slider);
        slider->setValue(int(std::lround(m_stage->looks().turn)));
    });
    connect(slider, &QSlider::valueChanged, this, [this](int v) {
        m_stage->looks().turn = v;
        m_stage->refresh();
    });
    light->addSeparator();
    QAction* only = light->addAction("Show Only What I Paint");
    only->setCheckable(true);
    connect(only, &QAction::toggled, this, [this](bool on) {
        m_stage->looks().only = on ? std::max(0, ModelDoc::current(m_canvas->document()).map) : -1;
        m_stage->setProperty("only", on);
        m_stage->refresh();
    });
    QAction* others = light->addAction("Fade the Other Materials");
    others->setCheckable(true);
    connect(others, &QAction::toggled, this, [this](bool on) {
        m_stage->setProperty("fade", on);
        updateBar();
    });

    // Views
    auto* look = new QMenu(m_look);
    m_look->setMenu(look);
    struct Side {
        const char* name;
        double yaw, pitch;
    };
    for (const Side& s : {Side{"Front", 0, 0}, Side{"Back", 180, 0}, Side{"Left", -90, 0}, Side{"Right", 90, 0}, Side{"Top", 0, 90}, Side{"Bottom", 0, -90}})
        connect(look->addAction(s.name), &QAction::triggered, this, [this, s] { m_stage->look(s.yaw, s.pitch); });
    look->addSeparator();
    connect(look->addAction("Show the Whole Model"), &QAction::triggered, m_stage, &ModelStage::reset);
    QAction* perspective = look->addAction("Perspective");
    perspective->setCheckable(true);
    perspective->setChecked(true);
    connect(perspective, &QAction::toggled, this, [this](bool on) {
        ModelCamera c = m_stage->camera();
        c.flat = !on;
        m_stage->setCamera(c);
    });
    QAction* wire = look->addAction("Show Triangles");
    wire->setCheckable(true);
    connect(wire, &QAction::toggled, this, [this](bool on) {
        m_stage->looks().wire = on;
        m_stage->refresh();
    });
    m_empty = look->addAction("Show Empty Pixels");
    m_empty->setToolTip("See-through parts of the texture become grey, so that you can paint on them");
    m_empty->setCheckable(true);
    connect(m_empty, &QAction::toggled, m_stage, &ModelStage::setShowEmpty);
    connect(look, &QMenu::aboutToShow, this, [this] {
        const Document* d = m_canvas->document();
        m_empty->setVisible(d && d->model() && d->model()->pixelated);
    });
    look->addSeparator();
    QMenu* middle = look->addMenu("Middle Mouse Button");
    auto* group = new QActionGroup(middle);
    const char* hands[] = {"Turns the Model, as in Blender", "Moves the Model, as in 3ds Max"};
    for (int i = 0; i < 2; ++i) {
        QAction* a = middle->addAction(hands[i]);
        a->setCheckable(true);
        a->setChecked(middlePans() == bool(i));
        group->addAction(a);
        connect(a, &QAction::triggered, this, [i] { QSettings().setValue("model/middlePans", bool(i)); });
    }

    // Side by side
    auto* layout = new QMenu(m_layout);
    m_layout->setMenu(layout);
    auto* modes = new QActionGroup(layout);
    const char* names[] = {"Model and Texture", "Model Only", "Texture Only"};
    for (int i = 0; i < 3; ++i) {
        QAction* a = layout->addAction(names[i]);
        a->setCheckable(true);
        modes->addAction(a);
        connect(a, &QAction::triggered, this, [this, i] { setMode(Mode(i)); });
        connect(layout, &QMenu::aboutToShow, a, [this, a, i] { a->setChecked(m_mode == i); });
    }

    connect(m_material, &QComboBox::activated, this, &ModelView::showPlace);
    connect(m_map, &QComboBox::activated, this, &ModelView::showPlace);
    connect(m_fill, &QComboBox::activated, this, [this](int i) { m_stage->setFill(ModelPaint::Fill(i)); });
    connect(m_stage, &ModelStage::placeChanged, this, &ModelView::updateBar);
    Document* d = canvas->document();
    connect(d, &Document::pagesChanged, this, &ModelView::updateBar);
    connect(d, &Document::modelChanged, this, [this] {
        m_stage->modelChanged();
        updateBar();
    });

    m_share = std::clamp(QSettings().value("model/share", 0.55).toDouble(), 0.2, 0.85);
    updateBar();
    setMode(QSettings().value("model/mode", 0).toInt() == ModelOnly ? ModelOnly : Both); // (a new model is always seen)
    show();
}

void ModelView::setMoreMenu(QMenu* menu)
{
    m_more->setMenu(menu);
    m_more->setVisible(menu);
}

void ModelView::setMode(Mode mode)
{
    const bool fit = m_mode != mode && isVisible();
    m_mode = mode;
    QSettings().setValue("model/mode", int(mode));
    m_stage->setVisible(mode != TextureOnly);
    m_bar->setVisible(mode != TextureOnly);
    m_grip->setVisible(mode == Both);
    m_open->setVisible(mode == TextureOnly);
    place();
    if (fit)
        QTimer::singleShot(0, m_canvas, [c = m_canvas] { c->fitOnScreen(); });
}

void ModelView::place()
{
    m_canvas->setSide(this, m_mode == ModelOnly ? 1 : m_mode == TextureOnly ? 0 : m_share);
}

void ModelView::updateBar()
{
    Document* d = m_canvas->document();
    if (!d || !d->model())
        return;
    const ModelDoc::Place here = ModelDoc::current(d);
    m_filling = true;
    const auto& materials = d->model()->materials;
    if (m_material->count() != materials.size()) {
        m_material->clear();
        for (const Model3d::Material& m : materials)
            m_material->addItem(m.name);
        m_material->view()->setMinimumWidth(160);
    }
    m_map->setVisible(!d->model()->pixelated); // (those games know only the color)
    m_fill->setItemText(int(ModelPaint::Fill::Triangle), d->model()->pixelated ? "Side" : "Triangle");
    m_material->setVisible(materials.size() > 1);
    m_material->setCurrentIndex(here.material);
    // The normal map is only there when the model came with one, or when detail was taken over from a finer model.
    const bool normal = here.valid() && (ModelDoc::pageOf(d, here.material, Model3d::Normal) || !materials[here.material].maps[Model3d::Normal].empty());
    if (const int count = normal ? Model3d::MapCount : Model3d::Normal; m_map->count() != count) {
        m_map->clear();
        for (int i = 0; i < count; ++i)
            m_map->addItem(Model3d::mapName(i));
    }
    if (m_across->isVisible() != (materials.size() > 1))
        m_across->setVisible(materials.size() > 1);
    // Maps that have a page already stand out.
    for (int i = 0; i < m_map->count(); ++i) {
        QFont f = m_map->font();
        f.setBold(here.valid() && ModelDoc::pageOf(d, here.material, i));
        m_map->setItemData(i, f, Qt::FontRole);
    }
    m_map->setCurrentIndex(here.map);
    m_filling = false;
    m_fill->setVisible(m_canvas->tool() == ToolId::PaintBucket);
    m_fill->setCurrentIndex(int(m_stage->fill()));
    m_add->setVisible(m_add->menu() && !d->model()->pixelated);
    placeBar();
    ModelRender::Look& look = m_stage->looks();
    const int only = m_stage->property("only").toBool() ? std::max(0, here.map) : -1;
    const int faded = m_stage->property("fade").toBool() ? here.material : -1;
    if (look.only != only || look.faded != faded) {
        look.only = only;
        look.faded = faded;
        m_stage->refresh();
    }
}

void ModelView::placeBar()
{
    if (m_mode == TextureOnly)
        return;
    const int w = width() - (m_mode == Both ? kGrip : 0);
    int need = 14 + m_buttons->sizeHint().width();
    for (const QWidget* c : {m_material, m_map, m_fill})
        if (!c->isHidden())
            need += 80;
    const bool two = w < need;
    static_cast<QBoxLayout*>(m_bar->layout())->setDirection(two ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
    const int h = two ? kBar * 2 - 4 : kBar;
    m_bar->setGeometry(0, 0, w, h);
    m_stage->setGeometry(0, h, w, std::max(0, height() - h));
}

void ModelView::showPlace()
{
    if (m_filling)
        return;
    const int material = std::max(0, m_material->currentIndex()), map = std::max(0, m_map->currentIndex());
    ModelDoc::show(m_canvas->document(), material, map);
    updateBar();
    m_canvas->setFocus();
}

void ModelView::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.fillRect(rect(), Look::ui(QColor(0x2b, 0x2b, 0x2b)));
    if (m_mode == Both) {
        p.setPen(Qt::NoPen);
        p.setBrush(Look::ui(QColor(0x6a, 0x6a, 0x6a)));
        p.drawRoundedRect(QRectF(width() - kGrip + 2, height() / 2.0 - 16, 2, 32), 1, 1);
    }
}

void ModelView::resizeEvent(QResizeEvent*)
{
    if (m_mode == TextureOnly) {
        m_open->setGeometry(3, 6, kStrip - 6, kStrip - 6);
        return;
    }
    const int w = width() - (m_mode == Both ? kGrip : 0);
    placeBar();
    m_grip->setGeometry(w, 0, kGrip, height());
    updateFloatingBars();
}

bool ModelView::eventFilter(QObject* o, QEvent* e)
{
    if (o == m_grip && e->type() == QEvent::MouseMove && (static_cast<QMouseEvent*>(e)->buttons() & Qt::LeftButton)) {
        const double x = m_canvas->mapFromGlobal(static_cast<QMouseEvent*>(e)->globalPosition()).x();
        m_share = std::clamp(x / std::max(1, m_canvas->width()), 0.2, 0.85);
        place();
        return true;
    }
    if (o == m_grip && e->type() == QEvent::MouseButtonRelease) {
        QSettings().setValue("model/share", m_share);
        return true;
    }
    return QWidget::eventFilter(o, e);
}
