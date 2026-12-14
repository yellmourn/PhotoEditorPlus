#pragma once

#include <QPointer>
#include <QWidget>

class Document;
class QListWidget;
class QToolButton;

// Window > Layer Comps: save and switch between layouts of the same document.
class LayerCompsPanel : public QWidget
{
    Q_OBJECT
public:
    explicit LayerCompsPanel(QWidget* parent = nullptr);
    void setDocument(Document* doc);

private:
    void rebuild();
    bool editDialog(QString& name, QString& comment, int& flags, bool isNew);
    int currentComp() const; // -1 for "Last Document State" or nothing

    QPointer<Document> m_doc;
    QListWidget* m_list = nullptr;
    QToolButton *m_prev = nullptr, *m_next = nullptr, *m_update = nullptr, *m_new = nullptr, *m_delete = nullptr;
    bool m_updating = false;
};
