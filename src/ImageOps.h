#pragma once

#include <QColor>
#include <QImage>
#include <QPoint>
#include <QRect>
#include <QString>

#include <array>
#include <functional>
#include <QPolygonF>

class Document;
class Layer;

// Image-wide and pixel operations used by menus and tools.
namespace ImageOps {

// Calls fn for every layer under l (depth first, bottom to top).
void forEachLayer(Layer* l, const std::function<void(Layer*)>& fn);

// While it exists, painting on a layer whose transparent pixels are locked changes colours only: the pixels are
// treated as solid and get their old transparency back at the end. Does nothing for other layers.
class KeepTransparency
{
public:
    explicit KeepTransparency(Layer* layer);
    ~KeepTransparency();
    KeepTransparency(const KeepTransparency&) = delete;
    KeepTransparency& operator=(const KeepTransparency&) = delete;

private:
    Layer* m_layer = nullptr;
    QImage m_before;
    QPoint m_offset;
};
// Gives `now` (placed at `nowOffset`) the transparency of `before`, e.g. after a filter.
void restoreTransparency(QImage& now, const QPoint& nowOffset, const QImage& before, const QPoint& beforeOffset);

// ---- painting helpers (layer must cover the canvas)
void fillLayer(Layer* layer, const QImage& docMask, const QColor& color, double opacity, Document* doc);
// Paint `src` (plain RGB) with coverage `a` onto premultiplied `dst` using a blend mode (BlendMode
// value, or PaintModes::Behind / Clear). Shared by the brush, bucket and fills.
QRgb blendPaint(QRgb dst, QRgb src, float a, int mode, int x = 0, int y = 0);
// Fill with a colour from `colorAt(docX, docY)` (plain RGB), a blend mode and the selection.
void fillLayerWith(Layer* layer, const QImage& docMask, const std::function<QRgb(int, int)>& colorAt, double opacity,
                   int mode, Document* doc);
void drawOverLayer(Layer* layer, const QImage& docImage, double opacity, Document* doc);
// Same with a blend mode (BlendMode value or PaintModes::Behind/Clear).
void drawOverLayerMode(Layer* layer, const QImage& docImage, double opacity, int mode, Document* doc);
// Like fillLayer, but the mask alone decides where paint goes (the selection is ignored).
void fillLayerMasked(Layer* layer, const QImage& docMask, const QColor& color, double opacity, const QSize& docSize);

// ---- edit menu
bool fillSelection(Document* doc, const QColor& color, double opacity, const QString& historyName);
bool clearSelection(Document* doc, const QColor& background);
QImage copySelection(Document* doc, bool merged, QPoint* topLeft);
void pasteAsLayer(Document* doc, const QImage& image, const QPoint& topLeft);

// ---- image menu
void crop(Document* doc, const QRect& rect, bool deletePixels, const QColor& background,
          const QString& historyName = "Crop");
void cropToSelection(Document* doc, const QColor& background);
// scaler (optional) gives a layer's new pixels (e.g. AI upscaled); a null image = scale it normally.
void resizeImage(Document* doc, const QSize& size, bool smooth,
                 const std::function<QImage(Layer*, const QSize&)>& scaler = {}, const QString& historyName = "Image Size");
// Image > Image Size with all its choices.
struct ResizeOptions {
    int method = 0;            // Resample::Method
    int noiseReduction = 0;    // 0..100, Preserve Details
    bool scaleStyles = true;   // layer effects grow and shrink with the image
    double dpi = 0;            // new resolution, 0 = leave it
    std::function<QImage(Layer*, const QSize&)> scaler;
};
void resizeImage(Document* doc, const QSize& size, const ResizeOptions& options, const QString& historyName = "Image Size");
// Only the print size changes: same pixels, another resolution. Type keeps its look.
void changeResolution(Document* doc, double dpi, const QString& historyName = "Image Size");
void resizeCanvas(Document* doc, const QSize& size, const QPoint& anchor, const QColor& background);
void rotateCanvas(Document* doc, int degrees);   // 90, -90 or 180
// Any angle (clockwise degrees). keepSize: crop back to the old canvas size (Ruler > Straighten).
void rotateCanvasArbitrary(Document* doc, double degrees, bool keepSize, const QColor& background);
// Perspective Crop: maps `quad` (TL, TR, BR, BL in document coordinates) onto a new canvas of `size`.
void perspectiveCrop(Document* doc, const QPolygonF& quad, const QSize& size, const QString& historyName = "Perspective Crop");
void flipCanvas(Document* doc, bool horizontal);

// ---- adjustments (applied to a layer's pixels, limited to the selection)
using Lut = std::array<uchar, 256>;
struct ChannelLuts {
    Lut r, g, b;
};
Lut identityLut();
QImage applyLuts(const QImage& base, const ChannelLuts& luts, const Layer* layer, const Document* doc);
QImage applyHueSaturation(const QImage& base, int hue, int saturation, int lightness, bool colorize,
                          const Layer* layer, const Document* doc);
QImage applyDesaturate(const QImage& base, const Layer* layer, const Document* doc);

Lut levelsLut(int inBlack, int inWhite, double gamma, int outBlack, int outWhite);
Lut brightnessContrastLut(int brightness, int contrast);
Lut curveLut(const std::vector<QPointF>& points); // points in 0..255, sorted by x

// Histogram of the layer's visible pixels (channel: 0 = luminosity, 1 = R, 2 = G, 3 = B).
std::array<int, 256> histogram(const QImage& image, int channel);

} // namespace ImageOps
