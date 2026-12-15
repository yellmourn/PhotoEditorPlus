#include "OptionsBar.h"

#include "BrushPicker.h"
#include "ScrubField.h"
#include "Patterns.h"
#include "tools/PaintTool.h"
#include "ToolSettings.h"
#include "VectorPath.h"

#include <QTimer>
#include <QPainter>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QSlider>
#include <QSpinBox>
#include <QStackedWidget>
#include <QToolButton>
#include <QFontComboBox>
#include <QLineEdit>
#include "panels/TypePanels.h"
#include "dialogs/ColorPickerDialog.h"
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

    // Right end: search and workspace, like the familiar editor's application bar.
    auto iconButton = [this](const QString& icon, const QString& tip) {
        auto* b = new QToolButton(this);
        b->setObjectName("BarIconButton");
        b->setIcon(QIcon(icon));
        b->setIconSize(QSize(18, 18));
        b->setToolTip(tip);
        b->setFocusPolicy(Qt::NoFocus);
        return b;
    };
    QToolButton* search = iconButton(":/icons/search.svg", "Search menu commands, tools and panels (Ctrl+F)");
    connect(search, &QToolButton::clicked, this, &OptionsBar::searchRequested);
    m_workspaceButton = iconButton(":/icons/workspace.svg", "Choose a workspace");
    m_workspaceButton->setPopupMode(QToolButton::InstantPopup);
    addSeparator();
    addWidget(search);
    addWidget(m_workspaceButton);
    setTool(ToolId::Hand);
}

void OptionsBar::setWorkspaceMenu(QMenu* menu)
{
    m_workspaceButton->setMenu(menu);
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

// A labelled drop-down bound to an int setting.
static QWidget* comboControl(QWidget* parent, const QString& label, const QStringList& items, int* value,
                             std::vector<std::function<void()>>& refreshers)
{
    auto* w = new QWidget(parent);
    auto* lay = new QHBoxLayout(w);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(4);
    if (!label.isEmpty())
        lay->addWidget(new QLabel(label, w));
    auto* c = new QComboBox(w);
    c->setFocusPolicy(Qt::NoFocus);
    c->addItems(items);
    c->setCurrentIndex(*value);
    QObject::connect(c, &QComboBox::currentIndexChanged, parent, [value](int i) { *value = i; });
    refreshers.push_back([c, value] { QSignalBlocker b(c); c->setCurrentIndex(*value); });
    lay->addWidget(c);
    return w;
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

QWidget* OptionsBar::buildBrushPage(ToolId id)
{
    BrushParams& bp = PaintTool::paramsFor(m_settings, id);
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);
    lay->setSpacing(8);
    auto* picker = new BrushPicker(&bp, w);
    lay->addWidget(picker);
    m_refreshers.push_back([picker] { picker->refresh(); });
    auto* settingsBtn = new QToolButton(w);
    settingsBtn->setIcon(QIcon(":/icons/brush-settings.svg"));
    settingsBtn->setIconSize(QSize(18, 18));
    settingsBtn->setToolTip("Brush Settings panel (F5)");
    settingsBtn->setAutoRaise(true);
    settingsBtn->setFocusPolicy(Qt::NoFocus);
    connect(settingsBtn, &QToolButton::clicked, this, &OptionsBar::brushSettingsRequested);
    lay->addWidget(settingsBtn);
    lay->addWidget(vline(w));
    lay->addSpacing(4);
    auto opacity = [&](const QString& label) {
        lay->addWidget(intControl(w, label, 1, 100, "%", &bp.opacity, true, m_refreshers));
    };
    auto flow = [&] {
        lay->addSpacing(6);
        lay->addWidget(intControl(w, "Flow:", 1, 100, "%", &bp.flow, true, m_refreshers));
    };
    auto pressureOpacity = [&] {
        lay->addWidget(toggleButton(w, ":/icons/pressure-opacity.svg",
                                    "Pen pressure controls opacity (pressing harder makes the paint stronger)",
                                    &m_settings->pressureOpacity, m_refreshers));
    };
    auto pressureSize = [&] {
        lay->addSpacing(6);
        lay->addWidget(toggleButton(w, ":/icons/pressure-size.svg",
                                    "Pen pressure controls size (pressing harder makes the brush bigger)",
                                    &m_settings->pressureSize, m_refreshers));
    };
    const QStringList sampling{"Continuous", "Once", "Background Swatch"};
    QString hint;
    switch (id) {
    case ToolId::Brush:
    case ToolId::Pencil:
    case ToolId::Eraser:
        opacity("Opacity:");
        pressureOpacity();
        if (id != ToolId::Pencil)
            flow();
        lay->addSpacing(6);
        lay->addWidget(intControl(w, "Smoothing:", 0, 100, "%", &m_settings->dyn.smoothing, true, m_refreshers));
        pressureSize();
        break;
    case ToolId::MixerBrush:
        lay->addWidget(boolControl(w, "Load after each stroke", &m_settings->mixerLoadEach, m_refreshers));
        lay->addWidget(boolControl(w, "Clean", &m_settings->mixerClean, m_refreshers));
        lay->addWidget(intControl(w, "Wet:", 0, 100, "%", &m_settings->mixerWet, true, m_refreshers));
        lay->addWidget(intControl(w, "Load:", 1, 100, "%", &m_settings->mixerLoad, true, m_refreshers));
        lay->addWidget(intControl(w, "Mix:", 0, 100, "%", &m_settings->mixerMix, true, m_refreshers));
        flow();
        pressureSize();
        break;
    case ToolId::ColorReplace:
        lay->addWidget(comboControl(w, "Mode:", {"Hue", "Saturation", "Luminosity", "Color"}, &m_settings->replaceMode,
                                    m_refreshers));
        lay->addWidget(comboControl(w, "Sampling:", sampling, &m_settings->replaceSampling, m_refreshers));
        lay->addWidget(intControl(w, "Tolerance:", 1, 100, "%", &m_settings->replaceTolerance, true, m_refreshers));
        pressureSize();
        break;
    case ToolId::BgEraser:
        lay->addWidget(comboControl(w, "Sampling:", sampling, &m_settings->bgEraseSampling, m_refreshers));
        lay->addWidget(intControl(w, "Tolerance:", 1, 100, "%", &m_settings->bgEraseTolerance, true, m_refreshers));
        lay->addWidget(boolControl(w, "Protect Foreground Color", &m_settings->protectForeground, m_refreshers));
        pressureSize();
        break;
    case ToolId::CloneStamp:
    case ToolId::Heal:
        if (id == ToolId::CloneStamp) {
            opacity("Opacity:");
            pressureOpacity();
            flow();
        }
        lay->addSpacing(6);
        lay->addWidget(boolControl(w, "Aligned", &m_settings->cloneAligned, m_refreshers));
        lay->addWidget(boolControl(w, "Sample All Layers", &m_settings->cloneSampleAll, m_refreshers));
        hint = "Alt-click to set the source, then paint.";
        break;
    case ToolId::PatternStamp: {
        opacity("Opacity:");
        pressureOpacity();
        flow();
        lay->addSpacing(6);
        QStringList names;
        for (const auto& pt : Patterns::all())
            names << pt.name;
        lay->addWidget(comboControl(w, "Pattern:", names, &m_settings->pattern, m_refreshers));
        lay->addWidget(boolControl(w, "Aligned", &m_settings->patternAligned, m_refreshers));
        break;
    }
    case ToolId::SpotHeal:
        lay->addWidget(comboControl(w, "Type:", {"Content-Aware", "Proximity Match"}, &m_settings->spotHealType,
                                    m_refreshers));
        hint = "Paint over a spot or blemish to remove it.";
        break;
    case ToolId::HistoryBrush:
        opacity("Opacity:");
        pressureOpacity();
        flow();
        hint = "Paints back the image as it was in the History source state (set in the History panel).";
        break;
    case ToolId::Blur:
    case ToolId::Sharpen:
        opacity("Strength:");
        pressureOpacity();
        break;
    case ToolId::Smudge:
        opacity("Strength:");
        pressureOpacity();
        lay->addWidget(boolControl(w, "Finger Painting", &m_settings->fingerPainting, m_refreshers));
        break;
    case ToolId::Dodge:
    case ToolId::Burn:
        lay->addWidget(comboControl(w, "Range:", {"Shadows", "Midtones", "Highlights"}, &m_settings->toneRange, m_refreshers));
        opacity("Exposure:");
        pressureOpacity();
        lay->addWidget(boolControl(w, "Protect Tones", &m_settings->protectTones, m_refreshers));
        break;
    case ToolId::Sponge:
        lay->addWidget(comboControl(w, "Mode:", {"Desaturate", "Saturate"}, &m_settings->spongeMode, m_refreshers));
        opacity("Flow:");
        pressureOpacity();
        break;
    default:
        opacity("Opacity:");
        break;
    }
    if (!hint.isEmpty())
        lay->addWidget(hintLabel(hint, w));
    lay->addStretch();
    return w;
}

QWidget* OptionsBar::buildRetouchClickPage(ToolId id)
{
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);
    lay->setSpacing(10);
    if (id == ToolId::MagicEraser) {
        lay->addWidget(intControl(w, "Tolerance:", 0, 255, "", &m_settings->tolerance, false, m_refreshers));
        lay->addWidget(boolControl(w, "Anti-alias", &m_settings->antiAlias, m_refreshers));
        lay->addWidget(boolControl(w, "Contiguous", &m_settings->contiguous, m_refreshers));
        lay->addWidget(boolControl(w, "Sample All Layers", &m_settings->sampleAllLayers, m_refreshers));
        lay->addWidget(intControl(w, "Opacity:", 1, 100, "%", &m_settings->fillOpacity, true, m_refreshers));
        lay->addWidget(hintLabel("Click a colour to erase it (and similar colours) to transparency.", w));
    } else if (id == ToolId::RedEye) {
        lay->addWidget(intControl(w, "Pupil Size:", 1, 100, "%", &m_settings->redEyePupil, true, m_refreshers));
        lay->addWidget(intControl(w, "Darken Amount:", 1, 100, "%", &m_settings->redEyeDarken, true, m_refreshers));
        lay->addWidget(hintLabel("Click the centre of a red eye.", w));
    } else if (id == ToolId::ContentAwareMove) {
        lay->addWidget(comboControl(w, "Mode:", {"Move", "Extend"}, &m_settings->caMoveMode, m_refreshers));
        lay->addWidget(intControl(w, "Structure:", 1, 7, "", &m_settings->caMoveStructure, false, m_refreshers));
        lay->addWidget(intControl(w, "Color:", 0, 10, "", &m_settings->caMoveColor, false, m_refreshers));
        lay->addWidget(hintLabel("Draw around something, then drag it. Move fills the old place to match its surroundings; "
                                 "Extend keeps it and adds a copy.", w));
    } else {
        lay->addWidget(comboControl(w, "Patch:", {"Source", "Destination"}, &m_settings->patchMode, m_refreshers));
        lay->addWidget(hintLabel("Draw around an area, then drag it. Source: fill it from where you drag to. "
                                 "Destination: copy it to where you drag.", w));
    }
    lay->addStretch();
    return w;
}

QWidget* OptionsBar::buildSelectionPage(int kind)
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
    if (kind != 4 && kind != 5)
        lay->addWidget(intControl(w, "Feather:", 0, 250, " px", &m_settings->feather, false, m_refreshers));
    if (kind != 5)
        lay->addWidget(boolControl(w, "Anti-alias", &m_settings->antiAlias, m_refreshers));

    if (kind == 0) {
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
    } else if (kind == 3) {
        lay->addWidget(vline(w));
        lay->addWidget(intControl(w, "Width:", 1, 256, " px", &m_settings->magneticWidth, false, m_refreshers));
        lay->addWidget(intControl(w, "Contrast:", 1, 100, "%", &m_settings->magneticContrast, true, m_refreshers));
        lay->addWidget(intControl(w, "Frequency:", 0, 100, "", &m_settings->magneticFrequency, true, m_refreshers));
    } else if (kind == 4) {
        lay->addWidget(vline(w));
        lay->addWidget(intControl(w, "Tolerance:", 0, 255, "", &m_settings->wandTolerance, false, m_refreshers));
        lay->addWidget(boolControl(w, "Contiguous", &m_settings->wandContiguous, m_refreshers));
        lay->addWidget(boolControl(w, "Sample All Layers", &m_settings->wandSampleAll, m_refreshers));
    } else if (kind == 5) {
        lay->addWidget(vline(w));
        lay->addWidget(intControl(w, "Size:", 1, 2500, " px", &m_settings->quickSelectSize, true, m_refreshers));
        lay->addWidget(boolControl(w, "Sample All Layers", &m_settings->wandSampleAll, m_refreshers));
    }
    lay->addSpacing(10);
    auto* refine = smallButton("Select and Mask…", w);
    refine->setToolTip("Refine the selection edge (Alt+Ctrl+R)");
    connect(refine, &QPushButton::clicked, this, &OptionsBar::selectAndMaskRequested);
    lay->addWidget(refine);
    const char* hints[] = {"Hold Shift while dragging for a square, Alt to draw from the centre",
                           "Drag around the area to select",
                           "Click to add corners. Double-click or click the first point to close. Backspace removes a point.",
                           "Click once, then move along an edge. Double-click or Enter closes. Backspace removes a point.",
                           "Click a colour to select it. Shift adds, Alt subtracts.",
                           "Paint over an area to select it. Alt subtracts. [ and ] change the size."};
    lay->addWidget(hintLabel(hints[kind], w));
    lay->addStretch();
    return w;
}

QWidget* OptionsBar::buildMovePage()
{
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);
    lay->addWidget(boolControl(w, "Auto-Select", &m_settings->moveAutoSelect, m_refreshers));
    w->findChildren<QCheckBox*>().last()->setToolTip("Click picks the top layer under the cursor. "
                                                     "Hold Ctrl to do this just once when Auto-Select is off.");
    auto sep = [w, lay] {
        auto* f = new QFrame(w);
        f->setFrameShape(QFrame::VLine);
        f->setStyleSheet("color: #555;");
        lay->addWidget(f);
    };
    sep();
    // Align / distribute buttons with small drawn icons.
    auto icon = [](int what) {
        QPixmap pm(20, 20);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        const QColor c(0xd8, 0xd8, 0xd8);
        p.setPen(QPen(c, 1));
        const bool vertical = (what % 6) < 3 ? false : true; // edges along x (left..right) or y
        const int k = what % 3;
        if (what < 6) {
            // Two bars lined up against a line.
            if (!vertical) {
                const int x = k == 0 ? 3 : k == 1 ? 10 : 17;
                p.drawLine(x, 2, x, 18);
                p.fillRect(k == 0 ? 4 : k == 1 ? 5 : 7, 4, 10, 4, c);
                p.fillRect(k == 0 ? 4 : k == 1 ? 7 : 11, 12, 6, 4, c);
            } else {
                const int y = k == 0 ? 3 : k == 1 ? 10 : 17;
                p.drawLine(2, y, 18, y);
                p.fillRect(4, k == 0 ? 4 : k == 1 ? 5 : 7, 4, 10, c);
                p.fillRect(12, k == 0 ? 4 : k == 1 ? 7 : 11, 4, 6, c);
            }
        } else if (what < 12) {
            // Three evenly spaced bars with marker lines.
            for (int i = 0; i < 3; ++i) {
                const int o = 2 + i * 7;
                if (!vertical) {
                    p.fillRect(o, 5 + (i % 2) * 2, 3, 8, c);
                    p.drawLine(o + (k == 0 ? 0 : k == 1 ? 1 : 2), 2, o + (k == 0 ? 0 : k == 1 ? 1 : 2), 18);
                } else {
                    p.fillRect(5 + (i % 2) * 2, o, 8, 3, c);
                    p.drawLine(2, o + (k == 0 ? 0 : k == 1 ? 1 : 2), 18, o + (k == 0 ? 0 : k == 1 ? 1 : 2));
                }
            }
        } else {
            const bool h = what == 12;
            for (int i = 0; i < 3; ++i) {
                const int o = 2 + i * 7;
                h ? p.fillRect(o, 5, 3, 10, c) : p.fillRect(5, o, 10, 3, c);
            }
            p.setPen(QPen(QColor(0x5a, 0x9a, 0xe0), 1));
            h ? p.drawLine(5, 10, 16, 10) : p.drawLine(10, 5, 10, 16);
        }
        return QIcon(pm);
    };
    const char* tips[14] = {"Align left edges", "Align horizontal centers", "Align right edges", "Align top edges",
                            "Align vertical centers", "Align bottom edges", "Distribute left edges",
                            "Distribute horizontal centers", "Distribute right edges", "Distribute top edges",
                            "Distribute vertical centers", "Distribute bottom edges", "Distribute horizontal spacing",
                            "Distribute vertical spacing"};
    for (int i = 0; i < 14; ++i) {
        auto* b = new QToolButton(w);
        b->setIcon(icon(i));
        b->setIconSize(QSize(20, 20));
        b->setAutoRaise(true);
        b->setToolTip(QString(tips[i]) + (i < 6 ? " (to the selection, or the canvas for a single layer)" : " (3 or more layers)"));
        connect(b, &QToolButton::clicked, this, [this, i] { emit alignRequested(i); });
        lay->addWidget(b);
        if (i == 5 || i == 11)
            sep();
    }
    sep();
    lay->addWidget(hintLabel("Arrow keys nudge (Shift: 10 px). Ctrl/Shift-click layers in the Layers panel to move several.", w));
    lay->addStretch();
    return w;
}

// Fill / stroke swatch: click to pick a colour. `color` invalid means "foreground colour".
static QToolButton* swatchButton(QWidget* parent, const QString& tip, QColor* color, const QColor* fallback,
                                 std::vector<std::function<void()>>& refreshers, const std::function<void()>& changed)
{
    auto* b = new QToolButton(parent);
    b->setToolTip(tip);
    b->setFixedSize(26, 20);
    b->setFocusPolicy(Qt::NoFocus);
    auto paint = [b, color, fallback] {
        const QColor c = color->isValid() ? *color : *fallback;
        b->setStyleSheet(QString("QToolButton { background: %1; border: 1px solid #777; border-radius: 2px; }").arg(c.name()));
    };
    paint();
    QObject::connect(b, &QToolButton::clicked, parent, [b, color, fallback, paint, changed] {
        const QColor c = ColorPickerDialog::getColor(color->isValid() ? *color : *fallback, b, b->toolTip());
        if (c.isValid()) {
            *color = c;
            paint();
            changed();
        }
    });
    refreshers.push_back(paint);
    return b;
}

QWidget* OptionsBar::buildPenPage(bool shapeTool)
{
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);
    lay->setSpacing(8);
    auto edited = [this] { emit shapeStyleEdited(); };
    lay->addWidget(comboControl(w, "", {"Shape", "Path", "Pixels"}, &m_settings->shapeMode, m_refreshers));
    if (!shapeTool) {
        // The pen can't fill pixels directly.
        auto* combo = w->findChildren<QComboBox*>().last();
        combo->removeItem(2);
        combo->setToolTip("Shape: draw a new shape layer. Path: draw a path (see the Paths panel).");
    } else {
        w->findChildren<QComboBox*>().last()->setToolTip(
            "Shape: a new shape layer. Path: add to the Work Path. Pixels: fill the shape on the current layer.");
    }
    lay->addWidget(new QLabel("Fill:", w));
    auto* fillOn = boolControl(w, "", &m_settings->shapeFillEnabled, m_refreshers);
    fillOn->setToolTip("Fill the shape");
    connect(fillOn, &QCheckBox::toggled, this, edited);
    lay->addWidget(fillOn);
    lay->addWidget(swatchButton(w, "Fill color", &m_settings->shapeFill, &m_settings->foreground, m_refreshers, edited));
    lay->addWidget(new QLabel("Stroke:", w));
    auto* strokeOn = boolControl(w, "", &m_settings->shapeStrokeEnabled, m_refreshers);
    strokeOn->setToolTip("Outline the shape");
    connect(strokeOn, &QCheckBox::toggled, this, edited);
    lay->addWidget(strokeOn);
    static const QColor black(Qt::black);
    lay->addWidget(swatchButton(w, "Stroke color", &m_settings->shapeStroke, &black, m_refreshers, edited));
    auto* sw = intControl(w, "", 0, 500, " px", &m_settings->shapeStrokeWidth, true, m_refreshers);
    sw->setToolTip("Stroke width");
    connect(static_cast<ScrubField*>(sw), &ScrubField::valueChanged, this, edited);
    lay->addWidget(sw);
    auto* align = comboControl(w, "", {"Inside", "Center", "Outside"}, &m_settings->shapeStrokeAlign, m_refreshers);
    align->setToolTip("Where the stroke sits on the edge");
    connect(align->findChild<QComboBox*>(), &QComboBox::currentIndexChanged, this, edited);
    lay->addWidget(align);
    lay->addWidget(vline(w));
    lay->addWidget(comboControl(w, "", {"New Layer / Combine", "Subtract Front Shape", "Intersect Shape Areas",
                                        "Exclude Overlapping"}, &m_settings->pathOp, m_refreshers));
    w->findChildren<QComboBox*>().last()->setToolTip(
        "Path operation for the next shape: the first item makes a new shape layer (or adds to the path); "
        "the others combine with the selected shape layer.");
    if (shapeTool) {
        auto* radius = intControl(w, "Radius:", 0, 2000, " px", &m_settings->shapeRadius, true, m_refreshers);
        auto* sides = intControl(w, "Sides:", 3, 100, "", &m_settings->polygonSides, false, m_refreshers);
        auto* star = intControl(w, "Star:", 1, 100, "%", &m_settings->starRatio, true, m_refreshers);
        star->setToolTip("Star ratio: 100% is a plain polygon, lower values make the points sharper");
        auto* weight = intControl(w, "Weight:", 1, 1000, " px", &m_settings->lineWeight, true, m_refreshers);
        auto* custom = comboControl(w, "Shape:", Shapes::customNames(), &m_settings->customShape, m_refreshers);
        for (QWidget* x : {radius, sides, star, weight, custom})
            lay->addWidget(x);
        m_refreshers.push_back([this, radius, sides, star, weight, custom] {
            const int k = m_settings->shapeKind;
            radius->setVisible(k == 1);
            sides->setVisible(k == 4);
            star->setVisible(k == 4);
            weight->setVisible(k == 5);
            custom->setVisible(k == 6);
        });
        lay->addWidget(hintLabel("Drag to draw. Shift: square / circle / 45°. Alt: from the centre.", w));
    } else {
        lay->addWidget(boolControl(w, "Rubber Band", &m_settings->penRubberBand, m_refreshers));
        lay->addWidget(hintLabel("Click: corner, drag: curve, click the first point to close. Ctrl: move points, "
                                 "Alt: convert point. Enter ends the path.", w));
    }
    lay->addStretch();
    return w;
}

QWidget* OptionsBar::buildPathSelectPage()
{
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);
    lay->setSpacing(8);
    auto* combine = smallButton("Combine Shapes", w);
    combine->setToolTip("Merge the overlapping parts of the selected shape or path into one outline");
    connect(combine, &QPushButton::clicked, this, [this] { emit pathOperationRequested(0); });
    lay->addWidget(combine);
    lay->addWidget(hintLabel("Path Selection: click a path or shape to select it, drag to move, Alt+drag to copy, "
                             "Delete removes it. Direct Selection: drag anchor points and handles; drag empty space "
                             "to select several points.", w));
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
    m_tfBox = new QWidget(w);
    auto* tfLay = rowLayout(m_tfBox);
    tfLay->setSpacing(10);
    const char* labels[5] = {"X:", "Y:", "W:", "H:", "Angle:"};
    const char* suffix[5] = {" px", " px", "%", "%", "°"};
    const int mins[5] = {-100000, -100000, -100000, -100000, -180};
    const int maxs[5] = {100000, 100000, 100000, 100000, 180};
    for (int i = 0; i < 5; ++i) {
        m_tf[i] = new ScrubField(labels[i], mins[i], maxs[i], suffix[i], false, m_tfBox);
        m_tf[i]->setFieldWidth(i < 2 ? 62 : 52);
        tfLay->addWidget(m_tf[i]);
        if (i == 1 || i == 3)
            tfLay->addWidget(vline(m_tfBox));
        connect(m_tf[i], &ScrubField::valueChanged, this, [this] {
            emit transformValuesEdited(m_tf[0]->value(), m_tf[1]->value(), m_tf[2]->value(), m_tf[3]->value(),
                                       m_tf[4]->value());
        });
    }
    lay->addWidget(m_tfBox);

    // Warp controls (shown while warping).
    m_warpBox = new QWidget(w);
    auto* wl = rowLayout(m_warpBox);
    wl->setSpacing(8);
    wl->addWidget(new QLabel("Warp:", m_warpBox));
    m_warpStyle = new QComboBox(m_warpBox);
    QStringList styles = warpStyleNames();
    styles[0] = "Custom";
    m_warpStyle->addItems(styles);
    m_warpStyle->setToolTip("A ready-made warp shape. Dragging the grid makes it Custom.");
    wl->addWidget(m_warpStyle);
    m_warpVertical = new QToolButton(m_warpBox);
    m_warpVertical->setText("⇅");
    m_warpVertical->setCheckable(true);
    m_warpVertical->setToolTip("Bend along the vertical direction");
    wl->addWidget(m_warpVertical);
    const char* wlabels[3] = {"Bend:", "H:", "V:"};
    for (int i = 0; i < 3; ++i) {
        m_warpField[i] = new ScrubField(wlabels[i], -100, 100, "%", false, m_warpBox);
        m_warpField[i]->setFieldWidth(44);
        wl->addWidget(m_warpField[i]);
        connect(m_warpField[i], &ScrubField::valueChanged, this, [this] { emitWarpPreset(); });
    }
    connect(m_warpStyle, &QComboBox::currentIndexChanged, this, [this](int i) {
        if (m_warpUpdating)
            return;
        // A style picked after a custom warp starts with a visible bend.
        m_warpUpdating = true;
        for (auto* f : m_warpField)
            f->setEnabled(i != 0);
        m_warpVertical->setEnabled(i != 0);
        if (i != 0 && m_warpField[0]->value() == 0)
            m_warpField[0]->setValue(50);
        m_warpUpdating = false;
        emitWarpPreset();
    });
    connect(m_warpVertical, &QToolButton::toggled, this, [this] { emitWarpPreset(); });
    lay->addWidget(m_warpBox);
    m_warpBox->hide();

    m_warpButton = new QToolButton(w);
    m_warpButton->setText("Warp");
    m_warpButton->setCheckable(true);
    m_warpButton->setToolTip("Switch between free transform and warp");
    connect(m_warpButton, &QToolButton::toggled, this, [this](bool on) {
        if (!m_warpUpdating)
            emit warpToggled(on);
    });
    lay->addWidget(m_warpButton);

    lay->addSpacing(12);
    auto* cancel = smallButton("✕ Cancel", w);
    auto* commit = smallButton("✓ Apply", w);
    cancel->setToolTip("Cancel transform (Esc)");
    commit->setToolTip("Apply transform (Enter)");
    connect(cancel, &QPushButton::clicked, this, &OptionsBar::transformCancelRequested);
    connect(commit, &QPushButton::clicked, this, &OptionsBar::transformCommitRequested);
    lay->addWidget(cancel);
    lay->addWidget(commit);
    m_tfHint = hintLabel("Drag inside to move, outside to rotate. Shift: free scale. Alt: from the centre. "
                         "Ctrl: distort. Ctrl+Shift: skew. Ctrl+Alt+Shift: perspective.", w);
    lay->addWidget(m_tfHint);
    lay->addStretch();
    return w;
}

QWidget* OptionsBar::buildPuppetPage()
{
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);
    lay->setSpacing(10);
    auto changed = [this] { emit puppetRequested(0); };
    QWidget* mode = comboControl(w, "Mode:", {"Rigid", "Normal", "Distort"}, &m_settings->puppetMode, m_refreshers);
    QWidget* density = comboControl(w, "Density:", {"Fewer Points", "Normal", "More Points"}, &m_settings->puppetDensity, m_refreshers);
    for (QWidget* c : {mode, density})
        connect(c->findChild<QComboBox*>(), &QComboBox::currentIndexChanged, this, changed);
    auto* exp = new ScrubField("Expansion:", -50, 100, " px", false, w);
    exp->setValue(m_settings->puppetExpansion);
    connect(exp, &ScrubField::valueChanged, this, [this, changed](int v) {
        m_settings->puppetExpansion = v;
        changed();
    });
    m_refreshers.push_back([this, exp] { QSignalBlocker b(exp); exp->setValue(m_settings->puppetExpansion); });
    QCheckBox* mesh = boolControl(w, "Show Mesh", &m_settings->puppetShowMesh, m_refreshers);
    connect(mesh, &QCheckBox::toggled, this, changed);
    lay->addWidget(mode);
    lay->addWidget(density);
    lay->addWidget(exp);
    lay->addWidget(mesh);
    lay->addWidget(vline(w));
    auto* clear = smallButton("Remove All Pins", w);
    connect(clear, &QPushButton::clicked, this, [this] { emit puppetRequested(1); });
    lay->addWidget(clear);
    lay->addSpacing(12);
    auto* cancel = smallButton("✕ Cancel", w);
    auto* commit = smallButton("✓ Apply", w);
    cancel->setToolTip("Cancel Puppet Warp (Esc)");
    commit->setToolTip("Apply Puppet Warp (Enter)");
    connect(cancel, &QPushButton::clicked, this, [this] { emit puppetRequested(2); });
    connect(commit, &QPushButton::clicked, this, [this] { emit puppetRequested(3); });
    lay->addWidget(cancel);
    lay->addWidget(commit);
    lay->addWidget(hintLabel("Click to add a pin, drag a pin to bend. Alt+click or Delete removes a pin.", w));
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

void OptionsBar::emitWarpPreset()
{
    if (m_warpUpdating)
        return;
    TextWarp tw;
    tw.style = WarpStyle(m_warpStyle->currentIndex());
    tw.vertical = m_warpVertical->isChecked();
    tw.bend = m_warpField[0]->value();
    tw.hDistort = m_warpField[1]->value();
    tw.vDistort = m_warpField[2]->value();
    emit warpPresetEdited(tw);
}

void OptionsBar::setWarpState(bool warping, const TextWarp& preset)
{
    if (!m_warpBox)
        return;
    m_warpUpdating = true;
    m_warpButton->setChecked(warping);
    m_warpBox->setVisible(warping);
    m_tfBox->setVisible(!warping);
    m_tfHint->setText(warping ? "Drag the grid, its points or the blue handles to bend. Shift keeps the drag straight."
                              : "Drag inside to move, outside to rotate. Shift: free scale. Alt: from the centre. "
                                "Ctrl: distort. Ctrl+Shift: skew. Ctrl+Alt+Shift: perspective.");
    if (warping) {
        m_warpStyle->setCurrentIndex(int(preset.style));
        m_warpVertical->setChecked(preset.vertical);
        const bool custom = preset.style == WarpStyle::None;
        m_warpField[0]->setValue(custom ? 0 : preset.bend);
        m_warpField[1]->setValue(preset.hDistort);
        m_warpField[2]->setValue(preset.vDistort);
        for (auto* f : m_warpField)
            f->setEnabled(!custom);
        m_warpVertical->setEnabled(!custom);
    }
    m_warpUpdating = false;
}

QWidget* OptionsBar::buildPlaceholderPage(const QString& text)
{
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);
    lay->addWidget(hintLabel(text, w));
    lay->addStretch();
    return w;
}

QWidget* OptionsBar::buildTypePage()
{
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);
    auto iconButton = [w](const QString& icon, const QString& tip) {
        auto* b = new QToolButton(w);
        b->setIcon(QIcon(icon));
        b->setIconSize(QSize(18, 18));
        b->setToolTip(tip);
        b->setFocusPolicy(Qt::NoFocus);
        b->setAutoRaise(true);
        return b;
    };
    auto* orient = iconButton(":/icons/type-orientation.svg", "Toggle text orientation");
    connect(orient, &QToolButton::clicked, this, &OptionsBar::typeOrientationToggled);
    lay->addWidget(orient);
    m_type.family = new QFontComboBox(w);
    m_type.family->setMaximumWidth(190);
    m_type.family->setFocusPolicy(Qt::ClickFocus);
    m_type.style = new QComboBox(w);
    m_type.style->setMinimumWidth(90);
    m_type.style->setFocusPolicy(Qt::ClickFocus);
    m_type.size = TypeUi::makeSizeCombo(w);
    m_type.size->setFocusPolicy(Qt::ClickFocus);
    m_type.size->setToolTip("Font size");
    lay->addWidget(m_type.family);
    lay->addWidget(m_type.style);
    lay->addWidget(m_type.size);
    lay->addWidget(vline(w));
    auto* aaLabel = new QLabel("aa", w);
    aaLabel->setStyleSheet("color: #a8a8a8; font-style: italic;");
    aaLabel->setToolTip("Anti-aliasing");
    m_type.aa = new QComboBox(w);
    m_type.aa->addItems(TypeUi::antiAliasNames());
    m_type.aa->setFocusPolicy(Qt::ClickFocus);
    lay->addWidget(aaLabel);
    lay->addWidget(m_type.aa);
    lay->addWidget(vline(w));
    const char* alignIcons[3] = {":/icons/text-align-left.svg", ":/icons/text-align-center.svg", ":/icons/text-align-right.svg"};
    const char* alignTips[3] = {"Left align text", "Center text", "Right align text"};
    for (int i = 0; i < 3; ++i) {
        auto* b = iconButton(alignIcons[i], alignTips[i]);
        b->setCheckable(true);
        b->setAutoRaise(false);
        b->setStyleSheet("QToolButton { border: 1px solid transparent; border-radius: 2px; padding: 2px; }"
                         "QToolButton:hover { background: #3a3a3a; }"
                         "QToolButton:checked { background: #1d1d1d; border-color: #5a5a5a; }");
        connect(b, &QToolButton::clicked, this, [this, i] { emit typeParaEdited(int(ParaField::Align), i); });
        lay->addWidget(b);
        m_type.align[i] = b;
    }
    lay->addWidget(vline(w));
    m_type.color = new QToolButton(w);
    m_type.color->setFixedSize(34, 22);
    m_type.color->setIconSize(QSize(26, 14));
    m_type.color->setToolTip("Set the text color");
    m_type.color->setFocusPolicy(Qt::NoFocus);
    lay->addWidget(m_type.color);
    auto* warp = iconButton(":/icons/warp-text.svg", "Create warped text");
    connect(warp, &QToolButton::clicked, this, &OptionsBar::warpTextRequested);
    lay->addWidget(warp);
    auto* panels = iconButton(":/icons/char-panel.svg", "Toggle the Character and Paragraph panels");
    connect(panels, &QToolButton::clicked, this, &OptionsBar::typePanelsRequested);
    lay->addWidget(panels);
    lay->addWidget(hintLabel("Click to type, or drag a box for paragraph text. Click type to edit it.", w));
    m_type.cancel = new QPushButton("✕ Cancel", w);
    m_type.cancel->setToolTip("Cancel all current edits");
    m_type.cancel->setFocusPolicy(Qt::NoFocus);
    m_type.commit = new QPushButton("✓ Commit", w);
    m_type.commit->setToolTip("Commit all current edits (Ctrl+Enter)");
    m_type.commit->setFocusPolicy(Qt::NoFocus);
    connect(m_type.cancel, &QPushButton::clicked, this, &OptionsBar::typeCancelRequested);
    connect(m_type.commit, &QPushButton::clicked, this, &OptionsBar::typeCommitRequested);
    lay->addWidget(m_type.cancel);
    lay->addWidget(m_type.commit);
    m_type.cancel->hide();
    m_type.commit->hide();

    connect(m_type.family, &QFontComboBox::currentFontChanged, this, [this](const QFont& f) {
        TypeUi::fillStyles(m_type.style, f.family(), m_type.state.style);
        emit typeCharEdited(int(CharField::Family), f.family());
        emit typeCharEdited(int(CharField::Style), m_type.style->currentText());
    });
    connect(m_type.style, &QComboBox::activated, this, [this](int) {
        emit typeCharEdited(int(CharField::Style), m_type.style->currentText());
    });
    auto sizeDone = [this] {
        const double v = TypeUi::sizeFromText(m_type.size->currentText(), m_type.state.size);
        if (v > 0 && v != m_type.state.size)
            emit typeCharEdited(int(CharField::Size), v);
    };
    connect(m_type.size->lineEdit(), &QLineEdit::editingFinished, this, sizeDone);
    connect(m_type.size, &QComboBox::activated, this, sizeDone);
    connect(m_type.aa, &QComboBox::activated, this, [this](int i) { emit typeAntiAliasEdited(i); });
    connect(m_type.color, &QToolButton::clicked, this, [this] {
        const QColor c = ColorPickerDialog::getColor(m_type.state.color, this, "Color Picker (Text Color)");
        if (c.isValid())
            emit typeCharEdited(int(CharField::Color), c);
    });
    setTypeState(m_settings->typeStyle, m_settings->typePara, m_settings->typeAntiAlias, false);
    return w;
}

void OptionsBar::setTypeState(const CharStyle& s, const ParaStyle& p, int antiAlias, bool editing)
{
    if (!m_type.family)
        return;
    m_type.state = s;
    {
        QSignalBlocker b(m_type.family);
        m_type.family->setCurrentFont(QFont(s.family));
    }
    TypeUi::fillStyles(m_type.style, s.family, s.style);
    TypeUi::setSizeText(m_type.size, s.size);
    {
        QSignalBlocker b(m_type.aa);
        m_type.aa->setCurrentIndex(std::clamp(antiAlias, 0, 4));
    }
    const int a = p.align == 1 || p.align == 4 ? 1 : p.align == 2 || p.align == 5 ? 2 : 0;
    for (int i = 0; i < 3; ++i)
        m_type.align[i]->setChecked(i == a);
    m_type.color->setIcon(TypeUi::colorIcon(s.color, QSize(26, 14)));
    m_type.cancel->setVisible(editing);
    m_type.commit->setVisible(editing);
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
    case ToolId::Brush:
    case ToolId::Eraser:
    case ToolId::Pencil:
    case ToolId::ColorReplace:
    case ToolId::MixerBrush:
    case ToolId::BgEraser:
    case ToolId::CloneStamp:
    case ToolId::PatternStamp:
    case ToolId::SpotHeal:
    case ToolId::Heal:
    case ToolId::HistoryBrush:
    case ToolId::Blur:
    case ToolId::Sharpen:
    case ToolId::Smudge:
    case ToolId::Dodge:
    case ToolId::Burn:
    case ToolId::Sponge: w = buildBrushPage(id); break;
    case ToolId::MagicEraser:
    case ToolId::RedEye:
    case ToolId::Patch:
    case ToolId::ContentAwareMove: w = buildRetouchClickPage(id); break;
    case ToolId::RectMarquee: w = buildSelectionPage(0); break;
    case ToolId::Lasso: w = buildSelectionPage(1); break;
    case ToolId::PolyLasso: w = buildSelectionPage(2); break;
    case ToolId::MagneticLasso: w = buildSelectionPage(3); break;
    case ToolId::MagicWand: w = buildSelectionPage(4); break;
    case ToolId::QuickSelect: w = buildSelectionPage(5); break;
    case ToolId::Move: w = buildMovePage(); break;
    case ToolId::Crop: w = buildCropPage(); break;
    case ToolId::PaintBucket: w = buildBucketPage(); break;
    case ToolId::Gradient: w = buildGradientPage(); break;
    case ToolId::Transform: w = buildTransformPage(); break;
    case ToolId::PuppetWarp: w = buildPuppetPage(); break;
    case ToolId::Type: w = buildTypePage(); break;
    case ToolId::Pen: w = buildPenPage(false); break;
    case ToolId::Shape: w = buildPenPage(true); break;
    case ToolId::PathSelect: w = buildPathSelectPage(); break;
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
