#include "dialogs/SelectAndMaskDialog.h"

#include "Compositor.h"
#include "Document.h"
#include "Layer.h"
#include "Matting.h"
#include "SelectOps.h"
#include "ai/AiCatalog.h"
#include "ai/AiClient.h"
#include "ai/AiEdit.h"
#include "dialogs/MaskCanvas.h"
#include "dialogs/SelectDialogs.h"
#include "tools/MaskBrushTools.h"
#include "tools/Tool.h"
#include "looks/Icons.h"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtConcurrent>

#include <algorithm>
#include <cmath>

SelectAndMaskDialog::SelectAndMaskDialog(Document* doc, QWidget* parent) : QDialog(parent), m_doc(doc)
{
    setWindowTitle("Select and Mask");
    setWindowFlag(Qt::WindowMaximizeButtonHint, true);
    resize(1240, 800);
    m_picture = doc->composite8().convertToFormat(QImage::Format_ARGB32_Premultiplied);
    m_base = doc->selection().convertToFormat(QImage::Format_Grayscale8);
    if (m_base.isNull()) {
        m_base = QImage(doc->size(), QImage::Format_Grayscale8);
        m_base.fill(0);
    }
    m_painted = QImage(doc->size(), QImage::Format_Grayscale8);
    m_painted.fill(0);
    m_edge = m_final = m_base;
    // Brushes that suit the picture.
    const int side = std::max(doc->width(), doc->height());
    m_sizes[0] = std::clamp(side / 40, 10, 300);
    m_sizes[1] = std::clamp(side / 25, 14, 400);
    m_sizes[2] = std::clamp(side / 50, 8, 250);

    m_canvas = new MaskCanvas(this);
    m_canvas->setPicture(m_picture);
    connect(m_canvas, &MaskCanvas::pressed, this, [this](QPointF at, Qt::KeyboardModifiers mods) {
        const bool alt = mods & Qt::AltModifier;
        press(at, alt != (m_mode->currentIndex() == 1));
    });
    connect(m_canvas, &MaskCanvas::dragged, this, &SelectAndMaskDialog::drag);
    connect(m_canvas, &MaskCanvas::released, this, [this] { release(); });
    m_canvas->setPainter([this](QPainter& p) {
        // The Refine Edge stroke shows while it's painted.
        if (!m_down || m_tool != Refine || m_strokeRect.isEmpty())
            return;
        QImage c(m_strokeRect.size(), QImage::Format_ARGB32_Premultiplied);
        for (int y = 0; y < c.height(); ++y) {
            const uchar* s = m_stroke.constScanLine(m_strokeRect.top() + y) + m_strokeRect.left();
            QRgb* o = reinterpret_cast<QRgb*>(c.scanLine(y));
            for (int x = 0; x < c.width(); ++x)
                o[x] = s[x] > 127 ? (m_subtract ? qRgba(110, 30, 30, 110) : qRgba(25, 110, 60, 110)) : 0;
        }
        p.drawImage(QRectF(m_canvas->toWidget(m_strokeRect.topLeft()), m_canvas->toWidget(QPointF(m_strokeRect.right() + 1, m_strokeRect.bottom() + 1))), c);
    });

    // ---- Left: tools
    auto* tools = new QVBoxLayout;
    tools->setSpacing(4);
    const struct { const char* icon; const char* text; const char* tip; } defs[5] = {
        {":/icons/quick-select.svg", "", "Quick Selection (W): paint over what you want, the edge is found for you"},
        {":/icons/refine-edge.svg", "", "Refine Edge (R): paint over hair, fur and other soft edges"},
        {":/icons/brush.svg", "", "Brush (B): paint the selection by hand"},
        {":/icons/hand.svg", "", "Hand (H, or hold Space): move the picture"},
        {":/icons/zoom.svg", "", "Zoom (Z): click to zoom in, Alt-click to zoom out (the wheel works too)"}};
    for (int i = 0; i < 5; ++i) {
        auto* b = new QToolButton(this);
        b->setIcon(Icons::get(defs[i].icon));
        b->setIconSize(QSize(22, 22));
        b->setToolTip(defs[i].tip);
        b->setCheckable(true);
        b->setAutoExclusive(true);
        b->setFixedSize(36, 36);
        b->setStyleSheet("QToolButton:checked { background: #2d5f9a; border-radius: 3px; }");
        tools->addWidget(b);
        m_toolButtons[i] = b;
        connect(b, &QToolButton::clicked, this, [this, i] { setTool(ToolKind(i)); });
    }
    tools->addStretch();

    // ---- Top: tool options
    m_mode = new QComboBox(this);
    m_mode->addItems({"Add", "Subtract"});
    m_mode->setToolTip("Hold Alt to switch while painting");
    connect(m_mode, &QComboBox::currentIndexChanged, this, [this](int i) { m_canvas->setBrushSign(i ? -1 : 1); });
    m_size = new SliderRow("Brush Size:", 1, 1000, m_sizes[0], " px", this);
    m_size->setToolTip("[ and ] change it too");
    connect(m_size, &SliderRow::valueChanged, this, [this](int v) {
        if (m_tool <= Brush) {
            m_sizes[m_tool] = v;
            m_canvas->setBrush(v);
        }
    });
    auto* top = new QHBoxLayout;
    top->addWidget(m_mode);
    top->addWidget(m_size, 1);
    if (AiClient::hasTask(AiCatalog::kSubject)) {
        auto* subject = new QPushButton("Select Subject", this);
        connect(subject, &QPushButton::clicked, this, &SelectAndMaskDialog::selectSubject);
        top->addWidget(subject);
    }
    auto* hair = new QPushButton("Refine Hair", this);
    hair->setToolTip("Finds the soft parts of the outline by itself and works out hair and fur there");
    connect(hair, &QPushButton::clicked, this, &SelectAndMaskDialog::refineHair);
    top->addWidget(hair);
    auto* undo = new QToolButton(this);
    undo->setText("Undo");
    undo->setShortcut(QKeySequence("Ctrl+Z"));
    connect(undo, &QToolButton::clicked, this, [this] {
        if (m_undo.empty() || m_down)
            return;
        m_redo.push_back({m_base, m_painted});
        restore(m_undo.back());
        m_undo.pop_back();
    });
    auto* redo = new QToolButton(this);
    redo->setText("Redo");
    redo->setShortcut(QKeySequence("Shift+Ctrl+Z"));
    connect(redo, &QToolButton::clicked, this, [this] {
        if (m_redo.empty() || m_down)
            return;
        m_undo.push_back({m_base, m_painted});
        restore(m_redo.back());
        m_redo.pop_back();
    });
    top->addWidget(undo);
    top->addWidget(redo);

    // ---- Bottom: zoom
    auto* bottom = new QHBoxLayout;
    auto* zoomLabel = new QLabel(this);
    auto* fit = new QToolButton(this);
    fit->setText("Fit");
    connect(fit, &QToolButton::clicked, m_canvas, &MaskCanvas::fit);
    auto* full = new QToolButton(this);
    full->setText("100%");
    connect(full, &QToolButton::clicked, m_canvas, [this] { m_canvas->setZoom(1); });
    connect(m_canvas, &MaskCanvas::zoomChanged, zoomLabel, [zoomLabel](double z) { zoomLabel->setText(QString("%1%").arg(z * 100, 0, 'f', z < 0.1 ? 1 : 0)); });
    m_status = new QLabel(this);
    m_status->setStyleSheet("color: #9a9a9a;");
    bottom->addWidget(fit);
    bottom->addWidget(full);
    bottom->addWidget(zoomLabel);
    bottom->addStretch();
    bottom->addWidget(m_status);

    // ---- Right: settings
    auto* panel = new QWidget;
    auto* right = new QVBoxLayout(panel);
    auto title = [&](const QString& t) {
        right->addSpacing(8);
        right->addWidget(new QLabel("<b>" + t + "</b>", panel));
    };
    m_view = new QComboBox(this);
    m_view->addItems({"Onion Skin (O)", "Marching Ants (M)", "Overlay (V)", "On Black (A)", "On White (T)", "Black & White (K)", "On Layers (Y)"});
    m_strength = new SliderRow("Strength:", 0, 100, 50, "%", this);
    auto* showEdge = new QCheckBox("Show Edge", this);
    showEdge->setToolTip("Shows only the band where edges are worked out");
    auto* showOriginal = new QCheckBox("Show Original", this);
    right->addWidget(new QLabel("<b>View Mode</b>", panel));
    right->addWidget(m_view);
    right->addWidget(m_strength);
    auto* shows = new QHBoxLayout;
    shows->addWidget(showEdge);
    shows->addWidget(showOriginal);
    right->addLayout(shows);
    title("Edge Detection");
    m_radius = new SliderRow("Radius:", 0, 250, 0, " px", this);
    m_radius->setToolTip("How far around the outline soft edges are looked for");
    m_smart = new QCheckBox("Smart Radius", this);
    m_smart->setToolTip("Keeps crisp parts of the outline crisp and widens only where the edge is soft");
    right->addWidget(m_radius);
    right->addWidget(m_smart);
    title("Global Refinements");
    m_smooth = new SliderRow("Smooth:", 0, 100, 0, "", this);
    m_feather = new SliderRow("Feather:", 0, 250, 0, " px", this);
    m_contrast = new SliderRow("Contrast:", 0, 100, 0, "%", this);
    m_shift = new SliderRow("Shift Edge:", -100, 100, 0, "%", this);
    for (SliderRow* r : {m_smooth, m_feather, m_contrast, m_shift})
        right->addWidget(r);
    auto* row = new QHBoxLayout;
    auto* clear = new QPushButton("Clear Selection", this);
    auto* invert = new QPushButton("Invert", this);
    row->addWidget(clear);
    row->addWidget(invert);
    right->addLayout(row);
    connect(clear, &QPushButton::clicked, this, [this] {
        pushUndo();
        m_base.fill(0);
        m_painted.fill(0);
        changed();
    });
    connect(invert, &QPushButton::clicked, this, [this] {
        pushUndo();
        m_base.invertPixels();
        changed();
    });
    title("Output Settings");
    m_decon = new QCheckBox("Decontaminate Colors", this);
    m_decon->setToolTip("Takes the old background's color out of soft edges (needs a new layer or document)");
    m_deconAmount = new SliderRow("Amount:", 0, 100, 100, "%", this);
    m_deconAmount->setEnabled(false);
    m_output = new QComboBox(this);
    m_output->addItems(Cutout::outputNames());
    right->addWidget(m_decon);
    right->addWidget(m_deconAmount);
    auto* outRow = new QHBoxLayout;
    outRow->addWidget(new QLabel("Output To:", panel));
    outRow->addWidget(m_output, 1);
    right->addLayout(outRow);
    connect(m_decon, &QCheckBox::toggled, this, [this](bool on) {
        m_deconAmount->setEnabled(on);
        // Colours can only change on a copy.
        if (on && m_output->currentIndex() < Cutout::ToNewLayer)
            m_output->setCurrentIndex(Cutout::ToNewLayerWithMask);
    });
    connect(m_output, &QComboBox::currentIndexChanged, this, [this](int i) {
        if (i < Cutout::ToNewLayer)
            m_decon->setChecked(false);
    });
    m_remember = new QCheckBox("Remember Settings", this);
    right->addSpacing(8);
    right->addWidget(m_remember);
    right->addStretch();
    auto* scroll = new QScrollArea(this);
    scroll->setWidget(panel);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &SelectAndMaskDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto* side2 = new QVBoxLayout;
    side2->addWidget(scroll, 1);
    side2->addWidget(buttons);
    auto* sideW = new QWidget(this);
    sideW->setLayout(side2);
    sideW->setFixedWidth(340);

    auto* mid = new QVBoxLayout;
    mid->addLayout(top);
    mid->addWidget(m_canvas, 1);
    mid->addLayout(bottom);
    auto* lay = new QHBoxLayout(this);
    lay->addLayout(tools);
    lay->addLayout(mid, 1);
    lay->addWidget(sideW);

    // ---- Behaviour
    m_timer = new QTimer(this);
    m_timer->setSingleShot(true);
    m_timer->setInterval(60);
    connect(m_timer, &QTimer::timeout, this, &SelectAndMaskDialog::compute);
    m_live = new QTimer(this);
    m_live->setSingleShot(true);
    m_live->setInterval(40);
    connect(m_live, &QTimer::timeout, this, &SelectAndMaskDialog::showLive);
    connect(&m_watch, &QFutureWatcher<Result>::finished, this, &SelectAndMaskDialog::computed);

    connect(m_view, &QComboBox::currentIndexChanged, this, [this](int i) {
        m_canvas->setView(MaskCanvas::View(i));
        m_strength->setEnabled(i == MaskCanvas::Onion || i == MaskCanvas::Overlay || i == MaskCanvas::OnBlack || i == MaskCanvas::OnWhite);
        if (i == MaskCanvas::OnLayers) {
            // The document without the active layer.
            Layer* l = m_doc->activeLayer();
            const bool was = l && l->visible;
            if (l)
                l->visible = false;
            m_canvas->setBackdrop(Compositor::render(*m_doc->root(), m_doc->size()));
            if (l)
                l->visible = was;
        }
    });
    connect(m_strength, &SliderRow::valueChanged, this, [this](int v) { m_canvas->setStrength(v / 100.0); });
    connect(showOriginal, &QCheckBox::toggled, this, [this](bool on) { m_canvas->setMask(on ? m_doc->selection() : m_final); });
    connect(showEdge, &QCheckBox::toggled, this, [this](bool on) {
        if (!on) {
            m_canvas->setMask(m_final);
            return;
        }
        QImage band = m_radius->value() > 0 ? Matting::edgeBand(m_base, m_radius->value()) : QImage();
        if (band.isNull()) {
            band = m_painted;
        } else {
            for (int y = 0; y < band.height(); ++y) {
                uchar* b = band.scanLine(y);
                const uchar* p = m_painted.constScanLine(y);
                for (int x = 0; x < band.width(); ++x)
                    b[x] = std::max(b[x], p[x]);
            }
        }
        m_canvas->setMask(band);
    });
    // Radius and Smooth change where the edge is looked for; the others only polish the result.
    for (SliderRow* r : {m_radius, m_smooth})
        connect(r, &SliderRow::valueChanged, this, [this] { changed(); });
    connect(m_smart, &QCheckBox::toggled, this, [this] { changed(); });
    for (SliderRow* r : {m_feather, m_contrast, m_shift})
        connect(r, &SliderRow::valueChanged, this, [this] { m_timer->start(); });

    QSettings st;
    st.beginGroup("selectAndMask");
    m_view->setCurrentIndex(-1);
    m_view->setCurrentIndex(std::clamp(st.value("view", int(MaskCanvas::Overlay)).toInt(), 0, 5));
    if (st.value("remember", false).toBool()) {
        m_remember->setChecked(true);
        m_radius->setValue(st.value("radius", 0).toInt());
        m_smart->setChecked(st.value("smart", false).toBool());
        m_smooth->setValue(st.value("smooth", 0).toInt());
        m_feather->setValue(st.value("feather", 0).toInt());
        m_contrast->setValue(st.value("contrast", 0).toInt());
        m_shift->setValue(st.value("shift", 0).toInt());
        m_output->setCurrentIndex(st.value("output", 0).toInt());
        m_decon->setChecked(st.value("decontaminate", false).toBool());
        m_deconAmount->setValue(st.value("deconAmount", 100).toInt());
    }
    setTool(doc->hasSelection() ? Refine : Quick);
    m_canvas->setBrushSign(1);
    m_canvas->setMask(m_final);
    changed();
}

SelectAndMaskDialog::~SelectAndMaskDialog()
{
    m_watch.waitForFinished();
}

Cutout::Output SelectAndMaskDialog::output() const { return Cutout::Output(m_output->currentIndex()); }

double SelectAndMaskDialog::decontaminate() const { return m_decon->isChecked() ? m_deconAmount->value() / 100.0 : 0.0; }

void SelectAndMaskDialog::setTool(ToolKind t)
{
    m_tool = t;
    m_toolButtons[t]->setChecked(true);
    m_canvas->setPanMode(t == Hand);
    m_canvas->setZoomMode(t == Zoom);
    m_mode->setEnabled(t <= Brush);
    m_size->setEnabled(t <= Brush);
    if (t <= Brush)
        m_size->setValue(m_sizes[t]);
    m_canvas->setBrush(t <= Brush ? m_sizes[t] : 0);
    m_mode->setItemText(0, t == Refine ? "Find Soft Edges" : "Add");
    m_mode->setItemText(1, t == Refine ? "Restore Edge" : "Subtract");
}

void SelectAndMaskDialog::pushUndo()
{
    m_undo.push_back({m_base, m_painted});
    if (m_undo.size() > 30)
        m_undo.erase(m_undo.begin());
    m_redo.clear();
}

void SelectAndMaskDialog::restore(const Snapshot& s)
{
    m_base = s.base;
    m_painted = s.painted;
    changed();
}

void SelectAndMaskDialog::press(QPointF at, bool subtract)
{
    if (m_tool > Brush)
        return;
    pushUndo();
    m_down = true;
    m_subtract = subtract;
    m_canvas->setBrushSign(subtract ? -1 : 1);
    m_last = at;
    m_strokeRect = QRect();
    if (m_tool == Quick) {
        if (m_edges.isNull())
            m_edges = SelectOps::edgeMap(m_picture);
        m_strokeBefore = m_base;
    }
    if (m_tool != Brush) {
        m_stroke = QImage(m_base.size(), QImage::Format_Grayscale8);
        m_stroke.fill(0);
    }
    dab(at);
}

void SelectAndMaskDialog::dab(QPointF at)
{
    const double size = m_sizes[m_tool];
    if (m_tool == Quick) {
        SelectOps::quickGrow(m_picture, m_edges, m_stroke, at, int(size));
        const int r = int(size * 2.5 + 24); // how far quickGrow reaches
        m_strokeRect |= QRectF(at.x() - r, at.y() - r, 2 * r, 2 * r).toAlignedRect() & m_base.rect();
    } else if (m_tool == Refine) {
        m_strokeRect |= MaskBrush::dab(m_stroke, QPoint(), at, size, 1.0, 1.0, false);
    } else {
        m_strokeRect |= MaskBrush::dab(m_base, QPoint(), at, size, 0.8, 1.0, m_subtract);
        MaskBrush::dab(m_painted, QPoint(), at, size, 1.0, 1.0, true); // what's painted by hand stays as painted
    }
    if (!m_live->isActive())
        m_live->start();
}

void SelectAndMaskDialog::drag(QPointF at)
{
    if (!m_down)
        return;
    const double step = std::max(1.0, m_sizes[m_tool] * (m_tool == Quick ? 0.33 : 0.15));
    const double len = std::hypot(at.x() - m_last.x(), at.y() - m_last.y());
    if (len < step)
        return;
    const QPointF from = m_last;
    for (double t = step; t <= len; t += step)
        dab(from + (at - from) * (t / len));
    m_last = at;
}

void SelectAndMaskDialog::showLive()
{
    if (!m_down)
        return;
    if (m_tool == Refine)
        m_canvas->update();
    else if (m_tool == Brush)
        m_canvas->setMask(m_base);
    else
        m_canvas->setMask(ToolUtil::combineSelection(m_strokeBefore, m_stroke, m_subtract ? SelectionMode::Subtract : SelectionMode::Add));
}

void SelectAndMaskDialog::release()
{
    if (!m_down)
        return;
    m_down = false;
    m_canvas->setBrushSign(m_mode->currentIndex() ? -1 : 1);
    if (m_tool == Quick) {
        m_base = ToolUtil::combineSelection(m_strokeBefore, SelectOps::smooth(m_stroke, 1), m_subtract ? SelectionMode::Subtract : SelectionMode::Add);
    } else if (m_tool == Refine) {
        for (int y = m_strokeRect.top(); y <= m_strokeRect.bottom(); ++y) {
            const uchar* s = m_stroke.constScanLine(y);
            uchar* p = m_painted.scanLine(y);
            for (int x = m_strokeRect.left(); x <= m_strokeRect.right(); ++x)
                if (s[x] > 127)
                    p[x] = m_subtract ? 0 : 255;
        }
    }
    m_stroke = m_strokeBefore = QImage();
    changed(m_strokeRect);
}

void SelectAndMaskDialog::changed(const QRect& area)
{
    if (area.isEmpty())
        m_all = true;
    else
        m_area |= area;
    m_timer->start();
}

void SelectAndMaskDialog::compute()
{
    if (m_watch.isRunning()) {
        m_dirty = true;
        return;
    }
    m_dirty = false;
    const double radius = m_radius->value();
    // A change reaches as far as the edge band and the colours it was worked out from.
    const int reach = int(radius) + 40;
    const QRect all = m_base.rect();
    const QRect area = m_all ? all : m_area.isEmpty() ? QRect() : m_area.adjusted(-reach, -reach, reach, reach) & all;
    m_all = false;
    m_area = QRect();
    const QImage picture = m_picture, base = m_base, painted = m_painted, edge = m_edge;
    const bool smart = m_smart->isChecked();
    const int smooth = m_smooth->value() / 4, contrast = m_contrast->value(), shift = m_shift->value();
    const double feather = m_feather->value();
    m_status->setText("Working…");
    m_watch.setFuture(QtConcurrent::run([=] {
        Result r;
        r.edge = edge;
        if (!area.isEmpty()) {
            const QRect big = area.adjusted(-reach * 2, -reach * 2, reach * 2, reach * 2) & all;
            const QImage b = SelectOps::smooth(base.copy(big), smooth);
            const QImage e = Matting::detectEdges(picture.copy(big), b, radius, smart, painted.copy(big));
            for (int y = area.top(); y <= area.bottom(); ++y)
                std::copy_n(e.constScanLine(y - big.top()) + area.left() - big.left(), area.width(), r.edge.scanLine(y) + area.left());
        }
        r.final = SelectOps::refine(r.edge, 0, feather, contrast, shift);
        return r;
    }));
}

void SelectAndMaskDialog::computed()
{
    const Result r = m_watch.result();
    m_edge = r.edge;
    m_final = r.final;
    if (!m_down)
        m_canvas->setMask(m_final);
    m_status->clear();
    if (m_dirty)
        compute();
}

void SelectAndMaskDialog::selectSubject()
{
    QString why;
    const QImage m = AiEdit::subjectMask(m_doc, this, &why);
    if (m.isNull()) {
        if (why != "Cancelled.")
            QMessageBox::information(this, "Select Subject", why);
        return;
    }
    pushUndo();
    m_base = m.convertToFormat(QImage::Format_Grayscale8);
    m_painted.fill(0);
    changed();
}

void SelectAndMaskDialog::refineHair()
{
    // A generous band with Smart Radius: crisp parts of the outline stay as they are.
    if (!SelectOps::threshold(m_base).isNull() && m_radius->value() < 8)
        m_radius->setValue(std::clamp(int(std::max(m_base.width(), m_base.height()) * 0.02), 12, 120));
    m_smart->setChecked(true);
}

void SelectAndMaskDialog::accept()
{
    // Finish whatever is still being worked out.
    QApplication::setOverrideCursor(Qt::WaitCursor);
    while (m_timer->isActive() || m_watch.isRunning() || m_dirty) {
        if (m_timer->isActive()) {
            m_timer->stop();
            compute();
        }
        m_watch.waitForFinished();
        QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
    }
    QApplication::restoreOverrideCursor();
    QSettings st;
    st.beginGroup("selectAndMask");
    st.setValue("view", m_view->currentIndex());
    st.setValue("remember", m_remember->isChecked());
    if (m_remember->isChecked()) {
        st.setValue("radius", m_radius->value());
        st.setValue("smart", m_smart->isChecked());
        st.setValue("smooth", m_smooth->value());
        st.setValue("feather", m_feather->value());
        st.setValue("contrast", m_contrast->value());
        st.setValue("shift", m_shift->value());
        st.setValue("output", m_output->currentIndex());
        st.setValue("decontaminate", m_decon->isChecked());
        st.setValue("deconAmount", m_deconAmount->value());
    }
    QDialog::accept();
}

void SelectAndMaskDialog::keyPressEvent(QKeyEvent* e)
{
    if (!(e->modifiers() & ~Qt::ShiftModifier)) {
        switch (e->key()) {
        case Qt::Key_W: setTool(Quick); return;
        case Qt::Key_R: setTool(Refine); return;
        case Qt::Key_B: setTool(Brush); return;
        case Qt::Key_H: setTool(Hand); return;
        case Qt::Key_Z: setTool(Zoom); return;
        case Qt::Key_X: m_mode->setCurrentIndex(1 - m_mode->currentIndex()); return;
        case Qt::Key_BracketRight: m_size->setValue(m_size->value() + std::max(1, m_size->value() / 8)); return;
        case Qt::Key_BracketLeft: m_size->setValue(m_size->value() - std::max(1, m_size->value() / 8)); return;
        case Qt::Key_F: m_view->setCurrentIndex((m_view->currentIndex() + 1) % m_view->count()); return;
        case Qt::Key_O: m_view->setCurrentIndex(0); return;
        case Qt::Key_M: m_view->setCurrentIndex(1); return;
        case Qt::Key_V: m_view->setCurrentIndex(2); return;
        case Qt::Key_A: m_view->setCurrentIndex(3); return;
        case Qt::Key_T: m_view->setCurrentIndex(4); return;
        case Qt::Key_K: m_view->setCurrentIndex(5); return;
        case Qt::Key_Y: m_view->setCurrentIndex(6); return;
        default: break;
        }
    } else if (e->modifiers() & Qt::ControlModifier) {
        if (e->key() == Qt::Key_0) {
            m_canvas->fit();
            return;
        }
        if (e->key() == Qt::Key_1) {
            m_canvas->setZoom(1);
            return;
        }
        if (e->key() == Qt::Key_Plus || e->key() == Qt::Key_Equal || e->key() == Qt::Key_Minus) {
            m_canvas->setZoom(m_canvas->zoom() * (e->key() == Qt::Key_Minus ? 1 / 1.5 : 1.5));
            return;
        }
    }
    QDialog::keyPressEvent(e);
}

// ------------------------------------------------------------------ self-checks

void SelectAndMaskDialog::strokeForTest(const QList<QPointF>& points, bool subtract, int size)
{
    if (size > 0)
        m_size->setValue(size);
    if (points.isEmpty())
        return;
    press(points.first(), subtract);
    for (const QPointF& p : points)
        drag(p);
    release();
    waitForTest();
}

void SelectAndMaskDialog::setValuesForTest(double radius, bool smart, int shift)
{
    m_radius->setValue(int(radius));
    m_smart->setChecked(smart);
    m_shift->setValue(shift);
    waitForTest();
}

void SelectAndMaskDialog::waitForTest()
{
    while (m_timer->isActive() || m_watch.isRunning() || m_dirty)
        QApplication::processEvents(QEventLoop::WaitForMoreEvents);
}
