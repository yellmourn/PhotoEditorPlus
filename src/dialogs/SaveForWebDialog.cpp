#include "dialogs/SaveForWebDialog.h"

#include "PhotoInfo.h"

#include "Channels.h"
#include "GifWriter.h"

#include <QApplication>
#include <QBuffer>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QImageWriter>
#include <QLabel>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QSlider>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>

#include <cmath>

namespace {

enum Fmt { GIF, PNG8, PNG24, JPEG };

QImage checker(const QImage& img)
{
    QImage out(img.size(), QImage::Format_ARGB32_Premultiplied);
    QPainter p(&out);
    for (int y = 0; y < out.height(); y += 8)
        for (int x = 0; x < out.width(); x += 8)
            p.fillRect(x, y, 8, 8, (x / 8 + y / 8) % 2 ? QColor(204, 204, 204) : Qt::white);
    p.drawImage(0, 0, img);
    return out;
}

QString sizeText(qint64 bytes)
{
    if (bytes < 1024)
        return QString("%1 bytes").arg(bytes);
    if (bytes < 1024 * 1024)
        return QString("%1K").arg(QString::number(bytes / 1024.0, 'f', 1));
    return QString("%1M").arg(QString::number(bytes / 1048576.0, 'f', 2));
}

} // namespace

SaveForWebDialog::SaveForWebDialog(const std::vector<QImage>& frames, const std::vector<double>& delays, int loops,
                                   const QString& baseName, QWidget* parent)
    : QDialog(parent), m_frames(frames), m_delays(delays), m_base(baseName)
{
    setWindowTitle("Save for Web (Legacy)");
    resize(1200, 760);
    QSettings s;

    // Two-up preview: original and optimized.
    m_original = new QLabel(this);
    m_optimized = new QLabel(this);
    auto* views = new QHBoxLayout;
    for (auto [label, title] : {std::pair<QLabel*, QString>{m_original, "Original"}, {m_optimized, "Optimized"}}) {
        auto* col = new QVBoxLayout;
        auto* t = new QLabel(title, this);
        t->setStyleSheet("color: #bbb; font-weight: bold;");
        col->addWidget(t);
        auto* area = new QScrollArea(this);
        area->setAlignment(Qt::AlignCenter);
        area->setStyleSheet("QScrollArea { background: #1e1e1e; border: 1px solid #444; }");
        label->setAlignment(Qt::AlignCenter);
        area->setWidget(label);
        area->setWidgetResizable(true);
        col->addWidget(area, 1);
        views->addLayout(col, 1);
    }

    m_format = new QComboBox(this);
    m_format->addItems({"GIF", "PNG-8", "PNG-24", "JPEG"});
    m_format->setCurrentIndex(s.value("sfw/format", frames.size() > 1 ? GIF : PNG24).toInt());
    if (frames.size() > 1)
        m_format->setCurrentIndex(GIF);

    m_indexedBox = new QWidget(this);
    auto* ib = new QFormLayout(m_indexedBox);
    ib->setContentsMargins(0, 0, 0, 0);
    m_palette = new QComboBox(this);
    m_palette->addItems({"Exact", "Web", "Adaptive"});
    m_palette->setCurrentIndex(s.value("sfw/palette", 2).toInt());
    m_colors = new QSpinBox(this);
    m_colors->setRange(2, 256);
    m_colors->setValue(s.value("sfw/colors", 256).toInt());
    m_dither = new QCheckBox("Dither", this);
    m_dither->setChecked(s.value("sfw/dither", true).toBool());
    ib->addRow("Colors reduction:", m_palette);
    ib->addRow("Colors:", m_colors);
    ib->addRow("", m_dither);

    m_jpegBox = new QWidget(this);
    auto* jb = new QFormLayout(m_jpegBox);
    jb->setContentsMargins(0, 0, 0, 0);
    m_quality = new QSlider(Qt::Horizontal, this);
    m_quality->setRange(0, 100);
    m_qualitySpin = new QSpinBox(this);
    m_qualitySpin->setRange(0, 100);
    auto* qrow = new QHBoxLayout;
    qrow->addWidget(m_quality, 1);
    qrow->addWidget(m_qualitySpin);
    m_progressive = new QCheckBox("Progressive", this);
    m_progressive->setChecked(s.value("sfw/progressive", false).toBool());
    jb->addRow("Quality:", qrow);
    jb->addRow("", m_progressive);
    connect(m_quality, &QSlider::valueChanged, m_qualitySpin, &QSpinBox::setValue);
    connect(m_qualitySpin, qOverload<int>(&QSpinBox::valueChanged), m_quality, &QSlider::setValue);
    m_quality->setValue(s.value("sfw/quality", 60).toInt());

    m_transparency = new QCheckBox("Transparency", this);
    m_transparency->setChecked(true);

    const QSize orig = frames.empty() ? QSize(1, 1) : frames[0].size();
    m_width = new QSpinBox(this);
    m_height = new QSpinBox(this);
    m_percent = new QSpinBox(this);
    m_width->setRange(1, 30000);
    m_height->setRange(1, 30000);
    m_percent->setRange(1, 1000);
    m_width->setSuffix(" px");
    m_height->setSuffix(" px");
    m_percent->setSuffix(" %");
    m_width->setValue(orig.width());
    m_height->setValue(orig.height());
    m_percent->setValue(100);
    auto sync = [this, orig](int from) {
        if (m_sizing)
            return;
        m_sizing = true;
        double f = from == 0 ? m_width->value() / double(orig.width())
                 : from == 1 ? m_height->value() / double(orig.height()) : m_percent->value() / 100.0;
        if (from != 0) m_width->setValue(std::max(1, int(std::lround(orig.width() * f))));
        if (from != 1) m_height->setValue(std::max(1, int(std::lround(orig.height() * f))));
        if (from != 2) m_percent->setValue(std::max(1, int(std::lround(f * 100))));
        m_sizing = false;
        schedule();
    };
    connect(m_width, &QSpinBox::editingFinished, this, [sync] { sync(0); });
    connect(m_height, &QSpinBox::editingFinished, this, [sync] { sync(1); });
    connect(m_percent, &QSpinBox::editingFinished, this, [sync] { sync(2); });

    m_loops = new QComboBox(this);
    m_loops->addItems({"Once", "Forever", "3 Times"});
    m_loops->setCurrentIndex(loops == 1 ? 0 : loops == 3 ? 2 : 1);

    m_zoom = new QComboBox(this);
    m_zoom->addItems({"Fit", "50%", "100%", "200%"});
    m_zoom->setCurrentIndex(0);

    auto* side = new QVBoxLayout;
    auto* fmtBox = new QGroupBox("Settings", this);
    auto* fl = new QVBoxLayout(fmtBox);
    auto* top = new QFormLayout;
    top->addRow("Format:", m_format);
    fl->addLayout(top);
    fl->addWidget(m_indexedBox);
    fl->addWidget(m_jpegBox);
    fl->addWidget(m_transparency);
    side->addWidget(fmtBox);
    auto* sizeBox = new QGroupBox("Image Size", this);
    auto* sl = new QFormLayout(sizeBox);
    sl->addRow("W:", m_width);
    sl->addRow("H:", m_height);
    sl->addRow("Percent:", m_percent);
    side->addWidget(sizeBox);
    auto* animBox = new QGroupBox("Animation", this);
    auto* al = new QFormLayout(animBox);
    al->addRow("Looping:", m_loops);
    al->addRow(new QLabel(QString("%1 frames").arg(frames.size()), this));
    animBox->setVisible(frames.size() > 1);
    side->addWidget(animBox);
    m_info = new QLabel(this);
    m_info->setWordWrap(true);
    side->addWidget(m_info);
    side->addStretch();
    auto* zrow = new QFormLayout;
    zrow->addRow("Zoom:", m_zoom);
    side->addLayout(zrow);

    auto* body = new QHBoxLayout;
    body->addLayout(views, 1);
    body->addLayout(side);

    auto* buttons = new QDialogButtonBox(this);
    QPushButton* save = buttons->addButton("Save…", QDialogButtonBox::AcceptRole);
    buttons->addButton(QDialogButtonBox::Cancel);
    auto* lay = new QVBoxLayout(this);
    lay->addLayout(body, 1);
    lay->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(save, &QPushButton::clicked, this, [this] {
        QSettings st;
        const QString dir = st.value("sfw/dir", QFileInfo(m_base).path()).toString();
        QString path = QFileDialog::getSaveFileName(this, "Save Optimized As",
                                                    dir + "/" + QFileInfo(m_base).completeBaseName() + "." + extension(),
                                                    QString("%1 (*.%2)").arg(m_format->currentText(), extension()));
        if (path.isEmpty())
            return;
        if (QFileInfo(path).suffix().isEmpty())
            path += "." + extension();
        const QByteArray data = encode();
        QFile f(path);
        if (data.isEmpty() || !f.open(QIODevice::WriteOnly) || f.write(data) != data.size()) {
            QMessageBox::warning(this, "Save for Web", "Couldn't save the file. " + f.errorString());
            return;
        }
        f.close();
        if (!m_photoInfo.empty())
            PhotoInfo::embed(path, m_photoInfo, QSize(m_width->value(), m_height->value()));
        st.setValue("sfw/dir", QFileInfo(path).path());
        st.setValue("sfw/format", m_format->currentIndex());
        st.setValue("sfw/palette", m_palette->currentIndex());
        st.setValue("sfw/colors", m_colors->value());
        st.setValue("sfw/dither", m_dither->isChecked());
        st.setValue("sfw/quality", m_quality->value());
        st.setValue("sfw/progressive", m_progressive->isChecked());
        accept();
    });

    m_timer = new QTimer(this);
    m_timer->setSingleShot(true);
    m_timer->setInterval(200);
    connect(m_timer, &QTimer::timeout, this, &SaveForWebDialog::update);
    for (QComboBox* c : {m_format, m_palette, m_loops, m_zoom})
        connect(c, &QComboBox::currentIndexChanged, this, &SaveForWebDialog::schedule);
    for (QCheckBox* c : {m_dither, m_transparency, m_progressive})
        connect(c, &QCheckBox::toggled, this, &SaveForWebDialog::schedule);
    connect(m_colors, qOverload<int>(&QSpinBox::valueChanged), this, &SaveForWebDialog::schedule);
    connect(m_quality, &QSlider::valueChanged, this, &SaveForWebDialog::schedule);
}

void SaveForWebDialog::showEvent(QShowEvent* e)
{
    QDialog::showEvent(e);
    schedule();
}

void SaveForWebDialog::resizeEvent(QResizeEvent* e)
{
    QDialog::resizeEvent(e);
    if (m_zoom && m_zoom->currentIndex() == 0)
        schedule();
}

QString SaveForWebDialog::extension() const
{
    switch (m_format->currentIndex()) {
    case GIF: return "gif";
    case JPEG: return "jpg";
    default: return "png";
    }
}

void SaveForWebDialog::schedule()
{
    const int f = m_format->currentIndex();
    m_indexedBox->setVisible(f == GIF || f == PNG8);
    m_jpegBox->setVisible(f == JPEG);
    m_transparency->setVisible(f != JPEG);
    m_timer->start();
}

std::vector<QImage> SaveForWebDialog::scaledFrames() const
{
    std::vector<QImage> out;
    const QSize size(m_width->value(), m_height->value());
    const bool all = m_format->currentIndex() == GIF;
    for (size_t i = 0; i < m_frames.size() && (all || i == 0); ++i)
        out.push_back(m_frames[i].size() == size ? m_frames[i]
                                                 : m_frames[i].scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
    return out;
}

QByteArray SaveForWebDialog::encode() const
{
    const std::vector<QImage> frames = scaledFrames();
    if (frames.empty())
        return {};
    const int f = m_format->currentIndex();
    Gif::Options o;
    o.colors = m_colors->value();
    o.palette = m_palette->currentIndex();
    o.dither = m_dither->isChecked();
    o.transparency = m_transparency->isChecked();
    o.loops = m_loops->currentIndex() == 0 ? 1 : m_loops->currentIndex() == 2 ? 3 : 0;
    if (f == GIF)
        return Gif::encode(frames, m_delays, o);
    QByteArray data;
    QBuffer buf(&data);
    buf.open(QIODevice::WriteOnly);
    QImageWriter w(&buf, f == JPEG ? "jpeg" : "png");
    QImage img = frames[0].convertToFormat(QImage::Format_ARGB32);
    if (f == JPEG || !o.transparency) {
        QImage flat(img.size(), QImage::Format_RGB32);
        flat.fill(Qt::white);
        QPainter p(&flat);
        p.drawImage(0, 0, img);
        p.end();
        img = flat;
    }
    if (f == JPEG) {
        w.setQuality(m_quality->value());
        w.setProgressiveScanWrite(m_progressive->isChecked());
        w.setOptimizedWrite(true);
    } else if (f == PNG8) {
        // Palette PNG: the same colour reduction as GIF, transparency kept in the table.
        const QImage reduced = Gif::preview(img, o);
        QList<QRgb> table;
        QHash<QRgb, int> index;
        QImage idx(reduced.size(), QImage::Format_Indexed8);
        for (int y = 0; y < reduced.height(); ++y) {
            const QRgb* l = reinterpret_cast<const QRgb*>(reduced.constScanLine(y));
            uchar* d = idx.scanLine(y);
            for (int x = 0; x < reduced.width(); ++x) {
                const QRgb c = qAlpha(l[x]) < 128 ? 0 : l[x];
                auto it = index.find(c);
                if (it == index.end()) {
                    if (table.size() >= 256) {
                        d[x] = 0;
                        continue;
                    }
                    it = index.insert(c, int(table.size()));
                    table.append(c);
                }
                d[x] = uchar(it.value());
            }
        }
        idx.setColorTable(table);
        img = idx;
        w.setCompression(9);
    } else {
        w.setCompression(9);
    }
    w.write(img);
    return data;
}

void SaveForWebDialog::update()
{
    schedule();
    m_timer->stop();
    if (m_frames.empty())
        return;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const QByteArray data = encode();
    QImage opt;
    opt.loadFromData(data);
    QApplication::restoreOverrideCursor();
    const QImage orig = m_frames[0];
    const int z = m_zoom->currentIndex();
    auto shown = [&](const QImage& img) {
        QImage c = checker(img.convertToFormat(QImage::Format_ARGB32_Premultiplied));
        if (z == 0) {
            const QSize box = (m_original->parentWidget()->size() - QSize(20, 20)).expandedTo(QSize(32, 32));
            if (c.width() > box.width() || c.height() > box.height())
                c = c.scaled(box, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        } else {
            const double f = z == 1 ? 0.5 : z == 2 ? 1.0 : 2.0;
            c = c.scaled(c.size() * f, Qt::KeepAspectRatio, f < 1 ? Qt::SmoothTransformation : Qt::FastTransformation);
        }
        return QPixmap::fromImage(c);
    };
    m_original->setPixmap(shown(orig.scaled(QSize(m_width->value(), m_height->value()))));
    m_optimized->setPixmap(shown(opt.isNull() ? orig : opt));
    const double seconds = data.size() * 8.0 / 2'000'000.0;
    m_info->setText(QString("<b>%1</b> · %2<br>%3 × %4 px%5<br>about %6 s on a 2 Mbps connection")
                        .arg(m_format->currentText(), sizeText(data.size()))
                        .arg(m_width->value())
                        .arg(m_height->value())
                        .arg(m_format->currentIndex() == GIF && m_frames.size() > 1 ? QString(" · %1 frames").arg(m_frames.size()) : QString())
                        .arg(QString::number(std::max(0.1, seconds), 'f', 1)));
}
