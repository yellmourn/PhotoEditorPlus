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
} // namespace ToolLayout
