#pragma once

// The installer window: dark, frameless, a step list on the left and one page per step.
// Modes: install (new), update (a copy is already installed) and uninstall.

#include "Installer.h"
#include "SystemCheck.h"

#include <QWidget>

class QButtonGroup;
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QSlider;
class QStackedWidget;
class QVBoxLayout;

namespace Setup {

class SetupWindow : public QWidget
{
    Q_OBJECT
public:
    enum class Mode { Install, Uninstall };
    SetupWindow(Mode mode, const QString& uninstallDir = {}, QWidget* parent = nullptr);
    // Self-check: what doesn't fit in the window (empty = all fits). Pages that need more height than the
    // window has get squashed, and on Windows the window can grow and show its bottom row twice.
    QString layoutProblem();

protected:
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void paintEvent(QPaintEvent* e) override;
    void closeEvent(QCloseEvent* e) override;

private:
    enum Page { PWelcome, PCheck, POptions, PAi, PStyle, PProgress, PDone };
    QWidget* titleBar();
    QWidget* sidebar();
    QWidget* pageWelcome();
    QWidget* pageCheck();
    QWidget* pageOptions();
    QWidget* pageAi();
    QWidget* pageStyle();
    QWidget* pageProgress();
    QWidget* pageDone();
    QWidget* pageUninstall();
    void go(int page);
    void next();
    void back();
    void runCheck();
    void showCheck();
    void updateDiskRow();
    void startInstall();
    void startUninstall();
    void updateAiCards();
    void downloadAi(const Options& o); // after the files are in: AI packs + hardware profile
    void showDone(bool ok, const QString& error, const QString& aiNote = QString());
    Options options() const;
    bool wantsCuda() const;

    Mode m_mode;
    Existing m_existing;
    QString m_allUsersCopy;
    SystemInfo m_info;
    bool m_checked = false;
    bool m_busy = false;
    bool m_finished = false;
    QPoint m_drag;
    QString m_uninstallDir;

    QStackedWidget* m_stack = nullptr;
    QList<QLabel*> m_steps;
    QPushButton* m_back = nullptr;
    QPushButton* m_next = nullptr;
    QPushButton* m_cancel = nullptr;

    QVBoxLayout* m_checkRows = nullptr;
    QLabel* m_checkVerdict = nullptr;
    QLabel* m_diskValue = nullptr;
    QLabel* m_recommend = nullptr;

    QLineEdit* m_dir = nullptr;
    QLabel* m_dirNote = nullptr;
    QCheckBox* m_desktop = nullptr;
    QCheckBox* m_openWith = nullptr;
    QComboBox* m_graphics = nullptr;
    QLabel* m_graphicsNote = nullptr;
    QSlider* m_memory = nullptr;
    QLabel* m_memoryValue = nullptr;
    bool m_settingsTouched = false;

    QButtonGroup* m_aiGroup = nullptr;
    QList<QWidget*> m_aiCards;
    QCheckBox* m_aiShowAll = nullptr;
    QCheckBox* m_aiCuda = nullptr;
    QWidget* m_aiImages = nullptr;         // which image models to install
    QList<QCheckBox*> m_aiImageBoxes;      // "choice" property = the model's name in the catalog
    QLabel* m_aiDetail = nullptr;
    QLabel* m_aiNote = nullptr;
    bool m_aiTouched = false, m_aiImagesTouched = false;
    QStringList aiPacks() const; // what the choices on the AI page add up to (without CUDA)
    QButtonGroup* m_styleGroup = nullptr;

    QLabel* m_progressTitle = nullptr;
    QProgressBar* m_bar = nullptr;
    QLabel* m_progressFile = nullptr;
    QLabel* m_doneTitle = nullptr;
    QLabel* m_doneText = nullptr;
    QCheckBox* m_launch = nullptr;
    QCheckBox* m_removeSettings = nullptr;
    QCheckBox* m_removeModels = nullptr;
};

} // namespace Setup
