#pragma once

#include <QJsonObject>
#include <QPointer>
#include <QWidget>

#include <atomic>
#include <memory>

class CanvasView;
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QMenu;
class QPushButton;
class QTimer;
class QToolButton;
class QVBoxLayout;
class ScrubField;
struct ToolSettings;
namespace MaterialLayers { struct Work; }

// Window > Materials: the materials for 3D models. The one that is chosen is in the hand (ToolSettings::paintMaterial): brushes
// paint with it, the Paint Bucket and dragging put it on the model. Below the list are its settings; when a layer of a material
// is chosen in the Layers panel, they change that layer.
class MaterialsPanel : public QWidget
{
    Q_OBJECT
public:
    explicit MaterialsPanel(ToolSettings* settings, QWidget* parent = nullptr);
    void setView(CanvasView* view); // null = none
    void take(const QJsonObject& material); // into the hand; empty = back to the color
    void showSettings(); // of the chosen layer
    QJsonObject shown() const { return m_material; }
    // Changes what is shown (and its layer), the way the controls do.
    void change(const QJsonObject& material, const QString& step);
    bool working() const { return m_job != nullptr; }

public slots:
    void fillPanelMenu(QMenu* menu);

signals:
    void taken(const QJsonObject& material);
    void editLine(); // the chosen layer is a line

protected:
    void showEvent(QShowEvent* e) override;
    bool eventFilter(QObject* o, QEvent* e) override;

private:
    ToolSettings* m_settings;
    QPointer<CanvasView> m_view;
    QLineEdit* m_search;
    QComboBox* m_group;
    QListWidget* m_list;
    QLabel *m_hint, *m_name, *m_about;
    QToolButton *m_color, *m_put, *m_addWear, *m_remove, *m_shuffle;
    QWidget* m_box; // the settings
    QComboBox *m_coat, *m_kind;
    QWidget* m_colors;
    ScrubField *m_size, *m_rough, *m_metal, *m_relief, *m_amount, *m_soft, *m_wearSize, *m_breakup, *m_reach;
    QWidget* m_wear;
    QCheckBox* m_invert;
    QPushButton* m_line;
    QTimer *m_soon, *m_refresh;
    bool m_filling = false;

    QJsonObject m_material; // what the settings show
    QString m_active; // the material layer that is chosen in the document
    QString m_layer; // the name of its layer; empty = only in the hand
    int m_index = 0; // the coat

    void fill();
    void loadThumbs();
    void contextMenu(const QPoint& at);
    void put(bool everywhere);
    void refresh();
    void showCoat();
    QJsonObject coat() const;
    void setCoat(const QJsonObject& coat, const QString& step);
    void setNumber(const char* key, double value, bool wear);
    void pickColor(int which);
    void saveOwn();
    void fromPicture();

    // One change is worked out at a time; the latest wins.
    struct Job;
    std::shared_ptr<Job> m_job;
    QJsonObject m_next;
    bool m_haveNext = false;
    QString m_step;
    int m_joinFrom = -1, m_joinTo = -1; // the steps of one and the same series of changes
    QString m_joinLayer, m_joinStep;
    void start();
    void done();
};
