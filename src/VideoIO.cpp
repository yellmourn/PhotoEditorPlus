// Video files through Windows Media Foundation (built into Windows 10/11, no extra downloads).
#include "Video.h"
#include "VideoFFmpeg.h"

#include <QFileInfo>
#include <QStringList>

#include <algorithm>
#include <cmath>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>

namespace {

template <class T> void release(T*& p)
{
    if (p) {
        p->Release();
        p = nullptr;
    }
}

// Starts COM and Media Foundation for the lifetime of the object.
struct MfSession {
    bool comOwned = false;
    bool ok = false;
    MfSession()
    {
        const HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        comOwned = SUCCEEDED(hr); // RPC_E_CHANGED_MODE: Qt already started COM, that's fine
        ok = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_FULL));
    }
    ~MfSession()
    {
        if (ok)
            MFShutdown();
        if (comOwned)
            CoUninitialize();
    }
};

QString hrText(HRESULT hr)
{
    return QString("error 0x%1").arg(quint32(hr), 8, 16, QLatin1Char('0'));
}

} // namespace
#endif

namespace VideoIO {

bool supported()
{
#ifdef Q_OS_WIN
    return true;
#else
    return VideoFFmpeg::available();
#endif
}

QStringList readableSuffixes()
{
    if (VideoFFmpeg::available())
        return VideoFFmpeg::readableSuffixes();
    return {"mp4", "m4v", "mov", "wmv", "avi", "3gp"};
}

bool read(const QString& path, int maxFrames, int maxSide, std::vector<QImage>* frames, double* fps, QString* error)
{
    // The bundled FFmpeg reads the most formats; Windows' own decoders are the fallback.
    if (VideoFFmpeg::available()) {
        QString why;
        if (VideoFFmpeg::read(path, maxFrames, maxSide, frames, fps, &why))
            return true;
        frames->clear();
#ifndef Q_OS_WIN
        if (error)
            *error = why;
        return false;
#endif
    }
#ifdef Q_OS_WIN
    MfSession mf;
    if (!mf.ok) {
        if (error)
            *error = "Windows Media Foundation is not available on this computer.";
        return false;
    }
    IMFAttributes* attr = nullptr;
    IMFSourceReader* reader = nullptr;
    IMFMediaType* want = nullptr;
    IMFMediaType* got = nullptr;
    bool ok = false;
    QString why;
    do {
        if (FAILED(MFCreateAttributes(&attr, 1)))
            break;
        attr->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE); // lets it hand out RGB
        const std::wstring wpath = QFileInfo(path).absoluteFilePath().replace('/', '\\').toStdWString();
        HRESULT hr = MFCreateSourceReaderFromURL(wpath.c_str(), attr, &reader);
        if (FAILED(hr)) {
            why = "The file could not be opened as a video (" + hrText(hr) + ").";
            break;
        }
        reader->SetStreamSelection(DWORD(MF_SOURCE_READER_ALL_STREAMS), FALSE);
        reader->SetStreamSelection(DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM), TRUE);
        if (FAILED(MFCreateMediaType(&want)))
            break;
        want->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        want->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
        hr = reader->SetCurrentMediaType(DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM), nullptr, want);
        if (FAILED(hr)) {
            why = "This kind of video can't be decoded on this computer (" + hrText(hr) + ").";
            break;
        }
        if (FAILED(reader->GetCurrentMediaType(DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM), &got)))
            break;
        UINT32 w = 0, h = 0;
        MFGetAttributeSize(got, MF_MT_FRAME_SIZE, &w, &h);
        UINT32 num = 30, den = 1;
        MFGetAttributeRatio(got, MF_MT_FRAME_RATE, &num, &den);
        UINT32 strideAttr = 0;
        LONG stride = LONG(w * 4);
        if (SUCCEEDED(got->GetUINT32(MF_MT_DEFAULT_STRIDE, &strideAttr)))
            stride = LONG(INT32(strideAttr));
        if (!w || !h) {
            why = "The video has no picture size.";
            break;
        }
        if (fps)
            *fps = den ? std::clamp(double(num) / den, 1.0, 120.0) : 30.0;
        int empty = 0;
        while (int(frames->size()) < maxFrames) {
            DWORD index = 0, flags = 0;
            LONGLONG stamp = 0;
            IMFSample* sample = nullptr;
            hr = reader->ReadSample(DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM), 0, &index, &flags, &stamp, &sample);
            if (FAILED(hr) || (flags & MF_SOURCE_READERF_ENDOFSTREAM)) {
                release(sample);
                break;
            }
            if (!sample) {
                if (++empty > 200)
                    break;
                continue;
            }
            IMFMediaBuffer* buf = nullptr;
            if (SUCCEEDED(sample->ConvertToContiguousBuffer(&buf))) {
                BYTE* data = nullptr;
                DWORD maxLen = 0, len = 0;
                if (SUCCEEDED(buf->Lock(&data, &maxLen, &len))) {
                    const LONG absStride = std::abs(stride);
                    if (len >= DWORD(absStride) * h) {
                        QImage img(int(w), int(h), QImage::Format_RGB32);
                        for (UINT32 y = 0; y < h; ++y) {
                            const BYTE* src = stride >= 0 ? data + size_t(y) * absStride : data + size_t(h - 1 - y) * absStride;
                            memcpy(img.scanLine(int(y)), src, size_t(w) * 4);
                        }
                        QImage frame = img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
                        if (maxSide > 0 && int(std::max(w, h)) > maxSide)
                            frame = frame.scaled(QSize(maxSide, maxSide), Qt::KeepAspectRatio, Qt::SmoothTransformation);
                        frames->push_back(frame);
                    }
                    buf->Unlock();
                }
                release(buf);
            }
            release(sample);
        }
        ok = !frames->empty();
        if (!ok && why.isEmpty())
            why = "No pictures could be read from the video.";
    } while (false);
    release(got);
    release(want);
    release(reader);
    release(attr);
    if (!ok && error)
        *error = why.isEmpty() ? QString("The video could not be read.") : why;
    return ok;
#else
    Q_UNUSED(path);
    Q_UNUSED(maxFrames);
    Q_UNUSED(maxSide);
    Q_UNUSED(frames);
    Q_UNUSED(fps);
    if (error)
        *error = "Opening video files works on Windows only.";
    return false;
#endif
}

bool writeMp4(const QString& path, int count, double fps, const QSize& sizeIn, int kbps,
              const std::function<QImage(int)>& frame, QString* error)
{
#ifdef Q_OS_WIN
    MfSession mf;
    if (!mf.ok) {
        if (error)
            *error = "Windows Media Foundation is not available on this computer.";
        return false;
    }
    // H.264 wants even sizes.
    const UINT32 w = UINT32(std::max(2, sizeIn.width() & ~1));
    const UINT32 h = UINT32(std::max(2, sizeIn.height() & ~1));
    const UINT32 rateNum = UINT32(std::lround(fps * 1000)), rateDen = 1000;
    const LONGLONG frameDur = LONGLONG(std::llround(10'000'000.0 / fps));
    IMFSinkWriter* writer = nullptr;
    IMFMediaType* out = nullptr;
    IMFMediaType* in = nullptr;
    DWORD stream = 0;
    bool ok = false;
    QString why;
    do {
        const std::wstring wpath = QFileInfo(path).absoluteFilePath().replace('/', '\\').toStdWString();
        HRESULT hr = MFCreateSinkWriterFromURL(wpath.c_str(), nullptr, nullptr, &writer);
        if (FAILED(hr)) {
            why = "The file could not be created (" + hrText(hr) + ").";
            break;
        }
        if (FAILED(MFCreateMediaType(&out)) || FAILED(MFCreateMediaType(&in)))
            break;
        out->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        out->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
        out->SetUINT32(MF_MT_AVG_BITRATE, UINT32(std::max(100, kbps)) * 1000);
        out->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        MFSetAttributeSize(out, MF_MT_FRAME_SIZE, w, h);
        MFSetAttributeRatio(out, MF_MT_FRAME_RATE, rateNum, rateDen);
        MFSetAttributeRatio(out, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        hr = writer->AddStream(out, &stream);
        if (FAILED(hr)) {
            why = "The H.264 video encoder is not available (" + hrText(hr) + ").";
            break;
        }
        in->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        in->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
        in->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        MFSetAttributeSize(in, MF_MT_FRAME_SIZE, w, h);
        MFSetAttributeRatio(in, MF_MT_FRAME_RATE, rateNum, rateDen);
        MFSetAttributeRatio(in, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        hr = writer->SetInputMediaType(stream, in, nullptr);
        if (FAILED(hr)) {
            why = "The video encoder refused the picture format (" + hrText(hr) + ").";
            break;
        }
        if (FAILED(writer->BeginWriting()))
            break;
        bool failed = false;
        for (int i = 0; i < count && !failed; ++i) {
            QImage img = frame(i);
            if (img.isNull()) {
                why = "Cancelled.";
                failed = true;
                break;
            }
            if (img.size() != QSize(int(w), int(h)))
                img = img.scaled(int(w), int(h), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
            img = img.convertToFormat(QImage::Format_RGB32);
            const DWORD stride = w * 4;
            IMFMediaBuffer* buf = nullptr;
            IMFSample* sample = nullptr;
            failed = true;
            if (SUCCEEDED(MFCreateMemoryBuffer(stride * h, &buf))) {
                BYTE* data = nullptr;
                if (SUCCEEDED(buf->Lock(&data, nullptr, nullptr))) {
                    // Uncompressed RGB is stored bottom row first.
                    for (UINT32 y = 0; y < h; ++y)
                        memcpy(data + size_t(h - 1 - y) * stride, img.constScanLine(int(y)), stride);
                    buf->Unlock();
                    buf->SetCurrentLength(stride * h);
                    if (SUCCEEDED(MFCreateSample(&sample)) && SUCCEEDED(sample->AddBuffer(buf))) {
                        sample->SetSampleTime(LONGLONG(i) * frameDur);
                        sample->SetSampleDuration(frameDur);
                        failed = FAILED(writer->WriteSample(stream, sample));
                    }
                }
            }
            release(sample);
            release(buf);
            if (failed && why.isEmpty())
                why = "A frame could not be written.";
        }
        if (failed)
            break;
        hr = writer->Finalize();
        if (FAILED(hr)) {
            why = "The video could not be finished (" + hrText(hr) + ").";
            break;
        }
        ok = true;
    } while (false);
    release(in);
    release(out);
    release(writer);
    if (!ok && error)
        *error = why.isEmpty() ? QString("The video could not be written.") : why;
    return ok;
#else
    Q_UNUSED(path);
    Q_UNUSED(count);
    Q_UNUSED(fps);
    Q_UNUSED(sizeIn);
    Q_UNUSED(kbps);
    Q_UNUSED(frame);
    if (error)
        *error = "Writing MP4 video works on Windows only. Use GIF or a PNG sequence.";
    return false;
#endif
}

} // namespace VideoIO
