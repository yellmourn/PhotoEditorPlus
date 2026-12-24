#pragma once

#include <QToolButton>

class QComboBox;
class QFrame;
class QListWidget;
struct ToolSettings;

// Options-bar button with the current MyPaint brush; opens a panel with all of them.
class MyPaintPicker : public QToolButton
{
    Q_OBJECT
public:
    explicit MyPaintPicker(ToolSettings* settings, QWidget* parent = nullptr);
    void refresh();

signals:
    void picked(); // another brush, with its size

private:
    void open();
    void fill();
    void choose(const QString& id);
    ToolSettings* m_settings;
    QFrame* m_panel = nullptr;
    QComboBox* m_group = nullptr;
    QListWidget* m_list = nullptr;
};
