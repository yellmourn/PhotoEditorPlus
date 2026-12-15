#include "dialogs/PuppetWarpDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

#include <cmath>

class PuppetCanvas : public QWidget
{
public:
    PuppetCanvas(PuppetWarpDialog* dlg, const QImage& src, const QPoint& offset)
        : QWidget(dlg), m_dlg(dlg), m_offset(offset)
    {
        setMinimumSize(640, 480);
        setMouseTracking(true);
        // Work on a smaller copy so dragging stays smooth; OK redraws at full size.
        const double maxSide = 1100.0;
        m_k = std::min(1.0, maxSide / std::max(src.width(), src.height()));
        m_prev = m_k < 1 ? src.scaled(src.size() * m_k, Qt::IgnoreAspectRatio, Qt::SmoothTransformation) : src;
        m_prev = m_prev.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    }

    std::vector<Puppet::Pin> pins; // document coordinates
    int selected = -1;

    void rebuild()
    {
        const QPoint po(int(std::round(m_offset.x() * m_k)), int(std::round(m_offset.y() * m_k)));
        m_mesh = Puppet::build(m_prev, po, m_dlg->m_density->currentIndex(), int(m_dlg->m_expansion->value() * m_k));
        redeform();
    }
    void redeform()
    {
        std::vector<Puppet::Pin> sp = pins;
        for (auto& p : sp) {
            p.from *= m_k;
            p.to *= m_k;
        }
        Puppet::deform(m_mesh, sp, Puppet::Mode(m_dlg->m_mode->currentIndex()));
        const QPoint po(int(std::round(m_offset.x() * m_k)), int(std::round(m_offset.y() * m_k)));
        Puppet::render(m_prev, po, m_mesh, m_out);
        update();
    }

protected:
    // view <-> document
    double scale() const { return std::min((width() - 20.0) / m_prev.width(), (height() - 20.0) / m_prev.height()) * m_k; }
    QPointF origin() const
    {
        const double s = scale();
        return QPointF((width() - m_prev.width() / m_k * s) / 2, (height() - m_prev.height() / m_k * s) / 2) - QPointF(m_offset) * s;
    }
    QPointF toView(const QPointF& doc) const { return origin() + doc * scale(); }
    QPointF toDoc(const QPointF& view) const { return (view - origin()) / scale(); }

    int pinAt(const QPointF& view) const
    {
        for (int i = int(pins.size()) - 1; i >= 0; --i) {
            const QPointF d = toView(pins[size_t(i)].to) - view;
            if (std::hypot(d.x(), d.y()) <= 7)
                return i;
        }
        return -1;
    }

    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.fillRect(rect(), QColor(50, 50, 50));
        const double s = scale();
        const QRectF target(toView(QPointF(m_offset)), QSizeF(m_prev.size()) / m_k * s);
        p.save();
        p.setClipRect(target);
        for (int y = int(target.top()); y < target.bottom(); y += 8)
            for (int x = int(target.left()); x < target.right(); x += 8)
                p.fillRect(x, y, 8, 8, ((x - int(target.left())) / 8 + (y - int(target.top())) / 8) % 2 ? QColor(204, 204, 204) : Qt::white);
        p.restore();
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawImage(target, m_out.isNull() ? m_prev : m_out);
        p.setRenderHint(QPainter::Antialiasing);
        if (m_dlg->m_showMesh->isChecked()) {
            p.setPen(QPen(QColor(90, 90, 90, 200), 0));
            auto v = [&](int i, int j) { return toView(m_mesh.dst[size_t(j) * (m_mesh.cols + 1) + i] / m_k); };
            for (int j = 0; j < m_mesh.rows; ++j)
                for (int i = 0; i < m_mesh.cols; ++i) {
                    if (!m_mesh.cell[size_t(j) * m_mesh.cols + i])
                        continue;
                    const QPointF a = v(i, j), b = v(i + 1, j), c = v(i + 1, j + 1), d = v(i, j + 1);
                    p.drawLine(a, b);
                    p.drawLine(b, c);
                    p.drawLine(c, d);
                    p.drawLine(d, a);
                    p.drawLine(a, c);
                }
        }
        for (size_t i = 0; i < pins.size(); ++i) {
            const QPointF c = toView(pins[i].to);
            p.setPen(QPen(Qt::black, 1.2));
            p.setBrush(QColor(255, 220, 0));
            p.drawEllipse(c, 6, 6);
            if (int(i) == selected) {
                p.setBrush(Qt::black);
                p.drawEllipse(c, 2.5, 2.5);
            }
        }
    }
    void mousePressEvent(QMouseEvent* e) override
    {
        const int hit = pinAt(e->position());
        if (hit >= 0 && (e->modifiers() & Qt::AltModifier)) {
            pins.erase(pins.begin() + hit);
            selected = -1;
            redeform();
            return;
        }
        if (hit >= 0) {
            selected = hit;
            m_drag = true;
            m_grab = e->position() - toView(pins[size_t(hit)].to);
            update();
            return;
        }
        // A new pin goes where the mesh is now (on the bent image).
        const QPointF doc = toDoc(e->position());
        QPointF from = doc;
        if (!pins.empty()) {
            // Find the original point that currently shows here (invert the bend by a few steps).
            for (int it = 0; it < 30; ++it) {
                const QPointF mapped = Puppet::map(from, pins, Puppet::Mode(m_dlg->m_mode->currentIndex()));
                from += (doc - mapped) * 0.8;
            }
        }
        pins.push_back({from, doc});
        selected = int(pins.size()) - 1;
        m_drag = true;
        m_grab = QPointF();
        redeform();
    }
    void mouseMoveEvent(QMouseEvent* e) override
    {
        if (m_drag && selected >= 0) {
            pins[size_t(selected)].to = toDoc(e->position() - m_grab);
            redeform();
        }
        setCursor(pinAt(e->position()) >= 0 ? Qt::SizeAllCursor : Qt::CrossCursor);
    }
    void mouseReleaseEvent(QMouseEvent*) override { m_drag = false; }
    void keyPressEvent(QKeyEvent* e) override
    {
        if ((e->key() == Qt::Key_Delete || e->key() == Qt::Key_Backspace) && selected >= 0) {
            pins.erase(pins.begin() + selected);
            selected = -1;
            redeform();
            return;
        }
        QWidget::keyPressEvent(e);
    }
    void resizeEvent(QResizeEvent*) override { update(); }

private:
    PuppetWarpDialog* m_dlg;
    QPoint m_offset;
    double m_k = 1;
    QImage m_prev, m_out;
    Puppet::Mesh m_mesh;
    bool m_drag = false;
    QPointF m_grab;
};

PuppetWarpDialog::PuppetWarpDialog(const QImage& source, const QPoint& offset, const QJsonObject& start, QWidget* parent)
    : QDialog(parent)
{
    setWindowTitle("Puppet Warp");
    setSizeGripEnabled(true);
    m_mode = new QComboBox(this);
    m_mode->addItems({"Rigid", "Normal", "Distort"});
    m_mode->setCurrentIndex(start.value("mode").toInt(1));
    m_density = new QComboBox(this);
    m_density->addItems({"Fewer Points", "Normal", "More Points"});
    m_density->setCurrentIndex(start.value("density").toInt(1));
    m_expansion = new QSpinBox(this);
    m_expansion->setRange(-50, 100);
    m_expansion->setSuffix(" px");
    m_expansion->setValue(start.value("expansion").toInt(2));
    m_showMesh = new QCheckBox("Show Mesh", this);
    m_showMesh->setChecked(true);
    m_canvas = new PuppetCanvas(this, source, offset);
    m_canvas->setFocusPolicy(Qt::StrongFocus);
    m_canvas->pins = Puppet::pinsFromJson(start);

    connect(m_mode, qOverload<int>(&QComboBox::currentIndexChanged), this, [this] { m_canvas->redeform(); });
    connect(m_density, qOverload<int>(&QComboBox::currentIndexChanged), this, [this] { m_canvas->rebuild(); });
    connect(m_expansion, qOverload<int>(&QSpinBox::valueChanged), this, [this] { m_canvas->rebuild(); });
    connect(m_showMesh, &QCheckBox::toggled, m_canvas, qOverload<>(&QWidget::update));
    auto* clear = new QPushButton("Remove All Pins", this);
    connect(clear, &QPushButton::clicked, this, [this] {
        m_canvas->pins.clear();
        m_canvas->selected = -1;
        m_canvas->redeform();
    });

    auto* bar = new QHBoxLayout;
    bar->addWidget(new QLabel("Mode:", this));
    bar->addWidget(m_mode);
    bar->addSpacing(12);
    bar->addWidget(new QLabel("Density:", this));
    bar->addWidget(m_density);
    bar->addSpacing(12);
    bar->addWidget(new QLabel("Expansion:", this));
    bar->addWidget(m_expansion);
    bar->addSpacing(12);
    bar->addWidget(m_showMesh);
    bar->addStretch();
    bar->addWidget(clear);
    auto* hint = new QLabel("<small>Click to add a pin, drag a pin to bend the layer, Alt-click (or Delete) removes a pin. "
                            "Pins that stay put hold that part in place.</small>", this);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto* lay = new QVBoxLayout(this);
    lay->addLayout(bar);
    lay->addWidget(m_canvas, 1);
    lay->addWidget(hint);
    lay->addWidget(buttons);
    resize(1100, 780);
    m_canvas->rebuild();
}

QJsonObject PuppetWarpDialog::params() const
{
    return Puppet::toJson(m_canvas->pins, Puppet::Mode(m_mode->currentIndex()), m_density->currentIndex(), m_expansion->value());
}
