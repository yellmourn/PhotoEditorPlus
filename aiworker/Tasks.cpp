#include "ImageEngine.h"
#include "Tasks.h"

#include "../src/ai/AiCatalog.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QPainter>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>

namespace Ai {

namespace detail {

float jnum(const QJsonObject& o, const char* key, float def)
{
    const QJsonValue v = o.value(key);
    return v.isDouble() ? float(v.toDouble()) : def;
}

std::array<float, 3> jvec3(const QJsonObject& o, const char* key, float def)
{
    const QJsonArray a = o.value(key).toArray();
    if (a.size() == 3)
        return {float(a[0].toDouble()), float(a[1].toDouble()), float(a[2].toDouble())};
    return {def, def, def};
}

QSize inputSize(const QJsonObject& input, QSize fallback)
{
    if (input.contains("size"))
        return QSize(input.value("size").toInt(), input.value("size").toInt());
    if (input.contains("width"))
        return QSize(input.value("width").toInt(), input.value("height").toInt());
    return fallback;
}

QImage rgbOf(const QImage& img)
{
    return img.format() == QImage::Format_RGB888 ? img : img.convertToFormat(QImage::Format_RGB888);
}

// Gray8 from a float plane with values in 0..1.
QImage grayFromPlane(const float* p, int w, int h)
{
    QImage g(w, h, QImage::Format_Grayscale8);
    for (int y = 0; y < h; ++y) {
        uchar* row = g.scanLine(y);
        for (int x = 0; x < w; ++x)
            row[x] = uchar(std::clamp(int(std::lround(p[size_t(y) * w + x] * 255.f)), 0, 255));
    }
    return g;
}

// The largest square-ish crop around `r` (grown by margin) that stays inside `bounds`.
QRect contextRect(const QRect& r, const QRect& bounds, double grow, int minMargin)
{
    const int m = std::max(minMargin, int(std::max(r.width(), r.height()) * grow));
    QRect c = r.adjusted(-m, -m, m, m);
    // Square it up so the model's square input isn't stretched much.
    if (c.width() < c.height())
        c.adjust(-(c.height() - c.width()) / 2, 0, (c.height() - c.width() + 1) / 2, 0);
    else
        c.adjust(0, -(c.width() - c.height()) / 2, 0, (c.width() - c.height() + 1) / 2);
    if (c.left() < bounds.left())
        c.moveLeft(bounds.left());
    if (c.top() < bounds.top())
        c.moveTop(bounds.top());
    if (c.right() > bounds.right())
        c.moveRight(bounds.right());
    if (c.bottom() > bounds.bottom())
        c.moveBottom(bounds.bottom());
    return c & bounds;
}

QImage blurMask(const QImage& m, int radius)
{
    if (radius <= 0)
        return m;
    // Box blur three times (close to a Gaussian), separable.
    QImage a = m.convertToFormat(QImage::Format_Grayscale8);
    const int w = a.width(), h = a.height();
    std::vector<int> buf(size_t(std::max(w, h)));
    for (int pass = 0; pass < 3; ++pass) {
        for (int y = 0; y < h; ++y) {
            uchar* row = a.scanLine(y);
            int sum = 0;
            for (int x = -radius; x <= radius; ++x)
                sum += row[std::clamp(x, 0, w - 1)];
            for (int x = 0; x < w; ++x) {
                buf[size_t(x)] = sum / (2 * radius + 1);
                sum += row[std::min(x + radius + 1, w - 1)] - row[std::max(x - radius, 0)];
            }
            for (int x = 0; x < w; ++x)
                row[x] = uchar(buf[size_t(x)]);
        }
        for (int x = 0; x < w; ++x) {
            int sum = 0;
            for (int y = -radius; y <= radius; ++y)
                sum += a.scanLine(std::clamp(y, 0, h - 1))[x];
            for (int y = 0; y < h; ++y) {
                buf[size_t(y)] = sum / (2 * radius + 1);
                sum += a.scanLine(std::min(y + radius + 1, h - 1))[x] - a.scanLine(std::max(y - radius, 0))[x];
            }
            for (int y = 0; y < h; ++y)
                a.scanLine(y)[x] = uchar(buf[size_t(y)]);
        }
    }
    return a;
}

QImage growMask(const QImage& m, int radius)
{
    if (radius <= 0)
        return m;
    // Blur then threshold low: a cheap dilation.
    QImage b = blurMask(m, radius);
    for (int y = 0; y < b.height(); ++y) {
        uchar* row = b.scanLine(y);
        for (int x = 0; x < b.width(); ++x)
            row[x] = row[x] > 8 ? 255 : 0;
    }
    return b;
}

QRect maskBounds(const QImage& m, int threshold)
{
    int l = m.width(), t = m.height(), r = -1, b = -1;
    for (int y = 0; y < m.height(); ++y) {
        const uchar* row = m.constScanLine(y);
        for (int x = 0; x < m.width(); ++x)
            if (row[x] > threshold) {
                l = std::min(l, x);
                r = std::max(r, x);
                t = std::min(t, y);
                b = std::max(b, y);
            }
    }
    return r < 0 ? QRect() : QRect(QPoint(l, t), QPoint(r, b));
}

} // namespace detail
using namespace detail;

Tensor toTensor(const QImage& src, const QJsonObject& input)
{
    const QImage rgb = rgbOf(src);
    const float scale = jnum(input, "scale", 1.f / 255.f);
    const auto mean = jvec3(input, "mean", 0.f);
    const auto stdv = jvec3(input, "std", 1.f);
    const bool bgr = input.value("bgr").toBool();
    const bool nhwc = input.value("layout").toString() == "nhwc";
    const int w = rgb.width(), h = rgb.height();
    Tensor t = nhwc ? Tensor::floats({1, h, w, 3}) : Tensor::floats({1, 3, h, w});
    for (int y = 0; y < h; ++y) {
        const uchar* row = rgb.constScanLine(y);
        for (int x = 0; x < w; ++x)
            for (int c = 0; c < 3; ++c) {
                const int sc = bgr ? 2 - c : c;
                const float v = (row[x * 3 + sc] * scale - mean[size_t(c)]) / stdv[size_t(c)];
                if (nhwc)
                    t.f[(size_t(y) * w + x) * 3 + size_t(c)] = v;
                else
                    t.f[(size_t(c) * h + y) * w + x] = v;
            }
    }
    return t;
}

QImage maskFromTensor(const Tensor& t, int index, const QJsonObject& output, QSize size)
{
    // The last two dimensions are the mask; `index` picks a plane before them.
    if (t.shape.size() < 2 || t.f.empty())
        return QImage();
    const int h = int(t.shape[t.shape.size() - 2]), w = int(t.shape[t.shape.size() - 1]);
    const size_t plane = size_t(w) * h;
    if (size_t(index + 1) * plane > t.f.size())
        return QImage();
    std::vector<float> p(t.f.begin() + std::ptrdiff_t(index * plane), t.f.begin() + std::ptrdiff_t((index + 1) * plane));
    const QString act = output.value("activation").toString();
    if (act == "sigmoid")
        for (float& v : p)
            v = 1.f / (1.f + std::exp(-v));
    else if (act == "threshold")
        for (float& v : p)
            v = v > 0.f ? 1.f : 0.f;
    const QString norm = output.value("normalize").toString();
    if (norm == "minmax") {
        const auto [mn, mx] = std::minmax_element(p.begin(), p.end());
        const float lo = *mn, range = std::max(1e-6f, *mx - *mn);
        for (float& v : p)
            v = (v - lo) / range;
    } else if (output.contains("range")) {
        const float r = jnum(output, "range", 1.f);
        for (float& v : p)
            v /= r;
    }
    QImage g = grayFromPlane(p.data(), w, h);
    if (size.isValid() && g.size() != size)
        g = g.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    return g;
}

void Worker::dropSession(const QString& path)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_sessions.erase(path.toStdString());
}

Session* Worker::session(const QString& modelId, const QString& path, QString* why, bool processor)
{
    // The graphics driver may be unable to run some models (their "engine" in the catalog says so, or a crash did).
    const AiCatalog::Model* cat = AiCatalog::findModel(modelId);
    const bool cpu = m_onProcessor || (cat && cat->spec.value("engine").toString() == "cpu");
    if (modelId != m_activeModel || cpu != m_activeOnProcessor) {
        // One model in memory at a time (the spec's 1-model cache): drop the others first.
        if (m_images && !cpu && (!cat || cat->vramMB > 700)) // (the other engine leaves about 1 GB of the card free)
            m_images->unload();
        std::lock_guard<std::mutex> lock(m_mutex);
        m_sessions.clear();
        m_activeModel = modelId;
        m_activeOnProcessor = cpu;
        m_seenKey.clear();
        m_seen.clear();
    }
    const std::string key = path.toStdString();
    auto it = m_sessions.find(key);
    if (it != m_sessions.end())
        return it->second.get();
    QString w;
    std::unique_ptr<Session> s = m_rt->open(path, &w, cpu || processor);
    if (!s) {
        if (why)
            *why = w;
        return nullptr;
    }
    Session* raw = s.get();
    std::lock_guard<std::mutex> lock(m_mutex);
    m_sessions.emplace(key, std::move(s));
    return raw;
}

void Worker::cancel()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto& [k, s] : m_sessions)
        s->cancel();
    if (m_images)
        m_images->cancel();
}

void Worker::unloadAll()
{
    if (m_images)
        m_images->unload();
    m_searchWords.reset();
    std::lock_guard<std::mutex> lock(m_mutex);
    m_sessions.clear();
    m_activeModel.clear();
    m_seenKey.clear();
    m_seen.clear();
}

// One failure on the graphics card isn't the end for the smaller models: the processor does the job, and all
// further ones with that model until the helper restarts. (DirectML can't run every model, and memory can be short.)
bool isCardLost(const QString& error)
{
    for (const char* code : {"887A0005", "887A0006", "887A0007", "887A0020", "DeviceLost", "device lost"}) // removed, hung, reset, driver error
        if (error.contains(QLatin1String(code), Qt::CaseInsensitive))
            return true;
    return false;
}

Result Worker::run(Job& job)
{
    const AiCatalog::Model* m = AiCatalog::findModel(job.modelId);
    const bool wasOnProcessor = job.onProcessor;
    job.onProcessor = job.onProcessor || m_cardFailed.count(job.modelId.toStdString()) > 0;
    Result r = runOnce(job);
    const bool stopped = job.cancelled && job.cancelled->load();
    const bool lost = isCardLost(r.error);
    if (!r.error.isEmpty() && !stopped && !job.onProcessor && m_rt->engine() != Engine::Cpu && m
        && m->spec.value("vramMB").toInt() <= 3500) { // the big ones would take many minutes there
        const QString cardError = r.error;
        job.onProcessor = true;
        r = runOnce(job);
        if (r.error.isEmpty())
            m_cardFailed.insert(job.modelId.toStdString());
        else
            r.error = cardError;
    }
    if (r.error.isEmpty() && job.onProcessor && !wasOnProcessor)
        r.info.insert("ranOnProcessor", true);
    r.cardLost = lost;
    return r;
}

Result Worker::runOnce(Job& job)
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        for (auto& [k, s] : m_sessions)
            s->resetCancel();
    }
    m_onProcessor = job.onProcessor;
    if (!job.onProcessor && qEnvironmentVariable("PEP_AI_TEST_CRASH") == job.modelId)
        std::abort(); // checks: as a graphics driver would
    if (!job.onProcessor && qEnvironmentVariable("PEP_AI_TEST_CARDLOST") == job.modelId
        && (job.careful < 2 || qEnvironmentVariableIsSet("PEP_AI_TEST_CARDLOST_ALWAYS"))) { // checks: a card that hangs
        Result r;
        r.error = "Non-zero status code returned: 887A0006 The GPU will not respond to more commands.";
        return r;
    }
    if (job.task == AiCatalog::kSubject || job.task == AiCatalog::kMatting)
        return subject(job);
    if (job.task == AiCatalog::kObject)
        return object(job);
    if (job.task == AiCatalog::kInpaint)
        return inpaint(job);
    if (job.task == AiCatalog::kUpscale || job.task == AiCatalog::kDenoise || job.task == AiCatalog::kJpeg)
        return upscale(job); // noise and JPEG repair are "upscaling" to the same size
    if (job.task == AiCatalog::kScene)
        return scene(job);
    if (job.task == AiCatalog::kFind)
        return find(job);
    if (job.task == AiCatalog::kDepth)
        return depth(job);
    if (job.task == AiCatalog::kGenerate)
        return generate(job);
    if (job.task == AiCatalog::kEdit)
        return edit(job);
    if (job.task == AiCatalog::kLayers)
        return layers(job);
    if (job.task == AiCatalog::kHarmonize)
        return harmonize(job);
    if (job.task == AiCatalog::kColorize)
        return colorize(job);
    if (job.task == AiCatalog::kFaces)
        return faces(job);
    if (job.task == AiCatalog::kPlates)
        return plates(job);
    if (job.task == AiCatalog::kFace)
        return face(job);
    if (job.task == AiCatalog::kRestoreFace)
        return restoreFace(job);
    if (job.task == AiCatalog::kStyle)
        return style(job);
    if (job.task == AiCatalog::kNames)
        return names(job);
    if (job.task == AiCatalog::kSearch)
        return search(job);
    if (job.task == AiCatalog::kRead)
        return read(job);
    if (job.task == AiCatalog::kObject3d)
        return object3d(job);
    Result r;
    r.error = QString("Unknown AI task \"%1\".").arg(job.task);
    return r;
}

// Select Subject / Remove Background: whole image (or the area in params "rect") at the model's size.
Result Worker::subject(Job& job)
{
    Result r;
    const AiCatalog::Model* m = AiCatalog::findModel(job.modelId);
    if (!m) {
        r.error = "The selected model isn't in the catalog.";
        return r;
    }
    Session* s = session(m->id, AiCatalog::modelFile(*m, "model"), &r.error);
    if (!s)
        return r;
    const QJsonObject input = m->spec.value("input").toObject();
    const QJsonObject output = m->spec.value("output").toObject();
    QRect area = job.image.rect();
    const QJsonArray ra = job.params.value("rect").toArray();
    if (ra.size() == 4)
        area = QRect(ra[0].toInt(), ra[1].toInt(), ra[2].toInt(), ra[3].toInt()) & job.image.rect();
    if (area.isEmpty()) {
        r.error = "There's nothing to look at.";
        return r;
    }
    const QImage crop = job.image.copy(area);
    const QSize size = inputSize(input, QSize(1024, 1024));
    QImage rgb = crop.convertToFormat(QImage::Format_RGBA8888);
    {
        // Transparent areas count as white (a cut-out photo still has a subject).
        QImage flat(rgb.size(), QImage::Format_RGB888);
        flat.fill(Qt::white);
        QPainter p(&flat);
        p.drawImage(0, 0, rgb);
        rgb = flat;
    }
    if (job.progress)
        job.progress(0.1);
    std::map<std::string, Tensor> in;
    in[s->inputs().front().name] = toTensor(rgb.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation), input);
    std::vector<Tensor> out;
    if (!s->run(in, out, &r.error))
        return r;
    const int outIndex = output.value("index").toInt();
    if (outIndex >= int(out.size())) {
        r.error = "The model gave no mask.";
        return r;
    }
    QImage mask = maskFromTensor(out[size_t(outIndex)], 0, output, crop.size());
    if (mask.isNull()) {
        r.error = "The model's answer has an unexpected shape.";
        return r;
    }
    r.image = mask;
    r.rect = area;
    if (job.progress)
        job.progress(1.0);
    return r;
}

// Object Selection: SAM-style image encoder + prompt decoder with a box and/or points.
Result Worker::object(Job& job)
{
    Result r;
    const AiCatalog::Model* m = AiCatalog::findModel(job.modelId);
    if (!m) {
        r.error = "The selected model isn't in the catalog.";
        return r;
    }
    const QJsonObject spec = m->spec;
    const QJsonObject input = spec.value("input").toObject();
    const int side = input.value("size").toInt(1024);
    // Work on an area around the box so small objects in big photos get enough pixels.
    QRect box;
    const QJsonArray ba = job.params.value("box").toArray();
    if (ba.size() == 4)
        box = QRect(ba[0].toInt(), ba[1].toInt(), ba[2].toInt(), ba[3].toInt()).normalized() & job.image.rect();
    QList<QPointF> points;
    QList<int> labels;
    for (const QJsonValue& v : job.params.value("points").toArray()) {
        const QJsonArray p = v.toArray();
        points << QPointF(p[0].toDouble(), p[1].toDouble());
        labels << (p.size() > 2 ? p[2].toInt() : 1);
    }
    QRect area = job.image.rect();
    if (!box.isEmpty())
        area = contextRect(box, job.image.rect(), 0.5, 32);
    const QImage crop = job.image.copy(area).convertToFormat(QImage::Format_RGB888);
    // "pad": longest side to `side`, padded (SAM); "stretch": both sides to `side` (SAM 2).
    const bool stretch = input.value("resize").toString() == "stretch";
    const double f = double(side) / std::max(crop.width(), crop.height());
    const double fx = stretch ? double(side) / crop.width() : f, fy = stretch ? double(side) / crop.height() : f;
    const QSize scaled = stretch ? QSize(side, side)
                                 : QSize(std::max(1, int(std::lround(crop.width() * f))), std::max(1, int(std::lround(crop.height() * f))));
    QImage padded(side, side, QImage::Format_RGB888);
    padded.fill(Qt::black);
    {
        QPainter p(&padded);
        p.drawImage(0, 0, crop.scaled(scaled, Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
    }
    Session* enc = session(m->id, AiCatalog::modelFile(*m, "encoder"), &r.error);
    if (!enc)
        return r;
    QCryptographicHash hash(QCryptographicHash::Md5);
    hash.addData(QByteArray::fromRawData(reinterpret_cast<const char*>(padded.constBits()), padded.sizeInBytes()));
    const QByteArray key = hash.result();
    if (m_seenKey != key) {
        m_seenKey.clear();
        std::map<std::string, Tensor> in;
        in[enc->inputs().front().name] = toTensor(padded, input);
        if (!enc->run(in, m_seen, &r.error))
            return r;
        m_seenKey = key;
    }
    if (job.progress)
        job.progress(0.6);
    Session* dec = session(m->id, AiCatalog::modelFile(*m, "decoder"), &r.error);
    if (!dec)
        return r;
    // Encoder outputs go to the decoder inputs of the same name; prompts by the names in the spec.
    std::map<std::string, Tensor> din;
    for (size_t i = 0; i < m_seen.size() && i < enc->outputs().size(); ++i)
        din[enc->outputs()[i].name] = m_seen[i];
    const QJsonObject names = spec.value("decoderInputs").toObject();
    auto toModel = [&](QPointF p) { return QPointF((p.x() - area.x()) * fx, (p.y() - area.y()) * fy); };
    const QString style = spec.value("prompt").toString("sam2"); // how points/boxes are packed
    if (style == "sam2") {
        // transformers.js SAM / SAM2 export: input_points [1,1,N,2], input_labels [1,1,N], input_boxes [1,1,4]
        std::vector<float> pts;
        std::vector<int64_t> lbl;
        for (int k = 0; k < points.size(); ++k) {
            const QPointF q = toModel(points[k]);
            pts.push_back(float(q.x()));
            pts.push_back(float(q.y()));
            lbl.push_back(labels[k]);
        }
        const bool hasBox = !box.isEmpty();
        if (hasBox && spec.value("boxAsPoints").toBool()) {
            // Decoders without a box input take the corners as points labelled 2 and 3.
            const QPointF a = toModel(QPointF(box.topLeft())), b = toModel(QPointF(box.bottomRight()));
            pts.insert(pts.end(), {float(a.x()), float(a.y()), float(b.x()), float(b.y())});
            lbl.insert(lbl.end(), {2, 3});
        }
        if (lbl.empty()) {
            pts = {0.f, 0.f}; // a "not a point" placeholder (label -10) when only a box is given
            lbl = {-10};
        }
        Tensor tp = Tensor::floats({1, 1, int64_t(lbl.size()), 2});
        tp.f = pts;
        din[names.value("points").toString("input_points").toStdString()] = tp;
        din[names.value("labels").toString("input_labels").toStdString()] = Tensor::ints({1, 1, int64_t(lbl.size())}, lbl);
        const std::string boxName = names.value("boxes").toString("input_boxes").toStdString();
        bool wantsBox = false;
        for (const IoInfo& io : dec->inputs())
            wantsBox |= io.name == boxName;
        if (wantsBox && hasBox && !spec.value("boxAsPoints").toBool()) {
            Tensor tb = Tensor::floats({1, 1, 4});
            const QPointF a = toModel(QPointF(box.topLeft())), b = toModel(QPointF(box.bottomRight()));
            tb.f = {float(a.x()), float(a.y()), float(b.x()), float(b.y())};
            din[boxName] = tb;
        } else if (wantsBox) {
            din[boxName] = Tensor::floats({1, 0, 4}); // no box
        }
    } else {
        // Classic SAM export (point_coords [1,N,2], point_labels [1,N]; box = labels 2 and 3, plus a padding point).
        std::vector<float> pts;
        std::vector<float> lbl;
        for (int k = 0; k < points.size(); ++k) {
            const QPointF q = toModel(points[k]);
            pts.insert(pts.end(), {float(q.x()), float(q.y())});
            lbl.push_back(float(labels[k]));
        }
        if (!box.isEmpty()) {
            const QPointF a = toModel(QPointF(box.topLeft())), b = toModel(QPointF(box.bottomRight()));
            pts.insert(pts.end(), {float(a.x()), float(a.y()), float(b.x()), float(b.y())});
            lbl.insert(lbl.end(), {2.f, 3.f});
        } else {
            pts.insert(pts.end(), {0.f, 0.f});
            lbl.push_back(-1.f);
        }
        Tensor tp = Tensor::floats({1, int64_t(lbl.size()), 2});
        tp.f = pts;
        Tensor tl = Tensor::floats({1, int64_t(lbl.size())});
        tl.f = lbl;
        din[names.value("points").toString("point_coords").toStdString()] = tp;
        din[names.value("labels").toString("point_labels").toStdString()] = tl;
        din["mask_input"] = Tensor::floats({1, 1, 256, 256});
        din["has_mask_input"] = Tensor::floats({1}, 0.f);
        Tensor size = Tensor::floats({2});
        size.f = {float(side), float(side)};
        din["orig_im_size"] = size;
    }
    std::vector<Tensor> dout;
    if (!dec->run(din, dout, &r.error))
        return r;
    // Pick the mask with the best predicted IoU.
    const QJsonObject outSpec = spec.value("decoderOutputs").toObject();
    int scoreIdx = -1, maskIdx = -1;
    for (size_t i = 0; i < dec->outputs().size(); ++i) {
        const QString n = QString::fromStdString(dec->outputs()[i].name);
        if (n == outSpec.value("scores").toString("iou_scores"))
            scoreIdx = int(i);
        if (n == outSpec.value("masks").toString("pred_masks"))
            maskIdx = int(i);
    }
    if (maskIdx < 0 || maskIdx >= int(dout.size())) {
        r.error = "The object model gave no mask.";
        return r;
    }
    const Tensor& masks = dout[size_t(maskIdx)];
    const int count = masks.shape.size() >= 3 ? int(masks.shape[masks.shape.size() - 3]) : 1;
    int best = 0;
    if (scoreIdx >= 0 && scoreIdx < int(dout.size())) {
        const Tensor& sc = dout[size_t(scoreIdx)];
        for (int k = 1; k < count && k < int(sc.f.size()); ++k)
            if (sc.f[size_t(k)] > sc.f[size_t(best)])
                best = k;
        if (box.isEmpty() && count > 1) {
            // A click is ambiguous (a grape or the bunch?): take the largest mask that scores nearly as well.
            const int64_t plane = masks.shape[masks.shape.size() - 1] * masks.shape[masks.shape.size() - 2];
            auto area = [&](int k) {
                int64_t n = 0;
                for (int64_t i = 0; i < plane; ++i)
                    n += masks.f[size_t(k * plane + i)] > 0.f;
                return n;
            };
            int64_t bestArea = area(best);
            const float bestScore = sc.f[size_t(best)];
            for (int k = 0; k < count && k < int(sc.f.size()); ++k)
                if (sc.f[size_t(k)] >= bestScore - 0.12f && area(k) > bestArea) {
                    best = k;
                    bestArea = area(k);
                }
        }
    }
    // The mask covers the padded square; cut the image part out and bring it to the area's size.
    QJsonObject mo = spec.value("output").toObject();
    if (!mo.contains("activation"))
        mo["activation"] = "sigmoid";
    QImage low = maskFromTensor(masks, best, mo, QSize());
    if (low.isNull()) {
        r.error = "The object model's answer has an unexpected shape.";
        return r;
    }
    const double k = double(low.width()) / side;
    low = low.copy(0, 0, std::max(1, int(std::lround(scaled.width() * k))), std::max(1, int(std::lround(scaled.height() * k))));
    QImage mask = low.scaled(area.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    // Crisp edge (SAM masks are logits; 0.5 after the sigmoid), lightly anti-aliased.
    for (int y = 0; y < mask.height(); ++y) {
        uchar* row = mask.scanLine(y);
        for (int x = 0; x < mask.width(); ++x)
            row[x] = uchar(std::clamp((int(row[x]) - 128) * 6 + 128, 0, 255));
    }
    r.image = mask;
    r.rect = area;
    if (job.progress)
        job.progress(1.0);
    return r;
}

// Remove: the masked area is filled by an inpainting model working on a padded square around it.
Result Worker::inpaint(Job& job)
{
    Result r;
    const AiCatalog::Model* m = AiCatalog::findModel(job.modelId);
    if (!m) {
        r.error = "The selected model isn't in the catalog.";
        return r;
    }
    const QJsonObject spec = m->spec;
    const QJsonObject input = spec.value("input").toObject();
    const int side = input.value("size").toInt(512);
    QImage mask = job.mask.convertToFormat(QImage::Format_Grayscale8);
    mask = growMask(mask, job.params.value("grow").toInt(4));
    const QRect hole = maskBounds(mask);
    if (hole.isEmpty()) {
        r.error = "There's nothing selected to remove.";
        return r;
    }
    const QRect area = contextRect(hole, job.image.rect(), 0.6, 48);
    const QImage crop = job.image.copy(area).convertToFormat(QImage::Format_RGBA8888);
    const QImage cropMask = mask.copy(area);
    // Model input: image and mask at side x side.
    const QImage img = crop.convertToFormat(QImage::Format_RGB888).scaled(side, side, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    QImage mk = cropMask.scaled(side, side, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    Session* s = session(m->id, AiCatalog::modelFile(*m, "model"), &r.error);
    if (!s)
        return r;
    const QJsonObject names = spec.value("inputs").toObject();
    const QString maskKeep = spec.value("maskValue").toString("hole"); // "hole" = 1 where to fill, "keep" = 1 where to keep
    const float maskScale = float(spec.value("maskScale").toDouble(1.0));
    Tensor tm = Tensor::floats({1, 1, side, side});
    for (int y = 0; y < side; ++y) {
        const uchar* row = mk.constScanLine(y);
        for (int x = 0; x < side; ++x) {
            const float hole01 = row[x] > 8 ? 1.f : 0.f;
            tm.f[size_t(y) * side + x] = (maskKeep == "keep" ? 1.f - hole01 : hole01) * maskScale;
        }
    }
    Tensor ti = toTensor(img, input);
    if (spec.value("zeroHole").toBool()) {
        // Some models want the hole blanked in the image they get.
        for (int y = 0; y < side; ++y) {
            const uchar* row = mk.constScanLine(y);
            for (int x = 0; x < side; ++x)
                if (row[x] > 8)
                    for (int c = 0; c < 3; ++c)
                        ti.f[(size_t(c) * side + y) * side + x] = 0.f;
        }
    }
    std::map<std::string, Tensor> in;
    in[names.value("image").toString(QString::fromStdString(s->inputs()[0].name)).toStdString()] = std::move(ti);
    in[names.value("mask").toString(QString::fromStdString(s->inputs().size() > 1 ? s->inputs()[1].name : "mask")).toStdString()] = std::move(tm);
    if (job.progress)
        job.progress(0.2);
    std::vector<Tensor> out;
    if (!s->run(in, out, &r.error))
        return r;
    if (out.empty() || out[0].shape.size() != 4) {
        r.error = "The remove model's answer has an unexpected shape.";
        return r;
    }
    const Tensor& o = out[0];
    const QJsonObject outSpec = spec.value("output").toObject();
    const float range = jnum(outSpec, "range", 255.f);
    const bool nhwc = outSpec.value("layout").toString() == "nhwc";
    const int oh = int(nhwc ? o.shape[1] : o.shape[2]), ow = int(nhwc ? o.shape[2] : o.shape[3]);
    QImage filled(ow, oh, QImage::Format_RGB888);
    for (int y = 0; y < oh; ++y) {
        uchar* row = filled.scanLine(y);
        for (int x = 0; x < ow; ++x)
            for (int c = 0; c < 3; ++c) {
                const float v = nhwc ? o.f[(size_t(y) * ow + x) * 3 + size_t(c)] : o.f[(size_t(c) * oh + y) * ow + x];
                row[x * 3 + c] = uchar(std::clamp(int(std::lround(v / range * 255.f)), 0, 255));
            }
    }
    filled = filled.scaled(area.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    // The new pixels are only kept inside the (feathered) hole; the result is a patch layer.
    const int feather = std::max(1, job.params.value("feather").toInt(3));
    const QImage soft = blurMask(growMask(cropMask, feather), feather); // fully new inside, soft just outside
    QImage patch(area.size(), QImage::Format_RGBA8888);
    for (int y = 0; y < patch.height(); ++y) {
        const uchar* f = filled.constScanLine(y);
        const uchar* a = soft.constScanLine(y);
        const uchar* src = crop.constScanLine(y);
        uchar* d = patch.scanLine(y);
        for (int x = 0; x < patch.width(); ++x) {
            d[x * 4 + 0] = f[x * 3 + 0];
            d[x * 4 + 1] = f[x * 3 + 1];
            d[x * 4 + 2] = f[x * 3 + 2];
            d[x * 4 + 3] = uchar(std::min<int>(a[x], src[x * 4 + 3] ? 255 : a[x]));
        }
    }
    r.image = patch;
    r.rect = area;
    if (job.progress)
        job.progress(1.0);
    return r;
}

// Upscale: tiles with an overlap, blended with a ramp so no seams show.
Result Worker::upscale(Job& job)
{
    Result r;
    const AiCatalog::Model* m = AiCatalog::findModel(job.modelId);
    if (!m) {
        r.error = "The selected model isn't in the catalog.";
        return r;
    }
    const QJsonObject spec = m->spec;
    const QJsonObject input = spec.value("input").toObject();
    const int modelScale = spec.value("scale").toInt(4);
    const int wanted = job.params.value("scale").toInt(modelScale);
    const int tile = spec.value("tile").toInt(256);
    const int overlap = spec.value("overlap").toInt(16);
    const int multiple = std::max(1, spec.value("multiple").toInt(1));
    const float range = jnum(spec.value("output").toObject(), "range", 1.f);
    Session* s = session(m->id, AiCatalog::modelFile(*m, "model"), &r.error);
    if (!s)
        return r;
    const QImage src = job.image.convertToFormat(QImage::Format_RGBA8888);
    const QImage rgb = src.convertToFormat(QImage::Format_RGB888);
    const int W = rgb.width(), H = rgb.height();
    const int OW = W * modelScale, OH = H * modelScale;
    std::vector<float> acc(size_t(OW) * OH * 3, 0.f), wsum(size_t(OW) * OH, 0.f);
    const int step = std::max(16, tile - 2 * overlap);
    const int tilesX = std::max(1, (W - 2 * overlap + step - 1) / step), tilesY = std::max(1, (H - 2 * overlap + step - 1) / step);
    int done = 0;
    for (int ty = 0; ty < tilesY; ++ty)
        for (int tx = 0; tx < tilesX; ++tx) {
            if (job.cancelled && *job.cancelled) {
                r.error = "Cancelled.";
                return r;
            }
            QRect t(tx * step, ty * step, tile, tile);
            t &= rgb.rect();
            if (t.width() < tile && W >= tile)
                t.moveLeft(W - tile), t.setWidth(tile);
            if (t.height() < tile && H >= tile)
                t.moveTop(H - tile), t.setHeight(tile);
            t &= rgb.rect();
            // Some models want sides that divide evenly: small pictures are padded by repeating the edge.
            // Others take whole tiles only.
            const std::vector<int64_t> want = s->inputs().front().shape;
            const bool fixed = want.size() == 4 && want[2] > 0 && want[3] > 0;
            const int pw = fixed ? std::max(t.width(), int(want[3])) : (t.width() + multiple - 1) / multiple * multiple;
            const int ph = fixed ? std::max(t.height(), int(want[2])) : (t.height() + multiple - 1) / multiple * multiple;
            QImage piece = rgb.copy(t);
            if (piece.width() != pw || piece.height() != ph) {
                QImage pad(pw, ph, QImage::Format_RGB888);
                for (int y = 0; y < ph; ++y) {
                    const uchar* from = piece.constScanLine(std::min(y, piece.height() - 1));
                    uchar* to = pad.scanLine(y);
                    for (int x = 0; x < pw; ++x)
                        std::copy_n(from + std::min(x, piece.width() - 1) * 3, 3, to + x * 3);
                }
                piece = pad;
            }
            std::map<std::string, Tensor> in;
            in[s->inputs().front().name] = toTensor(piece, input);
            std::vector<Tensor> out;
            if (!s->run(in, out, &r.error))
                return r;
            const Tensor& o = out[0];
            if (o.shape.size() != 4 || o.shape[2] != ph * modelScale || o.shape[3] != pw * modelScale) {
                r.error = "The upscale model's answer has an unexpected size.";
                return r;
            }
            const int ow = pw * modelScale, oh = ph * modelScale;
            const int tw = t.width() * modelScale, th = t.height() * modelScale, ramp = overlap * modelScale;
            for (int y = 0; y < th; ++y)
                for (int x = 0; x < tw; ++x) {
                    // Weight falls off near tile edges that touch another tile.
                    float wx = 1.f, wy = 1.f;
                    if (ramp > 0) {
                        if (t.left() > 0)
                            wx = std::min(wx, (x + 0.5f) / ramp);
                        if (t.right() < W - 1)
                            wx = std::min(wx, (tw - x - 0.5f) / ramp);
                        if (t.top() > 0)
                            wy = std::min(wy, (y + 0.5f) / ramp);
                        if (t.bottom() < H - 1)
                            wy = std::min(wy, (th - y - 0.5f) / ramp);
                    }
                    const float wgt = std::clamp(wx, 0.001f, 1.f) * std::clamp(wy, 0.001f, 1.f);
                    const size_t gi = size_t(t.top() * modelScale + y) * OW + size_t(t.left() * modelScale + x);
                    for (int c = 0; c < 3; ++c)
                        acc[gi * 3 + size_t(c)] += o.f[(size_t(c) * oh + y) * ow + x] / range * wgt;
                    wsum[gi] += wgt;
                }
            ++done;
            if (job.progress)
                job.progress(double(done) / (tilesX * tilesY));
        }
    QImage up(OW, OH, QImage::Format_RGBA8888);
    const QImage alpha = src.hasAlphaChannel() ? src.convertToFormat(QImage::Format_Alpha8).scaled(OW, OH, Qt::IgnoreAspectRatio, Qt::SmoothTransformation) : QImage();
    for (int y = 0; y < OH; ++y) {
        uchar* d = up.scanLine(y);
        const uchar* a = alpha.isNull() ? nullptr : alpha.constScanLine(y);
        for (int x = 0; x < OW; ++x) {
            const size_t gi = size_t(y) * OW + x;
            const float wgt = std::max(1e-6f, wsum[gi]);
            for (int c = 0; c < 3; ++c)
                d[x * 4 + c] = uchar(std::clamp(int(std::lround(acc[gi * 3 + size_t(c)] / wgt * 255.f)), 0, 255));
            d[x * 4 + 3] = a ? a[x] : 255;
        }
    }
    if (wanted != modelScale)
        up = up.scaled(W * wanted, H * wanted, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    r.image = up;
    return r;
}

// Everything in the picture (DETR panoptic): a Grayscale8 map with a number per piece, and in info
// "segments" [{id, name, thing, sky, score, box}]. The map's longest side is at most 1024.
Result Worker::scene(Job& job)
{
    Result r;
    const AiCatalog::Model* m = AiCatalog::findModel(job.modelId);
    if (!m) {
        r.error = "The selected model isn't in the catalog.";
        return r;
    }
    Session* s = session(m->id, AiCatalog::modelFile(*m, "model"), &r.error);
    if (!s)
        return r;
    const QJsonObject input = m->spec.value("input").toObject();
    const int W = job.image.width(), H = job.image.height();
    double k = double(input.value("short").toInt(800)) / std::min(W, H);
    k = std::min(k, double(input.value("long").toInt(1333)) / std::max(W, H));
    const int w = std::max(32, int(std::lround(W * k))), h = std::max(32, int(std::lround(H * k)));
    QImage flat(job.image.size(), QImage::Format_RGB888);
    flat.fill(Qt::white);
    {
        QPainter p(&flat);
        p.drawImage(0, 0, job.image);
    }
    std::map<std::string, Tensor> in;
    in["pixel_values"] = toTensor(flat.scaled(w, h, Qt::IgnoreAspectRatio, Qt::SmoothTransformation), input);
    in["pixel_mask"] = Tensor::ints({1, 64, 64}, std::vector<int64_t>(64 * 64, 1));
    if (job.progress)
        job.progress(0.1);
    std::vector<Tensor> out;
    if (!s->run(in, out, &r.error))
        return r;
    int li = -1, mi = -1;
    for (size_t i = 0; i < s->outputs().size() && i < out.size(); ++i) {
        if (s->outputs()[i].name == "logits")
            li = int(i);
        if (s->outputs()[i].name == "pred_masks")
            mi = int(i);
    }
    if (li < 0 || mi < 0 || out[size_t(li)].shape.size() != 3 || out[size_t(mi)].shape.size() != 4) {
        r.error = "The scene model's answer has an unexpected shape.";
        return r;
    }
    const Tensor& logits = out[size_t(li)];
    const Tensor& masks = out[size_t(mi)];
    const int queries = int(logits.shape[1]), classes = int(logits.shape[2]);
    const int mw = int(masks.shape[3]), mh = int(masks.shape[2]);
    const QJsonObject things = m->spec.value("things").toObject(), around = m->spec.value("surroundings").toObject();
    const int sky = m->spec.value("sky").toInt(-1);
    struct Seg { int query; int label; float score; };
    std::vector<Seg> found;
    for (int q = 0; q < queries; ++q) {
        const float* l = logits.f.data() + size_t(q) * classes;
        const float mx = *std::max_element(l, l + classes);
        double sum = 0;
        for (int c = 0; c < classes; ++c)
            sum += std::exp(double(l[c] - mx));
        const int best = int(std::max_element(l, l + classes) - l);
        const float score = float(1.0 / sum);
        // The last class means "nothing here".
        if (best != classes - 1 && score >= jnum(m->spec, "minScore", 0.8f))
            found.push_back({q, best, score});
    }
    // Each point belongs to the piece that claims it most strongly.
    const double os = std::min(1.0, 1024.0 / std::max(W, H));
    const int ow = std::max(1, int(std::lround(W * os))), oh = std::max(1, int(std::lround(H * os)));
    QImage map(ow, oh, QImage::Format_Grayscale8);
    map.fill(0);
    std::vector<QRect> boxes(found.size());
    std::vector<int> count(found.size(), 0);
    for (int y = 0; y < oh; ++y) {
        uchar* row = map.scanLine(y);
        const float fy = std::clamp((y + 0.5f) * mh / oh - 0.5f, 0.f, mh - 1.f);
        const int y0 = int(fy), y1 = std::min(y0 + 1, mh - 1);
        for (int x = 0; x < ow; ++x) {
            const float fx = std::clamp((x + 0.5f) * mw / ow - 0.5f, 0.f, mw - 1.f);
            const int x0 = int(fx), x1 = std::min(x0 + 1, mw - 1);
            float bestV = 0.f;
            int bestI = -1;
            for (size_t i = 0; i < found.size(); ++i) {
                const float* p = masks.f.data() + size_t(found[i].query) * mw * mh;
                const float a = p[size_t(y0) * mw + x0] * (1 - (fx - x0)) + p[size_t(y0) * mw + x1] * (fx - x0);
                const float b = p[size_t(y1) * mw + x0] * (1 - (fx - x0)) + p[size_t(y1) * mw + x1] * (fx - x0);
                const float v = a * (1 - (fy - y0)) + b * (fy - y0);
                if (v > bestV) {
                    bestV = v;
                    bestI = int(i);
                }
            }
            if (bestI >= 0) {
                row[x] = uchar(bestI + 1);
                boxes[size_t(bestI)] |= QRect(x, y, 1, 1);
                ++count[size_t(bestI)];
            }
        }
    }
    QJsonArray segs;
    for (size_t i = 0; i < found.size(); ++i) {
        if (count[i] < 12)
            continue;
        const QString key = QString::number(found[i].label);
        const bool thing = things.contains(key);
        const QRect b = boxes[i];
        segs.append(QJsonObject{{"id", int(i) + 1}, {"name", thing ? things.value(key).toString() : around.value(key).toString("Background")},
                                {"thing", thing}, {"sky", found[i].label == sky}, {"score", found[i].score}, {"area", double(count[i]) / (ow * oh)},
                                {"box", QJsonArray{b.x() / os, b.y() / os, b.width() / os, b.height() / os}}});
    }
    r.image = map;
    r.info = QJsonObject{{"segments", segs}};
    if (job.progress)
        job.progress(1.0);
    return r;
}

// Depth: a relative depth map (near = bright) at the image size, 16-bit.
Result Worker::depth(Job& job)
{
    Result r;
    const AiCatalog::Model* m = AiCatalog::findModel(job.modelId);
    if (!m) {
        r.error = "The selected model isn't in the catalog.";
        return r;
    }
    const QJsonObject input = m->spec.value("input").toObject();
    Session* s = session(m->id, AiCatalog::modelFile(*m, "model"), &r.error);
    if (!s)
        return r;
    QSize size = inputSize(input, QSize(518, 518));
    if (input.value("keepAspect").toBool() && !job.image.isNull()) {
        // Longest side = size, both sides rounded to the model's step (Depth Anything wants multiples of 14).
        const int step = std::max(1, input.value("multiple").toInt(1));
        const double k = double(std::max(size.width(), size.height())) / std::max(job.image.width(), job.image.height());
        auto snap = [step](double v) { return std::max(step, int(std::lround(v / step)) * step); };
        size = QSize(snap(job.image.width() * k), snap(job.image.height() * k));
    }
    std::map<std::string, Tensor> in;
    in[s->inputs().front().name] = toTensor(job.image.convertToFormat(QImage::Format_RGB888).scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation), input);
    std::vector<Tensor> out;
    if (!s->run(in, out, &r.error))
        return r;
    const Tensor& o = out[0];
    if (o.shape.size() < 2) {
        r.error = "The depth model's answer has an unexpected shape.";
        return r;
    }
    const int h = int(o.shape[o.shape.size() - 2]), w = int(o.shape[o.shape.size() - 1]);
    const auto [mn, mx] = std::minmax_element(o.f.begin(), o.f.begin() + std::ptrdiff_t(size_t(w) * h));
    const float lo = *mn, range = std::max(1e-6f, *mx - *mn);
    const bool invert = m->spec.value("output").toObject().value("farIsHigh").toBool();
    QImage d(w, h, QImage::Format_Grayscale16);
    for (int y = 0; y < h; ++y) {
        quint16* row = reinterpret_cast<quint16*>(d.scanLine(y));
        for (int x = 0; x < w; ++x) {
            float v = (o.f[size_t(y) * w + x] - lo) / range;
            if (invert)
                v = 1.f - v;
            row[x] = quint16(std::lround(v * 65535.f));
        }
    }
    r.image = d.scaled(job.image.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    return r;
}

} // namespace Ai
