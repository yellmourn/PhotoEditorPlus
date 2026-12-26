#pragma once

#include "Tools.h"

#include <QJsonObject>

// Edit > Customize Toolbar: which tools share a slot, their order, and the ones put away under the ⋯ button.
namespace ToolLayout {
QJsonObject toJson(const std::vector<ToolGroup>& groups);
// Unknown tools are skipped; tools the layout doesn't mention (new in a later version) join their usual neighbours.
std::vector<ToolGroup> fromJson(const QJsonObject& o);
void set(const std::vector<ToolGroup>& groups); // from now on, remembered; ToolBox::reloadGroups() shows it
void reset();
// Each workspace style (and each Affinity persona) has its own tool bar. ToolBox::reloadGroups() shows it.
void use(int style, int persona = 0);
// The tools of Python plug-ins: a slot of their own before the Hand (in the styles with fixed cells: under the ⋯ button).
// ToolBox::reloadGroups() shows them. Not in defaultToolGroups(): that is what comes with the program.
void setPluginTools(const std::vector<ToolVariant>& tools);
QString settingsPrefix();                  // "tools/" or "tools/style2/"
bool isOwn();                              // changed by the person: the style's cells don't apply
const std::vector<ToolGroup>& standard();  // what "Restore Defaults" goes back to
} // namespace ToolLayout
