#pragma once

#include "InkLibraries.h"

class QWidget;

// The Color Libraries window: pick an ink from a library by looking or by typing its number.
// Used by spot channels and the Color Picker.
namespace InkLibraryDialog {
bool pick(QWidget* parent, const QColor& current, InkLibraries::Ink& chosen);
}
