#include "dialogs/PerspectiveWarpDialog.h"

#include <QButtonGroup>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPolygonF>
#include <QPushButton>
#include <QRadioButton>
#include <QTransform>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace {

QPolygonF quad(const std::vector<QPointF>& pts, const std::array<int, 4>& q)
{
    return QPolygonF({pts[size_t(q[0])], pts[size_t(q[1])], pts[size_t(q[2])], pts[size_t(q[3])]});
}

QRgb sample(const QImage& img, double x, double y)
{
    x -= 0.5;
    y -= 0.5;
    const int x0 = int(std::floor(x)), y0 = int(std::floor(y));
    const double fx = x - x0, fy = y - y0;
    auto px = [&](int xx, int yy) -> QRgb {
        if (xx < 0 || yy < 0 || xx >= img.width() || yy >= img.height())
            return 0;
        return reinterpret_cast<const QRgb*>(img.constScanLine(yy))[xx];
    };
    const QRgb a = px(x0, y0), b = px(x0 + 1, y0), c = px(x0, y0 + 1), d = px(x0 + 1, y0 + 1);
    auto mix = [&](int sh) {
        const double v = ((a >> sh & 255) * (1 - fx) + (b >> sh & 255) * fx) * (1 - fy) +
                         ((c >> sh & 255) * (1 - fx) + (d >> sh & 255) * fx) * fy;
        return quint32(std::clamp(int(v + 0.5), 0, 255)) << sh;
    };
    return mix(24) | mix(16) | mix(8) | mix(0);
}

} // namespace

QImage PerspectiveWarpDialog::render(const QImage& src, const State& s, double scale)
{
    const QSize outSize(std::max(1, int(src.width() * scale)), std::max(1, int(src.height() * scale)));
    QImage out(outSize, QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    if (s.planes.empty())
        return out;
    // One inverse mapping (warped corners -> layout corners) per plane.
    std::vector<QTransform> inv(s.planes.size());
    std::vector<QPolygonF> dst(s.planes.size());
    std::vector<QPointF> centre(s.planes.size());
    for (size_t i = 0; i < s.planes.size(); ++i) {
        dst[i] = quad(s.warp, s.planes[i]);
        QTransform::quadToQuad(dst[i], quad(s.layout, s.planes[i]), inv[i]);
        centre[i] = (dst[i][0] + dst[i][1] + dst[i][2] + dst[i][3]) / 4;
    }
    for (int y = 0; y < outSize.height(); ++y) {
        QRgb* o = reinterpret_cast<QRgb*>(out.scanLine(y));
        for (int x = 0; x < outSize.width(); ++x) {
            const QPointF p((x + 0.5) / scale, (y + 0.5) / scale);
            size_t k = 0;
            bool inside = false;
            for (size_t i = 0; i < dst.size() && !inside; ++i)
                if (dst[i].containsPoint(p, Qt::OddEvenFill)) {
                    k = i;
                    inside = true;
                }
            if (!inside) {
                double best = 1e18;
                for (size_t i = 0; i < dst.size(); ++i) {
                    const QPointF d = p - centre[i];
                    const double dd = d.x() * d.x() + d.y() * d.y();
                    if (dd < best) {
                        best = dd;
                        k = i;
                    }
                }
            }
            const QPointF sp = inv[k].map(p);
            o[x] = sample(src, sp.x(), sp.y());
        }
    }
    return out;
}

class PWCanvas : public QWidget
{
public:
    PWCanvas(PerspectiveWarpDialog* dlg)
        : QWidget(dlg)
        , m_dlg(dlg)
    {
        setMinimumSize(640, 440);
        setMouseTracking(true);
        m_preview = dlg->m_image.scaled(QSize(900, 700), Qt::KeepAspectRatio, Qt::SmoothTransformation)
                        .convertToFormat(QImage::Format_ARGB32_Premultiplied);
    }
    void refresh()
    {
        auto& s = m_dlg->m_state;
        if (s.warping)
            m_rendered = PerspectiveWarpDialog::render(m_preview, scaled(s), 1.0);
        update();
    }

protected:
    PerspectiveWarpDialog::State scaled(const PerspectiveWarpDialog::State& s) const
    {
        PerspectiveWarpDialog::State t = s;
        const double k = double(m_preview.width()) / m_dlg->m_image.width();
        for (auto* v : {&t.layout, &t.warp})
            for (QPointF& p : *v)
                p *= k;
        return t;
    }
    double viewScale() const
    {
        return std::min(double(width() - 20) / m_dlg->m_image.width(), double(height() - 20) / m_dlg->m_image.height());
    }
    QPointF origin() const
    {
        const double s = viewScale();
        return QPointF((width() - m_dlg->m_image.width() * s) / 2, (height() - m_dlg->m_image.height() * s) / 2);
    }
    QPointF toView(const QPointF& p) const { return origin() + p * viewScale(); }
    QPointF toImage(const QPointF& p) const { return (p - origin()) / viewScale(); }
    std::vector<QPointF>& points() { return m_dlg->m_state.warping ? m_dlg->m_state.warp : m_dlg->m_state.layout; }

    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.fillRect(rect(), QColor(0x28, 0x28, 0x28));
        const auto& s = m_dlg->m_state;
        const double vs = viewScale();
        const QRectF target(origin(), QSizeF(m_dlg->m_image.width() * vs, m_dlg->m_image.height() * vs));
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawImage(target, s.warping ? m_rendered : m_preview);
        p.setRenderHint(QPainter::Antialiasing);
        const auto& pts = s.warping ? s.warp : s.layout;
        for (const auto& q : s.planes) {
            QPolygonF poly;
            for (int i : q)
                poly << toView(pts[size_t(i)]);
            p.setPen(QPen(QColor(0x4d, 0xa3, 0xff), 1.5));
            p.setBrush(s.warping ? Qt::NoBrush : QBrush(QColor(0x4d, 0xa3, 0xff, 40)));
            p.drawPolygon(poly);
            if (!s.warping) {
                // Grid lines across the plane help line it up with the picture.
                QTransform t;
                if (QTransform::quadToQuad(QPolygonF({QPointF(0, 0), QPointF(1, 0), QPointF(1, 1), QPointF(0, 1)}), poly, t)) {
                    p.setPen(QPen(QColor(0x4d, 0xa3, 0xff, 110), 1));
                    for (int i = 1; i < 4; ++i) {
                        p.drawLine(t.map(QPointF(i / 4.0, 0)), t.map(QPointF(i / 4.0, 1)));
                        p.drawLine(t.map(QPointF(0, i / 4.0)), t.map(QPointF(1, i / 4.0)));
                    }
                }
            }
        }
        p.setPen(QPen(Qt::black, 1));
        p.setBrush(Qt::white);
        for (size_t i = 0; i < pts.size(); ++i) {
            const QPointF v = toView(pts[i]);
            p.drawEllipse(v, int(i) == m_hover ? 6 : 4.5, int(i) == m_hover ? 6 : 4.5);
        }
    }
    int hit(const QPointF& v)
    {
        const auto& pts = points();
        for (size_t i = 0; i < pts.size(); ++i)
            if (QLineF(toView(pts[i]), v).length() <= 8)
                return int(i);
        return -1;
    }
    void mousePressEvent(QMouseEvent* e) override
    {
        m_drag = hit(e->position());
        m_last = toImage(e->position());
        auto& s = m_dlg->m_state;
        if (m_drag < 0 && !s.warping && s.planes.empty()) {
            // First drag in Layout draws a plane.
            const QPointF a = m_last;
            s.layout = {a, a, a, a};
            s.planes = {{0, 1, 2, 3}};
            m_drawing = true;
        }
    }
    void mouseMoveEvent(QMouseEvent* e) override
    {
        const QPointF ip = toImage(e->position());
        auto& s = m_dlg->m_state;
        if (m_drawing) {
            const QPointF a = s.layout[0];
            s.layout = {a, QPointF(ip.x(), a.y()), ip, QPointF(a.x(), ip.y())};
            s.warp = s.layout;
            update();
            return;
        }
        if (m_drag >= 0 && (e->buttons() & Qt::LeftButton)) {
            QPointF np = ip;
            if (e->modifiers() & Qt::ShiftModifier) {
                // Shift keeps the move straight across or straight down.
                const QPointF d = ip - m_last;
                np = std::fabs(d.x()) > std::fabs(d.y()) ? QPointF(ip.x(), m_last.y()) : QPointF(m_last.x(), ip.y());
            }
            points()[size_t(m_drag)] = np;
            if (!s.warping)
                s.warp = s.layout;
            refresh();
            return;
        }
        const int h = hit(e->position());
        if (h != m_hover) {
            m_hover = h;
            setCursor(h >= 0 ? Qt::SizeAllCursor : Qt::CrossCursor);
            update();
        }
    }
    void mouseReleaseEvent(QMouseEvent*) override
    {
        auto& s = m_dlg->m_state;
        if (m_drawing) {
            m_drawing = false;
            const QRectF r = QPolygonF(QVector<QPointF>(s.layout.begin(), s.layout.end())).boundingRect();
            if (r.width() < 4 || r.height() < 4) {
                s.layout.clear();
                s.planes.clear();
            }
            s.warp = s.layout;
        }
        m_drag = -1;
        update();
    }

private:
    PerspectiveWarpDialog* m_dlg;
    QImage m_preview, m_rendered;
    int m_drag = -1, m_hover = -1;
    bool m_drawing = false;
    QPointF m_last;
};

PerspectiveWarpDialog::PerspectiveWarpDialog(const QImage& image, QWidget* parent)
    : QDialog(parent)
    , m_image(image.convertToFormat(QImage::Format_ARGB32_Premultiplied))
{
    setWindowTitle("Perspective Warp");
    m_layout = new QRadioButton("Layout", this);
    m_warp = new QRadioButton("Warp", this);
    m_layout->setChecked(true);
    auto* add = new QPushButton("Add Plane", this);
    add->setToolTip("Adds a second plane joined to the right edge of the first, for corners of buildings and boxes");
    auto* vert = new QPushButton("Straighten Verticals", this);
    auto* horiz = new QPushButton("Level Horizontals", this);
    auto* reset = new QPushButton("Reset", this);
    m_hint = new QLabel(this);
    m_canvas = new PWCanvas(this);
    auto updateHint = [this] {
        m_hint->setText(m_state.warping ? "Drag the corner pins to change the perspective. Shift keeps a pin moving straight."
                                        : "Draw a plane over a flat surface, then drag its corners to line them up with edges "
                                          "in the picture. Then choose Warp.");
    };
    updateHint();
    connect(m_warp, &QRadioButton::toggled, this, [this, updateHint](bool on) {
        m_state.warping = on;
        updateHint();
        m_canvas->refresh();
    });
    connect(add, &QPushButton::clicked, this, [this] {
        if (m_state.planes.size() != 1)
            return;
        auto& L = m_state.layout;
        const QPointF w = L[1] - L[0];
        L.push_back(L[1] + w);
        L.push_back(L[2] + w);
        m_state.planes.push_back({1, 4, 5, 2});
        auto& W = m_state.warp;
        const QPointF ww = W[1] - W[0];
        W.push_back(W[1] + ww);
        W.push_back(W[2] + ww);
        m_canvas->refresh();
    });
    connect(vert, &QPushButton::clicked, this, [this] { straighten(true); });
    connect(horiz, &QPushButton::clicked, this, [this] { straighten(false); });
    connect(reset, &QPushButton::clicked, this, [this] {
        m_state.warp = m_state.layout;
        m_canvas->refresh();
    });
    auto* top = new QHBoxLayout;
    top->addWidget(m_layout);
    top->addWidget(m_warp);
    top->addSpacing(16);
    top->addWidget(add);
    top->addWidget(vert);
    top->addWidget(horiz);
    top->addWidget(reset);
    top->addStretch();
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto* lay = new QVBoxLayout(this);
    lay->addLayout(top);
    lay->addWidget(m_hint);
    lay->addWidget(m_canvas, 1);
    lay->addWidget(buttons);
    resize(980, 760);
}

void PerspectiveWarpDialog::straighten(bool vertical)
{
    if (m_state.planes.empty())
        return;
    m_warp->setChecked(true);
    auto& W = m_state.warp;
    for (const auto& q : m_state.planes) {
        // Pairs of corners that should line up: left and right edges (vertical) or top and bottom (horizontal).
        const std::array<std::pair<int, int>, 2> pairs = vertical ? std::array<std::pair<int, int>, 2>{{{q[0], q[3]}, {q[1], q[2]}}}
                                                                  : std::array<std::pair<int, int>, 2>{{{q[0], q[1]}, {q[3], q[2]}}};
        for (const auto& pr : pairs) {
            QPointF& a = W[size_t(pr.first)];
            QPointF& b = W[size_t(pr.second)];
            if (vertical) {
                const double x = (a.x() + b.x()) / 2;
                a.setX(x);
                b.setX(x);
            } else {
                const double y = (a.y() + b.y()) / 2;
                a.setY(y);
                b.setY(y);
            }
        }
    }
    m_canvas->refresh();
}

QImage PerspectiveWarpDialog::result() const
{
    if (m_state.planes.empty())
        return m_image;
    return render(m_image, m_state, 1.0);
}
