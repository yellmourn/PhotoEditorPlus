#include "dialogs/PoseDialog.h"

#include "looks/Look.h"

#include <QApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QShortcut>
#include <QWheelEvent>

#include <cmath>

using PoseFigure::Scene;
using Render3d::V3;

namespace {
const double kDegree = std::acos(-1.0) / 180;
}

// ------------------------------------------------------------------ the view

PoseView::PoseView(PoseDialog* dialog, const QImage& behind)
    : QWidget(dialog)
    , m_dialog(dialog)
    , m_behind(behind)
{
    setMouseTracking(true);
    setMinimumSize(420, 420);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

void PoseView::show(const QImage& figure)
{
    m_figure = figure;
    update();
}

QRect PoseView::frame() const
{
    const QSize s = m_behind.size().scaled(size() - QSize(24, 24), Qt::KeepAspectRatio);
    return {QPoint((width() - s.width()) / 2, (height() - s.height()) / 2), s};
}

QPointF PoseView::dot(int joint) const
{
    const Scene s = m_dialog->scene();
    const QRect f = frame();
    return PoseFigure::project(s, PoseFigure::joints(s.pose, s.build)[size_t(joint)], f.size()) + f.topLeft();
}

int PoseView::jointAt(const QPointF& p) const
{
    const Scene s = m_dialog->scene();
    if (s.handOnly)
        return -1;
    const QRect f = frame();
    const auto all = PoseFigure::joints(s.pose, s.build);
    int best = -1;
    float front = 1e9f;
    for (int j = 0; j < PoseFigure::JointCount; ++j) {
        float z = 0;
        const QPointF at = PoseFigure::project(s, all[size_t(j)], f.size(), &z) + f.topLeft();
        if (std::hypot(at.x() - p.x(), at.y() - p.y()) < 11 && z < front) {
            front = z;
            best = j;
        }
    }
    return best;
}

void PoseView::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.fillRect(rect(), Look::ui(QColor(38, 38, 38)));
    const QRect f = frame();
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    p.fillRect(f, QColor(238, 238, 238));
    p.setOpacity(0.55); // the picture stands back a little
    p.drawImage(f, m_behind);
    p.setOpacity(1);
    if (!m_figure.isNull())
        p.drawImage(f, m_figure);
    const Scene s = m_dialog->scene();
    if (s.handOnly)
        return;
    p.setRenderHint(QPainter::Antialiasing);
    const auto all = PoseFigure::joints(s.pose, s.build);
    for (int j = 0; j < PoseFigure::JointCount; ++j) {
        const QPointF at = PoseFigure::project(s, all[size_t(j)], f.size()) + f.topLeft();
        const bool on = j == m_drag || (m_drag < 0 && j == m_hover), chosen = j == m_selected;
        const double r = on ? 7 : 5;
        p.setPen(QPen(QColor(0, 0, 0, 170), 1.4));
        p.setBrush(chosen ? QColor(0xff, 0x8a, 0x3d) : on ? QColor(0xff, 0xd8, 0x5c) : QColor(0x3d, 0xa5, 0xff, 215));
        p.drawEllipse(at, r, r);
    }
}

void PoseView::mousePressEvent(QMouseEvent* e)
{
    m_last = e->position();
    if (e->button() == Qt::MiddleButton || e->button() == Qt::RightButton) {
        m_mode = Pan;
        return;
    }
    if (e->button() != Qt::LeftButton)
        return;
    m_drag = jointAt(e->position());
    if (m_drag >= 0) {
        m_mode = Joint;
        m_selected = m_drag;
        m_grab = dot(m_drag) - e->position();
        m_dialog->joint(m_drag);
        m_dialog->begun();
    } else {
        m_mode = Orbit;
    }
    update();
}

void PoseView::mouseMoveEvent(QMouseEvent* e)
{
    const QPointF by = e->position() - m_last;
    if (m_mode == None) {
        const int j = jointAt(e->position());
        if (j != m_hover) {
            m_hover = j;
            setCursor(j >= 0 ? Qt::PointingHandCursor : Qt::OpenHandCursor);
            setToolTip(j >= 0 ? PoseFigure::jointName(j) : QString());
            update();
        }
        return;
    }
    m_last = e->position();
    const QRect f = frame();
    if (m_mode == Joint)
        m_dialog->dragJoint(m_drag, e->position() + m_grab - f.topLeft(), f.size(), e->modifiers() & Qt::ShiftModifier);
    else if (m_mode == Orbit && !(e->modifiers() & Qt::ShiftModifier))
        m_dialog->orbit(by.x(), by.y());
    else
        m_dialog->pan(by.x() / f.height(), by.y() / f.height());
    update();
}

void PoseView::mouseReleaseEvent(QMouseEvent*)
{
    if (m_mode == None)
        return;
    m_mode = None;
    m_drag = -1;
    m_dialog->settled();
    update();
}

void PoseView::wheelEvent(QWheelEvent* e)
{
    m_dialog->zoom(e->angleDelta().y() / 120.0);
    e->accept();
}

void PoseView::resizeEvent(QResizeEvent*) { m_dialog->settled(); }

void PoseView::leaveEvent(QEvent*)
{
    if (m_mode == None) {
        m_hover = -1;
        update();
    }
}

// ------------------------------------------------------------------ the window

PoseDialog::PoseDialog(const QImage& picture, const QSize& pixels, const QJsonObject& old, QWidget* parent)
    : PreviewDialog("Pose Figure", "pose", parent)
    , m_pixels(pixels)
{
    m_view = new PoseView(this, picture);
    useCanvas(m_view);
    resize(1120, 780);

    choice("what", "Draw:", {"Whole Figure", "Left Hand", "Right Hand"}, 0);
    choice("pose", "Pose:", PoseFigure::poseNames(), 1, "A pose to start from. Drag the dots to change it.");
    choice("body", "Body:", PoseFigure::buildNames(), 0);
    slider("heads", "Height", 35, 125, 100, "%", "100% = seven and a half heads high; small figures look like cartoons");
    slider("shoulders", "Shoulders", 60, 160, 100, "%");
    slider("waist", "Waist", 60, 180, 100, "%");
    slider("hips", "Hips", 60, 160, 100, "%");
    slider("bulk", "Thickness", 55, 170, 100, "%", "Of arms, legs and body");

    heading("Chosen joint");
    m_jointLabel = note("Drag a dot to pose the figure. Drag beside it to look from another side, the wheel zooms, the right button moves it.");
    slider("twist", "Turn", -180, 180, 0, "°", "Turns the chosen part about its own length");
    auto* row = new QWidget(this);
    auto* lay = new QHBoxLayout(row);
    lay->setContentsMargins(0, 0, 0, 0);
    auto add = [&](const QString& text, const QString& tip, const std::function<void()>& run) {
        auto* b = new QPushButton(text, row);
        b->setAutoDefault(false);
        b->setToolTip(tip);
        connect(b, &QPushButton::clicked, this, run);
        lay->addWidget(b);
    };
    add("Mirror", "Left becomes right", [this] {
        begun();
        m_pose = m_pose.mirrored();
        settled();
    });
    add("To the Ground", "Puts the lowest foot on the ground", [this] {
        begun();
        PoseFigure::toGround(m_pose, scene().build);
        settled();
    });
    add("Undo", "Takes back the last change of the pose (Ctrl+Z)", [this] { undo(); });
    widget(row);
    connect(new QShortcut(QKeySequence("Ctrl+Z"), this), &QShortcut::activated, this, [this] { undo(); });

    heading("Hands");
    choice("handL", "Left:", PoseFigure::handNames(), 0);
    choice("handR", "Right:", PoseFigure::handNames(), 0);
    choice("which", "Fingers of:", {"Both Hands", "Left Hand", "Right Hand"}, 0, "Which hand the sliders are for");
    static const char* const fingers[] = {"Thumb", "Index", "Middle", "Ring", "Little"};
    for (int i = 0; i < 5; ++i)
        slider(QString("f%1").arg(i), fingers[i], 0, 100, 20, "%", "0% = straight, 100% = closed");
    slider("spread", "Spread", 0, 100, 30, "%");

    heading("Look");
    choice("look", "Style:", {"Clay", "Two Tones", "Lines"}, 0);
    color("color", "Color:", QColor(0xd9, 0xc2, 0xa8));
    slider("line", "Line width", 30, 400, 100, "%");
    check("guides", "Guide lines around the body", true, "Lines that show which way each part is turned");
    check("ground", "Shadow on the ground", true);
    check("filled", "White inside (Lines)", true);
    heading("Light and camera");
    slider("lightX", "Light from the side", -180, 180, -40, "°");
    slider("lightY", "Light from above", -20, 90, 46, "°");
    slider("lens", "Wide angle", 0, 100, 25, "%", "0% = from far away, 100% = very close with strong perspective");
    button("View From the Front", "The camera straight in front, the whole figure in the picture", [this] {
        m_yaw = m_pitch = 0;
        fitView();
        settled();
    });

    changed = [this](const QString& key) {
        if (!m_ready)
            return;
        if (key == "pose") {
            usePose(int(num("pose")));
        } else if (key == "body") {
            const PoseFigure::Build b = PoseFigure::build(int(num("body")));
            setAll({{"heads", std::round(double(b.heads) / 7.5 * 100)}, {"shoulders", std::round(double(b.shoulders) * 100)}, {"waist", std::round(double(b.waist) * 100)},
                    {"hips", std::round(double(b.hips) * 100)}, {"bulk", std::round(double(b.bulk) * 100)}});
            PoseFigure::toGround(m_pose, scene().build);
        } else if (key == "heads") {
            PoseFigure::toGround(m_pose, scene().build);
        } else if (key == "twist") {
            const int now = int(num("twist"));
            if (now != m_twist && m_view->selected() >= 0) {
                if (m_twist == 0)
                    begun();
                PoseFigure::twist(m_pose, m_view->selected(), float((now - m_twist) * kDegree));
            }
            m_twist = now;
        } else if (key == "handL" || key == "handR") {
            begun();
            const int i = key == "handR";
            m_pose.fingers[i] = PoseFigure::hand(int(num(key)));
            if (int(num("which")) != 2 - i) // (both, or this one)
                setHands();
        } else if (key == "which" || key == "what") {
            setHands();
        } else if ((key.size() == 2 && key[0] == 'f') || key == "spread") {
            for (int i = 0; i < 2; ++i) {
                if (num("what") > 0 ? i != int(num("what")) - 1 : num("which") > 0 && i != int(num("which")) - 1)
                    continue;
                PoseFigure::Hand& h = m_pose.fingers[i];
                if (key == "spread")
                    h.spread = float(num("spread") / 100);
                else
                    h.curl[size_t(key[1].digitValue())] = float(num(key) / 100);
            }
        }
        m_view->update();
    };
    connect(this, &PreviewDialog::aboutToRender, this, [this] {
        const QRect f = m_view->frame();
        const bool quick = m_quick;
        const double ratio = quick ? 0.5 : std::min(2.0, m_view->devicePixelRatioF());
        const QSize size = f.size() * ratio;
        render = [s = scene(), size, quick](const QJsonObject&) { return size.isEmpty() ? QImage() : PoseFigure::render(s, size, quick); };
    });
    rendered = [this](const QImage& img) {
        m_view->show(img);
        if (m_quick && !(QApplication::mouseButtons() & (Qt::LeftButton | Qt::RightButton | Qt::MiddleButton))) {
            m_quick = false;
            again(150);
        }
    };
    m_pose = PoseFigure::pose(int(num("pose")), scene().build);
    finish("Place in Picture");
    if (!old.isEmpty()) {
        setAll(old.value("settings").toObject());
        m_pose = PoseFigure::Pose::fromJson(old.value("figure").toObject());
        const QJsonObject c = old.value("camera").toObject();
        m_yaw = c.value("yaw").toDouble();
        m_pitch = std::clamp(c.value("pitch").toDouble(), -89.0, 89.0);
        m_zoom = std::clamp(c.value("zoom").toDouble(1), 0.05, 20.0);
        m_panX = std::clamp(c.value("x").toDouble(), -10.0, 10.0);
        m_panY = std::clamp(c.value("y").toDouble(), -10.0, 10.0);
        m_shiftX = std::clamp(c.value("shiftX").toDouble(), -100.0, 100.0);
        m_shiftY = std::clamp(c.value("shiftY").toDouble(), -100.0, 100.0);
        m_magnify = std::clamp(c.value("magnify").toDouble(1), 0.01, 100.0);
    }
    m_ready = true;
    set("twist", 0);
    m_twist = 0;
    setHands();
}

Scene PoseDialog::scene() const
{
    Scene s;
    s.handOnly = num("what") > 0;
    s.rightHand = num("what") == 2;
    s.pose = m_pose;
    if (s.rightHand)
        s.pose.fingers[0] = m_pose.fingers[1];
    s.build = {float(num("heads") * 0.075), float(num("shoulders") / 100), float(num("hips") / 100), float(num("waist") / 100), 1.f, float(num("bulk") / 100)};
    s.yaw = float(m_yaw * kDegree);
    s.pitch = float(m_pitch * kDegree);
    s.zoom = float(m_zoom);
    s.panX = float(m_panX);
    s.panY = float(m_panY);
    s.shiftX = float(m_shiftX);
    s.shiftY = float(m_shiftY);
    s.magnify = float(m_magnify);
    s.lens = float(0.05 * std::pow(14.0, num("lens") / 100)); // equal steps look equal
    s.lightYaw = float((m_yaw + num("lightX")) * kDegree);
    s.lightPitch = float(num("lightY") * kDegree);
    s.look = int(num("look"));
    s.color = QColor(text("color"));
    s.line = float(num("line") / 100);
    s.guides = on("guides");
    s.ground = on("ground");
    s.filled = on("filled");
    return s;
}

QJsonObject PoseDialog::recipe() const
{
    QJsonObject v = values();
    v.remove("twist");
    return {{"kind", "pose"}, {"settings", v}, {"figure", m_pose.toJson()},
            {"camera", QJsonObject{{"yaw", m_yaw}, {"pitch", m_pitch}, {"zoom", m_zoom}, {"x", m_panX}, {"y", m_panY},
                                   {"shiftX", m_shiftX}, {"shiftY", m_shiftY}, {"magnify", m_magnify}}}};
}

QImage PoseDialog::result() const
{
    // Very large pictures: worked out smaller, then enlarged; smooth surfaces don't show it.
    const QSize size = std::max(m_pixels.width(), m_pixels.height()) > 3000 ? m_pixels.scaled(3000, 3000, Qt::KeepAspectRatio) : m_pixels;
    QImage img = PoseFigure::render(scene(), size, false);
    if (size != m_pixels)
        img = img.scaled(m_pixels, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_ARGB32_Premultiplied);
    return img;
}

void PoseDialog::setHands()
{
    const int i = num("what") > 0 ? int(num("what")) - 1 : num("which") == 2 ? 1 : 0;
    const PoseFigure::Hand h = m_pose.fingers[i];
    QJsonObject o{{"spread", std::round(double(h.spread) * 100)}};
    for (int k = 0; k < 5; ++k)
        o[QString("f%1").arg(k)] = std::round(double(std::max(0.f, h.curl[size_t(k)])) * 100);
    const bool ready = m_ready;
    m_ready = false; // the sliders follow the hand here, not the other way round
    setAll(o);
    m_ready = ready;
}

void PoseDialog::usePose(int index)
{
    begun();
    m_pose = PoseFigure::pose(index, scene().build);
    setHands();
    fitView();
    settled();
}

void PoseDialog::fitView()
{
    PoseFigure::Scene s = scene();
    PoseFigure::fit(s, m_view->frame().size());
    m_zoom = s.zoom;
    m_panX = s.panX;
    m_panY = s.panY;
}

void PoseDialog::dragJoint(int joint, const QPointF& to, const QSize& frame, bool whole)
{
    const Scene s = scene();
    const V3 now = PoseFigure::joints(s.pose, s.build)[size_t(joint)];
    const Render3d::Camera c = PoseFigure::camera(s);
    PoseFigure::drag(m_pose, s.build, joint, PoseFigure::unproject(s, to, frame, now), Render3d::normalize(c.at - c.from), whole);
    m_quick = true;
    again(0);
}

void PoseDialog::orbit(double dx, double dy)
{
    m_yaw = std::remainder(m_yaw - dx * 0.4, 360.0);
    m_pitch = std::clamp(m_pitch + dy * 0.4, -85.0, 89.0);
    m_quick = true;
    again(0);
}

void PoseDialog::pan(double dx, double dy)
{
    m_panX = std::clamp(m_panX + dx / m_magnify, -10.0, 10.0);
    m_panY = std::clamp(m_panY + dy / m_magnify, -10.0, 10.0);
    m_quick = true;
    again(0);
}

void PoseDialog::zoom(double steps)
{
    m_zoom = std::clamp(m_zoom * std::pow(1.12, steps), 0.05, 20.0);
    m_quick = true;
    again(0);
    m_view->update();
}

void PoseDialog::joint(int which)
{
    m_jointLabel->setText(QString("<b>%1</b>: %2").arg(PoseFigure::jointName(which),
                                                       which == PoseFigure::Pelvis ? "moves the body while the feet stay. Shift moves the whole figure." : "the slider turns it about its own length."));
    m_twist = 0;
    const bool ready = m_ready;
    m_ready = false;
    set("twist", 0);
    m_ready = ready;
}

void PoseDialog::begun()
{
    m_steps.push_back(m_pose);
    if (m_steps.size() > 60)
        m_steps.erase(m_steps.begin());
}

void PoseDialog::settled()
{
    m_quick = false;
    if (m_ready)
        again(0);
    if (m_view)
        m_view->update();
}

void PoseDialog::undo()
{
    if (m_steps.empty())
        return;
    m_pose = m_steps.back();
    m_steps.pop_back();
    setHands();
    settled();
}
