#include "OptionsBar.h"

#include "ToolSettings.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QPushButton>
#include <QSlider>
#include <QSpinBox>
#include <QStackedWidget>
#include <QToolButton>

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

    m_toolIcon = new QLabel(this);
    m_toolIcon->setFixedSize(26, 26);
    m_toolIcon->setAlignment(Qt::AlignCenter);
    addWidget(m_toolIcon);
    m_toolName = new QLabel(this);
    m_toolName->setStyleSheet("color: #e8e8e8; font-weight: 600; padding-right: 10px;");
    addWidget(m_toolName);
    addSeparator();

    m_stack = new QStackedWidget(this);
    addWidget(m_stack);
    setTool(ToolId::Hand);
}

// A labelled spin box (with optional slider) bound to an int setting.
static QWidget* intControl(QWidget* parent, const QString& label, int min, int max, const QString& suffix,
                           int* value, bool slider, std::vector<std::function<void()>>& refreshers)
{
    auto* w = new QWidget(parent);
    auto* lay = rowLayout(w);
    lay->setSpacing(4);
    lay->setContentsMargins(0, 0, 10, 0);
    // Keep the label, box and slider snug together; never let them spread out.
    w->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
    auto* lbl = new QLabel(label, w);
    lbl->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
    lay->addWidget(lbl);
    auto* spin = new QSpinBox(w);
    spin->setRange(min, max);
    spin->setSuffix(suffix);
    spin->setValue(*value);
    spin->setFixedWidth(suffix.size() > 1 ? 78 : 64);
    lay->addWidget(spin);
    QSlider* sl = nullptr;
    if (slider) {
        sl = new QSlider(Qt::Horizontal, w);
        sl->setRange(min, std::min(max, 1000));
        sl->setFixedWidth(90);
        sl->setFocusPolicy(Qt::NoFocus);
        sl->setValue(*value);
        lay->addWidget(sl);
        QObject::connect(sl, &QSlider::valueChanged, spin, &QSpinBox::setValue);
    }
    QObject::connect(spin, &QSpinBox::valueChanged, w, [value, sl](int v) {
        *value = v;
        if (sl) {
            QSignalBlocker b(sl);
            sl->setValue(v);
        }
    });
    refreshers.push_back([spin, sl, value] {
        QSignalBlocker b(spin);
        spin->setValue(*value);
        if (sl) {
            QSignalBlocker b2(sl);
            sl->setValue(*value);
        }
    });
    return w;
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
    lay->setSpacing(14);
    lay->addWidget(intControl(w, "Size:", 1, 5000, " px", &bp.size, true, m_refreshers));
    lay->addWidget(intControl(w, "Hardness:", 0, 100, "%", &bp.hardness, true, m_refreshers));
    lay->addWidget(intControl(w, "Opacity:", 1, 100, "%", &bp.opacity, true, m_refreshers));
    lay->addWidget(intControl(w, "Flow:", 1, 100, "%", &bp.flow, true, m_refreshers));
    auto* pSize = boolControl(w, "Pressure → size", &m_settings->pressureSize, m_refreshers);
    pSize->setToolTip("With a pen tablet, pressing harder makes the brush bigger");
    lay->addWidget(pSize);
    auto* pOp = boolControl(w, "Pressure → opacity", &m_settings->pressureOpacity, m_refreshers);
    pOp->setToolTip("With a pen tablet, pressing harder makes the paint stronger");
    lay->addWidget(pOp);
    lay->addStretch();
    w->setToolTip("[ and ] change the size. Shift+[ and Shift+] change the hardness. Shift+click draws a straight line.");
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
        shape->addItems({"Rectangle", "Ellipse"});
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
    lay->setSpacing(14);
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
    lay->setSpacing(14);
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
    default: w = buildPlaceholderPage(QString("The %1 is coming in Step 4.").arg(toolInfo(id).name)); break;
    }
    m_stack->addWidget(w);
    m_pages.push_back({int(id), w});
    return w;
}

void OptionsBar::setTool(ToolId id)
{
    const ToolInfo& info = toolInfo(id);
    m_toolIcon->setPixmap(QIcon(info.iconPath).pixmap(QSize(22, 22), devicePixelRatioF()));
    m_toolName->setText(info.name);
    m_stack->setCurrentWidget(page(id));
}

void OptionsBar::refresh()
{
    for (auto& f : m_refreshers)
        f();
}
