#pragma once

#include "PixelArt.h"
#include "tools/Tool.h"

// Tile Map: puts tiles (small squares made in the Pixel Art panel) onto a tile layer. Painting on such a layer with any
// brush changes the tiles themselves; this tool only says which tile goes where.
class TileTool : public Tool
{
public:
    using Tool::Tool;
    void press(const ToolEvent& e) override;
    void move(const ToolEvent& e) override;
    void release(const ToolEvent& e) override;
    void leave() override;
    void paintOverlay(QPainter& p) override;
    QCursor cursor() const override { return Qt::CrossCursor; }
    void deactivate() override;
    bool isBusy() const override { return m_painting || m_picking; }

    // Flips ('h', 'v') or turns ('r') what the tool puts down.
    static void turn(ToolSettings* s, char how);

private:
    Layer* target(bool make);
    QPoint cellAt(const QPointF& p, const Layer* l) const;
    void put(const QPoint& cell);
    void putCell(int x, int y, quint32 cell);
    void fill(const QPoint& cell);
    quint32 blockAt(int x, int y) const; // the chosen tiles, repeated from where the stroke began
    bool m_painting = false, m_picking = false, m_rect = false, m_changed = false, m_erase = false;
    PixelArt::Map m_map;
    Layer* m_layer = nullptr; // while the button is down
    QRect m_dirty;            // cells
    QPoint m_start, m_now, m_last;
    bool m_hover = false;
};
