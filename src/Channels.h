#pragma once

#include <QByteArray>
#include <QColor>
#include <QJsonObject>
#include <QImage>
#include <QString>
#include <QStringList>

#include <functional>
#include <memory>
#include <vector>

class Document;

// Saved selections and spot colours ("alpha channels") shown in the Channels panel.
// They live on the root layer so undo covers them.
struct AlphaChannel {
    QString name;
    QImage image;                 // Format_Grayscale8, document size; white = selected (or full ink), whatever the display option
    QColor color = QColor(255, 0, 0);
    int opacity = 50;             // overlay opacity (percent)
    bool colorMasked = true;      // overlay colour shows masked (black) areas; false = selected areas
    bool spot = false;            // spot colour channel (printed with its own ink)
};

struct ChannelList {
    std::vector<AlphaChannel> list;
};

// Colour mode, bit depth and colour profile of a document (root layer only; null = RGB, 8 bit, sRGB).
enum class ColorMode { Bitmap = 0, Grayscale = 1, Indexed = 2, RGB = 3, CMYK = 4, Multichannel = 7, Duotone = 8, Lab = 9 };

// One ink of a Duotone image. `curve` gives the ink percentage for the 13 standard inputs
// (0, 5, 10, 20 .. 90, 95, 100 % grey); -1 = no point there (interpolated).
struct DuotoneInk {
    QString name;
    QColor color = QColor(0, 0, 0);
    std::vector<double> curve; // empty = straight line
};

struct ColorSetup {
    ColorMode mode = ColorMode::RGB;
    int depth = 8;                // 8, 16 or 32: kept for saving (editing works at 8 bits)
    QByteArray icc;               // RGB profile of the pixels; empty = sRGB
    QByteArray cmykIcc;           // CMYK documents: their CMYK profile; empty = working CMYK
    QByteArray grayIcc;           // Grayscale documents: what the saved grey numbers mean; empty = used as they are
    std::vector<QRgb> palette;    // indexed colour table
    QColor duotone = QColor(0, 0, 0); // ink colour for Duotone (monotone)
    std::vector<DuotoneInk> inks;     // Duotone: 1..4 inks (empty = one ink of colour `duotone`)
};

namespace Channels {

constexpr int kComposite = -1;
constexpr int kAlphaBase = 100; // active channel index for alpha channel i is kAlphaBase + i

const ChannelList& list(const Document* doc);
void setList(Document* doc, const ChannelList& list); // also tells views to redraw

const ColorSetup& setup(const Document* doc);
void setSetup(Document* doc, const ColorSetup& s);

QString modeName(ColorMode m);
QStringList colorChannelNames(ColorMode m); // "Red","Green","Blue" / "Gray" / "Cyan",...
QString compositeName(ColorMode m);         // "RGB", "CMYK", "Lab" ... (empty for one-channel modes)

// Value of colour channel `c` (as listed by colorChannelNames) for a pixel.
int channelValue(ColorMode m, QRgb px, int c);

// Conversions used for modes, proofing and the Info panel. CMYK goes through the working CMYK
// profile (Edit > Color Settings); the simple* functions are the built-in press model (0..1 values).
void simpleInkToRgb(double c, double m, double y, double k, double& r, double& g, double& b);
void simpleRgbToInk(double r, double g, double b, double& c, double& m, double& y, double& k);
void rgbToCmyk(int r, int g, int b, int& c, int& m, int& y, int& k); // 0..255 ink amounts
QRgb cmykToRgb(int c, int m, int y, int k);
void rgbToLab(int r, int g, int b, double& L, double& A, double& B);
QRgb labToRgb(double L, double A, double B);
// A color as Photoshop files store it (four 16-bit numbers and a color space); invalid for unknown spaces.
QColor photoshopColor(int space, int c1, int c2, int c3, int c4);
int luminance(QRgb px); // Photoshop-like grey value

// Grayscale documents and gray profiles: a file's grey numbers -> the grey shown (opening, Assign Profile),
// or the other way. Changes every pixel layer (8 and 16 bits); the caller records history.
void mapGray(Document* doc, const QByteArray& grayIcc, bool toDisplay);
// Opening a grayscale file with a gray profile: keep the profile, show its greys.
void applyGrayOpen(Document* doc, const QByteArray& grayIcc);

// Converts the document's pixels to another mode (with undo). Returns false and sets `why` if not possible.
// cmykIcc: destination CMYK profile for CMYK (empty = working CMYK).
// CMYK documents: the same ink amounts on another press (Assign Profile); changes how the pixels look.
void reprint(Document* doc, const QByteArray& fromCmyk, const QByteArray& toCmyk);
bool convertMode(Document* doc, ColorMode to, QWidget* parent, QString* why, const QByteArray& cmykIcc = QByteArray());
// Builds an indexed colour table for an image: kind 0 exact, 1 uniform (web 216), 2 adaptive (median cut).
std::vector<QRgb> buildPalette(const QImage& img, int kind, int colors);
QImage mapToPalette(const QImage& img, const std::vector<QRgb>& palette, bool dither);

// The composite as it should look in the current mode (grey for Grayscale, palette for Indexed, ...).
void applyModeLook(const ColorSetup& s, QImage& composite, const QRect& rect);

// Grey image (Format_Grayscale8) of one colour channel of the composite.
QImage channelImage(const Document* doc, int channel);

// Apply `fn` to every alpha channel image (crop, resize, rotate, flip).
void remap(Document* doc, const std::function<QImage(const QImage&)>& fn);

// What the canvas shows for part of the image: channel views, alpha channel overlays,
// CMYK proofing and the document's colour profile. `src` is in document pixels; the result
// is `outSize` (smaller when zoomed out). Returns a null image when the plain composite will do.
struct DisplayOptions {
    bool proof = false;        // View > Proof Colors (simulate CMYK printing)
    bool gamutWarning = false; // View > Gamut Warning (grey over colours that can't be printed)
    QByteArray proofIcc;       // View > Proof Setup: CMYK profile to simulate (empty = working CMYK)
};
bool needsDisplayPass(const Document* doc, const DisplayOptions& o);
QImage displayImage(const Document* doc, const QRect& src, const QSize& outSize, const DisplayOptions& o);

// Colour profiles (see ColorProfiles.h for the profile list and Edit > Color Settings).
QString profileName(const QByteArray& icc); // description of a profile ("sRGB IEC61966-2.1" when empty)
// Converts every pixel layer (8 and 16 bit) from one RGB profile to another (empty = sRGB).
// intent < 0 = Color Settings' intent and black point compensation.
void convertPixels(Document* doc, const QByteArray& fromIcc, const QByteArray& toIcc, int intent = -1, int blackPoint = -1);
// What to do with the profile of an opened RGB file (empty = untagged), following Color Settings.
// When Color Settings asks about mismatches / missing profiles, the document gets the property
// "pepProfileQuestion" (1 = mismatch, 2 = missing) for MainWindow to ask after opening.
void applyOpenPolicy(Document* doc, const QByteArray& embedded);
void applyOpenPolicyCmyk(Document* doc, const QByteArray& embedded);

// Duotone inks.
const std::vector<double>& duotoneInputs();          // 0, 5, 10, 20 .. 90, 95, 100
double inkAmount(const DuotoneInk& ink, double t);    // t = darkness 0..1 -> ink 0..1
std::vector<DuotoneInk> duotoneInks(const ColorSetup& s);
QJsonObject duotoneToJson(const ColorSetup& s);
void duotoneFromJson(ColorSetup& s, const QJsonObject& o);
QRgb duotoneColor(const std::vector<DuotoneInk>& inks, int grey); // for building lookup tables

// Selection <-> channel helpers.
QImage selectionOrAll(const Document* doc);

} // namespace Channels
