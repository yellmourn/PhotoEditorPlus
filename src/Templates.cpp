#include "Templates.h"

#include "Document.h"
#include "Layer.h"
#include "LayerStyle.h"
#include "PsdFormat.h"
#include "TextEngine.h"
#include "VectorPath.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QPainterPath>
#include <QStandardPaths>

#include <cmath>
#include <functional>

namespace Templates {
namespace {

const QJsonObject& catalog()
{
    static const QJsonObject o = [] {
        QFile f(":/templates/templates.json");
        QJsonParseError e;
        QJsonObject r;
        if (f.open(QIODevice::ReadOnly)) {
            r = QJsonDocument::fromJson(f.readAll(), &e).object();
            if (e.error)
                qWarning("templates.json: %s at %d", qPrintable(e.errorString()), int(e.offset));
        }
        return r;
    }();
    return o;
}

QColor colorOf(const QJsonValue& v)
{
    return QColor(v.toString("#000000"));
}

// "#rrggbb", or ["#from", "#to", angle] / ["#from", "#to", "radial"].
FillData fillOf(const QJsonValue& v)
{
    FillData f;
    if (!v.isArray()) {
        f.color = colorOf(v);
        return f;
    }
    const QJsonArray a = v.toArray();
    f.type = FillData::Gradient;
    f.alignLayer = false; // (the designs are drawn for gradients across the canvas)
    f.stops = {{0.0, colorOf(a.at(0))}, {1.0, colorOf(a.at(1))}};
    if (a.at(2).isString())
        f.gradientStyle = 1;
    else
        f.angle = a.at(2).toDouble(90);
    return f;
}

QRectF boxOf(const QJsonObject& o, double k)
{
    const QJsonArray b = o["b"].toArray();
    return QRectF(b.at(0).toDouble() * k, b.at(1).toDouble() * k, b.at(2).toDouble() * k, b.at(3).toDouble() * k);
}

// A path in the usual M / L / C / Q / Z notation, absolute coordinates separated by spaces.
QPainterPath pathOf(const QString& d, double k)
{
    QPainterPath p;
    const QStringList t = d.split(' ', Qt::SkipEmptyParts);
    int i = 0;
    auto num = [&] { return i < t.size() ? t[i++].toDouble() * k : 0.0; };
    auto pt = [&] { const double x = num(); const double y = num(); return QPointF(x, y); };
    while (i < t.size()) {
        const QString c = t[i++];
        if (c == "M") p.moveTo(pt());
        else if (c == "L") p.lineTo(pt());
        else if (c == "C") { const QPointF a = pt(), b = pt(), e = pt(); p.cubicTo(a, b, e); }
        else if (c == "Q") { const QPointF a = pt(), e = pt(); p.quadTo(a, e); }
        else if (c == "Z") p.closeSubpath();
    }
    return p;
}

// A calm stand-in picture in the design's colours: shows how the layout works until a real photo goes in.
QImage standIn(const QSize& size, const QColor& a, const QColor& b, const QString& kind)
{
    QImage img(size, QImage::Format_ARGB32_Premultiplied);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    const double w = size.width(), h = size.height(), m = std::min(w, h);
    auto mix = [&](double t, int alpha = 255) {
        return QColor(int(a.red() + (b.red() - a.red()) * t), int(a.green() + (b.green() - a.green()) * t),
                      int(a.blue() + (b.blue() - a.blue()) * t), alpha);
    };
    QLinearGradient sky(0, 0, 0, h);
    sky.setColorAt(0, a);
    sky.setColorAt(1, b);
    p.fillRect(img.rect(), sky);
    p.setPen(Qt::NoPen);
    if (kind == "leaves") {
        for (int i = 0; i < 26; ++i) {
            const double x = std::fmod(i * 0.618034, 1.0) * w, y = std::fmod(i * 0.381966 + 0.13 * i, 1.0) * h;
            const double s = m * (0.18 + 0.12 * std::fmod(i * 0.77, 1.0));
            p.save();
            p.translate(x, y);
            p.rotate(i * 47);
            QPainterPath leaf;
            leaf.moveTo(-s, 0);
            leaf.quadTo(0, -s * 0.6, s, 0);
            leaf.quadTo(0, s * 0.6, -s, 0);
            p.setBrush(i % 3 ? mix(0.2 + 0.6 * std::fmod(i * 0.41, 1.0), 150) : QColor(255, 255, 255, 40));
            p.drawPath(leaf);
            p.restore();
        }
    } else if (kind == "lights") {
        for (int i = 0; i < 40; ++i) {
            const double x = std::fmod(i * 0.618034, 1.0) * w, y = std::fmod(i * 0.754878, 1.0) * h;
            const double s = m * (0.03 + 0.11 * std::fmod(i * 0.569, 1.0));
            p.setBrush(QColor(255, 255, 255, 18 + (i * 37) % 60));
            p.drawEllipse(QPointF(x, y), s, s);
        }
    } else if (kind == "person") {
        p.setBrush(QColor(255, 255, 255, 38));
        p.drawEllipse(QPointF(w * 0.5, h * 0.45), m * 0.46, m * 0.46);
        p.setBrush(mix(0.15).darker(135));
        QPainterPath body;
        body.moveTo(w * 0.5 - m * 0.40, h + 2);
        body.cubicTo(w * 0.5 - m * 0.38, h - m * 0.30, w * 0.5 - m * 0.12, h - m * 0.30, w * 0.5 - m * 0.10, h - m * 0.40);
        body.lineTo(w * 0.5 + m * 0.10, h - m * 0.40);
        body.cubicTo(w * 0.5 + m * 0.12, h - m * 0.30, w * 0.5 + m * 0.38, h - m * 0.30, w * 0.5 + m * 0.40, h + 2);
        body.closeSubpath();
        p.drawPath(body);
        p.drawEllipse(QPointF(w * 0.5, h - m * 0.55), m * 0.165, m * 0.205);
    } else { // hills
        p.setBrush(QColor(255, 255, 255, 150));
        p.drawEllipse(QPointF(w * 0.68, h * 0.34), m * 0.11, m * 0.11);
        for (int layer = 0; layer < 4; ++layer) {
            QPainterPath hill;
            const double base = h * (0.52 + 0.13 * layer);
            hill.moveTo(0, h);
            for (int i = 0; i <= 60; ++i) {
                const double x = w * i / 60.0, u = double(i) / 60 * w / m;
                hill.lineTo(x, base - m * (0.09 * std::sin(u * (3.1 + layer) + layer * 2.1) + 0.045 * std::sin(u * 7.3 + layer * 4.0)));
            }
            hill.lineTo(w, h);
            hill.closeSubpath();
            p.setBrush(mix(0.75 - 0.2 * layer).darker(108 + layer * 22));
            p.drawPath(hill);
        }
    }
    return img;
}

struct Maker {
    Document* doc;
    double k, dpi;

    void common(Layer* l, const QJsonObject& o) const
    {
        if (o.contains("n"))
            l->name = o["n"].toString();
        if (o.contains("o"))
            l->opacity = qRound(o["o"].toDouble() * 2.55);
        const QString blend = o["blend"].toString();
        if (blend == "multiply")
            l->blend = BlendMode::Multiply;
        else if (blend == "screen")
            l->blend = BlendMode::Screen;
        else if (blend == "overlay")
            l->blend = BlendMode::Overlay;
        if (o.contains("shadow")) { // [distance, size, opacity %]
            const QJsonArray a = o["shadow"].toArray();
            LayerStyle s;
            s.dropShadow.on = true;
            s.dropShadow.distance = qRound(a.at(0).toDouble() * k);
            s.dropShadow.size = qRound(a.at(1).toDouble() * k);
            s.dropShadow.opacity = a.at(2).toInt(35);
            l->style = std::make_shared<const LayerStyle>(s);
        }
    }

    LayerPtr shape(const QJsonObject& o) const
    {
        const QString kind = o["k"].toString();
        auto l = Layer::createPixelLayer("Shape", QImage());
        ShapeData d;
        d.fill = fillOf(o["f"]);
        const QRectF b = boxOf(o, k);
        d.box = b;
        if (kind == "rect") {
            d.kind = 1;
            d.radius = o["r"].toDouble() * k;
            d.path = Shapes::rectangle(b, d.radius);
        } else if (kind == "ellipse") {
            d.kind = 2;
            d.path = Shapes::ellipse(b);
        } else if (kind == "poly") {
            d.kind = 4;
            d.sides = o["sides"].toInt(5);
            d.starRatio = o["star"].toDouble(100);
            d.path = Shapes::polygon(b, d.sides, d.starRatio);
        } else if (kind == "line") {
            const QJsonArray a = o["b"].toArray();
            d.path = Shapes::line(QPointF(a.at(0).toDouble() * k, a.at(1).toDouble() * k),
                                  QPointF(a.at(2).toDouble() * k, a.at(3).toDouble() * k), o["w"].toDouble(3) * k);
        } else if (kind == "custom") {
            d.path = Shapes::custom(std::max(0, int(Shapes::customNames().indexOf(o["shape"].toString()))), b);
        } else if (kind == "dots") { // rows of dots in the box
            QPainterPath p;
            const double step = o["step"].toDouble(20) * k, r = o["size"].toDouble(4) * k / 2;
            for (double y = b.top() + r; y <= b.bottom(); y += step)
                for (double x = b.left() + r; x <= b.right(); x += step)
                    p.addEllipse(QPointF(x, y), r, r);
            d.path = VectorPath::fromPainterPath(p);
        } else if (kind == "rays") { // sunburst from the middle of the box
            QPainterPath p;
            const int n = o["count"].toInt(16);
            const double r = std::hypot(b.width(), b.height()) / 2;
            for (int i = 0; i < n; ++i) {
                const double a0 = 2 * 3.14159265358979 * i / n, a1 = a0 + 3.14159265358979 / n;
                p.moveTo(b.center());
                p.lineTo(b.center() + QPointF(std::cos(a0), std::sin(a0)) * r);
                p.lineTo(b.center() + QPointF(std::cos(a1), std::sin(a1)) * r);
                p.closeSubpath();
            }
            d.path = VectorPath::fromPainterPath(p);
        } else {
            d.path = VectorPath::fromPainterPath(pathOf(o["d"].toString(), k));
        }
        if (o.contains("rot")) {
            const QPointF c = d.path.bounds().center();
            d.path.transform(QTransform().translate(c.x(), c.y()).rotate(o["rot"].toDouble()).translate(-c.x(), -c.y()));
            d.kind = 0;
        }
        if (o.contains("s")) { // ["#colour", width]
            const QJsonArray s = o["s"].toArray();
            d.stroke.enabled = true;
            d.stroke.color = colorOf(s.at(0));
            d.stroke.width = s.at(1).toDouble() * k;
            d.stroke.align = 0;
            if (s.size() > 2)
                d.stroke.dash = {s.at(2).toDouble(), s.at(2).toDouble()};
        }
        if (!o.contains("f"))
            d.fillEnabled = false;
        Shapes::render(l.get(), d, doc->size());
        return l;
    }

    LayerPtr text(const QJsonObject& o) const
    {
        TextData d;
        CharStyle s;
        s.family = o["font"].toString("Poppins");
        s.style = o["st"].toString("Regular");
        s.size = o["sz"].toDouble(40) * k * 72 / dpi;
        s.leading = o["ld"].toDouble() * k * 72 / dpi;
        s.tracking = o["tr"].toInt();
        s.color = colorOf(o["c"]);
        s.allCaps = o["caps"].toInt();
        const QString t = o["t"].toString();
        d.boxText = true;
        const QRectF b = boxOf(o, k);
        d.box = b.size();
        d.typingStyle = s;
        d.insert(0, t, s);
        const QString al = o["al"].toString("l");
        d.applyPara(0, int(t.size()), [&](ParaStyle& p) { p.align = al == "c" ? 1 : al == "r" ? 2 : 0; });
        d.normalize();
        const QPointF c(b.width() / 2, b.height() / 2);
        d.transform = QTransform().translate(b.x() + c.x(), b.y() + c.y()).rotate(o["rot"].toDouble()).translate(-c.x(), -c.y());
        d.transform = QTransform::fromTranslate(0, TextLayout(d, dpi).boxLift()) * d.transform; // (designs count from the line's top)
        const TextRaster r = TextEngine::rasterize(d, dpi);
        d.rasterOffset = r.offset;
        auto l = Layer::createPixelLayer(d.layerName(), r.image, r.offset);
        l->text = std::make_shared<const TextData>(d);
        return l;
    }

    LayerPtr photo(const QJsonObject& o) const
    {
        const QRect r = boxOf(o, k).toAlignedRect();
        const QJsonArray f = o["f"].toArray();
        auto l = Layer::createPixelLayer("Your photo", standIn(r.size(), colorOf(f.at(0)), colorOf(f.at(1)), o["art"].toString("hills")),
                                         r.topLeft());
        const double radius = o["r"].toDouble() * k;
        l->frameRect = r;
        if (o["round"].toInt() || radius > 0) {
            l->frameShape = 3;
            l->vmask = VectorMask::make(o["round"].toInt() ? Shapes::ellipse(r) : Shapes::rectangle(r, radius), false);
        } else {
            l->frameShape = 1;
            QImage m(r.size(), QImage::Format_Grayscale8);
            m.fill(255);
            l->mask.image = m;
            l->mask.offset = r.topLeft();
            l->mask.defaultColor = 0;
        }
        return l;
    }

    void add(Layer* parent, const QJsonArray& items) const
    {
        for (const QJsonValue& v : items) {
            const QJsonObject o = v.toObject();
            const QString kind = o["k"].toString();
            LayerPtr l;
            if (kind == "group") {
                l = Layer::createGroup("Group");
                l->expanded = false;
                parent->addChild(l);
                add(l.get(), o["items"].toArray());
            } else {
                l = kind == "text" ? text(o) : kind == "photo" ? photo(o) : shape(o);
                parent->addChild(l);
            }
            common(l.get(), o);
        }
    }
};

QString sizeText(const QSize& s, double dpi)
{
    if (dpi < 150)
        return QString("%1 × %2 px").arg(s.width()).arg(s.height());
    auto in = [dpi](int px) { return QString::number(px / dpi, 'g', 4); };
    return QString("%1 × %2 in").arg(in(s.width()), in(s.height()));
}

Info infoOf(const QJsonObject& o)
{
    Info t;
    t.id = o["id"].toString();
    t.name = o["name"].toString();
    t.category = o["cat"].toString();
    t.about = o["about"].toString();
    const double k = o["scale"].toDouble(1);
    t.size = QSize(qRound(o["w"].toDouble() * k), qRound(o["h"].toDouble() * k));
    t.dpi = o["dpi"].toDouble(72);
    t.sizeText = sizeText(t.size, t.dpi);
    return t;
}

QString previewFile(const QString& psd) { return psd.chopped(4) + ".png"; }

QString safeName(const QString& name)
{
    QString s = name.trimmed();
    for (QChar& c : s)
        if (QString("\\/:*?\"<>|").contains(c) || c < QChar(32))
            c = '-';
    while (s.endsWith('.') || s.endsWith(' '))
        s.chop(1);
    return s.left(80);
}

} // namespace

void loadFonts()
{
    static bool done = false;
    if (done)
        return;
    done = true;
    const QDir d(":/templates/fonts");
    for (const QString& f : d.entryList({"*.ttf"}, QDir::Files))
        QFontDatabase::addApplicationFont(d.filePath(f));
}

QStringList categories()
{
    QStringList l;
    for (const QJsonValue& v : catalog()["templates"].toArray())
        if (const QString c = v.toObject()["cat"].toString(); !l.contains(c))
            l << c;
    return l;
}

QString ownFolder()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/Templates";
}

std::vector<Info> all()
{
    std::vector<Info> l;
    const QDir d(ownFolder());
    for (const QFileInfo& f : d.entryInfoList({"*.psd"}, QDir::Files, QDir::Time)) {
        Info t;
        t.id = f.fileName();
        t.name = f.completeBaseName();
        t.category = "My Templates";
        t.own = true;
        const QImage p(previewFile(f.absoluteFilePath()));
        t.size = QSize(p.text("width").toInt(), p.text("height").toInt());
        t.dpi = p.text("dpi").toDouble();
        t.sizeText = t.size.isEmpty() ? QString() : sizeText(t.size, t.dpi);
        l.push_back(t);
    }
    for (const QJsonValue& v : catalog()["templates"].toArray())
        l.push_back(infoOf(v.toObject()));
    return l;
}

QImage preview(const Info& t)
{
    if (t.own)
        return QImage(previewFile(ownFolder() + "/" + t.id));
    return QImage(":/templates/previews/" + t.id + ".jpg");
}

Document* create(const Info& t, QString* error, QObject* parent)
{
    if (t.own) {
        Document* doc = Document::load(ownFolder() + "/" + t.id, error, parent);
        if (doc) {
            doc->setFilePath(QString()); // a new document, not the template itself
            doc->setUntitledName(t.name);
        }
        return doc;
    }
    for (const QJsonValue& v : catalog()["templates"].toArray()) {
        const QJsonObject o = v.toObject();
        if (o["id"].toString() != t.id)
            continue;
        loadFonts();
        Document* doc = Document::createBlank(t.size.width(), t.size.height(), colorOf(o["bg"]), t.dpi, t.name, parent);
        if (!doc)
            break;
        Maker{doc, o["scale"].toDouble(1), t.dpi}.add(doc->root(), o["items"].toArray());
        doc->setActiveLayer(doc->root()->children.back().get());
        doc->refresh();
        doc->resetHistory("New from Template");
        return doc;
    }
    if (error)
        *error = "There isn't enough memory to open this template.";
    return nullptr;
}

bool saveOwn(Document* doc, const QString& name, QString* error)
{
    const QString safe = safeName(name);
    if (safe.isEmpty()) {
        if (error)
            *error = "Type a name for the template.";
        return false;
    }
    QDir().mkpath(ownFolder());
    const QString path = ownFolder() + "/" + safe + ".psd";
    if (!Psd::write(*doc, path, error))
        return false;
    QImage p = doc->composite8().scaled(480, 480, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    p.setText("width", QString::number(doc->size().width()));
    p.setText("height", QString::number(doc->size().height()));
    p.setText("dpi", QString::number(doc->dpi()));
    p.save(previewFile(path));
    return true;
}

bool removeOwn(const Info& t)
{
    if (!t.own || t.id.contains('/') || t.id.contains('\\'))
        return false;
    const QString path = ownFolder() + "/" + t.id;
    QFile::remove(previewFile(path));
    return QFile::remove(path);
}

} // namespace Templates
