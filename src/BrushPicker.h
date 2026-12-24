#pragma once

#include <QToolButton>

class QFrame;
class ScrubField;
class QSlider;
struct BrushParams;
struct ToolSettings;

// Options-bar button showing the current brush tip and size. Clicking it opens a
// panel with Size and Hardness sliders and every brush preset.
class BrushPicker : public QToolButton
{
    Q_OBJECT
public:
    BrushPicker(BrushParams* params, ToolSettings* settings, QWidget* parent = nullptr);
    void refresh(); // re-read size/hardness
    void setCard(int box); // other workspace styles: the tip in black on a white card of this size, no number
    void openPanelAt(const QPoint& global); // e.g. right-click on the canvas
    bool panelVisible() const;

signals:
    void changed();

private:
    int m_card = 0;
    void openPanel();
    void applyLook();
    void updateIcon();
    QPixmap tipPixmap(int box, qreal dpr) const;

    BrushParams* m_params;
    ToolSettings* m_settings;
    qint64 m_iconTip = -1; // the tip, size and hardness the icon shows
    int m_iconSize = -1, m_iconHardness = -1;
    QFrame* m_panel = nullptr;
    QPoint m_openAt;
    ScrubField* m_size = nullptr;
    ScrubField* m_hardness = nullptr;
    QSlider* m_sizeSlider = nullptr;
    QSlider* m_hardSlider = nullptr;
};
