#include "ToolLayout.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>
#include <QSettings>

#include <algorithm>

namespace {
const char* const kKey = "toolbar/layout";

std::vector<ToolGroup>& current()
{
    static std::vector<ToolGroup> groups = [] {
        const QJsonObject o = QJsonDocument::fromJson(QSettings().value(kKey).toByteArray()).object();
        return o.isEmpty() ? defaultToolGroups() : ToolLayout::fromJson(o);
    }();
    return groups;
}

void forgetChosen(size_t groups)
{
    QSettings s;
    for (size_t g = 0; g < groups; ++g)
        s.remove(QString("tools/group%1").arg(g)); // (numbers of tools in the old groups)
}
} // namespace

const std::vector<ToolGroup>& toolGroups()
{
    return current();
}

namespace ToolLayout {

QJsonObject toJson(const std::vector<ToolGroup>& groups)
{
    QJsonArray list, extra;
    for (const ToolGroup& g : groups) {
        QJsonArray names;
        for (const ToolVariant& v : g.items)
            names << v.name;
        if (g.extra)
            extra = names;
        else
            list << QJsonObject{{"line", g.separatorBefore}, {"tools", names}};
    }
    return {{"format", "PhotoEditorPlus toolbar 1"}, {"groups", list}, {"extra", extra}};
}

std::vector<ToolGroup> fromJson(const QJsonObject& o)
{
    QHash<QString, ToolVariant> all;
    for (const ToolGroup& g : defaultToolGroups())
        for (const ToolVariant& v : g.items)
            all.insert(v.name, v);
    QSet<QString> used;
    auto read = [&](const QJsonArray& names) {
        ToolGroup g{{}, false};
        for (const QJsonValue& n : names)
            if (const QString s = n.toString(); all.contains(s) && !used.contains(s)) {
                used.insert(s);
                g.items.push_back(all.value(s));
            }
        return g;
    };
    std::vector<ToolGroup> out;
    for (const QJsonValue& v : o["groups"].toArray()) {
        ToolGroup g = read(v.toObject()["tools"].toArray());
        g.separatorBefore = v.toObject()["line"].toBool();
        if (!g.items.empty())
            out.push_back(g);
    }
    ToolGroup extra = read(o["extra"].toArray());
    extra.extra = true;
    // Tools the layout doesn't know.
    for (const ToolGroup& g : defaultToolGroups())
        for (const ToolVariant& v : g.items) {
            if (used.contains(v.name))
                continue;
            used.insert(v.name);
            auto home = std::find_if(out.begin(), out.end(), [&](const ToolGroup& mine) {
                return std::any_of(mine.items.begin(), mine.items.end(), [&](const ToolVariant& m) {
                    return std::any_of(g.items.begin(), g.items.end(), [&](const ToolVariant& d) { return d.name == m.name; });
                });
            });
            if (home != out.end())
                home->items.push_back(v);
            else
                out.push_back({{v}, false});
        }
    if (out.empty())
        return defaultToolGroups();
    if (!extra.items.empty())
        out.push_back(extra);
    return out;
}

void set(const std::vector<ToolGroup>& groups)
{
    forgetChosen(std::max(groups.size(), current().size()));
    current() = fromJson(toJson(groups));
    QSettings().setValue(kKey, QJsonDocument(toJson(current())).toJson(QJsonDocument::Compact));
}

void reset()
{
    forgetChosen(std::max(defaultToolGroups().size(), current().size()));
    current() = defaultToolGroups();
    QSettings().remove(kKey);
}

} // namespace ToolLayout
