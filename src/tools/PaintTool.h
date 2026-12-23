#pragma once

#include "tools/Tool.h"

#include <QImage>
#include <QRandomGenerator>

#include <map>
#include <memory>
#include <vector>

// One brush engine for every brush-based tool: Brush, Pencil, Eraser, Background
// Eraser, Color Replacement, Mixer Brush, Clone/Pattern Stamp, Healing, Spot
// Healing, History Brush, Blur, Sharpen, Smudge, Dodge, Burn and Sponge.
// Dabs follow the tip shape and Brush Settings dynamics; most tools build a
// coverage mask for the stroke and blend a per-tool "target" into the layer.
class PaintTool : public Tool
{
public:
    PaintTool(CanvasView* view, ToolSettings* settings, ToolId kind);
    ~PaintTool() override;
    void press(const ToolEvent& e) override;
    void move(const ToolEvent& e) override;
    void release(const ToolEvent& e) override;
    bool key(QKeyEvent* e) override;
    void paintOverlay(QPainter& p) override;
    QCursor cursor() const override;
    bool hidesCursor() const override { return true; }
    void deactivate() override;
    bool isBusy() const override { return m_painting; }

    // Paints along ready-made lines (document pixels) as one stroke and one history step (Stroke Path).
    // With simulated pressure every line starts and ends thin.
    void strokeLines(const std::vector<QPolygonF>& lines, bool simulatePressure, const QString& historyName);

    BrushParams& params() const;
    static QString historyName(ToolId kind);
    static BrushParams& paramsFor(ToolSettings* settings, ToolId kind); // with per-tool defaults

private:
    bool smudgeLike() const { return m_kind == ToolId::Smudge || m_kind == ToolId::MixerBrush; }
    bool usesTip() const;
    void beginStroke(const ToolEvent& e);
    void strokeTo(const QPointF& p, qreal pressure);
    double stringLength() const; // pulled-string smoothing radius in image pixels
    void dab(const QPointF& center, qreal pressure);
    void stamp(const QPointF& c, double radius, double angle, double roundness, float flow, const QColor& color);
    void smudgeDab(const QPointF& c, double radius, float strength);
    float tipValue(double u, double v, double radius) const;
    void composite(QRect layerRect);
    void endStroke();
    void prepareSource();
    QRgb sourceAt(int lx, int ly) const;
    void updateQuickMask(const QRect& layerRect);
    const QImage& sampledTip(int diameter) const;

    ToolId m_kind;
    QString m_strokeName; // history name for strokeLines()
    bool m_painting = false;
    std::unique_ptr<class QTimer> m_airbrush;
    Layer* m_layer = nullptr;
    Layer* m_maskTarget = nullptr;             // layer whose mask is painted (or nullptr)
    int m_alphaTarget = -1;                    // alpha channel being painted (or -1)
    std::shared_ptr<Layer> m_quickMaskLayer;   // Quick Mask: paints the selection instead
    QImage m_base;                  // layer pixels before the stroke
    bool m_keepAlpha = false; // the layer's transparent pixels are locked
    QImage m_base16, m_hi16;        // 16/32-bit documents: pixels before the stroke / painted result (RGBA64 or float premultiplied)
    QImage m_sourceF;               // deep clone / healing source (same layout as m_source), or null
    bool sourceAtDeep(int lx, int ly, float* out255) const; // deep m_sourceF pixel on the 0..255 scale
    std::vector<float> m_mask;      // stroke coverage per layer pixel (all zero between strokes)
    int m_maskWidth = 0;
    QRect m_maskUsed;               // part of m_mask this stroke wrote
    QImage m_colorBuf;              // per-pixel colour when colour dynamics are on
    QImage m_source;                // clone / history / blur / sharpen source, layer coordinates
    QPoint m_sourceOffset;          // clone: source = pixel + offset (layer coordinates)
    QPointF m_cloneAnchor{-1e9, -1e9}; // first stroke start after setting the source
    QPointF m_last;
    QPointF m_smoothPos;
    qreal m_lastPressure = 1;
    ToolEvent m_pen;          // latest pen tilt / rotation / wheel
    double m_initialAngle = 0; // stroke direction at the start (degrees)
    bool m_haveInitialAngle = false;
    double m_carry = 0;
    int m_dabIndex = 0;
    QRect m_dirty;
    QRect m_strokeBounds;
    QPointF m_hover{-1e9, -1e9};
    QPointF m_lastStrokeEnd{-1e9, -1e9};
    QColor m_color;
    QRgb m_sample = 0;              // colour sampled for background eraser / colour replacement
    bool m_sampled = false;
    std::vector<float> m_smudgeBuf; // smudge / mixer carried paint (premultiplied RGBA)
    int m_smudgeR = 0;
    float m_reservoir = 1.f;        // mixer: paint left in the brush
    QRandomGenerator m_rng{1234};
    mutable std::map<int, QImage> m_tipCache;
    mutable const void* m_tipCacheKey = nullptr;
};
