#include "dialogs/GradientDialog.h"

#include "GradientLibrary.h"
#include "dialogs/ColorPickerDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QRandomGenerator>
#include <QSpinBox>
#include <QStackedWidget>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

// ------------------------------------------------------------------ the bar

namespace {
constexpr double kStop = 5.5; // half the width of a stop marker
}

GradientBar::GradientBar(QWidget* parent) : QWidget(parent)
{
    setMinimumSize(360, 76);
    setFocusPolicy(Qt::ClickFocus);
    setToolTip("Click above the bar to add an opacity stop, below it to add a colour stop.\n"
               "Drag a stop away from the bar to remove it. Drag the diamonds to shift the middle of a blend.");
}

QRectF GradientBar::bar() const { return QRectF(10, 20, width() - 20, height() - 40); }
double GradientBar::toX(double pos) const { return bar().left() + pos * bar().width(); }
double GradientBar::toPos(double x) const { return std::clamp((x - bar().left()) / bar().width(), 0.0, 1.0); }

void GradientBar::setDef(const GradientDef& d, const QColor& fg, const QColor& bg)
{
    m_def = d;
    m_def.sort();
    m_fg = fg;
    m_bg = bg;
    const int n = int(m_kind == Alpha || m_kind == AlphaMid ? m_def.alphas.size() : m_def.colors.size());
    if (m_index >= n || m_kind == None) {
        m_kind = Color;
        m_index = 0;
    }
    update();
}

void GradientBar::select(Kind kind, int index)
{
    m_kind = kind;
    m_index = index;
    update();
    emit selectionChanged();
}

void GradientBar::touched()
{
    update();
    emit changed();
}

void GradientBar::removeSelected()
{
    if (m_kind == Color && m_def.colors.size() > 2) {
        m_def.colors.removeAt(m_index);
        m_index = std::max(0, m_index - 1);
    } else if (m_kind == Alpha && m_def.alphas.size() > 2) {
        m_def.alphas.removeAt(m_index);
        m_index = std::max(0, m_index - 1);
    } else {
        return;
    }
    touched();
    emit selectionChanged();
}

void GradientBar::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    const QRectF r = bar();
    p.setClipRect(r);
    for (int y = 0; y * 6 < r.height(); ++y)
        for (int x = 0; x * 6 < r.width(); ++x)
            p.fillRect(QRectF(r.left() + x * 6, r.top() + y * 6, 6, 6), (x + y) % 2 ? QColor(200, 200, 200) : QColor(Qt::white));
    QLinearGradient g(r.topLeft(), r.topRight());
    g.setStops(m_def.stops(m_fg, m_bg));
    p.fillRect(r, g);
    p.setClipping(false);
    p.setPen(QColor(20, 20, 20));
    p.setBrush(Qt::NoBrush);
    p.drawRect(r);
    p.setRenderHint(QPainter::Antialiasing);
    auto marker = [&](double pos, bool above, const QColor& fill, bool selected) {
        const double x = toX(pos), y = above ? r.top() : r.bottom(), s = above ? -1 : 1;
        QPainterPath tip;
        tip.moveTo(x, y + s);
        tip.lineTo(x + kStop, y + s * 6);
        tip.lineTo(x - kStop, y + s * 6);
        tip.closeSubpath();
        p.setPen(QPen(QColor(20, 20, 20), 1));
        p.setBrush(selected ? QColor(0x2d, 0x8c, 0xeb) : QColor(150, 150, 150));
        p.drawPath(tip);
        const QRectF box(x - kStop, above ? y - 17 : y + 6, kStop * 2, 11);
        p.setBrush(selected ? QColor(0x2d, 0x8c, 0xeb) : QColor(150, 150, 150));
        p.drawRect(box);
        p.setPen(Qt::NoPen);
        p.setBrush(fill);
        p.drawRect(box.adjusted(2, 2, -2, -2));
    };
    auto diamond = [&](double pos, bool above, bool selected) {
        const QPointF c(toX(pos), above ? r.top() - 6 : r.bottom() + 6);
        QPolygonF d({c + QPointF(0, -4.5), c + QPointF(4.5, 0), c + QPointF(0, 4.5), c + QPointF(-4.5, 0)});
        p.setPen(QPen(QColor(20, 20, 20), 1));
        p.setBrush(selected ? QColor(0x2d, 0x8c, 0xeb) : QColor(210, 210, 210));
        p.drawPolygon(d);
    };
    // Midpoints beside the selected stop.
    auto mids = [&](const auto& stops, Kind stop, Kind mid) {
        if (m_kind != stop && m_kind != mid)
            return;
        for (int i = 0; i + 1 < int(stops.size()); ++i) {
            const bool shown = m_kind == mid ? std::abs(i - m_index) <= 1 : i == m_index || i == m_index - 1;
            if (shown && stops[i + 1].pos - stops[i].pos > 0.02)
                diamond(stops[i].pos + (stops[i + 1].pos - stops[i].pos) * stops[i].mid, stop == Alpha, m_kind == mid && i == m_index);
        }
    };
    mids(m_def.alphas, Alpha, AlphaMid);
    mids(m_def.colors, Color, ColorMid);
    for (int i = 0; i < int(m_def.alphas.size()); ++i) {
        const int v = qRound(255 * (1 - m_def.alphas[i].alpha));
        marker(m_def.alphas[i].pos, true, QColor(v, v, v), m_kind == Alpha && i == m_index);
    }
    for (int i = 0; i < int(m_def.colors.size()); ++i) {
        const auto& c = m_def.colors[i];
        const QColor shown = c.source == GradientDef::Foreground ? m_fg : c.source == GradientDef::Background ? m_bg : c.color;
        marker(c.pos, false, shown, m_kind == Color && i == m_index);
    }
}

bool GradientBar::hit(const QPointF& p, Kind* kind, int* index) const
{
    const bool above = p.y() < bar().center().y();
    double best = 8;
    auto consider = [&](double pos, Kind k, int i) {
        const double d = std::abs(p.x() - toX(pos));
        // The selected stop wins where several sit on top of each other.
        if (d < best || (d < 8 && k == m_kind && i == m_index)) {
            best = d;
            *kind = k;
            *index = i;
        }
    };
    *kind = None;
    auto all = [&](const auto& stops, Kind stop, Kind mid) {
        for (int i = 0; i < int(stops.size()); ++i)
            consider(stops[i].pos, stop, i);
        if (*kind == None && (m_kind == stop || m_kind == mid))
            for (int i = 0; i + 1 < int(stops.size()); ++i)
                if (m_kind == mid ? std::abs(i - m_index) <= 1 : i == m_index || i == m_index - 1)
                    consider(stops[i].pos + (stops[i + 1].pos - stops[i].pos) * stops[i].mid, mid, i);
    };
    if (above)
        all(m_def.alphas, Alpha, AlphaMid);
    else
        all(m_def.colors, Color, ColorMid);
    return *kind != None;
}

void GradientBar::mousePressEvent(QMouseEvent* e)
{
    if (e->button() != Qt::LeftButton)
        return;
    const QPointF p = e->position();
    if (bar().adjusted(0, 2, 0, -2).contains(p))
        return;
    Kind k;
    int i;
    if (!hit(p, &k, &i)) {
        const double at = toPos(p.x());
        const QGradientStops now = m_def.stops(m_fg, m_bg);
        QColor c = now.last().second;
        for (int n = 0; n + 1 < now.size(); ++n)
            if (at >= now[n].first && at <= now[n + 1].first) {
                const double f = (at - now[n].first) / std::max(1e-6, now[n + 1].first - now[n].first);
                const QColor a = now[n].second, b = now[n + 1].second;
                c = QColor::fromRgbF(float(a.redF() + (b.redF() - a.redF()) * f), float(a.greenF() + (b.greenF() - a.greenF()) * f),
                                     float(a.blueF() + (b.blueF() - a.blueF()) * f), float(a.alphaF() + (b.alphaF() - a.alphaF()) * f));
                break;
            }
        if (p.y() < bar().center().y()) {
            i = 0;
            while (i < int(m_def.alphas.size()) && m_def.alphas[i].pos <= at)
                ++i;
            m_def.alphas.insert(i, {at, c.alphaF(), 0.5});
            k = Alpha;
        } else {
            i = 0;
            while (i < int(m_def.colors.size()) && m_def.colors[i].pos <= at)
                ++i;
            m_def.colors.insert(i, {at, QColor::fromRgb(c.rgb()), 0.5, GradientDef::Fixed});
            k = Color;
        }
        select(k, i);
        touched();
    } else {
        select(k, i);
    }
    m_before = m_def;
    m_dragging = true;
    m_dropped = false;
}

void GradientBar::mouseMoveEvent(QMouseEvent* e)
{
    if (!m_dragging)
        return;
    const QPointF p = e->position();
    if (m_kind == ColorMid || m_kind == AlphaMid) {
        auto drag = [&](auto& stops) {
            const double a = stops[m_index].pos, w = stops[m_index + 1].pos - a;
            stops[m_index].mid = std::clamp((toPos(p.x()) - a) / std::max(1e-6, w), 0.05, 0.95);
        };
        if (m_kind == ColorMid)
            drag(m_def.colors);
        else
            drag(m_def.alphas);
        touched();
        emit selectionChanged();
        return;
    }
    // Far from the bar: the stop comes off (and goes back on when the pointer returns).
    const bool away = m_kind == Color ? p.y() > height() + 25 : p.y() < -25;
    auto drag = [&](auto& stops, const auto& before) {
        auto s = before[m_index];
        s.pos = toPos(p.x());
        stops = before;
        if (away && before.size() > 2) {
            stops.removeAt(m_index);
            return true;
        }
        stops[m_index] = s;
        // Stops stay in order; passing another one swaps them.
        return false;
    };
    m_dropped = m_kind == Color ? drag(m_def.colors, m_before.colors) : drag(m_def.alphas, m_before.alphas);
    const int moved = m_index;
    if (!m_dropped) {
        auto keep = [&](auto& stops) {
            const auto s = stops[moved];
            stops.removeAt(moved);
            int i = 0;
            while (i < int(stops.size()) && (stops[i].pos < s.pos || (stops[i].pos == s.pos && i < moved)))
                ++i;
            stops.insert(i, s);
            return i;
        };
        const int now = m_kind == Color ? keep(m_def.colors) : keep(m_def.alphas);
        if (now != m_index) {
            m_index = now;
            m_before = m_def;
        }
    }
    touched();
    if (!m_dropped)
        emit selectionChanged();
}

void GradientBar::mouseReleaseEvent(QMouseEvent*)
{
    m_dragging = false;
    if (m_dropped) {
        m_dropped = false;
        select(m_kind, std::max(0, m_index - 1));
    }
}

void GradientBar::mouseDoubleClickEvent(QMouseEvent* e)
{
    Kind k;
    int i;
    if (hit(e->position(), &k, &i) && k == Color) {
        m_dragging = false;
        select(k, i);
        emit colorRequested();
    }
}

void GradientBar::keyPressEvent(QKeyEvent* e)
{
    if (e->key() == Qt::Key_Delete || e->key() == Qt::Key_Backspace)
        removeSelected();
    else
        QWidget::keyPressEvent(e);
}

// ------------------------------------------------------------------ limits

RangeBar::RangeBar(QWidget* parent) : QWidget(parent)
{
    setMinimumSize(200, 24);
    setToolTip("Drag the ends to limit how low and how high this goes");
}

void RangeBar::setRange(double lo, double hi)
{
    m_lo = lo;
    m_hi = hi;
    update();
}

void RangeBar::setGradient(const QGradientStops& s)
{
    m_stops = s;
    update();
}

void RangeBar::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    const QRectF r(8, 3, width() - 16, 11);
    QLinearGradient g(r.topLeft(), r.topRight());
    g.setStops(m_stops);
    p.fillRect(r, g);
    p.setPen(QColor(20, 20, 20));
    p.drawRect(r);
    p.setRenderHint(QPainter::Antialiasing);
    for (double v : {m_lo, m_hi}) {
        const double x = r.left() + v * r.width();
        p.setBrush(v == m_lo ? QColor(60, 60, 60) : QColor(235, 235, 235));
        p.setPen(QPen(QColor(v == m_lo ? 200 : 20, v == m_lo ? 200 : 20, v == m_lo ? 200 : 20), 1));
        p.drawPolygon(QPolygonF({QPointF(x, r.bottom()), QPointF(x + 5, r.bottom() + 8), QPointF(x - 5, r.bottom() + 8)}));
    }
}

void RangeBar::mousePressEvent(QMouseEvent* e)
{
    const double v = std::clamp((e->position().x() - 8) / (width() - 16), 0.0, 1.0);
    m_drag = std::abs(v - m_lo) < std::abs(v - m_hi) || (m_lo == m_hi && v < m_lo) ? 1 : 2;
    mouseMoveEvent(e);
}

void RangeBar::mouseMoveEvent(QMouseEvent* e)
{
    if (!(e->buttons() & Qt::LeftButton))
        return;
    const double v = std::clamp((e->position().x() - 8) / (width() - 16), 0.0, 1.0);
    if (m_drag == 1)
        m_lo = std::min(v, m_hi);
    else
        m_hi = std::max(v, m_lo);
    update();
    emit changed();
}

// ------------------------------------------------------------------ the window

bool GradientDialog::edit(GradientDef& def, QWidget* parent, const QColor& fg, const QColor& bg,
                          const std::function<void(const GradientDef&)>& live)
{
    GradientDialog dlg(def, fg, bg, parent);
    if (live)
        connect(&dlg, &GradientDialog::edited, &dlg, [&] { live(dlg.def()); });
    if (dlg.exec() != QDialog::Accepted)
        return false;
    def = dlg.def();
    return true;
}

GradientDialog::GradientDialog(const GradientDef& start, const QColor& fg, const QColor& bg, QWidget* parent)
    : QDialog(parent), m_fg(fg), m_bg(bg)
{
    setWindowTitle("Gradient Editor");
    m_presets = new QListWidget(this);
    m_presets->setViewMode(QListView::IconMode);
    m_presets->setIconSize(QSize(56, 30));
    m_presets->setGridSize(QSize(64, 38));
    m_presets->setMovement(QListView::Static);
    m_presets->setResizeMode(QListView::Adjust);
    m_presets->setFixedHeight(130);
    m_name = new QLineEdit("Custom", this);
    auto* add = new QPushButton("New", this);
    add->setAutoDefault(false);
    add->setToolTip("Save this gradient as a preset with this name");
    m_type = new QComboBox(this);
    m_type->addItems({"Solid", "Noise"});

    // Solid
    auto* solid = new QWidget(this);
    m_smooth = new QSpinBox(solid);
    m_smooth->setRange(0, 100);
    m_smooth->setSuffix("%");
    m_smooth->setToolTip("Rounds the changes between three or more colours");
    m_bar = new GradientBar(solid);
    auto percent = [&](int lo) {
        auto* s = new QSpinBox(solid);
        s->setRange(lo, 100);
        s->setSuffix("%");
        return s;
    };
    m_opacity = percent(0);
    m_opacityAt = percent(0);
    m_colorAt = percent(0);
    m_opacityDelete = new QPushButton("Delete", solid);
    m_colorDelete = new QPushButton("Delete", solid);
    m_color = new QToolButton(solid);
    m_color->setIconSize(QSize(46, 16));
    m_source = new QComboBox(solid);
    m_source->addItems({"User Color", "Foreground", "Background"});
    m_source->setToolTip("Foreground and Background follow the tool colours whenever the gradient is used");
    auto* stops = new QGroupBox("Stops", solid);
    auto* sg = new QGridLayout(stops);
    sg->addWidget(new QLabel("Opacity:", stops), 0, 0);
    sg->addWidget(m_opacity, 0, 1);
    sg->addWidget(new QLabel("Location:", stops), 0, 3);
    sg->addWidget(m_opacityAt, 0, 4);
    sg->addWidget(m_opacityDelete, 0, 5);
    sg->addWidget(new QLabel("Color:", stops), 1, 0);
    sg->addWidget(m_color, 1, 1);
    sg->addWidget(m_source, 1, 2);
    sg->addWidget(new QLabel("Location:", stops), 1, 3);
    sg->addWidget(m_colorAt, 1, 4);
    sg->addWidget(m_colorDelete, 1, 5);
    auto* sl = new QVBoxLayout(solid);
    sl->setContentsMargins(0, 0, 0, 0);
    auto* sm = new QHBoxLayout;
    sm->addWidget(new QLabel("Smoothness:", solid));
    sm->addWidget(m_smooth);
    sm->addStretch();
    sl->addLayout(sm);
    sl->addWidget(m_bar);
    sl->addWidget(stops);

    // Noise
    auto* noise = new QWidget(this);
    m_noiseView = new QLabel(noise);
    m_noiseView->setFixedHeight(40);
    m_noiseView->setScaledContents(true);
    m_rough = new QSpinBox(noise);
    m_rough->setRange(0, 100);
    m_rough->setSuffix("%");
    m_model = new QComboBox(noise);
    m_model->addItems({"RGB", "HSB", "LAB"});
    m_restrict = new QCheckBox("Restrict Colors", noise);
    m_restrict->setToolTip("Keeps the colours from getting too vivid");
    m_transparent = new QCheckBox("Add Transparency", noise);
    auto* dice = new QPushButton("Randomize", noise);
    dice->setAutoDefault(false);
    auto* ng = new QGridLayout(noise);
    ng->setContentsMargins(0, 0, 0, 0);
    ng->addWidget(new QLabel("Roughness:", noise), 0, 0);
    ng->addWidget(m_rough, 0, 1, Qt::AlignLeft);
    ng->addWidget(m_noiseView, 1, 0, 1, 3);
    ng->addWidget(new QLabel("Color Model:", noise), 2, 0);
    ng->addWidget(m_model, 2, 1, Qt::AlignLeft);
    ng->addWidget(m_restrict, 2, 2);
    for (int i = 0; i < 3; ++i) {
        m_rangeNames[i] = new QLabel(noise);
        m_ranges[i] = new RangeBar(noise);
        ng->addWidget(m_rangeNames[i], 3 + i, 0);
        ng->addWidget(m_ranges[i], 3 + i, 1);
        connect(m_ranges[i], &RangeBar::changed, this, &GradientDialog::somethingChanged);
    }
    ng->addWidget(m_transparent, 3, 2);
    ng->addWidget(dice, 5, 2);
    ng->setColumnStretch(1, 1);

    m_pages = new QStackedWidget(this);
    m_pages->addWidget(solid);
    m_pages->addWidget(noise);
    auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    auto* lay = new QVBoxLayout(this);
    lay->addWidget(new QLabel("Presets", this));
    lay->addWidget(m_presets);
    auto* row = new QHBoxLayout;
    row->addWidget(new QLabel("Name:", this));
    row->addWidget(m_name, 1);
    row->addWidget(add);
    lay->addLayout(row);
    auto* row2 = new QHBoxLayout;
    row2->addWidget(new QLabel("Gradient Type:", this));
    row2->addWidget(m_type);
    row2->addStretch();
    lay->addLayout(row2);
    lay->addWidget(m_pages, 1);
    lay->addWidget(box);
    resize(500, sizeHint().height());

    fillPresets();
    setDef(start);

    connect(box, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(box, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_presets, &QListWidget::itemClicked, this, [this](QListWidgetItem* it) {
        const int i = m_presets->row(it);
        m_name->setText(GradientLibrary::all()[size_t(i)].name);
        setDef(GradientLibrary::definition(i));
        emit edited();
    });
    connect(add, &QPushButton::clicked, this, [this] {
        const QString n = m_name->text().trimmed();
        GradientLibrary::add(n.isEmpty() ? "Custom" : n, def());
        fillPresets();
        m_presets->scrollToBottom();
    });
    connect(m_type, qOverload<int>(&QComboBox::activated), this, [this](int i) {
        GradientDef d = def();
        d.noise = i == 1;
        setDef(d);
        emit edited();
    });
    connect(m_smooth, qOverload<int>(&QSpinBox::valueChanged), this, [this](int v) {
        if (m_loading)
            return;
        m_bar->edit().smoothness = v / 100.0;
        m_bar->touched();
    });
    connect(m_bar, &GradientBar::changed, this, &GradientDialog::somethingChanged);
    connect(m_bar, &GradientBar::selectionChanged, this, &GradientDialog::syncStops);
    connect(m_bar, &GradientBar::colorRequested, this, &GradientDialog::pickColor);
    connect(m_color, &QToolButton::clicked, this, &GradientDialog::pickColor);
    connect(m_source, qOverload<int>(&QComboBox::activated), this, [this](int i) {
        if (m_bar->kind() != GradientBar::Color)
            return;
        auto& s = m_bar->edit().colors[m_bar->index()];
        if (i == 0 && s.source != 0)
            s.color = s.source == 1 ? m_fg : m_bg;
        s.source = i;
        m_bar->touched();
        syncStops();
    });
    connect(m_opacity, qOverload<int>(&QSpinBox::valueChanged), this, [this](int v) {
        if (m_loading || m_bar->kind() != GradientBar::Alpha)
            return;
        m_bar->edit().alphas[m_bar->index()].alpha = v / 100.0;
        m_bar->touched();
    });
    // The location fields move stops between their neighbours, or a midpoint.
    auto locate = [this](int v, bool color) {
        if (m_loading)
            return;
        const auto k = m_bar->kind();
        const int i = m_bar->index();
        auto move = [&](auto& stops, bool mid) {
            if (mid) {
                stops[i].mid = std::clamp(v / 100.0, 0.05, 0.95);
                return;
            }
            const double lo = i > 0 ? stops[i - 1].pos : 0, hi = i + 1 < int(stops.size()) ? stops[i + 1].pos : 1;
            stops[i].pos = std::clamp(v / 100.0, lo, hi);
        };
        if (color && (k == GradientBar::Color || k == GradientBar::ColorMid))
            move(m_bar->edit().colors, k == GradientBar::ColorMid);
        else if (!color && (k == GradientBar::Alpha || k == GradientBar::AlphaMid))
            move(m_bar->edit().alphas, k == GradientBar::AlphaMid);
        else
            return;
        m_bar->touched();
    };
    connect(m_opacityAt, qOverload<int>(&QSpinBox::valueChanged), this, [locate](int v) { locate(v, false); });
    connect(m_colorAt, qOverload<int>(&QSpinBox::valueChanged), this, [locate](int v) { locate(v, true); });
    for (QPushButton* b : {m_opacityDelete, m_colorDelete}) {
        b->setAutoDefault(false);
        connect(b, &QPushButton::clicked, m_bar, &GradientBar::removeSelected);
    }
    connect(m_rough, qOverload<int>(&QSpinBox::valueChanged), this, &GradientDialog::somethingChanged);
    connect(m_model, qOverload<int>(&QComboBox::activated), this, &GradientDialog::somethingChanged);
    connect(m_restrict, &QCheckBox::toggled, this, &GradientDialog::somethingChanged);
    connect(m_transparent, &QCheckBox::toggled, this, &GradientDialog::somethingChanged);
    connect(dice, &QPushButton::clicked, this, [this] {
        m_bar->edit().seed = QRandomGenerator::global()->generate();
        somethingChanged();
    });
}

void GradientDialog::fillPresets()
{
    m_presets->clear();
    for (int i = 0; i < int(GradientLibrary::all().size()); ++i) {
        auto* it = new QListWidgetItem(QIcon(QPixmap::fromImage(GradientLibrary::swatch(i, QSize(56, 30), m_fg, m_bg))), QString(), m_presets);
        it->setToolTip(GradientLibrary::all()[size_t(i)].name);
    }
}

GradientDef GradientDialog::def() const { return m_bar->def(); }

void GradientDialog::setDef(const GradientDef& d)
{
    m_loading = true;
    m_bar->setDef(d, m_fg, m_bg);
    m_type->setCurrentIndex(d.noise ? 1 : 0);
    m_pages->setCurrentIndex(d.noise ? 1 : 0);
    m_smooth->setValue(qRound(d.smoothness * 100));
    m_rough->setValue(qRound(d.roughness * 100));
    m_model->setCurrentIndex(d.model);
    m_restrict->setChecked(d.restrictColors);
    m_transparent->setChecked(d.transparency);
    for (int i = 0; i < 3; ++i)
        m_ranges[i]->setRange(d.low[i], d.high[i]);
    m_loading = false;
    syncStops();
    syncNoise();
}

void GradientDialog::somethingChanged()
{
    if (m_loading)
        return;
    GradientDef& d = m_bar->edit();
    if (d.noise) {
        d.roughness = m_rough->value() / 100.0;
        d.model = m_model->currentIndex();
        d.restrictColors = m_restrict->isChecked();
        d.transparency = m_transparent->isChecked();
        for (int i = 0; i < 3; ++i) {
            d.low[i] = m_ranges[i]->low();
            d.high[i] = m_ranges[i]->high();
        }
        syncNoise();
    }
    emit edited();
}

void GradientDialog::syncNoise()
{
    const GradientDef& d = m_bar->def();
    static const char* const names[3][3] = {{"Red:", "Green:", "Blue:"}, {"Hue:", "Saturation:", "Brightness:"}, {"Lightness:", "a:", "b:"}};
    static const QGradientStops looks[3][3] = {
        {{{0, Qt::black}, {1, Qt::red}}, {{0, Qt::black}, {1, Qt::green}}, {{0, Qt::black}, {1, Qt::blue}}},
        {{{0, Qt::red}, {0.17, Qt::yellow}, {0.33, Qt::green}, {0.5, Qt::cyan}, {0.67, Qt::blue}, {0.83, Qt::magenta}, {1, Qt::red}},
         {{0, Qt::gray}, {1, Qt::red}},
         {{0, Qt::black}, {1, Qt::white}}},
        {{{0, Qt::black}, {1, Qt::white}}, {{0, QColor(0, 150, 120)}, {1, QColor(220, 40, 110)}}, {{0, QColor(20, 90, 220)}, {1, QColor(230, 200, 30)}}}};
    for (int i = 0; i < 3; ++i) {
        m_rangeNames[i]->setText(names[d.model][i]);
        m_ranges[i]->setGradient(looks[d.model][i]);
    }
    if (d.noise)
        m_noiseView->setPixmap(QPixmap::fromImage(GradientLibrary::swatch(d.stops(), QSize(480, 40))));
}

void GradientDialog::syncStops()
{
    const bool was = m_loading;
    m_loading = true;
    const GradientDef& d = m_bar->def();
    const auto k = m_bar->kind();
    const int i = m_bar->index();
    const bool alpha = k == GradientBar::Alpha, alphaMid = k == GradientBar::AlphaMid, color = k == GradientBar::Color,
               colorMid = k == GradientBar::ColorMid;
    m_opacity->setEnabled(alpha);
    m_opacityAt->setEnabled(alpha || alphaMid);
    m_opacityDelete->setEnabled(alpha && d.alphas.size() > 2);
    m_color->setEnabled(color);
    m_source->setEnabled(color);
    m_colorAt->setEnabled(color || colorMid);
    m_colorDelete->setEnabled(color && d.colors.size() > 2);
    if (alpha) {
        m_opacity->setValue(qRound(d.alphas[i].alpha * 100));
        m_opacityAt->setValue(qRound(d.alphas[i].pos * 100));
    } else if (alphaMid) {
        m_opacityAt->setValue(qRound(d.alphas[i].mid * 100));
    }
    if (color) {
        const auto& c = d.colors[i];
        QPixmap pm(46, 16);
        pm.fill(c.source == 1 ? m_fg : c.source == 2 ? m_bg : c.color);
        m_color->setIcon(pm);
        m_source->setCurrentIndex(c.source);
        m_colorAt->setValue(qRound(c.pos * 100));
    } else if (colorMid) {
        m_colorAt->setValue(qRound(d.colors[i].mid * 100));
    }
    m_loading = was;
}

void GradientDialog::pickColor()
{
    if (m_bar->kind() != GradientBar::Color)
        return;
    const int i = m_bar->index();
    const auto s = m_bar->def().colors[i];
    const QColor c = ColorPickerDialog::getColor(s.source == 1 ? m_fg : s.source == 2 ? m_bg : s.color, this, "Color Picker (Stop Color)");
    if (!c.isValid())
        return;
    m_bar->edit().colors[i].color = QColor::fromRgb(c.rgb());
    m_bar->edit().colors[i].source = GradientDef::Fixed;
    m_bar->touched();
    syncStops();
}
