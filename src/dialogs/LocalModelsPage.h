// Preferences > Local Models: the offline AI add-on's status, the PC's hardware (re-detect), the AI engine,
// and the model packs (download with checksum checks, import from a folder, remove, licenses).
#pragma once

#include "Preferences.h"

#include <QWidget>

class QLabel;
class QProgressBar;
class QPushButton;
class QTreeWidget;
class AiPackInstaller;

class LocalModelsPage : public QWidget
{
    Q_OBJECT
public:
    // `prefs` is the Preferences dialog's working copy (engine, device, tier and idle time are saved on OK).
    LocalModelsPage(Prefs* prefs, QWidget* parent = nullptr);
    void load(); // fill the controls from *prefs
    bool busy() const;

signals:
    void packsChanged();

private:
    void refreshStatus();
    void refreshPacks();
    void redetect();
    void download();
    void importFolder();
    void removeSelected();
    QStringList checkedPacks() const;

    Prefs* m_prefs;
    QLabel* m_status = nullptr;
    QLabel* m_hardware = nullptr;
    QTreeWidget* m_packs = nullptr;
    QProgressBar* m_bar = nullptr;
    QLabel* m_barText = nullptr;
    QPushButton* m_download = nullptr;
    QPushButton* m_cancel = nullptr;
    QPushButton* m_import = nullptr;
    QPushButton* m_remove = nullptr;
    QList<std::function<void()>> m_loaders;
    AiPackInstaller* m_installer = nullptr;
};
