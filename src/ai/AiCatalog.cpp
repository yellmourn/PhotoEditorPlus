#include "AiCatalog.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QStandardPaths>

#include <algorithm>

namespace AiCatalog {

namespace {

struct Data {
    bool loaded = false;
    QList<Pack> packs;
    QList<Model> models;
};

Data& data()
{
    static Data d;
    return d;
}

QJsonObject readJson(const QString& path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(f.readAll()).object();
}

void load()
{
    Data& d = data();
    if (d.loaded)
        return;
    d.loaded = true;
    d.packs.clear();
    d.models.clear();
    // A models.json next to the user's packs (from an offline import) wins over the built-in one.
    QJsonObject root = readJson(userModelsDir() + "/models.json");
    if (root.value("version").toInt() < 1)
        root = readJson(":/ai/models.json");
    for (const QJsonValue& v : root.value("packs").toArray()) {
        const QJsonObject o = v.toObject();
        Pack p;
        p.id = o.value("id").toString();
        p.tier = o.value("tier").toInt();
        p.name = o.value("name").toString();
        p.description = o.value("description").toString();
        p.license = o.value("license").toString();
        p.minVramMB = o.value("minVramMB").toInt();
        p.minRamMB = o.value("minRamMB").toInt();
        for (const QJsonValue& fv : o.value("files").toArray()) {
            const QJsonObject fo = fv.toObject();
            PackFile f;
            f.name = fo.value("name").toString();
            f.url = fo.value("url").toString();
            f.sha256 = fo.value("sha256").toString().toLower();
            f.size = qint64(fo.value("size").toDouble());
            for (const QJsonValue& k : fo.value("keep").toArray())
                f.keep << k.toString();
            p.files.push_back(f);
        }
        p.target = o.value("target").toString();
        p.os = o.value("os").toString();
        p.bundled = o.value("bundled").toBool();
        p.old = o.value("old").toBool();
        p.extra = o.value("extra").toBool();
        p.choice = o.value("choice").toString();
        p.terms = o.value("terms").toString();
        for (const QJsonValue& f : o.value("outdated").toArray())
            p.outdated << f.toString();
        p.replaces = o.value("replaces").toString();
        if (!p.id.isEmpty())
            d.packs.push_back(p);
    }
    for (const QJsonValue& v : root.value("models").toArray()) {
        const QJsonObject o = v.toObject();
        Model m;
        m.id = o.value("id").toString();
        m.pack = o.value("pack").toString();
        m.task = o.value("task").toString();
        m.label = o.value("label").toString();
        m.license = o.value("license").toString();
        m.quality = o.value("quality").toInt();
        m.vramMB = o.value("vramMB").toInt();
        m.spec = o;
        if (!m.id.isEmpty())
            d.models.push_back(m);
    }
}

QString appDir()
{
    return QCoreApplication::applicationDirPath();
}

} // namespace

qint64 Pack::totalSize() const
{
    qint64 n = 0;
    for (const PackFile& f : files)
        n += f.size;
    return n;
}

bool Pack::forThisOs() const
{
#ifdef Q_OS_WIN
    return os.isEmpty() || os == "windows";
#else
    return os.isEmpty() || os != "windows";
#endif
}

const QList<Pack>& packs()
{
    load();
    return data().packs;
}

const QList<Model>& models()
{
    load();
    return data().models;
}

const Pack* findPack(const QString& id)
{
    for (const Pack& p : packs())
        if (p.id == id)
            return &p;
    return nullptr;
}

const Model* findModel(const QString& id)
{
    for (const Model& m : models())
        if (m.id == id)
            return &m;
    return nullptr;
}

void reload()
{
    data().loaded = false;
    load();
}

QString userModelsDir()
{
    const QString env = qEnvironmentVariable("PEP_AI_MODELS");
    if (!env.isEmpty())
        return env;
    return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/Models";
}

QString packDir(const QString& id)
{
    return userModelsDir() + "/packs/" + id;
}

QStringList packDirs(const QString& id)
{
    QStringList out;
    for (const QString& d : {packDir(id), appDir() + "/Models/packs/" + id})
        if (QFileInfo(d).isDir())
            out << d;
    return out;
}

static QString findPackFile(const QString& packId, const QString& name)
{
    for (const QString& d : packDirs(packId)) {
        const QString p = d + "/" + name;
        if (QFileInfo::exists(p))
            return p;
    }
    return QString();
}

bool packInstalled(const QString& id)
{
    const Pack* p = findPack(id);
    if (!p || p->files.isEmpty())
        return false;
    if (p->isEngine())
        return engineInstalled(p->target.mid(7));
    for (const PackFile& f : p->files) {
        const QString path = findPackFile(id, f.name);
        if (path.isEmpty() || (f.size > 0 && QFileInfo(path).size() != f.size))
            return false;
    }
    return true;
}

QString modelFile(const Model& m, const QString& key)
{
    const QString name = m.spec.value("files").toObject().value(key).toString();
    if (name.isEmpty())
        return QString();
    return findPackFile(m.pack, name);
}

bool modelInstalled(const Model& m)
{
    const QJsonObject files = m.spec.value("files").toObject();
    if (files.isEmpty())
        return false;
    for (auto it = files.begin(); it != files.end(); ++it)
        if (findPackFile(m.pack, it.value().toString()).isEmpty())
            return false;
    return true;
}

QList<const Model*> installedModels(const QString& task, int maxTier)
{
    QList<const Model*> out;
    for (const Model& m : models()) {
        if (m.task != task)
            continue;
        const Pack* p = findPack(m.pack);
        if (p && (p->tier <= maxTier || p->extra) && modelInstalled(m))
            out << &m;
    }
    std::stable_sort(out.begin(), out.end(), [](const Model* a, const Model* b) { return a->quality > b->quality; });
    return out;
}

const Model* bestModel(const QString& task, int maxTier)
{
    return installedModels(task, maxTier).value(0);
}

QString modelName(const Model& m)
{
    const Pack* p = findPack(m.pack);
    return p && !p->choice.isEmpty() ? p->choice : m.label.isEmpty() ? m.id : m.label;
}

QList<const Model*> modelChoices(const QString& task, int maxTier)
{
    QList<const Model*> out;
    QStringList names;
    for (const Model* m : installedModels(task, maxTier)) {
        if (names.contains(modelName(*m)))
            continue;
        names << modelName(*m);
        out << m;
    }
    return out;
}

QString workerPath()
{
    const QString env = qEnvironmentVariable("PEP_AI_WORKER");
    if (!env.isEmpty())
        return env;
#ifdef Q_OS_WIN
    return appDir() + "/PhotoEditorPlus.AIWorker.exe";
#else
    return appDir() + "/PhotoEditorPlus.AIWorker";
#endif
}

QStringList engineDirs()
{
    QStringList dirs;
    const QString env = qEnvironmentVariable("PEP_AI_ENGINES");
    if (!env.isEmpty())
        dirs << env;
    dirs << QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/AI" << appDir() + "/ai";
    return dirs;
}

bool archiveUnpacked(const QString& dir, const PackFile& f)
{
    for (const QString& k : f.keep) {
        const QFileInfoList found = QDir(dir).entryInfoList({k}, QDir::Files);
        if (found.isEmpty() || found.first().size() == 0)
            return false;
    }
    return true;
}

// 0 = not there, 1 = some files are missing, 2 = complete.
static int engineState(const QString& engine)
{
#ifdef Q_OS_WIN
    const QString lib = "onnxruntime.dll";
#else
    const QString lib = "libonnxruntime.so";
#endif
    // An engine that is downloaded comes in several archives: one of them having arrived isn't enough.
    const Pack* pack = nullptr;
    for (const Pack& p : packs())
        if (p.target == "engine:" + engine && p.forThisOs())
            pack = &p;
    int state = 0;
    for (const QString& d : engineDirs()) {
        if (engine == "cpu" && QFileInfo::exists(d + "/" + lib))
            return 2;
        const QString dir = d + "/" + engine;
        const bool all = QFileInfo::exists(dir + "/" + lib)
                         && (!pack || std::all_of(pack->files.begin(), pack->files.end(), [&](const PackFile& f) { return archiveUnpacked(dir, f); }));
        if (all)
            return 2;
        if (!QDir(dir).isEmpty(QDir::Files))
            state = 1;
    }
    return state;
}

bool engineInstalled(const QString& engine)
{
    return engineState(engine) == 2;
}

bool engineIncomplete(const QString& engine)
{
    return engineState(engine) == 1;
}

QString engineUserDir(const QString& engine)
{
    return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/AI/" + engine;
}

QString packTargetDir(const Pack& p)
{
    return p.isEngine() ? engineUserDir(p.target.mid(7)) : packDir(p.id);
}

bool runtimeInstalled()
{
    return QFileInfo::exists(workerPath()) && (engineInstalled("dml") || engineInstalled("cuda") || engineInstalled("cpu"));
}

bool aiAvailable()
{
    if (!runtimeInstalled())
        return false;
    for (const Model& m : models()) {
        const Pack* p = findPack(m.pack);
        if (p && !p->bundled && modelInstalled(m))
            return true;
    }
    return false;
}

QString hardwareProfilePath()
{
    return userModelsDir() + "/hardware_profile.json";
}

QJsonObject hardwareProfile()
{
    return readJson(hardwareProfilePath());
}

bool writeHardwareProfile(const QJsonObject& o)
{
    QDir().mkpath(userModelsDir());
    QSaveFile f(hardwareProfilePath());
    if (!f.open(QIODevice::WriteOnly))
        return false;
    f.write(QJsonDocument(o).toJson());
    return f.commit();
}

QStringList tierPacks(int tier)
{
    QStringList ids, replaced;
    for (const Pack& p : packs())
        if (p.tier >= 0 && p.tier <= tier && !p.isEngine() && !p.bundled && !p.old && !p.extra) {
            ids << p.id;
            replaced << p.replaces;
        }
    ids.removeIf([&replaced](const QString& id) { return replaced.contains(id); });
    return ids;
}

QStringList imageModelPacks(int tier)
{
    QStringList own, others;
    const QStringList all = tierPacks(tier);
    for (const Pack& p : packs())
        if (!p.choice.isEmpty() && p.tier <= tier && p.terms.isEmpty()) { // (setup has no page for a model's own license)
            if (p.extra)
                others << p.id;
            else if (all.contains(p.id))
                own << p.id;
        }
    return own + others;
}

int recommendedTier(int vramMB, int ramMB, bool dx12)
{
    // Dedicated VRAM decides the GPU tiers; shared memory doesn't count.
    if (dx12 && vramMB >= 11 * 1024 + 512 && ramMB >= 16 * 1024)
        return 3;
    if (dx12 && vramMB >= 7 * 1024 + 512 && ramMB >= 16 * 1024)
        return 2;
    if (dx12 && vramMB >= 3 * 1024 + 512 && ramMB >= 8 * 1024)
        return 1;
    if (ramMB >= 8 * 1024 - 512)
        return 0;
    return -1;
}

QString sha256Of(const QString& path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return QString();
    QCryptographicHash h(QCryptographicHash::Sha256);
    if (!h.addData(&f))
        return QString();
    return QString::fromLatin1(h.result().toHex());
}

QString checkFile(const QString& path, const PackFile& f)
{
    const QFileInfo fi(path);
    if (!fi.exists())
        return QString("%1 is missing.").arg(f.name);
    if (f.size > 0 && fi.size() != f.size)
        return QString("%1 has the wrong size (%2 instead of %3 bytes).").arg(f.name).arg(fi.size()).arg(f.size);
    if (!f.sha256.isEmpty() && sha256Of(path) != f.sha256)
        return QString("%1 is damaged (its checksum doesn't match).").arg(f.name);
    return QString();
}

} // namespace AiCatalog
