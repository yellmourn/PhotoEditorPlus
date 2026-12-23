#pragma once

#include <QDialog>

class QLabel;
class QProgressBar;
class QPushButton;

// Help > Check for Updates.
class UpdateDialog : public QDialog
{
    Q_OBJECT
public:
    explicit UpdateDialog(QWidget* parent = nullptr);

signals:
    void installRequested();        // close everything and start the installer

private:
    void refresh();
    QLabel *m_title, *m_text;
    QProgressBar* m_bar;
    QPushButton *m_main, *m_skip, *m_close;
};
