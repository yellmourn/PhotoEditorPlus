#pragma once

#include <QPointer>
#include <QWidget>

class Document;
class QListWidget;
class QToolButton;
struct ToolSettings;

// Window > Paths: the document's saved paths and the Work Path.
class PathsPanel : public QWidget
{
    Q_OBJECT
public:
    PathsPanel(ToolSettings* settings, QWidget* parent = nullptr);
    void setDocument(Document* doc);

    // Also used by the panel menu / Select menu.
    void fillPath();
    void strokePath();
    void loadAsSelection();
    void makeWorkPath();
    void newPath();
    void deletePath();

private:
    void rebuild();
    QPointer<Document> m_doc;
    ToolSettings* m_settings;
    QListWidget* m_list = nullptr;
    QList<QMetaObject::Connection> m_conns;
    bool m_updating = false;
};
