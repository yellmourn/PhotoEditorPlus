#include "SmartObject.h"
#include "Pdf.h"
#include <QElapsedTimer>
#include <QDateTime>
#include <functional>
#include "WarpMesh.h"

#include "Compositor.h"
#include "Document.h"
#include "Layer.h"
#include "PsdFormat.h"
#include "TextEngine.h"
#include "formats/LayeredFiles.h"
#include "formats/Jpeg2000.h"

#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QJsonDocument>
#include <QPainter>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QUuid>
#include <QRegularExpression>
#include <QLineF>

namespace {
SmartObjects::FilterRunner& runnerRef()
{
    static SmartObjects::FilterRunner r;
    return r;
}

QString tempFolder()
{
    const QString dir = QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation)).filePath("PhotoEditorPlus-smart");
    QDir().mkpath(dir);
    return dir;
}

bool isPsdData(const QByteArray& b) { return b.startsWith("8BPS"); }
} // namespace

QPolygonF SmartObjectData::currentQuad(const Layer& layer) const
{
    const QPoint d = layer.offset - renderedOffset;
    return quad.translated(d);
}

namespace SmartObjects {

namespace {
thread_local StepHook t_stepHook;
} // namespace

void setStepHook(StepHook hook) { t_stepHook = std::move(hook); }

QStringList filterBlendModes()
{
    return {"Normal", "Multiply", "Screen", "Overlay", "Darken", "Lighten", "Color Dodge", "Color Burn", "Soft Light",
            "Hard Light", "Difference", "Exclusion"};
}


void setFilterRunner(FilterRunner runner) { runnerRef() = std::move(runner); }
bool hasFilterRunner() { return bool(runnerRef()); }

QImage decode(const QByteArray& contents, const QString& fileName)
{
    if (contents.isEmpty())
        return {};
    const bool psd = isPsdData(contents);
    if (psd || LayeredFiles::handles(fileName)) {
        // These readers work on files.
        const QString path = QDir(tempFolder()).filePath(QUuid::createUuid().toString(QUuid::WithoutBraces) + "." + (psd ? "psd" : QFileInfo(fileName).suffix()));
        QFile f(path);
        if (!f.open(QIODevice::WriteOnly))
            return {};
        f.write(contents);
        f.close();
        QString err;
        std::unique_ptr<Document> doc(psd ? Psd::read(path, &err) : LayeredFiles::read(path, &err));
        QFile::remove(path);
        if (!doc)
            return {};
        return Compositor::render(*doc->root(), doc->size());
    }
    if (contents.startsWith("%PDF")) {
        const auto pdf = Pdf::open(contents, {}, nullptr);
        return pdf ? pdf->render(0, 300, Qt::transparent) : QImage();
    }
    QBuffer buf;
    buf.setData(contents);
    buf.open(QIODevice::ReadOnly);
    QImageReader reader(&buf, QFileInfo(fileName).suffix().toLatin1());
    reader.setAutoTransform(true);
    QImage img = reader.read();
    if (img.isNull() && Jpeg2000::handles(QFileInfo(fileName).suffix())) {
        const QString path = QDir(tempFolder()).filePath(QUuid::createUuid().toString(QUuid::WithoutBraces) + ".jp2");
        if (QFile f(path); f.open(QIODevice::WriteOnly) && f.write(contents) == contents.size()) {
            f.close();
            img = Jpeg2000::read(path, nullptr);
        }
        QFile::remove(path);
    }
    if (img.isNull()) {
        buf.seek(0);
        QImageReader any(&buf);
        any.setAutoTransform(true);
        img = any.read();
    }
    return img.isNull() ? img : img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
}

void renderInto(Layer* layer, const SmartObjectData& data, const QSize& docSize)
{
    if (data.source.isNull()) {
        layer->image = QImage();
        return;
    }
    const QPolygonF q = data.quad;
    QRect out = q.boundingRect().toAlignedRect().adjusted(-1, -1, 1, 1);
    const QRect limit = QRect(QPoint(0, 0), docSize).adjusted(-docSize.width() * 2, -docSize.height() * 2,
                                                              docSize.width() * 2, docSize.height() * 2);
    out = out.intersected(limit);
    if (out.isEmpty()) {
        layer->image = QImage();
        return;
    }
    QImage img(out.size(), QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    if (data.mesh.size() == 16) {
        // The warp lives in the source's own pixels; the quad places it in the document.
        const QSizeF s = data.source.size();
        const QPolygonF src({QPointF(0, 0), QPointF(s.width(), 0), QPointF(s.width(), s.height()), QPointF(0, s.height())});
        QTransform t;
        QTransform::quadToQuad(src, q, t);
        WarpMesh::Grid g;
        for (int i = 0; i < 16; ++i)
            g[size_t(i)] = t.map(data.mesh[i]);
        QRectF mb;
        for (const QPointF& p : g)
            mb = mb.isNull() ? QRectF(p, QSizeF(0.001, 0.001)) : mb.united(QRectF(p, QSizeF(0.001, 0.001)));
        out = mb.toAlignedRect().adjusted(-1, -1, 1, 1).intersected(limit);
        QPoint off;
        img = WarpMesh::render(data.source, g, out, &off);
        if (img.isNull()) {
            layer->image = QImage();
            return;
        }
        out = QRect(off, img.size());
    } else {
        QPainter p(&img);
        const QSizeF s = data.source.size();
        const QPolygonF src({QPointF(0, 0), QPointF(s.width(), 0), QPointF(s.width(), s.height()), QPointF(0, s.height())});
        QTransform t;
        if (QTransform::quadToQuad(src, q.translated(-out.topLeft()), t)) {
            p.setRenderHint(QPainter::SmoothPixmapTransform);
            p.setRenderHint(QPainter::Antialiasing);
            p.setTransform(t);
            p.drawImage(QPointF(0, 0), data.source);
        }
    }
    if (data.filtersEnabled && runnerRef() && !data.filters.isEmpty()) {
        // Filters see the whole canvas area (plus the object) so blurs can spread.
        const QRect area = out.united(QRect(QPoint(0, 0), docSize)).intersected(limit);
        QImage work(area.size(), QImage::Format_ARGB32_Premultiplied);
        work.fill(Qt::transparent);
        {
            QPainter p(&work);
            p.drawImage(out.topLeft() - area.topLeft(), img);
        }
        const QImage before = work;
        for (int fi = 0; fi < data.filters.size(); ++fi) {
            const QJsonObject f = data.filters.at(fi).toObject();
            if (!f.value("enabled").toBool(true))
                continue;
            QElapsedTimer timer;
            timer.start();
            QImage prev = work;
            runnerRef()(work, area.topLeft(), f);
            const double opacity = f.value("opacity").toDouble(100) / 100.0;
            const int mode = std::max(0, int(filterBlendModes().indexOf(f.value("blend").toString("Normal"))));
            if (opacity < 0.999 || mode > 0) {
                // Filter blending options: mix the filtered picture onto the one before it.
                static const QPainter::CompositionMode modes[] = {
                    QPainter::CompositionMode_SourceOver, QPainter::CompositionMode_Multiply, QPainter::CompositionMode_Screen,
                    QPainter::CompositionMode_Overlay, QPainter::CompositionMode_Darken, QPainter::CompositionMode_Lighten,
                    QPainter::CompositionMode_ColorDodge, QPainter::CompositionMode_ColorBurn, QPainter::CompositionMode_SoftLight,
                    QPainter::CompositionMode_HardLight, QPainter::CompositionMode_Difference, QPainter::CompositionMode_Exclusion};
                QPainter p(&prev);
                p.setCompositionMode(modes[std::min(mode, 11)]);
                p.setOpacity(opacity);
                p.drawImage(0, 0, work);
                p.end();
                work = prev;
            }
            if (t_stepHook)
                t_stepHook(fi, work, timer.elapsed());
        }
        if (!data.filterMask.isNull()) {
            // Mix the filtered result with the unfiltered one through the filter mask.
            for (int y = 0; y < work.height(); ++y) {
                const int dy = y + area.top();
                QRgb* w = reinterpret_cast<QRgb*>(work.scanLine(y));
                const QRgb* b = reinterpret_cast<const QRgb*>(before.constScanLine(y));
                for (int x = 0; x < work.width(); ++x) {
                    const int dx = x + area.left();
                    int m = 255;
                    if (dx >= 0 && dy >= 0 && dx < data.filterMask.width() && dy < data.filterMask.height())
                        m = data.filterMask.constScanLine(dy)[dx];
                    if (m == 255)
                        continue;
                    const int im = 255 - m;
                    w[x] = qRgba((qRed(w[x]) * m + qRed(b[x]) * im) / 255, (qGreen(w[x]) * m + qGreen(b[x]) * im) / 255,
                                 (qBlue(w[x]) * m + qBlue(b[x]) * im) / 255, (qAlpha(w[x]) * m + qAlpha(b[x]) * im) / 255);
                }
            }
        }
        // Trim to what is visible.
        QRect used;
        for (int y = 0; y < work.height(); ++y) {
            const QRgb* w = reinterpret_cast<const QRgb*>(work.constScanLine(y));
            for (int x = 0; x < work.width(); ++x)
                if (qAlpha(w[x])) {
                    used |= QRect(x, y, 1, 1);
                    break;
                }
            for (int x = work.width() - 1; x >= 0; --x)
                if (qAlpha(w[x])) {
                    used |= QRect(x, y, 1, 1);
                    break;
                }
        }
        if (used.isEmpty()) {
            layer->image = QImage();
            layer->offset = area.topLeft();
        } else {
            layer->image = work.copy(used);
            layer->offset = area.topLeft() + used.topLeft();
        }
    } else {
        layer->image = img;
        layer->offset = out.topLeft();
    }
}

void apply(Layer* layer, const std::shared_ptr<SmartObjectData>& d, const QSize& docSize)
{
    renderInto(layer, *d, docSize);
    d->renderedOffset = layer->offset;
    layer->smart = d;
}

void refresh(Layer* layer, const QSize& docSize)
{
    if (!layer->smart)
        return;
    auto d = std::make_shared<SmartObjectData>(*layer->smart);
    d->quad = layer->smart->currentQuad(*layer);
    apply(layer, d, docSize);
}

std::shared_ptr<SmartObjectData> fromLayerContents(Document* doc, Layer* layer, QString* why)
{
    const QRect b = layer->bounds();
    if (b.isEmpty()) {
        if (why)
            *why = "This layer is empty.";
        return nullptr;
    }
    Document inner(b.size());
    LayerPtr copy = layer->clone();
    copy->offset -= b.topLeft();
    copy->mask = LayerMask();
    copy->style.reset();
    copy->opacity = 255;
    copy->fillOpacity = 255;
    copy->blend = BlendMode::Normal;
    copy->clipped = false;
    copy->isBackground = false;
    if (copy->text) {
        TextData t = *copy->text;
        t.transform = t.transform * QTransform::fromTranslate(-b.left(), -b.top());
        t.rasterOffset -= b.topLeft();
        copy->text = std::make_shared<TextData>(t);
    }
    std::function<void(Layer*)> shift = [&](Layer* g) {
        for (auto& c : g->children) {
            c->offset -= b.topLeft();
            if (!c->mask.isNull())
                c->mask.offset -= b.topLeft();
            shift(c.get());
        }
    };
    shift(copy.get());
    inner.root()->addChild(copy);
    inner.setDpi(doc->dpi());
    const QString path = QDir(tempFolder()).filePath(QUuid::createUuid().toString(QUuid::WithoutBraces) + ".psd");
    QString err;
    if (!Psd::write(inner, path, &err)) {
        if (why)
            *why = err;
        return nullptr;
    }
    QFile f(path);
    f.open(QIODevice::ReadOnly);
    auto d = std::make_shared<SmartObjectData>();
    d->contents = f.readAll();
    f.close();
    QFile::remove(path);
    d->uid = QUuid::createUuid().toString(QUuid::WithoutBraces);
    d->fileName = layer->name + ".psb";
    d->source = Compositor::render(*inner.root(), inner.size());
    d->quad = QPolygonF({QPointF(b.topLeft()), QPointF(b.right() + 1, b.top()), QPointF(b.right() + 1, b.bottom() + 1),
                         QPointF(b.left(), b.bottom() + 1)});
    d->renderedOffset = b.topLeft();
    return d;
}

bool convert(Document* doc, Layer* layer, QString* why)
{
    if (!layer || layer->isSpecial()) {
        if (why)
            *why = "Select a pixel, type or group layer to convert.";
        return false;
    }
    if (layer->smart) {
        if (why)
            *why = "This layer is already a smart object.";
        return false;
    }
    if (layer->isGroup) {
        // Groups: flatten the look of the group into the contents.
        QRect b = layer->contentBounds();
        if (b.isEmpty()) {
            if (why)
                *why = "This group is empty.";
            return false;
        }
    }
    std::shared_ptr<SmartObjectData> d;
    if (layer->isGroup) {
        const QRect b = layer->contentBounds();
        Document inner(b.size());
        LayerPtr copy = layer->clone();
        std::function<void(Layer*)> shift = [&](Layer* g) {
            for (auto& c : g->children) {
                c->offset -= b.topLeft();
                if (!c->mask.isNull())
                    c->mask.offset -= b.topLeft();
                if (c->text) {
                    TextData t = *c->text;
                    t.transform = t.transform * QTransform::fromTranslate(-b.left(), -b.top());
                    t.rasterOffset -= b.topLeft();
                    c->text = std::make_shared<TextData>(t);
                }
                shift(c.get());
            }
        };
        shift(copy.get());
        copy->mask = LayerMask();
        copy->style.reset();
        copy->opacity = 255;
        copy->blend = BlendMode::PassThrough;
        inner.root()->addChild(copy);
        const QString path = QDir(tempFolder()).filePath(QUuid::createUuid().toString(QUuid::WithoutBraces) + ".psd");
        QString err;
        if (!Psd::write(inner, path, &err)) {
            if (why)
                *why = err;
            return false;
        }
        QFile f(path);
        f.open(QIODevice::ReadOnly);
        d = std::make_shared<SmartObjectData>();
        d->contents = f.readAll();
        f.close();
        QFile::remove(path);
        d->uid = QUuid::createUuid().toString(QUuid::WithoutBraces);
        d->fileName = layer->name + ".psb";
        d->source = Compositor::render(*inner.root(), inner.size());
        d->quad = QPolygonF({QPointF(b.topLeft()), QPointF(b.right() + 1, b.top()), QPointF(b.right() + 1, b.bottom() + 1),
                             QPointF(b.left(), b.bottom() + 1)});
        d->renderedOffset = b.topLeft();
        layer->isGroup = false;
        layer->children.clear();
        if (layer->blend == BlendMode::PassThrough)
            layer->blend = BlendMode::Normal;
    } else {
        d = fromLayerContents(doc, layer, why);
        if (!d)
            return false;
    }
    layer->text.reset();
    layer->isBackground = false;
    apply(layer, d, doc->size());
    return true;
}

bool placeFile(Document* doc, const QString& path, QString* why, bool linked)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (why)
            *why = f.errorString();
        return false;
    }
    auto d = std::make_shared<SmartObjectData>();
    d->contents = f.readAll();
    d->fileName = QFileInfo(path).fileName();
    d->uid = QUuid::createUuid().toString(QUuid::WithoutBraces);
    d->source = decode(d->contents, d->fileName);
    if (d->source.isNull()) {
        if (why)
            *why = "The file could not be read as an image.";
        return false;
    }
    if (linked) {
        d->linkedPath = QFileInfo(path).absoluteFilePath();
        d->linkedTime = QFileInfo(path).lastModified().toMSecsSinceEpoch();
    }
    // Fit inside the canvas (like the familiar editor's default), centred.
    QSizeF s = d->source.size();
    if (s.width() > doc->width() || s.height() > doc->height())
        s.scale(doc->size(), Qt::KeepAspectRatio);
    const QPointF tl((doc->width() - s.width()) / 2.0, (doc->height() - s.height()) / 2.0);
    d->quad = QPolygonF({tl, tl + QPointF(s.width(), 0), tl + QPointF(s.width(), s.height()), tl + QPointF(0, s.height())});
    auto layer = Layer::createPixelLayer(doc->nextLayerName(QFileInfo(path).completeBaseName()), QImage());
    layer->name = QFileInfo(path).completeBaseName();
    apply(layer.get(), d, doc->size());
    doc->insertLayer(layer);
    doc->commit(linked ? "Place Linked" : "Place Embedded");
    return true;
}

int linkStatus(const SmartObjectData& d)
{
    if (d.linkedPath.isEmpty())
        return -1;
    const QFileInfo fi(d.linkedPath);
    if (!fi.exists())
        return 2;
    return fi.lastModified().toMSecsSinceEpoch() != d.linkedTime ? 1 : 0;
}

static bool reloadLinked(Document* doc, Layer* o)
{
    QFile f(o->smart->linkedPath);
    if (!f.open(QIODevice::ReadOnly))
        return false;
    const qint64 t = QFileInfo(o->smart->linkedPath).lastModified().toMSecsSinceEpoch();
    auto nd = withContents(*o->smart, f.readAll(), QFileInfo(o->smart->linkedPath).fileName(), false);
    if (!nd) {
        // Unreadable right now (maybe still being written): try again next time it changes.
        return false;
    }
    nd->linkedTime = t;
    nd->quad.translate(o->offset - o->smart->renderedOffset); // keep moves made since the last render
    apply(o, nd, doc->size());
    return true;
}

int updateLinked(Document* doc, bool all, Layer* only)
{
    int n = 0;
    std::function<void(Layer*)> walk = [&](Layer* l) {
        for (const LayerPtr& c : l->children) {
            Layer* o = c.get();
            if (o->smart && (!only || o == only) && !o->smart->linkedPath.isEmpty()) {
                const int st = linkStatus(*o->smart);
                if ((st == 1 || (all && st == 0)) && reloadLinked(doc, o))
                    ++n;
            }
            walk(o);
        }
    };
    walk(doc->root());
    if (n)
        doc->refresh(QRect(QPoint(0, 0), doc->size()));
    return n;
}

bool relink(Document* doc, Layer* layer, const QString& path, QString* why)
{
    if (!layer || !layer->smart)
        return false;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (why)
            *why = f.errorString();
        return false;
    }
    const QByteArray bytes = f.readAll();
    const QString uid = layer->smart->uid;
    const QString abs = QFileInfo(path).absoluteFilePath();
    const qint64 t = QFileInfo(path).lastModified().toMSecsSinceEpoch();
    bool ok = false;
    std::function<void(Layer*)> walk = [&](Layer* l) {
        for (const LayerPtr& c : l->children) {
            Layer* o = c.get();
            if (o->smart && o->smart->uid == uid) {
                auto nd = withContents(*o->smart, bytes, QFileInfo(path).fileName(), false);
                if (nd) {
                    nd->linkedPath = abs;
                    nd->linkedTime = t;
                    nd->quad.translate(o->offset - o->smart->renderedOffset);
                    apply(o, nd, doc->size());
                    ok = true;
                }
            }
            walk(o);
        }
    };
    walk(doc->root());
    if (!ok && why)
        *why = "The file could not be read as an image.";
    if (ok)
        doc->refresh(QRect(QPoint(0, 0), doc->size()));
    return ok;
}

QString writeContentsFile(const SmartObjectData& data)
{
    QString base = QFileInfo(data.fileName).completeBaseName();
    if (base.isEmpty())
        base = "Contents";
    base.replace(QRegularExpression("[\\\\/:*?\"<>|]"), "_");
    QString suffix = isPsdData(data.contents) ? "psd" : QFileInfo(data.fileName).suffix().toLower();
    if (suffix.isEmpty())
        suffix = "png";
    const QString dir = QDir(tempFolder()).filePath(data.uid.left(8));
    QDir().mkpath(dir);
    const QString path = QDir(dir).filePath(base + "." + suffix);
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly))
        return {};
    f.write(data.contents);
    return path;
}

std::shared_ptr<SmartObjectData> withContents(const SmartObjectData& old, const QByteArray& bytes, const QString& fileName,
                                              bool keepSize)
{
    auto d = std::make_shared<SmartObjectData>(old);
    d->contents = bytes;
    if (!fileName.isEmpty())
        d->fileName = fileName;
    const QImage img = decode(bytes, d->fileName);
    if (img.isNull())
        return nullptr;
    if (!keepSize && img.size() != old.source.size() && !old.source.isNull()) {
        // Edited contents changed size: keep the scale and the centre.
        const double sx = QLineF(old.quad[0], old.quad[1]).length() / old.source.width();
        const double sy = QLineF(old.quad[0], old.quad[3]).length() / old.source.height();
        const QPointF c = (old.quad[0] + old.quad[1] + old.quad[2] + old.quad[3]) / 4.0;
        const QPointF ux = (old.quad[1] - old.quad[0]) / QLineF(old.quad[0], old.quad[1]).length();
        const QPointF uy = (old.quad[3] - old.quad[0]) / QLineF(old.quad[0], old.quad[3]).length();
        const QPointF hx = ux * (img.width() * sx / 2), hy = uy * (img.height() * sy / 2);
        d->quad = QPolygonF({c - hx - hy, c + hx - hy, c + hx + hy, c - hx + hy});
    }
    if (d->mesh.size() == 16 && !old.source.isNull() && img.size() != old.source.size()) {
        // Keep the warp's shape on the new contents.
        const double kx = double(img.width()) / old.source.width(), ky = double(img.height()) / old.source.height();
        for (QPointF& p : d->mesh)
            p = QPointF(p.x() * kx, p.y() * ky);
    }
    d->source = img;
    return d;
}

QJsonObject toJson(const SmartObjectData& d, bool withData)
{
    QJsonObject o;
    o["uid"] = d.uid;
    o["file"] = d.fileName;
    QJsonArray q;
    for (const QPointF& p : d.quad) {
        q.append(p.x());
        q.append(p.y());
    }
    o["quad"] = q;
    if (d.mesh.size() == 16) {
        QJsonArray m;
        for (const QPointF& p : d.mesh) {
            m.append(p.x());
            m.append(p.y());
        }
        o["mesh"] = m;
    }
    o["rx"] = d.renderedOffset.x();
    o["ry"] = d.renderedOffset.y();
    o["filters"] = d.filters;
    o["filtersEnabled"] = d.filtersEnabled;
    if (!d.linkedPath.isEmpty()) {
        o["linked"] = d.linkedPath;
        o["linkedTime"] = QString::number(d.linkedTime);
    }
    if (withData)
        o["data"] = QString::fromLatin1(d.contents.toBase64());
    if (!d.filterMask.isNull()) {
        QByteArray png;
        QBuffer b(&png);
        b.open(QIODevice::WriteOnly);
        d.filterMask.save(&b, "PNG");
        o["filterMask"] = QString::fromLatin1(png.toBase64());
    }
    return o;
}

std::shared_ptr<SmartObjectData> fromJson(const QJsonObject& o)
{
    auto d = std::make_shared<SmartObjectData>();
    d->uid = o.value("uid").toString();
    d->fileName = o.value("file").toString();
    const QJsonArray q = o.value("quad").toArray();
    for (int i = 0; i + 1 < q.size(); i += 2)
        d->quad << QPointF(q[i].toDouble(), q[i + 1].toDouble());
    const QJsonArray m = o.value("mesh").toArray();
    for (int i = 0; i + 1 < m.size(); i += 2)
        d->mesh << QPointF(m[i].toDouble(), m[i + 1].toDouble());
    if (d->mesh.size() != 16)
        d->mesh.clear();
    d->renderedOffset = QPoint(o.value("rx").toInt(), o.value("ry").toInt());
    d->filters = o.value("filters").toArray();
    d->filtersEnabled = o.value("filtersEnabled").toBool(true);
    d->linkedPath = o.value("linked").toString();
    d->linkedTime = o.value("linkedTime").toString().toLongLong();
    d->contents = QByteArray::fromBase64(o.value("data").toString().toLatin1());
    if (o.contains("filterMask"))
        d->filterMask = QImage::fromData(QByteArray::fromBase64(o.value("filterMask").toString().toLatin1()), "PNG")
                            .convertToFormat(QImage::Format_Grayscale8);
    if (d->quad.size() != 4)
        return nullptr;
    d->source = decode(d->contents, d->fileName);
    return d;
}

} // namespace SmartObjects
