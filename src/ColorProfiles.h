#pragma once

// Colour profiles (ICC) and colour conversions, built on Little CMS 2 (third_party/lcms2).
//
// A profile is passed around as its ICC bytes. An empty QByteArray always means sRGB (the
// app's default RGB space). Profiles listed for Color Settings / Assign / Convert come from
// built-in profiles, the Windows colour folder and the user's own Profiles folder
// (Edit > Color Settings > Load Profiles…). When Photoshop is on the PC, the profiles it installed are
// listed too (key "profile:<name>"); a copy is kept in the user's folder so they stay when it goes.
// Adobe's profile files may not be put in this repository or the installer.

#include <QByteArray>
#include <QImage>
#include <QList>
#include <QString>
#include <QStringList>

#include <array>
#include <memory>
#include <vector>

namespace ColorProfiles {

enum class Space { Invalid, Rgb, Cmyk, Gray, Lab, Other };

struct Entry {
    QString key;   // "builtin:srgb" or the profile file's path
    QString name;  // description shown in lists
    Space space = Space::Invalid;
    bool builtin = false;
    bool user = false; // imported by the user
    int rank = 1000;   // place among the usual profiles (0 first); 1000 and up = everything else
};

// Rendering intents (same numbers as ICC / Little CMS).
enum Intent { Perceptual = 0, RelativeColorimetric = 1, Saturation = 2, AbsoluteColorimetric = 3 };
QStringList intentNames();

QList<Entry> list(Space space);           // every known profile of that colour space
void rescan();                            // re-read the profile folders
QByteArray data(const QString& key);      // ICC bytes for a key (empty for sRGB)
QString keyFor(const QByteArray& icc);    // key of a listed profile with the same colours, or empty
Space spaceOf(const QByteArray& icc);     // Rgb for empty (sRGB)
QString describe(const QByteArray& icc);  // the profile's own description ("sRGB IEC61966-2.1" for empty)
bool isValid(const QByteArray& icc);
bool sameColors(const QByteArray& a, const QByteArray& b); // true when both give the same colours (empty = sRGB)
bool isSrgb(const QByteArray& icc);

QString userFolder();                     // AppData/Profiles (imported .icc/.icm files)
QStringList systemFolders();              // Windows: ...\spool\drivers\color
QStringList photoshopFolders();           // profiles installed by Photoshop (env PEP_PS_PROFILES for checks)
void keepPhotoshopProfiles();             // copies them into userFolder()/Photoshop (once; can run in the background)
// Copies profiles into userFolder(). Returns how many were added; `errors` lists files that are not profiles.
int importFiles(const QStringList& files, QStringList* errors);

// Built-in profiles.
QByteArray builtinRgb(const QString& id); // "srgb", "adobergb", "p3", "prophoto", "colormatch", "apple", "rec2020"
// Presses made from openly published measurements (resources/profiles, see tools/make_press_profiles.sh):
// "fogra39", "fogra29", "swop3", "swop5", "gracol", "snap".
QByteArray builtinPress(const QString& id);
QByteArray builtinCmyk();                 // "Generic Coated Press" (the app's simple press model)
QByteArray builtinGray(double gamma);     // Gray Gamma 2.2 / 1.8 / 1.0 (linear); 0 = the grays of sRGB
QByteArray builtinGrayLab();              // even steps of lightness (the L of Lab)
// Device-link profile (RGB to RGB) holding a 3D colour table (red fastest), as saved with Color Lookup layers.
QByteArray lookupProfile(const std::vector<float>& table, int size, const QString& name);
QByteArray builtinDotGain(int percent);   // Dot Gain 10 / 15 / 20 / 25 / 30 % (ink on paper)

// Grayscale documents keep the grey you see (sRGB grey) in their pixels, like CMYK documents keep
// the printed look. A gray profile says what the file's grey numbers mean: tables between the two.
struct GrayLut {
    uchar toDisplay[256];               // file value -> pixel value
    uchar toDevice[256];                // pixel value -> file value
    std::vector<quint16> toDisplay16;   // the same at 16 bits (65536 entries)
    std::vector<quint16> toDevice16;
};
// null for an empty profile (grey numbers used as they are) or a non-gray profile.
std::shared_ptr<const GrayLut> grayLut(const QByteArray& grayIcc);

// Edit > Color Settings (QSettings "color/...").
struct Settings {
    QString rgb = "builtin:srgb";
    QString cmyk = "builtin:cmyk";
    QString gray = "builtin:gray22";
    QString spot = "builtin:dotgain20"; // how spot inks spread on paper (a gray profile)
    int rgbPolicy = 1;   // 0 off, 1 preserve embedded profiles, 2 convert to working RGB
    int cmykPolicy = 1;
    bool askMismatchOpen = true;
    bool askMismatchPaste = false;
    bool askMissing = false;
    int intent = RelativeColorimetric;
    bool blackPoint = true;
    bool monitor = true; // show colours through the monitor's profile
};
Settings settings();
void setSettings(const Settings& s);
QByteArray workingRgb();
QByteArray workingCmyk();
QByteArray workingGray();
QByteArray workingSpot();
// How much of the paper a spot ink covers (0..1) for an ink amount of 0..255, with the working spot profile.
std::array<float, 256> spotCoverage();

// The profile of the main monitor (Windows), empty when unknown or when Color Settings turns it off.
QByteArray monitorProfile();
QByteArray systemMonitorProfile(); // whatever Color Settings says
void setMonitorProfileOverride(const QByteArray& icc); // tests

// An RGB -> RGB conversion. Safe to use from several threads.
class Transform {
public:
    virtual ~Transform() = default;
    // Converts `n` unpremultiplied ARGB32 pixels in place (alpha is kept).
    virtual void apply(QRgb* px, int n) const = 0;
    // Converts `n` RGBA64 (unpremultiplied) pixels in place.
    virtual void apply16(quint16* rgba, int n) const = 0;
    QRgb map(QRgb c) const { apply(&c, 1); return c; }
};
// null when the two profiles give the same colours.
std::shared_ptr<const Transform> transform(const QByteArray& from, const QByteArray& to, int intent, bool blackPoint);
// Converts a premultiplied ARGB32 / RGBA64 image in place.
void convertImage(QImage& img, const Transform& t);

// RGB <-> CMYK through a CMYK profile (fast lookup tables). Ink values 0..255 (255 = full ink).
class Cmyk {
public:
    virtual ~Cmyk() = default;
    virtual void toCmyk(int r, int g, int b, int& c, int& m, int& y, int& k) const = 0;
    virtual QRgb toRgb(int c, int m, int y, int k) const = 0;
    virtual QString name() const = 0;
};
// `cmykIcc` empty = working CMYK. `rgbIcc` = the RGB space of the pixels (empty = sRGB).
std::shared_ptr<const Cmyk> cmyk(const QByteArray& cmykIcc = QByteArray(), const QByteArray& rgbIcc = QByteArray());
// The working CMYK from sRGB, for per-pixel use (no locking once built).
const Cmyk& workingCmykRef();

// Embedded profiles in PNG / JPEG files (Qt only reads simple RGB ones).
QByteArray readEmbedded(const QString& path);
// Adds `icc` to a PNG or JPEG file that has just been written. Returns false for other formats.
bool embedInFile(const QString& path, const QByteArray& icc);

} // namespace ColorProfiles
