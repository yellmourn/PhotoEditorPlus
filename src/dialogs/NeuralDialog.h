#pragma once

#include "ai/AiMake.h"

#include <QDialog>
#include <QImage>
#include <QList>

class MaskCanvas;
class QCheckBox;
class QComboBox;
class QLabel;
class QListWidget;
class QProgressBar;
class QPushButton;
class QStackedWidget;
class QTimer;
class SliderRow;

// Filter > Neural Filters: the list of filters on the left, a preview, and the chosen filter's settings on the
// right. The preview works on a smaller copy of big pictures; the caller runs settings() on the real one.
class NeuralDialog : public QDialog
{
    Q_OBJECT
public:
    explicit NeuralDialog(const QImage& picture, QWidget* parent = nullptr);
    ~NeuralDialog() override;

    AiMake::Neural settings() const;
    QString filterName() const;
    // The faces in the picture itself (not in the preview's copy).
    QList<AiMake::Face> faces() const;
    bool waitForTest(int ms = 120000); // until the preview shows the current settings
    const QImage& previewForTest() const { return m_shown; }
    void chooseForTest(int filter, const AiMake::Neural& s);

public slots:
    void done(int r) override;

private:
    struct Entry {
        AiMake::Neural::Kind kind;
        QString name, task, hint;
    };
    void buildPages(QStackedWidget* pages);
    void fillLooks(const QString& select);
    void chosen();
    void later();       // settings changed: preview soon
    void preview();
    void loadFace();
    void showFaces(QPainter& p);
    bool installed(const Entry& e) const;

    QImage m_picture;   // what the preview works on
    double m_k = 1;     // its size / the real size
    QImage m_shown;
    QList<Entry> m_entries;
    QList<AiMake::Face> m_faces; // in m_picture
    bool m_facesKnown = false;
    AiMake::Neural m_s;
    int m_face = 0;
    AiMake::Quiet* m_ai;
    QTimer* m_timer;
    bool m_running = false, m_again = false, m_closing = false, m_loading = false;

    QListWidget* m_list;
    QStackedWidget* m_pages;
    MaskCanvas* m_canvas;
    QLabel *m_status, *m_hint;
    QProgressBar* m_bar;
    QCheckBox* m_before;
    QPushButton* m_ok = nullptr;
    // Pages
    SliderRow *m_blur, *m_smooth;
    QLabel* m_which;
    QList<QPair<QString, SliderRow*>> m_moves; // face settings: key, slider
    SliderRow *m_colorStrength, *m_saturation, *m_warmth;
    QListWidget* m_looks;
    SliderRow *m_styleStrength, *m_strokes;
    QCheckBox* m_keepColors;
    SliderRow *m_clear, *m_noise, *m_jpeg;
    QCheckBox* m_alsoColor;
};
