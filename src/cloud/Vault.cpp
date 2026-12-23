#include "cloud/Vault.h"

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincrypt.h>
#endif

namespace Vault {

#ifdef Q_OS_WIN
QByteArray lock(const QByteArray& plain)
{
    if (plain.isEmpty())
        return {};
    DATA_BLOB in{DWORD(plain.size()), reinterpret_cast<BYTE*>(const_cast<char*>(plain.constData()))};
    DATA_BLOB out{};
    if (!CryptProtectData(&in, L"PhotoEditorPlus", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out))
        return {};
    const QByteArray r(reinterpret_cast<const char*>(out.pbData), int(out.cbData));
    LocalFree(out.pbData);
    return r.toBase64();
}

QByteArray unlock(const QByteArray& locked)
{
    QByteArray raw = QByteArray::fromBase64(locked);
    if (raw.isEmpty())
        return {};
    DATA_BLOB in{DWORD(raw.size()), reinterpret_cast<BYTE*>(raw.data())};
    DATA_BLOB out{};
    if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out))
        return {};
    const QByteArray r(reinterpret_cast<const char*>(out.pbData), int(out.cbData));
    SecureZeroMemory(out.pbData, out.cbData);
    LocalFree(out.pbData);
    return r;
}
#else
QByteArray lock(const QByteArray& plain) { return plain.toBase64(); }
QByteArray unlock(const QByteArray& locked) { return QByteArray::fromBase64(locked); }
#endif

} // namespace Vault
