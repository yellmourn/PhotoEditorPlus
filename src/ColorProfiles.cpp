#include "ColorProfiles.h"

#include "BoxFormats.h"
#include <QMap>

#include "Channels.h"

#include <lcms2.h>

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QMutex>
#include <QMutexLocker>
#include <QRgba64>
#include <QSettings>
#include <QStandardPaths>
#include <QtEndian>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <map>
#include <vector>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace ColorProfiles {

namespace {

QMutex g_mutex; // guards every cache below

// ------------------------------------------------------------------ small lcms helpers

struct ProfileHandle {
    cmsHPROFILE h = nullptr;
    explicit ProfileHandle(const QByteArray& icc)
    {
        h = icc.isEmpty() ? cmsCreate_sRGBProfile() : cmsOpenProfileFromMem(icc.constData(), cmsUInt32Number(icc.size()));
    }
    ~ProfileHandle()
    {
        if (h)
            cmsCloseProfile(h);
    }
    ProfileHandle(const ProfileHandle&) = delete;
    ProfileHandle& operator=(const ProfileHandle&) = delete;
};

QByteArray saveProfile(cmsHPROFILE h)
{
    cmsUInt32Number n = 0;
    if (!cmsSaveProfileToMem(h, nullptr, &n) || !n)
        return QByteArray();
    QByteArray out(int(n), 0);
    if (!cmsSaveProfileToMem(h, out.data(), &n))
        return QByteArray();
    return out;
}

void setText(cmsHPROFILE h, cmsTagSignature tag, const char* text)
{
    cmsMLU* mlu = cmsMLUalloc(nullptr, 1);
    cmsMLUsetASCII(mlu, "en", "US", text);
    cmsWriteTag(h, tag, mlu);
    cmsMLUfree(mlu);
}

QByteArray finishProfile(cmsHPROFILE h, const char* name)
{
    setText(h, cmsSigProfileDescriptionTag, name);
    setText(h, cmsSigCopyrightTag, "No copyright, use freely");
    cmsMD5computeID(h);
    QByteArray out = saveProfile(h);
    cmsCloseProfile(h);
    return out;
}

Space spaceOfHandle(cmsHPROFILE h)
{
    if (!h)
        return Space::Invalid;
    switch (cmsGetColorSpace(h)) {
    case cmsSigRgbData: return Space::Rgb;
    case cmsSigCmykData: return Space::Cmyk;
    case cmsSigGrayData: return Space::Gray;
    case cmsSigLabData: return Space::Lab;
    default: return Space::Other;
    }
}

QString describeHandle(cmsHPROFILE h)
{
    if (!h)
        return QString();
    char buf[512] = {0};
    if (cmsGetProfileInfoASCII(h, cmsInfoDescription, "en", "US", buf, sizeof(buf)) > 0)
        return QString::fromLatin1(buf).trimmed();
    return QString();
}

QByteArray hashOf(const QByteArray& b) { return QCryptographicHash::hash(b, QCryptographicHash::Md5); }

// ------------------------------------------------------------------ built-in profiles

constexpr double kGamma18 = 461.0 / 256.0, kGamma22 = 563.0 / 256.0; // as ICC files store them

cmsToneCurve* srgbCurve()
{
    const cmsFloat64Number p[5] = {2.4, 1.0 / 1.055, 0.055 / 1.055, 1.0 / 12.92, 0.04045};
    return cmsBuildParametricToneCurve(nullptr, 4, p);
}

QByteArray makeRgb(const char* name, cmsCIExyY white, cmsCIExyYTRIPLE prim, cmsToneCurve* curve)
{
    cmsToneCurve* curves[3] = {curve, curve, curve};
    cmsHPROFILE h = cmsCreateRGBProfile(&white, &prim, curves);
    cmsFreeToneCurve(curve);
    if (!h)
        return QByteArray();
    return finishProfile(h, name);
}

// The app's simple press model as a real CMYK profile: CMYK <-> Lab tables sampled from the
// formulas in Channels (the same numbers Image > Mode > CMYK has always used).
void srgbToLab(double r, double g, double b, cmsCIELab& lab)
{
    auto lin = [](double v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
    const double R = lin(r), G = lin(g), B = lin(b);
    cmsCIEXYZ xyz;
    xyz.X = 0.4360747 * R + 0.3850649 * G + 0.1430804 * B;
    xyz.Y = 0.2225045 * R + 0.7168786 * G + 0.0606169 * B;
    xyz.Z = 0.0139322 * R + 0.0971045 * G + 0.7141733 * B;
    cmsXYZ2Lab(cmsD50_XYZ(), &lab, &xyz);
}

void labToSrgb(const cmsCIELab& lab, double& r, double& g, double& b)
{
    cmsCIEXYZ xyz;
    cmsLab2XYZ(cmsD50_XYZ(), &xyz, &lab);
    const double R = 3.1338561 * xyz.X - 1.6168667 * xyz.Y - 0.4906146 * xyz.Z;
    const double G = -0.9787684 * xyz.X + 1.9161415 * xyz.Y + 0.0334540 * xyz.Z;
    const double B = 0.0719453 * xyz.X - 0.2289914 * xyz.Y + 1.4052427 * xyz.Z;
    auto enc = [](double v) {
        v = std::clamp(v, 0.0, 1.0);
        return v <= 0.0031308 ? v * 12.92 : 1.055 * std::pow(v, 1 / 2.4) - 0.055;
    };
    r = enc(R);
    g = enc(G);
    b = enc(B);
}

cmsInt32Number sampleCmykToLab(CMSREGISTER const cmsUInt16Number in[], CMSREGISTER cmsUInt16Number out[], void*)
{
    double r, g, b;
    Channels::simpleInkToRgb(in[0] / 65535.0, in[1] / 65535.0, in[2] / 65535.0, in[3] / 65535.0, r, g, b);
    cmsCIELab lab;
    srgbToLab(std::clamp(r, 0.0, 1.0), std::clamp(g, 0.0, 1.0), std::clamp(b, 0.0, 1.0), lab);
    cmsFloat2LabEncoded(out, &lab);
    return 1;
}

cmsInt32Number sampleLabToCmyk(CMSREGISTER const cmsUInt16Number in[], CMSREGISTER cmsUInt16Number out[], void*)
{
    cmsCIELab lab;
    cmsLabEncoded2Float(&lab, in);
    double r, g, b;
    labToSrgb(lab, r, g, b);
    double c, m, y, k;
    Channels::simpleRgbToInk(r, g, b, c, m, y, k);
    out[0] = cmsUInt16Number(std::lround(std::clamp(c, 0.0, 1.0) * 65535));
    out[1] = cmsUInt16Number(std::lround(std::clamp(m, 0.0, 1.0) * 65535));
    out[2] = cmsUInt16Number(std::lround(std::clamp(y, 0.0, 1.0) * 65535));
    out[3] = cmsUInt16Number(std::lround(std::clamp(k, 0.0, 1.0) * 65535));
    return 1;
}

cmsPipeline* tablePipeline(int inCh, int outCh, int grid, cmsSAMPLER16 sampler)
{
    cmsPipeline* p = cmsPipelineAlloc(nullptr, cmsUInt32Number(inCh), cmsUInt32Number(outCh));
    cmsToneCurve* lin = cmsBuildGamma(nullptr, 1.0);
    std::vector<cmsToneCurve*> a(size_t(inCh), lin), b(size_t(outCh), lin);
    cmsStage* clut = cmsStageAllocCLut16bit(nullptr, cmsUInt32Number(grid), cmsUInt32Number(inCh), cmsUInt32Number(outCh), nullptr);
    cmsStageSampleCLut16bit(clut, sampler, nullptr, 0);
    cmsPipelineInsertStage(p, cmsAT_END, cmsStageAllocToneCurves(nullptr, cmsUInt32Number(inCh), a.data()));
    cmsPipelineInsertStage(p, cmsAT_END, clut);
    cmsPipelineInsertStage(p, cmsAT_END, cmsStageAllocToneCurves(nullptr, cmsUInt32Number(outCh), b.data()));
    cmsFreeToneCurve(lin);
    return p;
}

QByteArray makeCmyk()
{
    cmsHPROFILE h = cmsCreateProfilePlaceholder(nullptr);
    cmsSetProfileVersion(h, 4.3);
    cmsSetDeviceClass(h, cmsSigOutputClass);
    cmsSetColorSpace(h, cmsSigCmykData);
    cmsSetPCS(h, cmsSigLabData);
    cmsSetHeaderRenderingIntent(h, INTENT_PERCEPTUAL);
    cmsWriteTag(h, cmsSigMediaWhitePointTag, cmsD50_XYZ());
    cmsPipeline* a2b = tablePipeline(4, 3, 11, sampleCmykToLab);
    cmsPipeline* b2a = tablePipeline(3, 4, 33, sampleLabToCmyk);
    for (cmsTagSignature t : {cmsSigAToB0Tag, cmsSigAToB1Tag, cmsSigAToB2Tag})
        cmsWriteTag(h, t, a2b);
    for (cmsTagSignature t : {cmsSigBToA0Tag, cmsSigBToA1Tag, cmsSigBToA2Tag})
        cmsWriteTag(h, t, b2a);
    cmsPipelineFree(a2b);
    cmsPipelineFree(b2a);
    return finishProfile(h, "Generic Coated Press (PhotoEditorPlus)");
}

// ------------------------------------------------------------------ profile list

struct Known {
    Entry e;
    QByteArray bytes; // filled lazily for files
};
std::vector<Known> g_known;
bool g_scanned = false;
QHash<QByteArray, QByteArray> g_fingerprints; // md5 of bytes -> colour fingerprint
QByteArray g_monitorOverride;
bool g_monitorOverrideSet = false;

void addBuiltins()
{
    auto add = [](const QString& key, Space s, const QByteArray& bytes) {
        Known k;
        k.e.key = key;
        k.e.space = s;
        k.e.builtin = true;
        k.bytes = bytes;
        k.e.name = key == "builtin:srgb" ? QString("sRGB IEC61966-2.1") : describe(bytes);
        g_known.push_back(k);
    };
    add("builtin:srgb", Space::Rgb, QByteArray());
    for (const char* id : {"adobergb", "p3", "prophoto", "colormatch", "apple", "rec2020"})
        add(QString("builtin:") + id, Space::Rgb, builtinRgb(id));
    for (const char* id : {"swop3", "swop5", "gracol", "fogra39", "fogra29", "snap"})
        add(QString("builtin:") + id, Space::Cmyk, builtinPress(id));
    add("builtin:cmyk", Space::Cmyk, builtinCmyk());
    add("builtin:gray22", Space::Gray, builtinGray(2.2));
    add("builtin:gray18", Space::Gray, builtinGray(1.8));
    for (int pct : {10, 15, 20, 25, 30})
        add(QString("builtin:dotgain%1").arg(pct), Space::Gray, builtinDotGain(pct));
    add("builtin:graylinear", Space::Gray, builtinGray(1.0));
    add("builtin:graylab", Space::Gray, builtinGrayLab());
}

// The profiles people know from Photoshop, in the order the lists show them.
int rankOf(const Entry& e)
{
    static const QStringList usual{
        "builtin:srgb", "builtin:adobergb", "builtin:p3", "builtin:prophoto", "builtin:colormatch", "builtin:apple",
        "profile:U.S. Web Coated (SWOP) v2", "profile:U.S. Web Uncoated v2", "profile:U.S. Sheetfed Coated v2",
        "profile:U.S. Sheetfed Uncoated v2", "profile:Coated FOGRA39 (ISO 12647-2:2004)",
        "profile:Uncoated FOGRA29 (ISO 12647-2:2004)", "profile:Japan Color 2001 Coated", "profile:Japan Color 2001 Uncoated",
        "profile:Coated FOGRA27 (ISO 12647-2:2004)", "profile:Web Coated FOGRA28 (ISO 12647-2:2004)",
        "profile:Coated GRACoL 2006 (ISO 12647-2:2004)", "profile:Web Coated SWOP 2006 Grade 3 Paper",
        "profile:Web Coated SWOP 2006 Grade 5 Paper", "profile:US Newsprint (SNAP 2007)",
        "builtin:dotgain10", "builtin:dotgain15", "builtin:dotgain20", "builtin:dotgain25", "builtin:dotgain30",
        "builtin:gray18", "builtin:gray22", "builtin:graylinear", "builtin:graylab"};
    const int i = int(usual.indexOf(e.key));
    if (i >= 0)
        return i;
    return e.builtin ? 1000 : e.key.startsWith("profile:") ? 2000 : 3000;
}

void scanFolder(const QString& folder, bool user, bool photoshop = false)
{
    QDirIterator it(folder, {"*.icc", "*.icm", "*.ICC", "*.ICM"}, QDir::Files);
    while (it.hasNext()) {
        const QString path = it.next();
        QFile f(path);
        if (f.size() > 64 * 1024 * 1024 || !f.open(QIODevice::ReadOnly))
            continue;
        const QByteArray bytes = f.readAll();
        ProfileHandle p(bytes);
        if (!p.h)
            continue;
        Known k;
        k.e.key = QFileInfo(path).absoluteFilePath();
        k.e.space = spaceOfHandle(p.h);
        k.e.name = describeHandle(p.h);
        if (k.e.name.isEmpty())
            k.e.name = QFileInfo(path).completeBaseName();
        k.e.user = user;
        k.bytes = bytes;
        if (photoshop) // the same name wherever the file is: Photoshop's folder or our copy
            k.e.key = "profile:" + k.e.name;
        g_known.push_back(k);
    }
}

QByteArray fingerprintLocked(const QByteArray& icc);
bool sameFingerprint(const QByteArray& a, const QByteArray& b);

void ensureScanned()
{
    if (g_scanned)
        return;
    g_scanned = true;
    g_known.clear();
    addBuiltins();
    const size_t own = g_known.size();
    for (const QString& f : photoshopFolders())
        scanFolder(f, false, true);
    scanFolder(userFolder() + "/Photoshop", false, true);
    // Photoshop's RGB files are the same colors as our built-in ones: use the originals under one entry.
    for (size_t i = own; i < g_known.size();) {
        bool same = false;
        for (size_t b = 0; b < own && !same && g_known[i].e.space == Space::Rgb; ++b) {
            Known& ours = g_known[b];
            static const QStringList twins{"builtin:adobergb", "builtin:prophoto", "builtin:colormatch", "builtin:apple"};
            if (!twins.contains(ours.e.key) || !sameFingerprint(fingerprintLocked(ours.bytes), fingerprintLocked(g_known[i].bytes)))
                continue;
            ours.bytes = g_known[i].bytes;
            ours.e.name = g_known[i].e.name;
            same = true;
        }
        if (same)
            g_known.erase(g_known.begin() + std::ptrdiff_t(i));
        else
            ++i;
    }
    for (const QString& f : systemFolders())
        scanFolder(f, false);
    scanFolder(userFolder(), true);
    // Same description twice (e.g. a copy in both folders): keep the first.
    std::vector<Known> unique;
    QStringList seen;
    for (Known& k : g_known) {
        const QString id = QString::number(int(k.e.space)) + k.e.name;
        if (seen.contains(id))
            continue;
        seen << id;
        k.e.rank = rankOf(k.e);
        unique.push_back(std::move(k));
    }
    g_known = std::move(unique);
}

// The same but for rounding (Lab values one step apart at most).
bool sameFingerprint(const QByteArray& a, const QByteArray& b)
{
    if (a.size() != b.size() || a.isEmpty())
        return false;
    for (qsizetype i = 0; i < a.size(); ++i)
        if (std::abs(int(a[i]) - int(b[i])) > (i ? 1 : 0))
            return false;
    return true;
}

// Lab values of a few colours: two profiles with the same fingerprint show the same colours.
QByteArray fingerprintLocked(const QByteArray& icc)
{
    const QByteArray key = hashOf(icc);
    auto it = g_fingerprints.find(key);
    if (it != g_fingerprints.end())
        return *it;
    QByteArray fp;
    ProfileHandle p(icc);
    const Space s = spaceOfHandle(p.h);
    if (p.h && (s == Space::Rgb || s == Space::Cmyk || s == Space::Gray)) {
        cmsHPROFILE lab = cmsCreateLab4Profile(nullptr);
        const cmsUInt32Number fmt = s == Space::Rgb ? TYPE_RGB_8 : s == Space::Cmyk ? TYPE_CMYK_8 : TYPE_GRAY_8;
        cmsHTRANSFORM t = cmsCreateTransform(p.h, fmt, lab, TYPE_Lab_DBL, INTENT_RELATIVE_COLORIMETRIC, cmsFLAGS_NOCACHE);
        if (t) {
            std::vector<uchar> in;
            const int ch = s == Space::Rgb ? 3 : s == Space::Cmyk ? 4 : 1;
            const int levels[] = {0, 40, 128, 200, 255};
            int n = 1;
            for (int i = 0; i < ch; ++i)
                n *= 5;
            for (int i = 0; i < n; ++i) {
                int v = i;
                for (int c = 0; c < ch; ++c) {
                    in.push_back(uchar(levels[v % 5]));
                    v /= 5;
                }
            }
            std::vector<cmsCIELab> out(static_cast<size_t>(n));
            cmsDoTransform(t, in.data(), out.data(), cmsUInt32Number(n));
            cmsDeleteTransform(t);
            fp.append(char(s));
            for (const cmsCIELab& l : out)
                for (double v : {l.L, l.a, l.b})
                    fp.append(char(std::clamp(int(std::lround(v)), -127, 127)));
        }
        cmsCloseProfile(lab);
    }
    g_fingerprints.insert(key, fp);
    return fp;
}

// ------------------------------------------------------------------ transforms

class LcmsTransform : public Transform {
public:
    cmsHTRANSFORM t8 = nullptr, t16 = nullptr;
    ~LcmsTransform() override
    {
        if (t8)
            cmsDeleteTransform(t8);
        if (t16)
            cmsDeleteTransform(t16);
    }
    void apply(QRgb* px, int n) const override
    {
        if (t8 && n > 0)
            cmsDoTransform(t8, px, px, cmsUInt32Number(n));
    }
    void apply16(quint16* rgba, int n) const override
    {
        if (t16 && n > 0)
            cmsDoTransform(t16, rgba, rgba, cmsUInt32Number(n));
    }
};

std::map<QByteArray, std::shared_ptr<const Transform>> g_transforms;

class LutCmyk : public Cmyk {
public:
    static constexpr int kG3 = 33, kG4 = 17;
    std::vector<quint16> toInk;  // kG3^3 * 4
    std::vector<quint16> toRgbT; // kG4^4 * 3
    QString m_name;
    void toCmyk(int r, int g, int b, int& c, int& m, int& y, int& k) const override
    {
        const double fr = r * (kG3 - 1) / 255.0, fg = g * (kG3 - 1) / 255.0, fb = b * (kG3 - 1) / 255.0;
        const int r0 = std::min(int(fr), kG3 - 2), g0 = std::min(int(fg), kG3 - 2), b0 = std::min(int(fb), kG3 - 2);
        const double dr = fr - r0, dg = fg - g0, db = fb - b0;
        double acc[4] = {0, 0, 0, 0};
        for (int i = 0; i < 8; ++i) {
            const int ir = i & 1, ig = (i >> 1) & 1, ib = (i >> 2) & 1;
            const double w = (ir ? dr : 1 - dr) * (ig ? dg : 1 - dg) * (ib ? db : 1 - db);
            if (w == 0)
                continue;
            const size_t idx = (size_t((r0 + ir) * kG3 + (g0 + ig)) * kG3 + size_t(b0 + ib)) * 4;
            for (int ch = 0; ch < 4; ++ch)
                acc[ch] += w * toInk[idx + size_t(ch)];
        }
        auto out = [](double v) { return std::clamp(int(std::lround(v * 255.0 / 65535.0)), 0, 255); };
        c = out(acc[0]);
        m = out(acc[1]);
        y = out(acc[2]);
        k = out(acc[3]);
    }
    QRgb toRgb(int c, int m, int y, int k) const override
    {
        const int in[4] = {c, m, y, k};
        int i0[4];
        double d[4];
        for (int i = 0; i < 4; ++i) {
            const double f = in[i] * (kG4 - 1) / 255.0;
            i0[i] = std::min(int(f), kG4 - 2);
            d[i] = f - i0[i];
        }
        double acc[3] = {0, 0, 0};
        for (int corner = 0; corner < 16; ++corner) {
            double w = 1;
            size_t idx = 0;
            for (int i = 0; i < 4; ++i) {
                const int bit = (corner >> i) & 1;
                w *= bit ? d[i] : 1 - d[i];
                idx = idx * kG4 + size_t(i0[i] + bit);
            }
            if (w == 0)
                continue;
            for (int ch = 0; ch < 3; ++ch)
                acc[ch] += w * toRgbT[idx * 3 + size_t(ch)];
        }
        auto out = [](double v) { return std::clamp(int(std::lround(v * 255.0 / 65535.0)), 0, 255); };
        return qRgb(out(acc[0]), out(acc[1]), out(acc[2]));
    }
    QString name() const override { return m_name; }
};

std::map<QByteArray, std::shared_ptr<const Cmyk>> g_cmyks;

quint32 crc32(const char* data, int len, quint32 crc = 0xffffffffu)
{
    static quint32 table[256];
    static bool init = false;
    if (!init) {
        for (quint32 i = 0; i < 256; ++i) {
            quint32 c = i;
            for (int k = 0; k < 8; ++k)
                c = (c & 1) ? 0xedb88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
        init = true;
    }
    for (int i = 0; i < len; ++i)
        crc = table[(crc ^ uchar(data[i])) & 0xff] ^ (crc >> 8);
    return crc;
}

QByteArray settingsKey(const char* name) { return QByteArray("color/") + name; }

} // namespace

// ------------------------------------------------------------------ public API

QStringList intentNames() { return {"Perceptual", "Relative Colorimetric", "Saturation", "Absolute Colorimetric"}; }

QByteArray builtinRgb(const QString& id)
{
    static QHash<QString, QByteArray> cache;
    static QMutex m;
    QMutexLocker lock(&m);
    if (cache.contains(id))
        return cache.value(id);
    cmsCIExyY d65{0.3127, 0.3290, 1.0};
    QByteArray out;
    if (id == "adobergb")
        out = makeRgb("Adobe RGB (1998) compatible", d65, {{0.64, 0.33, 1}, {0.21, 0.71, 1}, {0.15, 0.06, 1}},
                      cmsBuildGamma(nullptr, 563.0 / 256.0));
    else if (id == "p3")
        out = makeRgb("Display P3", d65, {{0.680, 0.320, 1}, {0.265, 0.690, 1}, {0.150, 0.060, 1}}, srgbCurve());
    else if (id == "prophoto")
        out = makeRgb("ProPhoto RGB", *cmsD50_xyY(), {{0.7347, 0.2653, 1}, {0.1596, 0.8404, 1}, {0.0366, 0.0001, 1}},
                      cmsBuildGamma(nullptr, kGamma18));
    else if (id == "colormatch") // Radius PressView
        out = makeRgb("ColorMatch RGB", *cmsD50_xyY(), {{0.630, 0.340, 1}, {0.295, 0.605, 1}, {0.150, 0.075, 1}},
                      cmsBuildGamma(nullptr, kGamma18));
    else if (id == "apple") // the first 13 inch Apple color monitor
        out = makeRgb("Apple RGB", d65, {{0.625, 0.340, 1}, {0.280, 0.595, 1}, {0.155, 0.070, 1}},
                      cmsBuildGamma(nullptr, kGamma18));
    else if (id == "rec2020") {
        const cmsFloat64Number p[5] = {1 / 0.45, 1 / 1.099, 0.099 / 1.099, 1 / 4.5, 0.081};
        out = makeRgb("Rec. ITU-R BT.2020", d65, {{0.708, 0.292, 1}, {0.170, 0.797, 1}, {0.131, 0.046, 1}},
                      cmsBuildParametricToneCurve(nullptr, 4, p));
    }
    cache.insert(id, out);
    return out;
}

QByteArray builtinCmyk()
{
    static QByteArray cache;
    static QMutex m;
    QMutexLocker lock(&m);
    if (cache.isEmpty())
        cache = makeCmyk();
    return cache;
}

QByteArray builtinPress(const QString& id)
{
    QFile f(":/profiles/" + id + ".icc");
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

QByteArray builtinGrayLab()
{
    std::vector<float> t(4096);
    for (int i = 0; i < 4096; ++i) {
        const double L = i / 4095.0 * 100.0, f = (L + 16.0) / 116.0;
        t[size_t(i)] = float(L > 8.0 ? f * f * f : L / 903.2963);
    }
    cmsToneCurve* c = cmsBuildTabulatedToneCurveFloat(nullptr, 4096, t.data());
    cmsHPROFILE h = cmsCreateGrayProfile(cmsD50_xyY(), c);
    cmsFreeToneCurve(c);
    return finishProfile(h, "Gray Lightness (Lab L*)");
}

QByteArray builtinGray(double gamma)
{
    // 0 = the curve of sRGB: grays look the same as in an RGB picture
    const cmsFloat64Number srgb[5] = {2.4, 1.0 / 1.055, 0.055 / 1.055, 1.0 / 12.92, 0.04045};
    cmsToneCurve* c = gamma > 0 ? cmsBuildGamma(nullptr, gamma == 1.8 ? kGamma18 : gamma == 2.2 ? kGamma22 : gamma) : cmsBuildParametricToneCurve(nullptr, 4, srgb);
    cmsHPROFILE h = cmsCreateGrayProfile(cmsD50_xyY(), c);
    cmsFreeToneCurve(c);
    return finishProfile(h, gamma <= 0 ? "sGray" : gamma <= 1 ? "Gray Gamma 1.0 (Linear)" : gamma < 2 ? "Gray Gamma 1.8" : "Gray Gamma 2.2");
}

QByteArray lookupProfile(const std::vector<float>& table, int size, const QString& name)
{
    const size_t n = size_t(std::max(0, size));
    if (n < 2 || n > 64 || table.size() != n * n * n * 3)
        return {};
    std::vector<cmsUInt16Number> t(table.size());
    size_t o = 0;
    for (size_t r = 0; r < n; ++r) // Little CMS wants the first channel to change slowest
        for (size_t g = 0; g < n; ++g)
            for (size_t b = 0; b < n; ++b)
                for (size_t c = 0; c < 3; ++c)
                    t[o++] = cmsUInt16Number(std::lround(std::clamp(table[(b * n * n + g * n + r) * 3 + c], 0.f, 1.f) * 65535.f));
    cmsPipeline* lut = cmsPipelineAlloc(nullptr, 3, 3);
    cmsPipelineInsertStage(lut, cmsAT_END, cmsStageAllocCLut16bit(nullptr, cmsUInt32Number(n), 3, 3, t.data()));
    cmsHPROFILE h = cmsCreateProfilePlaceholder(nullptr);
    cmsSetProfileVersion(h, 2.4);
    cmsSetDeviceClass(h, cmsSigLinkClass);
    cmsSetColorSpace(h, cmsSigRgbData);
    cmsSetPCS(h, cmsSigRgbData);
    cmsWriteTag(h, cmsSigAToB0Tag, lut);
    cmsPipelineFree(lut);
    return finishProfile(h, name.toLatin1().constData());
}

QByteArray builtinDotGain(int percent)
{
    static QMap<int, QByteArray> cache;
    static QMutex m;
    QMutexLocker lock(&m);
    if (cache.contains(percent))
        return cache.value(percent);
    // Grey number 0 = black. Photoshop's curve: a power that turns 50% ink into 50 + g percent.
    const double power = std::log2(1.0 / (0.5 - std::clamp(percent, 0, 45) / 100.0));
    std::vector<float> t(4096);
    for (int i = 0; i < 4096; ++i) {
        t[size_t(i)] = float(std::pow(i / 4095.0, power));
    }
    cmsToneCurve* c = cmsBuildTabulatedToneCurveFloat(nullptr, 4096, t.data());
    cmsHPROFILE h = cmsCreateGrayProfile(cmsD50_xyY(), c);
    cmsFreeToneCurve(c);
    const QByteArray out = finishProfile(h, QString("Dot Gain %1%").arg(percent).toLatin1().constData());
    cache.insert(percent, out);
    return out;
}

std::shared_ptr<const GrayLut> grayLut(const QByteArray& grayIcc)
{
    if (grayIcc.isEmpty() || spaceOf(grayIcc) != Space::Gray)
        return nullptr;
    static QMutex m;
    static QHash<QByteArray, std::shared_ptr<const GrayLut>> cache;
    QMutexLocker lock(&m);
    const QByteArray key = QCryptographicHash::hash(grayIcc, QCryptographicHash::Md5);
    if (auto it = cache.find(key); it != cache.end())
        return it.value();
    ProfileHandle gray(grayIcc);
    const QByteArray srgbIcc;
    ProfileHandle srgb(srgbIcc);
    if (!gray.h || !srgb.h)
        return nullptr;
    cmsHTRANSFORM t = cmsCreateTransform(gray.h, TYPE_GRAY_16, srgb.h, TYPE_RGB_16, INTENT_RELATIVE_COLORIMETRIC,
                                         cmsFLAGS_NOCACHE | cmsFLAGS_BLACKPOINTCOMPENSATION);
    if (!t)
        return nullptr;
    auto lut = std::make_shared<GrayLut>();
    lut->toDisplay16.resize(65536);
    lut->toDevice16.resize(65536);
    std::vector<quint16> in(65536), rgb(65536 * 3);
    for (int i = 0; i < 65536; ++i)
        in[size_t(i)] = quint16(i);
    cmsDoTransform(t, in.data(), rgb.data(), 65536);
    cmsDeleteTransform(t);
    for (int i = 0; i < 65536; ++i)
        lut->toDisplay16[size_t(i)] = rgb[size_t(i) * 3 + 1]; // neutral: green carries the grey
    // Make it increase, then invert it.
    for (int i = 1; i < 65536; ++i)
        lut->toDisplay16[size_t(i)] = std::max(lut->toDisplay16[size_t(i)], lut->toDisplay16[size_t(i - 1)]);
    int dev = 0;
    for (int v = 0; v < 65536; ++v) {
        while (dev < 65535 && lut->toDisplay16[size_t(dev)] < v)
            ++dev;
        lut->toDevice16[size_t(v)] = quint16(dev);
    }
    for (int i = 0; i < 256; ++i) {
        lut->toDisplay[i] = uchar((lut->toDisplay16[size_t(i * 257)] + 128) / 257);
        lut->toDevice[i] = uchar((lut->toDevice16[size_t(i * 257)] + 128) / 257);
    }
    cache.insert(key, lut);
    return lut;
}

QList<Entry> list(Space space)
{
    QMutexLocker lock(&g_mutex);
    ensureScanned();
    QList<Entry> out;
    for (const Known& k : g_known)
        if (k.e.space == space)
            out << k.e;
    // The usual ones first, then our other built-ins, then the rest by name.
    std::stable_sort(out.begin(), out.end(), [](const Entry& a, const Entry& b) {
        if (a.rank != b.rank)
            return a.rank < b.rank;
        if (a.builtin)
            return false;
        return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
    });
    return out;
}

void rescan()
{
    QMutexLocker lock(&g_mutex);
    g_scanned = false;
}

QByteArray data(const QString& key)
{
    if (key.isEmpty() || key == "builtin:srgb")
        return QByteArray();
    if (key == "builtin:cmyk")
        return builtinCmyk();
    if (key == "builtin:graylinear")
        return builtinGray(1.0);
    if (key == "builtin:graylab")
        return builtinGrayLab();
    if (key.startsWith("builtin:gray"))
        return builtinGray(key.endsWith("18") ? 1.8 : 2.2);
    if (key.startsWith("builtin:dotgain"))
        return builtinDotGain(key.mid(15).toInt());
    {
        QMutexLocker lock(&g_mutex);
        ensureScanned();
        for (const Known& k : g_known)
            if (k.e.key == key)
                return k.bytes;
    }
    if (key.startsWith("builtin:"))
        return builtinRgb(key.mid(8));
    QFile f(key);
    if (f.open(QIODevice::ReadOnly))
        return f.readAll();
    return QByteArray();
}

QString keyFor(const QByteArray& icc)
{
    if (icc.isEmpty())
        return "builtin:srgb";
    QMutexLocker lock(&g_mutex);
    ensureScanned();
    const QByteArray fp = fingerprintLocked(icc);
    if (fp.isEmpty())
        return QString();
    for (const Known& k : g_known)
        if (fingerprintLocked(k.bytes) == fp)
            return k.e.key;
    for (const Known& k : g_known)
        if (sameFingerprint(fingerprintLocked(k.bytes), fp))
            return k.e.key;
    return QString();
}

Space spaceOf(const QByteArray& icc)
{
    if (icc.isEmpty())
        return Space::Rgb;
    ProfileHandle p(icc);
    return spaceOfHandle(p.h);
}

QString describe(const QByteArray& icc)
{
    if (icc.isEmpty())
        return "sRGB IEC61966-2.1";
    ProfileHandle p(icc);
    if (!p.h)
        return QString();
    const QString d = describeHandle(p.h);
    return d.isEmpty() ? QString("Embedded profile") : d;
}

bool isValid(const QByteArray& icc)
{
    if (icc.isEmpty())
        return true;
    ProfileHandle p(icc);
    return p.h != nullptr;
}

bool sameColors(const QByteArray& a, const QByteArray& b)
{
    if (a == b)
        return true;
    QMutexLocker lock(&g_mutex);
    const QByteArray fa = fingerprintLocked(a), fb = fingerprintLocked(b);
    return !fa.isEmpty() && sameFingerprint(fa, fb);
}

bool isSrgb(const QByteArray& icc) { return icc.isEmpty() || sameColors(icc, QByteArray()); }

QString userFolder() { return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/Profiles"; }

QStringList systemFolders()
{
    QStringList out;
#ifdef Q_OS_WIN
    wchar_t buf[MAX_PATH] = {0};
    if (GetSystemDirectoryW(buf, MAX_PATH))
        out << QDir::fromNativeSeparators(QString::fromWCharArray(buf)) + "/spool/drivers/color";
#else
    out << "/usr/share/color/icc";
    out << QDir::homePath() + "/.local/share/icc";
#endif
    return out;
}

QStringList photoshopFolders()
{
    QStringList roots;
    if (qEnvironmentVariableIsSet("PEP_PS_PROFILES")) {
        roots << qEnvironmentVariable("PEP_PS_PROFILES");
    } else {
        for (const char* v : {"CommonProgramFiles(x86)", "CommonProgramFiles", "CommonProgramW6432"})
            if (const QString dir = QDir::fromNativeSeparators(qEnvironmentVariable(v)); !dir.isEmpty())
                roots << dir + "/Adobe/Color/Profiles";
    }
    roots.removeDuplicates();
    QStringList out;
    for (const QString& r : roots)
        for (const QString& dir : {r + "/Recommended", r})
            if (QDir(dir).exists())
                out << dir;
    return out;
}

void keepPhotoshopProfiles()
{
    const QString to = userFolder() + "/Photoshop";
    for (const QString& dir : photoshopFolders()) {
        for (const QFileInfo& f : QDir(dir).entryInfoList({"*.icc", "*.icm"}, QDir::Files)) {
            const QString dest = to + "/" + f.fileName();
            if (QFileInfo::exists(dest) || f.size() > 64 * 1024 * 1024 || !QDir().mkpath(to))
                continue;
            // Under another name first, so that a copy cut short is never taken for a profile.
            const QString part = dest + ".part";
            QFile::remove(part);
            if (!QFile::copy(f.absoluteFilePath(), part) || !QFile::rename(part, dest))
                QFile::remove(part);
        }
    }
}

int importFiles(const QStringList& files, QStringList* errors)
{
    QDir().mkpath(userFolder());
    int added = 0;
    for (const QString& path : files) {
        QFile f(path);
        QByteArray bytes;
        if (f.open(QIODevice::ReadOnly))
            bytes = f.readAll();
        ProfileHandle p(bytes);
        if (bytes.isEmpty() || !p.h) {
            if (errors)
                *errors << QFileInfo(path).fileName();
            continue;
        }
        const QString dest = userFolder() + "/" + QFileInfo(path).fileName();
        if (QFileInfo(dest).absoluteFilePath() != QFileInfo(path).absoluteFilePath()) {
            QFile::remove(dest);
            QFile out(dest);
            if (!out.open(QIODevice::WriteOnly) || out.write(bytes) != bytes.size()) {
                if (errors)
                    *errors << QFileInfo(path).fileName();
                continue;
            }
        }
        ++added;
    }
    rescan();
    return added;
}

namespace {
Settings loadSettings()
{
    QSettings st;
    Settings s;
    // Older versions stored the working RGB as an index into a short list.
    static const char* oldRgb[] = {"builtin:srgb", "builtin:adobergb", "builtin:p3", "builtin:prophoto"};
    if (st.contains(settingsKey("workingRgbKey")))
        s.rgb = st.value(settingsKey("workingRgbKey")).toString();
    else
        s.rgb = oldRgb[std::clamp(st.value(settingsKey("workingRgb"), 0).toInt(), 0, 3)];
    s.cmyk = st.value(settingsKey("workingCmykKey"), s.cmyk).toString();
    s.gray = st.value(settingsKey("workingGrayKey"), s.gray).toString();
    s.spot = st.value(settingsKey("workingSpotKey"), s.spot).toString();
    s.rgbPolicy = std::clamp(st.value(settingsKey("rgbPolicy"), s.rgbPolicy).toInt(), 0, 2);
    s.cmykPolicy = std::clamp(st.value(settingsKey("cmykPolicy"), s.cmykPolicy).toInt(), 0, 2);
    s.askMismatchOpen = st.value(settingsKey("askMismatchOpen"), s.askMismatchOpen).toBool();
    s.askMismatchPaste = st.value(settingsKey("askMismatchPaste"), s.askMismatchPaste).toBool();
    s.askMissing = st.value(settingsKey("askMissing"), s.askMissing).toBool();
    s.intent = std::clamp(st.value(settingsKey("intent"), s.intent).toInt(), 0, 3);
    s.blackPoint = st.value(settingsKey("blackPoint"), s.blackPoint).toBool();
    s.monitor = st.value(settingsKey("monitor"), s.monitor).toBool();
    return s;
}
QMutex g_settingsMutex;
Settings g_settings;
bool g_settingsLoaded = false;
std::atomic<const Cmyk*> g_workingCmyk{nullptr};
std::vector<std::shared_ptr<const Cmyk>> g_keepCmyk; // converters handed out by reference stay alive
} // namespace

Settings settings()
{
    QMutexLocker lock(&g_settingsMutex);
    if (!g_settingsLoaded) {
        g_settings = loadSettings();
        g_settingsLoaded = true;
    }
    return g_settings;
}

void setSettings(const Settings& s)
{
    QSettings st;
    st.setValue(settingsKey("workingRgbKey"), s.rgb);
    st.setValue(settingsKey("workingCmykKey"), s.cmyk);
    st.setValue(settingsKey("workingGrayKey"), s.gray);
    st.setValue(settingsKey("workingSpotKey"), s.spot);
    st.setValue(settingsKey("rgbPolicy"), s.rgbPolicy);
    st.setValue(settingsKey("cmykPolicy"), s.cmykPolicy);
    st.setValue(settingsKey("askMismatchOpen"), s.askMismatchOpen);
    st.setValue(settingsKey("askMismatchPaste"), s.askMismatchPaste);
    st.setValue(settingsKey("askMissing"), s.askMissing);
    st.setValue(settingsKey("intent"), s.intent);
    st.setValue(settingsKey("blackPoint"), s.blackPoint);
    st.setValue(settingsKey("monitor"), s.monitor);
    {
        QMutexLocker lock(&g_settingsMutex);
        g_settings = s;
        g_settingsLoaded = true;
    }
    g_workingCmyk.store(nullptr);
    QMutexLocker lock(&g_mutex);
    g_cmyks.clear(); // the working CMYK or intent may have changed
}

const Cmyk& workingCmykRef()
{
    if (const Cmyk* c = g_workingCmyk.load())
        return *c;
    std::shared_ptr<const Cmyk> c = cmyk();
    {
        QMutexLocker lock(&g_mutex);
        g_keepCmyk.push_back(c);
    }
    g_workingCmyk.store(c.get());
    return *c;
}

QByteArray workingRgb() { return data(settings().rgb); }
QByteArray workingCmyk()
{
    const QByteArray b = data(settings().cmyk);
    return spaceOf(b) == Space::Cmyk ? b : builtinCmyk();
}
QByteArray workingGray()
{
    const QByteArray b = data(settings().gray);
    return spaceOf(b) == Space::Gray ? b : builtinGray(2.2);
}

QByteArray workingSpot()
{
    const QByteArray b = data(settings().spot);
    return spaceOf(b) == Space::Gray ? b : builtinDotGain(20);
}

std::array<float, 256> spotCoverage()
{
    static QMutex m;
    static QString cachedKey;
    static std::array<float, 256> cached;
    const QString key = settings().spot;
    QMutexLocker lock(&m);
    if (!cachedKey.isEmpty() && cachedKey == key)
        return cached;
    std::array<float, 256> out;
    for (int i = 0; i < 256; ++i)
        out[size_t(i)] = i / 255.f;
    const QByteArray icc = workingSpot();
    ProfileHandle gray(icc);
    cmsHPROFILE xyz = cmsCreateXYZProfile();
    if (cmsHTRANSFORM t = gray.h ? cmsCreateTransform(gray.h, TYPE_GRAY_8, xyz, TYPE_XYZ_DBL, INTENT_RELATIVE_COLORIMETRIC,
                                                      cmsFLAGS_NOCACHE | cmsFLAGS_NOOPTIMIZE) : nullptr) {
        uchar in[256];
        cmsCIEXYZ px[256];
        for (int i = 0; i < 256; ++i)
            in[i] = uchar(255 - i); // a gray number is the paper that is left
        cmsDoTransform(t, in, px, 256);
        cmsDeleteTransform(t);
        const double paper = px[0].Y, full = px[255].Y;
        for (int i = 0; i < 256 && paper - full > 0.01; ++i)
            out[size_t(i)] = float(std::clamp((paper - px[i].Y) / (paper - full), 0.0, 1.0));
    }
    cmsCloseProfile(xyz);
    cached = out;
    cachedKey = key;
    return out;
}

void setMonitorProfileOverride(const QByteArray& icc)
{
    g_monitorOverride = icc;
    g_monitorOverrideSet = true;
}

QByteArray systemMonitorProfile()
{
    static QByteArray cached;
    static bool done = false;
    if (done)
        return cached;
    done = true;
#ifdef Q_OS_WIN
    HDC dc = GetDC(nullptr);
    if (dc) {
        wchar_t buf[MAX_PATH] = {0};
        DWORD len = MAX_PATH;
        if (GetICMProfileW(dc, &len, buf)) {
            QFile f(QString::fromWCharArray(buf));
            if (f.open(QIODevice::ReadOnly)) {
                const QByteArray bytes = f.readAll();
                if (spaceOf(bytes) == Space::Rgb && !isSrgb(bytes))
                    cached = bytes;
            }
        }
        ReleaseDC(nullptr, dc);
    }
#endif
    return cached;
}

QByteArray monitorProfile()
{
    if (g_monitorOverrideSet)
        return g_monitorOverride;
    if (!settings().monitor)
        return QByteArray();
    return systemMonitorProfile();
}

std::shared_ptr<const Transform> transform(const QByteArray& from, const QByteArray& to, int intent, bool blackPoint)
{
    if (from == to || sameColors(from, to))
        return nullptr;
    QByteArray key = hashOf(from) + hashOf(to);
    key.append(char(intent));
    key.append(char(blackPoint));
    QMutexLocker lock(&g_mutex);
    auto it = g_transforms.find(key);
    if (it != g_transforms.end())
        return it->second;
    ProfileHandle a(from), b(to);
    std::shared_ptr<LcmsTransform> t;
    if (a.h && b.h && spaceOfHandle(a.h) == Space::Rgb && spaceOfHandle(b.h) == Space::Rgb) {
        const cmsUInt32Number flags = cmsFLAGS_NOCACHE | cmsFLAGS_COPY_ALPHA | (blackPoint ? cmsFLAGS_BLACKPOINTCOMPENSATION : 0);
        auto lt = std::make_shared<LcmsTransform>();
        lt->t8 = cmsCreateTransform(a.h, TYPE_BGRA_8, b.h, TYPE_BGRA_8, cmsUInt32Number(intent), flags);
        lt->t16 = cmsCreateTransform(a.h, TYPE_RGBA_16, b.h, TYPE_RGBA_16, cmsUInt32Number(intent), flags);
        if (lt->t8 && lt->t16)
            t = lt;
    }
    if (g_transforms.size() > 64)
        g_transforms.clear();
    g_transforms[key] = t;
    return t;
}

void convertImage(QImage& img, const Transform& t)
{
    if (img.isNull())
        return;
    if (img.format() == QImage::Format_RGBA64_Premultiplied || img.format() == QImage::Format_RGBA64) {
        const bool pre = img.format() == QImage::Format_RGBA64_Premultiplied;
        for (int y = 0; y < img.height(); ++y) {
            QRgba64* line = reinterpret_cast<QRgba64*>(img.scanLine(y));
            if (pre)
                for (int x = 0; x < img.width(); ++x)
                    line[x] = line[x].unpremultiplied();
            t.apply16(reinterpret_cast<quint16*>(line), img.width());
            if (pre)
                for (int x = 0; x < img.width(); ++x)
                    line[x] = line[x].premultiplied();
        }
        return;
    }
    if (img.format() != QImage::Format_ARGB32_Premultiplied && img.format() != QImage::Format_ARGB32
        && img.format() != QImage::Format_RGB32)
        img = img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const bool pre = img.format() == QImage::Format_ARGB32_Premultiplied;
    for (int y = 0; y < img.height(); ++y) {
        QRgb* line = reinterpret_cast<QRgb*>(img.scanLine(y));
        if (pre)
            for (int x = 0; x < img.width(); ++x)
                line[x] = qUnpremultiply(line[x]);
        t.apply(line, img.width());
        if (pre)
            for (int x = 0; x < img.width(); ++x)
                line[x] = qPremultiply(line[x]);
    }
}

std::shared_ptr<const Cmyk> cmyk(const QByteArray& cmykIccIn, const QByteArray& rgbIcc)
{
    const QByteArray cmykIcc = cmykIccIn.isEmpty() ? workingCmyk() : cmykIccIn;
    const Settings st = settings();
    QByteArray key = hashOf(cmykIcc) + hashOf(rgbIcc);
    key.append(char(st.intent));
    key.append(char(st.blackPoint));
    QMutexLocker lock(&g_mutex);
    auto it = g_cmyks.find(key);
    if (it != g_cmyks.end())
        return it->second;
    ProfileHandle rgb(rgbIcc), ink(cmykIcc);
    auto out = std::make_shared<LutCmyk>();
    out->m_name = describeHandle(ink.h);
    const cmsUInt32Number flags = cmsFLAGS_NOCACHE | (st.blackPoint ? cmsFLAGS_BLACKPOINTCOMPENSATION : 0);
    cmsHTRANSFORM toInk = nullptr, toRgb = nullptr;
    if (rgb.h && ink.h && spaceOfHandle(ink.h) == Space::Cmyk) {
        toInk = cmsCreateTransform(rgb.h, TYPE_RGB_16, ink.h, TYPE_CMYK_16, cmsUInt32Number(st.intent), flags);
        // Back to the screen always uses relative colorimetric (like a soft proof of the paper white).
        toRgb = cmsCreateTransform(ink.h, TYPE_CMYK_16, rgb.h, TYPE_RGB_16, INTENT_RELATIVE_COLORIMETRIC, flags);
    }
    const int g3 = LutCmyk::kG3, g4 = LutCmyk::kG4;
    if (toInk && toRgb) {
        std::vector<quint16> in(size_t(g3 * g3 * g3) * 3);
        size_t i = 0;
        for (int r = 0; r < g3; ++r)
            for (int g = 0; g < g3; ++g)
                for (int b = 0; b < g3; ++b) {
                    in[i++] = quint16(r * 65535 / (g3 - 1));
                    in[i++] = quint16(g * 65535 / (g3 - 1));
                    in[i++] = quint16(b * 65535 / (g3 - 1));
                }
        out->toInk.resize(size_t(g3 * g3 * g3) * 4);
        cmsDoTransform(toInk, in.data(), out->toInk.data(), cmsUInt32Number(g3 * g3 * g3));
        const int n4 = g4 * g4 * g4 * g4;
        std::vector<quint16> in4(size_t(n4) * 4);
        i = 0;
        for (int c = 0; c < g4; ++c)
            for (int m = 0; m < g4; ++m)
                for (int y = 0; y < g4; ++y)
                    for (int k = 0; k < g4; ++k) {
                        in4[i++] = quint16(c * 65535 / (g4 - 1));
                        in4[i++] = quint16(m * 65535 / (g4 - 1));
                        in4[i++] = quint16(y * 65535 / (g4 - 1));
                        in4[i++] = quint16(k * 65535 / (g4 - 1));
                    }
        out->toRgbT.resize(size_t(n4) * 3);
        cmsDoTransform(toRgb, in4.data(), out->toRgbT.data(), cmsUInt32Number(n4));
    } else {
        // Not a usable CMYK profile: fall back to the simple press model.
        out->m_name = "Generic Coated Press (PhotoEditorPlus)";
        out->toInk.resize(size_t(g3 * g3 * g3) * 4);
        size_t i = 0;
        for (int r = 0; r < g3; ++r)
            for (int g = 0; g < g3; ++g)
                for (int b = 0; b < g3; ++b) {
                    double c, m, y, k;
                    Channels::simpleRgbToInk(r / double(g3 - 1), g / double(g3 - 1), b / double(g3 - 1), c, m, y, k);
                    for (double v : {c, m, y, k})
                        out->toInk[i++] = quint16(std::lround(std::clamp(v, 0.0, 1.0) * 65535));
                }
        out->toRgbT.resize(size_t(g4 * g4 * g4 * g4) * 3);
        i = 0;
        for (int c = 0; c < g4; ++c)
            for (int m = 0; m < g4; ++m)
                for (int y = 0; y < g4; ++y)
                    for (int k = 0; k < g4; ++k) {
                        double r, g, b;
                        Channels::simpleInkToRgb(c / double(g4 - 1), m / double(g4 - 1), y / double(g4 - 1), k / double(g4 - 1), r, g, b);
                        for (double v : {r, g, b})
                            out->toRgbT[i++] = quint16(std::lround(std::clamp(v, 0.0, 1.0) * 65535));
                    }
    }
    if (toInk)
        cmsDeleteTransform(toInk);
    if (toRgb)
        cmsDeleteTransform(toRgb);
    if (g_cmyks.size() > 16)
        g_cmyks.clear();
    g_cmyks[key] = out;
    return out;
}

// ------------------------------------------------------------------ PNG / JPEG embedding

QByteArray readEmbedded(const QString& path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return QByteArray();
    const QByteArray head = f.peek(8);
    if (head.startsWith("\x89PNG\r\n\x1a\n")) {
        f.seek(8);
        while (!f.atEnd()) {
            const QByteArray h = f.read(8);
            if (h.size() < 8)
                break;
            const quint32 len = qFromBigEndian<quint32>(h.constData());
            const QByteArray type = h.mid(4, 4);
            if (type == "IDAT" || type == "IEND" || len > 64u * 1024 * 1024)
                break;
            const QByteArray body = f.read(qint64(len));
            f.read(4); // crc
            if (type == "iCCP") {
                const int z = body.indexOf('\0');
                if (z < 0 || z + 2 > body.size())
                    return QByteArray();
                QByteArray comp = body.mid(z + 2);
                QByteArray sized(4, 0);
                qToBigEndian<quint32>(quint32(std::max(1024, int(comp.size()) * 8)), sized.data());
                const QByteArray icc = qUncompress(sized + comp);
                return isValid(icc) ? icc : QByteArray();
            }
        }
        return QByteArray();
    }
    if (head.mid(4, 4) == "ftyp") {
        const QByteArray icc = BoxFormats::readExtras(f.readAll()).icc; // HEIC, AVIF
        return isValid(icc) ? icc : QByteArray();
    }
    if (head.startsWith("\xff\xd8")) {
        const QByteArray all = f.readAll();
        std::map<int, QByteArray> parts;
        int count = 0;
        int pos = 2;
        while (pos + 4 <= all.size()) {
            if (uchar(all[pos]) != 0xff)
                break;
            const int marker = uchar(all[pos + 1]);
            if (marker == 0xd8 || (marker >= 0xd0 && marker <= 0xd7) || marker == 0x01) {
                pos += 2;
                continue;
            }
            if (marker == 0xda || marker == 0xd9)
                break;
            const int len = (uchar(all[pos + 2]) << 8) | uchar(all[pos + 3]);
            if (len < 2 || pos + 2 + len > all.size())
                break;
            if (marker == 0xe2 && len > 16 && all.mid(pos + 4, 12) == QByteArray("ICC_PROFILE\0", 12)) {
                const int seq = uchar(all[pos + 16]);
                count = uchar(all[pos + 17]);
                parts[seq] = all.mid(pos + 18, len - 16);
            }
            pos += 2 + len;
        }
        if (parts.empty() || int(parts.size()) != count)
            return QByteArray();
        QByteArray icc;
        for (const auto& p : parts)
            icc += p.second;
        return isValid(icc) ? icc : QByteArray();
    }
    return QByteArray();
}

bool embedInFile(const QString& path, const QByteArray& icc)
{
    if (icc.isEmpty())
        return false;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return false;
    QByteArray all = f.readAll();
    f.close();
    QByteArray out;
    if (all.startsWith("\x89PNG\r\n\x1a\n")) {
        out = all.left(8);
        int pos = 8;
        bool inserted = false;
        while (pos + 12 <= all.size()) {
            const quint32 len = qFromBigEndian<quint32>(all.constData() + pos);
            const QByteArray type = all.mid(pos + 4, 4);
            const int total = 12 + int(len);
            if (pos + total > all.size())
                return false;
            const bool drop = type == "iCCP" || type == "sRGB" || type == "gAMA" || type == "cHRM";
            if (!drop)
                out += all.mid(pos, total);
            if (type == "IHDR" && !inserted) {
                QByteArray body("ICC Profile");
                body.append('\0');
                body.append('\0'); // deflate
                body += qCompress(icc, 9).mid(4);
                QByteArray chunk(4, 0);
                qToBigEndian<quint32>(quint32(body.size()), chunk.data());
                chunk += "iCCP" + body;
                QByteArray crc(4, 0);
                qToBigEndian<quint32>(crc32(chunk.constData() + 4, chunk.size() - 4) ^ 0xffffffffu, crc.data());
                out += chunk + crc;
                inserted = true;
            }
            pos += total;
        }
        if (!inserted)
            return false;
    } else if (all.startsWith("\xff\xd8")) {
        out = all.left(2);
        int pos = 2;
        // Keep JFIF / EXIF (APP0/APP1) first, drop old ICC segments.
        while (pos + 4 <= all.size() && uchar(all[pos]) == 0xff) {
            const int marker = uchar(all[pos + 1]);
            const int len = (uchar(all[pos + 2]) << 8) | uchar(all[pos + 3]);
            if (marker == 0xe0 || marker == 0xe1) {
                out += all.mid(pos, 2 + len);
                pos += 2 + len;
            } else {
                break;
            }
        }
        constexpr int kChunk = 65519;
        const int n = (int(icc.size()) + kChunk - 1) / kChunk;
        if (n > 255)
            return false;
        for (int i = 0; i < n; ++i) {
            const QByteArray part = icc.mid(i * kChunk, kChunk);
            QByteArray seg("\xff\xe2", 2);
            const int len = 2 + 14 + int(part.size());
            seg.append(char(len >> 8));
            seg.append(char(len & 0xff));
            seg += QByteArray("ICC_PROFILE\0", 12);
            seg.append(char(i + 1));
            seg.append(char(n));
            seg += part;
            out += seg;
        }
        // Rest of the file, without any existing ICC segments before the image data.
        while (pos + 4 <= all.size() && uchar(all[pos]) == 0xff && uchar(all[pos + 1]) != 0xda) {
            const int len = (uchar(all[pos + 2]) << 8) | uchar(all[pos + 3]);
            const bool icc0 = uchar(all[pos + 1]) == 0xe2 && all.mid(pos + 4, 12) == QByteArray("ICC_PROFILE\0", 12);
            if (!icc0)
                out += all.mid(pos, 2 + len);
            pos += 2 + len;
        }
        out += all.mid(pos);
    } else {
        return false;
    }
    QFile w(path);
    if (!w.open(QIODevice::WriteOnly))
        return false;
    return w.write(out) == out.size();
}

} // namespace ColorProfiles
