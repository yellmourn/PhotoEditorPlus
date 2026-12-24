#include "dialogs/GrabDialogs.h"

#include "VideoFFmpeg.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFormLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QScreen>
#include <QSettings>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QTimer>
#include <QVBoxLayout>
#include <QWindow>

#include <algorithm>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dwmapi.h>
#include <oleauto.h>
#endif

namespace Grab {

QImage screens(int screen)
{
    const QList<QScreen*> all = QGuiApplication::screens();
    if (screen >= 0 && screen < all.size())
        return all[screen]->grabWindow(0).toImage();
    if (all.size() == 1)
        return all[0]->grabWindow(0).toImage();
    // Side by side as they stand, at the sharpest screen's scale.
    double k = 1;
    QRect whole;
    for (QScreen* s : all) {
        k = std::max(k, s->devicePixelRatio());
        whole |= s->geometry();
    }
    QImage out((QSizeF(whole.size()) * k).toSize(), QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::black);
    QPainter p(&out);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    for (QScreen* s : all) {
        QImage img = s->grabWindow(0).toImage();
        img.setDevicePixelRatio(1);
        const QRectF at((s->geometry().topLeft() - whole.topLeft()).toPointF() * k, QSizeF(s->geometry().size()) * k);
        p.drawImage(at, img);
    }
    return out;
}

namespace {

// One screen, frozen; a dragged box picks a part of it.
class Overlay : public QWidget
{
public:
    Overlay(QScreen* s, QEventLoop* loop, QImage* result) : m_loop(loop), m_result(result)
    {
        setWindowFlags(Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool);
        setAttribute(Qt::WA_DeleteOnClose, false);
        m_img = s->grabWindow(0).toImage();
        m_img.setDevicePixelRatio(1);
        setGeometry(s->geometry());
        setCursor(Qt::CrossCursor);
        setMouseTracking(true);
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.drawImage(rect(), m_img);
        p.fillRect(rect(), QColor(0, 0, 0, 110));
        const QRect r = QRect(m_from, m_to).normalized();
        if (m_down && r.width() > 1) {
            const double k = double(m_img.width()) / width();
            p.drawImage(r, m_img, QRectF(r.x() * k, r.y() * k, r.width() * k, r.height() * k));
            p.setPen(QPen(QColor("#4a9eff"), 1));
            p.drawRect(r);
            p.setPen(Qt::white);
            p.drawText(r.bottomRight() + QPoint(-90, 18), QString("%1 x %2").arg(int(r.width() * k)).arg(int(r.height() * k)));
        } else {
            QFont f = font();
            f.setPointSize(15);
            p.setFont(f);
            p.setPen(Qt::white);
            p.drawText(rect(), Qt::AlignCenter, "Drag a box over what you want. Esc = cancel");
        }
    }
    void mousePressEvent(QMouseEvent* e) override
    {
        if (e->button() != Qt::LeftButton) {
            m_loop->quit();
            return;
        }
        m_down = true;
        m_from = m_to = e->pos();
    }
    void mouseMoveEvent(QMouseEvent* e) override
    {
        m_to = e->pos();
        if (m_down)
            update();
    }
    void mouseReleaseEvent(QMouseEvent*) override
    {
        const QRect r = QRect(m_from, m_to).normalized();
        m_down = false;
        if (r.width() < 4 || r.height() < 4) {
            update();
            return;
        }
        const double k = double(m_img.width()) / width();
        *m_result = m_img.copy(QRectF(r.x() * k, r.y() * k, r.width() * k, r.height() * k).toRect() & m_img.rect());
        m_loop->quit();
    }
    void keyPressEvent(QKeyEvent* e) override
    {
        if (e->key() == Qt::Key_Escape)
            m_loop->quit();
    }

private:
    QEventLoop* m_loop;
    QImage* m_result;
    QImage m_img;
    QPoint m_from, m_to;
    bool m_down = false;
};

} // namespace

QImage area()
{
    QEventLoop loop;
    QImage result;
    std::vector<std::unique_ptr<Overlay>> all;
    for (QScreen* s : QGuiApplication::screens())
        all.push_back(std::make_unique<Overlay>(s, &loop, &result));
    for (auto& o : all) {
        o->show();
        o->raise();
    }
    all.front()->activateWindow();
    all.front()->setFocus();
    loop.exec();
    return result;
}

#ifdef Q_OS_WIN
QImage frontWindow()
{
    const HWND w = GetForegroundWindow();
    RECT r{};
    if (!w || (FAILED(DwmGetWindowAttribute(w, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof r)) && !GetWindowRect(w, &r)))
        return {};
    // Windows counts in real pixels from the main screen's corner; find the screen it is on.
    const POINT mid{(r.left + r.right) / 2, (r.top + r.bottom) / 2};
    MONITORINFOEXW info{};
    info.cbSize = sizeof info;
    if (!GetMonitorInfoW(MonitorFromPoint(mid, MONITOR_DEFAULTTONEAREST), &info))
        return {};
    for (QScreen* s : QGuiApplication::screens())
        if (s->name() == QString::fromWCharArray(info.szDevice) || QGuiApplication::screens().size() == 1) {
            QImage img = s->grabWindow(0).toImage();
            img.setDevicePixelRatio(1);
            return img.copy(QRect(QPoint(int(r.left - info.rcMonitor.left), int(r.top - info.rcMonitor.top)), QSize(int(r.right - r.left), int(r.bottom - r.top))) & img.rect());
        }
    return {};
}

namespace {
// A method of an automation object by its name.
HRESULT call(IDispatch* o, const wchar_t* name, WORD kind, std::vector<VARIANT> args, VARIANT* result)
{
    DISPID id;
    LPOLESTR n = const_cast<LPOLESTR>(name);
    HRESULT hr = o->GetIDsOfNames(IID_NULL, &n, 1, LOCALE_USER_DEFAULT, &id);
    if (FAILED(hr))
        return hr;
    std::reverse(args.begin(), args.end());
    DISPPARAMS p{args.empty() ? nullptr : args.data(), nullptr, UINT(args.size()), 0};
    return o->Invoke(id, IID_NULL, LOCALE_USER_DEFAULT, kind, &p, result, nullptr, nullptr);
}
VARIANT number(long v)
{
    VARIANT a;
    VariantInit(&a);
    a.vt = VT_I4;
    a.lVal = v;
    return a;
}
VARIANT yes(bool v)
{
    VARIANT a;
    VariantInit(&a);
    a.vt = VT_BOOL;
    a.boolVal = v ? VARIANT_TRUE : VARIANT_FALSE;
    return a;
}
VARIANT words(const QString& s)
{
    VARIANT a;
    VariantInit(&a);
    a.vt = VT_BSTR;
    a.bstrVal = SysAllocString(reinterpret_cast<const OLECHAR*>(s.utf16()));
    return a;
}
} // namespace

QImage scan(QWidget*, QString* why)
{
    // "Windows Image Acquisition", which every scanner with a Windows driver answers to.
    const HRESULT started = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    QImage out;
    CLSID id;
    IDispatch* dialog = nullptr;
    if (FAILED(CLSIDFromProgID(L"WIA.CommonDialog", &id)) || FAILED(CoCreateInstance(id, nullptr, CLSCTX_INPROC_SERVER, IID_IDispatch, reinterpret_cast<void**>(&dialog)))) {
        *why = "Windows can't use scanners on this PC (its Windows Image Acquisition service is missing).";
    } else {
        VARIANT file;
        VariantInit(&file);
        VARIANT png = words("{B96B3CAF-0728-11D3-9D7B-0000F81EF32E}");
        // Any scanner, best quality, as PNG; asks which scanner only when there are several.
        const HRESULT hr = call(dialog, L"ShowAcquireImage", DISPATCH_METHOD, {number(1), number(0), number(131072), png, yes(false), yes(true), yes(false)}, &file);
        VariantClear(&png);
        if (FAILED(hr)) {
            *why = "No scanner answered. Is it switched on and connected, and does it work in Windows' own Scan app?";
        } else if (file.vt == VT_DISPATCH && file.pdispVal) {
            const QTemporaryDir dir;
            const QString path = dir.filePath("scan.png");
            VARIANT name = words(QDir::toNativeSeparators(path));
            if (SUCCEEDED(call(file.pdispVal, L"SaveFile", DISPATCH_METHOD, {name}, nullptr)))
                out = QImage(path); // whatever format the scanner chose, it is told by its contents
            VariantClear(&name);
            if (out.isNull())
                *why = "The scanner's picture couldn't be read.";
        }
        VariantClear(&file);
        dialog->Release();
    }
    if (SUCCEEDED(started))
        CoUninitialize();
    return out;
}
#endif

QByteArray lastJpeg(QByteArray& data)
{
    QByteArray out;
    qsizetype from = 0;
    for (;;) {
        const qsizetype a = data.indexOf("\xFF\xD8", from);
        if (a < 0)
            break;
        const qsizetype b = data.indexOf("\xFF\xD9", a + 2);
        if (b < 0) {
            from = a;
            break;
        }
        out = data.mid(a, b + 2 - a);
        from = b + 2;
    }
    data.remove(0, from);
    return out;
}

namespace {
QString said(const QStringList& args)
{
    QProcess p;
    p.start(VideoFFmpeg::ffmpegPath(), args);
    p.waitForFinished(8000);
    return QString::fromUtf8(p.readAllStandardError());
}
} // namespace

QList<Camera> cameras()
{
    QList<Camera> out;
    if (qEnvironmentVariableIsSet("PEP_TEST_CAMERA"))
        return {{"Test camera", {"-re", "-f", "lavfi", "-i", "testsrc=size=1280x720:rate=15"}}};
    if (!VideoFFmpeg::available())
        return out;
#ifdef Q_OS_WIN
    const QString list = said({"-hide_banner", "-list_devices", "true", "-f", "dshow", "-i", "dummy"});
    QStringList names;
    bool video = false;
    for (const QString& l : list.split('\n')) {
        if (l.contains("DirectShow video devices"))
            video = true;
        else if (l.contains("DirectShow audio devices"))
            video = false;
        const auto m = QRegularExpression("\"([^\"@][^\"]*)\"(.*)").match(l);
        if (m.hasMatch() && !l.contains("Alternative name") && (m.captured(2).contains("(video)") || (video && !m.captured(2).contains("("))))
            names << m.captured(1);
    }
    for (const QString& n : names) {
        // Its largest picture that still moves.
        const QString modes = said({"-hide_banner", "-f", "dshow", "-list_options", "true", "-i", "video=" + n});
        QSize best;
        QString codec;
        auto it = QRegularExpression("(vcodec|pixel_format)=(\\w+).*max s=(\\d+)x(\\d+) fps=([\\d.]+)").globalMatch(modes);
        while (it.hasNext()) {
            const auto m = it.next();
            const QSize s(m.captured(3).toInt(), m.captured(4).toInt());
            if (m.captured(5).toDouble() >= 10 && s.width() <= 3840 && s.width() * s.height() > best.width() * best.height()) {
                best = s;
                codec = m.captured(1) == "vcodec" ? m.captured(2) : QString();
            }
        }
        QStringList in{"-f", "dshow", "-rtbufsize", "256M"};
        if (!best.isEmpty())
            in << "-video_size" << QString("%1x%2").arg(best.width()).arg(best.height());
        if (!codec.isEmpty())
            in << "-vcodec" << codec;
        out << Camera{n, in << "-i" << "video=" + n};
    }
#else
    for (const QString& d : QDir("/dev").entryList({"video*"}, QDir::System))
        out << Camera{d, {"-f", "v4l2", "-i", "/dev/" + d}};
#endif
    return out;
}

} // namespace Grab

// ------------------------------------------------------------------ screenshot

ScreenshotDialog::ScreenshotDialog(QWidget* parent) : QDialog(parent)
{
    setWindowTitle("Screenshot");
    auto* form = new QFormLayout(this);
    m_what = new QComboBox(this);
    m_what->addItem("An area I drag", "area");
    m_what->addItem(QGuiApplication::screens().size() > 1 ? "All screens" : "The whole screen", "all");
    if (QGuiApplication::screens().size() > 1)
        for (int i = 0; i < QGuiApplication::screens().size(); ++i)
            m_what->addItem(QString("Screen %1").arg(i + 1), QString::number(i));
#ifdef Q_OS_WIN
    m_what->addItem("The window in front", "window");
#endif
    QSettings st;
    m_what->setCurrentIndex(std::max(0, m_what->findData(st.value("screenshot/what"))));
    form->addRow("Take:", m_what);
    m_delay = new QSpinBox(this);
    m_delay->setRange(0, 30);
    m_delay->setSuffix(" seconds");
    m_delay->setValue(st.value("screenshot/delay", 0).toInt());
    m_delay->setToolTip("Time to open a menu or bring a window to the front");
    form->addRow("Wait:", m_delay);
    m_hide = new QCheckBox("Hide PhotoEditorPlus", this);
    m_hide->setChecked(st.value("screenshot/hide", true).toBool());
    form->addRow(QString(), m_hide);
    m_layer = new QCheckBox("Put it into the open picture as a layer", this);
    m_layer->setChecked(st.value("screenshot/layer", false).toBool());
    form->addRow(QString(), m_layer);
    auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    box->button(QDialogButtonBox::Ok)->setText("Take It");
    form->addRow(box);
    connect(box, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(box, &QDialogButtonBox::rejected, this, &QDialog::reject);
}

bool ScreenshotDialog::asLayer() const { return m_layer->isChecked(); }

QImage ScreenshotDialog::take(QWidget* window)
{
    QSettings st;
    st.setValue("screenshot/what", m_what->currentData());
    st.setValue("screenshot/delay", m_delay->value());
    st.setValue("screenshot/hide", m_hide->isChecked());
    st.setValue("screenshot/layer", m_layer->isChecked());
    hide();
    const Qt::WindowStates was = window->windowState();
    if (m_hide->isChecked())
        window->showMinimized();
    // The windows need a moment to be gone from the screen.
    QEventLoop wait;
    QTimer::singleShot(std::max(m_hide->isChecked() ? 450 : 200, m_delay->value() * 1000), &wait, &QEventLoop::quit);
    wait.exec();
    const QString what = m_what->currentData().toString();
    QImage img;
    if (what == "area")
        img = Grab::area();
#ifdef Q_OS_WIN
    else if (what == "window")
        img = Grab::frontWindow();
#endif
    else
        img = Grab::screens(what == "all" ? -1 : what.toInt());
    if (m_hide->isChecked()) {
        window->setWindowState(was & ~Qt::WindowMinimized);
        window->show();
        window->raise();
        window->activateWindow();
    }
    img.setDevicePixelRatio(1);
    return img;
}

// ------------------------------------------------------------------ webcam

WebcamDialog::WebcamDialog(bool canBeLayer, QWidget* parent) : QDialog(parent)
{
    setWindowTitle("Webcam");
    resize(820, 620);
    auto* l = new QVBoxLayout(this);
    m_view = new QLabel(this);
    m_view->setAlignment(Qt::AlignCenter);
    m_view->setMinimumSize(480, 320);
    m_view->setStyleSheet("background: #1f1f1f; color: #9a9a9a;");
    m_view->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    l->addWidget(m_view, 1);
    m_state = new QLabel(this);
    m_state->setWordWrap(true);
    l->addWidget(m_state);
    auto* row = new QHBoxLayout;
    m_which = new QComboBox(this);
    row->addWidget(m_which, 1);
    m_mirror = new QCheckBox("Mirror", this);
    m_mirror->setChecked(QSettings().value("webcam/mirror", false).toBool());
    m_wait = new QCheckBox("Count down from 3", this);
    m_layer = new QCheckBox("As a layer", this);
    m_layer->setToolTip("Puts the photo into the open picture");
    m_layer->setVisible(canBeLayer);
    row->addWidget(m_mirror);
    row->addWidget(m_wait);
    row->addWidget(m_layer);
    l->addLayout(row);
    auto* row2 = new QHBoxLayout;
    row2->addStretch();
    m_take = new QPushButton("Take Photo", this);
    m_take->setDefault(true);
    m_use = new QPushButton("Use This Photo", this);
    m_use->setEnabled(false);
    auto* cancel = new QPushButton("Cancel", this);
    row2->addWidget(m_take);
    row2->addWidget(m_use);
    row2->addWidget(cancel);
    l->addLayout(row2);
    m_cameras = Grab::cameras();
    for (const Grab::Camera& c : m_cameras)
        m_which->addItem(c.name);
    connect(m_which, &QComboBox::currentIndexChanged, this, &WebcamDialog::start);
    connect(m_take, &QPushButton::clicked, this, [this] {
        if (!m_photo.isNull()) { // take another one
            m_photo = QImage();
            m_use->setEnabled(false);
            m_take->setText("Take Photo");
            return;
        }
        if (!m_wait->isChecked()) {
            takeNow();
            return;
        }
        m_count = 3;
        m_take->setEnabled(false);
        auto* t = new QTimer(this);
        connect(t, &QTimer::timeout, this, [this, t] {
            if (--m_count > 0)
                return;
            t->deleteLater();
            m_take->setEnabled(true);
            takeNow();
        });
        t->start(1000);
    });
    connect(m_use, &QPushButton::clicked, this, &QDialog::accept);
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(m_mirror, &QCheckBox::toggled, this, [](bool on) { QSettings().setValue("webcam/mirror", on); });
    start();
}

WebcamDialog::~WebcamDialog() { stop(); }

bool WebcamDialog::asLayer() const { return m_layer->isChecked() && !m_layer->isHidden(); }

void WebcamDialog::stop()
{
    if (!m_run)
        return;
    m_run->disconnect(this);
    m_run->kill();
    m_run->waitForFinished(2000);
    delete m_run;
    m_run = nullptr;
}

void WebcamDialog::start()
{
    stop();
    m_data.clear();
    m_live = QImage();
    const int i = m_which->currentIndex();
    m_take->setEnabled(false);
    if (i < 0) {
        m_view->setText("No camera was found.");
        m_state->setText(VideoFFmpeg::available() ? "Plug it in and open this window again. Windows can also keep programs away from the camera: Settings > Privacy > Camera."
                                                  : "Cameras are read by the video tools, which are missing from this installation. Run setup again.");
        return;
    }
    m_view->setText("Starting the camera…");
    m_state->clear();
    m_run = new QProcess(this);
    connect(m_run, &QProcess::readyReadStandardOutput, this, [this] {
        m_data += m_run->readAllStandardOutput();
        const QByteArray jpg = Grab::lastJpeg(m_data);
        if (jpg.isEmpty())
            return;
        const QImage img = QImage::fromData(jpg, "JPG");
        if (img.isNull())
            return;
        m_live = m_mirror->isChecked() ? img.mirrored(true, false) : img;
        if (m_count == 0)
            m_take->setEnabled(true);
        if (m_photo.isNull())
            showLive(m_live);
    });
    connect(m_run, &QProcess::finished, this, [this] {
        if (m_live.isNull())
            m_view->setText("The camera can't be used.");
        m_state->setText("The camera stopped. Another program may be using it.");
        m_take->setEnabled(!m_photo.isNull());
    });
    m_run->setStandardErrorFile(QProcess::nullDevice());
    m_run->start(VideoFFmpeg::ffmpegPath(), QStringList{"-hide_banner", "-loglevel", "error"} + m_cameras[i].input + QStringList{"-an", "-r", "15", "-c:v", "mjpeg", "-q:v", "2", "-f", "mjpeg", "-"});
}

void WebcamDialog::showLive(const QImage& img)
{
    QImage s = img.scaled(m_view->size() * devicePixelRatioF(), Qt::KeepAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_RGB32);
    if (m_count > 0) {
        QPainter p(&s);
        QFont f = font();
        f.setPixelSize(s.height() / 3);
        f.setBold(true);
        p.setFont(f);
        p.setPen(QColor(255, 255, 255, 210));
        p.drawText(s.rect(), Qt::AlignCenter, QString::number(m_count));
    }
    QPixmap pm = QPixmap::fromImage(s);
    pm.setDevicePixelRatio(devicePixelRatioF());
    m_view->setPixmap(pm);
}

void WebcamDialog::takeNow()
{
    m_count = 0;
    if (m_live.isNull())
        return;
    m_photo = m_live;
    showLive(m_photo);
    m_take->setText("Take Another");
    m_use->setEnabled(true);
    m_state->setText(QString("%1 x %2 pixels").arg(m_photo.width()).arg(m_photo.height()));
}

void WebcamDialog::waitForTest()
{
    QElapsedTimer t;
    t.start();
    while (m_live.isNull() && t.elapsed() < 10000)
        QApplication::processEvents(QEventLoop::AllEvents, 20);
}
