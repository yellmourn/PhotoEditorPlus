// Select by Typing: finds everything in a picture that fits a few words ("red car", "window") with SAM 3. The picture
// is read once and remembered, so further words only take a moment.
#include "Tasks.h"
#include "Tokenizer.h"
#include "ai/AiCatalog.h"

#include <QCryptographicHash>
#include <QJsonArray>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace Ai {

using namespace detail;

Result Worker::find(Job& job)
{
    Result r;
    const AiCatalog::Model* m = AiCatalog::findModel(job.modelId);
    if (!m) {
        r.error = "The selected model isn't in the catalog.";
        return r;
    }
    const QJsonObject spec = m->spec, input = spec.value("input").toObject();
    const int side = input.value("size").toInt(1008), length = spec.value("tokens").toInt(32);
    QStringList phrases;
    for (const QJsonValue& v : job.params.value("phrases").toArray())
        if (!v.toString().trimmed().isEmpty())
            phrases << v.toString().trimmed();
    if (phrases.isEmpty()) {
        r.error = "Type what to look for first.";
        return r;
    }
    // The version for graphics cards is in half precision, which a processor needs many minutes for: it has a version of its own.
    if (job.params.value("processor").toBool())
        m_onProcessor = true;
    const bool cpu = m_onProcessor || m_rt->engine() == Engine::Cpu;
    auto stopped = [&job, &r] {
        if (!job.cancelled || !job.cancelled->load())
            return false;
        r.error = "Cancelled.";
        return true;
    };
    auto progress = [&job](double v) {
        if (job.progress)
            job.progress(v);
    };

    // 1. The picture.
    const QString reader = AiCatalog::modelFile(*m, cpu ? "visionProcessor" : "vision");
    if (!session(m->id, AiCatalog::modelFile(*m, "detector"), &r.error)) // (forgets the last picture when another model ran since)
        return r;
    const QImage square = job.image.convertToFormat(QImage::Format_RGB888).scaled(side, side, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    QCryptographicHash hash(QCryptographicHash::Md5);
    hash.addData(QByteArray::fromRawData(reinterpret_cast<const char*>(square.constBits()), square.sizeInBytes()));
    const QByteArray key = hash.result();
    if (m_seenKey != key || m_seen.empty()) {
        m_seenKey.clear();
        progress(0.05);
        Session* vision = session(m->id, reader, &r.error);
        if (!vision)
            return r;
        std::vector<std::string> wanted;
        for (const QJsonValue& v : spec.value(cpu ? "visionProcessorOutputs" : "visionOutputs").toArray())
            wanted.push_back(v.toString().toStdString());
        std::map<std::string, Tensor> in;
        in[vision->inputs().front().name] = toTensor(square, input);
        if (!vision->run(in, m_seen, &r.error, wanted))
            return r;
        m_seenKey = key;
        if (cpu)
            dropSession(reader); // it holds gigabytes of main memory, and opening it again takes 2 of its 30 seconds
    }
    if (stopped())
        return r;
    progress(0.6);

    // 2. The words, one thing after the other.
    ClipTokenizer tok;
    if (!tok.load(AiCatalog::modelFile(*m, "vocab"), AiCatalog::modelFile(*m, "merges"), &r.error))
        return r;
    Session* text = session(m->id, AiCatalog::modelFile(*m, "text"), &r.error, true); // a tenth of a second on the processor
    if (!text)
        return r;
    Session* detector = session(m->id, AiCatalog::modelFile(*m, "detector"), &r.error);
    if (!detector)
        return r;
    const QJsonArray features = spec.value("features").toArray();
    if (int(m_seen.size()) < features.size()) {
        r.error = "The model's answer has an unexpected shape.";
        return r;
    }
    auto sigmoid = [](float v) { return 1.f / (1.f + std::exp(-v)); };
    struct Hit {
        QString phrase;
        float score;
        QRectF box; // 0..1
        std::vector<uchar> mask;
    };
    std::vector<Hit> hits;
    int mw = 0, mh = 0;
    const float least = jnum(spec, "minScore", 0.25f);
    for (int n = 0; n < phrases.size(); ++n) {
        std::vector<int64_t> ids = tok.encode(phrases[n], length), mask(ids.size(), 0);
        const size_t used = std::min(size_t(length), tok.tokens(phrases[n]).size() + 2);
        std::fill_n(mask.begin(), used, 1);
        std::vector<Tensor> words, out;
        if (!text->run({{"input_ids", Tensor::ints({1, length}, ids)}, {"attention_mask", Tensor::ints({1, length}, mask)}}, words, &r.error))
            return r;
        std::map<std::string, Tensor> in;
        for (int i = 0; i < features.size(); ++i)
            in[features[i].toString().toStdString()] = m_seen[size_t(i)];
        in["text_features"] = std::move(words.front());
        in["text_mask"] = Tensor::ints({1, length}, mask);
        if (!detector->run(in, out, &r.error, {"pred_logits", "presence_logits", "pred_boxes", "pred_masks"}))
            return r;
        if (out.size() != 4 || out[1].f.empty() || out[3].shape.size() != 4 || out[2].f.size() < out[0].f.size() * 4) {
            r.error = "The model's answer has an unexpected shape.";
            return r;
        }
        // How sure it is = that such a thing is in the picture at all, and that this is one.
        const float there = sigmoid(out[1].f[0]);
        const Tensor& masks = out[3];
        mh = int(masks.shape[2]);
        mw = int(masks.shape[3]);
        const size_t plane = size_t(mw) * mh;
        std::vector<std::pair<float, size_t>> order;
        for (size_t q = 0; q < out[0].f.size() && (q + 1) * plane <= masks.f.size(); ++q)
            if (const float s = sigmoid(out[0].f[q]) * there; s >= least)
                order.push_back({s, q});
        std::sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        const size_t first = hits.size();
        for (const auto& [score, q] : order) {
            Hit h{phrases[n], score, QRectF(), std::vector<uchar>(plane)};
            const float* p = masks.f.data() + q * plane;
            size_t size = 0;
            for (size_t i = 0; i < plane; ++i) {
                h.mask[i] = uchar(std::lround(sigmoid(p[i]) * 255.f));
                size += h.mask[i] > 127;
            }
            if (!size)
                continue;
            // The same thing found twice: the surer one counts.
            bool twice = false;
            for (size_t k = first; k < hits.size() && !twice; ++k) {
                size_t both = 0, any = 0;
                for (size_t i = 0; i < plane; ++i) {
                    const bool a = h.mask[i] > 127, b = hits[k].mask[i] > 127;
                    both += a && b;
                    any += a || b;
                }
                twice = both * 10 > any * 7;
            }
            if (twice)
                continue;
            const float* b = out[2].f.data() + q * 4;
            h.box = QRectF(QPointF(b[0], b[1]), QPointF(b[2], b[3]));
            hits.push_back(std::move(h));
        }
        if (stopped())
            return r;
        progress(0.6 + 0.4 * (n + 1) / phrases.size());
    }

    // The answer: the masks one below the other, small as they are, and what each of them is.
    QJsonArray found;
    if (hits.empty()) { // an answer too, and every answer comes with a picture
        r.image = QImage(1, 1, QImage::Format_Grayscale8);
        r.image.fill(0);
    } else {
        r.image = QImage(mw, mh * int(hits.size()), QImage::Format_Grayscale8);
        for (size_t k = 0; k < hits.size(); ++k) {
            for (int y = 0; y < mh; ++y)
                std::memcpy(r.image.scanLine(int(k) * mh + y), hits[k].mask.data() + size_t(y) * mw, size_t(mw));
            const QRectF& b = hits[k].box;
            found.append(QJsonObject{{"phrase", hits[k].phrase}, {"score", hits[k].score}, {"box", QJsonArray{b.x(), b.y(), b.width(), b.height()}}});
        }
    }
    r.info = QJsonObject{{"found", found}};
    progress(1.0);
    return r;
}

} // namespace Ai
