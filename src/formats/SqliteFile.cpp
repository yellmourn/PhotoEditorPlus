#include "SqliteFile.h"

#include <QRegularExpression>
#include <QtEndian>

#include <algorithm>
#include <cstring>

namespace {

quint32 be16(const uchar* p) { return qFromBigEndian<quint16>(p); }
quint32 be32(const uchar* p) { return qFromBigEndian<quint32>(p); }

// SQLite's numbers of 1 to 9 bytes. False = runs over the end.
bool varint(const uchar*& p, const uchar* end, qint64* out)
{
    quint64 v = 0;
    for (int i = 0; i < 9; ++i) {
        if (p >= end)
            return false;
        const uchar b = *p++;
        if (i == 8) {
            v = v << 8 | b;
            break;
        }
        v = v << 7 | (b & 127);
        if (!(b & 128))
            break;
    }
    *out = qint64(v);
    return true;
}

} // namespace

SqliteFile::SqliteFile(const QByteArray& data)
    : m_data(data)
{
    if (data.size() < 512 || !data.startsWith(QByteArray("SQLite format 3\0", 16)))
        return;
    const uchar* h = reinterpret_cast<const uchar*>(data.constData());
    int size = int(be16(h + 16));
    if (size == 1)
        size = 65536;
    if (size < 512 || (size & (size - 1)) || h[20] > size - 480)
        return;
    m_page = size;
    m_usable = size - h[20];
    const quint32 encoding = be32(h + 56);
    if (encoding > 1) { // (UTF-16 databases don't occur in the files we read)
        m_page = 0;
        return;
    }
    walk(1, 0, [this](qint64, const QList<QVariant>& v) {
        if (v.size() < 5 || v[0].toString() != "table")
            return;
        Table t = parse(v[4].toString());
        t.root = quint32(v[3].toLongLong());
        m_tables.insert(v[1].toString().toLower(), t);
    });
}

const uchar* SqliteFile::page(quint32 number) const
{
    if (number == 0 || qint64(number) * m_page > m_data.size())
        return nullptr;
    return reinterpret_cast<const uchar*>(m_data.constData()) + qint64(number - 1) * m_page;
}

void SqliteFile::walk(quint32 number, int depth, const Visit& visit) const
{
    if (depth == 0)
        m_visited = 0;
    const uchar* p = page(number);
    // (a damaged file could lead in circles)
    if (!p || depth > 30 || ++m_visited > m_data.size() / m_page + 16)
        return;
    const uchar *end = p + m_usable, *h = p + (number == 1 ? 100 : 0);
    const int kind = h[0], cells = int(be16(h + 3));
    if (kind != 5 && kind != 13)
        return;
    const uchar* index = h + (kind == 5 ? 12 : 8);
    if (index + cells * 2 > end)
        return;
    for (int i = 0; i < cells; ++i) {
        const uchar* c = p + be16(index + i * 2);
        if (c + 4 > end)
            continue;
        if (kind == 5) {
            walk(be32(c), depth + 1, visit);
            continue;
        }
        qint64 size = 0, id = 0;
        if (!varint(c, end, &size) || !varint(c, end, &id) || size < 0 || size > m_data.size())
            continue;
        // A long record goes on in other pages.
        qint64 here = size;
        const qint64 most = m_usable - 35;
        if (size > most) {
            const qint64 least = (m_usable - 12) * 32 / 255 - 23;
            const qint64 k = least + (size - least) % (m_usable - 4);
            here = k <= most ? k : least;
        }
        if (c + here > end)
            continue;
        QByteArray all(reinterpret_cast<const char*>(c), qsizetype(here));
        if (here < size) {
            if (c + here + 4 > end)
                continue;
            quint32 next = be32(c + here);
            while (next && all.size() < size) {
                const uchar* o = page(next);
                if (!o)
                    break;
                all.append(reinterpret_cast<const char*>(o + 4), qsizetype(std::min<qint64>(size - all.size(), m_usable - 4)));
                next = be32(o);
            }
            if (all.size() < size)
                continue;
        }
        visit(id, record(all));
    }
    if (kind == 5)
        walk(be32(h + 8), depth + 1, visit);
}

QList<QVariant> SqliteFile::record(const QByteArray& payload) const
{
    QList<QVariant> out;
    const uchar *p = reinterpret_cast<const uchar*>(payload.constData()), *end = p + payload.size(), *h = p;
    qint64 head = 0;
    if (!varint(h, end, &head) || head < 0 || head > payload.size())
        return out;
    const uchar *headEnd = p + head, *d = headEnd;
    while (h < headEnd) {
        qint64 type = 0;
        if (!varint(h, headEnd, &type) || type < 0)
            break;
        static const int sizes[] = {0, 1, 2, 3, 4, 6, 8, 8, 0, 0, 0, 0};
        const qint64 n = type < 12 ? sizes[type] : (type - 12) / 2;
        if (n > end - d)
            break;
        if (type == 0 || type == 10 || type == 11) {
            out << QVariant();
        } else if (type <= 6) {
            quint64 v = d[0] & 128 ? ~quint64(0) : 0;
            for (int i = 0; i < n; ++i)
                v = v << 8 | d[i];
            out << QVariant(qint64(v));
        } else if (type == 7) {
            const quint64 bits = qFromBigEndian<quint64>(d);
            double v;
            std::memcpy(&v, &bits, 8);
            out << QVariant(v);
        } else if (type <= 9) {
            out << QVariant(qint64(type - 8));
        } else if (type & 1) {
            out << QVariant(QString::fromUtf8(reinterpret_cast<const char*>(d), qsizetype(n)));
        } else {
            out << QVariant(QByteArray(reinterpret_cast<const char*>(d), qsizetype(n)));
        }
        d += n;
    }
    return out;
}

// The column names out of "CREATE TABLE Layer(_PW_ID INTEGER PRIMARY KEY AUTOINCREMENT, MainId INTEGER DEFAULT NULL, ...)".
SqliteFile::Table SqliteFile::parse(const QString& sql)
{
    Table t;
    const qsizetype open = sql.indexOf('(');
    if (open < 0)
        return t;
    QString part;
    int depth = 0;
    QChar quote;
    auto done = [&] {
        const QString s = part.trimmed();
        part.clear();
        if (s.isEmpty())
            return;
        QString name;
        if (QString("\"'`[").contains(s[0])) {
            const qsizetype e = s.indexOf(s[0] == '[' ? QChar(']') : s[0], 1);
            name = s.mid(1, e - 1);
        } else {
            name = s.section(QRegularExpression("\\s"), 0, 0);
            static const QStringList rules = {"constraint", "primary", "unique", "check", "foreign"};
            if (rules.contains(name.toLower()))
                return;
        }
        if (s.contains(QRegularExpression("\\bINTEGER\\s+PRIMARY\\s+KEY", QRegularExpression::CaseInsensitiveOption)))
            t.idColumn = int(t.columns.size());
        t.columns << name;
    };
    for (qsizetype i = open + 1; i < sql.size(); ++i) {
        const QChar c = sql[i];
        if (!quote.isNull()) {
            if (c == quote)
                quote = QChar();
        } else if (c == '\'' || c == '"' || c == '`') {
            quote = c;
        } else if (c == '(') {
            ++depth;
        } else if (c == ')') {
            if (depth-- == 0)
                break;
        } else if (c == ',' && depth == 0) {
            done();
            continue;
        }
        part += c;
    }
    done();
    return t;
}

QList<SqliteFile::Row> SqliteFile::rows(const QString& table) const
{
    QList<Row> out;
    const auto it = m_tables.constFind(table.toLower());
    if (it == m_tables.constEnd())
        return out;
    const Table& t = it.value();
    walk(t.root, 0, [&](qint64 id, const QList<QVariant>& values) {
        Row r;
        for (int i = 0; i < t.columns.size(); ++i)
            r.insert(t.columns[i], i == t.idColumn ? QVariant(id) : i < values.size() ? values[i] : QVariant());
        out << r;
    });
    return out;
}
