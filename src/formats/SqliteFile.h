#pragma once

#include <QByteArray>
#include <QHash>
#include <QString>
#include <QStringList>
#include <QVariant>

#include <functional>

// Reads tables out of an SQLite database that is held in memory (Clip Studio Paint keeps its layer list in one).
// Only plain tables, nothing is ever written.
class SqliteFile
{
public:
    explicit SqliteFile(const QByteArray& data);
    bool isValid() const { return m_page > 0; }
    bool has(const QString& table) const { return m_tables.contains(table.toLower()); }

    // Values are null, qint64, double, QString or QByteArray, by column name.
    using Row = QHash<QString, QVariant>;
    QList<Row> rows(const QString& table) const;

private:
    struct Table {
        quint32 root = 0;
        QStringList columns;
        int idColumn = -1; // the "INTEGER PRIMARY KEY" column: its value is the row's number
    };
    using Visit = std::function<void(qint64 id, const QList<QVariant>& values)>;
    const uchar* page(quint32 number) const;
    void walk(quint32 number, int depth, const Visit& visit) const;
    QList<QVariant> record(const QByteArray& payload) const;
    static Table parse(const QString& sql);

    QByteArray m_data;
    int m_page = 0, m_usable = 0;
    mutable int m_visited = 0;
    QHash<QString, Table> m_tables;
};
