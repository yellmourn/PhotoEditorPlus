#pragma once

#include "Audio.h"

#include <QElapsedTimer>
#include <QPointer>
#include <QWidget>

class Document;
class QComboBox;
class QSlider;
class VideoTimeline;
class QListWidget;
class QPushButton;
class QStackedWidget;
class QTimer;
class QToolButton;

// Window > Timeline: frame animation. Frames along the bottom with their delays, looping,
// play controls, tween, new/delete frame; exporting is File › Export › Save for Web or Save As GIF.
class TimelinePanel : public QWidget
{
    Q_OBJECT
public:
    explicit TimelinePanel(QWidget* parent = nullptr);
    void setDocument(Document* doc);
    void stop();
    void onionDialog();

signals:
    void exportRequested();
    void importVideoRequested();
    void renderVideoRequested();
    void addAudioRequested();
    void animateRequested();

private:
    void rebuild();
    void refreshCurrentThumb();
    void delayMenu(const std::vector<int>& frames, const QPoint& globalPos);
    void tweenDialog();
    std::vector<int> selectedFrames() const;
    void togglePlay();
    void step(int to);

    QPointer<Document> m_doc;
    QStackedWidget* m_stack = nullptr;
    QPushButton* m_create = nullptr;
    QListWidget* m_list = nullptr;
    QComboBox* m_loops = nullptr;
    QToolButton *m_first = nullptr, *m_prev = nullptr, *m_play = nullptr, *m_next = nullptr, *m_tween = nullptr, *m_animate = nullptr,
                *m_new = nullptr, *m_delete = nullptr, *m_menu = nullptr;
    QPushButton* m_createVideo = nullptr;
    VideoTimeline* m_video = nullptr;
    QComboBox* m_fps = nullptr;
    QToolButton* m_duration = nullptr;
    QSlider* m_zoom = nullptr;
    QTimer* m_videoTimer = nullptr;
    void videoStep(int frames);
    void toggleVideoPlay();
    void stopVideo();
    void startSound(double from);
    Audio::Player* m_player = nullptr;
    QElapsedTimer m_clock;   // playback follows the clock (and the sound), skipping frames if drawing is slow
    double m_playStart = 0;
    QTimer* m_timer = nullptr;
    QTimer* m_thumbTimer = nullptr;
    int m_playFrame = -1;
    int m_playedLoops = 0;
    bool m_updating = false;
};
