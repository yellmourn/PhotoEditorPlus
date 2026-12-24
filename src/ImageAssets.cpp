#include "ImageAssets.h"

#include "Document.h"
#include "ExportFiles.h"
#include "ImageOps.h"
#include "Layer.h"
#include "LayerStyle.h"
#include "TextEngine.h"
#include "VectorPath.h"
#include "tools/TextTool.h"

#include <QBuffer>
#include <QCryptographicHash>
#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QPainter>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTimer>

#include <algorithm>
#include <cmath>

namespace ImageAssets {

namespace {
// Splits "a.png + b.jpg, c.gif" at the plus signs and commas.
QStringList parts(const QString& name)
{
    QStringList out;
    for (const QString& p : name.split(QRegularExpression("\\s*[+,]\\s*"), Qt::SkipEmptyParts))
        out << p.trimmed();
    return out;
}

double pixels(const QString& number, const QString& unit, double dpi)
{
    if (number == "?" || number.isEmpty())
        return 0;
    const double v = number.toDouble();
    return unit == "in" ? v * dpi : unit == "cm" ? v * dpi / 2.54 : unit == "mm" ? v * dpi / 25.4 : v;
}

// "folder/sub/name" without anything that leads out of the assets folder.
QString cleanFolder(const QString& path)
{
    QStringList out;
    for (const QString& p : path.split(QRegularExpression("[/\\\\]"), Qt::SkipEmptyParts))
        if (p.trimmed() != "." && p.trimmed() != "..")
            out << ExportFiles::safeName(p);
    return out.join('/');
}

QByteArray assetKey(const Asset& a)
{
    return QString("%1|%2|%3|%4|%5|%6").arg(a.path()).arg(a.scale).arg(a.quality).arg(a.bits).arg(a.size.width()).arg(a.size.height()).toUtf8();
}

const char* kSize = "(?:(\\d+(?:\\.\\d+)?)\\s*%\\s*|(\\?|\\d+(?:\\.\\d+)?)\\s*(px|in|cm|mm)?\\s*x\\s*(\\?|\\d+(?:\\.\\d+)?)\\s*(px|in|cm|mm)?\\s+)?";
} // namespace

std::vector<Asset> parse(const QString& layerName, double dpi)
{
    static const QRegularExpression re(QString("^") + kSize + "(.+)\\.(png|jpe?g|gif|svg|webp)(?:-?(\\d+)(%)?)?$",
                                       QRegularExpression::CaseInsensitiveOption);
    std::vector<Asset> out;
    for (const QString& p : parts(layerName)) {
        const QRegularExpressionMatch m = re.match(p);
        if (!m.hasMatch())
            continue;
        Asset a;
        if (!m.captured(1).isEmpty())
            a.scale = std::clamp(m.captured(1).toDouble() / 100, 0.01, 20.0);
        a.size = QSizeF(pixels(m.captured(2), m.captured(3).toLower(), dpi), pixels(m.captured(4), m.captured(5).toLower(), dpi));
        const QString path = m.captured(6).trimmed(), ext = m.captured(7).toLower();
        const int slash = std::max(path.lastIndexOf('/'), path.lastIndexOf('\\'));
        a.folder = slash > 0 ? cleanFolder(path.left(slash)) : QString();
        const QString name = path.mid(slash + 1);
        if (name.trimmed().isEmpty() || name.trimmed() == "." || name.trimmed() == "..")
            continue;
        a.file = ExportFiles::safeName(name) + "." + ext;
        a.format = ext == "jpeg" ? "jpg" : ext;
        if (const int n = m.captured(8).toInt(); n > 0) {
            if (a.format == "png")
                a.bits = n == 8 || n == 24 ? n : 32;
            else // "jpg8" means 8 out of 10, "jpg80%" or "jpg80" a percentage
                a.quality = std::clamp(m.captured(9).isEmpty() && n <= 10 ? n * 10 : n, 1, 100);
        }
        out.push_back(a);
    }
    return out;
}

std::vector<Asset> assetsFor(const Document* doc, const Layer* layer)
{
    std::vector<Asset> own = parse(layer->name, doc->dpi());
    if (own.empty())
        return own;
    // An empty layer called "default ..." adds folders, sizes and name endings to every picture.
    QString defaults;
    ImageOps::forEachLayer(doc->root(), [&](Layer* l) {
        if (l->name.startsWith("default ", Qt::CaseInsensitive))
            defaults = l->name.mid(8);
    });
    if (defaults.isEmpty())
        return own;
    static const QRegularExpression re(QString("^") + kSize + "(.*)$", QRegularExpression::CaseInsensitiveOption);
    std::vector<Asset> out;
    for (const QString& p : parts(defaults)) {
        const QRegularExpressionMatch m = re.match(p + (p.contains(' ') ? "" : " "));
        const QString rest = m.captured(6).trimmed();
        const int slash = std::max(rest.lastIndexOf('/'), rest.lastIndexOf('\\'));
        const QString folder = slash > 0 ? cleanFolder(rest.left(slash)) : QString(), suffix = rest.mid(slash + 1);
        for (Asset a : own) {
            if (a.scale == 1 && a.size.width() <= 0 && a.size.height() <= 0) { // the layer's own size comes first
                if (!m.captured(1).isEmpty())
                    a.scale = std::clamp(m.captured(1).toDouble() / 100, 0.01, 20.0);
                a.size = QSizeF(pixels(m.captured(2), m.captured(3).toLower(), doc->dpi()),
                                pixels(m.captured(4), m.captured(5).toLower(), doc->dpi()));
            }
            if (!folder.isEmpty())
                a.folder = a.folder.isEmpty() ? folder : folder + "/" + a.folder;
            if (!suffix.isEmpty()) {
                const int dot = a.file.lastIndexOf('.');
                a.file = a.file.left(dot) + ExportFiles::safeName(suffix) + a.file.mid(dot);
            }
            out.push_back(a);
        }
    }
    return out;
}

// ------------------------------------------------------------------ SVG

namespace {
QString pathData(const QPainterPath& path)
{
    QString s;
    auto pt = [](const QPainterPath::Element& e) {
        return QString("%1 %2").arg(QString::number(e.x, 'f', 2), QString::number(e.y, 'f', 2));
    };
    QPointF start, last;
    auto close = [&] { // a part that ends where it began is closed
        if (!s.isEmpty() && start == last)
            s += "Z";
    };
    for (int i = 0; i < path.elementCount(); ++i) {
        const auto e = path.elementAt(i);
        if (e.isMoveTo()) {
            close();
            s += "M" + pt(e);
            start = e;
        } else if (e.isLineTo()) {
            s += "L" + pt(e);
        } else if (e.isCurveTo() && i + 2 < path.elementCount()) {
            s += "C" + pt(e) + " " + pt(path.elementAt(i + 1)) + " " + pt(path.elementAt(i + 2));
            i += 2;
        }
        last = path.elementAt(i);
    }
    close();
    return s;
}

QString paint(const char* what, const QColor& c)
{
    QString s = QString(" %1=\"%2\"").arg(QLatin1String(what), c.name());
    if (c.alpha() < 255)
        s += QString(" %1-opacity=\"%2\"").arg(QLatin1String(what)).arg(c.alphaF(), 0, 'g', 3);
    return s;
}

QString svgNode(Document* doc, const Layer* l, int* ids, bool top)
{
    if (!top && !l->visible)
        return {};
    const bool plain = l->mask.isNull() && !(l->vmask && l->vmask->enabled) && !l->style && !l->clipped &&
                       (l->blend == BlendMode::Normal || l->blend == BlendMode::PassThrough);
    QString open = "<g";
    if (l->opacity < 255 && !top)
        open += QString(" opacity=\"%1\"").arg(l->opacity / 255.0, 0, 'g', 3);
    open += ">";
    if (plain && l->isGroup && !l->isArtboard()) {
        const bool simple = std::none_of(l->children.begin(), l->children.end(), [](const LayerPtr& c) { return c->clipped || c->adjustment; });
        if (simple) {
            QString s;
            for (const LayerPtr& c : l->children)
                s += svgNode(doc, c.get(), ids, false);
            return open + s + "</g>\n";
        }
    }
    if (plain && l->text) {
        QString s;
        for (const auto& [path, color] : TextEngine::outlines(TextTool::currentData(l), doc->dpi()))
            s += "<path d=\"" + pathData(path) + "\"" + paint("fill", color) + (path.fillRule() == Qt::OddEvenFill ? " fill-rule=\"evenodd\"" : "") + "/>";
        if (!s.isEmpty())
            return open + s + "</g>\n";
    }
    if (plain && l->shape) {
        const ShapeData sd = Shapes::current(*l);
        if (!sd.fillEnabled || sd.fill.type == FillData::Solid) {
            const QPainterPath path = sd.path.toPainterPath();
            const QString d = pathData(path), rule = path.fillRule() == Qt::OddEvenFill ? " fill-rule=\"evenodd\"" : "";
            QString fill = "<path d=\"" + d + "\"" + rule + (sd.fillEnabled ? paint("fill", sd.fill.color) : QString(" fill=\"none\"")) + "/>";
            if (!sd.stroke.enabled || sd.stroke.width <= 0)
                return open + fill + "</g>\n";
            // SVG strokes sit on the middle of the line: inside ones are cut to the shape, outside ones go below it.
            const StrokeStyle& st = sd.stroke;
            const bool center = st.align == 1;
            const char* caps[] = {"butt", "round", "square"};
            const char* joins[] = {"miter", "round", "bevel"};
            QString stroke = "<path d=\"" + d + "\" fill=\"none\"" + paint("stroke", st.color) +
                             QString(" stroke-width=\"%1\" stroke-linecap=\"%2\" stroke-linejoin=\"%3\"")
                                 .arg(st.width * (center ? 1 : 2)).arg(QLatin1String(caps[std::clamp(st.cap, 0, 2)]), QLatin1String(joins[std::clamp(st.join, 0, 2)]));
            if (!st.dash.isEmpty()) {
                QStringList dash;
                for (qreal v : st.dash)
                    dash << QString::number(v * st.width);
                stroke += " stroke-dasharray=\"" + dash.join(' ') + "\"";
            }
            if (st.align == 0) {
                const QString id = QString("inside%1").arg(++*ids);
                return open + "<clipPath id=\"" + id + "\"><path d=\"" + d + "\"" + (rule.isEmpty() ? QString() : QString(" clip-rule=\"evenodd\"")) +
                       "/></clipPath>" + fill + stroke + " clip-path=\"url(#" + id + ")\"/></g>\n";
            }
            if (center)
                return open + fill + stroke + "/></g>\n";
            if (sd.fillEnabled && sd.fill.color.alpha() == 255)
                return open + stroke + "/>" + fill + "</g>\n";
        }
    }
    // Everything else as pixels.
    const QImage page = l == doc->root() ? doc->composite8() : ExportFiles::renderAlone(doc, l, true);
    const QRect r = ExportFiles::visibleRect(page);
    if (r.isEmpty())
        return {};
    QByteArray png;
    QBuffer buf(&png);
    buf.open(QIODevice::WriteOnly);
    page.copy(r).save(&buf, "PNG");
    return QString("<image x=\"%1\" y=\"%2\" width=\"%3\" height=\"%4\" href=\"data:image/png;base64,").arg(r.x()).arg(r.y())
               .arg(r.width()).arg(r.height()) + QString::fromLatin1(png.toBase64()) + "\"/>\n";
}
} // namespace

QByteArray svg(Document* doc, const Layer* layer, bool whole)
{
    int ids = 0;
    const QString body = svgNode(doc, layer, &ids, true);
    if (body.isEmpty())
        return {};
    const QRect canvas(QPoint(0, 0), doc->size());
    QRect r = whole ? canvas : layer->isArtboard() ? layer->artboard : ExportFiles::visibleRect(ExportFiles::renderAlone(doc, layer, true));
    if (r.isEmpty())
        r = canvas;
    return (QString("<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"%3\" height=\"%4\" viewBox=\"%1 %2 %3 %4\">\n")
                .arg(r.x()).arg(r.y()).arg(r.width()).arg(r.height()) + body + "</svg>\n").toUtf8();
}

bool write(Document* doc, const Layer* layer, const Asset& a, const QString& path, QString* why)
{
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
        *why = "the folder can't be created";
        return false;
    }
    if (a.format == "svg") {
        const QByteArray data = svg(doc, layer, false);
        QFile f(path);
        if (data.isEmpty() || !f.open(QIODevice::WriteOnly) || f.write(data) != data.size()) {
            *why = data.isEmpty() ? QString("the layer is empty") : f.errorString();
            return false;
        }
        return true;
    }
    QImage img = ExportFiles::renderAlone(doc, layer, true);
    img = layer->isArtboard() ? img.copy(layer->artboard) : ExportFiles::trimmed(img);
    if (img.isNull()) {
        *why = "the layer is empty";
        return false;
    }
    QSizeF size(img.width() * a.scale, img.height() * a.scale);
    if (a.size.width() > 0 || a.size.height() > 0) {
        size = a.size;
        if (size.width() <= 0)
            size.setWidth(double(img.width()) * size.height() / img.height());
        if (size.height() <= 0)
            size.setHeight(double(img.height()) * size.width() / img.width());
    }
    const QSize out(std::clamp(int(std::lround(size.width())), 1, 30000), std::clamp(int(std::lround(size.height())), 1, 30000));
    if (out != img.size())
        img = img.scaled(out, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    if (a.format == "png" && a.bits != 32) {
        // 8: a palette (keeps see-through parts); 24: no transparency.
        if (a.bits == 24) {
            QImage flat(img.size(), QImage::Format_RGB32);
            flat.fill(Qt::white);
            QPainter p(&flat);
            p.drawImage(0, 0, img);
            p.end();
            img = flat;
        } else {
            img = img.convertToFormat(QImage::Format_ARGB32).convertToFormat(QImage::Format_Indexed8, Qt::DiffuseDither);
        }
        if (img.save(path, "PNG"))
            return true;
        *why = "the file can't be written";
        return false;
    }
    return ExportFiles::writeImage(img, path, a.quality, doc->dpi(), why);
}

QString folderFor(Document* doc)
{
    const QString dir = doc->isUntitled() ? QStandardPaths::writableLocation(QStandardPaths::DesktopLocation) : ExportFiles::docDir(doc);
    return QDir(dir).filePath(ExportFiles::safeName(ExportFiles::docBase(doc)) + "-assets");
}

bool enabled(const Document* doc) { return doc->meta().value("imageAssets").toBool(); }

void setEnabled(Document* doc, bool on)
{
    if (on)
        doc->meta()["imageAssets"] = true;
    else
        doc->meta().remove("imageAssets");
    doc->setModified(true);
    if (on)
        Watcher::of(doc)->start();
}

// ------------------------------------------------------------------ watching

Watcher::Watcher(Document* doc) : QObject(doc), m_doc(doc), m_timer(new QTimer(this))
{
    m_timer->setSingleShot(true);
    connect(m_timer, &QTimer::timeout, this, [this] {
        if (!enabled(m_doc))
            return;
        if (QGuiApplication::mouseButtons() != Qt::NoButton) { // not in the middle of a brush stroke
            m_timer->start(700);
            return;
        }
        // One picture at a time, so the app never stops for long.
        if (step()) {
            m_timer->start(30);
        } else if (m_count) {
            emit m_doc->notice(QString("Image assets: %1 picture%2 updated in \"%3\"").arg(m_count).arg(m_count == 1 ? "" : "s")
                                   .arg(QFileInfo(folderFor(m_doc)).fileName()));
            m_count = 0;
        }
    });
    auto changed = [this] {
        if (enabled(m_doc))
            start();
    };
    connect(doc, &Document::imageChanged, this, changed);
    connect(doc, &Document::layersChanged, this, changed);
    if (enabled(doc)) { // a file that had this switched on: pictures that are there count as up to date
        const QDir dir(folderFor(doc));
        ImageOps::forEachLayer(doc->root(), [&](Layer* l) {
            for (const Asset& a : assetsFor(doc, l))
                if (QFile::exists(dir.filePath(a.path())))
                    m_done[dir.filePath(a.path())] = signature(l) + assetKey(a);
        });
    }
}

Watcher* Watcher::of(Document* doc)
{
    if (auto* w = doc->findChild<Watcher*>(QString(), Qt::FindDirectChildrenOnly))
        return w;
    return new Watcher(doc);
}

void Watcher::start() { m_timer->start(1200); }

QByteArray Watcher::signature(const Layer* layer) const
{
    QByteArray data;
    QDataStream s(&data, QIODevice::WriteOnly);
    auto one = [&](const Layer* l) {
        s << l->visible << l->opacity << int(l->blend) << l->clipped << l->offset << l->artboard << l->image.cacheKey() << l->hi.cacheKey()
          << l->mask.image.cacheKey() << l->mask.offset << l->mask.enabled;
        for (const void* p : {static_cast<const void*>(l->style.get()), static_cast<const void*>(l->fill.get()),
                              static_cast<const void*>(l->adjustment.get()), static_cast<const void*>(l->vmask.get())})
            s << quint64(reinterpret_cast<quintptr>(p));
    };
    std::function<void(const Layer*)> walk = [&](const Layer* l) {
        one(l);
        for (const auto& c : l->children)
            walk(c.get());
    };
    walk(layer);
    for (const Layer* p = layer->parent; p && p != m_doc->root(); p = p->parent)
        s << p->opacity << p->mask.image.cacheKey() << p->mask.enabled;
    s << m_doc->size();
    return QCryptographicHash::hash(data, QCryptographicHash::Md5);
}

bool Watcher::step()
{
    const QDir dir(folderFor(m_doc));
    QSet<QString> wanted;
    bool did = false;
    ImageOps::forEachLayer(m_doc->root(), [&](Layer* l) {
        if (did || l == m_doc->root())
            return;
        for (const Asset& a : assetsFor(m_doc, l)) {
            const QString path = dir.filePath(a.path());
            if (wanted.contains(path) || did)
                continue;
            wanted << path;
            const QByteArray now = signature(l) + assetKey(a);
            if (m_done.count(path) && m_done[path] == now)
                continue;
            m_done[path] = now; // (a picture that can't be written isn't tried again until it changes)
            QString why;
            if (write(m_doc, l, a, path, &why)) {
                m_written << path;
                ++m_count;
            } else {
                emit m_doc->notice(QString("Image assets: \"%1\" wasn't saved, %2.").arg(a.path(), why));
            }
            did = true;
        }
    });
    if (did)
        return true;
    // Pictures whose layer is gone or has another name now. Only files made here are taken away.
    const QSet<QString> written = m_written;
    for (const QString& path : written)
        if (!wanted.contains(path) && path.startsWith(dir.path() + "/")) {
            QFile::remove(path);
            m_written.remove(path);
            m_done.erase(path);
        }
    return false;
}

int Watcher::runNow()
{
    m_timer->stop();
    while (step()) {}
    const int n = m_count;
    m_count = 0;
    return n;
}

} // namespace ImageAssets
