#include "ColorPanel.h"

#include "ColorSwatches.h"
#include "UiStyle.h"
#include "dialogs/ColorPickerDialog.h"
#include "looks/Icons.h"
#include "looks/Look.h"
#include "looks/LookWidgets.h"

#include <QGridLayout>
#include <QMouseEvent>
#include <QPainter>
#include <QSettings>
#include <QVBoxLayout>
#include <algorithm>
#include <functional>

// Saturation/brightness square for the current hue, with a hue strip beside it.
class ColorField : public QWidget
{
public:
    explicit ColorField(QWidget* parent)
        : QWidget(parent)
    {
        setMinimumSize(160, 90);
        setMaximumHeight(190);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        setCursor(Qt::CrossCursor);
    }
    std::function<void(const QColor&)> onPicked;

    void setColor(const QColor& c)
    {
        const QColor hsv = c.toHsv();
        if (hsv.hsvHue() >= 0 && hsv.hsvSaturation() > 0)
            m_hue = hsv.hsvHueF();
        m_sat = hsv.hsvSaturationF();
        m_val = hsv.valueF();
        update();
    }

protected:
    QRect squareRect() const { return QRect(0, 0, width() - kStrip - 8, height()); }
    QRect stripRect() const { return QRect(width() - kStrip, 0, kStrip, height()); }

    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        const QRect sq = squareRect();
        if (m_cache.size() != sq.size() || m_cacheHue != m_hue) {
            m_cache = QImage(sq.size(), QImage::Format_RGB32);
            for (int y = 0; y < sq.height(); ++y) {
                auto* line = reinterpret_cast<QRgb*>(m_cache.scanLine(y));
                const double v = 1.0 - double(y) / std::max(1, sq.height() - 1);
                for (int x = 0; x < sq.width(); ++x)
                    line[x] = QColor::fromHsvF(m_hue, double(x) / std::max(1, sq.width() - 1), v).rgb();
            }
            m_cacheHue = m_hue;
        }
        p.drawImage(sq.topLeft(), m_cache);
        const QRect st = stripRect();
        QLinearGradient g(st.topLeft(), st.bottomLeft());
        for (int i = 0; i <= 6; ++i)
            g.setColorAt(i / 6.0, QColor::fromHsvF(1.0 - i / 6.0 >= 1.0 ? 0.0 : 1.0 - i / 6.0, 1, 1));
        p.fillRect(st, g);
        p.setRenderHint(QPainter::Antialiasing);
        // Markers
        const QPointF m(sq.left() + m_sat * (sq.width() - 1), sq.top() + (1 - m_val) * (sq.height() - 1));
        p.setPen(QPen(m_val > 0.6 && m_sat < 0.4 ? Qt::black : Qt::white, 1.5));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(m, 5, 5);
        const double hy = st.top() + (1.0 - m_hue) * (st.height() - 1);
        p.setPen(QPen(Qt::white, 1.5));
        p.drawRect(QRectF(st.left() - 1, hy - 2, st.width() + 1, 4));
    }

    void mousePressEvent(QMouseEvent* e) override
    {
        m_dragStrip = stripRect().adjusted(-4, 0, 4, 0).contains(e->position().toPoint());
        pick(e->position());
    }
    void mouseMoveEvent(QMouseEvent* e) override
    {
        if (e->buttons() & Qt::LeftButton)
            pick(e->position());
    }

private:
    void pick(QPointF pos)
    {
        if (m_dragStrip) {
            const QRect st = stripRect();
            m_hue = std::clamp(1.0 - (pos.y() - st.top()) / std::max(1, st.height() - 1), 0.0, 0.9999);
        } else {
            const QRect sq = squareRect();
            m_sat = std::clamp((pos.x() - sq.left()) / std::max(1, sq.width() - 1), 0.0, 1.0);
            m_val = std::clamp(1.0 - (pos.y() - sq.top()) / std::max(1, sq.height() - 1), 0.0, 1.0);
        }
        update();
        if (onPicked)
            onPicked(QColor::fromHsvF(m_hue, m_sat, m_val));
    }

    static constexpr int kStrip = 14;
    double m_hue = 0, m_sat = 0, m_val = 0;
    bool m_dragStrip = false;
    QImage m_cache;
    double m_cacheHue = -1;
};
#include <QLabel>
#include <QLineEdit>
#include <QRegularExpressionValidator>
#include <QSlider>
#include <QSpinBox>
#include <QPushButton>
#include <QToolButton>

// The Color panel of the Krita, Affinity and Paint.NET styles: a color dial with small helpers around it.
class ColorLook : public QWidget
{
public:
    explicit ColorLook(ColorPanel* panel) : QWidget(panel), m_panel(panel)
    {
        m_dial = new ColorDial(this);
        connect(m_dial, &ColorDial::colorEdited, this, [this](const QColor& c) {
            m_panel->setColor(c);
            emit m_panel->colorEdited(c);
        });
        auto button = [this](const QString& icon, const QString& tip) {
            auto* b = new QToolButton(this);
            b->setIcon(Icons::get(icon));
            b->setIconSize(QSize(16, 16));
            b->setAutoRaise(true);
            b->setFocusPolicy(Qt::NoFocus);
            b->setToolTip(tip);
            b->setFixedSize(20, 20);
            return b;
        };
        m_picker = button(":/looks/common/list-box.svg", "Choose the color in the Color Picker window");
        connect(m_picker, &QToolButton::clicked, this, [this] {
            const QColor c = ColorPickerDialog::getColor(m_panel->m_color, this, "Color Picker (Foreground Color)");
            if (c.isValid()) {
                m_panel->setColor(c);
                emit m_panel->colorEdited(c);
            }
        });
        m_swap = button(":/looks/common/reload.svg", "Swap the foreground and background color");
        connect(m_swap, &QToolButton::clicked, this, [this] {
            if (m_panel->m_main)
                m_panel->m_main->swap();
        });
        m_dropper = button(":/icons/eyedropper.svg", "Pick a color from the picture");
        connect(m_dropper, &QToolButton::clicked, m_panel, &ColorPanel::eyedropperRequested);
        m_add = button(":/looks/common/plus.svg", "Put the color into the palette: click here, then on a place in the palette");
        m_add->setCheckable(true);
        m_hex = new QLineEdit(this);
        m_hex->setValidator(new QRegularExpressionValidator(QRegularExpression("#?[0-9a-fA-F]{0,6}"), m_hex));
        connect(m_hex, &QLineEdit::editingFinished, this, [this] {
            const QColor c("#" + m_hex->text().remove('#'));
            if (c.isValid() && c.rgb() != m_panel->m_color.rgb()) {
                m_panel->setColor(c);
                emit m_panel->colorEdited(c);
            }
        });
        m_hex->setStyleSheet("QLineEdit { background: #262626; border: none; padding: 0 2px; min-height: 16px; }");
        m_more = new QPushButton("More >>", this);
        m_more->setStyleSheet("QPushButton { padding: 0; }");
        m_more->setFocusPolicy(Qt::NoFocus);
        connect(m_more, &QPushButton::clicked, this, [this] {
            m_panel->m_more = !m_panel->m_more;
            m_panel->applyLook();
        });
        m_opacity = new QSlider(Qt::Horizontal, this);
        m_opacity->setRange(1, 100);
        m_opacity->setToolTip("How strongly the brush covers");
        connect(m_opacity, &QSlider::valueChanged, this, [this](int v) {
            m_percent->setText(QString::number(v) + " %");
            if (!m_quiet && m_panel->setOpacity)
                m_panel->setOpacity(v);
        });
        m_percent = new QLabel(this);
        m_percent->setAlignment(Qt::AlignCenter);
        m_percent->setStyleSheet("background: #262626;");
        // Paint.NET style: grays, then a turn around the hues, bright above dark. People put their own colors in.
        const QStringList own = QSettings().value("color/palette32").toStringList();
        for (int i = 0; i < 32; ++i) {
            const int col = i % 16, row = i / 16;
            const double hue = std::max(0, col - 2) / 14.0;
            m_palette[i] = col == 0 ? (row ? QColor(Qt::white) : QColor(Qt::black)) : col == 1 ? (row ? QColor(0xa0, 0xa0, 0xa0) : QColor(0x40, 0x40, 0x40))
                         : QColor::fromHsvF(float(hue), 1.0f, row ? 0.5f : 1.0f);
            if (const QColor c(own.value(i)); own.size() == 32 && c.isValid())
                m_palette[i] = c;
        }
    }

    void apply()
    {
        const int style = Look::style();
        const bool krita = style == UiStyle::Krita, pdn = style == UiStyle::PaintNet, aff = style == UiStyle::Affinity;
        m_dial->setKind(pdn ? ColorDial::Disc : aff ? ColorDial::Turned : ColorDial::Triangle);
        if (!m_swatches && m_panel->m_main)
            m_swatches = new ColorSwatches(m_panel->m_main, this);
        if (m_swatches) {
            m_swatches->setLook(pdn ? ColorSwatches::Window : ColorSwatches::CirclesWide);
            m_swatches->setVisible(!krita);
        }
        m_picker->setVisible(krita);
        m_swap->setVisible(krita);
        m_dropper->setVisible(aff);
        m_add->setVisible(pdn);
        m_hex->setVisible(aff);
        m_more->setVisible(pdn);
        m_more->setText(m_panel->m_more ? "<< Less" : "More >>");
        m_opacity->setVisible(aff);
        m_percent->setVisible(aff);
        m_dial->setVisible(!m_panel->m_more || !pdn);
        place();
        setColor(m_panel->m_color);
    }
    void setColor(const QColor& c)
    {
        m_dial->setColor(c);
        m_hex->setText(c.name().mid(1).toUpper());
        update();
    }
    void refreshOpacity()
    {
        if (!m_panel->opacity)
            return;
        m_quiet = true;
        m_opacity->setValue(m_panel->opacity());
        m_percent->setText(QString::number(m_opacity->value()) + " %");
        m_quiet = false;
    }

protected:
    void resizeEvent(QResizeEvent*) override { place(); }
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        QFont small = font();
        small.setPixelSize(std::max(9, QFontInfo(font()).pixelSize() - 2));
        if (Look::style() == UiStyle::Affinity) {
            const QColor hsl = m_panel->m_color.toHsl();
            p.setFont(small);
            p.setPen(Look::ui(QColor(0xc8, 0xc8, 0xc8)));
            const int y = height() - 80;
            p.drawText(QRect(10, y, 60, 13), Qt::AlignLeft, QString("H: %1").arg(std::max(0, hsl.hslHue())));
            p.drawText(QRect(10, y + 13, 60, 13), Qt::AlignLeft, QString("S: %1").arg(qRound(hsl.hslSaturationF() * 100)));
            p.drawText(QRect(10, y + 26, 60, 13), Qt::AlignLeft, QString("L: %1").arg(qRound(hsl.lightnessF() * 100)));
            p.drawText(QRect(16, height() - 38, 80, 13), Qt::AlignLeft, "Opacity");
            p.drawText(QRect(width() - 73, height() - 57, 10, 18), Qt::AlignVCenter | Qt::AlignRight, "#:");
            for (int i = 0; i < 2; ++i)
                p.fillRect(chip(i), i ? Qt::white : Qt::black);
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(Qt::NoPen);
            p.setBrush(m_panel->m_color);
            p.drawEllipse(QRectF(21, height() - 22, 14, 14)); // the color, beside its slider
            p.drawEllipse(QRectF(83, 17, 13, 13));
        } else if (Look::style() == UiStyle::PaintNet) {
            for (int i = 0; i < 32; ++i)
                p.fillRect(cell(i), m_palette[i]);
        }
    }
    void mousePressEvent(QMouseEvent* e) override
    {
        const QPoint at = e->position().toPoint();
        QColor c;
        if (Look::style() == UiStyle::Affinity)
            for (int i = 0; i < 2; ++i)
                if (chip(i).contains(at))
                    c = i ? Qt::white : Qt::black;
        if (Look::style() == UiStyle::PaintNet) {
            for (int i = 0; i < 32; ++i) {
                if (!cell(i).contains(at))
                    continue;
                if (m_add->isChecked()) {
                    m_add->setChecked(false);
                    m_palette[i] = m_panel->m_color;
                    QStringList names;
                    for (const QColor& one : m_palette)
                        names << one.name();
                    QSettings().setValue("color/palette32", names);
                    update();
                    return;
                }
                c = m_palette[i];
            }
        }
        if (!c.isValid())
            return;
        if (e->button() == Qt::RightButton && m_panel->m_main) {
            m_panel->m_main->setBackground(c);
            return;
        }
        m_panel->setColor(c);
        emit m_panel->colorEdited(c);
    }

private:
    QRect chip(int i) const { return QRect(width() - 38 + i * 15, 25, 15, 15); }
    QRect cell(int i) const { return QRect(8 + i % 16 * 12, height() - 30 + i / 16 * 12, 12, 12); }
    void place()
    {
        const int w = width(), h = height();
        switch (Look::style()) {
        case UiStyle::Krita:
            m_picker->move(5, 5);
            m_dial->setGeometry(1, 1, w - 14, h - 24);
            m_swap->move(0, h - 21);
            break;
        case UiStyle::Affinity: {
            if (m_swatches)
                m_swatches->move(13, 14);
            m_dropper->move(60, 13);
            const int d = std::min(w - 110, h - 82);
            m_dial->setGeometry((w - d) / 2 + 2, std::min(35, h - 45 - d), d, d);
            m_hex->setGeometry(w - 61, h - 57, 51, 18);
            m_opacity->setGeometry(42, h - 24, std::max(20, w - 124), 18);
            m_percent->setGeometry(w - 74, h - 25, 44, 20);
            break;
        }
        case UiStyle::PaintNet: {
            if (m_swatches)
                m_swatches->move(7, 6);
            m_more->setGeometry(w - 82, 6, 73, 21);
            const int d = std::min(w - 66, h - 72);
            m_dial->setGeometry(w - 9 - d, 34, d, d);
            m_add->move(5, h - 57);
            break;
        }
        default:
            break;
        }
    }

    ColorPanel* m_panel;
    ColorDial* m_dial;
    ColorSwatches* m_swatches = nullptr;
    QToolButton *m_picker, *m_swap, *m_dropper, *m_add;
    QLineEdit* m_hex;
    QPushButton* m_more;
    QSlider* m_opacity;
    QLabel* m_percent;
    bool m_quiet = false;
    QColor m_palette[32];
};

ColorPanel::ColorPanel(QWidget* parent)
    : QWidget(parent)
{
    auto* all = new QVBoxLayout(this);
    all->setContentsMargins(0, 0, 0, 0);
    m_standard = new QWidget(this);
    m_look = new ColorLook(this);
    all->addWidget(m_look, 1);
    all->addWidget(m_standard, 1);
    auto* outer = new QVBoxLayout(m_standard);
    outer->setContentsMargins(10, 8, 10, 8);
    outer->setSpacing(8);
    m_field = new ColorField(this);
    m_field->onPicked = [this](const QColor& c) {
        m_updating = true;
        m_spins[0]->setValue(c.red());
        m_spins[1]->setValue(c.green());
        m_spins[2]->setValue(c.blue());
        m_updating = false;
        m_color = c;
        m_hex->setText(c.name().toUpper());
        m_preview->setStyleSheet(QString("/*color*/background: %1; border: 1px solid #111;").arg(c.name()));
        refreshGradients();
        emit colorEdited(c);
    };
    outer->addWidget(m_field, 1);
    auto* grid = new QGridLayout;
    outer->addLayout(grid);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setVerticalSpacing(5);
    const char* names[3] = {"R", "G", "B"};
    for (int i = 0; i < 3; ++i) {
        grid->addWidget(new QLabel(names[i], this), i, 0);
        m_sliders[i] = new QSlider(Qt::Horizontal, this);
        m_sliders[i]->setRange(0, 255);
        m_spins[i] = new QSpinBox(this);
        m_spins[i]->setRange(0, 255);
        m_spins[i]->setFixedWidth(56);
        grid->addWidget(m_sliders[i], i, 1);
        grid->addWidget(m_spins[i], i, 2);
        connect(m_sliders[i], &QSlider::valueChanged, m_spins[i], &QSpinBox::setValue);
        connect(m_spins[i], &QSpinBox::valueChanged, m_sliders[i], &QSlider::setValue);
        connect(m_spins[i], &QSpinBox::valueChanged, this, &ColorPanel::fromControls);
    }

    m_preview = new QLabel(this);
    m_preview->setFixedSize(36, 24);
    m_hex = new QLineEdit(this);
    m_hex->setValidator(new QRegularExpressionValidator(QRegularExpression("#?[0-9a-fA-F]{0,6}"), m_hex));
    m_hex->setFixedWidth(80);
    connect(m_hex, &QLineEdit::editingFinished, this, [this] {
        QString t = m_hex->text();
        if (!t.startsWith('#'))
            t.prepend('#');
        const QColor c(t);
        if (c.isValid()) {
            setColor(c);
            emit colorEdited(c);
        }
    });
    grid->addWidget(m_preview, 3, 0, 1, 1);
    auto* hexLabel = new QLabel("Hex", this);
    hexLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    grid->addWidget(hexLabel, 3, 1);
    grid->addWidget(m_hex, 3, 2);

    setColor(Qt::black);
    connect(Look::notifier(), &Look::Notifier::changed, this, &ColorPanel::applyLook);
    applyLook();
}

void ColorPanel::setSwatches(ColorSwatches* main)
{
    m_main = main;
    applyLook();
}

void ColorPanel::refreshOpacity() { m_look->refreshOpacity(); }

void ColorPanel::applyLook()
{
    const int style = Look::style();
    const bool dial = style == UiStyle::Krita || style == UiStyle::Affinity || style == UiStyle::PaintNet;
    m_look->setVisible(dial);
    const bool numbers = !dial || (style == UiStyle::PaintNet && m_more);
    m_standard->setVisible(numbers);
    m_field->setVisible(!dial);
    // "More": the number fields, with the two colors above them.
    m_look->setMaximumHeight(dial && numbers ? 62 : QWIDGETSIZE_MAX);
    if (dial)
        m_look->apply();
}

void ColorPanel::setColor(const QColor& c)
{
    m_color = c;
    m_updating = true;
    m_spins[0]->setValue(c.red());
    m_spins[1]->setValue(c.green());
    m_spins[2]->setValue(c.blue());
    m_updating = false;
    m_hex->setText(c.name().toUpper());
    m_preview->setStyleSheet(QString("/*color*/background: %1; border: 1px solid #111;").arg(c.name()));
    m_field->setColor(c);
    m_look->setColor(c);
    refreshGradients();
}

void ColorPanel::fromControls()
{
    if (m_updating)
        return;
    const QColor c(m_spins[0]->value(), m_spins[1]->value(), m_spins[2]->value());
    m_color = c;
    m_hex->setText(c.name().toUpper());
    m_preview->setStyleSheet(QString("/*color*/background: %1; border: 1px solid #111;").arg(c.name()));
    m_field->setColor(c);
    m_look->setColor(c);
    refreshGradients();
    emit colorEdited(c);
}

void ColorPanel::refreshGradients()
{
    // Each slider shows what the colour would look like across its range.
    for (int i = 0; i < 3; ++i) {
        QColor a = m_color, b = m_color;
        if (i == 0) { a.setRed(0); b.setRed(255); }
        if (i == 1) { a.setGreen(0); b.setGreen(255); }
        if (i == 2) { a.setBlue(0); b.setBlue(255); }
        m_sliders[i]->setStyleSheet(QString(
            "/*color*/QSlider::groove:horizontal { height: 8px; border-radius: 2px; border: 1px solid #111;"
            " background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 %1, stop:1 %2); }"
            "QSlider::handle:horizontal { background: #e8e8e8; border: 1px solid #222; width: 8px;"
            " margin: -4px 0; border-radius: 3px; }").arg(a.name(), b.name()));
    }
}
