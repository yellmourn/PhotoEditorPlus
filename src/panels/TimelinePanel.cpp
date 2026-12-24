#include "panels/TimelinePanel.h"
#include "looks/Look.h"

#include "Animation.h"
#include "Document.h"
#include "Video.h"
#include "panels/VideoTimeline.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QSlider>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <cmath>
#include <functional>

namespace {

constexpr int kThumbH = 72;

QString delayText(double s)
{
    if (s <= 0)
        return "0 sec.";
    if (s < 1)
        return QString::number(s, 'g', 2).replace("0.", ".") + " sec.";
    return QString::number(s, 'g', 3) + " sec.";
}

QIcon thumb(const QImage& img)
{
    if (img.isNull())
        return {};
    const QSize s = img.size().scaled(QSize(kThumbH * 3 / 2, kThumbH), Qt::KeepAspectRatio);
    QImage t(QSize(kThumbH * 3 / 2, kThumbH), QImage::Format_ARGB32_Premultiplied);
    t.fill(Qt::transparent);
    QPainter p(&t);
    const QRect r(QPoint((t.width() - s.width()) / 2, (t.height() - s.height()) / 2), s);
    // Checkerboard behind see-through areas.
    for (int y = r.top(); y < r.bottom(); y += 6)
        for (int x = r.left(); x < r.right(); x += 6)
            p.fillRect(QRect(x, y, 6, 6).intersected(r), ((x - r.left()) / 6 + (y - r.top()) / 6) % 2 ? Look::ui(QColor(204, 204, 204)) : Qt::white);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    p.drawImage(r, img);
    p.end();
    QIcon icon;
    const QPixmap pm = QPixmap::fromImage(t);
    icon.addPixmap(pm, QIcon::Normal);
    icon.addPixmap(pm, QIcon::Selected); // no blue tint on the selected frame
    return icon;
}

// Clicking the delay text under a frame opens the delay menu (like the familiar editor).
class FrameList : public QListWidget
{
public:
    std::function<void(int, const QPoint&)> onDelayClick;
    std::function<void(int, int)> onMove;
    using QListWidget::QListWidget;

protected:
    void mouseReleaseEvent(QMouseEvent* e) override
    {
        QListWidget::mouseReleaseEvent(e);
        QListWidgetItem* it = itemAt(e->pos());
        if (!it || e->button() != Qt::LeftButton || !onDelayClick)
            return;
        const QRect r = visualItemRect(it);
        if (e->pos().y() > r.bottom() - 20)
            onDelayClick(row(it), mapToGlobal(QPoint(r.left(), r.bottom())));
    }
    void dropEvent(QDropEvent* e) override
    {
        const int from = currentRow();
        QListWidgetItem* target = itemAt(e->position().toPoint());
        const int to = target ? row(target) : count() - 1;
        e->setDropAction(Qt::IgnoreAction);
        e->accept();
        if (onMove && from >= 0 && to >= 0 && from != to)
            QTimer::singleShot(0, this, [this, from, to] { onMove(from, to); });
    }
};

} // namespace

TimelinePanel::TimelinePanel(QWidget* parent)
    : QWidget(parent)
{
    m_stack = new QStackedWidget(this);
    auto* empty = new QWidget(this);
    auto* el = new QVBoxLayout(empty);
    m_createVideo = new QPushButton("Create Video Timeline", empty);
    m_createVideo->setToolTip("Every layer becomes a clip on a time line: move and trim clips, add fades, import video "
                              "and render the result as MP4, GIF or PNG pictures.");
    m_create = new QPushButton("Create Frame Animation", empty);
    m_create->setToolTip("Start an animation: each frame remembers which layers are visible, where they are and their opacity.");
    auto* hint = new QLabel("Video timeline: each layer is a clip you can move, trim and fade.\n"
                            "Frame animation: make one layer per picture, then show them one after another.\n"
                            "Opening an animated GIF or a video brings its frames in automatically.", empty);
    hint->setStyleSheet("color: #999;");
    hint->setAlignment(Qt::AlignCenter);
    el->addStretch();
    auto* buttons = new QHBoxLayout;
    buttons->addStretch();
    buttons->addWidget(m_createVideo);
    buttons->addWidget(m_create);
    buttons->addStretch();
    el->addLayout(buttons);
    el->addWidget(hint);
    el->addStretch();
    m_stack->addWidget(empty);

    auto* list = new FrameList(this);
    m_list = list;
    m_list->setViewMode(QListView::IconMode);
    m_list->setFlow(QListView::LeftToRight);
    m_list->setWrapping(false);
    m_list->setMovement(QListView::Snap);
    m_list->setIconSize(QSize(kThumbH * 3 / 2, kThumbH));
    m_list->setGridSize(QSize(kThumbH * 3 / 2 + 14, kThumbH + 44));
    m_list->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_list->setDragDropMode(QAbstractItemView::InternalMove);
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    m_list->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_list->setContextMenuPolicy(Qt::CustomContextMenu);
    m_list->setStyleSheet("QListWidget { background: #262626; border: none; } QListWidget::item { color: #ccc; }"
                          "QListWidget::item:selected { background: #3d5a80; }");
    m_stack->addWidget(m_list);
    m_video = new VideoTimeline(this);
    auto* videoScroll = new QScrollArea(this);
    videoScroll->setWidget(m_video);
    videoScroll->setWidgetResizable(true);
    videoScroll->setFrameShape(QFrame::NoFrame);
    videoScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_stack->addWidget(videoScroll);
    m_player = new Audio::Player(this);
    connect(m_video, &VideoTimeline::animateRequested, this, &TimelinePanel::animateRequested);
    connect(m_video, &VideoTimeline::addAudioRequested, this, [this] { emit addAudioRequested(); });

    auto mk = [this](const QString& text, const QString& tip) {
        auto* b = new QToolButton(this);
        b->setText(text);
        b->setToolTip(tip);
        b->setAutoRaise(true);
        return b;
    };
    m_loops = new QComboBox(this);
    m_loops->addItems({"Once", "3 Times", "Forever", "Other…"});
    m_loops->setToolTip("How many times the animation plays");
    m_first = mk("⏮", "Select first frame");
    m_prev = mk("◀", "Select previous frame");
    m_play = mk("▶", "Play animation");
    m_next = mk("▶|", "Select next frame");
    m_tween = mk("Tween…", "Add in-between frames that move and fade layers smoothly");
    m_animate = mk("◆ Animate", "Move, grow, turn and fade the layer over time: opens handles on the canvas and makes keyframes");
    connect(m_animate, &QToolButton::clicked, this, &TimelinePanel::animateRequested);
    m_new = mk("+", "Duplicate selected frame");
    m_delete = mk("🗑", "Delete selected frames");
    m_menu = mk("☰", "Timeline menu");
    m_menu->setPopupMode(QToolButton::InstantPopup);
    auto* menu = new QMenu(m_menu);
    menu->addAction("Create Video Timeline", this, [this] {
        if (!m_doc)
            return;
        stop();
        if (Anim::has(m_doc)
            && QMessageBox::question(this, "Timeline", "Replace the frame animation with a video timeline?") != QMessageBox::Yes)
            return;
        Video::create(m_doc);
    });
    menu->addAction("Import Video…", this, [this] { emit importVideoRequested(); });
    menu->addAction("Add Audio…", this, [this] { emit addAudioRequested(); });
    menu->addAction("Render Video…", this, [this] { emit renderVideoRequested(); });
    menu->addAction("Delete Timeline", this, [this] { if (m_doc) { stop(); Video::remove(m_doc); } });
    menu->addSeparator();
    menu->addAction("New Frame", this, [this] { if (m_doc) Anim::newFrame(m_doc); });
    menu->addAction("Delete Frames", this, [this] { if (m_doc) Anim::deleteFrames(m_doc, selectedFrames()); });
    menu->addAction("Delete Animation", this, [this] { if (m_doc) { stop(); Anim::remove(m_doc); } });
    menu->addSeparator();
    menu->addAction("Tween…", this, [this] { tweenDialog(); });
    menu->addAction("Reverse Frames", this, [this] { if (m_doc) Anim::reverse(m_doc); });
    menu->addAction("Make Frames From Layers", this, [this] { if (m_doc) Anim::framesFromLayers(m_doc); });
    menu->addSeparator();
    QAction* onion = menu->addAction("Enable Onion Skins");
    onion->setCheckable(true);
    connect(menu, &QMenu::aboutToShow, onion, [onion] { onion->setChecked(Anim::onionSkin().on); });
    connect(onion, &QAction::triggered, this, [this](bool on) {
        Anim::onionSkin().on = on;
        Anim::saveOnionSkin();
        if (m_doc)
            emit m_doc->imageChanged();
    });
    menu->addAction("Onion Skin Settings…", this, [this] { onionDialog(); });
    menu->addSeparator();
    menu->addAction("Save as Animated GIF…", this, [this] { emit exportRequested(); });
    m_menu->setMenu(menu);

    auto* bottom = new QHBoxLayout;
    bottom->setContentsMargins(4, 2, 4, 2);
    bottom->addWidget(m_loops);
    bottom->addSpacing(8);
    for (QToolButton* b : {m_first, m_prev, m_play, m_next})
        bottom->addWidget(b);
    bottom->addWidget(m_tween);
    bottom->addWidget(m_animate);
    m_fps = new QComboBox(this);
    m_fps->addItems({"12 fps", "15 fps", "23.976 fps", "24 fps", "25 fps", "29.97 fps", "30 fps", "50 fps", "60 fps"});
    m_fps->setToolTip("Frame rate of the timeline");
    m_duration = mk("Duration…", "How long the timeline is");
    m_zoom = new QSlider(Qt::Horizontal, this);
    m_zoom->setRange(0, 60);
    m_zoom->setFixedWidth(110);
    m_zoom->setToolTip("Zoom the timeline (Ctrl+scroll also zooms)");
    bottom->addSpacing(8);
    bottom->addWidget(m_fps);
    bottom->addWidget(m_duration);
    bottom->addWidget(m_zoom);
    bottom->addStretch();
    bottom->addWidget(m_new);
    bottom->addWidget(m_delete);
    bottom->addWidget(m_menu);
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(0);
    lay->addWidget(m_stack, 1);
    lay->addLayout(bottom);

    m_timer = new QTimer(this);
    m_timer->setSingleShot(true);
    m_thumbTimer = new QTimer(this);
    m_thumbTimer->setSingleShot(true);
    m_thumbTimer->setInterval(250);
    connect(m_thumbTimer, &QTimer::timeout, this, [this] { refreshCurrentThumb(); });

    connect(m_create, &QPushButton::clicked, this, [this] { if (m_doc) Anim::create(m_doc); });
    connect(m_createVideo, &QPushButton::clicked, this, [this] { if (m_doc) Video::create(m_doc); });
    m_videoTimer = new QTimer(this);
    connect(m_videoTimer, &QTimer::timeout, this, [this] {
        if (!m_doc || !Video::has(m_doc)) {
            stop();
            return;
        }
        const double dur = Video::duration(m_doc);
        double t = m_playStart + m_clock.elapsed() / 1000.0;
        if (t >= dur - 0.5 / Video::fps(m_doc)) {
            // Loop from the start, sound too.
            t = 0;
            m_playStart = 0;
            m_clock.restart();
            startSound(0);
        }
        Video::setTime(m_doc, t);
        m_video->update();
    });
    connect(m_video, &VideoTimeline::timeScrubbed, this, [this] { stopVideo(); });
    connect(m_fps, &QComboBox::activated, this, [this](int i) {
        static const double rates[] = {12, 15, 23.976, 24, 25, 29.97, 30, 50, 60};
        if (m_doc && Video::has(m_doc))
            Video::setFps(m_doc, rates[std::clamp(i, 0, 8)]);
    });
    connect(m_duration, &QToolButton::clicked, this, [this] {
        if (!m_doc || !Video::has(m_doc))
            return;
        bool ok = false;
        const double s = QInputDialog::getDouble(this, "Timeline Duration", "Length (seconds):", Video::duration(m_doc), 0.1, 3600, 2, &ok);
        if (ok)
            Video::setDuration(m_doc, s);
    });
    connect(m_zoom, &QSlider::valueChanged, this, [this](int v) { m_video->setZoom(std::pow(2.0, v / 10.0)); });
    connect(m_list, &QListWidget::itemClicked, this, [this](QListWidgetItem* it) {
        if (!m_doc || m_updating || m_timer->isActive())
            return;
        if (m_list->selectedItems().size() <= 1)
            Anim::select(m_doc, m_list->row(it));
    });
    list->onDelayClick = [this](int row, const QPoint& at) {
        std::vector<int> frames = selectedFrames();
        if (std::find(frames.begin(), frames.end(), row) == frames.end())
            frames = {row};
        delayMenu(frames, at);
    };
    list->onMove = [this](int from, int to) { if (m_doc) Anim::moveFrame(m_doc, from, to); };
    connect(m_list, &QListWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        if (m_list->itemAt(pos))
            delayMenu(selectedFrames(), m_list->viewport()->mapToGlobal(pos));
    });
    connect(m_loops, &QComboBox::activated, this, [this](int i) {
        if (!m_doc)
            return;
        int n = i == 0 ? 1 : i == 1 ? 3 : 0;
        if (i == 3) {
            bool ok = false;
            n = QInputDialog::getInt(this, "Set Loop Count", "Play:", std::max(1, Anim::loops(m_doc)), 1, 9999, 1, &ok);
            if (!ok) {
                rebuild();
                return;
            }
        }
        Anim::setLoops(m_doc, n);
    });
    connect(m_first, &QToolButton::clicked, this, [this] {
        if (m_doc && Video::has(m_doc)) {
            stopVideo();
            Video::setTime(m_doc, 0);
            m_video->update();
            return;
        }
        step(0);
    });
    connect(m_prev, &QToolButton::clicked, this, [this] {
        if (m_doc && Video::has(m_doc))
            videoStep(-1);
        else if (m_doc)
            step(Anim::current(m_doc) - 1);
    });
    connect(m_next, &QToolButton::clicked, this, [this] {
        if (m_doc && Video::has(m_doc))
            videoStep(1);
        else if (m_doc)
            step(Anim::current(m_doc) + 1);
    });
    connect(m_play, &QToolButton::clicked, this, [this] {
        if (m_doc && Video::has(m_doc))
            toggleVideoPlay();
        else
            togglePlay();
    });
    connect(m_tween, &QToolButton::clicked, this, [this] { tweenDialog(); });
    connect(m_new, &QToolButton::clicked, this, [this] { if (m_doc) Anim::newFrame(m_doc); });
    connect(m_delete, &QToolButton::clicked, this, [this] { if (m_doc) Anim::deleteFrames(m_doc, selectedFrames()); });
    connect(m_timer, &QTimer::timeout, this, [this] {
        if (!m_doc || !Anim::has(m_doc)) {
            stop();
            return;
        }
        const int n = Anim::count(m_doc);
        int next = m_playFrame + 1;
        if (next >= n) {
            ++m_playedLoops;
            const int loops = Anim::loops(m_doc);
            if (loops > 0 && m_playedLoops >= loops) {
                stop();
                return;
            }
            next = 0;
        }
        m_playFrame = next;
        Anim::show(m_doc, next);
        m_updating = true;
        m_list->setCurrentRow(next);
        m_updating = false;
        m_timer->start(std::max(16, int(std::lround(Anim::delay(m_doc, next) * 1000))));
    });
    rebuild();
}

void TimelinePanel::setDocument(Document* doc)
{
    stop();
    if (m_doc)
        disconnect(m_doc, nullptr, this, nullptr);
    m_doc = doc;
    if (m_doc) {
        connect(m_doc, &Document::historyChanged, this, [this] {
            if (m_timer->isActive())
                stop();
            if (m_doc && Video::has(m_doc))
                Video::apply(m_doc); // undo rebuilds the layers: show the playhead time again
            rebuild();
        });
        connect(m_doc, &Document::layersChanged, m_video, qOverload<>(&QWidget::update));
        connect(m_doc, &Document::activeLayerChanged, m_video, qOverload<>(&QWidget::update));
        Video::apply(m_doc);
        connect(m_doc, &Document::imageChanged, this, [this] {
            if (!m_timer->isActive())
                m_thumbTimer->start();
        });
    }
    m_video->setDocument(m_doc);
    rebuild();
}

void TimelinePanel::videoStep(int frames)
{
    if (!m_doc || !Video::has(m_doc))
        return;
    if (m_videoTimer->isActive())
        stopVideo();
    const double fps = Video::fps(m_doc);
    const double t = Video::time(m_doc) + frames / fps;
    Video::setTime(m_doc, std::clamp(t, 0.0, Video::duration(m_doc)));
    m_video->update();
}

void TimelinePanel::startSound(double from)
{
    m_player->stop();
    if (!m_doc || !Audio::Player::supported() || Audio::clips(m_doc).empty())
        return;
    const double len = std::min(600.0, Video::duration(m_doc) - from);
    if (len > 0)
        m_player->play(Audio::mix(m_doc, from, len));
}

void TimelinePanel::stopVideo()
{
    m_videoTimer->stop();
    m_player->stop();
    m_play->setText("▶");
    m_play->setToolTip("Play");
}

void TimelinePanel::toggleVideoPlay()
{
    if (m_videoTimer->isActive()) {
        stopVideo();
        return;
    }
    m_playStart = Video::time(m_doc);
    if (m_playStart >= Video::duration(m_doc) - 0.5 / Video::fps(m_doc))
        m_playStart = 0;
    startSound(m_playStart);
    m_clock.start();
    m_videoTimer->start(std::max(8, int(std::lround(1000.0 / Video::fps(m_doc)))));
    m_play->setText("■");
    m_play->setToolTip("Stop");
}

void TimelinePanel::stop()
{
    if (m_videoTimer && m_videoTimer->isActive())
        stopVideo();
    if (!m_timer->isActive() && m_playFrame < 0)
        return;
    m_timer->stop();
    Anim::setPlaying(false);
    m_playFrame = -1;
    m_play->setText("▶");
    m_play->setToolTip("Play animation");
    if (m_doc)
        Anim::restore(m_doc);
    rebuild();
}

void TimelinePanel::togglePlay()
{
    if (!m_doc || !Anim::has(m_doc))
        return;
    if (m_timer->isActive()) {
        stop();
        return;
    }
    m_playFrame = Anim::current(m_doc);
    m_playedLoops = 0;
    m_play->setText("■");
    m_play->setToolTip("Stop animation");
    Anim::setPlaying(true);
    m_timer->start(std::max(16, int(std::lround(Anim::delay(m_doc, m_playFrame) * 1000))));
}

void TimelinePanel::step(int to)
{
    if (!m_doc || !Anim::has(m_doc))
        return;
    stop();
    const int n = Anim::count(m_doc);
    Anim::select(m_doc, ((to % n) + n) % n);
}

std::vector<int> TimelinePanel::selectedFrames() const
{
    std::vector<int> out;
    for (QListWidgetItem* it : m_list->selectedItems())
        out.push_back(m_list->row(it));
    std::sort(out.begin(), out.end());
    if (out.empty() && m_doc && Anim::has(m_doc))
        out.push_back(Anim::current(m_doc));
    return out;
}

void TimelinePanel::rebuild()
{
    m_updating = true;
    const bool has = m_doc && Anim::has(m_doc);
    const bool video = m_doc && Video::has(m_doc);
    m_stack->setCurrentIndex(video ? 2 : has ? 1 : 0);
    m_create->setEnabled(m_doc);
    m_createVideo->setEnabled(m_doc);
    for (QWidget* w : std::initializer_list<QWidget*>{m_loops, m_first, m_prev, m_play, m_next, m_tween, m_new, m_delete})
        w->setEnabled(has || video);
    for (QWidget* w : std::initializer_list<QWidget*>{m_loops, m_tween, m_new, m_delete})
        w->setVisible(!video);
    for (QWidget* w : std::initializer_list<QWidget*>{m_fps, m_duration, m_zoom, m_animate})
        w->setVisible(video);
    if (video) {
        static const double rates[] = {12, 15, 23.976, 24, 25, 29.97, 30, 50, 60};
        const double f = Video::fps(m_doc);
        int best = 6;
        for (int i = 0; i < 9; ++i)
            if (std::abs(rates[i] - f) < std::abs(rates[best] - f))
                best = i;
        m_fps->setCurrentIndex(best);
        m_duration->setText(QString("%1 s").arg(Video::duration(m_doc), 0, 'g', 4));
        m_video->update();
    }
    m_menu->setEnabled(m_doc);
    const std::vector<int> keepSel = selectedFrames();
    m_list->clear();
    if (has) {
        const int n = Anim::count(m_doc), cur = Anim::current(m_doc);
        for (int i = 0; i < n; ++i) {
            auto* it = new QListWidgetItem(thumb(Anim::render(m_doc, i)), QString("%1\n%2 ▾").arg(i + 1).arg(delayText(Anim::delay(m_doc, i))), m_list);
            it->setTextAlignment(Qt::AlignHCenter | Qt::AlignTop);
            it->setToolTip("Click to select this frame (then change layers to change the frame). Click the delay to change it.");
        }
        m_list->setCurrentRow(cur);
        if (keepSel.size() > 1)
            for (int i : keepSel)
                if (i < n)
                    m_list->item(i)->setSelected(true);
        const int loops = Anim::loops(m_doc);
        m_loops->setItemText(3, loops == 1 || loops == 3 || loops == 0 ? "Other…" : QString("%1 Times").arg(loops));
        m_loops->setCurrentIndex(loops == 1 ? 0 : loops == 3 ? 1 : loops == 0 ? 2 : 3);
    }
    m_updating = false;
}

void TimelinePanel::refreshCurrentThumb()
{
    if (!m_doc || !Anim::has(m_doc))
        return;
    const int cur = Anim::current(m_doc);
    if (QListWidgetItem* it = m_list->item(cur))
        it->setIcon(thumb(m_doc->image()));
}

void TimelinePanel::delayMenu(const std::vector<int>& frames, const QPoint& globalPos)
{
    if (!m_doc || frames.empty())
        return;
    QMenu menu(this);
    for (double s : {0.0, 0.1, 0.2, 0.5, 1.0, 2.0, 5.0, 10.0}) {
        QAction* a = menu.addAction(s == 0 ? "No delay" : delayText(s), this, [this, frames, s] { Anim::setDelay(m_doc, frames, s); });
        a->setCheckable(true);
        a->setChecked(std::abs(Anim::delay(m_doc, frames.front()) - s) < 1e-6);
    }
    menu.addSeparator();
    menu.addAction("Other…", this, [this, frames] {
        bool ok = false;
        const double s = QInputDialog::getDouble(this, "Set Frame Delay", "Set Delay (seconds):", Anim::delay(m_doc, frames.front()), 0, 600, 2, &ok);
        if (ok)
            Anim::setDelay(m_doc, frames, s);
    });
    menu.exec(globalPos);
}

void TimelinePanel::tweenDialog()
{
    if (!m_doc || !Anim::has(m_doc) || Anim::count(m_doc) < 2) {
        if (m_doc && Anim::has(m_doc))
            QMessageBox::information(this, "Tween", "Add a second frame first (the + button), change the layers in it, then tween between the two.");
        return;
    }
    stop();
    const std::vector<int> sel = selectedFrames();
    QDialog dlg(this);
    dlg.setWindowTitle("Tween");
    auto* with = new QComboBox(&dlg);
    with->addItems({"Next Frame", "Previous Frame", "First Frame", "Last Frame"});
    auto* steps = new QSpinBox(&dlg);
    steps->setRange(1, 999);
    steps->setValue(5);
    auto* pos = new QCheckBox("Position", &dlg);
    auto* op = new QCheckBox("Opacity", &dlg);
    pos->setChecked(true);
    op->setChecked(true);
    auto* form = new QFormLayout;
    form->addRow("Tween With:", with);
    form->addRow("Frames to Add:", steps);
    auto* params = new QVBoxLayout;
    params->addWidget(pos);
    params->addWidget(op);
    form->addRow("Parameters:", params);
    auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(box, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(box, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    auto* lay = new QVBoxLayout(&dlg);
    lay->addLayout(form);
    lay->addWidget(box);
    if (dlg.exec() != QDialog::Accepted)
        return;
    const int n = Anim::count(m_doc);
    int a = sel.size() == 2 ? sel[0] : Anim::current(m_doc);
    int b;
    if (sel.size() == 2)
        b = sel[1];
    else
        switch (with->currentIndex()) {
        case 1: b = a - 1; break;
        case 2: b = 0; break;
        case 3: b = n - 1; break;
        default: b = a + 1; break;
        }
    if (b < 0 || b >= n || a == b)
        return;
    // Only neighbouring frames can be tweened; for First/Last the in-betweens go next to the selected frame.
    Anim::tween(m_doc, a, b, steps->value(), pos->isChecked(), op->isChecked());
}

void TimelinePanel::onionDialog()
{
    Anim::OnionSkin& o = Anim::onionSkin();
    QDialog dlg(this);
    dlg.setWindowTitle("Onion Skin Options");
    auto* form = new QFormLayout(&dlg);
    auto spin = [&dlg](int lo, int hi, int v, const QString& suffix) {
        auto* s = new QSpinBox(&dlg);
        s->setRange(lo, hi);
        s->setValue(v);
        s->setSuffix(suffix);
        return s;
    };
    auto* before = spin(0, 8, o.before, "");
    auto* after = spin(0, 8, o.after, "");
    auto* maxOp = spin(1, 100, o.maxOpacity, " %");
    auto* minOp = spin(1, 100, o.minOpacity, " %");
    auto* mode = new QComboBox(&dlg);
    mode->addItems({"Normal", "Multiply"});
    mode->setCurrentIndex(o.multiply ? 1 : 0);
    form->addRow("Frames Before:", before);
    form->addRow("Frames After:", after);
    form->addRow("Max Opacity:", maxOp);
    form->addRow("Min Opacity:", minOp);
    form->addRow("Blend Mode:", mode);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    form->addRow(buttons);
    if (dlg.exec() != QDialog::Accepted)
        return;
    o.before = before->value();
    o.after = after->value();
    o.maxOpacity = maxOp->value();
    o.minOpacity = std::min(minOp->value(), o.maxOpacity);
    o.multiply = mode->currentIndex() == 1;
    o.on = true;
    Anim::saveOnionSkin();
    if (m_doc)
        emit m_doc->imageChanged();
}
