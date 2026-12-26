#include "ToolLayout.h"

#include "UiStyle.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>
#include <QSettings>

#include <algorithm>

namespace {
int g_style = 0, g_persona = 0;
std::vector<ToolVariant> g_pluginTools;

// The standard groups with the plug-ins' tools.
std::vector<ToolGroup> allGroups()
{
    std::vector<ToolGroup> groups = defaultToolGroups();
    if (g_pluginTools.empty())
        return groups;
    const auto hand = std::find_if(groups.begin(), groups.end(), [](const ToolGroup& g) { return g.items.front().id == ToolId::Hand; });
    groups.insert(hand, ToolGroup{g_pluginTools, false});
    return groups;
}

QString layoutKey()
{
    return g_style == 0 ? QString("toolbar/layout") : QString("toolbar/layout-style%1-%2").arg(g_style).arg(g_persona);
}

// The tool groups of a workspace style: one for each tool cell, the rest behind the "more" button.
std::vector<ToolGroup> styleGroups()
{
    const UiStyle::ToolCells& c = UiStyle::toolCells(g_style, g_persona);
    if (c.cells.isEmpty())
        return allGroups();
    QHash<QString, ToolVariant> all;
    QStringList order;
    for (const ToolGroup& g : allGroups())
        for (const ToolVariant& v : g.items) {
            all.insert(v.name, v);
            order << v.name;
        }
    std::vector<ToolGroup> out;
    for (const QString& cell : c.cells) {
        if (cell.isEmpty() || cell == "-" || cell.startsWith("cmd:"))
            continue;
        ToolGroup g{{}, false};
        for (const QString& name : cell.split('|'))
            if (all.contains(name))
                g.items.push_back(all.take(name));
        if (!g.items.empty())
            out.push_back(g);
    }
    ToolGroup rest{{}, false, true};
    for (const QString& name : order)
        if (all.contains(name))
            rest.items.push_back(all.value(name));
    if (!rest.items.empty())
        out.push_back(rest);
    return out;
}

std::vector<ToolGroup> load()
{
    const QJsonObject o = QJsonDocument::fromJson(QSettings().value(layoutKey()).toByteArray()).object();
    return o.isEmpty() ? styleGroups() : ToolLayout::fromJson(o);
}

std::vector<ToolGroup>& current()
{
    static std::vector<ToolGroup> groups = load();
    return groups;
}

void forgetChosen(size_t groups)
{
    QSettings s;
    for (size_t g = 0; g < groups; ++g)
        s.remove(ToolLayout::settingsPrefix() + QString("group%1").arg(g)); // (numbers of tools in the old groups)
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
    for (const ToolGroup& g : allGroups())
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
    for (const ToolGroup& g : allGroups())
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
        return allGroups();
    if (!extra.items.empty())
        out.push_back(extra);
    return out;
}

void set(const std::vector<ToolGroup>& groups)
{
    forgetChosen(std::max(groups.size(), current().size()));
    current() = fromJson(toJson(groups));
    QSettings().setValue(layoutKey(), QJsonDocument(toJson(current())).toJson(QJsonDocument::Compact));
}

void reset()
{
    forgetChosen(std::max(standard().size(), current().size()));
    current() = standard();
    QSettings().remove(layoutKey());
}

void setPluginTools(const std::vector<ToolVariant>& tools)
{
    auto same = [](const ToolVariant& a, const ToolVariant& b) { return a.name == b.name && a.variant == b.variant; };
    if (std::equal(tools.begin(), tools.end(), g_pluginTools.begin(), g_pluginTools.end(), same))
        return;
    g_pluginTools = tools;
    current() = load();
}

void use(int style, int persona)
{
    g_style = style;
    g_persona = persona;
    current() = load();
}

QString settingsPrefix()
{
    return g_style == 0 ? QString("tools/") : QString("tools/style%1-%2/").arg(g_style).arg(g_persona);
}

bool isOwn() { return QSettings().contains(layoutKey()); }

const std::vector<ToolGroup>& standard()
{
    static std::vector<ToolGroup> groups;
    groups = styleGroups();
    return groups;
}

} // namespace ToolLayout
