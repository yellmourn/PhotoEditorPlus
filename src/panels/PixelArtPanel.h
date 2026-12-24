#pragma once

#include <QPointer>
#include <QWidget>

#include <vector>

class Document;
class QCheckBox;
class QLabel;
class QMenu;
class QToolButton;
struct ToolSettings;

// Window > Pixel Art: the document's palette (which can be locked) and its tiles. The panel shows and asks; the main
// window carries out command() (MainWindow::pixelCommand).
class PixelArtPanel : public QWidget
{
    Q_OBJECT
public:
    PixelArtPanel(ToolSettings* settings, QWidget* parent = nullptr);
    void setDocument(Document* doc);
    void refresh();

public slots:
    void fillPanelMenu(QMenu* menu);

signals:
    void command(const QString& what);
    void colorPicked(const QColor& c);
    void tilesPicked(); // the tool settings have the new choice

private:
    class Colors;
    class Tiles;
    void paletteMenu(QMenu* m);
    QPointer<Document> m_doc;
    ToolSettings* m_settings;
    Colors* m_colors;
    Tiles* m_tiles;
    QCheckBox *m_lock, *m_hard, *m_together;
    QLabel *m_tileText, *m_colorText;
    std::vector<QWidget*> m_needDoc;
    QList<QMetaObject::Connection> m_conns;
};
