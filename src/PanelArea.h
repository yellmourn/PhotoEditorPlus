#pragma once

#include <QIcon>
#include <QJsonObject>
#include <QPointer>
#include <QRect>
#include <QSize>
#include <QStringList>
#include <QWidget>

#include <map>
#include <vector>

class QMainWindow;

// The panel docking area on the right, built like the 2023 editor's:
// - panels live in tab groups; groups are stacked in columns (left to right);
// - each column has a thin header with « / » that folds it to icons or opens it again;
// - a folded column shows each group's panels as icons (with names when the column is dragged wider);
//   clicking an icon opens that group as a flyout beside the column (» or a click elsewhere folds it);
// - groups are separated by grip bars; each tab row ends with a ≡ menu;
// - tabs (or a whole group, by its empty tab-row area) can be dragged to another group, between groups,
//   to a new column, or out to float.
class PanelArea : public QWidget
{
    Q_OBJECT
public:
    explicit PanelArea(QMainWindow* win);
    ~PanelArea() override;

    void addPanel(const QString& name, const QIcon& icon, QWidget* content, QSize floatSize = QSize(280, 340));
    QStringList panelNames() const;
    QIcon panelIcon(const QString& name) const;

    // {"columns":[{"iconic","width","iconWidth","groups":[{"panels":[..],"current","height"}]}],
    //  "floaters":[{"panels":[..],"current","x","y","w","h"}]}
    QJsonObject layoutJson() const;
    void setLayoutJson(const QJsonObject& o);

    void showPanel(const QString& name);       // brings it to the front (opens a flyout or floats it if needed)
    void closePanel(const QString& name);      // takes it out of the workspace
    bool isPanelOpen(const QString& name) const; // placed somewhere in the workspace
    bool isPanelVisible(const QString& name) const; // its tab is the front one and not folded away
    void togglePanel(const QString& name);       // F5/F7…: show it, or hide it (fold a flyout, close otherwise)
    void closeFlyout();
    // Window > Workspace > Lock Workspace: panels can't be dragged to new places.
    void setLocked(bool on) { m_locked = on; }
    bool isLocked() const { return m_locked; }
    void setSuspended(bool on);                // home screen: hide floating panels and flyouts

    // Used by the helper widgets.
    struct Addr {
        int kind = -1; // 0 = column group, 1 = floating group
        int col = -1;  // column index, or floater index
        int group = -1;
        bool operator==(const Addr& o) const { return kind == o.kind && col == o.col && group == o.group; }
    };
    struct Group {
        QStringList panels;
        int current = 0;
        int height = 0;
        QSize flySize;
    };
    Group* groupAt(const Addr& a);
    const Group* groupAt_const(const Addr& a) const { return const_cast<PanelArea*>(this)->groupAt(a); }
    void setCurrent(const Addr& a, int tab);
    void groupMenu(const Addr& a, const QPoint& globalPos);
    void toggleFlyout(int col, int group, int tab, QWidget* anchor);
    void toggleColumn(int col);
    void resizeColumn(int col, int dx);
    void storeSplitter(int col, const QList<int>& sizes);
    void storeFloatGeometry(int index, const QRect& r);
    void storeFlySize(const QSize& s);
    void startDrag(const Addr& from, int tab, const QPoint& global, const QPoint& hotSpot);
    void dragMove(const QPoint& global);
    void dragEnd(const QPoint& global);
    bool dragging() const { return m_drag.active; }
    QWidget* content(const QString& name) const;

signals:
    void layoutChanged();

protected:
    bool eventFilter(QObject* o, QEvent* e) override;

private:
    struct Column {
        std::vector<Group> groups;
        bool iconic = false;
        int width = 290;
        int iconWidth = 40;
    };
    struct Floater {
        Group group;
        QRect geom;
    };
    struct Panel {
        QIcon icon;
        QPointer<QWidget> widget;
        QSize floatSize;
    };
    enum class DropKind { None, Into, NewGroup, NewColumn, Float };
    struct Drop {
        DropKind kind = DropKind::None;
        Addr addr;     // Into: the group; NewGroup: column + insert index in `group`
        int column = -1; // NewColumn: insert index
        QRect highlight; // global
    };

    bool locate(const QString& name, Addr* a, int* tab) const;
    void removeFromModel(const QString& name);
    void cleanup();
    void rebuild();
    void scheduleRebuild();
    void parkContents();
    void openFlyout(int col, int group);
    QWidget* buildGroup(const Addr& a, QWidget* parent, bool flyout);
    void positionFlyout();
    Drop dropAt(const QPoint& global) const;
    void showHighlight(const QRect& r);
    void updateWidth();
    void changed();

    QMainWindow* m_win;
    QWidget* m_holder;  // parks panel contents that aren't on screen
    std::map<QString, Panel> m_panels;
    QStringList m_order; // registration order (for menus)
    std::vector<Column> m_cols;
    std::vector<Floater> m_floats;

    // Widgets of the current build.
    QWidget* m_body = nullptr;
    std::vector<QPointer<QWidget>> m_floatWindows;
    struct GroupView {
        Addr addr;
        QPointer<QWidget> w;
        QPointer<QWidget> header;
    };
    std::vector<GroupView> m_groupViews;
    struct ColumnView {
        QPointer<QWidget> w;
        std::vector<QPointer<QWidget>> blocks; // iconic columns: one block per group
    };
    std::vector<ColumnView> m_colViews;

    // Flyout (one at a time).
    QPointer<QWidget> m_flyout;
    QPointer<QWidget> m_flyAnchor;
    int m_flyCol = -1, m_flyGroup = -1;

    struct DragState {
        bool active = false;
        Addr from;
        int tab = -1; // -1 = whole group
        QStringList panels;
        QPoint hotSpot;
        QSize size;
    } m_drag;
    QWidget* m_highlight = nullptr;
    QWidget* m_ghost = nullptr;
    bool m_suspended = false;
    bool m_rebuildPending = false;
    bool m_locked = false;
};
