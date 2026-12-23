#include "dialogs/LayerStyleDialog.h"
#include "looks/Icons.h"
#include "BlendIfSlider.h"

#include "Document.h"
#include "GradientLibrary.h"
#include "dialogs/GradientDialog.h"
#include "Layer.h"
#include "Patterns.h"
#include "StyleLibrary.h"
#include "dialogs/ColorPickerDialog.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFrame>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QSettings>
#include <QSlider>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace {

constexpr double kPiD = 3.14159265358979323846;

const char* kKindNames[LayerStyleDialog::KindCount] = {
    "Styles", "Blending Options", "Bevel & Emboss", "Contour", "Texture", "Stroke", "Inner Shadow", "Inner Glow",
    "Satin", "Color Overlay", "Gradient Overlay", "Pattern Overlay", "Outer Glow", "Drop Shadow"};

bool canRepeat(int k)
{
    return k == LayerStyleDialog::Stroke || k == LayerStyleDialog::InnerShadow || k == LayerStyleDialog::ColorOverlay ||
           k == LayerStyleDialog::GradientOverlay || k == LayerStyleDialog::DropShadow;
}

// The round light-direction control: drag the line to set the angle.
class AngleDial : public QWidget
{
public:
    std::function<void(double)> moved;
    explicit AngleDial(QWidget* parent) : QWidget(parent) { setFixedSize(38, 38); setCursor(Qt::CrossCursor); }
    void setAngle(double a) { m_angle = a; update(); }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QRectF r = QRectF(rect()).adjusted(2, 2, -2, -2);
        p.setPen(QPen(QColor(0x9a, 0x9a, 0x9a), 1.2));
        p.setBrush(QColor(0x2a, 0x2a, 0x2a));
        p.drawEllipse(r);
        const QPointF c = r.center();
        const double a = m_angle * kPiD / 180.0;
        const QPointF end(c.x() + std::cos(a) * r.width() / 2, c.y() - std::sin(a) * r.height() / 2);
        p.setPen(QPen(QColor(0xe0, 0xe0, 0xe0), 1.5));
        p.drawLine(c, end);
        p.setBrush(QColor(0xe0, 0xe0, 0xe0));
        p.drawEllipse(c, 1.8, 1.8);
    }
    void mousePressEvent(QMouseEvent* e) override { track(e->position()); }
    void mouseMoveEvent(QMouseEvent* e) override
    {
        if (e->buttons() & Qt::LeftButton)
            track(e->position());
    }

private:
    void track(const QPointF& pos)
    {
        const QPointF c = QRectF(rect()).center();
        double a = std::atan2(-(pos.y() - c.y()), pos.x() - c.x()) * 180.0 / kPiD;
        a = std::round(a);
        m_angle = a;
        update();
        if (moved)
            moved(a);
    }
    double m_angle = 120;
};

QPixmap swatchPixmap(const QColor& c, const QSize& s)
{
    QPixmap pm(s);
    pm.fill(c);
    QPainter p(&pm);
    p.setPen(QColor(0x15, 0x15, 0x15));
    p.drawRect(0, 0, s.width() - 1, s.height() - 1);
    return pm;
}

QPixmap gradientPixmap(const QGradientStops& stops, bool reverse, const QSize& s)
{
    QImage img(s, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::white);
    QPainter p(&img);
    for (int y = 0; y < s.height(); y += 6)
        for (int x = (y / 6) % 2 * 6; x < s.width(); x += 12)
            p.fillRect(x, y, 6, 6, QColor(0xcc, 0xcc, 0xcc));
    QLinearGradient g(0, 0, s.width(), 0);
    QGradientStops st = stops;
    if (reverse)
        for (auto& x : st)
            x.first = 1.0 - x.first;
    g.setStops(st);
    p.fillRect(img.rect(), g);
    p.setPen(QColor(0x15, 0x15, 0x15));
    p.drawRect(0, 0, s.width() - 1, s.height() - 1);
    return QPixmap::fromImage(img);
}

// A row in the effect list: checkbox, name, and + for effects that can be repeated.
class ListRow : public QFrame
{
public:
    std::function<void()> clicked;
    ListRow(QWidget* parent) : QFrame(parent) { setObjectName("LayerStyleRow"); setCursor(Qt::PointingHandCursor); }

protected:
    void mousePressEvent(QMouseEvent* e) override
    {
        if (e->button() == Qt::LeftButton && clicked)
            clicked();
    }
};

} // namespace

QStringList LayerStyleDialog::pageNames()
{
    return {"Blending Options", "Bevel & Emboss", "Stroke", "Inner Shadow", "Inner Glow", "Satin",
            "Color Overlay", "Gradient Overlay", "Pattern Overlay", "Outer Glow", "Drop Shadow"};
}

// ---------------------------------------------------------------- the selected copies

ShadowFx& LayerStyleDialog::drop()
{
    const int i = m_inst[DropShadow];
    return i <= 0 || i > int(m_style.moreDropShadows.size()) ? m_style.dropShadow : m_style.moreDropShadows[size_t(i - 1)];
}
ShadowFx& LayerStyleDialog::inner()
{
    const int i = m_inst[InnerShadow];
    return i <= 0 || i > int(m_style.moreInnerShadows.size()) ? m_style.innerShadow : m_style.moreInnerShadows[size_t(i - 1)];
}
OverlayFx& LayerStyleDialog::colorOv()
{
    const int i = m_inst[ColorOverlay];
    return i <= 0 || i > int(m_style.moreColorOverlays.size()) ? m_style.colorOverlay : m_style.moreColorOverlays[size_t(i - 1)];
}
OverlayFx& LayerStyleDialog::gradOv()
{
    const int i = m_inst[GradientOverlay];
    return i <= 0 || i > int(m_style.moreGradientOverlays.size()) ? m_style.gradientOverlay
                                                                    : m_style.moreGradientOverlays[size_t(i - 1)];
}
StrokeFx& LayerStyleDialog::strokeFx()
{
    const int i = m_inst[Stroke];
    return i <= 0 || i > int(m_style.moreStrokes.size()) ? m_style.stroke : m_style.moreStrokes[size_t(i - 1)];
}

int LayerStyleDialog::count(Kind kind) const
{
    switch (kind) {
    case DropShadow: return 1 + int(m_style.moreDropShadows.size());
    case InnerShadow: return 1 + int(m_style.moreInnerShadows.size());
    case ColorOverlay: return 1 + int(m_style.moreColorOverlays.size());
    case GradientOverlay: return 1 + int(m_style.moreGradientOverlays.size());
    case Stroke: return 1 + int(m_style.moreStrokes.size());
    default: return 1;
    }
}

bool* LayerStyleDialog::toggle(Kind kind, int i)
{
    auto pick = [i](auto& first, auto& more) -> bool* {
        if (i <= 0 || i > int(more.size()))
            return &first.on;
        return &more[size_t(i - 1)].on;
    };
    switch (kind) {
    case Bevel: return &m_style.bevel.on;
    case Contour: return &m_style.bevel.contourOn;
    case Texture: return &m_style.bevel.textureOn;
    case Stroke: return pick(m_style.stroke, m_style.moreStrokes);
    case InnerShadow: return pick(m_style.innerShadow, m_style.moreInnerShadows);
    case InnerGlow: return &m_style.innerGlow.on;
    case Satin: return &m_style.satin.on;
    case ColorOverlay: return pick(m_style.colorOverlay, m_style.moreColorOverlays);
    case GradientOverlay: return pick(m_style.gradientOverlay, m_style.moreGradientOverlays);
    case PatternOverlay: return &m_style.patternOverlay.on;
    case OuterGlow: return &m_style.outerGlow.on;
    case DropShadow: return pick(m_style.dropShadow, m_style.moreDropShadows);
    default: return nullptr;
    }
}

// ---------------------------------------------------------------- construction

LayerStyleDialog::LayerStyleDialog(Document* doc, int page, QWidget* parent) : QDialog(parent), m_doc(doc)
{
    setWindowTitle("Layer Style");
    setObjectName("LayerStyleDialog");
    Layer* l = doc->activeLayer();
    m_layerId = l->id();
    m_original = l->style;
    if (l->style)
        m_style = *l->style;
    m_origOpacity = l->opacity;
    m_origFill = l->fillOpacity;
    m_opacity = qRound(l->opacity / 2.55);
    m_fill = qRound(l->fillOpacity / 2.55);
    m_blend = m_origBlend = l->blend;
    m_blendThis = m_origThis = l->blendThis;
    m_blendUnder = m_origUnder = l->blendUnder;
    m_origName = l->name;
    m_isGroup = l->isGroup;
    if (m_style.patternOverlay.fill.pattern.isNull() && !Patterns::all().empty()) {
        m_style.patternOverlay.fill.pattern = Patterns::at(0).image;
        m_style.patternOverlay.fill.patternName = Patterns::at(0).name;
    }
    if (m_style.bevel.texture.isNull() && !Patterns::all().empty()) {
        m_style.bevel.texture = Patterns::at(0).image;
        m_style.bevel.textureName = Patterns::at(0).name;
    }

    m_timer = new QTimer(this);
    m_timer->setSingleShot(true);
    m_timer->setInterval(60);
    connect(m_timer, &QTimer::timeout, this, &LayerStyleDialog::preview);

    // Name
    auto* nameRow = new QHBoxLayout;
    nameRow->addWidget(new QLabel("Name:", this));
    m_name = new QLineEdit(l->name, this);
    m_name->setFixedWidth(210);
    nameRow->addWidget(m_name);
    nameRow->addStretch();

    // Effect list
    auto* listFrame = new QFrame(this);
    listFrame->setObjectName("LayerStyleList");
    listFrame->setFixedWidth(220);
    auto* listLay = new QVBoxLayout(listFrame);
    listLay->setContentsMargins(0, 0, 0, 0);
    listLay->setSpacing(0);
    auto* scroll = new QScrollArea(listFrame);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_listHost = new QWidget(scroll);
    m_listHost->setObjectName("LayerStyleListHost");
    new QVBoxLayout(m_listHost);
    m_listHost->layout()->setContentsMargins(0, 0, 0, 0);
    m_listHost->layout()->setSpacing(0);
    scroll->setWidget(m_listHost);
    listLay->addWidget(scroll, 1);
    auto* listBar = new QHBoxLayout;
    listBar->setContentsMargins(6, 4, 6, 4);
    auto* fx = new QToolButton(listFrame);
    fx->setText("fx");
    fx->setToolTip("Effects menu");
    fx->setPopupMode(QToolButton::InstantPopup);
    auto* fxMenu = new QMenu(fx);
    QAction* showAll = fxMenu->addAction("Show All Effects", this, [this] { m_showAll = true; buildList(); });
    QAction* showUsed = fxMenu->addAction("Show Used Effects", this, [this] { m_showAll = false; buildList(); });
    showAll->setCheckable(true);
    showUsed->setCheckable(true);
    connect(fxMenu, &QMenu::aboutToShow, this, [this, showAll, showUsed] {
        showAll->setChecked(m_showAll);
        showUsed->setChecked(!m_showAll);
    });
    fxMenu->addSeparator();
    fxMenu->addAction("Clear All Effects", this, [this] {
        for (int k = Bevel; k < KindCount; ++k)
            for (int i = 0; i < count(Kind(k)); ++i)
                if (bool* t = toggle(Kind(k), i))
                    *t = false;
        buildList();
        changed();
    });
    fx->setMenu(fxMenu);
    m_up = new QToolButton(listFrame);
    m_up->setArrowType(Qt::UpArrow);
    m_up->setToolTip("Move this effect up");
    m_down = new QToolButton(listFrame);
    m_down->setArrowType(Qt::DownArrow);
    m_down->setToolTip("Move this effect down");
    m_trash = new QToolButton(listFrame);
    m_trash->setIcon(Icons::get(":/icons/trash.svg"));
    m_trash->setToolTip("Delete this effect");
    connect(m_up, &QToolButton::clicked, this, [this] { moveSelected(-1); });
    connect(m_down, &QToolButton::clicked, this, [this] { moveSelected(1); });
    connect(m_trash, &QToolButton::clicked, this, [this] { removeSelected(); });
    for (QToolButton* b : {fx, m_up, m_down, m_trash})
        b->setAutoRaise(true);
    listBar->addWidget(fx);
    listBar->addWidget(m_up);
    listBar->addWidget(m_down);
    listBar->addStretch();
    listBar->addWidget(m_trash);
    listLay->addLayout(listBar);

    // Pages
    m_pages = new QStackedWidget(this);

    // Styles
    {
        QVBoxLayout* p = addPage(Styles, "Styles");
        auto* grid = new QListWidget(this);
        grid->setViewMode(QListView::IconMode);
        grid->setIconSize(QSize(48, 48));
        grid->setGridSize(QSize(58, 58));
        grid->setResizeMode(QListView::Adjust);
        grid->setMovement(QListView::Static);
        const auto all = StyleLibrary::all();
        for (const StylePreset& s : all) {
            auto* it = new QListWidgetItem(QIcon(QPixmap::fromImage(StyleLibrary::thumb(s.style, 48))), QString(), grid);
            it->setToolTip(s.name);
        }
        p->addWidget(grid, 1);
        connect(grid, &QListWidget::itemClicked, this, [this, grid](QListWidgetItem* it) {
            const auto all = StyleLibrary::all();
            const int i = grid->row(it);
            if (i < 0 || i >= int(all.size()))
                return;
            const double angle = m_style.globalAngle, alt = m_style.globalAltitude;
            m_style = all[size_t(i)].style;
            m_style.globalAngle = angle;
            m_style.globalAltitude = alt;
            reload();
            buildList();
            changed();
        });
    }
    // Blending Options
    {
        QVBoxLayout* p = addPage(Blending, "Blending Options");
        QGridLayout* g = group(p, "General Blending");
        auto* blend = new QComboBox(this);
        for (const auto& m : blendModes())
            if (m.mode != BlendMode::PassThrough || m_isGroup)
                blend->addItem(m.name, int(m.mode));
        g->addWidget(new QLabel("Blend Mode:", this), g->rowCount(), 0, Qt::AlignRight);
        g->addWidget(blend, g->rowCount() - 1, 1, 1, 2);
        m_loaders.push_back([this, blend] {
            QSignalBlocker b(blend);
            blend->setCurrentIndex(blend->findData(int(m_blend)));
        });
        connect(blend, &QComboBox::currentIndexChanged, this, [this, blend] {
            if (m_loading) return;
            m_blend = BlendMode(blend->currentData().toInt());
            changed();
        });
        sliderRow(g, "Opacity:", [this] { return &m_opacity; }, 0, 100, "%");
        QGridLayout* a = group(p, "Advanced Blending");
        sliderRow(a, "Fill Opacity:", [this] { return &m_fill; }, 0, 100, "%");
        auto* note = new QLabel("Fill Opacity fades the layer's own pixels but keeps its effects.", this);
        note->setWordWrap(true);
        note->setStyleSheet("color: #9a9a9a;");
        a->addWidget(note, a->rowCount(), 1, 1, 3);
        checkRow(a, "Show layer effects", [this] { return &m_style.enabled; });
        {
            // Blend If: hide this layer's pixels by their own values or by what's underneath.
            QGridLayout* bi = group(p, "Blend If");
            auto* ch = new QComboBox(this);
            ch->addItems({"Gray", "Red", "Green", "Blue"});
            bi->addWidget(new QLabel("Blend If:", this), 0, 0, Qt::AlignRight);
            bi->addWidget(ch, 0, 1);
            auto* thisBar = new BlendIfSlider(this);
            auto* underBar = new BlendIfSlider(this);
            bi->addWidget(new QLabel("This Layer:", this), 1, 0, Qt::AlignRight | Qt::AlignTop);
            bi->addWidget(thisBar, 1, 1, 1, 3);
            bi->addWidget(new QLabel("Underlying Layer:", this), 2, 0, Qt::AlignRight | Qt::AlignTop);
            bi->addWidget(underBar, 2, 1, 1, 3);
            auto show = [this, ch, thisBar, underBar] {
                const int c = ch->currentIndex();
                thisBar->setChannel(c);
                underBar->setChannel(c);
                thisBar->setRange(m_blendThis[size_t(c)]);
                underBar->setRange(m_blendUnder[size_t(c)]);
            };
            connect(ch, &QComboBox::currentIndexChanged, this, show);
            m_loaders.push_back(show);
            connect(thisBar, &BlendIfSlider::rangeChanged, this, [this, ch, thisBar] {
                m_blendThis[size_t(ch->currentIndex())] = thisBar->range();
                changed();
            });
            connect(underBar, &BlendIfSlider::rangeChanged, this, [this, ch, underBar] {
                m_blendUnder[size_t(ch->currentIndex())] = underBar->range();
                changed();
            });
        }
        QGridLayout* light = group(p, "Global Light");
        angleRow(light, "Angle:", [this] { return &m_style.globalAngle; }, nullptr);
        doubleRow(light, "Altitude:", [this] { return &m_style.globalAltitude; }, 0, 90, "°");
        p->addStretch();
    }
    // Bevel & Emboss
    {
        BevelFx& b = m_style.bevel;
        QVBoxLayout* p = addPage(Bevel, "Bevel & Emboss");
        QGridLayout* s = group(p, "Structure");
        comboRow(s, "Style:", [&b] { return &b.style; }, {"Outer Bevel", "Inner Bevel", "Emboss", "Pillow Emboss", "Stroke Emboss"});
        comboRow(s, "Technique:", [&b] { return &b.technique; }, {"Smooth", "Chisel Hard", "Chisel Soft"});
        sliderRow(s, "Depth:", [&b] { return &b.depth; }, 1, 1000, "%");
        {
            const int row = s->rowCount();
            s->addWidget(new QLabel("Direction:", this), row, 0, Qt::AlignRight);
            auto* up = new QRadioButton("Up", this);
            auto* down = new QRadioButton("Down", this);
            auto* grp = new QButtonGroup(this);
            grp->addButton(up);
            grp->addButton(down);
            auto* h = new QHBoxLayout;
            h->addWidget(up);
            h->addWidget(down);
            h->addStretch();
            s->addLayout(h, row, 1, 1, 3);
            m_loaders.push_back([&b, up, down] {
                QSignalBlocker b1(up), b2(down);
                up->setChecked(b.up);
                down->setChecked(!b.up);
            });
            connect(up, &QRadioButton::toggled, this, [this, &b](bool on) {
                if (m_loading) return;
                b.up = on;
                changed();
            });
        }
        sliderRow(s, "Size:", [&b] { return &b.size; }, 0, 250, "px");
        sliderRow(s, "Soften:", [&b] { return &b.soften; }, 0, 16, "px");
        QGridLayout* sh = group(p, "Shading");
        angleRow(sh, "Angle:", [this, &b] { return b.globalLight ? &m_style.globalAngle : &b.angle; }, [&b] { return &b.globalLight; });
        doubleRow(sh, "Altitude:", [this, &b] { return b.globalLight ? &m_style.globalAltitude : &b.altitude; }, 0, 90, "°");
        contourRow(sh, "Gloss Contour:", [&b] { return &b.glossContour; }, [&b] { return &b.glossAntiAliased; });
        blendColorRow(sh, "Highlight Mode:", [&b] { return &b.highlightBlend; }, [&b] { return &b.highlightColor; });
        sliderRow(sh, "Opacity:", [&b] { return &b.highlightOpacity; }, 0, 100, "%");
        blendColorRow(sh, "Shadow Mode:", [&b] { return &b.shadowBlend; }, [&b] { return &b.shadowColor; });
        sliderRow(sh, "Opacity:", [&b] { return &b.shadowOpacity; }, 0, 100, "%");
        defaultButtons(p, Bevel);
    }
    // Contour (part of Bevel & Emboss)
    {
        BevelFx& b = m_style.bevel;
        QVBoxLayout* p = addPage(Contour, "Contour");
        QGridLayout* e = group(p, "Elements");
        contourRow(e, "Contour:", [&b] { return &b.contour; }, [&b] { return &b.contourAntiAliased; });
        sliderRow(e, "Range:", [&b] { return &b.contourRange; }, 1, 100, "%");
        p->addStretch();
    }
    // Texture (part of Bevel & Emboss)
    {
        BevelFx& b = m_style.bevel;
        QVBoxLayout* p = addPage(Texture, "Texture");
        QGridLayout* e = group(p, "Elements");
        patternRow(e, "Pattern:", [&b] { return &b.texture; }, [&b] { return &b.textureName; });
        sliderRow(e, "Scale:", [&b] { return &b.textureScale; }, 1, 1000, "%");
        sliderRow(e, "Depth:", [&b] { return &b.textureDepth; }, -1000, 1000, "%");
        checkRow(e, "Invert", [&b] { return &b.textureInvert; });
        checkRow(e, "Link with Layer", [&b] { return &b.textureLink; });
        p->addStretch();
    }
    // Stroke
    {
        QVBoxLayout* p = addPage(Stroke, "Stroke");
        QGridLayout* s = group(p, "Structure");
        sliderRow(s, "Size:", [this] { return &strokeFx().size; }, 1, 250, "px");
        comboRow(s, "Position:", [this] { return &strokeFx().position; }, {"Outside", "Inside", "Center"});
        {
            auto* c = new QComboBox(this);
            for (const auto& m : blendModes())
                if (m.mode != BlendMode::PassThrough)
                    c->addItem(m.name, int(m.mode));
            s->addWidget(new QLabel("Blend Mode:", this), s->rowCount(), 0, Qt::AlignRight);
            s->addWidget(c, s->rowCount() - 1, 1, 1, 2);
            m_loaders.push_back([this, c] {
                QSignalBlocker b(c);
                c->setCurrentIndex(c->findData(int(strokeFx().blend)));
            });
            connect(c, &QComboBox::currentIndexChanged, this, [this, c] {
                if (m_loading) return;
                strokeFx().blend = BlendMode(c->currentData().toInt());
                changed();
            });
        }
        sliderRow(s, "Opacity:", [this] { return &strokeFx().opacity; }, 0, 100, "%");
        QGridLayout* f = group(p, "Fill Type");
        {
            auto* type = new QComboBox(this);
            type->addItems({"Color", "Gradient"});
            f->addWidget(new QLabel("Fill Type:", this), f->rowCount(), 0, Qt::AlignRight);
            f->addWidget(type, f->rowCount() - 1, 1, 1, 2);
            m_loaders.push_back([this, type] {
                QSignalBlocker b(type);
                type->setCurrentIndex(strokeFx().fill.type == FillData::Gradient ? 1 : 0);
            });
            connect(type, &QComboBox::currentIndexChanged, this, [this](int i) {
                if (m_loading) return;
                strokeFx().fill.type = i == 1 ? FillData::Gradient : FillData::Solid;
                changed();
            });
        }
        colorRow(f, "Color:", [this] { return &strokeFx().fill.color; });
        gradientRow(f, "Gradient:", [this] { return &strokeFx().fill; });
        defaultButtons(p, Stroke);
    }
    // Shadows
    auto shadowPage = [this](Kind kind, const QString& title, const std::function<ShadowFx*()>& fx, bool isDrop) {
        QVBoxLayout* p = addPage(kind, title);
        QGridLayout* s = group(p, "Structure");
        blendColorRow(s, "Blend Mode:", [fx] { return &fx()->blend; }, [fx] { return &fx()->color; });
        sliderRow(s, "Opacity:", [fx] { return &fx()->opacity; }, 0, 100, "%");
        angleRow(s, "Angle:", [this, fx] { return fx()->globalLight ? &m_style.globalAngle : &fx()->angle; },
                 [fx] { return &fx()->globalLight; });
        sliderRow(s, "Distance:", [fx] { return &fx()->distance; }, 0, 30000, "px");
        sliderRow(s, isDrop ? "Spread:" : "Choke:", [fx] { return &fx()->spread; }, 0, 100, "%");
        sliderRow(s, "Size:", [fx] { return &fx()->size; }, 0, 250, "px");
        QGridLayout* q = group(p, "Quality");
        contourRow(q, "Contour:", [fx] { return &fx()->contour; }, [fx] { return &fx()->antiAliased; });
        sliderRow(q, "Noise:", [fx] { return &fx()->noise; }, 0, 100, "%");
        if (isDrop)
            checkRow(q, "Layer Knocks Out Drop Shadow", [fx] { return &fx()->knockout; });
        defaultButtons(p, kind);
    };
    auto glowPage = [this](Kind kind, const QString& title, GlowFx& g, bool isInner) {
        QVBoxLayout* p = addPage(kind, title);
        QGridLayout* s = group(p, "Structure");
        blendColorRow(s, "Blend Mode:", [&g] { return &g.blend; }, [&g] { return &g.color; });
        sliderRow(s, "Opacity:", [&g] { return &g.opacity; }, 0, 100, "%");
        sliderRow(s, "Noise:", [&g] { return &g.noise; }, 0, 100, "%");
        QGridLayout* e = group(p, "Elements");
        if (isInner) {
            const int row = e->rowCount();
            e->addWidget(new QLabel("Source:", this), row, 0, Qt::AlignRight);
            auto* center = new QRadioButton("Center", this);
            auto* edge = new QRadioButton("Edge", this);
            auto* grp = new QButtonGroup(this);
            grp->addButton(center);
            grp->addButton(edge);
            auto* h = new QHBoxLayout;
            h->addWidget(center);
            h->addWidget(edge);
            h->addStretch();
            e->addLayout(h, row, 1, 1, 3);
            m_loaders.push_back([&g, center, edge] {
                QSignalBlocker b1(center), b2(edge);
                center->setChecked(g.fromCenter);
                edge->setChecked(!g.fromCenter);
            });
            connect(center, &QRadioButton::toggled, this, [this, &g](bool on) {
                if (m_loading) return;
                g.fromCenter = on;
                changed();
            });
        }
        sliderRow(e, isInner ? "Choke:" : "Spread:", [&g] { return &g.spread; }, 0, 100, "%");
        sliderRow(e, "Size:", [&g] { return &g.size; }, 0, 250, "px");
        QGridLayout* q = group(p, "Quality");
        contourRow(q, "Contour:", [&g] { return &g.contour; }, [&g] { return &g.antiAliased; });
        sliderRow(q, "Range:", [&g] { return &g.range; }, 1, 100, "%");
        defaultButtons(p, kind);
    };
    shadowPage(InnerShadow, "Inner Shadow", [this] { return &inner(); }, false);
    glowPage(InnerGlow, "Inner Glow", m_style.innerGlow, true);
    {
        SatinFx& s = m_style.satin;
        QVBoxLayout* p = addPage(Satin, "Satin");
        QGridLayout* g = group(p, "Structure");
        blendColorRow(g, "Blend Mode:", [&s] { return &s.blend; }, [&s] { return &s.color; });
        sliderRow(g, "Opacity:", [&s] { return &s.opacity; }, 0, 100, "%");
        angleRow(g, "Angle:", [&s] { return &s.angle; }, nullptr);
        sliderRow(g, "Distance:", [&s] { return &s.distance; }, 1, 250, "px");
        sliderRow(g, "Size:", [&s] { return &s.size; }, 0, 250, "px");
        contourRow(g, "Contour:", [&s] { return &s.contour; }, [&s] { return &s.antiAliased; });
        checkRow(g, "Invert", [&s] { return &s.invert; });
        defaultButtons(p, Satin);
    }
    {
        QVBoxLayout* p = addPage(ColorOverlay, "Color Overlay");
        QGridLayout* g = group(p, "Color");
        blendColorRow(g, "Blend Mode:", [this] { return &colorOv().blend; }, [this] { return &colorOv().fill.color; });
        sliderRow(g, "Opacity:", [this] { return &colorOv().opacity; }, 0, 100, "%");
        defaultButtons(p, ColorOverlay);
    }
    {
        QVBoxLayout* p = addPage(GradientOverlay, "Gradient Overlay");
        QGridLayout* g = group(p, "Gradient");
        {
            auto* c = new QComboBox(this);
            for (const auto& m : blendModes())
                if (m.mode != BlendMode::PassThrough)
                    c->addItem(m.name, int(m.mode));
            g->addWidget(new QLabel("Blend Mode:", this), g->rowCount(), 0, Qt::AlignRight);
            g->addWidget(c, g->rowCount() - 1, 1, 1, 2);
            m_loaders.push_back([this, c] {
                QSignalBlocker b(c);
                c->setCurrentIndex(c->findData(int(gradOv().blend)));
            });
            connect(c, &QComboBox::currentIndexChanged, this, [this, c] {
                if (m_loading) return;
                gradOv().blend = BlendMode(c->currentData().toInt());
                changed();
            });
        }
        sliderRow(g, "Opacity:", [this] { return &gradOv().opacity; }, 0, 100, "%");
        gradientRow(g, "Gradient:", [this] { return &gradOv().fill; });
        defaultButtons(p, GradientOverlay);
    }
    {
        OverlayFx& o = m_style.patternOverlay;
        QVBoxLayout* p = addPage(PatternOverlay, "Pattern Overlay");
        QGridLayout* g = group(p, "Pattern");
        {
            auto* c = new QComboBox(this);
            for (const auto& m : blendModes())
                if (m.mode != BlendMode::PassThrough)
                    c->addItem(m.name, int(m.mode));
            g->addWidget(new QLabel("Blend Mode:", this), g->rowCount(), 0, Qt::AlignRight);
            g->addWidget(c, g->rowCount() - 1, 1, 1, 2);
            m_loaders.push_back([c, &o] {
                QSignalBlocker b(c);
                c->setCurrentIndex(c->findData(int(o.blend)));
            });
            connect(c, &QComboBox::currentIndexChanged, this, [this, c, &o] {
                if (m_loading) return;
                o.blend = BlendMode(c->currentData().toInt());
                changed();
            });
        }
        sliderRow(g, "Opacity:", [&o] { return &o.opacity; }, 0, 100, "%");
        patternRow(g, "Pattern:", [&o] { return &o.fill.pattern; }, [&o] { return &o.fill.patternName; });
        doubleRow(g, "Scale:", [&o] { return &o.fill.scale; }, 1, 1000, "%");
        defaultButtons(p, PatternOverlay);
    }
    glowPage(OuterGlow, "Outer Glow", m_style.outerGlow, false);
    shadowPage(DropShadow, "Drop Shadow", [this] { return &drop(); }, true);

    // Right column
    auto* right = new QVBoxLayout;
    auto* ok = new QPushButton("OK", this);
    auto* cancel = new QPushButton("Cancel", this);
    auto* newStyle = new QPushButton("New Style…", this);
    ok->setDefault(true);
    for (QPushButton* b : {ok, cancel, newStyle})
        b->setMinimumWidth(130);
    connect(ok, &QPushButton::clicked, this, &QDialog::accept);
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(newStyle, &QPushButton::clicked, this, [this] {
        const QString name = QInputDialog::getText(this, "New Style", "Name:", QLineEdit::Normal, m_name->text() + " Style");
        if (!name.isEmpty())
            StyleLibrary::addUser(name, m_style);
    });
    m_preview = new QCheckBox("Preview", this);
    m_preview->setChecked(true);
    connect(m_preview, &QCheckBox::toggled, this, [this] { m_timer->start(); });
    m_swatch = new QLabel(this);
    m_swatch->setFixedSize(130, 110);
    m_swatch->setAlignment(Qt::AlignCenter);
    m_swatch->setStyleSheet("background: #2b2b2b; border: 1px solid #1a1a1a;");
    right->addWidget(ok);
    right->addWidget(cancel);
    right->addWidget(newStyle);
    right->addSpacing(6);
    right->addWidget(m_preview);
    right->addWidget(m_swatch);
    right->addStretch();

    auto* middle = new QHBoxLayout;
    middle->addWidget(listFrame);
    middle->addWidget(m_pages, 1);
    middle->addSpacing(8);
    middle->addLayout(right);
    auto* lay = new QVBoxLayout(this);
    lay->addLayout(nameRow);
    lay->addLayout(middle, 1);
    resize(860, 600);

    reload();
    // Which page to open (page 0 = Blending Options, then pageNames() order).
    static const Kind kPage[] = {Blending, Bevel, Stroke, InnerShadow, InnerGlow, Satin, ColorOverlay, GradientOverlay,
                                 PatternOverlay, OuterGlow, DropShadow};
    const Kind start = kPage[std::clamp(page, 0, int(std::size(kPage)) - 1)];
    // Opening an effect's page turns it on, like the familiar editor.
    select(start, 0, page > 0);
    updateSwatch();
}

// ---------------------------------------------------------------- the effect list

void LayerStyleDialog::buildList()
{
    QLayout* lay = m_listHost->layout();
    while (QLayoutItem* it = lay->takeAt(0)) {
        if (QWidget* w = it->widget())
            w->deleteLater();
        delete it;
    }
    auto isOn = [this](Kind k) {
        for (int i = 0; i < count(k); ++i)
            if (bool* t = toggle(k, i); t && *t)
                return true;
        return false;
    };
    for (int k = 0; k < KindCount; ++k) {
        const Kind kind = Kind(k);
        const bool sub = kind == Contour || kind == Texture;
        if (!m_showAll && k >= Bevel && !isOn(kind) && !(sub && m_style.bevel.on))
            continue;
        for (int i = 0; i < count(kind); ++i) {
            auto* row = new ListRow(m_listHost);
            const bool selected = kind == m_kind && (i == m_inst[kind] || !canRepeat(kind));
            row->setProperty("selected", selected);
            row->setStyleSheet(selected ? "QFrame#LayerStyleRow { background: #4b4b4b; }" : "");
            row->setFixedHeight(26);
            auto* h = new QHBoxLayout(row);
            h->setContentsMargins(sub ? 24 : 6, 0, 4, 0);
            h->setSpacing(6);
            bool* t = toggle(kind, i);
            if (t) {
                auto* c = new QCheckBox(row);
                c->setChecked(*t);
                h->addWidget(c);
                connect(c, &QCheckBox::toggled, this, [this, kind, i](bool on) {
                    if (bool* tt = toggle(kind, i))
                        *tt = on;
                    if (kind == Bevel || on)
                        QTimer::singleShot(0, this, [this] { buildList(); });
                    changed();
                });
            }
            auto* label = new QLabel(kKindNames[k], row);
            if (!t)
                label->setStyleSheet("font-weight: 600;");
            h->addWidget(label, 1);
            if (canRepeat(kind)) {
                auto* plus = new QToolButton(row);
                plus->setText("+");
                plus->setToolTip("Add another " + QString(kKindNames[k]));
                plus->setFixedSize(18, 18);
                plus->setObjectName("LayerStylePlus");
                connect(plus, &QToolButton::clicked, this, [this, kind] { addCopy(kind); });
                h->addWidget(plus);
            }
            row->clicked = [this, kind, i] { select(kind, i, true); };
            lay->addWidget(row);
        }
    }
    static_cast<QVBoxLayout*>(lay)->addStretch(1);
    const bool multiple = canRepeat(m_kind) && count(m_kind) > 1;
    m_up->setEnabled(multiple && m_inst[m_kind] > 0);
    m_down->setEnabled(multiple && m_inst[m_kind] < count(m_kind) - 1);
    m_trash->setEnabled(m_kind >= Bevel);
}

void LayerStyleDialog::select(Kind kind, int instance, bool turnOn)
{
    m_kind = kind;
    m_inst[kind] = std::clamp(instance, 0, count(kind) - 1);
    m_pages->setCurrentIndex(m_pageOf[kind]);
    // Clicking an effect's name ticks it, like the familiar editor.
    if (turnOn)
        if (bool* t = toggle(kind, m_inst[kind]); t && !*t) {
            *t = true;
            if ((kind == Contour || kind == Texture) && !m_style.bevel.on)
                m_style.bevel.on = true;
            changed();
        }
    reload();
    buildList();
}

void LayerStyleDialog::addCopy(Kind kind)
{
    auto add = [](auto& first, auto& more, int at) {
        auto copy = first;
        if (at > 0 && at <= int(more.size()))
            copy = more[size_t(at - 1)];
        copy.on = true;
        more.insert(more.begin() + std::min(at, int(more.size())), copy);
    };
    const int at = m_inst[kind];
    switch (kind) {
    case DropShadow: add(m_style.dropShadow, m_style.moreDropShadows, at); break;
    case InnerShadow: add(m_style.innerShadow, m_style.moreInnerShadows, at); break;
    case ColorOverlay: add(m_style.colorOverlay, m_style.moreColorOverlays, at); break;
    case GradientOverlay: add(m_style.gradientOverlay, m_style.moreGradientOverlays, at); break;
    case Stroke: add(m_style.stroke, m_style.moreStrokes, at); break;
    default: return;
    }
    m_kind = kind;
    m_inst[kind] = at + 1;
    m_pages->setCurrentIndex(m_pageOf[kind]);
    reload();
    buildList();
    changed();
}

void LayerStyleDialog::removeSelected()
{
    const Kind kind = m_kind;
    const int i = m_inst[kind];
    auto del = [i](auto& first, auto& more) {
        if (more.empty()) {
            first.on = false;
            return;
        }
        if (i == 0) {
            first = more.front();
            more.erase(more.begin());
        } else if (i <= int(more.size())) {
            more.erase(more.begin() + (i - 1));
        }
    };
    switch (kind) {
    case DropShadow: del(m_style.dropShadow, m_style.moreDropShadows); break;
    case InnerShadow: del(m_style.innerShadow, m_style.moreInnerShadows); break;
    case ColorOverlay: del(m_style.colorOverlay, m_style.moreColorOverlays); break;
    case GradientOverlay: del(m_style.gradientOverlay, m_style.moreGradientOverlays); break;
    case Stroke: del(m_style.stroke, m_style.moreStrokes); break;
    default:
        if (bool* t = toggle(kind, 0))
            *t = false;
    }
    m_inst[kind] = std::clamp(i - 1, 0, count(kind) - 1);
    reload();
    buildList();
    changed();
}

void LayerStyleDialog::moveSelected(int dir)
{
    const Kind kind = m_kind;
    const int i = m_inst[kind], j = i + dir;
    if (j < 0 || j >= count(kind))
        return;
    auto swap = [i, j](auto& first, auto& more) {
        auto& a = i == 0 ? first : more[size_t(i - 1)];
        auto& b = j == 0 ? first : more[size_t(j - 1)];
        std::swap(a, b);
    };
    switch (kind) {
    case DropShadow: swap(m_style.dropShadow, m_style.moreDropShadows); break;
    case InnerShadow: swap(m_style.innerShadow, m_style.moreInnerShadows); break;
    case ColorOverlay: swap(m_style.colorOverlay, m_style.moreColorOverlays); break;
    case GradientOverlay: swap(m_style.gradientOverlay, m_style.moreGradientOverlays); break;
    case Stroke: swap(m_style.stroke, m_style.moreStrokes); break;
    default: return;
    }
    m_inst[kind] = j;
    reload();
    buildList();
    changed();
}

// ---------------------------------------------------------------- defaults

namespace {
const char* jsonKey(int kind)
{
    switch (kind) {
    case LayerStyleDialog::Bevel: return "bevel";
    case LayerStyleDialog::Stroke: return "stroke";
    case LayerStyleDialog::InnerShadow: return "innerShadow";
    case LayerStyleDialog::InnerGlow: return "innerGlow";
    case LayerStyleDialog::Satin: return "satin";
    case LayerStyleDialog::ColorOverlay: return "colorOverlay";
    case LayerStyleDialog::GradientOverlay: return "gradientOverlay";
    case LayerStyleDialog::PatternOverlay: return "patternOverlay";
    case LayerStyleDialog::OuterGlow: return "outerGlow";
    case LayerStyleDialog::DropShadow: return "dropShadow";
    default: return nullptr;
    }
}
} // namespace

void LayerStyleDialog::saveDefault(Kind kind)
{
    const char* key = jsonKey(kind);
    if (!key)
        return;
    LayerStyle t;
    t.bevel = m_style.bevel;
    t.stroke = strokeFx();
    t.innerShadow = inner();
    t.innerGlow = m_style.innerGlow;
    t.satin = m_style.satin;
    t.colorOverlay = colorOv();
    t.gradientOverlay = gradOv();
    t.patternOverlay = m_style.patternOverlay;
    t.outerGlow = m_style.outerGlow;
    t.dropShadow = drop();
    QSettings().setValue(QString("layerStyle/default/") + key,
                         QJsonDocument(t.toJson().value(key).toObject()).toJson(QJsonDocument::Compact));
}

void LayerStyleDialog::resetDefault(Kind kind)
{
    const char* key = jsonKey(kind);
    if (!key)
        return;
    const QByteArray saved = QSettings().value(QString("layerStyle/default/") + key).toByteArray();
    QJsonObject o;
    if (!saved.isEmpty())
        o[key] = QJsonDocument::fromJson(saved).object();
    const LayerStyle d = LayerStyle::fromJson(o);
    switch (kind) {
    case Bevel: m_style.bevel = d.bevel; break;
    case Stroke: strokeFx() = d.stroke; break;
    case InnerShadow: inner() = d.innerShadow; break;
    case InnerGlow: m_style.innerGlow = d.innerGlow; break;
    case Satin: m_style.satin = d.satin; break;
    case ColorOverlay: colorOv() = d.colorOverlay; break;
    case GradientOverlay: gradOv() = d.gradientOverlay; break;
    case PatternOverlay: m_style.patternOverlay = d.patternOverlay; break;
    case OuterGlow: m_style.outerGlow = d.outerGlow; break;
    case DropShadow: drop() = d.dropShadow; break;
    default: break;
    }
    if (bool* t = toggle(kind, m_inst[kind]))
        *t = true;
    if (kind == PatternOverlay && m_style.patternOverlay.fill.pattern.isNull() && !Patterns::all().empty()) {
        m_style.patternOverlay.fill.pattern = Patterns::at(0).image;
        m_style.patternOverlay.fill.patternName = Patterns::at(0).name;
    }
    reload();
    buildList();
    changed();
}

void LayerStyleDialog::defaultButtons(QVBoxLayout* page, Kind kind)
{
    auto* h = new QHBoxLayout;
    h->addStretch();
    auto* make = new QPushButton("Make Default", this);
    auto* reset = new QPushButton("Reset to Default", this);
    connect(make, &QPushButton::clicked, this, [this, kind] { saveDefault(kind); });
    connect(reset, &QPushButton::clicked, this, [this, kind] { resetDefault(kind); });
    h->addWidget(make);
    h->addWidget(reset);
    h->addStretch();
    page->addStretch();
    page->addLayout(h);
}

// ---------------------------------------------------------------- page building

QVBoxLayout* LayerStyleDialog::addPage(Kind kind, const QString& title)
{
    auto* w = new QWidget(m_pages);
    auto* outer = new QVBoxLayout(w);
    outer->setContentsMargins(6, 0, 6, 0);
    auto* t = new QLabel(title, w);
    t->setStyleSheet("font-weight: 600; font-size: 13px;");
    outer->addWidget(t);
    m_pageOf[kind] = m_pages->addWidget(w);
    return outer;
}

QGridLayout* LayerStyleDialog::group(QVBoxLayout* page, const QString& title)
{
    auto* box = new QGroupBox(title, this);
    auto* g = new QGridLayout(box);
    g->setColumnMinimumWidth(0, 110);
    g->setColumnStretch(1, 1);
    g->setHorizontalSpacing(8);
    g->setVerticalSpacing(5);
    page->addWidget(box);
    return g;
}

void LayerStyleDialog::sliderRow(QGridLayout* g, const QString& label, const Get<int>& v, int min, int max,
                                 const QString& unit)
{
    const int row = g->rowCount();
    auto* s = new QSlider(Qt::Horizontal, this);
    s->setRange(min, std::min(max, 1000));
    auto* spin = new QSpinBox(this);
    spin->setRange(min, max);
    spin->setFixedWidth(70);
    spin->setButtonSymbols(QAbstractSpinBox::NoButtons);
    spin->setAlignment(Qt::AlignRight);
    g->addWidget(new QLabel(label, this), row, 0, Qt::AlignRight);
    g->addWidget(s, row, 1);
    g->addWidget(spin, row, 2);
    g->addWidget(new QLabel(unit, this), row, 3);
    m_loaders.push_back([s, spin, v] {
        QSignalBlocker b1(s), b2(spin);
        s->setValue(*v());
        spin->setValue(*v());
    });
    connect(s, &QSlider::valueChanged, this, [this, spin, v](int x) {
        if (m_loading) return;
        *v() = x;
        QSignalBlocker b(spin);
        spin->setValue(x);
        changed();
    });
    connect(spin, &QSpinBox::valueChanged, this, [this, s, v](int x) {
        if (m_loading) return;
        *v() = x;
        QSignalBlocker b(s);
        s->setValue(x);
        changed();
    });
}

void LayerStyleDialog::doubleRow(QGridLayout* g, const QString& label, const Get<double>& v, double min, double max,
                                 const QString& unit)
{
    const int row = g->rowCount();
    auto* spin = new QDoubleSpinBox(this);
    spin->setRange(min, max);
    spin->setDecimals(0);
    spin->setFixedWidth(70);
    spin->setButtonSymbols(QAbstractSpinBox::NoButtons);
    spin->setAlignment(Qt::AlignRight);
    g->addWidget(new QLabel(label, this), row, 0, Qt::AlignRight);
    auto* h = new QHBoxLayout;
    h->addWidget(spin);
    h->addWidget(new QLabel(unit, this));
    h->addStretch();
    g->addLayout(h, row, 1, 1, 3);
    m_loaders.push_back([spin, v] {
        QSignalBlocker b(spin);
        spin->setValue(*v());
    });
    connect(spin, &QDoubleSpinBox::valueChanged, this, [this, v](double x) {
        if (m_loading) return;
        *v() = x;
        changed();
    });
}

void LayerStyleDialog::comboRow(QGridLayout* g, const QString& label, const Get<int>& v, const QStringList& items)
{
    const int row = g->rowCount();
    auto* c = new QComboBox(this);
    c->addItems(items);
    g->addWidget(new QLabel(label, this), row, 0, Qt::AlignRight);
    g->addWidget(c, row, 1);
    m_loaders.push_back([c, v] {
        QSignalBlocker b(c);
        c->setCurrentIndex(*v());
    });
    connect(c, &QComboBox::currentIndexChanged, this, [this, v](int i) {
        if (m_loading) return;
        *v() = i;
        changed();
    });
}

void LayerStyleDialog::colorRow(QGridLayout* g, const QString& label, const Get<QColor>& color)
{
    const int row = g->rowCount();
    auto* b = new QToolButton(this);
    b->setFixedSize(40, 22);
    b->setToolTip("Click to choose the color");
    g->addWidget(new QLabel(label, this), row, 0, Qt::AlignRight);
    g->addWidget(b, row, 1, Qt::AlignLeft);
    auto paint = [b, color] {
        b->setIcon(swatchPixmap(*color(), QSize(34, 16)));
        b->setIconSize(QSize(34, 16));
    };
    m_loaders.push_back(paint);
    connect(b, &QToolButton::clicked, this, [this, color, paint] {
        const QColor c = ColorPickerDialog::getColor(*color(), this, "Choose a Color");
        if (!c.isValid())
            return;
        *color() = c;
        paint();
        changed();
    });
}

void LayerStyleDialog::blendColorRow(QGridLayout* g, const QString& label, const Get<BlendMode>& mode,
                                     const Get<QColor>& color)
{
    const int row = g->rowCount();
    auto* c = new QComboBox(this);
    for (const auto& m : blendModes())
        if (m.mode != BlendMode::PassThrough)
            c->addItem(m.name, int(m.mode));
    auto* b = new QToolButton(this);
    b->setFixedSize(40, 22);
    b->setToolTip("Click to choose the color");
    g->addWidget(new QLabel(label, this), row, 0, Qt::AlignRight);
    g->addWidget(c, row, 1);
    g->addWidget(b, row, 2, 1, 2, Qt::AlignLeft);
    auto paint = [b, color] {
        b->setIcon(swatchPixmap(*color(), QSize(34, 16)));
        b->setIconSize(QSize(34, 16));
    };
    m_loaders.push_back([c, mode, paint] {
        QSignalBlocker bl(c);
        c->setCurrentIndex(c->findData(int(*mode())));
        paint();
    });
    connect(c, &QComboBox::currentIndexChanged, this, [this, c, mode] {
        if (m_loading) return;
        *mode() = BlendMode(c->currentData().toInt());
        changed();
    });
    connect(b, &QToolButton::clicked, this, [this, color, paint] {
        const QColor col = ColorPickerDialog::getColor(*color(), this, "Choose a Color");
        if (!col.isValid())
            return;
        *color() = col;
        paint();
        changed();
    });
}

void LayerStyleDialog::angleRow(QGridLayout* g, const QString& label, const Get<double>& angle, const Get<bool>& global)
{
    const int row = g->rowCount();
    auto* dial = new AngleDial(this);
    auto* spin = new QDoubleSpinBox(this);
    spin->setRange(-180, 180);
    spin->setDecimals(0);
    spin->setFixedWidth(56);
    spin->setButtonSymbols(QAbstractSpinBox::NoButtons);
    spin->setAlignment(Qt::AlignRight);
    auto* h = new QHBoxLayout;
    h->addWidget(dial);
    h->addWidget(spin);
    h->addWidget(new QLabel("°", this));
    QCheckBox* use = nullptr;
    if (global) {
        use = new QCheckBox("Use Global Light", this);
        h->addSpacing(8);
        h->addWidget(use);
    }
    h->addStretch();
    g->addWidget(new QLabel(label, this), row, 0, Qt::AlignRight);
    g->addLayout(h, row, 1, 1, 3);
    m_loaders.push_back([dial, spin, angle, use, global] {
        QSignalBlocker b(spin);
        spin->setValue(*angle());
        dial->setAngle(*angle());
        if (use) {
            QSignalBlocker b2(use);
            use->setChecked(*global());
        }
    });
    dial->moved = [this, spin, angle](double a) {
        *angle() = a;
        QSignalBlocker b(spin);
        spin->setValue(a);
        changed();
    };
    connect(spin, &QDoubleSpinBox::valueChanged, this, [this, dial, angle](double a) {
        if (m_loading) return;
        *angle() = a;
        dial->setAngle(a);
        changed();
    });
    if (use)
        connect(use, &QCheckBox::toggled, this, [this, global](bool on) {
            if (m_loading) return;
            *global() = on;
            reload(); // the angle shown switches between the effect's own and the global one
            changed();
        });
}

void LayerStyleDialog::checkRow(QGridLayout* g, const QString& label, const Get<bool>& v, int column)
{
    const int row = g->rowCount();
    auto* c = new QCheckBox(label, this);
    g->addWidget(c, row, column, 1, 3);
    m_loaders.push_back([c, v] {
        QSignalBlocker b(c);
        c->setChecked(*v());
    });
    connect(c, &QCheckBox::toggled, this, [this, v](bool on) {
        if (m_loading) return;
        *v() = on;
        changed();
    });
}

void LayerStyleDialog::contourRow(QGridLayout* g, const QString& label, const Get<int>& contour, const Get<bool>& antiAliased)
{
    const int row = g->rowCount();
    auto* b = new QToolButton(this);
    b->setPopupMode(QToolButton::InstantPopup);
    b->setIconSize(QSize(30, 30));
    b->setFixedSize(46, 36);
    auto* menu = new QMenu(b);
    const QStringList names = LayerStyles::contourNames();
    for (int i = 0; i < names.size(); ++i)
        menu->addAction(QIcon(QPixmap::fromImage(LayerStyles::contourIcon(i, 30))), names[i], this, [this, i, contour, b] {
            *contour() = i;
            b->setIcon(QIcon(QPixmap::fromImage(LayerStyles::contourIcon(i, 30))));
            b->setToolTip(LayerStyles::contourNames().value(i));
            changed();
        });
    b->setMenu(menu);
    auto* aa = new QCheckBox("Anti-aliased", this);
    auto* h = new QHBoxLayout;
    h->addWidget(b);
    h->addSpacing(8);
    h->addWidget(aa);
    h->addStretch();
    g->addWidget(new QLabel(label, this), row, 0, Qt::AlignRight);
    g->addLayout(h, row, 1, 1, 3);
    m_loaders.push_back([b, aa, contour, antiAliased] {
        b->setIcon(QIcon(QPixmap::fromImage(LayerStyles::contourIcon(*contour(), 30))));
        b->setToolTip(LayerStyles::contourNames().value(*contour()));
        QSignalBlocker bl(aa);
        aa->setChecked(*antiAliased());
    });
    connect(aa, &QCheckBox::toggled, this, [this, antiAliased](bool on) {
        if (m_loading) return;
        *antiAliased() = on;
        changed();
    });
}

void LayerStyleDialog::patternRow(QGridLayout* g, const QString& label, const Get<QImage>& image, const Get<QString>& name)
{
    const int row = g->rowCount();
    auto* c = new QComboBox(this);
    c->setIconSize(QSize(28, 28));
    for (int i = 0; i < int(Patterns::all().size()); ++i)
        c->addItem(QIcon(QPixmap::fromImage(Patterns::thumbnail(i, 28))), Patterns::at(i).name);
    g->addWidget(new QLabel(label, this), row, 0, Qt::AlignRight);
    g->addWidget(c, row, 1, 1, 2);
    m_loaders.push_back([c, name] {
        QSignalBlocker b(c);
        c->setCurrentIndex(std::max(0, c->findText(*name())));
    });
    connect(c, &QComboBox::currentIndexChanged, this, [this, image, name](int i) {
        if (m_loading || i < 0) return;
        *image() = Patterns::at(i).image;
        *name() = Patterns::at(i).name;
        changed();
    });
}

void LayerStyleDialog::gradientRow(QGridLayout* g, const QString& label, const Get<FillData>& fill)
{
    int row = g->rowCount();
    auto* bar = new QToolButton(this);
    bar->setPopupMode(QToolButton::InstantPopup);
    bar->setFixedSize(190, 24);
    bar->setIconSize(QSize(184, 18));
    bar->setToolTip("Click to pick or edit the gradient");
    auto* menu = new QMenu(bar);
    auto paint = [bar, fill] { bar->setIcon(gradientPixmap(fill()->stops, fill()->reverse, QSize(184, 18))); };
    connect(menu, &QMenu::aboutToShow, this, [this, menu, fill, paint] {
        menu->clear();
        const auto& all = GradientLibrary::all();
        for (int i = 0; i < int(all.size()); ++i)
            menu->addAction(QIcon(QPixmap::fromImage(GradientLibrary::swatch(i, QSize(60, 14), Qt::black, Qt::white))),
                            all[size_t(i)].name, this, [this, i, fill, paint] {
                                fill()->setGradient(GradientLibrary::definition(i).fixedTo(Qt::black, Qt::white));
                                paint();
                                changed();
                            });
        menu->addSeparator();
        menu->addAction("Edit Gradient…", this, [this, fill, paint] {
            const FillData before = *fill();
            auto put = [this, fill, paint](const GradientDef& d) { fill()->setGradient(d); paint(); changed(); };
            GradientDef d = before.gradientDef();
            if (GradientDialog::edit(d, this, Qt::black, Qt::white, put)) {
                put(d);
            } else {
                *fill() = before;
                paint();
                changed();
            }
        });
        menu->addAction("Start Color…", this, [this, fill, paint] {
            const QColor c = ColorPickerDialog::getColor(fill()->stops.first().second, this, "Gradient Start");
            if (c.isValid()) { fill()->setEndColor(false, c); paint(); changed(); }
        });
        menu->addAction("End Color…", this, [this, fill, paint] {
            const QColor c = ColorPickerDialog::getColor(fill()->stops.last().second, this, "Gradient End");
            if (c.isValid()) { fill()->setEndColor(true, c); paint(); changed(); }
        });
    });
    bar->setMenu(menu);
    auto* reverse = new QCheckBox("Reverse", this);
    auto* h = new QHBoxLayout;
    h->addWidget(bar);
    h->addSpacing(8);
    h->addWidget(reverse);
    h->addStretch();
    g->addWidget(new QLabel(label, this), row, 0, Qt::AlignRight);
    g->addLayout(h, row, 1, 1, 3);
    m_loaders.push_back([paint, reverse, fill] {
        if (fill()->stops.size() < 2)
            fill()->stops = {{0.0, Qt::black}, {1.0, Qt::white}};
        paint();
        QSignalBlocker b(reverse);
        reverse->setChecked(fill()->reverse);
    });
    connect(reverse, &QCheckBox::toggled, this, [this, fill, paint](bool on) {
        if (m_loading) return;
        fill()->reverse = on;
        paint();
        changed();
    });
    comboRow(g, "Style:", [fill] { return &fill()->gradientStyle; }, {"Linear", "Radial", "Angle", "Reflected", "Diamond"});
    angleRow(g, "Angle:", [fill] { return &fill()->angle; }, nullptr);
    doubleRow(g, "Scale:", [fill] { return &fill()->scale; }, 10, 150, "%");
}

// ---------------------------------------------------------------- updates

void LayerStyleDialog::reload()
{
    m_loading = true;
    for (auto& f : m_loaders)
        f();
    m_loading = false;
}

void LayerStyleDialog::changed()
{
    if (m_loading)
        return;
    m_timer->start();
}

void LayerStyleDialog::updateSwatch()
{
    m_swatch->setPixmap(QPixmap::fromImage(StyleLibrary::thumb(m_style, 100)));
}

void LayerStyleDialog::preview()
{
    updateSwatch();
    Layer* l = m_doc->findLayer(m_layerId);
    if (!l)
        return;
    if (m_preview->isChecked()) {
        l->style = std::make_shared<LayerStyle>(m_style);
        l->opacity = qRound(m_opacity * 2.55);
        l->fillOpacity = qRound(m_fill * 2.55);
        l->blend = m_blend;
        l->blendThis = m_blendThis;
        l->blendUnder = m_blendUnder;
    } else {
        l->style = m_original;
        l->opacity = m_origOpacity;
        l->fillOpacity = m_origFill;
        l->blend = m_origBlend;
        l->blendThis = m_origThis;
        l->blendUnder = m_origUnder;
    }
    m_doc->refresh();
}

void LayerStyleDialog::done(int result)
{
    m_timer->stop();
    Layer* l = m_doc->findLayer(m_layerId);
    if (l) {
        if (result == QDialog::Accepted) {
            LayerStyle t = m_style;
            t.enabled = true;
            const bool hasEffects = t.any();
            l->style = hasEffects ? std::make_shared<LayerStyle>(m_style) : nullptr;
            l->opacity = qRound(m_opacity * 2.55);
            l->fillOpacity = qRound(m_fill * 2.55);
            l->blend = m_blend;
            l->blendThis = m_blendThis;
            l->blendUnder = m_blendUnder;
            const QString name = m_name->text().trimmed();
            if (!name.isEmpty() && name != m_origName)
                l->name = name;
            if (l->isBackground && (l->style || m_opacity < 100 || m_fill < 100 || l->blendIfActive())) {
                l->isBackground = false; // effects need a normal layer
                if (name.isEmpty() || name == m_origName)
                    l->name = "Layer 0";
            }
            m_doc->commit("Layer Style");
        } else {
            l->style = m_original;
            l->opacity = m_origOpacity;
            l->fillOpacity = m_origFill;
            l->blend = m_origBlend;
            l->blendThis = m_origThis;
            l->blendUnder = m_origUnder;
            m_doc->refresh();
        }
    }
    QDialog::done(result);
}
