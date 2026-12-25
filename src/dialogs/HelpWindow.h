#pragma once

#include <QDialog>
#include <QStringList>

#include <functional>

class QLineEdit;
class QTextBrowser;
class QToolButton;
class QTreeWidget;
class QTreeWidgetItem;

// Help > PhotoEditorPlus Help (F1): general help for the whole program. Stays open next to the work. Pages, by id:
//   an id from Help::topics(), "tool:<name>", "keys:<menu>" = the shortcuts of a menu ("keys:Tools", "keys:Other"),
//   "cmd:<command id>" = one menu command (only found by searching)
class HelpWindow : public QDialog
{
    Q_OBJECT
public:
    struct Host {
        std::function<QString(const QString& kind, const QString& what)> word; // as in LessonCoach
        std::function<void(const QString& spot)> show;                         // "menu:...", "tool:...", "panel:..."
        std::function<void(const QString& id)> lesson;                         // starts it
        std::function<QString()> tool;                                         // the tool in use
    };

    explicit HelpWindow(Host host, QWidget* parent = nullptr);

    void openHome();                  // the first page, ready to type what to look for
    void openPage(const QString& id);
    QString page() const { return m_history.value(m_at); }
    void search(const QString& words);
    QStringList results() const;      // the pages in the list, from top to bottom
    QString html(const QString& id) const;
    static QStringList shortcutGroups(const Host& host);

    bool eventFilter(QObject* o, QEvent* e) override;

private:
    void fillTree();
    void showPage();
    void follow(const QString& link);
    void selectInTree(const QString& id);
    QString rich(const QString& body) const;
    QString line(const QString& text) const;
    QString title(const QString& id) const;

    Host m_host;
    QLineEdit* m_search;
    QTreeWidget* m_tree;
    QTextBrowser* m_text;
    QToolButton *m_back, *m_forward;
    QStringList m_history;
    int m_at = -1;
    QString m_typed; // the page that typing in the search field opened
};
