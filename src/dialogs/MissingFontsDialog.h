#pragma once

#include <QDialog>
#include <QMap>
#include <QStringList>

class Document;
class QFontComboBox;

// Shown when a file uses fonts that aren't installed: pick another font for each, or keep the text
// looking as it was saved until it is edited.
class MissingFontsDialog : public QDialog
{
    Q_OBJECT
public:
    MissingFontsDialog(const QString& fileName, const QStringList& fonts, QWidget* parent);

    // The fonts (families) the document's type layers use that aren't installed here.
    static QStringList missing(const Document* doc);
    // Asks, then replaces the fonts that were given another one. True when the document changed.
    static bool ask(Document* doc, QWidget* parent);
    static bool replace(Document* doc, const QMap<QString, QString>& fonts);

    QMap<QString, QString> choices() const; // missing family -> replacement (only the chosen ones)

private:
    QMap<QString, QFontComboBox*> m_boxes;
};
