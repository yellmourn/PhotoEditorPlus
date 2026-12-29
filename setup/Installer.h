#pragma once

// The installer's work: copying the program, shortcuts, the Windows "Installed apps" entry,
// "Open with" entries, first settings, and removing all of it again (uninstall).

#include <QObject>
#include <QString>
#include <QStringList>

namespace Setup {

// An installed copy found on this PC (ours or one from the older installer).
struct Existing {
    bool found = false;
    QString dir, version;
    bool oldInstaller = false; // installed by the previous (classic) installer
};
Existing findExisting();

// How the copy on this PC compares with the version this setup installs.
enum class Found { Nothing, Older, Same, Newer };
Found compare(const Existing& e, const QString& setupVersion);

// What an installed copy was set up with; updates and repairs keep it.
bool hasDesktopShortcut();
bool hasOpenWith();
int installedAiTier(const QString& dir); // Options::aiTier (0 = without the AI files)

QString defaultInstallDir();
// The version this setup installs (from version.txt beside it, or the build number).
QString setupVersion();
// Folder the program files come from (beside this setup program).
QString sourceDir();
// Bytes the program needs.
qint64 sourceSize();
// True when PhotoEditorPlus.exe in `dir` is running (its file can't be renamed).
bool appRunning(const QString& dir);
// True when the folder can be written without administrator rights.
bool writable(const QString& dir);

struct Options {
    QString dir;
    bool desktopShortcut = true;
    bool openWith = true;
    // Settings for the app (written only when `writeSettings`; the AI ones also need `writeAiSettings`).
    bool writeSettings = true;
    bool writeAiSettings = true;
    int graphics = 0;
    int memoryPercent = 70;
    int aiTier = 0;   // 0 = No Offline AI (Core-Only: no AI helper, engine or models), 1..4 = tiers T0..T3
    bool aiCuda = false; // also download the CUDA engine (NVIDIA cards)
    QStringList aiPacks; // the model packs to download
    int uiStyle = 0;  // remembered for the UI styles update
};

// Settings already saved by the app (to prefill the choices when updating); -1 when missing.
int savedSetting(const QString& key);

// The agreement every install needs (installer/agreement.txt). Raise the number when its meaning changes:
// then people who update are asked again.
constexpr int kAgreementVersion = 1;
QString agreementText();
bool agreedBefore();   // this version of it, on this PC
void rememberAgreed();
void forgetAgreed();   // (self-check)

class InstallJob : public QObject
{
    Q_OBJECT
public:
    explicit InstallJob(const Options& o, QObject* parent = nullptr);
    // Runs in a worker thread: copies the files.
    void copyFiles();
    // Runs on the main thread after copyFiles(): shortcuts, registry, settings.
    bool finish(QString* error);
    QString error() const { return m_error; }

signals:
    void progress(int percent, const QString& what);
    void copied(bool ok);

private:
    Options m_o;
    QString m_error;
};

class UninstallJob : public QObject
{
    Q_OBJECT
public:
    UninstallJob(const QString& dir, bool removeSettings, bool removeModels, QObject* parent = nullptr);
    void run(); // worker thread
signals:
    void progress(int percent, const QString& what);
    void done(bool ok, const QString& error);

private:
    QString m_dir;
    bool m_removeSettings;
    bool m_removeModels;
};

// Offline AI files in the setup folder (the AI helper and its engine). Core-Only installs leave them out.
bool isAiFile(const QString& relativePath);
// Downloaded AI models and engines (Models + AI folders in the app's local data) and their size.
QStringList aiDataDirs();
qint64 aiDataSize();

// Uninstall from a program inside the install folder: copies this setup program and the
// files it needs to a temporary folder and starts it from there (a running program can't
// delete its own folder). Returns false when that failed.
bool relaunchForUninstall(const QString& installDir, const QStringList& extraArgs = {});
// After an uninstall run from the temporary folder: deletes that folder once this program exits.
void scheduleSelfCleanup();

} // namespace Setup
