#pragma once

#include <QWidget>

class OptionsBar;
class PictureStrip;
class QLabel;
class QListWidget;
class QScrollArea;

// Tool Options (Krita and GIMP styles): the options bar's pages as a panel, with the tool's name on top.
class ToolOptionsPanel : public QWidget
{
    Q_OBJECT
public:
    explicit ToolOptionsPanel(OptionsBar* bar, QWidget* parent = nullptr);
    void setTool(const QString& name);
    void takePages();  // from the bar
    void applyLook();

protected:
    void resizeEvent(QResizeEvent*) override;

private:
    void fit();
    QWidget* m_page = nullptr; // the options shown last
    OptionsBar* m_bar;
    QLabel* m_name;
    QScrollArea* m_scroll;
    QWidget* m_body;
    QWidget* m_buttons;
};

// Images (GIMP style): the open pictures as a list.
class ImagesPanel : public QWidget
{
    Q_OBJECT
public:
    explicit ImagesPanel(QWidget* parent = nullptr);
    PictureStrip* strip() const { return m_strip; }

private:
    PictureStrip* m_strip;
};

// Document History (GIMP style): files opened lately.
class RecentFilesPanel : public QWidget
{
    Q_OBJECT
public:
    explicit RecentFilesPanel(QWidget* parent = nullptr);
    void setFiles(const QStringList& paths);

signals:
    void openRequested(const QString& path);

private:
    QListWidget* m_list;
};
