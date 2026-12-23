#pragma once

#include "Adjustments.h"

#include <QDialog>
#include <QImage>
#include <QPointer>

#include <memory>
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
    void put(const QImage& img);

    Document* m_doc;
    std::shared_ptr<Layer> m_grey; // a layer mask or an alpha channel is adjusted instead of the layer
    Layer* m_layer;
    QImage m_base;
    QTimer* m_timer;
    QCheckBox* m_previewBox;
    QString m_title;
};

class AdjustmentEditor;

// Image > Adjustments: one dialog for every kind of adjustment.
class AdjustmentEditDialog : public AdjustmentDialog
{
    Q_OBJECT
public:
    AdjustmentEditDialog(Document* doc, AdjKind kind, QWidget* parent);
    AdjustmentData result() const;
protected:
    QImage compute(const QImage& base) override;
    void done(int result) override;
private:
    AdjustmentEditor* m_editor = nullptr;
};
