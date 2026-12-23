#pragma once

#include "tools/Tool.h"

#include <QPolygonF>
#include <QRectF>

// Color Sampler, Ruler, Note and Count tools: they place marks kept in the document (Annotations).
struct VectorPath;
class ColorSamplerTool : public Tool
{
public:
    using Tool::Tool;
    void press(const ToolEvent& e) override;
    void move(const ToolEvent& e) override;
    void release(const ToolEvent& e) override;
    QCursor cursor() const override { return Qt::CrossCursor; }

private:
    int m_drag = -1;
};

class RulerTool : public Tool
{
public:
    using Tool::Tool;
    void press(const ToolEvent& e) override;
    void move(const ToolEvent& e) override;
    void release(const ToolEvent& e) override;
    void paintOverlay(QPainter& p) override;
    QCursor cursor() const override { return Qt::CrossCursor; }

private:
    int m_drag = -1; // 0 start, 1 end, 2 protractor arm, 3 whole line
    QPointF m_last;
};

class NoteTool : public Tool
{
public:
    using Tool::Tool;
    void press(const ToolEvent& e) override;
    void move(const ToolEvent& e) override;
    void release(const ToolEvent& e) override;
    QCursor cursor() const override { return Qt::CrossCursor; }

private:
    int m_drag = -1;
};

class CountTool : public Tool
{
public:
    using Tool::Tool;
    void press(const ToolEvent& e) override;
    void move(const ToolEvent& e) override;
    void release(const ToolEvent& e) override;
    QCursor cursor() const override { return Qt::CrossCursor; }

private:
    int m_drag = -1;
};

// Perspective Crop: drag a box, then move its corners onto something that should end up rectangular.
class PerspectiveCropTool : public Tool
{
public:
    using Tool::Tool;
    void press(const ToolEvent& e) override;
    void move(const ToolEvent& e) override;
    void release(const ToolEvent& e) override;
    bool key(QKeyEvent* e) override;
    void paintOverlay(QPainter& p) override;
    QCursor cursor() const override { return Qt::CrossCursor; }
    void deactivate() override { cancel(); }
    bool isBusy() const override { return m_active; }
    void commit();
    void cancel();

private:
    bool m_active = false;
    bool m_drawing = false;
    int m_drag = -1;
    QPolygonF m_quad; // TL, TR, BR, BL
    QPointF m_start, m_last;
};

// Frame tool: draws a rectangular or elliptical frame; pictures pasted or placed into it fill the frame.
class FrameTool : public Tool
{
public:
    using Tool::Tool;
    void press(const ToolEvent& e) override;
    void move(const ToolEvent& e) override;
    void release(const ToolEvent& e) override;
    void paintOverlay(QPainter& p) override;
    QCursor cursor() const override { return Qt::CrossCursor; }

    // Makes `image` fill the frame layer (scaled to cover it, centred).
    static void fillFrame(Layer* frame, const QImage& image);
    // The top-most visible frame around a document position; `inSight` = only where nothing covers it.
    static Layer* frameAt(Document* doc, const QPointF& pos, bool inSight);
    static QImage placeholder(const QSize& size);
    // Turns a layer into an empty frame in the form of a path (Type > Convert to Frame).
    static void makeFrame(Layer* layer, const VectorPath& path);

private:
    bool m_dragging = false;
    QPointF m_start, m_end;
};

// Art History Brush: paints stylised strokes coloured from the history state.
class ArtHistoryBrushTool : public Tool
{
public:
    using Tool::Tool;
    void press(const ToolEvent& e) override;
    void move(const ToolEvent& e) override;
    void release(const ToolEvent& e) override;
    QCursor cursor() const override { return Qt::CrossCursor; }

private:
    void dab(const QPointF& at);
    bool m_painting = false;
    Layer* m_layer = nullptr;
    QImage m_source; // history state, document sized
    QPointF m_last;
    quint32 m_seed = 1;
};
