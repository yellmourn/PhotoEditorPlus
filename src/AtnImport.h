#pragma once

#include "Actions.h"

#include <QByteArray>
#include <QString>
#include <QVariantMap>

// Reads Photoshop action files (.atn). Steps we know become working steps (filters,
// adjustments, menu commands); the rest are kept, switched off, so the action still shows
// what it did.
namespace Atn {

bool read(const QByteArray& data, ActionSet* out, QString* why, int* unsupported = nullptr);

// One recorded command (its 4-letter code or long name, and its settings) as a step of ours. False when it is
// something we don't know.
bool mapEvent(const QString& event, const QVariantMap& settings, ActionStep& out);

} // namespace Atn
