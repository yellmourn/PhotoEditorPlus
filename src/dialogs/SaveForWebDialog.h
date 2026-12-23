#pragma once

#include "PsdKeep.h"

#include <QDialog>
#include <QImage>

#include <vector>

class QCheckBox;
class QComboBox;
class QLabel;
class QSlider;
class QSpinBox;
class QTimer;

// File › Export › Save for Web (Legacy): compare the original with the optimized result
// (GIF, PNG-8, PNG-24, JPEG), see the file size, resize, and save. Animated GIFs keep their frames.
class SaveForWebDialog : public QDialog
{
    Q_OBJECT
public:
    SaveForWebDialog(const std::vector<QImage>& frames, const std::vector<double>& delays, int loops,
                     const QString& baseName, QWidget* parent = nullptr);

    // Encodes with the current settings (for saving and the size readout).
    QByteArray encode() const;
    QString extension() const;
    // Author and copyright to put into the saved file.
    void setPhotoInfo(const std::vector<PsdKeep::Resource>& info) { m_photoInfo = info; }

protected:
    void showEvent(QShowEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;

private:
    void schedule();
    void update();
    std::vector<QImage> scaledFrames() const;

    std::vector<QImage> m_frames;
    std::vector<double> m_delays;
    QString m_base;
    QComboBox* m_format = nullptr;
    QComboBox* m_palette = nullptr;
    QSpinBox* m_colors = nullptr;
    QCheckBox* m_dither = nullptr;
    QCheckBox* m_transparency = nullptr;
    QSlider* m_quality = nullptr;
    QSpinBox* m_qualitySpin = nullptr;
    QCheckBox* m_progressive = nullptr;
    QSpinBox* m_width = nullptr;
    QSpinBox* m_height = nullptr;
    QSpinBox* m_percent = nullptr;
    QComboBox* m_loops = nullptr;
    QComboBox* m_zoom = nullptr;
    QLabel* m_original = nullptr;
    QLabel* m_optimized = nullptr;
    QLabel* m_info = nullptr;
    QWidget* m_indexedBox = nullptr;
    QWidget* m_jpegBox = nullptr;
    QTimer* m_timer = nullptr;
    QImage m_preview;
    std::vector<PsdKeep::Resource> m_photoInfo;
    bool m_sizing = false;
};
