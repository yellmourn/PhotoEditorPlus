#include "LessonCoach.h"

#include <QApplication>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QMainWindow>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QRegularExpression>
#include <QScreen>
#include <QTimer>
#include <QWindow>
#include <QToolButton>
#include <QVBoxLayout>

#include <cmath>

namespace {

constexpr int kGlow = 10;

// The ring around the thing a step talks about. Clicks go through it.
class Ring : public QWidget
{
public:
    explicit Ring(QWidget* parent)
        : QWidget(parent, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowTransparentForInput | Qt::WindowDoesNotAcceptFocus
                              | Qt::NoDropShadowWindowHint)
    {
        setAttribute(Qt::WA_TranslucentBackground);
        setAttribute(Qt::WA_ShowWithoutActivating);
        setAttribute(Qt::WA_TransparentForMouseEvents);
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        for (int i = 0; i < 4; ++i) {
            p.setPen(QPen(QColor(255, 176, 32, 36 + i * 24), 2 + (3 - i) * 4));
            p.drawRoundedRect(QRectF(rect()).adjusted(kGlow, kGlow, -kGlow, -kGlow), 7, 7);
        }
        p.setPen(QPen(QColor(255, 186, 48), 2.5));
        p.drawRoundedRect(QRectF(rect()).adjusted(kGlow, kGlow, -kGlow, -kGlow), 7, 7);
    }
};

} // namespace

LessonCoach::LessonCoach(QMainWindow* window, Host host)
    : QWidget(window, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus) // (keys stay with the picture)
    , m_host(std::move(host))
{
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_ShowWithoutActivating);
    setFixedWidth(360);
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(18, 14, 18, 14);
    lay->setSpacing(8);
    auto* top = new QHBoxLayout;
    m_title = new QLabel(this);
    m_title->setStyleSheet("font-weight: 600; font-size: 13px; color: white;");
    m_title->setWordWrap(true);
    m_count = new QLabel(this);
    m_count->setStyleSheet("color: #a8a8a8;");
    auto* close = new QToolButton(this);
    close->setText("✕");
    close->setAutoRaise(true);
    close->setToolTip("End this lesson");
    close->setAccessibleName("End this lesson");
    close->setCursor(Qt::ArrowCursor);
    connect(close, &QToolButton::clicked, this, &LessonCoach::stop);
    top->addWidget(m_title, 1);
    top->addWidget(m_count);
    top->addWidget(close);
    lay->addLayout(top);
    m_text = new QLabel(this);
    m_text->setTextFormat(Qt::RichText);
    m_text->setWordWrap(true);
    m_text->setStyleSheet("color: #ececec; font-size: 13px;");
    lay->addWidget(m_text);
    m_ok = new QLabel("✓ Well done", this);
    m_ok->setStyleSheet("color: #6fd08c; font-weight: 600;");
    QSizePolicy keep = m_ok->sizePolicy();
    keep.setRetainSizeWhenHidden(true);
    m_ok->setSizePolicy(keep);
    auto* row = new QHBoxLayout;
    m_back = new QPushButton("Back", this);
    m_show = new QPushButton("Show Me", this);
    m_show->setToolTip("Picks the tool, or opens the menu or panel for you");
    m_next = new QPushButton(this);
    m_next->setStyleSheet("QPushButton { background: #1473e6; color: white; border: none; border-radius: 4px; padding: 6px 16px;"
                          " font-weight: 600; } QPushButton:hover { background: #0d66d0; }");
    for (QPushButton* b : {m_back, m_show, m_next}) {
        b->setFocusPolicy(Qt::NoFocus);
        b->setAutoDefault(false);
    }
    row->addWidget(m_ok, 1);
    row->addWidget(m_back);
    row->addWidget(m_show);
    row->addWidget(m_next);
    lay->addLayout(row);
    connect(m_back, &QPushButton::clicked, this, [this] { go(m_step - 1); });
    connect(m_next, &QPushButton::clicked, this, [this] { go(m_step + 1); });
    connect(m_show, &QPushButton::clicked, this, [this] {
        if (m_step < m_lesson.steps.size())
            m_host.show(m_lesson.steps[m_step].spot);
        placeRing();
    });

    m_ring = new Ring(window);
    m_timer = new QTimer(this);
    m_timer->setInterval(200);
    connect(m_timer, &QTimer::timeout, this, &LessonCoach::look);
    m_advance = new QTimer(this);
    m_advance->setSingleShot(true);
    m_advance->setInterval(1000);
    connect(m_advance, &QTimer::timeout, this, [this] { go(m_step + 1); });
}

LessonCoach::~LessonCoach()
{
    delete m_ring;
}

void LessonCoach::start(const Lesson& lesson)
{
    m_lesson = lesson;
    m_moved = false;
    qApp->removeEventFilter(this);
    qApp->installEventFilter(this);
    go(0);
    show();
    placeRing();
    m_timer->start();
}

void LessonCoach::stop()
{
    qApp->removeEventFilter(this);
    m_timer->stop();
    m_advance->stop();
    if (m_ring)
        m_ring->hide();
    follow();
    hide();
    emit stopped();
}

void LessonCoach::go(int step)
{
    m_advance->stop();
    if (step < 0)
        return;
    const int count = int(m_lesson.steps.size());
    if (step > count) { // the last page's button
        stop();
        emit anotherRequested();
        return;
    }
    m_step = step;
    m_done = false;
    m_clicks = 0;
    m_ok->hide();
    m_title->setText(m_lesson.title);
    m_back->setVisible(step > 0 && step < count);
    if (step == count) {
        Lessons::setDone(m_lesson.id);
        emit finished(m_lesson.id);
        m_count->clear();
        m_text->setText("That's it. You can keep playing with this picture, or pick another lesson.");
        m_show->hide();
        m_next->setText("More Lessons");
    } else {
        const LessonStep& s = m_lesson.steps[step];
        m_count->setText(QString("%1 of %2").arg(step + 1).arg(count));
        if (s.spot.startsWith("panel:"))
            m_host.show(s.spot); // it has to be open to be pointed at
        m_text->setText(text(s.text));
        m_show->setVisible(s.spot.startsWith("tool:") || s.spot.startsWith("menu:"));
        m_next->setText(step + 1 == count ? "Done" : s.done.isEmpty() ? "Next" : "Skip");
    }
    m_before = m_host.state();
    // The text decides the height.
    m_text->setMinimumHeight(m_text->heightForWidth(width() - 36));
    layout()->activate();
    adjustSize();
    place();
    follow();
    placeRing();
}

QString LessonCoach::text(const QString& raw) const
{
    static const QRegularExpression re("\\{(menu|keys|tool|key):([^}]*)\\}");
    QString out;
    qsizetype from = 0;
    auto it = re.globalMatch(raw);
    while (it.hasNext()) {
        const auto m = it.next();
        out += raw.mid(from, m.capturedStart() - from).toHtmlEscaped();
        const QString w = m_host.word(m.captured(1), m.captured(2)).toHtmlEscaped();
        out += m.captured(1) == "key" ? w : "<b>" + w + "</b>";
        from = m.capturedEnd();
    }
    return out + raw.mid(from).toHtmlEscaped();
}

bool LessonCoach::isDone(const QString& done, const State& a, const State& b, int clicks)
{
    if (done.isEmpty() || !b.document)
        return false;
    if (done == "history")
        return b.history != a.history;
    if (done == "undo")
        return b.history != a.history && b.canRedo;
    if (done == "selection")
        return b.selection;
    if (done == "noselection")
        return !b.selection;
    if (done == "zoom")
        return std::abs(b.zoom - a.zoom) > 1e-6;
    if (done == "view")
        return (b.center - a.center).manhattanLength() > 1 || b.angle != a.angle;
    if (done == "color")
        return b.color != a.color;
    if (done == "layer")
        return b.layer != a.layer;
    if (done == "meta")
        return b.meta != a.meta;
    if (done == "paths")
        return clicks >= 3 || b.history != a.history || b.meta != a.meta;
    if (done.startsWith("tool:"))
        return b.tool == done.mid(5);
    if (done.startsWith("viewtool:"))
        return b.viewTool == done.mid(9);
    return false;
}

void LessonCoach::look()
{
    follow();
    placeRing();
    if (m_step >= m_lesson.steps.size() || m_done || QGuiApplication::mouseButtons() != Qt::NoButton)
        return;
    if (isDone(m_lesson.steps[m_step].done, m_before, m_host.state(), m_clicks)) {
        m_done = true;
        m_ok->show();
        m_next->setText("Next");
        m_advance->start();
    }
}

// The photo browser is a window beside the editor and would cover the card, which belongs to the editor.
void LessonCoach::follow()
{
    QWidget* b = m_host.browser ? m_host.browser() : nullptr;
    const bool on = b && b->isVisible() && !b->isMinimized() && b->windowHandle() && m_timer->isActive() && m_step < m_lesson.steps.size()
                    && m_lesson.steps[m_step].spot == "browser";
    if (on == m_onBrowser || !windowHandle())
        return;
    m_onBrowser = on;
    windowHandle()->setTransientParent(on ? b->windowHandle() : parentWidget()->window()->windowHandle());
    m_moved = false;
    place();
    if (isVisible())
        raise();
}

void LessonCoach::place()
{
    if (m_moved)
        return;
    // A corner of the canvas that doesn't cover what the step is about.
    const QRect c = m_onBrowser ? m_host.rect("browser").adjusted(20, 20, -20, -70) // (above its bottom row)
                                : m_host.canvas().adjusted(20, 20, -20, -20);
    if (c.isEmpty())
        return;
    const QRect spot = !m_onBrowser && m_step < m_lesson.steps.size() ? m_host.rect(m_lesson.steps[m_step].spot) : QRect();
    QRect r(QPoint(), size());
    for (int corner = 0; corner < 4; ++corner) {
        if (corner == 0)
            r.moveBottomLeft(c.bottomLeft());
        else if (corner == 1)
            r.moveBottomRight(c.bottomRight());
        else if (corner == 2)
            r.moveTopLeft(c.topLeft());
        else
            r.moveTopRight(c.topRight());
        if (spot.isEmpty() || !r.intersects(spot))
            break;
    }
    if (const QScreen* s = QGuiApplication::screenAt(c.center())) {
        const QRect a = s->availableGeometry();
        r.moveLeft(qBound(a.left(), r.left(), qMax(a.left(), a.right() - r.width())));
        r.moveTop(qBound(a.top(), r.top(), qMax(a.top(), a.bottom() - r.height())));
    }
    move(r.topLeft());
}

void LessonCoach::placeRing()
{
    if (!m_ring)
        return;
    const QString spot = m_step < m_lesson.steps.size() ? m_lesson.steps[m_step].spot : QString();
    const bool on = isVisible();
    const QRect r = !on || spot.isEmpty() || spot == "canvas" || spot == "browser" || QApplication::activeModalWidget() || parentWidget()->isMinimized()
                        ? QRect()
                        : m_host.rect(spot);
    if (r.isEmpty()) {
        m_ring->hide();
        return;
    }
    const QRect g = r.adjusted(-kGlow - 3, -kGlow - 3, kGlow + 3, kGlow + 3);
    if (m_ring->geometry() != g) {
        m_ring->setGeometry(g);
        const QRect all(QPoint(), g.size());
        m_ring->setMask(QRegion(all) - QRegion(all.adjusted(kGlow + 4, kGlow + 4, -kGlow - 4, -kGlow - 4))); // (never over the thing itself)
    }
    if (!m_ring->isVisible())
        m_ring->show();
}

void LessonCoach::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(QColor(255, 186, 48), 1.5));
    p.setBrush(QColor(38, 38, 38));
    p.drawRoundedRect(QRectF(rect()).adjusted(1, 1, -1, -1), 10, 10);
}

void LessonCoach::mousePressEvent(QMouseEvent* e)
{
    m_grab = e->globalPosition().toPoint() - pos();
}

void LessonCoach::mouseMoveEvent(QMouseEvent* e)
{
    if (e->buttons() & Qt::LeftButton) {
        move(e->globalPosition().toPoint() - m_grab);
        m_moved = true;
    }
}

bool LessonCoach::eventFilter(QObject* o, QEvent* e)
{
    if (e->type() == QEvent::MouseButtonRelease)
        if (QWidget* w = m_host.canvasWidget(); w && o == w)
            ++m_clicks;
    return QWidget::eventFilter(o, e);
}
