#pragma once

#include "ai/AiMake.h"

#include <QDialog>
#include <QImage>

class QCheckBox;
class QLabel;
class QPushButton;
class QTimer;
class SliderRow;

// Edit > Rotate Object: drag the object (or use the sliders) to see it from another side.
class RotateObjectDialog : public QDialog
{
    Q_OBJECT
public:
    // below: the picture without the object, to show it in place (document size).
    RotateObjectDialog(const AiMake::Solid& solid, const QImage& below, QWidget* parent = nullptr);
    ~RotateObjectDialog() override;
    AiMake::Turn turn() const;
    bool redraw() const; // draw it cleanly with the generative model
    void setTurnForTest(const AiMake::Turn& t);
    bool waitForTest(int ms = 60000);

public slots:
    void done(int r) override;

private:
    void later();
    void preview();

    class Stage;
    AiMake::Solid m_solid;
    AiMake::Quiet* m_ai;
    Stage* m_stage;
    SliderRow *m_turn, *m_tilt, *m_lean;
    QCheckBox* m_redraw;
    QLabel* m_status;
    QTimer* m_timer;
    bool m_running = false, m_again = false, m_closing = false;
};
