#include "dialogs/ImportPresetsDialog.h"

#include "PsPresets.h"

#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QEventLoop>
#include <QFileDialog>
#include <QFileInfo>
#include <QGroupBox>
#include <QLabel>
#include <QListWidget>
#include <QLocale>
#include <QMessageBox>
#include <QProgressDialog>
#include <QPushButton>
#include <QSettings>
#include <QThread>
#include <QVBoxLayout>

#include <atomic>
#include <memory>

namespace ImportPresetsDialog {

bool importFiles(QWidget* parent, const QStringList& files)
{
    if (files.isEmpty())
        return false;
    QProgressDialog wait("Reading…", "Cancel", 0, 1000, parent);
    wait.setWindowTitle("Import Presets");
    wait.setWindowModality(Qt::ApplicationModal);
    wait.setMinimumWidth(360);
    wait.setMinimumDuration(300);
    std::atomic<bool> stop{false};
    PsPresets::Loaded loaded;
    std::unique_ptr<QThread> worker(QThread::create([&] {
        loaded = PsPresets::read(files, [&](double t, const QString& what) {
            QMetaObject::invokeMethod(&wait, [&wait, t, what] {
                wait.setLabelText(what + "…");
                wait.setValue(std::min(999, int(t * 1000)));
            }, Qt::QueuedConnection);
            return !stop;
        });
    }));
    QEventLoop loop;
    QObject::connect(worker.get(), &QThread::finished, &loop, &QEventLoop::quit);
    QObject::connect(&wait, &QProgressDialog::canceled, &loop, [&stop] { stop = true; });
    worker->start();
    loop.exec();
    worker->wait();
    wait.reset();
    if (stop)
        return false;
    QMessageBox::information(parent, "Import Presets", PsPresets::add(loaded));
    return true;
}

bool run(QWidget* parent, const QStringList& start, int only)
{
    QDialog dlg(parent);
    dlg.setWindowTitle("Import Presets from Photoshop");
    auto* lay = new QVBoxLayout(&dlg);
    lay->setSpacing(10);
    struct Choice {
        QCheckBox* box;
        QString file;
    };
    std::vector<Choice> choices;
    const auto installed = PsPresets::installed();
    for (size_t i = 0; i < installed.size(); ++i) {
        auto* group = new QGroupBox("From " + installed[i].title + " on this PC", &dlg);
        auto* g = new QVBoxLayout(group);
        g->setSpacing(4);
        for (const auto& [kind, file] : installed[i].files) {
            auto* box = new QCheckBox(QString("%1  (%2)").arg(PsPresets::kindName(kind), QLocale().formattedDataSize(QFileInfo(file).size(), 1, QLocale::DataSizeTraditionalFormat)), group);
            box->setChecked(start.isEmpty() && i == 0 && (!only || only == kind));
            g->addWidget(box);
            choices.push_back({box, file});
        }
        lay->addWidget(group);
    }
    if (installed.empty()) {
        auto* none = new QLabel("No Photoshop settings were found on this PC. You can still add preset files below.", &dlg);
        none->setWordWrap(true);
        lay->addWidget(none);
    }
    auto* files = new QGroupBox("From files", &dlg);
    auto* f = new QVBoxLayout(files);
    auto* list = new QListWidget(files);
    list->setMaximumHeight(110);
    list->setSelectionMode(QAbstractItemView::ExtendedSelection);
    auto addFiles = [list](const QStringList& paths) {
        for (const QString& p : paths) {
            auto* item = new QListWidgetItem(QFileInfo(p).fileName(), list);
            item->setData(Qt::UserRole, p);
            item->setToolTip(p);
        }
    };
    addFiles(start);
    f->addWidget(list);
    auto* row = new QHBoxLayout;
    auto* add = new QPushButton("Add Files…", files);
    auto* remove = new QPushButton("Remove", files);
    row->addWidget(add);
    row->addWidget(remove);
    row->addStretch();
    f->addLayout(row);
    auto* hint = new QLabel("Brushes (.abr), patterns (.pat), layer styles (.asl), gradients (.grd), custom shapes (.csh), swatches (.aco) and actions (.atn).", files);
    hint->setWordWrap(true);
    hint->setStyleSheet("color: #9a9a9a;");
    f->addWidget(hint);
    lay->addWidget(files);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    buttons->button(QDialogButtonBox::Ok)->setText("Import");
    lay->addWidget(buttons);

    auto chosen = [&] {
        QStringList l;
        for (const Choice& c : choices)
            if (c.box->isChecked())
                l << c.file;
        for (int i = 0; i < list->count(); ++i)
            l << list->item(i)->data(Qt::UserRole).toString();
        return l;
    };
    auto update = [&] { buttons->button(QDialogButtonBox::Ok)->setEnabled(!chosen().isEmpty()); };
    for (const Choice& c : choices)
        QObject::connect(c.box, &QCheckBox::toggled, &dlg, update);
    QObject::connect(add, &QPushButton::clicked, &dlg, [&] {
        QSettings st;
        const QStringList paths = QFileDialog::getOpenFileNames(&dlg, "Add Preset Files", st.value("presets/importDir").toString(), PsPresets::fileFilter());
        if (!paths.isEmpty())
            st.setValue("presets/importDir", QFileInfo(paths.first()).path());
        addFiles(paths);
        update();
    });
    QObject::connect(remove, &QPushButton::clicked, &dlg, [&] {
        qDeleteAll(list->selectedItems());
        update();
    });
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    update();
    dlg.setMinimumWidth(430);
    if (dlg.exec() != QDialog::Accepted)
        return false;
    return importFiles(parent, chosen());
}

} // namespace ImportPresetsDialog
