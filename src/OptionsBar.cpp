#include "OptionsBar.h"

#include "BrushPicker.h"
#include "ScrubField.h"
#include "ToolSettings.h"

#include <QTimer>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QPushButton>
#include <QSlider>
#include <QSpinBox>
#include <QStackedWidget>
#include <QToolButton>
#include <cmath>

namespace {
QPushButton* smallButton(const QString& text, QWidget* parent)
{
    auto* b = new QPushButton(text, parent);
    b->setFocusPolicy(Qt::NoFocus);
    b->setStyleSheet("padding: 2px 10px;");
    return b;
}

QLabel* hintLabel(const QString& text, QWidget* parent)
{
    auto* l = new QLabel(text, parent);
    l->setStyleSheet("color: #8c8c8c; padding-left: 10px;");
    // Hints take whatever room is left, so a long one never pushes the bar into overflow.
    l->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    l->setMinimumWidth(0);
    l->setToolTip(text);
    l->setProperty("pepHint", true);
    return l;
}

QHBoxLayout* rowLayout(QWidget* w)
{
    auto* lay = new QHBoxLayout(w);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(6);
    return lay;
}
} // namespace

OptionsBar::OptionsBar(ToolSettings* settings, QWidget* parent)
    : QToolBar("Options", parent)
    , m_settings(settings)
{
    setObjectName("OptionsBar");
    setMovable(false);
    setFloatable(false);

    auto* home = new QToolButton(this);
    home->setIcon(QIcon(":/icons/home.svg"));
    home->setIconSize(QSize(20, 20));
    home->setToolTip("Home screen");
    home->setFocusPolicy(Qt::NoFocus);
    home->setAutoRaise(true);
    connect(home, &QToolButton::clicked, this, &OptionsBar::homeRequested);
    addWidget(home);
    addSeparator();

    m_toolIcon = new QLabel(this);
    m_toolIcon->setFixedSize(26, 26);
    m_toolIcon->setAlignment(Qt::AlignCenter);
    addWidget(m_toolIcon);
    addSeparator();

    m_stack = new QStackedWidget(this);
    m_stack->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    addWidget(m_stack);
    setTool(ToolId::Hand);
}

// A compact number field (scrub the label, type, or pop out a slider) bound to an int setting.
static QWidget* intControl(QWidget* parent, const QString& label, int min, int max, const QString& suffix,
                           int* value, bool slider, std::vector<std::function<void()>>& refreshers)
{
    auto* f = new ScrubField(label, min, max, suffix, slider, parent);
    f->setValue(*value);
    QObject::connect(f, &ScrubField::valueChanged, parent, [value](int v) { *value = v; });
    refreshers.push_back([f, value] { f->setValue(*value); });
    return f;
}

// A small on/off icon button bound to a bool setting.
static QToolButton* toggleButton(QWidget* parent, const QString& icon, const QString& tip, bool* value,
                                 std::vector<std::function<void()>>& refreshers)
{
    auto* b = new QToolButton(parent);
    b->setIcon(QIcon(icon));
    b->setIconSize(QSize(18, 18));
    b->setToolTip(tip);
    b->setCheckable(true);
    b->setChecked(*value);
    b->setFocusPolicy(Qt::NoFocus);
    b->setStyleSheet("QToolButton { border: 1px solid transparent; border-radius: 2px; padding: 2px; }"
                     "QToolButton:hover { background: #3a3a3a; }"
                     "QToolButton:checked { background: #1d1d1d; border-color: #5a5a5a; }");
    QObject::connect(b, &QToolButton::toggled, parent, [value](bool on) { *value = on; });
    refreshers.push_back([b, value] { QSignalBlocker bl(b); b->setChecked(*value); });
    return b;
}

static QFrame* vline(QWidget* parent)
{
    auto* f = new QFrame(parent);
    f->setFrameShape(QFrame::VLine);
    f->setStyleSheet("color: #444;");
    f->setFixedHeight(22);
    return f;
}

static QCheckBox* boolControl(QWidget* parent, const QString& label, bool* value,
                              std::vector<std::function<void()>>& refreshers)
{
    auto* c = new QCheckBox(label, parent);
    c->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
    c->setFocusPolicy(Qt::NoFocus);
    c->setChecked(*value);
    QObject::connect(c, &QCheckBox::toggled, parent, [value](bool on) { *value = on; });
    refreshers.push_back([c, value] { QSignalBlocker b(c); c->setChecked(*value); });
    return c;
}

QWidget* OptionsBar::buildZoomPage(bool zoomTool)
{
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);
    auto* actual = smallButton("100%", w);
    auto* fit = smallButton("Fit Screen", w);
    auto* fill = smallButton("Fill Screen", w);
    connect(actual, &QPushButton::clicked, this, &OptionsBar::actualPixelsRequested);
    connect(fit, &QPushButton::clicked, this, &OptionsBar::fitScreenRequested);
    connect(fill, &QPushButton::clicked, this, &OptionsBar::fillScreenRequested);
    lay->addWidget(actual);
    lay->addWidget(fit);
    lay->addWidget(fill);
    lay->addWidget(hintLabel(zoomTool ? "Click to zoom in, Alt+click to zoom out. Ctrl+scroll zooms with any tool."
                                      : "Drag to move around. Hold Space to use the Hand tool at any time.", w));
    lay->addStretch();
    return w;
}

QWidget* OptionsBar::buildEyedropperPage()
{
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);
    lay->addWidget(new QLabel("Sample Size:", w));
    auto* combo = new QComboBox(w);
    combo->setFocusPolicy(Qt::NoFocus);
    combo->addItem("Point Sample", 0);
    combo->addItem("3 by 3 Average", 1);
    combo->addItem("5 by 5 Average", 2);
    combo->addItem("11 by 11 Average", 5);
    combo->addItem("31 by 31 Average", 15);
    connect(combo, &QComboBox::currentIndexChanged, this,
            [this, combo](int) { m_settings->sampleRadius = combo->currentData().toInt(); });
    lay->addWidget(combo);
    lay->addWidget(hintLabel("Click to set the foreground colour, Alt+click for the background colour", w));
    lay->addStretch();
    return w;
}

QWidget* OptionsBar::buildBrushPage(bool eraser)
{
    BrushParams& bp = eraser ? m_settings->eraser : m_settings->brush;
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);
    lay->setSpacing(8);
    auto* picker = new BrushPicker(&bp, w);
    lay->addWidget(picker);
    m_refreshers.push_back([picker] { picker->refresh(); });
    lay->addWidget(vline(w));
    lay->addSpacing(4);
    lay->addWidget(intControl(w, "Opacity:", 1, 100, "%", &bp.opacity, true, m_refreshers));
    lay->addWidget(toggleButton(w, ":/icons/pressure-opacity.svg",
                                "Pen pressure controls opacity (pressing harder makes the paint stronger)",
                                &m_settings->pressureOpacity, m_refreshers));
    lay->addSpacing(6);
    lay->addWidget(intControl(w, "Flow:", 1, 100, "%", &bp.flow, true, m_refreshers));
    lay->addSpacing(6);
    lay->addWidget(toggleButton(w, ":/icons/pressure-size.svg",
                                "Pen pressure controls size (pressing harder makes the brush bigger)",
                                &m_settings->pressureSize, m_refreshers));
    lay->addStretch();
    return w;
}

QWidget* OptionsBar::buildSelectionPage(bool marquee)
{
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);

    // New / Add / Subtract / Intersect
    auto* group = new QButtonGroup(w);
    const char* labels[] = {"New", "Add", "Subtract", "Intersect"};
    const char* tips[] = {"New selection", "Add to selection (or hold Shift)", "Subtract from selection (or hold Alt)",
                          "Intersect with selection (or hold Shift+Alt)"};
    for (int i = 0; i < 4; ++i) {
        auto* b = new QToolButton(w);
        b->setText(labels[i]);
        b->setToolTip(tips[i]);
        b->setCheckable(true);
        b->setFocusPolicy(Qt::NoFocus);
        b->setStyleSheet("QToolButton { padding: 2px 6px; } QToolButton:checked { background: #1d1d1d; border: 1px solid #555; }");
        group->addButton(b, i);
        lay->addWidget(b);
    }
    group->button(int(m_settings->selectionMode))->setChecked(true);
    connect(group, &QButtonGroup::idClicked, this, [this](int id) { m_settings->selectionMode = SelectionMode(id); });
    m_refreshers.push_back([this, group] { group->button(int(m_settings->selectionMode))->setChecked(true); });

    lay->addSpacing(10);
    lay->addWidget(intControl(w, "Feather:", 0, 250, " px", &m_settings->feather, false, m_refreshers));
    lay->addWidget(boolControl(w, "Anti-alias", &m_settings->antiAlias, m_refreshers));

    if (marquee) {
        lay->addSpacing(10);
        lay->addWidget(new QLabel("Shape:", w));
        auto* shape = new QComboBox(w);
        shape->setFocusPolicy(Qt::NoFocus);
        shape->addItems({"Rectangle", "Ellipse", "Single Row", "Single Column"});
        shape->setCurrentIndex(int(m_settings->marqueeShape));
        connect(shape, &QComboBox::currentIndexChanged, this,
                [this](int i) { m_settings->marqueeShape = MarqueeShape(i); });
        m_refreshers.push_back([this, shape] { QSignalBlocker b(shape); shape->setCurrentIndex(int(m_settings->marqueeShape)); });
        lay->addWidget(shape);
        lay->addWidget(hintLabel("Hold Shift while dragging for a square, Alt to draw from the centre", w));
    } else {
        lay->addWidget(hintLabel("Drag around the area to select", w));
    }
    lay->addStretch();
    return w;
}

QWidget* OptionsBar::buildMovePage()
{
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);
    lay->addWidget(hintLabel("Drag to move the selected layer, or the selected pixels if there is a selection. "
                             "Arrow keys nudge by 1 px (Shift: 10 px).", w));
    lay->addStretch();
    return w;
}

QWidget* OptionsBar::buildCropPage()
{
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);
    lay->addWidget(boolControl(w, "Delete Cropped Pixels", &m_settings->cropDeletePixels, m_refreshers));
    auto* commit = smallButton("✓ Crop", w);
    auto* cancel = smallButton("✕ Cancel", w);
    connect(commit, &QPushButton::clicked, this, &OptionsBar::cropCommitRequested);
    connect(cancel, &QPushButton::clicked, this, &OptionsBar::cropCancelRequested);
    lay->addWidget(commit);
    lay->addWidget(cancel);
    lay->addWidget(hintLabel("Drag a box, adjust its edges, then press Enter", w));
    lay->addStretch();
    return w;
}

QWidget* OptionsBar::buildBucketPage()
{
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);
    lay->setSpacing(12);
    lay->addWidget(intControl(w, "Opacity:", 1, 100, "%", &m_settings->fillOpacity, true, m_refreshers));
    lay->addWidget(intControl(w, "Tolerance:", 0, 255, "", &m_settings->tolerance, false, m_refreshers));
    lay->addWidget(boolControl(w, "Contiguous", &m_settings->contiguous, m_refreshers));
    lay->addWidget(boolControl(w, "All Layers", &m_settings->sampleAllLayers, m_refreshers));
    lay->addStretch();
    return w;
}

QWidget* OptionsBar::buildGradientPage()
{
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);
    lay->setSpacing(12);
    auto* shape = new QComboBox(w);
    shape->setFocusPolicy(Qt::NoFocus);
    shape->addItems({"Linear", "Radial"});
    connect(shape, &QComboBox::currentIndexChanged, this, [this](int i) { m_settings->gradientShape = GradientShape(i); });
    lay->addWidget(shape);
    lay->addWidget(intControl(w, "Opacity:", 1, 100, "%", &m_settings->gradientOpacity, true, m_refreshers));
    lay->addWidget(boolControl(w, "Reverse", &m_settings->gradientReverse, m_refreshers));
    lay->addWidget(hintLabel("Drag to draw from the foreground to the background colour. Shift snaps the angle.", w));
    lay->addStretch();
    return w;
}

QWidget* OptionsBar::buildTransformPage()
{
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);
    lay->setSpacing(10);
    const char* labels[5] = {"X:", "Y:", "W:", "H:", "Angle:"};
    const char* suffix[5] = {" px", " px", "%", "%", "°"};
    const int mins[5] = {-100000, -100000, -100000, -100000, -180};
    const int maxs[5] = {100000, 100000, 100000, 100000, 180};
    for (int i = 0; i < 5; ++i) {
        m_tf[i] = new ScrubField(labels[i], mins[i], maxs[i], suffix[i], false, w);
        m_tf[i]->setFieldWidth(i < 2 ? 62 : 52);
        lay->addWidget(m_tf[i]);
        if (i == 1 || i == 3)
            lay->addWidget(vline(w));
        connect(m_tf[i], &ScrubField::valueChanged, this, [this] {
            emit transformValuesEdited(m_tf[0]->value(), m_tf[1]->value(), m_tf[2]->value(), m_tf[3]->value(),
                                       m_tf[4]->value());
        });
    }
    lay->addSpacing(12);
    auto* cancel = smallButton("✕ Cancel", w);
    auto* commit = smallButton("✓ Apply", w);
    cancel->setToolTip("Cancel transform (Esc)");
    commit->setToolTip("Apply transform (Enter)");
    connect(cancel, &QPushButton::clicked, this, &OptionsBar::transformCancelRequested);
    connect(commit, &QPushButton::clicked, this, &OptionsBar::transformCommitRequested);
    lay->addWidget(cancel);
    lay->addWidget(commit);
    lay->addWidget(hintLabel("Drag inside to move, outside to rotate. Shift: free scale. Alt: from the centre. "
                             "Ctrl: distort. Ctrl+Shift: skew. Ctrl+Alt+Shift: perspective.", w));
    lay->addStretch();
    return w;
}

void OptionsBar::setTransformValues(double x, double y, double w, double h, double angle)
{
    if (!m_tf[0])
        return;
    const double v[5] = {x, y, w, h, angle};
    for (int i = 0; i < 5; ++i)
        m_tf[i]->setValue(int(std::lround(v[i])));
}

QWidget* OptionsBar::buildPlaceholderPage(const QString& text)
{
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);
    lay->addWidget(hintLabel(text, w));
    lay->addStretch();
    return w;
}

QWidget* OptionsBar::page(ToolId id)
{
    for (auto& [key, w] : m_pages)
        if (key == int(id))
            return w;
    QWidget* w = nullptr;
    switch (id) {
    case ToolId::Hand: w = buildZoomPage(false); break;
    case ToolId::Zoom: w = buildZoomPage(true); break;
    case ToolId::Eyedropper: w = buildEyedropperPage(); break;
    case ToolId::Brush: w = buildBrushPage(false); break;
    case ToolId::Eraser: w = buildBrushPage(true); break;
    case ToolId::RectMarquee: w = buildSelectionPage(true); break;
    case ToolId::Lasso: w = buildSelectionPage(false); break;
    case ToolId::Move: w = buildMovePage(); break;
    case ToolId::Crop: w = buildCropPage(); break;
    case ToolId::PaintBucket: w = buildBucketPage(); break;
    case ToolId::Gradient: w = buildGradientPage(); break;
    case ToolId::Transform: w = buildTransformPage(); break;
    default: w = buildPlaceholderPage(QString("The %1 is coming in Step 4.").arg(toolInfo(id).name)); break;
    }
    if (auto* box = qobject_cast<QBoxLayout*>(w->layout()))
        for (QLabel* l : w->findChildren<QLabel*>())
            if (l->property("pepHint").toBool())
                box->setStretchFactor(l, 1);
    m_stack->addWidget(w);
    m_pages.push_back({int(id), w});
    return w;
}

void OptionsBar::setTool(ToolId id)
{
    const ToolInfo& info = toolInfo(id);
    m_toolIcon->setPixmap(QIcon(info.iconPath).pixmap(QSize(22, 22), devicePixelRatioF()));
    m_toolIcon->setToolTip(info.name);
    m_stack->setCurrentWidget(page(id));
}

void OptionsBar::setToolIcon(const QString& iconPath, const QString& name)
{
    m_toolIcon->setPixmap(QIcon(iconPath).pixmap(QSize(22, 22), devicePixelRatioF()));
    m_toolIcon->setToolTip(name);
}

void OptionsBar::refresh()
{
    for (auto& f : m_refreshers)
        f();
}
