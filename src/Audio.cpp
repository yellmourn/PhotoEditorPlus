#include "Audio.h"

#include "Document.h"
#include "Layer.h"
#include "Video.h"
#include "VideoFFmpeg.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QMutex>
#include <QSaveFile>
#include <QtEndian>

#include <algorithm>
#include <cmath>
#include <cstring>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mmsystem.h>
#endif

namespace Audio {
namespace {

QMutex s_cacheLock;
QHash<QString, SamplesPtr> s_cache;      // path + modified time -> decoded sound
QHash<QString, bool> s_noSound;          // files known to have none

void makePeaks(Samples& s)
{
    const size_t step = kRate / 100;
    const size_t frames = s.data.size() / 2;
    s.peaks.assign((frames + step - 1) / step, 0.f);
    for (size_t i = 0; i < frames; ++i) {
        const float v = std::max(std::abs(s.data[i * 2]), std::abs(s.data[i * 2 + 1]));
        float& p = s.peaks[i / step];
        if (v > p)
            p = v;
    }
}

QJsonObject animData(const Document* doc) { return doc->root()->anim ? *doc->root()->anim : QJsonObject(); }

QJsonObject clipJson(const Clip& c)
{
    QJsonObject o;
    o["id"] = c.id;
    o["name"] = c.name;
    o["path"] = c.path;
    o["s"] = c.start;
    if (c.inPoint > 0)
        o["ip"] = c.inPoint;
    if (c.length > 0)
        o["d"] = c.length;
    if (std::abs(c.volume - 1) > 1e-9)
        o["vol"] = c.volume;
    if (c.fadeIn > 0)
        o["fi"] = c.fadeIn;
    if (c.fadeOut > 0)
        o["fo"] = c.fadeOut;
    if (c.mute)
        o["mute"] = true;
    if (c.link)
        o["link"] = QString::number(c.link);
    return o;
}

} // namespace

QStringList readableSuffixes()
{
    QStringList s{"wav"};
    if (VideoFFmpeg::available()) {
        s << "mp3" << "m4a" << "aac" << "flac" << "ogg" << "opus" << "wma" << "aif" << "aiff" << "caf" << "ac3";
        s << VideoFFmpeg::readableSuffixes();
    }
    return s;
}

QString fileFilter()
{
    QStringList p;
    for (const QString& s : readableSuffixes())
        p << "*." + s;
    return QString("Sound (%1);;All Files (*)").arg(p.join(' '));
}

bool decodeWav(const QByteArray& f, Samples* out)
{
    if (f.size() < 44 || !f.startsWith("RIFF") || f.mid(8, 4) != "WAVE")
        return false;
    const auto* u = reinterpret_cast<const uchar*>(f.constData());
    int format = 0, channels = 0, rate = 0, bits = 0;
    qint64 pos = 12;
    const uchar* data = nullptr;
    qint64 dataLen = 0;
    while (pos + 8 <= f.size()) {
        const QByteArray id = f.mid(int(pos), 4);
        const qint64 len = qFromLittleEndian<quint32>(u + pos + 4);
        const qint64 body = pos + 8;
        if (id == "fmt " && len >= 16 && body + 16 <= f.size()) {
            format = qFromLittleEndian<quint16>(u + body);
            channels = qFromLittleEndian<quint16>(u + body + 2);
            rate = int(qFromLittleEndian<quint32>(u + body + 4));
            bits = qFromLittleEndian<quint16>(u + body + 14);
            if (format == 0xFFFE && len >= 26 && body + 26 <= f.size())
                format = qFromLittleEndian<quint16>(u + body + 24); // extensible: sub-format
        } else if (id == "data") {
            data = u + body;
            dataLen = std::min<qint64>(len, f.size() - body);
            break;
        }
        pos = body + len + (len & 1);
    }
    if (!data || channels < 1 || rate < 1000 || (format != 1 && format != 3))
        return false;
    const int bytes = bits / 8;
    if (bytes < 1 || bytes > 8 || (format == 3 && bytes != 4 && bytes != 8))
        return false;
    const qint64 frames = dataLen / (qint64(bytes) * channels);
    auto sample = [&](qint64 frame, int ch) -> float {
        const uchar* p = data + (frame * channels + ch) * bytes;
        if (format == 3) {
            if (bytes == 4) {
                float v;
                std::memcpy(&v, p, 4);
                return v;
            }
            double v;
            std::memcpy(&v, p, 8);
            return float(v);
        }
        switch (bytes) {
        case 1: return (int(p[0]) - 128) / 128.f;
        case 2: return qint16(qFromLittleEndian<quint16>(p)) / 32768.f;
        case 3: return float(qint32((quint32(p[0]) << 8) | (quint32(p[1]) << 16) | (quint32(p[2]) << 24)) / 2147483648.0);
        default: return float(qint32(qFromLittleEndian<quint32>(p)) / 2147483648.0);
        }
    };
    // Resample (linear) to 48 kHz stereo.
    const qint64 outFrames = qint64(std::floor(double(frames) * kRate / rate));
    out->data.resize(size_t(outFrames) * 2);
    for (qint64 i = 0; i < outFrames; ++i) {
        const double src = double(i) * rate / kRate;
        const qint64 i0 = std::min<qint64>(qint64(src), frames - 1), i1 = std::min<qint64>(i0 + 1, frames - 1);
        const float k = float(src - double(i0));
        for (int ch = 0; ch < 2; ++ch) {
            const int c = std::min(ch, channels - 1);
            out->data[size_t(i) * 2 + ch] = sample(i0, c) * (1 - k) + sample(i1, c) * k;
        }
    }
    makePeaks(*out);
    return true;
}

SamplesPtr load(const QString& path, QString* error)
{
    const QFileInfo fi(path);
    if (!fi.exists()) {
        if (error)
            *error = "The file can't be found: " + path;
        return nullptr;
    }
    const QString key = fi.absoluteFilePath() + "|" + QString::number(fi.lastModified().toMSecsSinceEpoch());
    {
        QMutexLocker lock(&s_cacheLock);
        if (SamplesPtr s = s_cache.value(key))
            return s;
        if (s_noSound.contains(key)) {
            if (error)
                *error = "The file has no sound.";
            return nullptr;
        }
    }
    auto s = std::make_shared<Samples>();
    bool ok = false;
    if (fi.suffix().compare("wav", Qt::CaseInsensitive) == 0) {
        QFile f(path);
        if (f.size() < (qint64(1) << 31) && f.open(QIODevice::ReadOnly))
            ok = decodeWav(f.readAll(), s.get());
    }
    if (!ok && VideoFFmpeg::available()) {
        ok = VideoFFmpeg::readAudio(path, &s->data, error);
        if (ok)
            makePeaks(*s);
    } else if (!ok && error) {
        *error = "This kind of sound file needs FFmpeg, which isn't available.";
    }
    QMutexLocker lock(&s_cacheLock);
    if (!ok) {
        s_noSound.insert(key, true);
        return nullptr;
    }
    if (s_cache.size() >= 12)
        s_cache.clear();
    s_cache.insert(key, s);
    return s;
}

bool hasSound(const QString& path)
{
    if (QFileInfo(path).suffix().compare("wav", Qt::CaseInsensitive) == 0)
        return true;
    return VideoFFmpeg::hasAudio(path);
}

std::vector<Clip> clips(const Document* doc)
{
    std::vector<Clip> out;
    const QJsonArray a = animData(doc).value("video").toObject().value("audio").toArray();
    for (const QJsonValue& v : a) {
        const QJsonObject o = v.toObject();
        Clip c;
        c.id = o.value("id").toString();
        c.name = o.value("name").toString();
        c.path = o.value("path").toString();
        c.start = std::max(0.0, o.value("s").toDouble());
        c.inPoint = std::max(0.0, o.value("ip").toDouble());
        c.length = std::max(0.0, o.value("d").toDouble());
        c.volume = std::clamp(o.value("vol").toDouble(1), 0.0, 2.0);
        c.fadeIn = std::max(0.0, o.value("fi").toDouble());
        c.fadeOut = std::max(0.0, o.value("fo").toDouble());
        c.mute = o.value("mute").toBool();
        c.link = o.value("link").toString().toULongLong();
        out.push_back(c);
    }
    return out;
}

void setClips(Document* doc, const std::vector<Clip>& list, const QString& history)
{
    QJsonObject anim = animData(doc);
    QJsonObject video = anim.value("video").toObject();
    QJsonArray a;
    for (const Clip& c : list)
        a.append(clipJson(c));
    if (a.isEmpty())
        video.remove("audio");
    else
        video["audio"] = a;
    anim["video"] = video;
    doc->root()->anim = std::make_shared<const QJsonObject>(anim);
    if (!history.isEmpty())
        doc->commit(history);
}

QString resolvePath(const Document* doc, const QString& path)
{
    if (path.isEmpty() || QFileInfo::exists(path))
        return path;
    if (doc && !doc->filePath().isEmpty()) {
        const QString beside = QFileInfo(doc->filePath()).dir().filePath(QFileInfo(path).fileName());
        if (QFileInfo::exists(beside))
            return beside;
    }
    return path;
}

double clipLength(const Document* doc, const Clip& c)
{
    if (c.length > 0)
        return c.length;
    if (SamplesPtr s = load(resolvePath(doc, c.path)))
        return std::max(0.0, s->seconds() - c.inPoint);
    return 0;
}

bool add(Document* doc, const QString& path, double start, quint64 link, QString* error, bool record)
{
    SamplesPtr s = load(path, error);
    if (!s || s->data.empty())
        return false;
    if (!Video::has(doc)) {
        QJsonObject v;
        v["fps"] = 30;
        v["dur"] = 5;
        doc->root()->anim = std::make_shared<const QJsonObject>(QJsonObject{{"video", v}});
    }
    std::vector<Clip> list = clips(doc);
    int n = 1;
    QStringList ids;
    for (const Clip& c : list)
        ids << c.id;
    while (ids.contains(QString("a%1").arg(n)))
        ++n;
    Clip c;
    c.id = QString("a%1").arg(n);
    c.name = QFileInfo(path).completeBaseName();
    c.path = QFileInfo(path).absoluteFilePath();
    c.start = std::max(0.0, start);
    c.link = link;
    list.push_back(c);
    QJsonObject anim = animData(doc);
    QJsonObject video = anim.value("video").toObject();
    video["dur"] = std::max(video.value("dur").toDouble(5), c.start + s->seconds());
    anim["video"] = video;
    doc->root()->anim = std::make_shared<const QJsonObject>(anim);
    setClips(doc, list, record ? "Add Audio" : QString());
    return true;
}

std::vector<float> mix(const Document* doc, double t0, double seconds)
{
    const qint64 frames = std::max<qint64>(0, qint64(std::llround(seconds * kRate)));
    std::vector<float> out(size_t(frames) * 2, 0.f);
    if (!doc || !Video::has(doc))
        return out;
    const qint64 first = qint64(std::llround(t0 * kRate));
    for (const Clip& c : clips(doc)) {
        if (c.mute || c.volume <= 0)
            continue;
        SamplesPtr s = load(resolvePath(doc, c.path));
        if (!s)
            continue;
        const double len = c.length > 0 ? std::min(c.length, s->seconds() - c.inPoint) : s->seconds() - c.inPoint;
        if (len <= 0)
            continue;
        const qint64 cs = qint64(std::llround(c.start * kRate)), ce = cs + qint64(len * kRate);
        const qint64 from = std::max(first, cs), to = std::min(first + frames, ce);
        const qint64 skip = qint64(std::llround(c.inPoint * kRate));
        const qint64 srcFrames = qint64(s->data.size() / 2);
        for (qint64 f = from; f < to; ++f) {
            const qint64 src = f - cs + skip;
            if (src < 0 || src >= srcFrames)
                continue;
            float g = float(c.volume);
            const double t = double(f - cs) / kRate;
            if (c.fadeIn > 0 && t < c.fadeIn)
                g *= float(t / c.fadeIn);
            if (c.fadeOut > 0 && len - t < c.fadeOut)
                g *= float(std::max(0.0, len - t) / c.fadeOut);
            const size_t o = size_t(f - first) * 2;
            out[o] += s->data[size_t(src) * 2] * g;
            out[o + 1] += s->data[size_t(src) * 2 + 1] * g;
        }
    }
    for (float& v : out)
        v = std::clamp(v, -1.f, 1.f);
    return out;
}

bool writeWav(const QString& path, const std::vector<float>& stereo, QString* error)
{
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly)) {
        if (error)
            *error = f.errorString();
        return false;
    }
    const quint32 dataLen = quint32(stereo.size() * 2);
    QByteArray h(44, '\0');
    auto* u = reinterpret_cast<uchar*>(h.data());
    std::memcpy(u, "RIFF", 4);
    qToLittleEndian<quint32>(36 + dataLen, u + 4);
    std::memcpy(u + 8, "WAVEfmt ", 8);
    qToLittleEndian<quint32>(16, u + 16);
    qToLittleEndian<quint16>(1, u + 20);     // PCM
    qToLittleEndian<quint16>(2, u + 22);     // stereo
    qToLittleEndian<quint32>(kRate, u + 24);
    qToLittleEndian<quint32>(kRate * 4, u + 28);
    qToLittleEndian<quint16>(4, u + 32);
    qToLittleEndian<quint16>(16, u + 34);
    std::memcpy(u + 36, "data", 4);
    qToLittleEndian<quint32>(dataLen, u + 40);
    f.write(h);
    QByteArray pcm(int(dataLen), '\0');
    auto* p = reinterpret_cast<uchar*>(pcm.data());
    for (size_t i = 0; i < stereo.size(); ++i)
        qToLittleEndian<qint16>(qint16(std::lround(std::clamp(stereo[i], -1.f, 1.f) * 32767.f)), p + i * 2);
    f.write(pcm);
    if (!f.commit()) {
        if (error)
            *error = f.errorString();
        return false;
    }
    return true;
}

// ---- Playback
Player::Player(QObject* parent)
    : QObject(parent)
{
}

Player::~Player() { stop(); }

bool Player::supported()
{
#ifdef Q_OS_WIN
    return waveOutGetNumDevs() > 0;
#else
    return false;
#endif
}

void Player::play(const std::vector<float>& stereo)
{
    stop();
#ifdef Q_OS_WIN
    if (stereo.empty())
        return;
    m_pcm.resize(stereo.size());
    for (size_t i = 0; i < stereo.size(); ++i)
        m_pcm[i] = qint16(std::lround(std::clamp(stereo[i], -1.f, 1.f) * 32767.f));
    WAVEFORMATEX wf = {};
    wf.wFormatTag = WAVE_FORMAT_PCM;
    wf.nChannels = 2;
    wf.nSamplesPerSec = kRate;
    wf.wBitsPerSample = 16;
    wf.nBlockAlign = 4;
    wf.nAvgBytesPerSec = kRate * 4;
    HWAVEOUT h = nullptr;
    if (waveOutOpen(&h, WAVE_MAPPER, &wf, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR)
        return;
    auto* hdr = new WAVEHDR();
    hdr->lpData = reinterpret_cast<LPSTR>(m_pcm.data());
    hdr->dwBufferLength = DWORD(m_pcm.size() * sizeof(qint16));
    if (waveOutPrepareHeader(h, hdr, sizeof(WAVEHDR)) != MMSYSERR_NOERROR) {
        waveOutClose(h);
        delete hdr;
        return;
    }
    waveOutWrite(h, hdr, sizeof(WAVEHDR));
    m_handle = h;
    m_header = hdr;
#else
    Q_UNUSED(stereo);
#endif
}

void Player::stop()
{
#ifdef Q_OS_WIN
    if (!m_handle)
        return;
    auto h = static_cast<HWAVEOUT>(m_handle);
    auto* hdr = static_cast<WAVEHDR*>(m_header);
    waveOutReset(h);
    waveOutUnprepareHeader(h, hdr, sizeof(WAVEHDR));
    waveOutClose(h);
    delete hdr;
#endif
    m_handle = nullptr;
    m_header = nullptr;
    m_pcm.clear();
}

} // namespace Audio
