#include "AiEdit.h"

#include "AiCatalog.h"
#include "AiClient.h"
#include "ContentAware.h"
#include "Document.h"
#include "Layer.h"
#include "Matting.h"
#include "tools/Tool.h"

#include <QApplication>
#include <QJsonArray>
#include <QMessageBox>
#include <QPainter>
#include <QProgressDialog>
#include <QRegularExpression>

#include <algorithm>
#include <cmath>

namespace AiEdit {

namespace {

QRect bounds(const QImage& gray)
{
    int l = gray.width(), t = gray.height(), r = -1, b = -1;
    for (int y = 0; y < gray.height(); ++y) {
        const uchar* row = gray.constScanLine(y);
        for (int x = 0; x < gray.width(); ++x)
            if (row[x] > 8) {
                l = std::min(l, x);
                r = std::max(r, x);
                t = std::min(t, y);
                b = std::max(b, y);
            }
    }
    return r < 0 ? QRect() : QRect(QPoint(l, t), QPoint(r, b));
}

QImage placed(const QImage& part, const QRect& rect, const QSize& size)
{
    QImage full(size, QImage::Format_Grayscale8);
    full.fill(0);
    QPainter p(&full);
    p.drawImage(rect.isEmpty() ? QPoint() : rect.topLeft(), part.convertToFormat(QImage::Format_Grayscale8));
    return full;
}

} // namespace

QImage subjectMask(Document* d, QWidget* parent, QString* why) { return subjectMask(d->composite8(), parent, why); }

QImage denoise(const QImage& picture, QWidget* parent, QString* why)
{
    if (!AiClient::hasTask(AiCatalog::kDenoise)) {
        *why = "AI noise removal needs the offline AI add-on (Preferences > Local Models).";
        return QImage();
    }
    const QImage p8 = picture.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const AiResult r = AiClient::runWithProgress(parent, "Removing noise", AiCatalog::kDenoise, p8);
    if (!r.ok) {
        *why = r.error;
        return QImage();
    }
    const QImage clean = r.image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    if (clean.size() != picture.size()) {
        *why = "The AI returned a picture of another size.";
        return QImage();
    }
    if (picture.depth() != 64)
        return clean.convertToFormat(picture.format());
    // The AI works on 8 bits; what it changed is applied to the 16-bit picture.
    QImage out = picture.convertToFormat(QImage::Format_RGBA64_Premultiplied);
    for (int y = 0; y < out.height(); ++y) {
        QRgba64* o = reinterpret_cast<QRgba64*>(out.scanLine(y));
        const QRgb* a = reinterpret_cast<const QRgb*>(p8.constScanLine(y));
        const QRgb* b = reinterpret_cast<const QRgb*>(clean.constScanLine(y));
        for (int x = 0; x < out.width(); ++x) {
            const int al = o[x].alpha();
            auto c = [al](int v, int from, int to) { return quint16(std::clamp(v + (to - from) * 257, 0, al)); };
            o[x] = qRgba64(c(o[x].red(), qRed(a[x]), qRed(b[x])), c(o[x].green(), qGreen(a[x]), qGreen(b[x])), c(o[x].blue(), qBlue(a[x]), qBlue(b[x])),
                           quint16(al));
        }
    }
    return out.convertToFormat(picture.format());
}

QImage subjectMask(const QImage& picture, QWidget* parent, QString* why)
{
    if (!AiClient::hasTask(AiCatalog::kSubject)) {
        *why = "Select Subject needs the offline AI add-on (Preferences > Local Models).";
        return QImage();
    }
    const AiResult r = AiClient::runWithProgress(parent, "Select Subject", AiCatalog::kSubject, picture);
    if (!r.ok) {
        *why = r.error;
        return QImage();
    }
    return placed(r.image, r.rect, picture.size());
}

QImage classicObjectMask(const QImage& src, const QRect& boxIn)
{
    const QRect box = boxIn & src.rect();
    QImage out(src.size(), QImage::Format_Grayscale8);
    out.fill(0);
    if (box.width() < 3 || box.height() < 3)
        return out;
    const QImage img = src.convertToFormat(QImage::Format_RGB888);
    // Background colours: a few clusters from the box edge. Foreground: from the middle half.
    auto clusters = [&](const QList<QPoint>& pts, int k) {
        std::vector<std::array<float, 3>> c;
        for (int i = 0; i < k && !pts.isEmpty(); ++i) {
            const QPoint p = pts[int((i + 0.5) * pts.size() / k)];
            const uchar* s = img.constScanLine(p.y()) + p.x() * 3;
            c.push_back({float(s[0]), float(s[1]), float(s[2])});
        }
        for (int it = 0; it < 6; ++it) {
            std::vector<std::array<double, 4>> sum(c.size(), {0, 0, 0, 0});
            for (const QPoint& p : pts) {
                const uchar* s = img.constScanLine(p.y()) + p.x() * 3;
                size_t best = 0;
                float bd = 1e30f;
                for (size_t j = 0; j < c.size(); ++j) {
                    const float dd = (s[0] - c[j][0]) * (s[0] - c[j][0]) + (s[1] - c[j][1]) * (s[1] - c[j][1]) + (s[2] - c[j][2]) * (s[2] - c[j][2]);
                    if (dd < bd)
                        bd = dd, best = j;
                }
                sum[best][0] += s[0], sum[best][1] += s[1], sum[best][2] += s[2], sum[best][3] += 1;
            }
            for (size_t j = 0; j < c.size(); ++j)
                if (sum[j][3] > 0)
                    c[j] = {float(sum[j][0] / sum[j][3]), float(sum[j][1] / sum[j][3]), float(sum[j][2] / sum[j][3])};
        }
        return c;
    };
    QList<QPoint> edge, middle;
    const int stepE = std::max(1, (box.width() + box.height()) / 400);
    for (int x = box.left(); x <= box.right(); x += stepE)
        edge << QPoint(x, box.top()) << QPoint(x, box.bottom());
    for (int y = box.top(); y <= box.bottom(); y += stepE)
        edge << QPoint(box.left(), y) << QPoint(box.right(), y);
    const QRect mid = box.adjusted(box.width() / 4, box.height() / 4, -box.width() / 4, -box.height() / 4);
    const int stepM = std::max(1, int(std::sqrt(double(mid.width()) * mid.height() / 4000.0)));
    for (int y = mid.top(); y <= mid.bottom(); y += stepM)
        for (int x = mid.left(); x <= mid.right(); x += stepM)
            middle << QPoint(x, y);
    const auto bg = clusters(edge, 5), fg = clusters(middle, 5);
    auto nearest = [](const uchar* s, const std::vector<std::array<float, 3>>& c) {
        float bd = 1e30f;
        for (const auto& m : c)
            bd = std::min(bd, (s[0] - m[0]) * (s[0] - m[0]) + (s[1] - m[1]) * (s[1] - m[1]) + (s[2] - m[2]) * (s[2] - m[2]));
        return bd;
    };
    QImage m(box.size(), QImage::Format_Grayscale8);
    for (int y = 0; y < box.height(); ++y) {
        const uchar* s = img.constScanLine(box.top() + y) + box.left() * 3;
        uchar* d = m.scanLine(y);
        for (int x = 0; x < box.width(); ++x)
            d[x] = nearest(s + x * 3, fg) < nearest(s + x * 3, bg) ? 255 : 0;
    }
    // Keep what touches the middle (flood from the centre area), drop specks.
    QImage keep(m.size(), QImage::Format_Grayscale8);
    keep.fill(0);
    QList<QPoint> stack;
    for (int y = mid.top() - box.top(); y <= mid.bottom() - box.top(); y += std::max(1, stepM))
        for (int x = mid.left() - box.left(); x <= mid.right() - box.left(); x += std::max(1, stepM))
            if (m.constScanLine(y)[x])
                stack << QPoint(x, y);
    while (!stack.isEmpty()) {
        const QPoint p = stack.takeLast();
        if (p.x() < 0 || p.y() < 0 || p.x() >= m.width() || p.y() >= m.height())
            continue;
        uchar& k = keep.scanLine(p.y())[p.x()];
        if (k || !m.constScanLine(p.y())[p.x()])
            continue;
        k = 255;
        stack << QPoint(p.x() + 1, p.y()) << QPoint(p.x() - 1, p.y()) << QPoint(p.x(), p.y() + 1) << QPoint(p.x(), p.y() - 1);
    }
    QPainter p(&out);
    p.drawImage(box.topLeft(), ToolUtil::featherMask(keep, 1));
    return out;
}

QImage objectMask(Document* d, const QRect& box, const QList<QPointF>& points, const QList<int>& labels, QWidget* parent,
                  QString* why, bool* usedAi)
{
    const QImage comp = d->composite8();
    if (usedAi)
        *usedAi = false;
    if (AiClient::hasTask(AiCatalog::kObject)) {
        QJsonObject params;
        if (!box.isEmpty())
            params["box"] = QJsonArray{box.x(), box.y(), box.width(), box.height()};
        QJsonArray pts;
        for (int i = 0; i < points.size(); ++i)
            pts.append(QJsonArray{points[i].x(), points[i].y(), labels.value(i, 1)});
        if (!pts.isEmpty())
            params["points"] = pts;
        const AiResult r = AiClient::runWithProgress(parent, "Object Selection", AiCatalog::kObject, comp, QImage(), params);
        if (r.ok) {
            if (usedAi)
                *usedAi = true;
            return placed(r.image, r.rect, d->size());
        }
        if (r.error == "Cancelled.") {
            *why = r.error;
            return QImage();
        }
        // Fall through to the classic way, but say why the AI didn't do it.
        *why = r.error;
    }
    if (box.isEmpty()) {
        if (why->isEmpty())
            *why = "Drag a box around the object.";
        return QImage();
    }
    return classicObjectMask(comp, box);
}

Patch removalPatch(const QImage& comp, const QImage& hole, QWidget* parent, QString* why, bool* usedAi)
{
    if (usedAi)
        *usedAi = false;
    const QRect hb = bounds(hole);
    if (hb.isEmpty()) {
        *why = "Paint over (or select) what you want to remove first.";
        return {};
    }
    if (AiClient::hasTask(AiCatalog::kInpaint)) {
        const AiResult r = AiClient::runWithProgress(parent, "Remove", AiCatalog::kInpaint, comp, hole, {});
        if (r.ok) {
            if (usedAi)
                *usedAi = true;
            return {r.image.convertToFormat(QImage::Format_ARGB32_Premultiplied), r.rect};
        }
        if (r.error == "Cancelled.") {
            *why = r.error;
            return {};
        }
    }
    // Classic: Content-Aware fill around the hole.
    const QRect area = hb.adjusted(-hb.width() - 32, -hb.height() - 32, hb.width() + 32, hb.height() + 32) & comp.rect();
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const QImage filled = ContentAware::fill(comp.copy(area).convertToFormat(QImage::Format_ARGB32_Premultiplied),
                                             hole.copy(area), QImage());
    QApplication::restoreOverrideCursor();
    if (filled.isNull()) {
        *why = "There isn't enough of the picture around it to fill from.";
        return {};
    }
    // Keep only the filled part (slightly feathered).
    const QImage soft = ToolUtil::featherMask(hole.copy(area), 2);
    QImage patch(area.size(), QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < patch.height(); ++y) {
        const QRgb* s = reinterpret_cast<const QRgb*>(filled.constScanLine(y));
        const uchar* a = soft.constScanLine(y);
        const uchar* h = hole.constScanLine(area.top() + y) + area.left();
        QRgb* o = reinterpret_cast<QRgb*>(patch.scanLine(y));
        for (int x = 0; x < patch.width(); ++x) {
            const int k = std::max<int>(a[x], h[x]);
            const QRgb c = s[x];
            o[x] = qRgba(qRed(c) * k / 255, qGreen(c) * k / 255, qBlue(c) * k / 255, qAlpha(c) * k / 255);
        }
    }
    return {patch, area};
}

// Into a "Remove" layer: the active one if it is one, otherwise a new one above it.
static void placePatch(Document* d, const Patch& patch)
{
    const QRect& rect = patch.rect;
    Layer* active = d->activeLayer();
    const bool reuse = active && !active->isGroup && !active->isLocked(Layer::LockPixels) && active->name.startsWith("Remove") && !active->text && !active->adjustment &&
                       !active->smart && !active->shape && !active->fill;
    if (!reuse) {
        d->insertLayer(Layer::createPixelLayer(d->nextLayerName("Remove"), patch.image, rect.topLeft()));
        return;
    }
    const QRect old(active->offset, active->image.size());
    const QRect all = old.isEmpty() ? rect : (old | rect);
    QImage merged(all.size(), QImage::Format_ARGB32_Premultiplied);
    merged.fill(Qt::transparent);
    QPainter p(&merged);
    if (!active->image.isNull())
        p.drawImage(old.topLeft() - all.topLeft(), active->image);
    p.drawImage(rect.topLeft() - all.topLeft(), patch.image);
    p.end();
    active->image = merged;
    active->offset = all.topLeft();
    d->refresh(all);
}

bool removeArea(Document* d, const QImage& holeIn, QWidget* parent, QString* why, bool* usedAi)
{
    const Patch patch = removalPatch(d->composite8(), holeIn.convertToFormat(QImage::Format_Grayscale8), parent, why, usedAi);
    if (patch.image.isNull())
        return false;
    placePatch(d, patch);
    d->commit("Remove");
    return true;
}

bool removeAreas(Document* d, const QList<QImage>& holes, const QString& step, QWidget* parent, QString* why)
{
    // Work on a copy of the picture first, so Cancel leaves the document as it was. Each thing sees the
    // picture without the ones before it.
    QImage pic = d->composite8().convertToFormat(QImage::Format_ARGB32_Premultiplied);
    QList<Patch> patches;
    QProgressDialog wait(QString(), "Cancel", 0, int(holes.size()), parent);
    wait.setWindowTitle(step);
    wait.setWindowModality(Qt::WindowModal);
    wait.setMinimumDuration(0);
    for (int i = 0; i < holes.size(); ++i) {
        wait.setLabelText(QString("Removing %1 of %2…").arg(i + 1).arg(holes.size()));
        wait.setValue(i);
        QApplication::processEvents();
        if (wait.wasCanceled()) {
            *why = "Cancelled.";
            return false;
        }
        if (bounds(holes[i]).isEmpty())
            continue;
        const Patch p = removalPatch(pic, holes[i], parent, why);
        if (p.image.isNull()) {
            if (*why == "Cancelled.")
                return false;
            continue;
        }
        QPainter q(&pic);
        q.drawImage(p.rect.topLeft(), p.image);
        q.end();
        patches << p;
    }
    wait.setValue(int(holes.size()));
    if (patches.isEmpty()) {
        if (why->isEmpty())
            *why = "There was nothing to remove.";
        return false;
    }
    for (const Patch& p : std::as_const(patches))
        placePatch(d, p);
    d->commit(step);
    return true;
}

QImage Scene::mask(const QList<int>& ids, const QImage& picture) const
{
    std::array<uchar, 256> on{};
    for (int id : ids)
        if (id > 0 && id < 256)
            on[size_t(id)] = 255;
    QImage small(map.size(), QImage::Format_Grayscale8);
    for (int y = 0; y < map.height(); ++y) {
        const uchar* s = map.constScanLine(y);
        uchar* o = small.scanLine(y);
        for (int x = 0; x < map.width(); ++x)
            o[x] = on[s[x]];
    }
    const QImage full = small.size() == size ? small : small.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_Grayscale8);
    if (picture.isNull())
        return full;
    return Matting::snapToPicture(picture, full, std::max(6.0, std::max(size.width(), size.height()) / 120.0));
}

bool sceneThings(const QImage& picture, const QString& title, QWidget* parent, Scene* out, QString* why)
{
    if (!AiClient::hasTask(AiCatalog::kScene)) {
        *why = title + " needs the \"Photo helpers\" part of the offline AI add-on (Preferences > Local Models).";
        return false;
    }
    const AiResult r = AiClient::runWithProgress(parent, title, AiCatalog::kScene, picture);
    if (!r.ok) {
        *why = r.error;
        return false;
    }
    out->map = r.image.convertToFormat(QImage::Format_Grayscale8);
    out->size = picture.size();
    out->things.clear();
    const QJsonArray segs = r.info.value("segments").toArray();
    for (const QJsonValue& v : segs) {
        const QJsonObject o = v.toObject();
        const QJsonArray b = o.value("box").toArray();
        Thing t;
        t.id = o.value("id").toInt();
        t.name = o.value("name").toString();
        t.thing = o.value("thing").toBool();
        t.sky = o.value("sky").toBool();
        t.score = o.value("score").toDouble();
        t.area = o.value("area").toDouble();
        if (b.size() == 4)
            t.box = QRectF(b[0].toDouble(), b[1].toDouble(), b[2].toDouble(), b[3].toDouble()).toAlignedRect() & picture.rect();
        out->things << t;
    }
    return true;
}

QStringList phrases(const QString& typed)
{
    static const QStringList colors{"black", "white", "gray", "grey", "red", "green", "blue", "yellow", "orange", "pink", "purple", "brown", "beige", "gold", "silver"};
    static const QStringList filler{"please", "select", "find", "all", "of", "every", "each", "both", "any", "the", "a", "an", "my", "and", "or"};
    static const QRegularExpression parts("[,;\\n&+]"), blank("\\s+"), rim("^[^\\p{L}\\p{N}]+|[^\\p{L}\\p{N}]+$");
    QStringList out;
    auto add = [&out](QStringList words) {
        while (!words.isEmpty() && filler.contains(words.first()))
            words.removeFirst();
        const QString p = words.join(' ');
        if (!p.isEmpty() && !out.contains(p))
            out << p;
    };
    for (const QString& part : typed.toLower().split(parts, Qt::SkipEmptyParts)) {
        QStringList words;
        for (QString w : part.split(blank, Qt::SkipEmptyParts))
            if (!w.remove(rim).isEmpty())
                words << w;
        // "cats and dogs" are two things, a "black and white cat" is one.
        QStringList one;
        for (int i = 0; i < words.size(); ++i) {
            if ((words[i] == "and" || words[i] == "or") && !(i > 0 && colors.contains(words[i - 1]) && colors.contains(words.value(i + 1)))) {
                add(one);
                one.clear();
            } else {
                one << words[i];
            }
        }
        add(one);
    }
    return out.mid(0, 8); // each of them takes a moment
}

bool findByWords(const QImage& picture, const QStringList& phrases, QWidget* parent, QList<Match>* out, QString* why)
{
    out->clear();
    if (!AiClient::hasTask(AiCatalog::kFind)) {
        *why = "Select by Typing needs its own part of the offline AI add-on (Preferences > Local Models).";
        return false;
    }
    QJsonObject params{{"phrases", QJsonArray::fromStringList(phrases)}};
    // Reading the picture takes several GB of graphics memory (an estimate: 5). With less, the processor is quicker.
    const QJsonObject pc = AiCatalog::hardwareProfile();
    if (pc.contains("vramMB") && pc.value("vramMB").toDouble() < 5632)
        params["processor"] = true;
    const AiResult r = AiClient::runWithProgress(parent, "Select by Typing", AiCatalog::kFind, picture, QImage(), params);
    if (!r.ok) {
        *why = r.error;
        return false;
    }
    const QJsonArray found = r.info.value("found").toArray();
    if (found.isEmpty())
        return true;
    const QImage masks = r.image.convertToFormat(QImage::Format_Grayscale8);
    const int h = masks.height() / int(found.size());
    if (h < 1) {
        *why = "The AI returned an answer that doesn't fit.";
        return false;
    }
    for (int i = 0; i < found.size(); ++i) {
        const QJsonObject o = found[i].toObject();
        const QJsonArray b = o.value("box").toArray();
        *out << Match{o.value("phrase").toString(), o.value("score").toDouble(), QRectF(b.at(0).toDouble(), b.at(1).toDouble(), b.at(2).toDouble(), b.at(3).toDouble()),
                      masks.copy(0, i * h, masks.width(), h)};
    }
    return true;
}

QImage fittedMask(const QList<QImage>& small, const QImage& picture)
{
    if (small.isEmpty() || picture.isNull())
        return QImage();
    QImage all = small.first().copy();
    for (const QImage& m : small)
        for (int y = 0; y < std::min(all.height(), m.height()); ++y) {
            uchar* o = all.scanLine(y);
            const uchar* s = m.constScanLine(y);
            for (int x = 0; x < std::min(all.width(), m.width()); ++x)
                o[x] = std::max(o[x], s[x]);
        }
    const QImage full = all.scaled(picture.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_Grayscale8);
    // One step of the small mask is that many pixels of the picture. Looking further away for the edge, or keeping the faint
    // parts, leaves a haze around things (compared on photos).
    const double step = std::max(double(picture.width()) / all.width(), double(picture.height()) / all.height());
    QImage out = Matting::snapToPicture(picture, full, std::max(3.0, step * 0.6));
    for (int y = 0; y < out.height(); ++y) {
        uchar* o = out.scanLine(y);
        for (int x = 0; x < out.width(); ++x)
            o[x] = uchar(std::clamp((o[x] - 60) * 255 / 135, 0, 255));
    }
    return out;
}

QImage skyMask(const QImage& picture, QWidget* parent, QString* why, bool* usedAi)
{
    if (usedAi)
        *usedAi = false;
    if (AiClient::hasTask(AiCatalog::kScene)) {
        Scene scene;
        if (sceneThings(picture, "Select Sky", parent, &scene, why)) {
            if (usedAi)
                *usedAi = true;
            QList<int> ids;
            for (const Thing& t : std::as_const(scene.things))
                if (t.sky)
                    ids << t.id;
            if (ids.isEmpty()) {
                *why = "No sky was found in this picture.";
                return QImage();
            }
            return scene.mask(ids, picture);
        }
        if (*why == "Cancelled.")
            return QImage();
    }
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const QImage m = Matting::classicSky(picture);
    QApplication::restoreOverrideCursor();
    if (m.isNull() || bounds(m).isEmpty()) {
        *why = "No sky was found in this picture.";
        return QImage();
    }
    why->clear();
    return m;
}

bool selectSubject(Document* d, QWidget* parent)
{
    QString why;
    const QImage m = subjectMask(d, parent, &why);
    if (m.isNull()) {
        if (why != "Cancelled.")
            QMessageBox::information(parent, "Select Subject", why);
        return false;
    }
    d->setSelection(m, "Select Subject");
    return true;
}

bool removeBackground(Document* d, QWidget* parent)
{
    Layer* l = d->activeLayer();
    if (!l || l->isGroup || l->image.isNull()) {
        QMessageBox::information(parent, "Remove Background", "Pick a layer with pixels first.");
        return false;
    }
    if (!AiClient::hasTask(AiCatalog::kSubject)) {
        QMessageBox::information(parent, "Remove Background", "Remove Background needs the offline AI add-on (Preferences > Local Models).");
        return false;
    }
    // Look at the layer on its own (its own pixels decide what the subject is).
    const AiResult r = AiClient::runWithProgress(parent, "Remove Background", AiCatalog::kSubject,
                                                 l->image.convertToFormat(QImage::Format_RGBA8888));
    if (!r.ok) {
        if (r.error != "Cancelled.")
            QMessageBox::information(parent, "Remove Background", r.error);
        return false;
    }
    const QImage m = r.image.convertToFormat(QImage::Format_Grayscale8);
    l = d->activeLayer();
    l->mask.image = m.size() == l->image.size() ? m : m.scaled(l->image.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    l->mask.offset = l->offset;
    l->mask.defaultColor = 0;
    l->mask.enabled = true;
    if (l->isBackground)
        l->isBackground = false; // a background can't have a mask
    d->refresh();
    d->commit("Remove Background");
    return true;
}

} // namespace AiEdit
