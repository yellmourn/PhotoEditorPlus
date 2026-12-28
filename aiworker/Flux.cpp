// FLUX.2 [klein] 4B: changes a picture from a sentence ("make the cup blue") and fills areas with new
// content. A flow-matching transformer in 4 steps; the picture itself goes in as a reference, so
// everything the sentence doesn't mention stays as it was.
#include "Tasks.h"
#include "Tokenizer.h"

#include "ai/AiCatalog.h"

#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QPainter>

#include <algorithm>
#include <cmath>
#include <random>

namespace Ai {

namespace {
using namespace detail;

constexpr int kText = 512;     // text tokens
constexpr int kChannels = 128; // values per picture token (16 x 16 pixels)

Tensor pictureTensor(const QImage& rgb)
{
    const int w = rgb.width(), h = rgb.height();
    Tensor t = Tensor::floats({1, 3, h, w});
    for (int y = 0; y < h; ++y) {
        const uchar* p = rgb.constScanLine(y);
        for (int x = 0; x < w; ++x)
            for (int c = 0; c < 3; ++c)
                t.f[(size_t(c) * h + y) * w + x] = p[x * 3 + c] / 127.5f - 1.f;
    }
    return t;
}

// [1,128,h,w] <-> tokens [h*w,128]
std::vector<float> toTokens(const Tensor& t)
{
    const size_t n = size_t(t.shape[2] * t.shape[3]);
    std::vector<float> out(n * kChannels);
    for (size_t i = 0; i < n; ++i)
        for (size_t c = 0; c < kChannels; ++c)
            out[i * kChannels + c] = t.f[c * n + i];
    return out;
}

Tensor fromTokens(const std::vector<float>& x, int h, int w)
{
    Tensor t = Tensor::floats({1, kChannels, h, w});
    const size_t n = size_t(h) * w;
    for (size_t i = 0; i < n; ++i)
        for (size_t c = 0; c < kChannels; ++c)
            t.f[c * n + i] = x[i * kChannels + c];
    return t;
}

// Noise levels from 1 to 0, shifted for the picture's size the way the model was trained.
std::vector<double> noiseLevels(int tokens, int steps)
{
    const double m200 = 0.00016927 * tokens + 0.45666666, m10 = 8.73809524e-05 * tokens + 1.89833333;
    const double a = (m200 - m10) / 190.0;
    const double e = std::exp(tokens > 4300 ? m200 : a * steps + m200 - 200.0 * a);
    std::vector<double> s;
    for (int i = 0; i < steps; ++i) {
        const double v = steps == 1 ? 1.0 : 1.0 + (1.0 / steps - 1.0) * i / (steps - 1);
        s.push_back(e / (e + (1.0 / v - 1.0)));
    }
    s.push_back(0);
    return s;
}

QImage pictureFrom(const Tensor& o)
{
    const int h = int(o.shape[2]), w = int(o.shape[3]);
    QImage img(w, h, QImage::Format_RGB888);
    for (int y = 0; y < h; ++y) {
        uchar* row = img.scanLine(y);
        for (int x = 0; x < w; ++x)
            for (int c = 0; c < 3; ++c)
                row[x * 3 + c] = uchar(std::clamp(int(std::lround((o.f[(size_t(c) * h + y) * w + x] + 1.f) * 127.5f)), 0, 255));
    }
    return img;
}

QImage flat(const QImage& img, const QColor& under)
{
    QImage out(img.size(), QImage::Format_RGB888);
    out.fill(under);
    QPainter p(&out);
    p.drawImage(0, 0, img);
    return out;
}

} // namespace

// Makes one picture of `size` (sides are multiples of 16) from the prompt and the reference pictures.
// keep/hole (optional): `keep` stays wherever `hole` (Grayscale8, same size) is black.
QImage Worker::fluxRun(Job& job, const AiCatalog::Model& m, const QString& prompt, const QSize& size, const QList<QImage>& refs,
                       const QImage& keep, const QImage& hole, QString* why)
{
    auto stopped = [&] {
        if (job.cancelled && job.cancelled->load())
            *why = "Cancelled.";
        return !why->isEmpty();
    };
    auto progress = [&](double v) {
        if (job.progress)
            job.progress(v);
    };
    auto one = [&](const char* part, const std::map<std::string, Tensor>& in, Tensor* out) {
        static const bool timing = qEnvironmentVariableIsSet("PEP_AI_TIMING");
        QElapsedTimer clock;
        clock.start();
        Session* s = session(m.id, AiCatalog::modelFile(m, part), why);
        if (timing)
            qInfo("%s: opened in %lld ms %s", part, clock.restart(), qPrintable(*why));
        if (!s)
            return false;
        why->clear(); // a note about the engine isn't an error
        std::map<std::string, Tensor> named = in;
        if (named.size() == 1 && named.begin()->first.empty()) { // the model's only input, whatever it is called
            Tensor t = std::move(named.begin()->second);
            named.clear();
            named[s->inputs().front().name] = std::move(t);
        }
        std::vector<Tensor> o;
        const bool ran = s->run(named, o, why);
        if (timing)
            qInfo("%s: %s in %lld ms", part, ran ? "ran" : "FAILED", clock.elapsed());
        if (!ran)
            return false;
        if (o.empty() || o[0].f.empty()) {
            *why = "The image model's answer has an unexpected shape.";
            return false;
        }
        *out = std::move(o[0]);
        // A card that is reset at the end of its work reports no error and leaves the same number (or none) everywhere.
        const std::vector<float>& f = out->f;
        if (m_rt->engine() == Engine::DirectML && !m_onProcessor
            && std::all_of(f.begin(), f.end(), [&](float v) { return v == f[0] || !std::isfinite(v); })) {
            *why = "887A0006 The graphics card gave an empty answer.";
            return false;
        }
        return true;
    };

    // 1. The sentence. The text model is as big as the image model, so it leaves memory right after use.
    const QByteArray textKey = m.id.toUtf8() + '\n' + prompt.toUtf8();
    if (m_textKey != textKey) {
        QwenTokenizer tok;
        if (!tok.load(AiCatalog::modelFile(m, "tokenizer"), why))
            return {};
        std::vector<int64_t> mask;
        const std::vector<int64_t> ids = tok.prompt(prompt, kText, &mask);
        dropSession(AiCatalog::modelFile(m, "transformer"));
        Tensor text;
        const bool ok = one("text", {{"input_ids", Tensor::ints({1, kText}, ids)}, {"attention_mask", Tensor::ints({1, kText}, mask)}}, &text);
        dropSession(AiCatalog::modelFile(m, "text"));
        if (!ok)
            return {};
        m_text = std::move(text);
        m_textKey = textKey;
    }
    progress(0.15);
    if (stopped())
        return {};

    // 2. Reference pictures become tokens; each has its own place in "time", the new picture is at 0.
    const int h = size.height() / 16, w = size.width() / 16;
    const size_t n = size_t(h) * w;
    std::vector<float> tail;
    std::vector<int64_t> ids;
    auto addIds = [&ids](int time, int rows, int cols) {
        for (int y = 0; y < rows; ++y)
            for (int x = 0; x < cols; ++x)
                ids.insert(ids.end(), {time, y, x, 0});
    };
    addIds(0, h, w);
    for (int i = 0; i < refs.size(); ++i) {
        Tensor l;
        if (!one("vaeEncoder", {{"", pictureTensor(refs[i])}}, &l))
            return {};
        if (l.shape.size() != 4 || l.shape[1] != kChannels) {
            *why = "The image model's answer has an unexpected shape.";
            return {};
        }
        const std::vector<float> t = toTokens(l);
        tail.insert(tail.end(), t.begin(), t.end());
        addIds(10 * (i + 1), int(l.shape[2]), int(l.shape[3]));
    }
    std::vector<float> known, open; // what must stay, and where the new picture goes (0 or 1 per token)
    if (!keep.isNull()) {
        Tensor l;
        if (!one("vaeEncoder", {{"", pictureTensor(keep)}}, &l))
            return {};
        known = toTokens(l);
        open.assign(n, 0.f);
        for (int y = 0; y < size.height(); ++y) {
            const uchar* row = hole.constScanLine(y);
            for (int x = 0; x < size.width(); ++x)
                if (row[x] > 8)
                    open[size_t(y / 16) * w + x / 16] = 1.f;
        }
    }
    dropSession(AiCatalog::modelFile(m, "vaeEncoder")); // small, and the next model needs all the memory there is
    progress(0.2);
    if (stopped())
        return {};

    // 3. From noise to picture.
    std::vector<int64_t> textIds;
    textIds.reserve(kText * 4);
    for (int i = 0; i < kText; ++i)
        textIds.insert(textIds.end(), {0, 0, 0, i});
    std::mt19937 rng(quint32(job.params.value("seed").toDouble(1234)));
    std::normal_distribution<float> gauss(0.f, 1.f);
    std::vector<float> noise(n * kChannels);
    for (float& v : noise)
        v = gauss(rng);
    std::vector<float> x = noise;
    auto pin = [&](double level) {
        if (known.empty())
            return;
        for (size_t i = 0; i < n; ++i)
            if (open[i] < 0.5f)
                for (size_t c = i * kChannels; c < (i + 1) * kChannels; ++c)
                    x[c] = float((1.0 - level) * known[c] + level * noise[c]);
    };
    const int steps = std::clamp(job.params.value("steps").toInt(4), 1, 50);
    const std::vector<double> levels = noiseLevels(int(n), steps);
    const int64_t all = int64_t(ids.size() / 4);
    std::map<std::string, Tensor> in;
    in["encoder_hidden_states"] = m_text;
    in["img_ids"] = Tensor::ints({1, all, 4}, ids);
    in["txt_ids"] = Tensor::ints({1, kText, 4}, textIds);
    for (int k = 0; k < steps; ++k) {
        if (stopped())
            return {};
        pin(levels[size_t(k)]);
        Tensor hs = Tensor::floats({1, all, kChannels});
        std::copy(x.begin(), x.end(), hs.f.begin());
        std::copy(tail.begin(), tail.end(), hs.f.begin() + std::ptrdiff_t(x.size()));
        in["hidden_states"] = std::move(hs);
        in["timestep"] = Tensor::floats({1}, float(levels[size_t(k)]));
        Tensor v;
        if (!one("transformer", in, &v))
            return {};
        if (v.f.size() < x.size()) {
            *why = "The image model's answer has an unexpected shape.";
            return {};
        }
        const float dt = float(levels[size_t(k) + 1] - levels[size_t(k)]);
        for (size_t i = 0; i < x.size(); ++i)
            x[i] += dt * v.f[i];
        progress(0.2 + 0.7 * (k + 1) / steps);
    }
    pin(0);

    // 4. Tokens to pixels. Large pictures need the memory the image model takes up.
    if (m_rt->engine() == Engine::DirectML && int(n) > 768 * 768 / 256)
        dropSession(AiCatalog::modelFile(m, "transformer"));
    Tensor px;
    if (!one("vaeDecoder", {{"", fromTokens(x, h, w)}}, &px))
        return {};
    if (px.shape.size() != 4 || px.shape[1] != 3) {
        *why = "The image model's answer has an unexpected shape.";
        return {};
    }
    progress(0.98);
    return pictureFrom(px);
}

// Working size: about side x side pixels in all, the picture's shape kept, sides multiples of 16.
static QSize workSize(const QSize& s, int side)
{
    const double k = side / std::sqrt(double(s.width()) * s.height());
    auto snap = [side](double v) { return std::clamp(int(std::lround(v / 16.0)) * 16, 128, side * 3); };
    return QSize(snap(s.width() * k), snap(s.height() * k));
}

// The model compares every token with every other one, so memory grows with the fourth power of the side. DirectML
// can't have a block over 4 GB: above that the side comes down. It does each comparison in 8 parts (aiworker/graphs).
static int sideThatFits(int side, int otherTokens, Engine engine, int careful)
{
    if (careful) // the card stopped responding before
        side = std::min(side, careful == 1 ? 768 : 512);
    if (engine == Engine::Cpu)
        return side;
    // A reference picture makes every step longer. It never becomes more work than the biggest picture without one,
    // or a card that manages that size would stop responding only because of the reference. (Nor does it need more memory: a full card is many times slower.)
    const double most = 2.0 * (careful ? 768 * 768 : 1024 * 1024) / 256.0;
    if (otherTokens > 0)
        while (side > 512 && 2.0 * side * side / 256.0 + otherTokens > most)
            side -= 16;
    if (engine != Engine::DirectML)
        return side;
    auto block = [&](int s) {
        const double tokens = 2.0 * s * s / 256.0 + kText + otherTokens; // the new picture, the old one, the sentence
        return tokens * tokens * 24 * 4 / 8;                              // 24 heads, 4 bytes, 8 parts
    };
    while (side > 512 && block(side) > 4.0e9)
        side -= 16;
    return side;
}

static bool ranOutOfMemory(const QString& why)
{
    return why.contains("8007000E", Qt::CaseInsensitive) || why.contains("memory", Qt::CaseInsensitive);
}

// "edit": the whole picture (or the area in params "rect") changed as the prompt says. More pictures
// (job.extras) can be mentioned as "image 2", "image 3"...
Result Worker::edit(Job& job)
{
    Result r;
    const AiCatalog::Model* m = AiCatalog::findModel(job.modelId);
    if (!m) {
        r.error = "The selected model isn't in the catalog.";
        return r;
    }
    const int side = std::clamp(job.params.value("size").toInt(m->spec.value("size").toInt(1024)), 256, 1536);
    // The other pictures are never blown up, and get smaller along with the work. Several share the room that one
    // has, roughly: the picture that is changed stays as big as with one.
    QList<QImage> others;
    for (const QImage& e : std::as_const(job.extras))
        if (!e.isNull())
            others << e;
    const int room = int((job.careful ? 512 : 768) / std::sqrt(0.6 + 0.4 * std::max<qsizetype>(1, others.size())));
    auto extraSize = [room](const QImage& e, int now) {
        const int natural = int(std::sqrt(double(e.width()) * e.height()));
        return workSize(e.size(), std::clamp(natural, 256, std::max(256, std::min(now, room))));
    };
    int extraTokens = 0;
    for (const QImage& e : std::as_const(others)) {
        const QSize s = extraSize(e, side);
        extraTokens += s.width() * s.height() / 256;
    }
    for (int now = sideThatFits(side, extraTokens, m_rt->engine(), job.careful);; now = std::max(512, now * 3 / 4)) {
        const QSize work = workSize(job.image.size(), now);
        QList<QImage> refs{flat(job.image, Qt::white).scaled(work, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)};
        for (const QImage& e : std::as_const(others))
            refs << flat(e, Qt::white).scaled(extraSize(e, now), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        r.error.clear();
        r.image = fluxRun(job, *m, job.params.value("prompt").toString(), work, refs, QImage(), QImage(), &r.error);
        if (!r.image.isNull() || now <= 512 || !ranOutOfMemory(r.error))
            break;
        dropSession(AiCatalog::modelFile(*m, "transformer")); // too big for this card: once more, smaller
    }
    if (r.image.isNull())
        return r;
    r.image = r.image.convertToFormat(QImage::Format_RGBA8888); // the editor brings it back to size
    return r;
}

// "generate" with this model: new content for the masked area, as a soft-edged patch.
Result Worker::fluxFill(Job& job, const AiCatalog::Model& m)
{
    Result r;
    const QImage mask = growMask(job.mask.convertToFormat(QImage::Format_Grayscale8), job.params.value("grow").toInt(6));
    const QRect hole = maskBounds(mask);
    if (hole.isEmpty()) {
        r.error = "There's no area to fill. Make a selection first.";
        return r;
    }
    const QRect area = contextRect(hole, job.image.rect(), job.params.value("context").toDouble(0.5), 64);
    const QImage crop = job.image.copy(area).convertToFormat(QImage::Format_RGBA8888);
    QImage holeCrop = mask.copy(area);
    for (int y = 0; y < crop.height(); ++y) { // empty canvas (Generative Expand) is part of the hole
        const uchar* s = crop.constScanLine(y);
        uchar* hm = holeCrop.scanLine(y);
        for (int x = 0; x < crop.width(); ++x)
            if (s[x * 4 + 3] < 128)
                hm[x] = 255;
    }
    const int side = std::clamp(job.params.value("size").toInt(m.spec.value("size").toInt(1024)), 256, 1536);
    // Small areas aren't blown up more than needed: 1.5 times their pixels is plenty.
    const int natural = int(std::sqrt(double(area.width()) * area.height()) * 1.5);
    const QString wish = job.params.value("prompt").toString().trimmed();
    QString prompt = wish.isEmpty()
                         ? QString("Fill the gray area so that it continues the surrounding scene naturally, with nothing new in it.")
                         : QString("Fill the gray area with %1. Match the light, perspective and style of the photo.").arg(wish);
    const QString avoid = job.params.value("negative").toString().trimmed();
    if (!avoid.isEmpty())
        prompt += " Do not include " + avoid + ".";
    const int first = sideThatFits(std::clamp(natural, std::min(512, side), side), 0, m_rt->engine(), job.careful);
    QImage made;
    for (int now = first;; now = std::max(512, now * 3 / 4)) {
        const QSize work = workSize(area.size(), now);
        const QColor grey(128, 128, 128);
        const QImage img = flat(crop, grey).scaled(work, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        const QImage mk = holeCrop.scaled(work, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        QImage blanked = img; // what the model sees: the picture with a grey patch
        for (int y = 0; y < blanked.height(); ++y) {
            uchar* d = blanked.scanLine(y);
            const uchar* a = mk.constScanLine(y);
            for (int x = 0; x < blanked.width(); ++x)
                if (a[x] > 8)
                    d[x * 3] = d[x * 3 + 1] = d[x * 3 + 2] = 128;
        }
        r.error.clear();
        made = fluxRun(job, m, prompt, work, {blanked}, img, mk, &r.error);
        if (!made.isNull() || now <= 512 || !ranOutOfMemory(r.error))
            break;
        dropSession(AiCatalog::modelFile(m, "transformer")); // too big for this card: once more, smaller
    }
    if (made.isNull())
        return r;
    const QImage filled = made.scaled(area.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    const int feather = std::max(2, job.params.value("feather").toInt(std::clamp(std::max(area.width(), area.height()) / 128, 4, 24)));
    const QImage soft = blurMask(growMask(holeCrop, feather), feather);
    QImage patch(area.size(), QImage::Format_RGBA8888);
    for (int y = 0; y < patch.height(); ++y) {
        const uchar* f = filled.constScanLine(y);
        const uchar* a = soft.constScanLine(y);
        uchar* d = patch.scanLine(y);
        for (int x = 0; x < patch.width(); ++x) {
            d[x * 4 + 0] = f[x * 3 + 0];
            d[x * 4 + 1] = f[x * 3 + 1];
            d[x * 4 + 2] = f[x * 3 + 2];
            d[x * 4 + 3] = a[x];
        }
    }
    r.image = patch;
    r.rect = area;
    r.info.insert("seed", job.params.value("seed"));
    return r;
}

} // namespace Ai
