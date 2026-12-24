#pragma once

#include "DrawGuides.h"
#include "Perspective.h"
#include "PixelArt.h"
#include "SmartShape.h"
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
    void rest() override { toShape(); }
    void leave() override { m_hover = QPointF(-1e9, -1e9); }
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
    // One print of the tip. `flow` is how much paint it adds, `cap` how strong the paint may get.
    struct Dab {
        QPointF center;
        double radius = 1, angle = 0, roundness = 100;
        bool flipX = false, flipY = false;
        float flow = 1, cap = 1, texture = 1; // texture = depth of the texture for this print (0..1)
    };
    // Looks up how strongly a tip paints at a point; made once per dab.
    struct TipSampler {
        const uchar* bits = nullptr; // sampled tip, null for round ones
        int w = 0, h = 0, stride = 0;
        float scale = 1, cx = 0, cy = 0;
        bool hardEdge = false;       // pencil
        float radius = 1, inner = 1, hard = 1;
        float at(float u, float v) const;
    };
    TipSampler sampler(const QImage& tip, int hardness, double radius) const;
    std::vector<Dab> symmetric(const Dab& d) const; // the dab and its Paint Symmetry / Pattern Preview copies
    void stamp(const Dab& d, const QColor& color);
    void stampDual(const Dab& d);
    void strokeDual(const QPointF& from, const QPointF& to, qreal pressure);
    void bristleDab(const Dab& d, const QPointF& dir);  // oil
    QColor canvasColorUnder(const QPointF& c, double radius, double* amount) const;
    void coverageRow(int y, int x0, int x1, float* out) const; // finished stroke coverage (dual brush, texture, wet edges...)
    void smudgeDab(const QPointF& c, double radius, float strength);
    void composite(QRect layerRect);
    void endStroke();
    void prepareSource();
    QRgb sourceAt(int lx, int ly) const;
    void updateQuickMask(const QRect& layerRect);
    const QImage& sampledTip(const QImage& tip, int diameter) const;
    void clearStrokeBuffers();
    bool turnsWithStroke() const;
    bool pixelLines() const { return m_kind == ToolId::Pencil && m_settings->pixelPerfect; }
    // Hold for a Clean Shape: the pointer rests at the end of a stroke.
    bool shapeable() const;
    void toShape();              // the stroke becomes the shape it was meant to be
    void repaint(const QPolygonF& line, qreal pressure); // this line instead of the stroke so far
    void pixelDabs(const std::vector<QPointF>& at, qreal pressure);
    int media() const; // 0 plain, 1 oil, 2 watercolor: only the Brush paints with these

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
    std::vector<float> m_dualMask;  // the second tip's own stroke (Dual Brush), same layout as m_mask
    double m_dualCarry = 0;
    std::vector<float> m_paint;     // oil: how thick the paint lies, same layout as m_mask
    struct Bristle { float strength, load, r, g, b; };
    std::vector<Bristle> m_bristles;
    double m_travelled = 0;         // distance painted so far, for paint running out
    QPointF m_bristleDir{1, 0};
    QImage m_colorBuf;              // per-pixel colour when colour dynamics are on
    QImage m_source;                // clone / history / blur / sharpen source, layer coordinates
    QPoint m_sourceOffset;          // clone: source = pixel + offset (layer coordinates)
    QPointF m_cloneAnchor{-1e9, -1e9}; // first stroke start after setting the source
    QPointF m_last;
    QPointF m_smoothPos;
    Perspective::Follower m_follow;
    DrawGuides::Follower m_guide; // comes before the perspective lines
    // Tools that draw lines: smoothing and perspective guides are for them.
    bool smoothingKind() const
    {
        return m_kind == ToolId::Brush || m_kind == ToolId::Pencil || m_kind == ToolId::Eraser || m_kind == ToolId::MixerBrush;
    }
    qreal m_lastPressure = 1;
    ToolEvent m_pen;          // latest pen tilt / rotation / wheel
    double m_initialAngle = 0; // stroke direction at the start (degrees)
    bool m_haveInitialAngle = false;
    bool m_awaitingDirection = false; // the first dab waits for the stroke to go somewhere
    std::unique_ptr<class QTimer> m_hold;
    bool m_watching = false;     // a rest makes a shape
    QPolygonF m_way;             // where the pointer was during this stroke
    double m_pressures = 0;      // ... and how hard it was pressed, all together
    QPointF m_restPos;           // the pointer rests here
    SmartShape::Shape m_smart;   // what the stroke has become
    PixelArt::Line m_line; // Pencil, Pixel Perfect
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
    // Tips scaled to the sizes in use: by the tip's own id and the size.
    mutable std::map<std::pair<qint64, int>, QImage> m_tipCache;
    mutable QImage m_ghost;          // outline of a sampled tip under the pointer
    mutable std::pair<qint64, int> m_ghostKey{0, 0};
};
