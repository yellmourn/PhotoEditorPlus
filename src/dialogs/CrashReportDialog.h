#pragma once

#include <QDialog>
#include <QStringList>

class QCheckBox;
class QComboBox;
class QLabel;
class QPlainTextEdit;
class QPushButton;
namespace CrashSend { class Sender; }

// Shows what a crash report says, word for word, and sends it only when "Send Report" is pressed.
class CrashReportDialog : public QDialog
{
    Q_OBJECT
public:
    // Report files, newest first. `asking` = opened by itself after a crash (offers "Don't ask again").
    CrashReportDialog(const QStringList& files, const QString& title, bool asking, QWidget* parent = nullptr);

private:
    void load(int index);
    QStringList m_files;
    CrashSend::Sender* m_sender;
    QComboBox* m_which;
    QPlainTextEdit *m_text, *m_comment;
    QLabel* m_state;
    QCheckBox* m_never;
    QPushButton *m_send, *m_close;
};
