#pragma once

#include "Mockup.h"
#include "dialogs/PreviewDialog.h"

// File > Automate > Mockup: the picture on a shirt, a mug, a phone...
class MockupDialog : public PreviewDialog
{
    Q_OBJECT
public:
    // `layer`: the active layer alone (null = there is just one).
    MockupDialog(const QImage& picture, const QImage& layer, QWidget* parent = nullptr);
    QSize pixels() const;
    Mockup::Result result() const; // full size
    QString kindName() const;

private:
    const QImage& design() const;
    QImage m_picture, m_layer;
    QString m_kind;
};
