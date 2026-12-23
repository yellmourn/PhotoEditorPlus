#include "InkLibraries.h"

#include "Channels.h"

#include <lcms2.h>

#include <QDataStream>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QStandardPaths>

#include <algorithm>
#include <cmath>

namespace InkLibraries {

namespace {

constexpr quint32 kMaxText = 4096;

QString utf16(QDataStream& in, quint32 n)
{
    QString s;
    if (n > kMaxText) {
        in.setStatus(QDataStream::ReadCorruptData);
        return s;
    }
    for (quint32 i = 0; i < n && in.status() == QDataStream::Ok; ++i) {
        quint16 c = 0;
        in >> c;
        if (c)
            s += QChar(c);
    }
    return s;
}

// "$$$/colorbook/HKSK/prefix=HKS " -> "HKS "; ^R and ^C stand for the (R) and (C) signs.
QString plain(QString s)
{
    if (s.startsWith("$$$"))
        s = s.mid(s.indexOf('=') + 1);
    return s.replace("^R", QString(QChar(0xae))).replace("^C", QString(QChar(0xa9)));
}

bool readAcb(const QByteArray& bytes, Book& book)
{
    QDataStream in(bytes);
    if (in.skipRawData(4) != 4)
        return false;
    quint16 version = 0, id = 0;
    in >> version >> id;
    QString text[4]; // title, prefix, suffix, description
    for (QString& t : text) {
        quint32 n = 0;
        in >> n;
        t = plain(utf16(in, n));
    }
    quint16 count = 0, page = 0, key = 0, space = 0;
    in >> count >> page >> key >> space;
    if (in.status() != QDataStream::Ok || version != 1 || (space != 0 && space != 2 && space != 7))
        return false;
    book.title = text[0].trimmed();
    for (int i = 0; i < count; ++i) {
        quint32 n = 0;
        in >> n;
        const QString name = plain(utf16(in, n));
        in.skipRawData(6); // short code
        quint8 c[4] = {0, 0, 0, 0};
        for (int k = 0; k < (space == 2 ? 4 : 3); ++k)
            in >> c[k];
        if (in.status() != QDataStream::Ok)
            return i > 0;
        if (name.isEmpty()) // an empty place on the page
            continue;
        QColor color;
        if (space == 0)
            color = QColor(c[0], c[1], c[2]);
        else if (space == 7)
            color = QColor(Channels::labToRgb(c[0] / 2.55, c[1] - 128.0, c[2] - 128.0));
        else
            color = QColor(Channels::cmykToRgb(255 - c[0], 255 - c[1], 255 - c[2], 255 - c[3]));
        book.inks.push_back({(text[1] + name + text[2]).simplified(), color});
    }
    return !book.inks.empty();
}

bool readAse(const QByteArray& bytes, Book& book)
{
    QDataStream in(bytes);
    in.skipRawData(4);
    in.setFloatingPointPrecision(QDataStream::SinglePrecision);
    quint32 version = 0, blocks = 0;
    in >> version >> blocks;
    for (quint32 b = 0; b < blocks && in.status() == QDataStream::Ok; ++b) {
        quint16 type = 0, nameLen = 0;
        quint32 size = 0;
        in >> type >> size;
        const qint64 end = in.device()->pos() + size;
        if (end > bytes.size())
            break;
        if (type == 0x0001) {
            in >> nameLen;
            const QString name = utf16(in, nameLen);
            char model[4] = {0, 0, 0, 0};
            in.readRawData(model, 4);
            const QByteArray m(model, 4);
            const int n = m == "CMYK" ? 4 : m == "Gray" ? 1 : 3;
            float v[4] = {0, 0, 0, 0};
            for (int k = 0; k < n; ++k)
                in >> v[k];
            auto byte = [](float f) { return std::clamp(int(std::lround(f * 255)), 0, 255); };
            QColor color;
            if (m == "RGB ")
                color = QColor(byte(v[0]), byte(v[1]), byte(v[2]));
            else if (m == "CMYK")
                color = QColor(Channels::cmykToRgb(byte(v[0]), byte(v[1]), byte(v[2]), byte(v[3])));
            else if (m == "LAB ")
                color = QColor(Channels::labToRgb(v[0] * 100.0, v[1], v[2]));
            else if (m == "Gray")
                color = QColor(byte(v[0]), byte(v[0]), byte(v[0]));
            if (color.isValid() && in.status() == QDataStream::Ok)
                book.inks.push_back({name, color});
        } else if (type == 0xc001 && book.title.isEmpty()) {
            in >> nameLen;
            book.title = utf16(in, nameLen);
        }
        in.device()->seek(end);
    }
    return !book.inks.empty();
}

bool readNamedProfile(const QByteArray& bytes, Book& book)
{
    cmsHPROFILE h = cmsOpenProfileFromMem(bytes.constData(), cmsUInt32Number(bytes.size()));
    if (!h)
        return false;
    if (cmsGetDeviceClass(h) == cmsSigNamedColorClass) {
        char title[256] = {0};
        cmsGetProfileInfoASCII(h, cmsInfoDescription, "en", "US", title, sizeof(title));
        book.title = QString::fromLatin1(title).trimmed();
        const bool lab = cmsGetPCS(h) == cmsSigLabData;
        const auto* list = static_cast<const cmsNAMEDCOLORLIST*>(cmsReadTag(h, cmsSigNamedColor2Tag));
        for (cmsUInt32Number i = 0; list && i < cmsNamedColorCount(list); ++i) {
            char name[cmsMAX_PATH] = {0}, before[33] = {0}, after[33] = {0};
            cmsUInt16Number pcs[3] = {0, 0, 0};
            if (!cmsNamedColorInfo(list, i, name, before, after, pcs, nullptr))
                continue;
            cmsCIELab c;
            if (lab) {
                cmsLabEncoded2Float(&c, pcs);
            } else {
                cmsCIEXYZ xyz;
                cmsXYZEncoded2Float(&xyz, pcs);
                cmsXYZ2Lab(nullptr, &c, &xyz);
            }
            book.inks.push_back({(QString::fromLatin1(before) + name + QString::fromLatin1(after)).simplified(),
                                 QColor(Channels::labToRgb(c.L, c.a, c.b))});
        }
    }
    cmsCloseProfile(h);
    return !book.inks.empty();
}


QStringList photoshopFolders()
{
    QStringList out;
    if (qEnvironmentVariableIsSet("PEP_PS_BOOKS"))
        return {qEnvironmentVariable("PEP_PS_BOOKS")};
    QStringList roots;
    for (const char* v : {"ProgramFiles", "ProgramW6432"})
        if (const QString dir = QDir::fromNativeSeparators(qEnvironmentVariable(v)); !dir.isEmpty() && !roots.contains(dir))
            roots << dir;
    for (const QString& r : roots) {
        const QDir adobe(r + "/Adobe");
        QStringList apps = adobe.entryList({"Adobe Photoshop*"}, QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
        std::reverse(apps.begin(), apps.end()); // newest first
        for (const QString& a : apps)
            out << adobe.filePath(a) + "/Presets/Color Books";
    }
    return out;
}

} // namespace

bool read(const QString& path, Book& book, QString* error)
{
    book = Book();
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly) || f.size() > 64 * 1024 * 1024) {
        if (error)
            *error = "The file can't be opened.";
        return false;
    }
    const QByteArray bytes = f.readAll();
    const bool ok = bytes.startsWith("8BCB") ? readAcb(bytes, book)
                    : bytes.startsWith("ASEF") ? readAse(bytes, book)
                    : bytes.mid(36, 4) == "acsp" ? readNamedProfile(bytes, book) : false;
    if (!ok && error)
        *error = "This isn't an ink or color library.";
    if (book.title.isEmpty())
        book.title = QFileInfo(path).completeBaseName();
    return ok;
}

QString userFolder() { return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/Color Books"; }

QList<Entry> list()
{
    QList<Entry> out;
    QStringList seen;
    static QHash<QString, QString> titles; // path + time -> title, so that opening the window again is quick
    for (const QString& dir : QStringList{userFolder()} + photoshopFolders()) {
        for (const QFileInfo& f : QDir(dir).entryInfoList({"*.acb", "*.ase", "*.icc", "*.icm"}, QDir::Files, QDir::Name)) {
            const QString key = f.absoluteFilePath() + QString::number(f.lastModified().toMSecsSinceEpoch());
            if (!titles.contains(key)) {
                Book b;
                titles.insert(key, read(f.absoluteFilePath(), b) ? b.title : QString());
            }
            const QString title = titles.value(key);
            if (title.isEmpty() || seen.contains(title))
                continue;
            seen << title;
            out.push_back({title, f.absoluteFilePath()});
        }
    }
    std::sort(out.begin(), out.end(), [](const Entry& a, const Entry& b) { return a.title.compare(b.title, Qt::CaseInsensitive) < 0; });
    return out;
}

int importFiles(const QStringList& files, QStringList* errors)
{
    int added = 0;
    QDir().mkpath(userFolder());
    for (const QString& path : files) {
        Book b;
        const QString dest = userFolder() + "/" + QFileInfo(path).fileName();
        bool ok = read(path, b);
        if (ok && QFileInfo(dest).absoluteFilePath() != QFileInfo(path).absoluteFilePath()) {
            QFile::remove(dest);
            ok = QFile::copy(path, dest);
        }
        if (ok)
            ++added;
        else if (errors)
            *errors << QFileInfo(path).fileName();
    }
    return added;
}

QString fileFilter() { return "Ink and color libraries (*.acb *.ase *.icc *.icm);;All files (*)"; }

} // namespace InkLibraries
