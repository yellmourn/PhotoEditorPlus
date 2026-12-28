#include "dialogs/RotateObjectDialog.h"

#include "ai/AiCatalog.h"
#include "ai/AiClient.h"
#include "dialogs/SelectDialogs.h"

#include <QCheckBox>
#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QElapsedTimer>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>

// The object in its surroundings; dragging turns it.
class RotateObjectDialog::Stage : public QWidget
{
public:
    Stage(const QImage& below, const QRectF& around, QWidget* parent) : QWidget(parent)
    {
        setMinimumSize(420, 420);
        setCursor(Qt::OpenHandCursor);
        const double side = std::max(around.width(), around.height()) * 1.15;
        m_view = QRectF(around.center().x() - side / 2, around.center().y() - side / 2, side, side);
        // Only the part that's shown, at a size that draws quickly.
        const double k = std::min(1.0, 900 / side);
        m_below = QImage(QSize(int(side * k), int(side * k)), QImage::Format_ARGB32_Premultiplied);
        m_below.fill(Qt::transparent);
        QPainter p(&m_below);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawImage(QRectF(m_below.rect()), below, m_view);
    }
    void setThing(const QImage& img, const QRectF& place)
    {
        m_thing = img;
        m_place = place;
        update();
    }
    std::function<void(double, double)> dragged;

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.fillRect(rect(), QColor(38, 38, 38));
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        const double s = std::min(width(), height());
        const QRectF at((width() - s) / 2, (height() - s) / 2, s, s);
        for (int y = 0; y * 12 < s; ++y)
            for (int x = 0; x * 12 < s; ++x)
                p.fillRect(QRectF(at.x() + x * 12, at.y() + y * 12, 12, 12) & at, (x + y) % 2 ? QColor(90, 90, 90) : QColor(110, 110, 110));
        p.setClipRect(at);
        p.drawImage(at, m_below);
        const double k = s / m_view.width();
        if (!m_thing.isNull())
            p.drawImage(QRectF(at.x() + (m_place.x() - m_view.x()) * k, at.y() + (m_place.y() - m_view.y()) * k, m_place.width() * k, m_place.height() * k), m_thing);
    }
    void mousePressEvent(QMouseEvent* e) override
    {
        m_last = e->position();
        setCursor(Qt::ClosedHandCursor);
    }
    void mouseMoveEvent(QMouseEvent* e) override
    {
        if (!(e->buttons() & Qt::LeftButton) || !dragged)
            return;
        const QPointF d = e->position() - m_last;
        m_last = e->position();
        dragged(d.x(), d.y());
    }
    void mouseReleaseEvent(QMouseEvent*) override { setCursor(Qt::OpenHandCursor); }

private:
    QImage m_below, m_thing;
    QRectF m_view, m_place;
    QPointF m_last;
};

RotateObjectDialog::RotateObjectDialog(const AiMake::Solid& solid, const QImage& below, QWidget* parent) : QDialog(parent), m_solid(solid)
{
    setWindowTitle("Rotate Object");
    setWindowFlag(Qt::WindowMaximizeButtonHint, true);
    resize(960, 660);
    m_ai = new AiMake::Quiet(this);
    m_stage = new Stage(below, solid.place, this);
    m_stage->setToolTip("Drag to turn the object");

    auto* side = new QWidget(this);
    side->setFixedWidth(310);
    auto* v = new QVBoxLayout(side);
    v->setContentsMargins(0, 0, 0, 0);
    auto hint = [side](const QString& t) {
        auto* l = new QLabel(t, side);
        l->setWordWrap(true);
        l->setStyleSheet("color: #9a9a9a;");
        return l;
    };
    v->addWidget(hint("Drag the object in the picture, or use the sliders. The sides you couldn't see before are made up by the AI, so turns up to about "
                      "45 degrees look best."));
    v->addSpacing(6);
    m_turn = new SliderRow("Turn:", -180, 180, 0, "°", side);
    m_tilt = new SliderRow("Tilt:", -90, 90, 0, "°", side);
    m_lean = new SliderRow("Lean:", -180, 180, 0, "°", side);
    for (SliderRow* s : {m_turn, m_tilt, m_lean}) {
        v->addWidget(s);
        connect(s, &SliderRow::valueChanged, this, [this] { later(); });
    }
    auto* reset = new QPushButton("Reset", side);
    connect(reset, &QPushButton::clicked, this, [this] {
        for (SliderRow* s : {m_turn, m_tilt, m_lean})
            s->setValue(0);
    });
    v->addWidget(reset, 0, Qt::AlignLeft);
    v->addSpacing(10);
    m_redraw = new QCheckBox("Redraw It Cleanly", side);
    const bool can = AiClient::hasTask(AiCatalog::kEdit);
    m_redraw->setEnabled(can);
    m_redraw->setChecked(can);
    v->addWidget(m_redraw);
    v->addWidget(hint(can ? "After OK the generative model paints the turned object sharply, using the original as an example. This takes longer."
                          : "With FLUX.2 or Qwen Image Edit (Edit > Preferences > Local Models) the turned object can be painted sharply afterwards. Without it the result is a bit rough."));
    v->addStretch();
    m_status = hint(QString());
    v->addWidget(m_status);
    v->addWidget(hint("The turned object goes on a new layer; the original is hidden, not changed."));
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, side);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    v->addWidget(buttons);
    auto* lay = new QHBoxLayout(this);
    lay->addWidget(m_stage, 1);
    lay->addWidget(side);

    m_stage->dragged = [this](double dx, double dy) {
        int t = m_turn->value() + int(std::lround(dx * 0.6));
        if (t > 180)
            t -= 360;
        if (t < -180)
            t += 360;
        m_turn->setValue(t);
        m_tilt->setValue(std::clamp(m_tilt->value() + int(std::lround(dy * 0.4)), -90, 90));
    };
    m_timer = new QTimer(this);
    m_timer->setSingleShot(true);
    m_timer->setInterval(15);
    connect(m_timer, &QTimer::timeout, this, &RotateObjectDialog::preview);
    later();
}

RotateObjectDialog::~RotateObjectDialog() = default;

AiMake::Turn RotateObjectDialog::turn() const { return {double(m_turn->value()), double(m_tilt->value()), double(m_lean->value())}; }
bool RotateObjectDialog::redraw() const { return m_redraw->isChecked() && m_redraw->isEnabled(); }

void RotateObjectDialog::later()
{
    m_again = true;
    m_timer->start();
}

void RotateObjectDialog::preview()
{
    if (m_running || m_closing)
        return;
    m_running = true;
    while (m_again && !m_closing) {
        m_again = false;
        QString why;
        QRectF place;
        const QImage img = AiMake::turned(m_solid, turn(), 512, m_ai->runner(), &place, &why);
        if (m_closing)
            break;
        if (!img.isNull())
            m_stage->setThing(img, place);
        m_status->setText(img.isNull() && why != "Cancelled." ? why : QString());
    }
    m_running = false;
}

void RotateObjectDialog::done(int r)
{
    m_closing = true;
    m_timer->stop();
    m_ai->cancel();
    QDialog::done(r);
}

void RotateObjectDialog::setTurnForTest(const AiMake::Turn& t)
{
    m_turn->setValue(int(t.turn));
    m_tilt->setValue(int(t.tilt));
    m_lean->setValue(int(t.lean));
}

bool RotateObjectDialog::waitForTest(int ms)
{
    QElapsedTimer t;
    t.start();
    while ((m_timer->isActive() || m_running || m_again) && t.elapsed() < ms)
        QCoreApplication::processEvents(QEventLoop::AllEvents | QEventLoop::WaitForMoreEvents, 50);
    return !m_running && !m_again;
}
