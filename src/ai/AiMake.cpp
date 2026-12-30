#include "AiMake.h"

#include "AiCatalog.h"
#include "Channels.h"
#include "Compositor.h"
#include "Document.h"
#include "Layer.h"
#include "Matting.h"
#include "dialogs/Background.h"
#include "tools/Tool.h"

#include <QCryptographicHash>
#include <QEventLoop>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPainter>

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

namespace AiMake {

namespace {

QImage pre(const QImage& i) { return i.convertToFormat(QImage::Format_ARGB32_Premultiplied); }

QRect boundsOf(const QImage& gray, int above = 8)
{
    int l = gray.width(), t = gray.height(), r = -1, b = -1;
    for (int y = 0; y < gray.height(); ++y) {
        const uchar* row = gray.constScanLine(y);
        for (int x = 0; x < gray.width(); ++x)
            if (row[x] > above) {
                l = std::min(l, x);
                r = std::max(r, x);
                t = std::min(t, y);
                b = std::max(b, y);
            }
    }
    return r < 0 ? QRect() : QRect(QPoint(l, t), QPoint(r, b));
}

QImage alphaOf(const QImage& i) { return i.convertToFormat(QImage::Format_Alpha8); }

// Pixels with this transparency (Alpha8 or Grayscale8, same size) on top of their own.
QImage withAlpha(const QImage& rgb, const QImage& alpha)
{
    QImage out = pre(rgb);
    for (int y = 0; y < out.height(); ++y) {
        QRgb* o = reinterpret_cast<QRgb*>(out.scanLine(y));
        const uchar* a = alpha.constScanLine(y);
        for (int x = 0; x < out.width(); ++x) {
            const int k = a[x];
            if (k < 255)
                o[x] = qRgba((qRed(o[x]) * k + 127) / 255, (qGreen(o[x]) * k + 127) / 255, (qBlue(o[x]) * k + 127) / 255, (qAlpha(o[x]) * k + 127) / 255);
        }
    }
    return out;
}

// from .. to, k = 0..1. Both opaque pictures of the same size.
QImage mixed(const QImage& from, const QImage& to, double k)
{
    if (k >= 1)
        return to.convertToFormat(QImage::Format_RGB32);
    QImage out = from.convertToFormat(QImage::Format_RGB32);
    QPainter p(&out);
    p.setOpacity(k);
    p.drawImage(0, 0, to);
    return out;
}

// The picture without its transparency (the colours under it stay), so the filters can mix freely.
QImage opaque(const QImage& i)
{
    QImage o = i.convertToFormat(QImage::Format_ARGB32);
    for (int y = 0; y < o.height(); ++y) {
        QRgb* p = reinterpret_cast<QRgb*>(o.scanLine(y));
        for (int x = 0; x < o.width(); ++x)
            p[x] = qAlpha(p[x]) ? p[x] | 0xff000000u : 0xffffffffu;
    }
    return o.convertToFormat(QImage::Format_RGB32);
}

float smoothstep(float a, float b, float v)
{
    const float t = std::clamp((v - a) / (b - a), 0.f, 1.f);
    return t * t * (3 - 2 * t);
}

uchar toByte(float v) { return uchar(std::clamp(int(std::lround(v)), 0, 255)); }

// Mean over a (2r+1) square, borders by what's there.
void boxMean(std::vector<float>& v, int w, int h, int r)
{
    if (r < 1)
        return;
    std::vector<float> line(size_t(std::max(w, h)));
    auto pass = [r, &line](float* p, int n, int step) {
        double sum = 0;
        int count = 0;
        for (int i = 0; i < std::min(r, n); ++i)
            sum += p[i * step], ++count;
        for (int i = 0; i < n; ++i) {
            if (i + r < n)
                sum += p[(i + r) * step], ++count;
            if (i - r - 1 >= 0)
                sum -= p[(i - r - 1) * step], --count;
            line[size_t(i)] = float(sum / count);
        }
        for (int i = 0; i < n; ++i)
            p[i * step] = line[size_t(i)];
    };
    for (int y = 0; y < h; ++y)
        pass(v.data() + size_t(y) * w, w, 1);
    for (int x = 0; x < w; ++x)
        pass(v.data() + x, h, w);
}

// Smooths while edges stay (guided by itself).
std::vector<float> guided(const std::vector<float>& in, int w, int h, int r, float eps)
{
    std::vector<float> mean = in, sq(in.size());
    for (size_t i = 0; i < in.size(); ++i)
        sq[i] = in[i] * in[i];
    boxMean(mean, w, h, r);
    boxMean(sq, w, h, r);
    std::vector<float> a(in.size()), b(in.size());
    for (size_t i = 0; i < in.size(); ++i) {
        const float var = std::max(0.f, sq[i] - mean[i] * mean[i]);
        a[i] = var / (var + eps);
        b[i] = mean[i] * (1 - a[i]);
    }
    boxMean(a, w, h, r);
    boxMean(b, w, h, r);
    for (size_t i = 0; i < in.size(); ++i)
        a[i] = a[i] * in[i] + b[i];
    return a;
}

const char* const kNoAnswer = "The AI gave no usable picture. Try it once more.";

} // namespace

const char* const kNothingChanged = "The AI found nothing to change. Try to describe it in other words, for example what the picture should show afterwards.";

Runner withProgress(QWidget* parent, const QString& title)
{
    return [parent, title](const QString& task, const QImage& image, const QImage& mask, const QJsonObject& params, const QList<QImage>& extras) {
        return AiClient::runWithProgress(parent, title, task, image, mask, params, QString(), extras);
    };
}

AiResult Quiet::run(const QString& task, const QImage& image, const QImage& mask, const QJsonObject& params, const QList<QImage>& extras)
{
    QCryptographicHash h(QCryptographicHash::Md5);
    h.addData(task.toUtf8() + QJsonDocument(params).toJson(QJsonDocument::Compact));
    if (const AiCatalog::Model* m = AiClient::chosenModel(task))
        h.addData(m->id.toUtf8());
    for (const QImage& i : QList<QImage>{image, mask} + extras)
        if (!i.isNull())
            h.addData(QByteArray::fromRawData(reinterpret_cast<const char*>(i.constBits()), i.sizeInBytes()));
    const QByteArray key = h.result();
    for (const Kept& k : std::as_const(m_kept))
        if (k.key == key)
            return k.result;
    AiResult result;
    if (busy()) {
        result.error = "Cancelled.";
        return result;
    }
    AiClient* c = AiClient::instance();
    bool finished = false;
    QEventLoop loop;
    const int id = c->run(task, image, mask, params, [&](const AiResult& r) {
        result = r;
        finished = true;
        loop.quit();
    }, QString(), extras);
    m_job = id;
    const auto watch = connect(c, &AiClient::progress, this, [this, id](int job, double v) {
        if (job == id)
            emit progress(v);
    });
    if (!finished)
        loop.exec();
    disconnect(watch);
    m_job = -1;
    if (result.ok) {
        m_kept.prepend({key, result});
        while (m_kept.size() > 6)
            m_kept.removeLast();
    }
    return result;
}

Runner Quiet::runner()
{
    return [this](const QString& task, const QImage& image, const QImage& mask, const QJsonObject& params, const QList<QImage>& extras) {
        return run(task, image, mask, params, extras);
    };
}

void Quiet::cancel()
{
    if (busy())
        AiClient::instance()->cancel(m_job);
}

// A tree with just this layer in it, plain: shown, solid, without effects.
static LayerPtr treeOf(const Layer* l)
{
    LayerPtr root = Layer::createGroup("Alone");
    LayerPtr c = l->shallowClone();
    c->visible = true;
    c->opacity = 255;
    c->fillOpacity = 255;
    c->blend = BlendMode::Normal;
    c->clipped = false;
    c->style.reset();
    root->addChild(c);
    return root;
}

QImage layerAlone(const Document* d, const Layer* l)
{
    return Compositor::render(*treeOf(l), d->size());
}

// Everything the pixels of a layer or group can reach. Fills have no pixels of their own: they cover the canvas.
static QRect reach(const Layer* l, const QRect& canvas)
{
    if (l->fill)
        return canvas;
    QRect r = l->isGroup ? QRect() : l->bounds();
    for (const LayerPtr& c : l->children)
        if (c->visible)
            r |= reach(c.get(), canvas);
    return r;
}

QImage wholeLayer(const Document* d, const Layer* l)
{
    const QRect area = reach(l, QRect(QPoint(), d->size()));
    if (area.isEmpty())
        return {};
    const QImage all = Compositor::renderArea(*treeOf(l), area);
    const QRect used = boundsOf(alphaOf(all));
    return used.isEmpty() ? QImage() : all.copy(used);
}

QImage pictureWithout(const Document* d, const QList<quint64>& ids)
{
    const LayerPtr root = d->root()->shallowClone();
    std::function<void(Layer*)> hide = [&](Layer* g) {
        for (const LayerPtr& c : g->children) {
            if (ids.contains(c->id()))
                c->visible = false;
            hide(c.get());
        }
    };
    hide(root.get());
    QImage out = Compositor::render(*root, d->size());
    if (root->colorSetup)
        Channels::applyModeLook(*root->colorSetup, out, out.rect());
    return out;
}

// ================================================================== Describe a Change

QImage changedArea(const QImage& beforeIn, const QImage& afterIn, double* share, std::array<int, 3>* shiftOut)
{
    const QImage a = beforeIn.convertToFormat(QImage::Format_RGB888), b = afterIn.convertToFormat(QImage::Format_RGB888);
    const int w = a.width(), h = a.height();
    std::array<int, 3> shift{};
    for (int c = 0; c < 3; ++c) {
        std::array<int, 511> hist{};
        for (int y = 0; y < h; ++y) {
            const uchar *p = a.constScanLine(y) + c, *q = b.constScanLine(y) + c;
            for (int x = 0; x < w; ++x)
                ++hist[size_t(q[x * 3] - p[x * 3] + 255)];
        }
        int n = 0, at = 0;
        while (n + hist[size_t(at)] <= w * h / 2)
            n += hist[size_t(at++)];
        shift[size_t(c)] = std::abs(at - 255) <= 10 ? at - 255 : 0; // more than that is a change someone asked for
    }
    std::vector<float> diff(size_t(w) * h);
    for (int y = 0; y < h; ++y) {
        const uchar *p = a.constScanLine(y), *q = b.constScanLine(y);
        for (int x = 0; x < w; ++x) {
            int most = 0;
            for (int c = 0; c < 3; ++c)
                most = std::max(most, std::abs(q[x * 3 + c] - p[x * 3 + c] - shift[size_t(c)]));
            diff[size_t(y) * w + x] = float(most);
        }
    }
    const int side = std::max(w, h);
    boxMean(diff, w, h, std::max(1, side / 200)); // redrawn detail differs a little everywhere: only areas count
    boxMean(diff, w, h, std::max(1, side / 200));
    std::vector<float> hit(diff.size());
    for (size_t i = 0; i < diff.size(); ++i)
        hit[i] = diff[i] > 16 ? 1.f : 0.f;
    // A little wider than the change, so its rim comes along.
    const int grow = std::max(2, side / 60);
    boxMean(hit, w, h, grow);
    double sum = 0;
    for (float& v : hit) {
        v = v > 0.06f ? 1.f : 0.f;
        sum += v;
    }
    boxMean(hit, w, h, std::max(1, grow / 2));
    boxMean(hit, w, h, std::max(1, grow / 3));
    QImage m(w, h, QImage::Format_Grayscale8);
    for (int y = 0; y < h; ++y) {
        uchar* o = m.scanLine(y);
        for (int x = 0; x < w; ++x)
            o[x] = toByte(hit[size_t(y) * w + x] * 255);
    }
    if (share)
        *share = sum / (double(w) * h);
    if (shiftOut)
        *shiftOut = shift;
    return m;
}

QString referencePrompt(const QString& prompt, int references)
{
    QString out = prompt + (prompt.endsWith('.') || prompt.endsWith('!') ? " " : ". ") + "Image 1 is the picture to change. ";
    if (references < 2)
        return out + "Image 2 is the reference: only take from it what is asked for.";
    for (int i = 1; i <= references; ++i)
        out += QString("Image %1 is reference %2. ").arg(i + 1).arg(i);
    return out + "Only take from the references what is asked for.";
}

AiEdit::Patch describeChange(const QImage& pictureIn, const Wish& wish, const Runner& run, QString* why)
{
    QRect area = pictureIn.rect();
    if (!wish.limit.isNull()) {
        const QRect in = boundsOf(wish.limit);
        if (in.isEmpty()) {
            *why = "Nothing is selected.";
            return {};
        }
        // The AI sees some of what's around the selection, so the change fits in.
        const int more = std::max(96, std::max(in.width(), in.height()) / 2);
        area = in.adjusted(-more, -more, more, more) & pictureIn.rect();
    }
    const QImage picture = pictureIn.copy(area);
    QList<QImage> references;
    for (QImage r : wish.references) {
        if (std::max(r.width(), r.height()) > 2048) // the model looks at a smaller one anyway
            r = r.scaled(2048, 2048, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        references << r.convertToFormat(QImage::Format_RGBA8888);
    }
    const QString prompt = references.isEmpty() ? wish.prompt : referencePrompt(wish.prompt, int(references.size()));
    const AiResult r = run(AiCatalog::kEdit, picture.convertToFormat(QImage::Format_RGBA8888), QImage(),
                           {{"prompt", prompt}, {"size", wish.size}, {"seed", double(wish.seed)}}, references);
    if (!r.ok) {
        *why = r.error;
        return {};
    }
    if (r.image.isNull()) {
        *why = kNoAnswer;
        return {};
    }
    QImage after = r.image.convertToFormat(QImage::Format_RGB32);
    const QImage before = opaque(picture).scaled(after.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    double share = 1;
    std::array<int, 3> shift{};
    QImage where = changedArea(before, after, &share, &shift);
    if (share < 0.002) {
        *why = kNothingChanged;
        return {};
    }
    if (wish.everywhere || share > 0.6)
        where.fill(255); // a new look for the whole picture (night, snow, a drawing)
    else
        for (int y = 0; y < after.height(); ++y) {
            QRgb* p = reinterpret_cast<QRgb*>(after.scanLine(y));
            for (int x = 0; x < after.width(); ++x)
                p[x] = qRgb(std::clamp(qRed(p[x]) - shift[0], 0, 255), std::clamp(qGreen(p[x]) - shift[1], 0, 255), std::clamp(qBlue(p[x]) - shift[2], 0, 255));
        }
    if (!wish.always.isNull()) {
        const QImage always = wish.always.copy(area).scaled(where.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_Grayscale8);
        for (int y = 0; y < where.height(); ++y) {
            uchar* m = where.scanLine(y);
            const uchar* a = always.constScanLine(y);
            for (int x = 0; x < where.width(); ++x)
                m[x] = std::max(m[x], a[x]);
        }
    }
    // Back to the picture's size; much bigger pictures get their detail from the upscaler.
    if (picture.width() > after.width() * 1.4 && AiClient::hasTask(AiCatalog::kUpscale)) {
        const AiResult up = run(AiCatalog::kUpscale, after.convertToFormat(QImage::Format_RGBA8888), QImage(),
                                {{"scale", picture.width() > after.width() * 2.2 ? 4 : 2}}, {});
        if (up.ok && !up.image.isNull())
            after = up.image;
        else if (up.error == "Cancelled.") {
            *why = up.error;
            return {};
        }
    }
    after = after.scaled(picture.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    QImage mask = where.scaled(picture.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_Grayscale8);
    const QImage own = alphaOf(picture), limit = wish.limit.isNull() ? QImage() : wish.limit.convertToFormat(QImage::Format_Grayscale8).copy(area);
    const bool clear = picture.hasAlphaChannel();
    for (int y = 0; y < mask.height(); ++y) {
        uchar* m = mask.scanLine(y);
        const uchar* a = own.constScanLine(y);
        const uchar* l = limit.isNull() ? nullptr : limit.constScanLine(y);
        for (int x = 0; x < mask.width(); ++x)
            m[x] = uchar(m[x] * (clear ? a[x] : 255) / 255 * (l ? l[x] : 255) / 255);
    }
    const QRect used = boundsOf(mask, 0);
    if (used.isEmpty()) {
        *why = "The change is outside the selection. Make the selection bigger, or turn off \"Only inside the selection\".";
        return {};
    }
    return {withAlpha(after.copy(used), mask.copy(used)), used.translated(area.topLeft())};
}

QString reflectionPrompt(const QString& glass)
{
    const QString where = glass.trimmed().isEmpty() ? QString("the window glass") : glass.trimmed();
    return QString("Remove the reflections of %1 from this photo. Only the scene behind the glass remains, with its natural colors and contrast.").arg(where);
}

// ================================================================== Split into Layers
QString nameOf(const QImage& cutout, const Runner& run)
{
    if (!AiClient::hasTask(AiCatalog::kNames))
        return QString();
    QImage small = cutout;
    if (std::max(small.width(), small.height()) > 640)
        small = small.scaled(640, 640, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    const AiResult r = run(AiCatalog::kNames, small.convertToFormat(QImage::Format_RGBA8888), QImage(), {}, {});
    const QJsonObject best = r.info.value("names").toArray().at(0).toObject();
    return r.ok && best.value("score").toDouble() >= 0.24 ? best.value("name").toString() : QString();
}

QList<LayerSplit::Piece> splitLayers(const QImage& picture, const Split& s, const Runner& run, QWidget* parent, QString* why)
{
    // The model works on a small copy, so there's no use in sending more.
    QImage small = picture;
    if (std::max(small.width(), small.height()) > 2048)
        small = small.scaled(2048, 2048, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    QJsonObject params{{"layers", s.layers}, {"seed", double(s.seed)}, {"prompt", s.about}, {"quick", s.quick}};
    if (s.steps > 0)
        params["steps"] = s.steps;
    const AiResult r = run(AiCatalog::kLayers, small.convertToFormat(QImage::Format_RGBA8888), QImage(), params, {});
    if (!r.ok) {
        *why = r.error;
        return {};
    }
    const int n = r.info.value("layers").toInt();
    if (r.image.isNull() || n < 1 || r.image.height() % n) {
        *why = kNoAnswer;
        return {};
    }
    QList<QImage> layers;
    for (int i = 0; i < n; ++i)
        layers << r.image.copy(0, i * r.image.height() / n, r.image.width(), r.image.height() / n);
    // A copy of a thing that stayed in the background is taken away as the Remove tool does it. Before the layers become full-size
    // ones: that step gives everything that shows the picture's own pixels, and works out soft edges against what is behind them.
    const QImage hole = LayerSplit::leftBehind(layers);
    if (!hole.isNull()) {
        QString problem;
        const AiEdit::Patch p = AiEdit::removalPatch(layers.first(), hole, parent, &problem);
        if (problem == "Cancelled.") {
            *why = problem;
            return {};
        }
        if (!p.image.isNull()) {
            QPainter q(&layers.first());
            q.setCompositionMode(QPainter::CompositionMode_SourceAtop); // clear places stay clear
            q.drawImage(p.rect.topLeft(), p.image);
        }
    }
    LayerSplit::Options o;
    o.separate = s.separate;
    auto made = std::make_shared<QList<LayerSplit::Piece>>();
    const bool done = Background::run(parent, "Making full-size layers…", [made, picture, layers, o](const std::shared_ptr<Background::Progress>& p) {
        *made = LayerSplit::rebuild(picture, layers, o, [&](double v) {
            p->value = int(v * 100);
            return !p->stop;
        });
    });
    if (!done) {
        *why = "Cancelled.";
        return {};
    }
    if (made->size() < 2) {
        *why = "The AI found nothing to take apart in this picture. Say in a few words what it shows, or try once more: every try comes out a little different.";
        return {};
    }
    return *made;
}

// ================================================================== Harmonize

AiEdit::Patch harmonize(const Document* d, const Layer* l, const Runner& run, QString* why)
{
    const QImage alone = layerAlone(d, l);
    const QImage alpha = alphaOf(alone);
    const QRect box = boundsOf(alpha);
    if (box.isEmpty()) {
        *why = "This layer is empty.";
        return {};
    }
    QImage mask(alpha.size(), QImage::Format_Grayscale8);
    qint64 covered = 0;
    for (int y = 0; y < mask.height(); ++y) {
        std::copy_n(alpha.constScanLine(y), mask.width(), mask.scanLine(y));
        for (int x = 0; x < mask.width(); ++x)
            covered += alpha.constScanLine(y)[x] > 127;
    }
    if (covered > qint64(mask.width()) * mask.height() * 95 / 100) {
        *why = "This layer covers the whole picture. Harmonize is for something pasted on top of a picture: choose the layer with "
               "the pasted object, and cut away its background first.";
        return {};
    }
    QImage scene = d->composite8().convertToFormat(QImage::Format_ARGB32_Premultiplied);
    {
        QPainter p(&scene); // the thing as it is, also when it is hidden or see-through at the moment
        p.drawImage(0, 0, alone);
    }
    const AiResult r = run(AiCatalog::kHarmonize, scene.convertToFormat(QImage::Format_RGBA8888), mask, {}, {alone.convertToFormat(QImage::Format_RGBA8888)});
    if (!r.ok || r.image.isNull()) {
        *why = r.ok ? QString(kNoAnswer) : r.error;
        return {};
    }
    // Solid where the layer has anything: clipped to it, its own edges decide.
    QImage out = r.image.convertToFormat(QImage::Format_ARGB32);
    for (int y = 0; y < out.height(); ++y) {
        QRgb* p = reinterpret_cast<QRgb*>(out.scanLine(y));
        for (int x = 0; x < out.width(); ++x)
            p[x] = qAlpha(p[x]) ? p[x] | 0xff000000u : 0u;
    }
    return {pre(out), r.rect};
}

// ================================================================== Faces

QJsonArray Face::json() const
{
    QJsonArray a;
    for (const QPointF& p : points) {
        a.append(p.x());
        a.append(p.y());
    }
    return a;
}

QList<Face> findFaces(const QImage& picture, const Runner& run, QString* why, bool outlines)
{
    const AiResult r = run(AiCatalog::kFaces, picture.convertToFormat(QImage::Format_RGBA8888), QImage(),
                           outlines ? QJsonObject{{"mesh", true}} : QJsonObject(), {});
    if (!r.ok) {
        *why = r.error;
        return {};
    }
    QList<Face> list;
    for (const QJsonValue& v : r.info.value("faces").toArray()) {
        const QJsonObject o = v.toObject();
        const QJsonArray b = o.value("box").toArray(), p = o.value("points").toArray();
        if (b.size() != 4 || p.size() != 10)
            continue;
        Face f;
        f.box = QRectF(b[0].toDouble(), b[1].toDouble(), b[2].toDouble(), b[3].toDouble());
        for (int i = 0; i < 5; ++i)
            f.points[size_t(i)] = QPointF(p[i * 2].toDouble(), p[i * 2 + 1].toDouble());
        f.score = o.value("score").toDouble();
        const QJsonArray m = o.value("mesh").toArray();
        for (int i = 0; i + 1 < m.size(); i += 2)
            f.mesh.push_back(QPointF(m[i].toDouble(), m[i + 1].toDouble()));
        list << f;
    }
    std::sort(list.begin(), list.end(), [](const Face& a, const Face& b) { return a.box.center().x() < b.box.center().x(); });
    if (list.isEmpty())
        *why = "No face was found in this picture.";
    return list;
}

QImage smoothSkin(const QImage& pictureIn, const QList<Face>& faces, int blur, int smooth)
{
    QImage out = pictureIn.convertToFormat(QImage::Format_ARGB32);
    if (smooth <= 0)
        return out;
    for (const Face& f : faces) {
        const double fw = f.box.width();
        if (fw < 12)
            continue;
        const QPointF eyes = (f.points[0] + f.points[1]) / 2, mouth = (f.points[3] + f.points[4]) / 2;
        const double gap = std::max(4.0, std::hypot(mouth.x() - eyes.x(), mouth.y() - eyes.y()));
        // Down to the neck and shoulders; the colour test keeps clothes out.
        const QRect r = f.box.adjusted(-fw * 0.5, -f.box.height() * 0.35, fw * 0.5, f.box.height() * 0.9).toAlignedRect() & out.rect();
        const int w = r.width(), h = r.height();
        if (w < 8 || h < 8)
            continue;
        std::array<std::vector<float>, 3> px;
        for (auto& v : px)
            v.resize(size_t(w) * h);
        for (int y = 0; y < h; ++y) {
            const QRgb* s = reinterpret_cast<const QRgb*>(out.constScanLine(y + r.y())) + r.x();
            for (int x = 0; x < w; ++x) {
                const size_t i = size_t(y) * w + x;
                px[0][i] = float(qRed(s[x]));
                px[1][i] = float(qGreen(s[x]));
                px[2][i] = float(qBlue(s[x]));
            }
        }
        auto chroma = [](const std::array<std::vector<float>, 3>& from, size_t i, float* cb, float* cr) {
            const float R = from[0][i], G = from[1][i], B = from[2][i];
            *cb = -0.169f * R - 0.331f * G + 0.5f * B;
            *cr = 0.5f * R - 0.419f * G - 0.081f * B;
        };
        // This face's skin: the cheeks and the nose bridge.
        std::vector<float> cbs, crs, ys;
        const QPointF nose = f.points[2];
        for (const QPointF& at : {(f.points[0] * 0.45 + f.points[3] * 0.55), (f.points[1] * 0.45 + f.points[4] * 0.55), (eyes * 0.5 + nose * 0.5)}) {
            const int n = std::max(1, int(gap * 0.12));
            for (int dy = -n; dy <= n; ++dy)
                for (int dx = -n; dx <= n; ++dx) {
                    const int x = int(at.x()) + dx - r.x(), y = int(at.y()) + dy - r.y();
                    if (x < 0 || y < 0 || x >= w || y >= h)
                        continue;
                    const size_t i = size_t(y) * w + x;
                    float cb, cr;
                    chroma(px, i, &cb, &cr);
                    cbs.push_back(cb);
                    crs.push_back(cr);
                    ys.push_back(0.299f * px[0][i] + 0.587f * px[1][i] + 0.114f * px[2][i]);
                }
        }
        if (cbs.empty())
            continue;
        auto middle = [](std::vector<float>& v) {
            std::nth_element(v.begin(), v.begin() + long(v.size() / 2), v.end());
            return v[v.size() / 2];
        };
        const float cb0 = middle(cbs), cr0 = middle(crs), y0 = middle(ys);
        // Judged on small areas, not single pixels: a freckle or a red spot is skin too.
        std::array<std::vector<float>, 3> soft = px;
        for (auto& v : soft)
            boxMean(v, w, h, std::max(1, int(gap * 0.07)));
        std::vector<float> skin(size_t(w) * h);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const size_t i = size_t(y) * w + x;
                float cb, cr;
                chroma(soft, i, &cb, &cr);
                const float lum = 0.299f * soft[0][i] + 0.587f * soft[1][i] + 0.114f * soft[2][i];
                const float off = std::hypot(cb - cb0, cr - cr0);
                skin[i] = (1 - smoothstep(14, 28, off)) * smoothstep(y0 * 0.25f, y0 * 0.5f, lum);
            }
        boxMean(skin, w, h, std::max(1, int(gap * 0.05)));
        // Eyes with their brows, nostrils and mouth keep every detail.
        const QPointF across = (f.points[1] - f.points[0]) / std::max(1.0, std::hypot(f.points[1].x() - f.points[0].x(), f.points[1].y() - f.points[0].y()));
        const QPointF down(-across.y(), across.x());
        auto guard = [&](QPointF c, double rx, double ry) {
            for (int y = std::max(0, int(c.y() - r.y() - std::max(rx, ry) * 1.5)); y < std::min(h, int(c.y() - r.y() + std::max(rx, ry) * 1.5)); ++y)
                for (int x = std::max(0, int(c.x() - r.x() - std::max(rx, ry) * 1.5)); x < std::min(w, int(c.x() - r.x() + std::max(rx, ry) * 1.5)); ++x) {
                    const QPointF q = QPointF(x + r.x(), y + r.y()) - c;
                    const double u = QPointF::dotProduct(q, across) / rx, v = QPointF::dotProduct(q, down) / ry;
                    skin[size_t(y) * w + x] *= smoothstep(0.75f, 1.25f, float(std::hypot(u, v)));
                }
        };
        for (int e = 0; e < 2; ++e) {
            guard(f.points[size_t(e)], gap * 0.38, gap * 0.2);
            guard(f.points[size_t(e)] - down * (gap * 0.3), gap * 0.4, gap * 0.12);
        }
        guard(nose + down * (gap * 0.12), gap * 0.24, gap * 0.12);
        guard(mouth, std::max(gap * 0.3, std::hypot(f.points[4].x() - f.points[3].x(), f.points[4].y() - f.points[3].y()) * 0.62), gap * 0.26);

        // Spots and lines go (they are bigger than the texture), the finest texture stays.
        const int radius = std::max(1, int(gap * (0.03 + 0.14 * blur / 100.0)));
        const float eps = 50.f + 18.f * blur, keep = 0.55f - 0.5f * smooth / 100.f, k = std::min(1.f, smooth / 70.f);
        for (int c = 0; c < 3; ++c) {
            const std::vector<float>& in = px[size_t(c)];
            const std::vector<float> flat = guided(in, w, h, radius, eps);
            std::vector<float> fine = in;
            boxMean(fine, w, h, std::max(1, int(gap * 0.012)));
            for (int y = 0; y < h; ++y) {
                QRgb* s = reinterpret_cast<QRgb*>(out.scanLine(y + r.y())) + r.x();
                for (int x = 0; x < w; ++x) {
                    const size_t i = size_t(y) * w + x;
                    const float want = flat[i] + (in[i] - fine[i]) * keep;
                    const uchar v = toByte(in[i] + (want - in[i]) * k * skin[i]);
                    const int sh = 16 - 8 * c;
                    s[x] = (s[x] & ~(0xffu << sh)) | (QRgb(v) << sh);
                }
            }
        }
    }
    return out;
}

// ================================================================== Neural Filters

bool Neural::idle() const
{
    switch (kind) {
    case Skin: return smooth <= 0;
    case FaceChange:
        for (const auto& [n, o] : faces)
            for (const QJsonValue& v : o)
                if (std::abs(v.toDouble()) > 0.5)
                    return false;
        return true;
    case Colorize: return strength <= 0;
    case Style: return look.isNull() || strength <= 0;
    case Restore: return clearFaces <= 0 && noise <= 0 && jpeg <= 0 && !alsoColor;
    }
    return true;
}

// Colour stronger or weaker, warmer or cooler; brightness stays.
static QImage tinted(const QImage& in, int saturation, int warmth)
{
    if (!saturation && !warmth)
        return in;
    QImage out = in.convertToFormat(QImage::Format_RGB32);
    const float k = 1 + saturation / 100.f, t = warmth * 0.16f;
    for (int y = 0; y < out.height(); ++y) {
        QRgb* p = reinterpret_cast<QRgb*>(out.scanLine(y));
        for (int x = 0; x < out.width(); ++x) {
            const float r = float(qRed(p[x])), g = float(qGreen(p[x])), b = float(qBlue(p[x]));
            const float l = 0.299f * r + 0.587f * g + 0.114f * b, mid = 1 - std::abs(l / 127.5f - 1);
            const float rr = l + (r - l) * k + t * mid, bb = l + (b - l) * k - t * mid;
            const float gg = (l - 0.299f * rr - 0.114f * bb) / 0.587f;
            p[x] = qRgb(toByte(rr), toByte(gg), toByte(bb));
        }
    }
    return out;
}

// The brightness of one picture with the colours of another.
static QImage lightOf(const QImage& light, const QImage& color)
{
    QImage out = light.convertToFormat(QImage::Format_RGB32);
    const QImage c = color.convertToFormat(QImage::Format_RGB32);
    for (int y = 0; y < out.height(); ++y) {
        QRgb* p = reinterpret_cast<QRgb*>(out.scanLine(y));
        const QRgb* q = reinterpret_cast<const QRgb*>(c.constScanLine(y));
        for (int x = 0; x < out.width(); ++x) {
            const float d = 0.299f * (qRed(p[x]) - qRed(q[x])) + 0.587f * (qGreen(p[x]) - qGreen(q[x])) + 0.114f * (qBlue(p[x]) - qBlue(q[x]));
            p[x] = qRgb(toByte(qRed(q[x]) + d), toByte(qGreen(q[x]) + d), toByte(qBlue(q[x]) + d));
        }
    }
    return out;
}

QImage neural(const QImage& picture, const Neural& s, const QList<Face>& faces, const Runner& run, QString* why)
{
    const QImage own = alphaOf(picture);
    const bool clear = picture.hasAlphaChannel();
    QImage now = opaque(picture);
    auto finish = [&](const QImage& i) { return clear ? withAlpha(i, own) : pre(i); };
    // One job on `in`; a patch is drawn over it, a whole picture mixed in.
    auto step = [&](const QString& task, const QImage& in, const QJsonObject& params, double amount, const QList<QImage>& extras = {}) {
        const AiResult r = run(task, in.convertToFormat(QImage::Format_RGBA8888), QImage(), params, extras);
        if (!r.ok || r.image.isNull()) {
            *why = r.ok ? QString(kNoAnswer) : r.error;
            return false;
        }
        QPainter p(&now);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.setOpacity(std::clamp(amount, 0.0, 1.0));
        p.drawImage(r.rect.isEmpty() ? now.rect() : r.rect, r.image);
        return true;
    };
    switch (s.kind) {
    case Neural::Skin:
        if (faces.isEmpty()) {
            *why = "No face was found in this picture.";
            return QImage();
        }
        return finish(smoothSkin(now, faces, s.blur, s.smooth));
    case Neural::FaceChange: {
        const QImage in = now;
        for (const auto& [n, o] : s.faces) {
            if (n < 0 || n >= faces.size())
                continue;
            bool any = false;
            for (const QJsonValue& v : o)
                any = any || std::abs(v.toDouble()) > 0.5;
            if (!any)
                continue;
            QJsonObject params = o;
            params["points"] = faces[n].json();
            if (!step(AiCatalog::kFace, in, params, 1))
                return QImage();
        }
        return finish(now);
    }
    case Neural::Colorize: {
        const AiResult r = run(AiCatalog::kColorize, now.convertToFormat(QImage::Format_RGBA8888), QImage(), {}, {});
        if (!r.ok || r.image.isNull()) {
            *why = r.ok ? QString(kNoAnswer) : r.error;
            return QImage();
        }
        return finish(mixed(now, tinted(r.image, s.saturation, s.warmth), s.strength / 100.0));
    }
    case Neural::Style: {
        // Broad strokes: the style is painted on a smaller picture.
        const int longest = std::max(now.width(), now.height());
        const int work = std::clamp(int(std::lround(1600 * std::pow(0.2, s.strokes / 100.0))), 256, std::max(256, longest));
        const AiResult r = run(AiCatalog::kStyle, now.convertToFormat(QImage::Format_RGBA8888), QImage(), {{"strokes", work}},
                               {s.look.convertToFormat(QImage::Format_RGBA8888)});
        if (!r.ok || r.image.isNull()) {
            *why = r.ok ? QString(kNoAnswer) : r.error;
            return QImage();
        }
        QImage painted = r.image.convertToFormat(QImage::Format_RGB32).scaled(now.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        if (s.keepColors)
            painted = lightOf(painted, now);
        return finish(mixed(now, painted, s.strength / 100.0));
    }
    case Neural::Restore: {
        if (s.jpeg > 0 && !step(AiCatalog::kJpeg, now, {}, s.jpeg / 100.0))
            return QImage();
        if (s.noise > 0 && !step(AiCatalog::kDenoise, now, {}, s.noise / 100.0))
            return QImage();
        if (s.clearFaces > 0) {
            const QImage in = now;
            for (const Face& f : faces)
                if (!step(AiCatalog::kRestoreFace, in, {{"points", f.json()}}, s.clearFaces / 100.0))
                    return QImage();
        }
        if (s.alsoColor && !step(AiCatalog::kColorize, now, {}, 1))
            return QImage();
        return finish(now);
    }
    }
    return QImage();
}

// ================================================================== Rotate Object

Solid cutSquare(const QImage& alone)
{
    Solid s;
    const QImage a = alphaOf(alone);
    s.box = boundsOf(a, 24);
    if (s.box.isEmpty())
        return s;
    const double side = std::max(s.box.width(), s.box.height()) / 0.85;
    const QPointF c = QRectF(s.box).center();
    s.place = QRectF(c.x() - side / 2, c.y() - side / 2, side, side);
    const int px = int(std::clamp(side, 256.0, 1024.0));
    s.square = QImage(px, px, QImage::Format_ARGB32_Premultiplied);
    s.square.fill(Qt::transparent);
    QPainter p(&s.square);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    const double k = px / side;
    QImage part = pre(alone.copy(s.box));
    const QSize to(std::max(1, int(std::lround(part.width() * k))), std::max(1, int(std::lround(part.height() * k))));
    if (to != part.size())
        part = part.scaled(to, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    p.drawImage((px - part.width()) / 2, (px - part.height()) / 2, part);
    return s;
}

static QJsonObject turnParams(const Turn& t, int size)
{
    return {{"turn", t.turn}, {"tilt", t.tilt}, {"lean", t.lean}, {"size", size}};
}

bool prepare(Solid* s, const Runner& run, QString* why)
{
    const AiResult r = run(AiCatalog::kObject3d, s->square.convertToFormat(QImage::Format_RGBA8888), QImage(), turnParams({}, 512), {});
    if (!r.ok || r.image.isNull()) {
        *why = r.ok ? QString(kNoAnswer) : r.error;
        return false;
    }
    const QRect b = boundsOf(alphaOf(r.image), 24);
    if (b.width() < 8 || b.height() < 8) {
        *why = "The AI couldn't make out a 3D shape here. It works best with one whole object that has its background cut away.";
        return false;
    }
    const double w = r.image.width(), h = r.image.height();
    s->seen = QRectF(b.x() / w, b.y() / h, b.width() / w, b.height() / h);
    return true;
}

QImage turned(const Solid& s, const Turn& t, int size, const Runner& run, QRectF* place, QString* why)
{
    const AiResult r = run(AiCatalog::kObject3d, s.square.convertToFormat(QImage::Format_RGBA8888), QImage(), turnParams(t, size), {});
    if (!r.ok || r.image.isNull()) {
        *why = r.ok ? QString(kNoAnswer) : r.error;
        return QImage();
    }
    // The model draws things a little smaller and off centre: from the front it must sit where the thing was.
    const double k = std::sqrt((double(s.box.width()) * s.box.height()) / (s.seen.width() * s.seen.height()));
    const QPointF c = QRectF(s.box).center();
    *place = QRectF(c.x() - s.seen.center().x() * k, c.y() - s.seen.center().y() * k, k, k);
    return pre(r.image);
}

QImage redrawn(const Solid& s, const QImage& rough, int size, quint32 seed, const Runner& run, QString* why)
{
    auto onWhite = [](const QImage& i) {
        QImage o(i.size(), QImage::Format_RGB32);
        o.fill(Qt::white);
        QPainter p(&o);
        p.drawImage(0, 0, i);
        p.end();
        return o.convertToFormat(QImage::Format_RGBA8888);
    };
    const AiResult r = run(AiCatalog::kEdit, onWhite(rough), QImage(),
                           {{"prompt", "Redraw the object in image 1 as a clean sharp photo on a plain white background. Keep its exact position, size and "
                                       "viewing angle from image 1, and take its design, colors and details from image 2."},
                            {"size", size}, {"seed", double(seed)}},
                           {onWhite(s.square)});
    if (!r.ok || r.image.isNull()) {
        *why = r.ok ? QString(kNoAnswer) : r.error;
        return QImage();
    }
    return r.image.convertToFormat(QImage::Format_RGB32).scaled(rough.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
}

QImage cutLike(const QImage& clean, const QImage& rough, QWidget* parent)
{
    const QImage was = alphaOf(rough);
    QImage mask;
    QString why;
    if (AiClient::hasTask(AiCatalog::kSubject))
        mask = AiEdit::subjectMask(clean.convertToFormat(QImage::Format_ARGB32_Premultiplied), parent, &why);
    qint64 both = 0, either = 0;
    if (!mask.isNull())
        for (int y = 0; y < mask.height(); ++y)
            for (int x = 0; x < mask.width(); ++x) {
                const bool a = mask.constScanLine(y)[x] > 127, b = was.constScanLine(y)[x] > 127;
                both += a && b;
                either += a || b;
            }
    if (both < either * 0.7 || either == 0) { // found something else: keep the outline of the 3D view
        mask = QImage(was.size(), QImage::Format_Grayscale8);
        for (int y = 0; y < mask.height(); ++y)
            std::copy_n(was.constScanLine(y), mask.width(), mask.scanLine(y));
    }
    const QImage colors = Matting::decontaminate(clean.convertToFormat(QImage::Format_ARGB32_Premultiplied), mask, 1);
    return withAlpha(colors.isNull() ? clean : colors, mask);
}

} // namespace AiMake
