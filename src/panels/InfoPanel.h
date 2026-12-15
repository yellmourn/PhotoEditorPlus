#pragma once

#include <QWidget>

class QLabel;

// Shows the colour and position under the cursor and the document size.
class InfoPanel : public QWidget
{
    Q_OBJECT
public:
    explicit InfoPanel(QWidget* parent = nullptr);
    void setPixel(const QPoint& pos, const QColor& color);
    void clearPixel();
    void setDocumentInfo(const QSize& size, double dpi);
    void clearDocumentInfo();
    void setSamplers(const QStringList& lines); // Color Sampler readouts

private:
    QLabel* m_rgb = nullptr;
    QLabel* m_pos = nullptr;
    QLabel* m_cmyk = nullptr;
    QLabel* m_swatch = nullptr;
    QLabel* m_doc = nullptr;
    QLabel* m_samplers = nullptr;
};
