#include "dialogs/VanishingPointDialog.h"

#include "FilterUtil.h"

#include <QApplication>
#include <QButtonGroup>
#include <QClipboard>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSpinBox>
#include <QToolButton>
#include <QTransform>
#include <QVBoxLayout>

#include <cmath>

namespace {
enum VPTool { CreatePlane = 0, EditPlane = 1, Stamp = 2, Move = 3 };
}

class VPCanvas : public QWidget
{
public:
    VPCanvas(VanishingPointDialog* dlg, const QImage& img)
        : QWidget(dlg), m_dlg(dlg), m_img(img.convertToFormat(QImage::Format_ARGB32_Premultiplied))
    {
        setMinimumSize(640, 480);
        setMouseTracking(true);
        setFocusPolicy(Qt::StrongFocus);
    }

    QImage image() const
    {
        if (m_paste.isNull())
            return m_img;
        QImage out = m_img.copy();
        drawPaste(out);
        return out;
    }
    int tool = CreatePlane;
    QPolygonF quad;        // plane corners (image coordinates), 4 when complete
    QImage m_paste;        // floating pasted image (until committed)
    QPointF pastePos;      // top-left in plane units
    void startPaste(const QImage& img)
    {
        commitPaste();
        if (!planeOk()) {
            m_dlg->m_hint->setText("Make a plane first (Create Plane tool: click four corners), then paste.");
            return;
        }
        m_paste = img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        pastePos = QPointF(0, 0);
        m_dlg->m_tools->button(Move)->setChecked(true);
        tool = Move;
        m_dlg->m_hint->setText("Drag the pasted image across the plane; change Paste Size to scale it. Switch tools to keep it.");
        update();
    }
    void commitPaste()
    {
        if (m_paste.isNull())
            return;
        drawPaste(m_img);
        m_paste = QImage();
        update();
    }

protected:
    // ---- plane maths: plane units are roughly pixels along the plane's edges
    bool planeOk() const
    {
        QTransform t;
        return quad.size() == 4 && QTransform::squareToQuad(quad, t);
    }
    QSizeF planeSize() const
    {
        auto len = [](QPointF a, QPointF b) { return std::hypot(a.x() - b.x(), a.y() - b.y()); };
        return QSizeF((len(quad[0], quad[1]) + len(quad[3], quad[2])) / 2, (len(quad[0], quad[3]) + len(quad[1], quad[2])) / 2);
    }
    // plane units -> image
    QTransform planeToImage() const
    {
        QTransform sq;
        QTransform::squareToQuad(quad, sq);
        const QSizeF s = planeSize();
        return QTransform::fromScale(1 / s.width(), 1 / s.height()) * sq;
    }

    void drawPaste(QImage& target) const
    {
        const QTransform t = planeToImage();
        const double k = m_dlg->m_pasteSize->value() / 100.0;
        const QTransform placed = QTransform::fromScale(k, k) * QTransform::fromTranslate(pastePos.x(), pastePos.y()) * t;
        QPainter p(&target);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.setRenderHint(QPainter::Antialiasing);
        p.setTransform(placed);
        // Only inside the plane, like the familiar tool.
        QPainterPath clip;
        clip.addPolygon(t.inverted().map(quad));
        p.setClipPath(QTransform::fromScale(1 / k, 1 / k).map(QTransform::fromTranslate(-pastePos.x(), -pastePos.y()).map(clip)));
        p.drawImage(0, 0, m_paste);
    }

    // ---- stamp: copies within the plane from the source point
    void stampAt(const QPointF& imgPos)
    {
        if (!planeOk() || !m_hasSource)
            return;
        const QTransform t = planeToImage();
        const QTransform inv = t.inverted();
        const QPointF p = inv.map(imgPos);
        const double r = m_dlg->m_brush->value() / 2.0;
        const double hard = m_dlg->m_hardness->value() / 100.0;
        // Brush circle in plane units, projected into the image.
        QPolygonF circle;
        for (int i = 0; i < 24; ++i)
            circle << t.map(p + QPointF(std::cos(i * 0.2618) * r, std::sin(i * 0.2618) * r));
        const QRect box = circle.boundingRect().toAlignedRect().adjusted(-1, -1, 1, 1) & m_img.rect();
        const QImage& src = m_strokeBase;
        for (int y = box.top(); y <= box.bottom(); ++y) {
            QRgb* o = reinterpret_cast<QRgb*>(m_img.scanLine(y));
            for (int x = box.left(); x <= box.right(); ++x) {
                const QPointF q = inv.map(QPointF(x + 0.5, y + 0.5));
                const double d = std::hypot(q.x() - p.x(), q.y() - p.y()) / r;
                if (d >= 1)
                    continue;
                const double w = d < hard ? 1.0 : 1.0 - (d - hard) / std::max(1e-6, 1 - hard);
                const QPointF sImg = t.map(q + m_cloneOffset);
                const int sx = int(sImg.x()), sy = int(sImg.y());
                if (sx < 0 || sy < 0 || sx >= src.width() || sy >= src.height())
                    continue;
                const QRgb s = src.pixel(sx, sy);
                const int a = int(w * 255);
                o[x] = qRgba((qRed(s) * a + qRed(o[x]) * (255 - a)) / 255, (qGreen(s) * a + qGreen(o[x]) * (255 - a)) / 255,
                             (qBlue(s) * a + qBlue(o[x]) * (255 - a)) / 255, (qAlpha(s) * a + qAlpha(o[x]) * (255 - a)) / 255);
            }
        }
        update();
    }

    // ---- view
    double scale() const { return std::min((width() - 20.0) / m_img.width(), (height() - 20.0) / m_img.height()) * m_zoom; }
    QPointF origin() const { return QPointF((width() - m_img.width() * scale()) / 2, (height() - m_img.height() * scale()) / 2) + m_pan; }
    QPointF toView(const QPointF& p) const { return origin() + p * scale(); }
    QPointF toImg(const QPointF& v) const { return (v - origin()) / scale(); }

    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.fillRect(rect(), QColor(50, 50, 50));
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        const QRectF target(origin(), QSizeF(m_img.size()) * scale());
        p.drawImage(target, m_paste.isNull() ? m_img : image());
        p.setRenderHint(QPainter::Antialiasing);
        // Plane outline and grid.
        if (!quad.isEmpty()) {
            QPolygonF v;
            for (const QPointF& q : quad)
                v << toView(q);
            const bool ok = planeOk();
            p.setPen(QPen(ok ? QColor(60, 140, 255) : QColor(230, 60, 60), 1.5));
            if (quad.size() == 4)
                p.drawPolygon(v);
            else
                p.drawPolyline(v);
            if (ok) {
                const QTransform t = planeToImage();
                const QSizeF s = planeSize();
                const double g = std::max(4, m_dlg->m_grid->value());
                p.setPen(QPen(QColor(60, 140, 255, 140), 0.8));
                for (double u = g; u < s.width(); u += g)
                    p.drawLine(toView(t.map(QPointF(u, 0))), toView(t.map(QPointF(u, s.height()))));
                for (double w = g; w < s.height(); w += g)
                    p.drawLine(toView(t.map(QPointF(0, w))), toView(t.map(QPointF(s.width(), w))));
            }
            p.setPen(QPen(Qt::black, 1));
            p.setBrush(Qt::white);
            for (const QPointF& c : v)
                p.drawRect(QRectF(c - QPointF(4, 4), QSizeF(8, 8)));
        }
        // Brush outline (in perspective).
        if (tool == Stamp && planeOk() && underMouse()) {
            const QTransform t = planeToImage();
            const QPointF c = t.inverted().map(toImg(m_mouse));
            const double r = m_dlg->m_brush->value() / 2.0;
            QPolygonF circle;
            for (int i = 0; i <= 36; ++i)
                circle << toView(t.map(c + QPointF(std::cos(i * 0.1745) * r, std::sin(i * 0.1745) * r)));
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(Qt::white, 1));
            p.drawPolyline(circle);
            if (m_hasSource) {
                p.setPen(QPen(Qt::white, 1, Qt::DashLine));
                const QPointF s = toView(t.map(m_source));
                p.drawLine(s - QPointF(6, 0), s + QPointF(6, 0));
                p.drawLine(s - QPointF(0, 6), s + QPointF(0, 6));
            }
        }
    }
    int cornerAt(const QPointF& view) const
    {
        for (int i = 0; i < quad.size(); ++i) {
            const QPointF d = toView(quad[i]) - view;
            if (std::abs(d.x()) <= 6 && std::abs(d.y()) <= 6)
                return i;
        }
        return -1;
    }
    void mousePressEvent(QMouseEvent* e) override
    {
        m_mouse = e->position();
        const QPointF ip = toImg(e->position());
        if (e->button() == Qt::MiddleButton || m_space) {
            m_panning = true;
            return;
        }
        switch (tool) {
        case CreatePlane:
            if (quad.size() >= 4)
                quad.clear();
            quad << ip;
            if (quad.size() == 4) {
                if (!planeOk())
                    m_dlg->m_hint->setText("That plane isn't valid (red). Drag its corners with Edit Plane until it turns blue.");
                else
                    m_dlg->m_hint->setText("Plane ready. Use the Stamp tool (Alt-click a source) or paste an image into it.");
                m_dlg->m_tools->button(EditPlane)->setChecked(true);
                tool = EditPlane;
            }
            break;
        case EditPlane:
            m_corner = cornerAt(e->position());
            break;
        case Stamp:
            if (!planeOk())
                break;
            if (e->modifiers() & Qt::AltModifier) {
                m_source = planeToImage().inverted().map(ip);
                m_hasSource = true;
                m_firstStroke = true;
                break;
            }
            if (!m_hasSource) {
                m_dlg->m_hint->setText("Alt-click to choose where to copy from first.");
                break;
            }
            m_strokeBase = m_img.copy();
            {
                const QPointF pp = planeToImage().inverted().map(ip);
                if (m_firstStroke) {
                    m_cloneOffset = m_source - pp;
                    m_firstStroke = false;
                }
            }
            m_painting = true;
            m_lastStamp = ip;
            stampAt(ip);
            break;
        case Move:
            m_dragStart = planeOk() ? planeToImage().inverted().map(ip) : ip;
            m_dragPos = pastePos;
            break;
        }
        update();
    }
    void mouseMoveEvent(QMouseEvent* e) override
    {
        const QPointF prev = m_mouse;
        m_mouse = e->position();
        const QPointF ip = toImg(e->position());
        if (m_panning) {
            m_pan += m_mouse - prev;
            update();
            return;
        }
        if (e->buttons() & Qt::LeftButton) {
            if (tool == EditPlane && m_corner >= 0) {
                quad[m_corner] = ip;
            } else if (tool == Stamp && m_painting) {
                const double spacing = std::max(1.0, m_dlg->m_brush->value() * 0.15 / scale() * 0.5);
                const QPointF d = ip - m_lastStamp;
                const int n = int(std::hypot(d.x(), d.y()) / spacing);
                for (int i = 1; i <= n; ++i)
                    stampAt(m_lastStamp + d * double(i) / n);
                if (n > 0)
                    m_lastStamp = ip;
            } else if (tool == Move && !m_paste.isNull() && planeOk()) {
                pastePos = m_dragPos + (planeToImage().inverted().map(ip) - m_dragStart);
            }
        }
        update();
    }
    void mouseReleaseEvent(QMouseEvent*) override
    {
        m_panning = false;
        m_painting = false;
        m_corner = -1;
    }
    void wheelEvent(QWheelEvent* e) override
    {
        m_zoom = std::clamp(m_zoom * (e->angleDelta().y() > 0 ? 1.2 : 1 / 1.2), 0.2, 20.0);
        update();
    }
    void keyPressEvent(QKeyEvent* e) override
    {
        if (e->key() == Qt::Key_Space)
            m_space = true;
        else if (e->key() == Qt::Key_Backspace || e->key() == Qt::Key_Delete) {
            quad.clear();
            update();
        } else
            QWidget::keyPressEvent(e);
    }
    void keyReleaseEvent(QKeyEvent* e) override
    {
        if (e->key() == Qt::Key_Space)
            m_space = false;
        QWidget::keyReleaseEvent(e);
    }
    void leaveEvent(QEvent*) override { update(); }

private:
    VanishingPointDialog* m_dlg;
    QImage m_img, m_strokeBase;
    QPointF m_mouse, m_pan, m_lastStamp, m_dragStart, m_dragPos;
    QPointF m_source, m_cloneOffset;
    double m_zoom = 1;
    int m_corner = -1;
    bool m_hasSource = false, m_firstStroke = true, m_painting = false, m_panning = false, m_space = false;
};

VanishingPointDialog::VanishingPointDialog(const QImage& image, QWidget* parent)
    : QDialog(parent)
{
    setWindowTitle("Vanishing Point");
    setSizeGripEnabled(true);
    m_grid = new QSpinBox(this);
    m_grid->setRange(4, 1000);
    m_grid->setValue(50);
    m_grid->setSuffix(" px");
    m_brush = new QSpinBox(this);
    m_brush->setRange(1, 2000);
    m_brush->setValue(60);
    m_brush->setSuffix(" px");
    m_hardness = new QSpinBox(this);
    m_hardness->setRange(0, 100);
    m_hardness->setValue(50);
    m_hardness->setSuffix(" %");
    m_pasteSize = new QSpinBox(this);
    m_pasteSize->setRange(1, 1000);
    m_pasteSize->setValue(100);
    m_pasteSize->setSuffix(" %");
    m_hint = new QLabel("Create Plane: click the four corners of a flat surface in the photo (a wall, floor, box side).", this);
    m_hint->setWordWrap(true);
    m_canvas = new VPCanvas(this, image);

    m_tools = new QButtonGroup(this);
    auto* toolCol = new QVBoxLayout;
    const char* names[] = {"Create Plane (C)", "Edit Plane (V)", "Stamp (S)", "Move Paste (M)"};
    const char* labels[] = {"Create Plane", "Edit Plane", "Stamp", "Move Paste"};
    const char* keys[] = {"C", "V", "S", "M"};
    for (int i = 0; i < 4; ++i) {
        auto* b = new QToolButton(this);
        b->setText(labels[i]);
        b->setToolTip(names[i]);
        b->setCheckable(true);
        b->setShortcut(QKeySequence(keys[i]));
        b->setToolButtonStyle(Qt::ToolButtonTextOnly);
        b->setMinimumWidth(110);
        m_tools->addButton(b, i);
        toolCol->addWidget(b);
    }
    m_tools->button(0)->setChecked(true);
    connect(m_tools, &QButtonGroup::idClicked, this, [this](int id) {
        if (id != Move)
            m_canvas->commitPaste();
        m_canvas->tool = id;
        if (id == Stamp)
            m_hint->setText("Alt-click to set the source, then paint: copies follow the plane's perspective.");
        m_canvas->update();
    });
    auto* paste = new QPushButton("Paste", this);
    paste->setToolTip("Paste the clipboard image into the plane (Ctrl+V)");
    paste->setShortcut(QKeySequence("Ctrl+V"));
    connect(paste, &QPushButton::clicked, this, [this] {
        const QImage img = QApplication::clipboard()->image();
        if (img.isNull()) {
            m_hint->setText("The clipboard has no image. Copy something first (Ctrl+C) before opening Vanishing Point.");
            return;
        }
        m_canvas->startPaste(img);
    });
    toolCol->addWidget(paste);
    toolCol->addStretch();

    auto* opts = new QFormLayout;
    opts->addRow("Grid Size:", m_grid);
    opts->addRow("Brush Diameter:", m_brush);
    opts->addRow("Hardness:", m_hardness);
    opts->addRow("Paste Size:", m_pasteSize);
    connect(m_grid, qOverload<int>(&QSpinBox::valueChanged), m_canvas, qOverload<>(&QWidget::update));
    connect(m_pasteSize, qOverload<int>(&QSpinBox::valueChanged), m_canvas, qOverload<>(&QWidget::update));
    toolCol->addLayout(opts);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto* mid = new QHBoxLayout;
    mid->addLayout(toolCol);
    mid->addWidget(m_canvas, 1);
    auto* lay = new QVBoxLayout(this);
    lay->addWidget(m_hint);
    lay->addLayout(mid, 1);
    lay->addWidget(buttons);
    resize(1150, 780);
}

QImage VanishingPointDialog::result() const
{
    return m_canvas->image();
}
