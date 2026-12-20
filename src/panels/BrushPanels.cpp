#include "panels/BrushPanels.h"

#include "BrushLibrary.h"
#include "Patterns.h"
#include "ScrubField.h"
#include "ToolSettings.h"
#include "dialogs/SelectDialogs.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QRandomGenerator>
#include <QStackedWidget>
#include <QToolButton>
#include <QVBoxLayout>

#include <cmath>

namespace {
const char* kListStyle = "QListWidget { background: #262626; border: none; }"
                         "QListWidget::item { color: #cfcfcf; }"
                         "QListWidget::item:selected { background: #4a4a4a; }"
                         "QListWidget::indicator { width: 11px; height: 11px; }"
                         "QListWidget::indicator:unchecked { border: 1px solid #777; background: #2a2a2a; }";
}

// ------------------------------------------------------------------ brushes panel

BrushesPanel::BrushesPanel(ToolSettings* settings, QWidget* parent) : QWidget(parent), m_settings(settings)
{
    m_size = new ScrubField("Size:", 1, 5000, " px", true, this);
    m_size->setSliderMax(1000);
    m_list = new QListWidget(this);
    m_list->setViewMode(QListView::IconMode);
    m_list->setIconSize(QSize(40, 40));
    m_list->setGridSize(QSize(54, 62));
    m_list->setResizeMode(QListView::Adjust);
    m_list->setMovement(QListView::Static);
    m_list->setWordWrap(true);
    m_list->setStyleSheet(kListStyle);
    m_list->setContextMenuPolicy(Qt::CustomContextMenu);

    auto button = [this](const QString& icon, const QString& tip) {
        auto* b = new QToolButton(this);
        b->setIcon(QIcon(icon));
        b->setToolTip(tip);
        b->setAutoRaise(true);
        return b;
    };
    auto* import = button(":/icons/folder.svg", "Import brushes (.abr)");
    auto* create = button(":/icons/layer-new.svg", "Save the current brush as a preset");
    auto* del = button(":/icons/trash.svg", "Delete brush preset");

    auto* bottom = new QHBoxLayout;
    bottom->addStretch();
    bottom->addWidget(import);
    bottom->addWidget(create);
    bottom->addWidget(del);
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(6, 6, 6, 6);
    lay->addWidget(m_size);
    lay->addWidget(m_list, 1);
    lay->addLayout(bottom);

    connect(m_size, &ScrubField::valueChanged, this, [this](int v) {
        if (m_params) {
            m_params->size = v;
            emit brushChanged();
        }
    });
    connect(m_list, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) { apply(m_list->row(item)); });
    connect(import, &QToolButton::clicked, this, [this] {
        const QStringList files = QFileDialog::getOpenFileNames(this, "Import Brushes", {}, "Brushes (*.abr)");
        int total = 0;
        QStringList errors;
        for (const QString& f : files) {
            QString err;
            const int n = BrushLibrary::instance()->importAbr(f, &err);
            total += n;
            if (!n)
                errors << QFileInfo(f).fileName() + ": " + err;
        }
        if (!errors.isEmpty())
            QMessageBox::warning(this, "Import Brushes", errors.join("\n"));
        else if (total)
            m_list->scrollToBottom();
    });
    connect(create, &QToolButton::clicked, this, [this] {
        bool ok = false;
        const QString name = QInputDialog::getText(this, "New Brush Preset", "Name:", QLineEdit::Normal, "Brush", &ok);
        if (!ok)
            return;
        BrushPreset p;
        p.name = name;
        p.tip = m_settings->tip.sampled;
        p.size = m_params ? m_params->size : 30;
        p.hardness = m_params ? m_params->hardness : 100;
        p.angle = m_settings->tip.angle;
        p.roundness = m_settings->tip.roundness;
        p.spacing = m_settings->tip.spacing;
        BrushLibrary::instance()->add(p);
    });
    connect(del, &QToolButton::clicked, this, [this] {
        const int row = m_list->currentRow();
        if (row < 0)
            return;
        if (BrushLibrary::instance()->presets()[size_t(row)].builtIn) {
            QMessageBox::information(this, "Delete Brush", "Built-in brushes can't be deleted.");
            return;
        }
        BrushLibrary::instance()->remove(row);
    });
    connect(m_list, &QListWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        QListWidgetItem* item = m_list->itemAt(pos);
        if (!item)
            return;
        const int row = m_list->row(item);
        if (BrushLibrary::instance()->presets()[size_t(row)].builtIn)
            return;
        QMenu menu(this);
        menu.addAction("Rename Brush…", [this, row] {
            bool ok = false;
            const QString n = QInputDialog::getText(this, "Rename Brush", "Name:", QLineEdit::Normal,
                                                    BrushLibrary::instance()->presets()[size_t(row)].name, &ok);
            if (ok)
                BrushLibrary::instance()->rename(row, n);
        });
        menu.addAction("Delete Brush", [row] { BrushLibrary::instance()->remove(row); });
        menu.exec(m_list->viewport()->mapToGlobal(pos));
    });
    connect(BrushLibrary::instance(), &BrushLibrary::changed, this, &BrushesPanel::rebuild);
    rebuild();
}

void BrushesPanel::rebuild()
{
    m_list->clear();
    for (const BrushPreset& p : BrushLibrary::instance()->presets()) {
        auto* item = new QListWidgetItem(QIcon(QPixmap::fromImage(BrushLibrary::thumbnail(p, 40))),
                                         QString::number(p.size), m_list);
        item->setToolTip(p.name);
        item->setTextAlignment(Qt::AlignHCenter);
    }
}

void BrushesPanel::apply(int index)
{
    const auto& presets = BrushLibrary::instance()->presets();
    if (index < 0 || index >= int(presets.size()))
        return;
    const BrushPreset& p = presets[size_t(index)];
    m_settings->tip.sampled = p.tip;
    m_settings->tip.name = p.name;
    m_settings->tip.angle = p.angle;
    m_settings->tip.roundness = p.roundness;
    m_settings->tip.spacing = p.spacing;
    if (m_params) {
        m_params->size = p.size;
        m_params->hardness = p.hardness;
    }
    refresh();
    emit brushChanged();
}

void BrushesPanel::setTarget(BrushParams* params)
{
    m_params = params;
    refresh();
}

void BrushesPanel::refresh()
{
    m_size->setEnabled(m_params != nullptr);
    if (m_params)
        m_size->setValue(m_params->size);
}

// ------------------------------------------------------------------ brush settings panel

BrushSettingsPanel::BrushSettingsPanel(ToolSettings* settings, QWidget* parent) : QWidget(parent), m_settings(settings)
{
    m_sections = new QListWidget(this);
    m_sections->setFixedWidth(128);
    m_sections->setStyleSheet(kListStyle);
    m_pages = new QStackedWidget(this);
    m_preview = new QLabel(this);
    m_preview->setFixedHeight(70);
    m_preview->setMinimumWidth(200);
    m_preview->setStyleSheet("background: #1d1d1d; border: 1px solid #333;");
    m_preview->setAlignment(Qt::AlignCenter);

    BrushTip& tip = m_settings->tip;
    BrushDynamics& dyn = m_settings->dyn;

    // Brush Tip Shape
    QWidget* p = page("Brush Tip Shape");
    addSlider(p, "Size", 1, 5000, " px", [this]() -> int& { static int dummy = 30; return m_params ? m_params->size : dummy; });
    addSlider(p, "Hardness", 0, 100, "%", [this]() -> int& { static int dummy = 100; return m_params ? m_params->hardness : dummy; });
    addSlider(p, "Angle", -180, 180, "°", [&tip]() -> int& { return tip.angle; });
    addSlider(p, "Roundness", 1, 100, "%", [&tip]() -> int& { return tip.roundness; });
    addSlider(p, "Spacing", 1, 1000, "%", [&tip]() -> int& { return tip.spacing; });
    addCheck(p, "Flip X", [&tip]() -> bool& { return tip.flipX; });
    addCheck(p, "Flip Y", [&tip]() -> bool& { return tip.flipY; });
    {
        auto* roundBtn = new QToolButton(p);
        roundBtn->setText("Use Round Tip");
        roundBtn->setToolTip("Go back to a round tip (the Brushes panel has sampled tips)");
        connect(roundBtn, &QToolButton::clicked, this, [this] {
            m_settings->tip.sampled = QImage();
            changed();
        });
        p->layout()->addWidget(roundBtn);
    }

    p = page("Shape Dynamics");
    addSlider(p, "Size Jitter", 0, 100, "%", [&dyn]() -> int& { return dyn.sizeJitter; });
    addCombo(p, "Control", {"Off", "Pen Pressure", "Fade", "Pen Tilt", "Stylus Wheel"},
             [&dyn]() -> int& { return dyn.sizeControl; });
    addSlider(p, "Fade Steps", 1, 9999, "", [&dyn]() -> int& { return dyn.fadeSteps; });
    addSlider(p, "Minimum Diameter", 0, 100, "%", [&dyn]() -> int& { return dyn.minDiameter; });
    addSlider(p, "Angle Jitter", 0, 100, "%", [&dyn]() -> int& { return dyn.angleJitter; });
    addCombo(p, "Angle Control",
             {"Off", "Pen Pressure", "Fade", "Pen Tilt", "Rotation", "Initial Direction", "Direction"},
             [&dyn]() -> int& { return dyn.angleControl; });
    addSlider(p, "Roundness Jitter", 0, 100, "%", [&dyn]() -> int& { return dyn.roundnessJitter; });
    addCombo(p, "Roundness Control", {"Off", "Pen Pressure", "Fade", "Pen Tilt", "Stylus Wheel", "Rotation"},
             [&dyn]() -> int& { return dyn.roundnessControl; });
    addSlider(p, "Minimum Roundness", 1, 100, "%", [&dyn]() -> int& { return dyn.minRoundness; });

    p = page("Scattering");
    addSlider(p, "Scatter", 0, 1000, "%", [&dyn]() -> int& { return dyn.scatter; });
    addCheck(p, "Both Axes", [&dyn]() -> bool& { return dyn.bothAxes; });
    addSlider(p, "Count", 1, 16, "", [&dyn]() -> int& { return dyn.count; });
    addSlider(p, "Count Jitter", 0, 100, "%", [&dyn]() -> int& { return dyn.countJitter; });

    p = page("Texture");
    {
        QStringList names;
        for (const auto& pt : Patterns::all())
            names << pt.name;
        addCombo(p, "Pattern", names, [&dyn]() -> int& { return dyn.pattern; });
    }
    addCheck(p, "Invert", [&dyn]() -> bool& { return dyn.textureInvert; });
    addSlider(p, "Scale", 1, 1000, "%", [&dyn]() -> int& { return dyn.textureScale; });
    addSlider(p, "Depth", 0, 100, "%", [&dyn]() -> int& { return dyn.textureDepth; });

    p = page("Dual Brush");
    addSlider(p, "Size", 1, 200, "%", [&dyn]() -> int& { return dyn.dualSize; });
    addSlider(p, "Spacing", 1, 1000, "%", [&dyn]() -> int& { return dyn.dualSpacing; });
    addSlider(p, "Scatter", 0, 1000, "%", [&dyn]() -> int& { return dyn.dualScatter; });

    p = page("Color Dynamics");
    addSlider(p, "Foreground/Background Jitter", 0, 100, "%", [&dyn]() -> int& { return dyn.fgBgJitter; });
    addSlider(p, "Hue Jitter", 0, 100, "%", [&dyn]() -> int& { return dyn.hueJitter; });
    addSlider(p, "Saturation Jitter", 0, 100, "%", [&dyn]() -> int& { return dyn.satJitter; });
    addSlider(p, "Brightness Jitter", 0, 100, "%", [&dyn]() -> int& { return dyn.brightJitter; });
    addSlider(p, "Purity", -100, 100, "%", [&dyn]() -> int& { return dyn.purity; });

    p = page("Transfer");
    addSlider(p, "Opacity Jitter", 0, 100, "%", [&dyn]() -> int& { return dyn.opacityJitter; });
    addCombo(p, "Opacity Control", {"Off", "Pen Pressure", "Fade", "Pen Tilt", "Stylus Wheel"},
             [&dyn]() -> int& { return dyn.opacityControl; });
    addSlider(p, "Flow Jitter", 0, 100, "%", [&dyn]() -> int& { return dyn.flowJitter; });
    addCombo(p, "Flow Control", {"Off", "Pen Pressure", "Fade", "Pen Tilt", "Stylus Wheel"},
             [&dyn]() -> int& { return dyn.flowControl; });

    p = page("Noise");
    p->layout()->addWidget(new QLabel("Adds random grain to the soft edges of the brush.", p));
    p = page("Wet Edges");
    p->layout()->addWidget(new QLabel("Paint builds up along the edges of each dab, like watercolour.", p));
    p = page("Build-up");
    p->layout()->addWidget(new QLabel("Airbrush-style build-up while you hold the brush still.", p));
    p = page("Smoothing");
    addSlider(p, "Smoothing", 0, 100, "%", [&dyn]() -> int& { return dyn.smoothing; });

    // Section on/off checkboxes.
    bool* toggles[] = {nullptr, &dyn.shapeOn, &dyn.scatterOn, &dyn.textureOn, &dyn.dualOn, &dyn.colorOn,
                       &dyn.transferOn, &dyn.noise, &dyn.wetEdges, &dyn.buildup, &dyn.smoothingOn};
    for (int i = 0; i < m_sections->count(); ++i) {
        QListWidgetItem* item = m_sections->item(i);
        if (toggles[i]) {
            item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
            item->setCheckState(*toggles[i] ? Qt::Checked : Qt::Unchecked);
        }
    }
    connect(m_sections, &QListWidget::itemChanged, this, [this, toggles](QListWidgetItem* item) {
        const int i = m_sections->row(item);
        if (m_refreshing || i < 0 || !toggles[i])
            return;
        *toggles[i] = item->checkState() == Qt::Checked;
        changed();
    });
    m_refreshers.push_back([this, toggles] {
        for (int i = 0; i < m_sections->count(); ++i)
            if (toggles[i])
                m_sections->item(i)->setCheckState(*toggles[i] ? Qt::Checked : Qt::Unchecked);
    });
    connect(m_sections, &QListWidget::currentRowChanged, m_pages, &QStackedWidget::setCurrentIndex);
    m_sections->setCurrentRow(0);

    auto* top = new QHBoxLayout;
    top->addWidget(m_sections);
    top->addWidget(m_pages, 1);
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(6, 6, 6, 6);
    lay->addLayout(top, 1);
    lay->addWidget(m_preview);
    refresh();
}

QWidget* BrushSettingsPanel::page(const QString& title)
{
    new QListWidgetItem(title, m_sections);
    auto* w = new QWidget(m_pages);
    auto* lay = new QVBoxLayout(w);
    lay->setContentsMargins(4, 0, 0, 0);
    lay->setSpacing(4);
    lay->setAlignment(Qt::AlignTop);
    m_pages->addWidget(w);
    return w;
}

void BrushSettingsPanel::addSlider(QWidget* page, const QString& label, int min, int max, const QString& suffix,
                                   std::function<int&()> value)
{
    auto* row = new SliderRow(label, min, max, value(), suffix, page);
    page->layout()->addWidget(row);
    connect(row, &SliderRow::valueChanged, this, [this, value](int v) {
        if (m_refreshing)
            return;
        value() = v;
        changed();
    });
    m_refreshers.push_back([row, value] { QSignalBlocker b(row); row->setValue(value()); });
}

void BrushSettingsPanel::addCheck(QWidget* page, const QString& label, std::function<bool&()> value)
{
    auto* c = new QCheckBox(label, page);
    c->setChecked(value());
    page->layout()->addWidget(c);
    connect(c, &QCheckBox::toggled, this, [this, value](bool on) {
        if (m_refreshing)
            return;
        value() = on;
        changed();
    });
    m_refreshers.push_back([c, value] { QSignalBlocker b(c); c->setChecked(value()); });
}

void BrushSettingsPanel::addCombo(QWidget* page, const QString& label, const QStringList& items, std::function<int&()> value)
{
    auto* row = new QWidget(page);
    auto* lay = new QHBoxLayout(row);
    lay->setContentsMargins(0, 0, 0, 0);
    auto* l = new QLabel(label, row);
    l->setMinimumWidth(80);
    auto* c = new QComboBox(row);
    c->addItems(items);
    c->setCurrentIndex(value());
    lay->addWidget(l);
    lay->addWidget(c, 1);
    page->layout()->addWidget(row);
    connect(c, &QComboBox::currentIndexChanged, this, [this, value](int i) {
        if (m_refreshing)
            return;
        value() = i;
        changed();
    });
    m_refreshers.push_back([c, value] { QSignalBlocker b(c); c->setCurrentIndex(value()); });
}

void BrushSettingsPanel::setTarget(BrushParams* params)
{
    m_params = params;
    refresh();
}

void BrushSettingsPanel::refresh()
{
    m_refreshing = true;
    for (auto& f : m_refreshers)
        f();
    m_refreshing = false;
    updatePreview();
}

void BrushSettingsPanel::changed()
{
    updatePreview();
    emit brushChanged();
}

// A sample stroke drawn with the current tip and dynamics (an approximation of the real engine).
void BrushSettingsPanel::updatePreview()
{
    const int w = std::max(200, m_preview->width() - 2), h = 68;
    QImage img(w, h, QImage::Format_ARGB32_Premultiplied);
    img.fill(QColor(29, 29, 29));
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    const BrushTip& tip = m_settings->tip;
    const BrushDynamics& dyn = m_settings->dyn;
    const int size = m_params ? m_params->size : 30;
    const int hardness = m_params ? m_params->hardness : 100;
    const double base = std::clamp(size, 2, 40) / 2.0;
    QRandomGenerator rng(42);
    const double spacing = std::max(1.0, base * 2 * tip.spacing / 100.0);
    QImage tipImg;
    if (!tip.sampled.isNull()) {
        const QImage t = tip.sampled.scaled(64, 64, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        tipImg = QImage(t.size(), QImage::Format_ARGB32_Premultiplied);
        for (int y = 0; y < t.height(); ++y) {
            const uchar* s = t.constScanLine(y);
            QRgb* o = reinterpret_cast<QRgb*>(tipImg.scanLine(y));
            for (int x = 0; x < t.width(); ++x)
                o[x] = qRgba(s[x] * 225 / 255, s[x] * 225 / 255, s[x] * 225 / 255, s[x]);
        }
    }
    const int steps = int((w - 40) / spacing);
    for (int i = 0; i <= steps; ++i) {
        const double t = double(i) / std::max(1, steps);
        const double pressure = std::sin(t * 3.14159);
        QPointF c(20 + t * (w - 40), h / 2.0 + std::sin(t * 6.283) * (h / 2.0 - base - 4) * 0.6);
        double r = base;
        double angle = tip.angle, round = tip.roundness;
        if (dyn.shapeOn) {
            if (dyn.sizeControl == 1)
                r *= std::max(dyn.minDiameter / 100.0, pressure);
            else if (dyn.sizeControl == 2)
                r *= std::max(0.0, 1.0 - double(i) / std::max(1, dyn.fadeSteps));
            r *= 1.0 - dyn.sizeJitter / 100.0 * rng.generateDouble();
            angle += (rng.generateDouble() * 2 - 1) * dyn.angleJitter * 1.8;
            round = std::max(double(dyn.minRoundness), round * (1.0 - dyn.roundnessJitter / 100.0 * rng.generateDouble()));
        }
        int count = dyn.scatterOn ? std::max(1, dyn.count) : 1;
        for (int k = 0; k < count; ++k) {
            QPointF pc = c;
            if (dyn.scatterOn)
                pc += QPointF(dyn.bothAxes ? (rng.generateDouble() * 2 - 1) * dyn.scatter / 100.0 * base * 2 : 0,
                              (rng.generateDouble() * 2 - 1) * dyn.scatter / 100.0 * base * 2);
            double alpha = 0.9;
            if (dyn.transferOn)
                alpha *= 1.0 - (dyn.opacityJitter + dyn.flowJitter) / 200.0 * rng.generateDouble();
            QColor col(225, 225, 225);
            if (dyn.colorOn)
                col = QColor::fromHsvF(float(rng.generateDouble() * dyn.hueJitter / 100.0), 0.6f * dyn.hueJitter / 100.f,
                                       float(0.9 - dyn.brightJitter / 100.0 * rng.generateDouble() * 0.6));
            p.save();
            p.translate(pc);
            p.rotate(-angle);
            p.scale(1, round / 100.0);
            p.setOpacity(alpha);
            if (!tipImg.isNull()) {
                p.drawImage(QRectF(-r, -r, 2 * r, 2 * r), tipImg);
            } else {
                QRadialGradient g(QPointF(0, 0), r);
                g.setColorAt(0, col);
                g.setColorAt(std::clamp(hardness / 100.0, 0.0, 0.98), col);
                g.setColorAt(1, QColor(col.red(), col.green(), col.blue(), 0));
                p.setPen(Qt::NoPen);
                p.setBrush(g);
                p.drawEllipse(QPointF(0, 0), r, r);
            }
            p.restore();
        }
    }
    p.end();
    m_preview->setPixmap(QPixmap::fromImage(img));
}
