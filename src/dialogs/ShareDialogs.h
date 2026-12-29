#pragma once

#include "Collage.h"
#include "dialogs/PreviewDialog.h"
#include "dialogs/SheetCanvas.h"

class QComboBox;
class QDoubleSpinBox;
class QListWidget;
class QSpinBox;

// File > Export > Watermark.
class WatermarkDialog : public PreviewDialog
{
    Q_OBJECT
public:
    WatermarkDialog(const QImage& picture, bool canPlace, QWidget* parent = nullptr);
    bool wantsLayer() const { return m_layer; } // "Add to This Picture"

private:
    QImage m_small;
    bool m_layer = false;
};

// Layer > New > QR Code.
class QrDialog : public PreviewDialog
{
    Q_OBJECT
public:
    QrDialog(const QJsonObject& start, QWidget* parent = nullptr);
    QImage picture(int px) const;

private:
    void pages();
    std::vector<QWidget*> m_pages;
    QLabel* m_state;
};

// Photos on a page: shared by the collage and the print layout.
class SheetDialog : public PreviewDialog
{
    Q_OBJECT
public:
    void addPhotos(const QStringList& files);
    void addPicture(const QImage& img, const QString& name);
    int photoCount() const { return int(m_photos.size()); }
    SheetCanvas* sheet() const { return m_sheet; }

protected:
    friend class StudioChecks; // tests/StudioChecks.cpp
    SheetDialog(const QString& title, const QString& id, QWidget* parent);
    void photoButtons();
    virtual void photosChanged() = 0;
    virtual void removed(int photo) { Q_UNUSED(photo); }
    std::vector<Sheet::Photo> m_photos;
    SheetCanvas* m_sheet;
};

// File > Automate > Collage.
class CollageDialog : public SheetDialog
{
    Q_OBJECT
public:
    struct Piece {       // one photo, ready to be a layer
        QString name;
        QImage image;    // placed at `at`
        QPointF at;
        QImage mask;     // Grayscale8 at maskAt; null = none
        QPoint maskAt;
    };
    explicit CollageDialog(QWidget* parent = nullptr);
    QSize pixels() const;
    std::vector<Piece> pieces() const;   // full size
    int layoutCount() const { return int(m_layouts.size()); }

private:
    void photosChanged() override { arrange(true); }
    void arrange(bool keepPlaces);
    void drawChoices();
    std::vector<Collage::Layout> m_layouts;
    QListWidget* m_choices;
    std::vector<int> m_order;            // which photo is in which cell
    unsigned m_seed = 1;
};

// File > Print Layout.
class PrintLayoutDialog : public SheetDialog
{
    Q_OBJECT
public:
    // Finds the head in a photo: from the top of the hair to the chin (photo fractions); null = none found.
    using HeadFinder = std::function<QRectF(const QImage&)>;
    explicit PrintLayoutDialog(const HeadFinder& heads, QWidget* parent = nullptr);
    std::vector<QImage> sheets() const;  // full size
    double dpi() const { return num("dpi"); }
    bool wantsPrint() const { return m_print; }
    int sheetCount() const { return int(m_pages.size()); }
    void setSize(int item, const QString& name); // one of the sizes in the list

private:
    struct Item {
        QSizeF mm{50.8, 50.8};
        QString size;     // its name in the list
        int copies = 0;   // 0 = as many as fit on one sheet
        bool centered = false; // the face was placed already
    };
    void photosChanged() override;
    void removed(int photo) override;
    void pack();
    void showItem(int i);
    void placeHead(int i);
    QSizeF paper() const;
    void drawCuts(QPainter& p, int page) const;
    HeadFinder m_heads;
    std::vector<Item> m_items;
    std::vector<std::vector<Collage::Placed>> m_pages;
    int m_page = 0;
    QListWidget* m_list;
    QComboBox* m_size;
    QDoubleSpinBox *m_w, *m_h;
    QSpinBox* m_copies;
    QLabel* m_state;
    QWidget* m_pager;
    bool m_loading = false, m_print = false;
};
