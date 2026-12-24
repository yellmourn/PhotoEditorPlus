#pragma once

#include "Balloon.h"
#include "tools/Tool.h"

#include <QElapsedTimer>

// Speech Balloon: a drag draws a balloon; its corners, its tails (the dot at the tip and the one in the middle that
// bends it) and the balloon itself can be dragged, a double-click changes the words.
class BalloonTool : public Tool
{
public:
    using Tool::Tool;

    void press(const ToolEvent& e) override;
    void move(const ToolEvent& e) override;
    void release(const ToolEvent& e) override;
    bool key(QKeyEvent* e) override;
    void paintOverlay(QPainter& p) override;
    QCursor cursor() const override;
    void deactivate() override;
    bool isBusy() const override { return m_mode != None; }

    // "look" (style, line or colors of the options bar), "tail+", "tail-", "fit"
    void command(const QString& what);
    Layer* current() const;
    static CharStyle letters(const ToolSettings& s, const Document* d); // the font of new balloons

private:
    enum Mode { None, Draw, Body, Corner, Tip, Bend };
    struct Hit {
        Mode mode = None;
        int index = 0;
    };
    Hit hit(const QPointF& pos) const;
    void sync(); // the options bar shows the chosen balloon

    Mode m_mode = None;
    int m_index = 0;
    int m_tail = -1; // the one used last
    quint64 m_shape = 0;
    QPointF m_start, m_end;
    Balloon::Data m_old, m_now;
    bool m_changed = false;
    Hit m_hover;
    QElapsedTimer m_clicked;
    QPointF m_clickPos;
};
