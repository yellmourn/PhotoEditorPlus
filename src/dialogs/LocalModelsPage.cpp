#include "LocalModelsPage.h"

#include "SystemCheck.h"
#include "ai/AiCatalog.h"
#include "ai/AiClient.h"
#include "ai/AiPacks.h"
#include "dialogs/ModelTermsDialog.h"

#include <QApplication>
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonDocument>
#include <QLabel>
#include <QMessageBox>
#include <QProcess>
#include <QProgressBar>
#include <QPushButton>
#include <QSpinBox>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>

namespace {

QString sizeText(qint64 bytes)
{
    if (bytes >= 1024LL * 1024 * 1024)
        return QString::number(double(bytes) / (1024.0 * 1024 * 1024), 'f', 1) + " GB";
    return QString::number(std::max<qint64>(1, bytes / (1024 * 1024))) + " MB";
}

} // namespace

LocalModelsPage::LocalModelsPage(Prefs* prefs, QWidget* parent) : QWidget(parent), m_prefs(prefs)
{
    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(0, 0, 0, 0);
    m_status = new QLabel(this);
    m_status->setWordWrap(true);
    v->addWidget(m_status);

    // Hardware + engine side by side.
    auto* row = new QHBoxLayout;
    auto* hw = new QGroupBox("This PC", this);
    auto* hv = new QVBoxLayout(hw);
    m_hardware = new QLabel(hw);
    m_hardware->setWordWrap(true);
    m_hardware->setTextInteractionFlags(Qt::TextSelectableByMouse);
    hv->addWidget(m_hardware);
    auto* redetect = new QPushButton("Re-detect Hardware", hw);
    redetect->setToolTip("Check the graphics card, memory and AI engines again (after a new card or driver)");
    hv->addWidget(redetect, 0, Qt::AlignLeft);
    connect(redetect, &QPushButton::clicked, this, &LocalModelsPage::redetect);
    row->addWidget(hw, 1);

    auto* eng = new QGroupBox("AI Engine", this);
    auto* ef = new QFormLayout(eng);
    auto* engine = new QComboBox(eng);
    engine->addItems({"Automatic", "DirectML (any graphics card)", "CUDA (NVIDIA graphics cards)", "Processor only"});
    engine->setToolTip("Automatic uses CUDA when its engine is installed on an NVIDIA card, otherwise DirectML,\n"
                       "and the processor when the graphics card can't run a model.");
    ef->addRow("Run AI with:", engine);
    auto* device = new QSpinBox(eng);
    device->setRange(0, 7);
    device->setToolTip("Which graphics card to use when the PC has more than one (0 = the first)");
    ef->addRow("Graphics card number:", device);
    auto* tier = new QComboBox(eng);
    tier->addItems({"Tier 0 (fastest)", "Up to Tier 1", "Up to Tier 2", "Up to Tier 3 (best)"});
    tier->setToolTip("Use models up to this tier. A lower tier is faster and uses less memory.");
    ef->addRow("Models:", tier);
    auto* idle = new QSpinBox(eng);
    idle->setRange(1, 30);
    idle->setSuffix(" min");
    idle->setToolTip("The AI helper gives its graphics memory back after this long without a job");
    ef->addRow("Free memory after:", idle);
    row->addWidget(eng, 1);
    v->addLayout(row);
    m_loaders << [this, engine, device, tier, idle] {
        engine->setCurrentIndex(std::clamp(m_prefs->aiEngine, 0, 3));
        device->setValue(m_prefs->aiDevice);
        tier->setCurrentIndex(std::clamp(m_prefs->aiMaxTier, 0, 3));
        idle->setValue(m_prefs->aiIdleMinutes);
    };
    connect(engine, &QComboBox::currentIndexChanged, this, [this](int i) {
        m_prefs->aiEngine = i;
        if (i == 2 && !AiCatalog::engineInstalled("cuda") && !AiCatalog::engineIncomplete("cuda")) // (refreshStatus() tells about that one)
            m_status->setText(m_status->text() + "<br><b>The CUDA engine isn't installed yet:</b> tick \"CUDA engine\" below and press "
                                                 "Download. Until then DirectML is used.");
    });
    connect(device, &QSpinBox::valueChanged, this, [this](int i) { m_prefs->aiDevice = i; });
    connect(tier, &QComboBox::currentIndexChanged, this, [this](int i) { m_prefs->aiMaxTier = i; });
    connect(idle, &QSpinBox::valueChanged, this, [this](int i) { m_prefs->aiIdleMinutes = i; });

    // Packs.
    auto* pk = new QGroupBox("Model Packs", this);
    auto* pv = new QVBoxLayout(pk);
    m_packs = new QTreeWidget(pk);
    m_packs->setRootIsDecorated(false);
    m_packs->setHeaderLabels({"Pack", "Size", "License", "Status"});
    m_packs->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_packs->setMinimumHeight(150);
    // Tick boxes that show up on the dark themes.
    m_packs->setStyleSheet("QTreeWidget::indicator { width: 13px; height: 13px; border: 1px solid #9a9a9a; border-radius: 3px; "
                           "background: transparent; } QTreeWidget::indicator:checked { background: #3d8bfd; border-color: #3d8bfd; }");
    m_packs->setToolTip("Tick packs, then press Download Ticked or Remove Ticked");
    pv->addWidget(m_packs, 1);
    auto* which = new QLabel("<b>Image models:</b> install one or several of FLUX.2, Z-Image, Qwen Image Edit and FLUX.2 klein 9B. Describe a Change, Generative Fill "
                             "and Generative Expand then ask which one to use. Split into Layers has a pack of its own.", pk);
    which->setWordWrap(true);
    pv->addWidget(which);
    auto* buttons = new QHBoxLayout;
    m_download = new QPushButton("Download Ticked", pk);
    m_download->setToolTip("Downloads from the model makers (Hugging Face; NVIDIA for CUDA). Every file is checked before it's used.");
    m_import = new QPushButton("Add from Folder…", pk);
    m_import->setToolTip("Install packs copied from another PC or a USB drive (no internet needed)");
    m_remove = new QPushButton("Remove Ticked", pk);
    auto* open = new QPushButton("Open Models Folder", pk);
    m_cancel = new QPushButton("Cancel", pk);
    m_cancel->hide();
    for (QPushButton* b : {m_download, m_import, m_remove, open, m_cancel})
        buttons->addWidget(b);
    buttons->addStretch();
    pv->addLayout(buttons);
    auto* prog = new QHBoxLayout;
    m_bar = new QProgressBar(pk);
    m_bar->setRange(0, 1000);
    m_bar->hide();
    m_barText = new QLabel(pk);
    prog->addWidget(m_bar, 1);
    prog->addWidget(m_barText);
    pv->addLayout(prog);
    auto* note = new QLabel("Packs are downloaded only when you ask, from the model makers' own pages, and checked with SHA-256. "
                            "AI results always go to a new layer, a mask or the selection.",
                            pk);
    note->setWordWrap(true);
    pv->addWidget(note);
    v->addWidget(pk, 1);

    m_installer = new AiPackInstaller(this);
    connect(m_download, &QPushButton::clicked, this, &LocalModelsPage::download);
    connect(m_import, &QPushButton::clicked, this, &LocalModelsPage::importFolder);
    connect(m_remove, &QPushButton::clicked, this, &LocalModelsPage::removeSelected);
    connect(m_cancel, &QPushButton::clicked, m_installer, &AiPackInstaller::cancel);
    connect(open, &QPushButton::clicked, this, [] {
        QDir().mkpath(AiCatalog::userModelsDir());
        QDesktopServices::openUrl(QUrl::fromLocalFile(AiCatalog::userModelsDir()));
    });
    connect(m_installer, &AiPackInstaller::progress, this, [this](const QString&, const QString& file, qint64 done, qint64 total) {
        m_bar->setValue(total > 0 ? int(done * 1000 / total) : 0);
        m_barText->setText(QString("%1 of %2 · %3").arg(sizeText(done), sizeText(total), file));
    });
    connect(m_installer, &AiPackInstaller::packDone, this, [this] { refreshPacks(); });
    connect(m_installer, &AiPackInstaller::finished, this, [this](bool ok, const QString& error) {
        m_bar->hide();
        m_cancel->hide();
        m_barText->clear();
        for (QPushButton* b : {m_download, m_import, m_remove})
            b->setEnabled(true);
        AiClient::instance()->stop();
        refreshPacks();
        refreshStatus();
        emit packsChanged();
        if (!ok && error != "Cancelled.")
            QMessageBox::warning(this, "Local Models", error);
    });
    refreshPacks();
    refreshStatus();
}

void LocalModelsPage::load()
{
    for (auto& f : m_loaders)
        f();
}

bool LocalModelsPage::busy() const
{
    return m_installer && m_installer->busy();
}

void LocalModelsPage::refreshStatus()
{
    AiCatalog::reload();
    QString s;
    if (!AiCatalog::runtimeInstalled())
        s = "<b>Offline AI isn't installed</b> (this is a Core-Only install). To add the AI tools, run setup again, pick "
            "\"Change AI tools and options\" and then an AI tier. Nothing AI-related runs or is downloaded until then.";
    else if (!AiCatalog::aiAvailable())
        s = "<b>The offline AI helper is installed, but no model packs are.</b> Tick a pack below and press Download, or add "
            "packs from a folder.";
    else {
        QStringList engines;
        for (const QString& e : {QString("dml"), QString("cuda"), QString("cpu")})
            if (AiCatalog::engineInstalled(e))
                engines << (e == "dml" ? "DirectML" : e == "cuda" ? "CUDA" : "Processor");
        s = QString("<b>Offline AI is ready.</b> Engines installed: %1.").arg(engines.join(", "));
        const QString inUse = AiClient::instance()->engineInUse();
        if (!inUse.isEmpty())
            s += QString(" In use now: %1.").arg(inUse);
        if (AiCatalog::engineIncomplete("cuda"))
            s += "<br><b>Parts of the CUDA engine are missing,</b> so it can't be used. Tick \"CUDA engine\" below and press Download: "
                 "only the missing parts are downloaded.";
        else if (AiCatalog::engineInstalled("cuda") && !AiClient::instance()->cudaProblem().isEmpty())
            s += QString("<br><b>CUDA couldn't start on this PC,</b> so %1 is used instead. A newer NVIDIA driver often helps.").arg(inUse);
    }
    m_status->setText(s);

    const QJsonObject hp = AiCatalog::hardwareProfile();
    if (hp.isEmpty()) {
        m_hardware->setText("Not checked yet. Press Re-detect Hardware.");
    } else {
        const QStringList tierNames = {"Tier 0 (processor)", "Tier 1", "Tier 2", "Tier 3"};
        const int rec = hp.value("recommendedTier").toInt(-1);
        QStringList engines;
        const QJsonObject e = hp.value("engines").toObject();
        for (auto it = e.begin(); it != e.end(); ++it)
            if (it.value().toObject().value("ok").toBool())
                engines << it.key().toUpper();
        const qint64 vram = qint64(hp.value("vramMB").toDouble());
        m_hardware->setText(QString("Graphics: %1 (%2)\nMemory: %3\nProcessor: %4\nRecommended: %5%6\nChecked: %7")
                                .arg(hp.value("gpu").toString("unknown"),
                                     vram > 0 ? sizeText(vram * 1024 * 1024) + " of its own memory" : QString("shares main memory"),
                                     sizeText(qint64(hp.value("ramMB").toDouble()) * 1024 * 1024), hp.value("cpu").toString(),
                                     rec < 0 ? QString("no AI tier (not enough memory)") : tierNames.value(rec),
                                     engines.isEmpty() ? QString() : QString("\nEngines that load: %1").arg(engines.join(", ")),
                                     QDateTime::fromString(hp.value("detected").toString(), Qt::ISODate).toLocalTime().toString("d MMM yyyy, h:mm")));
    }
}

void LocalModelsPage::refreshPacks()
{
    AiCatalog::reload();
    const QStringList was = checkedPacks();
    m_packs->clear();
    const QJsonObject hp = AiCatalog::hardwareProfile();
    const int vram = int(hp.value("vramMB").toDouble(-1));
    const int ram = int(hp.value("ramMB").toDouble(-1));
    const bool nvidia = hp.value("nvidia").toBool();
    for (const AiCatalog::Pack& p : AiCatalog::packs()) {
        // Packs a better one took the place of show only on PCs that have them (they still work).
        if (!p.forThisOs() || p.bundled || (p.old && !AiCatalog::packInstalled(p.id)))
            continue;
        auto* it = new QTreeWidgetItem(m_packs);
        it->setText(0, p.name);
        it->setToolTip(0, p.description);
        it->setText(1, sizeText(p.totalSize()));
        it->setText(2, p.license);
        it->setToolTip(2, p.license);
        it->setData(0, Qt::UserRole, p.id);
        const bool installed = AiCatalog::packInstalled(p.id);
        const bool partly = p.isEngine() && AiCatalog::engineIncomplete(p.target.mid(7));
        QString status = installed ? "Installed" : partly ? "Parts are missing: download again" : "Not installed";
        const bool tooBig = vram >= 0 && ((p.minVramMB > 0 && vram < p.minVramMB - 256) || (ram >= 0 && ram < p.minRamMB - 512));
        if (!installed && tooBig)
            status += " · more than this PC has";
        if (!installed && !tooBig && p.choice == "Qwen Image Edit" && ram >= 0 && ram < 30 * 1024)
            status += " · 32 GB of memory recommended";
        if (p.isEngine() && !installed && !nvidia && !hp.isEmpty())
            status += " · needs an NVIDIA card";
        it->setText(3, status);
        it->setCheckState(0, was.contains(p.id) ? Qt::Checked : Qt::Unchecked);
    }
    for (int c = 1; c < 4; ++c)
        m_packs->resizeColumnToContents(c);
}

QStringList LocalModelsPage::checkedPacks() const
{
    QStringList ids;
    for (int i = 0; i < m_packs->topLevelItemCount(); ++i)
        if (m_packs->topLevelItem(i)->checkState(0) == Qt::Checked)
            ids << m_packs->topLevelItem(i)->data(0, Qt::UserRole).toString();
    return ids;
}

void LocalModelsPage::redetect()
{
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const Setup::SystemInfo info = Setup::check();
    QJsonObject engines;
    if (QFileInfo::exists(AiCatalog::workerPath())) {
        QProcess p;
        p.start(AiCatalog::workerPath(), {"--probe"});
        if (p.waitForFinished(60000))
            engines = QJsonDocument::fromJson(p.readAllStandardOutput().trimmed()).object();
    }
    AiCatalog::writeHardwareProfile(Setup::hardwareProfile(info, engines));
    QApplication::restoreOverrideCursor();
    refreshStatus();
    refreshPacks();
}

void LocalModelsPage::download()
{
    QStringList ids;
    QStringList warn;
    const QJsonObject hp = AiCatalog::hardwareProfile();
    for (const QString& id : checkedPacks()) {
        const AiCatalog::Pack* p = AiCatalog::findPack(id);
        if (!p || AiCatalog::packInstalled(id))
            continue;
        ids << id;
        const int vram = int(hp.value("vramMB").toDouble(-1));
        if (vram >= 0 && p->minVramMB > 0 && vram < p->minVramMB - 256)
            warn << p->name;
    }
    if (ids.isEmpty()) {
        QMessageBox::information(this, "Local Models", "Tick the packs to download first (installed packs are skipped).");
        return;
    }
    if (!AiCatalog::runtimeInstalled()
        && QMessageBox::question(this, "Local Models",
                                 "The offline AI helper isn't installed (Core-Only install), so the packs can't be used until "
                                 "you run setup again, pick \"Change AI tools and options\" and then an AI tier. Download them anyway?") != QMessageBox::Yes)
        return;
    if (!warn.isEmpty()
        && QMessageBox::warning(this, "Local Models",
                                QString("%1 needs more graphics memory than this PC has. It may run very slowly, run out of memory "
                                        "or make the app unstable. Download it anyway?")
                                    .arg(warn.join(", ")),
                                QMessageBox::Yes | QMessageBox::No) != QMessageBox::Yes)
        return;
    const qint64 bytes = m_installer->bytesToDownload(ids);
    if (QMessageBox::question(this, "Local Models", QString("Download %1 from the model makers now?").arg(sizeText(bytes)))
        != QMessageBox::Yes)
        return;
    for (const QString& id : ids)
        if (!ModelTermsDialog::ask(*AiCatalog::findPack(id), this))
            return;
    for (QPushButton* b : {m_download, m_import, m_remove})
        b->setEnabled(false);
    m_bar->setValue(0);
    m_bar->show();
    m_cancel->show();
    AiClient::instance()->stop(); // files may be replaced
    m_installer->install(ids);
}

void LocalModelsPage::importFolder()
{
    const QString dir = QFileDialog::getExistingDirectory(this, "Folder with AI pack files");
    if (dir.isEmpty())
        return;
    AiClient::instance()->stop();
    QApplication::setOverrideCursor(Qt::WaitCursor);
    QString why;
    QStringList askFirst;
    QStringList done = AiPackInstaller::importFolder(dir, &why, &askFirst);
    QApplication::restoreOverrideCursor();
    bool agreed = false;
    for (const QString& id : std::as_const(askFirst))
        agreed = ModelTermsDialog::ask(*AiCatalog::findPack(id), this) || agreed;
    if (agreed) {
        QApplication::setOverrideCursor(Qt::WaitCursor);
        QString more;
        QStringList still; // (the ones that weren't agreed to)
        done << AiPackInstaller::importFolder(dir, &more, &still);
        done.removeDuplicates();
        why = more;
        QApplication::restoreOverrideCursor();
    }
    refreshPacks();
    refreshStatus();
    emit packsChanged();
    QStringList names;
    for (const QString& id : done)
        if (const AiCatalog::Pack* p = AiCatalog::findPack(id))
            names << p->name;
    QString msg = names.isEmpty() ? QString("No complete pack was found in that folder.") : "Installed: " + names.join(", ") + ".";
    if (!why.isEmpty())
        msg += "\n\nSkipped (checksum or copy problem):\n" + why;
    QMessageBox::information(this, "Local Models", msg);
}

void LocalModelsPage::removeSelected()
{
    const QStringList ids = checkedPacks();
    if (ids.isEmpty())
        return;
    if (QMessageBox::question(this, "Local Models", "Remove the ticked packs from this PC? You can download them again later.")
        != QMessageBox::Yes)
        return;
    AiClient::instance()->stop();
    QString why;
    for (const QString& id : ids)
        AiPackInstaller::removePack(id, &why);
    refreshPacks();
    refreshStatus();
    emit packsChanged();
    if (!why.isEmpty())
        QMessageBox::warning(this, "Local Models", why);
}
