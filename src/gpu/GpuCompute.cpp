#include "gpu/GpuCompute.h"

#include "Preferences.h"
#include "gpu/GpuDevice.h"

#include <QCoreApplication>
#include <QFile>
#include <QRect>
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
QString s_lastError;
}

QString lastError()
{
    return s_lastError;
}

namespace {
int s_jobsDone = 0;
}
int jobsDone()
{
    return s_jobsDone;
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
    void fail(const QString& why)
    {
        if (!failed)
            s_lastError = why;
        failed = true;
    }
    QRhi* rhi = nullptr;
    QRhiCommandBuffer* cb = nullptr;
    bool inFrame = false;
    bool failed = false;
    std::vector<std::unique_ptr<QRhiBuffer>> bufs;
    std::vector<QRhiBuffer*> kept; // buffers that outlive the job (ids from 100000 on)
    std::vector<std::unique_ptr<QRhiBuffer>> ubufs;
    std::vector<std::unique_ptr<QRhiShaderResourceBindings>> srbs;
    QRhiResourceUpdateBatch* pending = nullptr;
    QString current;

    QRhiComputePipeline* pipeline(const QString& name, const std::vector<Use>& uses, int paramBytes)
    {
        auto& cache = pipelines();
        auto it = cache.find(name);
        if (it != cache.end())
            return it->second.pipeline.get();
        QFile f(":/shaders/" + name + ".comp.qsb");
        if (!f.open(QIODevice::ReadOnly)) {
            s_lastError = name + ": shader file missing";
            return nullptr;
        }
        const QShader cs = QShader::fromSerialized(f.readAll());
        if (!cs.isValid()) {
            s_lastError = name + ": shader not valid";
            return nullptr;
        }
        CachedPipeline cp;
        QVarLengthArray<QRhiShaderResourceBinding, 8> b;
        for (size_t i = 0; i < uses.size(); ++i) {
            cp.dummies.emplace_back(rhi->newBuffer(QRhiBuffer::Static, QRhiBuffer::StorageBuffer, 16));
            cp.dummies.back()->create();
            b.append(storage(int(i), cp.dummies.back().get(), uses[i].mode));
        }
        // (Uniform buffers must be Dynamic: Direct3D refuses the other kinds.)
        cp.dummies.emplace_back(rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer,
                                               quint32(std::max(256, (paramBytes + 255) / 256 * 256))));
        cp.dummies.back()->create();
        b.append(QRhiShaderResourceBinding::uniformBuffer(int(uses.size()), QRhiShaderResourceBinding::ComputeStage,
                                                          cp.dummies.back().get()));
        cp.layout.reset(rhi->newShaderResourceBindings());
        cp.layout->setBindings(b.cbegin(), b.cend());
        if (!cp.layout->create()) {
            s_lastError = name + ": binding layout not created";
            return nullptr;
        }
        cp.pipeline.reset(rhi->newComputePipeline());
        cp.pipeline->setShaderStage({QRhiShaderStage::Compute, cs});
        cp.pipeline->setShaderResourceBindings(cp.layout.get());
        if (!cp.pipeline->create()) {
            s_lastError = name + ": pipeline not created (shader didn't compile for this graphics system)";
            return nullptr;
        }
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
        d->fail("no compute-capable device on this thread");
        return;
    }
    if (d->rhi->beginOffscreenFrame(&d->cb) != QRhi::FrameOpSuccess) {
        d->fail("could not start an offscreen frame");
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
        d->fail(QString("buffer size %1 not allowed").arg(bytes));
        return -1;
    }
    std::unique_ptr<QRhiBuffer> b(d->rhi->newBuffer(QRhiBuffer::Static, QRhiBuffer::StorageBuffer, quint32(bytes)));
    if (!b->create()) {
        d->fail(QString("buffer of %1 bytes not created (graphics memory)").arg(bytes));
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
    d->current = name;
    // Whole 256-byte blocks: Direct3D 11 binds constant buffers in 256-byte steps, and a bigger
    // block that isn't a whole number of them reads wrong values there.
    const int ubSize = std::max(256, (paramBytes + 255) / 256 * 256);
    std::unique_ptr<QRhiBuffer> ub(d->rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, quint32(ubSize)));
    if (!ub->create()) {
        d->fail(name + ": parameter buffer not created");
        return;
    }
    QByteArray block(ubSize, 0);
    if (params && paramBytes > 0)
        std::memcpy(block.data(), params, size_t(paramBytes));
    d->pending->updateDynamicBuffer(ub.get(), 0, quint32(ubSize), block.constData());
    QVarLengthArray<QRhiShaderResourceBinding, 8> b;
    for (size_t i = 0; i < uses.size(); ++i)
        for (size_t j = 0; j < i; ++j)
            if (uses[i].buffer == uses[j].buffer) {
                // Direct3D 11 silently skips a step with one buffer in two slots: refuse it everywhere.
                d->fail(name + ": the same buffer is used twice");
                return;
            }
    for (size_t i = 0; i < uses.size(); ++i) {
        const int id = uses[i].buffer;
        QRhiBuffer* buf = nullptr;
        if (id >= 100000 && id - 100000 < int(d->kept.size()))
            buf = d->kept[size_t(id - 100000)];
        else if (id >= 0 && id < int(d->bufs.size()))
            buf = d->bufs[size_t(id)].get();
        if (!buf) {
            d->fail(name + QString(": buffer %1 unknown").arg(id));
            return;
        }
        b.append(storage(int(i), buf, uses[i].mode));
    }
    b.append(QRhiShaderResourceBinding::uniformBuffer(int(uses.size()), QRhiShaderResourceBinding::ComputeStage, ub.get()));
    std::unique_ptr<QRhiShaderResourceBindings> srb(d->rhi->newShaderResourceBindings());
    srb->setBindings(b.cbegin(), b.cend());
    if (!srb->create()) {
        d->fail(name + ": bindings not created");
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
    if (r != QRhi::FrameOpSuccess || result.data.size() < bytes) {
        s_lastError = QString("read-back failed (%1, %2 of %3 bytes)").arg(int(r)).arg(result.data.size()).arg(bytes);
        return false;
    }
    std::memcpy(dst, result.data.constData(), size_t(bytes));
    ++s_jobsDone;
    return true;
}

namespace {
// Layer pixels and masks kept on the card between renders.
struct Pool {
    struct Slot {
        qint64 key = 0;
        QSize size;
        qint64 offset = 0; // in bytes
    };
    std::unique_ptr<QRhiBuffer> buf;
    std::vector<Slot> cells;
    qint64 bytes = 0;
};
Pool& pool(int which)
{
    static Pool s[2];
    static bool hooked = false;
    if (!hooked) {
        hooked = true;
        QObject::connect(Gpu::Notifier::instance(), &Gpu::Notifier::aboutToReset, [] {
            for (Pool& p : s) {
                p.buf.reset();
                p.cells.clear();
                p.bytes = 0;
            }
        });
    }
    return s[which];
}

// Brings a pool up to date with these images (bytesPer = 4 for pixels, 1 for masks).
// Returns the byte offset of each image, or an empty list if it couldn't.
std::vector<qint64> syncPool(QRhi* rhi, QRhiResourceUpdateBatch* u, Pool& p, const std::vector<const QImage*>& imgs, int bytesPer)
{
    std::vector<Pool::Slot> want;
    qint64 total = 0;
    for (const QImage* img : imgs) {
        Pool::Slot sl;
        sl.key = img->isNull() ? 0 : img->cacheKey();
        sl.size = img->size();
        sl.offset = total;
        total += (qint64(img->width()) * img->height() * bytesPer + 3) / 4 * 4;
        want.push_back(sl);
    }
    total = std::max<qint64>(total, 16);
    if (total > qint64(1) << 30)
        return {}; // more than 1 GB of layers: the processor does it
    bool sameLayout = p.buf && p.bytes == total && p.cells.size() == want.size();
    for (size_t i = 0; sameLayout && i < want.size(); ++i)
        sameLayout = p.cells[i].size == want[i].size;
    if (!sameLayout) {
        p.buf.reset(rhi->newBuffer(QRhiBuffer::Static, QRhiBuffer::StorageBuffer, quint32(total)));
        if (!p.buf->create()) {
            p.buf.reset();
            p.cells.clear();
            return {};
        }
        p.bytes = total;
        p.cells.assign(want.size(), Pool::Slot());
    }
    std::vector<qint64> offsets;
    for (size_t i = 0; i < want.size(); ++i) {
        const QImage* img = imgs[i];
        offsets.push_back(want[i].offset);
        if (img->isNull() || (p.cells[i].key == want[i].key && p.cells[i].size == want[i].size))
            continue;
        const qint64 rowBytes = qint64(img->width()) * bytesPer;
        const qint64 n = rowBytes * img->height();
        if (img->bytesPerLine() == rowBytes) {
            u->uploadStaticBuffer(p.buf.get(), quint32(want[i].offset), quint32(n), img->constBits());
        } else {
            QByteArray tight(int(n), 0);
            for (int y = 0; y < img->height(); ++y)
                std::memcpy(tight.data() + y * rowBytes, img->constScanLine(y), size_t(rowBytes));
            u->uploadStaticBuffer(p.buf.get(), quint32(want[i].offset), quint32(n), tight.constData());
        }
        p.cells[i] = want[i];
    }
    return offsets;
}
} // namespace

bool composite(const CompositeInput& in, QImage& target)
{
    const QRect a = in.area & target.rect();
    const qint64 n = qint64(a.width()) * a.height();
    if (a.isEmpty() || in.steps.empty() || target.format() != QImage::Format_ARGB32_Premultiplied || !usable(n))
        return false;
    Job job;
    if (!job.ok())
        return false;
    Job::Impl& d = *job.d;
    const std::vector<qint64> imgOff = syncPool(d.rhi, d.pending, pool(0), in.images, 4);
    const std::vector<qint64> maskOff = syncPool(d.rhi, d.pending, pool(1), in.masks, 1);
    if ((imgOff.empty() && !in.images.empty()) || (maskOff.empty() && !in.masks.empty()))
        return false;
    std::vector<qint32> steps = in.steps;
    for (size_t k = 0; k + 15 < steps.size(); k += 16) {
        if (steps[k] == 0) {
            const int i = steps[k + 3];
            if (i < 0 || i >= int(imgOff.size()))
                return false;
            steps[k + 3] = qint32(imgOff[size_t(i)] / 4);
        }
        if ((steps[k] == 0 || steps[k] == 2) && steps[k + 9] >= 0) {
            const int i = steps[k + 9];
            if (i >= int(maskOff.size()))
                return false;
            steps[k + 9] = qint32(maskOff[size_t(i)]);
        }
    }
    d.kept = {pool(0).buf.get(), pool(1).buf.get()};
    const int stepBuf = job.buffer(qint64(steps.size()) * 4, steps.data());
    const int out = job.buffer(n * 4);
    struct {
        qint32 area[4];
        qint32 info[4];
    } p{{a.x(), a.y(), a.width(), a.height()}, {qint32(steps.size() / 16), 0, 0, 0}};
    int gx, gy;
    Job::groupsFor(n, gx, gy);
    job.run("composite", {{100000, 'r'}, {100001, 'r'}, {stepBuf, 'r'}, {out, 'w'}}, &p, sizeof(p), gx, gy);
    if (!job.ok())
        return false;
    std::vector<quint32> px(static_cast<size_t>(n));
    if (!job.read(out, px.data(), n * 4))
        return false;
    for (int y = 0; y < a.height(); ++y)
        std::memcpy(target.scanLine(a.y() + y) + size_t(a.x()) * 4, px.data() + size_t(y) * size_t(a.width()),
                    size_t(a.width()) * 4);
    return true;
}

#else

bool composite(const CompositeInput&, QImage&) { return false; }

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

bool meshWarp(const QImage& src, const std::vector<float>& triangles, QImage& out)
{
    const qint64 n = qint64(out.width()) * out.height();
    const qint64 tris = qint64(triangles.size() / 12);
    if (!plain(src) || !plain(out) || tris == 0 || !usable(std::max(n, qint64(src.width()) * src.height())))
        return false;
    Job job;
    const int s = job.buffer(qint64(src.width()) * src.height() * 4, src.constBits());
    const int t = job.buffer(tris * 48, triangles.data());
    const int d = job.buffer(n * 4, out.constBits());
    struct {
        qint32 dims[4], more[4];
    } p{{src.width(), src.height(), out.width(), out.height()}, {qint32(tris), 0, 0, 0}};
    job.run("meshwarp", {{s, 'r'}, {t, 'r'}, {d, 'b'}}, &p, sizeof(p), int(std::min<qint64>(tris, 65535)),
            int((tris + 65534) / 65535));
    return job.ok() && job.read(d, out.bits(), n * 4);
}

} // namespace GpuCompute
