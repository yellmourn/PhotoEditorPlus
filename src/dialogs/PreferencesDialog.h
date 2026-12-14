#pragma once

#include "Preferences.h"

#include <QDialog>

#include <functional>
#include <vector>

class QListWidget;
class QStackedWidget;
class QFormLayout;
class QLabel;
class QEvent;

// Edit > Preferences (Ctrl+K): General, Interface, Tools, History & Cache,
// File Handling, Performance, Scratch Disks, Cursors, Transparency, Units & Rulers,
// Guides & Grid, Plug-ins and Type.
class PreferencesDialog : public QDialog
{
    Q_OBJECT
public:
    explicit PreferencesDialog(QWidget* parent = nullptr, int page = 0);
    static QStringList pageNames();

private:
    QFormLayout* addPage(const QString& name);
    void addCheck(QFormLayout* f, const QString& label, bool Prefs::*field);
    void addSpin(QFormLayout* f, const QString& label, int Prefs::*field, int min, int max, const QString& suffix = {});
    void addCombo(QFormLayout* f, const QString& label, const QStringList& items, int Prefs::*field);
    void addColor(QFormLayout* f, const QString& label, QColor Prefs::*field);
    void buildPerformance(QFormLayout* f);
    void buildScratchDisks(QFormLayout* f);
    void load();
    void describe(QWidget* w, const QString& text);
    void filterPages(const QString& text);
    bool eventFilter(QObject* o, QEvent* e) override;

    Prefs m_prefs;
    QListWidget* m_list;
    QStackedWidget* m_pages;
    std::vector<std::function<void()>> m_loaders;
    QLabel* m_desc = nullptr;
};
