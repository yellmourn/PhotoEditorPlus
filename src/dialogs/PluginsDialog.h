#pragma once

#include "Filters.h"
#include "PyPlugins.h"

#include <QDialog>

class FilterParamPanel;
class QCheckBox;
class QLabel;
class QListWidget;
class QPlainTextEdit;
class QPushButton;

// Plug-ins > Plug-in Manager: what there is, on or off, what each may do and what is wrong with it.
class PluginsDialog : public QDialog
{
    Q_OBJECT
public:
    explicit PluginsDialog(QWidget* parent);

    // Asks whether a new or changed plug-in may be used, and shows what it says about itself.
    static bool allow(PyPlugins::Plugin& p, QWidget* parent);
    // Says what went wrong, with a button that copies everything needed to get it repaired.
    static void showProblem(const PyPlugins::Plugin& p, const QVariantMap& answer, QWidget* parent);
    static QString fixRequest(const PyPlugins::Plugin& p, const QVariantMap& answer);

signals:
    void makeRequested();

private:
    void fill();
    void showCurrent();
    QString currentKey() const;

    QListWidget* m_list;
    QLabel* m_text;
    QPushButton *m_remove, *m_problem;
    bool m_filling = false;
};

// Plug-ins > Make a Plug-in: from a wish in plain words to a working plug-in, with a chat in between.
class MakePluginDialog : public QDialog
{
    Q_OBJECT
public:
    explicit MakePluginDialog(QWidget* parent);
    static QString request(const QString& wish); // what goes to the chat: the wish and how plug-ins are written

private:
    void take(const QString& text);

    QPlainTextEdit* m_wish;
    QLabel* m_state;
    QPushButton* m_fix;
    QString m_key;
};

// The settings of a command before it runs.
class PluginSettingsDialog : public QDialog
{
    Q_OBJECT
public:
    PluginSettingsDialog(const PyPlugins::Item& item, const QJsonObject& start, QWidget* parent);
    QJsonObject settings() const;

private:
    Filters::Def m_def;              // (the panel refers to it)
    FilterParamPanel* m_panel;
};
