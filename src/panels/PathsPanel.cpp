#include "panels/PathsPanel.h"

#include "CanvasView.h"
#include "Document.h"
#include "Layer.h"
#include "ToolSettings.h"
#include "VectorPath.h"
#include "tools/PathTools.h"
#include "tools/Tool.h"

#include <QHBoxLayout>
#include <QInputDialog>
#include <QListWidget>
#include <QPainter>
#include <QToolButton>
#include <QVBoxLayout>

namespace {
QIcon pathThumb(const VectorPath& path, const QSize& docSize)
{
    QPixmap pm(40, 40);
    pm.fill(QColor(0x30, 0x30, 0x30));
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    const QSizeF box = QSizeF(docSize).scaled(36, 36, Qt::KeepAspectRatio);
    const QRectF r((40 - box.width()) / 2, (40 - box.height()) / 2, box.width(), box.height());
    p.fillRect(r, Qt::white);
    QTransform t;
    t.translate(r.left(), r.top());
    t.scale(box.width() / docSize.width(), box.height() / docSize.height());
    p.fillPath(t.map(path.toPainterPath()), QColor(0x40, 0x40, 0x40));
    return QIcon(pm);
}
} // namespace

PathsPanel::PathsPanel(ToolSettings* settings, QWidget* parent)
    : QWidget(parent), m_settings(settings)
{
    m_list = new QListWidget(this);
    m_list->setIconSize(QSize(40, 40));
    m_list->setStyleSheet("QListWidget { background: #262626; border: none; } QListWidget::item { padding: 3px; }");
    auto mk = [this](const QString& text, const QString& tip, void (PathsPanel::*fn)()) {
        auto* b = new QToolButton(this);
        b->setText(text);
        b->setToolTip(tip);
        b->setAutoRaise(true);
        connect(b, &QToolButton::clicked, this, fn);
        return b;
    };
    auto* bottom = new QHBoxLayout;
    bottom->setContentsMargins(4, 2, 4, 2);
    bottom->addStretch();
    bottom->addWidget(mk("●", "Fill path with foreground color", &PathsPanel::fillPath));
    bottom->addWidget(mk("○", "Stroke path with the foreground color (brush size)", &PathsPanel::strokePath));
    bottom->addWidget(mk("⬚", "Load path as a selection", &PathsPanel::loadAsSelection));
    bottom->addWidget(mk("⤳", "Make work path from selection", &PathsPanel::makeWorkPath));
    bottom->addWidget(mk("+", "Create new path", &PathsPanel::newPath));
    bottom->addWidget(mk("🗑", "Delete path", &PathsPanel::deletePath));
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(0);
    lay->addWidget(m_list, 1);
    lay->addLayout(bottom);

    connect(m_list, &QListWidget::currentRowChanged, this, [this](int row) {
        if (m_updating || !m_doc)
            return;
        PathList pl = PathEdit::paths(m_doc);
        if (pl.selected == row)
            return;
        pl.selected = row;
        m_updating = true;
        PathEdit::setPaths(m_doc, pl);
        m_updating = false;
    });
    connect(m_list, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem*) {
        if (!m_doc)
            return;
        PathList pl = PathEdit::paths(m_doc);
        const int row = m_list->currentRow();
        if (row < 0 || row >= int(pl.paths.size()))
            return;
        const bool work = row == pl.work;
        bool ok = false;
        const QString name = QInputDialog::getText(this, work ? "Save Path" : "Rename Path", "Name:", QLineEdit::Normal,
                                                   work ? QString("Path %1").arg(pl.paths.size()) : pl.paths[size_t(row)].name, &ok);
        if (!ok || name.trimmed().isEmpty())
            return;
        pl.paths[size_t(row)].name = name.trimmed();
        if (work)
            pl.work = -1;
        PathEdit::setPaths(m_doc, pl);
        m_doc->commit(work ? "Save Path" : "Rename Path");
    });
}

void PathsPanel::setDocument(Document* doc)
{
    for (const auto& c : m_conns)
        disconnect(c);
    m_conns.clear();
    m_doc = doc;
    if (doc) {
        m_conns << connect(doc, &Document::pathsChanged, this, [this] { if (!m_updating) rebuild(); });
        m_conns << connect(doc, &Document::layersChanged, this, &PathsPanel::rebuild);
        m_conns << connect(doc, &Document::activeLayerChanged, this, &PathsPanel::rebuild);
    }
    rebuild();
}

void PathsPanel::rebuild()
{
    m_updating = true;
    m_list->clear();
    if (m_doc) {
        const PathList& pl = PathEdit::paths(m_doc);
        for (int i = 0; i < int(pl.paths.size()); ++i) {
            auto* it = new QListWidgetItem(pathThumb(pl.paths[size_t(i)].path, m_doc->size()), pl.paths[size_t(i)].name, m_list);
            if (i == pl.work) {
                QFont f = it->font();
                f.setItalic(true);
                it->setFont(f);
                it->setToolTip("The Work Path is temporary: double-click to save it with a name.");
            } else {
                it->setToolTip("Double-click to rename. Click empty space below to hide the path.");
            }
        }
        m_list->setCurrentRow(pl.selected);
        // The active shape layer's path is listed below the saved paths (it lives on the layer).
        if (Layer* l = m_doc->activeLayer(); l && l->shape) {
            auto* it = new QListWidgetItem(pathThumb(Shapes::current(*l).path, m_doc->size()),
                                           l->name + " Shape Path", m_list);
            QFont f = it->font();
            f.setItalic(true);
            it->setFont(f);
            it->setFlags(Qt::ItemIsEnabled);
            it->setBackground(QColor(0x4a, 0x4a, 0x4a));
            it->setToolTip("The path of the selected shape layer. Edit it with the Pen and Direct Selection tools.");
        }
    }
    m_updating = false;
}

void PathsPanel::fillPath()
{
    if (!m_doc)
        return;
    const PathList& pl = PathEdit::paths(m_doc);
    if (pl.selected < 0)
        return;
    auto* view = qobject_cast<CanvasView*>(m_doc->parent());
    Layer* l = view ? ToolUtil::paintableLayer(view, m_doc) : nullptr;
    if (!l)
        return;
    ToolUtil::ensureCoversCanvas(l, m_doc->size());
    Shapes::fillPath(l->image, l->offset, pl.paths[size_t(pl.selected)].path.toPainterPath(), m_settings->foreground);
    m_doc->refresh();
    m_doc->commit("Fill Path");
}

void PathsPanel::strokePath()
{
    if (!m_doc)
        return;
    const PathList& pl = PathEdit::paths(m_doc);
    if (pl.selected < 0)
        return;
    auto* view = qobject_cast<CanvasView*>(m_doc->parent());
    Layer* l = view ? ToolUtil::paintableLayer(view, m_doc) : nullptr;
    if (!l)
        return;
    ToolUtil::ensureCoversCanvas(l, m_doc->size());
    StrokeStyle st;
    st.enabled = true;
    st.color = m_settings->foreground;
    st.width = std::max(1, m_settings->brush.size);
    st.cap = 1;
    st.join = 1;
    // Stroke every sub-path as drawn (open ones stay open).
    const VectorPath& vp = pl.paths[size_t(pl.selected)].path;
    QPainterPath all;
    for (int i = 0; i < int(vp.subs.size()); ++i)
        all.addPath(vp.outline(i));
    Shapes::strokePath(l->image, l->offset, all, st);
    m_doc->refresh();
    m_doc->commit("Stroke Path");
}

void PathsPanel::loadAsSelection()
{
    if (!m_doc)
        return;
    const PathEdit::Target t = PathEdit::current(m_doc);
    if (!t.valid())
        return;
    m_doc->setSelection(Shapes::toSelection(t.path.toPainterPath(), m_doc->size()), "Make Selection");
}

void PathsPanel::makeWorkPath()
{
    if (!m_doc || !m_doc->hasSelection())
        return;
    QPainterPath outline;
    const QImage& sel = m_doc->selection();
    // Trace the selection at 50%: union of pixel squares, then simplify.
    QImage bin(sel.size(), QImage::Format_Mono);
    bin.fill(0);
    for (int y = 0; y < sel.height(); ++y)
        for (int x = 0; x < sel.width(); ++x)
            if (sel.constScanLine(y)[x] >= 128)
                bin.setPixel(x, y, 1);
    QRegion region(QBitmap::fromImage(bin));
    outline.addRegion(region);
    outline = outline.simplified();
    VectorPath vp = VectorPath::fromOutline(outline, 2.0);
    PathList pl = PathEdit::paths(m_doc);
    if (pl.work < 0 || pl.work >= int(pl.paths.size())) {
        pl.paths.push_back({"Work Path", vp});
        pl.work = int(pl.paths.size()) - 1;
    } else {
        pl.paths[size_t(pl.work)].path = vp;
    }
    pl.selected = pl.work;
    PathEdit::setPaths(m_doc, pl);
    m_doc->setSelection(QImage(), "Deselect", false);
    m_doc->commit("Make Work Path");
}

void PathsPanel::newPath()
{
    if (!m_doc)
        return;
    PathList pl = PathEdit::paths(m_doc);
    int n = 1;
    for (const auto& p : pl.paths)
        if (p.name.startsWith("Path "))
            n = std::max(n, p.name.mid(5).toInt() + 1);
    pl.paths.push_back({QString("Path %1").arg(n), VectorPath()});
    pl.selected = int(pl.paths.size()) - 1;
    PathEdit::setPaths(m_doc, pl);
    m_doc->commit("New Path");
}

void PathsPanel::deletePath()
{
    if (!m_doc)
        return;
    PathList pl = PathEdit::paths(m_doc);
    const int row = pl.selected;
    if (row < 0 || row >= int(pl.paths.size()))
        return;
    pl.paths.erase(pl.paths.begin() + row);
    if (pl.work == row)
        pl.work = -1;
    else if (pl.work > row)
        --pl.work;
    pl.selected = -1;
    PathEdit::setPaths(m_doc, pl);
    m_doc->commit("Delete Path");
}
