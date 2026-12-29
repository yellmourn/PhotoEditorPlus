#pragma once

// The installer window: dark, frameless, a step list on the left and one page per step.
// Modes: install and uninstall. When a copy is already on the PC, the first page asks what to do with it: an older one
// is updated or removed, the same version repaired or removed (both without the other pages), a newer one is left alone.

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
    enum class Action { None, Update, Repair, Change, Remove }; // what to do with an installed copy (Change = all the pages again)
    // `existing` = the copy on this PC (findExisting()); for Uninstall the one to remove.
    SetupWindow(Mode mode, const Existing& existing, QWidget* parent = nullptr);
    // The editor's own update window started this: no first page, an older copy is updated right away.
    void updateNow();
    // Self-check: what doesn't fit in the window (empty = all fits). Pages that need more height than the
    // window has get squashed, and on Windows the window can grow and show its bottom row twice.
    QString layoutProblem();
    // Self-check: the first page for this installed copy (its buttons and whether it fits); `shot` = file for a picture.
    QString installedProblem(const QString& shot);
    // Self-check: nothing starts before both boxes of the agreement are ticked.
    QString agreementProblem(const QString& shot);
    bool waitsForAgreement() const;
    // Self-check: does `a` as if it was picked and started, waits for the end. Returns what went wrong.
    QString tryAction(Action a, const QString& shot);

protected:
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void paintEvent(QPaintEvent* e) override;
    void closeEvent(QCloseEvent* e) override;

private:
    enum Page { PWelcome, PAgreement, PCheck, POptions, PAi, PStyle, PProgress, PDone };
    QWidget* titleBar();
    QWidget* sidebar();
    QWidget* pageWelcome();
    QWidget* pageInstalled();
    QWidget* pageAgreement();
    QWidget* pageCheck();
    QWidget* pageOptions();
    QWidget* pageAi();
    QWidget* pageStyle();
    QWidget* pageProgress();
    QWidget* pageDone();
    QWidget* pageUninstall();
    void go(int page);
    void next();
    void pick(Action a);
    bool needsAgreement() const; // still has to be shown and agreed to before anything is installed
    bool agreed() const;         // both boxes are ticked
    void startDirect(Action a);
    void startRemove();
    bool folderFine(const QString& dir);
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
    Found m_found = Found::Nothing;
    Action m_action = Action::None;
    Options m_direct;                // Update and Repair: what the installed copy was set up with
    QList<int> m_visited;            // the pages shown so far (self-check)
    int m_waitForApp = 0;            // seconds to wait for the editor to close before asking about it
    bool m_ok = false;
    QString m_allUsersCopy;
    SystemInfo m_info;
    bool m_checked = false;
    bool m_busy = false;
    bool m_finished = false;
    QPoint m_drag;
    QString m_uninstallDir;

    QStackedWidget* m_stack = nullptr;
    QList<QLabel*> m_steps;
    QStringList m_stepNames;
    QButtonGroup* m_actionGroup = nullptr;
    QLabel* m_progressHead = nullptr;
    QPushButton* m_back = nullptr;
    QPushButton* m_next = nullptr;
    QPushButton* m_cancel = nullptr;

    QCheckBox* m_agree = nullptr;
    QCheckBox* m_adult = nullptr;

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
    bool m_aiTouched = false, m_aiImagesTouched = false, m_styleTouched = false;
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
