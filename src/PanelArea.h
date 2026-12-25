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
// The other workspace styles (looks/Look.h) draw the same thing their way: icon tabs (GIMP), title rows
// (Krita), pills (Affinity), small windows that keep to the corners of the main window (Paint.NET). Columns
// marked "left" stand in a second area on the window's left side (leftHost()).
class PanelArea : public QWidget
{
    Q_OBJECT
public:
    explicit PanelArea(QMainWindow* win);
    ~PanelArea() override;

    void addPanel(const QString& name, const QIcon& icon, QWidget* content, QSize floatSize = QSize(280, 340));
    QStringList panelNames() const;
    QIcon panelIcon(const QString& name) const;

    QWidget* leftHost() const { return m_leftHost; } // the columns on the window's left side
    bool hasLeft() const;
    // Panels that only some workspace styles have.
    void setPanelAvailable(const QString& name, bool on);
    void setPanelIcon(const QString& name, const QIcon& icon) { m_panels[name].icon = icon; }
    void setPanelTitle(const QString& name, const QString& shown); // empty = its own name
    QString panelTitle(const QString& name) const;
    void refit();                                    // panels take their place again after they became smaller or larger
    void applyLook();                                // after the workspace style changed
    void floatPanel(const QString& name);

    // {"columns":[{"iconic","left","width","iconWidth","groups":[{"panels":[..],"current","height","bare"}]}],
    //  "floaters":[{"panels":[..],"current","x","y","w","h","corner","dx","dy"}]}
    QJsonObject layoutJson() const;
    void setLayoutJson(const QJsonObject& o);

    // Where a panel that isn't in the workspace opens: as a tab next to the first of these that is in an open column.
    void setHome(const QString& name, const QStringList& beside) { m_homes[name] = beside; }
    // Panels that need room get a column of their own there, this wide, when the window is wide enough for it.
    void setOwnColumn(const QString& name, int width) { m_wide[name] = width; }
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
        bool bare = false; // no header, always as tall as its panel (the GIMP style's tool box)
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
    void keepFloat(int index);  // moved by hand: it belongs to the nearest corner from now on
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
        bool left = false;
        int width = 290;
        int iconWidth = 40;
    };
    struct Floater {
        Group group;
        QRect geom;
        int corner = 0; // 1 top left, 2 top right, 3 bottom left, 4 bottom right: keeps its distance (off) to it
        QPoint off;
    };
    struct Panel {
        QIcon icon;
        QPointer<QWidget> widget;
        QSize floatSize;
        bool available = true;
        QString title;
    };
    enum class DropKind { None, Into, NewGroup, NewColumn, Float };
    struct Drop {
        DropKind kind = DropKind::None;
        Addr addr;     // Into: the group; NewGroup: column + insert index in `group`
        int column = -1; // NewColumn: insert index
        QRect highlight; // global
    };

    bool locate(const QString& name, Addr* a, int* tab) const;
    std::map<QString, QStringList> m_homes;
    std::map<QString, int> m_wide;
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
    QRect workRect() const;     // global: where the picture is
    void placeFloats();
    void addTitleButtons(class QHBoxLayout* row, const Addr& a, QWidget* parent);

    QMainWindow* m_win;
    QWidget* m_leftHost;
    QWidget* m_leftBody = nullptr;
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
