#pragma once

#include <QImage>
#include <QPointer>
#include <QWidget>

#include <map>
#include <vector>

class Document;
class QCheckBox;
class QComboBox;
class QLabel;
class QListWidget;
class QMenu;
class QPushButton;
class QStackedWidget;
class QTimer;
class QToolButton;
class ScrubField;

// Window > Sprite Animation (SpriteAnim.h): the animations of a game figure, a small stage that plays them, and the frames.
// The panel shows and asks; the main window carries out command() (MainWindow::spriteCommand).
class SpritePanel : public QWidget
{
    Q_OBJECT
public:
    explicit SpritePanel(QWidget* parent = nullptr);
    void setDocument(Document* doc);
    void refresh();
    std::vector<int> selectedFrames() const; // at least the current one
    void setPlaying(bool on);
    bool playing() const { return m_playing; }
    int shownFrame() const { return m_shown; } // on the stage

public slots:
    void fillPanelMenu(QMenu* menu);

signals:
    void command(const QString& what);

protected:
    void showEvent(QShowEvent* e) override;
    void hideEvent(QHideEvent* e) override;

private:
    class Stage;
    class Strip;
    void later();                       // refresh soon, once for many changes
    void step();
    std::vector<int> played() const;    // the frames that play: the selected ones when there are several
    const QImage& picture(int frame);   // for the stage
    void showBehind();
    void updateTexts();

    QPointer<Document> m_doc;
    QStackedWidget* m_pages;
    QPushButton* m_useLayers;
    QComboBox *m_anims, *m_way, *m_behind;
    Stage* m_stage;
    QToolButton* m_play;
    ScrubField *m_speed, *m_count, *m_strength;
    QLabel* m_note;
    Strip* m_strip;
    QTimer *m_timer, *m_later;
    std::vector<quint64> m_ids;                   // the frames in the strip
    quint64 m_anim = 0;
    struct Kept {
        quint64 key = 0;
        QImage image;
    };
    std::map<quint64, Kept> m_pictures;           // by layer id
    std::map<quint64, quint64> m_thumbs;          // what each thumbnail was made from
    bool m_playing = false, m_filling = false;
    int m_at = 0, m_shown = -1;
    QList<QMetaObject::Connection> m_conns;
};
