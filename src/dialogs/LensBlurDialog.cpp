#include "dialogs/LensBlurDialog.h"

#include "FilterUtil.h"
#include "LensBlur.h"
#include "dialogs/MaskCanvas.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QElapsedTimer>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QSlider>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>
#include <QtConcurrent>

#include <algorithm>
#include <cmath>

LensBlurDialog::LensBlurDialog(const QImage& src, QPoint offset, QSize docSize, const QJsonObject& params, const DepthFor& depth, QWidget* parent)
    : QDialog(parent), m_offset(offset), m_docSize(docSize), m_params(params), m_depthFor(depth)
{
    setWindowTitle("Lens Blur");
    setWindowFlag(Qt::WindowMaximizeButtonHint, true);
    resize(1180, 760);
    m_scale = std::min(1.0, 1100.0 / std::max({1, src.width(), src.height()}));
    m_small = (m_scale < 1 ? src.scaled(src.size() * m_scale, Qt::KeepAspectRatio, Qt::SmoothTransformation) : src)
                  .convertToFormat(QImage::Format_ARGB32_Premultiplied);
    m_scale = double(m_small.width()) / std::max(1, src.width());
    // The last picture's depth map is of no use here.
    m_params.remove("depthPng");
    m_params["engine"] = 2;
    m_params["source"] = "none";

    m_timer = new QTimer(this);
    m_timer->setSingleShot(true);
    m_timer->setInterval(60);
    connect(m_timer, &QTimer::timeout, this, &LensBlurDialog::render);
    connect(&m_watch, &QFutureWatcher<QImage>::finished, this, [this] {
        showPicture(m_watch.result());
        if (m_dirty)
            render();
    });

    m_canvas = new MaskCanvas(this);
    m_canvas->setView(MaskCanvas::Picture);
    m_canvas->setPicture(m_small);
    connect(m_canvas, &MaskCanvas::pressed, this, [this](QPointF at, Qt::KeyboardModifiers) { setFocusAt(at); });

    auto* side = new QWidget(this);
    side->setFixedWidth(310);
    auto* l = new QVBoxLayout(side);
    l->setContentsMargins(8, 4, 4, 4);
    l->addWidget(new QLabel("<b>Depth map</b>", side));
    m_source = new QComboBox(side);
    m_source->addItem("None (blur everything)", "none");
    m_source->addItem("AI Depth", "ai");
    m_source->addItem("Subject in Front (AI)", "subject");
    m_source->addItem("Picture Brightness", "brightness");
    m_source->addItem("Layer Mask", "mask");
    m_source->addItem("Selection", "selection");
    l->addWidget(m_source);
    connect(m_source, qOverload<int>(&QComboBox::activated), this, [this](int) { setSource(m_source->currentData().toString()); });
    m_note = new QLabel(side);
    m_note->setWordWrap(true);
    m_note->setStyleSheet("color: #9a9a9a;");
    l->addWidget(m_note);
    m_depthBox = new QWidget(side);
    auto* dl = new QVBoxLayout(m_depthBox);
    dl->setContentsMargins(0, 0, 0, 0);
    slider(dl, "focus", "Focus Distance", 0, 100, 100);
    slider(dl, "range", "Sharp Zone", 0, 100, 10);
    auto* inv = new QCheckBox("Invert (bright is far away)", m_depthBox);
    inv->setChecked(m_params.value("invert").toBool());
    dl->addWidget(inv);
    connect(inv, &QCheckBox::toggled, this, [this](bool on) {
        m_params["invert"] = on;
        changed();
    });
    auto* vr = new QHBoxLayout;
    vr->addWidget(new QLabel("Show", m_depthBox));
    m_view = new QComboBox(m_depthBox);
    m_view->addItems({"Result", "Depth map"});
    vr->addWidget(m_view, 1);
    dl->addLayout(vr);
    connect(m_view, qOverload<int>(&QComboBox::currentIndexChanged), this, [this] { changed(); });
    l->addWidget(m_depthBox);
    l->addSpacing(8);
    l->addWidget(new QLabel("<b>Lens</b>", side));
    slider(l, "radius", "Blur Radius", 1, 200, 15, " px");
    auto* shape = new QComboBox(side);
    shape->addItem("Round", 0);
    for (int n : {3, 4, 5, 6, 7, 8})
        shape->addItem(QString("%1 blades").arg(n), n);
    shape->setCurrentIndex(std::max(0, shape->findData(m_params.value("blades").toInt())));
    auto* sr = new QHBoxLayout;
    sr->addWidget(new QLabel("Iris Shape", side));
    sr->addWidget(shape, 1);
    l->addLayout(sr);
    connect(shape, qOverload<int>(&QComboBox::currentIndexChanged), this, [this, shape] {
        m_params["blades"] = shape->currentData().toInt();
        changed();
    });
    slider(l, "curve", "Blade Curvature", 0, 100, 0);
    slider(l, "angle", "Rotation", 0, 120, 0, "°");
    l->addSpacing(8);
    l->addWidget(new QLabel("<b>Glowing highlights</b>", side));
    slider(l, "brightness", "Brightness", 0, 100, 0);
    slider(l, "threshold", "From brightness", 0, 255, 235);
    slider(l, "noise", "Grain", 0, 100, 0);
    l->addStretch();
    auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, side);
    l->addWidget(bb);
    connect(bb, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto* lay = new QHBoxLayout(this);
    lay->addWidget(m_canvas, 1);
    lay->addWidget(side);
    setSource("none");
}

LensBlurDialog::~LensBlurDialog()
{
    m_watch.disconnect(this);
    m_watch.waitForFinished();
}

void LensBlurDialog::slider(QVBoxLayout* l, const QString& key, const QString& label, int min, int max, int def, const QString& suffix)
{
    auto* row = new QHBoxLayout;
    auto* name = new QLabel(label, this);
    name->setFixedWidth(108);
    auto* s = new QSlider(Qt::Horizontal, this);
    s->setRange(min, max);
    auto* box = new QSpinBox(this);
    box->setRange(min, max);
    box->setSuffix(suffix);
    box->setButtonSymbols(QAbstractSpinBox::NoButtons);
    box->setFixedWidth(56);
    const int v = std::clamp(m_params.contains(key) ? m_params.value(key).toInt() : def, min, max);
    s->setValue(v);
    box->setValue(v);
    m_params[key] = v;
    row->addWidget(name);
    row->addWidget(s, 1);
    row->addWidget(box);
    l->addLayout(row);
    connect(s, &QSlider::valueChanged, box, &QSpinBox::setValue);
    connect(box, qOverload<int>(&QSpinBox::valueChanged), s, &QSlider::setValue);
    connect(s, &QSlider::valueChanged, this, [this, key](int value) {
        m_params[key] = value;
        changed();
    });
    if (key == "focus")
        m_setFocus = [s](int value) { s->setValue(value); };
}

QJsonObject LensBlurDialog::params() const { return m_params; }

bool LensBlurDialog::setSource(const QString& source)
{
    if (source != "none") {
        QString why;
        const QImage d = m_depthFor(source, this, &why);
        if (d.isNull()) {
            m_source->setCurrentIndex(m_source->findData(m_params.value("source").toString()));
            if (!why.isEmpty() && why != "Cancelled.")
                QMessageBox::information(this, "Lens Blur", why);
            return false;
        }
        m_depth = std::max(d.width(), d.height()) > 1600 ? d.scaled(1600, 1600, Qt::KeepAspectRatio, Qt::SmoothTransformation) : d;
        m_depth = m_depth.convertToFormat(QImage::Format_Grayscale8);
        m_params["depthPng"] = LensBlur::encodeDepth(m_depth);
    } else {
        m_depth = QImage();
        m_params.remove("depthPng");
    }
    m_params["source"] = source;
    m_source->setCurrentIndex(m_source->findData(source));
    m_depthBox->setEnabled(source != "none");
    m_note->setText(source == "none" ? "With a depth map, one distance stays sharp and the rest goes out of focus."
                                     : "Click in the picture on what should be sharp.");
    changed();
    return true;
}

void LensBlurDialog::setFocusAt(QPointF at)
{
    if (m_depth.isNull() || !m_small.rect().contains(at.toPoint()))
        return;
    const double x = (at.x() / m_scale + m_offset.x()) / std::max(1, m_docSize.width()) * m_depth.width();
    const double y = (at.y() / m_scale + m_offset.y()) / std::max(1, m_docSize.height()) * m_depth.height();
    double sum = 0;
    int n = 0;
    for (int dy = -2; dy <= 2; ++dy)
        for (int dx = -2; dx <= 2; ++dx) {
            sum += m_depth.constScanLine(std::clamp(int(y) + dy, 0, m_depth.height() - 1))[std::clamp(int(x) + dx, 0, m_depth.width() - 1)];
            ++n;
        }
    const double d = sum / n / 255;
    m_setFocus(int(std::lround(100 * (m_params.value("invert").toBool() ? 1 - d : d))));
}

void LensBlurDialog::changed() { m_timer->start(); }

void LensBlurDialog::showPicture(const QImage& img)
{
    if (!img.isNull())
        m_canvas->setPicture(img);
}

void LensBlurDialog::render()
{
    if (m_watch.isRunning()) {
        m_dirty = true;
        return;
    }
    m_dirty = false;
    if (m_view->currentIndex() == 1 && !m_depth.isNull()) {
        const QRectF part((m_offset.x()) * double(m_depth.width()) / m_docSize.width(), m_offset.y() * double(m_depth.height()) / m_docSize.height(),
                          m_small.width() / m_scale * m_depth.width() / m_docSize.width(), m_small.height() / m_scale * m_depth.height() / m_docSize.height());
        showPicture(m_depth.copy(part.toAlignedRect()).scaled(m_small.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_ARGB32_Premultiplied));
        return;
    }
    const QImage src = m_small;
    const QJsonObject p = m_params;
    const QPoint off = m_offset;
    const QSize doc = m_docSize;
    const double scale = m_scale;
    m_watch.setFuture(QtConcurrent::run([src, p, off, doc, scale] {
        Filters::util::FImg f = Filters::util::toF(src);
        LensBlur::run(f, p, off, doc, scale);
        QImage out = src;
        Filters::util::fromF(f, out);
        return out;
    }));
}

void LensBlurDialog::waitForTest()
{
    QElapsedTimer t;
    t.start();
    do
        QApplication::processEvents(QEventLoop::AllEvents, 20);
    while (t.elapsed() < 20000 && (m_timer->isActive() || m_watch.isRunning() || m_dirty));
    QApplication::processEvents();
}
