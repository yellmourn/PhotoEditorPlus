#include "SafeFile.h"

#include <QFile>
#include <QFileInfo>
#include <QImageWriter>
#include <QSaveFile>
#include <QTemporaryDir>

#include <algorithm>

namespace SafeFile {

namespace {
bool fail(QString* error, const QString& why)
{
    if (error)
        *error = why;
    return false;
}
} // namespace

bool write(const QString& path, const QByteArray& data, QString* error)
{
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly) || f.write(data) != data.size() || !f.commit())
        return fail(error, f.errorString());
    return true;
}

bool replace(const QString& path, const std::function<bool(const QString& file)>& make, QString* error)
{
    // Not beside the original: what a crash leaves behind shouldn't look like one of the person's pictures.
    QTemporaryDir dir;
    if (!dir.isValid())
        return fail(error, "There is no room for temporary files. " + dir.errorString());
    const QString suffix = QFileInfo(path).suffix();
    const QString made = dir.filePath(suffix.isEmpty() ? QString("new") : "new." + suffix);
    if (!make(made))
        return false;
    QFile in(made);
    if (!in.open(QIODevice::ReadOnly) || in.size() == 0)
        return fail(error, "The new file could not be written. The disk may be full.");
    if (suffix.compare("pdf", Qt::CaseInsensitive) == 0) { // the PDF writer doesn't say when the disk was full
        in.seek(std::max<qint64>(0, in.size() - 32));
        if (!in.readAll().contains("%%EOF"))
            return fail(error, "The new file could not be written. The disk may be full.");
        in.seek(0);
    }
    QSaveFile out(path);
    if (!out.open(QIODevice::WriteOnly))
        return fail(error, out.errorString());
    qint64 left = in.size();
    while (left > 0) {
        const QByteArray part = in.read(std::min<qint64>(left, 8 << 20));
        if (part.isEmpty())
            return fail(error, in.errorString());
        if (out.write(part) != part.size())
            return fail(error, out.errorString());
        left -= part.size();
    }
    if (!out.commit())
        return fail(error, out.errorString());
    return true;
}

bool save(const QImage& img, const QString& path, const char* format, int quality, QString* error)
{
    return replace(path, [&](const QString& file) {
        QImageWriter w(file, format);
        w.setQuality(quality);
        return w.write(img) || fail(error, w.errorString());
    }, error);
}

} // namespace SafeFile
