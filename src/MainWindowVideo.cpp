// Video timeline commands: File > Import > Video Frames to Layers, File > Export > Render Video.
#include "MainWindow.h"
#include "ExportFiles.h"

#include "CanvasView.h"
#include "Document.h"
#include "Audio.h"
#include "GifWriter.h"
#include "Layer.h"
#include "Video.h"
#include "VideoFFmpeg.h"
#include "panels/TimelinePanel.h"
#include "SafeFile.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QTemporaryDir>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDockWidget>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QProgressDialog>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QStatusBar>

#include <algorithm>
#include <cmath>

namespace {
constexpr int kMaxImportFrames = 900;

QString videoFilter()
{
    QStringList p;
    for (const QString& s : VideoIO::readableSuffixes())
        p << "*." + s;
    return QString("Video (%1);;All Files (*)").arg(p.join(' '));
}
} // namespace

void MainWindow::importVideo()
{
    CanvasView* v = currentView();
    if (!VideoIO::supported()) {
        QMessageBox::information(this, "Import Video", "Video files can be opened on Windows only.");
        return;
    }
    QSettings s;
    const QString path = QFileDialog::getOpenFileName(this, "Import Video Frames to Layers", s.value("lastOpenDir").toString(), videoFilter());
    if (path.isEmpty())
        return;
    if (!v) {
        openFiles({path}); // opens it as a new document with a video layer
        return;
    }
    Document* d = v->document();
    v->finishTool();
    std::vector<QImage> frames;
    double fps = 30;
    QString why;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const bool ok = VideoIO::read(path, kMaxImportFrames, std::max(d->width(), d->height()), &frames, &fps, &why);
    QApplication::restoreOverrideCursor();
    if (!ok) {
        QMessageBox::warning(this, "Import Video", why);
        return;
    }
    Layer* layer = Video::addVideoLayer(d, QFileInfo(path).completeBaseName(), frames, fps);
    // Its sound comes along as an audio clip that moves with the video layer.
    if (layer && Audio::hasSound(path)) {
        QApplication::setOverrideCursor(Qt::WaitCursor);
        QString err;
        Audio::add(d, path, Video::clip(d, layer).start, layer->id(), &err);
        QApplication::restoreOverrideCursor();
    }
    m_timelineDock->show();
    m_timelineDock->raise();
    if (int(frames.size()) >= kMaxImportFrames)
        statusBar()->showMessage(QString("Only the first %1 frames were imported.").arg(kMaxImportFrames), 8000);
}

void MainWindow::addAudio()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    Document* d = v->document();
    v->finishTool();
    QSettings s;
    const QString path = QFileDialog::getOpenFileName(this, "Add Audio", s.value("lastAudioDir", s.value("lastOpenDir")).toString(),
                                                      Audio::fileFilter());
    if (path.isEmpty())
        return;
    s.setValue("lastAudioDir", QFileInfo(path).path());
    const bool hadTimeline = Video::has(d);
    QString why;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const bool ok = Audio::add(d, path, hadTimeline ? Video::time(d) : 0, 0, &why);
    QApplication::restoreOverrideCursor();
    if (!ok) {
        QMessageBox::warning(this, "Add Audio", "The sound could not be added. " + why);
        return;
    }
    Video::apply(d);
    m_timelineDock->show();
    m_timelineDock->raise();
    if (m_timeline)
        m_timeline->setDocument(d); // shows the video timeline if this made one
}

void MainWindow::renderVideo()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    Document* d = v->document();
    v->finishTool();
    if (!Video::has(d)) {
        QMessageBox::information(this, "Render Video", "Make a video timeline first: Window > Timeline, then Create Video Timeline.");
        return;
    }
    QDialog dlg(this);
    dlg.setWindowTitle("Render Video");
    auto* name = new QLineEdit(&dlg);
    QSettings s;
    name->setText(ExportFiles::docDir(d) + "/" + ExportFiles::docBase(d));
    auto* browse = new QPushButton("Select Folder…", &dlg);
    auto* format = new QComboBox(&dlg);
    if (VideoFFmpeg::available()) {
        // The bundled FFmpeg: more codecs and better quality per megabyte.
        for (const auto& c : VideoFFmpeg::codecs())
            format->addItem(QString(c.name), QString("ff:") + c.id);
    } else {
        format->addItem("MP4 video (H.264)", "mp4");
    }
    format->addItem("Animated GIF", "gif");
    format->addItem("PNG pictures (one per frame)", "png");
    if (!VideoIO::supported())
        format->setCurrentIndex(1);
    auto* quality = new QComboBox(&dlg);
    if (VideoFFmpeg::available())
        quality->addItems({"Low (small file)", "Medium", "High", "Maximum"});
    else
        quality->addItems({"Low (2 Mbps)", "Medium (6 Mbps)", "High (12 Mbps)", "Maximum (25 Mbps)"});
    quality->setCurrentIndex(2);
    auto* scale = new QSpinBox(&dlg);
    scale->setRange(5, 100);
    scale->setValue(100);
    scale->setSuffix(" %");
    const int n = Video::frameCount(d);
    auto* from = new QSpinBox(&dlg);
    auto* to = new QSpinBox(&dlg);
    from->setRange(1, n);
    to->setRange(1, n);
    from->setValue(1);
    to->setValue(n);
    auto* sizeLabel = new QLabel(&dlg);
    auto updateSize = [d, scale, sizeLabel] {
        const QSize sz = d->size() * (scale->value() / 100.0);
        sizeLabel->setText(QString("%1 × %2 px at %3 fps").arg(sz.width()).arg(sz.height()).arg(Video::fps(d), 0, 'g', 5));
    };
    connect(scale, &QSpinBox::valueChanged, &dlg, updateSize);
    updateSize();
    auto* row = new QHBoxLayout;
    row->addWidget(name, 1);
    row->addWidget(browse);
    connect(browse, &QPushButton::clicked, &dlg, [&dlg, name] {
        const QString dir = QFileDialog::getExistingDirectory(&dlg, "Select Folder", QFileInfo(name->text()).path());
        if (!dir.isEmpty())
            name->setText(dir + "/" + QFileInfo(name->text()).fileName());
    });
    auto* range = new QHBoxLayout;
    range->addWidget(new QLabel("Frames", &dlg));
    range->addWidget(from);
    range->addWidget(new QLabel("to", &dlg));
    range->addWidget(to);
    range->addStretch();
    auto* form = new QFormLayout;
    form->addRow("Name:", row);
    form->addRow("Format:", format);
    form->addRow("Quality:", quality);
    form->addRow("Size:", scale);
    form->addRow("", sizeLabel);
    form->addRow("Range:", range);
    auto* sound = new QCheckBox("Include sound", &dlg);
    const bool hasSound = !Audio::clips(d).empty();
    sound->setChecked(hasSound);
    sound->setEnabled(hasSound);
    if (!hasSound)
        sound->setToolTip("The timeline has no audio clips.");
    form->addRow("Audio:", sound);
    auto syncFormat = [format, quality, sound, hasSound] {
        const QString k = format->currentData().toString();
        quality->setEnabled(k == "mp4" || k.startsWith("ff:"));
        sound->setEnabled(hasSound && k.startsWith("ff:")); // GIF / PNG have no sound
    };
    connect(format, &QComboBox::currentIndexChanged, &dlg, syncFormat);
    syncFormat();
    auto* box = new QDialogButtonBox(QDialogButtonBox::Cancel, &dlg);
    box->addButton("Render", QDialogButtonBox::AcceptRole);
    connect(box, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(box, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    auto* lay = new QVBoxLayout(&dlg);
    lay->addLayout(form);
    lay->addWidget(box);
    dlg.resize(560, dlg.sizeHint().height());
    if (dlg.exec() != QDialog::Accepted)
        return;

    const QString kind = format->currentData().toString();
    QString suffix = kind;
    for (const auto& c : VideoFFmpeg::codecs())
        if (kind == QString("ff:") + c.id)
            suffix = c.suffix;
    QString path = name->text();
    if (QFileInfo(path).suffix().compare(suffix, Qt::CaseInsensitive) != 0)
        path += "." + suffix;
    const int a = std::min(from->value(), to->value()) - 1, b = std::max(from->value(), to->value()) - 1;
    const int count = b - a + 1;
    const QSize outSize = (d->size() * (scale->value() / 100.0)).expandedTo(QSize(2, 2));
    QProgressDialog progress("Rendering video…", "Cancel", 0, count, this);
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(300);
    auto frameAt = [&](int i) -> QImage {
        progress.setValue(i);
        QApplication::processEvents();
        if (progress.wasCanceled())
            return {};
        std::vector<QImage> one = Video::render(d, a + i, a + i);
        if (one.empty())
            return {};
        QImage img = one.front();
        if (img.size() != outSize)
            img = img.scaled(outSize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        return img;
    };
    QString why;
    bool ok = true;
    if (kind.startsWith("ff:")) {
        QString wav;
        QTemporaryDir tmp;
        if (sound->isEnabled() && sound->isChecked() && tmp.isValid()) {
            wav = tmp.filePath("sound.wav");
            const std::vector<float> mixed = Audio::mix(d, a / Video::fps(d), count / Video::fps(d));
            if (!Audio::writeWav(wav, mixed, &why))
                wav.clear();
        }
        ok = SafeFile::replace(path, [&](const QString& file) {
            return VideoFFmpeg::write(file, kind.mid(3), count, Video::fps(d), outSize, quality->currentIndex(), frameAt, &why, wav);
        }, &why);
    } else if (kind == "mp4") {
        const int kbps[] = {2000, 6000, 12000, 25000};
        ok = SafeFile::replace(path, [&](const QString& file) {
            return VideoIO::writeMp4(file, count, Video::fps(d), outSize, kbps[quality->currentIndex()], frameAt, &why);
        }, &why);
    } else if (kind == "gif") {
        std::vector<QImage> frames;
        std::vector<double> delays;
        for (int i = 0; i < count && ok; ++i) {
            QImage img = frameAt(i);
            if (img.isNull())
                ok = false;
            frames.push_back(img);
            delays.push_back(1.0 / Video::fps(d));
        }
        if (ok)
            ok = Gif::write(path, frames, delays, Gif::Options(), &why);
        else
            why = "Cancelled.";
    } else {
        const QString stem = QFileInfo(path).path() + "/" + QFileInfo(path).completeBaseName();
        for (int i = 0; i < count && ok; ++i) {
            const QImage img = frameAt(i);
            const QString file = QString("%1_%2.png").arg(stem).arg(a + i + 1, 4, 10, QLatin1Char('0'));
            if (img.isNull()) {
                ok = false;
                why = "Cancelled.";
            } else if (!SafeFile::save(img, file)) {
                ok = false;
                why = "Couldn't write " + file;
            }
        }
    }
    progress.setValue(count);
    if (!ok)
        QMessageBox::warning(this, "Render Video", "The video was not rendered. " + why);
    else
        statusBar()->showMessage("Rendered " + QFileInfo(path).fileName(), 6000);
}
