#include "panels/ScopePanels.h"
#include "looks/Look.h"

#include "ColorHarmony.h"
#include "Document.h"
#include "SwatchLibrary.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSettings>
#include <QSlider>
#include <QTimer>
#include <QToolTip>
#include <QVBoxLayout>

#include <cmath>

// ------------------------------------------------------------------ histogram

HistogramPanel::HistogramPanel(QWidget* parent) : QWidget(parent)
{
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(6, 6, 6, 6);
    m_show = new QComboBox(this);
    m_show->addItems({"Colors", "Brightness", "Red", "Green", "Blue", "Waveform", "Color Parade", "Vectorscope"});
    m_show->setItemData(5, "Brightness from left to right across the picture", Qt::ToolTipRole);
    m_show->setItemData(6, "The same for red, green and blue, side by side", Qt::ToolTipRole);
    m_show->setItemData(7, "Which colors the picture has: further out is stronger", Qt::ToolTipRole);
    m_show->setCurrentIndex(QSettings().value("histogram/show", 0).toInt());
    lay->addWidget(m_show);
    m_graph = new QWidget(this);
    m_graph->setMinimumHeight(110);
    m_graph->setMouseTracking(true);
    m_graph->installEventFilter(this);
    lay->addWidget(m_graph, 1);
    m_text = new QLabel(this);
    m_text->setWordWrap(true);
    lay->addWidget(m_text);
    m_timer = new QTimer(this);
    m_timer->setSingleShot(true);
    m_timer->setInterval(220);
    connect(m_timer, &QTimer::timeout, this, &HistogramPanel::refresh);
    connect(m_show, &QComboBox::activated, this, [this](int i) {
        QSettings().setValue("histogram/show", i);
        refresh();
    });
}

void HistogramPanel::setDocument(Document* doc)
{
    if (doc == m_doc)
        return;
    if (m_doc)
        m_doc->disconnect(this);
    m_doc = doc;
    if (doc) {
        connect(doc, &Document::imageChanged, this, &HistogramPanel::later);
        connect(doc, &Document::selectionChanged, this, &HistogramPanel::later);
    }
    later();
}

void HistogramPanel::later()
{
    m_stale = true;
    if (isVisible() && !m_timer->isActive())
        m_timer->start();
}

void HistogramPanel::showEvent(QShowEvent* e)
{
    QWidget::showEvent(e);
    if (m_stale)
        later();
}

void HistogramPanel::resizeEvent(QResizeEvent* e)
{
    QWidget::resizeEvent(e);
    if (m_show->currentIndex() > 4)
        later();
}

void HistogramPanel::refresh()
{
    // While a stroke is being painted, wait for it to end.
    if (isVisible() && (QApplication::mouseButtons() & Qt::LeftButton) && m_stale) {
        m_timer->start();
        return;
    }
    m_stale = false;
    m_h = {};
    m_scope = {};
    if (m_doc) {
        m_h = Scopes::histogram(m_doc->image(), m_doc->selection());
        if (m_show->currentIndex() > 4) {
            const qreal k = devicePixelRatioF();
            m_scope = Scopes::draw(Scopes::Scope(m_show->currentIndex() - 5), m_doc->image(), m_doc->selection(), m_graph->size() * k);
            m_scope.setDevicePixelRatio(k);
        }
    }
    numbers(m_level);
    m_graph->update();
}

void HistogramPanel::numbers(int level)
{
    m_level = level;
    if (m_h.count <= 0) {
        m_text->setText(m_doc ? "Nothing to measure" : "");
        return;
    }
    const int s = m_show->currentIndex();
    const auto& c = s == 2 ? m_h.r : s == 3 ? m_h.g : s == 4 ? m_h.b : m_h.l;
    const Scopes::Histogram::Numbers n = m_h.numbers(c);
    QString t = QString("Average %1   Middle %2   Spread %3").arg(n.mean, 0, 'f', 0).arg(n.median).arg(n.deviation, 0, 'f', 0);
    if (m_doc && m_doc->hasSelection())
        t = "Selection only.   " + t;
    if (level >= 0) {
        double upTo = 0;
        for (int i = 0; i <= level; ++i)
            upTo += c[size_t(i)];
        t += QString("<br>At %1: %2 % of the picture is this dark or darker").arg(level).arg(upTo * 100 / m_h.count, 0, 'f', 1);
    } else {
        // Detail that is gone: more than a sliver of pure black or white.
        QStringList lost;
        if (n.white > 0.01)
            lost << QString("%1 % is pure white").arg(n.white * 100, 0, 'f', 1);
        if (n.black > 0.01)
            lost << QString("%1 % is pure black").arg(n.black * 100, 0, 'f', 1);
        t += "<br>" + (lost.isEmpty() ? QString("No detail lost in white or black") : lost.join(", "));
    }
    m_text->setText(t);
}

void HistogramPanel::paintGraph(QPainter& p, const QRect& r)
{
    p.fillRect(r, Look::ui(QColor(28, 28, 28)));
    const int s = m_show->currentIndex();
    if (s > 4) {
        if (!m_scope.isNull())
            p.drawImage(QPoint(), m_scope);
        if (s == 7) {
            // Where the pure colors and skin are.
            p.setRenderHint(QPainter::Antialiasing);
            const QPointF m(r.width() / 2.0, r.height() / 2.0);
            const double k = std::min(r.width(), r.height()) / 2.0 - 2;
            p.setPen(Look::ui(QColor(90, 90, 90)));
            p.setBrush(Qt::NoBrush);
            p.drawEllipse(m, k, k);
            const std::pair<const char*, QColor> marks[] = {{"R", Qt::red}, {"Y", Qt::yellow}, {"G", Qt::green}, {"C", Qt::cyan}, {"B", Qt::blue}, {"M", Qt::magenta}};
            for (const auto& [name, c] : marks) {
                const double y = 0.299 * c.red() + 0.587 * c.green() + 0.114 * c.blue(), cb = (c.blue() - y) * 0.564 / 128, cr = (c.red() - y) * 0.713 / 128;
                p.setPen(c.lighter(130));
                p.drawText(QRectF(m.x() + cb * k * 0.8 - 8, m.y() - cr * k * 0.8 - 8, 16, 16), Qt::AlignCenter, name);
            }
            p.setPen(QPen(QColor(230, 180, 140, 150), 1, Qt::DashLine));
            p.drawLine(m, m + QPointF(-0.42 * k, -0.86 * k)); // skin of any person lies along this line
        }
        return;
    }
    p.setRenderHint(QPainter::Antialiasing);
    // The ends are left out when looking for the highest peak: a white background would flatten everything else.
    auto top = [](const std::array<quint32, 256>& c) {
        quint32 m = 1;
        for (size_t i = 1; i < 255; ++i)
            m = std::max(m, c[i]);
        return double(m);
    };
    auto curve = [&](const std::array<quint32, 256>& c, double peak, const QColor& color) {
        QPainterPath path(QPointF(r.left(), r.bottom() + 1));
        for (int i = 0; i < 256; ++i)
            path.lineTo(r.left() + (i + 0.5) * r.width() / 256.0, r.bottom() + 1 - std::min(1.0, std::sqrt(c[size_t(i)] / peak)) * (r.height() - 6));
        path.lineTo(r.right() + 1, r.bottom() + 1);
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        p.drawPath(path);
    };
    p.setPen(Look::ui(QColor(55, 55, 55)));
    for (int i = 1; i < 4; ++i)
        p.drawLine(r.left() + r.width() * i / 4, r.top(), r.left() + r.width() * i / 4, r.bottom());
    if (m_h.count > 0) {
        if (s == 0) {
            const double peak = std::max({top(m_h.r), top(m_h.g), top(m_h.b)});
            p.setCompositionMode(QPainter::CompositionMode_Screen);
            curve(m_h.r, peak, QColor(200, 40, 40));
            curve(m_h.g, peak, QColor(40, 170, 50));
            curve(m_h.b, peak, QColor(50, 80, 225));
            p.setCompositionMode(QPainter::CompositionMode_SourceOver);
        } else {
            const auto& c = s == 2 ? m_h.r : s == 3 ? m_h.g : s == 4 ? m_h.b : m_h.l;
            curve(c, top(c), s == 2 ? QColor(205, 70, 70) : s == 3 ? QColor(75, 175, 80) : s == 4 ? QColor(80, 115, 225) : Look::ui(QColor(185, 185, 185)));
        }
    }
    if (m_level >= 0) {
        p.setPen(QColor(255, 255, 255, 160));
        const double x = r.left() + (m_level + 0.5) * r.width() / 256.0;
        p.drawLine(QPointF(x, r.top()), QPointF(x, r.bottom()));
    }
}

bool HistogramPanel::eventFilter(QObject* o, QEvent* e)
{
    if (o == m_graph) {
        if (e->type() == QEvent::Paint) {
            QPainter p(m_graph);
            paintGraph(p, m_graph->rect());
            return true;
        }
        if ((e->type() == QEvent::MouseMove && m_show->currentIndex() < 5) || e->type() == QEvent::Leave) {
            numbers(e->type() == QEvent::Leave ? -1 : std::clamp(int(static_cast<QMouseEvent*>(e)->position().x() * 256 / m_graph->width()), 0, 255));
            m_graph->update();
        }
    }
    return QWidget::eventFilter(o, e);
}

// ------------------------------------------------------------------ color wheel

class HarmonyWheel : public QWidget
{
public:
    explicit HarmonyWheel(ColorWheelPanel* p) : QWidget(p), m_p(p)
    {
        setMinimumSize(150, 150);
        setCursor(Qt::CrossCursor);
        setToolTip("Drag the large dot: around for the color, inwards for a softer one");
    }

protected:
    double radius() const { return std::min(width(), height()) / 2.0 - 8; }
    double angleOf(const QColor& c) const
    {
        const double h = std::max(0.f, c.hsvHueF()) * 360.0;
        return m_p->m_painter->isChecked() ? ColorHarmony::toPainter(h) : h;
    }
    QPointF place(const QColor& c) const
    {
        const double a = (angleOf(c) - 90) * 3.14159265358979 / 180, r = radius() * c.hsvSaturationF();
        return QPointF(width() / 2.0 + std::cos(a) * r, height() / 2.0 + std::sin(a) * r);
    }
    void paintEvent(QPaintEvent*) override
    {
        const double r = radius(), k = devicePixelRatioF();
        const bool painter = m_p->m_painter->isChecked();
        const QSize s = (QSizeF(size()) * k).toSize();
        const int value = int(m_p->m_color.valueF() * 60);
        if (m_disc.size() != s || m_wasPainter != painter || m_wasValue != value) {
            m_disc = QImage(s, QImage::Format_ARGB32_Premultiplied);
            m_wasPainter = painter;
            m_wasValue = value;
            const double v = std::max(0.25, double(m_p->m_color.valueF()));
            for (int y = 0; y < s.height(); ++y) {
                QRgb* l = reinterpret_cast<QRgb*>(m_disc.scanLine(y));
                for (int x = 0; x < s.width(); ++x) {
                    const double dx = (x + 0.5) / k - width() / 2.0, dy = (y + 0.5) / k - height() / 2.0, d = std::hypot(dx, dy);
                    const double a = std::clamp((r - d) * k + 0.5, 0.0, 1.0);
                    if (a <= 0) {
                        l[x] = 0;
                        continue;
                    }
                    double h = std::fmod(std::atan2(dy, dx) * 180 / 3.14159265358979 + 90 + 360, 360.0);
                    if (painter)
                        h = ColorHarmony::fromPainter(h);
                    const QColor c = QColor::fromHsvF(float(std::clamp(h / 360, 0.0, 0.9999)), float(std::min(1.0, d / r)), float(v));
                    l[x] = qPremultiply(qRgba(c.red(), c.green(), c.blue(), int(a * 255)));
                }
            }
            m_disc.setDevicePixelRatio(k);
        }
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.drawImage(0, 0, m_disc);
        const QPointF mid(width() / 2.0, height() / 2.0);
        const QList<QColor>& all = m_p->m_colors;
        for (int i = int(all.size()) - 1; i >= 0; --i) {
            const QPointF at = place(all[i]);
            p.setPen(QPen(QColor(0, 0, 0, 90), 3));
            p.drawLine(mid, at);
            p.setPen(QPen(QColor(255, 255, 255, 170), 1));
            p.drawLine(mid, at);
        }
        for (int i = int(all.size()) - 1; i >= 0; --i) {
            const double size = i == 0 ? 8 : 5.5;
            p.setPen(QPen(QColor(0, 0, 0, 140), 3.5));
            p.setBrush(all[i]);
            p.drawEllipse(place(all[i]), size, size);
            p.setPen(QPen(Qt::white, 1.8));
            p.drawEllipse(place(all[i]), size, size);
        }
    }
    void mousePressEvent(QMouseEvent* e) override { pick(e->position()); }
    void mouseMoveEvent(QMouseEvent* e) override
    {
        if (e->buttons() & Qt::LeftButton)
            pick(e->position());
    }

private:
    void pick(QPointF at)
    {
        const double dx = at.x() - width() / 2.0, dy = at.y() - height() / 2.0;
        double h = std::fmod(std::atan2(dy, dx) * 180 / 3.14159265358979 + 90 + 360, 360.0);
        if (m_p->m_painter->isChecked())
            h = ColorHarmony::fromPainter(h);
        const double v = std::max(0.05, double(m_p->m_color.valueF()));
        m_p->pick(QColor::fromHsvF(float(std::clamp(h / 360, 0.0, 0.9999)), float(std::min(1.0, std::hypot(dx, dy) / radius())), float(v)));
    }
    ColorWheelPanel* m_p;
    QImage m_disc;
    bool m_wasPainter = false;
    int m_wasValue = -1;
};

class HarmonyRow : public QWidget
{
public:
    explicit HarmonyRow(ColorWheelPanel* p) : QWidget(p), m_p(p)
    {
        setFixedHeight(34);
        setCursor(Qt::PointingHandCursor);
        setToolTip("Click: paint with this color. Ctrl+click: make it the background color.");
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        const auto& c = m_p->m_colors;
        for (int i = 0; i < c.size(); ++i) {
            const QRect r(width() * i / int(c.size()), 0, width() * (i + 1) / int(c.size()) - width() * i / int(c.size()) - 2, height());
            p.fillRect(r, c[i]);
            p.setPen(Look::ui(QColor(20, 20, 20)));
            p.drawRect(r.adjusted(0, 0, -1, -1));
        }
    }
    void mousePressEvent(QMouseEvent* e) override
    {
        const auto& c = m_p->m_colors;
        const int i = std::clamp(int(e->position().x() * double(c.size()) / width()), 0, int(c.size()) - 1);
        if (e->modifiers() & (Qt::ControlModifier | Qt::AltModifier))
            emit m_p->backgroundPicked(c[i]);
        else
            // Painting with one of them must not turn the wheel.
            m_p->setProperty("keep", c[i]), emit m_p->colorEdited(c[i]);
    }

private:
    ColorWheelPanel* m_p;
};

ColorWheelPanel::ColorWheelPanel(QWidget* parent) : QWidget(parent)
{
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(6, 6, 6, 6);
    m_rule = new QComboBox(this);
    m_rule->addItems(ColorHarmony::names());
    for (int i = 0; i < ColorHarmony::RuleCount; ++i)
        m_rule->setItemData(i, ColorHarmony::tip(i), Qt::ToolTipRole);
    QSettings st;
    m_rule->setCurrentIndex(std::clamp(st.value("wheel/rule", 1).toInt(), 0, ColorHarmony::RuleCount - 1));
    lay->addWidget(m_rule);
    m_painter = new QCheckBox("Painter's wheel", this);
    m_painter->setToolTip("Red stands across from green, as when mixing paint. Off: the screen's wheel, red across from cyan.");
    m_painter->setChecked(st.value("wheel/painter", true).toBool());
    m_wheel = new HarmonyWheel(this);
    lay->addWidget(m_wheel, 1);
    auto* bright = new QHBoxLayout;
    bright->addWidget(new QLabel("Brightness", this));
    m_value = new QSlider(Qt::Horizontal, this);
    m_value->setRange(0, 100);
    bright->addWidget(m_value, 1);
    lay->addLayout(bright);
    m_row = new HarmonyRow(this);
    lay->addWidget(m_row);
    auto* bottom = new QHBoxLayout;
    bottom->addWidget(m_painter, 1);
    auto* save = new QPushButton("Add to Swatches", this);
    save->setToolTip("Keeps all of these colors in the Swatches panel");
    bottom->addWidget(save);
    lay->addLayout(bottom);
    connect(m_rule, &QComboBox::activated, this, [this](int i) {
        QSettings().setValue("wheel/rule", i);
        m_rule->setToolTip(ColorHarmony::tip(i));
        rebuild();
    });
    connect(m_painter, &QCheckBox::toggled, this, [this](bool on) {
        QSettings().setValue("wheel/painter", on);
        rebuild();
    });
    connect(m_value, &QSlider::valueChanged, this, [this](int v) {
        pick(QColor::fromHsvF(std::max(0.f, m_color.hsvHueF()), m_color.hsvSaturationF(), v / 100.f));
    });
    connect(save, &QPushButton::clicked, this, [this] {
        for (const QColor& c : m_colors)
            SwatchLibrary::instance()->add(c);
    });
    rebuild();
}

void ColorWheelPanel::setRule(int rule)
{
    m_rule->setCurrentIndex(rule);
    rebuild();
}

void ColorWheelPanel::setColor(const QColor& c)
{
    if (const QVariant k = property("keep"); k.isValid()) {
        setProperty("keep", QVariant());
        if (k.value<QColor>().rgb() == c.rgb())
            return;
    }
    if (c.rgb() == m_color.rgb())
        return;
    // A grey has no hue of its own: stay where the wheel was.
    m_color = c.hsvHueF() < 0 ? QColor::fromHsvF(std::max(0.f, m_color.hsvHueF()), 0, c.valueF()) : c;
    rebuild();
}

void ColorWheelPanel::pick(const QColor& c)
{
    m_color = c;
    rebuild();
    emit colorEdited(c);
}

void ColorWheelPanel::rebuild()
{
    QSignalBlocker b(m_value);
    m_value->setValue(int(std::lround(m_color.valueF() * 100)));
    m_colors = ColorHarmony::colors(m_color, m_rule->currentIndex(), m_painter->isChecked());
    m_wheel->update();
    m_row->update();
}
