#include "dialogs/TimeLapseDialog.h"

#include "ScrubField.h"
#include "Video.h"
#include "VideoFFmpeg.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QImageReader>
#include <QLabel>
#include <QPushButton>
#include <QSlider>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

TimeLapseDialog::TimeLapseDialog(const QStringList& files, QWidget* parent) : QDialog(parent), m_files(files)
{
    setWindowTitle("Save Time-Lapse");
    auto* all = new QVBoxLayout(this);
    all->setSpacing(10);
    m_picture = new QLabel(this);
    m_picture->setFixedSize(560, 360);
    m_picture->setAlignment(Qt::AlignCenter);
    m_picture->setStyleSheet("background: #1b1b1b;");
    all->addWidget(m_picture, 0, Qt::AlignHCenter);
    auto* row = new QHBoxLayout;
    m_play = new QToolButton(this);
    m_play->setText("▶");
    m_play->setToolTip("Play");
    m_slider = new QSlider(Qt::Horizontal, this);
    m_slider->setRange(0, std::max(0, int(files.size()) - 1));
    row->addWidget(m_play);
    row->addWidget(m_slider, 1);
    all->addLayout(row);
    auto* form = new QFormLayout;
    m_seconds = new ScrubField("", 1, 600, " s", true, this);
    m_seconds->setValue(std::clamp(int(files.size()) / 8, 5, 60));
    m_hold = new ScrubField("", 0, 30, " s", true, this);
    m_hold->setValue(2);
    m_size = new QComboBox(this);
    const QSize full = QImageReader(files.isEmpty() ? QString() : files.last()).size();
    const int longest = std::max(full.width(), full.height());
    for (int s : {1920, 1280, 960, 640})
        if (s <= longest || m_size->count() == 0)
            m_size->addItem(QString("%1 pixels").arg(std::min(s, longest)), std::min(s, longest));
    m_size->setCurrentIndex(std::min(1, m_size->count() - 1));
    m_format = new QComboBox(this);
    if (VideoFFmpeg::available()) {
        m_format->addItem("MP4 video", "h264");
        m_format->addItem("WebM video", "vp9");
    } else if (VideoIO::supported()) {
        m_format->addItem("MP4 video", "mp4");
    }
    m_format->addItem("Animated GIF", "gif");
    form->addRow("Length:", m_seconds);
    form->addRow("Finished picture stays:", m_hold);
    form->addRow("Longer side:", m_size);
    form->addRow("File type:", m_format);
    all->addLayout(form);
    m_text = new QLabel(this);
    m_text->setWordWrap(true);
    all->addWidget(m_text);
    auto* box = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    box->addButton("Save…", QDialogButtonBox::AcceptRole);
    all->addWidget(box);
    connect(box, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(box, &QDialogButtonBox::rejected, this, &QDialog::reject);
    m_timer = new QTimer(this);
    m_timer->setInterval(40);
    connect(m_timer, &QTimer::timeout, this, [this] {
        const int step = std::max(1, int(double(m_files.size()) / (m_seconds->value() * 25.0)));
        const int next = m_slider->value() + step;
        m_slider->setValue(std::min(next, m_slider->maximum()));
        if (next >= m_slider->maximum())
            m_play->click();
    });
    connect(m_play, &QToolButton::clicked, this, [this] {
        const bool on = !m_timer->isActive();
        if (on && m_slider->value() == m_slider->maximum())
            m_slider->setValue(0);
        on ? m_timer->start() : m_timer->stop();
        m_play->setText(on ? "⏸" : "▶");
        m_play->setToolTip(on ? "Pause" : "Play");
    });
    connect(m_slider, &QSlider::valueChanged, this, &TimeLapseDialog::show);
    connect(m_seconds, &ScrubField::valueChanged, this, &TimeLapseDialog::describe);
    connect(m_format, &QComboBox::currentIndexChanged, this, &TimeLapseDialog::describe);
    m_slider->setValue(m_slider->maximum());
    show(m_slider->value());
    describe();
}

void TimeLapseDialog::show(int i)
{
    if (i < 0 || i >= m_files.size())
        return;
    QImageReader r(m_files[i]);
    const qreal dpr = devicePixelRatioF();
    const QSize box = m_picture->size() * dpr;
    if (r.size().width() > box.width() || r.size().height() > box.height())
        r.setScaledSize(r.size().scaled(box, Qt::KeepAspectRatio));
    QPixmap pm = QPixmap::fromImage(r.read());
    pm.setDevicePixelRatio(dpr);
    m_picture->setPixmap(pm);
}

void TimeLapseDialog::describe()
{
    const bool gif = m_format->currentData().toString() == "gif";
    QString t = QString("%1 pictures recorded.").arg(m_files.size());
    if (gif && m_seconds->value() > 15)
        t += " A GIF this long gets very large; a video is much smaller.";
    m_text->setText(t);
}

TimeLapse::Options TimeLapseDialog::options() const
{
    TimeLapse::Options o;
    o.seconds = m_seconds->value();
    o.hold = m_hold->value();
    o.side = m_size->currentData().toInt();
    o.format = m_format->currentData().toString();
    return o;
}

QString TimeLapseDialog::suffix() const
{
    const QString f = m_format->currentData().toString();
    return f == "gif" ? "gif" : f == "vp9" ? "webm" : "mp4";
}
