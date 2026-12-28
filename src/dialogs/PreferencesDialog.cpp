#include "gpu/GpuDevice.h"
#include "dialogs/PreferencesDialog.h"

#include "dialogs/ColorPickerDialog.h"

#include <QAbstractButton>
#include <QCheckBox>
#include <QEvent>
#include <QGridLayout>
#include <QGroupBox>
#include <QIntValidator>
#include <QSettings>
#include <QStyle>
#include <QComboBox>
#include <QStandardItemModel>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSlider>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QToolButton>
#include <QVBoxLayout>

#include "LocalModelsPage.h"

#include <algorithm>

QStringList PreferencesDialog::pageNames()
{
    return {"General", "Interface", "Tools", "File Handling", "Performance", "Scratch Disks",
            "Cursors", "Transparency", "Units & Rulers", "Guides & Grid", "Plug-ins", "Type", "Local Models"};
}

PreferencesDialog::PreferencesDialog(QWidget* parent, int page)
    : QDialog(parent), m_prefs(Preferences::get())
{
    setWindowTitle("Preferences");
    resize(1080, 620);
    m_list = new QListWidget(this);
    m_list->setFixedWidth(170);
    m_list->setStyleSheet("QListWidget::item { padding: 4px 6px; }");
    m_pages = new QStackedWidget(this);

    QFormLayout* f = addPage("General");
    addCombo(f, "Image Interpolation:", {"Nearest Neighbor (hard edges)", "Bilinear", "Bicubic (smooth gradients)"},
             &Prefs::interpolation);
    addCheck(f, "Show the Home screen when no documents are open", &Prefs::showHomeOnLaunch);
    addCheck(f, "Zoom with scroll wheel", &Prefs::zoomWithWheel);
    addCheck(f, "Zoom clicked point to center", &Prefs::zoomToClicked);
    addCheck(f, "Resize image during place/paste", &Prefs::resizeOnPaste);
    addCheck(f, "Beep when done", &Prefs::beepWhenDone);

    f = addPage("Interface");
    addCombo(f, "Color Theme:", {"Darkest", "Dark", "Medium Gray", "Light Gray"}, &Prefs::theme);
    addCombo(f, "UI Font Size:", {"Small", "Medium", "Large"}, &Prefs::uiScale);
    addCheck(f, "Larger buttons for touch screens (complete after a restart)", &Prefs::touchUi);
    addCombo(f, "Workspace style:", {"Standard", "GIMP style", "Krita style", "Affinity style", "Paint.NET style"}, &Prefs::uiStyle);
    f->addRow(new QLabel("<i>The workspace style lays out the menus, panels and keyboard shortcuts like another editor. "
                         "Each style keeps its own shortcut changes.</i>", this));
    addCheck(f, "Show tool tips", &Prefs::showToolTips);
    addCheck(f, "Show transformation values", &Prefs::showTransformValues);
    f->addRow(new QLabel("<i>Some parts of the window update their colors and font size the next time the app starts.</i>", this));

    addCheck(f, "Look for a new version once a day (Help > Check for Updates)", &Prefs::checkUpdates);
    addCheck(f, "After a crash, ask whether to send a report", &Prefs::askCrashReports);

    f = addPage("Tools");
    addCheck(f, "Use Shift key for tool switch", &Prefs::useShiftForToolSwitch);
    addCheck(f, "Overscroll (scroll the image past its edges)", &Prefs::overscroll);
    addCombo(f, "Pen tablet driver:", {"Windows Ink (recommended)", "Wintab (older tablet drivers)"}, &Prefs::tabletDriver);
    f->addRow(new QLabel("<i>Pick Wintab if pen pressure does not work with your tablet. Takes effect the next time the app starts.</i>", this));
    addCombo(f, "Pen pressure response:", {"Soft (light touch paints more)", "Normal", "Firm (press harder)"},
             &Prefs::penPressureCurve);
    addCheck(f, "Use the pen's eraser end to switch to the Eraser tool", &Prefs::penEraserSwitch);
    addCheck(f, "Pen side button opens the canvas menu (like a right-click)", &Prefs::penBarrelRightClick);
    addCheck(f, "Touch gestures (two fingers move and zoom the canvas)", &Prefs::touchGestures);
    addCheck(f, "Two fingers also turn the canvas", &Prefs::touchRotate);
    addCheck(f, "Two-finger tap = undo, three-finger tap = redo", &Prefs::touchUndo);
    addCheck(f, "One finger only moves the canvas (I draw with a pen)", &Prefs::fingerMoves);

    f = addPage("File Handling");
    addCheck(f, "Use lower case file extensions", &Prefs::lowerCaseExtension);
    addCombo(f, "Maximize PSD and PSB File Compatibility:", {"Always", "Ask", "Never"}, &Prefs::maximizeCompatibility);
    addSpin(f, "Recent file list contains:", &Prefs::recentFiles, 0, 100, " files");
    addCheck(f, "Save in background", &Prefs::saveInBackground);
    addSpin(f, "Automatically save recovery information every:", &Prefs::autoSaveMinutes, 0, 60, " minutes");
    addCheck(f, "Keep earlier versions of files when saving (File > Version History)", &Prefs::keepVersions);
    addSpin(f, "Space for earlier versions, at most:", &Prefs::versionsMaxGB, 1, 500, " GB");

    f = addPage("Performance");
    buildPerformance(f);

    f = addPage("Scratch Disks");
    buildScratchDisks(f);

    f = addPage("Cursors");
    addCombo(f, "Painting Cursors:", {"Standard", "Precise", "Normal Brush Tip", "Full Size Brush Tip"}, &Prefs::paintCursor);
    addCheck(f, "Show crosshair in brush tip", &Prefs::crosshairInBrush);
    addCombo(f, "Other Cursors:", {"Standard", "Precise"}, &Prefs::otherCursor);
    f->addRow(new QLabel("<i>Caps Lock switches painting cursors to Precise while it's on.</i>", this));

    f = addPage("Transparency");
    addCombo(f, "Grid Size:", {"None", "Small", "Medium", "Large"}, &Prefs::checkerSize);
    addCombo(f, "Grid Colors:", {"Light", "Medium", "Dark"}, &Prefs::checkerColors);

    f = addPage("Units & Rulers");
    addCombo(f, "Rulers:", {"Pixels", "Inches", "Centimeters", "Millimeters", "Points", "Picas", "Percent"}, &Prefs::rulerUnits);
    addCombo(f, "Type:", {"Points", "Pixels", "Millimeters"}, &Prefs::typeUnits);

    f = addPage("Guides & Grid");
    addColor(f, "Guide Color:", &Prefs::guideColor);
    addCombo(f, "Guide Style:", {"Lines", "Dashed Lines"}, &Prefs::guideStyle);
    addColor(f, "Grid Color:", &Prefs::gridColor);
    addCombo(f, "Grid Style:", {"Lines", "Dashed Lines", "Dots"}, &Prefs::gridStyle);
    addSpin(f, "Gridline Every:", &Prefs::gridEvery, 1, 10000);
    addCombo(f, "Grid Units:", {"Pixels", "Inches", "Centimeters", "Millimeters", "Percent"}, &Prefs::gridUnits);
    addSpin(f, "Subdivisions:", &Prefs::gridSubdivisions, 1, 100);
    addColor(f, "Smart Guides Color:", &Prefs::smartGuideColor);

    f = addPage("Plug-ins");
    {
        auto* row = new QHBoxLayout;
        auto* edit = new QLineEdit(this);
        edit->setPlaceholderText("Folder with .8bf filter plug-ins (restart to load them)");
        auto* browse = new QPushButton("Choose…", this);
        row->addWidget(edit, 1);
        row->addWidget(browse);
        f->addRow("Folder:", row);
        m_loaders.push_back([this, edit] { edit->setText(m_prefs.pluginFolder); });
        connect(edit, &QLineEdit::textChanged, this, [this](const QString& t) { m_prefs.pluginFolder = t; });
        connect(browse, &QPushButton::clicked, this, [this, edit] {
            const QString d = QFileDialog::getExistingDirectory(this, "Plug-ins Folder", edit->text());
            if (!d.isEmpty())
                edit->setText(d);
        });
    }

    f = addPage("Type");
    addCheck(f, "Use smart quotes", &Prefs::smartQuotes);
    addCheck(f, "Show font names in English", &Prefs::fontNamesInEnglish);
    addCombo(f, "Font Preview Size:", {"Small", "Medium", "Large", "Extra Large"}, &Prefs::fontPreviewSize);

    f = addPage("Local Models");
    {
        // Offline AI: its own layout, filling the page.
        QWidget* page = m_pages->widget(m_pages->count() - 1);
        auto* outer = static_cast<QVBoxLayout*>(page->layout());
        auto* lm = new LocalModelsPage(&m_prefs, page);
        outer->insertWidget(1, lm, 1);
        outer->removeItem(outer->itemAt(outer->count() - 1));
        m_loaders.push_back([lm] { lm->load(); });
        connect(lm, &LocalModelsPage::packsChanged, this, [] { emit Preferences::instance()->changed(); });
    }

    // Right-hand buttons: OK, Cancel, Prev, Next (and Restore Defaults at the bottom).
    auto* ok = new QPushButton("OK", this);
    ok->setDefault(true);
    auto* cancel = new QPushButton("Cancel", this);
    auto* prev = new QPushButton("Prev", this);
    auto* next = new QPushButton("Next", this);
    auto* reset = new QPushButton("Reset All", this);
    reset->setToolTip("Restore every preference to its default value");
    auto* side = new QVBoxLayout;
    for (QPushButton* b : {ok, cancel, prev, next}) {
        b->setMinimumWidth(84);
        side->addWidget(b);
    }
    side->addStretch();
    side->addWidget(reset);
    connect(ok, &QPushButton::clicked, this, [this] {
        Preferences::instance()->set(m_prefs);
        accept();
    });
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(reset, &QPushButton::clicked, this, [this] {
        m_prefs = Prefs();
        load();
    });
    auto step = [this](int dir) {
        int r = m_list->currentRow();
        for (int i = 0; i < m_list->count(); ++i) {
            r = (r + dir + m_list->count()) % m_list->count();
            if (!m_list->item(r)->isHidden())
                break;
        }
        m_list->setCurrentRow(r);
    };
    connect(prev, &QPushButton::clicked, this, [step] { step(-1); });
    connect(next, &QPushButton::clicked, this, [step] { step(1); });

    auto* search = new QLineEdit(this);
    search->setPlaceholderText("Search Preferences");
    search->setClearButtonEnabled(true);
    search->setFixedWidth(260);
    connect(search, &QLineEdit::textChanged, this, &PreferencesDialog::filterPages);
    auto* searchRow = new QHBoxLayout;
    searchRow->addStretch();
    searchRow->addWidget(search);

    connect(m_list, &QListWidget::currentRowChanged, m_pages, &QStackedWidget::setCurrentIndex);
    m_list->setCurrentRow(std::clamp(page, 0, m_list->count() - 1));
    auto* top = new QHBoxLayout;
    top->addWidget(m_list);
    top->addWidget(m_pages, 1);
    top->addLayout(side);
    auto* lay = new QVBoxLayout(this);
    lay->addLayout(searchRow);
    lay->addLayout(top, 1);
    load();
}

void PreferencesDialog::filterPages(const QString& text)
{
    const QString t = text.trimmed();
    int first = -1;
    for (int i = 0; i < m_list->count(); ++i) {
        bool hit = t.isEmpty() || m_list->item(i)->text().contains(t, Qt::CaseInsensitive);
        QWidget* pg = m_pages->widget(i);
        for (QLabel* l : pg->findChildren<QLabel*>())
            hit = hit || l->text().contains(t, Qt::CaseInsensitive);
        for (QAbstractButton* b : pg->findChildren<QAbstractButton*>())
            hit = hit || b->text().contains(t, Qt::CaseInsensitive);
        for (QGroupBox* g : pg->findChildren<QGroupBox*>())
            hit = hit || g->title().contains(t, Qt::CaseInsensitive);
        m_list->item(i)->setHidden(!hit);
        if (hit && first < 0)
            first = i;
    }
    if (first >= 0 && m_list->item(m_list->currentRow())->isHidden())
        m_list->setCurrentRow(first);
}

void PreferencesDialog::describe(QWidget* w, const QString& text)
{
    w->setProperty("pepDescription", text);
    w->installEventFilter(this);
}

bool PreferencesDialog::eventFilter(QObject* o, QEvent* e)
{
    if (m_desc && (e->type() == QEvent::Enter || e->type() == QEvent::Leave)) {
        const QString d = o->property("pepDescription").toString();
        if (!d.isEmpty())
            m_desc->setText(e->type() == QEvent::Enter ? d : QString());
    }
    return QDialog::eventFilter(o, e);
}

QFormLayout* PreferencesDialog::addPage(const QString& name)
{
    new QListWidgetItem(name, m_list);
    auto* w = new QWidget(m_pages);
    auto* outer = new QVBoxLayout(w);
    auto* title = new QLabel("<b>" + name + "</b>", w);
    outer->addWidget(title);
    auto* f = new QFormLayout;
    f->setLabelAlignment(Qt::AlignRight);
    outer->addLayout(f);
    outer->addStretch();
    m_pages->addWidget(w);
    return f;
}

void PreferencesDialog::addCheck(QFormLayout* f, const QString& label, bool Prefs::*field)
{
    auto* c = new QCheckBox(label, this);
    f->addRow(c);
    m_loaders.push_back([this, c, field] { c->setChecked(m_prefs.*field); });
    connect(c, &QCheckBox::toggled, this, [this, field](bool on) { m_prefs.*field = on; });
}

void PreferencesDialog::addSpin(QFormLayout* f, const QString& label, int Prefs::*field, int min, int max, const QString& suffix)
{
    auto* s = new QSpinBox(this);
    s->setRange(min, max);
    s->setSuffix(suffix);
    s->setMinimumWidth(110);
    s->setMaximumWidth(160);
    f->addRow(label, s);
    m_loaders.push_back([this, s, field] { s->setValue(m_prefs.*field); });
    connect(s, &QSpinBox::valueChanged, this, [this, field](int v) { m_prefs.*field = v; });
}

void PreferencesDialog::addCombo(QFormLayout* f, const QString& label, const QStringList& items, int Prefs::*field)
{
    auto* c = new QComboBox(this);
    c->addItems(items);
    c->setMaximumWidth(280);
    f->addRow(label, c);
    if (!field)
        return;
    m_loaders.push_back([this, c, field] { c->setCurrentIndex(m_prefs.*field); });
    connect(c, &QComboBox::currentIndexChanged, this, [this, field](int i) { m_prefs.*field = i; });
}

void PreferencesDialog::addColor(QFormLayout* f, const QString& label, QColor Prefs::*field)
{
    auto* b = new QToolButton(this);
    b->setFixedSize(60, 22);
    auto paint = [this, b, field] {
        QPixmap pm(54, 16);
        pm.fill(m_prefs.*field);
        b->setIcon(pm);
        b->setIconSize(pm.size());
    };
    f->addRow(label, b);
    m_loaders.push_back(paint);
    connect(b, &QToolButton::clicked, this, [this, field, paint] {
        const QColor c = ColorPickerDialog::getColor(m_prefs.*field, this, "Choose a Color");
        if (c.isValid()) {
            m_prefs.*field = c;
            paint();
        }
    });
}

namespace {
// Name and maker of the main graphics card, as Windows lists it.
QString detectGpu()
{
#ifdef Q_OS_WIN
    QSettings reg("HKEY_LOCAL_MACHINE\\SYSTEM\\CurrentControlSet\\Control\\Class\\"
                  "{4d36e968-e325-11ce-bfc1-08002be10318}",
                  QSettings::Registry64Format);
    QString fallback;
    for (const QString& g : reg.childGroups()) {
        if (g.size() != 4 || !g.at(0).isDigit())
            continue;
        const QString name = reg.value(g + "/DriverDesc").toString();
        const QString maker = reg.value(g + "/ProviderName").toString();
        if (name.isEmpty())
            continue;
        const QString full = maker.isEmpty() ? name : QString("%1 (%2)").arg(name, maker);
        if (name.contains("Basic", Qt::CaseInsensitive) || name.contains("Virtual", Qt::CaseInsensitive)) {
            if (fallback.isEmpty())
                fallback = full;
            continue;
        }
        return full;
    }
    if (!fallback.isEmpty())
        return fallback;
#endif
    return "Not detected";
}
} // namespace

void PreferencesDialog::buildPerformance(QFormLayout* f)
{
    // This page has its own layout (boxes side by side), so it fills the page instead of the form.
    QWidget* page = m_pages->widget(m_pages->count() - 1);
    auto* outer = static_cast<QVBoxLayout*>(page->layout());
    auto* body = new QWidget(page);
    outer->insertWidget(1, body, 1);
    outer->removeItem(outer->itemAt(outer->count() - 1)); // drop the stretch: the description box fills down
    (void)f;
    auto* v = new QVBoxLayout(body);
    v->setContentsMargins(0, 0, 0, 0);

    // --- Memory Usage
    const qint64 total = Preferences::installedMemoryMB();
    auto* mem = new QGroupBox("Memory Usage", body);
    auto* mg = new QGridLayout(mem);
    mg->setColumnStretch(0, 1);
    mg->setColumnStretch(3, 1);
    auto rightLabel = [mem](const QString& t) {
        auto* l = new QLabel(t, mem);
        l->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        return l;
    };
    mg->addWidget(rightLabel("Available RAM:"), 0, 1);
    mg->addWidget(new QLabel(QString("%1 MB").arg(total), mem), 0, 2);
    mg->addWidget(rightLabel("Ideal Range:"), 1, 1);
    mg->addWidget(new QLabel(QString("%1-%2 MB").arg(total * 55 / 100).arg(total * 72 / 100), mem), 1, 2);
    auto* useLabel = rightLabel("Let PhotoEditorPlus Use:");
    mg->addWidget(useLabel, 2, 1);
    auto* mbRow = new QHBoxLayout;
    auto* mb = new QSpinBox(mem);
    mb->setButtonSymbols(QAbstractSpinBox::NoButtons);
    mb->setRange(int(total / 10), int(total));
    mb->setFixedWidth(64);
    auto* pct = new QLabel(mem);
    mbRow->addWidget(mb);
    mbRow->addWidget(pct);
    mbRow->addStretch();
    mg->addLayout(mbRow, 2, 2);
    auto* sliderRow = new QHBoxLayout;
    auto* minus = new QToolButton(mem);
    minus->setText("−");
    minus->setAutoRaise(true);
    auto* slider = new QSlider(Qt::Horizontal, mem);
    slider->setRange(10, 100);
    slider->setTickPosition(QSlider::TicksBelow);
    slider->setTickInterval(10);
    slider->setMinimumWidth(170);
    auto* plus = new QToolButton(mem);
    plus->setText("+");
    plus->setAutoRaise(true);
    sliderRow->addStretch();
    sliderRow->addWidget(minus);
    sliderRow->addWidget(slider);
    sliderRow->addWidget(plus);
    sliderRow->addStretch();
    mg->addLayout(sliderRow, 3, 0, 1, 4);
    auto sync = [this, slider, mb, pct, total] {
        QSignalBlocker b1(slider), b2(mb);
        slider->setValue(m_prefs.memoryPercent);
        mb->setValue(int(total * m_prefs.memoryPercent / 100));
        pct->setText(QString("MB (%1%)").arg(m_prefs.memoryPercent));
    };
    m_loaders.push_back(sync);
    connect(slider, &QSlider::valueChanged, this, [this, sync](int val) { m_prefs.memoryPercent = val; sync(); });
    connect(mb, &QSpinBox::valueChanged, this, [this, sync, total](int val) {
        m_prefs.memoryPercent = std::clamp(int(qint64(val) * 100 / std::max<qint64>(1, total)), 10, 100);
        sync();
    });
    connect(minus, &QToolButton::clicked, slider, [slider] { slider->setValue(slider->value() - 1); });
    connect(plus, &QToolButton::clicked, slider, [slider] { slider->setValue(slider->value() + 1); });
    const QString memDesc = "How much of the computer's memory PhotoEditorPlus may use. Images that would need more "
                            "than this are refused when opening, instead of slowing the whole computer down. "
                            "Changes take effect the next time the app starts.";
    for (QWidget* w : {static_cast<QWidget*>(mb), static_cast<QWidget*>(slider), static_cast<QWidget*>(useLabel)})
        describe(w, memDesc);

    // --- Graphics Processor Settings
    auto* gpu = new QGroupBox("Graphics Processor Settings", body);
    auto* gv = new QVBoxLayout(gpu);
    gv->addWidget(new QLabel("Detected Graphics Processor:", gpu));
    QString detected = detectGpu();
    if (detected == "Not detected" && Gpu::activeApi() != Gpu::Api::Off && Gpu::rhi())
        detected = Gpu::deviceDescription();
    auto* gpuName = new QLabel(detected, gpu);
    gpuName->setStyleSheet("font-size: 8pt;");
    gv->addWidget(gpuName);
    gv->addSpacing(8);
    // Which graphics system draws the canvas and does the GPU image work.
    auto* apiRow = new QHBoxLayout;
    apiRow->addWidget(new QLabel("Use Graphics Processor:", gpu));
    auto* api = new QComboBox(gpu);
    for (int i = 0; i <= 5; ++i)
        api->addItem(Gpu::apiName(Gpu::Api(i)), i);
#ifndef Q_OS_WIN
    for (int i : {1, 2}) // DirectX is Windows only
        if (auto* m = qobject_cast<QStandardItemModel*>(api->model()))
            m->item(i)->setEnabled(false);
#endif
    apiRow->addWidget(api, 1);
    gv->addLayout(apiRow);
    auto* inUse = new QLabel(gpu);
    inUse->setWordWrap(true);
    inUse->setStyleSheet("font-size: 8pt;");
    gv->addWidget(inUse);
    auto showInUse = [inUse] {
        const Gpu::Api a = Gpu::activeApi();
        if (!Gpu::compiledIn())
            inUse->setText("This build draws with the processor only.");
        else if (a == Gpu::Api::Off)
            inUse->setText("In use: none (the processor draws everything).");
        else {
            const QString dev = Gpu::rhi() ? Gpu::deviceDescription() : QString();
            inUse->setText("In use: " + Gpu::apiName(a) + (dev.isEmpty() ? QString() : " on " + dev));
        }
    };
    m_loaders.push_back([this, api, showInUse] {
        api->setCurrentIndex(std::clamp(m_prefs.gpuApi, 0, 5));
        showInUse();
    });
    connect(api, &QComboBox::currentIndexChanged, this, [this, api](int) { m_prefs.gpuApi = api->currentData().toInt(); });
    describe(api, "Which graphics system the graphics card is used through. Automatic picks the best one that works on "
                  "this PC (DirectX 11 first on Windows). Try another one if the canvas looks wrong, flickers or lags; "
                  "Off draws everything with the processor. If a start ever stops while the graphics card is being "
                  "set up, that system is left out next time (pick it again here to retry). The change applies at once.");
    auto* adv = new QPushButton("Advanced Settings…", gpu);
    auto* advRow = new QHBoxLayout;
    advRow->addWidget(adv);
    advRow->addStretch();
    gv->addLayout(advRow);
    gv->addStretch();
    describe(adv, "Fine-tune how the graphics card draws the canvas.");
    connect(api, &QComboBox::currentIndexChanged, adv, [adv, api](int) { adv->setEnabled(api->currentData().toInt() != 5); });
    connect(adv, &QPushButton::clicked, this, [this] {
        QDialog d(this);
        d.setWindowTitle("Advanced Graphics Processor Settings");
        auto* fl = new QFormLayout(&d);
        auto* mode = new QComboBox(&d);
        mode->addItems({"Basic", "Normal", "Advanced"});
        mode->setCurrentIndex(m_prefs.gpuDrawingMode);
        fl->addRow("Drawing Mode:", mode);
        auto* aa = new QCheckBox("Anti-alias Guides and Paths", &d);
        aa->setChecked(m_prefs.gpuAntialiasGuides);
        fl->addRow(aa);
        auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &d);
        connect(bb, &QDialogButtonBox::accepted, &d, &QDialog::accept);
        connect(bb, &QDialogButtonBox::rejected, &d, &QDialog::reject);
        fl->addRow(bb);
        if (d.exec() == QDialog::Accepted) {
            m_prefs.gpuDrawingMode = mode->currentIndex();
            m_prefs.gpuAntialiasGuides = aa->isChecked();
        }
    });

    auto* topRow = new QHBoxLayout;
    topRow->addWidget(mem, 3);
    topRow->addWidget(gpu, 2);
    v->addLayout(topRow);

    // --- History & Cache
    auto* hc = new QGroupBox("History && Cache", body);
    auto* hg = new QGridLayout(hc);
    hg->addWidget(new QLabel("Optimize Cache Levels and Tile Size for:", hc), 0, 0);
    auto* cacheLevels = new QComboBox(hc);
    auto* tile = new QComboBox(hc);
    const int sizes[] = {128, 256, 512, 1024};
    auto preset = [this](const QString& name, int levels, int tileKB, const QString& desc) {
        auto* b = new QPushButton(name, this);
        b->setMinimumWidth(220);
        connect(b, &QPushButton::clicked, this, [this, levels, tileKB] {
            m_prefs.cacheLevels = levels;
            m_prefs.cacheTileKB = tileKB;
            load();
        });
        describe(b, desc);
        return b;
    };
    hg->addWidget(preset("Web / UI Design", 2, 128,
                         "For documents with small pixel sizes and many layers, such as web and screen designs."),
                  1, 0);
    hg->addWidget(preset("Default / Photos", 4, 1024,
                         "For documents of moderate pixel size and few layers, such as photos."),
                  2, 0);
    hg->addWidget(preset("Huge Pixel Dimensions", 6, 1024,
                         "For documents with very large pixel sizes, such as panoramas and big scans."),
                  3, 0);
    hg->setColumnStretch(1, 1);

    auto addRight = [hc, hg](int row, const QString& label, QWidget* w) {
        auto* l = new QLabel(label, hc);
        l->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        hg->addWidget(l, row, 2);
        w->setFixedWidth(64);
        hg->addWidget(w, row, 3);
    };
    auto* history = new QComboBox(hc);
    history->setEditable(true);
    history->setValidator(new QIntValidator(1, 1000, history));
    for (int n : {1, 10, 20, 50, 100, 200, 500, 1000})
        history->addItem(QString::number(n));
    addRight(0, "History States:", history);
    for (int n = 1; n <= 8; ++n)
        cacheLevels->addItem(QString::number(n));
    addRight(1, "Cache Levels:", cacheLevels);
    for (int k : sizes)
        tile->addItem(QString("%1K").arg(k));
    addRight(2, "Cache Tile Size:", tile);
    auto* noteRow = new QHBoxLayout;
    auto* icon = new QLabel(hc);
    icon->setPixmap(style()->standardIcon(QStyle::SP_MessageBoxInformation).pixmap(22, 22));
    auto* note = new QLabel("Set Cache Levels to 2 or higher for\noptimum graphics processor performance.", hc);
    note->setStyleSheet("font-size: 8pt;");
    noteRow->addWidget(icon);
    noteRow->addWidget(note);
    hg->addLayout(noteRow, 3, 2, 1, 2);
    m_loaders.push_back([this, history, cacheLevels, tile, sizes] {
        QSignalBlocker b1(history), b2(cacheLevels), b3(tile);
        history->setEditText(QString::number(m_prefs.historyStates));
        cacheLevels->setCurrentIndex(std::clamp(m_prefs.cacheLevels, 1, 8) - 1);
        for (int i = 0; i < 4; ++i)
            if (sizes[i] == m_prefs.cacheTileKB)
                tile->setCurrentIndex(i);
    });
    connect(history, &QComboBox::currentTextChanged, this, [this](const QString& t) {
        bool okNum = false;
        const int n = t.toInt(&okNum);
        if (okNum)
            m_prefs.historyStates = std::clamp(n, 1, 1000);
    });
    connect(cacheLevels, &QComboBox::currentIndexChanged, this, [this](int i) { m_prefs.cacheLevels = i + 1; });
    connect(tile, &QComboBox::currentIndexChanged, this, [this, sizes](int i) { m_prefs.cacheTileKB = sizes[i]; });
    describe(history, "How many steps the History panel keeps for undo. More steps use more memory.");
    describe(cacheLevels, "How many reduced-size copies of the image are kept for fast drawing when zoomed out. "
                          "More levels make large images redraw faster but use more memory.");
    describe(tile, "The size of the pieces the image is processed in. Bigger tiles suit large images with few "
                   "layers; smaller tiles suit small images with many layers. Used for newly opened documents.");
    v->addWidget(hc);

    // --- Multithreaded compositing
    auto* mt = new QCheckBox("Multithreaded compositing", body);
    m_loaders.push_back([this, mt] { mt->setChecked(m_prefs.multithreadedCompositing); });
    connect(mt, &QCheckBox::toggled, this, [this](bool on) { m_prefs.multithreadedCompositing = on; });
    describe(mt, "Uses all processor cores to combine layers, which keeps painting and moving smooth. "
                 "Turn it off only if you see drawing glitches.");
    v->addWidget(mt);

    // --- Description (hover an option to read about it)
    auto* descBox = new QGroupBox("Description", body);
    auto* dv = new QVBoxLayout(descBox);
    m_desc = new QLabel(descBox);
    m_desc->setWordWrap(true);
    m_desc->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    dv->addWidget(m_desc);
    descBox->setMinimumHeight(120);
    v->addWidget(descBox, 1);
}

void PreferencesDialog::buildScratchDisks(QFormLayout* f)
{
    auto* list = new QListWidget(this);
    list->setMinimumHeight(160);
    auto fill = [this, list] {
        list->clear();
        for (const QStorageInfo& vol : QStorageInfo::mountedVolumes()) {
            if (!vol.isValid() || !vol.isReady() || vol.isReadOnly())
                continue;
            auto* item = new QListWidgetItem(QString("%1   (%2 GB free of %3 GB)")
                                                 .arg(vol.rootPath())
                                                 .arg(vol.bytesAvailable() / (1024 * 1024 * 1024))
                                                 .arg(vol.bytesTotal() / (1024 * 1024 * 1024)),
                                             list);
            item->setData(Qt::UserRole, vol.rootPath());
            item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
            const bool on = m_prefs.scratchDisks.isEmpty() ? list->count() == 1 : m_prefs.scratchDisks.contains(vol.rootPath());
            item->setCheckState(on ? Qt::Checked : Qt::Unchecked);
        }
    };
    m_loaders.push_back(fill);
    connect(list, &QListWidget::itemChanged, this, [this, list] {
        QStringList disks;
        for (int i = 0; i < list->count(); ++i)
            if (list->item(i)->checkState() == Qt::Checked)
                disks << list->item(i)->data(Qt::UserRole).toString();
        m_prefs.scratchDisks = disks;
    });
    f->addRow(list);
    f->addRow(new QLabel("<i>Drives the app may use for temporary files when memory runs short.</i>", this));
}

void PreferencesDialog::load()
{
    for (auto& f : m_loaders)
        f();
}
