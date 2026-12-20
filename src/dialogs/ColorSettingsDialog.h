#pragma once

#include <QByteArray>
#include <QString>

class QWidget;

// Edit > Color Settings, Assign Profile, Convert to Profile and the questions asked when an
// opened file's profile doesn't match the working space.
namespace ColorDialogs {

// Returns true when the settings were changed.
bool colorSettings(QWidget* parent);

// Assign Profile: `chosen` is the new profile (empty = sRGB). `dontManage` is set for
// "Don't Color Manage This Document".
bool assignProfile(QWidget* parent, const QByteArray& current, QByteArray& chosen, bool* dontManage);

struct Conversion {
    QByteArray destination; // RGB or CMYK profile (empty = sRGB)
    bool toCmyk = false;    // destination is a CMYK profile: the document becomes CMYK
    int intent = 1;
    bool blackPoint = true;
    bool flatten = false;
};
bool convertProfile(QWidget* parent, const QByteArray& current, Conversion& c);

// When a file's profile differs from the working RGB: 0 use the embedded profile, 1 convert to the
// working space, 2 discard the profile (don't colour manage).
int mismatch(QWidget* parent, const QString& fileName, const QByteArray& embedded);
// When a file has no profile: 0 leave it (sRGB), 1 assign the working RGB, 2 convert from sRGB to the working RGB.
int missing(QWidget* parent, const QString& fileName);

} // namespace ColorDialogs
