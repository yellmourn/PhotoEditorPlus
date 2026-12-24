#include "PsEvents.h"

#include "Adjustments.h"
#include "Channels.h"
#include "Document.h"
#include "Fade.h"
#include "HighBit.h"
#include "ImageOps.h"
#include "Layer.h"
#include "LayerStyle.h"
#include "LayerTransform.h"
#include "Patterns.h"
#include "PsdNative.h"
#include "Resample.h"
#include "SelectOps.h"
#include "TextEngine.h"
#include "tools/TextTool.h"
#include "tools/Tool.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QPainter>
#include <QPainterPath>
#include <QtMath>

#include <algorithm>
#include <cmath>

namespace PsEvents {

namespace {

constexpr double kPi = 3.14159265358979323846;

const QHash<QString, QString>& names()
{
    static const QHash<QString, QString> n{
        // what is done
        {"set", "setd"}, {"get", "getd"}, {"make", "Mk  "}, {"delete", "Dlt "}, {"duplicate", "Dplc"}, {"select", "slct"}, {"show", "Shw "},
        {"hide", "Hd  "}, {"fill", "Fl  "}, {"stroke", "Strk"}, {"transform", "Trnf"}, {"reset", "Rset"}, {"exchange", "Exch"}, {"add", "Add "},
        {"addTo", "AddT"}, {"subtract", "Sbtr"}, {"subtractFrom", "SbtF"}, {"intersect", "Intr"}, {"interfaceWhite", "IntW"}, {"intersectWith", "IntW"},
        {"feather", "Fthr"}, {"expand", "Expn"}, {"contract", "Cntc"}, {"border", "Brdr"}, {"smoothness", "Smth"}, {"grow", "Grow"},
        {"similar", "Smlr"}, {"rotateEventEnum", "Rtte"}, {"copyEvent", "copy"}, {"cut", "cut "}, {"paste", "past"}, {"pasteInto", "PstI"},
        {"copyMerged", "CpyM"}, {"copyToLayer", "CpTL"}, {"cutToLayer", "CtTL"}, {"mergeVisible", "MrgV"}, {"flattenImage", "FltI"}, {"groupEvent", "GrpL"}, {"ungroup", "Ungr"},
        {"fade", "Fade"}, {"play", "Ply "}, {"revert", "Rvrt"}, {"purge", "Prge"}, {"canvasSize", "CnvS"}, {"imageSize", "ImgS"}, {"crop", "Crop"},
        {"flip", "Flip"}, {"inverse", "Invs"}, {"gradientClassEvent", "Grdn"}, {"clearEvent", "Cler"}, {"levels", "Lvls"}, {"curves", "Crvs"},
        {"hueSaturation", "HStr"}, {"colorBalance", "ClrB"}, {"channelMixer", "ChnM"}, {"brightnessEvent", "BrgC"}, {"brightnessContrast", "BrgC"},
        {"invert", "Invr"}, {"thresholdClassEvent", "Thrs"}, {"threshold", "Thsh"}, {"posterization", "Pstr"}, {"gradientMapEvent", "GrMp"}, {"gradientMapClass", "GdMp"},
        {"selectiveColor", "SlcC"}, {"exposure", "Exps"}, {"desaturate", "Dstt"},
        // what it is done to
        {"layer", "Lyr "}, {"channel", "Chnl"}, {"document", "Dcmn"}, {"property", "Prpr"}, {"color", "Clr "}, {"colors", "Clrs"}, {"layerEffects", "Lefx"},
        {"selection", "fsel"}, {"ordinal", "Ordn"}, {"targetEnum", "Trgt"}, {"target", "null"}, {"none", "None"}, {"allEnum", "Al  "}, {"previous", "Prvs"},
        {"backwardEnum", "Bckw"}, {"forwardEnum", "Frwr"}, {"front", "Frnt"}, {"back", "Back"}, {"background", "Bckg"}, {"backgroundLayer", "BckL"},
        {"backLayer", "Back"}, {"snapshotClass", "SnpS"}, {"historyState", "HstS"}, {"textLayer", "TxLr"}, {"adjustmentLayer", "AdjL"}, {"foregroundColor", "FrgC"}, {"backgroundColor", "BckC"},
        {"mask", "Msk "}, {"transparencyEnum", "Trsp"}, {"red", "Rd  "}, {"green", "Grn "}, {"grain", "Grn "}, {"blue", "Bl  "}, {"RGB", "RGB "}, {"composite", "Cmps"}, {"action", "Actn"},
        {"actionSet", "ASet"}, {"guide", "Gd  "}, {"menuItemClass", "Mn  "}, {"pattern", "Ptrn"}, {"gradient", "Grdn"}, {"gradientEnum", "Grad"},
        {"pixelsUnit", "#Pxl"}, {"percentUnit", "#Prc"}, {"angleUnit", "#Ang"}, {"distanceUnit", "#Rlt"}, {"densityUnit", "#Rsl"},
        // settings
        {"to", "T   "}, {"from", "From"}, {"using", "Usng"}, {"with", "With"}, {"at", "At  "}, {"new", "Nw  "}, {"name", "Nm  "}, {"opacity", "Opct"}, {"mode", "Md  "}, {"by", "By  "},
        {"width", "Wdth"}, {"height", "Hght"}, {"horizontal", "Hrzn"}, {"vertical", "Vrtc"}, {"angle", "Angl"}, {"offset", "Ofst"}, {"position", "Pstn"}, {"radius", "Rds "}, {"amount", "Amnt"},
        {"distance", "Dstn"}, {"top", "Top "}, {"left", "Left"}, {"bottom", "Btom"}, {"right", "Rght"}, {"rectangle", "Rctn"}, {"ellipse", "Elps"}, {"polygon", "Plgn"}, {"points", "Pts "}, {"paint", "Pnt "},
        {"antiAlias", "AntA"}, {"tolerance", "Tlrn"}, {"contents", "Cnts"}, {"resolution", "Rslt"}, {"constrainProportions", "CnsP"}, {"interfaceIconFrameDimmed", "Intr"}, {"relative", "Rltv"},
        {"location", "Lctn"}, {"inside", "Insd"}, {"center", "Cntr"}, {"outside", "Otsd"}, {"skew", "Skew"}, {"freeTransformCenterState", "FTcs"}, {"copy", "Cpy "}, {"textKey", "Txt "}, {"size", "Sz  "},
        {"preserveTransparency", "PrsT"}, {"preserveLuminosity", "PrsL"}, {"adjustment", "Adjs"}, {"input", "Inpt"}, {"output", "Otpt"}, {"gamma", "Gmm "}, {"curve", "Crv "}, {"colorize", "Clrz"}, {"hue", "H   "}, {"saturation", "Strt"},
        {"lightness", "Lght"}, {"brightness", "Brgh"}, {"contrast", "Cntr"}, {"shadowLevels", "ShdL"}, {"midtoneLevels", "MdtL"}, {"highlightLevels", "HghL"}, {"monochromatic", "Mnch"}, {"level", "Lvl "},
        {"type", "Type"}, {"reverse", "Rvrs"}, {"magenta", "Mgnt"}, {"cyan", "Cyn "}, {"yellowColor", "Ylw "}, {"black", "Blck"}, {"luminance", "Lmnc"}, {"gray", "Gry "},
        {"revealAll", "RvlA"}, {"hideAll", "HdAl"}, {"revealSelection", "RvlS"}, {"hideSelection", "HdSl"}, {"foregroundColorEnum", "FrgC"}, {"RGBColor", "RGBC"}, {"HSBColorClass", "HSBC"}, {"CMYKColorClass", "CMYC"},
        {"labColor", "LbCl"}, {"grayscale", "Grsc"}, {"white", "Wht "}, {"linear", "Lnr "}, {"radial", "Rdl "}, {"reflected", "Rflc"}, {"diamond", "Dmnd"}, {"normal", "Nrml"}, {"dissolve", "Dslv"}, {"darken", "Drkn"}, {"multiply", "Mltp"},
        {"colorBurn", "CBrn"}, {"lighten", "Lghn"}, {"screen", "Scrn"}, {"colorDodge", "CDdg"}, {"overlay", "Ovrl"}, {"softLight", "SftL"}, {"hardLight", "HrdL"}, {"difference", "Dfrn"}, {"exclusion", "Xclu"},
        {"luminosity", "Lmns"}, {"fillOpacity", "fillOpacity"}, {"visible", "Vsbl"}, {"useLegacy", "useLegacy"}, {"fillPixels", "FlPx"},
    };
    return n;
}

double num(const QVariantMap& d, const char* key, double def = 0)
{
    const auto it = d.find(QLatin1String(key));
    if (it == d.end())
        return def;
    bool ok = false;
    const double v = it->toDouble(&ok);
    return ok ? v : def;
}

QString str(const QVariantMap& d, const char* key) { return d.value(QLatin1String(key)).toString(); }
QVariantMap map(const QVariantMap& d, const char* key) { return d.value(QLatin1String(key)).toMap(); }

// Where a reference points: its first item, and the others by class.
struct Ref {
    QString cls, form, value, key;
    QVariant raw;
    QVariantList all;
    explicit Ref(const QVariant& v)
    {
        all = v.toList();
        const QVariantMap m = all.value(0).toMap();
        cls = shortName(m.value("class").toString());
        form = m.value("form").toString();
        key = shortName(m.value("key").toString());
        raw = m.value("value");
        value = form == "Enmr" ? shortName(raw.toString()) : raw.toString();
    }
    bool isEmpty() const { return all.isEmpty(); }
    bool target() const { return form == "Enmr" && (value == "Trgt" || value.isEmpty()); }
    QVariantMap of(const char* c) const
    {
        for (const QVariant& v : all)
            if (shortName(v.toMap().value("class").toString()) == QLatin1String(c))
                return v.toMap();
        return {};
    }
};

BlendMode blendOf(const QString& id, BlendMode def = BlendMode::Normal)
{
    bool ok = false;
    const BlendMode m = LayerStyles::blendFromDescriptor(id, &ok);
    return ok ? m : def;
}

// Steps that name no pattern mean the one in use: the last one defined.
int patternOf(const QVariantMap& p)
{
    const int i = Patterns::find(str(p, "Idnt"), str(p, "Nm  "));
    return i >= 0 ? i : std::max(0, p.isEmpty() ? Patterns::latest() : 0);
}

class Player
{
public:
    Player(const QVariantMap& d, const Host& h) : d(d), host(h), doc(h.doc), ref(d.value("null")) {}
    QString run(const QString& ev);

private:
    const QVariantMap& d;
    const Host& host;
    Document* doc;
    Ref ref;

    Layer* active() const { return doc->activeLayer(); }
    QString menu(const QString& id, const QJsonObject& p = {}) { return host.play({"menu", id, id.section('/', -1), p, true, false}); }

    // A length in pixels: the recorded unit counts (percent of `whole`, points at the document's resolution, pixels).
    double px(const QVariantMap& m, const char* key, double whole, double def = 0) const
    {
        const auto it = m.find(QLatin1String(key));
        if (it == m.end())
            return def;
        const QString u = m.value("_u" + QLatin1String(key)).toString();
        const double v = it->toDouble();
        return u == "#Prc" ? v * whole / 100 : u == "#Rlt" ? v * doc->dpi() / 72 : v;
    }
    Layer* layerNamed(const QString& name) const;
    Layer* layerAt(int index) const;      // Photoshop's numbers: 1 = the lowest (0 = Background)
    std::vector<Layer*> order() const;    // bottom to top, a group after what is in it
    Layer* layerOf(const QVariantMap& item) const;
    int channelOf(const QVariantMap& item) const; // like Document::activeChannel; kNone = not found
    static constexpr int kNone = -1000, kMask = -2, kTransparency = -3, kSelection = -4;
    QImage maskOf(const QVariant& to, bool* ok) const; // the selection a "to" describes
    QString channelMask(const Ref& r, QImage* out) const;
    QString setSelection(int mode);
    QString makeLayerMask();
    QString applyLayer(Layer* l, const QVariantMap& to, bool commit);
    QString makeContent(const QVariantMap& what);
    bool fillOf(const QVariantMap& type, FillData* f) const;
    QString fill();
    QString stroke();
    QString transform();
    QString gradientStroke();
    void paintMask(const QImage& mask, const std::function<QRgb(int, int)>& at, double opacity, BlendMode mode, const QString& name);
    bool paintable(Layer* l, QString* why) const;
    QImage selectionOr(int value) const;
    void copySelected(const QPoint& by);
};

std::vector<Layer*> Player::order() const
{
    std::vector<Layer*> out;
    std::function<void(Layer*)> walk = [&](Layer* g) {
        for (const LayerPtr& c : g->children) {
            if (c->isGroup)
                walk(c.get());
            out.push_back(c.get());
        }
    };
    walk(doc->root());
    return out;
}

Layer* Player::layerNamed(const QString& name) const
{
    const auto all = order();
    for (auto it = all.rbegin(); it != all.rend(); ++it) // the topmost one, like Photoshop
        if ((*it)->name == name)
            return *it;
    // The background is called something else in other languages.
    if (name == "Background" && !doc->root()->children.empty() && doc->root()->children.front()->isBackground)
        return doc->root()->children.front().get();
    return nullptr;
}

Layer* Player::layerAt(int index) const
{
    const auto all = order();
    const bool bg = !all.empty() && all.front()->isBackground;
    const int i = bg ? index - (index > 0 ? 0 : 0) : index - 1;
    return i >= 0 && i < int(all.size()) ? all[size_t(i)] : nullptr;
}

Layer* Player::layerOf(const QVariantMap& item) const
{
    const QString form = item.value("form").toString(), v = shortName(item.value("value").toString());
    if (form == "name")
        return layerNamed(item.value("value").toString());
    if (form == "indx")
        return layerAt(item.value("value").toInt());
    if (form == "Idnt")
        return doc->findLayer(quint64(item.value("value").toInt()));
    if (form == "prop" && shortName(item.value("key").toString()) == "Bckg")
        return !doc->root()->children.empty() && doc->root()->children.front()->isBackground ? doc->root()->children.front().get() : nullptr;
    if (form == "rele" || v == "Frwr" || v == "Bckw" || v == "Nxt " || v == "Prvs" || v == "Frnt" || v == "Back") {
        // One step through the layers as the panel shows them (what is in closed groups counts too).
        std::vector<Layer*> all;
        for (Layer* l : order())
            if (l->visible || l == active())
                all.push_back(l);
        const auto it = std::find(all.begin(), all.end(), active());
        if (all.empty() || it == all.end())
            return active();
        int i = int(it - all.begin());
        const int n = int(all.size());
        if (v == "Frnt")
            i = n - 1;
        else if (v == "Back")
            i = 0;
        else if (form == "rele")
            i += item.value("value").toInt();
        else
            i += v == "Frwr" || v == "Nxt " ? 1 : -1;
        return all[size_t(((i % n) + n) % n)];
    }
    return active();
}

int Player::channelOf(const QVariantMap& item) const
{
    const auto& alphas = Channels::list(doc).list;
    const QString form = item.value("form").toString();
    const int colors = int(Channels::colorChannelNames(Channels::setup(doc).mode).size());
    if (form == "name") {
        const QString want = item.value("value").toString();
        for (int i = int(alphas.size()) - 1; i >= 0; --i)
            if (alphas[size_t(i)].name == want)
                return Channels::kAlphaBase + i;
        const int c = int(Channels::colorChannelNames(Channels::setup(doc).mode).indexOf(want));
        return c >= 0 ? c : kNone;
    }
    if (form == "indx") {
        const int i = item.value("value").toInt() - 1;
        return i < colors ? i : i - colors < int(alphas.size()) ? Channels::kAlphaBase + i - colors : kNone;
    }
    if (form == "prop")
        return shortName(item.value("key").toString()) == "fsel" ? kSelection : kNone;
    const QString v = shortName(item.value("value").toString());
    if (v == "Msk ")
        return kMask;
    if (v == "Trsp")
        return kTransparency;
    if (v == "Cmps" || v == "RGB " || v == "CMYK" || v == "Lab ")
        return Channels::kComposite;
    if (v == "Rd  " || v == "Cyn " || v == "Lght" || v == "Blck" || v == "Gry " || v == "Grsc")
        return v == "Blck" && colors == 4 ? 3 : 0;
    if (v == "Grn " || v == "Mgnt" || v == "A   ")
        return 1;
    if (v == "Bl  " || v == "Ylw " || v == "B   ")
        return 2;
    if (form == "Enmr" || form == "Clss" || form.isEmpty())
        return doc->maskEditing() ? kMask : doc->activeChannel();
    return kNone;
}

QImage Player::selectionOr(int value) const
{
    if (doc->hasSelection())
        return doc->selection().copy();
    QImage m(doc->size(), QImage::Format_Grayscale8);
    m.fill(value);
    return m;
}

QString Player::channelMask(const Ref& r, QImage* out) const
{
    const QVariantMap item = r.of("Chnl");
    const int c = channelOf(item);
    const QVariantMap which = r.of("Lyr ");
    Layer* l = which.isEmpty() ? active() : layerOf(which);
    if (c == kSelection) {
        *out = selectionOr(0);
        return {};
    }
    if (c == kMask || c == kTransparency) {
        QImage m(doc->size(), QImage::Format_Grayscale8);
        m.fill(0);
        if (!l)
            return "That layer isn't here.";
        if (c == kMask) {
            for (int y = 0; y < m.height(); ++y)
                for (int x = 0; x < m.width(); ++x)
                    m.scanLine(y)[x] = l->mask.valueAt(x, y);
        } else {
            QPainter p(&m);
            QImage a = l->image.convertToFormat(QImage::Format_Alpha8);
            if (!a.isNull()) {
                a.reinterpretAsFormat(QImage::Format_Grayscale8);
                p.drawImage(l->offset, a);
            }
        }
        *out = m;
        return {};
    }
    if (c == kNone)
        return QString("There is no channel \"%1\".").arg(item.value("value").toString());
    *out = c >= Channels::kAlphaBase ? Channels::list(doc).list[size_t(c - Channels::kAlphaBase)].image.copy() : Channels::channelImage(doc, c).copy();
    if (out->format() != QImage::Format_Grayscale8)
        *out = out->convertToFormat(QImage::Format_Grayscale8);
    return out->size() == doc->size() ? QString() : QString("That channel can't be loaded.");
}

QImage Player::maskOf(const QVariant& to, bool* ok) const
{
    *ok = true;
    const double W = doc->width(), H = doc->height();
    if (to.typeId() == QMetaType::QVariantList) {
        QImage m;
        *ok = channelMask(Ref(to), &m).isEmpty();
        return m;
    }
    const QVariantMap m = to.toMap();
    const QString cls = shortName(str(m, "_class"));
    const bool aa = d.value("AntA", cls != "Rctn").toBool();
    QPainterPath path;
    if (cls == "Rctn" || cls == "Elps") {
        const QRectF r(QPointF(px(m, "Left", W), px(m, "Top ", H)), QPointF(px(m, "Rght", W), px(m, "Btom", H)));
        if (cls == "Rctn")
            path.addRect(QRectF(r.normalized().toAlignedRect()));
        else
            path.addEllipse(r.normalized());
    } else if (cls == "Plgn") {
        QPolygonF poly;
        const QVariant pts = m.value("Pts ");
        auto value = [&](double v, const QString& u, double whole) { return u == "#Prc" ? v * whole / 100 : u == "#Rlt" ? v * doc->dpi() / 72 : v; };
        if (pts.typeId() == QMetaType::QVariantMap) { // two lists
            const QVariantMap p = pts.toMap();
            const QVariantList xs = p.value("Hrzn").toList(), ys = p.value("Vrtc").toList();
            const QString ux = str(p, "_uHrzn"), uy = str(p, "_uVrtc");
            for (int i = 0; i < std::min(xs.size(), ys.size()); ++i)
                poly << QPointF(value(xs[i].toDouble(), ux, W), value(ys[i].toDouble(), uy, H));
        } else {
            for (const QVariant& v : pts.toList())
                poly << QPointF(px(v.toMap(), "Hrzn", W), px(v.toMap(), "Vrtc", H));
        }
        path.addPolygon(poly);
        path.closeSubpath();
    } else if (cls == "Pnt ") { // Magic Wand
        const QPoint at(int(px(m, "Hrzn", W)), int(px(m, "Vrtc", H)));
        if (!QRect(QPoint(0, 0), doc->size()).contains(at)) {
            *ok = false;
            return {};
        }
        return SelectOps::floodMask(SelectOps::samplingImage(doc, d.value("Mrgd").toBool()), at, int(num(d, "Tlrn", 32)), d.value("Cntg", true).toBool(), aa);
    } else {
        *ok = false;
        return {};
    }
    QImage out(doc->size(), QImage::Format_Grayscale8);
    out.fill(0);
    QPainter p(&out);
    p.setRenderHint(QPainter::Antialiasing, aa);
    p.fillPath(path, Qt::white);
    p.end();
    if (const double f = px(d, "Fthr", 100); f > 0)
        out = SelectOps::feather(out, f);
    return out;
}

// mode: 0 new, 1 add, 2 subtract, 3 intersect
QString Player::setSelection(int mode)
{
    const QVariant to = d.contains("T   ") ? d.value("T   ") : d.value("With");
    if (to.typeId() == QMetaType::QString) {
        const QString v = shortName(to.toString());
        if (v == "None")
            doc->deselect();
        else if (v == "Al  ")
            doc->selectAll();
        else if (v == "Prvs")
            doc->reselect();
        else
            return "This kind of selection isn't known.";
        return {};
    }
    const QVariantMap m = to.toMap();
    if (shortName(str(m, "_class")) == "Ofst") { // moving the outline
        if (!doc->hasSelection())
            return {};
        const QPoint s(int(std::lround(px(m, "Hrzn", doc->width()))), int(std::lround(px(m, "Vrtc", doc->height()))));
        doc->setSelection(doc->selection().copy(QRect(-s, doc->size())), "Move Selection");
        return {};
    }
    bool ok = false;
    if (to.typeId() == QMetaType::QVariantList) {
        QImage mask;
        const QString why = channelMask(Ref(to), &mask);
        if (!why.isEmpty())
            return why;
    }
    const QImage mask = maskOf(to, &ok);
    if (!ok)
        return "This kind of selection isn't known.";
    static const SelectionMode modes[] = {SelectionMode::New, SelectionMode::Add, SelectionMode::Subtract, SelectionMode::Intersect};
    doc->setSelection(mode == 0 ? mask : ToolUtil::combineSelection(doc->selection(), mask, modes[mode]), "Selection");
    return {};
}

bool Player::paintable(Layer* l, QString* why) const
{
    if (!l || l->isGroup || l->isSpecial())
        *why = "This step needs a normal layer.";
    else if (l->text || l->smart || l->shape)
        *why = QString("\"%1\" has to be rasterized first (Layer > Rasterize).").arg(l->name);
    else if (l->isLocked(Layer::LockPixels))
        *why = QString("\"%1\" is locked.").arg(l->name);
    return why->isEmpty();
}

void Player::paintMask(const QImage& mask, const std::function<QRgb(int, int)>& at, double opacity, BlendMode mode, const QString& name)
{
    Layer* l = active();
    if (doc->maskEditing() || doc->editingAlpha() >= 0) { // on the mask or an alpha channel: in grey
        const int alpha = doc->editingAlpha();
        ChannelList list = Channels::list(doc);
        if (alpha < 0)
            l->mask.ensureCovers(QRect(QPoint(0, 0), doc->size()));
        QImage& img = alpha >= 0 ? list.list[size_t(alpha)].image : l->mask.image;
        const QPoint off = alpha >= 0 ? QPoint() : l->mask.offset;
        for (int y = 0; y < doc->height(); ++y) {
            const uchar* m = mask.constScanLine(y);
            uchar* t = img.scanLine(y - off.y());
            for (int x = 0; x < doc->width(); ++x) {
                const double a = m[x] / 255.0 * opacity;
                if (a > 0) {
                    const QRgb c = at(x, y);
                    const double k = a * qAlpha(c) / 255;
                    t[x - off.x()] = uchar(std::lround(t[x - off.x()] * (1 - k) + Channels::luminance(c) * k));
                }
            }
        }
        if (alpha >= 0)
            Channels::setList(doc, list);
        doc->commit(name);
        return;
    }
    ToolUtil::ensureCoversCanvas(l, doc->size());
    ImageOps::fillLayerWith(l, mask, at, opacity, int(mode), doc);
    HighBit::adopt(l);
    doc->commit(name);
}

QString Player::fill()
{
    const QString with = shortName(str(d, "Usng"));
    if (with == "contentAware")
        return menu("Edit/Content-Aware Fill");
    QString why;
    if (!doc->maskEditing() && doc->editingAlpha() < 0 && !paintable(active(), &why))
        return why;
    std::function<QRgb(int, int)> at;
    if (with == "Ptrn") {
        const QVariantMap p = map(d, "Ptrn");
        const int i = patternOf(p);
        if (Patterns::all().empty())
            return "There is no pattern to fill with.";
        const QImage tile = Patterns::at(i).image.convertToFormat(QImage::Format_ARGB32);
        at = [tile](int x, int y) { return tile.pixel(x % tile.width(), y % tile.height()); };
    } else if (with == "HstS" || with == "HstB") {
        const Layer* old = doc->historySourceLayer(active()->id());
        if (!old || old->image.isNull())
            return "There is no earlier state of this layer to fill with.";
        const QImage img = old->image.convertToFormat(QImage::Format_ARGB32);
        const QPoint o = old->offset;
        at = [img, o](int x, int y) { return img.valid(x - o.x(), y - o.y()) ? img.pixel(x - o.x(), y - o.y()) : 0u; };
    } else {
        QColor c = with == "BckC" ? host.color(false) : with == "Blck" ? QColor(Qt::black) : with == "Wht " ? QColor(Qt::white)
                 : with == "Gry " ? QColor(128, 128, 128) : with == "Clr " ? PsdNative::color(map(d, "Clr ")) : host.color(true);
        const QRgb rgb = c.rgb();
        at = [rgb](int, int) { return rgb; };
    }
    Layer* l = active();
    const int locks = l->locks;
    if (d.value("PrsT").toBool())
        l->locks |= Layer::LockTransparency;
    {
        ImageOps::KeepTransparency keep(l);
        ToolUtil::ensureCoversCanvas(l, doc->size());
        if (doc->maskEditing() || doc->editingAlpha() >= 0) {
            paintMask(selectionOr(255), at, num(d, "Opct", 100) / 100, blendOf(str(d, "Md  ")), "Fill");
            l->locks = locks;
            return {};
        }
        ImageOps::fillLayerWith(l, selectionOr(255), at, num(d, "Opct", 100) / 100, int(blendOf(str(d, "Md  "))), doc);
    }
    l->locks = locks;
    HighBit::adopt(l);
    doc->commit("Fill");
    return {};
}

QString Player::stroke()
{
    QString why;
    if (!paintable(active(), &why))
        return why;
    QImage mask = doc->hasSelection() ? doc->selection() : QImage();
    if (mask.isNull())
        channelMask(Ref(QVariantList{QVariantMap{{"form", "Enmr"}, {"class", "Chnl"}, {"value", "Trsp"}}}), &mask);
    const int w = std::max(1, int(std::lround(px(d, "Wdth", 100, 1))));
    const QString where = shortName(str(d, "Lctn"));
    const int out = where == "Insd" ? 0 : where == "Otsd" ? w : w / 2, in = w - out;
    const QImage inner = in ? SelectOps::contract(mask, in) : mask;
    QImage band = out ? SelectOps::expand(mask, out) : mask.copy();
    for (int y = 0; y < band.height(); ++y) {
        uchar* m = band.scanLine(y);
        const uchar* s = inner.constScanLine(y);
        for (int x = 0; x < band.width(); ++x)
            m[x] = uchar(std::max(0, m[x] - s[x]));
    }
    const QVariantMap c = map(d, "Clr ");
    const QRgb rgb = (c.isEmpty() ? host.color(true) : PsdNative::color(c)).rgb();
    // The band may lie outside the selection.
    const QImage sel = doc->selection();
    if (!sel.isNull())
        doc->setSelection(QImage(), {}, false);
    ToolUtil::ensureCoversCanvas(active(), doc->size());
    ImageOps::fillLayerWith(active(), band, [rgb](int, int) { return rgb; }, num(d, "Opct", 100) / 100, int(blendOf(str(d, "Md  "))), doc);
    HighBit::adopt(active());
    if (!sel.isNull())
        doc->setSelection(sel, {}, false);
    doc->commit("Stroke");
    return {};
}

void Player::copySelected(const QPoint& by)
{
    // Alt-dragging a selection: the pixels are stamped again at the new place, and the outline goes along.
    Layer* l = active();
    QPoint at;
    const QImage img = ImageOps::copySelection(doc, false, &at);
    if (img.isNull())
        return;
    const QImage sel = doc->selection().copy(QRect(-by, doc->size()));
    ToolUtil::ensureCoversCanvas(l, doc->size());
    QPainter p(&l->image);
    p.drawImage(at + by - l->offset, img);
    p.end();
    HighBit::adopt(l);
    doc->setSelection(sel, {}, false);
    doc->commit("Duplicate");
}

QString Player::transform()
{
    const QVariantMap off = map(d, "Ofst");
    QPointF by(px(off, "Hrzn", doc->width()), px(off, "Vrtc", doc->height()));
    const bool outline = ref.key == "fsel"; // Select > Transform Selection
    const bool selected = doc->hasSelection();
    Layer* l = ref.cls == "Lyr " ? layerOf(ref.all[0].toMap()) : active();
    if (!l)
        return "That layer isn't here.";
    // With an alpha channel in front, "the layer" of a recorded step is that channel.
    const int alpha = !outline && (ref.isEmpty() || ref.target()) ? doc->editingAlpha() : -1;
    if (alpha < 0 && !outline && (l->isBackground ? !selected : l->isLocked(Layer::LockPosition)))
        return l->isBackground ? "The Background layer can't be moved. Double-click it in the Layers panel to make it a normal layer first."
                               : QString("\"%1\" is locked in place.").arg(l->name);
    const QRectF box = selected ? QRectF(doc->selectionBounds())
                                : QRectF(LayerTransform::contentRect(l).isNull() ? QRect(QPoint(0, 0), doc->size()) : LayerTransform::contentRect(l));
    // The point it turns around.
    static const QHash<QString, QPointF> corners{{"Qcs0", {0, 0}}, {"Qcs1", {1, 0}}, {"Qcs2", {1, 1}}, {"Qcs3", {0, 1}}, {"Qcs4", {.5, 0}},
                                                 {"Qcs5", {1, .5}}, {"Qcs6", {.5, 1}}, {"Qcs7", {0, .5}}, {"Qcsa", {.5, .5}}};
    const QPointF k = corners.value(str(d, "FTcs"), QPointF(.5, .5));
    QPointF c(box.x() + box.width() * k.x(), box.y() + box.height() * k.y());
    if (const QVariantMap pos = map(d, "Pstn"); !pos.isEmpty() && str(d, "FTcs") == "Qcsi")
        c = QPointF(px(pos, "Hrzn", doc->width()), px(pos, "Vrtc", doc->height()));
    else if (!pos.isEmpty() && off.isEmpty()) { // old actions: the new place, or how far to go
        by = QPointF(px(pos, "Hrzn", doc->width()), px(pos, "Vrtc", doc->height()));
        if (!d.value("Rltv").toBool())
            by -= c;
    }
    double sx = d.contains("Wdth") ? num(d, "Wdth", 100) / 100 : 1, sy = d.contains("Hght") ? num(d, "Hght", 100) / 100 : 1;
    if (str(d, "_uWdth") != "#Prc" && d.contains("Wdth") && box.width() > 0)
        sx = px(d, "Wdth", 1) / box.width();
    if (str(d, "_uHght") != "#Prc" && d.contains("Hght") && box.height() > 0)
        sy = px(d, "Hght", 1) / box.height();
    if (d.value("Lnkd").toBool() && d.contains("Wdth") != d.contains("Hght"))
        (d.contains("Wdth") ? sy : sx) = d.contains("Wdth") ? sx : sy;
    if (std::fabs(sx) < 1e-6 || std::fabs(sy) < 1e-6)
        return "The size can't be 0 %.";
    const QVariantMap skew = map(d, "Skew");
    QTransform t;
    t.translate(c.x() + by.x(), c.y() + by.y());
    t.rotate(num(d, "Angl"));
    if (!skew.isEmpty())
        t.shear(-std::tan(qDegreesToRadians(num(skew, "Hrzn"))), std::tan(qDegreesToRadians(num(skew, "Vrtc"))));
    t.scale(sx, sy);
    t.translate(-c.x(), -c.y());

    auto moved = [&](const QImage& mask) {
        QImage out(mask.size(), QImage::Format_Grayscale8);
        out.fill(0);
        QPainter p(&out);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.setTransform(t);
        p.drawImage(0, 0, mask);
        return out;
    };
    if (outline) {
        if (selected)
            doc->setSelection(moved(doc->selection()), "Transform Selection");
        return {};
    }
    if (alpha >= 0) {
        ChannelList list = Channels::list(doc);
        QImage& img = list.list[size_t(alpha)].image;
        const QImage before = img, sel = selected ? doc->selection() : QImage(), at = moved(before), put = selected ? moved(sel) : QImage();
        const int empty = 0; // a channel's own background is black
        const bool copy = d.value("Cpy ").toBool();
        QImage all(img.size(), QImage::Format_Grayscale8);
        all.fill(255);
        const QImage cover = selected ? put : moved(all);
        for (int y = 0; y < img.height(); ++y) {
            uchar* o = img.scanLine(y);
            const uchar *from = at.constScanLine(y), *c = cover.constScanLine(y), *cut = selected ? sel.constScanLine(y) : nullptr;
            for (int x = 0; x < img.width(); ++x) {
                const int k = copy ? 0 : cut ? cut[x] : 255; // what is taken away here
                const int left = (o[x] * (255 - k) + empty * k + 127) / 255;
                // (a moved picture without a selection is already mixed with nothing at its edge)
                o[x] = uchar(std::min(255, (left * (255 - c[x]) + (selected ? from[x] * c[x] : from[x] * 255) + 127) / 255));
            }
        }
        Channels::setList(doc, list);
        if (selected)
            doc->setSelection(put, {}, false);
        doc->commit("Transform Channel");
        return {};
    }
    if (selected && !l->isGroup) {
        QString why;
        if (!paintable(l, &why))
            return why;
        QPoint at;
        const QImage img = ImageOps::copySelection(doc, false, &at);
        if (img.isNull())
            return {};
        const QImage sel = doc->selection();
        doc->setActiveLayer(l);
        if (!d.value("Cpy ").toBool()) { // cut the pixels out where they were
            ToolUtil::ensureCoversCanvas(l, doc->size());
            if (l->isBackground) {
                const QRgb bg = host.color(false).rgb();
                ImageOps::fillLayerWith(l, sel, [bg](int, int) { return bg; }, 1, int(BlendMode::Normal), doc);
            } else {
                for (int y = 0; y < l->image.height(); ++y) {
                    QRgb* s = reinterpret_cast<QRgb*>(l->image.scanLine(y));
                    for (int x = 0; x < l->image.width(); ++x)
                        if (const QPoint p = QPoint(x, y) + l->offset; sel.valid(p))
                            if (const int a = 255 - sel.constScanLine(p.y())[p.x()]; a < 255)
                                s[x] = qRgba(qRed(s[x]) * a / 255, qGreen(s[x]) * a / 255, qBlue(s[x]) * a / 255, qAlpha(s[x]) * a / 255);
                }
            }
        }
        ToolUtil::ensureCoversCanvas(l, doc->size());
        QPainter p(&l->image);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.translate(-l->offset);
        p.setTransform(t, true);
        p.drawImage(at, img);
        p.end();
        HighBit::adopt(l);
        doc->setSelection(moved(sel), {}, false);
        doc->commit("Transform");
        return {};
    }
    if (d.value("Cpy ").toBool())
        l = doc->duplicateLayer(l);
    // A plain move stays on whole pixels, so nothing gets blurred.
    if (t.type() == QTransform::TxTranslate)
        t = QTransform::fromTranslate(std::lround(t.dx()), std::lround(t.dy()));
    LayerTransform::applyAll(doc, LayerTransform::collect({l}), t, false);
    doc->commit(t.type() == QTransform::TxTranslate ? "Move" : "Transform");
    return {};
}

bool Player::fillOf(const QVariantMap& type, FillData* f) const
{
    const QString cls = str(type, "_class");
    if (cls == "solidColorLayer") {
        f->type = FillData::Solid;
        f->color = PsdNative::color(map(type, "Clr "));
        if (!f->color.isValid())
            f->color = host.color(true);
    } else if (cls == "gradientLayer") {
        if (!LayerStyles::gradientFromPsd(type, *f))
            return false;
    } else if (cls == "patternLayer") {
        const QVariantMap p = map(type, "Ptrn");
        if (Patterns::all().empty())
            return false;
        const Pattern& pat = Patterns::at(patternOf(p));
        f->type = FillData::Pattern;
        f->pattern = pat.image;
        f->patternName = pat.name;
        f->scale = num(type, "Scl ", 100);
    } else {
        return false;
    }
    return true;
}

// Name, opacity, blend mode ... of a "layer" description.
QString Player::applyLayer(Layer* l, const QVariantMap& to, bool commit)
{
    QString step = "Layer Properties";
    if (to.contains("Nm  ")) {
        l->name = str(to, "Nm  ");
        step = "Rename Layer";
    }
    if (to.contains("Opct")) {
        l->opacity = std::clamp(int(std::lround(num(to, "Opct", 100) * 2.55)), 0, 255);
        step = "Opacity";
    }
    if (to.contains("fillOpacity")) {
        l->fillOpacity = std::clamp(int(std::lround(num(to, "fillOpacity", 100) * 2.55)), 0, 255);
        step = "Fill Opacity";
    }
    if (to.contains("Md  ")) {
        l->blend = blendOf(str(to, "Md  "), l->blend);
        step = "Blending Mode";
    }
    if (to.contains("Grup"))
        l->clipped = to.value("Grup").toBool();
    if (to.contains("Clr ")) {
        static const QHash<QString, int> labels{{"None", 0}, {"Rd  ", 1}, {"Orng", 2}, {"Ylw ", 3}, {"Yllw", 3}, {"Grn ", 4}, {"Bl  ", 5}, {"Vlt ", 6}, {"Gry ", 7}};
        l->colorLabel = labels.value(shortName(str(to, "Clr ")), l->colorLabel);
    }
    if (const QVariantMap fx = map(to, "Lefx"); !fx.isEmpty()) {
        LayerStyle s;
        if (LayerStyles::fromDescriptor(fx, s)) {
            l->style = std::make_shared<LayerStyle>(s);
            step = "Layer Style";
        }
    }
    if (commit)
        doc->commit(step);
    return {};
}

QString Player::makeContent(const QVariantMap& what)
{
    const QVariantMap type = map(what, "Type");
    auto l = std::make_shared<Layer>();
    FillData f;
    QJsonObject p;
    if (const int k = adjustment(str(type, "_class"), type, &p); k >= 0) {
        l->adjustment = std::make_shared<AdjustmentData>(AdjustmentData{AdjKind(k), p});
        l->name = doc->nextLayerName(Adjustments::name(AdjKind(k)));
    } else if (fillOf(type, &f)) {
        l->fill = std::make_shared<FillData>(f);
        l->name = doc->nextLayerName(f.type == FillData::Solid ? "Color Fill" : f.type == FillData::Gradient ? "Gradient Fill" : "Pattern Fill");
    } else if (type.isEmpty() && what.value("Type").typeId() == QMetaType::QString) { // with its normal settings
        const int plain = adjustment(what.value("Type").toString(), {}, &p);
        if (plain < 0)
            return "This kind of layer can't be made here.";
        l->adjustment = std::make_shared<AdjustmentData>(AdjustmentData{AdjKind(plain), p});
        l->name = doc->nextLayerName(Adjustments::name(AdjKind(plain)));
    } else {
        return "This kind of layer can't be made here.";
    }
    l->mask.image = selectionOr(255);
    applyLayer(l.get(), what, false);
    doc->insertLayer(l);
    if (doc->hasSelection())
        doc->setSelection(QImage(), {}, false);
    doc->commit("New " + l->name + " Layer");
    return {};
}

QString Player::makeLayerMask()
{
    Layer* l = active();
    if (!l || l->isBackground)
        return "The Background layer can't have a mask.";
    const QString how = shortName(str(d, "Usng"));
    QImage m = how == "RvlS" || how == "HdSl" ? selectionOr(255) : QImage(doc->size(), QImage::Format_Grayscale8);
    if (how == "HdSl")
        m.invertPixels();
    else if (how != "RvlS")
        m.fill(how == "HdAl" ? 0 : 255);
    l->mask = LayerMask();
    l->mask.image = m;
    if (how == "RvlS" || how == "HdSl")
        doc->setSelection(QImage(), {}, false);
    doc->setMaskEditing(true);
    doc->commit("Add Layer Mask");
    return {};
}

QString Player::gradientStroke()
{
    FillData f;
    const QString how = shortName(str(d, "Type"));
    if (!LayerStyles::gradientFromPsd(d, f)) {
        f.stops = {{0.0, host.color(true)}, {1.0, host.color(false)}};
    }
    QString why;
    if (!doc->maskEditing() && doc->editingAlpha() < 0 && !paintable(active(), &why))
        return why;
    const QVariantMap from = map(d, "From"), to = map(d, "T   ");
    const QPointF a(px(from, "Hrzn", doc->width()), px(from, "Vrtc", doc->height())), b(px(to, "Hrzn", doc->width()), px(to, "Vrtc", doc->height()));
    const QPointF v = b - a;
    const double len2 = v.x() * v.x() + v.y() * v.y();
    if (len2 < 0.25)
        return {};
    const double len = std::sqrt(len2);
    std::vector<QRgb> lut(1024);
    QGradientStops stops = f.stops;
    const bool rev = d.value("Rvrs").toBool();
    for (int i = 0; i < 1024; ++i) {
        const double t = rev ? 1 - i / 1023.0 : i / 1023.0;
        size_t s = 0;
        while (s + 1 < size_t(stops.size()) && stops[qsizetype(s) + 1].first < t)
            ++s;
        const auto& p = stops[qsizetype(s)];
        const auto& q = stops[std::min(qsizetype(s) + 1, stops.size() - 1)];
        const double u = q.first > p.first ? std::clamp((t - p.first) / (q.first - p.first), 0.0, 1.0) : 0;
        auto mix = [u](int x, int y) { return int(std::lround(x * (1 - u) + y * u)); };
        lut[size_t(i)] = qRgba(mix(p.second.red(), q.second.red()), mix(p.second.green(), q.second.green()), mix(p.second.blue(), q.second.blue()),
                               d.value("Trns", true).toBool() ? mix(p.second.alpha(), q.second.alpha()) : 255);
    }
    paintMask(selectionOr(255), [&](int x, int y) {
        const QPointF p = QPointF(x + 0.5, y + 0.5) - a;
        const double along = (p.x() * v.x() + p.y() * v.y()) / len2, across = (p.x() * v.y() - p.y() * v.x()) / len2;
        double t = along;
        if (how == "Rdl ")
            t = std::hypot(p.x(), p.y()) / len;
        else if (how == "Angl")
            t = std::fmod(std::atan2(p.y(), p.x()) - std::atan2(v.y(), v.x()) + 4 * kPi, 2 * kPi) / (2 * kPi);
        else if (how == "Rflc")
            t = std::fabs(along);
        else if (how == "Dmnd")
            t = std::fabs(along) + std::fabs(across);
        return lut[size_t(std::clamp(t, 0.0, 1.0) * 1023)];
    }, num(d, "Opct", 100) / 100, blendOf(str(d, "Md  ")), "Gradient");
    return {};
}

QString Player::run(const QString& ev)
{
    Layer* l = active();
    const QString tc = ref.cls;
    if (ev == "setd") {
        if (ref.key == "fsel")
            return setSelection(0);
        const QVariantMap to = map(d, "T   ");
        if (tc == "Clr ") {
            const QColor c = PsdNative::color(to);
            if (!c.isValid())
                return "This color isn't known.";
            host.setColor(ref.key != "BckC", c);
            return {};
        }
        if (tc == "Lyr " || str(to, "_class") == "Lyr ") {
            Layer* t = ref.isEmpty() ? l : layerOf(ref.all[0].toMap());
            if (!t)
                return "That layer isn't here.";
            if (ref.key == "Bckg") { // Layer from Background
                t->isBackground = false;
                if (t->name == "Background")
                    t->name = doc->nextLayerName();
            }
            return applyLayer(t, to, true);
        }
        if (ref.key == "Lefx" || str(to, "_class") == "Lefx")
            return applyLayer(l, {{"Lefx", to}}, true);
        if (ref.key == "warp") {
            if (!l || !l->text)
                return "This step needs a type layer.";
            TextData t = *l->text;
            t.warp.style = WarpStyle(TextEngine::warpStyleFromPsd(str(to, "warpStyle")));
            t.warp.bend = int(std::lround(num(to, "warpValue")));
            t.warp.hDistort = int(std::lround(num(to, "warpPerspective")));
            t.warp.vDistort = int(std::lround(num(to, "warpPerspectiveOther")));
            t.warp.vertical = str(to, "warpRotate") == "Vrtc";
            TextTool::renderInto(doc, l, t);
            l->text = std::make_shared<TextData>(t);
            doc->commit("Warp Text");
            return {};
        }
        if (tc == "TxLr") {
            if (!l || !l->text)
                return "This step needs a type layer.";
            TextData t = *l->text;
            if (to.contains("Txt "))
                t.replace(0, int(t.text.size()), QString(str(to, "Txt ")).replace('\r', '\n'));
            const QVariantMap st = to.contains("Txtt") ? map(map(to, "Txtt").value("Txtt").toList().value(0).toMap(), "TxtS") : map(d, "T   ");
            t.applyChar(0, int(t.text.size()), [&](CharStyle& c) {
                if (st.contains("Sz  "))
                    c.size = str(st, "_uSz  ") == "#Pxl" ? num(st, "Sz  ") * 72 / doc->dpi() : num(st, "Sz  ", c.size);
                if (st.contains("FntN"))
                    c.family = str(st, "FntN");
                if (st.contains("FntS"))
                    c.style = str(st, "FntS");
                if (const QColor q = PsdNative::color(map(st, "Clr ")); q.isValid())
                    c.color = q;
            });
            TextTool::renderInto(doc, l, t);
            l->text = std::make_shared<TextData>(t);
            doc->commit("Edit Type Layer");
            return {};
        }
        if (tc == "AdjL") {
            QJsonObject p;
            const int k = l && l->adjustment ? adjustment(str(to, "_class"), to, &p) : -1;
            if (k < 0)
                return "This step needs an adjustment layer.";
            l->adjustment = std::make_shared<AdjustmentData>(AdjustmentData{AdjKind(k), p});
            doc->commit(Adjustments::name(AdjKind(k)));
            return {};
        }
        if (tc == "contentLayer") {
            FillData f;
            if (!l || !l->fill || !fillOf(to, &f))
                return "This step needs a fill layer.";
            l->fill = std::make_shared<FillData>(f);
            doc->commit("Change Fill");
            return {};
        }
        if (tc == "Chnl") {
            const int c = channelOf(ref.all[0].toMap());
            if (c < Channels::kAlphaBase)
                return "This step needs an alpha channel.";
            ChannelList list = Channels::list(doc);
            if (to.contains("Nm  "))
                list.list[size_t(c - Channels::kAlphaBase)].name = str(to, "Nm  ");
            Channels::setList(doc, list);
            doc->commit("Channel Options");
            return {};
        }
        return "This setting can't be changed here.";
    }
    if (ev == "Mk  ") {
        if (tc == "SnpS") {
            const int snap = doc->newSnapshot(str(d, "Nm  ").isEmpty() ? doc->nextSnapshotName() : str(d, "Nm  "));
            Q_UNUSED(snap);
            return {};
        }
        const QVariantMap nw = map(d, "Nw  "), use = map(d, "Usng");
        const QString cls = shortName(d.value("Nw  ").typeId() == QMetaType::QString ? str(d, "Nw  ") : str(nw, "_class"));
        if (cls == "Chnl") {
            const Ref at(d.value("At  "));
            if (!at.isEmpty() && channelOf(at.of("Chnl")) == kMask)
                return makeLayerMask();
            ChannelList list = Channels::list(doc);
            AlphaChannel c;
            c.name = str(nw, "Nm  ");
            for (int i = 1; c.name.isEmpty(); ++i) {
                const QString n = QString("Alpha %1").arg(i);
                if (std::none_of(list.list.begin(), list.list.end(), [&](const AlphaChannel& a) { return a.name == n; }))
                    c.name = n;
            }
            c.image = QImage(doc->size(), QImage::Format_Grayscale8);
            c.image.fill(0);
            list.list.push_back(c);
            Channels::setList(doc, list);
            doc->commit("New Channel");
            doc->setActiveChannel(Channels::kAlphaBase + int(list.list.size()) - 1);
            return {};
        }
        if (cls == "Gd  ") {
            const bool vertical = shortName(str(nw, "Ornt")) == "Vrtc";
            doc->addGuide(vertical, px(nw, "Pstn", vertical ? doc->width() : doc->height()));
            return {};
        }
        if (tc.isEmpty() && cls == "Lyr ") { // the way very old actions say it
            QVariantMap as = nw;
            as.remove("_class");
            return applyLayer(doc->addLayer(str(nw, "Nm  ")), as, true);
        }
        if (tc == "Lyr ") {
            Layer* n = doc->addLayer(str(use, "Nm  "));
            if (d.value("below").toBool() && n->indexInParent() > 1)
                doc->lowerLayer(n);
            return use.isEmpty() ? QString() : applyLayer(n, use, true);
        }
        if (tc == "layerSection") {
            Layer* g = d.contains("From") ? doc->groupSelectedLayers() : doc->addGroup(str(use, "Nm  "));
            return g && !use.isEmpty() ? applyLayer(g, use, true) : QString();
        }
        if (tc == "AdjL" || tc == "contentLayer")
            return makeContent(use);
        if (tc == "BckL")
            return menu("Layer/New/Background from Layer");
        if (tc == "TxLr") {
            TextData t;
            const QVariantMap run0 = map(use.value("Txtt").toList().value(0).toMap(), "TxtS");
            CharStyle s;
            s.color = host.color(true);
            if (run0.contains("FntN"))
                s.family = str(run0, "FntN");
            if (run0.contains("FntS"))
                s.style = str(run0, "FntS");
            s.size = str(run0, "_uSz  ") == "#Pxl" ? num(run0, "Sz  ", 24) * 72 / doc->dpi() : num(run0, "Sz  ", 24);
            if (const QColor q = PsdNative::color(map(run0, "Clr ")); q.isValid())
                s.color = q;
            t.typingStyle = s;
            t.paras.resize(1);
            t.insert(0, QString(str(use, "Txt ")).replace('\r', '\n'), s);
            const QString align = shortName(str(map(use.value("paragraphStyleRange").toList().value(0).toMap(), "paragraphStyle"), "Algn"));
            t.applyPara(0, int(t.text.size()), [&](ParaStyle& p) { p.align = align == "Cntr" ? 1 : align == "Rght" ? 2 : 0; });
            const QVariantMap at = map(use, "TxtC");
            // The click point is recorded in percent, also by versions that leave the unit out.
            const double x = at.contains("_uHrzn") ? px(at, "Hrzn", doc->width()) : num(at, "Hrzn", 25) * doc->width() / 100;
            const double y = at.contains("_uVrtc") ? px(at, "Vrtc", doc->height()) : num(at, "Vrtc", 50) * doc->height() / 100;
            t.transform = QTransform::fromTranslate(x, y);
            Layer* n = doc->addLayer(t.layerName());
            n->hi = QImage();
            TextTool::renderInto(doc, n, t);
            n->text = std::make_shared<TextData>(t);
            doc->commit("Type Layer");
            return {};
        }
        if (tc == "Dcmn" || cls == "Dcmn") {
            if (!host.add)
                return "A new document can't be made here.";
            const double dpi = num(nw, "Rslt", 72);
            auto len = [&](const char* k) { return str(nw, QByteArray("_u") + k) == "#Rlt" ? num(nw, k) * dpi / 72 : num(nw, k); };
            const QSize size(std::clamp(int(std::lround(len("Wdth"))), 1, 30000), std::clamp(int(std::lround(len("Hght"))), 1, 30000));
            const QString bg = shortName(str(nw, "Fl  "));
            host.add(Document::createBlank(size.width(), size.height(), bg == "Trns" ? QColor(Qt::transparent) : bg == "BckC" ? host.color(false) : QColor(Qt::white),
                                           dpi, str(nw, "Nm  ").isEmpty() ? QString("Untitled") : str(nw, "Nm  ")));
            return {};
        }
        return "This can't be made here.";
    }
    if (ev == "Dlt ") {
        if (ref.isEmpty()) {
            if (l && !doc->hasSelection() && !l->isBackground)
                doc->deleteSelectedLayers();
            else
                ImageOps::clearSelection(doc, host.color(false));
            return {};
        }
        if (tc == "Lyr ") {
            Layer* t = layerOf(ref.all[0].toMap());
            if (!t)
                return "That layer isn't here.";
            if (t == l && doc->selectedLayers().size() > 1)
                doc->deleteSelectedLayers();
            else
                doc->deleteLayer(t);
            return {};
        }
        if (tc == "Chnl") {
            const int c = channelOf(ref.all[0].toMap());
            if (c == kMask) {
                if (!l || l->mask.isNull())
                    return "This layer has no mask.";
                if (d.value("Aply").toBool())
                    return menu("Layer/Layer Mask/Apply");
                l->mask = LayerMask();
                doc->setMaskEditing(false);
                doc->commit("Delete Layer Mask");
                return {};
            }
            if (c < Channels::kAlphaBase)
                return c == kNone ? QString("That channel isn't here.") : QString("Only alpha channels can be deleted.");
            ChannelList list = Channels::list(doc);
            doc->setActiveChannel(Channels::kComposite);
            list.list.erase(list.list.begin() + (c - Channels::kAlphaBase));
            Channels::setList(doc, list);
            doc->commit("Delete Channel");
            return {};
        }
        if (tc == "SnpS" || tc == "HstS") // tidying up the History panel changes nothing in the picture
            return {};
        return "This can't be deleted here.";
    }
    if (ev == "Dplc") {
        if (tc == "Lyr ") {
            Layer* t = layerOf(ref.all[0].toMap());
            if (!t)
                return "That layer isn't here.";
            Layer* n = doc->duplicateLayer(t);
            if (n && !n->visible) // the copy of a hidden layer shows
                doc->setLayerVisible(n, true);
            if (n && !str(d, "Nm  ").isEmpty())
                applyLayer(n, {{"Nm  ", str(d, "Nm  ")}}, true);
            return {};
        }
        if (tc == "Chnl") {
            QImage img;
            const QString why = channelMask(ref, &img);
            if (!why.isEmpty())
                return why;
            if (ref.key == "fsel" && !doc->hasSelection())
                return "Nothing is selected.";
            ChannelList list = Channels::list(doc);
            AlphaChannel c;
            const int from = channelOf(ref.all[0].toMap());
            c.name = str(d, "Nm  ");
            if (c.name.isEmpty())
                c.name = from >= Channels::kAlphaBase ? list.list[size_t(from - Channels::kAlphaBase)].name + " copy"
                       : from >= 0 ? Channels::colorChannelNames(Channels::setup(doc).mode).value(from) + " copy"
                                   : QString("Alpha %1").arg(list.list.size() + 1);
            c.image = img;
            if (ref.key != "fsel" && d.value("Invr").toBool())
                c.image.invertPixels();
            list.list.push_back(c);
            Channels::setList(doc, list);
            doc->commit(ref.key == "fsel" ? "Save Selection" : "Duplicate Channel");
            if (ref.key != "fsel")
                doc->setActiveChannel(Channels::kAlphaBase + int(list.list.size()) - 1);
            return {};
        }
        if (tc == "Dcmn") {
            if (!host.add)
                return "A new document can't be made here.";
            Document* copy = Document::fromState(doc->currentState(), str(d, "Nm  ").isEmpty() ? doc->displayName() + " copy" : str(d, "Nm  "), nullptr);
            if (doc->hasPages())
                copy->takeExtras(*doc);
            if (d.value("Mrgd").toBool())
                copy->flatten();
            host.add(copy);
            return {};
        }
        return "This can't be copied here.";
    }
    if (ev == "slct") {
        if (tc == "Lyr ") {
            Layer* t = layerOf(ref.all[0].toMap());
            if (!t)
                return QString("There is no layer \"%1\".").arg(ref.value);
            const QString more = str(d, "selectionModifier");
            if (more == "addToSelection" || more == "addToSelectionContinuous") {
                auto sel = doc->selectedLayers();
                sel.push_back(t);
                doc->setSelectedLayers(sel);
            } else {
                doc->setActiveLayer(t);
            }
            return {};
        }
        if (tc == "Chnl") {
            const int c = channelOf(ref.all[0].toMap());
            if (c == kNone)
                return QString("There is no channel \"%1\".").arg(ref.value);
            doc->setMaskEditing(c == kMask);
            if (c != kMask)
                doc->setActiveChannel(c >= -1 ? c : Channels::kComposite);
            return {};
        }
        if (tc == "SnpS") {
            const auto& snaps = doc->snapshots();
            for (int i = 0; i < int(snaps.size()); ++i)
                if (ref.form == "name" ? snaps[size_t(i)].name == ref.value : i == ref.raw.toInt() - 1) {
                    doc->restoreSnapshot(i);
                    return {};
                }
            return QString("There is no snapshot \"%1\".").arg(ref.value);
        }
        if (tc == "HstS") {
            const int to = ref.form == "rele" ? doc->historyIndex() + ref.raw.toInt() : ref.value == "Prvs" ? doc->historyIndex() - 1 : -1;
            if (to < 0 || to >= int(doc->history().size()))
                return "That history step isn't here.";
            doc->jumpToHistory(to);
            return {};
        }
        return {}; // tools, brushes, view commands: nothing changes in the picture
    }
    if (ev == "Shw " || ev == "Hd  ") {
        const QVariant list = d.value("null").toList().value(0);
        const Ref r(list.typeId() == QMetaType::QVariantList ? list : d.value("null"));
        Layer* t = r.isEmpty() ? l : layerOf(r.all[0].toMap());
        if (!t)
            return "That layer isn't here.";
        doc->setLayerVisible(t, ev == "Shw ");
        return {};
    }
    if (ev == "Fl  ")
        return fill();
    if (ev == "Strk")
        return stroke();
    if (ev == "Trnf")
        return transform();
    if (ev == "Grdn")
        return gradientStroke();
    if (ev == "Flip" || ev == "Rtte") {
        // A photo that is nothing but its Background turns as a whole.
        const bool photo = l && l->isBackground && doc->root()->children.size() == 1 && !doc->hasSelection() && doc->editingAlpha() < 0;
        const bool all = tc == "Dcmn" || tc.isEmpty() || (tc == "Lyr " && photo);
        const bool horiz = shortName(str(d, "Axis")) == "Hrzn";
        const double a = num(d, "Angl", 90);
        if (all) {
            if (ev == "Flip")
                ImageOps::flipCanvas(doc, horiz);
            else if (std::fabs(std::fabs(a) - 180) < 1e-6 || std::fabs(std::fabs(a) - 90) < 1e-6)
                ImageOps::rotateCanvas(doc, int(std::lround(a)));
            else
                ImageOps::rotateCanvasArbitrary(doc, a, false, host.color(false));
            return {};
        }
        QVariantMap m = ev == "Flip" ? QVariantMap{{horiz ? "Wdth" : "Hght", -100.0}, {horiz ? "_uWdth" : "_uHght", "#Prc"}, {"null", d.value("null")}}
                                     : QVariantMap{{"Angl", a}, {"null", d.value("null")}};
        return Player(m, host).run("Trnf");
    }
    if (ev == "Rset" || ev == "Exch") {
        const QColor f = host.color(true), b = host.color(false);
        const bool swap = ev == "Exch";
        host.setColor(true, swap ? b : QColor(Qt::black));
        host.setColor(false, swap ? f : QColor(Qt::white));
        return {};
    }
    if (ev == "AddT" || ev == "SbtF" || ev == "IntW")
        return setSelection(ev == "AddT" ? 1 : ev == "SbtF" ? 2 : 3);
    if (ev == "Add " || ev == "Sbtr" || ev == "Intr") {
        // Saving the selection into a channel, or a channel into the selection.
        const Ref other(d.contains("T   ") ? d.value("T   ") : d.contains("From") ? d.value("From") : d.value("With"));
        const int mode = ev == "Add " ? 1 : ev == "Sbtr" ? 2 : 3;
        static const SelectionMode modes[] = {SelectionMode::New, SelectionMode::Add, SelectionMode::Subtract, SelectionMode::Intersect};
        // "add <channel> to <the selection>": the selection changes.
        const bool intoSelection = other.key == "fsel";
        const Ref& source = intoSelection ? ref : other;
        QImage mask;
        const QString why = channelMask(source, &mask);
        if (!why.isEmpty())
            return why;
        if (intoSelection || ref.key == "fsel") {
            doc->setSelection(ToolUtil::combineSelection(doc->selection(), mask, modes[mode]), "Load Selection");
            return {};
        }
        const int c = channelOf(ref.all.value(0).toMap());
        if (c < Channels::kAlphaBase)
            return "That channel isn't here.";
        ChannelList list = Channels::list(doc);
        AlphaChannel& a = list.list[size_t(c - Channels::kAlphaBase)];
        a.image = ToolUtil::combineSelection(a.image, mask, modes[mode]);
        Channels::setList(doc, list);
        doc->commit("Save Selection");
        return {};
    }
    if (ev == "Fthr" || ev == "Expn" || ev == "Cntc" || ev == "Brdr" || ev == "Smth" || ev == "Grow" || ev == "Smlr") {
        if (!doc->hasSelection())
            return "Nothing is selected.";
        const QImage& s = doc->selection();
        const int by = std::max(1, int(std::lround(px(d, "By  ", 100, px(d, "Wdth", 100, 1)))));
        QImage out;
        if (ev == "Fthr")
            out = SelectOps::feather(s, px(d, "Rds ", 100, 1));
        else if (ev == "Expn")
            out = SelectOps::expand(s, by);
        else if (ev == "Cntc")
            out = SelectOps::contract(s, by);
        else if (ev == "Brdr")
            out = SelectOps::border(s, by);
        else if (ev == "Smth")
            out = SelectOps::smooth(s, std::max(1, int(px(d, "Rds ", 100, by))));
        else
            out = SelectOps::growSimilar(SelectOps::samplingImage(doc, false), s, int(num(d, "Tlrn", 32)), ev == "Grow");
        doc->setSelection(out, "Selection");
        return {};
    }
    if (ev == "move") {
        const QVariantMap off = map(d, "T   ");
        if (ref.key == "fsel" && !off.isEmpty())
            return setSelection(0);
        if (!off.isEmpty() && shortName(str(off, "_class")) == "Ofst") {
            QVariantMap m{{"Ofst", off}};
            if (tc == "Lyr ")
                m["null"] = d.value("null");
            return Player(m, host).run("Trnf");
        }
        const Ref to(d.value("T   "));
        Layer* t = layerOf(ref.all.value(0).toMap());
        if (!t || t->isBackground)
            return t ? QString("The Background layer always stays at the bottom.") : QString("That layer isn't here.");
        if (to.form == "indx") {
            Layer* p = t->parent;
            const bool bg = !doc->root()->children.empty() && doc->root()->children.front()->isBackground;
            // Counted from the bottom, 0 just above the Background.
            int i = to.raw.toInt() + (bg && to.raw.toInt() == 0 && p == doc->root() ? 1 : 0);
            i = std::clamp(i, 0, int(p->children.size()));
            if (i > t->indexInParent() + 1 || i < t->indexInParent())
                doc->moveLayer(t, p, i);
            return {};
        }
        doc->setSelectedLayers({t});
        if (to.value == "Frnt")
            doc->arrangeSelected(Document::Arrange::Front);
        else if (to.value == "Back")
            doc->arrangeSelected(Document::Arrange::Back);
        else
            doc->arrangeSelected(to.value == "Bckw" || to.value == "Prvs" || (to.form == "rele" && to.raw.toInt() < 0) ? Document::Arrange::Backward
                                                                                                                      : Document::Arrange::Forward);
        return {};
    }
    if (ev == "copy") {
        const QVariantMap off = map(d, "T   ");
        if (!off.isEmpty()) {
            if (!doc->hasSelection())
                return "Nothing is selected.";
            QString why;
            if (!paintable(l, &why))
                return why;
            copySelected(QPoint(int(std::lround(px(off, "Hrzn", doc->width()))), int(std::lround(px(off, "Vrtc", doc->height())))));
            return {};
        }
        return menu("Edit/Copy");
    }
    if (ev == "Lvls" || ev == "Crvs" || ev == "HStr" || ev == "ClrB" || ev == "ChnM" || ev == "GrMp" || ev == "SlcC" || ev == "Exps" || ev == "vibrance"
        || ev == "blackAndWhite" || ev == "photoFilter") {
        QJsonObject p;
        const int k = adjustment(ev, d, &p);
        if (k < 0)
            return "These settings aren't known.";
        return host.play({"adjust", QString::number(k), Adjustments::name(AdjKind(k)), p, true, false});
    }
    if (ev == "CnvS") {
        auto side = [&](const char* k, int now) {
            if (!d.contains(k))
                return now;
            const double v = px(d, k, now);
            return std::clamp(int(std::lround(d.value("Rltv").toBool() ? now + v : v)), 1, 300000);
        };
        const QSize s(side("Wdth", doc->width()), side("Hght", doc->height()));
        const QString h = shortName(str(d, "Hrzn")), v = shortName(str(d, "Vrtc"));
        const int ax = h == "Left" ? 0 : h == "Rght" ? 2 : 1, ay = v == "Top " ? 0 : v.startsWith("Btt") || v == "Btom" ? 2 : 1;
        const QVariantMap ext = map(d, "canvasExtensionColor");
        const QString kind = shortName(str(d, "canvasExtensionColorType"));
        const QColor c = !ext.isEmpty() ? PsdNative::color(ext) : kind == "Wht " ? QColor(Qt::white) : kind == "Blck" ? QColor(Qt::black)
                       : kind == "FrgC" ? host.color(true) : host.color(false);
        ImageOps::crop(doc, QRect(QPoint(-(s.width() - doc->width()) * ax / 2, -(s.height() - doc->height()) * ay / 2), s), true, c, "Canvas Size");
        return {};
    }
    if (ev == "ImgS" || ev == "3caa3434-cb67-11d1-bc43-0060b0a13dc4") {
        const double dpi = num(d, "Rslt", 0);
        double w = px(d, "Wdth", doc->width(), 0), h = px(d, "Hght", doc->height(), 0);
        const double ratio = double(doc->height()) / doc->width();
        if (ev != "ImgS") { // Fit Image: inside a box
            const double k = std::min(w > 0 ? w / doc->width() : 1e9, h > 0 ? h / doc->height() : 1e9);
            if (k > 1e8)
                return {};
            w = doc->width() * k;
            h = doc->height() * k;
        } else if (w <= 0 && h <= 0) {
            if (dpi > 0)
                ImageOps::changeResolution(doc, dpi);
            return {};
        } else if (w <= 0 || h <= 0 || (d.value("CnsP").toBool() && !d.contains(w > 0 ? "Hght" : "Wdth"))) {
            if (w > 0)
                h = d.value("CnsP", true).toBool() ? w * ratio : doc->height();
            else
                w = d.value("CnsP", true).toBool() ? h / ratio : doc->width();
        }
        ImageOps::ResizeOptions o;
        const QString how = shortName(str(d, "Intr"));
        o.method = how == "Nrst" ? Resample::Nearest : how == "Blnr" ? Resample::Bilinear : how == "Bcbc" ? Resample::Bicubic : how == "bicubicSharper" ? Resample::BicubicSharper
                 : how == "bicubicSmoother" ? Resample::BicubicSmoother : Resample::Automatic;
        o.dpi = dpi;
        ImageOps::resizeImage(doc, QSize(std::clamp(int(std::lround(w)), 1, 300000), std::clamp(int(std::lround(h)), 1, 300000)), o);
        return {};
    }
    if (ev == "Crop") {
        const QVariantMap r = map(d, "T   ");
        if (r.isEmpty())
            return menu("Image/Crop");
        const QRect box = QRectF(QPointF(px(r, "Left", doc->width()), px(r, "Top ", doc->height())), QPointF(px(r, "Rght", doc->width()), px(r, "Btom", doc->height()))).toRect();
        if (box.width() < 1 || box.height() < 1)
            return "The crop area is empty.";
        ImageOps::crop(doc, box, d.value("Dlt ", true).toBool(), host.color(false));
        return {};
    }
    if (ev == "Fade") {
        QString why;
        const Fade::State s = Fade::find(doc, &why);
        if (!s.ok)
            return why;
        Fade::show(doc, s, num(d, "Opct", 100) / 100, int(blendOf(str(d, "Md  "))));
        doc->commit("Fade " + s.step);
        return {};
    }
    if (ev == "Ply ") {
        const QVariantMap a = ref.of("Actn"), s = ref.of("ASet");
        const QString name = a.value("value").toString();
        if (name.isEmpty() || !host.playAction)
            return "The other action isn't known.";
        return host.playAction(s.value("value").toString(), name);
    }
    if (ev == "rasterizeLayer" || ev == "rasterizeTypeLayer") {
        if (!l || !(l->text || l->shape || l->smart || l->fill || l->style))
            return {}; // already pixels
        return menu(l->text ? "Layer/Rasterize/Type" : "Layer/Rasterize/Layer");
    }
    if (ev == "GrpL" || ev == "Ungr") {
        if (!l || l->isBackground || l->indexInParent() == 0)
            return "There is no layer below to clip to.";
        doc->setLayerClipped(l, ev == "GrpL");
        return {};
    }
    static const QHash<QString, QString> menus{
        {"cut ", "Edit/Cut"}, {"past", "Edit/Paste"}, {"PstI", "Edit/Paste Special/Paste Into"}, {"CpyM", "Edit/Copy Merged"}, {"CpTL", "Layer/New/Layer via Copy"},
        {"CtTL", "Layer/New/Layer via Cut"}, {"MrgV", "Layer/Merge Visible"}, {"Rvrt", "File/Revert"}, {"Dfnp", "Edit/Define Pattern"}, {"definePattern", "Edit/Define Pattern"},
        {"newPlacedLayer", "Layer/Smart Objects/Convert to Smart Object"}, {"trim", "Image/Trim"}};
    if (menus.contains(ev))
        return menu(menus.value(ev));
    return {}; // "nothing to do" commands (purge, clear history...)
}

const QStringList& known()
{
    static const QStringList k{"setd", "Mk  ", "Dlt ", "Dplc", "slct", "Shw ", "Hd  ", "Fl  ", "Strk", "Trnf", "Grdn", "Flip", "Rtte", "Rset", "Exch", "AddT", "SbtF", "IntW", "Add ", "Sbtr",
                               "Intr", "Fthr", "Expn", "Cntc", "Brdr", "Smth", "Grow", "Smlr", "move", "copy", "Lvls", "Crvs", "HStr", "ClrB", "ChnM", "GrMp", "SlcC", "Exps", "vibrance", "blackAndWhite",
                               "photoFilter", "CnvS", "ImgS", "3caa3434-cb67-11d1-bc43-0060b0a13dc4", "Crop", "Fade", "Ply ", "rasterizeLayer", "rasterizeTypeLayer", "GrpL", "Ungr", "cut ", "past", "PstI", "CpyM", "CpTL", "CtTL",
                               "MrgV", "Rvrt", "Dfnp", "definePattern", "newPlacedLayer", "Prge", "Cler"};
    return k;
}

QVariant shorten(const QVariant& v);

QVariant shorten(const QVariant& v)
{
    if (v.typeId() == QMetaType::QVariantMap)
        return shortNames(v.toMap());
    if (v.typeId() == QMetaType::QVariantList) {
        QVariantList l;
        for (const QVariant& x : v.toList())
            l << shorten(x);
        return l;
    }
    return v;
}

} // namespace

QString shortName(const QString& name)
{
    if (name.size() == 4 && !names().contains(name))
        return name;
    return names().value(name, name);
}

QVariantMap shortNames(const QVariantMap& m)
{
    QVariantMap out;
    for (auto it = m.begin(); it != m.end(); ++it) {
        QString k = it.key();
        if (k.startsWith("_u"))
            k = "_u" + shortName(k.mid(2));
        else if (!k.startsWith('_') && k != "form" && k != "class" && k != "value" && k != "key")
            k = shortName(k);
        const bool name = k.startsWith('_'); // "_class" and "_u...": their value is a name too
        out.insert(k, name ? QVariant(shortName(it.value().toString())) : shorten(it.value()));
    }
    return out;
}

int adjustment(const QString& what, const QVariantMap& given, QJsonObject* out)
{
    const QVariantMap d = shortNames(given);
    const QString ev = shortName(what);
    auto start = [&](AdjKind k) { *out = Adjustments::defaults(k); return int(k); };
    auto list = [&](const char* key) {
        QJsonArray a;
        for (const QVariant& v : d.value(QLatin1String(key)).toList())
            a << v.toDouble();
        return a;
    };
    // Which channel an entry of Levels or Curves is about.
    auto channel = [](const QVariantMap& a) -> QString {
        const QVariantMap r = a.value("Chnl").toList().value(0).toMap();
        const QString v = shortName(r.value("value").toString());
        return v == "Rd  " ? "r" : v == "Grn " ? "g" : v == "Bl  " ? "b" : "rgb";
    };
    if (ev == "Lvls") {
        const int k = start(AdjKind::Levels);
        for (const QVariant& v : d.value("Adjs").toList()) {
            const QVariantMap a = v.toMap();
            const QVariantList in = a.value("Inpt").toList(), o = a.value("Otpt").toList();
            (*out)[channel(a)] = QJsonArray{in.value(0, 0).toDouble(), in.value(1, 255).toDouble(), a.value("Gmm ", 1.0).toDouble(), o.value(0, 0).toDouble(), o.value(1, 255).toDouble()};
        }
        return k;
    }
    if (ev == "Crvs") {
        const int k = start(AdjKind::Curves);
        for (const QVariant& v : d.value("Adjs").toList()) {
            const QVariantMap a = v.toMap();
            QJsonArray pts;
            for (const QVariant& p : a.value("Crv ").toList()) {
                pts << p.toMap().value("Hrzn").toDouble();
                pts << p.toMap().value("Vrtc").toDouble();
            }
            if (pts.size() >= 4)
                (*out)[channel(a)] = pts;
        }
        return k;
    }
    if (ev == "HStr") {
        const int k = start(AdjKind::HueSaturation);
        (*out)["colorize"] = d.value("Clrz").toBool();
        for (const QVariant& v : d.value("Adjs").toList()) {
            const QVariantMap a = v.toMap();
            const double h = num(a, "H   "), s = num(a, "Strt"), l = num(a, "Lght");
            const int range = a.value("LclR").toInt();
            if (range <= 0) {
                (*out)["hue"] = h;
                (*out)["saturation"] = s;
                (*out)["lightness"] = l;
            } else if (range <= 6) {
                (*out)[Adjustments::hueRangeKeys()[range - 1]] =
                    QJsonArray{h, s, l, num(a, "BgnR"), num(a, "BgnS"), num(a, "EndS"), num(a, "EndR")};
            }
        }
        return k;
    }
    if (ev == "ClrB") {
        const int k = start(AdjKind::ColorBalance);
        for (const auto& [from, to] : {std::pair{"ShdL", "shadows"}, {"MdtL", "midtones"}, {"HghL", "highlights"}})
            if (const QJsonArray a = list(from); a.size() == 3)
                (*out)[to] = a;
        (*out)["preserveLuminosity"] = d.value("PrsL", true).toBool();
        return k;
    }
    if (ev == "ChnM") {
        const int k = start(AdjKind::ChannelMixer);
        auto row = [&](const char* key, const QJsonArray& def) {
            const QVariantMap m = map(d, key);
            return m.isEmpty() ? def : QJsonArray{num(m, "Rd  "), num(m, "Grn "), num(m, "Bl  "), num(m, "Cnst")};
        };
        const bool mono = d.value("Mnch").toBool();
        (*out)["monochrome"] = mono;
        if (mono) {
            (*out)["red"] = row("Gry ", {40, 40, 20, 0});
        } else {
            (*out)["red"] = row("Rd  ", {100, 0, 0, 0});
            (*out)["green"] = row("Grn ", {0, 100, 0, 0});
            (*out)["blue"] = row("Bl  ", {0, 0, 100, 0});
        }
        return k;
    }
    if (ev == "BrgC") {
        const int k = start(AdjKind::BrightnessContrast);
        (*out)["brightness"] = num(d, "Brgh");
        (*out)["contrast"] = num(d, "Cntr");
        (*out)["legacy"] = d.value("useLegacy", true).toBool(); // (older versions only knew this way and don't say so)
        return k;
    }
    if (ev == "Exps") {
        const int k = start(AdjKind::Exposure);
        (*out)["exposure"] = num(d, "Exps");
        (*out)["offset"] = num(d, "Ofst");
        (*out)["gamma"] = num(d, "gammaCorrection", 1);
        return k;
    }
    if (ev == "vibrance") {
        const int k = start(AdjKind::Vibrance);
        (*out)["vibrance"] = num(d, "vibrance");
        (*out)["saturation"] = num(d, "Strt");
        return k;
    }
    if (ev == "blackAndWhite" || ev == "BanW") {
        const int k = start(AdjKind::BlackWhite);
        for (const auto& [from, to] : {std::pair{"Rd  ", "reds"}, {"Yllw", "yellows"}, {"Ylw ", "yellows"}, {"Grn ", "greens"}, {"Cyn ", "cyans"}, {"Bl  ", "blues"}, {"Mgnt", "magentas"}})
            if (d.contains(from))
                (*out)[to] = num(d, from);
        (*out)["tint"] = d.value("useTint").toBool();
        if (const QColor c = PsdNative::color(map(d, "tintColor")); c.isValid())
            (*out)["tintColor"] = c.name();
        return k;
    }
    if (ev == "photoFilter") {
        const int k = start(AdjKind::PhotoFilter);
        if (const QColor c = PsdNative::color(map(d, "Clr ")); c.isValid())
            (*out)["color"] = c.name();
        (*out)["density"] = num(d, "Dnst", 25);
        (*out)["preserveLuminosity"] = d.value("PrsL", true).toBool();
        return k;
    }
    if (ev == "GrMp" || ev == "GdMp") {
        const int k = start(AdjKind::GradientMap);
        FillData f;
        if (LayerStyles::gradientFromPsd(d, f) && !f.stops.isEmpty()) {
            (*out)["color1"] = f.stops.first().second.name();
            (*out)["color2"] = f.stops.last().second.name();
            QJsonArray stops;
            for (const auto& s : f.stops)
                stops << QJsonArray{s.first, s.second.name()};
            if (f.stops.size() > 2)
                (*out)["stops"] = stops;
        }
        (*out)["reverse"] = d.value("Rvrs").toBool();
        return k;
    }
    if (ev == "SlcC") {
        const int k = start(AdjKind::SelectiveColor);
        (*out)["absolute"] = shortName(str(d, "Mthd")) == "Absl";
        static const QHash<QString, QString> keys{{"Rds ", "reds"}, {"Rd  ", "reds"}, {"Ylws", "yellows"}, {"Grns", "greens"}, {"Cyns", "cyans"}, {"Bls ", "blues"}, {"Mgnt", "magentas"},
                                                  {"Whts", "whites"}, {"Ntrl", "neutrals"}, {"Blks", "blacks"}};
        for (const QVariant& v : d.value("ClrC").toList()) {
            const QVariantMap a = v.toMap();
            if (const QString key = keys.value(shortName(str(a, "Clrs"))); !key.isEmpty())
                (*out)[key] = QJsonArray{num(a, "Cyn "), num(a, "Mgnt"), num(a, "Ylw "), num(a, "Blck")};
        }
        return k;
    }
    if (ev == "Invr")
        return start(AdjKind::Invert);
    if (ev == "Pstr") {
        const int k = start(AdjKind::Posterize);
        (*out)["levels"] = int(num(d, "Lvls", 4));
        return k;
    }
    if (ev == "Thrs") {
        const int k = start(AdjKind::Threshold);
        (*out)["level"] = int(num(d, "Lvl ", 128));
        return k;
    }
    return -1;
}

bool filterStep(const QString& event, const QVariantMap& given, ActionStep& out)
{
    const QVariantMap d = shortNames(given);
    struct Map {
        const char *code, *longName, *id, *name;
        std::vector<std::pair<const char*, const char*>> params; // theirs, ours
    };
    static const std::vector<Map> maps{
        {"ClrP", "coloredPencil", "coloredPencil", "Colored Pencil", {{"Pncl", "width"}, {"StrP", "pressure"}, {"PprB", "paper"}}},
        {"Ct  ", "cutout", "cutout", "Cutout", {{"NmbL", "levels"}, {"EdgS", "simplicity"}, {"EdgF", "fidelity"}}},
        {"DryB", "dryBrush", "dryBrush", "Dry Brush", {{"BrsS", "size"}, {"BrsD", "detail"}, {"Txtr", "texture"}}},
        {"FlmG", "filmGrain", "filmGrain", "Film Grain", {{"Grn ", "grain"}, {"HghA", "highlight"}, {"Intn", "intensity"}}},
        {"Frsc", "fresco", "fresco", "Fresco", {{"BrsS", "size"}, {"BrsD", "detail"}, {"Txtr", "texture"}}},
        {"NGlw", "neonGlow", "neonGlow", "Neon Glow", {{"Sz  ", "size"}, {"Brgh", "brightness"}}},
        {"PntD", "paintDaubs", "paintDaubs", "Paint Daubs", {{"BrsS", "size"}, {"Shrp", "sharpness"}}},
        {"PltK", "paletteKnife", "paletteKnife", "Palette Knife", {{"StrS", "size"}, {"StDt", "detail"}, {"Sftn", "softness"}}},
        {"PlsW", "plasticWrap", "plasticWrap", "Plastic Wrap", {{"HghS", "strength"}, {"Dtl ", "detail"}, {"Smth", "smoothness"}}},
        {"PstE", "posterEdges", "posterEdges", "Poster Edges", {{"EdgT", "thickness"}, {"EdgI", "intensity"}, {"Pstr", "levels"}}},
        {"RghP", "roughPastels", "roughPastels", "Rough Pastels", {{"StrL", "length"}, {"StDt", "detail"}, {"Scln", "scaling"}, {"Rlf ", "relief"}, {"InvT", "invert"}}},
        {"SmdS", "smudgeStick", "smudgeStick", "Smudge Stick", {{"StrL", "length"}, {"HghA", "highlight"}, {"Intn", "intensity"}}},
        {"Spng", "sponge", "sponge", "Sponge", {{"BrsS", "size"}, {"Dfnt", "definition"}, {"Smth", "smoothness"}}},
        {"Undr", "underpainting", "underpainting", "Underpainting", {{"BrsS", "size"}, {"TxtC", "coverage"}, {"Scln", "scaling"}, {"Rlf ", "relief"}, {"InvT", "invert"}}},
        {"Wtrc", "watercolor", "watercolor", "Watercolor", {{"BrsD", "detail"}, {"ShdI", "shadow"}, {"Txtr", "texture"}}},
        {"AccE", "accentedEdges", "accentedEdges", "Accented Edges", {{"EdgW", "width"}, {"EdgB", "brightness"}, {"Smth", "smoothness"}}},
        {"AngS", "angledStrokes", "angledStrokes", "Angled Strokes", {{"DrcB", "balance"}, {"StrL", "length"}, {"Shrp", "sharpness"}}},
        {"Crsh", "crosshatch", "crosshatch", "Crosshatch", {{"StrL", "length"}, {"Shrp", "sharpness"}, {"Strg", "strength"}}},
        {"DrkS", "darkStrokes", "darkStrokes", "Dark Strokes", {{"Blnc", "balance"}, {"BlcI", "black"}, {"WhtI", "white"}}},
        {"InkO", "inkOutlines", "inkOutlines", "Ink Outlines", {{"StrL", "length"}, {"DrkI", "dark"}, {"LghI", "light"}}},
        {"Spt ", "spatter", "spatter", "Spatter", {{"SprR", "radius"}, {"Smth", "smoothness"}}},
        {"SprS", "sprayedStrokes", "sprayedStrokes", "Sprayed Strokes", {{"StrL", "length"}, {"SprR", "radius"}}},
        {"Smie", "sumie", "sumie", "Sumi-e", {{"StrW", "width"}, {"StrP", "pressure"}, {"Cntr", "contrast"}}},
        {"DfsG", "diffuseGlow", "diffuseGlow", "Diffuse Glow", {{"Grns", "grain"}, {"GlwA", "glow"}, {"ClrA", "clear"}}},
        {"Gls ", "glass", "glass", "Glass", {{"Dstr", "distortion"}, {"Smth", "smoothness"}, {"Scln", "scaling"}, {"InvT", "invert"}}},
        {"OcnR", "oceanRipple", "oceanRipple", "Ocean Ripple", {{"RplS", "size"}, {"RplM", "magnitude"}}},
        {"BsRl", "basRelief", "basRelief", "Bas Relief", {{"Dtl ", "detail"}, {"Smth", "smoothness"}}},
        {"ChlC", "chalkCharcoal", "chalkCharcoal", "Chalk & Charcoal", {{"ChrA", "charcoal"}, {"ChlA", "chalk"}, {"StrP", "pressure"}}},
        {"Chrc", "charcoal", "charcoal", "Charcoal", {{"ChAm", "thickness"}, {"Dtl ", "detail"}, {"LgDr", "balance"}}},
        {"Chrm", "chrome", "chrome", "Chrome", {{"Dtl ", "detail"}, {"Smth", "smoothness"}}},
        {"CntC", "conteCrayon", "conteCrayon", "Conté Crayon", {{"FrgL", "fg"}, {"BckL", "bg"}, {"Scln", "scaling"}, {"Rlf ", "relief"}, {"InvT", "invert"}}},
        {"GraP", "graphicPen", "graphicPen", "Graphic Pen", {{"StrL", "length"}, {"LgDr", "balance"}}},
        {"HlfS", "halftoneScreen", "halftonePattern", "Halftone Pattern", {{"HlSz", "size"}, {"Cntr", "contrast"}}},
        {"NtPr", "notePaper", "notePaper", "Note Paper", {{"ImgB", "balance"}, {"Grns", "grain"}, {"Rlf ", "relief"}}},
        {"Phtc", "photocopy", "photocopy", "Photocopy", {{"Dtl ", "detail"}, {"Drkn", "darkness"}}},
        {"Plst", "plaster", "plaster", "Plaster", {{"ImgB", "balance"}, {"Smth", "smoothness"}}},
        {"Rtcl", "reticulation", "reticulation", "Reticulation", {{"Dnst", "density"}, {"BlcL", "fg"}, {"WhtL", "bg"}}},
        {"Stmp", "stamp", "stamp", "Stamp", {{"LgDr", "balance"}, {"Smth", "smoothness"}}},
        {"TrnE", "tornEdges", "tornEdges", "Torn Edges", {{"ImgB", "balance"}, {"Smth", "smoothness"}, {"Cntr", "contrast"}}},
        {"WtrP", "waterPaper", "waterPaper", "Water Paper", {{"FbrL", "fiber"}, {"Brgh", "brightness"}, {"Cntr", "contrast"}}},
        {"GlwE", "glowingEdges", "glowingEdges", "Glowing Edges", {{"EdgW", "width"}, {"EdgB", "brightness"}, {"Smth", "smoothness"}}},
        {"Crql", "craquelure", "craquelure", "Craquelure", {{"CrcS", "spacing"}, {"CrcD", "depth"}, {"CrcB", "brightness"}}},
        {"Grn ", "grain", "grain", "Grain", {{"Intn", "intensity"}, {"Cntr", "contrast"}}},
        {"MscT", "mosaicTiles", "mosaicTiles", "Mosaic Tiles", {{"TlSz", "size"}, {"GrtW", "grout"}, {"LghG", "lighten"}}},
        {"Ptch", "patchwork", "patchwork", "Patchwork", {{"SqrS", "size"}, {"Rlf ", "relief"}}},
        {"StnG", "stainedGlass", "stainedGlass", "Stained Glass", {{"ClSz", "cell"}, {"BrdT", "border"}, {"LghI", "light"}}},
        {"Txtz", "texturizer", "texturizer", "Texturizer", {{"Scln", "scaling"}, {"Rlf ", "relief"}, {"InvT", "invert"}}},
        {"Pntl", "pointillize", "pointillize", "Pointillize", {{"ClSz", "cell"}}},
        {"Crst", "crystallize", "crystallize", "Crystallize", {{"ClSz", "cell"}}},
        {"Mztn", "mezzotint", "mezzotint", "Mezzotint", {}},
        {"Rple", "ripple", "ripple", "Ripple", {{"Amnt", "amount"}}},
        {"ZgZg", "zigZag", "zigzag", "ZigZag", {{"Amnt", "amount"}, {"NmbR", "ridges"}}},
        {"Twrl", "twirl", "twirl", "Twirl", {{"Angl", "angle"}}},
        {"Sphr", "spherize", "spherize", "Spherize", {{"Amnt", "amount"}}},
        {"Pnch", "pinch", "pinch", "Pinch", {{"Amnt", "amount"}}},
        {"Plr ", "polar", "polar", "Polar Coordinates", {}},
        {"Wave", "wave", "wave", "Wave", {{"SclH", "xscale"}, {"SclV", "yscale"}}},
        {"Shr ", "shear", "shear", "Shear", {}},
        {"DstS", "dustAndScratches", "dustScratches", "Dust & Scratches", {{"Rds ", "radius"}, {"Thsh", "threshold"}}},
        {"Embs", "emboss", "emboss", "Emboss", {{"Angl", "angle"}, {"Hght", "height"}, {"Amnt", "amount"}}},
        {"Ofst", "offset", "offset", "Offset", {{"Hrzn", "h"}, {"Vrtc", "v"}}},
        {"ClrH", "colorHalftone", "colorHalftone", "Color Halftone", {{"Rds ", "radius"}}},
        {"Tls ", "tiles", "tiles", "Tiles", {{"TlNm", "number"}, {"TlOf", "offset"}}},
        {"Wnd ", "wind", "wind", "Wind", {}},
        {"RdlB", "radialBlur", "radialBlur", "Radial Blur", {{"Amnt", "amount"}}},
        {"Trc ", "traceContour", "traceContour", "Trace Contour", {{"Lvl ", "level"}}},
        {"Fct ", "facet", "facet", "Facet", {}},
        {"surfaceBlur", "surfaceBlur", "surfaceBlur", "Surface Blur", {{"Rds ", "radius"}, {"Thsh", "threshold"}}},
    };
    // Events with several meanings (a plain "Offset" also moves things) only count with their filter's own name.
    const Map* m = nullptr;
    const QString code = str(d, "_class");
    for (const Map& x : maps)
        if (event == QLatin1String(x.longName) || event == QLatin1String(x.code) || (!code.isEmpty() && code == QLatin1String(x.code) && event != "make"))
            m = &x;
    if (!m)
        return false;
    out = {"filter", m->id, m->name, {}, true, false};
    QJsonObject p;
    for (const auto& [from, to] : m->params)
        if (const QVariant v = d.value(QLatin1String(from)); v.isValid())
            p[to] = v.typeId() == QMetaType::Bool ? QJsonValue(v.toBool()) : QJsonValue(v.toDouble());
    // Choices.
    auto pick = [&](const char* key, const char* ours, std::initializer_list<const char*> values) {
        const QString v = shortName(str(d, key));
        int i = 0;
        for (const char* x : values) {
            if (v == QLatin1String(x))
                p[ours] = i;
            ++i;
        }
    };
    const QString id = m->id;
    if (d.contains("LghD") && (id == "basRelief" || id == "roughPastels" || id == "underpainting" || id == "conteCrayon" || id == "texturizer"))
        pick("LghD", "light", {"LDBt", "LDBL", "LDLf", "LDTL", "LDTp", "LDTR", "LDRg", "LDBR"});
    if (id == "plaster")
        pick("LghP", "light", {"LPBt", "LPBL", "LPLf", "LPTL", "LPTp", "LPTR", "LPRg", "LPBR"});
    if (id == "glass")
        pick("TxtT", "texture", {"TxBl", "TxCa", "TxFr", "TxTL"});
    else if (d.contains("TxtT"))
        pick("TxtT", "texture", {"TxBr", "TxBu", "TxCa", "TxSt"});
    if (id == "grain")
        pick("Grnt", "type", {"GrnR", "GrSf", "GrSr", "GrCl", "GrCn", "GrnE", "GrSt", "GrnH", "GrnV", "GrSp"});
    if (id == "ripple")
        pick("RplS", "size", {"Sml ", "Mdm ", "Lrg "});
    if (id == "mezzotint")
        pick("MztT", "type", {"FnDt", "MdmD", "CrsD", "ShrL", "LngL", "ShSt"});
    if (id == "polar")
        pick("Cnvr", "mode", {"RctP", "PlrR"});
    if (id == "offset")
        pick("Fl  ", "edge", {"Bckg", "Rpt ", "Wrp "});
    if (id == "halftonePattern")
        pick("ScrT", "type", {"ScrC", "ScrD", "ScrL"});
    if (id == "wind") {
        pick("WndM", "method", {"Wnd ", "Blst", "Stgr"});
        pick("Drct", "direction", {"Rght", "Left"});
    }
    if (id == "wave") { // several waves of random length: the middle of their ranges
        const int n = std::max(1, int(num(d, "NmbG", 1)));
        p["wavelength"] = (num(d, "WLMn", 10) + num(d, "WLMx", 120)) / 2;
        p["amplitude"] = (num(d, "AmMn", 5) + num(d, "AmMx", 35)) / 2 * std::sqrt(double(n)) / (n > 1 ? 1.4 : 1);
        pick("Wvtp", "type", {"WvSn", "WvTr", "WvSq"});
    }
    if (id == "shear") { // a curve through points (-128..127 across, 0..255 down): its ends and middle
        const QVariantList pts = d.value("ShrP").toList();
        auto at = [&](double y) {
            for (int i = 0; i + 1 < pts.size(); ++i) {
                const QVariantMap a = pts[i].toMap(), b = pts[i + 1].toMap();
                const double y0 = num(a, "Vrtc"), y1 = num(b, "Vrtc");
                if (y >= y0 && y <= y1)
                    return (num(a, "Hrzn") + (num(b, "Hrzn") - num(a, "Hrzn")) * (y1 > y0 ? (y - y0) / (y1 - y0) : 0)) / 1.28;
            }
            return pts.isEmpty() ? 0.0 : num(pts.last().toMap(), "Hrzn") / 1.28;
        };
        p["top"] = at(0);
        p["middle"] = at(127);
        p["bottom"] = at(255);
    }
    out.params = p;
    return true;
}

bool knows(const QString& event, const QVariantMap& settings)
{
    const QString ev = shortName(event);
    if (!known().contains(ev))
        return false;
    const QVariantMap d = shortNames(settings);
    const Ref r(d.value("null"));
    if (ev == "slct" && r.cls == "Mn  ") {
        // Menu entries that only change the view are fine; others would have done something.
        return true;
    }
    if (ev == "Mk  ") {
        static const QStringList can{"SnpS", "Lyr ", "layerSection", "AdjL", "contentLayer", "TxLr", "BckL", "Dcmn"};
        const QString cls = shortName(d.value("Nw  ").typeId() == QMetaType::QString ? str(d, "Nw  ") : str(map(d, "Nw  "), "_class"));
        return can.contains(r.cls) || cls == "Chnl" || cls == "Gd  " || cls == "Dcmn" || (r.isEmpty() && cls == "Lyr ");
    }
    if (ev == "setd") {
        const QString to = shortName(str(map(d, "T   "), "_class"));
        static const QStringList can{"Lyr ", "Clr ", "TxLr", "AdjL", "contentLayer"};
        return r.key == "fsel" || r.key == "Lefx" || r.key == "warp" || can.contains(r.cls) || to == "Lyr " || to == "Lefx" || (r.cls == "Chnl" && to == "Chnl");
    }
    if (ev == "Lvls" || ev == "Crvs")
        return !d.value("Adjs").toList().isEmpty() || !(d.value("Auto").toBool() || d.value("AuCo").toBool());
    return true;
}

QString play(const QString& event, const QVariantMap& settings, const Host& host)
{
    if (!host.doc)
        return "No document is open.";
    const QVariantMap d = shortNames(settings);
    return Player(d, host).run(shortName(event));
}

} // namespace PsEvents
