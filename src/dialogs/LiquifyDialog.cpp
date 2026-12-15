#include "dialogs/LiquifyDialog.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSpinBox>
#include <QTabletEvent>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <cmath>

using Liquify::Tool;

namespace {

// Simple drawn icons for the Liquify tools.
QIcon toolIcon(int which)
{
    QPixmap pm(28, 28);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(QColor(220, 220, 220), 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    auto arrow = [&p](QPointF a, QPointF b) {
        p.drawLine(a, b);
        const QPointF d = (b - a) / std::hypot(b.x() - a.x(), b.y() - a.y());
        const QPointF n(-d.y(), d.x());
        p.drawLine(b, b - d * 4 + n * 3);
        p.drawLine(b, b - d * 4 - n * 3);
    };
    switch (which) {
    case 0: { // forward warp: bent finger stroke
        QPainterPath path(QPointF(6, 22));
        path.cubicTo(10, 10, 16, 18, 22, 6);
        p.drawPath(path);
        arrow(QPointF(18, 10), QPointF(22, 6));
        break;
    }
    case 1: // reconstruct: brush + back arrow
        p.drawEllipse(QPointF(14, 15), 8, 8);
        arrow(QPointF(20, 9), QPointF(15, 7));
        break;
    case 2: { // smooth
        QPainterPath path(QPointF(4, 16));
        path.cubicTo(9, 8, 12, 22, 16, 14);
        path.cubicTo(19, 9, 21, 16, 24, 13);
        p.drawPath(path);
        break;
    }
    case 3:
    case 4: { // twirl
        QPainterPath path;
        for (int i = 0; i <= 60; ++i) {
            const double a = i / 60.0 * 4 * 3.14159, r = 1 + i / 60.0 * 9;
            const QPointF q(14 + r * std::cos(which == 3 ? a : -a), 14 + r * std::sin(which == 3 ? a : -a));
            i ? path.lineTo(q) : path.moveTo(q);
        }
        p.drawPath(path);
        break;
    }
    case 5: // pucker: arrows in
        for (int i = 0; i < 4; ++i) {
            const double a = i * 3.14159 / 2 + 0.785;
            arrow(QPointF(14 + 11 * std::cos(a), 14 + 11 * std::sin(a)), QPointF(14 + 4 * std::cos(a), 14 + 4 * std::sin(a)));
        }
        break;
    case 6: // bloat: arrows out
        for (int i = 0; i < 4; ++i) {
            const double a = i * 3.14159 / 2 + 0.785;
            arrow(QPointF(14 + 3 * std::cos(a), 14 + 3 * std::sin(a)), QPointF(14 + 11 * std::cos(a), 14 + 11 * std::sin(a)));
        }
        break;
    case 7: // push left
        p.drawLine(QPointF(18, 5), QPointF(18, 23));
        arrow(QPointF(17, 14), QPointF(5, 14));
        break;
    case 8: // freeze: brush with red fill
        p.setBrush(QColor(220, 60, 60));
        p.drawEllipse(QPointF(14, 14), 8, 8);
        break;
    case 9: // thaw: hollow red
        p.setPen(QPen(QColor(220, 60, 60), 2));
        p.drawEllipse(QPointF(14, 14), 8, 8);
        p.drawLine(QPointF(8, 20), QPointF(20, 8));
        break;
    case 10: // hand
        p.drawRoundedRect(QRectF(8, 10, 12, 13), 4, 4);
        for (int i = 0; i < 4; ++i)
            p.drawLine(QPointF(9.5 + i * 3, 11), QPointF(9.5 + i * 3, 5 + (i == 0 || i == 3 ? 2 : 0)));
        break;
    default: // zoom
        p.drawEllipse(QPointF(12, 12), 6, 6);
        p.drawLine(QPointF(16.5, 16.5), QPointF(23, 23));
        break;
    }
    return QIcon(pm);
}

} // namespace

class LiquifyCanvas : public QWidget
{
public:
    LiquifyCanvas(LiquifyDialog* dlg, const QImage& src, const QPoint& offset)
        : QWidget(dlg), m_dlg(dlg), m_src(src.convertToFormat(QImage::Format_ARGB32_Premultiplied)), m_offset(offset)
    {
        setMouseTracking(true);
        setAttribute(Qt::WA_TabletTracking);
        setMinimumSize(560, 440);
        setFocusPolicy(Qt::StrongFocus);
        m_out = m_src.copy();
        m_timer = new QTimer(this);
        m_timer->setInterval(30);
        connect(m_timer, &QTimer::timeout, this, [this] { stamp(m_last, QPointF()); });
        const int step = std::max(1, int(std::ceil(std::sqrt(double(m_src.width()) * m_src.height() / 4e6))));
        field.init(QRect(offset, m_src.size()), step);
    }

    LiquifyField field;
    Tool tool = Tool::ForwardWarp;
    bool hand = false, zoomTool = false;
    double zoom = 0; // 0 = fit on first show

    void refreshAll()
    {
        Liquify::render(m_src, m_offset, field, m_out, QRect(m_offset, m_src.size()));
        update();
    }
    void setZoom(double z)
    {
        const QPointF c = toImage(QPointF(width() / 2.0, height() / 2.0));
        zoom = std::clamp(z, 0.05, 16.0);
        m_pan = QPointF(width() / 2.0, height() / 2.0) - c * zoom;
        update();
    }
    void fit()
    {
        zoom = std::min(1.0, std::min((width() - 20) / double(m_src.width()), (height() - 20) / double(m_src.height())));
        m_pan = QPointF((width() - m_src.width() * zoom) / 2, (height() - m_src.height() * zoom) / 2);
        update();
    }

protected:
    QPointF toImage(const QPointF& w) const { return (w - m_pan) / zoom; }

    Liquify::Brush brush() const
    {
        Liquify::Brush b;
        b.size = m_dlg->m_size->value();
        b.density = m_dlg->m_density->value();
        b.pressure = m_dlg->m_pressure->value();
        b.rate = m_dlg->m_rate->value();
        return b;
    }
    void stamp(const QPointF& imgPos, const QPointF& delta)
    {
        Tool t = tool;
        if (m_alt && t == Tool::TwirlCW)
            t = Tool::TwirlCCW;
        else if (m_alt && t == Tool::Pucker)
            t = Tool::Bloat;
        else if (m_alt && t == Tool::Bloat)
            t = Tool::Pucker;
        const double pen = m_dlg->m_stylus->isChecked() ? m_pressure : 1.0;
        const QRect r = Liquify::dab(field, t, brush(), imgPos + m_offset, delta, pen);
        if (t != Tool::Freeze && t != Tool::Thaw)
            Liquify::render(m_src, m_offset, field, m_out, r);
        update();
    }
    bool continuous() const
    {
        return tool == Tool::Reconstruct || tool == Tool::Smooth || tool == Tool::TwirlCW || tool == Tool::TwirlCCW
               || tool == Tool::Pucker || tool == Tool::Bloat;
    }

    void showEvent(QShowEvent*) override
    {
        if (zoom == 0)
            QTimer::singleShot(0, this, [this] { fit(); });
    }
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.fillRect(rect(), QColor(50, 50, 50));
        if (zoom <= 0)
            return;
        const QRectF target(m_pan, QSizeF(m_src.size()) * zoom);
        // Checkerboard under transparency.
        p.save();
        p.setClipRect(target);
        for (int y = int(target.top()); y < target.bottom(); y += 8)
            for (int x = int(target.left()); x < target.right(); x += 8)
                p.fillRect(x, y, 8, 8, ((x - int(target.left())) / 8 + (y - int(target.top())) / 8) % 2 ? QColor(204, 204, 204) : Qt::white);
        p.restore();
        p.setRenderHint(QPainter::SmoothPixmapTransform, zoom < 1);
        p.drawImage(target, m_out);
        if (m_dlg->m_showMask->isChecked()) {
            QImage mask(field.w, field.h, QImage::Format_ARGB32_Premultiplied);
            for (int y = 0; y < field.h; ++y) {
                QRgb* l = reinterpret_cast<QRgb*>(mask.scanLine(y));
                for (int x = 0; x < field.w; ++x) {
                    const int a = int(field.frozen[size_t(y) * field.w + x] * 130);
                    l[x] = qRgba(a * 255 / 255, 0, 0, a);
                }
            }
            p.setRenderHint(QPainter::SmoothPixmapTransform);
            p.drawImage(QRectF(m_pan, QSizeF(field.w, field.h) * field.step * zoom), mask);
        }
        if (m_dlg->m_showMesh->isChecked()) {
            p.setPen(QPen(QColor(120, 120, 120, 180), 0));
            const int spacing = std::max(field.step, int(std::ceil(24 / zoom)));
            auto pt = [&](double x, double y) {
                const QPointF dsp = field.at(x + m_offset.x(), y + m_offset.y());
                return m_pan + QPointF(x - dsp.x(), y - dsp.y()) * zoom;
            };
            for (int y = 0; y <= m_src.height(); y += spacing) {
                QPainterPath path(pt(0, y));
                for (int x = spacing; x <= m_src.width() + spacing; x += spacing)
                    path.lineTo(pt(std::min(x, m_src.width()), y));
                p.drawPath(path);
            }
            for (int x = 0; x <= m_src.width(); x += spacing) {
                QPainterPath path(pt(x, 0));
                for (int y = spacing; y <= m_src.height() + spacing; y += spacing)
                    path.lineTo(pt(x, std::min(y, m_src.height())));
                p.drawPath(path);
            }
        }
        if (!hand && !zoomTool && underMouse()) {
            const double r = m_dlg->m_size->value() / 2.0 * zoom;
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(QPen(Qt::black, 1));
            p.drawEllipse(m_mouse, r, r);
            p.setPen(QPen(Qt::white, 1, Qt::DotLine));
            p.drawEllipse(m_mouse, r, r);
            const double inner = r * (1 - m_dlg->m_density->value() / 200.0);
            p.setPen(QPen(QColor(255, 255, 255, 120), 1));
            p.drawEllipse(m_mouse, inner, inner);
        }
    }
    void mousePressEvent(QMouseEvent* e) override
    {
        m_mouse = e->position();
        m_alt = e->modifiers() & Qt::AltModifier;
        m_down = true;
        if (hand || m_space || e->button() == Qt::MiddleButton) {
            m_panning = true;
            return;
        }
        if (zoomTool) {
            setZoom(zoom * (m_alt ? 0.5 : 2.0));
            return;
        }
        m_last = toImage(e->position());
        if (!m_tablet)
            m_pressure = 1.0;
        stamp(m_last, QPointF());
        if (continuous())
            m_timer->start();
    }
    void mouseMoveEvent(QMouseEvent* e) override
    {
        const QPointF prevMouse = m_mouse;
        m_mouse = e->position();
        if (m_down && m_panning) {
            m_pan += m_mouse - prevMouse;
            update();
            return;
        }
        if (m_down && !zoomTool) {
            const QPointF now = toImage(e->position());
            // Space dabs along the path so fast strokes stay smooth.
            const double spacing = std::max(1.0, m_dlg->m_size->value() * 0.12);
            const QPointF d = now - m_last;
            const int n = std::max(1, int(std::hypot(d.x(), d.y()) / spacing));
            for (int i = 1; i <= n; ++i) {
                const QPointF a = m_last + d * double(i - 1) / n, b = m_last + d * double(i) / n;
                stamp(b, b - a);
            }
            m_last = now;
            return;
        }
        update();
    }
    void mouseReleaseEvent(QMouseEvent*) override
    {
        m_down = false;
        m_panning = false;
        m_timer->stop();
        m_tablet = false;
    }
    void tabletEvent(QTabletEvent* e) override
    {
        m_tablet = true;
        m_pressure = std::clamp(double(e->pressure()), 0.05, 1.0);
        e->ignore(); // the mouse events that follow do the work
    }
    void wheelEvent(QWheelEvent* e) override
    {
        const double f = e->angleDelta().y() > 0 ? 1.25 : 0.8;
        const QPointF before = toImage(e->position());
        zoom = std::clamp(zoom * f, 0.05, 16.0);
        m_pan = e->position() - before * zoom;
        update();
    }
    void leaveEvent(QEvent*) override { update(); }
    void keyPressEvent(QKeyEvent* e) override
    {
        if (e->key() == Qt::Key_Space && !e->isAutoRepeat()) {
            m_space = true;
            setCursor(Qt::OpenHandCursor);
            return;
        }
        QWidget::keyPressEvent(e);
    }
    void keyReleaseEvent(QKeyEvent* e) override
    {
        if (e->key() == Qt::Key_Space && !e->isAutoRepeat()) {
            m_space = false;
            unsetCursor();
            return;
        }
        QWidget::keyReleaseEvent(e);
    }

private:
    LiquifyDialog* m_dlg;
    QImage m_src, m_out;
    QPoint m_offset;
    QPointF m_pan, m_mouse, m_last;
    QTimer* m_timer;
    bool m_down = false, m_panning = false, m_alt = false, m_space = false, m_tablet = false;
    double m_pressure = 1.0;
};

LiquifyDialog::LiquifyDialog(const QImage& source, const QPoint& offset, const QJsonObject& start, QWidget* parent)
    : QDialog(parent)
{
    setWindowTitle("Liquify");
    setSizeGripEnabled(true);
    auto spin = [this](int min, int max, int val) {
        auto* s = new QSpinBox(this);
        s->setRange(min, max);
        s->setValue(val);
        return s;
    };
    m_size = spin(1, 15000, 100);
    m_density = spin(0, 100, 50);
    m_pressure = spin(1, 100, 100);
    m_rate = spin(0, 100, 80);
    m_stylus = new QCheckBox("Stylus Pressure", this);
    m_showMask = new QCheckBox("Show Mask", this);
    m_showMask->setChecked(true);
    m_showMesh = new QCheckBox("Show Mesh", this);

    m_canvas = new LiquifyCanvas(this, source, offset);
    if (start.contains("field")) {
        const LiquifyField f = LiquifyField::fromJson(start.value("field").toObject());
        if (!f.isEmpty())
            m_canvas->field = f;
        m_canvas->refreshAll();
    }

    // Tools
    auto* toolbar = new QVBoxLayout;
    m_tools = new QButtonGroup(this);
    struct T { int icon; Tool tool; const char* tip; Qt::Key key; };
    const T tools[] = {{0, Tool::ForwardWarp, "Forward Warp Tool (W)", Qt::Key_W}, {1, Tool::Reconstruct, "Reconstruct Tool (R)", Qt::Key_R},
                       {2, Tool::Smooth, "Smooth Tool (E)", Qt::Key_E}, {3, Tool::TwirlCW, "Twirl Clockwise Tool (C); hold Alt to twirl the other way", Qt::Key_C},
                       {5, Tool::Pucker, "Pucker Tool (S)", Qt::Key_S}, {6, Tool::Bloat, "Bloat Tool (B)", Qt::Key_B},
                       {7, Tool::PushLeft, "Push Left Tool (O)", Qt::Key_O}, {8, Tool::Freeze, "Freeze Mask Tool (F)", Qt::Key_F},
                       {9, Tool::Thaw, "Thaw Mask Tool (D)", Qt::Key_D}};
    int id = 0;
    for (const T& t : tools) {
        auto* b = new QToolButton(this);
        b->setIcon(toolIcon(t.icon));
        b->setIconSize(QSize(28, 28));
        b->setCheckable(true);
        b->setToolTip(t.tip);
        b->setShortcut(QKeySequence(t.key));
        m_tools->addButton(b, id++);
        toolbar->addWidget(b);
        const Tool tl = t.tool;
        connect(b, &QToolButton::clicked, this, [this, tl] { setTool(tl); });
    }
    auto* handBtn = new QToolButton(this);
    handBtn->setIcon(toolIcon(10));
    handBtn->setIconSize(QSize(28, 28));
    handBtn->setCheckable(true);
    handBtn->setToolTip("Hand Tool (H); or hold Space");
    handBtn->setShortcut(QKeySequence(Qt::Key_H));
    m_tools->addButton(handBtn, 100);
    toolbar->addWidget(handBtn);
    connect(handBtn, &QToolButton::clicked, this, [this] { m_canvas->hand = true; m_canvas->zoomTool = false; m_canvas->setCursor(Qt::OpenHandCursor); });
    auto* zoomBtn = new QToolButton(this);
    zoomBtn->setIcon(toolIcon(11));
    zoomBtn->setIconSize(QSize(28, 28));
    zoomBtn->setCheckable(true);
    zoomBtn->setToolTip("Zoom Tool (Z); Alt-click zooms out");
    zoomBtn->setShortcut(QKeySequence(Qt::Key_Z));
    m_tools->addButton(zoomBtn, 101);
    toolbar->addWidget(zoomBtn);
    connect(zoomBtn, &QToolButton::clicked, this, [this] { m_canvas->zoomTool = true; m_canvas->hand = false; m_canvas->setCursor(Qt::CrossCursor); });
    toolbar->addStretch();
    m_tools->button(0)->setChecked(true);

    // Options
    auto* brushBox = new QGroupBox("Brush Tool Options", this);
    auto* bf = new QFormLayout(brushBox);
    bf->addRow("Size:", m_size);
    bf->addRow("Density:", m_density);
    bf->addRow("Pressure:", m_pressure);
    bf->addRow("Rate:", m_rate);
    bf->addRow(m_stylus);
    auto* maskBox = new QGroupBox("Mask Options", this);
    auto* ml = new QVBoxLayout(maskBox);
    ml->addWidget(m_showMask);
    auto* maskBtns = new QHBoxLayout;
    auto* none = new QPushButton("None", this);
    auto* all = new QPushButton("Mask All", this);
    auto* inv = new QPushButton("Invert All", this);
    maskBtns->addWidget(none);
    maskBtns->addWidget(all);
    maskBtns->addWidget(inv);
    ml->addLayout(maskBtns);
    connect(none, &QPushButton::clicked, this, [this] { std::fill(m_canvas->field.frozen.begin(), m_canvas->field.frozen.end(), 0.f); m_canvas->update(); });
    connect(all, &QPushButton::clicked, this, [this] { std::fill(m_canvas->field.frozen.begin(), m_canvas->field.frozen.end(), 1.f); m_canvas->update(); });
    connect(inv, &QPushButton::clicked, this, [this] { for (float& v : m_canvas->field.frozen) v = 1 - v; m_canvas->update(); });
    auto* viewBox = new QGroupBox("View Options", this);
    auto* vl = new QVBoxLayout(viewBox);
    vl->addWidget(m_showMesh);
    m_zoom = new QComboBox(this);
    m_zoom->addItems({"Fit in View", "25%", "50%", "100%", "200%", "400%"});
    vl->addWidget(m_zoom);
    connect(m_zoom, qOverload<int>(&QComboBox::activated), this, [this](int i) {
        static const double z[] = {0, 0.25, 0.5, 1, 2, 4};
        if (i == 0)
            m_canvas->fit();
        else
            m_canvas->setZoom(z[i]);
    });
    connect(m_showMask, &QCheckBox::toggled, m_canvas, qOverload<>(&QWidget::update));
    connect(m_showMesh, &QCheckBox::toggled, m_canvas, qOverload<>(&QWidget::update));
    auto* recBox = new QGroupBox("Reconstruct Options", this);
    auto* rl = new QVBoxLayout(recBox);
    auto* restore = new QPushButton("Restore All", this);
    rl->addWidget(restore);
    connect(restore, &QPushButton::clicked, this, [this] {
        for (size_t i = 0; i < m_canvas->field.frozen.size(); ++i)
            if (m_canvas->field.frozen[i] < 0.5f)
                m_canvas->field.d[i * 2] = m_canvas->field.d[i * 2 + 1] = 0.f;
        m_canvas->refreshAll();
    });
    auto* side = new QVBoxLayout;
    side->addWidget(brushBox);
    side->addWidget(recBox);
    side->addWidget(maskBox);
    side->addWidget(viewBox);
    side->addStretch();
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    side->addWidget(buttons);
    auto* sideW = new QWidget(this);
    sideW->setLayout(side);
    sideW->setFixedWidth(280);

    auto* lay = new QHBoxLayout(this);
    lay->addLayout(toolbar);
    lay->addWidget(m_canvas, 1);
    lay->addWidget(sideW);
    resize(1200, 780);
    m_canvas->setFocus();
}

void LiquifyDialog::setTool(Liquify::Tool t)
{
    m_canvas->tool = t;
    m_canvas->hand = false;
    m_canvas->zoomTool = false;
    m_canvas->unsetCursor();
}

void LiquifyDialog::keyPressEvent(QKeyEvent* e)
{
    // [ and ] change the brush size, like everywhere else.
    if (e->key() == Qt::Key_BracketLeft || e->key() == Qt::Key_BracketRight) {
        const int v = m_size->value();
        const int stepv = std::max(1, v / 10);
        m_size->setValue(e->key() == Qt::Key_BracketLeft ? v - stepv : v + stepv);
        m_canvas->update();
        return;
    }
    QDialog::keyPressEvent(e);
}

QJsonObject LiquifyDialog::params() const
{
    return QJsonObject{{"field", m_canvas->field.toJson()}};
}
