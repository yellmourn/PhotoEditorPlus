#pragma once

#include "TextEngine.h"

#include <QDialog>
#include <QVector>

#include <functional>

class CanvasView;
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class Document;
class Layer;

// Finding and changing text in the type layers of the current document, with the found piece selected on the
// canvas. Shared by Find and Replace Text and Check Spelling.
class TextSearch
{
public:
    struct Options {
        bool matchCase = false, wholeWord = false, ignoreAccents = false;
    };
    // Position of `what` in `text` at or after `from` (or, backwards, before it); -1 when there is none.
    static int find(const QString& text, const QString& what, int from, bool forward, const Options& o);

    std::function<CanvasView*()> view;      // the current document's view
    std::function<void()> pickTypeTool;     // makes the Type tool active

    Document* document() const;
    // Type layers bottom to top; just the active one when `all` is off. Locked and hidden layers are left out.
    QVector<quint64> layers(bool all) const;
    TextData data(quint64 layer) const;     // with changes still being typed
    int cursor(quint64 layer) const;        // where typing is going on in this layer, 0 otherwise
    void select(quint64 layer, int start, int length);
    void replace(quint64 layer, int start, int length, const QString& with);
    void finishTyping();
};

// Edit > Find and Replace Text
class FindReplaceDialog : public QDialog
{
    Q_OBJECT
public:
    FindReplaceDialog(const TextSearch& search, QWidget* parent);
    // Changes every match in the layers, as one history step; returns how many.
    static int changeAll(Document* doc, const QVector<quint64>& layers, const QString& what, const QString& with,
                         const TextSearch::Options& o);

private:
    bool findNext();
    void change();
    void changeEverywhere();
    TextSearch::Options options() const;
    void syncButtons();

    TextSearch m_search;
    QLineEdit* m_find;
    QLineEdit* m_change;
    QCheckBox *m_all, *m_forward, *m_case, *m_word, *m_accents;
    QPushButton *m_next, *m_changeBtn, *m_changeAll, *m_changeFind;
    QLabel* m_status;
    quint64 m_layer = 0; // the match shown now
    int m_start = -1, m_length = 0;
};

// Edit > Check Spelling
class SpellDialog : public QDialog
{
    Q_OBJECT
public:
    SpellDialog(const TextSearch& search, QWidget* parent);
    void start();

private:
    void next(int from);   // shows the next unknown word, or says it's done
    void restart();
    void applyChange(bool all);

    TextSearch m_search;
    QLabel* m_word;
    QLineEdit* m_changeTo;
    QListWidget* m_list;
    QComboBox* m_language;
    QCheckBox* m_all;
    QLabel* m_status;
    QList<QPushButton*> m_buttons; // need a word
    QVector<quint64> m_layers;
    int m_at = 0;          // index into m_layers
    int m_start = 0, m_length = 0;
    int m_changed = 0;
};
