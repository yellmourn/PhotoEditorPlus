#include "dialogs/UpdateDialog.h"

#include "Updates.h"

#include <QDesktopServices>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QProgressBar>
#include <QPushButton>
#include <QVBoxLayout>

UpdateDialog::UpdateDialog(QWidget* parent) : QDialog(parent)
{
    setWindowTitle("Updates");
    setMinimumWidth(480);
    auto* all = new QVBoxLayout(this);
    all->setContentsMargins(22, 20, 22, 18);
    all->setSpacing(12);
    m_title = new QLabel(this);
    m_title->setStyleSheet("font-size: 17px; font-weight: 600;");
    all->addWidget(m_title);
    m_text = new QLabel(this);
    m_text->setWordWrap(true);
    m_text->setTextFormat(Qt::MarkdownText);
    m_text->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    all->addWidget(m_text, 1);
    m_bar = new QProgressBar(this);
    m_bar->setRange(0, 1000);
    m_bar->setTextVisible(false);
    all->addWidget(m_bar);
    auto* row = new QHBoxLayout;
    all->addLayout(row);
    m_skip = new QPushButton("Skip This Version", this);
    m_skip->setToolTip("Don't mention it again. The next version will be offered.");
    m_close = new QPushButton("Close", this);
    m_main = new QPushButton(this);
    m_main->setDefault(true);
    row->addWidget(m_skip);
    row->addStretch();
    row->addWidget(m_close);
    row->addWidget(m_main);
    Updates& u = Updates::get();
    connect(&u, &Updates::changed, this, &UpdateDialog::refresh);
    connect(m_close, &QPushButton::clicked, this, [this] {
        Updates::get().state() == Updates::Downloading ? Updates::get().cancel() : reject();
    });
    connect(m_skip, &QPushButton::clicked, this, [this] {
        Updates::get().skip();
        reject();
    });
    connect(m_main, &QPushButton::clicked, this, [this] {
        Updates& u = Updates::get();
        switch (u.state()) {
        case Updates::Available:
            if (Updates::installed())
                u.download();
            else
                QDesktopServices::openUrl(u.release().page);
            break;
        case Updates::Ready: emit installRequested(); break;
        case Updates::Failed: u.release().isValid() && Updates::compare(u.release().version, APP_VERSION) > 0 ? (void)QDesktopServices::openUrl(u.release().page) : u.check(); break;
        default: u.check(); break;
        }
    });
    refresh();
}

void UpdateDialog::refresh()
{
    const Updates& u = Updates::get();
    const Updates::Release& r = u.release();
    const auto s = u.state();
    m_bar->setVisible(s == Updates::Downloading || s == Updates::Checking);
    m_bar->setRange(0, s == Updates::Checking ? 0 : 1000);
    if (s == Updates::Downloading)
        m_bar->setValue(int(u.progress() * 1000));
    m_skip->setVisible(s == Updates::Available);
    m_close->setText(s == Updates::Downloading ? "Stop" : s == Updates::Available || s == Updates::Ready ? "Later" : "Close");
    m_main->setVisible(s != Updates::Downloading && s != Updates::Checking);
    const QString notes = r.notes.isEmpty() ? QString() : "\n\n" + r.notes;
    switch (s) {
    case Updates::Checking:
        m_title->setText("Looking for a new version…");
        m_text->clear();
        break;
    case Updates::Available:
        m_title->setText("Version " + r.version + " is ready to download");
        m_text->setText(QString("You have version %1.").arg(APP_VERSION) +
                        (Updates::installed() ? QString(" The download is %1.").arg(QLocale().formattedDataSize(r.size, 0))
                                              : " This is the portable copy: get the new zip from the release page and unpack it over the old one.") + notes);
        m_main->setText(Updates::installed() ? "Download" : "Open Release Page");
        break;
    case Updates::Downloading:
        m_title->setText("Downloading version " + r.version);
        m_text->setText("You can close this window and keep working. A button at the bottom of the main window tells when it is done." + notes);
        break;
    case Updates::Ready:
        m_title->setText("Version " + r.version + " is ready to install");
        m_text->setText("PhotoEditorPlus closes and the installer starts. You are asked about anything that isn't saved yet. Your settings, brushes and files stay as they are." + notes);
        m_main->setText("Close and Install");
        break;
    case Updates::Failed:
        m_title->setText("That didn't work");
        m_text->setText(u.problem());
        m_main->setText(r.isValid() && Updates::compare(r.version, APP_VERSION) > 0 ? "Open Release Page" : "Try Again");
        break;
    case Updates::Current:
        m_title->setText("You have the newest version");
        m_text->setText(QString("PhotoEditorPlus %1").arg(APP_VERSION));
        m_main->setText("Check Again");
        break;
    default:
        m_title->setText("Updates");
        m_text->setText(QString("You have version %1.").arg(APP_VERSION));
        m_main->setText("Check Now");
    }
    adjustSize();
}
