#include "Installer.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QUuid>
#include <QVersionNumber>

#include <algorithm>
#include <vector>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include <psapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#endif

namespace Setup {

namespace {
const char* kUninstallKey = "HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\PhotoEditorPlus";
const char* kOldKeyName = "{6C1E7B52-3F7A-4C35-9B7E-2E5B3C9A1F40}_is1";
const char* kExe = "PhotoEditorPlus.exe";
const QStringList kTypes = {".png", ".jpg", ".jpeg", ".bmp", ".tif", ".tiff", ".webp", ".psd", ".psb", ".gif", ".xcf",
                            ".obj", ".fbx", ".glb", ".gltf", ".blend", ".max", ".3ds", ".dae", ".stl", ".ply",
                            ".kra", ".pdn", ".clip", ".afphoto", ".afdesign", ".af", ".cdr", ".indd", ".idml", ".eps", ".jp2", ".usd", ".usda", ".usdc", ".usdz", ".ma", ".mb", ".ztl"}; // ("Open with" only)

QString cleanDir(const QString& d)
{
    return QDir::cleanPath(QDir::fromNativeSeparators(d));
}

QString shortcutPath(bool desktop)
{
    const QString base = QStandardPaths::writableLocation(desktop ? QStandardPaths::DesktopLocation
                                                                  : QStandardPaths::ApplicationsLocation);
    return base + "/PhotoEditorPlus.lnk";
}

#ifdef Q_OS_WIN
bool makeShortcut(const QString& link, const QString& target, const QString& workDir)
{
    QDir().mkpath(QFileInfo(link).absolutePath());
    const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    IShellLinkW* sl = nullptr;
    bool ok = false;
    if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW,
                                   reinterpret_cast<void**>(&sl)))) {
        sl->SetPath(reinterpret_cast<const wchar_t*>(QDir::toNativeSeparators(target).utf16()));
        sl->SetWorkingDirectory(reinterpret_cast<const wchar_t*>(QDir::toNativeSeparators(workDir).utf16()));
        sl->SetIconLocation(reinterpret_cast<const wchar_t*>(QDir::toNativeSeparators(target).utf16()), 0);
        sl->SetDescription(L"PhotoEditorPlus image editor");
        IPersistFile* pf = nullptr;
        if (SUCCEEDED(sl->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(&pf)))) {
            ok = SUCCEEDED(pf->Save(reinterpret_cast<const wchar_t*>(QDir::toNativeSeparators(link).utf16()), TRUE));
            pf->Release();
        }
        sl->Release();
    }
    if (SUCCEEDED(init))
        CoUninitialize();
    return ok;
}
#else
bool makeShortcut(const QString& link, const QString& target, const QString&)
{
    // (Test systems: a small text file stands in for the shortcut.)
    QDir().mkpath(QFileInfo(link).absolutePath());
    QFile f(link);
    if (!f.open(QIODevice::WriteOnly))
        return false;
    f.write(target.toUtf8());
    return true;
}
#endif

void notifyShell()
{
#ifdef Q_OS_WIN
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
#endif
}

QStringList listFiles(const QString& dir)
{
    QStringList out;
    QDirIterator it(dir, QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (it.hasNext())
        out << it.next();
    return out;
}
} // namespace

// A copy is there when its program is, or at least the list of what was installed (a damaged copy can be repaired).
static bool copyIn(const QString& dir)
{
    return !dir.isEmpty() && (QFile::exists(dir + "/" + kExe) || QFile::exists(dir + "/install-files.txt"));
}

Found compare(const Existing& e, const QString& setupVersion)
{
    if (!e.found)
        return Found::Nothing;
    const int c = QVersionNumber::compare(QVersionNumber::fromString(e.version).normalized(),
                                          QVersionNumber::fromString(setupVersion).normalized());
    return c < 0 ? Found::Older : c > 0 ? Found::Newer : Found::Same;
}

bool hasDesktopShortcut()
{
    return QFile::exists(shortcutPath(true));
}

bool hasOpenWith()
{
#ifdef Q_OS_WIN
    const QSettings cls("HKEY_CURRENT_USER\\Software\\Classes", QSettings::NativeFormat);
    return cls.contains("Applications/PhotoEditorPlus.exe/FriendlyAppName");
#else
    return true;
#endif
}

int installedAiTier(const QString& dir)
{
    const int saved = std::max(0, savedSetting("setup/aiTier"));
    // The list of installed files knows it best, also when the files themselves are damaged or gone.
    QFile list(dir + "/install-files.txt");
    if (list.open(QIODevice::ReadOnly))
        return list.readAll().contains("PhotoEditorPlus.AIWorker") ? std::max(1, saved) : 0;
    return QFile::exists(dir + "/PhotoEditorPlus.AIWorker.exe") ? std::max(1, saved) : 0;
}

Existing findExisting()
{
    Existing e;
#ifdef Q_OS_WIN
    {
        QSettings ours(kUninstallKey, QSettings::NativeFormat);
        const QString dir = ours.value("InstallLocation").toString();
        if (copyIn(dir)) {
            e.found = true;
            e.dir = cleanDir(dir);
            e.version = ours.value("DisplayVersion").toString();
            return e;
        }
    }
    for (const char* root : {"HKEY_CURRENT_USER", "HKEY_LOCAL_MACHINE"}) {
        QSettings old(QString("%1\\Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\%2").arg(root, kOldKeyName),
                      QSettings::NativeFormat);
        QString dir = old.value("InstallLocation").toString();
        if (dir.isEmpty())
            dir = old.value("Inno Setup: App Path").toString();
        if (!dir.isEmpty() && QFile::exists(dir + "/" + kExe)) {
            e.found = true;
            e.oldInstaller = true;
            e.dir = cleanDir(dir);
            e.version = old.value("DisplayVersion").toString();
            return e;
        }
    }
#else
    // Test systems: a marker file in the default folder.
    QFile f(defaultInstallDir() + "/version.txt");
    if (f.open(QIODevice::ReadOnly)) {
        e.found = true;
        e.dir = defaultInstallDir();
        e.version = QString::fromUtf8(f.readAll()).trimmed();
    }
#endif
    return e;
}

QString defaultInstallDir()
{
#ifdef Q_OS_WIN
    // Per-user programs folder (no administrator prompt), like the previous installer.
    return cleanDir(qEnvironmentVariable("LOCALAPPDATA") + "/Programs/PhotoEditorPlus");
#else
    return QDir::homePath() + "/.local/share/PhotoEditorPlus-test-install";
#endif
}

QString setupVersion()
{
    QFile f(sourceDir() + "/version.txt");
    if (f.open(QIODevice::ReadOnly))
        return QString::fromUtf8(f.readAll()).trimmed();
    return QStringLiteral(APP_VERSION);
}

QString sourceDir()
{
    const QString env = qEnvironmentVariable("PEP_SETUP_SOURCE");
    return cleanDir(env.isEmpty() ? QCoreApplication::applicationDirPath() : env);
}

qint64 sourceSize()
{
    qint64 total = 0;
    for (const QString& f : listFiles(sourceDir()))
        total += QFileInfo(f).size();
    return total;
}

bool appRunning(const QString& dir)
{
    const QString exe = dir + "/" + kExe;
    if (!QFile::exists(exe))
        return false;
#ifdef Q_OS_WIN
    // A running program's file can't be renamed on Windows.
    const QString tmp = exe + ".check";
    if (!QFile::rename(exe, tmp))
        return true;
    QFile::rename(tmp, exe);
#endif
    return false;
}

bool writable(const QString& dir)
{
    QString d = dir;
    while (!QFileInfo::exists(d)) {
        const QString up = QFileInfo(d).absolutePath();
        if (up == d)
            return false;
        d = up;
    }
    QFile probe(d + "/.pep-setup-" + QUuid::createUuid().toString(QUuid::Id128));
    if (!probe.open(QIODevice::WriteOnly))
        return false;
    probe.close();
    probe.remove();
    return true;
}

int savedSetting(const QString& key)
{
    QSettings s(QSettings::NativeFormat, QSettings::UserScope, "PhotoEditorPlus", "PhotoEditorPlus");
    return s.contains(key) ? s.value(key).toInt() : -1;
}

QString agreementText()
{
    QFile f(":/setup/agreement.txt");
    return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()).remove('\r') : QString();
}

bool agreedBefore()
{
    return savedSetting("setup/agreementVersion") >= kAgreementVersion;
}

void rememberAgreed()
{
    QSettings s(QSettings::NativeFormat, QSettings::UserScope, "PhotoEditorPlus", "PhotoEditorPlus");
    s.setValue("setup/agreementVersion", kAgreementVersion);
    s.setValue("setup/agreementDate", QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
}

void forgetAgreed()
{
    QSettings s(QSettings::NativeFormat, QSettings::UserScope, "PhotoEditorPlus", "PhotoEditorPlus");
    s.remove("setup/agreementVersion");
    s.remove("setup/agreementDate");
}

bool isAiFile(const QString& rel)
{
    const QString r = QDir::fromNativeSeparators(rel);
    return r.startsWith("ai/", Qt::CaseInsensitive) || r.startsWith("Models/", Qt::CaseInsensitive)
           || r.startsWith("PhotoEditorPlus.AIWorker", Qt::CaseInsensitive);
}

QStringList aiDataDirs()
{
    const QString base = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    return {base + "/Models", base + "/AI"};
}

qint64 aiDataSize()
{
    qint64 n = 0;
    for (const QString& d : aiDataDirs())
        for (const QString& f : listFiles(d))
            n += QFileInfo(f).size();
    return n;
}

// ---- install

InstallJob::InstallJob(const Options& o, QObject* parent)
    : QObject(parent)
    , m_o(o)
{
    m_o.dir = cleanDir(o.dir);
}

void InstallJob::copyFiles()
{
    const QString src = sourceDir();
    const QStringList files = listFiles(src);
    qint64 total = 0, done = 0;
    for (const QString& f : files)
        total += QFileInfo(f).size();
    if (!QDir().mkpath(m_o.dir)) {
        m_error = "The folder " + QDir::toNativeSeparators(m_o.dir) + " couldn't be created.";
        emit copied(false);
        return;
    }
    if (src == m_o.dir) {
        emit progress(100, "");
        emit copied(true);
        return;
    }
    int lastPct = -1;
    QStringList installed;
    for (const QString& f : files) {
        const QString rel = f.mid(src.size() + 1);
        if (m_o.aiTier == 0 && isAiFile(rel)) {
            // Core-Only: no AI helper or engine (an earlier AI install's copies are removed).
            QFile::remove(m_o.dir + "/" + rel);
            continue;
        }
        installed << rel;
        const QString dst = m_o.dir + "/" + rel;
        QDir().mkpath(QFileInfo(dst).absolutePath());
        // Replace: remove the old copy first (QFile::copy doesn't overwrite).
        if (QFile::exists(dst) && !QFile::remove(dst)) {
            // A file in use: move it aside so the new one can go in.
            const QString aside = dst + ".old-" + QUuid::createUuid().toString(QUuid::Id128).left(8);
            if (!QFile::rename(dst, aside)) {
                m_error = "Couldn't replace " + QDir::toNativeSeparators(dst) + ". Is PhotoEditorPlus still open?";
                emit copied(false);
                return;
            }
        }
        if (!QFile::copy(f, dst)) {
            m_error = "Couldn't copy " + rel + " to " + QDir::toNativeSeparators(m_o.dir) + ". Is the disk full?";
            emit copied(false);
            return;
        }
        done += QFileInfo(f).size();
        const int pct = total > 0 ? int(done * 95 / total) : 95;
        if (pct != lastPct) {
            lastPct = pct;
            emit progress(pct, rel);
        }
    }
    // The list of installed files: uninstalling removes exactly these, nothing else in the folder.
    installed << "version.txt" << "install-files.txt";
    installed.removeDuplicates();
    QFile list(m_o.dir + "/install-files.txt");
    if (list.open(QIODevice::WriteOnly))
        list.write(installed.join('\n').toUtf8());
    emit copied(true);
}

bool InstallJob::finish(QString* error)
{
    const QString exe = m_o.dir + "/" + kExe;
    emit progress(96, "Shortcuts");
    makeShortcut(shortcutPath(false), exe, m_o.dir);
    if (m_o.desktopShortcut)
        makeShortcut(shortcutPath(true), exe, m_o.dir);
    else
        QFile::remove(shortcutPath(true));

    emit progress(97, "Windows entries");
    QFile ver(m_o.dir + "/version.txt");
    if (ver.open(QIODevice::WriteOnly))
        ver.write(setupVersion().toUtf8());
#ifdef Q_OS_WIN
    {
        QSettings u(kUninstallKey, QSettings::NativeFormat);
        u.setValue("DisplayName", "PhotoEditorPlus");
        u.setValue("DisplayVersion", setupVersion());
        u.setValue("Publisher", "PhotoEditorPlus");
        u.setValue("DisplayIcon", QDir::toNativeSeparators(exe));
        u.setValue("InstallLocation", QDir::toNativeSeparators(m_o.dir));
        u.setValue("UninstallString", "\"" + QDir::toNativeSeparators(m_o.dir + "/PEPSetup.exe") + "\" --uninstall");
        u.setValue("EstimatedSize", int(sourceSize() / 1024));
        u.setValue("NoModify", 1);
        u.setValue("NoRepair", 1);
    }
    // The previous installer's entry and uninstaller are replaced by ours.
    {
        QSettings old(QString("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\%1").arg(kOldKeyName),
                      QSettings::NativeFormat);
        if (old.contains("DisplayName")) {
            old.remove("");
            for (const QString& f : QDir(m_o.dir).entryList({"unins*.exe", "unins*.dat", "unins*.msg"}, QDir::Files))
                QFile::remove(m_o.dir + "/" + f);
        }
    }
    {
        QSettings cls("HKEY_CURRENT_USER\\Software\\Classes", QSettings::NativeFormat);
        if (m_o.openWith) {
            cls.setValue("Applications/PhotoEditorPlus.exe/shell/open/command/.",
                         "\"" + QDir::toNativeSeparators(exe) + "\" \"%1\"");
            cls.setValue("Applications/PhotoEditorPlus.exe/FriendlyAppName", "PhotoEditorPlus");
            for (const QString& t : kTypes) {
                cls.setValue("Applications/PhotoEditorPlus.exe/SupportedTypes/" + t, "");
                cls.setValue(t + "/OpenWithList/PhotoEditorPlus.exe/.", "");
            }
        }
    }
    notifyShell();
#endif

    emit progress(98, "Settings");
    if (m_o.writeSettings) {
        QSettings s(QSettings::NativeFormat, QSettings::UserScope, "PhotoEditorPlus", "PhotoEditorPlus");
        s.setValue("prefs/gpuApi", m_o.graphics);
        s.setValue("prefs/memoryPercent", m_o.memoryPercent);
        if (m_o.writeAiSettings)
            s.setValue("setup/aiTier", m_o.aiTier);
        if (m_o.writeAiSettings && m_o.aiTier > 0) {
            s.setValue("prefs/aiMaxTier", m_o.aiTier - 1);
            s.setValue("prefs/aiEngine", m_o.aiCuda ? 2 : 0);
        }
        s.setValue("setup/uiStyle", m_o.uiStyle);
        s.setValue("prefs/uiStyle", m_o.uiStyle); // the app lays itself out again when this changes
        // A new graphics choice starts fresh (forget earlier failures).
        s.remove("gpu/bad");
        s.remove("gpu/starting");
        s.sync();
        if (s.status() != QSettings::NoError && error) {
            *error = "Settings couldn't be saved.";
            return false;
        }
    }
    // Files that were in use during an update are cleaned up now when possible.
    for (const QString& f : listFiles(m_o.dir))
        if (f.contains(".old-"))
            QFile::remove(f);
    emit progress(100, "Done");
    return true;
}

// ---- uninstall

UninstallJob::UninstallJob(const QString& dir, bool removeSettings, bool removeModels, QObject* parent)
    : QObject(parent)
    , m_dir(cleanDir(dir))
    , m_removeSettings(removeSettings)
    , m_removeModels(removeModels)
{
}

void UninstallJob::run()
{
    if (!copyIn(m_dir)) {
        emit done(false, "PhotoEditorPlus wasn't found in " + QDir::toNativeSeparators(m_dir) + ".");
        return;
    }
    // Only the files the installer put there (install-files.txt). Copies made by the previous
    // installer have no list: then only the program's own files and folders are removed.
    QStringList files;
    QFile list(m_dir + "/install-files.txt");
    if (list.open(QIODevice::ReadOnly)) {
        for (const QString& rel : QString::fromUtf8(list.readAll()).split('\n', Qt::SkipEmptyParts))
            if (!rel.contains("..") && !QDir::isAbsolutePath(rel))
                files << m_dir + "/" + rel.trimmed();
        list.close();
    } else {
        for (const QString& f : listFiles(m_dir)) {
            const QString rel = f.mid(m_dir.size() + 1);
            const QString name = QFileInfo(f).fileName();
            const bool program = rel.contains('/') ? !rel.startsWith("Plug-ins/") : (name.endsWith(".exe", Qt::CaseInsensitive) ||
                                 name.endsWith(".dll", Qt::CaseInsensitive) || name.startsWith("unins") || name == "version.txt");
            if (program)
                files << f;
        }
    }
    int n = 0;
    bool allGone = true;
    for (const QString& f : files) {
        if (QFile::exists(f) && !QFile::remove(f))
            allGone = false;
        if (++n % 20 == 0)
            emit progress(int(n * 90LL / std::max<qsizetype>(1, files.size())), f.mid(m_dir.size() + 1));
    }
    // Remove folders that are now empty (deepest first), and the install folder if empty.
    QStringList dirs;
    QDirIterator it(m_dir, QDir::Dirs | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (it.hasNext())
        dirs << it.next();
    std::sort(dirs.begin(), dirs.end(), [](const QString& a, const QString& b) { return a.size() > b.size(); });
    for (const QString& d : dirs)
        QDir().rmdir(d);
    QDir().rmdir(m_dir);
    emit progress(92, "Shortcuts");
    QFile::remove(shortcutPath(false));
    QFile::remove(shortcutPath(true));
    emit progress(95, "Windows entries");
#ifdef Q_OS_WIN
    {
        QSettings u(kUninstallKey, QSettings::NativeFormat);
        u.remove("");
        // (Setup can also remove a copy that the previous installer made.)
        QSettings old(QString("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\%1").arg(kOldKeyName),
                      QSettings::NativeFormat);
        old.remove("");
    }
    {
        QSettings cls("HKEY_CURRENT_USER\\Software\\Classes", QSettings::NativeFormat);
        cls.remove("Applications/PhotoEditorPlus.exe");
        for (const QString& t : kTypes)
            cls.remove(t + "/OpenWithList/PhotoEditorPlus.exe");
    }
    notifyShell();
#endif
    if (m_removeSettings) {
        emit progress(97, "Settings");
        QSettings s(QSettings::NativeFormat, QSettings::UserScope, "PhotoEditorPlus", "PhotoEditorPlus");
        s.clear();
        // Presets, crash reports and recovery files.
        // (This program uses the app's organisation and name, so these are the app's own folders.)
        // The AI models (gigabytes of downloads) go only when that was ticked too.
        for (auto loc : {QStandardPaths::AppDataLocation, QStandardPaths::AppLocalDataLocation}) {
            const QString base = QStandardPaths::writableLocation(loc);
            if (!base.endsWith("PhotoEditorPlus/PhotoEditorPlus"))
                continue;
            for (const QFileInfo& fi : QDir(base).entryInfoList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot)) {
                if (!m_removeModels && loc == QStandardPaths::AppLocalDataLocation && (fi.fileName() == "Models" || fi.fileName() == "AI"))
                    continue;
                if (fi.isDir())
                    QDir(fi.filePath()).removeRecursively();
                else
                    QFile::remove(fi.filePath());
            }
            QDir().rmdir(base);
        }
    }
    if (m_removeModels) {
        emit progress(98, "AI models");
        for (const QString& d : aiDataDirs())
            QDir(d).removeRecursively();
    }
    emit progress(100, "Done");
    emit done(true, allGone ? QString() : QString("A few files were in use and stay until the next restart."));
}

// Files from the install folder this program is running with right now (relative paths): all the
// copy in the temporary folder needs to start. Asked from Windows rather than kept as a list, because
// a list goes stale: Qt6Network.dll was missing from it once and nobody could uninstall.
static QStringList loadedFiles(const QString& here)
{
    QStringList out;
#ifdef Q_OS_WIN
    std::vector<HMODULE> mods(1024);
    DWORD bytes = 0;
    if (!EnumProcessModules(GetCurrentProcess(), mods.data(), DWORD(mods.size() * sizeof(HMODULE)), &bytes))
        return out;
    mods.resize(std::min(mods.size(), size_t(bytes / sizeof(HMODULE))));
    // Both sides in their full form: a short (8.3) or differently written folder is still the same one.
    const QString base = QFileInfo(here).canonicalFilePath() + "/";
    std::vector<wchar_t> name(32768);
    for (HMODULE m : mods) {
        const DWORD n = GetModuleFileNameW(m, name.data(), DWORD(name.size()));
        const QString f = QFileInfo(QDir::fromNativeSeparators(QString::fromWCharArray(name.data(), int(n)))).canonicalFilePath();
        if (f.startsWith(base, Qt::CaseInsensitive))
            out << f.mid(base.size());
    }
#else
    Q_UNUSED(here);
#endif
    return out;
}

bool relaunchForUninstall(const QString& installDir, const QStringList& extraArgs)
{
    const QString tmp = QDir::tempPath() + "/PEPUninstall-" + QUuid::createUuid().toString(QUuid::Id128).left(8);
    if (!QDir().mkpath(tmp))
        return false;
    const QString here = QCoreApplication::applicationDirPath();
    const QString self = QFileInfo(QCoreApplication::applicationFilePath()).fileName();
    QStringList need = {self};
    need << loadedFiles(here);
    // Loaded only once a window shows, so they may not be in the list above.
    for (const QString& f : QDir(here).entryList({"Qt6Svg.dll", "msvcp140*.dll", "vcruntime140*.dll", "concrt140.dll"}, QDir::Files))
        need << f;
    for (const QString& f : QDir(here + "/platforms").entryList({"qwindows*.dll", "*.so"}, QDir::Files))
        need << "platforms/" + f;
    for (const QString& f : QDir(here + "/styles").entryList(QDir::Files))
        need << "styles/" + f;
    for (const QString& f : need) {
        const QString to = tmp + "/" + f;
        if (QFile::exists(to))
            continue;
        QDir().mkpath(QFileInfo(to).absolutePath());
        if (!QFile::copy(here + "/" + f, to))
            return false;
    }
    return QProcess::startDetached(tmp + "/" + self, QStringList{"--uninstall-from", installDir, "--temp-copy"} + extraArgs, tmp);
}

void scheduleSelfCleanup()
{
#ifdef Q_OS_WIN
    const QString dir = QDir::toNativeSeparators(QCoreApplication::applicationDirPath());
    if (!dir.contains("PEPUninstall-"))
        return;
    QProcess p;
    p.setProgram("cmd.exe");
    p.setWorkingDirectory(QDir::tempPath()); // Windows can't delete the folder a program works in
    p.setNativeArguments(QString("/c ping -n 4 127.0.0.1 > nul & rmdir /s /q \"%1\"").arg(dir));
    p.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* a) { a->flags |= CREATE_NO_WINDOW; });
    p.startDetached();
#endif
}

} // namespace Setup
