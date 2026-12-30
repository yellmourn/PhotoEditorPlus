#pragma once

#include "Lessons.h"

#include <QColor>
#include <QPointF>
#include <QPointer>
#include <QRect>
#include <QWidget>

#include <functional>

class QLabel;
class QMainWindow;
class QPushButton;
class QTimer;

// Shows a lesson step by step: a small card with the text, and a ring around the thing it talks about. It looks a few
// times a second whether the step is done and goes on by itself. Both are windows of their own, because the canvas of the
// graphics card would cover anything inside the main window.
class LessonCoach : public QWidget
{
    Q_OBJECT
public:
    // What the program looks like right now.
    struct State {
        bool document = false;
        QString tool, viewTool;   // tool bar entry; what the canvas uses (Free Transform...)
        QString history;          // changes with every step in the document
        bool selection = false, canRedo = false;
        double zoom = 0, angle = 0;
        QPointF center;
        QColor color;
        quint64 layer = 0;
        QString meta;
    };
    struct Host {
        std::function<State()> state;
        std::function<QRect(const QString& spot)> rect;  // on the screen; empty = not there now
        std::function<void(const QString& spot)> show;   // picks the tool, opens the menu or panel
        std::function<QString(const QString& kind, const QString& what)> word; // {menu:...}, {keys:...}, {tool:...}, {key:...}
        std::function<QRect()> canvas;                   // on the screen
        std::function<QWidget*()> canvasWidget;
        std::function<QWidget*()> browser;               // the window of the photo browser, if there is one
    };

    LessonCoach(QMainWindow* window, Host host);
    ~LessonCoach() override;

    void start(const Lesson& lesson);
    void stop();
    bool running() const { return isVisible(); }
    int step() const { return m_step; }
    const Lesson& lesson() const { return m_lesson; }
    void go(int step);
    void look();             // is the step done? (runs on a timer)
    QString text(const QString& raw) const; // with the words in {} filled in, as rich text
    static bool isDone(const QString& done, const State& before, const State& now, int clicks);

signals:
    void finished(const QString& id);
    void stopped();
    void anotherRequested();

protected:
    void paintEvent(QPaintEvent* e) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    bool eventFilter(QObject* o, QEvent* e) override;

private:
    friend class StudioChecks; // tests/StudioChecks.cpp
    void place();
    void placeRing();
    void follow();           // stays in front of the photo browser while a step is about it

    Host m_host;
    Lesson m_lesson;
    int m_step = 0;
    int m_clicks = 0;
    bool m_done = false;
    bool m_onBrowser = false;
    bool m_moved = false;    // dragged by the person: stays there
    QPoint m_grab;
    State m_before;
    QLabel *m_title, *m_count, *m_text, *m_ok;
    QPushButton *m_back, *m_show, *m_next;
    QPointer<QWidget> m_ring;
    QTimer* m_timer;
    QTimer* m_advance;
};
