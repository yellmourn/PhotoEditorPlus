#include "dialogs/SkyDialogs.h"

#include "dialogs/MaskCanvas.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QProgressDialog>
#include <QPushButton>
#include <QSettings>
#include <QSlider>
#include <QTimer>
#include <QVBoxLayout>

#include <cmath>

namespace {

QStringList choosePhotos(QWidget* parent, const QString& title)
{
    QSettings st;
    const QStringList files = QFileDialog::getOpenFileNames(parent, title, st.value("lastDir").toString(),
        "Photos (*.cr2 *.cr3 *.crw *.nef *.nrw *.arw *.srf *.sr2 *.dng *.orf *.rw2 *.raf *.pef *.srw *.tif *.tiff *.jpg *.jpeg *.png *.heic *.psd);;All files (*)");
    if (!files.isEmpty())
        st.setValue("lastDir", QFileInfo(files.first()).absolutePath());
    return files;
}

StarStack::Frame smaller(const StarStack::Frame& f, int step)
{
    StarStack::Frame o;
    if (f.isNull())
        return o;
    o.w = f.w / step;
    o.h = f.h / step;
    o.d.assign(size_t(o.w) * o.h * 3, 0.f);
    for (int y = 0; y < o.h; ++y)
        for (int x = 0; x < o.w; ++x)
            for (int j = 0; j < step; ++j)
                for (int i = 0; i < step; ++i)
                    for (size_t c = 0; c < 3; ++c)
                        o.d[(size_t(y) * o.w + x) * 3 + c] += f.d[(size_t(y * step + j) * f.w + x * step + i) * 3 + c] / float(step * step);
    return o;
}

QImage withGround(const QImage& sky, const QImage& ground, const QImage& mask)
{
    if (ground.isNull() || mask.isNull())
        return sky;
    QImage g = ground.convertToFormat(QImage::Format_ARGB32);
    for (int y = 0; y < g.height(); ++y) {
        QRgb* l = reinterpret_cast<QRgb*>(g.scanLine(y));
        const uchar* m = mask.constScanLine(std::min(y, mask.height() - 1));
        for (int x = 0; x < g.width(); ++x)
            l[x] = (l[x] & 0xffffff) | (QRgb(m[std::min(x, mask.width() - 1)]) << 24);
    }
    QImage out = sky.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    QPainter(&out).drawImage(0, 0, g);
    return out;
}

} // namespace

StarStackDialog::StarStackDialog(QWidget* parent) : QDialog(parent)
{
    setWindowTitle("Stack Night Sky Photos");
    resize(1080, 720);
    auto* all = new QHBoxLayout(this);
    auto* left = new QVBoxLayout;
    all->addLayout(left, 0);
    auto* say = new QLabel("Take 10 to 50 photos of the same sky in a row. Together they show faint stars with far less noise. "
                           "The stars are lined up for you, although the sky turns.", this);
    say->setWordWrap(true);
    say->setFixedWidth(340);
    left->addWidget(say);

    auto list = [this, left](const QString& title, const QString& tip, QListWidget** out, int height) {
        auto* row = new QHBoxLayout;
        auto* name = new QLabel("<b>" + title + "</b>", this);
        name->setToolTip(tip);
        row->addWidget(name, 1);
        auto* add = new QPushButton("Add…", this);
        auto* remove = new QPushButton("Remove", this);
        row->addWidget(add);
        row->addWidget(remove);
        left->addLayout(row);
        auto* l = new QListWidget(this);
        l->setSelectionMode(QAbstractItemView::ExtendedSelection);
        l->setFixedHeight(height);
        l->setToolTip(tip);
        left->addWidget(l);
        *out = l;
        connect(add, &QPushButton::clicked, this, [this, l, title] {
            for (const QString& f : choosePhotos(this, title)) {
                auto* i = new QListWidgetItem(QFileInfo(f).fileName(), l);
                i->setData(Qt::UserRole, f);
                i->setToolTip(f);
            }
            refresh();
        });
        connect(remove, &QPushButton::clicked, this, [this, l] {
            qDeleteAll(l->selectedItems());
            refresh();
        });
    };
    list("Photos of the sky", "All taken with the same camera settings", &m_lights, 150);
    list("Dark photos (optional)", "Same camera settings, but with the lens cap on. They take away bright dots the sensor makes by itself.", &m_darks, 70);

    auto* form = new QGridLayout;
    left->addLayout(form);
    m_mode = new QComboBox(this);
    m_mode->addItems({"Clean: leave out planes and satellites", "Average of all photos", "Star trails (stars draw lines)"});
    form->addWidget(new QLabel("Combine:", this), 0, 0);
    form->addWidget(m_mode, 0, 1);
    m_keepGround = new QCheckBox("Keep the landscape sharp", this);
    m_keepGround->setToolTip("The ground gets its own layer, so it doesn't blur while the sky is lined up");
    m_keepGround->setChecked(true);
    form->addWidget(m_keepGround, 1, 1);
    m_stack = new QPushButton("Stack", this);
    m_stack->setDefault(true);
    left->addWidget(m_stack);
    connect(m_stack, &QPushButton::clicked, this, [this] { stackNow(); });
    connect(m_mode, &QComboBox::activated, this, [this](int i) { m_keepGround->setEnabled(i != 2); });

    m_timer = new QTimer(this);
    m_timer->setSingleShot(true);
    m_timer->setInterval(80);
    connect(m_timer, &QTimer::timeout, this, &StarStackDialog::preview);
    auto slider = [this, form](int row, const QString& name, const QString& tip, int value) {
        auto* s = new QSlider(Qt::Horizontal, this);
        s->setRange(0, 100);
        s->setValue(value);
        s->setToolTip(tip);
        form->addWidget(new QLabel(name, this), row, 0);
        form->addWidget(s, row, 1);
        connect(s, &QSlider::valueChanged, m_timer, qOverload<>(&QTimer::start));
        return s;
    };
    m_brighten = slider(2, "Brighten faint stars:", "Shows what is hidden in the dark", 50);
    m_glow = slider(3, "Remove sky glow:", "Takes away the light of towns and an uneven sky", 80);
    m_saturation = slider(4, "Star colors:", "Makes the colors of the stars and the Milky Way stronger", 30);
    m_state = new QLabel(this);
    m_state->setWordWrap(true);
    m_state->setFixedWidth(340);
    left->addWidget(m_state);
    left->addStretch();
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    m_open = buttons->addButton("Open as New Document", QDialogButtonBox::AcceptRole);
    left->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &StarStackDialog::finishAndClose);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    m_canvas = new MaskCanvas(this);
    m_canvas->setView(MaskCanvas::Picture);
    m_canvas->setPanMode(true);
    all->addWidget(m_canvas, 1);
    refresh();
}

bool StarStackDialog::trails() const { return m_mode->currentIndex() == 2; }

void StarStackDialog::addPhotos(const QStringList& files)
{
    for (const QString& f : files) {
        auto* i = new QListWidgetItem(QFileInfo(f).fileName(), m_lights);
        i->setData(Qt::UserRole, f);
    }
    refresh();
}

void StarStackDialog::refresh()
{
    const bool have = !m_result.sky.isNull();
    m_stack->setEnabled(m_lights->count() >= 2);
    m_open->setEnabled(have);
    for (QSlider* s : {m_brighten, m_glow, m_saturation})
        s->setEnabled(have);
    if (!have)
        m_state->setText(m_lights->count() < 2 ? "Add at least two photos, then press Stack." : QString("%1 photos ready.").arg(m_lights->count()));
}

StarStack::Finish StarStackDialog::finishing() const
{
    return {m_glow->value() / 100.0, m_brighten->value() / 100.0, m_saturation->value() / 100.0};
}

bool StarStackDialog::stackNow()
{
    QStringList lights, darks;
    for (int i = 0; i < m_lights->count(); ++i)
        lights << m_lights->item(i)->data(Qt::UserRole).toString();
    for (int i = 0; i < m_darks->count(); ++i)
        darks << m_darks->item(i)->data(Qt::UserRole).toString();
    StarStack::Options o;
    o.mode = StarStack::Mode(m_mode->currentIndex());
    o.keepGround = m_keepGround->isChecked();
    QProgressDialog wait("Reading the photos…", "Cancel", 0, 1000, this);
    wait.setWindowTitle(windowTitle());
    wait.setWindowModality(Qt::WindowModal);
    wait.setMinimumDuration(0);
    QString why;
    StarStack::Result r = StarStack::run(lights, darks, o, [&](double done, const QString& text) {
        wait.setLabelText(text);
        wait.setValue(std::min(999, int(done * 1000)));
        QApplication::processEvents();
        return !wait.wasCanceled();
    }, &why);
    const bool stopped = wait.wasCanceled();
    wait.reset();
    if (r.sky.isNull()) {
        if (!stopped)
            QMessageBox::warning(this, windowTitle(), why.isEmpty() ? "The photos could not be combined." : why);
        return false;
    }
    m_result = std::move(r);
    // Star trails look best close to how they came out of the camera.
    if (trails()) {
        QSignalBlocker a(m_brighten), b(m_glow);
        m_brighten->setValue(0);
        m_glow->setValue(0);
    }
    const int step = std::max(1, std::max(m_result.sky.w, m_result.sky.h) / 1400);
    m_smallSky = smaller(m_result.sky, step);
    m_smallGround = smaller(m_result.ground, step);
    m_smallMask = m_result.groundMask.isNull() ? QImage() : m_result.groundMask.scaled(m_smallSky.w, m_smallSky.h, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_Grayscale8);
    refresh();
    QString text = QString("%1 photos combined.").arg(m_result.used);
    if (!m_result.skipped.empty()) {
        QStringList names;
        for (const QString& s : m_result.skipped)
            names << s;
        text += QString("\nLeft out, because the stars in them couldn't be lined up: %1").arg(names.mid(0, 6).join(", ") + (names.size() > 6 ? " and more" : ""));
    }
    if (!m_result.ground.isNull())
        text += "\nThe landscape becomes its own layer. Paint on its mask if the border needs a touch.";
    m_state->setText(text);
    m_canvas->setPicture(QImage()); // (fits the new one)
    preview();
    m_canvas->fit();
    return true;
}

void StarStackDialog::preview()
{
    if (m_smallSky.isNull())
        return;
    StarStack::Frame s = m_smallSky, g = m_smallGround;
    StarStack::finish(s, g, m_smallMask, finishing());
    m_canvas->setPicture(withGround(StarStack::toImage(s), StarStack::toImage(g), m_smallMask).convertToFormat(QImage::Format_ARGB32_Premultiplied));
}

void StarStackDialog::finishAndClose()
{
    if (m_result.sky.isNull())
        return;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    StarStack::finish(m_result.sky, m_result.ground, m_result.groundMask, finishing());
    m_sky = StarStack::toImage(m_result.sky);
    m_ground = StarStack::toImage(m_result.ground);
    m_result.sky = m_result.ground = {};
    QApplication::restoreOverrideCursor();
    accept();
}

// ------------------------------------------------------------------ 360-degree photos

PanoramaView::PanoramaView(QWidget* parent) : QWidget(parent)
{
    setMinimumSize(480, 360);
    setCursor(Qt::OpenHandCursor);
    setFocusPolicy(Qt::StrongFocus);
    m_sharpen = new QTimer(this);
    m_sharpen->setSingleShot(true);
    m_sharpen->setInterval(180);
    connect(m_sharpen, &QTimer::timeout, this, [this] {
        m_moving = false;
        m_shown = QImage();
        update();
    });
}

void PanoramaView::setPicture(const QImage& img)
{
    m_full = img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    m_small = m_full.width() > 3000 ? m_full.scaled(2400, 1200, Qt::IgnoreAspectRatio, Qt::SmoothTransformation) : m_full;
    m_shown = QImage();
    update();
}

void PanoramaView::setView(const Panorama360::View& v)
{
    m_view = v;
    m_view.yaw = std::remainder(v.yaw, 360.0);
    m_view.pitch = std::clamp(v.pitch, -90.0, 90.0);
    m_view.fov = std::clamp(v.fov, 25.0, 125.0);
    m_moving = true;
    m_sharpen->start();
    m_shown = QImage();
    update();
    emit viewChanged();
}

void PanoramaView::paintEvent(QPaintEvent*)
{
    if (m_shown.isNull() && !m_full.isNull()) {
        const QSize s = (QSizeF(size()) * (m_moving ? std::min(1.0, 900.0 / width()) : devicePixelRatioF())).toSize();
        m_shown = Panorama360::look(m_moving ? m_small : m_full, m_view, s, !m_moving);
    }
    QPainter p(this);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    p.drawImage(rect(), m_shown);
}

void PanoramaView::mousePressEvent(QMouseEvent* e)
{
    m_drag = true;
    m_last = e->position();
    setCursor(Qt::ClosedHandCursor);
}

void PanoramaView::mouseMoveEvent(QMouseEvent* e)
{
    if (!m_drag)
        return;
    const QPointF d = e->position() - m_last;
    m_last = e->position();
    Panorama360::View v = m_view;
    const double k = v.fov / width();
    // Near the poles the same movement turns further.
    v.yaw -= d.x() * k / std::max(0.25, std::cos(v.pitch * 3.14159265358979 / 180));
    v.pitch += d.y() * k;
    setView(v);
}

void PanoramaView::mouseReleaseEvent(QMouseEvent*)
{
    m_drag = false;
    setCursor(Qt::OpenHandCursor);
}

void PanoramaView::wheelEvent(QWheelEvent* e)
{
    Panorama360::View v = m_view;
    v.fov *= std::pow(0.9, e->angleDelta().y() / 120.0);
    setView(v);
    e->accept();
}

void PanoramaView::keyPressEvent(QKeyEvent* e)
{
    Panorama360::View v = m_view;
    const double s = v.fov / 12;
    switch (e->key()) {
    case Qt::Key_Left: v.yaw -= s; break;
    case Qt::Key_Right: v.yaw += s; break;
    case Qt::Key_Up: v.pitch += s; break;
    case Qt::Key_Down: v.pitch -= s; break;
    case Qt::Key_Plus:
    case Qt::Key_Equal: v.fov *= 0.9; break;
    case Qt::Key_Minus: v.fov /= 0.9; break;
    default: QWidget::keyPressEvent(e); return;
    }
    setView(v);
}

PanoramaDialog::PanoramaDialog(const QImage& picture, const Panorama360::View& start, bool marked, QWidget* parent) : QDialog(parent)
{
    setWindowTitle("360° Photo");
    resize(1100, 760);
    auto* all = new QVBoxLayout(this);
    m_canvas = new PanoramaView(this);
    m_canvas->setPicture(picture);
    m_canvas->setView(start);
    all->addWidget(m_canvas, 1);
    auto* row = new QHBoxLayout;
    all->addLayout(row);
    auto* say = new QLabel("Drag to look around, turn the wheel to zoom.", this);
    row->addWidget(say);
    row->addStretch();
    m_marked = new QCheckBox("Save as a 360° photo", this);
    m_marked->setToolTip("Viewers and web sites that know 360° photos let people look around in it");
    m_marked->setChecked(marked);
    row->addWidget(m_marked);
    auto* buttons = new QHBoxLayout;
    all->addLayout(buttons);
    auto add = [&](const QString& text, const QString& tip, Wish w, bool tunnel = false) {
        auto* b = new QPushButton(text, this);
        b->setToolTip(tip);
        b->setAutoDefault(false);
        connect(b, &QPushButton::clicked, this, [this, w, tunnel] {
            m_wish = w;
            m_tunnel = tunnel;
            accept();
        });
        buttons->addWidget(b);
        return b;
    };
    add("Retouch This View", "Opens what you see as a flat picture. Save it, and the changes go back into the 360° photo.", Retouch)->setDefault(true);
    add("New Picture From View", "Opens what you see as a new picture", NewPicture);
    add("Little Planet", "The whole surroundings as a small round planet", Planet);
    add("Tunnel", "The little planet turned inside out", Planet, true);
    buttons->addStretch();
    auto* close = new QPushButton("Close", this);
    close->setAutoDefault(false);
    connect(close, &QPushButton::clicked, this, &QDialog::accept);
    buttons->addWidget(close);
    m_canvas->setFocus();
}

bool PanoramaDialog::marked() const { return m_marked->isChecked(); }
