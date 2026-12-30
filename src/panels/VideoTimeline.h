#pragma once

#include "Audio.h"
#include "Video.h"

#include <QPointer>
#include <QWidget>

class Document;
class Layer;
class QMenu;

// The video timeline view: a time ruler with the playhead, and one track per top-level layer
// with its clip. Drag a clip to move it, drag its ends to trim, drag in the ruler to scrub,
// right-click a clip for fades and Split at Playhead.
class VideoTimeline : public QWidget
{
    Q_OBJECT
public:
    explicit VideoTimeline(QWidget* parent = nullptr);
    void setDocument(Document* doc);
    void setZoom(double z); // 1 = whole timeline fits
    QSize sizeHint() const override { return {600, 160}; }
    // "Start Transition" / "End Transition" submenus for a clip (timeline right-click and the
    // panel's Transitions button).
    static void addTransitionMenus(QMenu* menu, Document* doc, quint64 layerId, QWidget* dialogParent);

signals:
    void timeScrubbed(); // the playhead moved
    void addAudioRequested();
    void animateRequested(); // Animate on Canvas

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void wheelEvent(QWheelEvent* e) override;
    void contextMenuEvent(QContextMenuEvent* e) override;

private:
    friend class StudioChecks; // tests/StudioChecks.cpp
    enum Drag { None, Scrub, Move, TrimStart, TrimEnd, KeyMove };
    std::vector<Layer*> tracks() const;
    double pxPerSec() const;
    double xToTime(double x) const;
    double timeToX(double t) const;
    QRectF clipRect(int track, const Video::Clip& c, double end) const;
    int trackAt(double y) const;     // layer rows only (-1 elsewhere)
    int audioRowAt(double y) const;  // audio clip index (-1 elsewhere; >= clip count = the empty row)
    int audioRowCount() const;
    QRectF audioRect(int row, const Audio::Clip& c) const;
    void audioMenu(const QPoint& globalPos, int index);
    double snap(double t, double px) const;
    int keyframeAt(const QPointF& pos, int track) const; // index of the keyframe under the pointer, or -1

    QPointer<Document> m_doc;
    double m_zoom = 1;
    double m_scroll = 0; // seconds hidden on the left
    Drag m_drag = None;
    quint64 m_dragLayer = 0;
    Video::Clip m_dragClip;
    double m_dragEnd = 0;
    int m_dragKey = -1;
    double m_pressTime = 0;
    Video::Clip m_origClip;
    double m_origEnd = 0;
    int m_dragAudio = -1; // audio clip being dragged
    Audio::Clip m_audioOrig, m_audioDrag;
    double m_audioMax = 0; // seconds of sound in the file after the in-point
};
