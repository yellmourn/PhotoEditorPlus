#include "Jpeg2000.h"

#include "../ColorProfiles.h"

#include <QColorSpace>
#include <QFile>
#include <QSaveFile>
#include <QStringList>
#include <QThread>

#include <openjpeg.h>

#include <cmath>
#include <cstring>
#include <memory>

namespace {

struct Memory {
    QByteArray data;
    qint64 at = 0;
};

OPJ_SIZE_T readSome(void* to, OPJ_SIZE_T n, void* user)
{
    auto* m = static_cast<Memory*>(user);
    const qint64 left = m->data.size() - m->at;
    if (left <= 0)
        return OPJ_SIZE_T(-1);
    const qint64 k = std::min<qint64>(left, qint64(n));
    memcpy(to, m->data.constData() + m->at, size_t(k));
    m->at += k;
    return OPJ_SIZE_T(k);
}
OPJ_SIZE_T writeSome(void* from, OPJ_SIZE_T n, void* user)
{
    auto* m = static_cast<Memory*>(user);
    if (m->at + qint64(n) > m->data.size())
        m->data.resize(qsizetype(m->at + qint64(n)));
    memcpy(m->data.data() + m->at, from, n);
    m->at += qint64(n);
    return n;
}
OPJ_OFF_T skipRead(OPJ_OFF_T n, void* user)
{
    auto* m = static_cast<Memory*>(user);
    if (n < 0 || m->at + n > m->data.size())
        return -1;
    m->at += n;
    return n;
}
OPJ_BOOL seekRead(OPJ_OFF_T to, void* user)
{
    auto* m = static_cast<Memory*>(user);
    if (to < 0 || to > m->data.size())
        return OPJ_FALSE;
    m->at = to;
    return OPJ_TRUE;
}
OPJ_OFF_T skipWrite(OPJ_OFF_T n, void* user)
{
    auto* m = static_cast<Memory*>(user);
    m->at += n;
    if (m->at > m->data.size())
        m->data.append(QByteArray(qsizetype(m->at - m->data.size()), '\0'));
    return n;
}
OPJ_BOOL seekWrite(OPJ_OFF_T to, void* user)
{
    auto* m = static_cast<Memory*>(user);
    if (to < 0)
        return OPJ_FALSE;
    m->at = 0;
    return skipWrite(to, user) == to ? OPJ_TRUE : OPJ_FALSE;
}
void keepMessage(const char* text, void* user)
{
    if (user)
        *static_cast<QString*>(user) = QString::fromUtf8(text).trimmed();
}
void ignore(const char*, void*) {}

struct Gone {
    void operator()(opj_codec_t* c) const { opj_destroy_codec(c); }
    void operator()(opj_image_t* i) const { opj_image_destroy(i); }
};
struct GoneStream {
    void operator()(opj_stream_t* s) const { opj_stream_destroy(s); }
};
using Codec = std::unique_ptr<opj_codec_t, Gone>;
using Image = std::unique_ptr<opj_image_t, Gone>;
using Stream = std::unique_ptr<opj_stream_t, GoneStream>; // (the library's types are all void*)

Stream openStream(Memory& m, bool reading)
{
    opj_stream_t* s = opj_stream_create(OPJ_J2K_STREAM_CHUNK_SIZE, reading ? OPJ_TRUE : OPJ_FALSE);
    opj_stream_set_user_data(s, &m, nullptr);
    opj_stream_set_user_data_length(s, OPJ_UINT64(m.data.size()));
    opj_stream_set_read_function(s, readSome);
    opj_stream_set_write_function(s, writeSome);
    opj_stream_set_skip_function(s, reading ? skipRead : skipWrite);
    opj_stream_set_seek_function(s, reading ? seekRead : seekWrite);
    return Stream(s);
}

// One color of the picture as 0..1, whatever its bits, sign and sampling are.
struct Plane {
    const opj_image_comp_t* c = nullptr;
    double scale = 1, shift = 0;
    void set(const opj_image_comp_t& from)
    {
        c = &from;
        const double top = std::pow(2.0, double(from.prec)) - 1;
        scale = 1.0 / std::max(1.0, top);
        shift = from.sgnd ? std::pow(2.0, double(from.prec) - 1) : 0;
    }
    float at(int x, int y, int w, int h) const
    {
        const int px = int(c->w) == w ? x : std::min(int(qint64(x) * c->w / w), int(c->w) - 1);
        const int py = int(c->h) == h ? y : std::min(int(qint64(y) * c->h / h), int(c->h) - 1);
        return float(std::clamp((c->data[size_t(py) * c->w + size_t(px)] + shift) * scale, 0.0, 1.0));
    }
};

} // namespace

QStringList Jpeg2000::suffixes()
{
    return {"jp2", "j2k", "jpx", "jpf", "j2c", "jpc", "jpm"};
}

bool Jpeg2000::handles(const QString& suffix)
{
    return suffixes().contains(suffix.toLower());
}

QImage Jpeg2000::read(const QString& path, QString* why, QByteArray* icc, int longest)
{
    const auto fail = [&](const QString& text) {
        if (why)
            *why = text;
        return QImage();
    };
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return fail(f.errorString());
    Memory m;
    m.data = f.readAll();
    const bool boxed = m.data.mid(4, 4) == "jP  " || m.data.startsWith(QByteArray::fromHex("0d0a870a"));
    if (!boxed && !m.data.startsWith(QByteArray::fromHex("ff4fff51")))
        return fail("This is not a JPEG 2000 picture.");
    QString message;
    // First only the header, to know how big it is.
    int reduce = 0;
    for (int pass = 0;; ++pass) {
        m.at = 0;
        const Codec codec(opj_create_decompress(boxed ? OPJ_CODEC_JP2 : OPJ_CODEC_J2K));
        opj_set_error_handler(codec.get(), keepMessage, &message);
        opj_set_warning_handler(codec.get(), ignore, nullptr);
        opj_set_info_handler(codec.get(), ignore, nullptr);
        opj_dparameters_t p;
        opj_set_default_decoder_parameters(&p);
        p.cp_reduce = OPJ_UINT32(reduce);
        if (!opj_setup_decoder(codec.get(), &p))
            return fail("The JPEG 2000 picture can't be read.");
        opj_decoder_set_strict_mode(codec.get(), OPJ_FALSE); // half a file still shows half a picture
        opj_codec_set_threads(codec.get(), std::clamp(QThread::idealThreadCount(), 1, 16));
        const Stream stream = openStream(m, true);
        opj_image_t* raw = nullptr;
        if (!opj_read_header(stream.get(), codec.get(), &raw) || !raw)
            return fail("The JPEG 2000 picture is damaged. " + message);
        const Image img(raw);
        const qint64 fullW = qint64(raw->x1) - raw->x0, fullH = qint64(raw->y1) - raw->y0;
        if (fullW <= 0 || fullH <= 0 || fullW > 300000 || fullH > 300000 || fullW * fullH > (qint64(1) << 29) || raw->numcomps < 1)
            return fail("The JPEG 2000 picture is damaged (bad size).");
        if (pass == 0 && longest > 0) {
            opj_codestream_info_v2_t* info = opj_get_cstr_info(codec.get());
            int steps = 0;
            if (info && info->m_default_tile_info.tccp_info)
                steps = int(info->m_default_tile_info.tccp_info->numresolutions) - 1;
            if (info)
                opj_destroy_cstr_info(&info);
            while (reduce < steps && (std::max(fullW, fullH) >> (reduce + 1)) >= longest)
                ++reduce;
            if (reduce > 0)
                continue;
        }
        if (!opj_decode(codec.get(), stream.get(), raw))
            return fail("The JPEG 2000 picture is damaged. " + message);
        opj_end_decompress(codec.get(), stream.get());

        // Which plane is what.
        QList<Plane> colors;
        Plane alpha;
        for (OPJ_UINT32 i = 0; i < raw->numcomps; ++i) {
            if (!raw->comps[i].data || raw->comps[i].w == 0 || raw->comps[i].h == 0)
                return fail("The JPEG 2000 picture is damaged. " + message);
            Plane q;
            q.set(raw->comps[i]);
            if (raw->comps[i].alpha && !alpha.c)
                alpha = q;
            else if (!raw->comps[i].alpha)
                colors << q;
        }
        if (colors.isEmpty())
            return fail("The JPEG 2000 picture has no colors.");
        const bool cmyk = raw->color_space == OPJ_CLRSPC_CMYK && colors.size() >= 4;
        const bool yuv = (raw->color_space == OPJ_CLRSPC_SYCC || raw->color_space == OPJ_CLRSPC_EYCC) && colors.size() >= 3;
        const bool gray = colors.size() < 3;
        if (!alpha.c && !cmyk && (colors.size() == 2 || (colors.size() == 4 && raw->color_space != OPJ_CLRSPC_UNSPECIFIED && !cmyk)))
            alpha = colors.takeLast(); // files that forgot to say so
        const QByteArray profile = raw->icc_profile_len ? QByteArray(reinterpret_cast<const char*>(raw->icc_profile_buf), int(raw->icc_profile_len))
                                                        : QByteArray();
        if (icc)
            *icc = profile;
        const int w = int(std::max<OPJ_UINT32>(1, colors[0].c->w)), h = int(std::max<OPJ_UINT32>(1, colors[0].c->h));
        const bool deep = colors[0].c->prec > 8;
        const auto inks = cmyk ? ColorProfiles::cmyk(profile) : nullptr;
        QImage out(w, h, gray && !alpha.c ? (deep ? QImage::Format_Grayscale16 : QImage::Format_Grayscale8)
                         : deep           ? (alpha.c ? QImage::Format_RGBA64 : QImage::Format_RGBX64)
                                          : (alpha.c ? QImage::Format_ARGB32 : QImage::Format_RGB32));
        if (out.isNull())
            return fail("There isn't enough memory for this picture.");
        for (int y = 0; y < h; ++y) {
            uchar* line = out.scanLine(y);
            for (int x = 0; x < w; ++x) {
                float c[3];
                if (cmyk) {
                    int k[4];
                    for (int i = 0; i < 4; ++i)
                        k[i] = int(colors[i].at(x, y, w, h) * 255 + 0.5f);
                    const QRgb q = inks->toRgb(k[0], k[1], k[2], k[3]);
                    c[0] = float(qRed(q)) / 255.f;
                    c[1] = float(qGreen(q)) / 255.f;
                    c[2] = float(qBlue(q)) / 255.f;
                } else if (gray) {
                    c[0] = c[1] = c[2] = colors[0].at(x, y, w, h);
                } else {
                    for (int i = 0; i < 3; ++i)
                        c[i] = colors[i].at(x, y, w, h);
                    if (yuv) {
                        const float Y = c[0], cb = c[1] - 0.5f, cr = c[2] - 0.5f;
                        c[0] = std::clamp(Y + 1.402f * cr, 0.f, 1.f);
                        c[1] = std::clamp(Y - 0.344136f * cb - 0.714136f * cr, 0.f, 1.f);
                        c[2] = std::clamp(Y + 1.772f * cb, 0.f, 1.f);
                    }
                }
                const float a = alpha.c ? alpha.at(x, y, w, h) : 1.f;
                const auto b8 = [](float v) { return int(v * 255 + 0.5f); };
                const auto b16 = [](float v) { return quint16(v * 65535 + 0.5f); };
                if (gray && !alpha.c && deep)
                    reinterpret_cast<quint16*>(line)[x] = b16(c[0]);
                else if (gray && !alpha.c)
                    line[x] = uchar(b8(c[0]));
                else if (deep)
                    reinterpret_cast<QRgba64*>(line)[x] = qRgba64(b16(c[0]), b16(c[1]), b16(c[2]), b16(a));
                else
                    reinterpret_cast<QRgb*>(line)[x] = qRgba(b8(c[0]), b8(c[1]), b8(c[2]), b8(a));
            }
        }
        if (!profile.isEmpty() && !cmyk) {
            const QColorSpace cs = QColorSpace::fromIccProfile(profile);
            if (cs.isValid())
                out.setColorSpace(cs);
        }
        return out;
    }
}

bool Jpeg2000::write(const QImage& source, const QString& path, int quality, const QByteArray& icc, QString* why)
{
    const auto fail = [&](const QString& text) {
        if (why)
            *why = text;
        return false;
    };
    const bool gray = source.format() == QImage::Format_Grayscale8 || source.format() == QImage::Format_Grayscale16;
    const bool deep = source.depth() > 32 || source.format() == QImage::Format_Grayscale16;
    const bool alpha = !gray && source.hasAlphaChannel();
    const QImage img = source.convertToFormat(deep ? QImage::Format_RGBA64 : QImage::Format_ARGB32);
    if (img.isNull())
        return fail("There is no picture to save.");
    const int w = img.width(), h = img.height(), n = gray ? 1 : alpha ? 4 : 3;
    opj_image_cmptparm_t cp[4] = {};
    for (int i = 0; i < n; ++i) {
        cp[i].dx = cp[i].dy = 1;
        cp[i].w = OPJ_UINT32(w);
        cp[i].h = OPJ_UINT32(h);
        cp[i].prec = deep ? 16 : 8;
    }
    const Image out(opj_image_create(OPJ_UINT32(n), cp, gray ? OPJ_CLRSPC_GRAY : OPJ_CLRSPC_SRGB));
    if (!out)
        return fail("There isn't enough memory to save this picture.");
    out->x1 = OPJ_UINT32(w);
    out->y1 = OPJ_UINT32(h);
    if (alpha)
        out->comps[3].alpha = 1;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            int v[4];
            if (deep) {
                const QRgba64 q = reinterpret_cast<const QRgba64*>(img.constScanLine(y))[x];
                v[0] = q.red(), v[1] = q.green(), v[2] = q.blue(), v[3] = q.alpha();
            } else {
                const QRgb q = reinterpret_cast<const QRgb*>(img.constScanLine(y))[x];
                v[0] = qRed(q), v[1] = qGreen(q), v[2] = qBlue(q), v[3] = qAlpha(q);
            }
            for (int i = 0; i < n; ++i)
                out->comps[i].data[size_t(y) * size_t(w) + size_t(x)] = v[i];
        }
    if (!icc.isEmpty()) { // (the library frees it with its own allocator, so it is only lent)
        out->icc_profile_buf = reinterpret_cast<OPJ_BYTE*>(const_cast<char*>(icc.constData()));
        out->icc_profile_len = OPJ_UINT32(icc.size());
    }
    struct GiveBack {
        opj_image_t* i;
        ~GiveBack()
        {
            i->icc_profile_buf = nullptr;
            i->icc_profile_len = 0;
        }
    } giveBack{out.get()};

    opj_cparameters_t p;
    opj_set_default_encoder_parameters(&p);
    p.tcp_numlayers = 1;
    p.cp_disto_alloc = 1;
    p.tcp_mct = n >= 3 ? 1 : 0;
    p.numresolution = 1;
    while (p.numresolution < 6 && (std::min(w, h) >> p.numresolution) > 0)
        ++p.numresolution;
    if (quality < 100) {
        p.irreversible = 1;
        // From about 1:4 (nothing to be seen) to 1:100
        p.tcp_rates[0] = float(4.0 * std::pow(25.0, (99 - std::clamp(quality, 1, 99)) / 98.0));
    }
    QString message;
    const Codec codec(opj_create_compress(OPJ_CODEC_JP2));
    opj_set_error_handler(codec.get(), keepMessage, &message);
    opj_set_warning_handler(codec.get(), ignore, nullptr);
    opj_set_info_handler(codec.get(), ignore, nullptr);
    if (!opj_setup_encoder(codec.get(), &p, out.get()))
        return fail("The picture can't be saved as JPEG 2000. " + message);
    opj_codec_set_threads(codec.get(), std::clamp(QThread::idealThreadCount(), 1, 16));
    Memory m;
    {
        const Stream stream = openStream(m, false);
        if (!opj_start_compress(codec.get(), out.get(), stream.get()) || !opj_encode(codec.get(), stream.get()) ||
            !opj_end_compress(codec.get(), stream.get()))
            return fail("The picture can't be saved as JPEG 2000. " + message);
    }
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly) || f.write(m.data) != m.data.size() || !f.commit())
        return fail(f.errorString());
    return true;
}
