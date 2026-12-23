#pragma once

#include <QDialog>
#include <QImage>
#include <QRect>
#include <QTimer>

class MaskCanvas;
class QLabel;
class QLineEdit;
class QListWidget;
class QProgressBar;
class QPushButton;

// Type > Match Font: frame some lettering in the picture, type what it says, and pick from the installed fonts
// that look closest.
class MatchFontDialog : public QDialog
{
    Q_OBJECT
public:
    MatchFontDialog(const QImage& picture, const QRect& area, QWidget* parent);
    QString family() const { return m_family; }
    QString style() const { return m_style; }

private:
    void search();
    void setArea(const QRect& r);

    QImage m_picture;
    QRect m_area;
    QPointF m_from;
    bool m_drawing = false, m_searching = false;
    MaskCanvas* m_canvas;
    QLineEdit* m_text;
    QListWidget* m_list;
    QProgressBar* m_progress;
    QPushButton *m_find, *m_ok;
    QLabel* m_status;
    QString m_family, m_style;
};
