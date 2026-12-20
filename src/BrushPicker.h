#pragma once

#include <QToolButton>

class QFrame;
class ScrubField;
class QSlider;
struct BrushParams;

// Options-bar button showing the current brush tip and size. Clicking it opens a
// panel with Size and Hardness sliders and a grid of ready-made round brushes.
class BrushPicker : public QToolButton
{
    Q_OBJECT
public:
    BrushPicker(BrushParams* params, QWidget* parent = nullptr);
    void refresh(); // re-read size/hardness
    void openPanelAt(const QPoint& global); // e.g. right-click on the canvas
    bool panelVisible() const;

signals:
    void changed();

private:
    void openPanel();
    void updateIcon();
    static QPixmap tipPixmap(int size, int hardness, int box, qreal dpr);

    BrushParams* m_params;
    QFrame* m_panel = nullptr;
    QPoint m_openAt;
    ScrubField* m_size = nullptr;
    ScrubField* m_hardness = nullptr;
    QSlider* m_sizeSlider = nullptr;
    QSlider* m_hardSlider = nullptr;
};
