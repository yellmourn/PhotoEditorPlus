#pragma once

#include "Adjustments.h"

#include <QPointer>
#include <QWidget>

#include <vector>

class Document;
class QTimer;
class QToolButton;

// Window > Adjustments: one click adds an adjustment layer; Adjustment Presets add a group of
// adjustment layers for a ready-made look, with small previews of the open image.
class AdjustmentsPanel : public QWidget
{
    Q_OBJECT
public:
    struct Preset {
        QString category;
        QString name;
        std::vector<AdjustmentData> layers; // bottom first
    };
    static const std::vector<Preset>& presets();
    // The preview of a preset on an image (used for the thumbnails).
    static QImage previewPreset(const QImage& img, const Preset& p);

    explicit AdjustmentsPanel(QWidget* parent = nullptr);
    void setDocument(Document* doc);

signals:
    void adjustmentRequested(int kind);
    void presetRequested(int index);

protected:
    void showEvent(QShowEvent* e) override;

private:
    void refreshThumbs();
    void nextThumb();

    QPointer<Document> m_doc;
    std::vector<QToolButton*> m_presetButtons;
    QTimer* m_thumbTimer = nullptr;
    QTimer* m_stepTimer = nullptr;  // makes the preset previews one by one
    QImage m_thumbSource;
    size_t m_nextThumb = 0;
};
