#include "ContextTaskBar.h"

#include "ai/AiCatalog.h"
#include "ai/AiClient.h"

#include "CanvasView.h"
#include "Document.h"
#include "Layer.h"
#include "tools/Tool.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QApplication>
#include <QMouseEvent>
#include <QPainter>
#include <QSettings>
#include <QTimer>
#include <QToolButton>

namespace {
constexpr int kGripW = 12;
}

bool ContextTaskBar::enabled()
{
    return QSettings().value("ctb/visible", true).toBool();
}

void ContextTaskBar::setEnabled(bool on)
{
    QSettings().setValue("ctb/visible", on);
}

ContextTaskBar::ContextTaskBar(CanvasView* view, std::function<void(const QString&)> run,
                               std::function<void(QMenu*)> fillAdjustments, std::function<bool(const QString&)> checked)
    : QFrame(view), m_view(view), m_run(std::move(run)), m_fillAdjustments(std::move(fillAdjustments)),
      m_checked(std::move(checked))
{
    setObjectName("ContextTaskBar");
    setStyleSheet("QFrame#ContextTaskBar { background: #2b2b2b; border: 1px solid #4a4a4a; border-radius: 6px; }"
                  "QToolButton { color: #e4e4e4; border: none; border-radius: 4px; padding: 4px 8px; }"
                  "QToolButton:hover { background: #454545; }"
                  "QToolButton::menu-indicator { image: none; }");
    m_lay = new QHBoxLayout(this);
    m_lay->setContentsMargins(kGripW + 2, 3, 4, 3);
    m_lay->setSpacing(2);
    m_timer = new QTimer(this);
    m_timer->setInterval(250);
    connect(m_timer, &QTimer::timeout, this, &ContextTaskBar::updateState);
    m_timer->start();
    hide();
    if (view->usesGpu())
        setAttribute(Qt::WA_NativeWindow); // stays above the canvas window drawn by the graphics card
    m_userPlaced = QSettings().value("ctb/pinned", false).toBool();
    if (m_userPlaced)
        move(QSettings().value("ctb/pos").toPoint());
}

int ContextTaskBar::currentMode() const
{
    CanvasView* v = m_view;
    Document* d = v ? v->document() : nullptr;
    if (!d)
        return NoSelection;
    const ToolId tool = v->toolId();
    if (tool == ToolId::Crop)
        return Crop;
    if (tool == ToolId::Gradient)
        return Gradient;
    Layer* l = d->activeLayer();
    if (l && l->text)
        return Type;
    if (l && d->maskEditing() && !l->mask.isNull())
        return Mask;
    return d->hasSelection() ? Selection : NoSelection;
}

void ContextTaskBar::rebuild(int mode)
{
    const bool selection = mode == Selection;
    while (QLayoutItem* it = m_lay->takeAt(0)) {
        delete it->widget();
        delete it;
    }
    auto button = [this](const QString& text, const QString& cmd, const QString& tip) {
        auto* b = new QToolButton(this);
        b->setText(text);
        b->setToolTip(tip);
        b->setFocusPolicy(Qt::NoFocus);
        if (!cmd.isEmpty())
            connect(b, &QToolButton::clicked, this, [this, cmd] { m_run(cmd); });
        m_lay->addWidget(b);
        b->show(); // the bar may already be showing
        return b;
    };
    auto menuButton = [this, &button](const QString& text, const QString& tip) {
        QToolButton* b = button(text == "⋯" ? text : text + "  ▾", QString(), tip);
        b->setPopupMode(QToolButton::InstantPopup);
        auto* m = new QMenu(b);
        b->setMenu(m);
        return m;
    };
    // A menu entry that shows a tick when its command is on.
    auto toggle = [this](QMenu* m, const QString& text, const QString& cmd) {
        QAction* a = m->addAction(text, this, [this, cmd] { m_run(cmd); });
        a->setCheckable(true);
        connect(m, &QMenu::aboutToShow, a, [this, a, cmd] { a->setChecked(m_checked && m_checked(cmd)); });
    };
    if (mode == Crop) {
        QMenu* ratio = menuButton("Ratio", "Keep the crop box to a shape");
        for (const char* r : {"Free", "Original", "1:1", "4:5", "5:7", "2:3", "16:9"})
            toggle(ratio, r, QString("crop/ratio/") + r);
        QMenu* opts = menuButton("Options", "What happens to the cropped area");
        toggle(opts, "Delete cropped pixels", "crop/delete");
        toggle(opts, "Content-aware fill of new areas", "crop/ca");
        button("Cancel", "crop/cancel", "Cancel the crop (Esc)");
        button("Done", "crop/done", "Crop to the box (Enter)");
    } else if (mode == Gradient) {
        QMenu* style = menuButton("Style", "Linear, radial, angle, reflected or diamond");
        const char* names[] = {"Linear", "Radial", "Angle", "Reflected", "Diamond"};
        for (int i = 0; i < 5; ++i)
            toggle(style, names[i], QString("grad/style/%1").arg(i));
        button("Reverse", "grad/reverse", "Swap the ends of the gradient");
        button("Gradients", "panel/Gradients", "Pick a gradient preset (Gradients panel)");
        button("Edit last gradient", "grad/edit", "Show the handles of the last gradient to move its ends or colours");
    } else if (mode == Type) {
        button("Edit text", "type/edit", "Edit the text (Type tool)");
        button("Warp", "type/warp", "Bend the text (Warp Text)");
        button("Character", "panel/Character", "Font, size, spacing (Character panel)");
        button("Paragraph", "panel/Paragraph", "Alignment and indents (Paragraph panel)");
        button("Rasterize", "type/rasterize", "Turn the text into pixels");
    } else if (mode == Mask) {
        button("Invert", "mask/invert", "Swap what the mask shows and hides");
        QMenu* m = menuButton("Mask", "More for this mask");
        m->addAction("Load as Selection", this, [this] { m_run("mask/select"); });
        m->addAction("Select and Mask…", this, [this] { m_run("select/mask"); });
        m->addSeparator();
        toggle(m, "Disable mask", "mask/disable");
        m->addAction("Apply mask", this, [this] { m_run("mask/apply"); });
        m->addAction("Delete mask", this, [this] { m_run("mask/delete"); });
        button("Properties", "panel/Properties", "Density and feather (Properties panel)");
        button("Edit layer", "mask/leave", "Paint on the layer's pixels again instead of the mask");
    } else if (selection) {
        QMenu* mod = menuButton("Modify selection", "Expand, contract, feather, smooth or border the selection");
        mod->addAction("Expand…", this, [this] { m_run("select/expand"); });
        mod->addAction("Contract…", this, [this] { m_run("select/contract"); });
        mod->addAction("Feather…", this, [this] { m_run("select/feather"); });
        mod->addAction("Smooth…", this, [this] { m_run("select/smooth"); });
        mod->addAction("Border…", this, [this] { m_run("select/border"); });
        mod->addSeparator();
        mod->addAction("Select and Mask…", this, [this] { m_run("select/mask"); });
        button("Invert", "select/invert", "Select everything that isn't selected (Shift+Ctrl+I)");
        button("Create mask", "layer/mask", "Hide everything outside the selection with a layer mask");
        button("Fill selection", "edit/fill", "Fill the selection (Shift+F5)");
        if (AiClient::hasTask(AiCatalog::kGenerate))
            button("Generative Fill", "ai/generate", "Fill the selection from a prompt with offline AI (new layer)");
        if (AiClient::hasTask(AiCatalog::kInpaint))
            button("Remove", "ai/remove", "Remove what's selected with offline AI (new layer)");
        button("Content-Aware Fill", "edit/cafill", "Fill the selection with matching surroundings");
        button("Transform", "edit/transform", "Free Transform the selected pixels (Ctrl+T)");
        button("Deselect", "select/none", "Deselect (Ctrl+D)");
    } else {
        if (AiClient::hasTask(AiCatalog::kSubject))
            button("Select subject", "ai/subject", "Select the main subject with offline AI");
        button("Select all", "select/all", "Select the whole canvas (Ctrl+A)");
        button("Color range", "select/colorrange", "Select by colour (Select > Color Range)");
        button("Transform", "edit/transform", "Free Transform the layer (Ctrl+T)");
        QMenu* adj = menuButton("Adjustment", "Add an adjustment layer");
        if (m_fillAdjustments)
            m_fillAdjustments(adj);
        button("Mask", "layer/mask", "Add a layer mask");
    }
    QMenu* more = menuButton("⋯", "Contextual Task Bar options");
    more->addAction("Hide bar", this, [this] {
        setEnabled(false);
        hide();
    });
    QAction* pin = more->addAction("Pin bar position", this, [this](bool on) {
        m_userPlaced = on;
        QSettings().setValue("ctb/pinned", on);
        QSettings().setValue("ctb/pos", pos());
        if (!on)
            place();
    });
    pin->setCheckable(true);
    pin->setChecked(QSettings().value("ctb/pinned", false).toBool());
    more->addAction("Reset bar position", this, [this] {
        m_userPlaced = false;
        QSettings().setValue("ctb/pinned", false);
        place();
    });
    adjustSize();
}

void ContextTaskBar::updateState()
{
    CanvasView* v = m_view;
    Document* d = v ? v->document() : nullptr;
    Tool* t = v ? v->currentTool() : nullptr;
    // The crop box counts as busy, but that is when the crop steps are wanted.
    const bool busy = t && (t->isBusy() || t->capturesKeyboard()) && !(v->toolId() == ToolId::Crop && !t->capturesKeyboard());
    const bool drawing = (QApplication::mouseButtons() & Qt::LeftButton) && !m_dragging && !underMouse();
    if (!d || !enabled() || busy || drawing) {
        if (isVisible() && !(menuOpen()))
            hide();
        return;
    }
    const int mode = currentMode();
    if (mode != m_mode) {
        m_mode = mode;
        rebuild(mode);
    }
    if (!m_dragging)
        place();
    if (!isVisible()) {
        QFrame::show();
        raise();
    }
}

bool ContextTaskBar::menuOpen() const
{
    for (QToolButton* b : findChildren<QToolButton*>())
        if (b->menu() && b->menu()->isVisible())
            return true;
    return false;
}

void ContextTaskBar::paintEvent(QPaintEvent* e)
{
    QFrame::paintEvent(e);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(140, 140, 140));
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 2; ++col)
            p.drawEllipse(QPointF(5 + col * 4, height() / 2.0 - 4 + row * 4), 1.1, 1.1);
}

void ContextTaskBar::place()
{
    CanvasView* v = m_view;
    if (!v)
        return;
    const QRect area = v->viewport()->geometry();
    QPoint at;
    if (m_userPlaced) {
        at = pos();
    } else {
        Document* d = v->document();
        QRect anchor;
        if (d && d->hasSelection()) {
            const QRect b = d->selectionBounds();
            const QPointF bl = v->imageToView(QPointF(b.left(), b.bottom() + 1));
            const QPointF br = v->imageToView(QPointF(b.right() + 1, b.bottom() + 1));
            anchor = QRect(QPoint(int(bl.x()), int(bl.y())), QPoint(int(br.x()), int(br.y()))).translated(area.topLeft());
        } else if (d) {
            const QPointF tl = v->imageToView(QPointF(0, 0));
            const QPointF br = v->imageToView(QPointF(d->width(), d->height()));
            anchor = QRect(QPoint(int(tl.x()), int(tl.y())), QPoint(int(br.x()), int(br.y()))).translated(area.topLeft());
            anchor.setTop(anchor.bottom());
        }
        at = QPoint(anchor.center().x() - width() / 2, anchor.bottom() + 14);
    }
    at.setX(std::clamp(at.x(), area.left() + 6, std::max(area.left() + 6, area.right() - width() - 6)));
    at.setY(std::clamp(at.y(), area.top() + 6, std::max(area.top() + 6, area.bottom() - height() - 6)));
    if (at != pos())
        move(at);
}

void ContextTaskBar::mousePressEvent(QMouseEvent* e)
{
    if (e->button() == Qt::LeftButton && e->position().x() < kGripW + 2) {
        m_dragging = true;
        m_dragStart = e->globalPosition().toPoint();
        m_posStart = pos();
        return;
    }
    QFrame::mousePressEvent(e);
}

void ContextTaskBar::mouseMoveEvent(QMouseEvent* e)
{
    if (m_dragging) {
        move(m_posStart + e->globalPosition().toPoint() - m_dragStart);
        m_userPlaced = true;
        return;
    }
    setCursor(e->position().x() < kGripW + 2 ? Qt::SizeAllCursor : Qt::ArrowCursor);
    QFrame::mouseMoveEvent(e);
}

void ContextTaskBar::mouseReleaseEvent(QMouseEvent* e)
{
    if (m_dragging) {
        m_dragging = false;
        if (QSettings().value("ctb/pinned", false).toBool())
            QSettings().setValue("ctb/pos", pos());
        return;
    }
    QFrame::mouseReleaseEvent(e);
}
