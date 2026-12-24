#include "tools/TextTool.h"
#include <QFileInfo>

#include "CanvasView.h"
#include "Document.h"
#include "Layer.h"
#include "VectorPath.h"
#include "tools/PathTools.h"

#include <QApplication>
#include <QClipboard>
#include <QKeyEvent>
#include <QPainter>
#include <QPainterPath>
#include <QTimer>

#include <algorithm>
#include <cmath>

namespace {
constexpr int kMaxUndo = 200;

bool isWordChar(QChar c) { return c.isLetterOrNumber() || c == '_' || c == '\''; }
} // namespace

TextTool::TextTool(CanvasView* view, ToolSettings* settings) : Tool(view, settings)
{
    m_caretTimer = new QTimer(view);
    m_caretTimer->setInterval(530);
    QObject::connect(m_caretTimer, &QTimer::timeout, view, [this] {
        m_caretOn = !m_caretOn;
        updateView();
    });
}

TextTool::~TextTool()
{
    delete m_caretTimer;
}

// ---------------------------------------------------------------- helpers

Layer* TextTool::layer() const
{
    Document* d = doc();
    return d && m_layerId ? d->findLayer(m_layerId) : nullptr;
}

bool TextTool::isMask() const
{
    return m_settings->typeVariant >= 2;
}

QPointF TextTool::toText(const QPointF& docPos) const
{
    return m_data.transform.inverted().map(docPos);
}

QTransform TextTool::textToView() const
{
    const QPointF o = m_view->imageToView(QPointF(0, 0));
    const double z = m_view->zoom();
    return m_data.transform * QTransform::fromScale(z, z) * QTransform::fromTranslate(o.x(), o.y());
}

TextData TextTool::currentData(const Layer* l)
{
    TextData d = *l->text;
    if (l->offset != d.rasterOffset) {
        const QPoint delta = l->offset - d.rasterOffset;
        d.transform = d.transform * QTransform::fromTranslate(delta.x(), delta.y());
        d.rasterOffset = l->offset;
    }
    return d;
}

namespace {
TextData expanded(const Document* doc, const TextData& data)
{
    TextEngine::DynamicContext ctx;
    ctx.fileName = QFileInfo(doc->filePath()).fileName();
    if (ctx.fileName.isEmpty())
        ctx.fileName = doc->displayName();
    ctx.width = doc->width();
    ctx.height = doc->height();
    ctx.dpi = doc->dpi();
    ctx.page = doc->pageNumber();
    ctx.pages = doc->pageTotal();
    return TextEngine::expandDynamic(data, ctx);
}
} // namespace

TextData TextTool::drawnData(const Document* doc, const Layer* l)
{
    return expanded(doc, currentData(l));
}

void TextTool::renderInto(Document* doc, Layer* l, TextData& data)
{
    const QRect before = l->bounds();
    TextRaster r = TextEngine::rasterize(expanded(doc, data), doc->dpi());
    if (r.image.isNull()) {
        r.image = QImage(1, 1, QImage::Format_ARGB32_Premultiplied);
        r.image.fill(Qt::transparent);
        r.offset = data.transform.map(QPointF(0, 0)).toPoint();
    }
    r.image.setDotsPerMeterX(3780);
    r.image.setDotsPerMeterY(3780);
    l->image = r.image;
    l->offset = r.offset;
    data.rasterOffset = r.offset;
    doc->refresh(before.united(l->bounds()));
}

void TextTool::modifyLayer(Document* doc, Layer* l, const std::function<void(TextData&)>& f, const QString& historyName)
{
    if (!doc || !l || !l->text || doc->refusesEdit(l))
        return;
    TextData d = currentData(l);
    const QString oldName = d.layerName();
    f(d);
    d.normalize();
    renderInto(doc, l, d);
    if (l->name == oldName)
        l->name = d.layerName();
    l->text = std::make_shared<TextData>(d);
    doc->commit(historyName);
}

void TextTool::stateChanged()
{
    emit m_view->typeStateChanged();
}

void TextTool::relayout()
{
    m_layout = std::make_unique<TextLayout>(m_data, doc() ? doc()->dpi() : 72.0);
}

void TextTool::render()
{
    Document* d = doc();
    if (!d)
        return;
    if (m_maskMode) {
        // Type Mask: show the text as a red preview; it becomes a selection on commit.
        const TextRaster r = TextEngine::rasterize(m_data, d->dpi());
        m_maskPreview = r.image;
        m_maskOffset = r.offset;
        if (!m_maskPreview.isNull()) {
            QPainter p(&m_maskPreview);
            p.setCompositionMode(QPainter::CompositionMode_SourceIn);
            p.fillRect(m_maskPreview.rect(), QColor(255, 0, 0, 140));
        }
        updateView();
        return;
    }
    if (Layer* l = layer())
        renderInto(d, l, m_data);
    updateView();
}

void TextTool::edited()
{
    m_changed = true;
    m_data.normalize();
    m_cursor = std::clamp(m_cursor, 0, int(m_data.text.size()));
    m_anchor = std::clamp(m_anchor, 0, int(m_data.text.size()));
    relayout();
    render();
    m_caretOn = true;
    m_caretTimer->start();
    stateChanged();
}

void TextTool::pushUndo(bool typing)
{
    if (typing && m_lastWasTyping && !m_undo.empty())
        return; // typing a word is one undo step
    m_undo.push_back({m_data, m_cursor, m_anchor});
    if (int(m_undo.size()) > kMaxUndo)
        m_undo.erase(m_undo.begin());
    m_redo.clear();
    m_lastWasTyping = typing;
}

// ---------------------------------------------------------------- type on a path

namespace {
// Distance along `path` of its point nearest to `p`; returns the distance to it.
double nearestOnPath(const QPainterPath& path, const QPointF& p, double* along)
{
    const double len = path.length();
    if (len <= 0)
        return 1e18;
    const int n = std::clamp(int(len / 2), 64, 4000);
    double best = 1e18, bestS = 0;
    for (int i = 0; i <= n; ++i) {
        const double s = len * i / n;
        const double d = QLineF(path.pointAtPercent(path.percentAtLength(s)), p).length();
        if (d < best) {
            best = d;
            bestS = s;
        }
    }
    *along = bestS;
    return best;
}
} // namespace

bool TextTool::beginOnPath(const QPointF& docPos)
{
    Document* d = doc();
    const PathEdit::Target t = PathEdit::current(d);
    if (t.path.isEmpty())
        return false;
    const double tol = 6 / std::max(0.01, m_view->zoom());
    for (int i = 0; i < int(t.path.subs.size()); ++i) {
        QPainterPath sub = t.path.outline(i);
        if (t.path.subs[size_t(i)].closed)
            sub.closeSubpath();
        double along = 0;
        if (nearestOnPath(sub, docPos, &along) > tol)
            continue;
        beginNew(QPointF(0, 0), QSizeF());
        m_data.vertical = false;
        m_data.onPath = true;
        m_data.path = sub;
        m_data.pathStart = along;
        m_data.transform = QTransform();
        relayout();
        render();
        status("Type along the path. Ctrl+drag slides the text along it. Type > Flip Type on Path puts it on the other side.");
        return true;
    }
    return false;
}

int TextTool::pathHit(const QPointF& docPos) const
{
    Document* d = doc();
    const PathEdit::Target t = d ? PathEdit::current(d) : PathEdit::Target();
    if (t.path.isEmpty())
        return 0;
    const double tol = 6 / std::max(0.01, m_view->zoom());
    bool closed = false;
    for (int i = 0; i < int(t.path.subs.size()); ++i) {
        const QPainterPath sub = t.path.outline(i);
        closed |= t.path.subs[size_t(i)].closed;
        // Points along the outline, close enough together not to miss it.
        if (!sub.controlPointRect().adjusted(-tol, -tol, tol, tol).contains(docPos))
            continue;
        QPainterPathStroker st;
        st.setWidth(tol * 2);
        if (st.createStroke(sub).contains(docPos))
            return 1;
    }
    return closed && t.path.toPainterPath().contains(docPos) ? 2 : 0;
}

bool TextTool::beginInShape(const QPointF& docPos)
{
    Document* d = doc();
    if (!d || pathHit(docPos) != 2)
        return false;
    VectorPath closed = PathEdit::current(d).path;
    closed.subs.erase(std::remove_if(closed.subs.begin(), closed.subs.end(), [](const SubPath& s) { return !s.closed; }),
                      closed.subs.end());
    if (closed.subs.empty())
        return false;
    closed.subs.front().op = 0;
    const QPainterPath shape = closed.toPainterPath();
    beginNew(QPointF(0, 0), QSizeF());
    m_data.transform = QTransform();
    m_data.setShape(shape);
    relayout();
    render();
    status("Type inside the shape: the lines follow its outline. Drag the box handles to stretch it. "
           "(Shift+click places ordinary text over a shape.)");
    return true;
}

QCursor TextTool::cursor() const
{
    if (m_editing || m_hoverKind == 0 || isMask())
        return Qt::IBeamCursor;
    QCursor& c = m_hoverKind == 2 ? m_shapeCursor : m_pathCursor;
    if (c.shape() != Qt::BitmapCursor) {
        // An I-beam inside a dotted ring (text in a shape) or on a curve (text along a path).
        QPixmap pm(32, 32);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing);
        for (int pass = 0; pass < 2; ++pass) {
            const QColor col = pass ? QColor(Qt::black) : QColor(Qt::white);
            p.setPen(QPen(col, pass ? 1.2 : 3.2));
            p.drawLine(QPointF(16, 9), QPointF(16, 23));
            p.drawLine(QPointF(13, 9), QPointF(19, 9));
            p.drawLine(QPointF(13, 23), QPointF(19, 23));
            if (m_hoverKind == 2) {
                p.setPen(QPen(col, pass ? 1.2 : 3.2, pass ? Qt::DotLine : Qt::SolidLine));
                p.drawEllipse(QPointF(16, 16), 12, 12);
            } else {
                QPainterPath w(QPointF(5, 21));
                w.cubicTo(QPointF(11, 13), QPointF(20, 26), QPointF(27, 17));
                p.drawPath(w);
            }
        }
        p.end();
        c = QCursor(pm, 16, 16);
    }
    return c;
}

void TextTool::selectRange(int from, int to)
{
    if (!m_editing)
        return;
    m_anchor = std::clamp(from, 0, int(m_data.text.size()));
    moveCursor(to, true);
}

// ---------------------------------------------------------------- editing sessions

void TextTool::beginNew(const QPointF& docPos, const QSizeF& box)
{
    Document* d = doc();
    if (!d)
        return;
    m_maskMode = isMask();
    m_data = TextData();
    m_data.typingStyle = m_settings->typeStyle;
    m_data.typingStyle.color = m_settings->foreground;
    m_data.paras = {m_settings->typePara};
    m_data.antiAlias = m_settings->typeAntiAlias;
    m_data.vertical = m_settings->typeVariant == 1 || m_settings->typeVariant == 2;
    m_data.boxText = !box.isEmpty();
    m_data.box = box;
    m_data.transform = QTransform::fromTranslate(docPos.x(), docPos.y());
    m_data.normalize();
    m_isNew = true;
    m_changed = false;
    m_cursor = m_anchor = 0;
    m_undo.clear();
    m_redo.clear();
    m_typingOverride.reset();
    if (!m_maskMode) {
        QImage px(1, 1, QImage::Format_ARGB32_Premultiplied);
        px.fill(Qt::transparent);
        auto l = Layer::createPixelLayer("Type Layer", px, docPos.toPoint());
        l->text = std::make_shared<TextData>(m_data);
        d->insertLayer(l);
        m_layerId = l->id();
        m_autoName = l->name;
    } else {
        m_layerId = 0;
    }
    m_editing = true;
    relayout();
    render();
    m_caretOn = true;
    m_caretTimer->start();
    status(m_maskMode ? "Type the text for the selection. Ctrl+Enter or Esc makes the selection."
                      : "Type your text. Ctrl+Enter or Esc commits, Ctrl+drag moves it.");
    stateChanged();
}

void TextTool::startEditing(Layer* l, int cursorPos)
{
    Document* d = doc();
    if (!d || !l || !l->text || d->refusesEdit(l))
        return;
    if (m_editing)
        commit();
    m_maskMode = false;
    m_data = currentData(l);
    m_layerId = l->id();
    m_autoName = m_data.layerName();
    if (l->name != m_autoName)
        m_autoName.clear(); // renamed by the owner: keep their name
    m_isNew = false;
    m_changed = false;
    m_undo.clear();
    m_redo.clear();
    m_typingOverride.reset();
    relayout();
    m_cursor = m_anchor = cursorPos < 0 ? int(m_data.text.size()) : cursorPos;
    m_editing = true;
    if (d->activeLayer() != l)
        d->setActiveLayer(l);
    m_caretOn = true;
    m_caretTimer->start();
    updateView();
    stateChanged();
}

void TextTool::commit()
{
    if (!m_editing)
        return;
    m_editing = false;
    m_drag = Drag::None;
    m_caretTimer->stop();
    Document* d = doc();
    if (!d)
        return;
    if (m_maskMode) {
        m_maskPreview = QImage();
        if (!m_data.text.isEmpty()) {
            QImage mask = TextEngine::rasterizeMask(m_data, d->dpi(), d->size());
            if (d->hasSelection())
                mask = ToolUtil::combineSelection(d->selection(), mask, m_settings->selectionMode);
            d->setSelection(mask, "Type Mask");
        }
        updateView();
        stateChanged();
        return;
    }
    Layer* l = layer();
    if (!l) {
        stateChanged();
        return;
    }
    if (m_data.text.isEmpty()) {
        if (m_isNew)
            d->revertToCurrentState();
        else
            d->deleteLayer(l);
    } else if (m_changed || m_isNew) {
        l->text = std::make_shared<TextData>(m_data);
        if (!m_autoName.isEmpty() && (l->name == m_autoName || m_isNew))
            l->name = m_data.layerName();
        d->commit(m_isNew ? "Type Tool" : "Edit Type Layer");
    }
    updateView();
    stateChanged();
}

void TextTool::cancel()
{
    if (!m_editing)
        return;
    m_editing = false;
    m_drag = Drag::None;
    m_caretTimer->stop();
    m_maskPreview = QImage();
    if (!m_maskMode && (m_changed || m_isNew) && doc())
        doc()->revertToCurrentState();
    updateView();
    stateChanged();
}

// ---------------------------------------------------------------- styles

CharStyle TextTool::currentCharStyle() const
{
    if (m_typingOverride && !hasSelection())
        return *m_typingOverride;
    const int pos = hasSelection() ? std::min(m_cursor, m_anchor) + 1 : m_cursor;
    return m_data.styleAt(pos);
}

ParaStyle TextTool::currentParaStyle() const
{
    return m_data.para(m_data.paragraphAt(m_cursor));
}

void TextTool::applyChar(CharField f, const QVariant& v)
{
    if (!m_editing)
        return;
    if (hasSelection()) {
        pushUndo(false);
        m_data.applyChar(m_cursor, m_anchor, [f, v](CharStyle& s) { applyCharField(s, f, v); });
        edited();
        return;
    }
    CharStyle s = currentCharStyle();
    applyCharField(s, f, v);
    m_typingOverride = s;
    if (m_data.text.isEmpty()) {
        m_data.typingStyle = s;
        relayout();
        updateView();
    }
    stateChanged();
}

void TextTool::applyPara(ParaField f, const QVariant& v)
{
    if (!m_editing)
        return;
    pushUndo(false);
    m_data.applyPara(m_cursor, m_anchor, [f, v](ParaStyle& s) { applyParaField(s, f, v); });
    edited();
}

void TextTool::modifyData(const std::function<void(TextData&)>& f)
{
    if (!m_editing)
        return;
    pushUndo(false);
    f(m_data);
    edited();
}

// ---------------------------------------------------------------- text changes

void TextTool::deleteSelection()
{
    if (!hasSelection())
        return;
    const int a = std::min(m_cursor, m_anchor), b = std::max(m_cursor, m_anchor);
    m_data.remove(a, b - a);
    m_cursor = m_anchor = a;
}

void TextTool::insertText(const QString& s)
{
    pushUndo(s.size() == 1 && !s[0].isSpace());
    const CharStyle style = m_typingOverride ? *m_typingOverride : currentCharStyle();
    deleteSelection();
    m_data.insert(m_cursor, s, style);
    m_cursor += int(s.size());
    m_anchor = m_cursor;
    m_typingOverride.reset();
    edited();
}

void TextTool::moveCursor(int pos, bool extend)
{
    m_cursor = std::clamp(pos, 0, int(m_data.text.size()));
    if (!extend)
        m_anchor = m_cursor;
    m_typingOverride.reset();
    m_lastWasTyping = false;
    m_caretOn = true;
    m_caretTimer->start();
    updateView();
    stateChanged();
}

int TextTool::wordStart(int pos) const
{
    const QString& t = m_data.text;
    while (pos > 0 && !isWordChar(t[pos - 1]))
        --pos;
    while (pos > 0 && isWordChar(t[pos - 1]))
        --pos;
    return pos;
}

int TextTool::wordEnd(int pos) const
{
    const QString& t = m_data.text;
    while (pos < t.size() && !isWordChar(t[pos]))
        ++pos;
    while (pos < t.size() && isWordChar(t[pos]))
        ++pos;
    return pos;
}

// ---------------------------------------------------------------- mouse

int TextTool::handleAt(const QPointF& docPos) const
{
    if (!m_editing || !m_data.boxText || !m_layout)
        return -1;
    const QRectF f = m_layout->frame();
    const QPointF pts[8] = {f.topLeft(), QPointF(f.center().x(), f.top()), f.topRight(), QPointF(f.right(), f.center().y()),
                            f.bottomRight(), QPointF(f.center().x(), f.bottom()), f.bottomLeft(), QPointF(f.left(), f.center().y())};
    const QPointF v = m_view->imageToView(docPos);
    const QTransform tv = textToView();
    for (int i = 0; i < 8; ++i)
        if (QLineF(tv.map(pts[i]), v).length() <= 6)
            return i;
    return -1;
}

Layer* TextTool::textLayerAt(const QPointF& docPos) const
{
    Document* d = doc();
    if (!d)
        return nullptr;
    Layer* found = nullptr;
    auto test = [&](Layer* l) {
        if (!l->text || !l->visible || (l->isLocked(Layer::LockAll) && l != d->activeLayer()))
            return false; // (new type can be placed on top of locked type)
        const TextData data = currentData(l);
        TextLayout lay(data, d->dpi());
        const QPolygonF poly = data.transform.map(QPolygonF(lay.frame().adjusted(-4, -4, 4, 4)));
        return poly.containsPoint(docPos, Qt::OddEvenFill);
    };
    if (Layer* a = d->activeLayer(); a && test(a))
        return a;
    // Topmost type layer under the click.
    std::function<void(Layer*)> walk = [&](Layer* l) {
        for (int i = int(l->children.size()) - 1; i >= 0 && !found; --i) {
            Layer* c = l->children[size_t(i)].get();
            if (!c->visible)
                continue;
            if (c->isGroup)
                walk(c);
            else if (test(c))
                found = c;
        }
    };
    walk(d->root());
    return found;
}

void TextTool::press(const ToolEvent& e)
{
    if (e.button != Qt::LeftButton || !doc())
        return;
    // Double / triple clicks.
    if (m_clickTimer.isValid() && m_clickTimer.elapsed() < QApplication::doubleClickInterval() &&
        QLineF(m_lastClick, e.pos).length() * m_view->zoom() < 5)
        ++m_clickCount;
    else
        m_clickCount = 1;
    m_clickTimer.start();
    m_lastClick = e.pos;

    if (m_editing && layer() == nullptr && !m_maskMode)
        m_editing = false; // the layer went away (undo, history jump)

    if (m_editing) {
        const int h = handleAt(e.pos);
        if (h >= 0) {
            pushUndo(false);
            m_drag = Drag::Resize;
            m_dragHandle = h;
            m_dragStart = e.pos;
            m_boxBefore = m_data.box;
            m_xfBefore = m_data.transform;
            return;
        }
        const QPointF tp = toText(e.pos);
        if (e.modifiers & Qt::ControlModifier) {
            pushUndo(false);
            m_drag = Drag::Move;
            m_dragStart = e.pos;
            m_xfBefore = m_data.transform;
            return;
        }
        const double margin = 6 / std::max(0.01, m_view->zoom());
        if (m_layout && m_layout->frame().adjusted(-margin, -margin, margin, margin).contains(tp)) {
            const int pos = m_layout->hitTest(tp);
            if (m_clickCount == 2) {
                m_anchor = wordStart(std::min(pos + 1, int(m_data.text.size())));
                m_cursor = wordEnd(m_anchor);
                if (m_cursor < pos) {
                    m_anchor = pos;
                    m_cursor = pos;
                }
            } else if (m_clickCount >= 3) {
                const auto [a, b] = m_data.paragraphRange(m_data.paragraphAt(pos));
                m_anchor = a;
                m_cursor = b;
            } else {
                moveCursor(pos, e.modifiers & Qt::ShiftModifier);
                m_drag = Drag::Select;
                return;
            }
            moveCursor(m_cursor, true);
            return;
        }
        commit(); // clicking outside the text commits it
        return;
    }
    if (!isMask()) {
        if (Layer* l = textLayerAt(e.pos)) {
            if (doc()->refusesEdit(l))
                return;
            const TextData data = currentData(l);
            TextLayout lay(data, doc()->dpi());
            startEditing(l, lay.hitTest(data.transform.inverted().map(e.pos)));
            m_drag = Drag::Select;
            return;
        }
    }
    if (!isMask() && !(e.modifiers & Qt::ShiftModifier) && (beginOnPath(e.pos) || beginInShape(e.pos))) {
        m_hoverKind = 0;
        m_drag = Drag::None;
        return;
    }
    m_drag = Drag::Create;
    m_dragStart = m_dragCur = e.pos;
}

void TextTool::move(const ToolEvent& e)
{
    switch (m_drag) {
    case Drag::None:
        if (!m_editing && !isMask()) {
            const int kind = (e.modifiers & Qt::ShiftModifier) || textLayerAt(e.pos) ? 0 : pathHit(e.pos);
            if (kind != m_hoverKind) {
                m_hoverKind = kind;
                m_view->viewport()->setCursor(cursor());
            }
        }
        return;
    case Drag::Create:
        m_dragCur = e.pos;
        updateView();
        return;
    case Drag::Select:
        if (m_layout) {
            m_cursor = m_layout->hitTest(toText(e.pos));
            m_caretOn = true;
            updateView();
        }
        return;
    case Drag::Move: {
        if (m_data.onPath) {
            // Slide the start point along the path.
            double along = 0;
            nearestOnPath(m_data.transform.map(m_data.path), e.pos, &along);
            const double len = m_data.path.length();
            m_data.pathStart = m_data.pathFlip ? len - along : along;
            m_changed = true;
            relayout();
            render();
            return;
        }
        const QPointF dlt = e.pos - m_dragStart;
        m_data.transform = m_xfBefore * QTransform::fromTranslate(dlt.x(), dlt.y());
        m_changed = true;
        render();
        return;
    }
    case Drag::Resize: {
        const QTransform inv = m_xfBefore.inverted();
        const QPointF d = inv.map(e.pos) - inv.map(m_dragStart);
        QRectF r(QPointF(0, 0), m_boxBefore);
        const int h = m_dragHandle;
        if (h == 0 || h == 6 || h == 7)
            r.setLeft(std::min(r.right() - 4, r.left() + d.x()));
        if (h == 2 || h == 3 || h == 4)
            r.setRight(std::max(r.left() + 4, r.right() + d.x()));
        if (h == 0 || h == 1 || h == 2)
            r.setTop(std::min(r.bottom() - 4, r.top() + d.y()));
        if (h == 4 || h == 5 || h == 6)
            r.setBottom(std::max(r.top() + 4, r.bottom() + d.y()));
        m_data.resizeBox(r.size());
        m_data.transform = QTransform::fromTranslate(r.left(), r.top()) * m_xfBefore;
        edited();
        return;
    }
    }
}

void TextTool::release(const ToolEvent& e)
{
    const Drag drag = m_drag;
    m_drag = Drag::None;
    if (drag == Drag::Create) {
        const QRectF r = QRectF(m_dragStart, e.pos).normalized();
        if (r.width() * m_view->zoom() > 6 && r.height() * m_view->zoom() > 6)
            beginNew(r.topLeft(), r.size());
        else
            beginNew(m_dragStart, QSizeF());
    } else if (drag == Drag::Select) {
        stateChanged();
    } else if (drag == Drag::Move || drag == Drag::Resize) {
        stateChanged();
    }
}

// ---------------------------------------------------------------- keyboard

bool TextTool::key(QKeyEvent* e)
{
    if (!m_editing)
        return false;
    if (!m_maskMode && !layer()) {
        m_editing = false;
        return false;
    }
    const auto mods = e->modifiers();
    const bool ctrl = mods & Qt::ControlModifier, shift = mods & Qt::ShiftModifier, alt = mods & Qt::AltModifier;
    const int k = e->key();
    const int len = int(m_data.text.size());
    const bool vertical = m_data.vertical;

    if (k == Qt::Key_Escape || (k == Qt::Key_Return && ctrl) || k == Qt::Key_Enter) {
        commit();
        return true;
    }
    if (ctrl && !alt && k == Qt::Key_Z) {
        auto& from = shift ? m_redo : m_undo;
        auto& to = shift ? m_undo : m_redo;
        if (!from.empty()) {
            to.push_back({m_data, m_cursor, m_anchor});
            const Snapshot s = from.back();
            from.pop_back();
            m_data = s.data;
            m_cursor = s.cursor;
            m_anchor = s.anchor;
            m_lastWasTyping = false;
            edited();
        }
        return true;
    }
    if (ctrl && !alt && k == Qt::Key_Y) {
        if (!m_redo.empty()) {
            m_undo.push_back({m_data, m_cursor, m_anchor});
            const Snapshot s = m_redo.back();
            m_redo.pop_back();
            m_data = s.data;
            m_cursor = s.cursor;
            m_anchor = s.anchor;
            edited();
        }
        return true;
    }
    if (ctrl && !shift && !alt) {
        switch (k) {
        case Qt::Key_A:
            m_anchor = 0;
            moveCursor(len, true);
            return true;
        case Qt::Key_C:
        case Qt::Key_X:
            if (hasSelection()) {
                const int a = std::min(m_cursor, m_anchor), b = std::max(m_cursor, m_anchor);
                QApplication::clipboard()->setText(m_data.text.mid(a, b - a));
                if (k == Qt::Key_X) {
                    pushUndo(false);
                    deleteSelection();
                    edited();
                }
            }
            return true;
        case Qt::Key_V: {
            QString t = QApplication::clipboard()->text();
            t.replace("\r\n", "\n");
            t.replace('\r', '\n');
            if (!t.isEmpty()) {
                m_lastWasTyping = false;
                insertText(t);
            }
            return true;
        }
        default:
            break;
        }
    }
    // Familiar type shortcuts.
    if (ctrl && shift) {
        const CharStyle cs = currentCharStyle();
        switch (k) {
        case Qt::Key_Greater:
        case Qt::Key_Period:
            applyChar(CharField::Size, cs.size + (alt ? 10 : 2));
            return true;
        case Qt::Key_Less:
        case Qt::Key_Comma:
            applyChar(CharField::Size, std::max(0.5, cs.size - (alt ? 10 : 2)));
            return true;
        case Qt::Key_B: applyChar(CharField::FauxBold, !cs.fauxBold); return true;
        case Qt::Key_I: applyChar(CharField::FauxItalic, !cs.fauxItalic); return true;
        case Qt::Key_K: applyChar(CharField::AllCaps, !cs.allCaps); return true;
        case Qt::Key_H: applyChar(CharField::SmallCaps, !cs.smallCaps); return true;
        case Qt::Key_U: applyChar(CharField::Underline, !cs.underline); return true;
        case Qt::Key_Slash:
        case Qt::Key_Question: applyChar(CharField::Strike, !cs.strike); return true;
        case Qt::Key_Plus:
        case Qt::Key_Equal:
            if (alt)
                applyChar(CharField::Subscript, !cs.subscript);
            else
                applyChar(CharField::Superscript, !cs.superscript);
            return true;
        case Qt::Key_L: applyPara(ParaField::Align, 0); return true;
        case Qt::Key_C: applyPara(ParaField::Align, 1); return true;
        case Qt::Key_R: applyPara(ParaField::Align, 2); return true;
        case Qt::Key_J: applyPara(ParaField::Align, 3); return true;
        case Qt::Key_F: applyPara(ParaField::Align, 6); return true;
        default: break;
        }
    }
    if (alt && !ctrl && (k == Qt::Key_Left || k == Qt::Key_Right) && !vertical) {
        const CharStyle cs = currentCharStyle();
        applyChar(CharField::Tracking, cs.tracking + (k == Qt::Key_Right ? 20 : -20) * (shift ? 5 : 1));
        return true;
    }
    if (alt && (k == Qt::Key_Up || k == Qt::Key_Down)) {
        const CharStyle cs = currentCharStyle();
        if (shift) {
            applyChar(CharField::Baseline, cs.baselineShift + (k == Qt::Key_Up ? 2 : -2));
        } else {
            const double lead = cs.leading > 0 ? cs.leading : cs.size * 1.2;
            applyChar(CharField::Leading, std::max(0.5, lead + (k == Qt::Key_Down ? 2 : -2)));
        }
        return true;
    }

    // Cursor movement.
    auto prev = [&] { return ctrl ? wordStart(m_cursor) : std::max(0, m_cursor - 1); };
    auto next = [&] { return ctrl ? wordEnd(m_cursor) : std::min(len, m_cursor + 1); };
    switch (k) {
    case Qt::Key_Left:
        if (vertical)
            moveCursor(m_layout ? m_layout->moveVertical(m_cursor, 1) : m_cursor, shift);
        else
            moveCursor(!shift && hasSelection() ? std::min(m_cursor, m_anchor) : prev(), shift);
        return true;
    case Qt::Key_Right:
        if (vertical)
            moveCursor(m_layout ? m_layout->moveVertical(m_cursor, -1) : m_cursor, shift);
        else
            moveCursor(!shift && hasSelection() ? std::max(m_cursor, m_anchor) : next(), shift);
        return true;
    case Qt::Key_Up:
        if (vertical)
            moveCursor(prev(), shift);
        else
            moveCursor(m_layout ? m_layout->moveVertical(m_cursor, -1) : m_cursor, shift);
        return true;
    case Qt::Key_Down:
        if (vertical)
            moveCursor(next(), shift);
        else
            moveCursor(m_layout ? m_layout->moveVertical(m_cursor, 1) : m_cursor, shift);
        return true;
    case Qt::Key_Home:
        moveCursor(ctrl || !m_layout ? 0 : m_layout->lineStart(m_cursor), shift);
        return true;
    case Qt::Key_End:
        moveCursor(ctrl || !m_layout ? len : m_layout->lineEnd(m_cursor), shift);
        return true;
    case Qt::Key_Backspace:
        if (hasSelection()) {
            pushUndo(false);
            deleteSelection();
        } else if (m_cursor > 0) {
            pushUndo(false);
            const int from = prev();
            m_data.remove(from, m_cursor - from);
            m_cursor = m_anchor = from;
        }
        edited();
        return true;
    case Qt::Key_Delete:
        if (hasSelection()) {
            pushUndo(false);
            deleteSelection();
        } else if (m_cursor < len) {
            pushUndo(false);
            m_data.remove(m_cursor, next() - m_cursor);
        }
        edited();
        return true;
    case Qt::Key_Return:
        m_lastWasTyping = false;
        insertText("\n");
        return true;
    case Qt::Key_Tab:
        insertText("\t");
        return true;
    default:
        break;
    }
    const QString t = e->text();
    if (!t.isEmpty() && (!ctrl || alt) && t[0].isPrint()) {
        insertText(t);
        return true;
    }
    return true; // swallow everything else while typing
}

// ---------------------------------------------------------------- drawing

void TextTool::paintOverlay(QPainter& p)
{
    p.setRenderHint(QPainter::Antialiasing, false);
    if (m_drag == Drag::Create) {
        const QRectF r(m_view->imageToView(m_dragStart), m_view->imageToView(m_dragCur));
        if (r.normalized().width() > 6 && r.normalized().height() > 6) {
            p.setPen(QPen(Qt::black, 1, Qt::DashLine));
            p.setBrush(Qt::NoBrush);
            p.drawRect(r.normalized());
        }
    }
    if (!m_editing || !m_layout)
        return;
    if (m_maskMode && !m_maskPreview.isNull()) {
        const double z = m_view->zoom();
        const QPointF o = m_view->imageToView(QPointF(m_maskOffset));
        p.save();
        p.setRenderHint(QPainter::SmoothPixmapTransform, z < 1);
        p.drawImage(QRectF(o, QSizeF(m_maskPreview.width() * z, m_maskPreview.height() * z)), m_maskPreview);
        p.restore();
    }
    const QTransform tv = textToView();
    // Frame: a box with handles for paragraph text, a thin outline for point text.
    const QPolygonF frame = tv.map(QPolygonF(m_layout->frame()));
    p.setBrush(Qt::NoBrush);
    if (m_data.onPath) {
        // The path the type runs along.
        p.setRenderHint(QPainter::Antialiasing, true);
        const QPainterPath vp = tv.map(m_data.path);
        p.setPen(QPen(QColor(0, 0, 0, 140), 3));
        p.drawPath(vp);
        p.setPen(QPen(QColor(90, 170, 255), 1));
        p.drawPath(vp);
        p.setRenderHint(QPainter::Antialiasing, false);
    } else if (m_data.boxText) {
        if (m_data.inShape) {
            p.setRenderHint(QPainter::Antialiasing, true);
            const QPainterPath vp = tv.map(m_data.path);
            p.setPen(QPen(QColor(0, 0, 0, 140), 3));
            p.drawPath(vp);
            p.setPen(QPen(QColor(90, 170, 255), 1));
            p.drawPath(vp);
            p.setRenderHint(QPainter::Antialiasing, false);
        }
        p.setPen(QPen(QColor(40, 40, 40), 1));
        p.drawPolygon(frame);
        p.setPen(QPen(QColor(120, 120, 120), 1, Qt::DashLine));
        p.drawPolygon(frame);
        const QRectF f = m_layout->frame();
        const QPointF pts[8] = {f.topLeft(), QPointF(f.center().x(), f.top()), f.topRight(), QPointF(f.right(), f.center().y()),
                                f.bottomRight(), QPointF(f.center().x(), f.bottom()), f.bottomLeft(), QPointF(f.left(), f.center().y())};
        p.setPen(QPen(Qt::black, 1));
        p.setBrush(Qt::white);
        for (const QPointF& pt : pts) {
            const QPointF v = tv.map(pt);
            p.drawRect(QRectF(v.x() - 3.5, v.y() - 3.5, 7, 7));
        }
    } else {
        p.setPen(QPen(QColor(128, 128, 128, 200), 1, Qt::DotLine));
        p.drawPolygon(frame);
    }
    // Selection.
    if (hasSelection()) {
        const QPainterPath sel = tv.map(m_layout->selection(m_cursor, m_anchor));
        p.fillPath(sel, QColor(30, 120, 230, 110));
    }
    // Caret.
    if (m_caretOn && !hasSelection()) {
        const QLineF c = tv.map(m_layout->caret(m_cursor));
        if (!c.isNull()) {
            p.setCompositionMode(QPainter::CompositionMode_Difference);
            p.setPen(QPen(Qt::white, 1.5));
            p.drawLine(c);
            p.setCompositionMode(QPainter::CompositionMode_SourceOver);
        }
    }
}
