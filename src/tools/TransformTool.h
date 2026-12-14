#pragma once

#include "tools/Tool.h"
#include "SmartGuides.h"

#include <QPolygonF>
#include <QRect>
#include <QTransform>

// Free Transform (Ctrl+T): scale, rotate, skew, distort, perspective and flip the
// active layer, the selected pixels, or (Transform Selection) the selection itself.
class TransformTool : public Tool
{
public:
    enum class Mode { Free, Scale, Rotate, Skew, Distort, Perspective };
    using Tool::Tool;

    // Starts a transform. Returns false (with a status message) if there is nothing to transform.
    bool begin(Mode mode, bool selectionOnly);
    bool active() const { return m_active; }
    void commit();
    void cancel();
    // Instant changes while transforming (or used directly from the menu).
    void rotateBy(double degrees);
    void flip(bool horizontal);

    // Numeric values for the options bar.
    struct Values { double x, y, w, h, angle; };
    Values values() const;
    void setValues(const Values& v);

    void press(const ToolEvent& e) override;
    void move(const ToolEvent& e) override;
    void release(const ToolEvent& e) override;
    bool key(QKeyEvent* e) override;
    void paintOverlay(QPainter& p) override;
    QCursor cursor() const override { return Qt::ArrowCursor; }
    void deactivate() override;
    bool isBusy() const override { return m_active; }

private:
    enum Drag { None, Inside, Handle, Rotate, Reference };
    SmartGuides m_guides;
    int hitHandle(const QPointF& viewPos) const;  // 0..7 or -1
    void render(bool smooth);
    QPointF center() const;
    QTransform localFrame(const QPolygonF& q) const; // local -> doc for the quad's own axes
    void finish();

    bool m_active = false;
    bool m_selectionOnly = false;
    Mode m_mode = Mode::Free;
    Layer* m_layer = nullptr;
    QImage m_layerBefore;   // full layer image before
    QPoint m_layerOffsetBefore;
    bool m_wasBackground = false;
    QString m_nameBefore;
    QImage m_base;          // layer with the transformed pixels removed (doc-sized, offset 0)
    QImage m_src;           // pixels being transformed
    QRectF m_srcRect;       // where m_src sat (doc coords)
    QImage m_selectionBefore;
    QPolygonF m_quadInitial; // corners when the transform started
    QPolygonF m_quad;       // current corners (TL, TR, BR, BL) in doc coords
    QPointF m_ref;          // reference point
    // drag state
    Drag m_drag = None;
    int m_handle = -1;
    QPointF m_pressPos;
    QPolygonF m_quadStart;
    QPointF m_refStart;
    QRect m_lastDirty;
};
