#include "DocReader.h"

#include "../Channels.h"
#include "../ColorProfiles.h"
#include "../Document.h"
#include "../LayerStyle.h"
#include "../Pages.h"
#include "../Pdf.h"
#include "../TextEngine.h"
#include "../VectorPath.h"
#include "LayerPixels.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QHash>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QProcess>
#include <QTemporaryDir>

#include <algorithm>
#include <cmath>
#include <functional>

namespace {

constexpr double kTurn = 3.14159265358979323846 / 180.0;

QString helperPath()
{
    const QString env = qEnvironmentVariable("PEP_DOCS_HOST");
    if (!env.isEmpty())
        return env;
#ifdef Q_OS_WIN
    return QDir(QCoreApplication::applicationDirPath()).filePath("docs/pepdocs.exe");
#else
    return QDir(QCoreApplication::applicationDirPath()).filePath("docs/pepdocs");
#endif
}

// One leaf of this many or more on a page: shapes that lie next to each other are drawn together.
constexpr int kManyShapes = 1200;

QTransform matrix(const QJsonValue& v)
{
    const QJsonArray a = v.toArray();
    if (a.size() != 6)
        return QTransform();
    return QTransform(a[0].toDouble(), a[1].toDouble(), a[2].toDouble(), a[3].toDouble(), a[4].toDouble(), a[5].toDouble());
}

BlendMode blendFrom(const QString& name, bool* same)
{
    static const QHash<QString, BlendMode> known = {{"normal", BlendMode::Normal}, {"passthrough", BlendMode::PassThrough}, {"darken", BlendMode::Darken},
        {"darkercolor", BlendMode::DarkerColor}, {"multiply", BlendMode::Multiply}, {"colorburn", BlendMode::ColorBurn}, {"lighten", BlendMode::Lighten},
        {"lightercolor", BlendMode::LighterColor}, {"screen", BlendMode::Screen}, {"colordodge", BlendMode::ColorDodge}, {"add", BlendMode::LinearDodge},
        {"overlay", BlendMode::Overlay}, {"softlight", BlendMode::SoftLight}, {"hardlight", BlendMode::HardLight}, {"vividlight", BlendMode::VividLight},
        {"pinlight", BlendMode::PinLight}, {"linearlight", BlendMode::LinearLight}, {"hardmix", BlendMode::HardMix}, {"difference", BlendMode::Difference},
        {"exclusion", BlendMode::Exclusion}, {"subtract", BlendMode::Subtract}, {"hue", BlendMode::Hue}, {"saturation", BlendMode::Saturation},
        {"luminosity", BlendMode::Luminosity}, {"color", BlendMode::Color}};
    static const QHash<QString, BlendMode> near = {{"average", BlendMode::Normal}, {"negation", BlendMode::Exclusion}, {"reflect", BlendMode::ColorDodge},
        {"glow", BlendMode::ColorDodge}, {"erase", BlendMode::Normal}};
    *same = name.isEmpty() || known.contains(name);
    return known.value(name, near.value(name, BlendMode::Normal));
}

class Builder
{
public:
    Builder(const QJsonObject& top, const QString& folder) : m_folder(folder), m_unit(top.value("unit").toDouble(72))
    {
        QByteArray icc;
        if (const QString name = top.value("cmyk").toString(); !name.isEmpty()) {
            icc = bytes(name);
            if (!ColorProfiles::isValid(icc))
                icc.clear();
        }
        m_cmyk = ColorProfiles::cmyk(icc);
    }

    QStringList notes;
    void note(const QString& t)
    {
        if (!notes.contains(t))
            notes << t;
    }

    // Fills the root of a new document with a page.
    std::unique_ptr<Document> page(const QJsonObject& p, double dpi)
    {
        k = dpi / m_unit;
        m_dpi = dpi;
        const QSize size(std::max(1, qRound(p.value("w").toDouble() * k)), std::max(1, qRound(p.value("h").toDouble() * k)));
        if (!LayerPixels::sane(QRect(QPoint(0, 0), size)))
            return nullptr;
        m_size = size;
        auto doc = std::make_unique<Document>(size);
        doc->setDpi(dpi);
        const QJsonArray nodes = p.value("nodes").toArray();
        m_many = leaves(nodes) > kManyShapes;
        if (p.value("paper").toBool()) {
            const LayerPtr l = Layer::createPixelLayer("Paper", QImage(), {});
            auto f = std::make_shared<FillData>();
            f->color = Qt::white;
            l->fill = f;
            doc->root()->addChild(l);
        }
        list(doc->root(), nodes);
        std::vector<Guide> guides;
        for (const QJsonValue& g : p.value("guides").toArray())
            guides.push_back({g.toArray().at(0).toString() == "v", g.toArray().at(1).toDouble() * k});
        doc->setGuides(guides);
        return doc;
    }

    // Type that runs on from frame to frame is handed out before the pages are built.
    void threads(const QJsonArray& pages, double dpi);

private:
    QString m_folder;
    double m_unit, m_dpi = 72, k = 1;
    QSize m_size;
    bool m_many = false;
    int m_depth = 0;
    std::shared_ptr<const ColorProfiles::Cmyk> m_cmyk;
    QHash<QString, TextData> m_parts; // "frame/column" -> the type it shows

    QByteArray bytes(const QString& name) const
    {
        if (name.isEmpty() || name.contains('/') || name.contains('\\'))
            return QByteArray();
        QFile f(m_folder + "/" + name);
        return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
    }

    static int leaves(const QJsonArray& nodes)
    {
        int n = 0;
        for (const QJsonValue& v : nodes) {
            const QJsonArray kids = v.toObject().value("kids").toArray();
            n += kids.isEmpty() ? 1 : leaves(kids);
        }
        return n;
    }

    QColor color(const QJsonObject& c) const
    {
        QColor out = Qt::black;
        const auto n = [](const QJsonArray& a, int i) { return a.at(i).toDouble(); };
        const auto b = [](double v) { return std::clamp(int(std::lround(v * 255)), 0, 255); };
        if (c.contains("rgb")) {
            const QJsonArray a = c.value("rgb").toArray();
            out = QColor(b(n(a, 0)), b(n(a, 1)), b(n(a, 2)));
        } else if (c.contains("cmyk")) {
            const QJsonArray a = c.value("cmyk").toArray();
            out = QColor(m_cmyk->toRgb(b(n(a, 0)), b(n(a, 1)), b(n(a, 2)), b(n(a, 3))));
        } else if (c.contains("lab")) {
            const QJsonArray a = c.value("lab").toArray();
            out = QColor(Channels::labToRgb(n(a, 0), n(a, 1), n(a, 2)));
        } else if (c.contains("gray")) {
            const int v = b(c.value("gray").toDouble());
            out = QColor(v, v, v);
        }
        out.setAlphaF(float(std::clamp(c.value("a").toDouble(1), 0.0, 1.0)));
        return out;
    }

    // `rule` = also how overlapping parts count.
    QPainterPath path(const QJsonValue& v, bool evenOdd) const
    {
        QPainterPath p;
        p.setFillRule(evenOdd ? Qt::OddEvenFill : Qt::WindingFill);
        for (const QJsonValue& s : v.toArray()) {
            const QJsonArray a = s.toObject().value("p").toArray();
            if (a.size() < 8)
                continue;
            const auto at = [&](int i) { return QPointF(a.at(i).toDouble() * k, a.at(i + 1).toDouble() * k); };
            QPointF last = at(0);
            p.moveTo(last);
            for (int i = 2; i + 5 < a.size(); i += 6) {
                const QPointF c1 = at(i), c2 = at(i + 2), e = at(i + 4);
                if (QLineF(c1, last).length() < 1e-6 && QLineF(c2, e).length() < 1e-6)
                    p.lineTo(e);
                else
                    p.cubicTo(c1, c2, e);
                last = e;
            }
            if (s.toObject().value("c").toBool())
                p.closeSubpath();
        }
        return p;
    }

    VectorPath vectorPath(const QPainterPath& p) const
    {
        VectorPath v = VectorPath::fromPainterPath(p);
        if (v.subs.size() < 2)
            return v;
        bool holes = p.fillRule() == Qt::OddEvenFill;
        if (!holes) {
            // Parts that run the other way round cut holes into the ones around them.
            int ways = 0;
            for (const SubPath& s : v.subs) {
                double area = 0;
                for (size_t i = 0; i < s.pts.size(); ++i) {
                    const QPointF a = s.pts[i].p, b = s.pts[(i + 1) % s.pts.size()].p;
                    area += a.x() * b.y() - b.x() * a.y();
                }
                ways |= area > 0 ? 1 : area < 0 ? 2 : 0;
            }
            holes = ways == 3;
        }
        if (holes)
            for (size_t i = 1; i < v.subs.size(); ++i)
                v.subs[i].op = 3;
        return v;
    }

    // ---- fills

    struct Stop {
        double at;
        QColor color;
        double mid;
    };
    std::vector<Stop> stops(const QJsonObject& g) const
    {
        std::vector<Stop> s;
        for (const QJsonValue& v : g.value("stops").toArray()) {
            const QJsonObject o = v.toObject();
            s.push_back({std::clamp(o.value("o").toDouble(), 0.0, 1.0), color(o.value("c").toObject()), std::clamp(o.value("mid").toDouble(0.5), 0.02, 0.98)});
        }
        std::stable_sort(s.begin(), s.end(), [](const Stop& a, const Stop& b) { return a.at < b.at; });
        if (s.empty())
            s.push_back({0, Qt::black, 0.5});
        if (s.size() == 1)
            s.push_back({1, s[0].color, 0.5});
        return s;
    }

    QTransform placed(const QJsonValue& m) const { return matrix(m) * QTransform::fromScale(k, k); }

    // A gradient as this program's own gradient fill for a shape with these bounds; false = it can't be one.
    bool gradient(const QJsonObject& g, const QRectF& box, FillData& f) const
    {
        const QTransform m = placed(g.value("m"));
        bool ok = false;
        const QTransform inv = m.inverted(&ok);
        std::vector<Stop> list = stops(g);
        const QString kind = g.value("kind").toString();
        if (!ok || box.width() < 0.01 || box.height() < 0.01)
            return false;
        const QPointF mid = box.center();
        f.type = FillData::Gradient;
        if (kind == "linear") {
            const double gx = inv.m11(), gy = inv.m21(), len = std::hypot(gx, gy);
            if (len < 1e-12)
                return false;
            f.gradientStyle = 0;
            f.angle = std::atan2(-gy, gx) / kTurn;
            const double half = std::min(box.width() / 2 / std::max(1e-6, std::fabs(gx / len)), box.height() / 2 / std::max(1e-6, std::fabs(gy / len)));
            const double at = inv.map(mid).x();
            for (Stop& s : list)
                s.at = ((s.at - at) / len / half + 1) / 2;
        } else {
            // Only round ones around the middle of the shape.
            const QPointF c = m.map(QPointF(0, 0));
            const double rx = std::hypot(m.m11(), m.m12()), ry = std::hypot(m.m21(), m.m22());
            const bool round = std::fabs(rx - ry) < 0.01 * std::max(rx, ry) + 0.5 &&
                               std::fabs(m.m11() * m.m21() + m.m12() * m.m22()) < 0.01 * rx * ry + 1e-9;
            if (!round || QLineF(c, mid).length() > std::max(1.0, 0.01 * std::max(box.width(), box.height())))
                return false;
            if (kind == "radial") {
                f.gradientStyle = 1;
                f.angle = 0;
                f.scale = 100 * rx / (box.width() / 2);
            } else {
                if (m.determinant() < 0)
                    return false;
                f.gradientStyle = 2;
                f.angle = std::atan2(-m.m12(), m.m11()) / kTurn;
            }
        }
        // Whatever lies outside of 0..1 is cut off there.
        const auto colorAt = [&](double t) {
            for (size_t i = 1; i < list.size(); ++i)
                if (t <= list[i].at) {
                    const double span = std::max(1e-9, list[i].at - list[i - 1].at), q = std::clamp((t - list[i - 1].at) / span, 0.0, 1.0);
                    const QColor a = list[i - 1].color, b = list[i].color;
                    return QColor::fromRgbF(float(a.redF() + (b.redF() - a.redF()) * q), float(a.greenF() + (b.greenF() - a.greenF()) * q),
                                            float(a.blueF() + (b.blueF() - a.blueF()) * q), float(a.alphaF() + (b.alphaF() - a.alphaF()) * q));
                }
            return list.back().color;
        };
        std::vector<Stop> cut;
        if (list.front().at < -1e-3)
            cut.push_back({0, colorAt(0), 0.5});
        for (const Stop& s : list)
            if (s.at >= -1e-3 && s.at <= 1 + 1e-3)
                cut.push_back({std::clamp(s.at, 0.0, 1.0), s.color, s.mid});
        if (list.back().at > 1 + 1e-3)
            cut.push_back({1, colorAt(1), 0.5});
        if (cut.empty())
            cut = {{0, colorAt(0), 0.5}, {1, colorAt(1), 0.5}};
        GradientDef def;
        def.colors.clear();
        def.alphas.clear();
        def.smoothness = 0;
        for (const Stop& s : cut) {
            QColor solid = s.color;
            solid.setAlpha(255);
            def.colors.push_back({s.at, solid, s.mid, GradientDef::Fixed});
            def.alphas.push_back({s.at, s.color.alphaF(), s.mid});
        }
        f.setGradient(def);
        return true;
    }

    QBrush brush(const QJsonObject& paint) const
    {
        if (paint.contains("c"))
            return color(paint.value("c").toObject());
        const QJsonObject g = paint.value("g").toObject();
        if (g.isEmpty())
            return Qt::NoBrush;
        const QString kind = g.value("kind").toString();
        const QTransform m = placed(g.value("m"));
        const auto fill = [&](QGradient&& q) {
            const std::vector<Stop> list = stops(g);
            for (size_t i = 0; i < list.size(); ++i) {
                q.setColorAt(list[i].at, list[i].color);
                if (i + 1 < list.size() && std::fabs(list[i].mid - 0.5) > 0.01) {
                    const QColor a = list[i].color, b = list[i + 1].color;
                    q.setColorAt(list[i].at + (list[i + 1].at - list[i].at) * list[i].mid, QColor((a.red() + b.red()) / 2, (a.green() + b.green()) / 2,
                                 (a.blue() + b.blue()) / 2, (a.alpha() + b.alpha()) / 2));
                }
            }
            QBrush br(q);
            br.setTransform(m);
            return br;
        };
        if (kind == "radial")
            return fill(QRadialGradient(QPointF(0, 0), 1));
        if (kind == "conical") { // (Qt counts the other way round)
            QConicalGradient c(QPointF(0, 0), 0);
            for (const Stop& s : stops(g))
                c.setColorAt(1 - s.at, s.color);
            QBrush br(c);
            br.setTransform(m);
            return br;
        }
        return fill(QLinearGradient(0, 0, 1, 0));
    }

    // A color for places that can only have one.
    QColor plain(const QJsonObject& paint, bool* was = nullptr) const
    {
        if (paint.contains("c"))
            return color(paint.value("c").toObject());
        if (was)
            *was = true;
        const std::vector<Stop> list = stops(paint.value("g").toObject());
        const QColor a = list.front().color, b = list.back().color;
        return QColor((a.red() + b.red()) / 2, (a.green() + b.green()) / 2, (a.blue() + b.blue()) / 2, (a.alpha() + b.alpha()) / 2);
    }

    // ---- shapes

    StrokeStyle strokeOf(const QJsonObject& s, bool filled)
    {
        StrokeStyle t;
        if (s.isEmpty())
            return t;
        t.enabled = true;
        bool mixed = false;
        t.color = plain(s.value("paint").toObject(), &mixed);
        if (mixed)
            note("Outlines with a gradient came in with one color.");
        // (thinner than a pixel: InDesign and the others show a hairline)
        t.width = std::max(0.25, s.value("w").toDouble() * k);
        const QString cap = s.value("cap").toString(), join = s.value("join").toString(), align = s.value("align").toString();
        t.cap = cap == "round" ? 1 : cap == "square" ? 2 : 0;
        t.join = join == "round" ? 1 : join == "bevel" ? 2 : 0;
        t.align = align == "inside" ? 0 : align == "outside" ? 2 : 1;
        for (const QJsonValue& d : s.value("dash").toArray())
            t.dash << std::max(0.001, d.toDouble() * k / t.width);
        if (t.dash.size() % 2)
            t.dash += QVector<qreal>(t.dash);
        if (s.value("behind").toBool() && filled && t.align == 1) { // the fill hides its inner half
            t.align = 2;
            t.width /= 2;
        }
        return t;
    }

    void draw(QPainter& p, const QJsonObject& n)
    {
        const QPainterPath outline = path(n.value("p"), n.value("evenodd").toBool());
        p.save();
        p.setOpacity(n.value("opacity").toDouble(1));
        if (n.contains("fill"))
            p.fillPath(outline, brush(n.value("fill").toObject()));
        if (n.contains("tile")) {
            const QJsonObject t = n.value("tile").toObject();
            const QImage img = picture(t.value("image").toObject());
            if (!img.isNull()) {
                QBrush b{QImage(img)};
                b.setTransform(QTransform::fromScale(1.0 / img.width(), 1.0 / img.height()) * placed(t.value("m")));
                p.setRenderHint(QPainter::SmoothPixmapTransform);
                p.fillPath(outline, b);
            }
        }
        const QJsonObject s = n.value("stroke").toObject();
        if (!s.isEmpty()) {
            const StrokeStyle t = strokeOf(s, n.contains("fill"));
            QPen pen(brush(s.value("paint").toObject()), t.width * (t.align == 1 ? 1 : 2));
            pen.setCapStyle(t.cap == 1 ? Qt::RoundCap : t.cap == 2 ? Qt::SquareCap : Qt::FlatCap);
            pen.setJoinStyle(t.join == 1 ? Qt::RoundJoin : t.join == 2 ? Qt::BevelJoin : Qt::MiterJoin);
            if (!t.dash.isEmpty()) {
                QVector<qreal> dash = t.dash;
                if (t.align != 1)
                    for (qreal& d : dash)
                        d /= 2;
                pen.setDashPattern(dash);
            }
            if (t.align == 0)
                p.setClipPath(outline, Qt::IntersectClip);
            else if (t.align == 2) {
                QPainterPath all;
                all.addRect(QRectF(QPointF(0, 0), QSizeF(m_size)).adjusted(-10, -10, 10, 10));
                p.setClipPath(all.subtracted(outline), Qt::IntersectClip);
            }
            p.strokePath(outline, pen);
        }
        p.restore();
    }

    QRect reach(const QJsonObject& n) const
    {
        const double pad = n.value("stroke").toObject().value("w").toDouble() * k * 2 + 2;
        return path(n.value("p"), true).controlPointRect().adjusted(-pad, -pad, pad, pad).toAlignedRect() & QRect(QPoint(0, 0), m_size);
    }

    LayerPtr drawn(const QString& name, const std::vector<QJsonObject>& nodes)
    {
        QRect area;
        for (const QJsonObject& n : nodes)
            area |= reach(n);
        LayerPtr l = Layer::createPixelLayer(name, QImage(), {});
        QImage img;
        if (!area.isEmpty()) {
            img = QImage(area.size(), QImage::Format_ARGB32_Premultiplied);
            img.fill(0);
            QPainter p(&img);
            p.setRenderHint(QPainter::Antialiasing);
            p.translate(-area.topLeft());
            for (const QJsonObject& n : nodes)
                draw(p, n);
        }
        LayerPixels::set(l.get(), img, area.topLeft(), 8);
        return l;
    }

    LayerPtr shape(const QJsonObject& n)
    {
        const QString name = n.value("name").toString("Shape");
        const QJsonObject fill = n.value("fill").toObject();
        ShapeData d;
        const QPainterPath outline = path(n.value("p"), n.value("evenodd").toBool());
        bool fits = !n.contains("tile");
        d.fillEnabled = !fill.isEmpty();
        if (fill.contains("c"))
            d.fill.color = color(fill.value("c").toObject());
        else if (fill.contains("g"))
            fits = fits && gradient(fill.value("g").toObject(), outline.boundingRect(), d.fill);
        // (an ordinary shape has no way to be partly clear: a gradient of one color is)
        if (!fits) {
            QJsonObject whole = n;
            whole.remove("opacity"); // (the layer has it)
            return drawn(name, {whole});
        }
        d.path = vectorPath(outline);
        d.stroke = strokeOf(n.value("stroke").toObject(), d.fillEnabled);
        LayerPtr l = Layer::createPixelLayer(name, QImage(), {});
        if (!d.path.isEmpty())
            Shapes::render(l.get(), d, m_size);
        else
            LayerPixels::set(l.get(), QImage(), {}, 8);
        return l;
    }

    // ---- pictures

    QImage picture(const QJsonObject& o)
    {
        const QString kind = o.value("kind").toString();
        const int w = o.value("w").toInt(), h = o.value("h").toInt();
        const QByteArray d = bytes(o.value("src").toString());
        QImage img;
        if (kind == "file") {
            img = QImage::fromData(d);
        } else if (LayerPixels::sane(QRect(0, 0, w, h))) {
            const int n = kind == "rgba" || kind == "cmyk" ? 4 : kind == "cmyka" ? 5 : kind == "gray" ? 1 : 3;
            if (d.size() < qint64(w) * h * n)
                return QImage();
            const QByteArray alpha = bytes(o.value("alpha").toString());
            const bool clear = alpha.size() >= qint64(w) * h;
            img = QImage(w, h, QImage::Format_ARGB32_Premultiplied);
            if (img.isNull())
                return img;
            quint32 lastInk = 0;
            QRgb lastColor = m_cmyk->toRgb(0, 0, 0, 0);
            for (int y = 0; y < h; ++y) {
                const uchar* s = reinterpret_cast<const uchar*>(d.constData()) + qint64(y) * w * n;
                QRgb* t = reinterpret_cast<QRgb*>(img.scanLine(y));
                for (int x = 0; x < w; ++x, s += n) {
                    int a = 255;
                    QRgb c;
                    if (kind == "rgba" || kind == "rgb") {
                        c = qRgb(s[0], s[1], s[2]);
                        a = n == 4 ? s[3] : 255;
                    } else if (kind == "gray") {
                        c = qRgb(s[0], s[0], s[0]);
                    } else if (kind == "lab") {
                        c = Channels::labToRgb(s[0] / 2.55, s[1] - 128.0, s[2] - 128.0);
                    } else {
                        const quint32 ink = quint32(s[0]) | quint32(s[1]) << 8 | quint32(s[2]) << 16 | quint32(s[3]) << 24;
                        if (ink != lastInk) {
                            lastColor = m_cmyk->toRgb(s[0], s[1], s[2], s[3]);
                            lastInk = ink;
                        }
                        c = lastColor;
                        a = n == 5 ? s[4] : 255;
                    }
                    if (clear)
                        a = a * uchar(alpha[qint64(y) * w + x]) / 255;
                    t[x] = qPremultiply(qRgba(qRed(c), qGreen(c), qBlue(c), a));
                }
            }
        }
        return img;
    }

    // Lays a picture, seen as a 1 x 1 square, onto the page.
    QImage laid(const QImage& src, const QTransform& unitToPage, QPoint* offset) const
    {
        if (src.isNull())
            return QImage();
        const double sx = std::hypot(unitToPage.m11(), unitToPage.m12()), sy = std::hypot(unitToPage.m21(), unitToPage.m22());
        const QRectF where = unitToPage.mapRect(QRectF(0, 0, 1, 1));
        // Pixels that fall right onto pixels stay as they are, also those beyond the page.
        const bool straight = std::fabs(unitToPage.m12()) < 1e-9 && std::fabs(unitToPage.m21()) < 1e-9 && unitToPage.m11() > 0 && unitToPage.m22() > 0;
        if (straight && std::fabs(sx - src.width()) < 0.02 && std::fabs(sy - src.height()) < 0.02 && std::fabs(where.x() - std::round(where.x())) < 0.02 &&
            std::fabs(where.y() - std::round(where.y())) < 0.02) {
            *offset = where.topLeft().toPoint();
            return src.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        }
        const QRect page(QPoint(0, 0), m_size);
        const QRect area = where.toAlignedRect().adjusted(-1, -1, 1, 1) & page.adjusted(-page.width(), -page.height(), page.width(), page.height());
        if (area.isEmpty() || !LayerPixels::sane(area))
            return QImage();
        // Made smaller in good quality first, when it gets much smaller.
        QImage img = src;
        const QSize near(std::clamp(int(std::ceil(sx)), 1, src.width()), std::clamp(int(std::ceil(sy)), 1, src.height()));
        if (near.width() * 1.2 < src.width() || near.height() * 1.2 < src.height())
            img = src.scaled(near, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        QImage out(area.size(), QImage::Format_ARGB32_Premultiplied);
        out.fill(0);
        QPainter p(&out);
        p.setRenderHints(QPainter::SmoothPixmapTransform | QPainter::Antialiasing);
        p.setTransform(QTransform::fromScale(1.0 / img.width(), 1.0 / img.height()) * unitToPage * QTransform::fromTranslate(-area.x(), -area.y()));
        p.drawImage(0, 0, img);
        *offset = area.topLeft();
        return out;
    }

    LayerPtr image(const QJsonObject& n)
    {
        const QString name = n.value("name").toString("Picture");
        QImage img;
        if (const QString link = n.value("link").toString(); !link.isEmpty()) {
            // Through the program's own readers: it may be a PSD, TIFF, AI...
            QString why;
            if (const std::unique_ptr<Document> d{QFileInfo(link).size() < (qint64(1) << 30) ? Document::load(link, &why) : nullptr})
                img = d->composite8();
        }
        for (const char* key : {"image", "spare"})
            if (img.isNull() && n.contains(QLatin1String(key)))
                img = picture(n.value(QLatin1String(key)).toObject());
        LayerPtr l = Layer::createPixelLayer(name, QImage(), {});
        if (img.isNull()) {
            note("The picture “" + name + "” is of a kind that can't be shown here and came in empty.");
            LayerPixels::set(l.get(), QImage(), {}, 8);
            return l;
        }
        QTransform m = placed(n.value("m"));
        if (n.value("own").toBool())
            m = QTransform::fromScale(img.width(), img.height()) * m;
        QPoint at;
        const QImage out = laid(img, m, &at);
        LayerPixels::set(l.get(), out, at, 8);
        return l;
    }

    // ---- type

    static QString faceOf(const QString& family, int weight, bool italic)
    {
        const char* names[] = {"Thin", "ExtraLight", "Light", "Regular", "Medium", "SemiBold", "Bold", "ExtraBold", "Black"};
        QString best;
        int off = 10000;
        for (const QString& s : QFontDatabase::styles(family)) {
            const int d = std::abs(QFontDatabase::weight(family, s) - weight) + (QFontDatabase::italic(family, s) != italic ? 1000 : 0);
            if (d < off) {
                off = d;
                best = s;
            }
        }
        if (!best.isEmpty())
            return best;
        QString s = names[std::clamp((weight + 50) / 100 - 1, 0, 8)];
        if (italic)
            s = s == "Regular" ? "Italic" : s + " Italic";
        return s;
    }

    CharStyle charStyle(const QJsonObject& r) const
    {
        const double pt = 72 / m_unit; // lengths of type are points
        CharStyle c;
        if (const QString f = r.value("family").toString(); !f.isEmpty())
            c.family = f;
        c.style = r.contains("style") ? r.value("style").toString() : faceOf(c.family, r.value("weight").toInt(400), r.value("italic").toBool());
        c.size = std::clamp(r.value("size").toDouble(12) * pt, 0.1, 5000.0);
        c.leading = std::max(0.0, r.value("lead").toDouble() * pt);
        c.tracking = int(std::lround(std::clamp(r.value("track").toDouble(), -1000.0, 10000.0)));
        c.hScale = std::clamp(r.value("hs").toDouble(100), 1.0, 1000.0);
        c.vScale = std::clamp(r.value("vs").toDouble(100), 1.0, 1000.0);
        c.baselineShift = r.value("rise").toDouble() * pt;
        if (r.contains("fill"))
            c.color = color(r.value("fill").toObject());
        c.allCaps = r.value("caps").toBool();
        c.smallCaps = r.value("small").toBool();
        c.underline = r.value("under").toBool();
        c.strike = r.value("strike").toBool();
        c.superscript = r.value("pos").toString() == "super";
        c.subscript = r.value("pos").toString() == "sub";
        c.psName = r.value("ps").toString();
        return c;
    }

    TextData words(const QJsonArray& paras) const
    {
        const double pt = 72 / m_unit;
        TextData d;
        std::vector<ParaStyle> styles;
        for (int i = 0; i < paras.size(); ++i) {
            const QJsonObject p = paras[i].toObject();
            ParaStyle s;
            static const QStringList aligns = {"left", "center", "right", "justify", "justifycenter", "justifyright", "justifyall"};
            s.align = std::max(0, int(aligns.indexOf(p.value("align").toString())));
            s.indentLeft = p.value("left").toDouble() * pt;
            s.indentRight = p.value("right").toDouble() * pt;
            s.indentFirst = p.value("first").toDouble() * pt;
            s.spaceBefore = p.value("before").toDouble() * pt;
            s.spaceAfter = p.value("after").toDouble() * pt;
            s.hyphenate = p.value("hyphens").toBool();
            s.list = p.value("list").toInt();
            styles.push_back(s);
            const QJsonArray runs = p.value("runs").toArray();
            CharStyle last = d.typingStyle;
            for (const QJsonValue& v : runs) {
                const QJsonObject r = v.toObject();
                last = charStyle(r);
                if (d.text.isEmpty())
                    d.typingStyle = last;
                QString t = r.value("s").toString();
                t.replace(QChar(0xb), QChar(0x2028)).remove(QChar(0));
                d.insert(int(d.text.size()), t, last);
            }
            if (i + 1 < paras.size())
                d.insert(int(d.text.size()), "\n", last);
        }
        d.normalize();
        if (styles.empty())
            styles.push_back({});
        for (int i = 0; i < d.paragraphCount() && i < int(styles.size()); ++i)
            d.para(i) = styles[size_t(i)];
        return d;
    }

    static QString place(const QJsonObject& thread) { return thread.value("frame").toString() + "/" + QString::number(thread.value("column").toInt()); }

    // What fits into the box; the rest stays in `d`.
    static TextData fits(TextData& d, double dpi)
    {
        const TextLayout lay(d, dpi);
        int pos = 0, cut = -1;
        for (int guard = 0; guard < 100000 && pos <= d.text.size(); ++guard) {
            const QLineF c = lay.caret(pos);
            if (std::max(c.y1(), c.y2()) > d.box.height() + 1 && pos > 0) {
                cut = lay.lineStart(pos);
                break;
            }
            const int next = lay.lineEnd(pos) + 1;
            if (next <= pos)
                break;
            pos = next;
        }
        TextData first = d;
        if (cut <= 0 || cut >= d.text.size()) {
            d.remove(0, int(d.text.size()));
            return first;
        }
        first.remove(cut, int(first.text.size()) - cut);
        if (first.text.endsWith('\n'))
            first.remove(int(first.text.size()) - 1, 1);
        d.remove(0, cut);
        return first;
    }

    LayerPtr text(const QJsonObject& n)
    {
        TextData d;
        const QJsonArray box = n.value("box").toArray();
        if (n.contains("thread")) {
            d = m_parts.value(place(n.value("thread").toObject()));
            if (d.text.trimmed().isEmpty())
                return nullptr;
        } else {
            d = words(n.value("paras").toArray());
        }
        const QTransform px = QTransform::fromScale(1 / k, 1 / k) * matrix(n.value("m")) * QTransform::fromScale(k, k);
        d.transform = px;
        if (box.size() == 2) {
            d.boxText = true;
            d.box = QSizeF(std::max(1.0, box[0].toDouble() * k), std::max(1.0, box[1].toDouble() * k));
            const QString v = n.value("valign").toString();
            if (v == "center" || v == "bottom") {
                const TextLayout lay(d, m_dpi);
                const QLineF a = lay.caret(0), b = lay.caret(int(d.text.size()));
                const double free = d.box.height() - (std::max(b.y1(), b.y2()) - std::min(a.y1(), a.y2()));
                if (free > 0) // (one that is too full starts at the top)
                    d.transform = QTransform::fromTranslate(0, v == "center" ? free / 2 : free) * d.transform;
            }
        }
        d.normalize();
        const TextRaster r = TextEngine::rasterize(d, m_dpi);
        d.rasterOffset = r.offset;
        const LayerPtr l = Layer::createPixelLayer(d.layerName(), r.image, r.offset);
        l->text = std::make_shared<const TextData>(d);
        return l;
    }

    // ---- layers

    static bool simple(const QJsonObject& n)
    {
        if (n.value("t").toString() != "shape")
            return false;
        for (const char* key : {"blend", "fx", "mask", "clip", "hidden"})
            if (n.contains(QLatin1String(key)))
                return false;
        return true;
    }

    void list(Layer* into, const QJsonArray& nodes, bool clipped = false)
    {
        if (++m_depth > 200) {
            --m_depth;
            return;
        }
        for (int i = 0; i < nodes.size(); ++i) {
            const QJsonObject n = nodes[i].toObject();
            if (m_many && !clipped && simple(n)) {
                std::vector<QJsonObject> run{n};
                while (i + 1 < nodes.size() && simple(nodes[i + 1].toObject()))
                    run.push_back(nodes[++i].toObject());
                if (run.size() > 1) {
                    note("This drawing has so many shapes that those lying next to each other came in together as pixels.");
                    into->addChild(drawn(QString::number(run.size()) + " shapes", run));
                    continue;
                }
            }
            if (const LayerPtr l = node(n)) {
                if (clipped && !into->children.empty())
                    l->clipped = true;
                into->addChild(l);
            }
        }
        --m_depth;
    }

    LayerPtr node(const QJsonObject& n)
    {
        const QString t = n.value("t").toString();
        LayerPtr l;
        if (t == "group") {
            l = Layer::createGroup(n.value("name").toString("Group"));
            l->expanded = false;
            l->blend = BlendMode::Normal;
            if (const QJsonArray b = n.value("board").toArray(); b.size() == 4) {
                l->artboard = QRectF(b[0].toDouble() * k, b[1].toDouble() * k, b[2].toDouble() * k, b[3].toDouble() * k).toRect();
                l->artboardColor = n.contains("fill") ? plain(n.value("fill").toObject()) : QColor(Qt::transparent);
            }
            list(l.get(), n.value("kids").toArray(), n.value("clipkids").toBool());
            if (l->children.empty() && l->artboard.isNull())
                return nullptr;
        } else if (t == "shape") {
            l = shape(n);
        } else if (t == "text") {
            l = text(n);
        } else if (t == "image") {
            l = image(n);
        }
        if (!l)
            return nullptr;
        if (l->text && n.contains("name"))
            l->name = n.value("name").toString();
        l->visible = !n.value("hidden").toBool();
        if (n.value("locked").toBool())
            l->locks = Layer::LockAll;
        l->opacity = std::clamp(qRound(n.value("opacity").toDouble(1) * 255), 0, 255);
        bool same = true;
        l->blend = blendFrom(n.value("blend").toString(), &same);
        if (l->blend == BlendMode::PassThrough && !l->isGroup)
            l->blend = BlendMode::Normal;
        if (!same)
            note("The blend mode “" + n.value("blend").toString() + "” doesn't exist here, the nearest one is used.");
        if (n.contains("clip")) {
            const QPainterPath clip = path(n.value("clip"), true);
            const QRectF all(QPointF(0, 0), QSizeF(m_size));
            if (!(clip.elementCount() == 5 && clip.contains(all))) // (the whole page: nothing to cut)
                l->vmask = VectorMask::make(vectorPath(clip), false);
        }
        if (n.contains("mask")) {
            const QJsonObject m = n.value("mask").toObject();
            QPoint at;
            const QImage img = laid(picture(m.value("image").toObject()), placed(m.value("m")), &at);
            LayerMask mask;
            mask.defaultColor = 0;
            mask.offset = at;
            if (img.isNull()) {
                mask.image = QImage(1, 1, QImage::Format_Grayscale8);
                mask.image.fill(0);
            } else {
                mask.image = QImage(img.size(), QImage::Format_Grayscale8);
                for (int y = 0; y < img.height(); ++y) {
                    const QRgb* s = reinterpret_cast<const QRgb*>(img.constScanLine(y));
                    for (int x = 0; x < img.width(); ++x)
                        mask.image.scanLine(y)[x] = uchar(qGray(s[x]));
                }
            }
            l->mask = mask;
        }
        effects(l.get(), n.value("fx").toArray());
        return l;
    }

    void effects(Layer* l, const QJsonArray& fx)
    {
        if (fx.isEmpty())
            return;
        auto style = std::make_shared<LayerStyle>();
        for (const QJsonValue& v : fx) {
            const QJsonObject e = v.toObject();
            const QString kind = e.value("k").toString();
            const auto px = [&](const char* key) { return std::clamp(qRound(e.value(QLatin1String(key)).toDouble() * k), 0, 5000); };
            const auto percent = [&](const char* key) { return std::clamp(qRound(e.value(QLatin1String(key)).toDouble(1) * 100), 0, 100); };
            bool same = true;
            const bool own = !e.value("blend").toString().isEmpty();
            const BlendMode blend = blendFrom(e.value("blend").toString(), &same);
            const auto shadow = [&](bool inner) {
                ShadowFx s;
                s.on = true;
                s.blend = own ? blend : inner ? BlendMode::Normal : BlendMode::Normal;
                s.color = color(e.value("c").toObject());
                s.opacity = percent("opacity");
                s.angle = std::remainder(e.value("angle").toDouble(120), 360.0);
                s.globalLight = false;
                s.distance = px("distance");
                s.spread = std::clamp(e.value("spread").toInt(), 0, 100);
                s.size = px("size");
                return s;
            };
            const auto glow = [&] {
                GlowFx g;
                g.on = true;
                g.blend = own ? blend : BlendMode::Normal;
                g.color = color(e.value("c").toObject());
                g.opacity = percent("opacity");
                g.size = px("size");
                g.spread = std::clamp(e.value("spread").toInt(), 0, 100);
                return g;
            };
            if (kind == "dropshadow") {
                if (style->dropShadow.on)
                    style->moreDropShadows.push_back(shadow(false));
                else
                    style->dropShadow = shadow(false);
            } else if (kind == "innershadow") {
                if (style->innerShadow.on)
                    style->moreInnerShadows.push_back(shadow(true));
                else
                    style->innerShadow = shadow(true);
            } else if (kind == "outerglow") {
                style->outerGlow = glow();
            } else if (kind == "innerglow") {
                style->innerGlow = glow();
            } else if (kind == "stroke") {
                StrokeFx s;
                s.on = true;
                s.size = std::max(1, px("size"));
                const QString a = e.value("align").toString();
                s.position = a == "inside" ? 1 : a == "center" ? 2 : 0;
                s.opacity = percent("opacity");
                s.fill.color = color(e.value("c").toObject());
                if (style->stroke.on)
                    style->moreStrokes.push_back(s);
                else
                    style->stroke = s;
            } else if (kind == "bevel") {
                BevelFx& b = style->bevel;
                b.on = true;
                b.style = e.value("inner").toBool(true) ? 1 : 0;
                b.size = px("size");
                b.depth = std::clamp(qRound(e.value("depth").toDouble(1) * 100), 1, 1000);
                b.angle = std::remainder(e.value("angle").toDouble(120), 360.0);
                b.globalLight = false;
                b.highlightColor = color(e.value("light").toObject());
                b.highlightOpacity = percent("lightopacity");
                b.shadowColor = color(e.value("shade").toObject());
                b.shadowOpacity = percent("shadeopacity");
            } else if (kind == "coloroverlay" || kind == "gradientoverlay") {
                OverlayFx o;
                o.on = true;
                o.blend = blend;
                o.opacity = percent("opacity");
                if (kind == "coloroverlay") {
                    o.fill.color = color(e.value("c").toObject());
                    style->colorOverlay = o;
                } else if (gradient(e.value("g").toObject(), QRectF(QRect(l->offset, l->image.size())), o.fill)) {
                    style->gradientOverlay = o;
                } else {
                    note("Some gradient effects could not be kept.");
                }
            }
        }
        l->style = style;
    }
};

void Builder::threads(const QJsonArray& pages, double dpi)
{
    k = dpi / m_unit;
    m_dpi = dpi;
    struct Frame {
        QJsonObject node;
        QString own, after;
        int column;
    };
    QHash<QString, std::vector<Frame>> stories;
    const std::function<void(const QJsonArray&, int)> walk = [&](const QJsonArray& nodes, int depth) {
        for (const QJsonValue& v : nodes) {
            const QJsonObject n = v.toObject(), t = n.value("thread").toObject();
            if (!t.isEmpty()) {
                std::vector<Frame>& s = stories[t.value("story").toString()];
                const Frame f{n, t.value("frame").toString(), t.value("after").toString(), t.value("column").toInt()};
                // (a frame across two pages, or on a master page, turns up on each)
                if (std::none_of(s.begin(), s.end(), [&](const Frame& o) { return o.own == f.own && o.column == f.column; }))
                    s.push_back(f);
            }
            if (depth < 200)
                walk(n.value("kids").toArray(), depth + 1);
        }
    };
    for (const QJsonValue& p : pages)
        walk(p.toObject().value("nodes").toArray(), 0);
    for (std::vector<Frame>& s : stories) {
        // In the order they follow each other.
        std::vector<Frame> order;
        QString last;
        while (!s.empty()) {
            auto it = std::find_if(s.begin(), s.end(), [&](const Frame& f) { return f.after == last && !(last.isEmpty() && !order.empty()); });
            if (it == s.end())
                it = s.begin(); // (frames on the pasteboard are left out, so a link can be missing)
            last = it->own;
            for (size_t i = 0; i < s.size();)
                if (s[i].own == last) {
                    order.push_back(s[i]);
                    s.erase(s.begin() + qsizetype(i));
                } else {
                    ++i;
                }
        }
        TextData rest = words(order.front().node.value("paras").toArray());
        for (const Frame& f : order) {
            const QJsonArray box = f.node.value("box").toArray();
            rest.boxText = true;
            rest.box = QSizeF(std::max(1.0, box.at(0).toDouble() * k), std::max(1.0, box.at(1).toDouble() * k));
            m_parts.insert(f.own + "/" + QString::number(f.column), rest.text.isEmpty() ? TextData() : fits(rest, dpi));
        }
    }
}

} // namespace

bool DocReader::available()
{
    static const bool yes = QFileInfo(helperPath()).isExecutable();
    return yes;
}

bool DocReader::run(const QString& command, const QString& path, const QString& folder, QString* why, QByteArray* answer)
{
    QProcess p;
    p.setWorkingDirectory(folder);
    p.start(helperPath(), {command, QFileInfo(path).absoluteFilePath(), folder});
    if (!p.waitForStarted(20000)) {
        if (why)
            *why = "The part of the program that reads this kind of file is missing. Please install PhotoEditorPlus again.";
        return false;
    }
    if (!p.waitForFinished(command == "preview" ? 20000 : 600000)) {
        p.kill();
        p.waitForFinished(3000);
        if (why)
            *why = "Reading this file took too long.";
        return false;
    }
    if (p.exitStatus() != QProcess::NormalExit || p.exitCode() != 0) {
        if (why) {
            *why = QString::fromUtf8(p.readAllStandardError()).trimmed().left(2000);
            if (why->isEmpty() || p.exitStatus() != QProcess::NormalExit)
                *why = "This file is damaged, or too big to be read here.";
        }
        return false;
    }
    if (answer)
        *answer = p.readAllStandardOutput();
    return true;
}

QImage DocReader::preview(const QString& path)
{
    const QTemporaryDir dir;
    QByteArray name;
    if (!available() || !dir.isValid() || !run("preview", path, dir.path(), nullptr, &name))
        return QImage();
    return QImage(dir.filePath(QString::fromUtf8(name.trimmed())));
}

QByteArray DocReader::epsAsPdf(const QString& path, QString* why, QStringList* notes)
{
    const QTemporaryDir dir;
    if (!dir.isValid() || !run("read", path, dir.path(), why))
        return QByteArray();
    if (QFile w(dir.filePath("warnings.txt")); notes && w.open(QIODevice::ReadOnly))
        *notes = QString::fromUtf8(w.readAll()).split('\n', Qt::SkipEmptyParts);
    QFile f(dir.filePath("drawing.pdf"));
    if (!f.open(QIODevice::ReadOnly)) {
        if (why)
            *why = "This EPS file could not be drawn.";
        return QByteArray();
    }
    return f.readAll();
}

Document* DocReader::readEps(const QString& path, QString* error, QObject* parent)
{
    QString why;
    QStringList notes;
    QImage img;
    double dpi = 72;
    const QByteArray data = epsAsPdf(path, &why, &notes);
    if (!data.isEmpty()) {
        const auto pdf = Pdf::available() ? Pdf::open(data, {}, nullptr) : nullptr;
        if (pdf && pdf->pages() > 0) {
            const QSizeF inches = pdf->size(0) / 72;
            dpi = std::max(1.0, std::floor(std::min(300.0, 10000 / std::max({inches.width(), inches.height(), 0.01}))));
            img = pdf->render(0, dpi, Qt::transparent);
            if (!notes.isEmpty())
                notes = QStringList("Some parts of this EPS file use PostScript that isn't supported and may be missing.");
        }
        why = "This EPS file could not be drawn.";
    }
    if (img.isNull()) {
        // The small picture EPS files for Windows carry along.
        img = preview(path);
        notes = QStringList("This EPS file could not be drawn, so only the small preview in it came in.");
        dpi = 72;
    }
    if (img.isNull()) {
        if (error)
            *error = why;
        return nullptr;
    }
    auto doc = std::make_unique<Document>(img.size(), parent);
    doc->setDpi(dpi);
    const LayerPtr l = Layer::createPixelLayer("Layer 1", img.convertToFormat(QImage::Format_ARGB32_Premultiplied));
    doc->root()->addChild(l);
    doc->setActiveLayer(l.get());
    doc->loadWarnings() << notes;
    doc->refresh();
    return doc.release();
}

Document* DocReader::read(const QString& path, QString* error, QObject* parent)
{
    const auto fail = [&](const QString& why) -> Document* {
        if (error)
            *error = why;
        return nullptr;
    };
    const QTemporaryDir dir;
    QString why;
    if (!dir.isValid())
        return fail("There is no room to unpack this file.");
    if (!run("read", path, dir.path(), &why))
        return fail(why);
    QFile f(dir.filePath("drawing.json"));
    if (!f.open(QIODevice::ReadOnly))
        return fail("This file could not be read.");
    const QJsonObject top = QJsonDocument::fromJson(f.readAll()).object();
    f.close();
    const QJsonArray pages = top.value("pages").toArray();
    if (pages.isEmpty())
        return fail("This file holds no pages.");

    // Files that count in points get the resolution of print, less when that would be huge.
    const double unit = top.value("unit").toDouble(72);
    double dpi = unit;
    if (!top.value("pixels").toBool()) {
        double longest = 1, area = 0;
        for (const QJsonValue& p : pages) {
            const double w = p.toObject().value("w").toDouble() / unit, h = p.toObject().value("h").toDouble() / unit;
            longest = std::max({longest, w, h});
            area += w * h;
        }
        dpi = std::min(300.0, 10000 / longest);
        if (area * dpi * dpi > 250e6)
            dpi = std::max(std::min(dpi, 100.0), std::sqrt(250e6 / area));
        dpi = std::max(1.0, std::floor(dpi));
    }

    Builder b(top, dir.path());
    b.threads(pages, dpi);
    auto set = std::make_shared<PageSet>();
    set->facing = top.value("facing").toBool();
    set->cover = top.value("cover").toBool(true);
    std::unique_ptr<Document> doc;
    for (const QJsonValue& v : pages) {
        std::unique_ptr<Document> d = b.page(v.toObject(), dpi);
        if (!d) {
            b.note("A page is too big to be opened here and was left out.");
            continue;
        }
        if (d->root()->children.empty())
            d->root()->addChild(Layer::createPixelLayer("Layer 1", QImage(), {}));
        auto page = std::make_shared<DocPage>();
        page->id = quint64(set->pages.size()) + 1;
        page->size = d->size();
        page->dpi = dpi;
        page->activePath = {int(d->root()->children.size()) - 1};
        page->setTree(d->root()->shallowClone());
        DocPage::Extras extras;
        extras.guides = d->guides();
        page->setExtras(extras);
        set->pages.push_back(page);
        if (!doc)
            doc = std::move(d);
    }
    if (!doc)
        return fail("The pages of this file are too big to be opened here.");
    doc->setActiveLayer(doc->root()->children.back().get());
    if (set->pages.size() > 1)
        doc->adoptPages(set, set->pages.front()->id);
    for (const QJsonValue& w : top.value("warnings").toArray())
        doc->loadWarnings() << w.toString();
    doc->loadWarnings() << b.notes;
    doc->setParent(parent);
    doc->refresh();
    return doc.release();
}
