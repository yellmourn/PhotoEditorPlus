#include "Licenses.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

namespace Licenses {

static QByteArray load(const QString& name)
{
    QFile f(":/licenses/" + name);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

const std::vector<Item>& items()
{
    static const std::vector<Item> all = [] {
        std::vector<Item> out;
        auto list = [](const QJsonValue& v) {
            QStringList l;
            for (const QJsonValue& s : v.toArray())
                l << s.toString();
            return l;
        };
        const QJsonArray groups = QJsonDocument::fromJson(load("licenses.json")).object()["groups"].toArray();
        for (const QJsonValue& g : groups)
            for (const QJsonValue& v : g.toObject()["items"].toArray()) {
                const QJsonObject o = v.toObject();
                out.push_back({g.toObject()["title"].toString(), o["name"].toString(), o["what"].toString(), o["license"].toString(),
                               o["url"].toString(), list(o["text"]), list(o["folders"]), list(o["models"]), list(o["packs"])});
            }
        return out;
    }();
    return all;
}

QString text(const Item& item)
{
    QStringList parts;
    for (const QString& name : item.texts) {
        QString t = QString::fromUtf8(load(name));
        while (t.startsWith('\n')) // (spaces stay: titles are centered with them)
            t.remove(0, 1);
        parts << t;
    }
    return parts.join("\n\n\n" + QString(72, '=') + "\n\n\n");
}

} // namespace Licenses
