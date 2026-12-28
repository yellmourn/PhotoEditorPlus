#include "dialogs/CrashReportDialog.h"

#include "CrashSend.h"
#include "Preferences.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QUrl>
#include <QVBoxLayout>

CrashReportDialog::CrashReportDialog(const QStringList& files, const QString& title, bool asking, QWidget* parent)
    : QDialog(parent), m_files(files), m_sender(new CrashSend::Sender(this))
{
    setWindowTitle("Crash Report");
    setMinimumSize(620, 560);
    auto* all = new QVBoxLayout(this);
    all->setContentsMargins(22, 20, 22, 18);
    all->setSpacing(10);
    auto* head = new QLabel(title, this);
    head->setStyleSheet("font-size: 17px; font-weight: 600;");
    head->setWordWrap(true);
    all->addWidget(head);
    auto* why = new QLabel("Would you like to send a report, so the cause can be found? This is all of it. Names of files and folders and your user name are "
                           "taken out, and pictures and AI prompts are never part of it. Nothing is sent unless you press Send Report. It goes to the maker of "
                           "PhotoEditorPlus through Sentry, a crash report service.", this);
    why->setWordWrap(true);
    all->addWidget(why);
    m_which = new QComboBox(this);
    m_which->setObjectName("crashWhich");
    for (const QString& f : files) {
        const QFileInfo fi(f);
        const QString kind = fi.fileName().startsWith("helper") ? "AI helper stopped" : fi.fileName().startsWith("error") ? "Error" : "Crash";
        m_which->addItem(kind + ", " + QLocale().toString(fi.lastModified(), QLocale::ShortFormat));
    }
    m_which->setVisible(files.size() > 1);
    all->addWidget(m_which);
    m_text = new QPlainTextEdit(this);
    m_text->setObjectName("crashText");
    m_text->setReadOnly(true);
    m_text->setLineWrapMode(QPlainTextEdit::NoWrap);
    m_text->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    all->addWidget(m_text, 1);
    all->addWidget(new QLabel("What were you doing when it happened? (optional, is sent too)", this));
    m_comment = new QPlainTextEdit(this);
    m_comment->setObjectName("crashComment");
    m_comment->setTabChangesFocus(true);
    m_comment->setFixedHeight(58);
    all->addWidget(m_comment);
    m_state = new QLabel(this);
    m_state->setObjectName("crashState");
    m_state->setWordWrap(true);
    m_state->hide();
    all->addWidget(m_state);
    m_never = new QCheckBox("Don't ask again after a crash (Help > Send Crash Report stays)", this);
    m_never->setVisible(asking);
    all->addWidget(m_never);
    auto* row = new QHBoxLayout;
    all->addLayout(row);
    auto* folder = new QPushButton("Open Folder", this);
    folder->setToolTip("Shows the complete report on this PC");
    m_close = new QPushButton("Don't Send", this);
    m_send = new QPushButton("Send Report", this);
    m_send->setObjectName("crashSend");
    m_send->setEnabled(CrashSend::available());
    folder->setAutoDefault(false);
    m_send->setAutoDefault(false); // Enter must not send anything
    m_close->setDefault(true);
    row->addWidget(folder);
    row->addStretch();
    row->addWidget(m_close);
    row->addWidget(m_send);
    connect(folder, &QPushButton::clicked, this, [this] {
        QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(m_files.value(m_which->currentIndex())).absolutePath()));
    });
    connect(m_close, &QPushButton::clicked, this, &QDialog::reject);
    connect(m_which, &QComboBox::currentIndexChanged, this, &CrashReportDialog::load);
    connect(m_send, &QPushButton::clicked, this, [this] {
        m_send->setEnabled(false);
        m_which->setEnabled(false);
        m_comment->setReadOnly(true);
        m_state->setText("Sending…");
        m_state->show();
        m_sender->send(m_text->toPlainText(), m_comment->toPlainText());
    });
    connect(m_sender, &CrashSend::Sender::finished, this, [this](bool ok, const QString& text) {
        m_state->setText(ok ? "Sent. Thank you! The report's number is " + text + "." : text);
        m_which->setEnabled(true);
        m_comment->setReadOnly(ok);
        m_send->setEnabled(!ok);
        m_close->setText("Close");
        if (!ok)
            m_send->setText("Try Again");
    });
    connect(this, &QDialog::finished, this, [this] {
        if (m_never->isChecked()) {
            Prefs p = Preferences::get();
            p.askCrashReports = false;
            Preferences::instance()->set(p);
        }
    });
    load(0);
}

void CrashReportDialog::load(int index)
{
    QFile f(m_files.value(index));
    m_text->setPlainText(f.open(QIODevice::ReadOnly) ? CrashSend::shareable(QString::fromUtf8(f.readAll())) : QString());
    m_send->setEnabled(CrashSend::available() && !m_text->toPlainText().trimmed().isEmpty());
    m_send->setText("Send Report");
    m_comment->clear();
    m_comment->setReadOnly(false);
    m_state->hide();
}
