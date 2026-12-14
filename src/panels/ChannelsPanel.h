#pragma once

#include <QPointer>
#include <QWidget>

class Document;
class QTreeWidget;
class QTreeWidgetItem;
class QTimer;

// Window > Channels: the colour channels of the image plus saved selections (alpha channels).
class ChannelsPanel : public QWidget
{
    Q_OBJECT
public:
    explicit ChannelsPanel(QWidget* parent = nullptr);
    void setDocument(Document* doc);

    // Also used by menus.
    void loadAsSelection(int alphaIndex, int op = 0); // op: 0 replace, 1 add, 2 subtract, 3 intersect
    void saveSelection();
    void newChannel();
    void duplicateChannel();
    void deleteChannel();
    void channelOptions(int alphaIndex);

private:
    void rebuild();
    void refreshThumbs();
    int channelOf(QTreeWidgetItem* it) const;

    QPointer<Document> m_doc;
    QTreeWidget* m_tree = nullptr;
    QTimer* m_thumbTimer = nullptr;
    QList<QMetaObject::Connection> m_conns;
    bool m_updating = false;
};
