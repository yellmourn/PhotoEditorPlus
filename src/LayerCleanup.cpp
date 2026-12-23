#include "LayerCleanup.h"

#include "Adjustments.h"
#include "Document.h"
#include "Layer.h"
#include "TextEngine.h"

#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>

namespace LayerCleanup {

namespace {

bool hasPixels(const QImage& i)
{
    if (i.isNull())
        return false;
    const QImage a = i.convertToFormat(QImage::Format_Alpha8);
    for (int y = 0; y < a.height(); ++y) {
        const uchar* p = a.constScanLine(y);
        if (std::any_of(p, p + a.width(), [](uchar v) { return v != 0; }))
            return true;
    }
    return false;
}

bool automatic(const QString& name)
{
    static const QRegularExpression made(
        "^(layer|group|shape|rectangle|rounded rectangle|ellipse|polygon|triangle|line|path|custom shape|vector smart object|smart object|image|"
        "img[ _-]?\\d*|pasted( image)?|pasted layer|untitled|remove|frame|bitmap|object|element|ebene|calque|capa|livello)"
        "[ _-]?\\d*([ _-]?(copy|kopie|copie|copia))*[ _-]?\\d*$",
        QRegularExpression::CaseInsensitiveOption);
    return name.trimmed().isEmpty() || made.match(name.trimmed()).hasMatch();
}

QRect solidBounds(const QImage& i)
{
    const QImage a = i.convertToFormat(QImage::Format_Alpha8);
    int l = a.width(), t = a.height(), r = -1, b = -1;
    for (int y = 0; y < a.height(); ++y) {
        const uchar* p = a.constScanLine(y);
        for (int x = 0; x < a.width(); ++x)
            if (p[x] > 24) {
                l = std::min(l, x);
                r = std::max(r, x);
                t = std::min(t, y);
                b = std::max(b, y);
            }
    }
    return r < 0 ? QRect() : QRect(QPoint(l, t), QPoint(r, b));
}

QString colorName(const QColor& c)
{
    const int s = c.hslSaturation(), l = c.lightness(), h = c.hslHue();
    if (l < 28)
        return "Black";
    if (l > 232 && s < 90)
        return "White";
    if (s < 28 || h < 0)
        return l < 90 ? "Dark Gray" : l > 175 ? "Light Gray" : "Gray";
    if (h < 45 && h >= 12 && l < 110)
        return "Brown";
    static const std::array<std::pair<int, const char*>, 10> names{{{12, "Red"}, {42, "Orange"}, {68, "Yellow"}, {160, "Green"}, {195, "Teal"},
                                                                    {250, "Blue"}, {290, "Purple"}, {338, "Pink"}, {361, "Red"}, {400, "Red"}}};
    for (const auto& [upTo, name] : names)
        if (h < upTo)
            return name;
    return "Red";
}

// One flat colour? Then its name is the best name.
bool flatColor(const QImage& img, QColor* out)
{
    const QImage i = img.convertToFormat(QImage::Format_ARGB32);
    double sum[3] = {}, sq[3] = {};
    qint64 n = 0;
    const int step = std::max(1, std::max(i.width(), i.height()) / 256);
    for (int y = 0; y < i.height(); y += step) {
        const QRgb* p = reinterpret_cast<const QRgb*>(i.constScanLine(y));
        for (int x = 0; x < i.width(); x += step) {
            if (qAlpha(p[x]) < 200)
                continue;
            const int c[3] = {qRed(p[x]), qGreen(p[x]), qBlue(p[x])};
            for (int k = 0; k < 3; ++k) {
                sum[k] += c[k];
                sq[k] += double(c[k]) * c[k];
            }
            ++n;
        }
    }
    if (n < 1)
        return false;
    for (int k = 0; k < 3; ++k)
        if (sq[k] / n - (sum[k] / n) * (sum[k] / n) > 40)
            return false;
    *out = QColor(int(sum[0] / n), int(sum[1] / n), int(sum[2] / n));
    return true;
}

// Empty for good: nothing on it, and nothing that would give it a purpose.
bool isEmpty(const Layer& l)
{
    if (l.isGroup)
        return !l.isArtboard() && std::all_of(l.children.begin(), l.children.end(), [](const LayerPtr& c) { return isEmpty(*c); });
    if (l.text)
        return l.text->text.trimmed().isEmpty();
    if (l.isSpecial() || l.smart || l.shape || l.cloneOf || l.frameShape || l.isBackground || l.locks || !l.unsupportedNote.isEmpty())
        return false;
    return !hasPixels(l.image);
}

QString shortText(QString t)
{
    t = t.simplified();
    if (t.size() <= 32)
        return t;
    const int cut = int(t.lastIndexOf(' ', 32));
    return t.left(cut > 12 ? cut : 32) + "…";
}

QString nameFor(const Layer& l, const Namer& namer, QString* reason)
{
    if (l.text) {
        *reason = "What it says";
        return shortText(l.text->text);
    }
    if (l.adjustment) {
        *reason = "What it does";
        return Adjustments::name(l.adjustment->kind);
    }
    if (l.fill) {
        *reason = "What it does";
        return l.fill->type == FillData::Solid ? colorName(l.fill->color) + " Fill" : l.fill->type == FillData::Gradient ? QString("Gradient Fill") : QString("Pattern Fill");
    }
    if (l.isGroup || l.image.isNull())
        return QString();
    const QRect box = solidBounds(l.image);
    if (box.isEmpty())
        return QString();
    const QImage part = l.image.copy(box);
    QColor c;
    if (flatColor(part, &c)) {
        *reason = "Its color";
        return colorName(c) + (l.shape ? " Shape" : " Color");
    }
    if (!namer)
        return QString();
    const int most = std::max(part.width(), part.height());
    const QString n = namer(most > 512 ? part.scaled(512, 512, Qt::KeepAspectRatio, Qt::SmoothTransformation) : part);
    if (!n.isEmpty())
        *reason = "What it shows";
    return n;
}

} // namespace

bool automaticName(const Layer& l)
{
    return !l.isBackground && !l.isArtboard() && automatic(l.name);
}

QList<Item> plan(const Document* d, const Options& o, const Namer& namer)
{
    QList<Item> items;
    QSet<QString> taken;
    std::function<void(const Layer&, const std::function<void(const Layer&)>&)> each = [&](const Layer& l, const std::function<void(const Layer&)>& fn) {
        for (const LayerPtr& c : l.children) {
            fn(*c);
            each(*c, fn);
        }
    };
    each(*d->root(), [&](const Layer& l) {
        if (!o.rename || (!o.allNames && !automaticName(l)) || l.isBackground)
            taken.insert(l.name.toLower());
    });
    auto unique = [&taken](const QString& base) {
        QString n = base;
        for (int i = 2; taken.contains(n.toLower()); ++i)
            n = QString("%1 %2").arg(base).arg(i);
        taken.insert(n.toLower());
        return n;
    };
    // Children first, so a group can be named after what's in it. Top to bottom, as in the panel.
    std::function<void(const Layer&)> walk = [&](const Layer& parent) {
        for (auto it = parent.children.rbegin(); it != parent.children.rend(); ++it) {
            const Layer& l = **it;
            if (o.removeEmpty && isEmpty(l)) {
                items << Item{l.id(), Item::RemoveEmpty, l.name, QString(), l.isGroup ? "An empty group" : "Nothing on it"};
                continue; // what's inside goes with it
            }
            const int at = int(items.size());
            const auto namedInside = [&] {
                QStringList names;
                for (auto c = l.children.rbegin(); c != l.children.rend() && names.size() < 3; ++c) {
                    QString n = (*c)->name;
                    bool gone = false;
                    for (int i = at; i < items.size(); ++i)
                        if (items[i].layer == (*c)->id()) {
                            n = items[i].now;
                            gone = items[i].kind == Item::RemoveEmpty;
                        }
                    static const QRegularExpression number(" \\d+$");
                    n.remove(number);
                    if (!gone && !(*c)->adjustment && !automatic(n) && !names.contains(n))
                        names << n;
                }
                return names;
            };
            if (l.isGroup)
                walk(l);
            if (!o.rename || l.isBackground || l.isArtboard() || (!o.allNames && !automaticName(l)))
                continue;
            QString reason, name;
            if (l.isGroup) {
                const QStringList in = namedInside();
                if (!in.isEmpty()) {
                    name = in.size() == 1 ? in[0] + " Group" : in.size() == 2 ? in[0] + " and " + in[1] : in[0] + ", " + in[1] + "…";
                    reason = "What's in it";
                }
            } else {
                name = nameFor(l, namer, &reason);
            }
            if (name.isEmpty()) {
                taken.insert(l.name.toLower());
                continue;
            }
            name = unique(name);
            if (name != l.name)
                items << Item{l.id(), Item::Rename, l.name, name, reason};
        }
    };
    walk(*d->root());
    return items;
}

int apply(Document* d, const QList<Item>& items)
{
    QList<Layer*> gone;
    int n = 0;
    for (const Item& i : items) {
        Layer* l = d->findLayer(i.layer);
        if (!l || !l->parent)
            continue;
        if (i.kind == Item::RemoveEmpty) {
            gone << l;
        } else if (!i.now.trimmed().isEmpty() && i.now.trimmed() != l->name) {
            l->name = i.now.trimmed();
            ++n;
        }
    }
    auto leaves = [&gone](const Layer* l) { return std::any_of(gone.begin(), gone.end(), [l](const Layer* g) { return g == l || g->isAncestorOf(l); }); };
    // A document keeps at least one layer, and something stays selected (picked while the old order still stands).
    const auto& top = d->root()->children;
    if (std::all_of(top.begin(), top.end(), [&leaves](const LayerPtr& c) { return leaves(c.get()); }) && !gone.isEmpty())
        gone.removeAll(top.front().get());
    if (!gone.isEmpty() && (!d->activeLayer() || leaves(d->activeLayer())))
        for (auto it = top.rbegin(); it != top.rend(); ++it)
            if (!leaves(it->get())) {
                d->setActiveLayer(it->get());
                break;
            }
    QList<Layer*> roots; // what's inside a group goes with it
    for (Layer* l : std::as_const(gone))
        if (std::none_of(gone.begin(), gone.end(), [l](const Layer* g) { return g->isAncestorOf(l); }))
            roots << l;
    for (Layer* l : std::as_const(roots)) {
        l->parent->takeChild(l);
        ++n;
    }
    if (n)
        d->commit("Clean Up Layers");
    return n;
}

} // namespace LayerCleanup
