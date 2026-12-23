#include "VideoFFmpeg.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QStandardPaths>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace VideoFFmpeg {

namespace {
QString tool(const QString& name)
{
#ifdef Q_OS_WIN
    const QString exe = name + ".exe";
#else
    const QString exe = name;
#endif
    const QString bundled = QDir(QCoreApplication::applicationDirPath()).filePath("ffmpeg/" + exe);
    if (QFileInfo::exists(bundled))
        return bundled;
    if (!qEnvironmentVariableIsEmpty("PEP_NO_FFMPEG"))
        return {};
#ifndef Q_OS_WIN
    // Other systems: an installed FFmpeg (used by the developer checks).
    return QStandardPaths::findExecutable(name);
#else
    return {};
#endif
}

double rate(const QString& s)
{
    const QStringList p = s.split('/');
    if (p.size() == 2 && p[1].toDouble() > 0)
        return p[0].toDouble() / p[1].toDouble();
    return s.toDouble();
}
} // namespace

QString ffmpegPath() { return tool("ffmpeg"); }

bool available() { return !ffmpegPath().isEmpty() && !tool("ffprobe").isEmpty(); }

QStringList readableSuffixes()
{
    return {"mp4", "m4v", "mov", "wmv", "avi", "3gp", "mkv", "webm", "flv", "mpg", "mpeg", "m2ts", "mts", "ts",
            "ogv", "vob", "mxf", "asf", "f4v", "y4m"};
}

bool probe(const QString& path, Info* info, QString* error)
{
    QProcess p;
    p.start(tool("ffprobe"), {"-v", "error", "-select_streams", "v:0", "-show_entries",
                              "stream=width,height,avg_frame_rate,r_frame_rate,duration:stream_side_data=rotation:"
                              "stream_tags=rotate:format=duration",
                              "-of", "json", path});
    if (!p.waitForFinished(30000) || p.exitCode() != 0) {
        if (error)
            *error = QString::fromUtf8(p.readAllStandardError()).trimmed().section('\n', -1);
        if (error && error->isEmpty())
            *error = "The video could not be read.";
        return false;
    }
    const QJsonObject root = QJsonDocument::fromJson(p.readAllStandardOutput()).object();
    const QJsonArray streams = root.value("streams").toArray();
    if (streams.isEmpty()) {
        if (error)
            *error = "This file has no video.";
        return false;
    }
    const QJsonObject s = streams.first().toObject();
    info->width = s.value("width").toInt();
    info->height = s.value("height").toInt();
    double fps = rate(s.value("avg_frame_rate").toString());
    if (!(fps > 0 && fps < 1000))
        fps = rate(s.value("r_frame_rate").toString());
    info->fps = fps > 0 && fps < 1000 ? fps : 30;
    info->duration = s.value("duration").toString().toDouble();
    if (info->duration <= 0)
        info->duration = root.value("format").toObject().value("duration").toString().toDouble();
    int rot = s.value("tags").toObject().value("rotate").toString().toInt();
    for (const QJsonValue& sd : s.value("side_data_list").toArray())
        if (sd.toObject().contains("rotation"))
            rot = sd.toObject().value("rotation").toInt();
    if (std::abs(rot) % 180 == 90)
        std::swap(info->width, info->height); // FFmpeg turns the frames upright when decoding
    if (info->width <= 0 || info->height <= 0) {
        if (error)
            *error = "The video size could not be read.";
        return false;
    }
    return true;
}

std::pair<QString, QString> colorNames(const QString& path)
{
    QProcess p;
    p.start(tool("ffprobe"), {"-v", "error", "-select_streams", "v:0", "-show_entries", "stream=color_primaries,color_transfer", "-of", "json", path});
    if (!p.waitForFinished(30000))
        return {};
    const QJsonObject s = QJsonDocument::fromJson(p.readAllStandardOutput()).object().value("streams").toArray().first().toObject();
    return {s.value("color_primaries").toString(), s.value("color_transfer").toString()};
}

bool read(const QString& path, int maxFrames, int maxSide, std::vector<QImage>* frames, double* fps, QString* error)
{
    Info info;
    if (!probe(path, &info, error))
        return false;
    int w = info.width, h = info.height;
    if (maxSide > 0 && std::max(w, h) > maxSide) {
        const double k = double(maxSide) / std::max(w, h);
        w = std::max(2, int(std::lround(w * k)));
        h = std::max(2, int(std::lround(h * k)));
    }
    QProcess p;
    p.setReadChannel(QProcess::StandardOutput);
    p.start(ffmpegPath(), {"-v", "error", "-nostdin", "-i", path, "-an", "-frames:v", QString::number(std::max(1, maxFrames)),
                           "-vf", QString("scale=%1:%2:flags=bicubic").arg(w).arg(h), "-f", "rawvideo", "-pix_fmt", "rgba", "-"});
    if (!p.waitForStarted(10000)) {
        if (error)
            *error = "FFmpeg could not be started.";
        return false;
    }
    const qint64 frameBytes = qint64(w) * h * 4;
    QByteArray buf;
    while (int(frames->size()) < maxFrames) {
        if (p.bytesAvailable() == 0 && !p.waitForReadyRead(30000) && p.bytesAvailable() == 0)
            break; // finished (or stuck)
        buf += p.read(frameBytes - buf.size());
        if (buf.size() == frameBytes) {
            QImage img(reinterpret_cast<const uchar*>(buf.constData()), w, h, w * 4, QImage::Format_RGBA8888);
            frames->push_back(img.convertToFormat(QImage::Format_ARGB32_Premultiplied));
            buf.clear();
        }
    }
    p.kill();
    p.waitForFinished(5000);
    *fps = info.fps;
    if (frames->empty()) {
        if (error)
            *error = QString::fromUtf8(p.readAllStandardError()).trimmed().section('\n', -1);
        if (error && error->isEmpty())
            *error = "No frames could be read from this video.";
        return false;
    }
    return true;
}

const std::vector<Codec>& codecs()
{
    static const std::vector<Codec> c{{"h264", "MP4 (H.264)", "mp4"},
                                      {"hevc", "MP4 (H.265 / HEVC, smaller files)", "mp4"},
                                      {"vp9", "WebM (VP9)", "webm"},
                                      {"prores", "MOV (ProRes 422, for editing)", "mov"}};
    return c;
}

bool hasAudio(const QString& path)
{
    if (!available())
        return false;
    QProcess p;
    p.start(tool("ffprobe"), {"-v", "error", "-select_streams", "a", "-show_entries", "stream=index", "-of", "csv=p=0", path});
    if (!p.waitForFinished(20000)) {
        p.kill();
        return false;
    }
    return !p.readAllStandardOutput().trimmed().isEmpty();
}

bool readAudio(const QString& path, std::vector<float>* stereo, QString* error)
{
    if (!available()) {
        if (error)
            *error = "FFmpeg is not available.";
        return false;
    }
    QProcess p;
    p.setReadChannel(QProcess::StandardOutput);
    p.start(ffmpegPath(), {"-v", "error", "-i", path, "-vn", "-ac", "2", "-ar", "48000", "-f", "f32le", "-"});
    if (!p.waitForStarted(10000)) {
        if (error)
            *error = "FFmpeg could not be started.";
        return false;
    }
    QByteArray all;
    constexpr qint64 kMax = qint64(48000) * 2 * 4 * 60 * 60; // an hour
    while (p.state() != QProcess::NotRunning || p.bytesAvailable() > 0) {
        if (!p.bytesAvailable() && !p.waitForReadyRead(30000) && p.state() != QProcess::NotRunning)
            break;
        all += p.readAllStandardOutput();
        if (all.size() > kMax) {
            p.kill();
            break;
        }
    }
    p.waitForFinished(10000);
    all += p.readAllStandardOutput();
    if (all.size() < 8) {
        if (error)
            *error = QString::fromUtf8(p.readAllStandardError()).trimmed().section('\n', -1);
        if (error && error->isEmpty())
            *error = "The file has no sound.";
        return false;
    }
    const size_t n = size_t(std::min<qint64>(all.size(), kMax) / 8) * 2;
    stereo->resize(n);
    std::memcpy(stereo->data(), all.constData(), n * sizeof(float));
    return true;
}

bool write(const QString& path, const QString& codec, int count, double fps, const QSize& size, int quality,
           const std::function<QImage(int)>& frame, QString* error, const QString& audioWav)
{
    quality = std::clamp(quality, 0, 3);
    const int w = size.width(), h = size.height();
    QStringList args{"-v", "error", "-y", "-f", "rawvideo", "-pix_fmt", "rgba", "-s", QString("%1x%2").arg(w).arg(h),
                     "-r", QString::number(fps, 'g', 8), "-i", "-"};
    if (!audioWav.isEmpty())
        args << "-i" << audioWav << "-map" << "0:v:0" << "-map" << "1:a:0";
    args << "-vf" << "pad=ceil(iw/2)*2:ceil(ih/2)*2"; // most players need even sizes
    if (!audioWav.isEmpty()) {
        if (codec == "vp9")
            args << "-c:a" << "libopus" << "-b:a" << "160k";
        else if (codec == "prores")
            args << "-c:a" << "pcm_s16le";
        else
            args << "-c:a" << "aac" << "-b:a" << "192k";
    }
    if (codec == "h264") {
        const int crf[] = {28, 23, 19, 15};
        args << "-c:v" << "libx264" << "-preset" << "medium" << "-crf" << QString::number(crf[quality]) << "-pix_fmt" << "yuv420p"
             << "-movflags" << "+faststart";
    } else if (codec == "hevc") {
        const int crf[] = {32, 28, 24, 20};
        args << "-c:v" << "libx265" << "-preset" << "medium" << "-crf" << QString::number(crf[quality]) << "-pix_fmt" << "yuv420p"
             << "-tag:v" << "hvc1" << "-movflags" << "+faststart";
    } else if (codec == "vp9") {
        const int crf[] = {40, 33, 28, 22};
        args << "-c:v" << "libvpx-vp9" << "-crf" << QString::number(crf[quality]) << "-b:v" << "0" << "-pix_fmt" << "yuv420p"
             << "-row-mt" << "1";
    } else {
        const int profile[] = {0, 2, 3, 3}; // proxy, standard, HQ
        args << "-c:v" << "prores_ks" << "-profile:v" << QString::number(profile[quality]) << "-pix_fmt" << "yuv422p10le";
    }
    args << path;
    QProcess p;
    p.start(ffmpegPath(), args);
    if (!p.waitForStarted(10000)) {
        if (error)
            *error = "FFmpeg could not be started.";
        return false;
    }
    bool ok = true;
    for (int i = 0; i < count && ok; ++i) {
        QImage img = frame(i);
        if (img.isNull()) {
            ok = false;
            if (error)
                *error = "Cancelled.";
            break;
        }
        if (img.size() != size)
            img = img.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        img = img.convertToFormat(QImage::Format_RGBA8888);
        for (int y = 0; y < h && ok; ++y) {
            if (p.write(reinterpret_cast<const char*>(img.constScanLine(y)), qint64(w) * 4) != qint64(w) * 4)
                ok = false;
        }
        while (ok && p.bytesToWrite() > (8 << 20))
            if (!p.waitForBytesWritten(30000))
                ok = false;
        if (!ok && error && error->isEmpty())
            *error = QString::fromUtf8(p.readAllStandardError()).trimmed();
    }
    p.closeWriteChannel();
    if (!p.waitForFinished(600000))
        p.kill();
    if (ok && (p.exitStatus() != QProcess::NormalExit || p.exitCode() != 0)) {
        ok = false;
        if (error)
            *error = QString::fromUtf8(p.readAllStandardError()).trimmed().section('\n', -1);
    }
    if (!ok)
        QFile::remove(path);
    return ok;
}

} // namespace VideoFFmpeg
