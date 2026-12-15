#pragma once

#include <QPointer>
#include <QWidget>

class Document;
class QComboBox;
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

signals:
    void exportRequested();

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
    QToolButton *m_first = nullptr, *m_prev = nullptr, *m_play = nullptr, *m_next = nullptr, *m_tween = nullptr,
                *m_new = nullptr, *m_delete = nullptr, *m_menu = nullptr;
    QTimer* m_timer = nullptr;
    QTimer* m_thumbTimer = nullptr;
    int m_playFrame = -1;
    int m_playedLoops = 0;
    bool m_updating = false;
};
