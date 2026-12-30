#include "Filters.h"
#include "looks/Look.h"
#include "looks/Icons.h"
#include "UiStyle.h"
#include <QJsonDocument>
#include <QRandomGenerator>
#include <QMap>
#include "OptionsBar.h"
#include "Theme.h"
#include <QDialogButtonBox>
#include <QDialog>
#include "Adjustments.h"
#include "panels/AdjustmentEditor.h"
#include "tools/MaskBrushTools.h"
#include <QColorDialog>
#include "Document.h"
#include "Annotations.h"
#include "GradientLibrary.h"
#include "dialogs/GradientDialog.h"

#include "BrushPicker.h"
#include "CanvasView.h"
#include "Perspective.h"
#include "Balloon.h"
#include "PyPlugins.h"
#include "Video.h"
#include "Comic.h"
#include "MyPaintPicker.h"
#include "DrawGuides.h"
#include "ScrubField.h"
#include "Patterns.h"
#include "tools/PaintTool.h"
#include "ToolSettings.h"
#include "VectorPath.h"
#include "ToolPresets.h"
#include "Layer.h"
#include <QInputDialog>
#include <QActionGroup>
#include <QDoubleSpinBox>
#include <QPainterPath>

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
#include "Shortcuts.h"
#include "ai/AiCatalog.h"
#include "ai/AiClient.h"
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

// The options of a tool: side by side in the bar, or below each other in the Tool Options panel of the Krita and
// GIMP styles (a caption stays beside its field, small buttons share a row).
class OptionLayout : public QHBoxLayout
{
public:
    static inline bool s_vertical = false;
    using QHBoxLayout::QHBoxLayout;
    bool hasHeightForWidth() const override { return s_vertical || QHBoxLayout::hasHeightForWidth(); }
    int heightForWidth(int w) const override { return s_vertical ? arrange(QRect(0, 0, w, 0), false) : QHBoxLayout::heightForWidth(w); }
    QSize sizeHint() const override { return s_vertical ? QSize(170, arrange(QRect(0, 0, 170, 0), false)) : QHBoxLayout::sizeHint(); }
    QSize minimumSize() const override { return s_vertical ? QSize(60, 20) : QHBoxLayout::minimumSize(); }
    void setGeometry(const QRect& r) override
    {
        if (!s_vertical)
            return QHBoxLayout::setGeometry(r);
        QLayout::setGeometry(r);
        arrange(r, true);
    }

private:
    int arrange(const QRect& r, bool place) const
    {
        constexpr int gap = 3;
        int x = r.left(), y = r.top(), rowH = 0;
        auto next = [&] {
            if (x > r.left() || rowH) {
                y += rowH + gap;
                x = r.left();
                rowH = 0;
            }
        };
        bool caption = false;
        QWidget* before = nullptr;
        for (int i = 0; i < count(); ++i) {
            QWidget* w = itemAt(i)->widget();
            if (!w || w->isHidden())
                continue;
            auto* label = qobject_cast<QLabel*>(w);
            const bool hint = w->property("pepHint").toBool();
            const bool line = !label && qobject_cast<QFrame*>(w) && static_cast<QFrame*>(w)->frameShape() == QFrame::VLine;
            if (line) {
                next();
                if (place)
                    w->setGeometry(-10, -10, 1, 1);
                continue;
            }
            const QSize want = w->sizeHint().expandedTo(w->minimumSize());
            auto* check = qobject_cast<QCheckBox*>(w);
            auto* number = qobject_cast<QDoubleSpinBox*>(w);
            const bool small = !hint && !w->property("pepRow").toBool()
                && ((check && check->text().isEmpty()) || (number && number->maximumWidth() < 100) || qobject_cast<QToolButton*>(w) || qobject_cast<QPushButton*>(w)
                    || (!label && !w->findChildren<QToolButton*>().isEmpty() && w->findChildren<QLineEdit*>().isEmpty()
                        && w->findChildren<QComboBox*>().isEmpty()));
            int width = small || (label && !hint) ? std::min(want.width(), r.width()) : r.width();
            if (small && x + width > r.right() + 1)
                next();
            if (!small && !caption)
                next();
            if (caption && !small)
                width = r.right() + 1 - x;
            const int height = hint ? static_cast<QLabel*>(w)->heightForWidth(width) : want.height();
            if (place) {
                w->setGeometry(x, y, width, height);
                if (caption && height > before->height()) // (its words stand beside the middle of what they name)
                    before->setGeometry(before->x(), y, before->width(), height);
                before = w;
            }
            x += width + (small ? 2 : 6);
            rowH = std::max(rowH, height);
            caption = label && !hint;
            if (!small && !caption)
                next();
        }
        next();
        return y - r.top();
    }
};

QHBoxLayout* rowLayout(QWidget* w)
{
    auto* lay = new OptionLayout(w);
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
    setMinimumHeight(43); // the same for every tool, so the picture stays put when tools change

    auto* home = new QToolButton(this);
    home->setIcon(Icons::get(":/icons/home.svg"));
    home->setIconSize(QSize(20, 20));
    home->setToolTip("Home screen");
    home->setFocusPolicy(Qt::NoFocus);
    home->setAutoRaise(true);
    connect(home, &QToolButton::clicked, this, &OptionsBar::homeRequested);
    m_barParts << addWidget(home) << addSeparator();
    m_toolLabel = addWidget(new QLabel("Tool:", this)); // Paint.NET style
    m_toolLabel->setVisible(false);

    // Tool preset picker: the tool's icon with a menu of saved presets.
    m_toolIcon = new QToolButton(this);
    m_toolIcon->setObjectName("ToolPresetPicker");
    m_toolIcon->setIconSize(QSize(20, 20));
    m_toolIcon->setPopupMode(QToolButton::InstantPopup);
    m_toolIcon->setAutoRaise(true);
    m_toolIcon->setFocusPolicy(Qt::NoFocus);
    {
        auto* menu = new QMenu(m_toolIcon);
        connect(menu, &QMenu::aboutToShow, this, [this, menu] { fillPresetMenu(menu); });
        m_toolIcon->setMenu(menu);
    }
    addWidget(m_toolIcon);
    addSeparator();

    m_stack = new QStackedWidget(this);
    m_stack->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    m_holder = new QWidget(this);
    auto* hold = new QHBoxLayout(m_holder);
    hold->setContentsMargins(0, 0, 0, 0);
    hold->addWidget(m_stack);
    addWidget(m_holder);

    // Right end: search and workspace, like the familiar editor's application bar.
    auto iconButton = [this](const QString& icon, const QString& tip) {
        auto* b = new QToolButton(this);
        b->setObjectName("BarIconButton");
        b->setIcon(Icons::get(icon));
        b->setIconSize(QSize(18, 18));
        b->setToolTip(tip);
        b->setFocusPolicy(Qt::NoFocus);
        return b;
    };
    QToolButton* search = iconButton(":/icons/search.svg", "Search menu commands, tools and panels (Ctrl+F)");
    connect(search, &QToolButton::clicked, this, &OptionsBar::searchRequested);
    m_workspaceButton = iconButton(":/icons/workspace.svg", "Choose a workspace");
    m_workspaceButton->setPopupMode(QToolButton::InstantPopup);
    m_barParts << addSeparator() << addWidget(search) << addWidget(m_workspaceButton);
    setTool(ToolId::Move);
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
    b->setIcon(Icons::get(icon));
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

// A row of small picture buttons where one is chosen (gradient styles, zoom in/out...).
static QWidget* iconChoice(QWidget* parent, const std::vector<QIcon>& icons, const QStringList& tips, int* value,
                           std::vector<std::function<void()>>& refreshers)
{
    auto* w = new QWidget(parent);
    auto* lay = new QHBoxLayout(w);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(1);
    auto* group = new QButtonGroup(w);
    group->setExclusive(true);
    for (size_t i = 0; i < icons.size(); ++i) {
        auto* b = new QToolButton(w);
        b->setIcon(icons[i]);
        b->setIconSize(QSize(18, 18));
        b->setToolTip(tips.value(int(i)));
        b->setCheckable(true);
        b->setAutoRaise(true);
        b->setFocusPolicy(Qt::NoFocus);
        b->setStyleSheet("QToolButton { border: 1px solid transparent; border-radius: 2px; padding: 2px; }"
                         "QToolButton:hover { background: #3a3a3a; }"
                         "QToolButton:checked { background: #1d1d1d; border-color: #5a5a5a; }");
        group->addButton(b, int(i));
        lay->addWidget(b);
    }
    auto sync = [group, value] {
        if (QAbstractButton* b = group->button(*value))
            b->setChecked(true);
    };
    sync();
    refreshers.push_back(sync);
    QObject::connect(group, &QButtonGroup::idClicked, w, [value](int id) { *value = id; });
    return w;
}

// Pictures for the five gradient styles.
static QIcon gradientStyleIcon(int style)
{
    QImage img(36, 36, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    const QRect box(5, 5, 26, 26);
    const double cx = box.center().x() + 0.5, cy = box.center().y() + 0.5;
    for (int y = box.top(); y <= box.bottom(); ++y)
        for (int x = box.left(); x <= box.right(); ++x) {
            const double u = (x - box.left()) / double(box.width() - 1), dx = x + 0.5 - cx, dy = y + 0.5 - cy;
            double t;
            switch (style) {
            case 1: t = std::hypot(dx, dy) / 13.0; break;
            case 2: t = (std::atan2(dy, dx) + 3.14159265) / 6.2831853; break;
            case 3: t = std::fabs(u - 0.5) * 2; break;
            case 4: t = (std::fabs(dx) + std::fabs(dy)) / 13.0; break;
            default: t = u; break;
            }
            const int g = int(std::clamp(1.0 - t, 0.0, 1.0) * 225 + 20);
            img.setPixel(x, y, qRgb(g, g, g));
        }
    return Icons::drawn(36, [img, box](QPainter& p, const QColor& line) {
        p.setRenderHint(QPainter::Antialiasing, false);
        p.drawImage(0, 0, img);
        p.setPen(line);
        p.drawRect(box.adjusted(-1, -1, 0, 0));
    });
}

static QIcon zoomIcon(bool out)
{
    return Icons::drawn(36, [out](QPainter& p, const QColor& c) {
        p.setPen(QPen(c, 2.6));
        p.drawEllipse(QRectF(6, 6, 18, 18));
        p.setPen(QPen(c, 4, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(22, 22), QPointF(30, 30));
        p.setPen(QPen(c, 2.4));
        p.drawLine(QPointF(10.5, 15), QPointF(19.5, 15));
        if (!out)
            p.drawLine(QPointF(15, 10.5), QPointF(15, 19.5));
    });
}

QWidget* OptionsBar::buildZoomPage(bool zoomTool)
{
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);
    if (zoomTool) {
        lay->addWidget(iconChoice(w, {zoomIcon(false), zoomIcon(true)}, {"Zoom in", "Zoom out (or hold Alt)"},
                                  &m_zoomOutIndex, m_refreshers));
        connect(w->findChild<QButtonGroup*>(), &QButtonGroup::idClicked, this, [this](int id) { m_settings->zoomOut = id == 1; });
        lay->addWidget(vline(w));
    }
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

QWidget* OptionsBar::buildRotatePage()
{
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);
    auto* angle = new ScrubField("Rotation Angle:", -180, 180, "°", false, w);
    angle->setDefaultValue(0);
    angle->setScrubStep(1);
    connect(angle, &ScrubField::valueChanged, this, [this](int v) { emit rotationRequested(v); });
    auto* reset = smallButton("Reset View", w);
    connect(reset, &QPushButton::clicked, this, [this] {
        emit flipViewRequested(false);
        emit rotationRequested(0);
    });
    auto* flip = new QCheckBox("Flip Horizontal", w);
    flip->setFocusPolicy(Qt::NoFocus);
    flip->setToolTip("Mirror how the canvas is shown. The picture itself isn't changed.");
    connect(flip, &QCheckBox::clicked, this, &OptionsBar::flipViewRequested);
    lay->addWidget(angle);
    lay->addWidget(reset);
    lay->addWidget(flip);
    lay->addWidget(hintLabel("Drag to turn the canvas, Shift for steps of 15°. Only the view turns, not the picture. Esc puts it straight.", w));
    lay->addStretch();
    m_refreshers.push_back([this, angle, flip] {
        const auto [a, f] = viewTurn ? viewTurn() : std::pair<double, bool>(0, false);
        angle->setValue(int(std::lround(a)));
        flip->setChecked(f);
    });
    m_refreshers.back()();
    return w;
}

// The choices shared by the Perspective Guide tool and the button beside the brush options.
static void setPerspective(Document* d, int points)
{
    if (!d)
        return;
    Perspective::Guide g = Perspective::load(d);
    if (points == g.points)
        return;
    const int before = g.points;
    g = points == 0 ? Perspective::Guide() : Perspective::standard(d, points);
    if (points > 1 && before > 1) { // the points that were placed stay
        const Perspective::Guide old = Perspective::load(d);
        for (int i = 0; i < std::min(points, before); ++i)
            g.vp[i] = old.vp[i];
    }
    CanvasView::viewOptions().perspective = true;
    Perspective::save(d, g);
}

QWidget* OptionsBar::buildPerspectivePage()
{
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);
    lay->addWidget(new QLabel("Vanishing points:", w));
    auto* kind = new QComboBox(w);
    kind->setFocusPolicy(Qt::NoFocus);
    kind->addItems({"Off", "1 Point", "2 Points", "3 Points"});
    lay->addWidget(kind);
    auto* follow = new QCheckBox("Strokes follow the lines", w);
    follow->setFocusPolicy(Qt::NoFocus);
    follow->setToolTip("Brush, pencil and eraser strokes run along the nearest perspective line");
    auto* lines = new ScrubField("Lines:", 4, 90, "", true, w);
    auto* strength = new ScrubField("Opacity:", 5, 100, "%", true, w);
    lay->addWidget(follow);
    lay->addWidget(lines);
    lay->addWidget(strength);
    lay->addWidget(hintLabel("Drag the round handles or the horizon line. Handles may lie outside the picture: zoom out to reach them.", w));
    lay->addStretch();
    auto doc = [this] { return docProvider ? docProvider() : nullptr; };
    auto sync = [=] {
        const Perspective::Guide g = Perspective::load(doc());
        const QSignalBlocker b1(kind), b2(follow);
        kind->setCurrentIndex(g.points);
        follow->setChecked(g.assist);
        lines->setValue(g.density);
        strength->setValue(g.opacity);
        for (QWidget* c : std::initializer_list<QWidget*>{follow, lines, strength})
            c->setEnabled(g.points > 0);
    };
    auto change = [=](auto f) {
        if (Document* d = doc()) {
            Perspective::Guide g = Perspective::load(d);
            f(g);
            Perspective::save(d, g);
        }
    };
    connect(kind, &QComboBox::activated, this, [=](int i) { setPerspective(doc(), i); refresh(); });
    connect(follow, &QCheckBox::clicked, this, [=](bool on) { change([on](Perspective::Guide& g) { g.assist = on; }); });
    connect(lines, &ScrubField::valueChanged, this, [=](int v) { change([v](Perspective::Guide& g) { g.density = v; }); });
    connect(strength, &ScrubField::valueChanged, this, [=](int v) { change([v](Perspective::Guide& g) { g.opacity = v; }); });
    sync();
    m_refreshers.push_back(sync);
    return w;
}

QToolButton* OptionsBar::perspectiveButton(QWidget* parent)
{
    auto* b = new QToolButton(parent);
    b->setIcon(Icons::get(":/icons/perspective.svg"));
    b->setIconSize(QSize(18, 18));
    b->setToolTip("Perspective guides: lines to vanishing points that strokes follow");
    b->setPopupMode(QToolButton::InstantPopup);
    b->setAutoRaise(true);
    b->setFocusPolicy(Qt::NoFocus);
    b->setCheckable(true);
    auto* menu = new QMenu(b);
    auto* g = new QActionGroup(menu);
    const char* names[] = {"No Perspective Guides", "1 Vanishing Point", "2 Vanishing Points", "3 Vanishing Points"};
    for (int i = 0; i < 4; ++i) {
        QAction* a = g->addAction(menu->addAction(names[i]));
        a->setCheckable(true);
        a->setData(i);
    }
    menu->addSeparator();
    QAction* follow = menu->addAction("Strokes Follow the Lines");
    follow->setCheckable(true);
    QAction* edit = menu->addAction("Move the Points (Perspective Guide Tool)");
    auto doc = [this] { return docProvider ? docProvider() : nullptr; };
    auto sync = [=] {
        const Perspective::Guide pg = Perspective::load(doc());
        for (QAction* a : g->actions())
            a->setChecked(a->data().toInt() == pg.points);
        follow->setChecked(pg.assist);
        follow->setEnabled(pg.points > 0);
        const QSignalBlocker bl(b);
        b->setChecked(pg.points > 0 && pg.assist);
    };
    connect(menu, &QMenu::aboutToShow, this, sync);
    connect(menu, &QMenu::aboutToHide, this, [=] { QTimer::singleShot(0, b, sync); });
    connect(g, &QActionGroup::triggered, this, [=](QAction* a) { setPerspective(doc(), a->data().toInt()); sync(); });
    connect(follow, &QAction::triggered, this, [=](bool on) {
        if (Document* d = doc()) {
            Perspective::Guide pg = Perspective::load(d);
            pg.assist = on;
            Perspective::save(d, pg);
        }
    });
    connect(edit, &QAction::triggered, this, &OptionsBar::perspectiveToolRequested);
    b->setMenu(menu);
    sync();
    m_refreshers.push_back(sync);
    return b;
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
    lay->addWidget(comboControl(w, "Sample:", {"All Layers", "Current Layer"}, &m_settings->sampleLayers, m_refreshers));
    lay->addWidget(hintLabel("Click to set the foreground color, Alt+click for the background color", w));
    lay->addStretch();
    return w;
}

// Blend mode list (layer modes without Pass Through; painting adds Behind and Clear).
QComboBox* paintModeCombo(QWidget* parent, int* value, bool painting, std::vector<std::function<void()>>& refreshers)
{
    auto* c = new QComboBox(parent);
    c->setFocusPolicy(Qt::NoFocus);
    for (const auto& m : blendModes()) {
        if (m.mode == BlendMode::PassThrough)
            continue;
        c->addItem(m.name, int(m.mode));
        if (painting && m.mode == BlendMode::Dissolve) {
            c->addItem("Behind", PaintModes::Behind);
            c->addItem("Clear", PaintModes::Clear);
        }
        if (m.separatorAfter)
            c->insertSeparator(c->count());
    }
    auto sync = [c, value] {
        QSignalBlocker b(c);
        c->setCurrentIndex(std::max(0, c->findData(*value)));
    };
    sync();
    QObject::connect(c, &QComboBox::currentIndexChanged, parent, [c, value](int) { *value = c->currentData().toInt(); });
    refreshers.push_back(sync);
    return c;
}

// Paint Symmetry: a butterfly button with the symmetry types.
QToolButton* OptionsBar::symmetryButton(QWidget* parent)
{
    auto* b = new QToolButton(parent);
    b->setIcon(Icons::get(":/icons/symmetry.svg"));
    b->setIconSize(QSize(18, 18));
    b->setToolTip("Paint Symmetry: mirror strokes around the middle of the canvas");
    b->setPopupMode(QToolButton::InstantPopup);
    b->setAutoRaise(true);
    b->setFocusPolicy(Qt::NoFocus);
    b->setCheckable(true);
    auto* menu = new QMenu(b);
    const char* names[] = {"Symmetry Off", "Vertical", "Horizontal", "Dual Axis", "Diagonal", "Wavy", "Circle",
                           "Spiral", "Parallel Lines", "Radial", "Mandala"};
    auto* g = new QActionGroup(menu);
    for (int i = 0; i < 11; ++i) {
        QAction* a = menu->addAction(names[i]);
        a->setCheckable(true);
        a->setData(i);
        g->addAction(a);
        if (i == 0)
            menu->addSeparator();
    }
    menu->addSeparator();
    QAction* seg = menu->addAction("Segments for Radial / Mandala…");
    auto sync = [this, b, g] {
        for (QAction* a : g->actions())
            a->setChecked(a->data().toInt() == m_settings->symmetry);
        QSignalBlocker bl(b);
        b->setChecked(m_settings->symmetry != 0);
    };
    connect(g, &QActionGroup::triggered, this, [this, sync](QAction* a) {
        m_settings->symmetry = a->data().toInt();
        sync();
    });
    connect(seg, &QAction::triggered, this, [this] {
        bool ok = false;
        const int n = QInputDialog::getInt(this, "Paint Symmetry", "Segments (2 to 12):", m_settings->symmetrySegments, 2, 12, 1, &ok);
        if (ok)
            m_settings->symmetrySegments = n;
    });
    b->setMenu(menu);
    sync();
    m_refreshers.push_back(sync);
    return b;
}

QWidget* OptionsBar::buildBrushPage(ToolId id)
{
    BrushParams& bp = PaintTool::paramsFor(m_settings, id);
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);
    lay->setSpacing(8);
    auto* picker = new BrushPicker(&bp, m_settings, w);
    lay->addWidget(picker);
    connect(picker, &BrushPicker::changed, this, &OptionsBar::brushPicked);
    m_refreshers.push_back([picker] { picker->refresh(); });
    auto* settingsBtn = new QToolButton(w);
    settingsBtn->setIcon(Icons::get(":/icons/brush-settings.svg"));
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
        if (id != ToolId::Eraser) {
            lay->addWidget(new QLabel("Mode:", w));
            lay->addWidget(paintModeCombo(w, &m_settings->paintMode, true, m_refreshers));
        }
        opacity("Opacity:");
        pressureOpacity();
        if (id != ToolId::Pencil) {
            flow();
            lay->addWidget(toggleButton(w, ":/icons/airbrush.svg", "Airbrush: paint keeps building up while you hold still",
                                        &m_settings->dyn.buildup, m_refreshers));
        }
        lay->addSpacing(6);
        if (id == ToolId::Pencil) {
            auto* clean = boolControl(w, "Pixel Perfect", &m_settings->pixelPerfect, m_refreshers);
            clean->setToolTip("Thin lines without doubled corner pixels, for pixel art");
            lay->addWidget(clean);
        }
        lay->addWidget(intControl(w, "Smoothing:", 0, 100, "%", &m_settings->dyn.smoothing, true, m_refreshers));
        {
            // Smoothing options, like the gear beside the familiar editor's Smoothing field.
            auto* gear = new QToolButton(w);
            gear->setText(QString::fromUtf8("\u2699"));
            gear->setToolTip("Smoothing options");
            gear->setPopupMode(QToolButton::InstantPopup);
            gear->setAutoRaise(true);
            auto* menu = new QMenu(gear);
            auto opt = [this, menu](const QString& text, bool* flag, const QString& tip) {
                QAction* a = menu->addAction(text);
                a->setCheckable(true);
                a->setToolTip(tip);
                connect(a, &QAction::toggled, this, [flag](bool on) { *flag = on; });
                connect(menu, &QMenu::aboutToShow, a, [a, flag] { a->setChecked(*flag); });
            };
            opt("Pulled String Mode", &m_settings->dyn.pulledString,
                "The brush only moves when the pointer pulls the string tight");
            opt("Catch-up on Stroke End", &m_settings->dyn.catchUp, "Finish the stroke at the pointer");
            opt("Adjust for Zoom", &m_settings->dyn.smoothZoom, "The same string length on screen at any zoom");
            menu->addSeparator();
            opt("Hold for a Clean Shape", &m_settings->smartShape,
                "Draw a rough line, circle, box or triangle and keep the pointer still at the end: it turns into a clean one");
            menu->setToolTipsVisible(true);
            gear->setMenu(menu);
            lay->addWidget(gear);
        }
        lay->addSpacing(6);
        lay->addWidget(intControl(w, QString::fromUtf8("\u2220"), -180, 180, QString::fromUtf8("\u00b0"), &m_settings->tip.angle, false, m_refreshers));
        pressureSize();
        lay->addSpacing(6);
        lay->addWidget(symmetryButton(w));
        lay->addWidget(perspectiveButton(w));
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
        lay->addWidget(hintLabel("Click a color to erase it (and similar colors) to transparency.", w));
    } else if (id == ToolId::WireBrush) {
        lay->addWidget(intControl(w, "Size:", 4, 500, " px", &m_settings->wireSize, false, m_refreshers));
        lay->addWidget(comboControl(w, "Wires Are:", {"Darker", "Lighter", "Both"}, &m_settings->wireColor, m_refreshers));
        lay->addWidget(intControl(w, "Sensitivity:", 0, 100, "%", &m_settings->wireSensitivity, true, m_refreshers));
        lay->addWidget(comboControl(w, "Fill:", {"Automatic", "Smooth Color", "Copied Texture"}, &m_settings->wireFill,
                                    m_refreshers));
        lay->addWidget(hintLabel("Paint along a wire or cable; the thin line under the stroke is removed. "
                                 "[ and ] change the size.", w));
    } else if (id == ToolId::RedEye) {
        lay->addWidget(intControl(w, "Pupil Size:", 1, 100, "%", &m_settings->redEyePupil, true, m_refreshers));
        lay->addWidget(intControl(w, "Darken Amount:", 1, 100, "%", &m_settings->redEyeDarken, true, m_refreshers));
        lay->addWidget(hintLabel("Click the center of a red eye.", w));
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

// New / Add / Subtract / Intersect pictures: two overlapping squares.
static QIcon selectionModeIcon(int mode)
{
    return Icons::drawn(18, [mode](QPainter& p, const QColor& c) {
        const QRectF a(2.5, 2.5, 9, 9), b(6.5, 6.5, 9, 9);
        QPainterPath pa, pb;
        pa.addRect(a);
        pb.addRect(b);
        p.setPen(QPen(c, 1));
        switch (mode) {
        case 0:
            p.fillRect(QRectF(4.5, 4.5, 9, 9), c);
            break;
        case 1:
            p.fillPath(pa.united(pb), c);
            break;
        case 2:
            p.fillPath(pa.subtracted(pb), c);
            p.setBrush(Qt::NoBrush);
            p.drawPath(pb.subtracted(pa));
            break;
        default:
            p.setBrush(Qt::NoBrush);
            p.drawRect(a);
            p.drawRect(b);
            p.fillPath(pa.intersected(pb), c);
            break;
        }
    });
}

QWidget* OptionsBar::buildSelectionPage(int kind)
{
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);

    // New / Add / Subtract / Intersect, as small pictures of two overlapping squares.
    auto* group = new QButtonGroup(w);
    const char* tips[] = {"New selection", "Add to selection (or hold Shift)", "Subtract from selection (or hold Alt)",
                          "Intersect with selection (or hold Shift+Alt)"};
    const int count = kind == 5 ? 3 : 4;
    for (int i = 0; i < count; ++i) {
        auto* b = new QToolButton(w);
        b->setIcon(selectionModeIcon(i));
        b->setIconSize(QSize(18, 18));
        b->setToolTip(tips[i]);
        b->setCheckable(true);
        b->setAutoRaise(true);
        b->setFocusPolicy(Qt::NoFocus);
        b->setStyleSheet("QToolButton { border: 1px solid transparent; border-radius: 2px; padding: 2px; }"
                         "QToolButton:hover { background: #3a3a3a; }"
                         "QToolButton:checked { background: #1d1d1d; border-color: #5a5a5a; }");
        group->addButton(b, i);
        lay->addWidget(b);
    }
    lay->addWidget(vline(w));
    auto checkMode = [this, group] {
        if (QAbstractButton* b = group->button(int(m_settings->selectionMode)))
            b->setChecked(true);
    };
    checkMode();
    connect(group, &QButtonGroup::idClicked, this, [this](int id) { m_settings->selectionMode = SelectionMode(id); });
    m_refreshers.push_back(checkMode);

    lay->addSpacing(10);
    if (kind != 4 && kind != 5)
        lay->addWidget(intControl(w, "Feather:", 0, 250, " px", &m_settings->feather, false, m_refreshers));
    if (kind != 5)
        lay->addWidget(boolControl(w, "Anti-alias", &m_settings->antiAlias, m_refreshers));
    if (kind == 6 && AiClient::hasTask(AiCatalog::kObject)) {
        auto* finder = boolControl(w, "Object Finder", &m_settings->objectFinder, m_refreshers);
        finder->setToolTip("Lights up what's under the pointer; click to select it");
        lay->addWidget(finder);
    }

    if (kind == 0) {
        // Style: Normal, Fixed Ratio or Fixed Size, with the width and height and a swap button.
        lay->addWidget(vline(w));
        lay->addWidget(new QLabel("Style:", w));
        auto* style = new QComboBox(w);
        style->setFocusPolicy(Qt::NoFocus);
        style->addItems({"Normal", "Fixed Ratio", "Fixed Size"});
        style->setCurrentIndex(m_settings->marqueeStyle);
        lay->addWidget(style);
        auto field = [w](double* v) {
            auto* f = new QDoubleSpinBox(w);
            f->setButtonSymbols(QAbstractSpinBox::NoButtons);
            f->setRange(0.001, 30000);
            f->setDecimals(3);
            f->setFixedWidth(64);
            f->setValue(*v);
            QObject::connect(f, &QDoubleSpinBox::valueChanged, w, [v](double x) { *v = x; });
            return f;
        };
        auto* wl = new QLabel("Width:", w);
        auto* wf = field(&m_settings->marqueeW);
        auto* swap = new QToolButton(w);
        swap->setText(QString::fromUtf8("\u21c4"));
        swap->setToolTip("Swap height and width");
        swap->setAutoRaise(true);
        swap->setFocusPolicy(Qt::NoFocus);
        auto* hl = new QLabel("Height:", w);
        auto* hf = field(&m_settings->marqueeH);
        for (QWidget* x : std::initializer_list<QWidget*>{wl, wf, swap, hl, hf})
            lay->addWidget(x);
        auto sync = [this, wl, wf, swap, hl, hf, style] {
            QSignalBlocker b1(wf), b2(hf), b3(style);
            style->setCurrentIndex(m_settings->marqueeStyle);
            const bool on = m_settings->marqueeStyle != 0;
            for (QWidget* x : std::initializer_list<QWidget*>{wl, wf, swap, hl, hf})
                x->setEnabled(on);
            const QString suffix = m_settings->marqueeStyle == 2 ? " px" : "";
            wf->setSuffix(suffix);
            hf->setSuffix(suffix);
            wf->setValue(m_settings->marqueeW);
            hf->setValue(m_settings->marqueeH);
        };
        connect(style, &QComboBox::currentIndexChanged, this, [this, sync](int i) {
            m_settings->marqueeStyle = i;
            if (i == 2 && m_settings->marqueeW < 2 && m_settings->marqueeH < 2) {
                m_settings->marqueeW = 64;
                m_settings->marqueeH = 64;
            } else if (i == 1 && (m_settings->marqueeW > 100 || m_settings->marqueeH > 100)) {
                m_settings->marqueeW = m_settings->marqueeH = 1;
            }
            sync();
        });
        connect(swap, &QToolButton::clicked, this, [this, sync] {
            std::swap(m_settings->marqueeW, m_settings->marqueeH);
            sync();
        });
        sync();
        m_refreshers.push_back(sync);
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
    if (kind == 5 || kind == 6) {
        // Select Subject (offline AI); greyed out when the AI add-on or its model isn't installed.
        lay->addSpacing(10);
        auto* subject = smallButton("Select Subject", w);
        auto syncSubject = [subject] {
            const bool on = AiClient::hasTask(AiCatalog::kSubject);
            subject->setEnabled(on);
            subject->setToolTip(on ? "Select the main subject of the picture (offline AI)"
                                   : "Needs the offline AI add-on (Edit > Preferences > Local Models)");
        };
        syncSubject();
        m_refreshers.push_back(syncSubject);
        connect(subject, &QPushButton::clicked, this, [] {
            if (QAction* a = Shortcuts::findCommand("Select/Subject"))
                a->trigger();
        });
        lay->addWidget(subject);
    }
    lay->addSpacing(10);
    auto* refine = smallButton("Select and Mask…", w);
    refine->setToolTip("Refine the selection edge (Alt+Ctrl+R)");
    connect(refine, &QPushButton::clicked, this, &OptionsBar::selectAndMaskRequested);
    lay->addWidget(refine);
    const char* hints[] = {"Hold Shift while dragging for a square, Alt to draw from the center",
                           "Drag around the area to select",
                           "Click to add corners. Double-click or click the first point to close. Backspace removes a point.",
                           "Click once, then move along an edge. Double-click or Enter closes. Backspace removes a point.",
                           "Click a color to select it. Shift adds, Alt subtracts.",
                           "Paint over an area to select it. Alt subtracts. [ and ] change the size.",
                           "Drag a box around an object (or click it) to select it. Shift adds, Alt subtracts."};
    lay->addWidget(hintLabel(hints[kind], w));
    lay->addStretch();
    return w;
}

// Small drawn icons for the align / distribute buttons.
QIcon alignIcon(int what)
{
    return Icons::drawn(20, [what](QPainter& p, const QColor& c) {
        p.setRenderHint(QPainter::Antialiasing, false);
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
    });
}

QWidget* OptionsBar::buildMovePage()
{
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);
    lay->addWidget(boolControl(w, "Auto-Select:", &m_settings->moveAutoSelect, m_refreshers));
    w->findChildren<QCheckBox*>().last()->setToolTip("Click picks the top layer under the cursor. "
                                                     "Hold Ctrl to do this just once when Auto-Select is off.");
    {
        auto* target = comboControl(w, "", {"Layer", "Group"}, &m_settings->moveAutoSelectGroup, m_refreshers);
        lay->addWidget(target);
    }
    lay->addWidget(boolControl(w, "Show Transform Controls", &m_settings->moveShowTransform, m_refreshers));
    auto sep = [w, lay] {
        auto* f = new QFrame(w);
        f->setFrameShape(QFrame::VLine);
        f->setStyleSheet("color: #555;");
        lay->addWidget(f);
    };
    sep();
    const char* tips[14] = {"Align left edges", "Align horizontal centers", "Align right edges", "Align top edges",
                            "Align vertical centers", "Align bottom edges", "Distribute left edges",
                            "Distribute horizontal centers", "Distribute right edges", "Distribute top edges",
                            "Distribute vertical centers", "Distribute bottom edges", "Distribute horizontal spacing",
                            "Distribute vertical spacing"};
    for (int i = 0; i < 14; ++i) {
        auto* b = new QToolButton(w);
        b->setIcon(alignIcon(i));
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
        b->setStyleSheet(QString("/*color*/QToolButton { background: %1; border: 1px solid #777; border-radius: 2px; }").arg(c.name()));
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
        // The list follows the user's own shapes.
        m_refreshers.push_back([this, box = custom->findChild<QComboBox*>()] {
            const QStringList names = Shapes::customNames();
            bool same = names.size() == box->count();
            for (int i = 0; same && i < names.size(); ++i)
                same = names[i] == box->itemText(i);
            if (!same) {
                QSignalBlocker b(box);
                box->clear();
                box->addItems(names);
            }
            QSignalBlocker b(box);
            box->setCurrentIndex(m_settings->customShape);
        });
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
        lay->addWidget(hintLabel("Drag to draw. Shift: square / circle / 45°. Alt: from the center.", w));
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
    // Ratio presets, width/height (ratio or exact pixels), swap and clear, as in the familiar crop bar.
    auto* ratio = new QComboBox(w);
    ratio->setFocusPolicy(Qt::NoFocus);
    ratio->addItems({"Ratio", "W x H (pixels)", "Original Ratio", "1 : 1 (Square)", "4 : 5 (8 : 10)", "5 : 7",
                     "2 : 3 (4 : 6)", "16 : 9"});
    auto* fw = new QDoubleSpinBox(w);
    auto* fh = new QDoubleSpinBox(w);
    for (auto* f : {fw, fh}) {
        f->setRange(0, 30000);
        f->setDecimals(0);
        f->setSpecialValueText(" ");
        f->setButtonSymbols(QAbstractSpinBox::NoButtons);
        f->setFixedWidth(52);
    }
    auto* swap = new QToolButton(w);
    swap->setText("⇄");
    swap->setAutoRaise(true);
    swap->setToolTip("Swap width and height");
    auto* clear = smallButton("Clear", w);
    auto sync = [this, ratio, fw, fh] {
        QSignalBlocker b1(ratio), b2(fw), b3(fh);
        ratio->setCurrentIndex(m_settings->cropRatioMode);
        fw->setValue(m_settings->cropW);
        fh->setValue(m_settings->cropH);
    };
    sync();
    m_refreshers.push_back(sync);
    connect(ratio, &QComboBox::currentIndexChanged, this, [this, sync](int i) {
        m_settings->cropRatioMode = i;
        static const double presets[][2] = {{0, 0}, {0, 0}, {0, 0}, {1, 1}, {4, 5}, {5, 7}, {2, 3}, {16, 9}};
        if (i >= 3) {
            m_settings->cropW = presets[i][0];
            m_settings->cropH = presets[i][1];
        } else if (i == 0 || i == 1) {
            m_settings->cropW = m_settings->cropH = 0;
        }
        sync();
    });
    connect(fw, &QDoubleSpinBox::valueChanged, this, [this](double v) { m_settings->cropW = v; });
    connect(fh, &QDoubleSpinBox::valueChanged, this, [this](double v) { m_settings->cropH = v; });
    connect(swap, &QToolButton::clicked, this, [this, sync] {
        std::swap(m_settings->cropW, m_settings->cropH);
        sync();
    });
    connect(clear, &QPushButton::clicked, this, [this, sync] {
        m_settings->cropRatioMode = 0;
        m_settings->cropW = m_settings->cropH = 0;
        sync();
    });
    lay->addWidget(ratio);
    lay->addWidget(fw);
    lay->addWidget(swap);
    lay->addWidget(fh);
    lay->addWidget(clear);
    lay->addWidget(vline(w));
    lay->addWidget(boolControl(w, "Delete Cropped Pixels", &m_settings->cropDeletePixels, m_refreshers));
    lay->addWidget(boolControl(w, "Content-Aware", &m_settings->cropContentAware, m_refreshers));
    w->findChildren<QCheckBox*>().last()->setToolTip("When the crop box goes past the edge of the picture, "
                                                     "fill the new area to match the picture instead of leaving it empty");
    lay->addWidget(vline(w));
    auto* commit = smallButton("✓ Crop", w);
    auto* cancel = smallButton("✕ Cancel", w);
    connect(commit, &QPushButton::clicked, this, &OptionsBar::cropCommitRequested);
    connect(cancel, &QPushButton::clicked, this, &OptionsBar::cropCancelRequested);
    lay->addWidget(commit);
    lay->addWidget(cancel);
    lay->addWidget(hintLabel("Drag a box, adjust its edges, then press Enter. Drag past the edge to enlarge the canvas.", w));
    lay->addStretch();
    return w;
}

QWidget* OptionsBar::buildBucketPage()
{
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);
    lay->setSpacing(12);
    lay->addWidget(comboControl(w, "", {"Foreground", "Pattern"}, &m_settings->bucketSource, m_refreshers));
    w->findChildren<QComboBox*>().last()->setToolTip("Fill with the foreground color or a pattern");
    {
        // Pattern picker, used when the source is Pattern.
        auto* pat = new QToolButton(w);
        pat->setAutoRaise(true);
        pat->setIconSize(QSize(22, 22));
        pat->setPopupMode(QToolButton::InstantPopup);
        pat->setToolTip("Pattern");
        auto* menu = new QMenu(pat);
        auto refresh = [this, pat, menu] {
            pat->setIcon(QIcon(QPixmap::fromImage(Patterns::thumbnail(m_settings->pattern, 22))));
            pat->setEnabled(m_settings->bucketSource == 1);
            menu->clear();
            const auto& all = Patterns::all();
            for (int i = 0; i < int(all.size()); ++i) {
                QAction* a = menu->addAction(QIcon(QPixmap::fromImage(Patterns::thumbnail(i, 32))), all[size_t(i)].name);
                connect(a, &QAction::triggered, this, [this, i, pat] {
                    m_settings->pattern = i;
                    pat->setIcon(QIcon(QPixmap::fromImage(Patterns::thumbnail(i, 22))));
                });
            }
        };
        pat->setMenu(menu);
        connect(menu, &QMenu::aboutToShow, this, refresh);
        refresh();
        m_refreshers.push_back(refresh);
        connect(w->findChildren<QComboBox*>().last(), &QComboBox::currentIndexChanged, this, refresh);
        lay->addWidget(pat);
    }
    lay->addWidget(paintModeCombo(w, &m_settings->bucketMode, true, m_refreshers));
    lay->addWidget(intControl(w, "Opacity:", 1, 100, "%", &m_settings->fillOpacity, true, m_refreshers));
    lay->addWidget(intControl(w, "Tolerance:", 0, 255, "", &m_settings->tolerance, false, m_refreshers));
    lay->addWidget(boolControl(w, "Anti-alias", &m_settings->bucketAntiAlias, m_refreshers));
    lay->addWidget(boolControl(w, "Contiguous", &m_settings->contiguous, m_refreshers));
    lay->addWidget(boolControl(w, "All Layers", &m_settings->sampleAllLayers, m_refreshers));
    auto* gap = intControl(w, "Close Gaps:", 0, 200, " px", &m_settings->bucketGap, false, m_refreshers);
    gap->setToolTip("For line drawings: the fill doesn't run out through openings in the lines up to this wide. 0 = off");
    lay->addWidget(gap);
    auto* grow = intControl(w, "Grow:", 0, 20, " px", &m_settings->bucketGrow, false, m_refreshers);
    grow->setToolTip("The fill goes on this far under the lines, so that no light rim is left");
    lay->addWidget(grow);
    lay->addStretch();
    return w;
}

void OptionsBar::editToolGradient()
{
    GradientDef d = GradientLibrary::definition(m_settings->gradientIndex);
    if (GradientDialog::edit(d, this, m_settings->foreground, m_settings->background)) {
        GradientLibrary::setCustom(d);
        m_settings->gradientIndex = GradientLibrary::Custom;
        refresh();
        emit gradientEdited();
    }
}

QWidget* OptionsBar::buildGradientPage()
{
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);
    lay->setSpacing(12);
    // Gradient picker: a swatch of the chosen gradient with a menu of presets.
    auto* pick = new QToolButton(w);
    pick->setAutoRaise(true);
    pick->setPopupMode(QToolButton::InstantPopup);
    pick->setIconSize(QSize(90, 18));
    pick->setToolTip("Gradient (manage presets in Window > Color Panels > Gradients)");
    auto* menu = new QMenu(pick);
    pick->setMenu(menu);
    auto refresh = [this, pick, menu] {
        const QColor fg = m_settings->foreground, bg = m_settings->background;
        pick->setIcon(QIcon(QPixmap::fromImage(GradientLibrary::swatch(m_settings->gradientIndex, QSize(90, 18), fg, bg))));
        menu->clear();
        const auto& all = GradientLibrary::all();
        for (int i = 0; i < int(all.size()); ++i) {
            QAction* a = menu->addAction(QIcon(QPixmap::fromImage(GradientLibrary::swatch(i, QSize(64, 16), fg, bg))),
                                         all[size_t(i)].name);
            a->setCheckable(true);
            a->setChecked(i == m_settings->gradientIndex);
            connect(a, &QAction::triggered, this, [this, i, pick] {
                m_settings->gradientIndex = i;
                pick->setIcon(QIcon(QPixmap::fromImage(GradientLibrary::swatch(i, QSize(90, 18), m_settings->foreground,
                                                                               m_settings->background))));
            });
        }
        menu->addSeparator();
        menu->addAction("Edit Gradient…", this, [this] { editToolGradient(); });
        menu->setStyleSheet("QMenu { icon-size: 64px; }");
    };
    connect(menu, &QMenu::aboutToShow, this, refresh);
    refresh();
    m_refreshers.push_back(refresh);
    lay->addWidget(pick);
    lay->addWidget(vline(w));
    lay->addWidget(iconChoice(w, {gradientStyleIcon(0), gradientStyleIcon(1), gradientStyleIcon(2), gradientStyleIcon(3),
                                  gradientStyleIcon(4)},
                              {"Linear Gradient", "Radial Gradient", "Angle Gradient", "Reflected Gradient", "Diamond Gradient"},
                              &m_settings->gradientStyle, m_refreshers));
    lay->addWidget(vline(w));
    lay->addWidget(paintModeCombo(w, &m_settings->gradientMode, true, m_refreshers));
    lay->addWidget(intControl(w, "Opacity:", 1, 100, "%", &m_settings->gradientOpacity, true, m_refreshers));
    lay->addWidget(boolControl(w, "Reverse", &m_settings->gradientReverse, m_refreshers));
    lay->addWidget(boolControl(w, "Dither", &m_settings->gradientDither, m_refreshers));
    lay->addWidget(hintLabel("Drag to draw the gradient. Shift snaps the angle.", w));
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
    m_tfHint = hintLabel("Drag inside to move, outside to rotate. Shift: free scale. Alt: from the center. "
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

QWidget* OptionsBar::buildRelightPage()
{
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);
    lay->setSpacing(8);
    const Filters::Def* def = Filters::find("relight");
    if (def) {
        // Short labels for the bar; the light's position is dragged on the canvas.
        const QMap<QString, QString> shortName = {{"height", "Height:"}, {"brightness", "Brightness:"}, {"reach", "Reach:"},
                                                  {"ambient", "Darken Rest:"}, {"relief", "Relief:"}, {"smooth", "Smoothness:"}};
        for (const Filters::Param& prm : def->params) {
            if (prm.key == "x" || prm.key == "y")
                continue;
            if (prm.type == Filters::Param::Color) {
                auto* b = smallButton("Light Color…", w);
                connect(b, &QPushButton::clicked, this, [this] {
                    const QColor now = QColor::fromRgba(QRgb(quint32(m_settings->relight.value("color").toDouble(double(qRgb(255, 244, 225))))));
                    const QColor c = QColorDialog::getColor(now, this, "Light color");
                    if (!c.isValid())
                        return;
                    m_settings->relight["color"] = double(c.rgba());
                    emit relightRequested(0);
                });
                lay->addWidget(b);
                continue;
            }
            const QString key = prm.key;
            if (prm.type == Filters::Param::Bool) {
                // "Shape From Depth": only with the offline AI depth model.
                if (key == "depth" && !AiClient::hasTask(AiCatalog::kDepth))
                    continue;
                auto* cb = new QCheckBox(key == "depth" ? "Use Depth (AI)" : prm.label, w);
                cb->setToolTip("Let offline AI work out how near each part of the picture is, so the light falls on real shapes");
                cb->setChecked(m_settings->relight.value(key).toBool(prm.def != 0));
                connect(cb, &QCheckBox::toggled, this, [this, key](bool on) {
                    m_settings->relight[key] = on;
                    emit relightRequested(0);
                });
                m_refreshers.push_back([this, cb, key, prm] {
                    QSignalBlocker b(cb);
                    cb->setChecked(m_settings->relight.value(key).toBool(prm.def != 0));
                });
                lay->addWidget(cb);
                continue;
            }
            auto* f = new ScrubField(shortName.value(key, prm.label + ":"), int(prm.min), int(prm.max), prm.suffix, false, w);
            f->setValue(m_settings->relight.value(key).toInt(int(prm.def)));
            connect(f, &ScrubField::valueChanged, this, [this, key](int v) {
                m_settings->relight[key] = v;
                emit relightRequested(0);
            });
            m_refreshers.push_back([this, f, key, prm] {
                QSignalBlocker b(f);
                f->setValue(m_settings->relight.value(key).toInt(int(prm.def)));
            });
            lay->addWidget(f);
        }
    }
    lay->addSpacing(12);
    auto* cancel = smallButton("✕ Cancel", w);
    auto* commit = smallButton("✓ Apply", w);
    cancel->setToolTip("Cancel Relight (Esc)");
    commit->setToolTip("Apply Relight (Enter)");
    connect(cancel, &QPushButton::clicked, this, [this] { emit relightRequested(2); });
    connect(commit, &QPushButton::clicked, this, [this] { emit relightRequested(3); });
    lay->addWidget(cancel);
    lay->addWidget(commit);
    lay->addWidget(hintLabel("Drag the light; drag its ring to change its reach.", w));
    lay->addStretch();
    return w;
}

QWidget* OptionsBar::buildCagePage()
{
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);
    lay->setSpacing(10);
    QCheckBox* clear = boolControl(w, "Clear Original Area", &m_settings->cageClearOriginal, m_refreshers);
    clear->setToolTip("Make the area inside the original cage transparent, so only the bent copy shows");
    connect(clear, &QCheckBox::toggled, this, [this] { emit cageRequested(0); });
    lay->addWidget(clear);
    lay->addWidget(vline(w));
    auto* again = smallButton("Start Again", w);
    connect(again, &QPushButton::clicked, this, [this] { emit cageRequested(1); });
    lay->addWidget(again);
    lay->addSpacing(12);
    auto* cancel = smallButton("✕ Cancel", w);
    auto* commit = smallButton("✓ Apply", w);
    cancel->setToolTip("Cancel Cage Warp (Esc)");
    commit->setToolTip("Apply Cage Warp (Enter)");
    connect(cancel, &QPushButton::clicked, this, [this] { emit cageRequested(2); });
    connect(commit, &QPushButton::clicked, this, [this] { emit cageRequested(3); });
    lay->addWidget(cancel);
    lay->addWidget(commit);
    lay->addWidget(hintLabel("Click around an area to build the cage, click the first point to close it, then drag its points.", w));
    lay->addStretch();
    return w;
}

// Blur Gallery on the canvas: which blur a click adds, the selected pin's amount, the effects,
// and OK / Cancel (like the reference app's Blur Tools and Effects).
QWidget* OptionsBar::buildBlurGalleryPage()
{
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);
    lay->setSpacing(8);
    auto changed = [this] { emit blurGalleryRequested(0); };
    auto* group = new QButtonGroup(w);
    const QStringList kinds = {"Field", "Iris", "Tilt-Shift", "Path", "Spin"};
    const QStringList tips = {"Field Blur: blur that changes smoothly between pins",
                              "Iris Blur: sharp inside an ellipse, blurred outside",
                              "Tilt-Shift: a sharp band with blur above and below",
                              "Path Blur: motion along a curved path",
                              "Spin Blur: rotation blur inside an ellipse"};
    for (int i = 0; i < kinds.size(); ++i) {
        auto* b = new QToolButton(w);
        b->setText(kinds[i]);
        b->setToolTip(tips[i] + ". Click the image to add one.");
        b->setCheckable(true);
        b->setAutoRaise(true);
        b->setFocusPolicy(Qt::NoFocus);
        group->addButton(b, i);
        lay->addWidget(b);
    }
    connect(group, &QButtonGroup::idClicked, this, [this, changed](int id) {
        m_settings->blurKind = id;
        changed();
    });
    m_refreshers.push_back([this, group] {
        if (QAbstractButton* b = group->button(std::clamp(m_settings->blurKind, 0, 4)))
            b->setChecked(true);
    });
    lay->addWidget(vline(w));
    auto field = [&](const QString& label, int min, int max, const QString& suffix, int* value) {
        auto* f = new ScrubField(label, min, max, suffix, false, w);
        f->setValue(*value);
        connect(f, &ScrubField::valueChanged, this, [value, changed](int v) {
            *value = v;
            changed();
        });
        m_refreshers.push_back([f, value] {
            QSignalBlocker b(f);
            f->setValue(*value);
        });
        lay->addWidget(f);
        return f;
    };
    ScrubField* blur = field("Blur:", 0, 500, " px", &m_settings->blurValue);
    blur->setToolTip("The selected pin's blur (Spin: degrees, Path: speed). You can also turn the pin's ring.");
    field("Light Bokeh:", 0, 100, "%", &m_settings->blurBokeh)->setToolTip("Brightens highlights in blurred areas");
    field("Light Range:", 50, 99, "%", &m_settings->blurRange)->setToolTip("How bright a spot must be to bloom");
    field("Noise:", 0, 100, "%", &m_settings->blurNoise)->setToolTip("Adds grain back so blurred areas match the photo");
    lay->addWidget(vline(w));
    QCheckBox* preview = boolControl(w, "Preview", &m_settings->blurPreview, m_refreshers);
    preview->setToolTip("Show the blur (P)");
    connect(preview, &QCheckBox::toggled, this, changed);
    QCheckBox* pins = boolControl(w, "Pins", &m_settings->blurShowPins, m_refreshers);
    pins->setToolTip("Show the pins (H)");
    connect(pins, &QCheckBox::toggled, this, changed);
    lay->addWidget(preview);
    lay->addWidget(pins);
    auto* clear = smallButton("Remove All Pins", w);
    connect(clear, &QPushButton::clicked, this, [this] { emit blurGalleryRequested(1); });
    lay->addWidget(clear);
    lay->addSpacing(12);
    auto* cancel = smallButton("Cancel", w);
    auto* ok = smallButton("OK", w);
    cancel->setToolTip("Cancel the Blur Gallery (Esc)");
    ok->setToolTip("Apply the blur (Enter)");
    connect(cancel, &QPushButton::clicked, this, [this] { emit blurGalleryRequested(2); });
    connect(ok, &QPushButton::clicked, this, [this] { emit blurGalleryRequested(3); });
    lay->addWidget(cancel);
    lay->addWidget(ok);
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
                              : "Drag inside to move, outside to rotate. Shift: free scale. Alt: from the center. "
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
        b->setIcon(Icons::get(icon));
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
    if (id == ToolId::Plugin)
        return pluginPage();
    // Some styles have pages of their own for the main tools.
    const int style = Look::style();
    const bool brush = id == ToolId::Brush || id == ToolId::Pencil || id == ToolId::Eraser;
    const bool own = (brush && (style == UiStyle::Gimp || style == UiStyle::PaintNet)) || (id == ToolId::Move && style == UiStyle::Affinity);
    const int wanted = int(id) + (own ? 1000 * style : 0);
    for (auto& [key, w] : m_pages)
        if (key == wanted)
            return w;
    QWidget* w = nullptr;
    if (own)
        w = style == UiStyle::Gimp ? buildGimpBrushPage(id) : style == UiStyle::PaintNet ? buildPaintNetBrushPage(id) : buildAffinityMovePage();
    else switch (id) {
    case ToolId::Hand: w = buildZoomPage(false); break;
    case ToolId::RotateView: w = buildRotatePage(); break;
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
    case ToolId::WireBrush:
    case ToolId::Patch:
    case ToolId::ContentAwareMove: w = buildRetouchClickPage(id); break;
    case ToolId::RectMarquee: w = buildSelectionPage(0); break;
    case ToolId::Lasso: w = buildSelectionPage(1); break;
    case ToolId::PolyLasso: w = buildSelectionPage(2); break;
    case ToolId::MagneticLasso: w = buildSelectionPage(3); break;
    case ToolId::MagicWand: w = buildSelectionPage(4); break;
    case ToolId::QuickSelect: w = buildSelectionPage(5); break;
    case ToolId::ObjectSelect: w = buildSelectionPage(6); break;
    case ToolId::Move: w = buildMovePage(); break;
    case ToolId::Crop: w = buildCropPage(); break;
    case ToolId::PaintBucket: w = buildBucketPage(); break;
    case ToolId::Gradient: w = buildGradientPage(); break;
    case ToolId::Transform: w = buildTransformPage(); break;
    case ToolId::PuppetWarp: w = buildPuppetPage(); break;
    case ToolId::CageWarp: w = buildCagePage(); break;
    case ToolId::Relight: w = buildRelightPage(); break;
    case ToolId::BlurGallery: w = buildBlurGalleryPage(); break;
    case ToolId::Type: w = buildTypePage(); break;
    case ToolId::Pen: w = buildPenPage(false); break;
    case ToolId::Shape: w = buildPenPage(true); break;
    case ToolId::PathSelect: w = buildPathSelectPage(); break;
    case ToolId::ColorSampler: w = buildSamplerPage(); break;
    case ToolId::Ruler: w = buildRulerPage(); break;
    case ToolId::PerspectiveGuide: w = buildPerspectivePage(); break;
    case ToolId::Note: w = buildNotePage(); break;
    case ToolId::Count: w = buildCountPage(); break;
    case ToolId::PerspectiveCrop: w = buildPerspectiveCropPage(); break;
    case ToolId::Frame: w = buildFramePage(); break;
    case ToolId::Slice: w = buildSlicePage(false); break;
    case ToolId::SliceSelect: w = buildSlicePage(true); break;
    case ToolId::Artboard: w = buildArtboardPage(); break;
    case ToolId::ArtHistoryBrush: w = buildArtHistoryPage(); break;
    case ToolId::SelectionBrush: case ToolId::AdjustmentBrush: case ToolId::RemoveTool:
    case ToolId::ToneBrush: w = buildMaskBrushPage(id); break;
    case ToolId::AutoColor: w = buildAutoColorPage(); break;
    case ToolId::TileMap: w = buildTilePage(); break;
    case ToolId::PhotoText: w = buildPhotoTextPage(); break;
    case ToolId::Balloon: w = buildBalloonPage(); break;
    case ToolId::GradientMesh: w = buildMeshPage(); break;
    case ToolId::Animate: w = buildAnimatePage(); break;
    case ToolId::MyPaint: w = buildMyPaintPage(); break;
    case ToolId::ComicPanel: w = buildComicPage(); break;
    case ToolId::DrawingGuide: w = buildGuidePage(); break;
    default: w = buildPlaceholderPage(QString("The %1 is coming in Step 4.").arg(toolInfo(id).name)); break;
    }
    if (auto* box = qobject_cast<QBoxLayout*>(w->layout()))
        for (QLabel* l : w->findChildren<QLabel*>())
            if (l->property("pepHint").toBool())
                box->setStretchFactor(l, 1);
    m_stack->addWidget(w);
    m_pages.push_back({wanted, w});
    turnPage(w);
    return w;
}

// The settings of the plug-in tool in hand, one page for each.
QWidget* OptionsBar::pluginPage()
{
    const PyPlugins::Item* item = PyPlugins::Catalog::get().item(PyPlugins::currentTool());
    const QByteArray what = item ? item->id.toUtf8() + QJsonDocument(item->settings).toJson(QJsonDocument::Compact) : QByteArray();
    if (QWidget* w = m_pluginPages.value(what))
        return w;
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);
    if (item) {
        const QString id = item->id;
        auto save = [id](const QString& key, const QJsonValue& v) {
            QJsonObject s = PyPlugins::toolSettings(id);
            s[key] = v;
            PyPlugins::setToolSettings(id, s);
        };
        const Filters::Def def = PyPlugins::settingsDef(*item);
        for (const Filters::Param& prm : def.params) {
            const QString key = prm.key;
            auto now = [id, key] { return PyPlugins::toolSettings(id).value(key); };
            switch (prm.type) {
            case Filters::Param::Bool: {
                auto* c = new QCheckBox(prm.label, w);
                c->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
                c->setFocusPolicy(Qt::NoFocus);
                c->setChecked(now().toBool());
                connect(c, &QCheckBox::toggled, w, [save, key](bool on) { save(key, on); });
                lay->addWidget(c);
                break;
            }
            case Filters::Param::Choice: {
                lay->addWidget(new QLabel(prm.label + ":", w));
                auto* c = new QComboBox(w);
                c->setFocusPolicy(Qt::NoFocus);
                c->addItems(prm.choices);
                c->setCurrentIndex(now().toInt());
                connect(c, &QComboBox::currentIndexChanged, w, [save, key](int i) { save(key, i); });
                lay->addWidget(c);
                break;
            }
            case Filters::Param::Color: {
                lay->addWidget(new QLabel(prm.label + ":", w));
                auto* b = new QToolButton(w);
                b->setFocusPolicy(Qt::NoFocus);
                b->setIconSize(QSize(26, 14));
                b->setIcon(TypeUi::colorIcon(QColor(now().toString()), QSize(26, 14)));
                connect(b, &QToolButton::clicked, w, [this, b, now, save, key, label = prm.label] {
                    const QColor c = QColorDialog::getColor(QColor(now().toString()), this, label);
                    if (!c.isValid())
                        return;
                    save(key, c.name());
                    b->setIcon(TypeUi::colorIcon(c, QSize(26, 14)));
                });
                lay->addWidget(b);
                break;
            }
            case Filters::Param::Seed: {
                auto* b = smallButton(prm.label, w);
                connect(b, &QPushButton::clicked, w, [save, key] { save(key, double(QRandomGenerator::global()->bounded(1, 1000000000))); });
                lay->addWidget(b);
                break;
            }
            case Filters::Param::Text:
            case Filters::Param::File:
            case Filters::Param::Folder: {
                lay->addWidget(new QLabel(prm.label + ":", w));
                auto* e = new QLineEdit(now().toString(), w);
                e->setMinimumWidth(120);
                e->setMaximumWidth(260);
                connect(e, &QLineEdit::editingFinished, w, [save, key, e] { save(key, e->text()); });
                lay->addWidget(e);
                break;
            }
            case Filters::Param::Double: { // (the number fields of the bar only know whole numbers)
                lay->addWidget(new QLabel(prm.label + ":", w));
                auto* s = new QDoubleSpinBox(w);
                s->setDecimals(prm.decimals);
                s->setRange(prm.min, prm.max);
                s->setSingleStep((prm.max - prm.min) / 50);
                s->setSuffix(prm.suffix);
                s->setKeyboardTracking(false);
                s->setValue(now().toDouble());
                connect(s, qOverload<double>(&QDoubleSpinBox::valueChanged), w, [save, key](double v) { save(key, v); });
                lay->addWidget(s);
                break;
            }
            default: {
                auto* f = new ScrubField(prm.label + ":", int(prm.min), int(prm.max), prm.suffix, true, w);
                f->setDefaultValue(int(prm.def));
                f->setValue(int(std::lround(now().toDouble())));
                connect(f, &ScrubField::valueChanged, w, [save, key](int v) { save(key, v); });
                lay->addWidget(f);
                break;
            }
            }
        }
        const QString hint = item->hint.isEmpty() ? item->about.section('\n', 0, 0) : item->hint;
        if (!hint.isEmpty())
            lay->addWidget(hintLabel(hint, w), 1);
        else
            lay->addStretch();
    } else {
        lay->addWidget(hintLabel("This plug-in is turned off.", w), 1);
    }
    m_stack->addWidget(w);
    m_pluginPages.insert(what, w);
    m_pages.push_back({-1 - int(m_pluginPages.size()), w});
    turnPage(w);
    return w;
}

void OptionsBar::turnPage(QWidget* w)
{
    for (ScrubField* f : w->findChildren<ScrubField*>())
        if (!f->property("pepOwnWidth").toBool())
            f->setBarWidth(OptionLayout::s_vertical ? -1 : 0);
    for (QLabel* l : w->findChildren<QLabel*>())
        if (l->property("pepHint").toBool())
            l->setWordWrap(OptionLayout::s_vertical);
    if (w->layout())
        w->layout()->invalidate();
}

void OptionsBar::applyLook()
{
    const bool inPanel = Look::style() == UiStyle::Gimp || Look::style() == UiStyle::Krita;
    OptionLayout::s_vertical = inPanel;
    for (auto& [key, w] : m_pages) {
        turnPage(w);
        // Another style's own pages must not make the bar wider than the window: it would leave the options out.
        const bool other = key >= 1000 && key / 1000 != Look::style();
        w->setSizePolicy(other ? QSizePolicy::Ignored : QSizePolicy::Preferred, QSizePolicy::Preferred);
    }
    for (QAction* a : m_barParts)
        a->setVisible(Look::standard());
    m_toolLabel->setVisible(Look::style() == UiStyle::PaintNet);
    widgetForAction(m_toolLabel)->setContentsMargins(6, 0, 0, 0);
    setMinimumHeight(Look::standard() ? 43 : Theme::touch(Look::style() == UiStyle::PaintNet ? 28 : 31));
    setMaximumHeight(Look::standard() ? QWIDGETSIZE_MAX : minimumHeight());
    // The slim rows: pages are fitted in, however tall the tallest one would like to be.
    m_holder->setMinimumHeight(Look::standard() ? 0 : minimumHeight() - 2);
    m_holder->setMaximumHeight(Look::standard() ? QWIDGETSIZE_MAX : minimumHeight() - 2);
    m_stack->setMinimumHeight(Look::standard() ? 0 : 1);
    if (!inPanel && m_stack->parentWidget() != m_holder) {
        m_holder->layout()->addWidget(m_stack);
        m_stack->setMinimumSize(0, 0);
        m_stack->setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
        m_stack->show();
        m_stack->setMinimumHeight(Look::standard() ? 0 : 1);
        // The bar put its empty place away while the options were in a panel, and wouldn't look at it again by itself.
        m_holder->layout()->activate();
        m_holder->show();
        layout()->invalidate();
        layout()->activate();
    }
    m_stack->setCurrentWidget(page(m_tool));
    refresh();
}

int OptionsBar::pageHeight(int width) const
{
    const QWidget* w = m_stack->currentWidget();
    return w && w->layout() ? w->layout()->totalHeightForWidth(width) : 40;
}

void OptionsBar::setTool(ToolId id)
{
    const ToolInfo& info = toolInfo(id);
    m_tool = id;
    m_toolIcon->setIcon(Icons::get(info.iconPath));
    m_toolIcon->setToolTip(info.name + ": tool presets");
    m_stack->setCurrentWidget(page(id));
    emit pageChanged();
}

void OptionsBar::setToolIcon(const QString& iconPath, const QString& name)
{
    m_toolIcon->setIcon(Icons::get(iconPath));
    m_toolIcon->setToolTip(name + ": tool presets");
}

void OptionsBar::refresh()
{
    for (auto& f : m_refreshers)
        f();
    if (OptionLayout::s_vertical)
        emit pageChanged(); // (rows may have come or gone)
}

void OptionsBar::fillPresetMenu(QMenu* menu)
{
    menu->clear();
    const ToolId tool = m_tool;
    const auto presets = ToolPresets::forTool(tool);
    if (presets.empty())
        menu->addAction("No presets for this tool yet")->setEnabled(false);
    for (const auto& p : presets)
        menu->addAction(Icons::get(toolInfo(tool).iconPath), p.name, this, [this, p] { applyToolPreset(p.name, p.tool); });
    menu->addSeparator();
    menu->addAction("New Tool Preset…", this, &OptionsBar::newPreset);
    if (!presets.empty()) {
        QMenu* del = menu->addMenu("Delete Tool Preset");
        for (const auto& p : presets)
            del->addAction(p.name, this, [this, p] {
                ToolPresets::remove(p.name, p.tool);
                emit toolPresetsChanged();
            });
    }
    menu->addAction("Reset Tool", this, &OptionsBar::resetTool);
}

void OptionsBar::newPreset()
{
    bool ok = false;
    const QString name = QInputDialog::getText(this, "New Tool Preset", "Name:", QLineEdit::Normal,
                                               toolInfo(m_tool).name + " " + QString::number(ToolPresets::forTool(m_tool).size() + 1), &ok);
    if (!ok || name.trimmed().isEmpty())
        return;
    ToolPresets::save(name.trimmed(), m_tool, *m_settings);
    emit toolPresetsChanged();
}

// Back to the built-in options for this tool's family.
void OptionsBar::resetTool()
{
    ToolSettings fresh;
    fresh.foreground = m_settings->foreground;
    fresh.background = m_settings->background;
    ToolPresets::Preset p{QString(), m_tool, ToolPresets::capture(m_tool, fresh)};
    ToolPresets::apply(p, *m_settings);
    refresh();
    emit toolSettingsReplaced();
}

void OptionsBar::presetCommand(const QString& what, QWidget* under)
{
    if (what == "save")
        return newPreset();
    if (what == "reset")
        return resetTool();
    QMenu menu(this);
    const auto presets = ToolPresets::forTool(m_tool);
    if (presets.empty())
        menu.addAction("No presets for this tool yet")->setEnabled(false);
    for (const auto& p : presets)
        menu.addAction(p.name, this, [this, p, what] {
            if (what == "restore")
                return applyToolPreset(p.name, p.tool);
            ToolPresets::remove(p.name, p.tool);
            emit toolPresetsChanged();
        });
    menu.exec(under->mapToGlobal(QPoint(0, -menu.sizeHint().height())));
}

void OptionsBar::applyToolPreset(const QString& name, ToolId tool)
{
    for (const auto& p : ToolPresets::forTool(tool))
        if (p.name == name) {
            ToolPresets::apply(p, *m_settings);
            refresh();
            emit toolSettingsReplaced();
            return;
        }
}

// ------------------------------------------------------------------ pages of the other workspace styles

namespace {
QWidget* rowOf(QWidget* parent, std::initializer_list<QWidget*> list, int stretch)
{
    auto* w = new QWidget(parent);
    w->setProperty("pepRow", true); // as wide as the panel
    auto* lay = new QHBoxLayout(w);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(3);
    int i = 0;
    for (QWidget* x : list) {
        x->setParent(w);
        lay->addWidget(x, i++ == stretch ? 1 : 0);
    }
    return w;
}

QLabel* heading(const QString& text, QWidget* parent)
{
    auto* l = new QLabel(text, parent);
    l->setStyleSheet("font-weight: bold; padding-top: 3px;");
    l->setProperty("pepHint", true); // a row of its own
    return l;
}
} // namespace

// The paint tools' options as GIMP lists them.
QWidget* OptionsBar::buildGimpBrushPage(ToolId id)
{
    BrushParams& bp = PaintTool::paramsFor(m_settings, id);
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);
    auto changed = [this] { emit brushPicked(); };
    auto resetButton = [this, w](const QString& tip, std::function<void()> what) {
        auto* b = new QToolButton(w);
        b->setIcon(Icons::get(":/looks/common/reset.svg"));
        b->setIconSize(QSize(15, 15));
        b->setAutoRaise(true);
        b->setFocusPolicy(Qt::NoFocus);
        b->setToolTip(tip);
        connect(b, &QToolButton::clicked, this, [this, what] {
            what();
            refresh();
            emit brushPicked();
        });
        return b;
    };
    auto slider = [&](const QString& label, int min, int max, const QString& suffix, int* value, int normal, int sliderMax = 0) {
        auto* f = static_cast<ScrubField*>(intControl(w, label, min, max, suffix, value, true, m_refreshers));
        f->setDefaultValue(normal);
        if (sliderMax)
            f->setSliderMax(sliderMax);
        connect(f, &ScrubField::valueChanged, this, changed);
        lay->addWidget(rowOf(w, {f, resetButton("Back to " + QString::number(normal) + suffix, [value, normal] { *value = normal; })}, 0));
    };
    if (id != ToolId::Eraser) {
        auto* mode = paintModeCombo(w, &m_settings->paintMode, true, m_refreshers);
        lay->addWidget(rowOf(w, {new QLabel("Mode", w), mode, resetButton("Back to Normal", [this] { m_settings->paintMode = 1; })}, 1));
    }
    slider("Opacity", 1, 100, "", &bp.opacity, 100);
    auto* picker = new BrushPicker(&bp, m_settings, w);
    picker->setCard(38);
    connect(picker, &BrushPicker::changed, this, &OptionsBar::brushPicked);
    auto* name = new QLabel(w);
    name->setTextFormat(Qt::RichText);
    name->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    picker->setStyleSheet("/*color*/QToolButton { background: white; border: 1px solid #1e1e1e; border-radius: 3px; }");
    m_refreshers.push_back([this, picker, name] {
        picker->refresh();
        name->setText("Brush<br><b>" + (m_settings->tip.name.isEmpty() ? QString("Round") : m_settings->tip.name.toHtmlEscaped()) + "</b>");
    });
    auto* edit = new QToolButton(w);
    edit->setIcon(Icons::get(":/icons/brush-settings.svg"));
    edit->setToolTip("Brush Settings");
    edit->setAutoRaise(true);
    connect(edit, &QToolButton::clicked, this, &OptionsBar::brushSettingsRequested);
    lay->addWidget(rowOf(w, {picker, name, edit}, 1));
    slider("Size", 1, 5000, "", &bp.size, id == ToolId::Pencil ? 1 : 30, 1000);
    slider("Aspect Ratio", 1, 100, "%", &m_settings->tip.roundness, 100);
    slider("Angle", -180, 180, "", &m_settings->tip.angle, 0);
    slider("Spacing", 1, 1000, "", &m_settings->tip.spacing, 25, 200);
    slider("Hardness", 0, 100, "", &bp.hardness, 80);
    if (id != ToolId::Pencil)
        slider("Force", 1, 100, "", &bp.flow, 100);

    // What the pen's pressure does.
    lay->addWidget(heading("Dynamics", w));
    auto* dynamics = new QComboBox(w);
    dynamics->addItems({"Dynamics Off", "Pressure Size", "Pressure Opacity", "Pressure Size and Opacity"});
    dynamics->setFocusPolicy(Qt::NoFocus);
    dynamics->setToolTip("What pressing the pen harder changes");
    connect(dynamics, &QComboBox::activated, this, [this, changed](int i) {
        m_settings->pressureSize = i & 1;
        m_settings->pressureOpacity = i & 2;
        changed();
    });
    m_refreshers.push_back([this, dynamics] {
        QSignalBlocker b(dynamics);
        dynamics->setCurrentIndex((m_settings->pressureSize ? 1 : 0) + (m_settings->pressureOpacity ? 2 : 0));
    });
    lay->addWidget(dynamics);
    lay->addWidget(heading("Fade Options", w));
    auto check = [&](const QString& text, const QString& tip, std::function<bool()> get, std::function<void(bool)> set) {
        auto* c = new QCheckBox(text, w);
        c->setToolTip(tip);
        c->setFocusPolicy(Qt::NoFocus);
        connect(c, &QCheckBox::clicked, this, [set, changed](bool on) {
            set(on);
            changed();
        });
        m_refreshers.push_back([c, get] { c->setChecked(get()); });
        lay->addWidget(c);
    };
    ToolSettings* st = m_settings;
    check("Fade out", "The stroke gets thinner to nothing after the fade length", [st] { return st->dyn.shapeOn && st->dyn.sizeControl == 2; },
          [st](bool on) {
              st->dyn.shapeOn = on || st->dyn.sizeJitter || st->dyn.angleJitter;
              st->dyn.sizeControl = on ? 2 : 1;
          });
    slider("Fade length", 1, 1000, " steps", &m_settings->dyn.fadeSteps, 25, 200);
    if (id != ToolId::Eraser) {
        lay->addWidget(heading("Color Options", w));
        auto* color = new QComboBox(w);
        color->addItems({"Foreground color", "FG to BG, at random", "FG to BG, along the stroke", "FG to BG, by pressure"});
        color->setFocusPolicy(Qt::NoFocus);
        connect(color, &QComboBox::activated, this, [st, changed](int i) {
            st->dyn.colorOn = i > 0;
            st->dyn.fgBgJitter = i == 1 ? 100 : 0;
            st->dyn.fgBgControl = i == 2 ? 2 : i == 3 ? 1 : 0;
            changed();
        });
        m_refreshers.push_back([st, color] {
            QSignalBlocker b(color);
            color->setCurrentIndex(!st->dyn.colorOn ? 0 : st->dyn.fgBgControl == 2 ? 2 : st->dyn.fgBgControl == 1 ? 3 : st->dyn.fgBgJitter ? 1 : 0);
        });
        lay->addWidget(color);
    }
    check("Apply Jitter", "Scatters the brush along the stroke", [st] { return st->dyn.scatterOn; }, [st](bool on) {
        st->dyn.scatterOn = on;
        if (on && !st->dyn.scatter)
            st->dyn.scatter = 50;
    });
    check("Smooth stroke", "Steadies the hand", [st] { return st->dyn.smoothingOn && st->dyn.smoothing > 0; }, [st](bool on) {
        st->dyn.smoothingOn = true;
        st->dyn.smoothing = on ? 40 : 0;
    });
    check("Pulled string", "The brush only moves when the pointer pulls the string tight", [st] { return st->dyn.pulledString; },
          [st](bool on) { st->dyn.pulledString = on; });
    check("Incremental", "Paint keeps building up while you hold still", [st] { return st->dyn.buildup; }, [st](bool on) { st->dyn.buildup = on; });
    lay->addWidget(symmetryButton(w));
    lay->addWidget(perspectiveButton(w));
    refresh();
    return w;
}

// Brush size, hardness, spacing and fill, as Paint.NET has them in its second row.
QWidget* OptionsBar::buildPaintNetBrushPage(ToolId id)
{
    BrushParams& bp = PaintTool::paramsFor(m_settings, id);
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);
    lay->setSpacing(7);
    auto field = [&](const QString& label, int min, int max, const QString& suffix, int* value, int width, int sliderMax = 0) {
        auto* f = static_cast<ScrubField*>(intControl(w, label, min, max, suffix, value, true, m_refreshers));
        f->setProperty("pepOwnWidth", true);
        if (sliderMax)
            f->setSliderMax(sliderMax);
        f->setBarWidth(width);
        connect(f, &ScrubField::valueChanged, this, [this] { emit brushPicked(); });
        lay->addWidget(f);
    };
    lay->addWidget(vline(w));
    field("Brush size:", 1, 5000, "", &bp.size, 76, 1000);
    if (id != ToolId::Pencil)
        field("Hardness:", 0, 100, "%", &bp.hardness, 174);
    field("Spacing:", 1, 1000, "%", &m_settings->tip.spacing, 174, 200);
    if (id == ToolId::Eraser) {
        field("Opacity:", 1, 100, "%", &bp.opacity, 100);
    } else {
        lay->addWidget(vline(w));
        lay->addWidget(new QLabel("Fill:", w));
        auto* fill = new QComboBox(w);
        fill->setFocusPolicy(Qt::NoFocus);
        fill->addItem("Solid Color");
        for (const Pattern& p : Patterns::all())
            fill->addItem(p.name);
        fill->setFixedWidth(121);
        fill->setToolTip("Paint plain, or through a pattern");
        connect(fill, &QComboBox::activated, this, [this](int i) {
            m_settings->dyn.textureOn = i > 0;
            if (i > 0)
                m_settings->dyn.pattern = i - 1;
            emit brushPicked();
        });
        m_refreshers.push_back([this, fill] {
            QSignalBlocker b(fill);
            fill->setCurrentIndex(m_settings->dyn.textureOn ? std::min(m_settings->dyn.pattern + 1, fill->count() - 1) : 0);
        });
        lay->addWidget(fill);
    }
    lay->addWidget(vline(w));
    auto* picker = new BrushPicker(&bp, m_settings, w);
    connect(picker, &BrushPicker::changed, this, &OptionsBar::brushPicked);
    m_refreshers.push_back([picker] { picker->refresh(); });
    picker->setCard(22);
    lay->addWidget(picker);
    lay->addWidget(toggleButton(w, ":/icons/pressure-size.svg", "Pen pressure controls size", &m_settings->pressureSize, m_refreshers));
    lay->addWidget(toggleButton(w, ":/icons/pressure-opacity.svg", "Pen pressure controls opacity", &m_settings->pressureOpacity, m_refreshers));
    if (id != ToolId::Eraser) {
        auto* flask = new QLabel(w);
        flask->setPixmap(Icons::get(":/looks/common/flask.svg").pixmap(17, 17));
        lay->addWidget(flask);
        auto* mode = paintModeCombo(w, &m_settings->paintMode, true, m_refreshers);
        mode->setStyleSheet("QComboBox { border: 1px solid transparent; background: transparent; }");
        mode->setToolTip("Blending mode");
        lay->addWidget(mode);
    }
    lay->addWidget(symmetryButton(w));
    lay->addStretch();
    refresh();
    return w;
}

// What Affinity's context bar shows while nothing is being drawn.
QWidget* OptionsBar::buildAffinityMovePage()
{
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);
    lay->setSpacing(8);
    auto* what = new QLabel("No Selection", w);
    what->setObjectName("ContextWhat");
    m_refreshers.push_back([this, what] {
        const Document* d = docProvider ? docProvider() : nullptr;
        const Layer* l = d ? d->activeLayer() : nullptr;
        what->setText(!l ? QString("No Selection") : what->fontMetrics().elidedText(l->name, Qt::ElideRight, 160));
    });
    lay->addWidget(what);
    lay->addWidget(vline(w));
    lay->addWidget(boolControl(w, "Auto-select:", &m_settings->moveAutoSelect, m_refreshers));
    lay->addWidget(iconChoice(w, {Icons::get(":/icons/move.svg"), Icons::get(":/icons/folder.svg")}, {"Select layers", "Select groups"},
                              &m_settings->moveAutoSelectGroup, m_refreshers));
    lay->addWidget(vline(w));
    auto command = [this, w, lay](const QString& text, const QString& id, const QString& tip) {
        QPushButton* b = smallButton(text, w);
        b->setToolTip(tip);
        connect(b, &QPushButton::clicked, this, [this, id] { emit commandRequested(id); });
        lay->addWidget(b);
    };
    command("Document Setup…", "Image/Image Size", "Size and resolution of the document");
    lay->addWidget(vline(w));
    command("App Settings…", "Edit/Preferences/General", "The program's preferences");
    lay->addWidget(vline(w));
    lay->addWidget(toggleButton(w, ":/looks/common/transform.svg", "Show transform controls", &m_settings->moveShowTransform, m_refreshers));
    lay->addWidget(vline(w));
    static const char* tips[8] = {"Align left edges", "Align horizontal centers", "Align right edges", "Align top edges", "Align vertical centers",
                                  "Align bottom edges", "Distribute horizontal spacing", "Distribute vertical spacing"};
    for (int i = 0; i < 8; ++i) {
        auto* b = new QToolButton(w);
        const int what2 = i < 6 ? i : i + 6;
        b->setIcon(alignIcon(what2));
        b->setIconSize(QSize(18, 18));
        b->setAutoRaise(true);
        b->setFocusPolicy(Qt::NoFocus);
        b->setToolTip(tips[i]);
        connect(b, &QToolButton::clicked, this, [this, what2] { emit alignRequested(what2); });
        lay->addWidget(b);
    }
    lay->addStretch();
    refresh();
    return w;
}

// ------------------------------------------------------------------ measuring and marking tools

QWidget* OptionsBar::buildSamplerPage()
{
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);
    lay->addWidget(comboControl(w, "Sample Size:", {"Point Sample", "3 by 3 Average", "5 by 5 Average"}, &m_settings->samplerSize,
                                m_refreshers));
    auto* clear = smallButton("Clear All", w);
    connect(clear, &QPushButton::clicked, this, [this] { emit annotationRequested("clearSamplers"); });
    lay->addWidget(clear);
    lay->addWidget(hintLabel("Click to add up to 10 sample points (their colors show in the Info panel). Drag to move, Alt+click to delete.", w));
    lay->addStretch();
    return w;
}

QWidget* OptionsBar::buildRulerPage()
{
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);
    auto* readout = new QLabel(w);
    readout->setMinimumWidth(420);
    auto sync = [this, readout] {
        Document* d = docProvider ? docProvider() : nullptr;
        if (!d) {
            readout->clear();
            return;
        }
        const Annotations::Data a = Annotations::load(d);
        if (!a.hasRuler) {
            readout->setText("X:  Y:  W:  H:  A:  L1:  L2:");
            return;
        }
        const double w = a.r1.x() - a.r0.x(), h = a.r1.y() - a.r0.y();
        readout->setText(QString("X: %1  Y: %2  W: %3  H: %4  A: %5°  L1: %6  L2: %7")
                             .arg(a.r0.x(), 0, 'f', 1).arg(a.r0.y(), 0, 'f', 1).arg(w, 0, 'f', 1).arg(h, 0, 'f', 1)
                             .arg(Annotations::rulerAngle(a), 0, 'f', 1).arg(Annotations::rulerLength(a), 0, 'f', 1)
                             .arg(a.protractor ? QString::number(Annotations::rulerLength(a, 2), 'f', 1) : QString()));
    };
    sync();
    m_refreshers.push_back(sync);
    lay->addWidget(readout);
    lay->addWidget(vline(w));
    auto* straighten = smallButton("Straighten Layer", w);
    straighten->setToolTip("Rotates the picture so the ruler line becomes level (drag the ruler along something that should be straight)");
    auto* clear = smallButton("Clear", w);
    auto* record = smallButton("Record Measurement", w);
    connect(straighten, &QPushButton::clicked, this, [this] { emit annotationRequested("straighten"); });
    connect(clear, &QPushButton::clicked, this, [this] { emit annotationRequested("clearRuler"); });
    connect(record, &QPushButton::clicked, this, [this] { emit annotationRequested("recordRuler"); });
    lay->addWidget(straighten);
    lay->addWidget(clear);
    lay->addWidget(record);
    lay->addStretch();
    return w;
}

QWidget* OptionsBar::buildNotePage()
{
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);
    lay->addWidget(new QLabel("Author:", w));
    auto* author = new QLineEdit(w);
    author->setFixedWidth(140);
    author->setText(m_settings->noteAuthor);
    connect(author, &QLineEdit::textChanged, this, [this](const QString& t) { m_settings->noteAuthor = t; });
    lay->addWidget(author);
    auto* color = new QToolButton(w);
    color->setToolTip("Note color");
    auto paint = [this, color] {
        QPixmap pm(18, 18);
        pm.fill(m_settings->noteColor);
        color->setIcon(QIcon(pm));
    };
    paint();
    connect(color, &QToolButton::clicked, this, [this, paint] {
        const QColor c = QColorDialog::getColor(m_settings->noteColor, this, "Note color");
        if (c.isValid()) {
            m_settings->noteColor = c;
            paint();
        }
    });
    lay->addWidget(color);
    auto* clear = smallButton("Clear All", w);
    connect(clear, &QPushButton::clicked, this, [this] { emit annotationRequested("clearNotes"); });
    auto* panel = smallButton("Notes Panel", w);
    connect(panel, &QPushButton::clicked, this, [this] { emit annotationRequested("showNotes"); });
    lay->addWidget(clear);
    lay->addWidget(panel);
    lay->addWidget(hintLabel("Click to add a note. Drag a note to move it, Alt+click to delete it.", w));
    lay->addStretch();
    return w;
}

QWidget* OptionsBar::buildCountPage()
{
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);
    auto* count = new QLabel(w);
    count->setMinimumWidth(70);
    auto* groups = new QComboBox(w);
    groups->setFocusPolicy(Qt::NoFocus);
    groups->setMinimumWidth(140);
    auto* color = new QToolButton(w);
    color->setToolTip("Count group color");
    auto* marker = new ScrubField("Marker Size:", 1, 10, "", true, w);
    auto* label = new ScrubField("Label Size:", 8, 72, "", true, w);
    auto sync = [this, count, groups, color, marker, label] {
        Document* d = docProvider ? docProvider() : nullptr;
        QSignalBlocker b(groups);
        groups->clear();
        if (!d) {
            count->setText("Count: 0");
            return;
        }
        const Annotations::Data a = Annotations::load(d);
        for (const auto& g : a.counts)
            groups->addItem(g.name);
        groups->setCurrentIndex(a.currentCount);
        const auto& g = a.counts[size_t(a.currentCount)];
        count->setText(QString("Count: %1").arg(g.points.size()));
        QPixmap pm(18, 18);
        pm.fill(g.color);
        color->setIcon(QIcon(pm));
        marker->setValue(g.markerSize);
        label->setValue(g.labelSize);
    };
    sync();
    m_refreshers.push_back(sync);
    auto edit = [this, sync](const std::function<void(Annotations::Data&)>& fn) {
        Document* d = docProvider ? docProvider() : nullptr;
        if (!d)
            return;
        Annotations::Data a = Annotations::load(d);
        fn(a);
        Annotations::save(d, a);
        sync();
    };
    connect(groups, &QComboBox::currentIndexChanged, this, [edit](int i) {
        edit([i](Annotations::Data& a) { a.currentCount = std::clamp(i, 0, int(a.counts.size()) - 1); });
    });
    connect(color, &QToolButton::clicked, this, [this, edit] {
        const QColor c = QColorDialog::getColor(Qt::blue, this, "Count group color");
        if (c.isValid())
            edit([c](Annotations::Data& a) { a.counts[size_t(a.currentCount)].color = c; });
    });
    connect(marker, &ScrubField::valueChanged, this, [edit](int v) { edit([v](Annotations::Data& a) { a.counts[size_t(a.currentCount)].markerSize = v; }); });
    connect(label, &ScrubField::valueChanged, this, [edit](int v) { edit([v](Annotations::Data& a) { a.counts[size_t(a.currentCount)].labelSize = v; }); });
    auto* add = new QToolButton(w);
    add->setText("+");
    add->setToolTip("New count group");
    connect(add, &QToolButton::clicked, this, [edit] {
        edit([](Annotations::Data& a) {
            Annotations::CountGroup g;
            g.name = QString("Count Group %1").arg(a.counts.size() + 1);
            static const QColor colors[] = {QColor(0x2a, 0x8c, 0xff), QColor(0xe0, 0x30, 0x30), QColor(0x2a, 0xb0, 0x40),
                                            QColor(0xf0, 0xa0, 0x10), QColor(0xa0, 0x40, 0xe0)};
            g.color = colors[a.counts.size() % 5];
            a.counts.push_back(g);
            a.currentCount = int(a.counts.size()) - 1;
        });
    });
    auto* vis = new QToolButton(w);
    vis->setIcon(Icons::get(":/icons/eye.svg"));
    vis->setToolTip("Show or hide this count group");
    connect(vis, &QToolButton::clicked, this, [edit] {
        edit([](Annotations::Data& a) { a.counts[size_t(a.currentCount)].visible = !a.counts[size_t(a.currentCount)].visible; });
    });
    auto* del = new QToolButton(w);
    del->setIcon(Icons::get(":/icons/trash.svg"));
    del->setToolTip("Delete this count group");
    connect(del, &QToolButton::clicked, this, [edit] {
        edit([](Annotations::Data& a) {
            a.counts.erase(a.counts.begin() + a.currentCount);
            if (a.counts.empty())
                a.counts.push_back(Annotations::CountGroup());
            a.currentCount = 0;
        });
    });
    auto* clear = smallButton("Clear", w);
    connect(clear, &QPushButton::clicked, this, [edit] { edit([](Annotations::Data& a) { a.counts[size_t(a.currentCount)].points.clear(); }); });
    auto* record = smallButton("Record", w);
    record->setToolTip("Add this count to the Measurement Log");
    connect(record, &QPushButton::clicked, this, [this] { emit annotationRequested("recordCount"); });
    lay->addWidget(count);
    lay->addWidget(groups);
    lay->addWidget(vis);
    lay->addWidget(add);
    lay->addWidget(del);
    lay->addWidget(clear);
    lay->addWidget(color);
    lay->addWidget(marker);
    lay->addWidget(label);
    lay->addWidget(record);
    lay->addStretch();
    return w;
}

QWidget* OptionsBar::buildPerspectiveCropPage()
{
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);
    auto* fw = new QDoubleSpinBox(w);
    auto* fh = new QDoubleSpinBox(w);
    for (auto* f : {fw, fh}) {
        f->setRange(0, 30000);
        f->setDecimals(0);
        f->setSpecialValueText("auto");
        f->setButtonSymbols(QAbstractSpinBox::NoButtons);
        f->setFixedWidth(60);
    }
    auto sync = [this, fw, fh] {
        QSignalBlocker b1(fw), b2(fh);
        fw->setValue(m_settings->cropRatioMode == 1 ? m_settings->cropW : 0);
        fh->setValue(m_settings->cropRatioMode == 1 ? m_settings->cropH : 0);
    };
    sync();
    m_refreshers.push_back(sync);
    auto set = [this, fw, fh] {
        m_settings->cropRatioMode = (fw->value() > 0 && fh->value() > 0) ? 1 : 0;
        m_settings->cropW = fw->value();
        m_settings->cropH = fh->value();
    };
    connect(fw, &QDoubleSpinBox::valueChanged, this, set);
    connect(fh, &QDoubleSpinBox::valueChanged, this, set);
    lay->addWidget(new QLabel("W:", w));
    lay->addWidget(fw);
    lay->addWidget(new QLabel("H:", w));
    lay->addWidget(fh);
    auto* front = smallButton("Front Image", w);
    front->setToolTip("Use the current picture's size for the result");
    connect(front, &QPushButton::clicked, this, [this, fw, fh] {
        if (Document* d = docProvider ? docProvider() : nullptr) {
            fw->setValue(d->width());
            fh->setValue(d->height());
        }
    });
    auto* clear = smallButton("Clear", w);
    connect(clear, &QPushButton::clicked, this, [fw, fh] {
        fw->setValue(0);
        fh->setValue(0);
    });
    lay->addWidget(front);
    lay->addWidget(clear);
    lay->addWidget(vline(w));
    auto* commit = smallButton("✓ Crop", w);
    auto* cancel = smallButton("✕ Cancel", w);
    connect(commit, &QPushButton::clicked, this, &OptionsBar::cropCommitRequested);
    connect(cancel, &QPushButton::clicked, this, &OptionsBar::cropCancelRequested);
    lay->addWidget(commit);
    lay->addWidget(cancel);
    lay->addWidget(hintLabel("Drag a box, move its corners onto a slanted rectangle (a sign, a page, a building), then press Enter.", w));
    lay->addStretch();
    return w;
}

QWidget* OptionsBar::buildFramePage()
{
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);
    auto shapeIcon = [](bool ellipse) {
        QPixmap pm(36, 36);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(Look::ui(QColor(0xd8, 0xd8, 0xd8)), 2.4));
        if (ellipse) p.drawEllipse(QRectF(6, 9, 24, 18)); else p.drawRect(QRectF(6, 9, 24, 18));
        return QIcon(pm);
    };
    lay->addWidget(iconChoice(w, {shapeIcon(false), shapeIcon(true)}, {"Rectangular frame", "Elliptical frame"},
                              &m_settings->frameShape, m_refreshers));
    lay->addWidget(hintLabel("Drag to make a frame. Paste (Ctrl+V) or File > Place while a frame is selected puts the picture inside it.", w));
    lay->addStretch();
    return w;
}

// A button that hands a command to the main window ("web:..." = MainWindow::webCommand).
QPushButton* OptionsBar::commandButton(const QString& text, const QString& what, const QString& tip, QWidget* parent)
{
    QPushButton* b = smallButton(text, parent);
    b->setToolTip(tip);
    connect(b, &QPushButton::clicked, this, [this, what] { emit annotationRequested(what); });
    return b;
}

QWidget* OptionsBar::buildSlicePage(bool select)
{
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);
    if (select) {
        lay->addWidget(commandButton("Slice Options…", "web:sliceOptions", "Name, link, text and picture format of the chosen slice (or double-click it)", w));
        lay->addWidget(commandButton("Promote", "web:promoteSlice", "Turn an automatic or layer based slice into one you can move and resize", w));
        lay->addWidget(commandButton("Divide…", "web:divideSlice", "Split the chosen slice into equal parts", w));
        lay->addWidget(commandButton("To Front", "web:sliceFront", "Put the slice on top of the ones it overlaps", w));
        lay->addWidget(commandButton("To Back", "web:sliceBack", "Put the slice below the ones it overlaps", w));
        lay->addWidget(commandButton("Hide / Show Auto Slices", "web:autoSlices", "The dotted slices that fill the rest of the page", w));
    } else {
        lay->addWidget(comboControl(w, "Style:", {"Normal", "Fixed Aspect Ratio", "Fixed Size"}, &m_settings->sliceStyle, m_refreshers));
        lay->addWidget(intControl(w, "Width:", 1, 30000, "", &m_settings->sliceW, false, m_refreshers));
        lay->addWidget(intControl(w, "Height:", 1, 30000, "", &m_settings->sliceH, false, m_refreshers));
        lay->addWidget(commandButton("Slices From Guides", "web:slicesFromGuides", "One slice for every area between the guides", w));
    }
    lay->addWidget(vline(w));
    lay->addWidget(commandButton("Export…", "web:exportSlices", "Save the slices as a web page with pictures", w));
    lay->addWidget(hintLabel(select ? "Click a slice, drag it or its handles, double-click for its link and name. Delete removes it."
                                    : "Drag over a part of the page to make a slice. Hold Ctrl to choose and move slices.", w));
    lay->addStretch();
    return w;
}

QWidget* OptionsBar::buildArtboardPage()
{
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);
    struct Size { const char* name; int w, h; };
    static const Size sizes[] = {{"Custom", 0, 0}, {"Phone 1080 x 1920", 1080, 1920}, {"Phone 1170 x 2532", 1170, 2532},
                                 {"Tablet 1536 x 2048", 1536, 2048}, {"Tablet 2048 x 2732", 2048, 2732}, {"Web 1280 x 800", 1280, 800},
                                 {"Web 1440 x 1024", 1440, 1024}, {"Web 1920 x 1080", 1920, 1080}, {"Square 1080 x 1080", 1080, 1080},
                                 {"Icon 512 x 512", 512, 512}, {"Watch 396 x 484", 396, 484}};
    auto* preset = new QComboBox(w);
    preset->setFocusPolicy(Qt::NoFocus);
    for (const Size& s : sizes)
        preset->addItem(s.name);
    auto* width = new ScrubField("W:", 1, 30000, " px", false, w);
    auto* height = new ScrubField("H:", 1, 30000, " px", false, w);
    auto show = [this, preset, width, height] {
        const QSignalBlocker b(preset);
        width->setValue(m_settings->artboardW);
        height->setValue(m_settings->artboardH);
        int at = 0;
        for (int i = 1; i < int(std::size(sizes)); ++i)
            if ((sizes[i].w == m_settings->artboardW && sizes[i].h == m_settings->artboardH) ||
                (sizes[i].h == m_settings->artboardW && sizes[i].w == m_settings->artboardH))
                at = i;
        preset->setCurrentIndex(at);
    };
    m_refreshers.push_back(show);
    show();
    auto apply = [this, show](int nw, int nh) {
        m_settings->artboardW = nw;
        m_settings->artboardH = nh;
        show();
        emit annotationRequested("web:artboardSize");
    };
    connect(preset, &QComboBox::activated, this, [apply](int i) {
        if (i > 0)
            apply(sizes[i].w, sizes[i].h);
    });
    connect(width, &ScrubField::editingFinished, this, [this, apply, width] { apply(width->value(), m_settings->artboardH); });
    connect(height, &ScrubField::editingFinished, this, [this, apply, height] { apply(m_settings->artboardW, height->value()); });
    auto* turn = smallButton("Portrait / Landscape", w);
    turn->setToolTip("Swap width and height");
    connect(turn, &QPushButton::clicked, this, [this, apply] { apply(m_settings->artboardH, m_settings->artboardW); });
    lay->addWidget(new QLabel("Size:", w));
    lay->addWidget(preset);
    lay->addWidget(width);
    lay->addWidget(height);
    lay->addWidget(turn);
    auto* color = comboControl(w, "Background:", {"White", "Black", "Transparent"}, &m_settings->artboardColor, m_refreshers);
    connect(color->findChild<QComboBox*>(), &QComboBox::activated, this, [this] { emit annotationRequested("web:artboardColor"); });
    lay->addWidget(color);
    lay->addWidget(commandButton("Add Artboard", "web:artboardAdd", "A new artboard of this size, to the right of the current one", w));
    lay->addWidget(hintLabel("Drag on an empty place for a new artboard. Drag one to move it, its handles to resize it, or click a plus sign.", w));
    lay->addStretch();
    return w;
}

QWidget* OptionsBar::buildTilePage()
{
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);
    lay->addWidget(comboControl(w, "Mode:", {"Stamp", "Fill Area", "Erase"}, &m_settings->tileMode, m_refreshers));
    lay->addWidget(commandButton("Flip Sideways", "pixel:turn:h", "Puts the tiles down as in a mirror", w));
    lay->addWidget(commandButton("Flip Upright", "pixel:turn:v", "Puts the tiles down upside down", w));
    lay->addWidget(commandButton("Turn", "pixel:turn:r", "Turns the tiles to the right by 90 degrees", w));
    auto* grid = boolControl(w, "Show Grid", &m_settings->tileGrid, m_refreshers);
    connect(grid, &QCheckBox::toggled, this, [this] { emit annotationRequested("pixel:redraw"); });
    lay->addWidget(grid);
    lay->addWidget(commandButton("Pixel Art Panel", "pixel:show", "The palette and the tiles of this picture", w));
    lay->addWidget(hintLabel("Choose tiles in the Pixel Art panel and drag. Shift fills a rectangle, Alt picks tiles up from the picture. Paint on a tile with the Pencil to change it.", w));
    lay->addStretch();
    return w;
}

QWidget* OptionsBar::buildPhotoTextPage()
{
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);
    auto* font = boolControl(w, "Match Font", &m_settings->photoTextFont, m_refreshers);
    font->setToolTip("Looks for the font on this PC that is most like the letters in the photo. Off: the font of the Type tool.");
    lay->addWidget(font);
    auto* soft = boolControl(w, "Match Sharpness", &m_settings->photoTextSoft, m_refreshers);
    soft->setToolTip("Makes the new letters as soft as the ones in the photo. You can change it later: Properties panel, Soften.");
    lay->addWidget(soft);
    lay->addWidget(vline(w));
    lay->addWidget(hintLabel("Click words in the photo to turn them into text you can change. Drag a box to do several lines, or to look closer at small print.", w));
    lay->addStretch();
    return w;
}

QWidget* OptionsBar::buildBalloonPage()
{
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);
    auto look = [this] { emit annotationRequested("balloon:look"); };
    QWidget* style = comboControl(w, "Style:", Balloon::styleNames(), &m_settings->balloonStyle, m_refreshers);
    connect(style->findChild<QComboBox*>(), &QComboBox::activated, this, look);
    lay->addWidget(style);
    auto* line = static_cast<ScrubField*>(intControl(w, "Line:", 0, 100, " px", &m_settings->balloonLine, false, m_refreshers));
    connect(line, &ScrubField::editingFinished, this, look);
    lay->addWidget(line);
    static const QColor black = Qt::black, white = Qt::white;
    lay->addWidget(new QLabel("Fill:", w));
    lay->addWidget(swatchButton(w, "Color inside the balloon", &m_settings->balloonFill, &white, m_refreshers, look));
    lay->addWidget(new QLabel("Outline:", w));
    lay->addWidget(swatchButton(w, "Color of the outline", &m_settings->balloonInk, &black, m_refreshers, look));
    lay->addWidget(vline(w));
    lay->addWidget(commandButton("Edit Text…", "balloon:text", "Change what it says (or double-click the balloon)", w));
    lay->addWidget(commandButton("Fit to Text", "balloon:fit", "Makes the balloon as big as its words need", w));
    lay->addWidget(commandButton("Add Tail", "balloon:tail+", "One more tail, for two who speak at once", w));
    lay->addWidget(commandButton("Remove Tail", "balloon:tail-", "Takes away the tail you used last", w));
    lay->addWidget(hintLabel("Drag to draw a balloon. The yellow dot is the tip of its tail, the white dot bends it. Shift moves balloon and tail together.", w));
    lay->addStretch();
    return w;
}

QWidget* OptionsBar::buildMeshPage()
{
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);
    lay->addWidget(intControl(w, "Rows:", 1, 20, "", &m_settings->meshRows, false, m_refreshers));
    lay->addWidget(intControl(w, "Columns:", 1, 20, "", &m_settings->meshColumns, false, m_refreshers));
    auto* picture = boolControl(w, "Colors From Picture", &m_settings->meshFromPicture, m_refreshers);
    picture->setToolTip("A new mesh takes its colors from what is under it. Off: it starts in the foreground color.");
    lay->addWidget(picture);
    lay->addWidget(commandButton("New Mesh", "mesh:new", "Over the selection, or over the whole picture when nothing is selected", w));
    lay->addWidget(vline(w));
    static const QColor white = Qt::white;
    lay->addWidget(new QLabel("Point:", w));
    lay->addWidget(swatchButton(w, "Color of the chosen points", &m_settings->meshColor, &white, m_refreshers, [this] { emit annotationRequested("mesh:color"); }));
    auto* opacity = static_cast<ScrubField*>(intControl(w, "Opacity:", 0, 100, "%", &m_settings->meshOpacity, true, m_refreshers));
    connect(opacity, &ScrubField::editingFinished, this, [this] { emit annotationRequested("mesh:opacity"); });
    lay->addWidget(opacity);
    lay->addWidget(commandButton("Pick Up Colors", "mesh:sample", "Gives the chosen points (or all) the colors of the picture under them", w));
    lay->addWidget(commandButton("Choose All", "mesh:all", "Chooses every point", w));
    lay->addWidget(hintLabel("Click a point and give it a color. Drag points to bend the colors, double-click for more points, Delete removes a point's lines.", w));
    lay->addStretch();
    return w;
}

QWidget* OptionsBar::buildAnimatePage()
{
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);
    auto number = [&](const QString& label, int min, int max, const QString& unit, int* value, const QString& tip) {
        auto* f = static_cast<ScrubField*>(intControl(w, label, min, max, unit, value, false, m_refreshers));
        f->setToolTip(tip);
        connect(f, &ScrubField::valueChanged, this, [this] { emit annotationRequested("motion:change"); });
        connect(f, &ScrubField::editingFinished, this, [this] { emit annotationRequested("motion:set"); });
        lay->addWidget(f);
        return f;
    };
    number("X:", -20000, 20000, " px", &m_settings->moveX, "How far to the right of its own place")->setScrubStep(2);
    number("Y:", -20000, 20000, " px", &m_settings->moveY, "How far below its own place")->setScrubStep(2);
    number("Size:", 0, 5000, "%", &m_settings->moveSize, "100% = its own size")->setScrubStep(1);
    number("Turn:", -7200, 7200, "°", &m_settings->moveTurn, "360° = once around")->setScrubStep(1);
    number("Opacity:", 0, 100, "%", &m_settings->moveOpacity, "0% = can't be seen");
    lay->addWidget(vline(w));
    lay->addWidget(commandButton("◀", "motion:prev", "To the keyframe before", w));
    lay->addWidget(commandButton("◆", "motion:toggle", "Adds a keyframe at the playhead, or removes the one there", w));
    lay->addWidget(commandButton("▶", "motion:next", "To the next keyframe", w));
    QStringList eases;
    for (int i = 0; i < int(Video::Ease::Count); ++i)
        eases << Video::easeName(Video::Ease(i));
    QWidget* ease = comboControl(w, "Movement:", eases, &m_settings->moveEase, m_refreshers);
    ease->setToolTip("How it goes on from this keyframe to the next one");
    connect(ease->findChild<QComboBox*>(), &QComboBox::activated, this, [this] { emit annotationRequested("motion:ease"); });
    lay->addWidget(ease);
    auto* ready = new QToolButton(w);
    ready->setText("Ready-Made");
    ready->setToolTip("Movements over the whole clip: zoom, slide in, pop, spin and more");
    ready->setPopupMode(QToolButton::InstantPopup);
    ready->setFocusPolicy(Qt::NoFocus);
    auto* menu = new QMenu(ready);
    const QStringList names = Video::presetNames();
    for (int i = 0; i < names.size(); ++i)
        menu->addAction(names[i], this, [this, i] { emit annotationRequested(QString("motion:preset:%1").arg(i)); });
    ready->setMenu(menu);
    lay->addWidget(ready);
    lay->addWidget(commandButton("Clear", "motion:clear", "Removes every keyframe of this layer", w));
    lay->addWidget(commandButton("✓ Done", "motion:done", "Back to the tool you used before", w));
    lay->addStretch();
    return w;
}

QWidget* OptionsBar::buildAutoColorPage()
{
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);
    lay->addWidget(intControl(w, "Size:", 1, 500, " px", &m_settings->brushFor(int(ToolId::AutoColor)).size, true, m_refreshers));
    auto recolor = [this] { emit annotationRequested("draw:autoColor"); };
    auto number = [&](const char* label, int max, const char* unit, int* value, const char* tip) {
        auto* f = new ScrubField(label, 0, max, unit, false, w);
        f->setToolTip(tip);
        f->setValue(*value);
        auto* wait = new QTimer(f);
        wait->setSingleShot(true);
        wait->setInterval(300);
        connect(wait, &QTimer::timeout, this, recolor);
        connect(f, &ScrubField::valueChanged, this, [value, f, wait] {
            if (*value == int(f->value()))
                return;
            *value = int(f->value());
            wait->start();
        });
        m_refreshers.push_back([value, f] {
            const QSignalBlocker b(f);
            f->setValue(*value);
        });
        lay->addWidget(f);
    };
    number("Lines:", 100, "%", &m_settings->autoColorLines, "Higher: thin and light lines count too. Lower: only the dark ones do.");
    number("Close Gaps:", 200, " px", &m_settings->autoColorGap, "Openings in the lines up to this wide don't let the color out");
    auto* empty = boolControl(w, "Keep Empty", &m_settings->autoColorEmpty, m_refreshers);
    empty->setToolTip("Strokes say \"no color here\", for the paper around the drawing for example");
    lay->addWidget(empty);
    lay->addWidget(boolControl(w, "Show Strokes", &m_settings->autoColorShow, m_refreshers));
    auto button = [&](const char* text, const char* what, const char* tip) {
        auto* b = new QPushButton(text, w);
        b->setFocusPolicy(Qt::NoFocus);
        b->setToolTip(tip);
        connect(b, &QPushButton::clicked, this, [this, what] { emit annotationRequested(what); });
        lay->addWidget(b);
    };
    button("Clear Strokes", "draw:autoColorClear", "Starts again with an empty drawing");
    button("Finish", "draw:autoColorFinish", "Keeps the colors as a normal layer and removes the strokes");
    lay->addWidget(hintLabel("Paint rough strokes in the colors you want; the areas fill up to the lines. Alt takes strokes away.", w));
    lay->addStretch();
    return w;
}

QWidget* OptionsBar::buildMyPaintPage()
{
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);
    auto* picker = new MyPaintPicker(m_settings, w);
    lay->addWidget(picker);
    connect(picker, &MyPaintPicker::picked, this, [this] { refresh(); });
    m_refreshers.push_back([picker] { picker->refresh(); });
    BrushParams& b = m_settings->brushFor(int(ToolId::MyPaint));
    lay->addWidget(intControl(w, "Size:", 1, 2500, " px", &b.size, true, m_refreshers));
    lay->addWidget(intControl(w, "Opacity:", 1, 100, "%", &b.opacity, true, m_refreshers));
    lay->addWidget(boolControl(w, "Erase", &m_settings->myPaintErase, m_refreshers));
    lay->addWidget(hintLabel("Click the picture to choose one of the MyPaint brushes. They are made for pen pressure. Alt: erase.", w));
    lay->addStretch();
    return w;
}

QWidget* OptionsBar::buildComicPage()
{
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);
    lay->addWidget(comboControl(w, "Page:", Comic::layouts(), &m_settings->comicLayout, m_refreshers));
    auto button = [&](const char* text, const char* what, const char* tip) {
        auto* b = new QPushButton(text, w);
        b->setFocusPolicy(Qt::NoFocus);
        b->setToolTip(tip);
        connect(b, &QPushButton::clicked, this, [this, what] { emit annotationRequested(what); });
        lay->addWidget(b);
    };
    button("Make Page", "draw:comicPage", "Lays the panels out over the whole canvas, each as a group with its own paper and drawing layer");
    lay->addWidget(intControl(w, "Gutter:", 0, 400, " px", &m_settings->comicGutter, false, m_refreshers));
    lay->addWidget(intControl(w, "Margin:", 0, 1000, " px", &m_settings->comicMargin, false, m_refreshers));
    lay->addWidget(intControl(w, "Border:", 0, 100, " px", &m_settings->comicBorder, false, m_refreshers));
    button("Border for All", "draw:comicBorder", "Gives every panel of the page this border");
    lay->addWidget(hintLabel("Drag across a panel to cut it. Drag its edges or corners to move them (Ctrl: without the neighbor). "
                             "Alt+click between two panels joins them. Delete removes a panel.", w));
    lay->addStretch();
    return w;
}

QWidget* OptionsBar::buildGuidePage()
{
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);
    lay->addWidget(comboControl(w, "New guide:", DrawGuides::names(), &m_settings->guideKind, m_refreshers));
    auto* follow = new QCheckBox("Strokes follow the guides", w);
    follow->setFocusPolicy(Qt::NoFocus);
    follow->setToolTip("Brush, pencil and eraser strokes run along the guides. Rulers, ellipses and curves take strokes that start near them.");
    auto* strength = new ScrubField("Opacity:", 5, 100, "%", true, w);
    lay->addWidget(follow);
    lay->addWidget(strength);
    auto* remove = new QPushButton("Remove", w);
    remove->setToolTip("Removes the orange guide (Delete)");
    auto* all = new QPushButton("Remove All", w);
    for (QPushButton* b : {remove, all}) {
        b->setFocusPolicy(Qt::NoFocus);
        lay->addWidget(b);
    }
    connect(remove, &QPushButton::clicked, this, [this] { emit annotationRequested("draw:guideRemove"); });
    connect(all, &QPushButton::clicked, this, [this] { emit annotationRequested("draw:guideClear"); });
    lay->addWidget(hintLabel("Drag on the canvas to place a guide, then drag its points. Shift: even angles, circles. "
                             "On a curve, Alt+click adds or removes a point.", w));
    lay->addStretch();
    auto doc = [this] { return docProvider ? docProvider() : nullptr; };
    auto sync = [=] {
        const DrawGuides::Set s = DrawGuides::load(doc());
        const QSignalBlocker b1(follow), b2(strength);
        follow->setChecked(s.follow);
        strength->setValue(s.opacity);
        for (QWidget* c : std::initializer_list<QWidget*>{follow, strength, remove, all})
            c->setEnabled(!s.list.empty());
    };
    auto change = [=](auto f) {
        if (Document* d = doc()) {
            DrawGuides::Set s = DrawGuides::load(d);
            f(s);
            DrawGuides::save(d, s);
        }
    };
    connect(follow, &QCheckBox::clicked, this, [=](bool on) { change([on](DrawGuides::Set& s) { s.follow = on; }); });
    connect(strength, &ScrubField::valueChanged, this, [=](int v) { change([v](DrawGuides::Set& s) { s.opacity = v; }); });
    sync();
    m_refreshers.push_back(sync);
    return w;
}

QWidget* OptionsBar::buildMaskBrushPage(ToolId id)
{
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);
    BrushParams& b = m_settings->brushFor(int(id));
    lay->addWidget(intControl(w, "Size:", 1, 2500, " px", &b.size, true, m_refreshers));
    lay->addWidget(intControl(w, "Hardness:", 0, 100, "%", &b.hardness, true, m_refreshers));
    lay->addWidget(intControl(w, "Strength:", 1, 100, "%", &b.opacity, true, m_refreshers));
    if (id == ToolId::RemoveTool) {
        const bool ai = AiClient::hasTask(AiCatalog::kInpaint);
        lay->addWidget(hintLabel(ai ? "Paint over what you want gone; it is removed when you let go (offline AI, into a \"Remove\" layer)."
                                    : "Paint over what you want gone; it is filled from its surroundings (Content-Aware) into a \"Remove\" layer.",
                                 w));
        lay->addStretch();
        return w;
    }
    if (id == ToolId::ToneBrush) {
        auto* area = new ScrubField("Area:", 4, 500, " px", false, w);
        area->setToolTip("How far around each point the brush looks. Small: follows every shadow underneath. Large: only the overall light.");
        connect(area, &ScrubField::valueChanged, this, [this, area] { m_settings->toneArea = area->value(); });
        m_refreshers.push_back([this, area] { area->setValue(int(m_settings->toneArea)); });
        area->setValue(int(m_settings->toneArea));
        lay->addWidget(area);
        lay->addWidget(comboControl(w, "Match:", {"Light", "Light and Color"}, &m_settings->toneMatch, m_refreshers));
        lay->addWidget(boolControl(w, "Into Layer Pixels", &m_settings->tonePixels, m_refreshers));
        lay->addWidget(hintLabel("Paint over a pasted object to give it the light of what lies underneath. Alt takes it away again.", w));
        lay->addStretch();
        return w;
    }
    if (id == ToolId::SelectionBrush) {
        lay->addWidget(comboControl(w, "Paint:", {"Add to Selection", "Subtract from Selection"}, &m_settings->selBrushMode,
                                    m_refreshers));
        lay->addWidget(hintLabel("Paint to select. Hold Alt to do the opposite.", w));
    } else {
        lay->addWidget(comboControl(w, "Adjustment:", AdjustmentBrushTool::kindNames(), &m_settings->adjBrushKind, m_refreshers));
        auto* onto = new QComboBox(w);
        onto->addItems({"Adjustment Layer", "Layer Pixels"});
        onto->setToolTip("Adjustment Layer: paints where a separate, editable adjustment applies.\n"
                         "Layer Pixels: paints the adjustment straight into the selected layer.");
        connect(onto, qOverload<int>(&QComboBox::activated), this, [this](int i) {
            m_settings->adjBrushPixels = i == 1;
            refresh();
        });
        m_refreshers.push_back([this, onto] {
            const QSignalBlocker block(onto);
            onto->setCurrentIndex(m_settings->adjBrushPixels ? 1 : 0);
        });
        lay->addWidget(new QLabel("Onto:", w));
        lay->addWidget(onto);
        auto* pixelSettings = new QPushButton("Settings…", w);
        pixelSettings->setToolTip("How strong the adjustment is when painting onto pixels");
        connect(pixelSettings, &QPushButton::clicked, this, [this] {
            const auto& ks = AdjustmentBrushTool::kinds();
            const int k = ks[size_t(std::clamp(m_settings->adjBrushKind, 0, int(ks.size()) - 1))];
            QDialog dlg(this);
            dlg.setWindowTitle(Adjustments::name(AdjKind(k)) + " – Adjustment Brush");
            auto* v = new QVBoxLayout(&dlg);
            auto* ed = new AdjustmentEditor(AdjKind(k), AdjustmentBrushTool::pixelParams(m_settings, k), QImage(), &dlg);
            v->addWidget(ed);
            auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
            connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
            connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
            v->addWidget(bb);
            if (dlg.exec() == QDialog::Accepted)
                m_settings->adjBrushPixelParams[QString::number(k)] = ed->data().params;
        });
        m_refreshers.push_back([this, pixelSettings] { pixelSettings->setVisible(m_settings->adjBrushPixels); });
        lay->addWidget(pixelSettings);
        auto* fresh = new QPushButton("New", w);
        fresh->setToolTip("Start a new adjustment with the next stroke (otherwise strokes add to the selected adjustment layer)");
        fresh->setCheckable(true);
        connect(fresh, &QPushButton::toggled, this, [this](bool on) { m_settings->adjBrushNew = on; });
        m_refreshers.push_back([this, fresh] {
            const QSignalBlocker block(fresh);
            fresh->setChecked(m_settings->adjBrushNew);
        });
        lay->addWidget(fresh);
        lay->addWidget(boolControl(w, "Show Overlay", &m_settings->adjBrushOverlay, m_refreshers));
        lay->addWidget(hintLabel("Paint where the adjustment applies (Alt erases). Change its sliders in Properties.", w));
    }
    lay->addStretch();
    return w;
}

QWidget* OptionsBar::buildArtHistoryPage()
{
    auto* w = new QWidget(this);
    auto* lay = rowLayout(w);
    BrushParams& b = m_settings->brushFor(int(ToolId::ArtHistoryBrush));
    lay->addWidget(intControl(w, "Size:", 1, 500, " px", &b.size, true, m_refreshers));
    lay->addWidget(intControl(w, "Opacity:", 1, 100, "%", &b.opacity, true, m_refreshers));
    lay->addWidget(comboControl(w, "Style:", {"Tight Short", "Tight Medium", "Tight Long", "Loose Medium", "Loose Long", "Dab",
                                              "Tight Curl", "Tight Curl Long", "Loose Curl", "Loose Curl Long"},
                                &m_settings->artStyle, m_refreshers));
    lay->addWidget(intControl(w, "Area:", 1, 500, " px", &m_settings->artArea, true, m_refreshers));
    lay->addWidget(intControl(w, "Tolerance:", 0, 100, "%", &m_settings->artTolerance, true, m_refreshers));
    lay->addWidget(hintLabel("Paints stylized strokes using the colors of the history state chosen in the History panel.", w));
    lay->addStretch();
    return w;
}
