#pragma once

#include <QPointer>
#include <QWidget>

class Document;
class QLabel;
class QComboBox;
class QListWidget;

// Layers panel. In Step 1 every document has a single "Background" layer;
// full layer editing arrives in Step 2.
class LayersPanel : public QWidget
{
    Q_OBJECT
public:
    explicit LayersPanel(QWidget* parent = nullptr);
    void setDocument(Document* doc);

private:
    void rebuild();

    QPointer<Document> m_doc;
    QComboBox* m_blend = nullptr;
    QLabel* m_opacity = nullptr;
    QListWidget* m_list = nullptr;
    QMetaObject::Connection m_conn;
};
