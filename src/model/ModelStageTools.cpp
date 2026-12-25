// The 3D view beyond painting: stencils, lines on the surface, hidden pieces, materials that are dropped on the model, and the
// small bars that go with them.
#include "ModelView.h"

#include "../CanvasView.h"
#include "../Document.h"
#include "../ToolSettings.h"
#include "../looks/Icons.h"
#include "MaterialLayers.h"
#include "MaterialLibrary.h"

#include <QComboBox>
#include <QDragEnterEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMimeData>
#include <QPainter>
#include <QPainterPath>
#include <QSettings>
#include <QSlider>
#include <QToolButton>

#include <cmath>

// ------------------------------------------------------------------ what the painting reports

void ModelStage::connectPaint()
{
    // Another map of the material, or the texture next door, changed along with the open one.
    connect(&m_paint, &ModelPaint::mapPainted, this, [this](int material, int map, const QImage& now, const QRect& part) {
        if (m_shadeStale)
            loadSurfaces(); // (what it is added to must be there first)
        if (material >= m_surfaces.size())
            return;
        ModelRender::Surface& s = m_surfaces[material];
        std::shared_ptr<MipImage>& mips = s.maps[size_t(map)];
        if (!mips || mips->size() != now.size()) {
            mips = std::make_shared<MipImage>();
            mips->set(now, true);
            s.channel[size_t(map)] = -1;
            s.inverted[size_t(map)] = false;
        } else {
            mips->update(now, part);
        }
        if (m_traceStale || m_shadeStale || m_image.isNull() || !isVisible() || material == ModelDoc::current(m_canvas->document()).material)
            return; // (drawn together with the open page)
        const QRect r = m_render.shade(m_image, m_surfaces, m_look, m_image.rect(), material, part, now.size());
        const double k = double(width()) / m_image.width();
        if (!r.isEmpty())
            update(QRectF(r.x() * k, r.y() * k, r.width() * k, r.height() * k).toAlignedRect().adjusted(-2, -2, 2, 2));
    });
    connect(&m_paint, &ModelPaint::mapsCommitted, this, [this](int material) {
        const Document* d = m_canvas->document();
        const ModelDoc::Place live = ModelDoc::current(d);
        for (int map = 0; map < Model3d::MapCount; ++map)
            if (live.material != material || live.map != map)
                m_keys[material * Model3d::MapCount + map] = ModelDoc::textureKey(d, material, map);
    });
}

// ------------------------------------------------------------------ materials that are dropped here

namespace {
const char* kMime = "application/x-pep-material3d";
}

void ModelStage::dragEnterEvent(QDragEnterEvent* e)
{
    if (e->mimeData()->hasFormat(kMime) && m_model && !m_model->pixelated)
        e->acceptProposedAction();
}

void ModelStage::dropEvent(QDropEvent* e)
{
    const QJsonObject material = MaterialLibrary::get().find(QString::fromUtf8(e->mimeData()->data(kMime)));
    if (material.isEmpty())
        return;
    e->acceptProposedAction();
    dropMaterial(material, e->position(), e->modifiers() & Qt::ShiftModifier ? ModelPaint::Fill::Model : e->modifiers() & Qt::ControlModifier ? ModelPaint::Fill::Material : m_fill);
}

void ModelStage::dropMaterial(const QJsonObject& material, const QPointF& at, ModelPaint::Fill how)
{
    finish();
    if (m_paint.under(at) < 0) {
        emit m_canvas->statusMessage("Drop the material on the model.");
        return;
    }
    m_settings->paintMaterial = material;
    emit materialTaken(material);
    m_paint.fillMaterial(at, how == ModelPaint::Fill::Similar ? ModelPaint::Fill::Smooth : how);
    emit placeChanged();
    m_canvas->setFocus();
}

// ------------------------------------------------------------------ stencil

void ModelStage::startStencil(const QImage& grey, bool tiled)
{
    if (grey.isNull())
        return;
    endDecal(false);
    endLine(true);
    const int most = 2048;
    m_stencil.picture = (std::max(grey.width(), grey.height()) > most ? grey.scaled(most, most, Qt::KeepAspectRatio, Qt::SmoothTransformation) : grey).convertToFormat(QImage::Format_Grayscale8);
    m_stencil.at = QRectF(rect()).center();
    m_stencil.scale = (tiled ? 0.3 : 0.7) * std::min(double(width()) / m_stencil.picture.width(), double(height()) / m_stencil.picture.height());
    m_stencil.angle = 0;
    m_tiled = tiled;
    m_inverted = false;
    adjustStencil(true);
}

void ModelStage::adjustStencil(bool on)
{
    m_adjust = on && m_stencil.on();
    if (m_adjust)
        m_canvas->installEventFilter(this);
    else if (!m_lineOn && !decal())
        m_canvas->removeEventFilter(this);
    updateStencil();
    emit decalChanged();
    updateCursor();
}

void ModelStage::invertStencil()
{
    m_inverted = !m_inverted;
    updateStencil();
}

void ModelStage::endStencil()
{
    m_stencil.picture = QImage();
    adjustStencil(false);
}

void ModelStage::updateStencil()
{
    m_stencilShade = QImage();
    if (!m_stencil.on() || width() < 2 || height() < 2) {
        m_paint.setStencil({});
        update();
        return;
    }
    const double dpr = std::min(2.0, devicePixelRatioF());
    QImage sheet((QSizeF(size()) * dpr).toSize(), QImage::Format_RGB32);
    sheet.fill(Qt::black);
    QPainter p(&sheet);
    p.setRenderHints(QPainter::SmoothPixmapTransform | QPainter::Antialiasing);
    const QTransform place = m_stencil.place() * QTransform::fromScale(dpr, dpr);
    if (m_tiled) {
        QBrush brush(m_stencil.picture.convertToFormat(QImage::Format_RGB32));
        brush.setTransform(place);
        p.fillRect(sheet.rect(), brush);
    } else {
        p.setTransform(place);
        p.drawImage(QPointF(0, 0), m_stencil.picture);
    }
    p.end();
    if (m_inverted)
        sheet.invertPixels();
    const QImage grey = sheet.convertToFormat(QImage::Format_Grayscale8);
    m_paint.setStencil(grey);
    // Darker where no paint gets through
    m_stencilShade = QImage(grey.size(), QImage::Format_ARGB32_Premultiplied);
    const int most = m_adjust ? 190 : 120;
    for (int y = 0; y < grey.height(); ++y) {
        const uchar* s = grey.constScanLine(y);
        QRgb* o = reinterpret_cast<QRgb*>(m_stencilShade.scanLine(y));
        for (int x = 0; x < grey.width(); ++x) {
            const int a = (255 - s[x]) * most / 255;
            o[x] = qRgba(a / 9, a / 8, a / 5, a);
        }
    }
    update();
}

// ------------------------------------------------------------------ lines on the surface

void ModelStage::startLine(const SurfaceLines::Line& line, const Layer* edit)
{
    if (!m_model)
        return;
    endDecal(false);
    endLine(true);
    if (m_adjust)
        adjustStencil(false);
    setHideMode(false);
    m_line = line;
    m_lineLayer = edit ? MaterialLayers::uid(edit) : QString();
    m_lineOn = true;
    m_linePoint = -1;
    m_canvas->installEventFilter(this);
    lineChanged();
    emit decalChanged();
    updateCursor();
}

void ModelStage::setLine(const SurfaceLines::Line& line)
{
    m_line = line;
    lineChanged();
}

void ModelStage::lineChanged()
{
    m_linePath.clear();
    if (m_line.points.size() > 1)
        m_linePath = SurfaceLines::through(*ModelGeometry::of(m_model), m_line.points, m_line.width * m_model->radius(), m_line.closed, m_line.corners);
    update();
}

void ModelStage::removeLastPoint()
{
    if (m_line.closed)
        m_line.closed = false;
    else if (!m_line.points.isEmpty())
        m_line.points.removeLast();
    lineChanged();
    emit decalChanged();
}

int ModelStage::linePointAt(const QPointF& at) const
{
    const ModelProjection view(m_camera, size());
    int best = -1;
    double distance = 10;
    for (int i = 0; i < m_line.points.size(); ++i)
        if (const double d = QLineF(view.point(m_line.points[i]), at).length(); d < distance && seen(m_line.points[i])) {
            distance = d;
            best = i;
        }
    return best;
}

bool ModelStage::seen(const QVector3D& place) const
{
    const QSize traced = m_render.size();
    if (traced.isEmpty())
        return true;
    double v[3];
    m_render.projection().map(place, v);
    if (v[2] <= 0)
        return false;
    const int x = int(v[0] / v[2]), y = int(v[1] / v[2]);
    if (x < 0 || y < 0 || x >= traced.width() || y >= traced.height())
        return false;
    // (close to the outline the pixel may show what is behind already)
    for (int i = 0; i < 5; ++i) {
        const ModelRender::Pixel& p = m_render.at(std::clamp(x + (i == 1) * 2 - (i == 2) * 2, 0, traced.width() - 1), std::clamp(y + (i == 3) * 2 - (i == 4) * 2, 0, traced.height() - 1));
        if (p.triangle < 0 || double(p.w) > v[2] - double(m_model->radius()) * 0.02)
            return true;
    }
    return false;
}

void ModelStage::drawLine(QPainter& p)
{
    p.setRenderHint(QPainter::Antialiasing);
    const ModelProjection view(m_camera, size());
    const QColor ink = m_line.color.isValid() ? m_line.color : QColor(255, 196, 64);
    for (int pass = 0; pass < 2; ++pass)
        for (int i = 1; i < m_linePath.size(); ++i) {
            const SurfaceLines::Dot &a = m_linePath[i - 1], &b = m_linePath[i];
            if (!seen(a.place) || !seen(b.place))
                continue;
            double v[3];
            view.map(b.place, v);
            const double wide = std::max(1.5, 2 * double(b.width) / (v[2] * view.pixel));
            QColor c = pass ? ink : QColor(0, 0, 0);
            c.setAlpha(pass ? 170 : 110);
            p.setPen(QPen(c, pass ? wide : wide + 2, Qt::SolidLine, Qt::FlatCap));
            p.drawLine(view.point(a.place), view.point(b.place));
        }
    // (more than a few dots would hide the line)
    const qsizetype every = std::max<qsizetype>(1, m_line.points.size() / 60);
    for (qsizetype i = 0; i < m_line.points.size(); ++i)
        if ((i % every == 0 || i + 1 == m_line.points.size()) && seen(m_line.points[i])) {
            p.setPen(QPen(QColor(40, 40, 40), 1));
            p.setBrush(i == 0 ? QColor(120, 220, 140) : QColor(Qt::white));
            p.drawEllipse(view.point(m_line.points[i]), 4, 4);
        }
}

void ModelStage::endLine(bool apply)
{
    if (!m_lineOn)
        return;
    m_lineOn = false;
    if (m_drag == Drag::LinePoint)
        m_drag = Drag::None;
    if (!m_adjust)
        m_canvas->removeEventFilter(this);
    Document* d = m_canvas->document();
    const Layer* old = MaterialLayers::find(d->root(), m_lineLayer);
    if (apply && m_linePath.size() > 1) {
        const QJsonObject material = SurfaceLines::material(m_model, m_line);
        // The materials of the model it runs over
        const auto shape = ModelGeometry::of(m_model);
        QVector<int> touched;
        for (const SurfaceLines::Dot& dot : std::as_const(m_linePath))
            if (const auto hit = shape->nearest(dot.place, m_model->radius()); hit.valid())
                if (const int m = m_model->triangles[hit.triangle].material; !touched.contains(m))
                    touched << m;
        std::sort(touched.begin(), touched.end());
        const QString step = old ? "Change Line" : material.value("name").toString();
        const int from = d->historyIndex();
        if (old && MaterialLayers::material(old) == material) {
            // nothing to do
        } else if (old && touched.size() == 1 && MaterialLayers::where(d, MaterialLayers::material(old)) == touched && ModelDoc::current(d).material == touched.first()) {
            m_paint.work(MaterialLayers::planChange(d, old, material, step));
        } else {
            QVector<MaterialLayers::Area> areas;
            for (int m : std::as_const(touched))
                areas.append(MaterialLayers::Area{m, QImage()});
            const QJsonObject was = MaterialLayers::material(old);
            if (m_paint.work(MaterialLayers::planPut(d, material, areas, step)) && !was.isEmpty())
                if (MaterialLayers::removeAll(d, was, step))
                    d->joinHistorySince(from, step);
        }
    }
    m_line.points.clear();
    m_linePath.clear();
    emit placeChanged();
    emit decalChanged();
    update();
    updateCursor();
}

// ------------------------------------------------------------------ hidden pieces

QVector<int> ModelStage::piece(int triangle) const
{
    QVector<int> out;
    const int part = m_model->triangles[triangle].part;
    if (std::any_of(m_model->triangles.begin(), m_model->triangles.end(), [part](const Model3d::Triangle& t) { return t.part != part; })) {
        for (int t = 0; t < m_model->triangles.size(); ++t)
            if (m_model->triangles[t].part == part)
                out << t;
        return out;
    }
    // One object: what hangs together
    return ModelGeometry::of(m_model)->smoothArea(triangle, 181);
}

void ModelStage::hide(Hide what, int triangle)
{
    if (!m_model || (triangle < 0 && (what == Hide::Piece || what == Hide::OtherPieces)))
        return;
    QVector<uchar> now = m_hidden.isEmpty() ? QVector<uchar>(m_model->triangles.size(), 0) : m_hidden;
    const int material = ModelDoc::current(m_canvas->document()).material;
    switch (what) {
    case Hide::Piece:
        for (int t : piece(triangle))
            now[t] = 1;
        break;
    case Hide::OtherPieces:
        now.fill(1);
        for (int t : piece(triangle))
            now[t] = 0;
        break;
    case Hide::OtherMaterials:
        for (int t = 0; t < now.size(); ++t)
            now[t] = m_model->triangles[t].material != material;
        break;
    case Hide::Swap:
        for (uchar& h : now)
            h = !h;
        break;
    case Hide::Nothing:
        now.fill(0);
        break;
    }
    if (!now.contains(0)) {
        emit m_canvas->statusMessage("Nothing would be left to see.");
        return;
    }
    m_hidden = now.contains(1) ? now : QVector<uchar>();
    m_render.setHidden(m_hidden);
    m_traceStale = m_viewStale = true;
    emit decalChanged();
    update();
}

void ModelStage::setHideMode(bool on)
{
    if (m_hideMode == on)
        return;
    m_hideMode = on;
    if (on)
        emit m_canvas->statusMessage("Click the pieces of the model that are in the way.");
    emit decalChanged();
    updateCursor();
}

// ------------------------------------------------------------------ the small bars at the bottom of the view

QWidget* ModelView::floatingBar(const QString& name)
{
    auto* bar = new QWidget(m_stage);
    bar->setObjectName(name);
    bar->setAttribute(Qt::WA_StyledBackground);
    bar->setCursor(Qt::ArrowCursor);
    bar->setStyleSheet(QString("QWidget#%1 { background: #2b2b2b; border: 1px solid #4a4a4a; border-radius: 6px; }"
                               "QToolButton { color: #e4e4e4; border: none; border-radius: 4px; padding: 5px 8px; } QToolButton:hover { background: #454545; } QToolButton:checked { background: #5a5a5a; }"
                               "QLabel { color: #c8c8c8; }").arg(name));
    auto* row = new QHBoxLayout(bar);
    row->setContentsMargins(4, 4, 4, 4);
    row->setSpacing(3);
    bar->hide();
    return bar;
}

void ModelView::makeFloatingBars()
{
    auto button = [this](QWidget* bar, const QString& text, const QString& tip, const std::function<void()>& what) {
        auto* b = new QToolButton(bar);
        b->setText(text);
        b->setToolTip(tip);
        b->setFocusPolicy(Qt::NoFocus);
        bar->layout()->addWidget(b);
        if (what)
            connect(b, &QToolButton::clicked, this, what);
        return b;
    };
    auto combo = [](QWidget* bar, const QString& name, const QString& tip) {
        auto* c = new QComboBox(bar);
        c->setObjectName(name);
        c->setToolTip(tip);
        c->setFocusPolicy(Qt::NoFocus);
        bar->layout()->addWidget(c);
        return c;
    };

    // Pictures and text
    m_decalBar = floatingBar("ModelDecalBar");
    m_bend = button(m_decalBar, "Bend", "The picture follows the curve of the model. Off = it is put on straight from the front.", {});
    m_bend->setCheckable(true);
    m_bend->setChecked(QSettings().value("model/bend", true).toBool());
    m_stage->setDecalBent(m_bend->isChecked());
    connect(m_bend, &QToolButton::toggled, this, [this](bool on) {
        QSettings().setValue("model/bend", on);
        m_stage->setDecalBent(on);
    });
    m_as = combo(m_decalBar, "ModelDecalAs", "What the picture becomes");
    m_as->addItems({"Picture", "Picture, Raised", "Picture, Engraved", "Chosen Material"});
    connect(m_as, &QComboBox::activated, this, [this](int i) { m_stage->setDecalAs(ModelPaint::As(i)); });
    button(m_decalBar, "Put on Model", "Puts the picture on the model as a new layer (Enter)", [this] { m_stage->endDecal(true); });
    button(m_decalBar, "Cancel", "Esc", [this] { m_stage->endDecal(false); });

    // Stencil
    m_stencilBar = floatingBar("ModelStencilBar");
    m_stencilBar->layout()->addWidget(new QLabel(" Stencil ", m_stencilBar));
    m_stencilAdjust = button(m_stencilBar, "Move", "Move, size and turn the stencil. Off = paint through it.", {});
    m_stencilAdjust->setCheckable(true);
    connect(m_stencilAdjust, &QToolButton::clicked, this, [this](bool on) { m_stage->adjustStencil(on); });
    button(m_stencilBar, "Invert", "Paint gets through where it was held back", [this] { m_stage->invertStencil(); });
    button(m_stencilBar, "Remove", "Paint without the stencil again", [this] { m_stage->endStencil(); });

    // Lines
    m_lineBar = floatingBar("ModelLineBar");
    m_lineStyle = combo(m_lineBar, "ModelLineStyle", "What the line looks like");
    for (const SurfaceLines::Style& s : SurfaceLines::styles())
        m_lineStyle->addItem(s.name, s.id);
    connect(m_lineStyle, &QComboBox::activated, this, [this](int i) {
        SurfaceLines::Line l = m_stage->lineNow();
        const SurfaceLines::Style& s = SurfaceLines::styles()[i];
        l.style = s.id;
        l.width = s.width;
        m_stage->setLine(l);
        updateFloatingBars();
    });
    m_lineWidth = new QSlider(Qt::Horizontal, m_lineBar);
    m_lineWidth->setObjectName("ModelLineWidth");
    m_lineWidth->setToolTip("Width");
    m_lineWidth->setRange(0, 100);
    m_lineWidth->setFixedWidth(90);
    m_lineWidth->setFocusPolicy(Qt::NoFocus);
    m_lineBar->layout()->addWidget(m_lineWidth);
    connect(m_lineWidth, &QSlider::valueChanged, this, [this](int v) {
        SurfaceLines::Line l = m_stage->lineNow();
        l.width = float(0.0015 * std::pow(60.0, v / 100.0));
        m_stage->setLine(l);
    });
    m_lineClosed = button(m_lineBar, "Closed", "The end meets the start (or click the first point)", {});
    m_lineCorners = button(m_lineBar, "Corners", "Straight from point to point instead of a smooth curve", {});
    for (QToolButton* b : {m_lineClosed, m_lineCorners}) {
        b->setCheckable(true);
        connect(b, &QToolButton::clicked, this, [this] {
            SurfaceLines::Line l = m_stage->lineNow();
            l.closed = m_lineClosed->isChecked();
            l.corners = m_lineCorners->isChecked();
            m_stage->setLine(l);
        });
    }
    button(m_lineBar, "Done", "Makes the line (Enter)", [this] { m_stage->endLine(true); });
    button(m_lineBar, "Cancel", "Esc", [this] { m_stage->endLine(false); });

    connect(m_stage, &ModelStage::decalChanged, this, &ModelView::updateFloatingBars);
}

void ModelView::updateFloatingBars()
{
    m_decalBar->setVisible(m_stage->decal());
    m_stencilBar->setVisible(m_stage->stencil() && !m_stage->decal() && !m_stage->line());
    m_lineBar->setVisible(m_stage->line());
    m_stencilAdjust->setChecked(m_stage->adjustingStencil());
    m_hide->setCheckable(m_stage->anythingHidden() || m_stage->hideMode());
    m_hide->setChecked(m_stage->anythingHidden() || m_stage->hideMode());
    if (m_stage->decal())
        m_as->setCurrentIndex(int(m_stage->decalAs()));
    if (m_stage->line()) {
        const SurfaceLines::Line& l = m_stage->lineNow();
        m_lineStyle->setCurrentIndex(m_lineStyle->findData(l.style));
        const QSignalBlocker b(m_lineWidth);
        m_lineWidth->setValue(int(std::lround(100 * std::log(double(l.width) / 0.0015) / std::log(60.0))));
        m_lineClosed->setChecked(l.closed);
        m_lineCorners->setChecked(l.corners);
    }
    for (QWidget* bar : {m_decalBar, m_stencilBar, m_lineBar}) {
        bar->adjustSize();
        // (a narrow view: as much of it as fits)
        bar->resize(std::min(bar->width(), std::max(80, m_stage->width() - 8)), bar->height());
        bar->move(std::max(4, (m_stage->width() - bar->width()) / 2), m_stage->height() - bar->height() - 14);
    }
}

void ModelView::setAddMenu(QMenu* menu)
{
    m_add->setMenu(menu);
    updateBar();
}

void ModelView::setFill(ModelPaint::Fill how)
{
    m_stage->setFill(how);
    m_fill->setCurrentIndex(int(how));
}
