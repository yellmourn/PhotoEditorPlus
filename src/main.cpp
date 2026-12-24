#include "CrashLog.h"
#include "Filters.h"
#include "MainWindow.h"
#include "Templates.h"
#include "Theme.h"
#include "Updates.h"

#include <QApplication>
#include <QIcon>
#include <QImageReader>
#include <QSettings>
#include <QThread>
#include <QTimer>
#include <QElapsedTimer>
#include <QMouseEvent>
#include <cstdio>
#include <cmath>

#include "Document.h"
#include "CanvasView.h"
#include "ColorProfiles.h"
#include <QtConcurrent/QtConcurrentRun>
#include "Tools.h"

#include <stdexcept>

int main(int argc, char* argv[])
{
    QApplication::setHighDpiScaleFactorRoundingPolicy(Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
    QApplication::setApplicationName("PhotoEditorPlus");
    QApplication::setOrganizationName("PhotoEditorPlus");
#ifdef Q_OS_WIN
    // Preferences > Tools > Pen tablet driver: Wintab instead of Windows Ink, for older
    // tablet drivers that don't report pen pressure through Windows Ink.
    if (QSettings().value("prefs/tabletDriver", 0).toInt() == 1 && qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "windows:nowmpointer");
#endif
    // Canvas views use OpenGL (Preferences > Performance > Use Graphics Processor) and can move
    // between windows (floating documents), so every OpenGL surface shares one set of textures.
    QApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
    // The canvas drawn by the graphics card is a window inside the window. Without this, Qt gives everything beside it
    // (bars, docks, then every panel that moves) a window of its own too, and panels were drawn twice after a move.
    // What floats over the canvas asks for its own window itself (Qt::WA_NativeWindow: task bar, flyouts, drop hint).
    QApplication::setAttribute(Qt::AA_DontCreateNativeWidgetSiblings);
    CrashLog::Application app(argc, argv);
    QApplication::setApplicationVersion(APP_VERSION);
    CrashLog::install(); // first, so everything after it is covered
    QApplication::setWindowIcon(QIcon(":/icons/app.png"));
    QImageReader::setAllocationLimit(4096); // allow very large photos (MB)

    Theme::apply(app);
    Filters::installSmartFilterRunner();
    Templates::loadFonts();

    MainWindow window;
    window.show();

    // Files passed on the command line, e.g. from "Open with".
    QStringList files = QApplication::arguments();
    files.removeFirst();
    // A droplet (File > Automate > Create Droplet): do its job on the files dropped on it, then quit.
    if (files.size() >= 2 && files[0] == "--droplet") {
        QTimer::singleShot(0, &window, [&window, files] {
            if (window.runDroplet(files[1], files.mid(2)))
                QApplication::exit(0);
        });
        const int code = app.exec();
        CrashLog::markCleanExit();
        return code;
    }
    window.openFiles(files);
    // The Info panel's CMYK readout needs a colour converter that takes a moment to build: make it in the
    // background now, so the first brush stroke doesn't wait for it.
    QTimer::singleShot(800, [] { (void)QtConcurrent::run([] {
        (void)ColorProfiles::workingCmykRef();
        ColorProfiles::keepPhotoshopProfiles();
    }); });
    QTimer::singleShot(400, &window, [&window] {
        CrashLog::showStartupNotice(&window);
        window.recoverDocuments();
        if (qEnvironmentVariableIsEmpty("PEP_BENCH_PAINT"))
            Updates::get().checkDaily();
    });
    // Self-test of the crash reports: PEP_TEST_CRASH=throw or =crash.
    const QByteArray test = qgetenv("PEP_TEST_CRASH");
    if (!test.isEmpty())
        QTimer::singleShot(1500, &window, [test] {
            if (test == "throw")
                throw std::runtime_error("test error from PEP_TEST_CRASH");
            volatile int* p = nullptr;
            *p = 1;
        });

    // Developer timing of a brush stroke: PEP_BENCH_PAINT=<moves> (opens the file given, paints, prints, quits).
    const int benchMoves = qEnvironmentVariableIntValue("PEP_BENCH_PAINT");
    if (benchMoves > 0)
        QTimer::singleShot(2500, &window, [&window, benchMoves] {
            CanvasView* view = window.findChild<CanvasView*>();
            if (!view)
                return;
            view->setTool(ToolId::Brush);
            QWidget* vp = view->viewport();
            const QSize sz = vp->size();
            auto send = [vp](QEvent::Type t, QPointF pos, Qt::MouseButtons b) {
                QMouseEvent e(t, pos, vp->mapToGlobal(pos), t == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton, b,
                              Qt::NoModifier);
                QApplication::sendEvent(vp, &e);
            };
            QApplication::processEvents();
            QElapsedTimer timer;
            timer.start();
            qint64 worst = 0;
            send(QEvent::MouseButtonPress, QPointF(sz.width() * 0.2, sz.height() * 0.5), Qt::LeftButton);
            for (int i = 0; i < benchMoves; ++i) {
                QElapsedTimer one;
                one.start();
                const double t = double(i) / benchMoves;
                const QPointF pos(sz.width() * (0.2 + 0.6 * t), sz.height() * (0.5 + 0.3 * std::sin(t * 25)));
                send(QEvent::MouseMove, pos, Qt::LeftButton);
                QApplication::processEvents(); // lets the canvas and panels repaint, like a real stroke
                worst = std::max(worst, one.nsecsElapsed());
                if (i < 3)
                    std::printf("bench: move %d took %.2f ms\n", i, one.nsecsElapsed() / 1e6);
            }
            send(QEvent::MouseButtonRelease, QPointF(sz.width() * 0.8, sz.height() * 0.5), Qt::NoButton);
            QApplication::processEvents();
            // PEP_BENCH_STROKES=<n>: many short strokes, to time what happens when a stroke starts and ends.
            const int strokes = qEnvironmentVariableIntValue("PEP_BENCH_STROKES");
            QElapsedTimer st;
            st.start();
            for (int k = 0; k < strokes; ++k) {
                const QPointF a(sz.width() * (0.1 + 0.8 * k / std::max(1, strokes)), sz.height() * 0.3);
                send(QEvent::MouseButtonPress, a, Qt::LeftButton);
                QApplication::processEvents();
                for (int i = 1; i <= 5; ++i) {
                    send(QEvent::MouseMove, a + QPointF(0, i * 8), Qt::LeftButton);
                    QApplication::processEvents();
                }
                send(QEvent::MouseButtonRelease, a + QPointF(0, 40), Qt::NoButton);
                QApplication::processEvents();
            }
            // PEP_BENCH_PAUSES=<n>: strokes with a pause after each; prints what the press, the release and the
            // slowest thing done during the pause (panel previews on timers) take, as the history fills up.
            const int pauses = qEnvironmentVariableIntValue("PEP_BENCH_PAUSES");
            double sumPress = 0, sumRelease = 0, sumIdle = 0;
            for (int k = 0; k < pauses; ++k) {
                const QPointF a(sz.width() * (0.1 + 0.8 * (k % 20) / 20.0), sz.height() * (0.2 + 0.01 * (k % 50)));
                QElapsedTimer t;
                t.start();
                send(QEvent::MouseButtonPress, a, Qt::LeftButton);
                QApplication::processEvents();
                sumPress += t.nsecsElapsed() / 1e6;
                for (int i = 1; i <= 5; ++i) {
                    send(QEvent::MouseMove, a + QPointF(0, i * 8), Qt::LeftButton);
                    QApplication::processEvents();
                }
                t.restart();
                send(QEvent::MouseButtonRelease, a + QPointF(0, 40), Qt::NoButton);
                QApplication::processEvents();
                sumRelease += t.nsecsElapsed() / 1e6;
                double idle = 0;
                QElapsedTimer pause;
                pause.start();
                while (pause.elapsed() < 1000) {
                    t.restart();
                    QApplication::processEvents();
                    idle = std::max(idle, t.nsecsElapsed() / 1e6);
                    QThread::msleep(1);
                }
                sumIdle += idle;
                if (k % 10 == 9) {
                    std::printf("bench: strokes %d-%d: press %.1f ms, release %.1f ms, longest block in the pause %.1f ms\n",
                                k - 8, k + 1, sumPress / 10, sumRelease / 10, sumIdle / 10);
                    sumPress = sumRelease = sumIdle = 0;
                }
            }
            if (strokes > 0)
                std::printf("bench: %d strokes, %.2f ms per stroke\n", strokes, st.nsecsElapsed() / 1e6 / strokes);
            std::printf("bench: %d moves, %.2f ms per move, worst %.2f ms, total %lld ms\n", benchMoves,
                        timer.nsecsElapsed() / 1e6 / benchMoves, worst / 1e6, timer.elapsed());
            std::fflush(stdout);
            QApplication::exit(0);
        });

    const int code = app.exec();
    CrashLog::markCleanExit();
    return code;
}
