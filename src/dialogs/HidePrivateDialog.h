#pragma once

#include "Privacy.h"

#include <QDialog>
#include <QImage>

#include <array>
#include <functional>
#include <vector>

class MaskCanvas;
class QComboBox;
class QLabel;
class QProgressBar;
class QPushButton;
class QToolButton;
class QTreeWidget;
class QTreeWidgetItem;
class SliderRow;

// Edit > Hide Private Things: faces, license plates and words that were found in the photo. A click hides one or shows it again,
// dragging a box hides anything else.
class HidePrivateDialog : public QDialog
{
    Q_OBJECT
public:
    // Finds one kind of thing; the checks pass a stand-in for the AI. The list of kinds = what can be looked for.
    using Finder = std::function<bool(Privacy::Kind kind, const QImage& picture, QList<Privacy::Thing>* out, QString* why)>;
    explicit HidePrivateDialog(const QImage& picture, QWidget* parent = nullptr, Finder finder = {});

    Privacy::Cover result() const; // everything that is ticked, for a layer on top
    int hidden() const;
    bool wantsWords() const { return m_wantsWords; } // closed to get the pack that reads words

    bool isLooking() const { return m_looking; }
    MaskCanvas* canvas() const { return m_canvas; }

protected:
    void showEvent(QShowEvent* e) override;
    void done(int r) override;

private:
    struct Piece {
        Privacy::Thing thing;
        QPainterPath outline;
        Privacy::Cover cover;            // made when it is needed
        QTreeWidgetItem* item = nullptr;
    };
    void look();       // for everything, one kind after the other
    void fillList();
    void add(Privacy::Thing t);
    void lookChanged();
    void refresh();
    void paint(QPainter& p);
    int pieceAt(QPointF at) const;
    Privacy::Look settings() const;

    Finder m_finder;
    bool m_standIn;
    AiMake::Quiet* m_ai;
    QImage m_picture;
    std::vector<Piece> m_pieces;
    std::array<QTreeWidgetItem*, 4> m_groups{};
    quint32 m_seed;
    QColor m_color = Qt::black;
    int m_hover = -1;
    bool m_started = false, m_looking = false, m_closing = false, m_wantsWords = false;
    QPointF m_from, m_to;
    bool m_pressed = false, m_drawing = false;
    MaskCanvas* m_canvas;
    QTreeWidget* m_list;
    QComboBox* m_style;
    SliderRow* m_strength;
    QWidget* m_colorRow;
    QToolButton* m_colorButton;
    QProgressBar* m_bar;
    QLabel *m_message, *m_status;
    QPushButton* m_ok;
};
