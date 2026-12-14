#include "ColorPanel.h"

#include <QGridLayout>
#include <QMouseEvent>
#include <QPainter>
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
        setMinimumSize(160, 120);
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

ColorPanel::ColorPanel(QWidget* parent)
    : QWidget(parent)
{
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(10, 10, 10, 10);
    outer->setSpacing(10);
    m_field = new ColorField(this);
    m_field->onPicked = [this](const QColor& c) {
        m_updating = true;
        m_spins[0]->setValue(c.red());
        m_spins[1]->setValue(c.green());
        m_spins[2]->setValue(c.blue());
        m_updating = false;
        m_color = c;
        m_hex->setText(c.name().toUpper());
        m_preview->setStyleSheet(QString("background: %1; border: 1px solid #111;").arg(c.name()));
        refreshGradients();
        emit colorEdited(c);
    };
    outer->addWidget(m_field, 1);
    auto* grid = new QGridLayout;
    outer->addLayout(grid);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setVerticalSpacing(8);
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
    m_preview->setStyleSheet(QString("background: %1; border: 1px solid #111;").arg(c.name()));
    m_field->setColor(c);
    refreshGradients();
}

void ColorPanel::fromControls()
{
    if (m_updating)
        return;
    const QColor c(m_spins[0]->value(), m_spins[1]->value(), m_spins[2]->value());
    m_color = c;
    m_hex->setText(c.name().toUpper());
    m_preview->setStyleSheet(QString("background: %1; border: 1px solid #111;").arg(c.name()));
    m_field->setColor(c);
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
            "QSlider::groove:horizontal { height: 8px; border-radius: 2px; border: 1px solid #111;"
            " background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 %1, stop:1 %2); }"
            "QSlider::handle:horizontal { background: #e8e8e8; border: 1px solid #222; width: 8px;"
            " margin: -4px 0; border-radius: 3px; }").arg(a.name(), b.name()));
    }
}
