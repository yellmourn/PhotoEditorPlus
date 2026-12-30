#pragma once

#include "PhotoText.h"
#include "ai/AiClient.h"
#include "tools/Tool.h"

#include <QTimer>

#include <functional>
#include <memory>

// Edit Photo Text: marks the words offline AI finds in the picture. A click turns a line into a type layer that looks
// the same, with the background filled in on a layer below it; a box around several lines does all of them.
class PhotoTextTool : public Tool
{
public:
    PhotoTextTool(CanvasView* view, ToolSettings* settings);
    ~PhotoTextTool() override;
    void press(const ToolEvent& e) override;
    void move(const ToolEvent& e) override;
    void release(const ToolEvent& e) override;
    void leave() override;
    bool key(QKeyEvent* e) override;
    void paintOverlay(QPainter& p) override;
    void deactivate() override;
    QCursor cursor() const override;
    bool isBusy() const override { return m_dragging; }

    static bool ready(); // the reader is on this PC
    // A stand-in for the reader, for the checks.
    static void setReader(std::function<AiResult(const QImage&)> reader);

    const QVector<PhotoText::Line>& lines() const { return m_lines; }
    bool looked() const; // the picture as it is now has been read

private:
    void look();                                  // reads the picture in the background
    void take(const QRectF& box, const QPointF& at); // a box (or, when empty, the line at a point)
    QVector<PhotoText::Line> hit(const QVector<PhotoText::Line>& lines, const QRectF& box, const QPointF& at) const;
    QVector<PhotoText::Line> closer(const QRectF& box, const QPointF& at, QString* why);
    bool rebuild(QVector<PhotoText::Line> lines, QString* why);
    QImage picture() const;                       // without the type layers on top of it
    int typeAbove() const;                        // index of the first of those in the layer tree

    QVector<PhotoText::Line> m_lines;
    qint64 m_key = 0, m_askedKey = 0;             // the picture they were found in, and the one being read
    bool m_asking = false, m_failed = false;
    int m_hover = -1;
    bool m_dragging = false;
    QPointF m_start, m_end;
    bool m_later = false;                         // clicked before the words were found
    QRectF m_laterBox;
    QPointF m_laterAt;
    QTimer m_wait;
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);
};
