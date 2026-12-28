// Generative Fill / Expand: Stable Diffusion inpainting (9-channel UNet) on a crop around the area,
// with a DDIM scheduler and classifier-free guidance. The result is a feathered patch; the editor puts
// it on a new layer.
#include "Tasks.h"
#include "Tokenizer.h"

#include "ai/AiCatalog.h"

#include <QJsonArray>

#include <algorithm>
#include <cmath>
#include <random>

namespace Ai {

namespace {
using namespace detail;

struct Ddim {
    std::vector<double> alphasCumprod;
    std::vector<int> timesteps;
    int ratio = 1;

    void setup(const QJsonObject& s, int steps)
    {
        const int train = s.value("trainSteps").toInt(1000);
        const double b0 = std::sqrt(s.value("betaStart").toDouble(0.00085)), b1 = std::sqrt(s.value("betaEnd").toDouble(0.012));
        alphasCumprod.resize(size_t(train));
        double acc = 1.0;
        for (int i = 0; i < train; ++i) {
            const double b = b0 + (b1 - b0) * i / double(train - 1);
            acc *= 1.0 - b * b; // "scaled_linear" betas
            alphasCumprod[size_t(i)] = acc;
        }
        steps = std::clamp(steps, 1, train);
        ratio = train / steps;
        timesteps.clear();
        for (int i = steps - 1; i >= 0; --i)
            timesteps.push_back(i * ratio + 1); // "leading" spacing, steps_offset 1
    }

    // One deterministic DDIM step (eta 0) for epsilon prediction.
    void step(std::vector<float>& x, const std::vector<float>& eps, int t) const
    {
        const int prev = t - ratio;
        const double at = alphasCumprod[size_t(std::clamp(t, 0, int(alphasCumprod.size()) - 1))];
        const double ap = prev >= 0 ? alphasCumprod[size_t(prev)] : alphasCumprod[0];
        const double sa = std::sqrt(at), sb = std::sqrt(1.0 - at), spa = std::sqrt(ap), spb = std::sqrt(1.0 - ap);
        for (size_t i = 0; i < x.size(); ++i) {
            const double x0 = (x[i] - sb * eps[i]) / sa;
            x[i] = float(spa * x0 + spb * eps[i]);
        }
    }
};

// RGB image (side x side) -> [1,3,side,side] in -1..1; pixels where hole > 0.5 become 0 when maskOut.
Tensor imageTensor(const QImage& rgb, const QImage* hole)
{
    const int w = rgb.width(), h = rgb.height();
    Tensor t = Tensor::floats({1, 3, h, w});
    for (int y = 0; y < h; ++y) {
        const uchar* p = rgb.constScanLine(y);
        const uchar* m = hole ? hole->constScanLine(y) : nullptr;
        for (int x = 0; x < w; ++x)
            for (int c = 0; c < 3; ++c)
                t.f[(size_t(c) * h + y) * w + x] = (m && m[x] >= 128) ? 0.f : p[x * 3 + c] / 127.5f - 1.f;
    }
    return t;
}

} // namespace

Result Worker::generate(Job& job)
{
    Result r;
    const AiCatalog::Model* m = AiCatalog::findModel(job.modelId);
    if (!m) {
        r.error = "The selected model isn't in the catalog.";
        return r;
    }
    if (const QString engine = m->spec.value("engine").toString(); engine == "flux2" || engine == "sdcpp")
        return fill(job, *m);
    const QJsonObject spec = m->spec;
    const int side = spec.value("size").toInt(512);
    const int steps = std::clamp(job.params.value("steps").toInt(spec.value("steps").toInt(25)), 1, 100);
    const float guidance = float(job.params.value("guidance").toDouble(spec.value("guidance").toDouble(7.5)));
    const float latentScale = float(spec.value("latentScale").toDouble(0.18215));
    const QString prompt = job.params.value("prompt").toString();
    QString negative = job.params.value("negative").toString();
    if (negative.isEmpty())
        negative = "blurry, low quality, distorted, watermark, text, frame";
    const quint32 seed = quint32(job.params.value("seed").toDouble(1234));

    // Area to fill and the context crop around it.
    QImage mask = growMask(job.mask.convertToFormat(QImage::Format_Grayscale8), job.params.value("grow").toInt(6));
    const QRect hole = maskBounds(mask);
    if (hole.isEmpty()) {
        r.error = "There's no area to fill. Make a selection first.";
        return r;
    }
    const double ctx = job.params.value("context").toDouble(0.35);
    const QRect area = contextRect(hole, job.image.rect(), ctx, 32);
    const QImage crop = job.image.copy(area).convertToFormat(QImage::Format_RGBA8888);
    const QImage cropMask = mask.copy(area);
    // Transparent pixels (Generative Expand's new canvas) count as part of the hole.
    QImage holeCrop = cropMask.copy();
    for (int y = 0; y < crop.height(); ++y) {
        const uchar* s = crop.constScanLine(y);
        uchar* hm = holeCrop.scanLine(y);
        for (int x = 0; x < crop.width(); ++x)
            if (s[x * 4 + 3] < 128)
                hm[x] = 255;
    }
    // Work size: about side x side pixels in all, the crop's shape kept, both sides multiples of 64.
    const double k = side / std::sqrt(double(area.width()) * area.height());
    auto snap = [side](double v) { return std::clamp(int(std::lround(v / 64.0)) * 64, 256, side * 2); };
    const QSize work(snap(area.width() * k), snap(area.height() * k));
    const QImage img = crop.convertToFormat(QImage::Format_RGB888).scaled(work, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    const QImage mk = holeCrop.scaled(work, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);

    auto stopped = [&job]() { return job.cancelled && job.cancelled->load(); };
    auto progress = [&job](double v) {
        if (job.progress)
            job.progress(v);
    };

    // 1. Text: prompt and negative prompt through the CLIP text encoder.
    ClipTokenizer tok;
    if (!tok.load(AiCatalog::modelFile(*m, "vocab"), AiCatalog::modelFile(*m, "merges"), &r.error))
        return r;
    const QString pad = spec.value("padToken").toString("<|endoftext|>");
    Tensor text;
    {
        Session* te = session(m->id, AiCatalog::modelFile(*m, "text"), &r.error);
        if (!te)
            return r;
        std::vector<int64_t> ids = tok.encode(negative, 77, pad);
        const std::vector<int64_t> pos = tok.encode(prompt, 77, pad);
        ids.insert(ids.end(), pos.begin(), pos.end());
        std::map<std::string, Tensor> in;
        in[te->inputs()[0].name] = Tensor::ints({2, 77}, ids);
        std::vector<Tensor> out;
        if (!te->run(in, out, &r.error))
            return r;
        text = std::move(out[0]); // [2,77,hidden]
    }
    progress(0.04);
    if (stopped()) {
        r.error = "Cancelled.";
        return r;
    }

    // 2. The image around the hole, with the hole blanked, into latent space.
    Tensor maskedLatent;
    {
        Session* ve = session(m->id, AiCatalog::modelFile(*m, "vaeEncoder"), &r.error);
        if (!ve)
            return r;
        std::map<std::string, Tensor> in;
        in[ve->inputs()[0].name] = imageTensor(img, &mk);
        std::vector<Tensor> out;
        if (!ve->run(in, out, &r.error))
            return r;
        maskedLatent = std::move(out[0]);
        for (float& v : maskedLatent.f)
            v *= latentScale;
    }
    if (maskedLatent.shape.size() != 4 || maskedLatent.shape[1] != 4) {
        r.error = "The image model's answer has an unexpected shape.";
        return r;
    }
    const int lh = int(maskedLatent.shape[2]), lw = int(maskedLatent.shape[3]);
    // Hole mask at latent size (1 = generate).
    std::vector<float> latMask(size_t(lh) * lw);
    {
        const QImage small = mk.scaled(lw, lh, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        for (int y = 0; y < lh; ++y)
            for (int x = 0; x < lw; ++x)
                latMask[size_t(y) * lw + x] = small.constScanLine(y)[x] >= 128 ? 1.f : 0.f;
    }
    progress(0.08);

    // 3. Denoise from noise with the UNet, guided by the prompt.
    Ddim ddim;
    ddim.setup(spec.value("scheduler").toObject(), steps);
    const size_t plane = size_t(lh) * lw;
    std::vector<float> x(4 * plane);
    std::mt19937 rng(seed);
    std::normal_distribution<float> gauss(0.f, 1.f);
    for (float& v : x)
        v = gauss(rng);
    Session* unet = session(m->id, AiCatalog::modelFile(*m, "unet"), &r.error);
    if (!unet)
        return r;
    std::string sampleName = "sample", timeName = "timestep", textName = "encoder_hidden_states";
    for (const IoInfo& io : unet->inputs()) {
        if (io.name.find("time") != std::string::npos)
            timeName = io.name;
        else if (io.name.find("hidden") != std::string::npos)
            textName = io.name;
        else
            sampleName = io.name;
    }
    for (size_t k = 0; k < ddim.timesteps.size(); ++k) {
        if (stopped()) {
            r.error = "Cancelled.";
            return r;
        }
        const int t = ddim.timesteps[k];
        Tensor in9 = Tensor::floats({2, 9, lh, lw});
        for (int n = 0; n < 2; ++n) {
            float* d = in9.f.data() + size_t(n) * 9 * plane;
            std::copy(x.begin(), x.end(), d);
            std::copy(latMask.begin(), latMask.end(), d + 4 * plane);
            std::copy(maskedLatent.f.begin(), maskedLatent.f.begin() + std::ptrdiff_t(4 * plane), d + 5 * plane);
        }
        std::map<std::string, Tensor> in;
        in[sampleName] = std::move(in9);
        Tensor ts = Tensor::floats({2}, float(t));
        in[timeName] = std::move(ts);
        in[textName] = text;
        std::vector<Tensor> out;
        if (!unet->run(in, out, &r.error))
            return r;
        const Tensor& e = out[0];
        if (e.f.size() < 8 * plane) {
            r.error = "The image model's answer has an unexpected shape.";
            return r;
        }
        std::vector<float> eps(4 * plane);
        for (size_t i = 0; i < eps.size(); ++i) {
            const float u = e.f[i], c = e.f[4 * plane + i];
            eps[i] = u + guidance * (c - u);
        }
        ddim.step(x, eps, t);
        progress(0.08 + 0.84 * double(k + 1) / double(ddim.timesteps.size()));
    }

    // 4. Back to pixels.
    QImage filled(lw * 8, lh * 8, QImage::Format_RGB888);
    {
        Session* vd = session(m->id, AiCatalog::modelFile(*m, "vaeDecoder"), &r.error);
        if (!vd)
            return r;
        Tensor z = Tensor::floats({1, 4, lh, lw});
        for (size_t i = 0; i < x.size(); ++i)
            z.f[i] = x[i] / latentScale;
        std::map<std::string, Tensor> in;
        in[vd->inputs()[0].name] = std::move(z);
        std::vector<Tensor> out;
        if (!vd->run(in, out, &r.error))
            return r;
        const Tensor& o = out[0];
        if (o.shape.size() != 4 || o.shape[1] != 3) {
            r.error = "The image model's answer has an unexpected shape.";
            return r;
        }
        const int oh = int(o.shape[2]), ow = int(o.shape[3]);
        filled = QImage(ow, oh, QImage::Format_RGB888);
        for (int y = 0; y < oh; ++y) {
            uchar* row = filled.scanLine(y);
            for (int xx = 0; xx < ow; ++xx)
                for (int c = 0; c < 3; ++c) {
                    const float v = o.f[(size_t(c) * oh + y) * ow + xx];
                    row[xx * 3 + c] = uchar(std::clamp(int(std::lround((v + 1.f) * 127.5f)), 0, 255));
                }
        }
    }
    filled = filled.scaled(area.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);

    // 5. Keep the new pixels only inside the (feathered) area.
    const int feather = std::max(2, job.params.value("feather").toInt(std::max(4, side / 64)));
    const QImage soft = blurMask(growMask(holeCrop, feather), feather);
    QImage patch(area.size(), QImage::Format_RGBA8888);
    for (int y = 0; y < patch.height(); ++y) {
        const uchar* f = filled.constScanLine(y);
        const uchar* a = soft.constScanLine(y);
        uchar* d = patch.scanLine(y);
        for (int xx = 0; xx < patch.width(); ++xx) {
            d[xx * 4 + 0] = f[xx * 3 + 0];
            d[xx * 4 + 1] = f[xx * 3 + 1];
            d[xx * 4 + 2] = f[xx * 3 + 2];
            d[xx * 4 + 3] = a[xx];
        }
    }
    r.image = patch;
    r.rect = area;
    r.info.insert("seed", double(seed));
    progress(1.0);
    return r;
}

} // namespace Ai
