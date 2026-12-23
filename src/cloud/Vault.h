// Keeps sign-in keys unreadable to other Windows accounts (DPAPI). Elsewhere (developer builds) it only encodes them.
#pragma once

#include <QByteArray>

namespace Vault {
QByteArray lock(const QByteArray& plain);
QByteArray unlock(const QByteArray& locked);
} // namespace Vault
