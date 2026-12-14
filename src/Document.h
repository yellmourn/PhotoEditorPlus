#pragma once

#include <QImage>
#include <QObject>
#include <QString>

// One open image. In Step 1 a document holds a single flattened image;
// layers arrive in Step 2.
class Document : public QObject
{
    Q_OBJECT
public:
    explicit Document(const QImage& image, QObject* parent = nullptr);

    static Document* createBlank(int width, int height, const QColor& fill, double dpi,
                                 const QString& name, QObject* parent = nullptr);
    static Document* load(const QString& path, QString* errorMessage, QObject* parent = nullptr);

    bool save(const QString& path, int jpegQuality, QString* errorMessage);

    const QImage& image() const { return m_image; }
    int width() const { return m_image.width(); }
    int height() const { return m_image.height(); }
    QSize size() const { return m_image.size(); }

    QString filePath() const { return m_filePath; }
    QString displayName() const;
    void setUntitledName(const QString& name) { m_untitledName = name; }
    bool isUntitled() const { return m_filePath.isEmpty(); }

    bool isModified() const { return m_modified; }
    void setModified(bool modified);

    double dpi() const { return m_dpi; }
    bool hasAlpha() const { return m_image.hasAlphaChannel(); }

    // Average colour of a square around (x, y); radius 0 is a single pixel.
    QColor sampleColor(int x, int y, int radius = 0) const;

signals:
    void modifiedChanged(bool modified);
    void imageChanged();

private:
    QImage m_image;
    QString m_filePath;
    QString m_untitledName;
    bool m_modified = false;
    double m_dpi = 72.0;
};
