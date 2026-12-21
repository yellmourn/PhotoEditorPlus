#include "LensProfiles.h"

#include "ExtraFormats.h"
#include "RawDecode.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QMutex>
#include <QRegularExpression>
#include <QSet>
#include <QXmlStreamReader>

#include <cstring>

#include <algorithm>
#include <cmath>
#include <map>

namespace LensProfiles {

namespace {

struct Camera { QString maker, model, mount; double crop = 0; };

struct Db {
    std::vector<Lens> lenses;
    std::vector<Camera> cameras;
};

double aspectValue(const QString& s)
{
    const int colon = s.indexOf(':');
    if (colon > 0) {
        const double a = s.left(colon).toDouble(), b = s.mid(colon + 1).toDouble();
        return a > 0 && b > 0 ? std::max(a, b) / std::min(a, b) : 1.5;
    }
    const double v = s.toDouble();
    return v >= 1 ? v : 1.5;
}

double attr(const QXmlStreamAttributes& a, const char* name, double def = 0)
{
    const QStringView v = a.value(QLatin1String(name));
    return v.isEmpty() ? def : v.toDouble();
}

void readFile(QXmlStreamReader& x, Db& db)
{
    while (!x.atEnd()) {
        if (!x.readNextStartElement())
            continue;
        const QStringView n = x.name();
        if (n == u"lensdatabase")
            continue;
        if (n == u"camera") {
            Camera c;
            while (x.readNextStartElement()) {
                const bool lang = x.attributes().hasAttribute("lang");
                if (x.name() == u"maker" && !lang)
                    c.maker = x.readElementText();
                else if (x.name() == u"model" && !lang)
                    c.model = x.readElementText();
                else if (x.name() == u"mount" && c.mount.isEmpty())
                    c.mount = x.readElementText();
                else if (x.name() == u"cropfactor")
                    c.crop = x.readElementText().toDouble();
                else
                    x.skipCurrentElement();
            }
            if (!c.model.isEmpty())
                db.cameras.push_back(c);
        } else if (n == u"lens") {
            Lens l;
            while (x.readNextStartElement()) {
                const bool lang = x.attributes().hasAttribute("lang");
                const QStringView e = x.name();
                if (e == u"maker" && !lang && l.maker.isEmpty())
                    l.maker = x.readElementText();
                else if (e == u"model" && !lang && l.model.isEmpty())
                    l.model = x.readElementText();
                else if (e == u"mount" && l.mount.isEmpty())
                    l.mount = x.readElementText();
                else if (e == u"cropfactor")
                    l.crop = x.readElementText().toDouble();
                else if (e == u"aspect-ratio")
                    l.aspect = aspectValue(x.readElementText());
                else if (e == u"type")
                    l.rectilinear = x.readElementText().trimmed() == "rectilinear";
                else if (e == u"focal") {
                    const auto a = x.attributes();
                    l.minFocal = attr(a, "min", attr(a, "value"));
                    l.maxFocal = attr(a, "max", attr(a, "value"));
                    x.skipCurrentElement();
                } else if (e == u"calibration") {
                    while (x.readNextStartElement()) {
                        const auto a = x.attributes();
                        const QString model = a.value("model").toString();
                        if (x.name() == u"distortion") {
                            DistCal d;
                            d.focal = attr(a, "focal");
                            d.realFocal = attr(a, "real-focal", d.focal);
                            if (model == "ptlens") {
                                d.model = 3;
                                d.a = attr(a, "a");
                                d.b = attr(a, "b");
                                d.c = attr(a, "c");
                            } else if (model == "poly3") {
                                d.model = 1;
                                d.a = attr(a, "k1");
                            } else if (model == "poly5") {
                                d.model = 2;
                                d.a = attr(a, "k1");
                                d.b = attr(a, "k2");
                            }
                            if (d.model && d.focal > 0)
                                l.dist.push_back(d);
                        } else if (x.name() == u"tca") {
                            TcaCal t;
                            t.focal = attr(a, "focal");
                            if (model == "linear") {
                                t.model = 1;
                                t.vr = attr(a, "kr", 1);
                                t.vb = attr(a, "kb", 1);
                            } else if (model == "poly3") {
                                t.model = 2;
                                t.vr = attr(a, "vr", 1);
                                t.vb = attr(a, "vb", 1);
                                t.cr = attr(a, "cr");
                                t.cb = attr(a, "cb");
                                t.br = attr(a, "br");
                                t.bb = attr(a, "bb");
                            }
                            if (t.model && t.focal > 0)
                                l.tca.push_back(t);
                        } else if (x.name() == u"vignetting" && model == "pa") {
                            VigCal v;
                            v.focal = attr(a, "focal");
                            v.aperture = attr(a, "aperture");
                            v.distance = attr(a, "distance", 1000);
                            v.k1 = attr(a, "k1");
                            v.k2 = attr(a, "k2");
                            v.k3 = attr(a, "k3");
                            if (v.focal > 0 && v.aperture > 0)
                                l.vig.push_back(v);
                        }
                        x.skipCurrentElement();
                    }
                } else {
                    x.skipCurrentElement();
                }
            }
            if (l.model.isEmpty() || (l.dist.empty() && l.tca.empty() && l.vig.empty()))
                continue;
            auto byFocal = [](const auto& a, const auto& b) { return a.focal < b.focal; };
            std::sort(l.dist.begin(), l.dist.end(), byFocal);
            std::sort(l.tca.begin(), l.tca.end(), byFocal);
            if (l.minFocal <= 0 || l.maxFocal <= 0) {
                double lo = 1e9, hi = 0;
                for (const auto& d : l.dist) { lo = std::min(lo, d.focal); hi = std::max(hi, d.focal); }
                for (const auto& d : l.tca) { lo = std::min(lo, d.focal); hi = std::max(hi, d.focal); }
                for (const auto& d : l.vig) { lo = std::min(lo, d.focal); hi = std::max(hi, d.focal); }
                l.minFocal = lo;
                l.maxFocal = hi;
            }
            db.lenses.push_back(std::move(l));
        } else {
            x.skipCurrentElement();
        }
    }
}

const Db& db()
{
    static Db s_db;
    static QMutex s_lock;
    static bool s_loaded = false;
    QMutexLocker lock(&s_lock);
    if (!s_loaded) {
        s_loaded = true;
        const QStringList files = QDir(":/lensfun").entryList({"*.xml"}, QDir::Files, QDir::Name);
        for (const QString& f : files) {
            QFile file(":/lensfun/" + f);
            if (!file.open(QIODevice::ReadOnly))
                continue;
            QXmlStreamReader x(&file);
            readFile(x, s_db);
        }
        std::stable_sort(s_db.lenses.begin(), s_db.lenses.end(), [](const Lens& a, const Lens& b) {
            const int c = QString::compare(a.maker, b.maker, Qt::CaseInsensitive);
            return c != 0 ? c < 0 : QString::compare(a.model, b.model, Qt::CaseInsensitive) < 0;
        });
    }
    return s_db;
}

// Lower-case words of a name, with letters and digits split apart ("EF-S10-22mm" -> ef s 10 22).
QStringList tokens(const QString& s)
{
    QStringList out;
    QString cur;
    int kind = 0; // 1 letters, 2 digits
    auto flush = [&] {
        if (!cur.isEmpty() && cur != "mm" && cur != "f")
            out << cur;
        cur.clear();
        kind = 0;
    };
    for (int i = 0; i < s.size(); ++i) {
        const QChar c = s[i].toLower();
        int k = c.isLetter() ? 1 : c.isDigit() ? 2 : 0;
        if (c == '.' && kind == 2 && i + 1 < s.size() && s[i + 1].isDigit())
            k = 2;
        if (k == 0) {
            flush();
            continue;
        }
        if (k != kind)
            flush();
        cur += c;
        kind = k;
    }
    flush();
    return out;
}

// Focal range written in a lens name ("18-55mm" -> 18, 55), false when there is none.
bool nameFocal(const QString& s, double* lo, double* hi)
{
    static const QRegularExpression re(R"((\d+(?:\.\d+)?)(?:\s*-\s*(\d+(?:\.\d+)?))?\s*mm)",
                                       QRegularExpression::CaseInsensitiveOption);
    const auto m = re.match(s);
    if (!m.hasMatch())
        return false;
    *lo = m.captured(1).toDouble();
    *hi = m.captured(2).isEmpty() ? *lo : m.captured(2).toDouble();
    return *lo > 0;
}

// ---- EXIF (TIFF structure)
struct Tiff {
    const uchar* d = nullptr;
    qint64 n = 0;
    bool le = true;
    quint32 u16(qint64 o) const { return o + 2 > n ? 0 : le ? (d[o] | d[o + 1] << 8) : (d[o] << 8 | d[o + 1]); }
    quint32 u32(qint64 o) const
    {
        if (o + 4 > n)
            return 0;
        return le ? quint32(d[o] | d[o + 1] << 8 | d[o + 2] << 16) | quint32(d[o + 3]) << 24
                  : quint32(d[o] << 24) | quint32(d[o + 1] << 16 | d[o + 2] << 8 | d[o + 3]);
    }
};

void readIfd(const Tiff& t, qint64 off, Shot& s, int depth)
{
    if (off <= 0 || off + 2 > t.n || depth > 3)
        return;
    const int count = int(t.u16(off));
    for (int i = 0; i < count && i < 500; ++i) {
        const qint64 e = off + 2 + qint64(i) * 12;
        if (e + 12 > t.n)
            break;
        const quint32 tag = t.u16(e), type = t.u16(e + 2), cnt = t.u32(e + 4);
        const qint64 valOff = (type == 2 && cnt <= 4) || (type == 3 && cnt <= 2) ? e + 8 : qint64(t.u32(e + 8));
        auto text = [&] {
            if (type != 2 || valOff + cnt > t.n)
                return QString();
            return QString::fromLatin1(reinterpret_cast<const char*>(t.d + valOff), int(qstrnlen(reinterpret_cast<const char*>(t.d + valOff), cnt))).trimmed();
        };
        auto rational = [&] {
            if (type == 12 && valOff + 8 <= t.n) {
                // DOUBLE (some writers use it instead of RATIONAL).
                quint64 bits = 0;
                for (int k = 0; k < 8; ++k)
                    bits |= quint64(t.d[valOff + (t.le ? k : 7 - k)]) << (8 * k);
                double v = 0;
                memcpy(&v, &bits, 8);
                return std::isfinite(v) ? v : 0.0;
            }
            if (type == 11) {
                const quint32 bits = t.u32(e + 8);
                float v = 0;
                memcpy(&v, &bits, 4);
                return std::isfinite(v) ? double(v) : 0.0;
            }
            if ((type != 5 && type != 10) || valOff + 8 > t.n)
                return type == 3 ? double(t.u16(e + 8)) : 0.0;
            const double a = type == 10 ? double(qint32(t.u32(valOff))) : double(t.u32(valOff));
            const double b = type == 10 ? double(qint32(t.u32(valOff + 4))) : double(t.u32(valOff + 4));
            return b != 0 ? a / b : 0.0;
        };
        switch (tag) {
        case 0x010F: s.make = text(); break;
        case 0x0110: s.model = text(); break;
        case 0x8769: readIfd(t, qint64(t.u32(e + 8)), s, depth + 1); break;
        case 0x829D: s.aperture = rational(); break;
        case 0x920A: s.focal = rational(); break;
        case 0x9206: s.distance = rational(); break;
        case 0xA405: s.focal35 = double(t.u16(e + 8)); break;
        case 0xA434: if (s.lens.isEmpty()) s.lens = text(); break;
        default: break;
        }
    }
}

Shot fromTiff(const uchar* d, qint64 n)
{
    Shot s;
    if (n < 8)
        return s;
    Tiff t;
    t.d = d;
    t.n = n;
    if (d[0] == 'I' && d[1] == 'I')
        t.le = true;
    else if (d[0] == 'M' && d[1] == 'M')
        t.le = false;
    else
        return s;
    readIfd(t, qint64(t.u32(4)), s, 0);
    return s;
}

} // namespace

Shot fromExif(const QByteArray& data)
{
    const auto* d = reinterpret_cast<const uchar*>(data.constData());
    const qint64 n = data.size();
    if (n > 4 && d[0] == 0xFF && d[1] == 0xD8) {
        qint64 o = 2;
        while (o + 4 <= n && d[o] == 0xFF) {
            const int marker = d[o + 1];
            const qint64 len = (d[o + 2] << 8) | d[o + 3];
            if (marker == 0xDA || len < 2)
                break;
            if (marker == 0xE1 && o + 10 <= n && memcmp(d + o + 4, "Exif\0\0", 6) == 0)
                return fromTiff(d + o + 10, std::min(n - (o + 10), len - 8));
            o += 2 + len;
        }
        return {};
    }
    return fromTiff(d, n);
}

Shot fromFile(const QString& path)
{
    QFile f(path);
    if (path.isEmpty() || !f.open(QIODevice::ReadOnly))
        return {};
    const QString suffix = QFileInfo(path).suffix().toLower();
    if (ExtraFormats::isRaw(suffix)) {
        const RawDecode::LensInfo r = RawDecode::lensInfo(f.readAll());
        Shot s;
        s.make = r.make;
        s.model = r.model;
        s.lens = r.lens;
        s.focal = r.focal;
        s.aperture = r.aperture;
        s.distance = r.distance;
        s.focal35 = r.focal35;
        return s;
    }
    if (suffix == "jpg" || suffix == "jpeg" || suffix == "jpe" || suffix == "tif" || suffix == "tiff")
        return fromExif(f.read(suffix.startsWith("t") ? 64 * 1024 * 1024 : 256 * 1024));
    return {};
}

const std::vector<Lens>& lenses() { return db().lenses; }

QStringList makers()
{
    QStringList out;
    QSet<QString> seen;
    for (const Lens& l : lenses())
        if (!seen.contains(l.maker.toLower())) {
            seen.insert(l.maker.toLower());
            out << l.maker;
        }
    std::sort(out.begin(), out.end(), [](const QString& a, const QString& b) { return QString::compare(a, b, Qt::CaseInsensitive) < 0; });
    return out;
}

int lensIndex(const QString& model)
{
    const auto& ls = lenses();
    for (size_t i = 0; i < ls.size(); ++i)
        if (ls[i].model == model)
            return int(i);
    return -1;
}

double cameraCrop(const QString& make, const QString& model)
{
    if (model.isEmpty())
        return 0;
    auto squash = [](QString s) { return s.toLower().remove(QRegularExpression("[^a-z0-9]")); };
    const QString mk = squash(make.section(' ', 0, 0)), md = squash(model);
    for (const Camera& c : db().cameras) {
        const QString cm = squash(c.model), cmk = squash(c.maker);
        if (!mk.isEmpty() && !cmk.startsWith(mk) && !mk.startsWith(cmk))
            continue;
        // "Canon EOS 40D" in the database vs "EOS 40D" (LibRaw) or "Canon EOS 40D" (EXIF).
        if (cm == md || cm == mk + md || cm == cmk + md || (cm.endsWith(md) && md.size() >= 4 && cm.size() - md.size() <= cmk.size()))
            return c.crop;
    }
    return 0;
}

int findLens(const Shot& s)
{
    const auto& ls = lenses();
    const double camCrop = s.focal35 > 0 && s.focal > 0 ? s.focal35 / s.focal : cameraCrop(s.make, s.model);
    QString name = s.lens;
    bool fixedLens = false;
    if (name.isEmpty() || name == "----") {
        // Compact cameras: the lens is listed under the camera's name.
        name = s.model;
        fixedLens = true;
    }
    if (name.isEmpty())
        return -1;
    const QStringList want = tokens(name);
    if (want.isEmpty())
        return -1;
    double wLo = 0, wHi = 0;
    const bool wantFocal = !fixedLens && nameFocal(name, &wLo, &wHi);
    const QString makeTok = tokens(s.make).value(0);
    int best = -1;
    double bestScore = 0;
    for (size_t i = 0; i < ls.size(); ++i) {
        const Lens& l = ls[i];
        if (camCrop > 0 && l.crop > camCrop * 1.12)
            continue;
        if (s.focal > 0 && (s.focal < l.minFocal * 0.97 || s.focal > l.maxFocal * 1.03))
            continue;
        double lo = 0, hi = 0;
        if (wantFocal && nameFocal(l.model, &lo, &hi) && (std::fabs(lo - wLo) > 0.6 || std::fabs(hi - wHi) > 0.6))
            continue;
        const QStringList have = tokens(l.model);
        int found = 0;
        for (const QString& w : want)
            if (have.contains(w))
                ++found;
        int extra = 0;
        const QString lensMakerTok = tokens(l.maker).value(0);
        for (const QString& h : have)
            if (!want.contains(h) && h != lensMakerTok)
                ++extra;
        const double cover = double(found) / want.size();
        if (cover < (fixedLens ? 0.99 : 0.7))
            continue;
        double score = cover * 2 - 0.4 * double(extra) / std::max<qsizetype>(1, have.size());
        if (!makeTok.isEmpty() && lensMakerTok == makeTok)
            score += 0.05;
        if (camCrop > 0)
            score -= 0.02 * std::fabs(l.crop - camCrop);
        if (score > bestScore) {
            bestScore = score;
            best = int(i);
        }
    }
    return best;
}

// ---------------------------------------------------------------- correction
namespace {

template <class T> bool interpFocal(const std::vector<T>& v, double focal, T* out, double* t, const T** lo, const T** hi)
{
    if (v.empty())
        return false;
    if (focal <= v.front().focal) {
        *lo = *hi = &v.front();
        *t = 0;
    } else if (focal >= v.back().focal) {
        *lo = *hi = &v.back();
        *t = 0;
    } else {
        for (size_t i = 0; i + 1 < v.size(); ++i)
            if (focal >= v[i].focal && focal <= v[i + 1].focal) {
                *lo = &v[i];
                *hi = &v[i + 1];
                const double span = v[i + 1].focal - v[i].focal;
                *t = span > 0 ? (focal - v[i].focal) / span : 0;
                break;
            }
    }
    *out = **lo;
    return true;
}

double mix(double a, double b, double t) { return a + (b - a) * t; }

} // namespace

bool Correction::init(const Lens& lens, double focal, double aperture, double distance, double crop, int width, int height,
                      double distortionAmount, double vignetteAmount, bool chromatic)
{
    m_w = std::max(2, width);
    m_h = std::max(2, height);
    m_dist = m_tca = m_vig = false;
    m_zoom = 1;
    if (focal <= 0)
        focal = lens.minFocal > 0 ? lens.minFocal : 50;
    if (crop <= 0)
        crop = lens.crop > 0 ? lens.crop : 1;
    if (aperture <= 0)
        aperture = 5.6;
    if (distance <= 0)
        distance = 1000;
    m_distAmt = std::clamp(distortionAmount, 0.0, 2.0);
    m_vigAmt = std::clamp(vignetteAmount, 0.0, 2.0);

    // Distortion first: it can carry the real focal length, which sets the coordinate scale.
    double realFocal = focal;
    DistCal dc;
    {
        const DistCal *lo = nullptr, *hi = nullptr;
        double t = 0;
        if (lens.rectilinear && m_distAmt > 0 && interpFocal(lens.dist, focal, &dc, &t, &lo, &hi) && lo->model == hi->model) {
            dc.a = mix(lo->a, hi->a, t);
            dc.b = mix(lo->b, hi->b, t);
            dc.c = mix(lo->c, hi->c, t);
            dc.realFocal = mix(lo->realFocal, hi->realFocal, t);
            if (lo->realFocal != lo->focal || hi->realFocal != hi->focal)
                realFocal = dc.realFocal * focal / std::max(1e-6, mix(lo->focal, hi->focal, t));
            m_dist = true;
        }
    }
    const double diag35 = std::hypot(36.0, 24.0);
    m_norm = diag35 / crop / std::hypot(double(m_w), double(m_h)) / realFocal;
    m_cx = m_w / 2.0;
    m_cy = m_h / 2.0;
    const double calibCrop = lens.crop > 0 ? lens.crop : crop;
    const double huginScale = realFocal / (diag35 / calibCrop / std::hypot(lens.aspect, 1.0) / 2.0);

    if (m_dist) {
        m_dModel = dc.model;
        if (dc.model == 1) {
            const double d = 1 - dc.a;
            m_k[0] = dc.a * std::pow(huginScale, 2) / std::pow(d, 3);
        } else if (dc.model == 2) {
            m_k[0] = dc.a * std::pow(huginScale, 2);
            m_k[1] = dc.b * std::pow(huginScale, 4);
        } else {
            const double d = 1 - dc.a - dc.b - dc.c;
            m_k[0] = dc.a * std::pow(huginScale, 3) / std::pow(d, 4);
            m_k[1] = dc.b * std::pow(huginScale, 2) / std::pow(d, 3);
            m_k[2] = dc.c * huginScale / std::pow(d, 2);
        }
        if (m_k[0] == 0 && m_k[1] == 0 && m_k[2] == 0)
            m_dist = false;
    }

    if (chromatic && lens.rectilinear) {
        TcaCal tc;
        const TcaCal *lo = nullptr, *hi = nullptr;
        double t = 0;
        if (interpFocal(lens.tca, focal, &tc, &t, &lo, &hi) && lo->model == hi->model) {
            m_tModel = tc.model;
            m_t[0] = mix(lo->vr, hi->vr, t);
            m_t[1] = mix(lo->vb, hi->vb, t);
            m_t[2] = mix(lo->cr, hi->cr, t) * huginScale;
            m_t[3] = mix(lo->cb, hi->cb, t) * huginScale;
            m_t[4] = mix(lo->br, hi->br, t) * huginScale * huginScale;
            m_t[5] = mix(lo->bb, hi->bb, t) * huginScale * huginScale;
            m_tca = std::fabs(m_t[0] - 1) > 1e-7 || std::fabs(m_t[1] - 1) > 1e-7 || m_t[2] != 0 || m_t[3] != 0 || m_t[4] != 0 || m_t[5] != 0;
        }
    }

    if (m_vigAmt > 0 && !lens.vig.empty()) {
        // Inverse-distance weighting over focal length, aperture and distance, like Lensfun.
        const double df = lens.maxFocal - lens.minFocal;
        auto norm = [&](double f) { return df > 0 ? (f - lens.minFocal) / df : 0.0; };
        double sum = 0, k[3] = {0, 0, 0};
        bool exact = false;
        for (const VigCal& v : lens.vig) {
            const double d = std::sqrt(std::pow(norm(v.focal) - norm(focal), 2) + std::pow(4.0 / v.aperture - 4.0 / aperture, 2)
                                       + std::pow(0.1 / v.distance - 0.1 / distance, 2));
            if (d < 1e-4) {
                k[0] = v.k1; k[1] = v.k2; k[2] = v.k3;
                sum = 1;
                exact = true;
                break;
            }
            const double w = 1.0 / std::pow(d, 3.5);
            k[0] += w * v.k1;
            k[1] += w * v.k2;
            k[2] += w * v.k3;
            sum += w;
        }
        if (sum > 0) {
            if (!exact)
                for (double& x : k)
                    x /= sum;
            const double vs = realFocal / (diag35 / calibCrop / 2.0);
            m_v[0] = k[0] * std::pow(vs, 2);
            m_v[1] = k[1] * std::pow(vs, 4);
            m_v[2] = k[2] * std::pow(vs, 6);
            m_vig = m_v[0] != 0 || m_v[1] != 0 || m_v[2] != 0;
        }
    }

    if (m_dist) {
        // Zoom in just enough that no empty corners or edges show.
        std::vector<std::pair<double, double>> edge;
        const int steps = 32;
        for (int i = 0; i <= steps; ++i) {
            const double fx = double(i) / steps;
            edge.push_back({fx * m_w, 0});
            edge.push_back({fx * m_w, double(m_h)});
            edge.push_back({0, fx * m_h});
            edge.push_back({double(m_w), fx * m_h});
        }
        auto fits = [&](double z) {
            for (const auto& [x, y] : edge) {
                const double ux = (x - m_cx) * m_norm / z, uy = (y - m_cy) * m_norm / z;
                const double ru = std::hypot(ux, uy);
                const double k = ru > 0 ? 1 + m_distAmt * (distortR(ru) / ru - 1) : 1;
                const double sx = m_cx + ux * k / m_norm, sy = m_cy + uy * k / m_norm;
                if (sx < -0.5 || sy < -0.5 || sx > m_w + 0.5 || sy > m_h + 0.5)
                    return false;
            }
            return true;
        };
        double lo = 0.5, hi = 2.0;
        if (fits(1.0)) {
            hi = 1.0;
            lo = 0.5;
            if (fits(lo))
                hi = lo;
        } else {
            lo = 1.0;
        }
        for (int it = 0; it < 40 && hi - lo > 1e-6; ++it) {
            const double mid = (lo + hi) / 2;
            (fits(mid) ? hi : lo) = mid;
        }
        m_zoom = hi;
    }
    return m_dist || m_tca || m_vig;
}

double Correction::distortR(double ru) const
{
    const double r2 = ru * ru;
    switch (m_dModel) {
    case 1: return ru * (1 + m_k[0] * r2);
    case 2: return ru * (1 + m_k[0] * r2 + m_k[1] * r2 * r2);
    case 3: return ru * (m_k[0] * r2 * ru + m_k[1] * r2 + m_k[2] * ru + 1);
    default: return ru;
    }
}

void Correction::source(double x, double y, double* out) const
{
    double ux = (x - m_cx) * m_norm / m_zoom, uy = (y - m_cy) * m_norm / m_zoom;
    if (m_dist) {
        const double ru = std::hypot(ux, uy);
        if (ru > 0) {
            const double k = 1 + m_distAmt * (distortR(ru) / ru - 1);
            ux *= k;
            uy *= k;
        }
    }
    double kr = 1, kb = 1;
    if (m_tca) {
        if (m_tModel == 1) {
            kr = m_t[0];
            kb = m_t[1];
        } else {
            const double r2 = ux * ux + uy * uy, r = std::sqrt(r2);
            kr = m_t[4] * r2 + m_t[2] * r + m_t[0];
            kb = m_t[5] * r2 + m_t[3] * r + m_t[1];
        }
    }
    out[0] = m_cx + ux * kr / m_norm;
    out[1] = m_cy + uy * kr / m_norm;
    out[2] = m_cx + ux / m_norm;
    out[3] = m_cy + uy / m_norm;
    out[4] = m_cx + ux * kb / m_norm;
    out[5] = m_cy + uy * kb / m_norm;
}

float Correction::vignetteGain(double x, double y) const
{
    if (!m_vig)
        return 1.f;
    const double nx = (x - m_cx) * m_norm, ny = (y - m_cy) * m_norm;
    const double r2 = nx * nx + ny * ny;
    const double c = 1 + m_v[0] * r2 + m_v[1] * r2 * r2 + m_v[2] * r2 * r2 * r2;
    const double g = c > 0.05 ? 1.0 / c : 20.0;
    return float(1 + m_vigAmt * (g - 1));
}

} // namespace LensProfiles
