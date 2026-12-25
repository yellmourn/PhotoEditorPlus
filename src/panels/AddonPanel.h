#pragma once

#include "../minecraft/Addon.h"

#include <QWidget>

class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QMenu;
class QPushButton;
class QTimer;

// Window > Minecraft Addon: the textures of the opened addon. The panel shows and asks; the main window carries out
// command() (MainWindow::addonCommand).
class AddonPanel : public QWidget
{
    Q_OBJECT
public:
    explicit AddonPanel(QWidget* parent = nullptr);
    void setAddon(const std::shared_ptr<Addon>& addon);
    void refresh(const QStringList& entries = {}); // these pictures changed (empty = all)
    void select(const QString& entry);
    QStringList selected() const;

public slots:
    void fillPanelMenu(QMenu* menu);

signals:
    void command(const QString& what, const QStringList& entries);

protected:
    bool eventFilter(QObject* o, QEvent* e) override;

private:
    void fill();
    void loadSome();
    QPixmap thumb(const QString& entry) const;
    void contextMenu(const QPoint& at);
    std::shared_ptr<Addon> m_addon;
    QLabel *m_picture, *m_name, *m_about, *m_empty;
    QLineEdit* m_search;
    QComboBox* m_group;
    QListWidget* m_list;
    QPushButton *m_open, *m_try;
    QTimer* m_loader;
    QSet<QString> m_changed;
};
