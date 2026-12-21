#include "gpu/GpuCompute.h"

#include "Preferences.h"
#include "gpu/GpuDevice.h"

#include <QCoreApplication>
#include <QFile>
#include <QThread>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>

#ifdef PEP_HAVE_RHI
#include <rhi/qrhi.h>
#include <rhi/qshader.h>
#endif

namespace GpuCompute {

namespace {
bool s_disabled = false;
}

void setDisabled(bool off)
{
    s_disabled = off;
}

bool usable(qint64 pixels)
{
#ifdef PEP_HAVE_RHI
    if (s_disabled || QThread::currentThread() != qApp->thread())
        return false; // (the device belongs to the main thread)
    const bool force = !qEnvironmentVariableIsEmpty("PEP_GPU_FORCE");
    if (!force && (pixels < 1000000 || Preferences::get().gpuDrawingMode < 1))
        return false;
    if (Gpu::activeApi() == Gpu::Api::Off)
        return false;
    QRhi* r = Gpu::rhi();
    return r && r->isFeatureSupported(QRhi::Compute);
#else
    Q_UNUSED(pixels);
    return false;
#endif
}

QString describe()
{
    return Gpu::apiName(Gpu::activeApi()) + " " + Gpu::deviceDescription();
}

void Job::groupsFor(qint64 items, int& gx, int& gy)
{
    const qint64 groups = (items + 63) / 64;
    gx = int(std::min<qint64>(groups, 65535));
    gy = int((groups + 65534) / 65535);
}

#ifdef PEP_HAVE_RHI

namespace {
struct CachedPipeline {
    std::unique_ptr<QRhiComputePipeline> pipeline;
    std::vector<std::unique_ptr<QRhiBuffer>> dummies;
    std::unique_ptr<QRhiShaderResourceBindings> layout;
};
std::map<QString, CachedPipeline>& pipelines()
{
    static std::map<QString, CachedPipeline> s;
    static bool hooked = false;
    if (!hooked) {
        hooked = true;
        QObject::connect(Gpu::Notifier::instance(), &Gpu::Notifier::aboutToReset, [] { pipelines().clear(); });
    }
    return s;
}

QRhiShaderResourceBinding storage(int binding, QRhiBuffer* b, char mode)
{
    const auto stage = QRhiShaderResourceBinding::ComputeStage;
    if (mode == 'r')
        return QRhiShaderResourceBinding::bufferLoad(binding, stage, b);
    if (mode == 'w')
        return QRhiShaderResourceBinding::bufferStore(binding, stage, b);
    return QRhiShaderResourceBinding::bufferLoadStore(binding, stage, b);
}
} // namespace

struct Job::Impl {
    QRhi* rhi = nullptr;
    QRhiCommandBuffer* cb = nullptr;
    bool inFrame = false;
    bool failed = false;
    std::vector<std::unique_ptr<QRhiBuffer>> bufs;
    std::vector<std::unique_ptr<QRhiBuffer>> ubufs;
    std::vector<std::unique_ptr<QRhiShaderResourceBindings>> srbs;
    QRhiResourceUpdateBatch* pending = nullptr;

    QRhiComputePipeline* pipeline(const QString& name, const std::vector<Use>& uses, int paramBytes)
    {
        auto& cache = pipelines();
        auto it = cache.find(name);
        if (it != cache.end())
            return it->second.pipeline.get();
        QFile f(":/shaders/" + name + ".comp.qsb");
        if (!f.open(QIODevice::ReadOnly))
            return nullptr;
        const QShader cs = QShader::fromSerialized(f.readAll());
        if (!cs.isValid())
            return nullptr;
        CachedPipeline cp;
        QVarLengthArray<QRhiShaderResourceBinding, 8> b;
        for (size_t i = 0; i < uses.size(); ++i) {
            cp.dummies.emplace_back(rhi->newBuffer(QRhiBuffer::Static, QRhiBuffer::StorageBuffer, 16));
            cp.dummies.back()->create();
            b.append(storage(int(i), cp.dummies.back().get(), uses[i].mode));
        }
        cp.dummies.emplace_back(rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::UniformBuffer,
                                               quint32(std::max(16, (paramBytes + 15) / 16 * 16))));
        cp.dummies.back()->create();
        b.append(QRhiShaderResourceBinding::uniformBuffer(int(uses.size()), QRhiShaderResourceBinding::ComputeStage,
                                                          cp.dummies.back().get()));
        cp.layout.reset(rhi->newShaderResourceBindings());
        cp.layout->setBindings(b.cbegin(), b.cend());
        if (!cp.layout->create())
            return nullptr;
        cp.pipeline.reset(rhi->newComputePipeline());
        cp.pipeline->setShaderStage({QRhiShaderStage::Compute, cs});
        cp.pipeline->setShaderResourceBindings(cp.layout.get());
        if (!cp.pipeline->create())
            return nullptr;
        QRhiComputePipeline* out = cp.pipeline.get();
        cache.emplace(name, std::move(cp));
        return out;
    }
};

Job::Job()
    : d(std::make_unique<Impl>())
{
    d->rhi = Gpu::rhi();
    if (!d->rhi || !d->rhi->isFeatureSupported(QRhi::Compute) || QThread::currentThread() != qApp->thread()) {
        d->failed = true;
        return;
    }
    if (d->rhi->beginOffscreenFrame(&d->cb) != QRhi::FrameOpSuccess) {
        d->failed = true;
        return;
    }
    d->inFrame = true;
    d->pending = d->rhi->nextResourceUpdateBatch();
}

Job::~Job()
{
    if (d->inFrame) {
        if (d->pending)
            d->pending->release();
        d->rhi->endOffscreenFrame();
    }
    d->srbs.clear();
    d->ubufs.clear();
    d->bufs.clear();
}

bool Job::ok() const
{
    return !d->failed;
}

int Job::buffer(qint64 bytes, const void* initial)
{
    if (d->failed)
        return -1;
    if (bytes <= 0 || bytes > qint64(0x7fffffff)) {
        d->failed = true;
        return -1;
    }
    std::unique_ptr<QRhiBuffer> b(d->rhi->newBuffer(QRhiBuffer::Static, QRhiBuffer::StorageBuffer, quint32(bytes)));
    if (!b->create()) {
        d->failed = true; // (not enough graphics memory)
        return -1;
    }
    if (initial)
        d->pending->uploadStaticBuffer(b.get(), 0, quint32(bytes), initial);
    d->bufs.push_back(std::move(b));
    return int(d->bufs.size()) - 1;
}

void Job::run(const QString& name, const std::vector<Use>& uses, const void* params, int paramBytes, int groupsX, int groupsY)
{
    if (d->failed)
        return;
    QRhiComputePipeline* ps = d->pipeline(name, uses, paramBytes);
    if (!ps) {
        d->failed = true;
        return;
    }
    const int ubSize = std::max(16, (paramBytes + 15) / 16 * 16);
    std::unique_ptr<QRhiBuffer> ub(d->rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::UniformBuffer, quint32(ubSize)));
    if (!ub->create()) {
        d->failed = true;
        return;
    }
    QByteArray block(ubSize, 0);
    if (params && paramBytes > 0)
        std::memcpy(block.data(), params, size_t(paramBytes));
    d->pending->uploadStaticBuffer(ub.get(), 0, quint32(ubSize), block.constData());
    QVarLengthArray<QRhiShaderResourceBinding, 8> b;
    for (size_t i = 0; i < uses.size(); ++i) {
        const int id = uses[i].buffer;
        if (id < 0 || id >= int(d->bufs.size())) {
            d->failed = true;
            return;
        }
        b.append(storage(int(i), d->bufs[size_t(id)].get(), uses[i].mode));
    }
    b.append(QRhiShaderResourceBinding::uniformBuffer(int(uses.size()), QRhiShaderResourceBinding::ComputeStage, ub.get()));
    std::unique_ptr<QRhiShaderResourceBindings> srb(d->rhi->newShaderResourceBindings());
    srb->setBindings(b.cbegin(), b.cend());
    if (!srb->create()) {
        d->failed = true;
        return;
    }
    d->cb->beginComputePass(d->pending);
    d->pending = d->rhi->nextResourceUpdateBatch();
    d->cb->setComputePipeline(ps);
    d->cb->setShaderResources(srb.get());
    d->cb->dispatch(groupsX, groupsY, 1);
    d->cb->endComputePass();
    d->ubufs.push_back(std::move(ub));
    d->srbs.push_back(std::move(srb));
}

bool Job::read(int buffer, void* dst, qint64 bytes)
{
    if (d->failed || !d->inFrame || buffer < 0 || buffer >= int(d->bufs.size()))
        return false;
    QRhiReadbackResult result;
    d->pending->readBackBuffer(d->bufs[size_t(buffer)].get(), 0, quint32(bytes), &result);
    d->cb->resourceUpdate(d->pending);
    d->pending = nullptr;
    const QRhi::FrameOpResult r = d->rhi->endOffscreenFrame();
    d->inFrame = false;
    if (r == QRhi::FrameOpDeviceLost) {
        Gpu::deviceLost("device lost during image work");
        return false;
    }
    if (r != QRhi::FrameOpSuccess || result.data.size() < bytes)
        return false;
    std::memcpy(dst, result.data.constData(), size_t(bytes));
    return true;
}

#else

struct Job::Impl {};
Job::Job() : d(std::make_unique<Impl>()) {}
Job::~Job() = default;
bool Job::ok() const { return false; }
int Job::buffer(qint64, const void*) { return -1; }
void Job::run(const QString&, const std::vector<Use>&, const void*, int, int, int) {}
bool Job::read(int, void*, qint64) { return false; }

#endif

// ---- image operations

namespace {
struct Params {
    qint32 dims[4];
    float params[4];
};

bool plain(const QImage& img)
{
    return img.format() == QImage::Format_ARGB32_Premultiplied && img.bytesPerLine() == img.width() * 4 && !img.isNull();
}

// Blur passes on a half-float buffer, ending back in buf (tmp is scratch).
void blurPasses(Job& job, int buf, int tmp, int w, int h, double sigma)
{
    if (sigma < 0.2)
        return;
    if (sigma > 3.0) {
        const int r = std::max(1, int(std::lround((std::sqrt(12.0 * sigma * sigma / 3 + 1) - 1) / 2)));
        for (int pass = 0; pass < 3; ++pass) {
            Params p{{w, h, r, 0}, {0, 0, 0, 0}};
            job.run("box", {{buf, 'r'}, {tmp, 'w'}}, &p, sizeof(p), (h + 63) / 64);
            p.dims[3] = 1;
            job.run("box", {{tmp, 'r'}, {buf, 'w'}}, &p, sizeof(p), (w + 63) / 64);
        }
        return;
    }
    const int r = std::max(1, int(std::ceil(sigma * 3)));
    struct GP {
        qint32 dims[4];
        float k[32];
    } gp{};
    float sum = 0;
    for (int i = -r; i <= r; ++i)
        sum += gp.k[i + r] = float(std::exp(-(i * i) / (2 * sigma * sigma)));
    for (int i = 0; i <= 2 * r; ++i)
        gp.k[i] /= sum;
    gp.dims[0] = w;
    gp.dims[1] = h;
    gp.dims[2] = r;
    int gx, gy;
    Job::groupsFor(qint64(w) * h, gx, gy);
    gp.dims[3] = 0;
    job.run("gauss", {{buf, 'r'}, {tmp, 'w'}}, &gp, sizeof(gp), gx, gy);
    gp.dims[3] = 1;
    job.run("gauss", {{tmp, 'r'}, {buf, 'w'}}, &gp, sizeof(gp), gx, gy);
}
} // namespace

bool blur(QImage& img, double sigma)
{
    if (!plain(img) || !usable(qint64(img.width()) * img.height()))
        return false;
    const int w = img.width(), h = img.height();
    const qint64 n = qint64(w) * h;
    Job job;
    const int src = job.buffer(n * 4, img.constBits());
    const int a = job.buffer(n * 8), b = job.buffer(n * 8);
    int gx, gy;
    Job::groupsFor(n, gx, gy);
    Params p{{w, h, 0, 0}, {0, 0, 0, 0}};
    job.run("unpack", {{src, 'r'}, {a, 'w'}}, &p, sizeof(p), gx, gy);
    blurPasses(job, a, b, w, h, sigma);
    job.run("pack", {{a, 'r'}, {src, 'w'}}, &p, sizeof(p), gx, gy);
    return job.ok() && job.read(src, img.bits(), n * 4);
}

bool variableBlur(QImage& img, double maxRadius, const std::vector<float>& radius, double bokeh, double bokehRange)
{
    const int w = img.width(), h = img.height();
    const qint64 n = qint64(w) * h;
    if (!plain(img) || qint64(radius.size()) != n || !usable(n))
        return false;
    Job job;
    const int src = job.buffer(n * 4, img.constBits());
    const int prev = job.buffer(n * 8), cur = job.buffer(n * 8), tmp = job.buffer(n * 8);
    const int rad = job.buffer(n * 4, radius.data());
    const int out = job.buffer(n * 4);
    int gx, gy;
    Job::groupsFor(n, gx, gy);
    Params p{{w, h, 0, 0}, {0, 0, 0, 0}};
    job.run("unpack", {{src, 'r'}, {prev, 'w'}}, &p, sizeof(p), gx, gy); // level 0: the picture itself
    const int levels = 6;
    double r0 = 0;
    int a = prev, b = cur;
    for (int k = 1; k < levels; ++k) {
        const double r1 = maxRadius * std::pow(double(k) / (levels - 1), 1.5);
        Params up{{w, h, 0, 0}, {0, float(bokeh), float(bokehRange), 0}};
        job.run("unpack", {{src, 'r'}, {b, 'w'}}, &up, sizeof(up), gx, gy);
        blurPasses(job, b, tmp, w, h, r1 / 2.0);
        Params mp{{w, h, k, levels - 1}, {float(r0), float(r1), float(maxRadius), 0}};
        job.run("varmix", {{a, 'r'}, {b, 'r'}, {rad, 'r'}, {out, 'b'}}, &mp, sizeof(mp), gx, gy);
        std::swap(a, b);
        r0 = r1;
    }
    return job.ok() && job.read(out, img.bits(), n * 4);
}

bool radialBlur(QImage& img, int kind, double amount, double cx, double cy, int)
{
    const int w = img.width(), h = img.height();
    const qint64 n = qint64(w) * h;
    if (!plain(img) || !usable(n))
        return false;
    Job job;
    const int src = job.buffer(n * 4, img.constBits()), dst = job.buffer(n * 4);
    int gx, gy;
    Job::groupsFor(n, gx, gy);
    Params p{{w, h, kind, 0}, {float(cx), float(cy), float(amount), 0}};
    job.run("radial", {{src, 'r'}, {dst, 'w'}}, &p, sizeof(p), gx, gy);
    return job.ok() && job.read(dst, img.bits(), n * 4);
}

bool surfaceBlur(QImage& img, int radius, double threshold)
{
    const int w = img.width(), h = img.height();
    const qint64 n = qint64(w) * h;
    if (!plain(img) || !usable(n))
        return false;
    Job job;
    const int src = job.buffer(n * 4, img.constBits()), dst = job.buffer(n * 4);
    int gx, gy;
    Job::groupsFor(n, gx, gy);
    Params p{{w, h, radius, std::max(1, radius / 6)}, {float(threshold / 255.0), 0, 0, 0}};
    job.run("surface", {{src, 'r'}, {dst, 'w'}}, &p, sizeof(p), gx, gy);
    return job.ok() && job.read(dst, img.bits(), n * 4);
}

} // namespace GpuCompute
