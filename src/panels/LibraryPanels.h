#pragma once

#include <QJsonObject>
#include <QWidget>

#include <functional>

class Document;
class QComboBox;
class QFontComboBox;
class QLabel;
class QListWidget;
class QMenu;
class QTableWidget;
class QTextEdit;
class QCheckBox;
class QDoubleSpinBox;
class QSlider;
struct ToolSettings;

// Panels added in Batch D: preset libraries (Gradients, Patterns, Shapes, Styles, Character and
// Paragraph Styles), Glyphs, Notes, Measurement Log and Clone Source.

// A grid of preset swatches with New / Delete buttons. The owner fills it through callbacks.
class PresetGridPanel : public QWidget
{
    Q_OBJECT
public:
    struct Item {
        QString name;
        QImage icon;
        bool removable = false;
    };
    PresetGridPanel(const QString& newTip, const QString& emptyText, QWidget* parent = nullptr);
    std::function<std::vector<Item>()> items;
    void reload();
    void setCurrent(int index);
    int current() const;
    std::function<void(QMenu*)> menuExtras; // more items for the panel menu

public slots:
    void fillPanelMenu(QMenu* menu);

signals:
    void chosen(int index);           // click
    void activated(int index);        // double-click
    void newRequested();
    void deleteRequested(int index);
    void renameRequested(int index);

private:
    QListWidget* m_list;
    QLabel* m_empty;
};

class NotesPanel : public QWidget
{
    Q_OBJECT
public:
    explicit NotesPanel(QWidget* parent = nullptr);
    void setDocument(Document* doc);
    void refresh();

private:
    Document* m_doc = nullptr;
    QLabel* m_header;
    QTextEdit* m_text;
    bool m_loading = false;
    void step(int delta);
};

class MeasurementLogPanel : public QWidget
{
    Q_OBJECT
public:
    explicit MeasurementLogPanel(QWidget* parent = nullptr);
    void setDocument(Document* doc, const QString& docName);
    void refresh();
    // Adds a row from the selection, the ruler or the current count group.
    static void record(Document* doc, const QString& docName, const QString& source);

private:
    Document* m_doc = nullptr;
    QString m_docName;
    QTableWidget* m_table;
};

class GlyphsPanel : public QWidget
{
    Q_OBJECT
public:
    explicit GlyphsPanel(QWidget* parent = nullptr);

signals:
    void glyphChosen(const QString& text, const QString& family);

private:
    QFontComboBox* m_font;
    QComboBox* m_range;
    QListWidget* m_grid;
    void fill();
};

class CloneSourcePanel : public QWidget
{
    Q_OBJECT
public:
    CloneSourcePanel(ToolSettings* settings, QWidget* parent = nullptr);
    void refresh();

signals:
    void changed();

private:
    ToolSettings* m_settings;
    std::vector<std::function<void()>> m_sync;
};
