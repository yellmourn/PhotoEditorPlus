#pragma once

#include "ToolSettings.h"
#include "ai/AiEdit.h"

#include <QDialog>
#include <QImage>

#include <functional>
#include <vector>

class Document;
class MaskCanvas;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QPushButton;
class SliderRow;

// Select by Typing: type "the red car" or "all the windows", look at what was found, and take what is ticked.
class SelectByTypingDialog : public QDialog
{
    Q_OBJECT
public:
    // Finds things by their names; the checks pass a stand-in for the AI.
    using Finder = std::function<bool(const QImage& picture, const QStringList& phrases, QList<AiEdit::Match>* out, QString* why)>;
    explicit SelectByTypingDialog(Document* doc, QWidget* parent = nullptr, Finder finder = {});

    QImage mask() const; // picture-sized: everything ticked, with its outline fitted to the picture
    SelectionMode mode() const;

private:
    struct Piece {
        AiEdit::Match match;
        QImage small;                    // Grayscale8, overlay size
        bool on = true;
        QListWidgetItem* item = nullptr; // null = not sure enough for the slider
    };
    void find();
    void fillList();
    void redraw();
    void readyFor(bool select); // which button Enter presses
    int pieceAt(QPointF at) const;

    Finder m_finder;
    QImage m_picture, m_look; // the document, and the copy the AI looks at
    QSize m_overlaySize;
    QImage m_overlay;
    QStringList m_asked;
    std::vector<Piece> m_pieces;
    int m_hover = -1;
    MaskCanvas* m_canvas;
    QLineEdit* m_text;
    QPushButton *m_find, *m_ok;
    QListWidget* m_list;
    SliderRow* m_sure;
    QComboBox* m_mode;
    QLabel *m_status, *m_message;
};
