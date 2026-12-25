#include "Addon.h"

#include "AddonSource.h"

#include "../model/ModelDoc.h"

#include <QBuffer>
#include <QColorSpace>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageWriter>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>

#include <algorithm>

namespace {

bool isPicture(const QString& name)
{
    for (const char* e : {".png", ".tga", ".jpg", ".jpeg"})
        if (name.endsWith(QLatin1String(e), Qt::CaseInsensitive))
            return true;
    return false;
}

QString plainText(QString s) // without the game's color codes
{
    static const QRegularExpression sections(QString(QChar(0xA7)) + "."); // (the section sign and a letter)
    s.remove(sections);
    return s.simplified();
}

QString groupOf(const QString& inPack)
{
    const QStringList dirs = inPack.toLower().split('/').mid(0, inPack.count('/'));
    const QString file = inPack.section('/', -1).toLower();
    if (file == "pack.png" || file.startsWith("pack_icon") || dirs.contains("texts"))
        return "Pack Picture";
    static const std::pair<const char*, const char*> words[] = {
        {"armor", "Armor"}, {"equipment", "Armor"}, {"trims", "Armor"}, {"blocks", "Blocks"}, {"block", "Blocks"}, {"items", "Items"}, {"item", "Items"},
        {"entity", "Mobs"}, {"entities", "Mobs"}, {"mob", "Mobs"}, {"mobs", "Mobs"}, {"gui", "Interface"}, {"ui", "Interface"}, {"particle", "Particles"},
        {"particles", "Particles"}, {"environment", "Sky and Weather"}, {"painting", "Paintings"}, {"font", "Letters"}, {"skins", "Skins"}};
    for (const QString& d : dirs)
        for (const auto& [word, group] : words)
            if (d == QLatin1String(word))
                return group;
    return "Others";
}

// Targa with the color numbers as they are: read as an ordinary picture, the colors of see-through texels would be lost.
QImage targa(const QByteArray& b)
{
    if (b.size() < 18)
        return {};
    const auto* p = reinterpret_cast<const uchar*>(b.constData());
    const int type = p[2], w = p[12] | p[13] << 8, h = p[14] | p[15] << 8, n = p[16] / 8;
    if ((type != 2 && type != 10) || (n != 3 && n != 4) || p[1] || w < 1 || h < 1 || w > 16384 || h > 16384)
        return {};
    const qsizetype end = b.size();
    qsizetype at = 18 + p[0];
    QImage img(w, h, n == 4 ? QImage::Format_ARGB32 : QImage::Format_RGB32);
    if (img.isNull())
        return {};
    int run = 0;
    bool same = false;
    QRgb c = 0;
    for (int i = 0; i < h; ++i) {
        QRgb* o = reinterpret_cast<QRgb*>(img.scanLine(p[17] & 0x20 ? i : h - 1 - i));
        for (int k = 0; k < w; ++k) {
            bool read = true;
            if (type == 10) {
                if (!run) {
                    if (at >= end)
                        return {};
                    same = p[at] & 0x80;
                    run = (p[at++] & 0x7f) + 1;
                } else {
                    read = !same;
                }
                --run;
            }
            if (read) {
                if (at + n > end)
                    return {};
                c = qRgba(p[at + 2], p[at + 1], p[at], n == 4 ? p[at + 3] : 255);
                at += n;
            }
            o[p[17] & 0x10 ? w - 1 - k : k] = c;
        }
    }
    return img;
}

QByteArray hash(const QByteArray& b) { return QCryptographicHash::hash(b, QCryptographicHash::Sha1).toHex(); }

} // namespace

bool Addon::canOpen(const QString& path)
{
    return suffixes().contains(QFileInfo(path).suffix().toLower());
}

QStringList Addon::suffixes() { return {"mcaddon", "mcpack", "mctemplate", "mcworld", "zip", "jar"}; }

std::shared_ptr<Addon> Addon::open(const QString& path, QString* error)
{
    std::shared_ptr<Addon> a(new Addon);
    a->m_files = AddonFiles::open(path, error);
    return a->m_files && a->scan(error) ? a : nullptr;
}

std::shared_ptr<Addon> Addon::skin(const QString& picture)
{
    std::shared_ptr<Addon> a(new Addon);
    a->m_files = AddonFiles::single(picture);
    a->m_skin = true;
    Pack p;
    p.kind = Pack::Skins;
    p.name = QFileInfo(picture).fileName();
    a->m_packs << p;
    const QString file = a->m_files->names().first();
    a->m_textures << Texture{file, 0, QFileInfo(file).completeBaseName(), "Skins"};
    a->m_index.insert(file, 0);
    return a;
}

bool Addon::scan(QString* error)
{
    // Packs are where their description lies.
    const QStringList names = m_files->names();
    QSet<QString> roots;
    auto rootOf = [](const QString& name) { return name.left(name.size() - name.section('/', -1).section('!', -1).size()); };
    QVector<Pack> java;
    for (const QString& n : names) {
        const QString file = n.mid(rootOf(n).size());
        if (file == "level.dat")
            m_world = true;
        if (file == "manifest.json" || file == "pack_manifest.json") {
            const QJsonObject o = LooseJson::parse(m_files->read(n)).toObject();
            const QJsonObject header = o.value("header").toObject();
            Pack p;
            p.root = rootOf(n);
            p.kind = Pack::Resources;
            QStringList kinds;
            for (const QJsonValue& m : o.value("modules").toArray() + header.value("modules").toArray())
                kinds << m.toObject().value("type").toString();
            if (kinds.contains("skin_pack"))
                p.kind = Pack::Skins;
            else if ((kinds.contains("data") || kinds.contains("script")) && !kinds.contains("resources"))
                p.kind = Pack::Behavior;
            else if (!kinds.contains("resources"))
                continue; // (the world itself, or a manifest of something else)
            p.name = header.value("name").toString();
            p.description = header.value("description").toString();
            const QByteArray lang = m_files->read(p.root + "texts/en_US.lang");
            if (!lang.isEmpty()) {
                const QStringList lines = QString::fromUtf8(lang).split('\n');
                const QString key = p.name, about = p.description;
                for (const QString& l : lines) {
                    if (l.startsWith(key + "=") || (p.kind == Pack::Skins && l.startsWith("skinpack." + o.value("serialize_name").toString() + "=")))
                        p.name = l.section('=', 1).section("\t#", 0, 0).trimmed();
                    if (l.startsWith(about + "="))
                        p.description = l.section('=', 1).section("\t#", 0, 0).trimmed();
                }
            }
            const QByteArray contents = m_files->read(p.root + "contents.json").left(16);
            p.locked = contents.size() >= 8 && contents.mid(4, 4) == QByteArray("\xFC\xB9\xCF\x9B", 4);
            roots << p.root;
            m_packs << p;
        } else if (file == "pack.mcmeta") {
            Pack p;
            p.kind = Pack::JavaResources;
            p.root = rootOf(n);
            const QJsonValue d = LooseJson::parse(m_files->read(n)).toObject().value("pack").toObject().value("description");
            p.description = d.isObject() ? d.toObject().value("text").toString() : d.toString();
            java << p;
        } else if (const qsizetype at = n.indexOf("assets/"); at >= 0 && (at == 0 || n[at - 1] == '/' || n[at - 1] == '!') && n.indexOf("/textures/", at) > 0) {
            // Mods don't always have a pack.mcmeta.
            const QString root = n.left(at);
            if (!roots.contains(root)) {
                roots << root;
                Pack p;
                p.kind = Pack::JavaResources;
                p.root = root;
                java << p;
            }
        }
    }
    const QString file = QFileInfo(m_files->path()).completeBaseName();
    QSet<QString> seen;
    for (Pack& p : java) {
        // (listed twice when the description comes after the first texture)
        if (seen.contains(p.root))
            continue;
        for (const Pack& q : java)
            if (q.root == p.root && !q.description.isEmpty())
                p.description = q.description;
        bool textures = false;
        for (const QString& n : names)
            textures |= n.startsWith(p.root + "assets/");
        if (!textures)
            continue;
        seen << p.root;
        for (const char* mod : {"fabric.mod.json", "quilt.mod.json", "META-INF/mods.toml", "META-INF/neoforge.mods.toml", "mcmod.info"})
            if (m_files->has(p.root + mod))
                p.kind = Pack::JavaMod;
        if (p.kind == Pack::JavaMod)
            p.name = LooseJson::parse(m_files->read(p.root + "fabric.mod.json")).toObject().value("name").toString();
        if (p.name.isEmpty()) {
            const QString folder = p.root.chopped(p.root.isEmpty() ? 0 : 1).section('/', -1).section('!', -1);
            p.name = folder.isEmpty() ? file : QFileInfo(folder).completeBaseName();
        }
        m_packs << p;
    }
    for (Pack& p : m_packs) {
        p.name = plainText(p.name);
        p.description = plainText(p.description);
        if (p.name.isEmpty())
            p.name = file;
    }
    if (m_packs.isEmpty()) {
        if (error)
            *error = "There is no Minecraft addon, resource pack or mod with textures in it.";
        return false;
    }
    // The longest beginning wins: packs can lie inside others.
    QVector<int> order;
    for (int i = 0; i < m_packs.size(); ++i)
        order << i;
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return m_packs[a].root.size() > m_packs[b].root.size(); });
    bool allLocked = true;
    for (const Pack& p : std::as_const(m_packs))
        allLocked &= p.locked;
    if (allLocked) {
        if (error)
            *error = "This addon was bought in the Minecraft Marketplace. Its files are scrambled, so only Minecraft itself can read them.";
        return false;
    }
    for (const QString& n : names) {
        if (!isPicture(n))
            continue;
        for (int i : std::as_const(order))
            if (n.startsWith(m_packs[i].root)) {
                if (!m_packs[i].locked) {
                    const QString in = n.mid(m_packs[i].root.size());
                    m_textures << Texture{n, i, in.section('/', -1).section('.', 0, -2), m_packs[i].kind == Pack::Skins && !in.contains("pack_icon") ? QString("Skins") : groupOf(in)};
                }
                break;
            }
    }
    if (m_textures.isEmpty()) {
        if (error)
            *error = "This addon has no textures in it.";
        return false;
    }
    const QStringList all = groups();
    std::stable_sort(m_textures.begin(), m_textures.end(), [&](const Texture& a, const Texture& b) {
        const auto ga = all.indexOf(a.group), gb = all.indexOf(b.group);
        return ga != gb ? ga < gb : a.name.compare(b.name, Qt::CaseInsensitive) < 0;
    });
    for (int i = 0; i < m_textures.size(); ++i)
        m_index.insert(m_textures[i].entry, i);
    return true;
}

bool Addon::java() const
{
    for (const Pack& p : m_packs)
        if (p.java())
            return true;
    return false;
}

QString Addon::name() const
{
    if (m_packs.size() == 1)
        return m_packs[0].name;
    // Two halves of one addon mostly say so: "Zoo RP", "Zoo BP".
    return QFileInfo(m_files->path()).isDir() ? QFileInfo(m_files->path()).fileName() : QFileInfo(m_files->path()).completeBaseName();
}

QString Addon::edition() const
{
    if (m_skin)
        return "Player skin";
    if (java())
        return m_packs[0].kind == Pack::JavaMod ? "Java mod" : "Java resource pack";
    return m_world ? "Bedrock world" : m_packs[0].kind == Pack::Skins && m_packs.size() == 1 ? "Bedrock skin pack" : "Bedrock addon";
}

int Addon::indexOf(const QString& entry) const { return m_index.value(entry, -1); }

QStringList Addon::groups() const
{
    QStringList out;
    for (const char* g : {"Mobs", "Blocks", "Items", "Armor", "Skins", "Interface", "Particles", "Paintings", "Sky and Weather", "Letters", "Others", "Pack Picture"})
        for (const Texture& t : m_textures)
            if (t.group == QLatin1String(g)) {
                out << t.group;
                break;
            }
    return out;
}

// ------------------------------------------------------------------ pictures

QImage Addon::decode(const QByteArray& bytes, const QString& name)
{
    if (bytes.isEmpty())
        return {};
    Model3d::Picture p;
    p.data = bytes;
    p.path = name;
    QImage img = name.endsWith(".tga", Qt::CaseInsensitive) ? targa(bytes) : QImage();
    if (img.isNull())
        img = ModelDoc::picture(p);
    if (!img.isNull())
        img = img.convertToFormat(img.hasAlphaChannel() ? QImage::Format_ARGB32 : QImage::Format_RGB32);
    img.setColorSpace(QColorSpace());
    img.setDotsPerMeterX(2835);
    img.setDotsPerMeterY(2835);
    return img;
}

QImage Addon::picture(const QString& entry) const { return decode(m_files->read(entry), entry); }

QByteArray Addon::encode(const QImage& image, const QString& name, const QByteArray& before, QString* error)
{
    const QImage soft = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    QImage out = soft.convertToFormat(QImage::Format_ARGB32);
    const QImage old = decode(before, name).convertToFormat(QImage::Format_ARGB32);
    if (old.size() == out.size()) {
        const QImage oldSoft = old.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        for (int y = 0; y < out.height(); ++y) {
            QRgb* o = reinterpret_cast<QRgb*>(out.scanLine(y));
            const QRgb *s = reinterpret_cast<const QRgb*>(soft.constScanLine(y)), *q = reinterpret_cast<const QRgb*>(oldSoft.constScanLine(y)),
                       *p = reinterpret_cast<const QRgb*>(old.constScanLine(y));
            for (int x = 0; x < out.width(); ++x)
                if (s[x] == q[x])
                    o[x] = p[x];
        }
    }
    bool clear = false;
    for (int y = 0; !clear && y < out.height(); ++y) {
        const QRgb* o = reinterpret_cast<const QRgb*>(out.constScanLine(y));
        for (int x = 0; !clear && x < out.width(); ++x)
            clear = qAlpha(o[x]) < 255;
    }
    const QString ending = name.section('.', -1).toLower();
    QByteArray bytes;
    if (ending == "tga") {
        if (out.width() > 65535 || out.height() > 65535)
            return {};
        const bool alpha = clear || (before.size() > 17 && uchar(before[16]) == 32);
        const int w = out.width(), h = out.height(), n = alpha ? 4 : 3;
        const char head[18] = {0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, char(w & 255), char(w >> 8), char(h & 255), char(h >> 8), char(n * 8), char(alpha ? 8 : 0)};
        bytes.reserve(18 + qsizetype(w) * h * n);
        bytes.append(head, 18);
        for (int y = h - 1; y >= 0; --y) {
            const QRgb* o = reinterpret_cast<const QRgb*>(out.constScanLine(y));
            for (int x = 0; x < w; ++x) {
                bytes.append(char(qBlue(o[x])));
                bytes.append(char(qGreen(o[x])));
                bytes.append(char(qRed(o[x])));
                if (alpha)
                    bytes.append(char(qAlpha(o[x])));
            }
        }
        return bytes;
    }
    const bool jpeg = ending.startsWith("jp");
    if (!clear || jpeg)
        out = out.convertToFormat(QImage::Format_RGB32);
    QBuffer b(&bytes);
    b.open(QIODevice::WriteOnly);
    QImageWriter w(&b, jpeg ? "jpg" : "png");
    if (jpeg)
        w.setQuality(95);
    if (!w.write(out)) {
        if (error)
            *error = w.errorString();
        return {};
    }
    return bytes;
}

QSize Addon::frame(const QString& entry, const QSize& size) const
{
    const int at = indexOf(entry);
    if (at < 0 || size.isEmpty())
        return size;
    const Pack& p = m_packs[m_textures[at].pack];
    if (p.java()) {
        const QByteArray meta = m_files->read(entry + ".mcmeta");
        if (meta.isEmpty())
            return size;
        const QJsonValue a = LooseJson::parse(meta).toObject().value("animation");
        if (!a.isObject())
            return size;
        const int side = std::min(size.width(), size.height());
        const QSize f(a.toObject().value("width").toInt(side), a.toObject().value("height").toInt(side));
        return f.width() > 0 && f.height() > 0 && f.width() <= size.width() && f.height() <= size.height() ? f : size;
    }
    if (size.height() <= size.width() || size.height() % size.width())
        return size;
    const QString id = entry.mid(p.root.size()).section('.', 0, -2);
    return source(m_textures[at].pack)->flipbooks().contains(id) ? QSize(size.width(), size.width()) : size;
}

// ------------------------------------------------------------------ writing

QString Addon::dataDir() const
{
    return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/Addons/" +
           QString::fromLatin1(hash(QFileInfo(m_files->path()).absoluteFilePath().toLower().toUtf8()).left(16));
}

bool Addon::write(QMap<QString, QByteArray> files, QString* error)
{
    // What it was before is kept once.
    const QString dir = dataDir() + "/originals";
    QDir().mkpath(dir);
    for (auto it = files.begin(); it != files.end(); ++it) {
        const QString base = dir + "/" + hash(it.key().toUtf8());
        if (QFileInfo::exists(base + ".txt"))
            continue;
        const QByteArray was = m_files->read(it.key());
        if (was == it.value())
            continue;
        QSaveFile data(base + ".bin"), note(base + ".txt");
        const QByteArray n = it.key().toUtf8();
        if (!data.open(QIODevice::WriteOnly) || data.write(was) != was.size() || !data.commit() || !note.open(QIODevice::WriteOnly) || note.write(n) != n.size() || !note.commit()) {
            if (error)
                *error = "The original could not be kept, so nothing was changed. The disk may be full.";
            return false;
        }
    }
    const bool raise = !m_raised && !m_files->isFolder() && !m_world && !java();
    if (raise)
        raiseVersions(files);
    if (!m_files->write(files, error))
        return false;
    m_raised = m_raised || raise;
    for (auto it = files.begin(); it != files.end(); ++it)
        if (it.key().endsWith(".json"))
            m_sources.clear();
    return true;
}

QByteArray Addon::original(const QString& entry) const
{
    QFile f(dataDir() + "/originals/" + hash(entry.toUtf8()) + ".bin");
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

QStringList Addon::changed() const
{
    QStringList out;
    const QDir dir(dataDir() + "/originals");
    for (const QString& n : dir.entryList({"*.txt"}, QDir::Files)) {
        QFile f(dir.filePath(n));
        if (!f.open(QIODevice::ReadOnly))
            continue;
        const QString entry = QString::fromUtf8(f.readAll());
        if (m_files->has(entry) && m_files->read(entry) != original(entry))
            out << entry;
    }
    out.sort();
    return out;
}

bool Addon::restore(const QStringList& entries, QString* error)
{
    QMap<QString, QByteArray> files;
    for (const QString& e : entries)
        if (const QByteArray was = original(e); !was.isEmpty())
            files.insert(e, was);
    return write(files, error);
}

namespace {
// "version": [1, 0, 3] or "1.0.3"; the new text with a last number that is one higher.
QByteArray higher(const QByteArray& text)
{
    static const QRegularExpression number("\\d+");
    const QString s = QString::fromUtf8(text);
    QRegularExpressionMatch last;
    int count = 0;
    for (auto it = number.globalMatch(s); it.hasNext() && count < 3; ++count)
        last = it.next();
    if (count < 3)
        return {};
    return (s.left(last.capturedStart()) + QString::number(last.captured().toLongLong() + 1) + s.mid(last.capturedEnd())).toUtf8();
}
} // namespace

void Addon::raiseVersions(QMap<QString, QByteArray>& files) const
{
    struct Manifest {
        QString entry;
        QByteArray text;
        QHash<QString, LooseJson::Span> at;
        QByteArray value(const QString& path) const
        {
            const auto it = at.constFind(path);
            return it == at.constEnd() ? QByteArray() : text.mid(it->from, it->to - it->from);
        }
    };
    QVector<Manifest> all;
    QHash<QByteArray, QByteArray> fresh; // id of the pack -> its version from now on
    for (const Pack& p : m_packs) {
        Manifest m;
        m.entry = p.root + "manifest.json";
        m.text = files.contains(m.entry) ? files.value(m.entry) : m_files->read(m.entry);
        if (m.text.isEmpty() || p.java())
            continue;
        m.at = LooseJson::spans(m.text);
        all << m;
        bool touched = false;
        for (auto it = files.begin(); it != files.end(); ++it)
            touched |= it.key().startsWith(p.root) && !it.key().mid(p.root.size()).contains('!');
        const QByteArray now = higher(m.value("header/version"));
        if (touched && !now.isEmpty())
            fresh.insert(m.value("header/uuid").toLower(), now);
    }
    // Packs that need this one ask for a certain version of it. A pack that is changed because of that goes up as well.
    for (bool more = true; more;) {
        more = false;
        for (const Manifest& m : std::as_const(all)) {
            const QByteArray id = m.value("header/uuid").toLower();
            if (fresh.contains(id))
                continue;
            for (int i = 0; m.at.contains(QString("dependencies/%1").arg(i)); ++i)
                if (const QByteArray need = m.value(QString("dependencies/%1/uuid").arg(i)).toLower(); !need.isEmpty() && fresh.contains(need)) {
                    if (const QByteArray now = higher(m.value("header/version")); !now.isEmpty() && !id.isEmpty()) {
                        fresh.insert(id, now);
                        more = true;
                    }
                    break;
                }
        }
    }
    for (Manifest& m : all) {
        std::vector<std::pair<LooseJson::Span, QByteArray>> edits;
        if (const auto it = fresh.constFind(m.value("header/uuid").toLower()); it != fresh.constEnd())
            edits.push_back({m.at.value("header/version"), *it});
        for (int i = 0; m.at.contains(QString("dependencies/%1").arg(i)); ++i) {
            const QString path = QString("dependencies/%1/").arg(i);
            const auto it = fresh.constFind(m.value(path + "uuid").toLower());
            if (it != fresh.constEnd() && m.at.contains(path + "version"))
                edits.push_back({m.at.value(path + "version"), *it});
        }
        if (edits.empty())
            continue;
        std::sort(edits.begin(), edits.end(), [](const auto& a, const auto& b) { return a.first.from > b.first.from; });
        for (const auto& [at, text] : edits)
            m.text.replace(at.from, at.to - at.from, text);
        files.insert(m.entry, m.text);
    }
}

QString Addon::version() const
{
    if (java() || m_skin)
        return {};
    int pack = 0;
    while (pack < m_packs.size() - 1 && m_packs[pack].kind != Pack::Resources)
        ++pack;
    const QByteArray t = m_files->read(m_packs[pack].root + "manifest.json");
    const LooseJson::Span s = LooseJson::spans(t).value("header/version");
    QString v = QString::fromUtf8(t.mid(s.from, s.to - s.from)).remove(QRegularExpression("[\\[\\]\"\\s]"));
    return v.replace(',', '.');
}

QByteArray Addon::changesAsPack(const QString& name) const
{
    QMap<QString, QByteArray> out;
    for (const QString& e : changed()) {
        const int at = indexOf(e);
        if (at < 0 || !m_packs[m_textures[at].pack].java())
            continue;
        const QString in = e.mid(m_packs[m_textures[at].pack].root.size());
        if (!in.startsWith("assets/"))
            continue;
        out.insert(in, m_files->read(e));
        if (const QByteArray meta = m_files->read(e + ".mcmeta"); !meta.isEmpty())
            out.insert(in + ".mcmeta", meta);
    }
    if (out.isEmpty())
        return {};
    // Textures alone work in every version of the game, so the pack says that it fits all of them.
    const QJsonObject pack{{"description", name}, {"pack_format", 34}, {"supported_formats", QJsonArray{4, 9999}}, {"min_format", 4}, {"max_format", 9999}};
    out.insert("pack.mcmeta", QJsonDocument(QJsonObject{{"pack", pack}}).toJson());
    return AddonFiles::makeZip(out);
}

// ------------------------------------------------------------------ the game

namespace MinecraftHome {

QString java()
{
    QString dir = qEnvironmentVariable("PEP_MINECRAFT_JAVA");
    if (dir.isEmpty())
#ifdef Q_OS_WIN
        dir = qEnvironmentVariable("APPDATA") + "/.minecraft";
#else
        dir = QDir::homePath() + "/.minecraft";
#endif
    return QFileInfo(dir).isDir() ? QDir::cleanPath(dir) : QString();
}

QString javaJar()
{
    const QString home = java();
    if (home.isEmpty())
        return {};
    QFileInfo best;
    for (const QFileInfo& v : QDir(home + "/versions").entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        const QFileInfo jar(v.filePath() + "/" + v.fileName() + ".jar");
        if (jar.isFile() && jar.size() > 1000000 && (!best.isFile() || jar.lastModified() > best.lastModified()))
            best = jar;
    }
    return best.isFile() ? best.absoluteFilePath() : QString();
}

QString bedrockData()
{
    QStringList dirs = {qEnvironmentVariable("PEP_MINECRAFT_BEDROCK")};
#ifdef Q_OS_WIN
    dirs << qEnvironmentVariable("APPDATA") + "/Minecraft Bedrock/users/shared/games/com.mojang"
         << qEnvironmentVariable("LOCALAPPDATA") + "/Packages/Microsoft.MinecraftUWP_8wekyb3d8bbwe/LocalState/games/com.mojang";
#endif
    for (const QString& d : std::as_const(dirs))
        if (!d.isEmpty() && QFileInfo(d).isDir())
            return QDir::cleanPath(d);
    return {};
}

QString bedrockVanilla()
{
    QStringList dirs = {qEnvironmentVariable("PEP_MINECRAFT_VANILLA")};
#ifdef Q_OS_WIN
    for (const QFileInfo& drive : QDir::drives())
        dirs << drive.absolutePath() + "XboxGames/Minecraft for Windows/Content/data/resource_packs";
#endif
    for (const QString& d : std::as_const(dirs))
        if (!d.isEmpty() && QFileInfo(d + "/vanilla").isDir())
            return QDir::cleanPath(d);
    return {};
}

} // namespace MinecraftHome
