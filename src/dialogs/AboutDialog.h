#pragma once

#include <QDialog>
#include <QPoint>

class QLabel;
class QPlainTextEdit;
class QTreeWidget;

// Help > About PhotoEditorPlus: who made it, the version, and the way to the licenses. A card without a title bar.
class AboutDialog : public QDialog
{
    Q_OBJECT
public:
    explicit AboutDialog(QWidget* parent = nullptr);

    void showLicenses(bool others); // of everything by others in the program, or its own

protected:
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;

private:
    QPoint m_grab;
};

// The license of this program and of every piece by others in it, with its full text.
class LicensesDialog : public QDialog
{
    Q_OBJECT
public:
    explicit LicensesDialog(QWidget* parent = nullptr);

    void showItem(int index); // in Licenses::items()

private:
    QTreeWidget* m_list;
    QLabel* m_about;
    QPlainTextEdit* m_text;
};
