#include "Plugins.h"

#include "Preferences.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonDocument>
#include <QProcess>
#include <QTemporaryDir>

#include <cstring>

namespace Plugins {

namespace {

struct Entry {
    QString file;
    QString entry;
};

QHash<QString, Entry>& entries()
{
    static QHash<QString, Entry> e;
    return e;
}

QString& errorText()
{
    static QString s;
    return s;
}

QString helperPath()
{
    return QDir(QCoreApplication::applicationDirPath()).filePath("pep8bf.exe");
}

QString hex(const QColor& c)
{
    return c.name().mid(1).toUpper();
}

} // namespace

QStringList folders()
{
    QStringList list;
    const QString own = QDir(QCoreApplication::applicationDirPath()).filePath("Plug-ins");
    if (QFileInfo(own).isDir())
        list << QDir::toNativeSeparators(own);
    const QString chosen = Preferences::get().pluginFolder.trimmed();
    if (!chosen.isEmpty() && QFileInfo(chosen).isDir())
        list << QDir::toNativeSeparators(QFileInfo(chosen).absoluteFilePath());
    return list;
}

bool available()
{
#ifdef Q_OS_WIN
    return QFileInfo::exists(helperPath());
#else
    return false;
#endif
}

int scan()
{
    entries().clear();
    std::vector<Filters::Def> defs;
    const QStringList dirs = folders();
    if (!available() || dirs.isEmpty()) {
        Filters::registerExternal(defs);
        return 0;
    }
    QTemporaryDir tmp;
    const QString out = tmp.filePath("plugins.txt");
    QProcess p;
    p.start(helperPath(), QStringList{"list", QDir::toNativeSeparators(out)} + dirs);
    if (!p.waitForFinished(60000))
        p.kill();
    QFile f(out);
    if (f.open(QIODevice::ReadOnly)) {
        while (!f.atEnd()) {
            const QJsonObject o = QJsonDocument::fromJson(f.readLine()).object();
            const QString name = o.value("name").toString().trimmed();
            if (name.isEmpty())
                continue;
            QString category = o.value("category").toString().trimmed();
            if (category.isEmpty())
                category = "Plug-ins";
            // Stable id (no folder in it) so smart filters still find the plug-in on another PC.
            const QString id = "8bf:" + category + "/" + name;
            if (entries().contains(id))
                continue;
            entries().insert(id, Entry{o.value("file").toString(), o.value("entry").toString()});
            Filters::Def d;
            d.id = id;
            d.menu = "Plugin/" + category;
            d.name = name.endsWith("...") ? name.left(name.size() - 3) + "…" : name;
            d.usesColors = true;
            d.run = [id](QImage& img, const QJsonObject& params, const Filters::Context& c) {
                QJsonObject p = params;
                run(id, img, p, c, false);
            };
            defs.push_back(d);
        }
    }
    const int n = int(defs.size());
    Filters::registerExternal(std::move(defs));
    return n;
}

QString lastError()
{
    return errorText();
}

int run(const QString& id, QImage& img, QJsonObject& params, const Filters::Context& c, bool showDialog)
{
    errorText().clear();
    const auto it = entries().constFind(id);
    if (it == entries().constEnd()) {
        errorText() = "The plug-in \"" + id.mid(4) + "\" isn't installed on this computer.";
        return 2;
    }
    if (!available()) {
        errorText() = "The plug-in helper (pep8bf.exe) is missing from the program folder.";
        return 2;
    }
    if (img.format() != QImage::Format_ARGB32_Premultiplied)
        img = img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const int w = img.width(), h = img.height();
    if (w <= 0 || h <= 0)
        return 0;

    // Plug-ins see plain RGB; transparency is kept from the original.
    QByteArray data(8 + qsizetype(w) * h * 3, Qt::Uninitialized);
    std::memcpy(data.data(), &w, 4);
    std::memcpy(data.data() + 4, &h, 4);
    uchar* o = reinterpret_cast<uchar*>(data.data()) + 8;
    for (int y = 0; y < h; ++y) {
        const QRgb* row = reinterpret_cast<const QRgb*>(img.constScanLine(y));
        for (int x = 0; x < w; ++x) {
            const QRgb px = qUnpremultiply(row[x]);
            *o++ = uchar(qRed(px));
            *o++ = uchar(qGreen(px));
            *o++ = uchar(qBlue(px));
        }
    }
    QTemporaryDir tmp;
    const QString imagePath = tmp.filePath("image.bin"), paramsPath = tmp.filePath("params.bin");
    {
        QFile f(imagePath);
        if (!f.open(QIODevice::WriteOnly) || f.write(data) != data.size()) {
            errorText() = "Couldn't write a temporary file for the plug-in.";
            return 2;
        }
        QFile pf(paramsPath);
        if (pf.open(QIODevice::WriteOnly))
            pf.write(QByteArray::fromBase64(params.value("data").toString().toLatin1()));
    }

    QProcess p;
    p.start(helperPath(), {"run", QDir::toNativeSeparators(it->file), it->entry, QDir::toNativeSeparators(imagePath),
                           QDir::toNativeSeparators(paramsPath), showDialog ? "1" : "0", hex(c.foreground), hex(c.background)});
    if (!p.waitForStarted(10000)) {
        errorText() = "The plug-in helper could not start.";
        return 2;
    }
    while (!p.waitForFinished(100))
        QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
    const int code = p.exitStatus() == QProcess::NormalExit ? p.exitCode() : 3;
    if (code == 1)
        return 1;
    if (code != 0) {
        QFile ef(imagePath + ".err");
        errorText() = ef.open(QIODevice::ReadOnly) ? QString::fromUtf8(ef.readAll())
                                                   : QString("The plug-in crashed. Your image was not changed.");
        return 2;
    }
    QFile pf(paramsPath);
    if (pf.open(QIODevice::ReadOnly))
        params["data"] = QString::fromLatin1(pf.readAll().toBase64());

    QFile f(imagePath);
    if (!f.open(QIODevice::ReadOnly)) {
        errorText() = "The plug-in's result could not be read.";
        return 2;
    }
    const QByteArray res = f.readAll();
    if (res.size() < data.size()) {
        errorText() = "The plug-in returned an incomplete image.";
        return 2;
    }
    const uchar* in = reinterpret_cast<const uchar*>(res.constData()) + 8;
    for (int y = 0; y < h; ++y) {
        QRgb* row = reinterpret_cast<QRgb*>(img.scanLine(y));
        for (int x = 0; x < w; ++x, in += 3) {
            const int a = qAlpha(row[x]);
            row[x] = qPremultiply(qRgba(in[0], in[1], in[2], a));
        }
    }
    return 0;
}

} // namespace Plugins
