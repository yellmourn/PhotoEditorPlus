#pragma once

#include <QByteArray>
#include <QDialog>
#include <QImage>
#include <QStringList>

#include <functional>

class QCheckBox;
class QComboBox;
class QLabel;
class QProcess;
class QPushButton;
class QSpinBox;
class QWidget;

// Pictures from outside: the screen, a camera, a scanner (File > Import).
namespace Grab {

// Everything on all screens as one picture; screen >= 0: only that one.
QImage screens(int screen = -1);
// Lets the person drag a box over what's on the screen. Null = given up.
QImage area();
#ifdef Q_OS_WIN
QImage frontWindow(); // the window in front of all others
// Windows' own scanning window. Null + *why (empty: closed without scanning).
QImage scan(QWidget* parent, QString* why);
#endif

struct Camera {
    QString name;        // for people
    QStringList input;   // FFmpeg options up to and including -i
};
QList<Camera> cameras();
// The JPEG pictures in a stream; leaves an unfinished one in `data`. Only the last complete one matters.
QByteArray lastJpeg(QByteArray& data);

} // namespace Grab

// File > Import > Screenshot: what to take, and when.
class ScreenshotDialog : public QDialog
{
    Q_OBJECT
public:
    explicit ScreenshotDialog(QWidget* parent = nullptr);
    // Hides the program's windows if wanted, waits, takes the picture and shows them again.
    QImage take(QWidget* window);
    bool asLayer() const;

private:
    QComboBox* m_what;
    QSpinBox* m_delay;
    QCheckBox *m_hide, *m_layer;
};

// File > Import > Webcam.
class WebcamDialog : public QDialog
{
    Q_OBJECT
public:
    explicit WebcamDialog(bool canBeLayer, QWidget* parent = nullptr);
    ~WebcamDialog() override;
    const QImage& photo() const { return m_photo; }
    bool asLayer() const;
    void waitForTest();
    void takeNow();

private:
    void start();
    void stop();
    void showLive(const QImage& img);
    QList<Grab::Camera> m_cameras;
    QComboBox* m_which;
    QLabel *m_view, *m_state;
    QPushButton *m_take, *m_use;
    QCheckBox *m_mirror, *m_wait, *m_layer;
    QProcess* m_run = nullptr;
    QByteArray m_data;
    QImage m_live, m_photo;
    int m_count = 0;
};
