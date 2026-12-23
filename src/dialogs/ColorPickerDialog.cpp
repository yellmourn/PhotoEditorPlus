#include "dialogs/ColorPickerDialog.h"

#include "dialogs/InkLibraryDialog.h"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QRadioButton>
#include <QSpinBox>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace {

// sRGB <-> CIE Lab (D65).
double toLinear(double c)
{
    c /= 255.0;
    return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
}
double fromLinear(double c)
{
    c = c <= 0.0031308 ? c * 12.92 : 1.055 * std::pow(c, 1 / 2.4) - 0.055;
    return std::clamp(c * 255.0, 0.0, 255.0);
}
void rgbToLab(const QColor& c, double& L, double& a, double& b)
{
    const double r = toLinear(c.red()), g = toLinear(c.green()), bl = toLinear(c.blue());
    const double x = (0.4124 * r + 0.3576 * g + 0.1805 * bl) / 0.95047;
    const double y = 0.2126 * r + 0.7152 * g + 0.0722 * bl;
    const double z = (0.0193 * r + 0.1192 * g + 0.9505 * bl) / 1.08883;
    auto f = [](double t) { return t > 0.008856 ? std::cbrt(t) : 7.787 * t + 16.0 / 116.0; };
    L = 116 * f(y) - 16;
    a = 500 * (f(x) - f(y));
    b = 200 * (f(y) - f(z));
}
QColor labToRgb(double L, double a, double b)
{
    const double fy = (L + 16) / 116, fx = fy + a / 500, fz = fy - b / 200;
    auto inv = [](double t) { return t * t * t > 0.008856 ? t * t * t : (t - 16.0 / 116.0) / 7.787; };
    const double x = inv(fx) * 0.95047, y = inv(fy), z = inv(fz) * 1.08883;
    const double r = 3.2406 * x - 1.5372 * y - 0.4986 * z;
    const double g = -0.9689 * x + 1.8758 * y + 0.0415 * z;
    const double bl = 0.0557 * x - 0.2040 * y + 1.0570 * z;
    return QColor(int(fromLinear(r) + 0.5), int(fromLinear(g) + 0.5), int(fromLinear(bl) + 0.5));
}

QColor webSafe(const QColor& c)
{
    auto q = [](int v) { return int(std::round(v / 51.0)) * 51; };
    return QColor(q(c.red()), q(c.green()), q(c.blue()));
}

// Black, white and greys have no hue of their own (and black no saturation): they
// take those from `before`, so the field and the strip always have a hue to show
// and don't jump. The result always has a valid hsvHue().
QColor withHue(const QColor& c, const QColor& before)
{
    if (c.spec() == QColor::Hsv && c.hsvHue() >= 0)
        return c;
    const QColor rgb = c.toRgb();
    if (rgb.hsvSaturation() > 0)
        return rgb;
    const float hue = std::max(0.f, float(before.hsvHueF()));
    const float sat = rgb.value() == 0 ? float(before.hsvSaturationF()) : 0.f;
    return QColor::fromHsvF(hue, sat, float(rgb.valueF()));
}

} // namespace

// ------------------------------------------------------------------ field and strip

// The big square: two of the three values of the chosen model, the third is on the strip.
class PickerField : public QWidget
{
public:
    explicit PickerField(ColorPickerDialog* dlg) : QWidget(dlg), m_dlg(dlg) { setFixedSize(256, 256); setCursor(Qt::CrossCursor); }

    // Colour at a position (x, y in 0..1) for the current channel.
    QColor colorAt(double x, double y) const
    {
        const QColor c = m_dlg->m_color;
        const int ch = m_dlg->channel();
        const double hue = std::max(0.0, double(c.hsvHueF()));
        switch (ch) {
        case 0: return QColor::fromHsvF(float(hue), float(x), float(1 - y));
        case 1: return QColor::fromHsvF(float(std::min(0.9999, x)), c.hsvSaturationF(), float(1 - y));
        case 2: return QColor::fromHsvF(float(std::min(0.9999, x)), float(1 - y), c.valueF());
        case 3: return QColor(c.red(), int((1 - y) * 255 + 0.5), int(x * 255 + 0.5));
        case 4: return QColor(int((1 - y) * 255 + 0.5), c.green(), int(x * 255 + 0.5));
        default: return QColor(int(x * 255 + 0.5), int((1 - y) * 255 + 0.5), c.blue());
        }
    }
    QPointF positionOf(const QColor& c) const
    {
        switch (m_dlg->channel()) {
        case 0: return {c.hsvSaturationF(), 1 - c.valueF()};
        case 1: return {std::max(0.f, c.hsvHueF()), 1 - c.valueF()};
        case 2: return {std::max(0.f, c.hsvHueF()), 1 - c.hsvSaturationF()};
        case 3: return {c.blue() / 255.0, 1 - c.green() / 255.0};
        case 4: return {c.blue() / 255.0, 1 - c.red() / 255.0};
        default: return {c.red() / 255.0, 1 - c.green() / 255.0};
        }
    }
    void invalidate() { m_cache = QImage(); update(); }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        // Rebuild the field image only when the strip value changes.
        const QColor c = m_dlg->m_color;
        const int ch = m_dlg->channel();
        const int key = ch * 100000 + (ch == 0 ? c.hsvHue() : ch == 1 ? c.hsvSaturation() : ch == 2 ? c.value()
                                           : ch == 3 ? c.red() : ch == 4 ? c.green() : c.blue());
        if (m_cache.isNull() || key != m_cacheKey) {
            m_cacheKey = key;
            m_cache = QImage(256, 256, QImage::Format_RGB32);
            for (int y = 0; y < 256; ++y) {
                QRgb* line = reinterpret_cast<QRgb*>(m_cache.scanLine(y));
                for (int x = 0; x < 256; ++x)
                    line[x] = colorAt(x / 255.0, y / 255.0).rgb();
            }
        }
        p.drawImage(0, 0, m_cache);
        const QPointF pos = positionOf(c);
        const QPointF pt(pos.x() * 255, pos.y() * 255);
        p.setRenderHint(QPainter::Antialiasing);
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(Qt::black, 1));
        p.drawEllipse(pt, 6, 6);
        p.setPen(QPen(Qt::white, 1));
        p.drawEllipse(pt, 5, 5);
    }
    void mousePressEvent(QMouseEvent* e) override { pick(e->position()); }
    void mouseMoveEvent(QMouseEvent* e) override { if (e->buttons() & Qt::LeftButton) pick(e->position()); }

private:
    void pick(const QPointF& p)
    {
        const double x = std::clamp(p.x() / 255.0, 0.0, 1.0), y = std::clamp(p.y() / 255.0, 0.0, 1.0);
        m_dlg->setColor(colorAt(x, y), this);
    }
    ColorPickerDialog* m_dlg;
    QImage m_cache;
    int m_cacheKey = -1;
};

class PickerStrip : public QWidget
{
public:
    explicit PickerStrip(ColorPickerDialog* dlg) : QWidget(dlg), m_dlg(dlg) { setFixedSize(26, 256); }

    QColor colorAt(double t) const // t = 0 at top
    {
        const QColor c = m_dlg->m_color;
        const double v = 1 - t;
        switch (m_dlg->channel()) {
        case 0: return QColor::fromHsvF(float(std::min(0.9999, v)), c.hsvSaturationF(), c.valueF());
        case 1: return QColor::fromHsvF(std::max(0.f, c.hsvHueF()), float(v), c.valueF());
        case 2: return QColor::fromHsvF(std::max(0.f, c.hsvHueF()), c.hsvSaturationF(), float(v));
        case 3: return QColor(int(v * 255 + 0.5), c.green(), c.blue());
        case 4: return QColor(c.red(), int(v * 255 + 0.5), c.blue());
        default: return QColor(c.red(), c.green(), int(v * 255 + 0.5));
        }
    }
    double position() const
    {
        const QColor c = m_dlg->m_color;
        switch (m_dlg->channel()) {
        case 0: return 1 - std::max(0.f, c.hsvHueF());
        case 1: return 1 - c.hsvSaturationF();
        case 2: return 1 - c.valueF();
        case 3: return 1 - c.red() / 255.0;
        case 4: return 1 - c.green() / 255.0;
        default: return 1 - c.blue() / 255.0;
        }
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        const QRect bar(6, 0, 14, 256);
        // The hue strip shows full colours; other channels show the real range.
        for (int y = 0; y < 256; ++y) {
            QColor col = colorAt(y / 255.0);
            if (m_dlg->channel() == 0)
                col = QColor::fromHsvF(float(std::min(0.9999, 1 - y / 255.0)), 1, 1);
            p.setPen(col);
            p.drawLine(bar.left(), y, bar.right(), y);
        }
        const double y = position() * 255;
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(220, 220, 220));
        p.drawPolygon(QPolygonF({QPointF(0, y - 4), QPointF(5, y), QPointF(0, y + 4)}));
        p.drawPolygon(QPolygonF({QPointF(26, y - 4), QPointF(21, y), QPointF(26, y + 4)}));
    }
    void mousePressEvent(QMouseEvent* e) override { pick(e->position().y()); }
    void mouseMoveEvent(QMouseEvent* e) override { if (e->buttons() & Qt::LeftButton) pick(e->position().y()); }

private:
    void pick(double y)
    {
        const double t = std::clamp(y / 255.0, 0.0, 1.0);
        m_dlg->setColor(colorAt(t), this);
    }
    ColorPickerDialog* m_dlg;
};

// ------------------------------------------------------------------ dialog

ColorPickerDialog::ColorPickerDialog(const QColor& initial, const QString& title, QWidget* parent)
    : QDialog(parent), m_color(withHue(initial.isValid() ? initial.toRgb() : QColor(Qt::black), QColor(Qt::black))), m_original(m_color)
{
    setWindowTitle(title);
    m_field = new PickerField(this);
    m_strip = new PickerStrip(this);

    m_newSwatch = new QLabel(this);
    m_oldSwatch = new QLabel(this);
    m_newSwatch->setFixedSize(64, 34);
    m_oldSwatch->setFixedSize(64, 34);
    m_oldSwatch->setCursor(Qt::PointingHandCursor);
    m_oldSwatch->setToolTip("Click to go back to the current color");
    m_oldSwatch->installEventFilter(this);

    auto spin = [this](int min, int max, const QString& suffix = {}) {
        auto* s = new QSpinBox(this);
        s->setRange(min, max);
        s->setSuffix(suffix);
        s->setFixedWidth(64);
        s->setButtonSymbols(QAbstractSpinBox::NoButtons);
        return s;
    };
    m_h = spin(0, 359, "°");
    m_s = spin(0, 100, "%");
    m_b = spin(0, 100, "%");
    m_r = spin(0, 255);
    m_g = spin(0, 255);
    m_bl = spin(0, 255);
    m_L = spin(0, 100);
    m_a = spin(-128, 127);
    m_bb = spin(-128, 127);
    m_c = spin(0, 100, "%");
    m_m = spin(0, 100, "%");
    m_y = spin(0, 100, "%");
    m_k = spin(0, 100, "%");
    m_hex = new QLineEdit(this);
    m_hex->setFixedWidth(80);
    m_hex->setInputMask(">HHHHHH");
    m_webOnly = new QCheckBox("Only Web Colors", this);

    auto* values = new QGridLayout;
    values->setHorizontalSpacing(6);
    const char* names[6] = {"H:", "S:", "B:", "R:", "G:", "B:"};
    QSpinBox* boxes[6] = {m_h, m_s, m_b, m_r, m_g, m_bl};
    for (int i = 0; i < 6; ++i) {
        m_radios[i] = new QRadioButton(names[i], this);
        m_radios[i]->setToolTip("Build the color field around this value");
        values->addWidget(m_radios[i], i + (i >= 3 ? 1 : 0), 0);
        values->addWidget(boxes[i], i + (i >= 3 ? 1 : 0), 1);
        connect(m_radios[i], &QRadioButton::toggled, this, [this, i](bool on) {
            if (on) {
                m_channel = i;
                m_field->invalidate();
                m_strip->update();
            }
        });
    }
    m_radios[0]->setChecked(true);
    const char* labNames[3] = {"L:", "a:", "b:"};
    QSpinBox* lab[3] = {m_L, m_a, m_bb};
    const char* cmykNames[4] = {"C:", "M:", "Y:", "K:"};
    QSpinBox* cmyk[4] = {m_c, m_m, m_y, m_k};
    for (int i = 0; i < 3; ++i) {
        values->addWidget(new QLabel(labNames[i], this), i, 2);
        values->addWidget(lab[i], i, 3);
    }
    for (int i = 0; i < 4; ++i) {
        values->addWidget(new QLabel(cmykNames[i], this), i + 4, 2);
        values->addWidget(cmyk[i], i + 4, 3);
    }
    values->addWidget(new QLabel("#", this), 8, 0, Qt::AlignRight);
    values->addWidget(m_hex, 8, 1, 1, 2);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, Qt::Vertical, this);
    auto* addSwatch = buttons->addButton("Add to Swatches", QDialogButtonBox::ActionRole);
    connect(addSwatch, &QPushButton::clicked, this, [this] {
        m_addToSwatches = true;
        accept();
    });
    auto* libraries = buttons->addButton("Color Libraries", QDialogButtonBox::ActionRole);
    libraries->setToolTip("Pick a printing ink by its number");
    connect(libraries, &QPushButton::clicked, this, [this] {
        InkLibraries::Ink ink;
        if (InkLibraryDialog::pick(this, color(), ink))
            setColor(ink.color);
    });
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto* swatchCol = new QVBoxLayout;
    auto* newLbl = new QLabel("new", this);
    newLbl->setAlignment(Qt::AlignHCenter);
    auto* curLbl = new QLabel("current", this);
    curLbl->setAlignment(Qt::AlignHCenter);
    swatchCol->addWidget(newLbl);
    swatchCol->addWidget(m_newSwatch);
    swatchCol->addSpacing(0);
    swatchCol->addWidget(m_oldSwatch);
    swatchCol->addWidget(curLbl);
    swatchCol->addStretch();

    auto* right = new QVBoxLayout;
    auto* top = new QHBoxLayout;
    top->addLayout(swatchCol);
    top->addStretch();
    top->addWidget(buttons);
    right->addLayout(top);
    right->addLayout(values);
    right->addWidget(m_webOnly);

    auto* lay = new QHBoxLayout(this);
    lay->addWidget(m_field);
    lay->addWidget(m_strip);
    lay->addSpacing(8);
    lay->addLayout(right);

    // Typing a value updates the colour.
    for (QSpinBox* s : {m_h, m_s, m_b})
        connect(s, &QSpinBox::valueChanged, this, [this, s] {
            if (!m_updating)
                setColor(QColor::fromHsv(m_h->value() % 360, m_s->value() * 255 / 100, m_b->value() * 255 / 100), s);
        });
    for (QSpinBox* s : {m_r, m_g, m_bl})
        connect(s, &QSpinBox::valueChanged, this, [this, s] {
            if (!m_updating)
                setColor(QColor(m_r->value(), m_g->value(), m_bl->value()), s);
        });
    for (QSpinBox* s : {m_L, m_a, m_bb})
        connect(s, &QSpinBox::valueChanged, this, [this, s] {
            if (!m_updating)
                setColor(labToRgb(m_L->value(), m_a->value(), m_bb->value()), s);
        });
    for (QSpinBox* s : {m_c, m_m, m_y, m_k})
        connect(s, &QSpinBox::valueChanged, this, [this, s] {
            if (m_updating)
                return;
            const double k = m_k->value() / 100.0;
            auto ch = [k](int v) { return int(255 * (1 - v / 100.0) * (1 - k) + 0.5); };
            setColor(QColor(ch(m_c->value()), ch(m_m->value()), ch(m_y->value())), s);
        });
    connect(m_hex, &QLineEdit::editingFinished, this, [this] {
        const QColor c("#" + m_hex->text());
        if (c.isValid())
            setColor(c, m_hex);
    });
    connect(m_webOnly, &QCheckBox::toggled, this, [this](bool on) {
        if (on)
            setColor(webSafe(m_color));
    });
    updateFields(nullptr);
}

void ColorPickerDialog::setColor(const QColor& c, QObject* source)
{
    // Snapping to a web colour can lose the hue: take it back from the picked colour.
    const QColor picked = withHue(c, m_color);
    m_color = m_webOnly->isChecked() ? withHue(webSafe(picked), picked) : picked;
    updateFields(source);
}

void ColorPickerDialog::updateFields(QObject* source)
{
    m_updating = true;
    const QColor c = m_color;
    if (source != m_h && source != m_s && source != m_b) {
        m_h->setValue(std::max(0, c.hsvHue()));
        m_s->setValue(qRound(c.hsvSaturationF() * 100));
        m_b->setValue(qRound(c.valueF() * 100));
    }
    if (source != m_r && source != m_g && source != m_bl) {
        m_r->setValue(c.red());
        m_g->setValue(c.green());
        m_bl->setValue(c.blue());
    }
    if (source != m_L && source != m_a && source != m_bb) {
        double L, a, b;
        rgbToLab(c, L, a, b);
        m_L->setValue(qRound(L));
        m_a->setValue(qRound(a));
        m_bb->setValue(qRound(b));
    }
    if (source != m_c && source != m_m && source != m_y && source != m_k) {
        const double r = c.redF(), g = c.greenF(), b = c.blueF();
        const double k = 1 - std::max({r, g, b});
        auto ch = [k](double v) { return k >= 0.999 ? 0 : qRound((1 - v - k) / (1 - k) * 100); };
        m_c->setValue(ch(r));
        m_m->setValue(ch(g));
        m_y->setValue(ch(b));
        m_k->setValue(qRound(k * 100));
    }
    if (source != m_hex)
        m_hex->setText(c.name().mid(1).toUpper());
    QPixmap n(m_newSwatch->size());
    n.fill(c);
    m_newSwatch->setPixmap(n);
    QPixmap o(m_oldSwatch->size());
    o.fill(m_original);
    m_oldSwatch->setPixmap(o);
    if (source != m_field)
        m_field->update();
    else
        m_field->update();
    m_strip->update();
    m_updating = false;
}

QColor ColorPickerDialog::getColor(const QColor& initial, QWidget* parent, const QString& title, bool* addToSwatches)
{
    ColorPickerDialog dlg(initial, title, parent);
    if (dlg.exec() != QDialog::Accepted)
        return QColor();
    if (addToSwatches)
        *addToSwatches = dlg.m_addToSwatches;
    return dlg.color();
}

bool ColorPickerDialog::eventFilter(QObject* obj, QEvent* e)
{
    if (obj == m_oldSwatch && e->type() == QEvent::MouseButtonPress) {
        setColor(m_original);
        return true;
    }
    return QDialog::eventFilter(obj, e);
}
