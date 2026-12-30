// How the window looks in each workspace style (UiStyle.h, looks/Look.h): title, tool rows, status bar and the
// panels that only some of them have. Which menus, keys and panel places a style has is in MainWindowStyle.cpp.
#include "MainWindow.h"

#include "BrushLibrary.h"
#include "CanvasView.h"
#include "Channels.h"
#include "ColorProfiles.h"
#include "ColorSwatches.h"
#include "ContextTaskBar.h"
#include "DocArea.h"
#include "Document.h"
#include "GradientLibrary.h"
#include "HomePage.h"
#include "Layer.h"
#include "OptionsBar.h"
#include "PanelArea.h"
#include "Patterns.h"
#include "Preferences.h"
#include "ScrubField.h"
#include "Shortcuts.h"
#include "Theme.h"
#include "ToolBox.h"
#include "ToolLayout.h"
#include "UiStyle.h"
#include "looks/Icons.h"
#include "looks/Look.h"
#include "looks/LookWidgets.h"
#include "looks/TopBar.h"
#include "panels/BrushPanels.h"
#include "panels/ColorPanel.h"
#include "panels/LookPanels.h"
#include "tools/PaintTool.h"

#include <QActionGroup>
#include <QApplication>
#include <QButtonGroup>
#include <QComboBox>
#include <QDockWidget>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QPainter>
#include <QPixmapCache>
#include <QPushButton>
#include <QSettings>
#include <QSlider>
#include <QStackedWidget>
#include <QStatusBar>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace {

QString common(const char* name) { return QString(":/looks/common/%1.svg").arg(name); }
QString icon(const char* name) { return QString(":/icons/%1.svg").arg(name); }

// How much memory the picture takes, the way Krita shows it.
QString mebibytes(const Document* d)
{
    const double b = double(d->width()) * d->height() * 4 * (Channels::setup(d).depth / 8.0);
    const double m = b / (1024 * 1024);
    return m >= 1024 ? QString::number(m / 1024, 'f', 1) + " GiB" : QString::number(m, 'f', m < 1 ? 2 : 1) + " MiB";
}

QToolButton* plainButton(QWidget* parent, const QIcon& i, const QString& tip, int size)
{
    auto* b = new QToolButton(parent);
    b->setIcon(i);
    b->setIconSize(QSize(size, size));
    b->setToolTip(tip);
    b->setAutoRaise(true);
    b->setFocusPolicy(Qt::NoFocus);
    return b;
}

// A button for a menu command: grayed out and checked along with it.
QToolButton* commandButton(QWidget* parent, const QString& iconPath, const QString& id, const QString& tip, int size)
{
    QAction* a = Shortcuts::findCommand(id);
    QString text = tip;
    if (a && !a->shortcut().isEmpty())
        text += " (" + a->shortcut().toString(QKeySequence::NativeText) + ")";
    auto* b = plainButton(parent, Icons::get(iconPath), text, size);
    if (!a) {
        b->setProperty("pepMissing", id); // (looked for by tests/LooksChecks.cpp)
        return b;
    }
    auto sync = [a, b] {
        b->setEnabled(a->isEnabled());
        b->setCheckable(a->isCheckable());
        b->setChecked(a->isChecked());
    };
    sync();
    QObject::connect(a, &QAction::changed, b, sync);
    QObject::connect(b, &QToolButton::clicked, a, [a, sync] {
        if (a->isEnabled())
            a->trigger();
        sync();
    });
    return b;
}

// A thin line between groups of buttons.
QFrame* divider(QWidget* parent, int height, const QColor& c)
{
    auto* f = new QFrame(parent);
    f->setFixedSize(1, height);
    f->setStyleSheet("/*color*/background: " + c.name() + ";");
    return f;
}

// What the current tool does with the pointer, for the hint in the status bar (<b> marks the keys).
QString toolHint(ToolId t)
{
    switch (t) {
    case ToolId::Move: return "<b>Drag</b> to move the layer. <b>Ctrl+click</b> picks the layer under the pointer. <b>Alt+drag</b> moves a copy.";
    case ToolId::Brush:
    case ToolId::Pencil:
    case ToolId::MixerBrush:
    case ToolId::MyPaint: return "<b>Drag</b> to draw with the foreground color. <b>Shift+click</b> draws a straight line. <b>Alt+click</b> picks a color.";
    case ToolId::Eraser: return "<b>Drag</b> to erase. <b>Shift+click</b> erases in a straight line.";
    case ToolId::CloneStamp:
    case ToolId::Heal: return "<b>Alt+click</b> to choose where to copy from, then <b>drag</b> to paint.";
    case ToolId::RectMarquee: return "<b>Drag</b> to select. <b>Shift</b> adds to the selection, <b>Alt</b> takes away.";
    case ToolId::Lasso:
    case ToolId::PolyLasso:
    case ToolId::MagneticLasso: return "<b>Drag</b> around what you want to select. <b>Shift</b> adds, <b>Alt</b> takes away.";
    case ToolId::MagicWand:
    case ToolId::QuickSelect:
    case ToolId::ObjectSelect: return "<b>Click</b> or <b>drag</b> to select. <b>Shift</b> adds, <b>Alt</b> takes away.";
    case ToolId::Crop: return "<b>Drag</b> the edges to crop. <b>Enter</b> applies it, <b>Esc</b> cancels.";
    case ToolId::Eyedropper: return "<b>Click</b> to pick the foreground color. <b>Alt+click</b> picks the background color.";
    case ToolId::PaintBucket: return "<b>Click</b> to fill an area.";
    case ToolId::Gradient: return "<b>Drag</b> to draw a gradient. <b>Shift</b> keeps it straight.";
    case ToolId::Type: return "<b>Click</b> to type, or <b>drag</b> a box for a paragraph.";
    case ToolId::PhotoText: return "<b>Click</b> words in the photo to turn them into text, or <b>drag</b> a box around several lines.";
    case ToolId::Pen: return "<b>Click</b> for corners, <b>drag</b> for curves. <b>Click</b> the first point to close the path.";
    case ToolId::Shape: return "<b>Drag</b> to draw the shape. <b>Shift</b> keeps its proportions, <b>Alt</b> draws from the center.";
    case ToolId::Hand: return "<b>Drag</b> to move the view.";
    case ToolId::Zoom: return "<b>Click</b> to zoom in, <b>Alt+click</b> to zoom out.";
    default: return QString();
    }
}

} // namespace

QMenuBar* MainWindow::menuBar() const { return m_topBar->menus(); }

QStatusBar* MainWindow::statusBar() const { return m_statusBar; }

bool MainWindow::toolsInPanel() const { return m_toolHost && m_toolBox->parentWidget() == m_toolHost; }

// ------------------------------------------------------------------ set up

void MainWindow::createLooks()
{
    m_toolHost = new QWidget(this);
    auto* host = new QVBoxLayout(m_toolHost);
    host->setContentsMargins(0, 0, 0, 0);
    host->setSpacing(0);
    host->addWidget(new ToolHeader(m_toolHost));
    m_panelArea->addPanel("Tools", Icons::get(icon("brush")), m_toolHost, QSize(120, 300));

    m_toolOptions = new ToolOptionsPanel(m_optionsBar, this);
    m_panelArea->addPanel("Tool Options", Icons::get(common("tool-options")), m_toolOptions, QSize(260, 420));
    m_images = new ImagesPanel(this);
    m_panelArea->addPanel("Images", Icons::get(common("images")), m_images, QSize(240, 300));
    m_documentHistory = new RecentFilesPanel(this);
    m_panelArea->addPanel("Document History", Icons::get(common("documents")), m_documentHistory, QSize(260, 300));
    connect(m_documentHistory, &RecentFilesPanel::openRequested, this, [this](const QString& path) { openFile(path); });
    m_documentHistory->setFiles(QSettings().value("recentFiles").toStringList());
    for (const char* n : {"Tools", "Tool Options", "Images", "Document History"})
        m_panelArea->setPanelAvailable(n, false);

    m_emptyPage = new EmptyPage(this);
    m_central->addWidget(m_emptyPage);
    m_homeAction = new QAction("Home Screen", this);
    connect(m_homeAction, &QAction::triggered, this, [this] { showHome(true, true); });
    m_lookTimer = new QTimer(this);
    m_lookTimer->setSingleShot(true);
    m_lookTimer->setInterval(20);
    connect(m_lookTimer, &QTimer::timeout, this, [this] {
        for (const auto& f : m_lookRefresh)
            f();
        for (const auto& f : m_stripRefresh)
            f();
        m_colorPanel->refreshOpacity();
        m_panelArea->refit(); // (other contents, other sizes)
    });

    m_colorPanel->setSwatches(m_toolBox->swatches());
    auto paint = [this]() -> BrushParams& {
        const ToolId t = m_toolBox->currentTool();
        return PaintTool::paramsFor(&m_settings, t == ToolId::Eraser || t == ToolId::Pencil ? t : ToolId::Brush);
    };
    m_colorPanel->opacity = [paint] { return paint().opacity; };
    m_colorPanel->setOpacity = [this, paint](int v) {
        paint().opacity = v;
        m_optionsBar->refresh();
        updateLook();
    };
    connect(m_colorPanel, &ColorPanel::eyedropperRequested, this, [this] { m_toolBox->selectTool(ToolId::Eyedropper); });
    connect(m_brushes, &BrushesPanel::settingsRequested, this, [this] { showPanel(m_brushSettingsDock); });
    connect(m_optionsBar, &OptionsBar::commandRequested, this, [](const QString& id) {
        if (QAction* a = Shortcuts::findCommand(id); a && a->isEnabled())
            a->trigger();
    });
    ColorSwatches* sw = m_toolBox->swatches();
    connect(sw, &ColorSwatches::foregroundChanged, this, &MainWindow::updateLook);
    connect(sw, &ColorSwatches::backgroundChanged, this, &MainWindow::updateLook);
    connect(m_brushes, &BrushesPanel::brushChanged, this, &MainWindow::updateLook);
    connect(m_brushSettings, &BrushSettingsPanel::brushChanged, this, &MainWindow::updateLook);
    connect(m_optionsBar, &OptionsBar::brushPicked, this, &MainWindow::updateLook);
    connect(m_toolBox, &ToolBox::toolChanged, this, &MainWindow::updateLook);
    connect(m_tabs, &DocArea::currentChanged, this, &MainWindow::updateLook);

    // The open pictures, for the Images panel and the strip in the top bar.
    auto pictures = [this] {
        std::vector<PictureStrip::Item> list;
        for (int i = 0; i < m_tabs->count(); ++i)
            if (auto* v = qobject_cast<CanvasView*>(m_tabs->widget(i)))
                list.push_back({v->document(), v->document()->displayName(), i == m_tabs->currentIndex()});
        return list;
    };
    m_pdnPictures = new PictureStrip(false, this);
    m_pdnPictures->hide();
    for (PictureStrip* s : {m_pdnPictures, m_images->strip()}) {
        s->items = pictures;
        connect(s, &PictureStrip::picked, this, [this](int i) {
            m_tabs->setCurrentIndex(i);
            showHome(false);
        });
        connect(s, &PictureStrip::closeRequested, this, [this](int i) { closeTab(i); });
    }
    auto* pictureTimer = new QTimer(this);
    pictureTimer->setSingleShot(true);
    pictureTimer->setInterval(400); // (drawing the small pictures must not hold up the brush)
    connect(pictureTimer, &QTimer::timeout, this, [this] {
        for (PictureStrip* s : {m_pdnPictures, m_images->strip()})
            if (s->isVisible())
                s->refresh();
    });
    m_pictureTimer = pictureTimer;
}

// Tools, panels and colors of a style, before its layout is set.
void MainWindow::prepareLook(int style)
{
    m_persona = std::clamp(QSettings().value("ui/persona", 0).toInt(), 0, 3);
    m_toolBox->setPersona(m_persona);
    ToolLayout::use(style, style == UiStyle::Affinity ? m_persona : 0);
    Icons::forget();
    const bool inPanel = style == UiStyle::Gimp || style == UiStyle::PaintNet;
    const bool options = style == UiStyle::Gimp || style == UiStyle::Krita;
    m_panelArea->setPanelAvailable("Tools", inPanel);
    m_panelArea->setPanelAvailable("Tool Options", options);
    m_panelArea->setPanelAvailable("Images", style == UiStyle::Gimp);
    m_panelArea->setPanelAvailable("Document History", style == UiStyle::Gimp);
    m_panelArea->setPanelTitle("Color", style == UiStyle::Krita ? "Advanced Color Selector" : style == UiStyle::PaintNet ? "Colors" : QString());
    m_panelArea->setPanelTitle("Brushes", style == UiStyle::Krita ? "Brush Presets" : QString());
    if (inPanel && !toolsInPanel()) {
        removeToolBar(m_toolBox);
        m_toolBox->setOrientation(Qt::Vertical);
        m_toolHost->layout()->addWidget(m_toolBox);
        m_toolBox->show();
    } else if (!inPanel && toolsInPanel()) {
        m_toolHost->layout()->removeWidget(m_toolBox);
        m_toolBox->setParent(this);
        addToolBar(Qt::LeftToolBarArea, m_toolBox);
        m_toolBox->show();
    }
    m_toolHost->findChild<ToolHeader*>()->setVisible(style == UiStyle::Gimp);
    if (style != UiStyle::Standard || m_appliedStyle > 0) {
        m_toolBox->reloadGroups();
        Theme::apply(*qApp);
        emit Look::notifier()->changed();
        m_panelArea->applyLook();
        QPixmapCache::clear();
    }
}

void MainWindow::applyLook(int style)
{
    m_lookRefresh.clear();
    m_topBar->setParts(nullptr, nullptr, nullptr);
    for (QWidget* w : {m_pdnCommands, m_pdnSwitches}) // (the menu bar stays, these are made for one style)
        if (w)
            w->deleteLater();
    m_pdnCommands = m_pdnSwitches = nullptr;
    m_pdnPictures->hide();
    if (style == UiStyle::PaintNet) {
        buildPaintNetParts();
        m_topBar->setParts(m_pdnCommands, m_pdnPictures, m_pdnSwitches);
    }
    m_topBar->setLook(style);
    buildStyleBar(style);
    m_optionsBar->applyLook();
    m_optionsBar->setVisible(style != UiStyle::Gimp && style != UiStyle::Krita);
    m_toolOptions->applyLook();
    if (style == UiStyle::Gimp || style == UiStyle::Krita)
        m_toolOptions->takePages();
    m_toolOptions->setTool(m_toolBox->currentEntry().name);
    m_tabs->applyLook();
    buildStatusStrip(style);
    for (int i = 0; i < m_tabs->count(); ++i)
        if (auto* v = qobject_cast<CanvasView*>(m_tabs->widget(i)))
            updateTabTitle(v);
    updateWindowTitle();
    updateLook();
}

void MainWindow::updateLook()
{
    if (!m_lookTimer)
        return;
    m_lookTimer->start();
    m_pictureTimer->start();
}

// ------------------------------------------------------------------ names

QString MainWindow::lookTitle(CanvasView* v) const
{
    Document* d = v ? v->document() : nullptr;
    const QString star = d && d->isModified() ? "*" : "";
    switch (Look::style()) {
    case UiStyle::Krita:
        return !d ? QString("PhotoEditorPlus")
                  : QString("%1  (%2) %3 - PhotoEditorPlus").arg(d->isUntitled() ? QString("[Not Saved]") : d->displayName(), mebibytes(d), star);
    case UiStyle::Gimp: {
        if (!d)
            return "PhotoEditorPlus";
        const int n = d->layerCount();
        return QString("%1[%2] (%3 %4-bit, %5 layer%6) %7x%8 \u2013 PhotoEditorPlus")
            .arg(star, d->displayName(), Channels::modeName(Channels::setup(d).mode)).arg(Channels::setup(d).depth).arg(n)
            .arg(n == 1 ? "" : "s").arg(d->width()).arg(d->height());
    }
    default:
        return !d ? QString("PhotoEditorPlus") : star + d->displayName() + " - PhotoEditorPlus";
    }
}

QString MainWindow::lookTabText(CanvasView* v) const
{
    Document* d = v->document();
    const QString star = d->isModified() ? " *" : "";
    const QString zoom = QString::number(qRound(v->screenZoom() * 100)) + "%";
    if (Look::style() == UiStyle::Krita)
        return QString("%1  (%2)%3").arg(d->isUntitled() ? QString("[Not Saved]") : d->displayName(), mebibytes(d), star);
    if (Look::style() == UiStyle::Affinity)
        return QString("%1%2 @ %3").arg(d->isUntitled() ? "<" + d->displayName() + ">" : d->displayName(), d->isModified() ? " [M]" : "", zoom);
    return d->displayName() + star;
}

void MainWindow::buildStyleBar(int style)
{
    if (!m_styleBar) {
        m_styleBar = new QToolBar("Style Bar", this);
        m_styleBar->setObjectName("StyleBar");
        m_styleBar->setMovable(false);
        insertToolBar(m_optionsBar, m_styleBar);
        insertToolBarBreak(m_optionsBar);
    }
    m_styleBar->clear();
    if (style == UiStyle::Krita)
        buildKritaBar();
    else if (style == UiStyle::Affinity)
        buildAffinityBar();
    m_styleBar->setVisible(style == UiStyle::Krita || style == UiStyle::Affinity);
}

// ------------------------------------------------------------------ Krita's row of tools

void MainWindow::buildKritaBar()
{
    QToolBar* bar = m_styleBar;
    constexpr int kIcon = 20;
    auto* w = new QWidget(bar);
    auto* lay = new QHBoxLayout(w);
    lay->setContentsMargins(3, 1, 4, 1);
    lay->setSpacing(4);
    auto add = [lay](QWidget* x, int gap = 0) {
        if (gap)
            lay->addSpacing(gap);
        lay->addWidget(x);
        return x;
    };
    auto sized = [](QToolButton* b) {
        b->setFixedSize(29, 29);
        return b;
    };
    add(sized(commandButton(w, common("new-page"), "File/New", "New", kIcon)));
    add(sized(commandButton(w, common("open"), "File/Open", "Open", kIcon)));
    add(sized(commandButton(w, common("save"), "File/Save", "Save", kIcon)));
    add(sized(commandButton(w, common("undo-curve"), "Edit/Undo", "Undo", kIcon)), 4);
    add(sized(commandButton(w, common("redo-curve"), "Edit/Redo", "Redo", kIcon)));

    // The gradient and the pattern in use; a click shows the others.
    auto chip = [this, w](const QString& tip, const QString& panel) {
        auto* b = new QToolButton(w);
        b->setToolTip(tip);
        b->setIconSize(QSize(26, 26));
        b->setFixedSize(29, 29);
        b->setAutoRaise(true);
        b->setFocusPolicy(Qt::NoFocus);
        connect(b, &QToolButton::clicked, this, [this, panel] { m_panelArea->showPanel(panel); });
        return b;
    };
    auto* gradient = chip("Gradients", "Gradients");
    auto* pattern = chip("Patterns", "Patterns");
    m_lookRefresh.push_back([this, gradient, pattern] {
        QPixmap g(26, 26);
        QPainter p(&g);
        for (int y = 0; y < 26; y += 5)
            for (int x = 0; x < 26; x += 5)
                p.fillRect(x, y, 5, 5, (x + y) / 5 % 2 ? QColor(0x99, 0x99, 0x99) : QColor(0x66, 0x66, 0x66));
        p.drawImage(0, 0, GradientLibrary::swatch(m_settings.gradientIndex, QSize(26, 26), m_settings.foreground, m_settings.background));
        p.end();
        gradient->setIcon(g);
        pattern->setIcon(QPixmap::fromImage(Patterns::thumbnail(m_settings.pattern, 26)));
    });
    add(gradient, 5);
    add(pattern);
    auto* swatches = new ColorSwatches(m_toolBox->swatches(), w);
    swatches->setLook(ColorSwatches::Compact);
    add(swatches, 5);

    auto* settings = sized(plainButton(w, Icons::get(icon("brush-settings")), "Brush settings", kIcon));
    connect(settings, &QToolButton::clicked, this, [this] { m_panelArea->togglePanel(m_brushSettingsDock->windowTitle()); });
    add(settings, 6);
    auto* preset = plainButton(w, QIcon(), "Brush presets", 26);
    preset->setFixedSize(29, 29);
    connect(preset, &QToolButton::clicked, this, [this] { m_panelArea->showPanel("Brushes"); });
    m_lookRefresh.push_back([this, preset] {
        BrushPreset b = BrushLibrary::capture(QString(), m_settings, &m_settings.brush);
        QImage tip = BrushLibrary::thumbnail(b, 24).convertToFormat(QImage::Format_ARGB32_Premultiplied);
        QPixmap pm(26, 26);
        pm.fill(QColor(0xdc, 0xdc, 0xdc));
        QPainter p(&pm);
        tip.invertPixels(QImage::InvertRgb);
        p.drawImage(1, 1, tip);
        p.end();
        preset->setIcon(pm);
    });
    add(preset, 5);
    QComboBox* mode = paintModeCombo(w, &m_settings.paintMode, true, m_lookRefresh);
    mode->setFixedWidth(213);
    mode->setToolTip("Blending mode of the brush");
    connect(mode, &QComboBox::activated, this, [this] { m_optionsBar->refresh(); });
    add(mode);

    auto* eraser = sized(plainButton(w, Icons::get(common("eraser-on")), "Eraser mode (E)", kIcon));
    eraser->setCheckable(true);
    connect(eraser, &QToolButton::clicked, this, [this](bool on) { m_toolBox->selectTool(on ? ToolId::Eraser : ToolId::Brush); });
    m_lookRefresh.push_back([this, eraser] { eraser->setChecked(m_toolBox->currentTool() == ToolId::Eraser); });
    add(eraser, 5);
    auto* alpha = sized(plainButton(w, Icons::get(common("alpha")), "Preserve alpha: painting only recolors what is there", kIcon));
    alpha->setCheckable(true);
    connect(alpha, &QToolButton::clicked, this, [this](bool on) {
        if (CanvasView* v = currentView())
            v->document()->setSelectedLocks(Layer::LockTransparency, on);
        updateLook();
    });
    m_lookRefresh.push_back([this, alpha] {
        CanvasView* v = currentView();
        const Layer* l = v ? v->document()->activeLayer() : nullptr;
        alpha->setEnabled(l && !l->isBackground);
        alpha->setChecked(l && (l->locks & Layer::LockTransparency));
    });
    add(alpha, 5);
    auto* reload = plainButton(w, Icons::get(common("reload")), "Back to the preset as it was saved", kIcon);
    connect(reload, &QToolButton::clicked, m_brushes, &BrushesPanel::reapply);
    reload->setPopupMode(QToolButton::MenuButtonPopup);
    auto* presetMenu = new QMenu(reload);
    connect(presetMenu, &QMenu::aboutToShow, this, [this, presetMenu] {
        presetMenu->clear();
        m_brushes->fillPanelMenu(presetMenu);
    });
    reload->setMenu(presetMenu);
    add(reload, 5);

    auto current = [this]() -> BrushParams* {
        const ToolId t = m_toolBox->currentTool();
        static const ToolId painting[] = {ToolId::Pencil, ToolId::MixerBrush, ToolId::Eraser, ToolId::CloneStamp, ToolId::PatternStamp, ToolId::Heal, ToolId::SpotHeal,
                                          ToolId::HistoryBrush, ToolId::Blur, ToolId::Sharpen, ToolId::Smudge, ToolId::Dodge, ToolId::Burn, ToolId::Sponge,
                                          ToolId::ColorReplace, ToolId::BgEraser};
        return &PaintTool::paramsFor(&m_settings, std::find(std::begin(painting), std::end(painting), t) != std::end(painting) ? t : ToolId::Brush);
    };
    auto field = [this, w, current](const QString& label, int max, const QString& suffix, int sliderMax, int BrushParams::*value) {
        auto* f = new ScrubField(label, 1, max, suffix, true, w);
        f->setSliderMax(sliderMax);
        f->setBarWidth(154);
        connect(f, &ScrubField::valueChanged, this, [this, current, value](int v) {
            current()->*value = v;
            m_optionsBar->refresh();
            m_brushes->refresh();
            m_brushSettings->refresh();
            if (CanvasView* view = currentView())
                view->viewport()->update();
        });
        m_lookRefresh.push_back([f, current, value] { f->setValue(current()->*value); });
        return f;
    };
    add(field("Opacity:", 100, "%", 100, &BrushParams::opacity), 5);
    add(field("Size:", 5000, " px", 1000, &BrushParams::size), 22);

    auto mirror = [this, w](const char* pic, const QString& tip, int bit) {
        auto* b = plainButton(w, Icons::get(common(pic)), tip, 21);
        b->setCheckable(true);
        b->setPopupMode(QToolButton::MenuButtonPopup);
        auto bits = [this] { return m_settings.symmetry == 1 ? 1 : m_settings.symmetry == 2 ? 2 : m_settings.symmetry == 3 ? 3 : 0; };
        auto set = [this](int v) {
            m_settings.symmetry = v;
            m_optionsBar->refresh();
            if (CanvasView* view = currentView())
                view->viewport()->update();
            updateLook();
        };
        connect(b, &QToolButton::clicked, this, [bits, set, bit] { set(bits() ^ bit); });
        auto* menu = new QMenu(b);
        menu->addAction("Mirror Left and Right", this, [set] { set(1); });
        menu->addAction("Mirror Up and Down", this, [set] { set(2); });
        menu->addAction("Both", this, [set] { set(3); });
        menu->addAction("Off", this, [set] { set(0); });
        b->setMenu(menu);
        m_lookRefresh.push_back([b, bits, bit] { b->setChecked(bits() & bit); });
        return b;
    };
    add(mirror("mirror-h", "Mirror the strokes left and right", 1), 3);
    add(mirror("mirror-v", "Mirror the strokes up and down", 2), 5);
    add(sized(commandButton(w, common("wrap"), "View/Pattern Preview", "Wrap around: paint a pattern without seams", kIcon)), 5);
    lay->addStretch();
    auto* chooser = plainButton(w, Icons::get(common("chooser")), "Choose a workspace", 22);
    chooser->setPopupMode(QToolButton::InstantPopup);
    auto* spaces = new QMenu(chooser);
    connect(spaces, &QMenu::aboutToShow, this, [this, spaces] { fillWorkspaceMenu(spaces); });
    chooser->setMenu(spaces);
    add(chooser);
    w->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    bar->addWidget(w);
}

// ------------------------------------------------------------------ Paint.NET's top bar

void MainWindow::buildPaintNetParts()
{
    m_pdnCommands = new QWidget(m_topBar);
    auto* lay = new QHBoxLayout(m_pdnCommands);
    lay->setContentsMargins(2, 0, 2, 0);
    lay->setSpacing(0);
    struct Button { const char* icon; const char* id; const char* tip; };
    static const Button buttons[] = {{"cmd-new", "File/New", "New"}, {"folder", "File/Open", "Open"}, {"cmd-save", "File/Save", "Save"}, {},
                                     {"cmd-print", "File/Print", "Print"}, {},
                                     {"cmd-cut", "Edit/Cut", "Cut"}, {"duplicate", "Edit/Copy", "Copy"}, {"cmd-paste", "Edit/Paste", "Paste"},
                                     {"crop", "Image/Crop", "Crop to Selection"}, {"cmd-deselect", "Select/Deselect", "Deselect"}, {},
                                     {"cmd-undo", "Edit/Undo", "Undo"}, {"cmd-redo", "Edit/Redo", "Redo"}, {},
                                     {"props-grid", "View/Show/Grid", "Grid"}, {"props-rulers", "View/Rulers", "Rulers"}};
    for (const Button& b : buttons) {
        if (!b.icon) {
            lay->addSpacing(5);
            lay->addWidget(divider(m_pdnCommands, 14, QColor(0xb8, 0xb8, 0xb8)), 0, Qt::AlignVCenter);
            lay->addSpacing(4);
            continue;
        }
        auto* t = commandButton(m_pdnCommands, icon(b.icon), b.id, b.tip, 17);
        t->setFixedSize(23, 24);
        lay->addWidget(t);
    }

    m_pdnSwitches = new QWidget(m_topBar);
    auto* sl = new QHBoxLayout(m_pdnSwitches);
    sl->setContentsMargins(0, 0, 5, 0);
    sl->setSpacing(1);
    struct Switch { const char* icon; const char* panel; const char* tip; };
    static const Switch switches[] = {{"hammer", "Tools", "Tools (F5)"}, {"clock", "History", "History (F6)"}, {"layers2", "Layers", "Layers (F7)"}, {"wheel", "Color", "Colors (F8)"}};
    for (const Switch& s : switches) {
        auto* b = plainButton(m_pdnSwitches, Icons::get(common(s.icon)), s.tip, 17);
        b->setCheckable(true);
        b->setFixedSize(22, 22);
        const QString panel = s.panel;
        auto sync = [this, b, panel] { b->setChecked(m_panelArea->isPanelOpen(panel)); };
        connect(b, &QToolButton::clicked, this, [this, panel, sync] {
            m_panelArea->isPanelOpen(panel) ? m_panelArea->closePanel(panel) : m_panelArea->showPanel(panel);
            sync();
        });
        connect(m_panelArea, &PanelArea::layoutChanged, b, sync);
        m_lookRefresh.push_back(sync);
        sl->addWidget(b);
    }
    sl->addSpacing(5);
    sl->addWidget(divider(m_pdnSwitches, 14, QColor(0xb8, 0xb8, 0xb8)), 0, Qt::AlignVCenter);
    sl->addSpacing(2);
    auto* gear = commandButton(m_pdnSwitches, common("gear"), "Edit/Preferences/General", "Settings", 17);
    gear->setFixedSize(22, 22);
    sl->addWidget(gear);
    auto* help = commandButton(m_pdnSwitches, common("help"), "Help/PhotoEditorPlus Help", "Help", 17);
    help->setFixedSize(22, 22);
    sl->addWidget(help);
}

// ------------------------------------------------------------------ Affinity's personas and commands

void MainWindow::setPersona(int persona)
{
    m_persona = persona;
    ToolLayout::use(UiStyle::Affinity, persona);
    m_toolBox->setPersona(persona);
    m_toolBox->reloadGroups();
    // Bring the panels forward that go with it.
    QSettings().setValue("ui/persona", persona);
    static const QStringList panels[4] = {{"Color", "Layers"}, {"Brushes", "Color"}, {"Swatches", "Layers"}, {"Layers", "Adjustments"}};
    for (const QString& p : panels[persona])
        if (m_panelArea->isPanelOpen(p))
            m_panelArea->showPanel(p);
    updateLook();
}

void MainWindow::buildAffinityBar()
{
    QToolBar* bar = m_styleBar;
    auto* w = new QWidget(bar);
    w->setFixedHeight(52);
    w->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    auto* lay = new QHBoxLayout(w);
    lay->setContentsMargins(12, 0, 18, 0);
    lay->setSpacing(6);
    auto* mark = plainButton(w, QApplication::windowIcon(), "Home screen", 26);
    connect(mark, &QToolButton::clicked, this, [this] { showHome(true, true); });
    mark->setStyleSheet("QToolButton { border: none; background: transparent; }");
    lay->addWidget(mark);
    lay->addSpacing(2);

    auto pill = [w](int margin) {
        auto* f = new QFrame(w);
        f->setObjectName("Pill");
        f->setStyleSheet("/*color*/QFrame#Pill { background: #363636; border-radius: 9px; }");
        auto* l = new QHBoxLayout(f);
        l->setContentsMargins(margin, 2, margin, 2);
        l->setSpacing(2);
        return f;
    };
    auto* personas = pill(3);
    struct P { const char* name; const char* icon; const char* tip; };
    static const P kPersonas[4] = {{"Vector", "vector", "Draw with paths, shapes and text"}, {"Pixel", "pixel", "Paint, select and retouch"},
                                   {"Layout", "layout", "Arrange text and pictures"}, {"AI", "ai", "Tools that run a model on this PC"}};
    auto* group = new QButtonGroup(personas);
    for (int i = 0; i < 4; ++i) {
        auto* b = new QToolButton(personas);
        b->setText(QString(" ") + kPersonas[i].name);
        b->setToolTip(kPersonas[i].tip);
        b->setIconSize(QSize(15, 15));
        b->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        b->setCheckable(true);
        b->setChecked(i == m_persona);
        b->setFocusPolicy(Qt::NoFocus);
        b->setFixedHeight(32);
        b->setStyleSheet("/*color*/QToolButton { background: transparent; color: #b4b4b4; border: none; border-radius: 7px; padding: 0 9px; }"
                         "QToolButton:hover { background: #454545; } QToolButton:checked { background: #00cfe8; color: #101010; }");
        const QString name = kPersonas[i].icon;
        auto paint = [b, name] {
            QPixmap pm = Icons::get(common(name.toLatin1().constData())).pixmap(QSize(30, 30));
            QPainter p(&pm);
            p.setCompositionMode(QPainter::CompositionMode_SourceIn);
            p.fillRect(pm.rect(), b->isChecked() ? QColor(0x10, 0x10, 0x10) : QColor(0xb4, 0xb4, 0xb4));
            p.end();
            b->setIcon(QIcon(pm));
        };
        paint();
        connect(b, &QToolButton::toggled, b, paint);
        group->addButton(b, i);
        personas->layout()->addWidget(b);
    }
    connect(group, &QButtonGroup::idClicked, this, &MainWindow::setPersona);
    lay->addWidget(personas);

    // The big windows that work on the whole picture.
    auto* more = plainButton(w, Icons::get(common("dots-v")), "More ways to work on the picture", 18);
    more->setPopupMode(QToolButton::InstantPopup);
    auto* menu = new QMenu(more);
    for (const auto& [text, id] : {std::pair{"Liquify", "Filter/Liquify"}, {"Develop (Camera Raw)", "Filter/Camera Raw Filter"},
                                   {"Tone Mapping", "Image/Adjustments/HDR Toning"}, {"Export", "File/Export/Export As"}})
        menu->addAction(text, this, [id = QString(id)] {
            if (QAction* a = Shortcuts::findCommand(id); a && a->isEnabled())
                a->trigger();
        });
    more->setMenu(menu);
    lay->addWidget(more);
    auto* views = pill(3);
    auto small = [](QToolButton* b) {
        b->setFixedSize(34, 28);
        return b;
    };
    views->layout()->addWidget(small(commandButton(views, common("page-a"), "Window/Contextual Task Bar", "Show the Contextual Task Bar", 19)));
    views->layout()->addWidget(small(commandButton(views, common("grid"), "View/Show/Grid", "Show the grid", 17)));
    lay->addWidget(views);
    lay->addStretch();

    auto line = [lay, w] {
        lay->addSpacing(6);
        lay->addWidget(divider(w, 18, QColor(0x5a, 0x5a, 0x5a)));
        lay->addSpacing(6);
    };
    struct C { const char* icon; const char* tip; int op; };
    static const C shapes[] = {{"bool-add", "Shapes: add to the shape", 0}, {"bool-subtract", "Shapes: subtract", 1}, {"bool-intersect", "Shapes: keep where they overlap", 2},
                               {"bool-combine", "Shapes: leave out where they overlap", 3}};
    auto* ops = new QButtonGroup(w);
    for (const C& c : shapes) {
        auto* b = small(plainButton(w, Icons::get(common(c.icon)), c.tip, 18));
        b->setCheckable(true);
        ops->addButton(b, c.op);
        lay->addWidget(b);
    }
    auto* join = small(plainButton(w, Icons::get(common("bool-divide")), "Combine the selected shapes into one", 18));
    connect(join, &QToolButton::clicked, this, [this] { combineShapes(); });
    lay->addWidget(join);
    connect(ops, &QButtonGroup::idClicked, this, [this](int op) {
        m_settings.pathOp = op;
        m_optionsBar->refresh();
    });
    m_lookRefresh.push_back([this, ops] {
        if (QAbstractButton* b = ops->button(m_settings.pathOp))
            b->setChecked(true);
    });
    line();
    auto menuButton = [this, w, small, lay](const char* pic, const QString& tip, std::initializer_list<const char*> ids) {
        auto* b = small(plainButton(w, Icons::get(common(pic)), tip, 18));
        b->setPopupMode(QToolButton::InstantPopup);
        b->setStyleSheet("QToolButton::menu-indicator { image: none; }");
        auto* m = new QMenu(b);
        for (const char* id : ids)
            if (QAction* a = Shortcuts::findCommand(id))
                m->addAction(a);
            else
                b->setProperty("pepMissing", QString(id));
        b->setMenu(m);
        lay->addWidget(b);
    };
    menuButton("order", "Order", {"Layer/Arrange/Bring to Front", "Layer/Arrange/Bring Forward", "Layer/Arrange/Send Backward", "Layer/Arrange/Send to Back"});
    line();
    menuButton("mirror-h", "Flip", {"Edit/Transform/Flip Horizontal", "Edit/Transform/Flip Vertical"});
    line();
    auto* align = small(plainButton(w, Icons::get(common("align")), "Align", 18));
    align->setPopupMode(QToolButton::InstantPopup);
    align->setStyleSheet("QToolButton::menu-indicator { image: none; }");
    auto* am = new QMenu(align);
    static const char* names[14] = {"Left Edges", "Horizontal Centers", "Right Edges", "Top Edges", "Vertical Centers", "Bottom Edges", "Distribute Left Edges",
                                    "Distribute Horizontal Centers", "Distribute Right Edges", "Distribute Top Edges", "Distribute Vertical Centers",
                                    "Distribute Bottom Edges", "Distribute Horizontal Spacing", "Distribute Vertical Spacing"};
    for (int i = 0; i < 14; ++i) {
        if (i == 6)
            am->addSeparator();
        am->addAction(alignIcon(i), names[i], this, [this, i] { alignLayers(i); });
    }
    align->setMenu(am);
    lay->addWidget(align);
    line();
    auto* insert = pill(3);
    insert->layout()->addWidget(small(commandButton(insert, common("insert-behind"), "Edit/Paste Special/Paste Outside", "Paste outside the selection", 18)));
    insert->layout()->addWidget(small(commandButton(insert, common("insert-top"), "Edit/Paste Special/Paste in Place", "Paste on top, in place", 18)));
    insert->layout()->addWidget(small(commandButton(insert, common("insert-inside"), "Edit/Paste Special/Paste Into", "Paste into the selection", 18)));
    lay->addWidget(insert);
    line();
    auto* snapPill = pill(2);
    snapPill->layout()->addWidget(small(commandButton(snapPill, common("snap"), "View/Snap", "Snapping", 19)));
    lay->addWidget(snapPill);
    line();
    auto* exportButton = new QToolButton(w);
    exportButton->setText("Export PNG");
    exportButton->setToolTip("Quick Export. The arrow has the other ways to export");
    exportButton->setPopupMode(QToolButton::MenuButtonPopup);
    exportButton->setFocusPolicy(Qt::NoFocus);
    exportButton->setStyleSheet("/*color*/QToolButton { background: #4d4d4d; color: #f0f0f0; border: none; border-left: 3px solid #00b8d4; border-radius: 3px;"
                                " padding: 5px 24px 5px 6px; } QToolButton:hover { background: #5a5a5a; }"
                                "QToolButton::menu-button { background: #404040; border: none; width: 18px; }");
    auto trigger = [](const char* id) {
        return [id = QString(id)] {
            if (QAction* a = Shortcuts::findCommand(id); a && a->isEnabled())
                a->trigger();
        };
    };
    connect(exportButton, &QToolButton::clicked, this, trigger("File/Export/Quick Export as PNG"));
    auto* em = new QMenu(exportButton);
    for (const auto& [text, id] : {std::pair{"Export As…", "File/Export/Export As"}, {"Save for Web…", "File/Export/Save for Web (Legacy)"}, {"Save As…", "File/Save As"}, {"Print…", "File/Print"}})
        em->addAction(text, this, trigger(id));
    exportButton->setMenu(em);
    lay->addWidget(exportButton);
    lay->addSpacing(8);
    lay->addWidget(small(commandButton(w, common("help"), "Help/PhotoEditorPlus Help", "Help", 18)));
    bar->addWidget(w);
}

// ------------------------------------------------------------------ status bar

void MainWindow::buildStatusStrip(int style)
{
    m_stripRefresh.clear();
    // GIMP: under the picture only, between the panels.
    if (style == UiStyle::Gimp)
        m_center->layout()->addWidget(m_statusBar);
    else if (m_statusBar->parentWidget() == m_center)
        setStatusBar(m_statusBar);
    delete m_statusLeft;
    delete m_statusStrip;
    m_statusLeft = m_statusStrip = nullptr;
    const bool standard = style == UiStyle::Standard;
    for (QWidget* w : {static_cast<QWidget*>(m_statusZoom), static_cast<QWidget*>(m_statusSize), static_cast<QWidget*>(m_statusPos),
                       static_cast<QWidget*>(m_statusInfo)})
        w->setVisible(standard);
    statusBar()->setSizeGripEnabled(standard);
    if (standard) {
        statusBar()->setMinimumHeight(0);
        statusBar()->setMaximumHeight(QWIDGETSIZE_MAX);
        return;
    }
    statusBar()->setFixedHeight(Theme::touch(style == UiStyle::Affinity ? 28 : 27));
    // Left: gives way to messages. Right: always there.
    m_statusLeft = new QWidget(this);
    auto* left = new QHBoxLayout(m_statusLeft);
    left->setContentsMargins(4, 0, 4, 0);
    left->setSpacing(6);
    m_statusStrip = new QWidget(this);
    auto* right = new QHBoxLayout(m_statusStrip);
    right->setContentsMargins(4, 0, 4, 0);
    right->setSpacing(6);
    auto view = [this] { return currentView(); };
    auto zoomSlider = [this, view](int width) {
        // From 1% to 6400%, 100% two thirds along.
        auto* s = new QSlider(Qt::Horizontal, m_statusStrip);
        s->setRange(0, 1000);
        s->setFixedWidth(width);
        s->setToolTip("Zoom");
        connect(s, &QSlider::valueChanged, this, [view](int v) {
            if (CanvasView* c = view())
                c->setScreenZoom(std::pow(10.0, -2 + v / 1000.0 * 3.806));
        });
        m_stripRefresh.push_back([s, view] {
            QSignalBlocker b(s);
            CanvasView* c = view();
            s->setEnabled(c);
            if (c)
                s->setValue(int((std::log10(std::max(0.01, c->screenZoom())) + 2) / 3.806 * 1000));
        });
        return s;
    };
    auto label = [this](QWidget* in) {
        auto* l = new QLabel(in);
        l->setTextFormat(Qt::RichText);
        return l;
    };
    auto percent = [](CanvasView* c) { return QString::number(c->screenZoom() * 100, 'f', 1) + "%"; };
    auto toolIcon = [this] { return Icons::get(m_toolBox->currentEntry().iconPath); };

    switch (style) {
    case UiStyle::Krita: {
        left->addWidget(commandButton(m_statusLeft, common("sel-shown"), "Select/Edit in Quick Mask Mode", "Show the selection as a mask you can paint on", 17));
        auto* brush = label(m_statusLeft);
        brush->setMinimumWidth(450);
        left->addWidget(brush);
        auto* profile = label(m_statusLeft);
        left->addWidget(profile);
        left->addStretch();
        auto* size = label(m_statusStrip);
        size->setStyleSheet("background: #333333; padding: 2px 5px;");
        right->addWidget(size);
        auto* dial = new AngleDial(m_statusStrip);
        connect(dial, &AngleDial::angleEdited, this, [view](double a) {
            if (CanvasView* c = view())
                c->setRotation(a);
        });
        right->addWidget(dial);
        auto* fit = new QToolButton(m_statusStrip);
        fit->setPopupMode(QToolButton::InstantPopup);
        fit->setAutoRaise(true);
        fit->setStyleSheet("QToolButton::menu-indicator { image: none; }");
        auto* zm = new QMenu(fit);
        for (const char* id : {"View/Fit on Screen", "View/100%", "View/200%", "View/Zoom In", "View/Zoom Out"})
            if (QAction* a = Shortcuts::findCommand(id))
                zm->addAction(a);
        fit->setMenu(zm);
        fit->setMinimumWidth(104);
        right->addWidget(fit);
        right->addWidget(zoomSlider(78));
        right->addWidget(commandButton(m_statusStrip, common("chooser"), "Keys/Screen Mode", "Show the canvas only", 17));
        m_stripRefresh.push_back([=] {
            CanvasView* c = view();
            Document* d = c ? c->document() : nullptr;
            brush->setText(m_settings.tip.name.isEmpty() ? toolInfo(m_toolBox->currentTool()).name : m_settings.tip.name.toHtmlEscaped());
            profile->setText(!d ? QString() : QString("%1/Alpha (%2-bit %3/channel)&nbsp; %4").arg(Channels::modeName(Channels::setup(d).mode)).arg(Channels::setup(d).depth)
                                                  .arg(Channels::setup(d).depth == 32 ? "float" : "integer", ColorProfiles::describe(Channels::setup(d).icc).toHtmlEscaped()));
            size->setVisible(d);
            if (d)
                size->setText(QString("%L1 x %L2 (%3)").arg(d->width()).arg(d->height()).arg(mebibytes(d)));
            dial->setVisible(c);
            fit->setVisible(c);
            if (c) {
                dial->setAngle(c->rotation());
                fit->setText("Zoom (" + percent(c) + ")");
            }
        });
        break;
    }
    case UiStyle::Gimp: {
        auto* pos = label(m_statusLeft);
        pos->setMinimumWidth(84);
        left->addWidget(pos);
        auto* unit = label(m_statusLeft);
        left->addWidget(unit);
        auto* angle = label(m_statusLeft);
        left->addWidget(angle);
        auto* zoom = label(m_statusLeft);
        zoom->setMinimumWidth(60);
        left->addWidget(zoom);
        auto* what = label(m_statusLeft);
        left->addWidget(what);
        left->addStretch();
        right->addWidget(zoomSlider(90));
        m_cursorLabel = pos;
        m_stripRefresh.push_back([=] {
            CanvasView* c = view();
            Document* d = c ? c->document() : nullptr;
            unit->setText(d ? "px" : "");
            angle->setText(c && c->rotation() != 0 ? QString::number(c->rotation(), 'f', 1) + "°" : QString());
            zoom->setText(c ? percent(c) : QString());
            what->setText(d ? (d->activeLayer() ? d->activeLayer()->name.toHtmlEscaped() : d->displayName().toHtmlEscaped()) + " (" + mebibytes(d) + ")" : QString());
        });
        break;
    }
    case UiStyle::PaintNet: {
        auto* pic = new QLabel(m_statusLeft);
        left->addWidget(pic);
        auto* hint = label(m_statusLeft);
        left->addWidget(hint);
        left->addStretch();
        auto pair = [this, right, label](const char* pic2, int width) {
            auto* i = new QLabel(m_statusStrip);
            i->setPixmap(Icons::get(common(pic2)).pixmap(QSize(17, 17)));
            right->addWidget(i);
            auto* l = label(m_statusStrip);
            l->setMinimumWidth(width);
            right->addWidget(l);
            return l;
        };
        auto* size = pair("page-size", 90);
        auto* pos = pair("cursor-pos", 88);
        auto* unit = label(m_statusStrip);
        unit->setText("px");
        right->addWidget(unit);
        auto* zoom = label(m_statusStrip);
        zoom->setMinimumWidth(46);
        zoom->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        right->addWidget(zoom);
        right->addWidget(commandButton(m_statusStrip, common("fit"), "View/Fit on Screen", "Fit to the window", 17));
        right->addWidget(commandButton(m_statusStrip, common("zoom-out"), "View/Zoom Out", "Zoom out", 17));
        right->addWidget(zoomSlider(110));
        right->addWidget(commandButton(m_statusStrip, common("zoom-in"), "View/Zoom In", "Zoom in", 17));
        right->addSpacing(12);
        m_cursorLabel = pos;
        m_stripRefresh.push_back([=] {
            CanvasView* c = view();
            Document* d = c ? c->document() : nullptr;
            pic->setPixmap(toolIcon().pixmap(QSize(15, 15)));
            hint->setText(toolHint(m_toolBox->currentTool()).remove("<b>").remove("</b>"));
            size->setText(d ? QString("%1 × %2").arg(d->width()).arg(d->height()) : QString());
            zoom->setText(c ? percent(c) : QString());
        });
        break;
    }
    case UiStyle::Affinity: {
        left->setSpacing(1);
        // The open pictures as pages.
        auto turn = [this](const char* pic, const QString& tip, std::function<int(int, int)> to) {
            auto* b = plainButton(m_statusLeft, Icons::get(common(pic)), tip, 11);
            connect(b, &QToolButton::clicked, this, [this, to] {
                const int n = m_tabs->count();
                if (n > 0)
                    m_tabs->setCurrentIndex(std::clamp(to(m_tabs->currentIndex(), n), 0, n - 1));
            });
            m_stripRefresh.push_back([this, b, to] {
                const int n = m_tabs->count(), i = m_tabs->currentIndex();
                b->setEnabled(n > 0 && std::clamp(to(i, n), 0, n - 1) != i);
            });
            return b;
        };
        left->addWidget(turn("first", "First document", [](int, int) { return 0; }));
        left->addWidget(turn("prev", "Previous document", [](int i, int) { return i - 1; }));
        auto* page = label(m_statusLeft);
        page->setFixedWidth(78);
        page->setAlignment(Qt::AlignCenter);
        left->addWidget(page);
        left->addWidget(turn("next", "Next document", [](int i, int) { return i + 1; }));
        left->addWidget(turn("last", "Last document", [](int, int n) { return n - 1; }));
        left->addWidget(commandButton(m_statusLeft, common("documents"), "Window/Layer Comps", "Layer Comps", 13));
        left->addWidget(commandButton(m_statusLeft, common("copy"), "Window/Arrange/New Window", "Another view of the document", 13));
        left->addSpacing(14);
        auto* hint = label(m_statusLeft);
        left->addWidget(hint);
        left->addStretch();
        auto* pos = label(m_statusStrip);
        pos->setMinimumWidth(80);
        right->addWidget(pos);
        m_cursorLabel = pos;
        m_stripRefresh.push_back([=] {
            const int n = m_tabs->count();
            page->setText(n ? QString("%1 of %2").arg(m_tabs->currentIndex() + 1).arg(n) : QString());
            hint->setText(toolHint(m_toolBox->currentTool()));
        });
        break;
    }
    default:
        break;
    }
    statusBar()->insertWidget(0, m_statusLeft, 1);
    m_statusLeft->show();
    statusBar()->addPermanentWidget(m_statusStrip);
    m_statusStrip->show();
}
