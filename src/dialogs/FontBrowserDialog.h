#pragma once

#include <QDialog>

class QLineEdit;
class QListWidget;
class QComboBox;
class QSlider;

// Type > Font Browser: every installed font shown in its own face, with a search box, filters
// (all / favourites / serif-like / sans / monospaced / script and display) and a sample text.
// Star a font (double-click its star or press F) to keep it under Favourites.
class FontBrowserDialog : public QDialog
{
    Q_OBJECT
public:
    explicit FontBrowserDialog(const QString& current, QWidget* parent = nullptr);
    QString family() const { return m_chosen; }

    // Returns the chosen family, or an empty string when cancelled.
    static QString pick(const QString& current, QWidget* parent);

protected:
    bool eventFilter(QObject* o, QEvent* e) override;

private:
    void refill();
    void toggleFavourite();

    QLineEdit* m_search;
    QComboBox* m_filter;
    QLineEdit* m_sample;
    QSlider* m_size;
    QListWidget* m_list;
    QString m_chosen;
};
