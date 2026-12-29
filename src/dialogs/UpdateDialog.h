#pragma once

#include <QDialog>

class QLabel;
class QProgressBar;
class QPushButton;
class QTextBrowser;

// Help > Check for Updates. What's new scrolls: the window always fits on the screen, with its buttons.
class UpdateDialog : public QDialog
{
    Q_OBJECT
public:
    explicit UpdateDialog(QWidget* parent = nullptr);

    static QSize fittingSize(QSize wanted, QSize smallest, const QRect& screen); // screen = without the taskbar

signals:
    void installRequested();        // close everything and start the installer

private:
    friend class StudioChecks;
    void refresh();
    void fit(const QRect& screen, bool keepSize = false);
    QRect screenArea() const;
    QLabel *m_title, *m_text;
    QTextBrowser* m_notes;
    QString m_shownNotes;
    bool m_listFitted = false;      // the window has its size for the list already
    int m_shownState = -1;
    QProgressBar* m_bar;
    QPushButton *m_main, *m_skip, *m_close;
};
