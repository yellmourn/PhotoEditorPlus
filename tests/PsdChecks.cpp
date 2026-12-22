// Self-checks for Photoshop files: what we write must be there for other programs too, and what a
// file held that we don't handle must come back out.
#include "Adjustments.h"
#include "Document.h"
#include "Layer.h"
#include "LayerStyle.h"
#include "PhotoInfo.h"
#include "PsdFormat.h"
#include "PsdKeep.h"
#include "SmartObject.h"
#include "TextEngine.h"
#include "VectorPath.h"
#include "tools/TextTool.h"

#include <QBuffer>
#include <QFile>
#include <QPainter>
#include <QTemporaryDir>
#include <QTextStream>

#include <cmath>
#include <functional>
#include <memory>

namespace {

int failures = 0;
#define CHECK(cond) do { if (!(cond)) { QTextStream(stdout) << "FAIL PsdChecks line " << __LINE__ << ": " #cond "\n"; ++failures; } } while (0)

using DocPtr = std::unique_ptr<Document>;

DocPtr open(const QString& path, bool foreign)
{
    QString err;
    Psd::setIgnoreOwnData(foreign);
    DocPtr d(Document::load(path, &err));
    Psd::setIgnoreOwnData(false);
    if (!d)
        QTextStream(stdout) << "load: " << err << "\n";
    return d;
}

Layer* named(Layer* g, const QString& name)
{
    for (const auto& c : g->children) {
        if (c->name == name)
            return c.get();
        if (Layer* l = named(c.get(), name))
            return l;
    }
    return nullptr;
}

int worstDifference(const QImage& a, const QImage& b)
{
    if (a.size() != b.size())
        return 999;
    int worst = 0;
    for (int y = 0; y < a.height(); ++y)
        for (int x = 0; x < a.width(); ++x) {
            const QRgb p = a.pixel(x, y), q = b.pixel(x, y);
            worst = std::max({worst, std::abs(qRed(p) - qRed(q)), std::abs(qGreen(p) - qGreen(q)), std::abs(qBlue(p) - qBlue(q)),
                              std::abs(qAlpha(p) - qAlpha(q))});
        }
    return worst;
}

int resourceSize(const Document& d, int id)
{
    if (!d.root()->psdKeep)
        return -1;
    for (const auto& r : d.root()->psdKeep->resources)
        if (r.id == id)
            return int(r.data.size());
    return -1;
}

LayerPtr add(Document& d, const QString& name)
{
    LayerPtr l = Layer::createPixelLayer(name, QImage());
    d.root()->addChild(l);
    return l;
}

} // namespace

int runPsdChecks(const QString& fixtures)
{
    failures = 0;
    QTemporaryDir tmp;

    // ---- everything written anew, read back as another program would
    {
        DocPtr doc(Document::createBlank(240, 180, Qt::white, 144, "t"));
        Document& d = *doc;

        LayerPtr px = add(d, "Pixels");
        px->image = QImage(120, 90, QImage::Format_ARGB32_Premultiplied);
        px->image.fill(QColor(200, 60, 40));
        px->offset = {20, 30};
        px->locks = Layer::LockTransparency | Layer::LockPosition;
        px->mask.image = QImage(120, 90, QImage::Format_Grayscale8);
        px->mask.image.fill(255);
        {
            QPainter p(&px->mask.image);
            p.fillRect(0, 0, 60, 90, Qt::black);
        }
        px->mask.offset = px->offset;
        px->mask.density = 153;
        px->mask.feather = 4.5;

        LayerPtr shape = add(d, "Shape");
        ShapeData sd;
        sd.kind = 1;
        sd.box = QRectF(100, 20, 80, 50);
        sd.path = Shapes::rectangle(sd.box, 0);
        sd.fill.type = FillData::Gradient;
        sd.fill.stops = {{0.0, QColor(10, 200, 30)}, {1.0, QColor(20, 30, 220)}};
        sd.fill.angle = 35;
        sd.stroke.enabled = true;
        sd.stroke.width = 3;
        sd.stroke.color = QColor(1, 2, 3);
        Shapes::render(shape.get(), sd, d.size());

        LayerPtr text = add(d, "Type");
        TextData td;
        td.text = "Hello\nworld";
        CharStyle cs;
        cs.size = 14;
        cs.color = QColor(10, 20, 130);
        td.runs = {{int(td.text.size()), cs}};
        td.transform = QTransform::fromTranslate(30, 100);
        td.normalize();
        text->text = std::make_shared<TextData>(td);
        TextTool::renderInto(&d, text.get(), td);
        text->text = std::make_shared<TextData>(td);

        LayerPtr smart = add(d, "Smart");
        QImage inside(40, 30, QImage::Format_ARGB32);
        inside.fill(QColor(90, 0, 160));
        QByteArray png;
        {
            QBuffer b(&png);
            b.open(QIODevice::WriteOnly);
            inside.save(&b, "PNG");
        }
        auto so = std::make_shared<SmartObjectData>();
        so->uid = "check";
        so->fileName = "inside.png";
        so->contents = png;
        so->source = inside.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        so->quad = QPolygonF({{150, 100}, {210, 100}, {210, 145}, {150, 145}});
        SmartObjects::apply(smart.get(), so, d.size());

        LayerPtr tile = add(d, "Pattern");
        FillData pf;
        pf.type = FillData::Pattern;
        pf.pattern = QImage(8, 8, QImage::Format_ARGB32_Premultiplied);
        pf.pattern.fill(Qt::yellow);
        pf.pattern.setPixel(2, 3, qRgb(0, 0, 0));
        pf.patternName = "Dots of ours";
        tile->fill = std::make_shared<FillData>(pf);
        tile->opacity = 60;

        const std::vector<std::pair<QString, AdjustmentData>> adjustments = [] {
            std::vector<std::pair<QString, AdjustmentData>> a;
            auto one = [&a](AdjKind k, const QJsonObject& p) {
                AdjustmentData x;
                x.kind = k;
                x.params = Adjustments::defaults(k);
                for (auto it = p.begin(); it != p.end(); ++it)
                    x.params[it.key()] = it.value();
                a.push_back({"adj" + QString::number(a.size()), x});
            };
            one(AdjKind::Vibrance, {{"vibrance", 40}, {"saturation", -10}});
            one(AdjKind::BlackWhite, {{"reds", 55}, {"blues", 12}});
            one(AdjKind::PhotoFilter, {{"density", 30}});
            one(AdjKind::GradientMap, {});
            one(AdjKind::HueSaturation, {{"hue", 20}, {"reds", QJsonArray{30, -20, 5, 315, 345, 15, 45}}});
            one(AdjKind::BrightnessContrast, {{"brightness", 20}, {"contrast", 15}});
            return a;
        }();
        for (const auto& [name, a] : adjustments)
            add(d, name)->adjustment = std::make_shared<AdjustmentData>(a);

        LayerStyle st;
        st.dropShadow.on = true;
        st.dropShadow.distance = 6;
        st.dropShadow.contour = 1;
        st.stroke.on = true;
        st.stroke.fill.type = FillData::Pattern;
        st.stroke.fill.pattern = pf.pattern;
        st.stroke.fill.patternName = pf.patternName;
        ShadowFx second = st.dropShadow;
        second.distance = 20;
        st.moreDropShadows.push_back(second);
        px->style = std::make_shared<LayerStyle>(st);

        d.setGuides({{true, 60}, {false, 45.5}});
        d.refresh();

        const QString path = tmp.path() + "/all.psd";
        QString err;
        CHECK(doc->save(path, 90, &err));
        const DocPtr mine = open(path, false), theirs = open(path, true);
        for (Document* r : {mine.get(), theirs.get()}) {
            CHECK(r);
            if (!r)
                continue;
            const bool foreign = r == theirs.get();
            CHECK(worstDifference(d.image(), r->image()) <= (foreign ? 3 : 0));
            Layer* l = named(r->root(), "Pixels");
            CHECK(l && l->locks == px->locks && l->mask.density == 153 && std::abs(l->mask.feather - 4.5) < 1e-6);
            CHECK(l && l->style && l->style->moreDropShadows.size() == 1 && l->style->moreDropShadows[0].distance == 20);
            CHECK(l && l->style && l->style->dropShadow.contour == 1 && l->style->stroke.fill.pattern.size() == QSize(8, 8));
            l = named(r->root(), "Shape");
            CHECK(l && l->shape && l->shape->stroke.enabled && std::abs(l->shape->stroke.width - 3) < 0.01);
            CHECK(l && l->shape && l->shape->fill.type == FillData::Gradient && std::abs(l->shape->fill.angle - 35) < 0.01);
            l = named(r->root(), "Type");
            CHECK(l && l->text && l->text->text == td.text);
            CHECK(l && l->text && std::abs(l->text->styleAt(0).size - 14) < 0.01 && l->text->styleAt(0).color == cs.color);
            l = named(r->root(), "Smart");
            CHECK(l && l->smart && l->smart->contents == png && l->smart->fileName == "inside.png");
            l = named(r->root(), "Pattern");
            CHECK(l && l->fill && l->fill->type == FillData::Pattern && l->fill->pattern.size() == QSize(8, 8));
            for (const auto& [name, a] : adjustments) {
                l = named(r->root(), name);
                CHECK(l && l->adjustment && l->adjustment->kind == a.kind);
            }
            CHECK(r->guides().size() == 2 && r->guides()[1].pos == 45.5 && !r->guides()[1].vertical);
            CHECK(Psd::lostOnSave(*r).isEmpty());
        }
        // The file holds the smart object's contents once.
        QFile f(path);
        CHECK(f.open(QIODevice::ReadOnly) && f.readAll().count(png.left(40)) == 1);

        // Changed there, opened here: the other program's version counts (its block differs from
        // the one our own data was saved with).
        QByteArray bytes;
        f.seek(0);
        bytes = f.readAll();
        const int vib = int(bytes.indexOf("vibA"));
        const int at = int(bytes.indexOf("vibrancelong", vib));
        CHECK(vib > 0 && at > 0);
        if (at > 0) {
            bytes[at + 15] = char(77);
            QFile o(tmp.path() + "/changed.psd");
            CHECK(o.open(QIODevice::WriteOnly));
            o.write(bytes);
            o.close();
            const DocPtr c = open(o.fileName(), false);
            Layer* l = c ? named(c->root(), "adj0") : nullptr;
            CHECK(l && l->adjustment && l->adjustment->params.value("vibrance").toInt() == 77);
        }
    }

    // ---- real files: saved again, nothing goes missing
    if (!fixtures.isEmpty()) {
        const QString dir = fixtures + "/psd-tools/";
        const QString out = tmp.path() + "/again.psd";
        QString err;
        for (const char* name : {"text.psd", "layers_smartobject-layer.psd", "metadata.psd", "layer_mask_data.psd"}) {
            const DocPtr a = open(dir + name, false);
            CHECK(a && a->save(out, 90, &err));
            const DocPtr b = open(out, true);
            CHECK(a && b);
            if (!a || !b)
                continue;
            CHECK(worstDifference(a->image(), b->image()) == 0);
            CHECK(a->root()->psdKeep->resources.size() == b->root()->psdKeep->resources.size());
            for (int id : {PhotoInfo::kIptc, PhotoInfo::kExif, PhotoInfo::kXmp, PhotoInfo::kUrl})
                CHECK(resourceSize(*a, id) == resourceSize(*b, id));
            std::function<void(const Layer&, const Layer&)> same = [&](const Layer& x, const Layer& y) {
                CHECK(x.children.size() == y.children.size());
                for (size_t i = 0; i < std::min(x.children.size(), y.children.size()); ++i) {
                    const Layer &p = *x.children[i], &q = *y.children[i];
                    CHECK(p.name == q.name && bool(p.text) == bool(q.text) && bool(p.shape) == bool(q.shape)
                          && bool(p.smart) == bool(q.smart));
                    if (p.psdKeep && q.psdKeep) {
                        CHECK(p.psdKeep->text.size() == q.psdKeep->text.size() && p.psdKeep->misc.size() == q.psdKeep->misc.size());
                        if (!p.psdKeep->text.empty() && !q.psdKeep->text.empty())
                            CHECK(p.psdKeep->text[0].data == q.psdKeep->text[0].data);
                    }
                    same(p, q);
                }
            };
            same(*a->root(), *b->root());
        }
        // Author details travel into a JPEG and back.
        const DocPtr a = open(dir + "metadata.psd", false);
        const QString jpg = tmp.path() + "/info.jpg", png = tmp.path() + "/info.png";
        CHECK(a && a->save(jpg, 90, &err, true) && a->save(png, 90, &err, true));
        const DocPtr j = open(jpg, false), p = open(png, false);
        CHECK(a && j && j->size() == a->size() && resourceSize(*j, PhotoInfo::kXmp) > 0);
        CHECK(a && p && p->size() == a->size() && resourceSize(*p, PhotoInfo::kXmp) == resourceSize(*a, PhotoInfo::kXmp));

        // A smart object we could only show as pixels: painting on it is reported before saving.
        const DocPtr s = open(dir + "layers_smartobject-layer.psd", false);
        if (s) {
            Layer* l = s->root()->children.back().get();
            auto keep = std::make_shared<PsdKeep>(*l->psdKeep);
            l->smart.reset();
            keep->smartAs.reset();
            keep->pixels = PsdKeep::checksum(l->image);
            l->psdKeep = keep;
            CHECK(Psd::lostOnSave(*s).isEmpty());
            l->image.setPixel(2, 2, qRgb(1, 2, 3));
            CHECK(Psd::lostOnSave(*s).size() == 1);
        }
    }
    QTextStream(stdout) << "psd: native blocks, kept data and photo details checked\n";
    return failures;
}
