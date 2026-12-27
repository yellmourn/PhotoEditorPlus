#include "PyPlugins.h"

#include "CrashLog.h"
#include "FilterUtil.h"
#include "HighBit.h"
#include "SafeFile.h"
#include "ToolLayout.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonDocument>
#include <QMutex>
#include <QPointer>
#include <QProcess>
#include <QRegularExpression>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>
#include <QThread>
#include <QWaitCondition>
#include <QtConcurrent>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <deque>
#include <map>

namespace PyPlugins {

namespace {

QString hostFolder()
{
    const QString own = qEnvironmentVariable("PEP_PYTHON_DIR");
    return own.isEmpty() ? QCoreApplication::applicationDirPath() + "/python" : own;
}

QString interpreter()
{
    const QString own = qEnvironmentVariable("PEP_PYTHON");
    if (!own.isEmpty())
        return own;
#ifdef Q_OS_WIN
    return hostFolder() + "/runtime/python.exe";
#else
    return QStandardPaths::findExecutable("python3");
#endif
}

// PEP_PLUGIN_TRACE=1 writes down what goes back and forth, with times, and where a plug-in is that takes long.
void trace(const QString& line)
{
    static const bool on = qEnvironmentVariableIsSet("PEP_PLUGIN_TRACE");
    if (!on)
        return;
    static QElapsedTimer time;
    static QMutex mutex;
    QMutexLocker lock(&mutex);
    if (!time.isValid())
        time.start();
    fprintf(stderr, "[plug-in %.2f] %s\n", time.elapsed() / 1000.0, line.toUtf8().constData());
    fflush(stderr);
}

bool onMainThread() { return QCoreApplication::instance() && QThread::currentThread() == QCoreApplication::instance()->thread(); }

// ------------------------------------------------------------------ messages (pyhost/pep/_wire.py)

template <class T> void put(QByteArray& b, T v) { b.append(reinterpret_cast<const char*>(&v), sizeof(T)); }

QJsonValue packed(const QVariant& v, QList<QImage>& blocks)
{
    if (v.metaType() == QMetaType::fromType<QImage>()) {
        const QImage img = v.value<QImage>();
        if (img.isNull())
            return QJsonValue();
        const char* kind = img.format() == QImage::Format_Grayscale8 ? "gray8" : img.format() == QImage::Format_RGBA8888 ? "rgba8" : "rgbaf";
        blocks << img;
        return QJsonObject{{"$block", blocks.size() - 1}, {"w", img.width()}, {"h", img.height()}, {"kind", kind}};
    }
    if (v.metaType() == QMetaType::fromType<QVariantMap>()) {
        QJsonObject o;
        const QVariantMap m = v.toMap();
        for (auto it = m.begin(); it != m.end(); ++it)
            o[it.key()] = packed(it.value(), blocks);
        return o;
    }
    if (v.metaType() == QMetaType::fromType<QVariantList>()) {
        QJsonArray a;
        for (const QVariant& x : v.toList())
            a << packed(x, blocks);
        return a;
    }
    return QJsonValue::fromVariant(v);
}

QVariant unpacked(const QJsonValue& v, const QList<QByteArray>& blocks, bool* ok)
{
    if (v.isObject()) {
        const QJsonObject o = v.toObject();
        if (o.contains("$block")) {
            const int n = o["$block"].toInt(-1), w = o["w"].toInt(), h = o["h"].toInt();
            const QString kind = o["kind"].toString();
            const QImage::Format f = kind == "gray8" ? QImage::Format_Grayscale8 : kind == "rgba8" ? QImage::Format_RGBA8888 : QImage::Format_RGBA32FPx4;
            const qint64 row = qint64(w) * (kind == "gray8" ? 1 : kind == "rgba8" ? 4 : 16);
            if (n < 0 || n >= blocks.size() || w < 1 || h < 1 || blocks[n].size() != row * h) {
                *ok = false;
                return {};
            }
            QImage img(w, h, f);
            if (img.isNull()) {
                *ok = false;
                return {};
            }
            for (int y = 0; y < h; ++y)
                std::memcpy(img.scanLine(y), blocks[n].constData() + row * y, size_t(row));
            return img;
        }
        QVariantMap m;
        for (auto it = o.begin(); it != o.end(); ++it)
            m[it.key()] = unpacked(it.value(), blocks, ok);
        return m;
    }
    if (v.isArray()) {
        QVariantList l;
        for (const QJsonValue& x : v.toArray())
            l << unpacked(x, blocks, ok);
        return l;
    }
    return v.toVariant();
}

} // namespace

// ------------------------------------------------------------------ the process

// Starts Python and passes messages on. Python only ever answers: after a message to it, everything it says is read until it
// asks for something ("call") or is done.
class Host::Thread : public QThread
{
public:
    QMutex mutex;
    QWaitCondition wake;             // for this thread
    QWaitCondition news;             // for the one who waits for an answer
    std::deque<QVariantMap> out, in;
    std::atomic<bool> quit{false}, dead{false};

    void send(const QVariantMap& m)
    {
        QMutexLocker lock(&mutex);
        out.push_back(m);
        wake.wakeAll();
    }

protected:
    void run() override
    {
        QProcess p;
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        for (const QString& k : env.keys())
            if (k.startsWith("PYTHON", Qt::CaseInsensitive))
                env.remove(k);
        if (!env.contains("OPENBLAS_NUM_THREADS")) // (it takes memory for each)
            env.insert("OPENBLAS_NUM_THREADS", QString::number(std::clamp(QThread::idealThreadCount(), 1, 8)));
        p.setProcessEnvironment(env);
        p.setWorkingDirectory(QDir::tempPath());
        p.start(interpreter(), {"-I", "-B", "-X", "utf8", QDir::toNativeSeparators(hostFolder() + "/host.py")});
        QByteArray errors;
        auto end = [&](const QString& why) {
            errors += p.readAllStandardError();
            p.kill();
            p.waitForFinished(3000);
            QMutexLocker lock(&mutex);
            dead = true;
            in.push_back({{"t", "gone"}, {"error", why}, {"details", QString::fromUtf8(errors.right(6000))}});
            news.wakeAll();
        };
        if (!p.waitForStarted(20000))
            return end("Python could not be started.");
        bool mine = false;           // our turn to speak ("ready" comes first)
        QByteArray got;
        QElapsedTimer listening;
        while (!quit) {
            if (mine) {
                QVariantMap m;
                {
                    QMutexLocker lock(&mutex);
                    while (out.empty() && !quit)
                        wake.wait(&mutex);
                    if (quit)
                        break;
                    m = std::move(out.front());
                    out.pop_front();
                }
                QList<QImage> blocks;
                const QByteArray text = QJsonDocument(packed(m, blocks).toObject()).toJson(QJsonDocument::Compact);
                m.clear();
                QByteArray b;
                put(b, quint32(text.size()));
                put(b, quint32(blocks.size()));
                b += text;
                p.write(b);
                for (const QImage& img : blocks) {
                    const qsizetype row = qsizetype(img.width()) * img.depth() / 8;
                    b.clear();
                    put(b, quint64(row * img.height()));
                    p.write(b);
                    if (row == img.bytesPerLine()) {
                        p.write(reinterpret_cast<const char*>(img.constBits()), row * img.height());
                    } else {
                        for (int y = 0; y < img.height(); ++y)
                            p.write(reinterpret_cast<const char*>(img.constScanLine(y)), row);
                    }
                }
                while (p.bytesToWrite() > 0 && !quit)
                    if (!p.waitForBytesWritten(50) && p.state() == QProcess::NotRunning)
                        break;
                mine = false;
                listening.start();
            }
            if (listening.isValid() && listening.elapsed() > 4000) {
                trace(QString("still listening: %1 bytes here, %2 to read, %3 to write, state %4").arg(got.size()).arg(p.bytesAvailable()).arg(p.bytesToWrite()).arg(p.state()));
                listening.start();
            }
            // Listen until it is our turn again.
            if (p.bytesAvailable() == 0 && !p.waitForReadyRead(50) && p.state() == QProcess::NotRunning && p.bytesAvailable() == 0)
                return end("The plug-in stopped unexpectedly.");
            const QByteArray said = p.readAllStandardError();
            if (!said.isEmpty())
                trace("Python: " + QString::fromUtf8(said).trimmed());
            errors = (errors + said).right(20000);
            got += p.readAllStandardOutput();
            while (!mine) {
                if (got.size() < 8)
                    break;
                quint32 length, count;
                std::memcpy(&length, got.constData(), 4);
                std::memcpy(&count, got.constData() + 4, 4);
                qint64 at = 8 + qint64(length);
                std::vector<std::pair<qint64, qint64>> parts;
                bool whole = got.size() >= at;
                for (quint32 i = 0; i < count && whole; ++i) {
                    quint64 n = 0;
                    if (got.size() < at + 8) {
                        whole = false;
                        break;
                    }
                    std::memcpy(&n, got.constData() + at, 8);
                    at += 8;
                    parts.push_back({at, qint64(n)});
                    at += qint64(n);
                    if (got.size() < at) {
                        whole = false;
                        got.reserve(at);
                    }
                }
                if (!whole)
                    break;
                const QJsonObject o = QJsonDocument::fromJson(QByteArray::fromRawData(got.constData() + 8, length)).object();
                QList<QByteArray> blocks;
                for (const auto& [from, n] : parts)
                    blocks << QByteArray::fromRawData(got.constData() + from, n);
                bool ok = true;
                QVariantMap m = unpacked(o, blocks, &ok).toMap();
                blocks.clear();
                got.remove(0, at);
                if (!ok || o.isEmpty())
                    return end("The plug-in's answer could not be read.");
                const QString t = m.value("t").toString();
                if (t == "done" && !m.value("ok").toBool())
                    m["printed"] = QString::fromUtf8(errors.right(2000));
                if (t == "done")
                    errors.clear();
                mine = t != "progress";
                QMutexLocker lock(&mutex);
                in.push_back(std::move(m));
                news.wakeAll();
            }
        }
        p.closeWriteChannel();
        if (!p.waitForFinished(dead ? 0 : 300))
            p.kill();
        p.waitForFinished(3000);
    }
};

Host::Host() : m_thread(std::make_unique<Thread>()) { m_thread->start(); }

Host::~Host()
{
    m_thread->quit = true;
    {
        QMutexLocker lock(&m_thread->mutex);
        m_thread->wake.wakeAll();
    }
    m_thread->wait();
}

bool Host::dead() const { return m_thread->dead || m_thread->quit; }

QVariantMap Host::run(const QVariantMap& job, const Handlers& h)
{
    Thread& t = *m_thread;
    trace("job " + job.value("kind").toString() + " " + job.value("id").toString() + (dead() ? " (process is gone)" : ""));
    t.send(job);
    float percent = -1;
    for (;;) {
        QVariantMap m;
        {
            QMutexLocker lock(&t.mutex);
            if (t.in.empty())
                t.news.wait(&t.mutex, 30);
            if (!t.in.empty()) {
                m = std::move(t.in.front());
                t.in.pop_front();
            }
        }
        const QString kind = m.value("t").toString();
        if (kind == "done") {
            trace("done");
            return m;
        }
        if (kind == "gone") {
            m["ok"] = false;
            CrashLog::note("Plug-in process ended: " + m.value("details").toString().right(300));
            return m;
        }
        if (kind == "progress")
            percent = m.value("v").toFloat();
        if (kind == "call") {
            QString error;
            trace("call " + m.value("fn").toString());
            const QVariant v = h.call ? h.call(m.value("fn").toString(), m.value("a").toList(), &error) : QVariant();
            if (!h.call)
                error = "A filter only changes the pixels it is given. Make it a command to do more.";
            trace("answered");
            t.send({{"t", "reply"}, {"ok", error.isEmpty()}, {"value", v}, {"error", error}});
        }
        QElapsedTimer busy;
        busy.start();
        const bool go = !h.alive || h.alive(percent);
        if (busy.elapsed() > 500)
            trace(QString("the program itself was busy for %1 ms").arg(busy.elapsed()));
        if (!go) {
            trace("stopped");
            t.quit = true; // Python can't be interrupted safely: the process goes
            QMutexLocker lock(&t.mutex);
            t.wake.wakeAll();
            return {{"ok", false}, {"stopped", true}, {"error", "Stopped."}};
        }
    }
}

namespace {
QMutex g_poolMutex;
std::vector<std::unique_ptr<Host>> g_pool;
bool g_closing = false;

void closePool()
{
    QMutexLocker lock(&g_poolMutex);
    g_closing = true;
    g_pool.clear();
}
} // namespace

void endWaitingHosts()
{
    QMutexLocker lock(&g_poolMutex);
    g_pool.clear();
}

std::shared_ptr<Host> borrowHost()
{
    static const bool once = [] { qAddPostRoutine(closePool); return true; }();
    Q_UNUSED(once)
    std::unique_ptr<Host> h;
    {
        QMutexLocker lock(&g_poolMutex);
        while (!h && !g_pool.empty()) {
            h = std::move(g_pool.back());
            g_pool.pop_back();
            if (h->dead())
                h.reset();
        }
    }
    if (!h)
        h = std::make_unique<Host>();
    return std::shared_ptr<Host>(h.release(), [](Host* x) {
        std::unique_ptr<Host> own(x);
        QMutexLocker lock(&g_poolMutex);
        if (!g_closing && !own->dead() && g_pool.size() < 2)
            g_pool.push_back(std::move(own));
        lock.unlock(); // (ending one takes a moment)
    });
}

// ------------------------------------------------------------------ what there is

bool available()
{
    static const bool yes = [] {
        const QString py = interpreter();
        return !py.isEmpty() && QFileInfo(py).isExecutable() && QFileInfo::exists(hostFolder() + "/host.py");
    }();
    return yes;
}

QString guide()
{
    QFile f(hostFolder() + "/GUIDE.md");
    // (on Windows the file may have been checked out with the line ends of Windows)
    return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()).remove('\r') : QString();
}

QString userFolder()
{
    const QString own = qEnvironmentVariable("PEP_PYTHON_PLUGINS");
    const QString dir = own.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/Python Plug-ins" : own;
    QDir().mkpath(dir);
    return dir;
}

QString dataFolder(const QString& key)
{
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/Plug-in Data/" + key;
}

namespace {

QString mainFile(const QString& path) { return QFileInfo(path).isDir() ? path + "/__init__.py" : path; }

QString hashOf(const QString& path)
{
    QCryptographicHash h(QCryptographicHash::Sha256);
    auto add = [&h](const QString& file) {
        QFile f(file);
        if (f.open(QIODevice::ReadOnly))
            h.addData(f.readAll());
    };
    if (!QFileInfo(path).isDir()) {
        add(path);
        return h.result().toHex();
    }
    QStringList files; // every program text in it
    QDirIterator it(path, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext())
        if (const QString f = it.next(); !f.endsWith(".pyc"))
            files << f;
    files.sort();
    for (const QString& f : files) {
        h.addData(f.mid(path.size()).toUtf8());
        if (QFileInfo(f).size() < 20000000)
            add(f);
    }
    return h.result().toHex();
}

QString cacheFile()
{
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    QDir().mkpath(dir);
    return dir + "/plug-ins.json";
}

// Descriptions made by another version of the program don't count.
QString cacheKey(const Plugin& p)
{
    static const QString host = QString(APP_VERSION) + QString::number(QFileInfo(hostFolder() + "/pep/__init__.py").size()) + "-"
                                + QString::number(QFileInfo(hostFolder() + "/host.py").size());
    return p.hash + "-" + host;
}

QStringList offList() { return QSettings().value("plugins/off").toStringList(); }

QVariantMap baseJob(const Plugin& p, const char* kind)
{
    return {{"kind", kind}, {"path", QDir::toNativeSeparators(p.path)}, {"hash", QFileInfo(p.path).isDir() ? QString() : p.hash},
            {"data", QDir::toNativeSeparators(dataFolder(p.key))}, {"needs", QVariant(p.needs)}, {"title", p.name}};
}

void fail(Plugin& p, const QVariantMap& answer)
{
    p.error = answer.value("error").toString();
    if (p.error.isEmpty())
        p.error = "It could not be loaded.";
    p.details = answer.value("details").toString();
    p.line = answer.value("line").toInt();
}

// Peek and describe, on any thread. Returns the description (empty: see p.error).
QVariantMap describe(Plugin& p)
{
    const auto host = borrowHost();
    QElapsedTimer time;
    time.start();
    const auto inTime = [&time](float) { return time.elapsed() < 60000; };
    const QVariantMap a = host->run(baseJob(p, "describe"), {{}, inTime});
    if (a.value("ok").toBool())
        return a;
    fail(p, a);
    if (a.value("stopped").toBool())
        p.error = "It took too long to load.";
    return {};
}

void applyFilter(const Item& item, QImage& img, const QJsonObject& params, const Filters::Context& c);

QMutex g_defMutex;
std::map<QString, std::shared_ptr<Filters::Def>> g_defs;
std::vector<std::shared_ptr<Filters::Def>> g_oldDefs; // someone may still hold a pointer to one
QHash<QString, std::pair<Item, QVariantMap>> g_jobs;  // for every thread: the item and its base job

} // namespace

Catalog& Catalog::get()
{
    static Catalog* c = new Catalog; // (stays: threads may ask to the end)
    return *c;
}

const Plugin* Catalog::find(const QString& key) const
{
    for (const Plugin& p : m_plugins)
        if (p.key == key)
            return &p;
    return nullptr;
}

const Item* Catalog::item(const QString& id) const
{
    for (const Plugin& p : m_plugins)
        if (p.state == Plugin::On)
            for (const Item& i : p.items)
                if (i.id == id)
                    return &i;
    return nullptr;
}

std::vector<Item> Catalog::items(Item::Kind kind) const
{
    std::vector<Item> out;
    for (const Plugin& p : m_plugins)
        if (p.state == Plugin::On)
            for (const Item& i : p.items)
                if (i.kind == kind)
                    out.push_back(i);
    std::sort(out.begin(), out.end(), [](const Item& a, const Item& b) { return a.name.compare(b.name, Qt::CaseInsensitive) < 0; });
    return out;
}

bool Catalog::peek(Plugin& p)
{
    const QVariantMap a = borrowHost()->run(baseJob(p, "peek"), {});
    if (!a.value("ok").toBool()) {
        fail(p, a);
        return false;
    }
    if (const QString n = a.value("name").toString(); !n.isEmpty())
        p.name = n;
    p.version = a.value("version").toString();
    p.author = a.value("author").toString();
    p.about = a.value("about").toString();
    p.needs = a.value("needs").toStringList();
    if (!a.value("pep").toBool() || a.value("adds").toInt() < 1) {
        p.error = "This isn't a plug-in for PhotoEditorPlus: it adds no filter, command or tool.";
        return false;
    }
    p.error.clear();
    return true;
}

void Catalog::take(Plugin& p, const QVariantMap& d)
{
    p.items.clear();
    const QVariantMap info = d.value("info").toMap();
    if (const QString n = info.value("name").toString(); !n.isEmpty())
        p.name = n;
    const std::pair<const char*, Item::Kind> kinds[] = {{"filters", Item::Filter}, {"commands", Item::Command}, {"tools", Item::Tool}};
    for (const auto& [list, kind] : kinds)
        for (const QVariant& v : d.value(list).toList()) {
            const QVariantMap m = v.toMap();
            Item i;
            i.kind = kind;
            i.plugin = p.key;
            i.id = "py:" + p.key + "/" + m.value("id").toString();
            i.name = m.value("name").toString();
            i.about = m.value("about").toString();
            i.settings = QJsonArray::fromVariantList(m.value("settings").toList());
            i.shortcut = m.value("shortcut").toString();
            i.needsDocument = m.value("document", true).toBool();
            i.cursor = m.value("cursor").toString();
            i.hint = m.value("hint").toString();
            i.hover = m.value("hover").toBool();
            i.keys = m.value("keys").toBool();
            i.colors = m.value("colors").toBool();
            p.items.push_back(i);
        }
}

void Catalog::load(Plugin& p)
{
    if (!peek(p)) {
        p.state = Plugin::Broken;
        return;
    }
    const QVariantMap d = describe(p);
    if (d.isEmpty()) {
        p.state = Plugin::Broken;
        return;
    }
    take(p, d);
}

void Catalog::rescan(bool wait)
{
    ++m_round;
    trace("looking for plug-ins");
    std::vector<Plugin> now;
    auto look = [&now](const QString& dir, bool builtIn) {
        for (const QFileInfo& f : QDir(dir).entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name | QDir::IgnoreCase)) {
            if (f.fileName().startsWith('_') || f.fileName().startsWith('.'))
                continue;
            if (f.isDir() ? !QFileInfo::exists(f.filePath() + "/__init__.py") : f.suffix().compare("py", Qt::CaseInsensitive) != 0)
                continue;
            Plugin p;
            p.key = f.isDir() ? f.fileName() : f.completeBaseName();
            p.path = f.absoluteFilePath();
            p.builtIn = builtIn;
            p.name = QString(p.key).replace('_', ' ');
            // The person's own comes first: it can take the place of a ready-made one.
            if (std::any_of(now.begin(), now.end(), [&](const Plugin& o) { return o.key.compare(p.key, Qt::CaseInsensitive) == 0; }))
                continue;
            p.hash = hashOf(p.path);
            now.push_back(p);
        }
    };
    if (available()) {
        look(userFolder(), false);
        look(hostFolder() + "/plugins", true);
    }
    const QStringList off = offList();
    QSettings s;
    QFile cf(cacheFile());
    QJsonObject cache = cf.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(cf.readAll()).object() : QJsonObject();
    cf.close(); // (Windows can't replace a file that is still open)
    std::vector<Plugin> todo;
    for (Plugin& p : now) {
        const QString yes = s.value("plugins/on/" + p.key).toString();
        if (p.builtIn)
            p.state = off.contains(p.key) ? Plugin::Off : Plugin::On;
        else if (yes == p.hash)
            p.state = off.contains(p.key) ? Plugin::Off : Plugin::On;
        else if (s.value("plugins/seen/" + p.key).toString() == p.hash)
            p.state = Plugin::Off;
        else
            p.state = yes.isEmpty() ? Plugin::New : Plugin::Changed;
        // One that is known stays as it is: it must not be gone for a moment while somebody uses it.
        const auto before = std::find_if(m_plugins.begin(), m_plugins.end(), [&](const Plugin& o) {
            return o.path == p.path && o.hash == p.hash && !o.items.empty() && o.state != Plugin::Broken;
        });
        const QJsonObject known = cache.value(p.key).toObject();
        if (before != m_plugins.end()) {
            const Plugin::State state = p.state;
            p = *before;
            p.state = state;
        } else if (known.value("for").toString() == cacheKey(p)) {
            const QVariantMap k = known.toVariantMap();
            p.name = k.value("name").toString();
            p.version = k.value("version").toString();
            p.author = k.value("author").toString();
            p.about = k.value("about").toString();
            p.needs = k.value("needs").toStringList();
            take(p, k.value("adds").toMap());
        } else if (p.state == Plugin::On) {
            todo.push_back(p);
        }
    }
    m_plugins = std::move(now);
    auto keep = [this](const std::vector<std::pair<Plugin, QVariantMap>>& done) {
        QFile f(cacheFile());
        QJsonObject c = f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll()).object() : QJsonObject();
        f.close();
        for (const auto& [loaded, d] : done)
            for (Plugin& p : m_plugins)
                if (p.key == loaded.key && p.hash == loaded.hash) {
                    const Plugin::State state = p.state;
                    p = loaded;
                    p.state = d.isEmpty() ? Plugin::Broken : state;
                    if (d.isEmpty())
                        continue;
                    take(p, d);
                    c[p.key] = QJsonObject{{"for", cacheKey(p)}, {"name", p.name}, {"version", p.version}, {"author", p.author}, {"about", p.about},
                                           {"needs", QJsonArray::fromStringList(p.needs)}, {"adds", QJsonObject::fromVariantMap(d)}};
                }
        SafeFile::write(cacheFile(), QJsonDocument(c).toJson(QJsonDocument::Compact));
    };
    auto work = [](std::vector<Plugin> list) {
        std::vector<std::pair<Plugin, QVariantMap>> done;
        for (Plugin& p : list) {
            QVariantMap d;
            if (Catalog::get().peek(p))
                d = describe(p);
            done.push_back({p, d});
        }
        return done;
    };
    if (!todo.empty() && wait) {
        keep(work(todo));
    } else if (!todo.empty()) {
        const int round = m_round;
        (void)QtConcurrent::run([this, todo, work, keep, round] {
            const auto done = work(todo);
            QMetaObject::invokeMethod(this, [this, done, keep, round] {
                if (round != m_round)
                    return;
                keep(done);
                publish();
                emit changed();
            }, Qt::QueuedConnection);
        });
    }
    publish();
    emit changed();
}

void Catalog::publish()
{
    {
        QMutexLocker lock(&g_defMutex);
        for (auto& [id, d] : g_defs)
            g_oldDefs.push_back(d);
        g_defs.clear();
        g_jobs.clear();
        for (const Plugin& p : m_plugins) {
            if (p.state != Plugin::On)
                continue;
            for (const Item& i : p.items) {
                QVariantMap job = baseJob(p, i.kind == Item::Filter ? "filter" : i.kind == Item::Command ? "command" : "tool");
                job["id"] = i.id.section('/', 1);
                job["title"] = i.name;
                g_jobs.insert(i.id, {i, job});
                if (i.kind != Item::Filter)
                    continue;
                auto d = std::make_shared<Filters::Def>(settingsDef(i));
                d->run = [i](QImage& img, const QJsonObject& params, const Filters::Context& c) { applyFilter(i, img, params, c); };
                g_defs[i.id] = d;
            }
        }
    }
    // The tool bar knows its tools by their names: one that is taken gets a number.
    QSet<QString> taken;
    for (const ToolGroup& g : defaultToolGroups())
        for (const ToolVariant& v : g.items)
            taken << v.name;
    std::vector<ToolVariant> tools;
    int n = 0;
    for (const Item& i : items(Item::Tool)) {
        QString name = i.name;
        for (int k = 2; taken.contains(name); ++k)
            name = QString("%1 (%2)").arg(i.name).arg(k);
        taken << name;
        tools.push_back({name, ":/icons/plugin-tool.svg", QString(), ToolId::Plugin, n++, true});
    }
    ToolLayout::setPluginTools(tools);
}

void Catalog::setOn(const QString& key, bool on)
{
    const Plugin* p = find(key);
    if (!p)
        return;
    QSettings s;
    QStringList off = offList();
    off.removeAll(key);
    if (!on)
        off << key;
    s.setValue("plugins/off", off);
    if (on && !p->builtIn)
        s.setValue("plugins/on/" + key, p->hash);
    rescan(true);
}

void Catalog::setSeen(const QString& key)
{
    const Plugin* p = find(key);
    if (!p)
        return;
    QSettings().setValue("plugins/seen/" + key, p->hash);
    rescan();
}

static bool copyFolder(const QString& from, const QString& to)
{
    if (!QDir().mkpath(to))
        return false;
    for (const QFileInfo& f : QDir(from).entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks)) {
        if (f.fileName() == "__pycache__" || f.fileName() == ".git")
            continue;
        if (f.isDir() ? !copyFolder(f.filePath(), to + "/" + f.fileName()) : !QFile::copy(f.filePath(), to + "/" + f.fileName()))
            return false;
    }
    return true;
}

QString Catalog::add(const QString& path, QString* error)
{
    const QFileInfo f(path);
    if (f.isDir()) {
        if (!QFileInfo::exists(path + "/__init__.py")) {
            *error = "This folder isn't a plug-in: it has no file __init__.py.";
            return {};
        }
        const QString to = userFolder() + "/" + f.fileName();
        if (f.absoluteFilePath() == QFileInfo(to).absoluteFilePath())
            return f.fileName();
        if (QFileInfo::exists(to)) {
            *error = QString("There is a plug-in folder \"%1\" already. Remove it in the Plug-in Manager first.").arg(f.fileName());
            return {};
        }
        if (!copyFolder(path, to)) {
            QDir(to).removeRecursively();
            *error = "The folder could not be copied.";
            return {};
        }
        rescan();
        return f.fileName();
    }
    QFile in(path);
    if (!in.open(QIODevice::ReadOnly) || in.size() > 20000000) {
        *error = "The file could not be read.";
        return {};
    }
    const QString to = userFolder() + "/" + f.completeBaseName() + ".py";
    if (QFileInfo(to) != f && !SafeFile::write(to, in.readAll(), error))
        return {};
    rescan();
    return f.completeBaseName();
}

QString Catalog::addText(const QString& text, const QString& name, QString* error)
{
    QString code = text;
    // An answer from a chat: only the program in it counts (the longest block between ``` lines).
    static const QRegularExpression fence("^[ \\t]*```[^\\n]*\\n(.*?)^[ \\t]*```", QRegularExpression::MultilineOption | QRegularExpression::DotMatchesEverythingOption);
    QString best;
    for (auto it = fence.globalMatch(QString(text).replace("\r\n", "\n")); it.hasNext();)
        if (const QString b = it.next().captured(1); b.size() > best.size() && b.contains("pep"))
            best = b;
    if (!best.isEmpty())
        code = best;
    if (!code.contains(QRegularExpression("\\bimport\\s+pep\\b|\\bfrom\\s+pep\\b"))) {
        *error = "There is no plug-in in this text. It should contain the line \"import pep\".";
        return {};
    }
    QString file = name;
    if (file.isEmpty()) {
        static const QRegularExpression said("pep\\.plugin\\(\\s*(?:name\\s*=\\s*)?[\"']([^\"']+)[\"']"), any("@pep\\.(?:filter|command|tool)\\(\\s*[\"']([^\"']+)[\"']");
        const auto a = said.match(code), b = any.match(code);
        file = a.hasMatch() ? a.captured(1) : b.hasMatch() ? b.captured(1) : QString("My plug-in");
    }
    file = file.toLower().replace(QRegularExpression("[^a-z0-9]+"), "_").remove(QRegularExpression("^_+|_+$")).left(60);
    if (file.isEmpty())
        file = "my_plug_in";
    if (!code.endsWith('\n'))
        code += '\n';
    if (!SafeFile::write(userFolder() + "/" + file + ".py", code.toUtf8(), error))
        return {};
    rescan();
    return file;
}

bool Catalog::remove(const QString& key, QString* error)
{
    const Plugin* p = find(key);
    if (!p || p->builtIn)
        return false;
    if (!QFile::moveToTrash(p->path)) {
        *error = "The file could not be put into the Recycle Bin.";
        return false;
    }
    QSettings s;
    s.remove("plugins/on/" + key);
    s.remove("plugins/seen/" + key);
    QStringList off = offList();
    off.removeAll(key);
    s.setValue("plugins/off", off);
    rescan();
    return true;
}

// ------------------------------------------------------------------ running

QVariantMap jobFor(const Item& item, const QJsonObject& settings)
{
    QMutexLocker lock(&g_defMutex);
    QVariantMap job = g_jobs.value(item.id).second;
    job["settings"] = settings.toVariantMap();
    return job;
}

QString problemText(const QVariantMap& a)
{
    QString t = a.value("error").toString();
    if (a.value("t").toString() == "gone")
        t = "The plug-in stopped unexpectedly.";
    if (!a.value("plain").toBool() && a.value("line").toInt() > 0)
        t += QString("\n\nLine %1: %2").arg(a.value("line").toInt()).arg(a.value("code").toString().left(200));
    return t;
}

QVariantMap runCommand(const Item& item, const QJsonObject& settings, const Script::App& app, const std::function<bool(float)>& alive,
                       const std::function<void(const QString&)>& beforeCall)
{
    CrashLog::note("Plug-in command: " + item.name);
    QVariantMap a;
    {
        Script::Bridge bridge(app);
        const auto host = borrowHost();
        a = host->run(jobFor(item, settings), {[&](const QString& fn, const QVariantList& args, QString* error) {
                                                   if (beforeCall)
                                                       beforeCall(fn);
                                                   return bridge.call(fn, args, error);
                                               }, alive});
        bridge.finish(item.name, a.value("ok").toBool());
    }
    return a;
}

// ------------------------------------------------------------------ filters

namespace {
thread_local QVariantMap t_problem;
std::function<bool(float)> g_alive;

struct Kept {
    QByteArray key;
    QImage result;
};
Kept g_kept; // main thread only

QByteArray keyOf(const QString& id, const QJsonObject& params, const QImage& img)
{
    QCryptographicHash h(QCryptographicHash::Md5);
    h.addData(id.toUtf8());
    h.addData(QJsonDocument(params).toJson(QJsonDocument::Compact));
    h.addData(QByteArray::number(img.width()) + "x" + QByteArray::number(img.height()));
    const qsizetype row = qsizetype(img.width()) * img.depth() / 8;
    for (int y = 0; y < img.height(); ++y)
        h.addData(QByteArray::fromRawData(reinterpret_cast<const char*>(img.constScanLine(y)), row));
    return h.result();
}

qint64 limitMs()
{
    return qEnvironmentVariableIsSet("PEP_PYTHON_LIMIT") ? qEnvironmentVariableIntValue("PEP_PYTHON_LIMIT") : 120000;
}

// What a filter does in Filters::run().
void applyFilter(const Item& item, QImage& img, const QJsonObject& given, const Filters::Context& c)
{
    t_problem.clear();
    if (img.isNull())
        return;
    if (img.format() != QImage::Format_ARGB32_Premultiplied)
        img = img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    QImage result;
    if (onMainThread() && !g_kept.key.isEmpty() && g_kept.key == keyOf(item.id, given, img))
        result = g_kept.result;
    g_kept = {};
    if (result.isNull()) {
        QImage in = img;
        if (HighBit::filterIsDeep(img)) {
            const Filters::util::FImg floats = Filters::util::toF(img);
            in = QImage(floats.w, floats.h, QImage::Format_RGBA32FPx4_Premultiplied);
            for (int y = 0; y < floats.h; ++y)
                std::memcpy(in.scanLine(y), floats.px(0, y), size_t(floats.w) * 16);
        }
        std::function<bool(float)> alive = onMainThread() ? g_alive : std::function<bool(float)>();
        QElapsedTimer time;
        time.start();
        if (!alive) // nobody can press Stop (smart filters being drawn again): one that hangs must not hold up the program
            alive = [&time](float) { return time.elapsed() < limitMs(); };
        result = runFilter(item, in, given, c, &t_problem, alive);
        if (t_problem.value("stopped").toBool())
            t_problem["error"] = "It took too long and was stopped.";
        if (result.isNull())
            return;
    }
    if (result.format() == QImage::Format_RGBA32FPx4_Premultiplied) {
        Filters::util::FImg floats;
        floats.w = result.width();
        floats.h = result.height();
        floats.d.resize(size_t(floats.w) * floats.h * 4);
        for (int y = 0; y < floats.h; ++y)
            std::memcpy(floats.px(0, y), result.constScanLine(y), size_t(floats.w) * 16);
        Filters::util::fromF(floats, img);
    } else {
        img = result;
    }
}
} // namespace

QImage runFilter(const Item& item, const QImage& img, const QJsonObject& params, const Filters::Context& c, QVariantMap* problem,
                 const std::function<bool(float)>& alive)
{
    problem->clear();
    const bool deep = img.format() == QImage::Format_RGBA32FPx4_Premultiplied;
    QVariantMap job = jobFor(item, params);
    if (!job.contains("path")) {
        *problem = {{"error", QString("The plug-in \"%1\" is turned off or gone.").arg(item.name)}, {"plain", true}};
        return {};
    }
    job["pixels"] = img.convertToFormat(deep ? QImage::Format_RGBA32FPx4 : QImage::Format_RGBA8888);
    const QSize doc = c.docSize.isEmpty() ? img.size() : c.docSize;
    job["context"] = QVariantMap{{"x", c.offset.x()}, {"y", c.offset.y()}, {"w", doc.width()}, {"h", doc.height()},
                                 {"fg", c.foreground.name()}, {"bg", c.background.name()}};
    const QVariantMap a = borrowHost()->run(job, {{}, alive});
    const QImage back = a.value("pixels").value<QImage>();
    if (!a.value("ok").toBool() || back.size() != img.size()) {
        *problem = a;
        if (a.value("ok").toBool())
            (*problem)["error"] = "The filter gave no picture back.";
        problem->remove("pixels");
        return {};
    }
    return back.convertToFormat(img.format());
}

const Filters::Def* filterDef(const QString& id)
{
    QMutexLocker lock(&g_defMutex);
    const auto it = g_defs.find(id);
    return it == g_defs.end() ? nullptr : it->second.get();
}

Filters::Def settingsDef(const Item& item)
{
    Filters::Def d;
    d.id = item.id;
    d.menu = "Plug-ins";
    d.name = item.name;
    d.usesColors = item.colors;
    for (const QJsonValue& v : item.settings) {
        const QJsonObject o = v.toObject();
        const QString type = o["type"].toString();
        Filters::Param p;
        p.key = o["key"].toString();
        p.label = o["label"].toString();
        p.def = o["default"].toDouble();
        if (type == "number" || type == "angle") {
            p.type = type == "angle" ? Filters::Param::Angle : o["decimals"].toInt() ? Filters::Param::Double : Filters::Param::Int;
            p.min = o["min"].toDouble();
            p.max = o["max"].toDouble();
            p.decimals = o["decimals"].toInt();
            p.suffix = o["suffix"].toString();
        } else if (type == "choice") {
            p.type = Filters::Param::Choice;
            for (const QJsonValue& c : o["options"].toArray())
                p.choices << c.toString();
        } else if (type == "check") {
            p.type = Filters::Param::Bool;
            p.def = o["default"].toBool() ? 1 : 0;
        } else if (type == "color") {
            p.type = Filters::Param::Color;
            p.def = QColor(o["default"].toString()).rgb() & 0xffffff;
        } else if (type == "seed") {
            p.type = Filters::Param::Seed;
        } else {
            p.type = type == "file" ? Filters::Param::File : type == "folder" ? Filters::Param::Folder : Filters::Param::Text;
            p.text = o["default"].toString();
            p.lines = o["lines"].toBool();
            p.save = o["save"].toBool();
            p.fileTypes = o["types"].toString();
        }
        d.params.push_back(p);
    }
    return d;
}

QVariantMap lastProblem() { return t_problem; }

void setProgress(const std::function<bool(float)>& alive) { g_alive = alive; }

void remember(const QString& id, const QJsonObject& params, const QImage& input, const QImage& result)
{
    g_kept.key = keyOf(id, params, input);
    g_kept.result = result;
}

// ------------------------------------------------------------------ tools

Window& window()
{
    static Window w;
    return w;
}

bool opensWindow(const QString& fn)
{
    static const QStringList all = {"alert", "confirm", "prompt", "askFiles", "askSave", "askFolder", "menu", "open", "docOp", "playAction"};
    return all.contains(fn);
}

QJsonObject toolSettings(const QString& id)
{
    QJsonObject o = QJsonDocument::fromJson(QSettings().value("plugins/settings/" + id).toByteArray()).object();
    if (const Item* i = Catalog::get().item(id)) {
        const QJsonObject d = Filters::defaults(settingsDef(*i));
        for (auto it = d.begin(); it != d.end(); ++it)
            if (!o.contains(it.key()))
                o[it.key()] = it.value();
    }
    return o;
}

void setToolSettings(const QString& id, const QJsonObject& s)
{
    QSettings().setValue("plugins/settings/" + id, QJsonDocument(s).toJson(QJsonDocument::Compact));
}

namespace {
QString g_tool;
}

QString currentTool() { return g_tool; }

void setCurrentTool(int number)
{
    const std::vector<Item> all = Catalog::get().items(Item::Tool);
    g_tool = number >= 0 && number < int(all.size()) ? all[size_t(number)].id : QString();
}

} // namespace PyPlugins
