#include "dialogs/FilterDialog.h"

#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QSpinBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QDoubleSpinBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QRandomGenerator>
#include <QSlider>
#include <QTimer>
#include <QVBoxLayout>

#include <cmath>

namespace {
constexpr int kSliderSteps = 1000;

// Sliders for wide ranges (like 0.1 to 250 px) use a curve so small values are easy to pick.
bool curved(const Filters::Param& p) { return p.min >= 0 && p.max - p.min > 150; }
int toSlider(const Filters::Param& p, double v)
{
    double t = (v - p.min) / (p.max - p.min);
    t = std::clamp(t, 0.0, 1.0);
    if (curved(p))
        t = std::sqrt(t);
    return int(std::lround(t * kSliderSteps));
}
double fromSlider(const Filters::Param& p, int s)
{
    double t = s / double(kSliderSteps);
    if (curved(p))
        t = t * t;
    return p.min + t * (p.max - p.min);
}
} // namespace

FilterParamPanel::FilterParamPanel(const Filters::Def& def, const QJsonObject& start, QWidget* parent)
    : QWidget(parent)
    , m_def(def)
{
    m_params = Filters::defaults(def);
    for (auto it = start.begin(); it != start.end(); ++it)
        if (!it.key().startsWith('_'))
            m_params[it.key()] = it.value();
    auto* grid = new QGridLayout(this);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setColumnStretch(1, 1);
    grid->setHorizontalSpacing(10);
    int row = 0;
    for (const Filters::Param& p : def.params) {
        if (def.id == "custom" && p.key.startsWith('k') && p.key.size() <= 3) {
            // Custom: a 5 x 5 grid of small number boxes, like the familiar dialog.
            const int i = p.key.mid(1).toInt();
            if (i == 0) {
                auto* box = new QWidget(this);
                m_kernelGrid = new QGridLayout(box);
                m_kernelGrid->setContentsMargins(0, 0, 0, 0);
                m_kernelGrid->setSpacing(3);
                grid->addWidget(box, row++, 0, 1, 3, Qt::AlignHCenter);
            }
            auto* spin = new QSpinBox(this);
            spin->setRange(-999, 999);
            spin->setButtonSymbols(QAbstractSpinBox::NoButtons);
            spin->setFixedWidth(46);
            spin->setAlignment(Qt::AlignCenter);
            const QString key = p.key;
            auto sync = [this, spin, key, p] {
                const QSignalBlocker b(spin);
                spin->setValue(int(m_params.value(key).toDouble(p.def)));
            };
            sync();
            m_resetters.push_back(sync);
            connect(spin, &QSpinBox::valueChanged, this, [this, key](int v) { set(key, v); });
            m_kernelGrid->addWidget(spin, i / 5, i % 5);
            continue;
        }
        buildRow(grid, row++, p);
    }
    if (def.params.empty())
        grid->addWidget(new QLabel("This filter has no settings.", this), 0, 0, 1, 3);
    if (def.usesColors)
        grid->addWidget(new QLabel("<small>Uses the foreground and background colors.</small>", this), row++, 0, 1, 3);
}

void FilterParamPanel::reset()
{
    m_params = Filters::defaults(m_def);
    for (auto& r : m_resetters)
        r();
    emit changed();
}

void FilterParamPanel::set(const QString& key, const QJsonValue& v)
{
    if (m_params.value(key) == v)
        return;
    m_params[key] = v;
    emit changed();
}

FilterDialog::FilterDialog(const Filters::Def& def, const QJsonObject& start, QWidget* parent)
    : QDialog(parent)
{
    setWindowTitle(QString(def.name).remove("…"));
    m_timer = new QTimer(this);
    m_timer->setSingleShot(true);
    m_timer->setInterval(120);
    connect(m_timer, &QTimer::timeout, this, &FilterDialog::changed);
    m_panel = new FilterParamPanel(def, start, this);
    connect(m_panel, &FilterParamPanel::changed, m_timer, qOverload<>(&QTimer::start));

    m_preview = new QCheckBox("Preview", this);
    m_preview->setChecked(true);
    connect(m_preview, &QCheckBox::toggled, this, [this] { m_timer->start(); });
    auto* reset = new QPushButton("Reset", this);
    connect(reset, &QPushButton::clicked, m_panel, &FilterParamPanel::reset);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto* bottom = new QHBoxLayout;
    bottom->addWidget(m_preview);
    bottom->addWidget(reset);
    bottom->addStretch();
    bottom->addWidget(buttons);

    m_state = new QLabel(this);
    m_state->setWordWrap(true);
    m_state->setTextFormat(Qt::PlainText);
    m_state->hide();
    auto* lay = new QVBoxLayout(this);
    lay->addWidget(m_panel);
    lay->addWidget(m_state);
    lay->addSpacing(8);
    lay->addLayout(bottom);
    setMinimumWidth(420);
}

void FilterDialog::setBusy(bool on)
{
    m_state->setStyleSheet("color: #9a9a9a;");
    m_state->setText(on ? QString("Working on the preview…") : QString());
    m_state->setVisible(on);
}

void FilterDialog::setProblem(const QString& text)
{
    m_state->setStyleSheet("color: #ffb36b;");
    m_state->setText(text);
    m_state->setVisible(!text.isEmpty());
}

bool FilterDialog::previewOn() const { return m_preview->isChecked(); }

void FilterParamPanel::buildRow(QGridLayout* grid, int row, const Filters::Param& p)
{
    const QString key = p.key;
    switch (p.type) {
    case Filters::Param::Choice: {
        grid->addWidget(new QLabel(p.label + ":", this), row, 0);
        auto* combo = new QComboBox(this);
        combo->addItems(p.choices);
        combo->setCurrentIndex(int(m_params.value(key).toDouble()));
        connect(combo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this, key](int i) { set(key, i); });
        m_resetters.push_back([this, combo, key] {
            const QSignalBlocker b(combo);
            combo->setCurrentIndex(int(m_params.value(key).toDouble()));
        });
        grid->addWidget(combo, row, 1, 1, 2);
        break;
    }
    case Filters::Param::Bool: {
        auto* box = new QCheckBox(p.label, this);
        box->setChecked(m_params.value(key).toBool());
        connect(box, &QCheckBox::toggled, this, [this, key](bool on) { set(key, on); });
        m_resetters.push_back([this, box, key] {
            const QSignalBlocker b(box);
            box->setChecked(m_params.value(key).toBool());
        });
        grid->addWidget(box, row, 1, 1, 2);
        break;
    }
    case Filters::Param::Color: {
        grid->addWidget(new QLabel(p.label + ":", this), row, 0);
        auto* btn = new QPushButton(this);
        btn->setFixedSize(56, 22);
        auto paint = [this, btn, key] {
            btn->setStyleSheet(QString("/*color*/QPushButton { background: %1; border: 1px solid #777; }")
                                   .arg(QColor(m_params.value(key).toString()).name()));
        };
        paint();
        m_resetters.push_back(paint);
        connect(btn, &QPushButton::clicked, this, [this, key, paint] {
            const QColor c = QColorDialog::getColor(QColor(m_params.value(key).toString()), this, "Choose a color");
            if (!c.isValid())
                return;
            set(key, c.name());
            paint();
        });
        grid->addWidget(btn, row, 1, Qt::AlignLeft);
        break;
    }
    case Filters::Param::Text: {
        auto* label = new QLabel(p.label + ":", this);
        grid->addWidget(label, row, 0, p.lines ? Qt::AlignTop : Qt::Alignment());
        if (p.lines) {
            auto* edit = new QPlainTextEdit(m_params.value(key).toString(), this);
            edit->setFixedHeight(84);
            edit->setTabChangesFocus(true);
            connect(edit, &QPlainTextEdit::textChanged, this, [this, key, edit] { set(key, edit->toPlainText()); });
            m_resetters.push_back([this, edit, key] {
                const QSignalBlocker b(edit);
                edit->setPlainText(m_params.value(key).toString());
            });
            grid->addWidget(edit, row, 1, 1, 2);
            break;
        }
        auto* edit = new QLineEdit(m_params.value(key).toString(), this);
        connect(edit, &QLineEdit::textChanged, this, [this, key](const QString& t) { set(key, t); });
        m_resetters.push_back([this, edit, key] {
            const QSignalBlocker b(edit);
            edit->setText(m_params.value(key).toString());
        });
        grid->addWidget(edit, row, 1, 1, 2);
        break;
    }
    case Filters::Param::File:
    case Filters::Param::Folder: {
        grid->addWidget(new QLabel(p.label + ":", this), row, 0);
        auto* edit = new QLineEdit(QDir::toNativeSeparators(m_params.value(key).toString()), this);
        connect(edit, &QLineEdit::textChanged, this, [this, key](const QString& t) { set(key, QDir::fromNativeSeparators(t.trimmed())); });
        m_resetters.push_back([this, edit, key] {
            const QSignalBlocker b(edit);
            edit->setText(QDir::toNativeSeparators(m_params.value(key).toString()));
        });
        auto* choose = new QPushButton("Choose…", this);
        connect(choose, &QPushButton::clicked, this, [this, edit, p] {
            const QString types = p.fileTypes.isEmpty() ? QString("All files (*)") : p.label + " (" + p.fileTypes + ");;All files (*)";
            const QString f = p.type == Filters::Param::Folder ? QFileDialog::getExistingDirectory(this, p.label, edit->text())
                              : p.save                         ? QFileDialog::getSaveFileName(this, p.label, edit->text(), types)
                                                               : QFileDialog::getOpenFileName(this, p.label, edit->text(), types);
            if (!f.isEmpty())
                edit->setText(QDir::toNativeSeparators(f));
        });
        grid->addWidget(edit, row, 1);
        grid->addWidget(choose, row, 2);
        break;
    }
    case Filters::Param::Seed: {
        auto* btn = new QPushButton(p.label, this);
        btn->setToolTip("Try a different random pattern");
        connect(btn, &QPushButton::clicked, this, [this, key] {
            set(key, double(QRandomGenerator::global()->bounded(1, 1000000000)));
        });
        grid->addWidget(btn, row, 1, Qt::AlignLeft);
        break;
    }
    default: {
        grid->addWidget(new QLabel(p.label + ":", this), row, 0);
        auto* slider = new QSlider(Qt::Horizontal, this);
        slider->setRange(0, kSliderSteps);
        auto* spin = new QDoubleSpinBox(this);
        spin->setDecimals(p.decimals);
        spin->setRange(p.min, p.max);
        spin->setSuffix(p.suffix);
        spin->setSingleStep(p.decimals ? 0.1 : 1);
        spin->setKeyboardTracking(false);
        spin->setMinimumWidth(110);
        auto sync = [this, slider, spin, p, key] {
            const QSignalBlocker a(slider), b(spin);
            const double v = m_params.value(key).toDouble(p.def);
            spin->setValue(v);
            slider->setValue(toSlider(p, v));
        };
        sync();
        m_resetters.push_back(sync);
        connect(slider, &QSlider::valueChanged, this, [this, spin, p, key](int s) {
            double v = fromSlider(p, s);
            const double f = std::pow(10.0, p.decimals);
            v = std::round(v * f) / f;
            const QSignalBlocker b(spin);
            spin->setValue(v);
            set(key, v);
        });
        connect(spin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this, slider, p, key](double v) {
            const QSignalBlocker b(slider);
            slider->setValue(toSlider(p, v));
            set(key, v);
        });
        grid->addWidget(slider, row, 1);
        grid->addWidget(spin, row, 2);
        break;
    }
    }
}
