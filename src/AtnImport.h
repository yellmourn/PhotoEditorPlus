#pragma once

#include "Actions.h"

#include <QByteArray>
#include <QString>

// Reads Photoshop action files (.atn). Steps we know become working steps (filters,
// adjustments, menu commands); the rest are kept, switched off, so the action still shows
// what it did.
namespace Atn {

bool read(const QByteArray& data, ActionSet* out, QString* why, int* unsupported = nullptr);

} // namespace Atn
