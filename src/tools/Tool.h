#pragma once

#include "ToolSettings.h"
#include "Tools.h"

#include <QCursor>
#include <QImage>
#include <QPointF>
#include <QString>

class CanvasView;
class Document;
class Layer;
class QKeyEvent;
class QPainter;

struct ToolEvent {
    QPointF pos;                   // image coordinates
    Qt::KeyboardModifiers modifiers;
    Qt::MouseButton button = Qt::NoButton;
    Qt::MouseButtons buttons;
    qreal pressure = 1.0;          // pen pressure, 1 for a mouse
    // Pen tablets (0 for a mouse): tilt in degrees (-60..60), barrel rotation in degrees,
    // airbrush finger wheel (-1..1), and whether the eraser end of the pen is used.
    qreal tiltX = 0, tiltY = 0, rotation = 0, wheel = 0;
    bool fromPen = false;
};

// Base class for tools that work on the canvas.
class Tool
{
public:
    Tool(CanvasView* view, ToolSettings* settings) : m_view(view), m_settings(settings) {}
    virtual ~Tool() = default;

    virtual void press(const ToolEvent&) {}
    virtual void move(const ToolEvent&) {}       // also called while hovering
    virtual void release(const ToolEvent&) {}
    virtual void rest() {}                       // the pointer rested here while pressed (actions play this back)
    virtual void leave() {}                      // the pointer left the canvas: no brush circle there any more
    virtual bool key(QKeyEvent*) { return false; }
    virtual void paintOverlay(QPainter&) {}
    virtual QCursor cursor() const { return Qt::ArrowCursor; }
    virtual bool hidesCursor() const { return false; }
    virtual void deactivate() {}                 // finish or cancel anything pending
    virtual bool isBusy() const { return false; }
    virtual bool animatesOverlay() const { return false; } // marching ants in the overlay: keep repainting
    virtual bool capturesKeyboard() const { return false; } // typing: shortcuts go to the tool

protected:
    Document* doc() const;
    void updateView() const;
    void status(const QString& message) const;

    CanvasView* m_view;
    ToolSettings* m_settings;
};

namespace ToolUtil {

// The active layer if it can be painted on, otherwise nullptr (and a message is shown).
Layer* paintableLayer(CanvasView* view, Document* doc);

// Grows a layer so its pixels cover the whole canvas (needed before painting).
void ensureCoversCanvas(Layer* layer, const QSize& canvas);

// Combines a new selection shape with the existing one.
QImage combineSelection(const QImage& existing, const QImage& shape, SelectionMode mode);

// Softens a selection edge by `radius` pixels.
QImage featherMask(const QImage& mask, int radius);

SelectionMode modeFromModifiers(Qt::KeyboardModifiers mods, SelectionMode fallback);

// The layer whose mask the tools edit right now (nullptr: tools edit pixels).
Layer* maskTarget(Document* doc);
// The mask as a document-sized grey image (white shows), and back.
QImage maskToGray(Layer* layer, const QSize& docSize);
void grayToMask(Layer* layer, const QImage& gray, const QRect& rect);
// What Image > Adjustments works on when a layer mask or an alpha channel is in front: a stand-in pixel layer
// with it as a grey picture (nullptr: the layer itself), and the way back.
std::shared_ptr<Layer> greyTarget(Document* doc);
void setGreyTarget(Document* doc, const QImage& gray);

} // namespace ToolUtil
