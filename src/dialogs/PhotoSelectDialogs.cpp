#include "dialogs/PhotoSelectDialogs.h"

#include "ContentAware.h"
#include "Document.h"
#include "Matting.h"
#include "SelectOps.h"
#include "WireRemoval.h"
#include "ai/AiCatalog.h"
#include "ai/AiClient.h"
#include "dialogs/MaskCanvas.h"
#include "dialogs/SelectDialogs.h"
#include "tools/MaskBrushTools.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtConcurrent>

#include <algorithm>
#include <array>
#include <cmath>

namespace {

// Fit / 100% / zoom level, and room for a status text on the right.
QHBoxLayout* zoomBar(MaskCanvas* c, QLabel* status, QWidget* parent)
{
    auto* row = new QHBoxLayout;
    auto* fit = new QToolButton(parent);
    fit->setText("Fit");
    QObject::connect(fit, &QToolButton::clicked, c, &MaskCanvas::fit);
    auto* full = new QToolButton(parent);
    full->setText("100%");
    QObject::connect(full, &QToolButton::clicked, c, [c] { c->setZoom(1); });
    auto* label = new QLabel(parent);
    QObject::connect(c, &MaskCanvas::zoomChanged, label, [label](double z) { label->setText(QString("%1%").arg(z * 100, 0, 'f', z < 0.1 ? 1 : 0)); });
    row->addWidget(fit);
    row->addWidget(full);
    row->addWidget(label);
    row->addStretch();
    if (status) {
        status->setStyleSheet("color: #9a9a9a;");
        row->addWidget(status);
    }
    return row;
}

QLabel* heading(const QString& t, QWidget* parent) { return new QLabel("<b>" + t + "</b>", parent); }

QLabel* hint(const QString& t, QWidget* parent)
{
    auto* l = new QLabel(t, parent);
    l->setWordWrap(true);
    l->setStyleSheet("color: #9a9a9a;");
    return l;
}

QDialogButtonBox* okCancel(QDialog* d, const QString& okText = QString())
{
    auto* b = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, d);
    if (!okText.isEmpty())
        b->button(QDialogButtonBox::Ok)->setText(okText);
    QObject::connect(b, &QDialogButtonBox::accepted, d, &QDialog::accept);
    QObject::connect(b, &QDialogButtonBox::rejected, d, &QDialog::reject);
    return b;
}

// Picture on the left, a fixed-width column on the right.
QVBoxLayout* twoColumns(QDialog* d, QLayout* left, QDialogButtonBox* buttons, int width = 320)
{
    auto* side = new QVBoxLayout;
    auto* outer = new QVBoxLayout;
    outer->addLayout(side, 1);
    outer->addWidget(buttons);
    auto* w = new QWidget(d);
    w->setLayout(outer);
    w->setFixedWidth(width);
    auto* lay = new QHBoxLayout(d);
    lay->addLayout(left, 1);
    lay->addWidget(w);
    return side;
}

void line(QPointF& last, QPointF at, double step, const std::function<void(QPointF)>& dab)
{
    const double len = std::hypot(at.x() - last.x(), at.y() - last.y());
    if (len < step)
        return;
    const QPointF from = last;
    for (double t = step; t <= len; t += step)
        dab(from + (at - from) * (t / len));
    last = at;
}

QRect maskBounds(const QImage& m)
{
    QRect b;
    for (int y = 0; y < m.height(); ++y) {
        const uchar* s = m.constScanLine(y);
        int l = 0, r = m.width() - 1;
        while (l <= r && !s[l])
            ++l;
        if (l > r)
            continue;
        while (!s[r])
            --r;
        b |= QRect(QPoint(l, y), QPoint(r, y));
    }
    return b;
}

} // namespace

// ================================================================== Focus Area

// Smooth parts of a sharp thing (a suit, white fur) have no detail of their own: when a good share of a
// person, animal or object is sharp, take all of it.
static void wholeThings(QImage& mask, const AiEdit::Scene& scene, const QImage& picture, double range, double noise)
{
    const QImage sharp = Matting::focusMap(picture, noise).scaled(scene.map.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_Grayscale8);
    const int w = sharp.width(), h = sharp.height(), r = std::max(2, std::max(w, h) / 60);
    QList<int> ids;
    for (const AiEdit::Thing& t : scene.things) {
        if (!t.thing)
            continue;
        // Its sharpest parts count, away from its outline (where something else may be the sharp one):
        // smooth skin or a white coat has no detail to be seen, but the eyes do.
        std::array<int, 256> hist{};
        int n = 0;
        for (int in : {r, 0}) { // tiny things have no inside: all of them counts
            for (int y = in; y < h - in; ++y) {
                const uchar *m = scene.map.constScanLine(y), *up = scene.map.constScanLine(y - in), *down = scene.map.constScanLine(y + in);
                const uchar* s = sharp.constScanLine(y);
                for (int x = in; x < w - in; ++x)
                    if (m[x] == t.id && m[x - in] == t.id && m[x + in] == t.id && up[x] == t.id && down[x] == t.id) {
                        ++hist[s[x]];
                        ++n;
                    }
            }
            if (n > 0)
                break;
        }
        int level = 255;
        for (int above = 0; level > 0 && above < n * 0.02; --level)
            above += hist[size_t(level)];
        if (n > 0 && level > (1 - range) * 255 * 0.8)
            ids << t.id;
    }
    if (ids.isEmpty())
        return;
    const QImage add = scene.mask(ids, picture);
    for (int y = 0; y < mask.height(); ++y) {
        uchar* d = mask.scanLine(y);
        const uchar* a = add.constScanLine(y);
        for (int x = 0; x < mask.width(); ++x)
            d[x] = std::max(d[x], a[x]);
    }
}

FocusAreaDialog::FocusAreaDialog(Document* doc, const AiEdit::Scene& scene, QWidget* parent) : QDialog(parent), m_scene(scene)
{
    setWindowTitle("Focus Area");
    setWindowFlag(Qt::WindowMaximizeButtonHint, true);
    resize(1080, 720);
    m_picture = doc->composite8().convertToFormat(QImage::Format_ARGB32_Premultiplied);
    m_touch = QImage(doc->size(), QImage::Format_Grayscale8);
    m_touch.fill(128);
    const int side = std::max(doc->width(), doc->height());

    m_canvas = new MaskCanvas(this);
    m_canvas->setPicture(m_picture);
    m_status = new QLabel(this);
    auto* left = new QVBoxLayout;
    left->addWidget(m_canvas, 1);
    left->addLayout(zoomBar(m_canvas, m_status, this));

    auto* right = twoColumns(this, left, okCancel(this));
    auto* view = new QComboBox(this);
    view->addItems({"Onion Skin", "Marching Ants", "Overlay", "On Black", "On White", "Black & White"});
    connect(view, &QComboBox::currentIndexChanged, this, [this](int i) { m_canvas->setView(MaskCanvas::View(i)); });
    right->addWidget(heading("View Mode", this));
    right->addWidget(view);
    right->addSpacing(8);
    right->addWidget(heading("Focus", this));
    m_range = new SliderRow("In-Focus Range:", 1, 100, 50, "%", this);
    m_range->setToolTip("Higher values also take in parts that are a little blurred");
    m_auto = new QCheckBox("Auto", this);
    m_auto->setChecked(true);
    m_noise = new SliderRow("Image Noise:", 0, 100, 20, "%", this);
    m_noise->setToolTip("Raise it when grain in blurred areas gets selected");
    right->addWidget(m_range);
    right->addWidget(m_auto);
    right->addWidget(m_noise);
    right->addSpacing(8);
    right->addWidget(heading("Fix by Hand", this));
    m_mode = new QComboBox(this);
    m_mode->addItems({"Add Area", "Take Away Area"});
    m_mode->setToolTip("Paint on the picture. Hold Alt for the other one.");
    m_size = new SliderRow("Brush Size:", 4, 800, std::clamp(side / 24, 12, 400), " px", this);
    right->addWidget(m_mode);
    right->addWidget(m_size);
    right->addSpacing(8);
    right->addWidget(heading("Output Settings", this));
    m_soften = new QCheckBox("Soften Edge", this);
    m_soften->setChecked(true);
    right->addWidget(m_soften);
    m_output = new QComboBox(this);
    m_output->addItems(Cutout::outputNames());
    right->addWidget(m_output);
    auto* refine = new QPushButton("Select and Mask…", this);
    refine->setToolTip("Go on in Select and Mask, for hair and other soft edges");
    right->addWidget(refine);
    right->addStretch();
    connect(refine, &QPushButton::clicked, this, [this] {
        m_refine = true;
        accept();
    });

    m_timer = new QTimer(this);
    m_timer->setSingleShot(true);
    m_timer->setInterval(80);
    connect(m_timer, &QTimer::timeout, this, &FocusAreaDialog::compute);
    m_live = new QTimer(this);
    m_live->setSingleShot(true);
    m_live->setInterval(40);
    connect(m_live, &QTimer::timeout, this, &FocusAreaDialog::combine);
    connect(m_range, &SliderRow::valueChanged, this, [this] {
        m_auto->setChecked(false);
        m_timer->start();
    });
    connect(m_noise, &SliderRow::valueChanged, m_timer, qOverload<>(&QTimer::start));
    connect(m_auto, &QCheckBox::toggled, this, [this](bool on) {
        if (on)
            m_timer->start();
    });
    connect(m_soften, &QCheckBox::toggled, this, [this] { combine(); });
    connect(m_size, &SliderRow::valueChanged, this, [this](int v) { m_canvas->setBrush(v); });
    connect(m_mode, &QComboBox::currentIndexChanged, this, [this](int i) { m_canvas->setBrushSign(i ? -1 : 1); });
    connect(&m_watch, &QFutureWatcher<Result>::finished, this, [this] {
        const Result r = m_watch.result();
        m_focus = r.mask;
        if (m_auto->isChecked()) {
            const QSignalBlocker b(m_range);
            m_range->setValue(int(std::lround(r.range * 100)));
        }
        m_status->clear();
        combine();
        if (m_dirty)
            compute();
    });
    auto dab = [this](QPointF at) {
        QImage area(m_touch.size(), QImage::Format_Grayscale8);
        const double r = m_size->value() / 2.0;
        const QRect box = QRectF(at.x() - r, at.y() - r, 2 * r, 2 * r).toAlignedRect() & m_touch.rect();
        for (int y = box.top(); y <= box.bottom(); ++y) {
            uchar* t = m_touch.scanLine(y);
            for (int x = box.left(); x <= box.right(); ++x)
                if ((x + 0.5 - at.x()) * (x + 0.5 - at.x()) + (y + 0.5 - at.y()) * (y + 0.5 - at.y()) <= r * r)
                    t[x] = m_sub ? 0 : 255;
        }
        if (!m_live->isActive())
            m_live->start();
    };
    connect(m_canvas, &MaskCanvas::pressed, this, [this, dab](QPointF at, Qt::KeyboardModifiers mods) {
        m_sub = bool(mods & Qt::AltModifier) != (m_mode->currentIndex() == 1);
        m_last = at;
        dab(at);
    });
    connect(m_canvas, &MaskCanvas::dragged, this, [this, dab](QPointF at) { line(m_last, at, std::max(1.0, m_size->value() * 0.2), dab); });
    connect(m_canvas, &MaskCanvas::released, this, [this] { combine(); });
    m_canvas->setBrush(m_size->value());
    m_canvas->setBrushSign(1);
    view->setCurrentIndex(MaskCanvas::Overlay);
    m_focus = QImage(doc->size(), QImage::Format_Grayscale8);
    m_focus.fill(0);
    m_final = m_focus;
    compute();
}

FocusAreaDialog::~FocusAreaDialog() { m_watch.waitForFinished(); }

Cutout::Output FocusAreaDialog::output() const { return Cutout::Output(m_output->currentIndex()); }

void FocusAreaDialog::compute()
{
    if (m_watch.isRunning()) {
        m_dirty = true;
        return;
    }
    m_dirty = false;
    m_status->setText("Looking for sharp areas…");
    const QImage pic = m_picture;
    const double noise = m_noise->value() / 100.0, set = m_auto->isChecked() ? -1 : m_range->value() / 100.0;
    const AiEdit::Scene scene = m_scene;
    m_watch.setFuture(QtConcurrent::run([pic, noise, set, scene] {
        Result r;
        r.range = set < 0 ? Matting::autoFocusRange(pic, noise) : set;
        r.mask = Matting::focusMask(pic, r.range, noise);
        if (!scene.map.isNull())
            wholeThings(r.mask, scene, pic, r.range, noise);
        return r;
    }));
}

void FocusAreaDialog::combine()
{
    QImage m = m_focus.copy();
    for (int y = 0; y < m.height(); ++y) {
        uchar* o = m.scanLine(y);
        const uchar* t = m_touch.constScanLine(y);
        for (int x = 0; x < m.width(); ++x) {
            if (t[x] != 128)
                o[x] = t[x];
        }
    }
    if (!m_soften->isChecked())
        m = SelectOps::threshold(m);
    m_final = m;
    m_canvas->setMask(m_final);
}

void FocusAreaDialog::waitForTest()
{
    do {
        QApplication::processEvents(QEventLoop::AllEvents, 50);
    } while (m_watch.isRunning() || m_timer->isActive() || m_live->isActive());
    QApplication::processEvents();
}

void FocusAreaDialog::accept()
{
    waitForTest();
    QDialog::accept();
}

// ================================================================== Sky Replacement

SkyDialog::SkyDialog(Document* doc, const QImage& mask, QWidget* parent) : QDialog(parent), m_doc(doc), m_mask(mask.convertToFormat(QImage::Format_Grayscale8))
{
    setWindowTitle("Sky Replacement");
    setWindowFlag(Qt::WindowMaximizeButtonHint, true);
    resize(1160, 800);
    const QImage pic = doc->composite8().convertToFormat(QImage::Format_ARGB32_Premultiplied);
    m_k = std::min(1.0, 1200.0 / std::max(pic.width(), pic.height()));
    m_small = m_k < 1 ? pic.scaled(std::max(1, int(pic.width() * m_k)), std::max(1, int(pic.height() * m_k)), Qt::IgnoreAspectRatio, Qt::SmoothTransformation) : pic;
    m_smallMask = m_mask.scaled(m_small.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_Grayscale8);

    m_canvas = new MaskCanvas(this);
    m_canvas->setPicture(m_small);
    m_canvas->setView(MaskCanvas::Picture);
    auto* left = new QVBoxLayout;
    left->addWidget(m_canvas, 1);
    auto* note = new QLabel(this);
    left->addLayout(zoomBar(m_canvas, note, this));
    note->setText("The preview is smaller than the picture; the result is made at full size.");
    note->setVisible(m_k < 1);

    auto* right = twoColumns(this, left, okCancel(this), 340);
    m_list = new QListWidget(this);
    m_list->setViewMode(QListView::IconMode);
    m_list->setIconSize(QSize(92, 52));
    m_list->setGridSize(QSize(100, 74));
    m_list->setMovement(QListView::Static);
    m_list->setResizeMode(QListView::Adjust);
    m_list->setFixedHeight(236);
    right->addWidget(heading("Sky", this));
    right->addWidget(m_list);
    auto* add = new QPushButton("Add Your Own Sky…", this);
    right->addWidget(add);
    m_tool = new QComboBox(this);
    m_tool->addItems({"Drag: move the sky", "Paint: more sky", "Paint: less sky"});
    m_tool->setToolTip("What dragging on the picture does");
    m_brush = new SliderRow("Brush Size:", 2, 400, 60, " px", this);
    m_brush->setEnabled(false);
    right->addWidget(m_tool);
    right->addWidget(m_brush);
    m_shift = new SliderRow("Shift Edge:", -100, 100, 0, "", this);
    m_fade = new SliderRow("Fade Edge:", 0, 100, 20, "", this);
    right->addWidget(m_shift);
    right->addWidget(m_fade);
    right->addWidget(heading("Sky Adjustments", this));
    m_bright = new SliderRow("Brightness:", -100, 100, 0, "", this);
    m_temp = new SliderRow("Temperature:", -100, 100, 0, "", this);
    m_scale = new SliderRow("Scale:", 10, 400, 100, "%", this);
    m_flip = new QCheckBox("Flip", this);
    for (QWidget* w : {static_cast<QWidget*>(m_bright), static_cast<QWidget*>(m_temp), static_cast<QWidget*>(m_scale), static_cast<QWidget*>(m_flip)})
        right->addWidget(w);
    right->addWidget(heading("Foreground Adjustments", this));
    m_light = new SliderRow("Light:", 0, 100, 50, "", this);
    m_light->setToolTip("How much the ground gets lighter or darker with the new sky");
    m_color = new SliderRow("Color:", 0, 100, 40, "", this);
    m_color->setToolTip("How much of the sky's colour falls on the ground");
    right->addWidget(m_light);
    right->addWidget(m_color);
    auto* form = new QFormLayout;
    m_output = new QComboBox(this);
    m_output->addItems({"New Layers", "One Merged Layer"});
    form->addRow("Output To:", m_output);
    right->addLayout(form);
    m_preview = new QCheckBox("Preview", this);
    m_preview->setChecked(true);
    right->addWidget(m_preview);
    right->addStretch();

    m_timer = new QTimer(this);
    m_timer->setSingleShot(true);
    m_timer->setInterval(30);
    connect(m_timer, &QTimer::timeout, this, &SkyDialog::update);
    auto again = [this] {
        if (!m_timer->isActive())
            m_timer->start();
    };
    for (SliderRow* s : {m_shift, m_fade, m_bright, m_temp, m_scale, m_light, m_color})
        connect(s, &SliderRow::valueChanged, this, again);
    connect(m_flip, &QCheckBox::toggled, this, again);
    connect(m_preview, &QCheckBox::toggled, this, again);
    connect(m_list, &QListWidget::currentItemChanged, this, again);
    connect(m_brush, &SliderRow::valueChanged, this, [this](int v) { m_canvas->setBrush(m_tool->currentIndex() ? v * m_k : 0); });
    connect(m_tool, &QComboBox::currentIndexChanged, this, [this](int i) {
        m_brush->setEnabled(i > 0);
        m_canvas->setBrush(i ? m_brush->value() * m_k : 0);
        m_canvas->setBrushSign(i == 2 ? -1 : 1);
    });
    connect(m_canvas, &MaskCanvas::pressed, this, [this](QPointF at, Qt::KeyboardModifiers mods) {
        m_last = at;
        m_erase = (m_tool->currentIndex() == 2) != bool(mods & Qt::AltModifier);
        if (m_tool->currentIndex() > 0)
            dab(at);
    });
    connect(m_canvas, &MaskCanvas::dragged, this, [this, again](QPointF at) {
        if (m_tool->currentIndex() == 0) {
            m_offset += (at - m_last) / m_small.width();
            m_last = at;
            again();
        } else {
            line(m_last, at, std::max(1.0, m_brush->value() * m_k * 0.2), [this](QPointF p) { dab(p); });
        }
    });
    connect(add, &QPushButton::clicked, this, [this] {
        const QString f = QFileDialog::getOpenFileName(this, "Choose a photo of a sky", QString(), "Pictures (*.jpg *.jpeg *.png *.webp *.tif *.tiff *.bmp)");
        if (f.isEmpty())
            return;
        QString why;
        const QString id = SkyReplace::addUserSky(f, &why);
        if (id.isEmpty())
            QMessageBox::information(this, "Add Sky", why);
        else
            fillSkies(id);
    });
    QSettings st;
    m_fade->setValue(st.value("sky/fade", 20).toInt());
    m_light->setValue(st.value("sky/light", 50).toInt());
    m_color->setValue(st.value("sky/color", 40).toInt());
    m_output->setCurrentIndex(st.value("sky/output", 0).toInt());
    fillSkies(st.value("sky/last", "clouds").toString());
    update();
}

SkyDialog::~SkyDialog() = default;

void SkyDialog::fillSkies(const QString& select)
{
    static QHash<QString, QIcon> icons;
    const QSignalBlocker b(m_list);
    m_list->clear();
    const QList<SkyReplace::Sky> all = SkyReplace::skies();
    for (const SkyReplace::Sky& s : all) {
        if (!icons.contains(s.id)) {
            const QImage img = SkyReplace::skyImage(s.id, 184);
            icons.insert(s.id, img.isNull() ? QIcon() : QIcon(QPixmap::fromImage(img.scaled(92, 52, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation).copy(0, 0, 92, 52))));
        }
        auto* it = new QListWidgetItem(icons.value(s.id), s.name, m_list);
        it->setData(Qt::UserRole, s.id);
        it->setToolTip(s.name);
        if (s.id == select || !m_list->currentItem())
            m_list->setCurrentItem(it);
    }
    m_timer->start();
}

void SkyDialog::setSkyForTest(const QString& id)
{
    fillSkies(id);
    update();
}

SkyReplace::Settings SkyDialog::settings() const
{
    SkyReplace::Settings s;
    if (m_list->currentItem())
        s.sky = m_list->currentItem()->data(Qt::UserRole).toString();
    s.shiftEdge = m_shift->value();
    s.fadeEdge = m_fade->value();
    s.brightness = m_bright->value();
    s.temperature = m_temp->value();
    s.scale = m_scale->value();
    s.flip = m_flip->isChecked();
    s.offset = m_offset;
    s.light = m_light->value();
    s.color = m_color->value();
    s.singleLayer = m_output->currentIndex() == 1;
    return s;
}

void SkyDialog::update()
{
    const SkyReplace::Settings s = settings();
    if (s.sky != m_skyId || m_sky.isNull()) {
        QApplication::setOverrideCursor(Qt::WaitCursor);
        m_sky = SkyReplace::skyImage(s.sky, std::max(m_small.width(), m_small.height() * 16 / 9));
        QApplication::restoreOverrideCursor();
        m_skyId = s.sky;
    }
    m_shown = m_small;
    if (m_preview->isChecked() && !m_sky.isNull()) {
        Document tmp(m_small);
        if (SkyReplace::apply(&tmp, m_smallMask, m_sky, s))
            m_shown = tmp.composite8().convertToFormat(QImage::Format_ARGB32_Premultiplied);
    }
    m_canvas->setPicture(m_shown);
}

void SkyDialog::dab(QPointF at)
{
    // On the preview and on the full-size mask.
    const double d = m_brush->value();
    MaskBrush::dab(m_smallMask, QPoint(), at, d * m_k, 0.6, 1.0, m_erase);
    MaskBrush::dab(m_mask, QPoint(), at / m_k, d, 0.6, 1.0, m_erase);
    if (!m_timer->isActive())
        m_timer->start();
}

void SkyDialog::accept()
{
    QSettings st;
    const SkyReplace::Settings s = settings();
    st.setValue("sky/last", s.sky);
    st.setValue("sky/fade", int(s.fadeEdge));
    st.setValue("sky/light", int(s.light));
    st.setValue("sky/color", int(s.color));
    st.setValue("sky/output", m_output->currentIndex());
    QDialog::accept();
}

// ================================================================== Find Distractions

DistractionsDialog::DistractionsDialog(Document* doc, const AiEdit::Scene& scene, QWidget* parent) : QDialog(parent), m_doc(doc)
{
    setWindowTitle("Find Distractions");
    setWindowFlag(Qt::WindowMaximizeButtonHint, true);
    resize(1120, 740);
    m_picture = doc->composite8().convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const double k = std::min(1.0, 1024.0 / std::max(m_picture.width(), m_picture.height()));
    m_overlaySize = QSize(std::max(1, int(std::lround(m_picture.width() * k))), std::max(1, int(std::lround(m_picture.height() * k))));

    m_canvas = new MaskCanvas(this);
    m_canvas->setPicture(m_picture);
    m_canvas->setView(MaskCanvas::Picture);
    m_canvas->setPainter([this](QPainter& p) {
        if (!m_overlay.isNull())
            p.drawImage(QRectF(m_canvas->toWidget(QPointF(0, 0)), m_canvas->toWidget(QPointF(m_picture.width(), m_picture.height()))), m_overlay);
    });
    m_status = new QLabel(this);
    auto* left = new QVBoxLayout;
    left->addWidget(m_canvas, 1);
    left->addLayout(zoomBar(m_canvas, m_status, this));
    auto* buttons = okCancel(this, "Remove");
    m_ok = buttons->button(QDialogButtonBox::Ok);
    auto* right = twoColumns(this, left, buttons, 300);
    right->addWidget(hint("Ticked things are taken out and filled in. Click something in the picture to tick or untick it.", this));
    m_list = new QListWidget(this);
    m_list->setStyleSheet("QListWidget::indicator { width: 13px; height: 13px; border: 1px solid #8a8a8a; border-radius: 2px; background: #1f1f1f; }"
                          "QListWidget::indicator:checked { background: #eb28aa; border-color: #ff8ad6; }");
    right->addWidget(m_list, 1);
    auto* wires = new QPushButton("Find Wires and Cables", this);
    right->addWidget(wires);
    m_grow = new SliderRow("Extra Margin:", 0, 60, std::clamp(int(std::max(doc->width(), doc->height()) / 160), 3, 40), " px", this);
    m_grow->setToolTip("Takes a little more than the outline, so no rim stays behind");
    right->addWidget(m_grow);
    if (scene.things.isEmpty() && !AiClient::hasTask(AiCatalog::kScene))
        right->addWidget(hint("Finding people and things by itself needs the \"Photo helpers\" part of the offline AI add-on "
                              "(Preferences > Local Models).", this));

    const QStringList vehicles = {"Bicycle", "Car", "Motorcycle", "Bus", "Train", "Truck", "Boat", "Airplane"};
    double largest = 0;
    for (const AiEdit::Thing& t : scene.things)
        if (t.name == "Person")
            largest = std::max(largest, t.area);
    for (const AiEdit::Thing& t : scene.things) {
        if (!t.thing || t.area > 0.6)
            continue;
        Piece p;
        p.name = t.name;
        p.group = t.name == "Person" ? 0 : vehicles.contains(t.name) ? 1 : 2;
        // Small people behind a clear main person (or far away on their own) are most likely unwanted.
        p.on = p.group == 0 && t.area < 0.03 && t.area < largest * 0.4;
        p.small = QImage(scene.map.size(), QImage::Format_Grayscale8);
        for (int y = 0; y < scene.map.height(); ++y) {
            const uchar* s = scene.map.constScanLine(y);
            uchar* o = p.small.scanLine(y);
            for (int x = 0; x < scene.map.width(); ++x)
                o[x] = s[x] == t.id ? 255 : 0;
        }
        if (p.small.size() != m_overlaySize)
            p.small = p.small.scaled(m_overlaySize).convertToFormat(QImage::Format_Grayscale8);
        addPiece(p);
    }
    connect(wires, &QPushButton::clicked, this, [this, wires] {
        findWires();
        wires->setEnabled(false);
    });
    connect(m_list, &QListWidget::itemChanged, this, [this](QListWidgetItem* it) {
        for (Piece& p : m_pieces)
            if (p.item == it)
                p.on = it->checkState() == Qt::Checked;
        redraw();
    });
    connect(m_list, &QListWidget::currentItemChanged, this, [this](QListWidgetItem* it) {
        m_hover = -1;
        for (size_t i = 0; i < m_pieces.size(); ++i)
            if (m_pieces[i].item == it)
                m_hover = int(i);
        redraw();
    });
    connect(m_canvas, &MaskCanvas::pressed, this, [this](QPointF at) { click(at); });
    connect(m_canvas, &MaskCanvas::hovered, this, [this](QPointF at) {
        const int h = pieceAt(at);
        if (h != m_hover) {
            m_hover = h;
            redraw();
        }
    });
    redraw();
}

void DistractionsDialog::addPiece(Piece p)
{
    static const char* icons[] = {"People", "Vehicles", "Things", "Wires", "Added by you"};
    int same = 0;
    for (const Piece& q : m_pieces)
        same += q.name == p.name;
    const QSignalBlocker b(m_list);
    p.item = new QListWidgetItem(QString("%1 %2").arg(p.name).arg(same + 1), m_list);
    p.item->setToolTip(icons[std::clamp(p.group, 0, 4)]);
    p.item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
    p.item->setCheckState(p.on ? Qt::Checked : Qt::Unchecked);
    m_pieces.push_back(std::move(p));
}

void DistractionsDialog::findWires()
{
    QApplication::setOverrideCursor(Qt::WaitCursor);
    WireRemoval::Options o;
    o.minLength = std::max(60, std::max(m_picture.width(), m_picture.height()) / 12);
    o.thickness = std::clamp(std::max(m_picture.width(), m_picture.height()) / 700, 2, 12);
    const std::vector<float> f = WireRemoval::find(m_picture, o);
    QApplication::restoreOverrideCursor();
    Piece p;
    p.name = "Wires";
    p.group = 3;
    p.on = true;
    p.full = QImage(m_picture.size(), QImage::Format_Grayscale8);
    size_t n = 0, i = 0;
    for (int y = 0; y < p.full.height(); ++y) {
        uchar* d = p.full.scanLine(y);
        for (int x = 0; x < p.full.width(); ++x, ++i) {
            d[x] = i < f.size() && f[i] > 0.5f ? 255 : 0;
            n += d[x] != 0;
        }
    }
    if (n < 40) {
        m_status->setText("No wires were found.");
        return;
    }
    p.small = SelectOps::expand(p.full, 1).scaled(m_overlaySize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_Grayscale8);
    addPiece(p);
    redraw();
}

int DistractionsDialog::pieceAt(QPointF at) const
{
    const int x = int(at.x() * m_overlaySize.width() / m_picture.width()), y = int(at.y() * m_overlaySize.height() / m_picture.height());
    if (x < 0 || y < 0 || x >= m_overlaySize.width() || y >= m_overlaySize.height())
        return -1;
    for (int i = int(m_pieces.size()) - 1; i >= 0; --i)
        if (m_pieces[size_t(i)].small.constScanLine(y)[x] > 60)
            return i;
    return -1;
}

void DistractionsDialog::click(QPointF at)
{
    const int i = pieceAt(at);
    if (i >= 0) {
        Piece& p = m_pieces[size_t(i)];
        p.item->setCheckState(p.on ? Qt::Unchecked : Qt::Checked); // itemChanged does the rest
        return;
    }
    if (at.x() < 0 || at.y() < 0 || at.x() >= m_picture.width() || at.y() >= m_picture.height())
        return;
    if (!AiClient::hasTask(AiCatalog::kObject)) {
        m_status->setText("Nothing was found there.");
        return;
    }
    // Something that isn't in the list yet: find its outline.
    QString why;
    const QImage m = AiEdit::objectMask(m_doc, QRect(), {at}, {1}, this, &why);
    if (m.isNull())
        return;
    const QRect b = maskBounds(m);
    if (b.isEmpty() || qint64(b.width()) * b.height() > qint64(m.width()) * m.height() * 7 / 10) {
        m_status->setText("Nothing was found there.");
        return;
    }
    Piece p;
    p.name = "Object";
    p.group = 4;
    p.on = true;
    p.full = m;
    p.small = m.scaled(m_overlaySize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_Grayscale8);
    addPiece(p);
    redraw();
}

void DistractionsDialog::redraw()
{
    m_overlay = QImage(m_overlaySize, QImage::Format_ARGB32_Premultiplied);
    m_overlay.fill(Qt::transparent);
    int on = 0;
    for (size_t i = 0; i < m_pieces.size(); ++i) {
        const Piece& p = m_pieces[i];
        on += p.on;
        const bool hot = int(i) == m_hover;
        const int a = p.on ? (hot ? 170 : 130) : (hot ? 130 : 75);
        const QRgb c = p.on ? qRgba(235 * a / 255, 40 * a / 255, 170 * a / 255, a) : qRgba(40 * a / 255, 140 * a / 255, 235 * a / 255, a);
        for (int y = 0; y < m_overlay.height(); ++y) {
            const uchar* s = p.small.constScanLine(y);
            QRgb* o = reinterpret_cast<QRgb*>(m_overlay.scanLine(y));
            for (int x = 0; x < m_overlay.width(); ++x)
                if (s[x] > 60)
                    o[x] = c;
        }
    }
    m_ok->setEnabled(on > 0);
    m_status->setText(m_pieces.empty() ? "Nothing found yet: click something in the picture." : QString("%1 of %2 ticked").arg(on).arg(m_pieces.size()));
    m_canvas->update();
}

QList<QImage> DistractionsDialog::holes() const
{
    QList<QImage> out;
    for (const Piece& p : m_pieces) {
        if (!p.on)
            continue;
        const QImage full = p.full.isNull() ? p.small.scaled(m_picture.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_Grayscale8) : p.full;
        const int grow = p.group == 3 ? std::max(2, m_grow->value() / 3) : m_grow->value();
        out << SelectOps::expand(SelectOps::threshold(full, 90), grow);
    }
    return out;
}

// ================================================================== Content-Aware Fill

ContentFillDialog::ContentFillDialog(const QImage& layer, const QImage& everything, const QImage& hole, QWidget* parent)
    : QDialog(parent), m_layer(layer), m_all(everything), m_hole(hole.convertToFormat(QImage::Format_Grayscale8))
{
    setWindowTitle("Content-Aware Fill");
    setWindowFlag(Qt::WindowMaximizeButtonHint, true);
    resize(1280, 720);
    // The hole's outline, drawn over the picture.
    {
        const QRect all = m_hole.rect();
        const int t = std::max(1, std::max(all.width(), all.height()) / 700);
        m_outline = QImage(m_hole.size(), QImage::Format_ARGB32_Premultiplied);
        m_outline.fill(Qt::transparent);
        const QImage out = SelectOps::expand(SelectOps::threshold(m_hole, 1), t);
        for (int y = 0; y < all.height(); ++y) {
            const uchar* a = out.constScanLine(y);
            const uchar* h = m_hole.constScanLine(y);
            QRgb* o = reinterpret_cast<QRgb*>(m_outline.scanLine(y));
            for (int x = 0; x < all.width(); ++x)
                o[x] = a[x] && !h[x] ? qRgba(255, 255, 255, 255) : h[x] ? qRgba(0, 0, 0, 60) : 0;
        }
    }
    m_canvas = new MaskCanvas(this);
    m_canvas->setPicture(m_layer);
    m_canvas->setView(MaskCanvas::Overlay);
    m_canvas->setOverlayColor(QColor(40, 200, 90), true);
    m_canvas->setStrength(0.35);
    m_canvas->setPainter([this](QPainter& p) {
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawImage(QRectF(m_canvas->toWidget(QPointF(0, 0)), m_canvas->toWidget(QPointF(m_hole.width(), m_hole.height()))), m_outline);
    });
    m_after = new MaskCanvas(this);
    m_after->setPicture(m_layer);
    m_after->setView(MaskCanvas::Picture);
    m_after->setPanMode(true);
    m_status = new QLabel(this);
    auto* l1 = new QVBoxLayout;
    l1->addWidget(new QLabel("Green: where the fill is copied from", this));
    l1->addWidget(m_canvas, 1);
    l1->addLayout(zoomBar(m_canvas, nullptr, this));
    auto* l2 = new QVBoxLayout;
    l2->addWidget(new QLabel("Result", this));
    l2->addWidget(m_after, 1);
    l2->addLayout(zoomBar(m_after, m_status, this));
    auto* left = new QHBoxLayout;
    left->addLayout(l1, 1);
    left->addLayout(l2, 1);
    auto* right = twoColumns(this, left, okCancel(this), 290);
    right->addWidget(heading("Sampling Area", this));
    m_sampling = new QComboBox(this);
    m_sampling->addItems({"Auto (around the selection)", "Rectangular", "Whole Image", "Custom (painted)"});
    m_brushMode = new QComboBox(this);
    m_brushMode->addItems({"Brush: Don't Copy from Here", "Brush: Copy from Here"});
    m_brushMode->setToolTip("Paint on the left picture. Hold Alt for the other one.");
    m_brush = new SliderRow("Brush Size:", 4, 800, std::clamp(std::max(m_hole.width(), m_hole.height()) / 18, 14, 400), " px", this);
    m_showArea = new QCheckBox("Show Sampling Area", this);
    m_showArea->setChecked(true);
    right->addWidget(m_sampling);
    right->addWidget(m_brushMode);
    right->addWidget(m_brush);
    right->addWidget(m_showArea);
    right->addSpacing(8);
    right->addWidget(heading("Fill Settings", this));
    auto* form = new QFormLayout;
    m_detail = new QComboBox(this);
    m_detail->addItems({"Fine detail", "Normal", "Large structures"});
    m_detail->setCurrentIndex(1);
    m_seed = new QSpinBox(this);
    m_seed->setRange(1, 999);
    m_seed->setToolTip("Another number gives a different result");
    form->addRow("Detail:", m_detail);
    form->addRow("Variation:", m_seed);
    right->addLayout(form);
    m_adapt = new QCheckBox("Color Adaptation", this);
    m_adapt->setChecked(true);
    m_adapt->setToolTip("Evens out brightness so the fill blends with its surroundings");
    m_mirror = new QCheckBox("Mirror", this);
    m_mirror->setToolTip("Also copies the surroundings mirrored: good for faces of buildings and other even things");
    m_allLayers = new QCheckBox("Sample All Layers", this);
    right->addWidget(m_adapt);
    right->addWidget(m_mirror);
    right->addWidget(m_allLayers);
    right->addSpacing(8);
    right->addWidget(heading("Output Settings", this));
    m_output = new QComboBox(this);
    m_output->addItems({"Current Layer", "New Layer", "Duplicate Layer"});
    m_output->setCurrentIndex(std::clamp(QSettings().value("caFill/output", 1).toInt(), 0, 2));
    right->addWidget(m_output);
    right->addStretch();

    m_timer = new QTimer(this);
    m_timer->setSingleShot(true);
    m_timer->setInterval(200);
    connect(m_timer, &QTimer::timeout, this, &ContentFillDialog::start);
    auto again = [this] { m_timer->start(); };
    connect(m_sampling, &QComboBox::currentIndexChanged, this, [this, again](int i) {
        if (i < 3) {
            presetArea(i);
            again();
        }
    });
    connect(m_detail, &QComboBox::currentIndexChanged, this, again);
    connect(m_seed, qOverload<int>(&QSpinBox::valueChanged), this, again);
    connect(m_adapt, &QCheckBox::toggled, this, again);
    connect(m_mirror, &QCheckBox::toggled, this, again);
    connect(m_allLayers, &QCheckBox::toggled, this, [this, again](bool on) {
        m_canvas->setPicture(on ? m_all : m_layer);
        again();
    });
    connect(m_showArea, &QCheckBox::toggled, this, [this] { showArea(); });
    connect(m_brush, &SliderRow::valueChanged, this, [this](int v) { m_canvas->setBrush(v); });
    connect(m_brushMode, &QComboBox::currentIndexChanged, this, [this](int i) { m_canvas->setBrushSign(i ? 1 : -1); });
    auto dab = [this](QPointF at) {
        MaskBrush::dab(m_allowed, QPoint(), at, m_brush->value(), 1.0, 1.0, m_sub);
        showArea();
    };
    connect(m_canvas, &MaskCanvas::pressed, this, [this, dab](QPointF at, Qt::KeyboardModifiers mods) {
        m_sub = (m_brushMode->currentIndex() == 0) != bool(mods & Qt::AltModifier);
        m_last = at;
        m_sampling->setCurrentIndex(3);
        dab(at);
    });
    connect(m_canvas, &MaskCanvas::dragged, this, [this, dab](QPointF at) { line(m_last, at, std::max(1.0, m_brush->value() * 0.2), dab); });
    connect(m_canvas, &MaskCanvas::released, this, again);
    connect(&m_watch, &QFutureWatcher<QImage>::finished, this, [this] {
        m_result = m_watch.result();
        m_status->setText(m_result.isNull() ? "Too little to copy from: use a larger area" : QString());
        m_after->setPicture(m_result.isNull() ? m_layer : m_result);
        if (m_dirty)
            start();
    });
    m_canvas->setBrush(m_brush->value());
    m_canvas->setBrushSign(-1);
    presetArea(0);
    start();
}

ContentFillDialog::~ContentFillDialog() { m_watch.waitForFinished(); }

bool ContentFillDialog::allLayers() const { return m_allLayers->isChecked(); }
int ContentFillDialog::output() const { return m_output->currentIndex(); }

void ContentFillDialog::presetArea(int kind)
{
    m_allowed = QImage(m_hole.size(), QImage::Format_Grayscale8);
    m_allowed.fill(kind == 2 ? 255 : 0);
    const QRect b = maskBounds(m_hole);
    if (kind == 1) {
        const int m = std::max(24, std::max(b.width(), b.height()) / 2);
        QPainter p(&m_allowed);
        p.fillRect(b.adjusted(-m, -m, m, m), Qt::white);
    } else if (kind == 0) {
        // Around the selection's own shape, as far as it is large.
        const int m = std::max(48, std::max(b.width(), b.height()));
        const double k = std::min(1.0, 256.0 / std::max(m_hole.width(), m_hole.height()));
        const QImage small = m_hole.scaled(std::max(1, int(m_hole.width() * k)), std::max(1, int(m_hole.height() * k)), Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                                 .convertToFormat(QImage::Format_Grayscale8);
        m_allowed = SelectOps::threshold(SelectOps::expand(SelectOps::threshold(small, 1), std::max(1, int(m * k))).scaled(m_hole.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_Grayscale8));
    }
    showArea();
}

void ContentFillDialog::showArea()
{
    QImage show = m_allowed.copy();
    if (!m_showArea->isChecked())
        show.fill(0);
    else
        for (int y = 0; y < show.height(); ++y) {
            uchar* o = show.scanLine(y);
            const uchar* h = m_hole.constScanLine(y);
            for (int x = 0; x < show.width(); ++x)
                if (h[x])
                    o[x] = 0;
        }
    m_canvas->setMask(show);
}

void ContentFillDialog::setAllowedForTest(const QImage& allowed)
{
    m_sampling->setCurrentIndex(3);
    m_allowed = allowed;
    showArea();
    m_timer->start();
}

void ContentFillDialog::start()
{
    if (m_watch.isRunning()) {
        m_dirty = true;
        return;
    }
    m_dirty = false;
    m_status->setText("Filling…");
    const QImage src = m_allLayers->isChecked() ? m_all : m_layer, hole = m_hole, allowed = m_allowed;
    const bool mirror = m_mirror->isChecked();
    ContentAware::FillOptions o;
    o.patch = m_detail->currentIndex() == 0 ? 5 : m_detail->currentIndex() == 1 ? 7 : 11;
    o.colorAdapt = m_adapt->isChecked();
    o.seed = unsigned(m_seed->value());
    o.wholeLayer = o.everywhere = true;
    m_watch.setFuture(QtConcurrent::run([=]() -> QImage {
        const QRect hb = maskBounds(hole);
        if (hb.isEmpty())
            return src;
        // Only the part that matters: the hole, and what may be copied.
        const QRect crop = (hb | maskBounds(allowed)).adjusted(-12, -12, 12, 12) & src.rect();
        QImage pic = src.copy(crop), h = hole.copy(crop), a = allowed.copy(crop);
        if (mirror) {
            // The surroundings a second time, mirrored, next to the original.
            const int w = pic.width();
            auto twice = [w](const QImage& img) {
                QImage t(w * 2, img.height(), img.format());
                const QImage m = img.mirrored(true, false);
                const int bpp = img.depth() / 8;
                for (int y = 0; y < img.height(); ++y) {
                    std::copy_n(img.constScanLine(y), w * bpp, t.scanLine(y));
                    std::copy_n(m.constScanLine(y), w * bpp, t.scanLine(y) + w * bpp);
                }
                return t;
            };
            QImage ma = a.copy();
            for (int y = 0; y < ma.height(); ++y) {
                uchar* d = ma.scanLine(y);
                const uchar* hh = h.constScanLine(y);
                for (int x = 0; x < w; ++x)
                    if (hh[x])
                        d[x] = 0; // the hole's old contents aren't a source
            }
            pic = twice(pic);
            a = twice(ma);
            QImage h2(w * 2, h.height(), QImage::Format_Grayscale8);
            h2.fill(0);
            for (int y = 0; y < h.height(); ++y)
                std::copy_n(h.constScanLine(y), w, h2.scanLine(y));
            h = h2;
        }
        const QImage f = ContentAware::fill(pic, h, a, o);
        if (f.isNull())
            return f;
        QImage out = src.copy();
        for (int y = 0; y < crop.height(); ++y)
            std::copy_n(reinterpret_cast<const QRgb*>(f.constScanLine(y)), crop.width(), reinterpret_cast<QRgb*>(out.scanLine(crop.top() + y)) + crop.left());
        return out;
    }));
}

void ContentFillDialog::waitForTest()
{
    do {
        QApplication::processEvents(QEventLoop::AllEvents, 50);
    } while (m_watch.isRunning() || m_timer->isActive() || m_dirty);
    QApplication::processEvents();
}

void ContentFillDialog::accept()
{
    if (m_watch.isRunning() || m_timer->isActive()) {
        QApplication::setOverrideCursor(Qt::WaitCursor);
        waitForTest();
        QApplication::restoreOverrideCursor();
    }
    QSettings().setValue("caFill/output", m_output->currentIndex());
    QDialog::accept();
}
