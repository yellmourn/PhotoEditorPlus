#include "gpu/GpuDevice.h"

#include "CrashLog.h"
#include "Preferences.h"

#include <QGuiApplication>
#include <QSettings>
#include <QWindow>

#include <map>
#include <memory>
#include <set>

#ifdef PEP_HAVE_RHI
#include <QOffscreenSurface>
#include <QSurfaceFormat>
#include <rhi/qrhi.h>
// Vulkan needs its headers when building (CI fetches them); without them Vulkan is left out.
#if QT_CONFIG(vulkan) && __has_include(<vulkan/vulkan.h>)
#define PEP_VULKAN 1
#include <QVulkanInstance>
#endif
#endif

namespace Gpu {

namespace {

std::set<int> s_lost;           // graphics systems that failed during this run
std::map<int, bool> s_probed;   // api -> works
int s_active = -1;              // resolved api, -1 = not decided yet
int s_requested = -1;           // the setting when s_active was decided
bool s_guardChecked = false;

#ifdef PEP_HAVE_RHI
#ifdef PEP_VULKAN
std::unique_ptr<QVulkanInstance> s_vulkan; // (before s_rhi: it must outlive it when the program ends)
#endif
std::unique_ptr<QRhi> s_rhi;
std::unique_ptr<QOffscreenSurface> s_fallbackSurface;
QSurfaceFormat s_glFormat = QSurfaceFormat::defaultFormat();
#endif

QList<int> badApis()
{
    QList<int> out;
    for (const QVariant& v : QSettings().value("gpu/bad").toList())
        out << v.toInt();
    return out;
}

void checkStartGuard()
{
    if (s_guardChecked)
        return;
    s_guardChecked = true;
    QSettings st;
    if (!st.contains("gpu/starting"))
        return;
    // The last run stopped while the graphics card was being set up: leave that system out.
    const int api = st.value("gpu/starting").toInt();
    st.remove("gpu/starting");
    QVariantList bad = st.value("gpu/bad").toList();
    if (!bad.contains(api))
        bad << api;
    st.setValue("gpu/bad", bad);
    CrashLog::note(QString("Graphics: %1 left out, the previous start stopped while it was being set up")
                       .arg(apiName(Api(api))));
}

#ifdef PEP_HAVE_RHI
QRhi::Implementation implFor(Api api)
{
    switch (api) {
    case Api::D3D11: return QRhi::D3D11;
    case Api::D3D12: return QRhi::D3D12;
    case Api::Vulkan: return QRhi::Vulkan;
    case Api::Metal: return QRhi::Metal;
    default: return QRhi::OpenGLES2;
    }
}

#ifdef PEP_VULKAN
QVulkanInstance* vulkanInstance()
{
    if (!s_vulkan) {
        s_vulkan = std::make_unique<QVulkanInstance>();
        s_vulkan->setExtensions(QRhiVulkanInitParams::preferredInstanceExtensions());
        if (!s_vulkan->create()) {
            s_vulkan.reset();
            return nullptr;
        }
    }
    return s_vulkan.get();
}
#endif

// Creates a device for api (nullptr if this PC can't).
std::unique_ptr<QRhi> create(Api api)
{
    QRhi* r = nullptr;
    QRhi::Flags flags = {};
    if (!qEnvironmentVariableIsEmpty("PEP_GPU_SOFTWARE"))
        flags |= QRhi::PreferSoftwareRenderer; // (checks on PCs without a graphics card: WARP / llvmpipe)
    switch (api) {
#ifdef Q_OS_WIN
    case Api::D3D11: {
        QRhiD3D11InitParams p;
        r = QRhi::create(QRhi::D3D11, &p, flags);
        break;
    }
    case Api::D3D12: {
        QRhiD3D12InitParams p;
        r = QRhi::create(QRhi::D3D12, &p, flags);
        break;
    }
#endif
#ifdef Q_OS_MACOS
    case Api::Metal: {
        QRhiMetalInitParams p;
        r = QRhi::create(QRhi::Metal, &p, flags);
        break;
    }
#endif
#ifdef PEP_VULKAN
    case Api::Vulkan: {
        QVulkanInstance* inst = vulkanInstance();
        if (!inst)
            return nullptr;
        QRhiVulkanInitParams p;
        p.inst = inst;
        r = QRhi::create(QRhi::Vulkan, &p, flags);
        break;
    }
#endif
#if QT_CONFIG(opengl)
    case Api::OpenGL: {
        // OpenGL 4.3 can run the compute shaders; older drivers get a plain context (canvas only).
        QSurfaceFormat f43 = QSurfaceFormat::defaultFormat();
        f43.setVersion(4, 3);
        f43.setProfile(QSurfaceFormat::CompatibilityProfile);
        for (const QSurfaceFormat& fmt : {f43, QSurfaceFormat::defaultFormat()}) {
            s_fallbackSurface.reset(QRhiGles2InitParams::newFallbackSurface(fmt));
            QRhiGles2InitParams p;
            p.fallbackSurface = s_fallbackSurface.get();
            p.format = fmt;
            r = QRhi::create(QRhi::OpenGLES2, &p, flags);
            if (r) {
                s_glFormat = fmt;
                break;
            }
        }
        break;
    }
#endif
    default:
        break;
    }
    return std::unique_ptr<QRhi>(r);
}
#endif

QList<Api> automaticOrder()
{
#ifdef Q_OS_WIN
    return {Api::D3D11, Api::D3D12, Api::Vulkan, Api::OpenGL};
#elif defined(Q_OS_MACOS)
    return {Api::Metal}; // (Apple's OpenGL stops at 4.1: no compute shaders)
#else
    return {Api::Vulkan, Api::OpenGL};
#endif
}

Api apiFromEnv()
{
    const QByteArray e = qgetenv("PEP_GPU_API").toLower();
    if (e == "d3d11") return Api::D3D11;
    if (e == "d3d12") return Api::D3D12;
    if (e == "vulkan") return Api::Vulkan;
    if (e == "opengl" || e == "gl") return Api::OpenGL;
    if (e == "metal") return Api::Metal;
    if (e == "off") return Api::Off;
    return Api::Automatic;
}

} // namespace

QString apiName(Api api)
{
    switch (api) {
    case Api::Automatic: return "Automatic";
    case Api::D3D11: return "DirectX 11";
    case Api::D3D12: return "DirectX 12";
    case Api::Vulkan: return "Vulkan";
    case Api::OpenGL: return "OpenGL";
    case Api::Metal: return "Metal";
    case Api::Off: return "Off";
    }
    return QString();
}

bool compiledIn()
{
#ifdef PEP_HAVE_RHI
    return true;
#else
    return false;
#endif
}

bool apiAvailable(Api api)
{
#ifdef PEP_HAVE_RHI
    if (api == Api::Automatic || api == Api::Off)
        return true;
#ifndef Q_OS_MACOS
    if (api == Api::Metal)
        return false;
#endif
#ifndef Q_OS_WIN
    if (api == Api::D3D11 || api == Api::D3D12)
        return false;
#endif
    checkStartGuard();
    if (s_lost.count(int(api)))
        return false;
    auto it = s_probed.find(int(api));
    if (it != s_probed.end())
        return it->second;
    bool ok = false;
    if (s_rhi && s_active == int(api)) {
        ok = true;
    } else {
        QSettings().setValue("gpu/starting", int(api)); // a driver crash here leaves this system out next time
        std::unique_ptr<QRhi> r = create(api);
        ok = r != nullptr;
        r.reset();
        QSettings().remove("gpu/starting");
    }
    s_probed[int(api)] = ok;
    return ok;
#else
    return api == Api::Off || api == Api::Automatic;
#endif
}

Api requestedApi()
{
    const Api env = apiFromEnv();
    if (env != Api::Automatic)
        return env;
    if (!qEnvironmentVariableIsEmpty("PEP_NO_GPU"))
        return Api::Off;
    const int v = Preferences::get().gpuApi;
    return v >= 0 && v <= 6 ? Api(v) : Api::Automatic;
}

Api activeApi()
{
    if (s_active >= 0)
        return Api(s_active);
    Api chosen = Api::Off;
#ifdef PEP_HAVE_RHI
    checkStartGuard();
    const Api want = requestedApi();
    const QString platform = QGuiApplication::platformName();
    if (want != Api::Off && platform != "offscreen" && platform != "minimal") {
        const QList<int> bad = badApis();
        QList<Api> order;
        if (want != Api::Automatic && (!bad.contains(int(want)) || apiFromEnv() == want))
            order << want;
        for (Api a : automaticOrder())
            if (!order.contains(a) && !bad.contains(int(a)))
                order << a;
        for (Api a : order)
            if (apiAvailable(a)) {
                chosen = a;
                break;
            }
        if (want != Api::Automatic && chosen != want)
            CrashLog::note(QString("Graphics: %1 is not available, using %2").arg(apiName(want), apiName(chosen)));
    }
#endif
    s_active = int(chosen);
    s_requested = int(requestedApi());
    return chosen;
}

QRhi* rhi()
{
#ifdef PEP_HAVE_RHI
    if (s_rhi)
        return s_rhi.get();
    Notifier::instance();
    const Api api = activeApi();
    if (api == Api::Off)
        return nullptr;
    QSettings().setValue("gpu/starting", int(api)); // cleared by frameShown()
    s_rhi = create(api);
    if (!s_rhi) {
        QSettings().remove("gpu/starting");
        deviceLost("could not start " + apiName(api));
        return rhi();
    }
    CrashLog::note("Graphics: using " + apiName(api) + " (" + deviceDescription() + ")");
    return s_rhi.get();
#else
    return nullptr;
#endif
}

void prepareWindow(QWindow* window)
{
#ifdef PEP_HAVE_RHI
    switch (activeApi()) {
    case Api::D3D11:
    case Api::D3D12:
        window->setSurfaceType(QSurface::Direct3DSurface);
        break;
    case Api::Metal:
        window->setSurfaceType(QSurface::MetalSurface);
        break;
#ifdef PEP_VULKAN
    case Api::Vulkan:
        window->setSurfaceType(QSurface::VulkanSurface);
        window->setVulkanInstance(vulkanInstance());
        break;
#endif
    case Api::OpenGL:
        window->setSurfaceType(QSurface::OpenGLSurface);
        window->setFormat(s_glFormat);
        break;
    default:
        break;
    }
#else
    Q_UNUSED(window);
#endif
}

QString deviceDescription()
{
#ifdef PEP_HAVE_RHI
    if (!s_rhi)
        return QString();
    const QRhiDriverInfo info = s_rhi->driverInfo();
    QString kind;
    switch (info.deviceType) {
    case QRhiDriverInfo::IntegratedDevice: kind = "built-in graphics"; break;
    case QRhiDriverInfo::DiscreteDevice: kind = "graphics card"; break;
    case QRhiDriverInfo::CpuDevice: kind = "software (no graphics card)"; break;
    default: break;
    }
    QString s = QString::fromUtf8(info.deviceName).trimmed();
    if (!kind.isEmpty())
        s += ", " + kind;
    return s;
#else
    return QString();
#endif
}

void reset()
{
    emit Notifier::instance()->aboutToReset();
#ifdef PEP_HAVE_RHI
    s_rhi.reset();
#endif
    s_active = -1;
    emit Notifier::instance()->changed();
}

void deviceLost(const QString& why)
{
    const Api api = Api(s_active);
    CrashLog::note("Graphics: " + apiName(api) + " stopped working: " + why);
    s_lost.insert(int(api));
    s_probed[int(api)] = false;
    emit Notifier::instance()->aboutToReset();
#ifdef PEP_HAVE_RHI
    s_rhi.reset();
#endif
    s_active = -1;
    emit Notifier::instance()->changed();
}

void frameShown()
{
    static bool s_done = false;
    if (s_done)
        return;
    s_done = true;
    QSettings().remove("gpu/starting");
}

Notifier* Notifier::instance()
{
    static Notifier* s = nullptr;
    if (!s) {
        s = new Notifier;
        // A normal exit before the first frame isn't a failed start.
        QObject::connect(qApp, &QCoreApplication::aboutToQuit, s, [] { QSettings().remove("gpu/starting"); });
        // Preferences > Performance: a different graphics system was picked.
        QObject::connect(Preferences::instance(), &Preferences::changed, s, [] {
            if (s_active < 0 || int(requestedApi()) == s_requested)
                return;
            const int want = int(requestedApi());
            QVariantList bad = QSettings().value("gpu/bad").toList();
            if (bad.removeAll(want)) // picked again on purpose: try it again
                QSettings().setValue("gpu/bad", bad);
            s_lost.erase(want);
            s_probed.erase(want);
            reset();
        });
    }
    return s;
}

} // namespace Gpu
