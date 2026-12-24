#pragma once

#include <QWidget>

class QGridLayout;
class QLabel;
class QMenuBar;

// The top of the main window (its menu widget): the menu bar with the program's icon and the window buttons.
//   Standard, Affinity style: all in one row.
//   Krita, GIMP styles:       a title row above the menus.
//   Paint.NET style:          title, menus and command buttons on the left, the open pictures beside them,
//                             the window switches on the right.
class TopBar : public QWidget
{
    Q_OBJECT
public:
    explicit TopBar(QWidget* parent);

    QMenuBar* menus() const { return m_menus; }
    void setWindowButtons(QWidget* buttons); // null where the system draws the title bar
    void setLook(int style);
    void setTitle(const QString& text);
    // Paint.NET style: the command buttons, the strip of open pictures and the switches at the right end.
    void setParts(QWidget* commands, QWidget* pictures, QWidget* switches);
    // An empty spot that moves the window.
    bool isCaption(const QPoint& local) const;

protected:
    void paintEvent(QPaintEvent*) override;

private:
    QMenuBar* m_menus;
    QLabel* m_icon;
    QLabel* m_title;
    QWidget* m_buttons = nullptr;
    QWidget* m_commands = nullptr;
    QWidget* m_pictures = nullptr;
    QWidget* m_switches = nullptr;
    int m_style = -1;
};
