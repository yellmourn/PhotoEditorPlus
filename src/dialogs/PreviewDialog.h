#pragma once

#include <QDialog>
#include <QFutureWatcher>
#include <QImage>
#include <QJsonObject>
#include <QStringList>

#include <functional>
#include <map>
#include <vector>

class MaskCanvas;
class QBoxLayout;
class QLabel;
class QPushButton;
class QTimer;
class QVBoxLayout;

// A window with a large zoomable picture on the left and its settings on the right. The settings live in values();
// after a change the picture is worked out again in another thread by `render`.
class PreviewDialog : public QDialog
{
    Q_OBJECT
public:
    // `id`: the settings are remembered under this name ("" = not remembered).
    PreviewDialog(const QString& title, const QString& id, QWidget* parent = nullptr);
    ~PreviewDialog() override;

    const QJsonObject& values() const { return m_values; }
    double num(const QString& key) const { return m_values.value(key).toDouble(); }
    QString text(const QString& key) const { return m_values.value(key).toString(); }
    bool on(const QString& key) const { return m_values.value(key).toBool(); }
    void set(const QString& key, const QJsonValue& v); // the control follows
    void setAll(const QJsonObject& o);                 // only what the window has controls for
    void waitForTest();
    MaskCanvas* canvas() const { return m_canvas; }

    // Makes a smaller copy for a quick preview; *scale = its size compared with the original.
    static QImage smaller(const QImage& img, int longest, double* scale);

signals:
    void aboutToRender(); // `render` can be given fresh data here

protected:
    // Controls, one below the other. They go into the section opened last with section(), or the window's side.
    void heading(const QString& text);
    QLabel* note(const QString& text);
    void slider(const QString& key, const QString& label, int min, int max, int def, const QString& suffix = {}, const QString& tip = {});
    void decimal(const QString& key, const QString& label, double min, double max, double def, int digits, const QString& suffix = {}, const QString& tip = {});
    // The same with one decimal place.
    void fineSlider(const QString& key, const QString& label, double min, double max, double def, const QString& suffix = {}, const QString& tip = {});
    void combo(const QString& key, const QString& label, const QStringList& names, const QStringList& data, const QString& tip = {});
    void choice(const QString& key, const QString& label, const QStringList& names, int def = 0, const QString& tip = {}); // a number
    void check(const QString& key, const QString& label, bool def, const QString& tip = {});
    void color(const QString& key, const QString& label, const QColor& def, const QString& tip = {});
    void line(const QString& key, const QString& label, const QString& def, const QString& hint = {});
    QPushButton* button(const QString& text, const QString& tip, const std::function<void()>& run);
    void widget(QWidget* w);
    void useCanvas(QWidget* w); // something else than a picture on the left
    // A group of controls that can be hidden together; end() goes back to the window's side.
    QWidget* section();
    void end();
    // Call last: adds Reset, the compare button and OK / Cancel.
    void finish(const QString& okText = "OK", bool resettable = true);
    QPushButton* okButton() const { return m_ok; }

    void setBefore(const QImage& img) { m_before = img; } // for the compare button
    // Works out the picture (another thread); null = leave the picture as it is.
    std::function<QImage(const QJsonObject&)> render;
    // Something changed (main thread, before the picture is worked out). key "" = many things.
    std::function<void(const QString& key)> changed;
    std::function<void(const QImage&)> rendered;       // the picture is there (main thread); default: shown
    void again(int delay = 60);                        // work the picture out again
    void showPicture(const QImage& img);
    void done(int result) override;
    void keepSettings();                               // done(Accepted) does this too

    QVBoxLayout* m_side;

private:
    void start();
    void touch(const QString& key);
    QBoxLayout* place() const;
    QString m_id;
    QJsonObject m_values, m_defaults, m_saved;
    std::map<QString, std::function<void(const QJsonValue&)>> m_setters;
    MaskCanvas* m_canvas;
    QWidget* m_section = nullptr;
    QPushButton* m_ok = nullptr;
    QTimer* m_timer;
    QFutureWatcher<QImage> m_watch;
    QImage m_before, m_now;
    bool m_dirty = false, m_setting = false, m_comparing = false;
};
