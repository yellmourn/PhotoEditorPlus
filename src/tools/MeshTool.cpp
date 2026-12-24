#include "tools/MeshTool.h"

#include "CanvasView.h"
#include "Compositor.h"
#include "Document.h"
#include "ExportFiles.h"
#include "Layer.h"

#include <QApplication>
#include <QKeyEvent>
#include <QLineF>
#include <QPainter>

#include <cmath>

using GradientMesh::Data;

Layer* MeshTool::current() const
{
    Layer* l = doc() ? doc()->activeLayer() : nullptr;
    return GradientMesh::is(l) ? l : nullptr;
}

int MeshTool::pointAt(const Data& d, const QPointF& pos) const
{
    int best = -1;
    double near = 9 / m_view->zoom();
    for (size_t i = 0; i < d.points.size(); ++i) {
        const double k = QLineF(pos, d.points[i].p).length();
        if (k < near) {
            near = k;
            best = int(i);
        }
    }
    return best;
}

QImage MeshTool::below(Layer* mesh) const
{
    if (!mesh)
        return doc()->composite8();
    const bool shown = mesh->visible;
    mesh->visible = false;
    const QImage img = Compositor::render(*doc()->root(), doc()->size());
    mesh->visible = shown;
    return img;
}

void MeshTool::sync()
{
    const Layer* l = current();
    if (!l || m_chosen.empty())
        return;
    const Data d = GradientMesh::data(l);
    const int i = *m_chosen.begin();
    if (i >= int(d.points.size()))
        return;
    m_settings->meshColor = d.points[size_t(i)].color;
    m_settings->meshColor.setAlpha(255);
    m_settings->meshOpacity = int(std::lround(d.points[size_t(i)].color.alphaF() * 100));
    emit m_view->toolSettingsChanged();
}

void MeshTool::make(const QRectF& area, bool maskSelection)
{
    Document* d = doc();
    Data n = GradientMesh::grid(area, m_settings->meshRows, m_settings->meshColumns, m_settings->foreground);
    if (m_settings->meshFromPicture)
        GradientMesh::sample(n, below(nullptr));
    auto l = Layer::createPixelLayer("Gradient Mesh", QImage());
    l->recipe = std::make_shared<const QJsonObject>(n.toJson());
    if (maskSelection && !d->selection().isNull()) {
        l->mask.image = d->selection().convertToFormat(QImage::Format_Grayscale8);
        l->mask.offset = {};
        l->mask.defaultColor = 0;
    }
    Layer* made = d->insertLayer(l);
    GradientMesh::apply(d, made, n);
    d->setActiveLayer(made);
    d->setMaskEditing(false);
    m_chosen.clear();
    d->commit("Gradient Mesh");
    status("Click a point and give it a color in the options bar. Drag points to bend the colors, double-click for more points.");
    updateView();
}

void MeshTool::press(const ToolEvent& e)
{
    if (e.button != Qt::LeftButton)
        return;
    Document* d = doc();
    const bool twice = m_clicked.isValid() && m_clicked.elapsed() < QApplication::doubleClickInterval()
                       && QLineF(m_clickPos, e.pos).length() * m_view->zoom() < 6;
    m_clicked.start();
    m_clickPos = m_start = m_end = e.pos;
    m_changed = false;
    Layer* l = current();
    if (!l) {
        m_mode = Draw;
        return;
    }
    if (d->refusesEdit(l))
        return;
    m_old = m_now = GradientMesh::data(l);
    m_layer = l->id();
    const int hit = pointAt(m_old, e.pos);
    if (hit >= 0) {
        if (e.modifiers & Qt::ShiftModifier) {
            if (!m_chosen.erase(hit))
                m_chosen.insert(hit);
        } else if (!m_chosen.count(hit)) {
            m_chosen = {hit};
        }
        if (m_chosen.count(hit))
            m_mode = Points;
        sync();
        updateView();
        return;
    }
    double row = 0, column = 0;
    if (twice && GradientMesh::locate(m_old, e.pos, &row, &column)) {
        m_clicked.invalidate();
        // Close to a line that is there: only the other direction.
        const bool newRow = std::fabs(row - std::round(row)) > 0.06, newColumn = std::fabs(column - std::round(column)) > 0.06;
        if (newRow)
            GradientMesh::insertRow(m_now, row);
        if (newColumn)
            GradientMesh::insertColumn(m_now, column);
        if (!newRow && !newColumn)
            return;
        m_chosen = {pointAt(m_now, e.pos)};
        m_chosen.erase(-1);
        GradientMesh::apply(d, l, m_now);
        d->commit("Add Mesh Points");
        sync();
        updateView();
        return;
    }
    m_mode = Choose;
}

void MeshTool::move(const ToolEvent& e)
{
    if (m_mode == None) {
        const Layer* l = current();
        const int h = l ? pointAt(GradientMesh::data(l), e.pos) : -1;
        if (h != m_hover) {
            m_hover = h;
            updateView();
        }
        m_view->viewport()->setCursor(cursor());
        return;
    }
    m_end = e.pos;
    if (m_mode == Points) {
        if (!m_changed && QLineF(m_start, e.pos).length() * m_view->zoom() < 3)
            return;
        Layer* l = doc()->findLayer(m_layer);
        if (!l)
            return;
        m_changed = true;
        m_now = m_old;
        for (int i : m_chosen)
            if (i < int(m_now.points.size()))
                m_now.points[size_t(i)].p += e.pos - m_start;
        GradientMesh::apply(doc(), l, m_now);
    }
    updateView();
}

void MeshTool::release(const ToolEvent& e)
{
    const Mode mode = m_mode;
    m_mode = None;
    Document* d = doc();
    if (mode == Draw) {
        const QRectF r = QRectF(m_start, m_end).normalized() & QRectF(QPointF(), QSizeF(d->size()));
        if (r.width() * m_view->zoom() > 8 && r.height() * m_view->zoom() > 8)
            make(r, false);
        else
            status("Drag over the area that gets a gradient mesh, or choose New Mesh in the options bar.");
    } else if (mode == Points && m_changed) {
        d->commit("Move Mesh Points");
    } else if (mode == Choose) {
        const QRectF r = QRectF(m_start, m_end).normalized();
        if (!(e.modifiers & Qt::ShiftModifier))
            m_chosen.clear();
        if (const Layer* l = current()) {
            const Data n = GradientMesh::data(l);
            for (size_t i = 0; i < n.points.size(); ++i)
                if (r.contains(n.points[i].p))
                    m_chosen.insert(int(i));
        }
        sync();
    }
    updateView();
}

void MeshTool::command(const QString& what)
{
    Document* d = doc();
    if (what == "new") {
        const bool selected = !d->selection().isNull();
        QRectF area(QPointF(), QSizeF(d->size()));
        if (selected) {
            const QImage sel = d->selection();
            int x0 = sel.width(), y0 = sel.height(), x1 = -1, y1 = -1;
            for (int y = 0; y < sel.height(); ++y) {
                const uchar* row = sel.constScanLine(y);
                for (int x = 0; x < sel.width(); ++x)
                    if (row[x]) {
                        x0 = std::min(x0, x);
                        x1 = std::max(x1, x);
                        y0 = std::min(y0, y);
                        y1 = std::max(y1, y);
                    }
            }
            if (x1 >= x0 && y1 >= y0)
                area = QRectF(x0, y0, x1 - x0 + 1, y1 - y0 + 1);
        }
        make(area, selected);
        return;
    }
    Layer* l = current();
    if (!l) {
        status("Choose a gradient mesh layer first, or drag to make one.");
        return;
    }
    if (d->refusesEdit(l))
        return;
    Data n = GradientMesh::data(l);
    for (auto it = m_chosen.begin(); it != m_chosen.end();)
        it = *it >= int(n.points.size()) ? m_chosen.erase(it) : std::next(it);
    if (what == "all") {
        for (size_t i = 0; i < n.points.size(); ++i)
            m_chosen.insert(int(i));
        sync();
        updateView();
        return;
    }
    if (what == "sample") {
        GradientMesh::sample(n, below(l), {m_chosen.begin(), m_chosen.end()});
        GradientMesh::apply(d, l, n);
        d->commit("Mesh Colors From Picture");
        sync();
        updateView();
        return;
    }
    if (m_chosen.empty()) {
        status("Click a point of the mesh first (Shift+click or a drag chooses several).");
        return;
    }
    bool changed = false;
    for (int i : m_chosen) {
        QColor c = n.points[size_t(i)].color, to = c;
        if (what == "color")
            to = QColor(m_settings->meshColor.red(), m_settings->meshColor.green(), m_settings->meshColor.blue(), c.alpha());
        else
            to.setAlpha(int(std::lround(m_settings->meshOpacity * 2.55)));
        changed |= to != c;
        n.points[size_t(i)].color = to;
    }
    if (!changed)
        return;
    GradientMesh::apply(d, l, n);
    d->commit(what == "color" ? "Mesh Color" : "Mesh Opacity");
    updateView();
}

bool MeshTool::key(QKeyEvent* e)
{
    Layer* l = current();
    if (e->key() == Qt::Key_Escape) {
        if (m_mode == Points && m_changed && l)
            GradientMesh::apply(doc(), l, m_old);
        const bool used = m_mode != None || !m_chosen.empty();
        m_mode = None;
        m_chosen.clear();
        updateView();
        return used;
    }
    if ((e->key() == Qt::Key_Delete || e->key() == Qt::Key_Backspace) && l && !m_chosen.empty()) {
        if (doc()->refusesEdit(l))
            return true;
        Data n = GradientMesh::data(l);
        std::set<int, std::greater<int>> rows, columns;
        for (int i : m_chosen) {
            rows.insert(i / (n.columns + 1));
            columns.insert(i % (n.columns + 1));
        }
        bool any = false;
        for (int r : rows)
            any |= GradientMesh::removeRow(n, r);
        for (int c : columns)
            any |= GradientMesh::removeColumn(n, c);
        if (any) {
            m_chosen.clear();
            GradientMesh::apply(doc(), l, n);
            doc()->commit("Remove Mesh Points");
        } else {
            status("The points at the edge of the mesh stay. Choose one inside to remove its lines.");
        }
        updateView();
        return true;
    }
    return false;
}

void MeshTool::deactivate()
{
    m_mode = None;
    m_hover = -1;
    m_clicked.invalidate();
}

QCursor MeshTool::cursor() const
{
    if (m_mode == Points || m_hover >= 0)
        return Qt::PointingHandCursor;
    return current() ? Qt::ArrowCursor : Qt::CrossCursor;
}

void MeshTool::paintOverlay(QPainter& p)
{
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    const QColor blue(0x3d, 0xa5, 0xff);
    if ((m_mode == Draw || m_mode == Choose) && m_start != m_end) {
        const QRectF r = QRectF(m_view->imageToView(m_start), m_view->imageToView(m_end)).normalized();
        p.setPen(QPen(blue, 1.2, m_mode == Choose ? Qt::DashLine : Qt::SolidLine));
        p.setBrush(QColor(61, 165, 255, 25));
        p.drawRect(r);
        if (m_mode == Draw) {
            for (int i = 1; i < m_settings->meshRows; ++i)
                p.drawLine(QPointF(r.left(), r.top() + r.height() * i / m_settings->meshRows), QPointF(r.right(), r.top() + r.height() * i / m_settings->meshRows));
            for (int i = 1; i < m_settings->meshColumns; ++i)
                p.drawLine(QPointF(r.left() + r.width() * i / m_settings->meshColumns, r.top()), QPointF(r.left() + r.width() * i / m_settings->meshColumns, r.bottom()));
        }
    }
    if (const Layer* l = current()) {
        const Data d = m_mode == Points ? m_now : GradientMesh::data(l);
        // From picture to view: three points tell the whole way (also a turned view).
        const QPointF o = m_view->imageToView({0, 0}), x = m_view->imageToView({1000, 0}) - o, y = m_view->imageToView({0, 1000}) - o;
        const QTransform t(x.x() / 1000, x.y() / 1000, y.x() / 1000, y.y() / 1000, o.x(), o.y());
        p.setBrush(Qt::NoBrush);
        for (const QPen& pen : {QPen(QColor(0, 0, 0, 110), 2.6), QPen(QColor(255, 255, 255, 220), 1)}) {
            p.setPen(pen);
            for (int r = 0; r <= d.rows; ++r)
                p.drawPath(t.map(GradientMesh::line(d, true, r)));
            for (int c = 0; c <= d.columns; ++c)
                p.drawPath(t.map(GradientMesh::line(d, false, c)));
        }
        for (size_t i = 0; i < d.points.size(); ++i) {
            const bool chosen = m_chosen.count(int(i)) > 0;
            const double k = chosen ? 6 : int(i) == m_hover ? 5.5 : 4.2;
            QColor c = d.points[i].color;
            c.setAlpha(255);
            p.setPen(QPen(chosen ? blue : QColor(Qt::black), chosen ? 4.4 : 3));
            p.setBrush(c);
            p.drawEllipse(t.map(d.points[i].p), k, k);
            p.setPen(QPen(Qt::white, 1.4));
            p.drawEllipse(t.map(d.points[i].p), k, k);
        }
    }
    p.restore();
}
