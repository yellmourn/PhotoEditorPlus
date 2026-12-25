// Reads what can be read of ZBrush's files, which Maxon doesn't describe: tools and projects (.ztl, .zpr) and GoZ files,
// which ZBrush makes to hand models to other programs. The layout of .ztl files was worked out by the zlender project
// (docs/format there); this is a reader of our own that follows those notes.
//
// A .ztl file holds lists of equal-sized items, packed in blocks. Nothing says what a list is for, only the size of its
// items does: 12 bytes = points, 16 = faces (four points, the last one -1 for triangles), 32 = texture places of a face.
// The points and faces of a part follow each other. For models with subdivision levels only the faces of the lowest level
// are there, whose points are the first ones of every higher level.
#include "ModelImport.h"

#include <QFile>
#include <QSet>
#include <QtEndian>

#include <cstring>

namespace {

struct List {
    qint64 at = 0;
    quint32 item = 0, count = 0;
};

class Reader {
public:
    Reader(const QByteArray& data, Model3d& model) : m_data(data), m_model(model) {}

    void goz()
    {
        qint64 at = 32;
        QVector<QVector3D> points;
        QByteArray faces, places;
        QString name;
        auto done = [&] {
            add(points, faces, places, name);
            points.clear();
            faces.clear();
            places.clear();
        };
        while (at + 16 <= m_data.size()) {
            const quint32 kind = u32(at), length = u32(at + 4), count = u32(at + 8);
            if (kind == 0 || length < 16 || length > quint64(m_data.size() - at))
                break;
            const QByteArray body = m_data.mid(at + 16, length - 16);
            at += length;
            if (kind == 1) {
                if (!points.isEmpty())
                    done();
                name = QString::fromUtf8(body.constData()).section('\\', -1).section('/', -1).section('.', 0, 0); // (up to its first zero)
            } else if (kind == 10001 && quint64(count) * 12 <= quint64(body.size())) {
                points.resize(count);
                std::memcpy(static_cast<void*>(points.data()), body.constData(), size_t(count) * 12);
            } else if (kind == 20001) {
                faces = body.left(qint64(count) * 16);
            } else if (kind == 25001) {
                places = body.left(qint64(count) * 32);
            }
        }
        done();
    }

    void tool()
    {
        find();
        QVector<int> faceLists;
        for (int i = 0; i < m_lists.size(); ++i)
            if (m_lists[i].item == 16)
                faceLists << i;
        QSet<QByteArray> seen;
        bool lower = false;
        int before = -1;
        for (qsizetype k = 0; k < faceLists.size(); ++k) {
            const int f = faceLists[k];
            const QByteArray faces = unpack(m_lists[f]);
            qint64 top = -1;
            bool good = !faces.isEmpty();
            for (qint64 i = 0; good && i + 16 <= faces.size(); i += 16)
                for (int j = 0; j < 4; ++j) {
                    const quint32 v = qFromLittleEndian<quint32>(faces.constData() + i + j * 4);
                    if (v == 0xffffffffu && j == 3)
                        continue;
                    good = good && v < 200'000'000;
                    top = std::max<qint64>(top, v);
                }
            if (!good)
                continue; // (something else with items of the same size)
            // Of the lists of points since the faces before: the smallest that is big enough, and of those the first (later
            // ones are layers and morph targets).
            int best = -1;
            for (int i = before + 1; i < f; ++i)
                if (m_lists[i].item == 12 && m_lists[i].count > top && (best < 0 || m_lists[i].count < m_lists[best].count))
                    best = i;
            before = f;
            if (best < 0)
                continue;
            const QByteArray raw = unpack(m_lists[best]);
            if (raw.size() < (top + 1) * 12)
                continue;
            lower = lower || m_lists[best].count > top + 1;
            QVector<QVector3D> points(top + 1);
            for (qint64 i = 0; i <= top; ++i) {
                const char* p = raw.constData() + i * 12;
                points[i] = QVector3D(qFromLittleEndian<float>(p), -qFromLittleEndian<float>(p + 4), -qFromLittleEndian<float>(p + 8));
            }
            // The same part is often in the file several times (its undo history).
            QByteArray key = QByteArray::number(top) + ' ' + QByteArray::number(m_lists[f].count) + ' ' + raw.left(12) + raw.mid(top * 12, 12);
            if (seen.contains(key))
                continue;
            seen.insert(key);
            const int stop = k + 1 < faceLists.size() ? faceLists[k + 1] : int(m_lists.size());
            QByteArray places;
            for (int i = f + 1; i < stop && places.isEmpty(); ++i)
                if (m_lists[i].item == 32 && m_lists[i].count == m_lists[f].count)
                    places = unpack(m_lists[i]);
            add(points, faces, places, QString());
        }
        if (lower)
            m_model.notes << QStringLiteral("ZBrush files only describe the lowest subdivision level in a way that can be read here. For the full detail, "
                                            "export the tool as OBJ or FBX from ZBrush.");
    }

private:
    const QByteArray& m_data;
    Model3d& m_model;
    QVector<List> m_lists;

    quint32 u32(qint64 at) const { return at >= 0 && at + 4 <= m_data.size() ? qFromLittleEndian<quint32>(m_data.constData() + at) : 0; }

    // Lists start with their item size and count, which is there twice; the packed data after it says its size again.
    void find()
    {
        const QByteArray mark = QByteArray::fromHex("00040000");
        for (qint64 at = m_data.indexOf(mark); at >= 0; at = m_data.indexOf(mark, at + 1)) {
            const quint32 item = u32(at + 4), count = u32(at + 9);
            if (item < 4 || item > 64 || !count || count != u32(at + 13))
                continue;
            // The record with the data begins within the next few bytes.
            const quint64 size = quint64(item) * count;
            for (qint64 p = at + 17; p < at + 49; ++p)
                if (u32(p) == size && (u32(p + 4) & 0xffff) == item && u32(p + 8) == 1 && u32(p + 12) > 0 && u32(p + 12) <= 0x20000) {
                    m_lists.append({p, item, count});
                    break;
                }
        }
    }

    QByteArray unpack(const List& l) const
    {
        const quint64 size = quint64(l.item) * l.count;
        const quint32 block = u32(l.at + 12), blocks = u32(l.at + 16);
        if (size > 2'000'000'000 || blocks > 100'000 || blocks < 1)
            return {};
        qint64 at = l.at + 20 + qint64(blocks) * 4 + 4;
        QByteArray all;
        all.reserve(qsizetype(std::min<quint64>(size, quint64(m_data.size()) * 128)));
        for (quint32 b = 0; b < blocks && quint64(all.size()) < size; ++b) {
            const quint32 packed = u32(l.at + 20 + qint64(b) * 4);
            if (packed > quint64(m_data.size() - at))
                return {};
            const qsizetype want = qsizetype(std::min<quint64>(block, size - all.size()));
            const QByteArray one = unpackBlock(m_data.constData() + at, packed, want, l.item);
            if (one.size() != want)
                return {};
            all += one;
            at += packed;
        }
        return quint64(all.size()) == size ? all : QByteArray();
    }

    static QByteArray unpackBlock(const char* from, quint32 packed, qsizetype want, quint32 item)
    {
        if (packed == want + 1 || packed == want + 5)
            return QByteArray(from + 1, want); // not packed
        QByteArray rows;
        rows.reserve(want);
        const char* const end = from + packed;
        while (rows.size() < want && from < end) {
            const int b = static_cast<unsigned char>(*from++);
            if (b >= 0x80) {
                const qsizetype n = std::min<qsizetype>({256 - b, end - from, want - rows.size()});
                rows.append(from, n);
                from += n;
            } else if (from < end) {
                rows.append(std::min<qsizetype>(b, want - rows.size()), *from++);
            }
        }
        if (rows.size() != want || want % item)
            return {};
        // First byte of every item, then the second of every item...
        QByteArray out(want, Qt::Uninitialized);
        const qsizetype count = want / item;
        char* o = out.data();
        for (quint32 k = 0; k < item; ++k)
            for (qsizetype i = 0; i < count; ++i)
                o[i * item + k] = rows[k * count + i];
        return out;
    }

    void add(const QVector<QVector3D>& points, const QByteArray& faces, const QByteArray& places, const QString& name)
    {
        if (points.isEmpty() || faces.size() < 16)
            return;
        PolyMesh m;
        m.points = points;
        m.starts << 0;
        const qint64 count = faces.size() / 16;
        const bool uv = places.size() == count * 32;
        for (qint64 f = 0; f < count; ++f) {
            for (int j = 0; j < 4; ++j) {
                const quint32 v = qFromLittleEndian<quint32>(faces.constData() + f * 16 + j * 4);
                if (v >= quint32(points.size()))
                    continue;
                m.corners << int(v);
                if (uv) {
                    const char* p = places.constData() + f * 32 + j * 8;
                    m.uvs << QVector2D(qFromLittleEndian<float>(p), qFromLittleEndian<float>(p + 4));
                }
            }
            m.starts << int(m.corners.size());
        }
        const int part = int(m_model.parts.size());
        m_model.parts << (name.isEmpty() ? QStringLiteral("Subtool %1").arg(part + 1) : name);
        // Every subtool is painted on a texture of its own, as in ZBrush.
        Model3d::Material material;
        material.name = m_model.parts.last();
        m_model.materials.append(material);
        m.materials.fill(part, count);
        m.addTo(m_model, QMatrix4x4(), part);
    }
};

} // namespace

bool ModelImport::readZBrush(const QString& path, Model3d& model, QString* error)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (error)
            *error = QStringLiteral("The file could not be opened: %1.").arg(f.errorString());
        return false;
    }
    const QByteArray data = f.readAll();
    if (data.startsWith("GoZb"))
        Reader(data, model).goz();
    else if (data.startsWith("ZBrush File."))
        Reader(data, model).tool();
    else {
        if (error)
            *error = QStringLiteral("This isn't a ZBrush model.");
        return false;
    }
    if (model.triangles.isEmpty() && error)
        *error = QStringLiteral("No surfaces that can be read were found in this ZBrush file. In ZBrush, export the tool as OBJ or FBX (Tool > Export) "
                                "and open that file.");
    return !model.triangles.isEmpty();
}
