#pragma once

#include "Gmic.h"

#include <QDialog>
#include <QHash>
#include <QJsonObject>

#include <functional>

class GmicPreview;
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QScrollArea;
class QTimer;
class QToolButton;
class QTreeWidget;
class QTreeWidgetItem;

// The settings of one G'MIC filter, built from its definition.
class GmicSettings : public QWidget
{
    Q_OBJECT
public:
    GmicSettings(const Gmic::Filter& f, const QStringList& start, QWidget* parent);
    const std::vector<Gmic::Param>& params() const { return m_params; }
    QStringList values() const { return m_values; }
    void setValues(const QStringList& v);     // null entries stay as they are
    void setVisibility(const QList<int>& v);  // from the filter; empty = as defined
    int valueIndex(size_t param) const { return m_index[param]; } // -1 = has none
    void setValue(int index, const QString& v, bool redraw = true); // e.g. a point dragged in the preview

signals:
    void changed();
    void pressed(int index); // a button: its value is "1" for one run

private:
    void build(size_t i, class QGridLayout* grid, int row);
    std::vector<Gmic::Param> m_params;
    std::vector<int> m_index;
    QStringList m_values;
    std::vector<QList<QWidget*>> m_widgets;            // per parameter
    std::vector<std::function<void()>> m_sync;         // per parameter: shows its value again
};

// Filter > G'MIC: every filter by category with a search field, a live preview and the settings.
class GmicDialog : public QDialog
{
    Q_OBJECT
public:
    enum Input { OnlyThis = 1, ThisAndBelow = 3, ThisAndAbove = 4, AllVisible = 5 }; // G'MIC's own numbers
    enum Output { Replace = 0, NewLayers = 1 };
    // The pictures a filter gets for a choice of input, topmost first.
    using Source = std::function<std::vector<Gmic::Picture>(int input)>;

    // `layers` = other layers can take part and results can become new layers. `fixed` = only this filter (smart filters).
    GmicDialog(const QString& id, const QJsonObject& params, Source source, bool layers, bool fixed, QWidget* parent);
    ~GmicDialog() override;

    QString filterId() const { return m_filter ? m_filter->id : QString(); }
    QJsonObject params() const;
    bool showing() const;                 // for checks: a preview is there and nothing is being worked on
    QImage previewImage() const;
    void choose(const QString& id, const QJsonObject& params = {});
    void setSearch(const QString& text);
    static QStringList favorites();

protected:
    void keyPressEvent(QKeyEvent* e) override;
    void done(int result) override;

private:
    void fillTree();
    void filterTree();
    void toggleFavorite();
    void schedule(int ms = 60);
    void startPreview();
    void finished(quint32 id, const Gmic::Outcome& o);
    void showState(const QString& text, bool problem = false);
    QStringList mapped(QStringList values, bool toPart) const; // points: percent of the picture <-> of the part shown
    int input() const;
    const std::vector<Gmic::Picture>& pictures();

    const Gmic::Filter* m_filter = nullptr;
    Source m_source;
    bool m_layers;
    bool m_fixed;
    Gmic::Helper m_helper;
    GmicPreview* m_preview;
    GmicSettings* m_settings = nullptr;
    QLineEdit* m_search;
    QTreeWidget* m_tree;
    QLabel* m_title;
    QToolButton* m_star;
    QScrollArea* m_scroll;
    QComboBox* m_zoom;
    QComboBox* m_input;
    QComboBox* m_output;
    QLabel* m_state;
    QToolButton* m_shuffle;
    QPushButton* m_ok;
    QTimer* m_timer;
    int m_have = -1;                      // which input m_pictures belongs to
    std::vector<Gmic::Picture> m_pictures;
    std::vector<Gmic::Picture> m_small;   // cut and scaled for the preview
    QString m_smallKey;
    quint32 m_run = 0;
    bool m_again = false;
    qint64 m_started = 0;
    int m_button = -1;                    // value index of a button that was pressed
    quint32 m_seed = 1;
    QByteArray m_memory;
    QRectF m_part;                        // what the preview shows, 0..1 of the picture
    QRectF m_runPart;
};
