#pragma once

#include "Comic.h"
#include "tools/Tool.h"

// Comic Panel: drag across a panel to cut it in two, drag an edge or a corner to move it (the neighbour across the
// gutter follows), Alt+click between two panels joins them, a drag on the empty page draws a new panel.
class ComicPanelTool : public Tool
{
public:
    using Tool::Tool;
    void press(const ToolEvent& e) override;
    void move(const ToolEvent& e) override;
    void release(const ToolEvent& e) override;
    bool key(QKeyEvent* e) override;
    void leave() override;
    void paintOverlay(QPainter& p) override;
    QCursor cursor() const override;
    void deactivate() override;
    bool isBusy() const override { return m_mode != None; }

    static Comic::Look look(const ToolSettings& s);

private:
    enum Mode { None, Line, Corner, EdgeMove, Draw };
    struct Hit {
        Mode mode = None;
        Layer* panel = nullptr;
        int index = -1;
    };
    Hit hit(const QPointF& pos) const;
    Layer* panelAt(const QPointF& pos) const;
    Layer* activePanel() const;
    std::vector<Layer*> cutting() const; // panels the line goes through
    void aim(const ToolEvent& e);

    Mode m_mode = None;
    QPointF m_start, m_end;
    quint64 m_panel = 0;
    int m_index = -1;
    std::vector<std::pair<Comic::Edge, QPolygonF>> m_moving; // edges that move together, with their panels' old shapes
    QPolygonF m_old;
    Hit m_hover;
    bool m_changed = false;
};
