#include "dialogs/SizeDialogs.h"

#include "Resample.h"
#include "Theme.h"
#include "dialogs/ColorPickerDialog.h"
#include "looks/Look.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QPainter>
#include <QPixmap>
#include <QSettings>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace {
constexpr int kMax = 30000;

QDialogButtonBox* okCancel(QDialog* d)
{
    auto* b = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, d);
    QObject::connect(b, &QDialogButtonBox::accepted, d, &QDialog::accept);
    QObject::connect(b, &QDialogButtonBox::rejected, d, &QDialog::reject);
    return b;
}
} // namespace

ImageSizeDialog::ImageSizeDialog(const QSize& current, double dpi, const QImage& picture, QWidget* parent)
    : QDialog(parent)
    , m_current(current)
    , m_startDpi(dpi > 1 ? dpi : 72)
    , m_pw(current.width())
    , m_ph(current.height())
    , m_dpi(m_startDpi)
    , m_picture(picture)
{
    setWindowTitle("Image Size");
    auto number = [this](double max, int decimals) {
        auto* s = new QDoubleSpinBox(this);
        s->setRange(0.001, max);
        s->setDecimals(decimals);
        s->setMinimumWidth(100);
        s->setKeyboardTracking(false);
        s->setButtonSymbols(QAbstractSpinBox::NoButtons);
        return s;
    };
    m_w = number(1e6, 3);
    m_h = number(1e6, 3);
    m_res = number(9999, 3);
    m_unit = new QComboBox(this);
    m_unit->addItems({"Percent", "Pixels", "Inches", "Centimeters", "Millimeters", "Points"});
    m_unit->setCurrentIndex(std::clamp(QSettings().value("imageSize/unit", int(Pixels)).toInt(), int(Percent), int(Points)));
    m_resUnit = new QComboBox(this);
    m_resUnit->addItems({"Pixels/Inch", "Pixels/Centimeter"});
    m_fit = new QComboBox(this);
    m_fit->addItem("Custom");
    m_fit->addItem("Original Size", QVariantList{0, 0, 0});
    m_fit->insertSeparator(2);
    // Width and height the picture has to fit into, in pixels at that resolution (0 = keep the resolution).
    m_fit->addItem("1366 x 768 px", QVariantList{1366, 768, 0});
    m_fit->addItem("1920 x 1080 px", QVariantList{1920, 1080, 0});
    m_fit->addItem("3840 x 2160 px", QVariantList{3840, 2160, 0});
    m_fit->addItem("6 x 4 in, 300 ppi", QVariantList{1800, 1200, 300});
    m_fit->addItem("7 x 5 in, 300 ppi", QVariantList{2100, 1500, 300});
    m_fit->addItem("10 x 8 in, 300 ppi", QVariantList{3000, 2400, 300});
    m_fit->addItem("A4, 300 ppi", QVariantList{3508, 2480, 300});
    m_constrain = new QCheckBox("Constrain proportions", this);
    m_constrain->setChecked(true);
    m_resampleOn = new QCheckBox("Resample:", this);
    m_resampleOn->setChecked(true);
    m_resampleOn->setToolTip("On: the image gets more or fewer pixels. Off: the pixels stay and only the print size changes.");
    m_method = new QComboBox(this);
    m_method->addItems(Resample::methodNames());
    m_method->setCurrentIndex(std::clamp(QSettings().value("imageSize/method", 0).toInt(), 0, m_method->count() - 1));
    m_method->setToolTip("Automatic picks a smooth method when enlarging and a crisp one when reducing");
    m_noiseLabel = new QLabel("Reduce noise:", this);
    m_noise = new QSlider(Qt::Horizontal, this);
    m_noise->setRange(0, 100);
    m_noise->setToolTip("Preserve Details: smooths grain so it isn't enlarged along with the detail");
    m_styles = new QCheckBox("Scale layer styles", this);
    m_styles->setChecked(true);
    m_styles->setToolTip("Shadows, strokes and other effects grow or shrink with the image");
    m_info = new QLabel(this);
    m_info->setStyleSheet("color: #9a9a9a;");
    m_sample = new QLabel(this);
    m_sample->setFixedSize(260, 260);
    m_sample->setAlignment(Qt::AlignCenter);
    m_sample->setStyleSheet("background: #1e1e1e; border: 1px solid #141414;");
    m_sample->setToolTip("The middle of the image at its new size");
    m_timer = new QTimer(this);
    m_timer->setSingleShot(true);
    m_timer->setInterval(60);
    connect(m_timer, &QTimer::timeout, this, &ImageSizeDialog::updateSample);

    connect(m_w, &QDoubleSpinBox::valueChanged, this, [this](double v) { edited(0, v); });
    connect(m_h, &QDoubleSpinBox::valueChanged, this, [this](double v) { edited(1, v); });
    connect(m_res, &QDoubleSpinBox::valueChanged, this, [this](double v) { edited(2, v); });
    connect(m_unit, &QComboBox::currentIndexChanged, this, [this] {
        QSettings().setValue("imageSize/unit", m_unit->currentIndex());
        showValues();
    });
    connect(m_resUnit, &QComboBox::currentIndexChanged, this, [this] { showValues(); });
    connect(m_method, &QComboBox::currentIndexChanged, this, [this](int i) {
        QSettings().setValue("imageSize/method", i);
        showValues();
    });
    connect(m_noise, &QSlider::valueChanged, this, [this] { m_timer->start(); });
    connect(m_constrain, &QCheckBox::toggled, this, [this](bool on) {
        if (on) {
            m_ph = m_pw * m_current.height() / m_current.width();
            showValues();
        }
    });
    connect(m_resampleOn, &QCheckBox::toggled, this, [this](bool on) {
        if (!on) {
            // Back to the picture's own pixels, at the same print width.
            const double inches = m_pw / m_dpi;
            m_pw = m_current.width();
            m_ph = m_current.height();
            m_dpi = m_pw / inches;
            if (m_unit->currentIndex() <= Pixels) {
                const QSignalBlocker b(m_unit);
                m_unit->setCurrentIndex(Inches);
            }
        }
        showValues();
    });
    connect(m_fit, &QComboBox::activated, this, [this] {
        const QVariantList v = m_fit->currentData().toList();
        if (v.size() != 3)
            return;
        const int index = m_fit->currentIndex();
        m_resampleOn->setChecked(true);
        double bw = v[0].toDouble(), bh = v[1].toDouble();
        if (bw <= 0) {
            m_pw = m_current.width();
            m_ph = m_current.height();
            m_dpi = m_startDpi;
        } else {
            if (m_current.height() > m_current.width())
                std::swap(bw, bh); // upright pictures use the size turned
            const double k = std::min(bw / m_current.width(), bh / m_current.height());
            m_pw = m_current.width() * k;
            m_ph = m_current.height() * k;
            if (v[2].toDouble() > 0)
                m_dpi = v[2].toDouble();
        }
        showValues();
        const QSignalBlocker b(m_fit);
        m_fit->setCurrentIndex(index);
    });

    auto* form = new QGridLayout;
    form->setColumnStretch(1, 1);
    int row = 0;
    auto add = [&](const QString& label, QWidget* a, QWidget* b = nullptr) {
        form->addWidget(new QLabel(label, this), row, 0, Qt::AlignRight);
        form->addWidget(a, row, 1, 1, b ? 1 : 2);
        if (b)
            form->addWidget(b, row, 2);
        ++row;
    };
    add("Fit to:", m_fit);
    add("Width:", m_w, m_unit);
    add("Height:", m_h, new QWidget(this)); // as wide as the Width field
    form->addWidget(m_constrain, row++, 1, 1, 2);
    add("Resolution:", m_res, m_resUnit);
    form->addWidget(m_resampleOn, row, 0);
    form->addWidget(m_method, row++, 1, 1, 2);
    form->addWidget(m_noiseLabel, row, 0, Qt::AlignRight);
    form->addWidget(m_noise, row++, 1, 1, 2);
    form->addWidget(m_styles, row++, 1, 1, 2);
    auto* right = new QVBoxLayout;
    right->addWidget(m_info);
    right->addSpacing(6);
    right->addLayout(form);
    right->addStretch();
    right->addWidget(okCancel(this));
    auto* lay = new QHBoxLayout(this);
    lay->addWidget(m_sample, 0, Qt::AlignTop);
    lay->addSpacing(8);
    lay->addLayout(right, 1);
    showValues();
    m_w->setFocus();
    m_w->selectAll();
}

double ImageSizeDialog::toUnit(double px, bool width) const
{
    switch (m_unit->currentIndex()) {
    case Percent: return px * 100.0 / (width ? m_current.width() : m_current.height());
    case Inches: return px / m_dpi;
    case Centimeters: return px / m_dpi * 2.54;
    case Millimeters: return px / m_dpi * 25.4;
    case Points: return px / m_dpi * 72;
    default: return px;
    }
}

double ImageSizeDialog::fromUnit(double v, bool width) const
{
    switch (m_unit->currentIndex()) {
    case Percent: return v * (width ? m_current.width() : m_current.height()) / 100.0;
    case Inches: return v * m_dpi;
    case Centimeters: return v * m_dpi / 2.54;
    case Millimeters: return v * m_dpi / 25.4;
    case Points: return v * m_dpi / 72;
    default: return v;
    }
}

void ImageSizeDialog::edited(int which, double value)
{
    if (m_updating)
        return;
    if (which == 2) {
        const double dpi = std::clamp(m_resUnit->currentIndex() == 1 ? value * 2.54 : value, 1.0, 9999.0);
        if (resample()) {
            // The print size stays, so the picture needs more or fewer pixels.
            m_pw *= dpi / m_dpi;
            m_ph *= dpi / m_dpi;
        }
        m_dpi = dpi;
    } else if (!resample()) {
        // The pixels stay: a bigger print means a lower resolution.
        const double inches = fromUnit(value, which == 0) / m_dpi;
        if (inches > 0)
            m_dpi = std::clamp((which == 0 ? m_current.width() : m_current.height()) / inches, 1.0, 9999.0);
    } else {
        const double px = std::clamp(fromUnit(value, which == 0), 1.0, double(kMax));
        const double ratio = double(m_current.height()) / m_current.width();
        if (which == 0) {
            m_pw = px;
            if (m_constrain->isChecked())
                m_ph = px * ratio;
        } else {
            m_ph = px;
            if (m_constrain->isChecked())
                m_pw = px / ratio;
        }
    }
    const double over = std::max(m_pw, m_ph) / kMax;
    if (over > 1) {
        m_pw /= over;
        m_ph /= over;
    }
    showValues();
}

void ImageSizeDialog::showValues()
{
    m_updating = true;
    const bool on = resample(), whole = m_unit->currentIndex() == Pixels;
    for (auto* s : {m_w, m_h})
        s->setDecimals(whole ? 0 : m_unit->currentIndex() == Percent ? 2 : 3);
    m_w->setValue(toUnit(m_pw, true));
    m_h->setValue(toUnit(m_ph, false));
    m_res->setValue(m_resUnit->currentIndex() == 1 ? m_dpi / 2.54 : m_dpi);
    m_method->setEnabled(on);
    m_styles->setEnabled(on);
    m_constrain->setEnabled(on);
    // Without resampling only print units make sense.
    if (auto* model = qobject_cast<QStandardItemModel*>(m_unit->model()))
        for (int i : {int(Percent), int(Pixels)})
            model->item(i)->setEnabled(on);
    const bool noise = on && method() == Resample::PreserveDetails;
    m_noise->setVisible(noise);
    m_noiseLabel->setVisible(noise);
    {
        const QSignalBlocker b(m_fit);
        m_fit->setCurrentIndex(0);
    }
    const QSize n = newSize();
    auto size = [](const QSize& s) { return QLocale().formattedDataSize(qint64(s.width()) * s.height() * 4); };
    m_info->setText(QString("New size: %1 x %2 px (%3 per layer)\nWas: %4 x %5 px (%6), %7 ppi")
                        .arg(n.width()).arg(n.height()).arg(size(n))
                        .arg(m_current.width()).arg(m_current.height()).arg(size(m_current))
                        .arg(m_startDpi, 0, 'g', 5));
    m_updating = false;
    m_timer->start();
}

void ImageSizeDialog::updateSample()
{
    if (m_picture.isNull())
        return;
    const QSize n = newSize();
    const qreal ratio = devicePixelRatioF();
    const QSize view((m_sample->size() - QSize(2, 2)) * ratio);
    const double sx = double(n.width()) / m_current.width(), sy = double(n.height()) / m_current.height();
    // Only the middle part that fits the box is worked out.
    const int cw = std::clamp(int(std::ceil(view.width() / sx)), 1, m_picture.width());
    const int ch = std::clamp(int(std::ceil(view.height() / sy)), 1, m_picture.height());
    const QImage part = m_picture.copy((m_picture.width() - cw) / 2, (m_picture.height() - ch) / 2, cw, ch);
    const QSize to(std::max(1, int(std::lround(cw * sx))), std::max(1, int(std::lround(ch * sy))));
    QImage img = Resample::scale(part.convertToFormat(QImage::Format_ARGB32_Premultiplied), to, Resample::Method(method()), noiseReduction());
    img = img.copy((img.width() - std::min(img.width(), view.width())) / 2, (img.height() - std::min(img.height(), view.height())) / 2,
                   std::min(img.width(), view.width()), std::min(img.height(), view.height()));
    QPixmap pm = QPixmap::fromImage(img);
    pm.setDevicePixelRatio(ratio);
    m_sample->setPixmap(pm);
}

QSize ImageSizeDialog::newSize() const
{
    return QSize(std::clamp(int(std::lround(m_pw)), 1, kMax), std::clamp(int(std::lround(m_ph)), 1, kMax));
}
bool ImageSizeDialog::resample() const { return m_resampleOn->isChecked(); }
int ImageSizeDialog::method() const { return m_method->currentIndex(); }
int ImageSizeDialog::noiseReduction() const { return m_noise->value(); }
bool ImageSizeDialog::scaleStyles() const { return m_styles->isChecked(); }

CanvasSizeDialog::CanvasSizeDialog(const QSize& current, double dpi, const QColor& fg, const QColor& bg, QWidget* parent)
    : QDialog(parent), m_current(current), m_dpi(dpi > 0 ? dpi : 72), m_fg(fg), m_bg(bg), m_pw(current.width()), m_ph(current.height())
{
    setWindowTitle("Canvas Size");
    m_info = new QLabel(this);
    m_w = new QDoubleSpinBox(this);
    m_h = new QDoubleSpinBox(this);
    for (auto* s : {m_w, m_h})
        s->setMinimumWidth(110);
    m_unit = new QComboBox(this);
    m_unit->addItems({"Pixels", "Percent", "Inches", "Centimeters", "Millimeters", "Points", "Picas"});
    m_unit->setCurrentIndex(std::clamp(QSettings().value("canvasSize/unit", 0).toInt(), 0, m_unit->count() - 1));
    m_constrain = new QCheckBox("Constrain proportions", this);
    m_constrain->setObjectName("canvasConstrain");
    m_constrain->setToolTip("Change the width or the height, and the other one follows so that the canvas keeps its shape");
    m_constrain->setChecked(QSettings().value("canvasSize/constrain", false).toBool());
    m_relative = new QCheckBox("Relative", this);
    m_relative->setObjectName("canvasRelative");
    m_relative->setToolTip("Type how much to add (or, with a minus sign, to take away) instead of the new size");
    m_color = new QComboBox(this);
    m_color->addItems({"Foreground", "Background", "White", "Black", "Gray", "Other…"});
    m_color->setCurrentIndex(1);

    // Where the picture sits on the new canvas; arrows show the sides that grow.
    auto* anchorBox = new QWidget(this);
    auto* grid = new QGridLayout(anchorBox);
    grid->setSpacing(1);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setSizeConstraint(QLayout::SetFixedSize);
    m_group = new QButtonGroup(this);
    for (int y = 0; y < 3; ++y) {
        for (int x = 0; x < 3; ++x) {
            auto* b = new QToolButton(anchorBox);
            b->setCheckable(true);
            b->setFixedSize(Theme::touch(28), Theme::touch(28));
            b->setIconSize(QSize(18, 18));
            b->setStyleSheet("QToolButton { background: #3a3a3a; border: 1px solid #222; }"
                             "QToolButton:hover { background: #454545; } QToolButton:checked { background: #4f4f4f; border-color: #8a8a8a; }");
            m_group->addButton(b, y * 3 + x);
            grid->addWidget(b, y, x);
        }
    }
    m_group->button(4)->setChecked(true);
    connect(m_group, &QButtonGroup::idClicked, this, [this](int id) {
        m_anchor = QPoint(id % 3 - 1, id / 3 - 1);
        drawAnchor();
    });

    auto* form = new QFormLayout;
    form->addRow("Current Size:", new QLabel(QString("%1 × %2 px").arg(current.width()).arg(current.height()), this));
    form->addRow("New Size:", m_info);
    auto* wide = new QHBoxLayout;
    wide->addWidget(m_w);
    wide->addWidget(m_unit);
    form->addRow("Width:", wide);
    form->addRow("Height:", m_h);
    form->addRow("", m_constrain);
    form->addRow("", m_relative);
    form->addRow("Anchor:", anchorBox);
    form->addRow("Canvas extension color:", m_color);
    m_color->setToolTip("The color of new areas on the Background layer. Other layers get transparent areas.");
    auto* lay = new QVBoxLayout(this);
    lay->addLayout(form);
    lay->addWidget(okCancel(this));

    connect(m_unit, &QComboBox::currentIndexChanged, this, [this](int i) {
        QSettings().setValue("canvasSize/unit", i);
        refresh();
    });
    connect(m_relative, &QCheckBox::toggled, this, [this] { refresh(); });
    connect(m_w, &QDoubleSpinBox::valueChanged, this, [this] { typed(false); });
    connect(m_h, &QDoubleSpinBox::valueChanged, this, [this] { typed(true); });
    connect(m_constrain, &QCheckBox::toggled, this, [this](bool on) {
        QSettings().setValue("canvasSize/constrain", on);
        if (on) {
            follow(false);
            refresh();
        }
    });
    connect(m_color, &QComboBox::activated, this, [this](int i) {
        if (i != 5)
            return;
        const QColor c = ColorPickerDialog::getColor(m_custom, this, "Canvas Extension Color");
        if (c.isValid())
            m_custom = c;
    });
    refresh();
    m_w->setFocus();
    m_w->selectAll();
}

double CanvasSizeDialog::perUnit(bool vertical) const
{
    switch (m_unit->currentIndex()) {
    case 1: return (vertical ? m_current.height() : m_current.width()) / 100.0;
    case 2: return m_dpi;
    case 3: return m_dpi / 2.54;
    case 4: return m_dpi / 25.4;
    case 5: return m_dpi / 72;
    case 6: return m_dpi / 6;
    default: return 1;
    }
}

// A number was typed: works out the new size, and the other side of it when the proportions are kept.
void CanvasSizeDialog::typed(bool vertical)
{
    if (m_updating)
        return;
    const QDoubleSpinBox* s = vertical ? m_h : m_w;
    const double add = m_relative->isChecked() ? (vertical ? m_current.height() : m_current.width()) : 0;
    (vertical ? m_ph : m_pw) = std::clamp(add + s->value() * perUnit(vertical), 1.0, double(kMax));
    if (m_constrain->isChecked()) {
        const bool limited = follow(vertical);
        showSide(!vertical); // the box being typed in stays as it is...
        if (limited)
            showSide(vertical); // ...unless the other side would get too large
    }
    m_info->setText(QString("%1 × %2 px").arg(newSize().width()).arg(newSize().height()));
    drawAnchor();
}

// Gives the other side the size that keeps the proportions. True: both had to be made smaller to fit the largest canvas.
bool CanvasSizeDialog::follow(bool vertical)
{
    const double ratio = double(m_current.height()) / m_current.width();
    if (vertical)
        m_pw = std::max(1.0, m_ph / ratio);
    else
        m_ph = std::max(1.0, m_pw * ratio);
    const double over = std::max(m_pw, m_ph) / kMax;
    if (over <= 1)
        return false;
    m_pw = std::max(1.0, m_pw / over);
    m_ph = std::max(1.0, m_ph / over);
    return true;
}

void CanvasSizeDialog::showSide(bool vertical)
{
    const bool before = m_updating;
    m_updating = true;
    const double from = m_relative->isChecked() ? (vertical ? m_current.height() : m_current.width()) : 0;
    (vertical ? m_h : m_w)->setValue(((vertical ? m_ph : m_pw) - from) / perUnit(vertical));
    m_updating = before;
}

// Shows the size in the chosen unit, as a whole or as the difference.
void CanvasSizeDialog::refresh()
{
    m_updating = true;
    const bool rel = m_relative->isChecked();
    const int digits = m_unit->currentIndex() == 0 ? 0 : m_unit->currentIndex() == 2 ? 3 : 2;
    for (QDoubleSpinBox* s : {m_w, m_h}) {
        const bool v = s == m_h;
        const int cur = v ? m_current.height() : m_current.width();
        s->setDecimals(digits);
        s->setRange((rel ? 1 - cur : 1) / perUnit(v), (rel ? kMax - cur : kMax) / perUnit(v));
        showSide(v);
    }
    m_info->setText(QString("%1 × %2 px").arg(newSize().width()).arg(newSize().height()));
    m_updating = false;
    drawAnchor();
}

void CanvasSizeDialog::drawAnchor()
{
    const int gx = newSize().width() - m_current.width(), gy = newSize().height() - m_current.height();
    for (int i = 0; i < 9; ++i) {
        const int dx = i % 3 - 1 - m_anchor.x(), dy = i / 3 - 1 - m_anchor.y();
        const qreal ratio = devicePixelRatioF();
        QPixmap pm(QSize(18, 18) * ratio);
        pm.setDevicePixelRatio(ratio);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(Look::ui(QColor(0xd0, 0xd0, 0xd0)), 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        if (dx == 0 && dy == 0) {
            p.setBrush(Look::ui(QColor(0xd0, 0xd0, 0xd0)));
            p.drawEllipse(QPointF(9, 9), 3, 3);
        } else if (std::abs(dx) <= 1 && std::abs(dy) <= 1) {
            // Outwards where the canvas grows, inwards where it gets smaller.
            const bool in = (dx ? gx : 0) + (dy ? gy : 0) < 0;
            p.translate(9, 9);
            p.rotate(std::atan2(double(dy), double(dx)) * 180 / 3.14159265358979 + (in ? 180 : 0));
            p.drawLine(QPointF(-5, 0), QPointF(5, 0));
            p.drawPolyline(QPolygonF{QPointF(1.5, -3.5), QPointF(5, 0), QPointF(1.5, 3.5)});
        }
        p.end();
        m_group->button(i)->setIcon(QIcon(pm));
    }
}

QColor CanvasSizeDialog::extension() const
{
    switch (m_color->currentIndex()) {
    case 0: return m_fg;
    case 1: return m_bg;
    case 2: return Qt::white;
    case 3: return Qt::black;
    case 4: return QColor(128, 128, 128);
    default: return m_custom;
    }
}

QSize CanvasSizeDialog::newSize() const { return QSize(int(std::lround(m_pw)), int(std::lround(m_ph))); }
