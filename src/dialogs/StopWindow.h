#pragma once

#include <QApplication>
#include <QElapsedTimer>
#include <QProgressDialog>

#include <functional>
#include <memory>

// A window with a Stop button for work in another process that takes longer than a moment. asker() goes to whoever waits for
// the work: it is called all the time (percent below 0 = not known) and answers false when the person stopped it.
class StopWindow
{
public:
    StopWindow(QWidget* parent, const QString& title, const QString& name, int delay = 700)
        : m_parent(parent), m_title(title), m_name(name), m_delay(delay)
    {
        if (qEnvironmentVariableIsSet("PEP_STOP_DELAY")) // (checks: as on a slow computer)
            m_delay = qEnvironmentVariableIntValue("PEP_STOP_DELAY");
        m_time.start();
    }
    ~StopWindow() { finish(); }

    std::function<bool(float)> asker()
    {
        return [this](float percent) {
            if (!m_shown && m_time.elapsed() > m_delay) {
                m_shown = true;
                QApplication::setOverrideCursor(Qt::ArrowCursor);
                m_box = std::make_unique<QProgressDialog>("Working on \u201C" + m_name + "\u201D…", "Stop", 0, 0, m_parent);
                m_box->setWindowTitle(m_title);
                m_box->setWindowModality(Qt::WindowModal);
                m_box->setAutoClose(false);
                m_box->setAutoReset(false);
                m_box->setMinimumDuration(1000000);
                m_box->reset();
                m_box->show();
            }
            if (!m_shown)
                return true;
            // Where drawing the picture is slow (no graphics card), looking at clicks after every step would take most of the time.
            if (m_looked.isValid() && m_looked.elapsed() < qMin<qint64>(m_took * 4, 1500))
                return !m_stopped;
            m_looked.start();
            if (percent >= 0 && percent <= 100) {
                m_box->setMaximum(100);
                m_box->setValue(int(percent)); // (this looks too)
            }
            QCoreApplication::processEvents();
            m_took = m_looked.restart();
            m_stopped = m_box->wasCanceled();
            return !m_stopped;
        };
    }
    // Puts the window away; it comes back when there is more to wait for.
    void finish()
    {
        if (m_shown)
            QApplication::restoreOverrideCursor();
        m_shown = false;
        m_box.reset();
        m_time.restart();
    }
    bool stopped() const { return m_stopped; }

private:
    QWidget* m_parent;
    QString m_title, m_name;
    int m_delay;
    std::unique_ptr<QProgressDialog> m_box;
    QElapsedTimer m_time, m_looked;
    qint64 m_took = 0; // ms the last look at what happened in the windows took
    bool m_shown = false, m_stopped = false;
};
