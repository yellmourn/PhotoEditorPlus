#pragma once

#include "Tools.h"

#include <QJsonObject>
#include <QString>
#include <vector>

struct ToolSettings;

// Tool presets: a named snapshot of a tool's options (brush size and dynamics, selection
// settings, type style...). Kept in the app settings; shown in the options bar picker and the
// Tool Presets panel.
namespace ToolPresets {

struct Preset {
    QString name;
    ToolId tool;
    QJsonObject data;
};

std::vector<Preset> all();
std::vector<Preset> forTool(ToolId tool);
// Saves the tool's current options under `name` (replaces a preset with the same name and tool).
void save(const QString& name, ToolId tool, ToolSettings& settings);
void remove(const QString& name, ToolId tool);
void rename(const QString& name, ToolId tool, const QString& newName);
void apply(const Preset& preset, ToolSettings& settings);
// Options of a tool as JSON (also used by actions that record tool settings).
QJsonObject capture(ToolId tool, ToolSettings& settings);

} // namespace ToolPresets
