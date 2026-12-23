#include "panels/BrushPanels.h"
#include "looks/Icons.h"
#include "looks/Look.h"
#include "looks/LookWidgets.h"
#include "UiStyle.h"

#include "BrushLibrary.h"
#include "Patterns.h"
#include "ScrubField.h"
#include "Theme.h"
#include "ToolSettings.h"
#include "dialogs/SelectDialogs.h"
#include "panels/BrushList.h"

#include <QCheckBox>
#include <QComboBox>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QScrollArea>
#include <QStackedWidget>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace {
const char* kListStyle = "QListWidget { background: #262626; border: none; }"
                         "QListWidget::item { color: #cfcfcf; }"
                         "QListWidget::item:selected { background: #4a4a4a; }";
}

// ------------------------------------------------------------------ brushes panel

BrushesPanel::BrushesPanel(ToolSettings* settings, QWidget* parent) : QWidget(parent), m_settings(settings)
{
    auto* all = new QVBoxLayout(this);
    all->setContentsMargins(0, 0, 0, 0);
    m_standard = new QWidget(this);
    all->addWidget(m_standard);
    m_size = new ScrubField("Size:", 1, 5000, " px", true, this);
    m_size->setSliderMax(1000);
    m_list = new BrushList(this);

    auto button = [this](const QString& icon, const QString& tip) {
        auto* b = new QToolButton(this);
        b->setIcon(Icons::get(icon));
        b->setToolTip(tip);
        b->setAutoRaise(true);
        return b;
    };
    auto* import = button(":/icons/folder.svg", "Import brushes (.abr), also straight from Photoshop");
    auto* create = button(":/icons/layer-new.svg", "Save the current brush as a preset");
    auto* del = button(":/icons/trash.svg", "Delete the brush or folder");

    auto* bottom = new QHBoxLayout;
    bottom->addStretch();
    bottom->addWidget(import);
    bottom->addWidget(create);
    bottom->addWidget(del);
    auto* lay = new QVBoxLayout(m_standard);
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
    connect(m_list, &BrushList::chosen, this, &BrushesPanel::apply);
    connect(import, &QToolButton::clicked, this, &BrushesPanel::importRequested);
    connect(create, &QToolButton::clicked, this, &BrushesPanel::newPreset);
    connect(del, &QToolButton::clicked, this, &BrushesPanel::removeCurrent);
    connect(m_list, &BrushList::menuRequested, this, [this](const QPoint& global) {
        QMenu menu(this);
        fillPanelMenu(&menu);
        menu.exec(global);
    });
    connect(Look::notifier(), &Look::Notifier::changed, this, &BrushesPanel::applyLook);
    applyLook();
}

int BrushesPanel::chosenPreset() const { return m_standard->isHidden() ? m_tiles->current() : m_list->current(); }

QString BrushesPanel::chosenGroup() const
{
    if (!m_standard->isHidden())
        return m_list->currentGroup();
    const int i = m_tiles->current();
    const auto& all = BrushLibrary::instance()->presets();
    return i >= 0 && i < int(all.size()) ? all[size_t(i)].group : m_tag->currentIndex() > 0 ? m_tag->currentText() : QString();
}

void BrushesPanel::showTiles()
{
    const bool krita = Look::style() == UiStyle::Krita;
    const bool all = m_tag->currentIndex() <= 0 || (krita && !m_find->text().isEmpty() && !m_inTag->isChecked());
    m_tiles->setFilter(all ? QString() : m_tag->currentText(), m_find->text());
}

void BrushesPanel::applyLook()
{
    const bool krita = Look::style() == UiStyle::Krita, gimp = Look::style() == UiStyle::Gimp;
    m_standard->setVisible(!krita && !gimp);
    if (m_wall)
        m_wall->setVisible(krita || gimp);
    if (!krita && !gimp)
        return;
    if (!m_wall) {
        m_wall = new QWidget(this);
        layout()->addWidget(m_wall);
        auto row = [this] {
            auto* w = new QWidget(m_wall);
            auto* l = new QHBoxLayout(w);
            l->setContentsMargins(0, 0, 0, 0);
            l->setSpacing(4);
            return w;
        };
        auto button = [](QWidget* in, const QString& icon, const QString& tip) {
            auto* b = new QToolButton(in);
            b->setIcon(Icons::get(":/looks/common/" + icon + ".svg"));
            b->setIconSize(QSize(17, 17));
            b->setAutoRaise(true);
            b->setFocusPolicy(Qt::NoFocus);
            b->setToolTip(tip);
            in->layout()->addWidget(b);
            return b;
        };
        auto menuAt = [this](QToolButton* b) {
            connect(b, &QToolButton::clicked, this, [this, b] {
                QMenu menu(this);
                fillPanelMenu(&menu);
                menu.exec(b->mapToGlobal(QPoint(0, b->height())));
            });
        };
        m_tag = new QComboBox(m_wall);
        m_tag->setFocusPolicy(Qt::NoFocus);
        m_tag->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        m_find = new QLineEdit(m_wall);
        m_find->setClearButtonEnabled(true);
        m_tiles = new BrushTiles(m_wall);
        m_kritaTop = row();
        auto* tag = button(m_kritaTop, "bookmark", "Folders of brushes");
        tag->setText("Tag");
        tag->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        menuAt(tag);
        auto* lines = button(m_kritaTop, "lines", "Brush presets menu");
        menuAt(lines);
        m_inTag = new QCheckBox("Filter in Tag", m_wall);
        m_inTag->setChecked(true);
        m_kritaFoot = row();
        m_kritaFoot->layout()->addWidget(m_inTag);
        m_tileName = new QLabel(m_wall);
        m_tileName->setStyleSheet("font-style: italic;");
        m_tileName->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        m_spacing = new ScrubField("Spacing", 1, 1000, "", true, m_wall);
        m_spacing->setSliderMax(200);
        m_spacing->setBarWidth(-1);
        connect(m_spacing, &ScrubField::valueChanged, this, [this](int v) {
            m_settings->tip.spacing = v;
            emit brushChanged();
        });
        m_gimpFoot = row();
        auto stretch = [this] { static_cast<QHBoxLayout*>(m_gimpFoot->layout())->addStretch(); };
        connect(button(m_gimpFoot, "edit", "Edit the brush (Brush Settings)"), &QToolButton::clicked, this, &BrushesPanel::settingsRequested);
        stretch();
        connect(button(m_gimpFoot, "new-layer", "New brush preset from the current brush"), &QToolButton::clicked, this, &BrushesPanel::newPreset);
        stretch();
        connect(button(m_gimpFoot, "open", "Import brushes (.abr)"), &QToolButton::clicked, this, &BrushesPanel::importRequested);
        stretch();
        connect(button(m_gimpFoot, "delete", "Delete the brush"), &QToolButton::clicked, this, &BrushesPanel::removeCurrent);
        stretch();
        connect(button(m_gimpFoot, "reload", "Draw the pictures anew"), &QToolButton::clicked, m_tiles, &BrushTiles::reload);
        stretch();
        menuAt(button(m_gimpFoot, "lines", "Brushes menu"));

        connect(m_tiles, &BrushTiles::chosen, this, &BrushesPanel::apply);
        connect(m_tiles, &BrushTiles::hovered, this, [this](int i) {
            if (i < 0)
                i = m_tiles->current();
            const auto& all = BrushLibrary::instance()->presets();
            m_tileName->setText(i < 0 || i >= int(all.size()) ? QString("(None)") : QString("%1 (%2 px)").arg(all[size_t(i)].name).arg(all[size_t(i)].size));
        });
        connect(m_tiles, &BrushTiles::menuRequested, this, [this](const QPoint& at) {
            QMenu menu(this);
            fillPanelMenu(&menu);
            menu.exec(at);
        });
        connect(m_find, &QLineEdit::textChanged, this, [this] { showTiles(); });
        connect(m_tag, &QComboBox::currentIndexChanged, this, [this] { showTiles(); });
        connect(m_inTag, &QCheckBox::toggled, this, [this] { showTiles(); });
        auto groups = [this] {
            const QString now = m_tag->currentText();
            QSignalBlocker b(m_tag);
            m_tag->clear();
            m_tag->addItem("All");
            m_tag->addItems(BrushLibrary::instance()->groups());
            m_tag->setCurrentIndex(std::max(0, m_tag->findText(now)));
        };
        groups();
        connect(BrushLibrary::instance(), &BrushLibrary::changed, this, groups);
    }
    delete m_wall->layout();
    auto* lay = new QVBoxLayout(m_wall);
    lay->setSpacing(3);
    m_kritaTop->setVisible(krita);
    m_kritaFoot->setVisible(krita);
    m_tileName->setVisible(gimp);
    m_spacing->setVisible(gimp);
    m_gimpFoot->setVisible(gimp);
    m_find->setPlaceholderText(krita ? "Search" : "filter");
    m_tiles->setLook(krita ? 4 : 7, gimp);
    if (krita) {
        lay->setContentsMargins(1, 1, 1, 1);
        static_cast<QHBoxLayout*>(m_kritaTop->layout())->insertWidget(0, m_tag, 1);
        static_cast<QHBoxLayout*>(m_kritaFoot->layout())->insertWidget(0, m_find, 1);
        lay->addWidget(m_kritaTop);
        lay->addWidget(m_tiles, 1);
        lay->addWidget(m_kritaFoot);
    } else {
        lay->setContentsMargins(3, 4, 2, 3);
        lay->addWidget(m_find);
        lay->addWidget(m_tileName);
        lay->addWidget(m_tiles, 1);
        lay->addWidget(m_tag);
        lay->addWidget(m_spacing);
        lay->addWidget(m_gimpFoot);
        emit m_tiles->hovered(-1);
    }
    m_tag->show();
    m_find->show();
    showTiles();
    refresh();
}

void BrushesPanel::newPreset()
{
    bool ok = false;
    const QString suggested = m_settings->tip.name.isEmpty() ? QString("Brush") : m_settings->tip.name;
    const QString name = QInputDialog::getText(this, "New Brush Preset", "Name:", QLineEdit::Normal, suggested, &ok);
    if (!ok || name.trimmed().isEmpty())
        return;
    BrushPreset p = BrushLibrary::capture(name.trimmed(), *m_settings, m_params);
    // Next to the brush that is selected, when that is one of the user's folders.
    const QString group = chosenGroup();
    const auto& all = BrushLibrary::instance()->presets();
    if (std::any_of(all.begin(), all.end(), [&](const BrushPreset& o) { return !o.builtIn && o.group == group; }))
        p.group = group;
    BrushLibrary::instance()->add(p);
    m_list->showGroup(p.group.isEmpty() ? "My Brushes" : p.group);
}

void BrushesPanel::removeCurrent()
{
    BrushLibrary* lib = BrushLibrary::instance();
    const int i = chosenPreset();
    const QString group = chosenGroup();
    if (i < 0 && group.isEmpty())
        return;
    const auto& all = lib->presets();
    if (i >= 0) {
        if (all[size_t(i)].builtIn)
            QMessageBox::information(this, "Delete Brush", "Built-in brushes can't be deleted.");
        else
            lib->remove(i);
        return;
    }
    const auto n = std::count_if(all.begin(), all.end(), [&](const BrushPreset& p) { return !p.builtIn && p.group == group; });
    if (!n)
        QMessageBox::information(this, "Delete Folder", "The built-in brushes can't be deleted.");
    else if (QMessageBox::question(this, "Delete Folder", QString("Delete the folder “%1” with its %2 brush%3?").arg(group).arg(n)
                                                             .arg(n == 1 ? "" : "es")) == QMessageBox::Yes)
        lib->removeGroup(group);
}

void BrushesPanel::fillPanelMenu(QMenu* menu)
{
    BrushLibrary* lib = BrushLibrary::instance();
    const int i = chosenPreset();
    const QString group = chosenGroup();
    const bool own = i >= 0 && !lib->presets()[size_t(i)].builtIn;
    menu->addAction("New Brush Preset…", this, &BrushesPanel::newPreset);
    menu->addAction("Import Brushes…", this, &BrushesPanel::importRequested);
    menu->addSeparator();
    if (i >= 0) {
        menu->addAction("Rename Brush…", this, [this, lib, i] {
            bool ok = false;
            const QString n = QInputDialog::getText(this, "Rename Brush", "Name:", QLineEdit::Normal, lib->presets()[size_t(i)].name, &ok).trimmed();
            if (ok && !n.isEmpty())
                lib->rename(i, n);
        })->setEnabled(own);
        QMenu* to = menu->addMenu("Move to Folder");
        to->setEnabled(own);
        QStringList folders;
        for (const BrushPreset& p : lib->presets())
            if (!p.builtIn && !folders.contains(p.group))
                folders << p.group;
        for (const QString& f : folders)
            to->addAction(QString(f).replace("&", "&&"), this, [lib, i, f] { lib->setGroup(i, f); })->setEnabled(f != group);
        to->addSeparator();
        to->addAction("New Folder…", this, [this, lib, i] {
            const QString n = QInputDialog::getText(this, "New Folder", "Name:").trimmed();
            if (!n.isEmpty())
                lib->setGroup(i, n);
        });
        menu->addAction("Delete Brush", this, &BrushesPanel::removeCurrent)->setEnabled(own);
        menu->addSeparator();
    } else if (!group.isEmpty()) {
        const auto& all = lib->presets();
        const bool any = std::any_of(all.begin(), all.end(), [&](const BrushPreset& p) { return !p.builtIn && p.group == group; });
        menu->addAction("Rename Folder…", this, [this, lib, group] {
            bool ok = false;
            const QString n = QInputDialog::getText(this, "Rename Folder", "Name:", QLineEdit::Normal, group, &ok).trimmed();
            if (ok && !n.isEmpty())
                lib->renameGroup(group, n);
        })->setEnabled(any);
        menu->addAction("Delete Folder…", this, &BrushesPanel::removeCurrent)->setEnabled(any);
        menu->addSeparator();
    }
    m_list->fillViewMenu(menu);
}

void BrushesPanel::apply(int index)
{
    const auto& presets = BrushLibrary::instance()->presets();
    if (index < 0 || index >= int(presets.size()))
        return;
    BrushLibrary::apply(presets[size_t(index)], *m_settings, m_params);
    refresh();
    emit brushChanged();
}

void BrushesPanel::reapply() { apply(chosenPreset()); }

void BrushesPanel::setTarget(BrushParams* params)
{
    m_params = params;
    refresh();
}

void BrushesPanel::refresh()
{
    m_size->setEnabled(m_params != nullptr);
    if (m_spacing)
        m_spacing->setValue(m_settings->tip.spacing);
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

    const QStringList controls{"Off", "Pen Pressure", "Fade", "Pen Tilt", "Stylus Wheel"};
    const QStringList modes{"Multiply", "Subtract", "Darken", "Overlay", "Color Dodge", "Color Burn", "Linear Burn", "Hard Mix",
                            "Linear Height", "Height"}; // TipMix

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
    addCheck(p, "Flip X Jitter", [&dyn]() -> bool& { return dyn.flipXJitter; });
    addCheck(p, "Flip Y Jitter", [&dyn]() -> bool& { return dyn.flipYJitter; });

    p = page("Scattering");
    addSlider(p, "Scatter", 0, 1000, "%", [&dyn]() -> int& { return dyn.scatter; });
    addCheck(p, "Both Axes", [&dyn]() -> bool& { return dyn.bothAxes; });
    addCombo(p, "Control", controls, [&dyn]() -> int& { return dyn.scatterControl; });
    addSlider(p, "Count", 1, 16, "", [&dyn]() -> int& { return dyn.count; });
    addSlider(p, "Count Jitter", 0, 100, "%", [&dyn]() -> int& { return dyn.countJitter; });
    addCombo(p, "Count Control", controls, [&dyn]() -> int& { return dyn.countControl; });

    p = page("Texture");
    m_patterns = addCombo(p, "Pattern", {}, [&dyn]() -> int& { return dyn.pattern; });
    m_patterns->setIconSize(QSize(24, 24));
    refillPatterns();
    addCheck(p, "Invert", [&dyn]() -> bool& { return dyn.textureInvert; });
    addSlider(p, "Scale", 1, 1000, "%", [&dyn]() -> int& { return dyn.textureScale; });
    addSlider(p, "Brightness", -150, 150, "", [&dyn]() -> int& { return dyn.textureBrightness; });
    addSlider(p, "Contrast", -50, 100, "", [&dyn]() -> int& { return dyn.textureContrast; });
    addCheck(p, "Texture Each Tip", [&dyn]() -> bool& { return dyn.textureEachTip; });
    addCombo(p, "Mode", modes, [&dyn]() -> int& { return dyn.textureMode; });
    addSlider(p, "Depth", 0, 100, "%", [&dyn]() -> int& { return dyn.textureDepth; });
    addSlider(p, "Minimum Depth", 0, 100, "%", [&dyn]() -> int& { return dyn.textureMinDepth; });
    addSlider(p, "Depth Jitter", 0, 100, "%", [&dyn]() -> int& { return dyn.textureDepthJitter; });
    addCombo(p, "Control", controls, [&dyn]() -> int& { return dyn.textureDepthControl; });

    p = page("Dual Brush");
    addCombo(p, "Mode", modes, [&dyn]() -> int& { return dyn.dualMode; });
    {
        auto* pick = new QToolButton(p);
        pick->setText("Second Tip…");
        pick->setToolTip("Choose the tip that breaks up the first one");
        pick->setPopupMode(QToolButton::InstantPopup);
        connect(pick, &QToolButton::clicked, this, [this, pick] {
            auto* popup = new QFrame(pick, Qt::Popup);
            popup->setAttribute(Qt::WA_DeleteOnClose);
            popup->setStyleSheet("QFrame { background: #2b2b2b; }");
            auto* l = new QVBoxLayout(popup);
            l->setContentsMargins(6, 6, 6, 6);
            auto* list = new BrushList(popup);
            l->addWidget(list);
            popup->resize(280, 360);
            connect(list, &BrushList::chosen, this, [this, popup](int i) {
                const BrushPreset& b = BrushLibrary::instance()->presets()[size_t(i)];
                BrushDynamics& d = m_settings->dyn;
                d.dualTip = BrushLibrary::tip(b);
                d.dualHardness = b.hardness;
                d.dualAngle = b.angle;
                d.dualRoundness = b.roundness;
                d.dualSpacing = b.spacing;
                d.dualSize = std::clamp(b.size * 100 / std::max(1, m_params ? m_params->size : 30), 1, 1000);
                d.dualOn = true;
                popup->close();
                refresh();
                emit brushChanged();
            });
            popup->move(pick->mapToGlobal(QPoint(0, pick->height())));
            popup->show();
        });
        p->layout()->addWidget(pick);
    }
    addSlider(p, "Size", 1, 1000, "%", [&dyn]() -> int& { return dyn.dualSize; });
    addSlider(p, "Spacing", 1, 1000, "%", [&dyn]() -> int& { return dyn.dualSpacing; });
    addSlider(p, "Scatter", 0, 1000, "%", [&dyn]() -> int& { return dyn.dualScatter; });
    addCheck(p, "Both Axes", [&dyn]() -> bool& { return dyn.dualBothAxes; });
    addSlider(p, "Count", 1, 16, "", [&dyn]() -> int& { return dyn.dualCount; });

    p = page("Color Dynamics");
    addCheck(p, "Apply Per Tip", [&dyn]() -> bool& { return dyn.colorPerTip; });
    addSlider(p, "Foreground/Background Jitter", 0, 100, "%", [&dyn]() -> int& { return dyn.fgBgJitter; });
    addCombo(p, "Control", controls, [&dyn]() -> int& { return dyn.fgBgControl; });
    addSlider(p, "Hue Jitter", 0, 100, "%", [&dyn]() -> int& { return dyn.hueJitter; });
    addSlider(p, "Saturation Jitter", 0, 100, "%", [&dyn]() -> int& { return dyn.satJitter; });
    addSlider(p, "Brightness Jitter", 0, 100, "%", [&dyn]() -> int& { return dyn.brightJitter; });
    addSlider(p, "Purity", -100, 100, "%", [&dyn]() -> int& { return dyn.purity; });

    p = page("Transfer");
    addSlider(p, "Opacity Jitter", 0, 100, "%", [&dyn]() -> int& { return dyn.opacityJitter; });
    addCombo(p, "Opacity Control", {"Off", "Pen Pressure", "Fade", "Pen Tilt", "Stylus Wheel"},
             [&dyn]() -> int& { return dyn.opacityControl; });
    addSlider(p, "Minimum Opacity", 0, 100, "%", [&dyn]() -> int& { return dyn.minOpacity; });
    addSlider(p, "Flow Jitter", 0, 100, "%", [&dyn]() -> int& { return dyn.flowJitter; });
    addCombo(p, "Flow Control", {"Off", "Pen Pressure", "Fade", "Pen Tilt", "Stylus Wheel"},
             [&dyn]() -> int& { return dyn.flowControl; });
    addSlider(p, "Minimum Flow", 0, 100, "%", [&dyn]() -> int& { return dyn.minFlow; });

    p = page("Noise");
    p->layout()->addWidget(new QLabel("Adds random grain to the soft edges of the brush.", p));
    p = page("Wet Edges");
    p->layout()->addWidget(new QLabel("Paint builds up along the edges of each dab, like watercolor.", p));
    p = page("Build-up");
    p->layout()->addWidget(new QLabel("Airbrush-style build-up while you hold the brush still.", p));
    p = page("Smoothing");
    addSlider(p, "Smoothing", 0, 100, "%", [&dyn]() -> int& { return dyn.smoothing; });

    p = page("Oil and Watercolor");
    addCombo(p, "Paint", {"Plain", "Oil", "Watercolor"}, [&dyn]() -> int& { return dyn.media; });
    auto heading = [&p](const QString& text) {
        auto* l = new QLabel("<b>" + text + "</b>", p);
        l->setContentsMargins(0, 6, 0, 0);
        p->layout()->addWidget(l);
    };
    heading("Oil");
    addSlider(p, "Bristles", 0, 100, "%", [&dyn]() -> int& { return dyn.oilBristles; });
    addSlider(p, "Thickness", 0, 100, "%", [&dyn]() -> int& { return dyn.oilThickness; });
    addSlider(p, "Paint Load", 0, 100, "%", [&dyn]() -> int& { return dyn.oilLoad; });
    addSlider(p, "Mix With Canvas", 0, 100, "%", [&dyn]() -> int& { return dyn.oilMix; });
    heading("Watercolor");
    addSlider(p, "Wetness", 0, 100, "%", [&dyn]() -> int& { return dyn.waterWetness; });
    addSlider(p, "Pigment", 0, 100, "%", [&dyn]() -> int& { return dyn.waterPigment; });
    addSlider(p, "Dark Edges", 0, 100, "%", [&dyn]() -> int& { return dyn.waterEdges; });
    addSlider(p, "Paper Grain", 0, 100, "%", [&dyn]() -> int& { return dyn.waterGrain; });

    // Section on/off checkboxes.
    bool* toggles[] = {nullptr, &dyn.shapeOn, &dyn.scatterOn, &dyn.textureOn, &dyn.dualOn, &dyn.colorOn,
                       &dyn.transferOn, &dyn.noise, &dyn.wetEdges, &dyn.buildup, &dyn.smoothingOn, nullptr};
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
    (new QListWidgetItem(title, m_sections))->setSizeHint(QSize(100, Theme::touch(21)));
    auto* scroll = new QScrollArea(m_pages);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* w = new QWidget(scroll);
    auto* lay = new QVBoxLayout(w);
    lay->setContentsMargins(4, 0, 4, 0);
    lay->setSpacing(4);
    lay->setAlignment(Qt::AlignTop);
    scroll->setWidget(w);
    m_pages->addWidget(scroll);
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

QComboBox* BrushSettingsPanel::addCombo(QWidget* page, const QString& label, const QStringList& items, std::function<int&()> value)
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
    return c;
}

// Patterns come and go (Define Pattern, imported presets).
void BrushSettingsPanel::refillPatterns()
{
    const auto& all = Patterns::all();
    bool same = m_patterns->count() == int(all.size());
    for (int i = 0; same && i < m_patterns->count(); ++i)
        same = m_patterns->itemText(i) == all[size_t(i)].name;
    if (same)
        return;
    QSignalBlocker b(m_patterns);
    m_patterns->clear();
    for (int i = 0; i < int(all.size()); ++i)
        m_patterns->addItem(QIcon(QPixmap::fromImage(Patterns::thumbnail(i, 24))), all[size_t(i)].name);
}

void BrushSettingsPanel::setTarget(BrushParams* params)
{
    m_params = params;
    refresh();
}

void BrushSettingsPanel::refresh()
{
    refillPatterns();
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

void BrushSettingsPanel::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    QTimer::singleShot(0, this, &BrushSettingsPanel::updatePreview); // once the preview has its new width
}

void BrushSettingsPanel::updatePreview()
{
    const qreal dpr = devicePixelRatioF();
    BrushPreset p;
    p.size = m_params ? m_params->size : 30;
    p.hardness = m_params ? m_params->hardness : 100;
    p.flow = m_params ? m_params->flow : 100;
    p.angle = m_settings->tip.angle;
    p.roundness = m_settings->tip.roundness;
    p.spacing = m_settings->tip.spacing;
    p.flipX = m_settings->tip.flipX;
    p.flipY = m_settings->tip.flipY;
    p.pressureSize = m_settings->pressureSize;
    p.pressureOpacity = m_settings->pressureOpacity;
    p.dyn = std::make_shared<BrushDynamics>(m_settings->dyn);
    // The tip can be thousands of pixels wide: one small copy does for as long as it stays the same.
    const QImage& tip = m_settings->tip.sampled;
    if (m_smallTipKey != tip.cacheKey()) {
        m_smallTipKey = tip.cacheKey();
        m_smallTip = std::max(tip.width(), tip.height()) > 128 ? tip.scaled(128, 128, Qt::KeepAspectRatio, Qt::SmoothTransformation) : tip;
    }
    QPixmap pm = QPixmap::fromImage(BrushLibrary::strokePreview(m_smallTip, p, QSize(std::max(200, m_preview->width() - 2), 68) * dpr));
    pm.setDevicePixelRatio(dpr);
    m_preview->setPixmap(pm);
}
