#pragma once

#include <QStringList>

class QWidget;

// File > Import > Presets from Photoshop: brushes, patterns, styles, gradients, shapes, swatches and actions, taken
// from a Photoshop installed on this PC and/or from preset files. `files` start on the list; `only` = the kind that
// is ticked at first (0 = everything). Returns true when something was read.
namespace ImportPresetsDialog {
bool run(QWidget* parent, const QStringList& files = {}, int only = 0);
// Reads and adds the files right away, with a progress window and a message at the end.
bool importFiles(QWidget* parent, const QStringList& files);
} // namespace ImportPresetsDialog
