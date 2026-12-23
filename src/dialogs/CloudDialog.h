// File > Open from Cloud / Save to Cloud: pick a service, set it up and sign in the first time, then browse its
// folders. Opening downloads the chosen files; saving only gives back where the file should go.
#pragma once

#include "cloud/CloudSync.h"

#include <QDialog>
#include <QSet>

class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QProgressBar;
class QPushButton;
class QStackedWidget;
class QToolButton;

class CloudDialog : public QDialog
{
    Q_OBJECT
public:
    enum Mode { Open, Save };
    CloudDialog(Mode mode, const QStringList& openable, QWidget* parent = nullptr);
    ~CloudDialog() override;

    // Saving: the suggested name (without ending) and the file types on offer.
    void setSaveName(const QString& base, const QString& ext);
    void goTo(CloudService* s, const CloudSync::Trail& trail);

    // Results
    QStringList opened() const { return m_opened; }   // working copies, ready to open
    CloudService* service() const { return m_service; }
    CloudService::Target target() const { return m_target; }
    CloudSync::Trail trail() const { return m_trail; }
    QString localFolder() const { return m_localFolder; } // chose the service's own folder on this PC instead

protected:
    void keyPressEvent(QKeyEvent* e) override;

private:
    void chooseService(int row);
    void updateServices();
    void showPage();
    void fillSetup();
    void fillICloud();
    void connectAccount();
    void enter(const CloudItem& folder);
    void reload();
    void fetch(const QString& next);
    void addItems(const QVector<CloudItem>& items);
    void updateTrail();
    void nextThumb();
    void activate(QListWidgetItem* it);
    void accepted();
    void openSelected();
    void saveHere();
    void newFolder();
    void updateButtons();
    void say(const QString& text, bool error = false);
    bool canOpen(const CloudItem& i) const;
    QList<CloudItem> chosen() const;
    void setBusy(bool on);

    Mode m_mode;
    QStringList m_openable;
    CloudService* m_service = nullptr;
    CloudSync::Trail m_trail;
    QVector<CloudItem> m_items;
    int m_round = 0;       // answers to an older request are ignored
    bool m_loading = false, m_busy = false, m_searching = false, m_complete = false;
    QList<QListWidgetItem*> m_thumbQueue;
    int m_folderCount = 0;
    int m_thumbsRunning = 0;
    CloudJobPtr m_job;
    QStringList m_opened;
    CloudService::Target m_target;
    QString m_localFolder;

    QListWidget* m_services;
    QStackedWidget* m_pages;
    // set-up / sign-in page
    QLabel* m_setupTitle;
    QLabel* m_steps;
    QWidget* m_keys;
    QLabel* m_idLabel;
    QLineEdit* m_id;
    QLabel* m_secretLabel;
    QLineEdit* m_secret;
    QPushButton* m_loadKeys;
    QPushButton* m_connect;
    QPushButton* m_changeKeys;
    QPushButton* m_localBtn;
    QPushButton* m_photosBtn;       // iCloud Photos
    QPushButton* m_chooseBtn;       // the folder is somewhere else
    QWidget* m_line;
    QLabel* m_localText;
    QLabel* m_setupNote;
    bool m_editKeys = false, m_signingIn = false;
    // browser page
    QWidget* m_crumbs;
    QLineEdit* m_search;
    QListWidget* m_list;
    QPushButton* m_account;
    QPushButton* m_newFolder;
    QLineEdit* m_name = nullptr;
    QComboBox* m_format = nullptr;
    QLabel* m_note;
    QProgressBar* m_bar;
    QPushButton* m_ok;
    QPushButton* m_cancel;
};
