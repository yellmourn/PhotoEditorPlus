#include "panels/TimelinePanel.h"

#include "Animation.h"
#include "Document.h"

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
            p.fillRect(QRect(x, y, 6, 6).intersected(r), ((x - r.left()) / 6 + (y - r.top()) / 6) % 2 ? QColor(204, 204, 204) : Qt::white);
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
    m_create = new QPushButton("Create Frame Animation", empty);
    m_create->setToolTip("Start an animation: each frame remembers which layers are visible, where they are and their opacity.");
    auto* hint = new QLabel("Make one layer per picture, then use frames to show them one after another.\n"
                            "Opening an animated GIF brings its frames in automatically.", empty);
    hint->setStyleSheet("color: #999;");
    hint->setAlignment(Qt::AlignCenter);
    el->addStretch();
    el->addWidget(m_create, 0, Qt::AlignCenter);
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
    m_new = mk("+", "Duplicate selected frame");
    m_delete = mk("🗑", "Delete selected frames");
    m_menu = mk("☰", "Timeline menu");
    m_menu->setPopupMode(QToolButton::InstantPopup);
    auto* menu = new QMenu(m_menu);
    menu->addAction("New Frame", this, [this] { if (m_doc) Anim::newFrame(m_doc); });
    menu->addAction("Delete Frames", this, [this] { if (m_doc) Anim::deleteFrames(m_doc, selectedFrames()); });
    menu->addAction("Delete Animation", this, [this] { if (m_doc) { stop(); Anim::remove(m_doc); } });
    menu->addSeparator();
    menu->addAction("Tween…", this, [this] { tweenDialog(); });
    menu->addAction("Reverse Frames", this, [this] { if (m_doc) Anim::reverse(m_doc); });
    menu->addAction("Make Frames From Layers", this, [this] { if (m_doc) Anim::framesFromLayers(m_doc); });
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
    connect(m_first, &QToolButton::clicked, this, [this] { step(0); });
    connect(m_prev, &QToolButton::clicked, this, [this] { if (m_doc) step(Anim::current(m_doc) - 1); });
    connect(m_next, &QToolButton::clicked, this, [this] { if (m_doc) step(Anim::current(m_doc) + 1); });
    connect(m_play, &QToolButton::clicked, this, [this] { togglePlay(); });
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
            rebuild();
        });
        connect(m_doc, &Document::imageChanged, this, [this] {
            if (!m_timer->isActive())
                m_thumbTimer->start();
        });
    }
    rebuild();
}

void TimelinePanel::stop()
{
    if (!m_timer->isActive() && m_playFrame < 0)
        return;
    m_timer->stop();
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
    m_stack->setCurrentIndex(has ? 1 : 0);
    m_create->setEnabled(m_doc);
    for (QWidget* w : std::initializer_list<QWidget*>{m_loops, m_first, m_prev, m_play, m_next, m_tween, m_new, m_delete})
        w->setEnabled(has);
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
