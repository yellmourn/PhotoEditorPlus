#pragma once

#include <QDialog>
#include <QImage>
#include <QPointer>

#include <vector>

class Document;
class Layer;
class QCheckBox;
class QComboBox;
class QTimer;

// Base for adjustment dialogs: applies the effect to the active layer as a live
// preview, keeps it on OK and puts the original back on Cancel.
class AdjustmentDialog : public QDialog
{
    Q_OBJECT
public:
    AdjustmentDialog(Document* doc, const QString& title, QWidget* parent);
    static bool canAdjust(Document* doc, QWidget* parent);

protected:
    virtual QImage compute(const QImage& base) = 0;
    void finishLayout(QLayout* controls);
    void schedulePreview();
    const QImage& base() const { return m_base; }
    Layer* layer() const { return m_layer; }
    Document* document() const { return m_doc; }

    void done(int result) override;

private:
    void preview();

    Document* m_doc;
    Layer* m_layer;
    QImage m_base;
    QTimer* m_timer;
    QCheckBox* m_previewBox;
    QString m_title;
};

class BrightnessContrastDialog : public AdjustmentDialog
{
    Q_OBJECT
public:
    BrightnessContrastDialog(Document* doc, QWidget* parent);
protected:
    QImage compute(const QImage& base) override;
private:
    int m_brightness = 0, m_contrast = 0;
};

class HueSaturationDialog : public AdjustmentDialog
{
    Q_OBJECT
public:
    HueSaturationDialog(Document* doc, QWidget* parent);
protected:
    QImage compute(const QImage& base) override;
private:
    int m_hue = 0, m_sat = 0, m_light = 0;
    bool m_colorize = false;
};

class HistogramWidget;

class LevelsDialog : public AdjustmentDialog
{
    Q_OBJECT
public:
    LevelsDialog(Document* doc, QWidget* parent);
protected:
    QImage compute(const QImage& base) override;
private:
    struct Params { int inBlack = 0, inWhite = 255, outBlack = 0, outWhite = 255; double gamma = 1.0; };
    Params m_params[4]; // RGB, R, G, B
    int m_channel = 0;
};

class CurveWidget;

class CurvesDialog : public AdjustmentDialog
{
    Q_OBJECT
public:
    CurvesDialog(Document* doc, QWidget* parent);
protected:
    QImage compute(const QImage& base) override;
private:
    std::vector<QPointF> m_points[4]; // RGB, R, G, B
    int m_channel = 0;
    CurveWidget* m_curve = nullptr;
};
