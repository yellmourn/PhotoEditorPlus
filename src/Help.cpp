#include "Help.h"

#include <QFile>
#include <QStringList>

namespace Help {

const QList<Topic>& topics()
{
    static const QList<Topic> all = [] {
        QList<Topic> out;
        QFile f(":/help/help.txt");
        if (!f.open(QIODevice::ReadOnly))
            return out;
        QString section;
        const QStringList lines = QString::fromUtf8(f.readAll()).remove('\r').split('\n');
        for (const QString& line : lines) {
            if (line.startsWith("## ")) {
                const QStringList parts = line.mid(3).split('|');
                out << Topic{parts.value(0).trimmed(), section, parts.value(1).trimmed(), parts.value(2).trimmed(), {}};
            } else if (line.startsWith("# ")) {
                section = line.mid(2).trimmed();
            } else if (!out.isEmpty()) {
                out.last().body += line + '\n';
            }
        }
        return out;
    }();
    return all;
}

const Topic* find(const QString& id)
{
    for (const Topic& t : topics())
        if (t.id == id)
            return &t;
    return nullptr;
}

} // namespace Help
