#include "dialogs/PreviewDialog.h"

#include "dialogs/ColorPickerDialog.h"
#include "dialogs/MaskCanvas.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QSlider>
#include <QSpinBox>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtConcurrent>

#include <algorithm>
#include <cmath>

PreviewDialog::PreviewDialog(const QString& title, const QString& id, QWidget* parent) : QDialog(parent), m_id(id)
{
    setWindowTitle(title);
    setWindowFlag(Qt::WindowMaximizeButtonHint, true);
    resize(1180, 760);
    if (!id.isEmpty())
        m_saved = QJsonDocument::fromJson(QSettings().value("dialogs/" + id).toByteArray()).object();
    m_canvas = new MaskCanvas(this);
    m_canvas->setView(MaskCanvas::Picture);
    auto* area = new QScrollArea(this);
    area->setWidgetResizable(true);
    area->setFrameShape(QFrame::NoFrame);
    area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* inner = new QWidget(area);
    m_side = new QVBoxLayout(inner);
    m_side->setContentsMargins(8, 4, 10, 4);
    m_side->setSpacing(6);
    area->setWidget(inner);
    area->setFixedWidth(330);
    auto* right = new QVBoxLayout;
    right->setObjectName("right");
    right->addWidget(area, 1);
    auto* all = new QHBoxLayout(this);
    all->addWidget(m_canvas, 1);
    all->addLayout(right);
    m_timer = new QTimer(this);
    m_timer->setSingleShot(true);
    connect(m_timer, &QTimer::timeout, this, &PreviewDialog::start);
    connect(&m_watch, &QFutureWatcher<QImage>::finished, this, [this] {
        const QImage img = m_watch.result();
        if (!img.isNull())
            m_now = img;
        if (rendered)
            rendered(img);
        else if (!img.isNull() && !m_comparing)
            m_canvas->setPicture(img);
        if (m_dirty)
            start();
    });
}

PreviewDialog::~PreviewDialog()
{
    m_watch.disconnect(this);
    m_watch.waitForFinished();
}

QImage PreviewDialog::smaller(const QImage& img, int longest, double* scale)
{
    const double k = std::min(1.0, double(longest) / std::max({1, img.width(), img.height()}));
    const QImage out = k < 1 ? img.scaled(std::max(1, int(img.width() * k)), std::max(1, int(img.height() * k)), Qt::IgnoreAspectRatio, Qt::SmoothTransformation) : img;
    if (scale)
        *scale = double(out.width()) / std::max(1, img.width());
    return out;
}

QBoxLayout* PreviewDialog::place() const
{
    return m_section ? static_cast<QBoxLayout*>(m_section->layout()) : m_side;
}

QWidget* PreviewDialog::section()
{
    m_section = new QWidget(this);
    auto* l = new QVBoxLayout(m_section);
    l->setContentsMargins(0, 0, 0, 0);
    l->setSpacing(6);
    m_side->addWidget(m_section);
    return m_section;
}

void PreviewDialog::useCanvas(QWidget* w)
{
    static_cast<QBoxLayout*>(layout())->insertWidget(0, w, 1);
    m_canvas->hide();
}

void PreviewDialog::end() { m_section = nullptr; }

void PreviewDialog::heading(const QString& text)
{
    if (place()->count())
        place()->addSpacing(8);
    place()->addWidget(new QLabel("<b>" + text + "</b>", this));
}

QLabel* PreviewDialog::note(const QString& text)
{
    auto* l = new QLabel(text, this);
    l->setWordWrap(true);
    l->setStyleSheet("color: #9a9a9a;");
    place()->addWidget(l);
    return l;
}

void PreviewDialog::widget(QWidget* w) { place()->addWidget(w); }

void PreviewDialog::touch(const QString& key)
{
    if (m_setting)
        return;
    if (changed)
        changed(key);
    again();
}

void PreviewDialog::slider(const QString& key, const QString& label, int min, int max, int def, const QString& suffix, const QString& tip)
{
    auto* row = new QHBoxLayout;
    auto* name = new QLabel(label, this);
    name->setFixedWidth(112);
    name->setToolTip(tip);
    auto* s = new QSlider(Qt::Horizontal, this);
    s->setRange(min, max);
    s->setToolTip(tip);
    auto* box = new QSpinBox(this);
    box->setRange(min, max);
    box->setSuffix(suffix);
    box->setButtonSymbols(QAbstractSpinBox::NoButtons);
    box->setFixedWidth(62);
    m_defaults[key] = def;
    const int v = std::clamp(m_saved.value(key).toInt(def), min, max);
    s->setValue(v);
    box->setValue(v);
    m_values[key] = v;
    row->addWidget(name);
    row->addWidget(s, 1);
    row->addWidget(box);
    place()->addLayout(row);
    connect(s, &QSlider::valueChanged, box, &QSpinBox::setValue);
    connect(box, qOverload<int>(&QSpinBox::valueChanged), s, &QSlider::setValue);
    connect(s, &QSlider::valueChanged, this, [this, key](int value) {
        m_values[key] = value;
        touch(key);
    });
    m_setters[key] = [s](const QJsonValue& to) { s->setValue(int(std::lround(to.toDouble()))); };
}

void PreviewDialog::decimal(const QString& key, const QString& label, double min, double max, double def, int digits, const QString& suffix, const QString& tip)
{
    auto* row = new QHBoxLayout;
    auto* name = new QLabel(label, this);
    name->setFixedWidth(112);
    name->setToolTip(tip);
    const double k = std::pow(10., digits);
    auto whole = [k](double v) { return int(std::lround(v * k)); };
    auto* s = new QSlider(Qt::Horizontal, this);
    s->setRange(whole(min), whole(max));
    s->setToolTip(tip);
    auto* box = new QDoubleSpinBox(this);
    box->setDecimals(digits);
    box->setRange(min, max);
    box->setSingleStep(1 / k);
    box->setSuffix(suffix);
    box->setButtonSymbols(QAbstractSpinBox::NoButtons);
    box->setFixedWidth(62);
    m_defaults[key] = def;
    s->setValue(whole(m_saved.value(key).toDouble(def)));
    box->setValue(s->value() / k);
    m_values[key] = s->value() / k;
    row->addWidget(name);
    row->addWidget(s, 1);
    row->addWidget(box);
    place()->addLayout(row);
    connect(s, &QSlider::valueChanged, box, [box, k](int v) { box->setValue(v / k); });
    connect(box, qOverload<double>(&QDoubleSpinBox::valueChanged), s, [s, whole](double v) { s->setValue(whole(v)); });
    connect(s, &QSlider::valueChanged, this, [this, key, k](int v) {
        m_values[key] = v / k;
        touch(key);
    });
    m_setters[key] = [s, whole](const QJsonValue& to) { s->setValue(whole(to.toDouble())); };
}

void PreviewDialog::fineSlider(const QString& key, const QString& label, double min, double max, double def, const QString& suffix, const QString& tip)
{
    auto* row = new QHBoxLayout;
    auto* name = new QLabel(label, this);
    name->setFixedWidth(112);
    name->setToolTip(tip);
    auto* s = new QSlider(Qt::Horizontal, this);
    s->setRange(int(std::lround(min * 10)), int(std::lround(max * 10)));
    s->setPageStep(10);
    s->setToolTip(tip);
    auto* box = new QDoubleSpinBox(this);
    box->setDecimals(1);
    box->setRange(min, max);
    box->setSuffix(suffix);
    box->setButtonSymbols(QAbstractSpinBox::NoButtons);
    box->setFixedWidth(62);
    m_defaults[key] = def;
    const double v = std::clamp(m_saved.value(key).toDouble(def), min, max);
    s->setValue(int(std::lround(v * 10)));
    box->setValue(v);
    m_values[key] = box->value();
    row->addWidget(name);
    row->addWidget(s, 1);
    row->addWidget(box);
    place()->addLayout(row);
    connect(s, &QSlider::valueChanged, box, [box](int value) { box->setValue(value / 10.0); });
    connect(box, &QDoubleSpinBox::valueChanged, s, [this, key, s](double value) {
        s->setValue(int(std::lround(value * 10)));
        m_values[key] = value;
        touch(key);
    });
    m_setters[key] = [box](const QJsonValue& to) { box->setValue(to.toDouble()); };
}

void PreviewDialog::combo(const QString& key, const QString& label, const QStringList& names, const QStringList& data, const QString& tip)
{
    auto* row = new QHBoxLayout;
    auto* c = new QComboBox(this);
    for (int i = 0; i < names.size(); ++i)
        c->addItem(names[i], data.value(i));
    c->setToolTip(tip);
    c->setMinimumContentsLength(8);
    c->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    if (!label.isEmpty()) {
        auto* name = new QLabel(label, this);
        name->setFixedWidth(112);
        row->addWidget(name);
    }
    row->addWidget(c, 1);
    place()->addLayout(row);
    m_defaults[key] = data.value(0);
    if (const int at = c->findData(m_saved.value(key).toString()); at >= 0)
        c->setCurrentIndex(at);
    m_values[key] = c->currentData().toString();
    connect(c, &QComboBox::currentIndexChanged, this, [this, key, c] {
        m_values[key] = c->currentData().toString();
        touch(key);
    });
    m_setters[key] = [c](const QJsonValue& to) {
        if (const int at = c->findData(to.toString()); at >= 0)
            c->setCurrentIndex(at);
    };
}

void PreviewDialog::choice(const QString& key, const QString& label, const QStringList& names, int def, const QString& tip)
{
    auto* row = new QHBoxLayout;
    auto* c = new QComboBox(this);
    c->addItems(names);
    c->setToolTip(tip);
    c->setMinimumContentsLength(8);
    c->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    if (!label.isEmpty()) {
        auto* name = new QLabel(label, this);
        name->setFixedWidth(112);
        row->addWidget(name);
    }
    row->addWidget(c, 1);
    place()->addLayout(row);
    m_defaults[key] = def;
    c->setCurrentIndex(std::clamp(m_saved.value(key).toInt(def), 0, int(names.size()) - 1));
    m_values[key] = c->currentIndex();
    connect(c, &QComboBox::currentIndexChanged, this, [this, key](int i) {
        m_values[key] = i;
        touch(key);
    });
    m_setters[key] = [c](const QJsonValue& to) { c->setCurrentIndex(std::clamp(to.toInt(), 0, c->count() - 1)); };
}

void PreviewDialog::check(const QString& key, const QString& label, bool def, const QString& tip)
{
    auto* c = new QCheckBox(label, this);
    c->setToolTip(tip);
    place()->addWidget(c);
    m_defaults[key] = def;
    c->setChecked(m_saved.value(key).toBool(def));
    m_values[key] = c->isChecked();
    connect(c, &QCheckBox::toggled, this, [this, key](bool v) {
        m_values[key] = v;
        touch(key);
    });
    m_setters[key] = [c](const QJsonValue& to) { c->setChecked(to.toBool()); };
}

void PreviewDialog::color(const QString& key, const QString& label, const QColor& def, const QString& tip)
{
    auto* row = new QHBoxLayout;
    auto* name = new QLabel(label, this);
    name->setFixedWidth(112);
    auto* b = new QToolButton(this);
    b->setFixedSize(46, 22);
    b->setToolTip(tip.isEmpty() ? "Click to choose a color" : tip);
    row->addWidget(name);
    row->addWidget(b);
    row->addStretch();
    place()->addLayout(row);
    m_defaults[key] = def.name();
    const QColor start(m_saved.value(key).toString(def.name()));
    auto show = [this, key, b](const QColor& c) {
        m_values[key] = c.name();
        b->setStyleSheet(QString("/*color*/QToolButton { background: %1; border: 1px solid #6a6a6a; }").arg(c.name()));
    };
    show(start.isValid() ? start : def);
    connect(b, &QToolButton::clicked, this, [this, key, show, label] {
        const QColor c = ColorPickerDialog::getColor(QColor(m_values.value(key).toString()), this, label);
        if (!c.isValid())
            return;
        show(c);
        touch(key);
    });
    m_setters[key] = [this, key, show](const QJsonValue& to) {
        const QColor c(to.toString());
        if (!c.isValid() || c.name() == m_values.value(key).toString())
            return;
        show(c);
        touch(key);
    };
}

void PreviewDialog::line(const QString& key, const QString& label, const QString& def, const QString& hint)
{
    auto* row = new QHBoxLayout;
    if (!label.isEmpty()) {
        auto* name = new QLabel(label, this);
        name->setFixedWidth(112);
        row->addWidget(name);
    }
    auto* e = new QLineEdit(m_saved.value(key).toString(def), this);
    e->setPlaceholderText(hint);
    row->addWidget(e, 1);
    place()->addLayout(row);
    m_defaults[key] = def;
    m_values[key] = e->text();
    connect(e, &QLineEdit::textChanged, this, [this, key](const QString& t) {
        m_values[key] = t;
        touch(key);
    });
    m_setters[key] = [e](const QJsonValue& to) { e->setText(to.toString()); };
}

QPushButton* PreviewDialog::button(const QString& text, const QString& tip, const std::function<void()>& run)
{
    auto* b = new QPushButton(text, this);
    b->setToolTip(tip);
    b->setAutoDefault(false);
    place()->addWidget(b);
    connect(b, &QPushButton::clicked, this, run);
    return b;
}

void PreviewDialog::finish(const QString& okText, bool resettable)
{
    end();
    m_side->addStretch();
    auto* right = findChild<QVBoxLayout*>("right");
    auto* row = new QHBoxLayout;
    if (!m_before.isNull()) {
        auto* b = new QPushButton("Hold to Compare", this);
        b->setToolTip("Shows the picture as it was while you hold the button");
        b->setAutoDefault(false);
        connect(b, &QPushButton::pressed, this, [this] {
            m_comparing = true;
            m_canvas->setPicture(m_before);
        });
        connect(b, &QPushButton::released, this, [this] {
            m_comparing = false;
            if (!m_now.isNull())
                m_canvas->setPicture(m_now);
        });
        row->addWidget(b);
    }
    row->addStretch();
    if (resettable) {
        auto* b = new QPushButton("Reset", this);
        b->setAutoDefault(false);
        b->setToolTip("All settings as they were at first");
        connect(b, &QPushButton::clicked, this, [this] { setAll(m_defaults); });
        row->addWidget(b);
    }
    right->addLayout(row);
    auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_ok = box->button(QDialogButtonBox::Ok);
    m_ok->setText(okText);
    right->addWidget(box);
    connect(box, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(box, &QDialogButtonBox::rejected, this, &QDialog::reject);
    again(0);
}

void PreviewDialog::set(const QString& key, const QJsonValue& v)
{
    if (const auto it = m_setters.find(key); it != m_setters.end())
        it->second(v);
    else
        m_values[key] = v;
}

void PreviewDialog::setAll(const QJsonObject& o)
{
    m_setting = true;
    for (auto it = o.begin(); it != o.end(); ++it)
        if (m_setters.count(it.key()))
            set(it.key(), it.value());
    m_setting = false;
    touch({});
}

void PreviewDialog::again(int delay) { m_timer->start(delay); }

void PreviewDialog::showPicture(const QImage& img)
{
    m_now = img;
    m_canvas->setPicture(img);
}

void PreviewDialog::start()
{
    if (m_watch.isRunning()) {
        m_dirty = true;
        return;
    }
    m_dirty = false;
    emit aboutToRender();
    if (!render)
        return;
    m_watch.setFuture(QtConcurrent::run([run = render, v = m_values] { return run(v); }));
}

void PreviewDialog::waitForTest()
{
    QElapsedTimer t;
    t.start();
    do
        QApplication::processEvents(QEventLoop::AllEvents, 20);
    while (t.elapsed() < 30000 && (m_timer->isActive() || m_watch.isRunning() || m_dirty));
    QApplication::processEvents();
}

void PreviewDialog::done(int result)
{
    m_timer->stop();
    if (result == Accepted)
        keepSettings();
    QDialog::done(result);
}

void PreviewDialog::keepSettings()
{
    if (m_id.isEmpty())
        return;
    QJsonObject keep;
    for (const auto& s : m_setters)
        keep[s.first] = m_values.value(s.first);
    QSettings().setValue("dialogs/" + m_id, QJsonDocument(keep).toJson(QJsonDocument::Compact));
}
