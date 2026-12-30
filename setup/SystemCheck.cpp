#include "SystemCheck.h"

#include "ai/AiCatalog.h"

#include <QDateTime>
#include <QJsonObject>

#include <QFile>
#include <QGuiApplication>
#include <QOperatingSystemVersion>
#include <QSettings>
#include <QStorageInfo>
#include <QSysInfo>
#include <QThread>

#ifdef PEP_HAVE_RHI
#include <QOffscreenSurface>
#include <rhi/qrhi.h>
#if QT_CONFIG(vulkan) && __has_include(<vulkan/vulkan.h>)
#define PEP_VULKAN 1
#include <QVulkanInstance>
#endif
#endif

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <dxgi.h>
#include <windows.h>
#endif

#include <memory>

namespace Setup {

namespace {

#ifdef PEP_HAVE_RHI
// Tries to start a graphics system; returns the card name it reports ("" when it can't start).
QString probe(QRhi::Implementation impl)
{
    std::unique_ptr<QRhi> rhi;
    switch (impl) {
#ifdef Q_OS_WIN
    case QRhi::D3D11: {
        QRhiD3D11InitParams p;
        rhi.reset(QRhi::create(QRhi::D3D11, &p));
        break;
    }
    case QRhi::D3D12: {
        QRhiD3D12InitParams p;
        rhi.reset(QRhi::create(QRhi::D3D12, &p));
        break;
    }
#endif
#ifdef PEP_VULKAN
    case QRhi::Vulkan: {
        static QVulkanInstance inst;
        static bool tried = false;
        if (!tried) {
            tried = true;
            inst.setApiVersion(QVersionNumber(1, 1));
            inst.create();
        }
        if (!inst.isValid())
            return {};
        QRhiVulkanInitParams p;
        p.inst = &inst;
        rhi.reset(QRhi::create(QRhi::Vulkan, &p));
        break;
    }
#endif
    case QRhi::OpenGLES2: {
        static QOffscreenSurface* surface = nullptr;
        if (!surface)
            surface = QRhiGles2InitParams::newFallbackSurface();
        QRhiGles2InitParams p;
        p.fallbackSurface = surface;
        rhi.reset(QRhi::create(QRhi::OpenGLES2, &p));
        break;
    }
    default:
        break;
    }
    if (!rhi)
        return {};
    const QString name = QString::fromUtf8(rhi->driverInfo().deviceName);
    return name.isEmpty() ? QStringLiteral("graphics card") : name;
}
#endif

QString cpuName()
{
#ifdef Q_OS_WIN
    QSettings reg("HKEY_LOCAL_MACHINE\\HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", QSettings::NativeFormat);
    const QString n = reg.value("ProcessorNameString").toString().simplified();
    if (!n.isEmpty())
        return n;
#else
    QFile f("/proc/cpuinfo");
    if (f.open(QIODevice::ReadOnly))
        for (const QByteArray& line : f.readAll().split('\n'))
            if (line.startsWith("model name"))
                return QString::fromUtf8(line.mid(line.indexOf(':') + 1)).simplified();
#endif
    return QSysInfo::currentCpuArchitecture();
}

qint64 ramMB()
{
#ifdef Q_OS_WIN
    MEMORYSTATUSEX st;
    st.dwLength = sizeof(st);
    if (GlobalMemoryStatusEx(&st))
        return qint64(st.ullTotalPhys / (1024 * 1024));
#else
    QFile f("/proc/meminfo");
    if (f.open(QIODevice::ReadOnly)) {
        const QList<QByteArray> parts = f.readLine().simplified().split(' ');
        if (parts.size() >= 2)
            return parts[1].toLongLong() / 1024;
    }
#endif
    return 0;
}

#ifdef Q_OS_WIN
// The graphics card with the most memory of its own (DXGI); software adapters only if nothing else.
void dxgiBest(QString& name, qint64& vramMB, bool& software)
{
    IDXGIFactory1* factory = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory))))
        return;
    IDXGIAdapter1* adapter = nullptr;
    SIZE_T best = 0;
    bool found = false;
    for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
        DXGI_ADAPTER_DESC1 d;
        if (SUCCEEDED(adapter->GetDesc1(&d))) {
            const bool sw = (d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0;
            if (!found || (!sw && (software || d.DedicatedVideoMemory > best))) {
                found = true;
                software = sw;
                best = d.DedicatedVideoMemory;
                name = QString::fromWCharArray(d.Description).simplified();
            }
        }
        adapter->Release();
    }
    factory->Release();
    vramMB = qint64(best / (1024 * 1024));
}
#endif

} // namespace

SystemInfo check()
{
    SystemInfo s;
    const QOperatingSystemVersion v = QOperatingSystemVersion::current();
#ifdef Q_OS_WIN
    const int build = v.microVersion();
    s.os = QString("%1 (build %2)").arg(build >= 22000 ? "Windows 11" : "Windows 10").arg(build);
    s.osOk = build >= 17763 && QSysInfo::currentCpuArchitecture() == "x86_64";
#else
    s.os = QSysInfo::prettyProductName() + " (test system)";
    Q_UNUSED(v);
#endif
    s.cpu = cpuName();
    s.threads = QThread::idealThreadCount();
    s.ramMB = ramMB();
#ifdef Q_OS_WIN
    dxgiBest(s.gpu, s.vramMB, s.softwareGpu);
#endif
#ifdef PEP_HAVE_RHI
#ifdef Q_OS_WIN
    s.d3d11 = !probe(QRhi::D3D11).isEmpty();
    s.d3d12 = !probe(QRhi::D3D12).isEmpty();
#endif
#ifdef PEP_VULKAN
    const QString vk = probe(QRhi::Vulkan);
    s.vulkan = !vk.isEmpty();
#endif
    const QString gl = probe(QRhi::OpenGLES2);
    s.opengl = !gl.isEmpty();
    if (s.gpu.isEmpty()) {
#ifdef PEP_VULKAN
        s.gpu = vk.isEmpty() ? gl : vk;
#else
        s.gpu = gl;
#endif
        s.softwareGpu = s.gpu.contains("llvmpipe", Qt::CaseInsensitive) || s.gpu.contains("Basic Render", Qt::CaseInsensitive);
    }
#endif
    if (s.gpu.contains("Basic Render", Qt::CaseInsensitive))
        s.softwareGpu = true;
    if (s.gpu.isEmpty())
        s.gpu = QStringLiteral("not found");
    return s;
}

qint64 diskFreeMB(const QString& folder)
{
    QString f = folder;
    // The folder may not exist yet: use the nearest existing parent.
    while (!f.isEmpty() && !QFile::exists(f)) {
        const int cut = f.lastIndexOf('/', f.size() - 2);
        if (cut <= 0)
            break;
        f = f.left(cut);
    }
    QStorageInfo st(f);
    return st.isValid() ? st.bytesAvailable() / (1024 * 1024) : -1;
}

int recommendedGraphics(const SystemInfo& s)
{
    if (s.softwareGpu || !(s.d3d11 || s.d3d12 || s.vulkan || s.opengl))
        return 5; // Off: no real graphics card
    return 0;     // Automatic (DirectX 11 first on Windows, then the others)
}

QString graphicsReason(const SystemInfo& s)
{
    if (recommendedGraphics(s) == 5)
        return QStringLiteral("No graphics card that can help was found, so the processor does all the work.");
    QStringList apis;
    if (s.d3d11) apis << "DirectX 11";
    if (s.d3d12) apis << "DirectX 12";
    if (s.vulkan) apis << "Vulkan";
    if (s.opengl) apis << "OpenGL";
    return QString("Your graphics card supports %1. Automatic picks the best one and falls back by itself.")
        .arg(apis.join(", "));
}

int recommendedMemoryPercent(const SystemInfo& s)
{
    if (s.ramMB > 0 && s.ramMB <= 8 * 1024)
        return 60; // leave room for Windows on smaller PCs
    return 70;
}

const QList<AiTier>& aiTiers()
{
    // From the AI catalog: tier N installs the packs of tiers 0..N (without those a better one replaces).
    static QList<AiTier> t;
    if (!t.isEmpty())
        return t;
    const QStringList names = {"Basic", "Standard", "Advanced", "Maximum"};
    const QList<QStringList> tools = {
        {"Select Subject, Select Sky and Object Selection", "Remove tool, noise removal and AI Upscale",
         "Harmonize and Neural Filters (colorize, faces, styles, photo repair)", "Clean Up Layers", "Find photos by what they show"},
        {"Everything in Basic", "Finer edges and hair in selections", "A stronger Object Selection", "Sharper AI Upscale"},
        {"Everything in Standard", "Describe a Change", "Generative Fill and Generative Expand", "Remove Reflections",
         "Relight that understands depth"},
        {"Everything in Advanced", "A finer version of FLUX.2"}};
    for (int tier = 0; tier < 4; ++tier) {
        AiTier a;
        a.packs = AiCatalog::tierPacks(tier);
        const AiCatalog::Pack* p = nullptr;
        qint64 size = 0;
        for (const QString& id : std::as_const(a.packs)) {
            const AiCatalog::Pack* k = AiCatalog::findPack(id);
            size += k->totalSize();
            if (k->tier == tier && (!p || k->minVramMB > p->minVramMB))
                p = k;
        }
        if (!p)
            break;
        a.name = names.value(tier);
        a.tools = tools.value(tier);
        a.minVramMB = p->minVramMB;
        a.minRamMB = p->minRamMB;
        a.needsGpu = p->minVramMB > 0;
        a.downloadMB = size / (1024 * 1024);
        auto gb = [](qint64 mb) { return QString::number(double(mb) / 1024.0, 'f', mb % 1024 ? 1 : 0) + " GB"; };
        a.needs = QStringList{a.needsGpu ? QString("Graphics card with %1 of its own memory").arg(gb(a.minVramMB))
                                         : QString("No graphics card needed"),
                              QString("%1 of main memory (RAM)").arg(gb(a.minRamMB))};
        t << a;
    }
    return t;
}

bool tierFits(const SystemInfo& s, const AiTier& t)
{
    // Small allowances: cards report a little less than their label (an "8 GB" card shows 7.9 GB).
    if (s.ramMB < t.minRamMB - 512)
        return false;
    if (t.needsGpu && (s.softwareGpu || s.vramMB < t.minVramMB - 256))
        return false;
    return true;
}

bool isNvidia(const SystemInfo& s)
{
    return s.gpu.contains("NVIDIA", Qt::CaseInsensitive) || s.gpu.contains("GeForce", Qt::CaseInsensitive)
           || s.gpu.contains("Quadro", Qt::CaseInsensitive);
}

QJsonObject hardwareProfile(const SystemInfo& s, const QJsonObject& engines)
{
    int rec = -1;
    const QList<AiTier>& tiers = aiTiers();
    for (int i = 0; i < tiers.size(); ++i)
        if (tierFits(s, tiers[i]))
            rec = i;
    return QJsonObject{{"version", 1},
                       {"detected", QDateTime::currentDateTimeUtc().toString(Qt::ISODate)},
                       {"os", s.os},
                       {"cpu", s.cpu},
                       {"threads", s.threads},
                       {"ramMB", double(s.ramMB)},
                       {"gpu", s.gpu},
                       {"vramMB", double(s.vramMB)},
                       {"softwareGpu", s.softwareGpu},
                       {"directx12", s.d3d12},
                       {"nvidia", isNvidia(s)},
                       {"recommendedTier", rec},
                       {"engines", engines}};
}

} // namespace Setup
