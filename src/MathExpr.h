#pragma once

#include <QString>

// Simple arithmetic typed into number fields: "100+20", "50*2", "(3+4)/2". A leading * or / works on
// the current value ("*2" doubles it, "*50%" halves it). Units after the number (px, %, °) are ignored.
namespace MathExpr {

// Returns false when the text isn't a number or a sum. `current` is the field's value now.
bool evaluate(const QString& text, double current, double* result);

} // namespace MathExpr
