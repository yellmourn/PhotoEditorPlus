#pragma once

#include "Sticker.h"
#include "dialogs/PreviewDialog.h"

#include <memory>

class QCheckBox;
class QDoubleSpinBox;
class QListWidget;
class QSpinBox;
class StickerSheet;

// File > Automate > Sticker Maker: pictures become stickers with a border and a cut line, on sheets to print and cut.
class StickerDialog : public PreviewDialog
{
    Q_OBJECT
public:
    struct Picture {
        QString name;
        QImage image; // ARGB32_Premultiplied
    };
    using Layers = std::function<std::vector<Picture>()>;
    // A mask of the main thing in a picture (Grayscale8, same size); null + *why when that isn't possible.
    using Subject = std::function<QImage(const QImage& picture, QWidget* parent, QString* why)>;
    // `layers`: every layer of the open picture; `subject` may be empty.
    StickerDialog(const Layers& layers, const Subject& subject, QWidget* parent = nullptr);

    void addFiles(const QStringList& files);
    void addPicture(const QImage& img, const QString& name);
    int stickerCount() const { return int(m_items.size()); }
    void setSize(int item, double mm);
    void setCopies(int item, int copies); // 0 = as many as fit

    static constexpr double kDpi = 300;
    struct Placed {
        QString name;
        QImage image;    // at `at` on the sheet, in pixels
        QPoint at;
    };
    struct SheetOut {
        QSize size;                    // pixels
        std::vector<Placed> stickers;
        std::vector<VectorPath> lines; // cut lines in pixels
        QImage flat() const;           // everything on a see-through sheet
    };
    std::vector<SheetOut> sheets() const;
    int sheetCount() const { return int(m_sheets.size()); }
    bool printsLines() const;          // the cut lines are printed (cutting by hand)

    // The files that are ticked, for a name without an ending. Returns what was written.
    QStringList fileNames(const QString& base) const;
    QStringList saveFiles(const QString& base, QString* why) const;
    const Sticker::Cut& cutOf(int item) const { return m_cuts[size_t(item)].cut; }

private:
    friend class MakerChecks; // tests/MakerChecks.cpp
    struct Item {
        QString name;
        QImage original;
        QImage plain;       // without its one-colored background; null = it has none
        QImage subject;     // cut out by the AI
        bool leaveOut = true; // use `plain`
        double mm = 75;     // the longer side, border included
        int copies = 0;
        const QImage& art() const { return !subject.isNull() ? subject : leaveOut && !plain.isNull() ? plain : original; }
    };
    struct Made {
        QString key;
        Sticker::Cut cut;
        QImage preview;
        double scale = 1;   // preview pixels per millimeter
    };
    Sticker::Look look() const;
    static Sticker::Look lookFrom(const QJsonObject& v);
    const Sticker::Machine& machine() const;
    QSizeF paper() const;
    QRectF usable() const;             // where stickers may be, on the paper
    QRectF frame(int sheet) const;     // the part of the paper that files show
    double bleed() const;
    void listChanged(int row);
    void showItem();
    void lay();                        // puts the stickers on the sheets
    void tick(const QString& key);
    void cutOutSubject();
    void askAndSave();

    std::vector<Item> m_items;
    std::vector<Made> m_cuts;
    Sticker::Sheets m_sheets;
    int m_page = 0;
    Layers m_layers;
    Subject m_subject;
    StickerSheet* m_sheet;
    QListWidget* m_list;
    QDoubleSpinBox* m_size;
    QSpinBox* m_copies;
    QCheckBox* m_plain;
    QWidget *m_around, *m_corners, *m_turn, *m_edge, *m_pager;
    QPushButton* m_save;
    QLabel *m_state, *m_steps, *m_saved;
    bool m_loading = false;
};
