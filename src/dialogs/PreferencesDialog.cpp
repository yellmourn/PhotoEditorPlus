#include "dialogs/PreferencesDialog.h"

#include "dialogs/ColorPickerDialog.h"

#include <QCheckBox>
#include <QComboBox>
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

#include <algorithm>

QStringList PreferencesDialog::pageNames()
{
    return {"General", "Interface", "Tools", "File Handling", "Performance", "Scratch Disks",
            "Cursors", "Transparency", "Units & Rulers", "Guides & Grid", "Plug-ins", "Type"};
}

PreferencesDialog::PreferencesDialog(QWidget* parent, int page)
    : QDialog(parent), m_prefs(Preferences::get())
{
    setWindowTitle("Preferences");
    resize(780, 520);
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
    addCheck(f, "Show tool tips", &Prefs::showToolTips);
    addCheck(f, "Show transformation values", &Prefs::showTransformValues);
    f->addRow(new QLabel("<i>Some parts of the window update their colors and font size the next time the app starts.</i>", this));

    f = addPage("Tools");
    addCheck(f, "Use Shift key for tool switch", &Prefs::useShiftForToolSwitch);
    addCheck(f, "Overscroll (scroll the image past its edges)", &Prefs::overscroll);

    f = addPage("File Handling");
    addCheck(f, "Use lower case file extensions", &Prefs::lowerCaseExtension);
    addCombo(f, "Maximize PSD and PSB File Compatibility:", {"Always", "Ask", "Never"}, &Prefs::maximizeCompatibility);
    addSpin(f, "Recent file list contains:", &Prefs::recentFiles, 0, 100, " files");
    addCheck(f, "Save in background", &Prefs::saveInBackground);
    addSpin(f, "Automatically save recovery information every:", &Prefs::autoSaveMinutes, 0, 60, " minutes");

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
        edit->setPlaceholderText("Additional plug-ins folder (for .8bf filters, coming in a later step)");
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

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::RestoreDefaults, this);
    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        Preferences::instance()->set(m_prefs);
        accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(buttons->button(QDialogButtonBox::RestoreDefaults), &QPushButton::clicked, this, [this] {
        m_prefs = Prefs();
        load();
    });

    connect(m_list, &QListWidget::currentRowChanged, m_pages, &QStackedWidget::setCurrentIndex);
    m_list->setCurrentRow(std::clamp(page, 0, m_list->count() - 1));
    auto* top = new QHBoxLayout;
    top->addWidget(m_list);
    top->addWidget(m_pages, 1);
    auto* lay = new QVBoxLayout(this);
    lay->addLayout(top, 1);
    lay->addWidget(buttons);
    load();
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

void PreferencesDialog::buildPerformance(QFormLayout* f)
{
    const qint64 total = Preferences::installedMemoryMB();
    auto* avail = new QLabel(QString("%1 MB").arg(total), this);
    auto* ideal = new QLabel(QString("%1–%2 MB").arg(total * 55 / 100).arg(total * 80 / 100), this);
    f->addRow("Installed RAM:", avail);
    f->addRow("Ideal Range:", ideal);
    auto* row = new QHBoxLayout;
    auto* slider = new QSlider(Qt::Horizontal, this);
    slider->setRange(10, 100);
    auto* mb = new QSpinBox(this);
    mb->setRange(int(total / 10), int(total));
    mb->setSuffix(" MB");
    auto* pct = new QLabel(this);
    row->addWidget(mb);
    row->addWidget(slider, 1);
    row->addWidget(pct);
    f->addRow("Let PhotoEditorPlus Use:", row);
    auto sync = [this, slider, mb, pct, total] {
        QSignalBlocker b1(slider), b2(mb);
        slider->setValue(m_prefs.memoryPercent);
        mb->setValue(int(total * m_prefs.memoryPercent / 100));
        pct->setText(QString("%1%").arg(m_prefs.memoryPercent));
    };
    m_loaders.push_back(sync);
    connect(slider, &QSlider::valueChanged, this, [this, sync](int v) { m_prefs.memoryPercent = v; sync(); });
    connect(mb, &QSpinBox::valueChanged, this, [this, sync, total](int v) {
        m_prefs.memoryPercent = std::clamp(int(qint64(v) * 100 / std::max<qint64>(1, total)), 10, 100);
        sync();
    });
    f->addRow(new QLabel("<i>Images that would need more memory than this are refused when opening, "
                         "instead of slowing the computer down.</i>", this));
    addSpin(f, "History States:", &Prefs::historyStates, 1, 1000);
    addSpin(f, "Cache Levels:", &Prefs::cacheLevels, 1, 8);
    addCombo(f, "Cache Tile Size:", {"128K", "256K", "512K", "1024K"}, nullptr);
    {
        auto* combo = qobject_cast<QComboBox*>(f->itemAt(f->rowCount() - 1, QFormLayout::FieldRole)->widget());
        const int sizes[] = {128, 256, 512, 1024};
        auto s2 = [this, combo, sizes] {
            QSignalBlocker b(combo);
            for (int i = 0; i < 4; ++i)
                if (sizes[i] == m_prefs.cacheTileKB)
                    combo->setCurrentIndex(i);
        };
        m_loaders.push_back(s2);
        connect(combo, &QComboBox::currentIndexChanged, this, [this, sizes](int i) { m_prefs.cacheTileKB = sizes[i]; });
    }
    auto* presets = new QHBoxLayout;
    auto preset = [this, presets](const QString& name, int levels, int tile) {
        auto* b = new QPushButton(name, this);
        connect(b, &QPushButton::clicked, this, [this, levels, tile] {
            m_prefs.cacheLevels = levels;
            m_prefs.cacheTileKB = tile;
            load();
        });
        presets->addWidget(b);
    };
    preset("Web / UI Design", 2, 128);
    preset("Default / Photos", 4, 1024);
    preset("Huge Pixel Dimensions", 6, 1024);
    f->addRow("Cache Presets:", presets);
    f->addRow(new QLabel("<i>More history states use more memory. Bigger tiles suit large images; "
                         "the tile size is used for newly opened documents.</i>", this));
    addCheck(f, "Use Graphics Processor (for smooth zooming)", &Prefs::useGpu);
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
