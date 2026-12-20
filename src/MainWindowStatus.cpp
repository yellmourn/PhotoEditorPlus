// Status bar document info (the readout with the › menu, like the reference app): document sizes,
// profile, dimensions, scratch sizes, efficiency, timing and current tool.
#include "MainWindow.h"

#include "CanvasView.h"
#include "Channels.h"
#include "ColorProfiles.h"
#include "Document.h"
#include "ImageOps.h"
#include "Layer.h"
#include "Preferences.h"
#include "Tools.h"

#include <QActionGroup>
#include <QApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QMenu>
#include <QSettings>
#include <QStatusBar>
#include <QTimer>
#include <QToolButton>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#endif

namespace {

QString megabytes(qint64 bytes)
{
    const double mb = bytes / (1024.0 * 1024.0);
    if (mb >= 1024)
        return QString::number(mb / 1024.0, 'f', 2) + "G";
    return QString::number(mb, 'f', mb < 10 ? 2 : 1) + "M";
}

const char* kInfoNames[] = {"Document Sizes", "Document Profile", "Document Dimensions", "Scratch Sizes", "Efficiency",
                            "Timing", "Current Tool"};

// Time of the last long operation (a wait cursor shown while it ran).
struct BusyTimer : QObject {
    QElapsedTimer timer;
    bool busy = false;
    double lastSeconds = 0;
    using QObject::QObject;
    void poll()
    {
        const bool now = QApplication::overrideCursor() && QApplication::overrideCursor()->shape() == Qt::WaitCursor;
        if (now && !busy)
            timer.start();
        if (!now && busy)
            lastSeconds = timer.elapsed() / 1000.0;
        busy = now;
    }
};
BusyTimer* g_busy = nullptr;

} // namespace

qint64 MainWindow::processMemoryBytes()
{
#ifdef Q_OS_WIN
    PROCESS_MEMORY_COUNTERS_EX pmc;
    if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc)))
        return qint64(pmc.PrivateUsage);
    return 0;
#else
    QFile f("/proc/self/statm");
    if (!f.open(QIODevice::ReadOnly))
        return 0;
    const QList<QByteArray> parts = f.readAll().split(' ');
    return parts.size() > 1 ? parts[1].toLongLong() * 4096 : 0;
#endif
}

int MainWindow::efficiencyPercent()
{
    // How much of what the app holds fits in the memory Preferences > Performance allows.
    const qint64 budget = Preferences::installedMemoryMB() * 1024 * 1024 * Preferences::get().memoryPercent / 100;
    const qint64 used = processMemoryBytes();
    if (used <= 0 || used <= budget)
        return 100;
    return int(std::clamp<qint64>(budget * 100 / used, 1, 100));
}

void MainWindow::createStatusInfo()
{
    m_statusInfo = new QToolButton(this);
    m_statusInfo->setAutoRaise(true);
    m_statusInfo->setPopupMode(QToolButton::InstantPopup);
    m_statusInfo->setToolButtonStyle(Qt::ToolButtonTextOnly);
    m_statusInfo->setStyleSheet("QToolButton { border: none; padding: 0 6px; color: #cfcfcf; }"
                                "QToolButton::menu-indicator { image: none; }");
    m_statusInfo->setToolTip("Click to choose what to show here");
    auto* menu = new QMenu(m_statusInfo);
    auto* group = new QActionGroup(menu);
    const int current = QSettings().value("status/show", 0).toInt();
    for (int i = 0; i < int(std::size(kInfoNames)); ++i) {
        QAction* a = menu->addAction(kInfoNames[i]);
        a->setCheckable(true);
        a->setChecked(i == current);
        group->addAction(a);
        connect(a, &QAction::triggered, this, [this, i] {
            QSettings().setValue("status/show", i);
            updateStatusInfo();
        });
    }
    m_statusInfo->setMenu(menu);
    statusBar()->addWidget(m_statusInfo);
    g_busy = new BusyTimer(this);
    auto* timer = new QTimer(this);
    timer->setInterval(1500);
    connect(timer, &QTimer::timeout, this, [this] { updateStatusInfo(); });
    timer->start();
    auto* busyPoll = new QTimer(this);
    busyPoll->setInterval(50);
    connect(busyPoll, &QTimer::timeout, this, [] { g_busy->poll(); });
    busyPoll->start();
}

QString MainWindow::statusInfoText(int which) const
{
    CanvasView* v = currentView();
    Document* d = v ? v->document() : nullptr;
    switch (which) {
    case 0: {
        if (!d)
            return QString();
        const ColorSetup& cs = Channels::setup(d);
        const int bpc = cs.depth == 16 ? 2 : cs.depth == 32 ? 4 : 1;
        const int ch = std::max(1, int(Channels::colorChannelNames(cs.mode).size()));
        const qint64 flat = qint64(d->width()) * d->height() * ch * bpc;
        qint64 all = 0;
        ImageOps::forEachLayer(d->root(), [&all, ch, bpc](Layer* l) {
            if (!l->image.isNull())
                all += qint64(l->image.width()) * l->image.height() * (ch + 1) * bpc;
        });
        return QString("Doc: %1/%2").arg(megabytes(flat), megabytes(std::max(all, flat)));
    }
    case 1: {
        if (!d)
            return QString();
        const ColorSetup& cs = Channels::setup(d);
        QString prof;
        if (cs.mode == ColorMode::CMYK)
            prof = ColorProfiles::describe(cs.cmykIcc.isEmpty() ? ColorProfiles::workingCmyk() : cs.cmykIcc);
        else if (cs.mode == ColorMode::RGB)
            prof = ColorProfiles::describe(cs.icc);
        else
            prof = Channels::modeName(cs.mode);
        return QString("%1 (%2bpc)").arg(prof).arg(cs.depth);
    }
    case 2:
        if (!d)
            return QString();
        return QString("%1 px x %2 px (%3 ppi)").arg(d->width()).arg(d->height()).arg(qRound(d->dpi()));
    case 3: {
        const qint64 budget = Preferences::installedMemoryMB() * 1024 * 1024 * Preferences::get().memoryPercent / 100;
        return QString("Scratch: %1/%2").arg(megabytes(processMemoryBytes()), megabytes(budget));
    }
    case 4:
        return QString("Efficiency: %1%").arg(efficiencyPercent());
    case 5:
        return QString("Timing: %1s").arg(g_busy ? g_busy->lastSeconds : 0.0, 0, 'f', 1);
    case 6:
        return v ? toolInfo(v->toolId()).name : QString();
    }
    return QString();
}

void MainWindow::updateStatusInfo()
{
    if (!m_statusInfo)
        return;
    const int which = std::clamp(QSettings().value("status/show", 0).toInt(), 0, int(std::size(kInfoNames)) - 1);
    QString text = statusInfoText(which);
    if (text.isEmpty())
        text = kInfoNames[which];
    m_statusInfo->setText(text + "  \u203A");
    m_statusInfo->setToolTip(QString("%1. Click to choose what to show here.").arg(kInfoNames[which]));
}
