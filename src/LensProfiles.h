#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <vector>

// Lens profile corrections from the Lensfun database (resources/lensfun, CC BY-SA 3.0), read with our
// own code: distortion (ptlens / poly3 / poly5), lateral chromatic aberration (linear / poly3) and
// vignetting (pa). Used by the Camera Raw Optics section ("Use Profile Corrections").
namespace LensProfiles {

// What the camera recorded about a shot (EXIF or RAW metadata). Zero = unknown.
struct Shot {
    QString make, model, lens;
    double focal = 0, aperture = 0, distance = 0, focal35 = 0;
    bool known() const { return !lens.isEmpty() || focal > 0; }
};
// From an image file: RAW files through LibRaw, JPEG/TIFF/DNG through their EXIF block.
Shot fromFile(const QString& path);
// EXIF of JPEG or TIFF bytes.
Shot fromExif(const QByteArray& data);

struct DistCal { double focal = 0, realFocal = 0; int model = 0; double a = 0, b = 0, c = 0; }; // 1 poly3, 2 poly5, 3 ptlens
struct TcaCal { double focal = 0; int model = 0; double vr = 1, vb = 1, cr = 0, cb = 0, br = 0, bb = 0; }; // 1 linear, 2 poly3
struct VigCal { double focal = 0, aperture = 0, distance = 0, k1 = 0, k2 = 0, k3 = 0; };

struct Lens {
    QString maker, model, mount;
    double crop = 1, aspect = 1.5;
    bool rectilinear = true;
    double minFocal = 0, maxFocal = 0;
    std::vector<DistCal> dist;
    std::vector<TcaCal> tca;
    std::vector<VigCal> vig;
    QString name() const { return model; }
};

// Every lens with at least one calibration (the database is read on first use, about 0.2 s).
const std::vector<Lens>& lenses();
// Lens makers in the database, sorted.
QStringList makers();
// Index into lenses() by exact model name, -1 when unknown.
int lensIndex(const QString& model);
// Crop factor of a camera (Canon EOS 40D -> 1.6), 0 when the database doesn't know it.
double cameraCrop(const QString& make, const QString& model);
// Best lens for a shot, -1 when nothing fits well enough.
int findLens(const Shot& s);

// A ready-to-use correction for a picture of `width` x `height` (the whole frame).
class Correction
{
public:
    // amounts: 1 = the profile as measured, 0 = off, up to 2. Returns false when the lens has
    // nothing to correct.
    bool init(const Lens& lens, double focal, double aperture, double distance, double crop, int width, int height,
              double distortionAmount = 1, double vignetteAmount = 1, bool chromatic = true);
    bool geometry() const { return m_dist || m_tca; }
    bool vignetting() const { return m_vig; }
    // Where the corrected pixel centre (x, y) comes from in the original frame, for red, green and
    // blue: out = {rx, ry, gx, gy, bx, by} (pixel-centre coordinates, like x + 0.5).
    void source(double x, double y, double* out) const;
    // Brightness factor (linear light) that removes the lens vignetting at frame point (x, y).
    float vignetteGain(double x, double y) const;
    double zoom() const { return m_zoom; }

private:
    double distortR(double ru) const;
    int m_w = 0, m_h = 0;
    double m_cx = 0, m_cy = 0, m_norm = 1;
    bool m_dist = false, m_tca = false, m_vig = false;
    int m_dModel = 0;
    double m_k[3] = {0, 0, 0};
    int m_tModel = 0;
    double m_t[6] = {1, 1, 0, 0, 0, 0};
    double m_v[3] = {0, 0, 0};
    double m_distAmt = 1, m_vigAmt = 1;
    double m_zoom = 1;
};

} // namespace LensProfiles
