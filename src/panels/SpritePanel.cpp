#include "panels/SpritePanel.h"

#include "Document.h"
#include "Layer.h"
#include "ScrubField.h"
#include "SpriteAnim.h"
#include "looks/Look.h"

#include <QComboBox>
#include <QDropEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScrollBar>
#include <QStackedWidget>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <set>

namespace {

constexpr int kThumb = 52;
constexpr int kStage = 512; // longest side of the pictures that are kept

void checkers(QPainter& p, const QRect& r, int cell)
{
    p.fillRect(r, QColor(96, 96, 96));
    for (int y = 0; y < r.height(); y += cell)
        for (int x = (y / cell % 2) * cell; x < r.width(); x += 2 * cell)
            p.fillRect(QRect(r.x() + x, r.y() + y, std::min(cell, r.width() - x), std::min(cell, r.height() - y)), QColor(120, 120, 120));
}

// The largest place for a picture: whole steps for small ones, so that pixels stay squares.
QRect fitted(const QSize& img, const QRect& room)
{
    QSize s = img.scaled(room.size(), Qt::KeepAspectRatio);
    if (s.width() >= img.width() && img.width() > 0)
        s = img * std::max(1, s.width() / img.width());
    s = s.expandedTo(QSize(1, 1));
    return QRect(room.x() + (room.width() - s.width()) / 2, room.y() + (room.height() - s.height()) / 2, s.width(), s.height());
}

QIcon thumb(const QImage& img)
{
    const int k = 2; // sharp on large screens too
    QImage t(QSize(kThumb, kThumb) * k, QImage::Format_ARGB32_Premultiplied);
    t.fill(Qt::transparent);
    QPainter p(&t);
    const QRect r = fitted(img.size(), t.rect());
    checkers(p, r, 4 * k);
    p.setRenderHint(QPainter::SmoothPixmapTransform, r.width() < img.width());
    p.drawImage(r, img);
    p.end();
    QIcon icon;
    const QPixmap pm = QPixmap::fromImage(t);
    icon.addPixmap(pm, QIcon::Normal);
    icon.addPixmap(pm, QIcon::Selected);
    return icon;
}

struct BehindChoice {
    const char* name;
    int before, after;
};
constexpr BehindChoice kBehind[] = {{"Previous frame", 1, 0}, {"Previous 2 frames", 2, 0}, {"Previous 3 frames", 3, 0},
                                    {"Next frame", 0, 1}, {"Previous and next", 1, 1}, {"Nothing", 0, 0}};

} // namespace

// Where the animation plays. A click starts and stops it.
class SpritePanel::Stage : public QWidget
{
public:
    explicit Stage(SpritePanel* p) : QWidget(p), m_panel(p)
    {
        setMinimumHeight(120);
        setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Expanding);
        setToolTip("Click to play or stop");
        setCursor(Qt::PointingHandCursor);
    }
    QSize sizeHint() const override { return {260, 190}; }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.fillRect(rect(), Look::ui(QColor(0x26, 0x26, 0x26)));
        if (m_panel->m_shown < 0)
            return;
        const QImage& img = m_panel->picture(m_panel->m_shown);
        if (img.isNull())
            return;
        const QRect r = fitted(img.size(), rect().adjusted(4, 4, -4, -4));
        checkers(p, r, 8);
        p.setRenderHint(QPainter::SmoothPixmapTransform, r.width() < img.width());
        p.drawImage(r, img);
    }
    void mousePressEvent(QMouseEvent* e) override
    {
        if (e->button() == Qt::LeftButton)
            m_panel->setPlaying(!m_panel->m_playing);
    }

private:
    SpritePanel* m_panel;
};

class SpritePanel::Strip : public QListWidget
{
public:
    explicit Strip(SpritePanel* p) : QListWidget(p), m_panel(p) {}

protected:
    void dropEvent(QDropEvent* e) override
    {
        const int from = currentRow();
        const QPoint at = e->position().toPoint();
        QListWidgetItem* target = itemAt(at);
        const int to = target ? row(target) : count() - 1;
        e->setDropAction(Qt::IgnoreAction);
        e->accept();
        if (from >= 0 && to >= 0 && from != to)
            QTimer::singleShot(0, this, [this, from, to] { emit m_panel->command(QString("move:%1:%2").arg(from).arg(to)); });
    }

private:
    SpritePanel* m_panel;
};

SpritePanel::SpritePanel(QWidget* parent) : QWidget(parent)
{
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    m_pages = new QStackedWidget(this);
    outer->addWidget(m_pages);

    auto send = [this](const QString& what) { return [this, what] { emit command(what); }; };
    auto push = [&](QWidget* on, const QString& text, const QString& tip, const QString& what) {
        auto* b = new QPushButton(text, on);
        b->setFocusPolicy(Qt::NoFocus);
        b->setToolTip(tip);
        b->setMinimumWidth(10);
        connect(b, &QPushButton::clicked, this, send(what));
        return b;
    };

    // ---- nothing yet
    auto* empty = new QWidget(this);
    auto* el = new QVBoxLayout(empty);
    el->setContentsMargins(12, 12, 12, 12);
    auto* words = new QLabel("Draw a figure frame by frame, see it move, and put all of its animations on one sprite sheet.\n\n"
                             "The canvas is as big as one frame, and every frame is a layer.", empty);
    words->setWordWrap(true);
    el->addWidget(words);
    el->addSpacing(8);
    m_useLayers = push(empty, "Use the Layers as Frames", "Every layer becomes a frame, the lowest one first. The Background stays behind them.", "layers");
    el->addWidget(m_useLayers);
    el->addWidget(push(empty, "Start with an Empty Frame", "What is in the picture now stays behind the frames while you draw", "start"));
    el->addWidget(push(empty, "Take a Sprite Sheet Apart…", "The open picture is a sprite sheet: its pictures become the frames", "split"));
    el->addStretch();
    m_pages->addWidget(empty);

    // ---- the animation
    auto* page = new QWidget(this);
    auto* all = new QVBoxLayout(page);
    all->setContentsMargins(8, 8, 8, 8);
    all->setSpacing(6);
    auto* row = new QHBoxLayout;
    m_anims = new QComboBox(page);
    m_anims->setFocusPolicy(Qt::NoFocus);
    m_anims->setToolTip("The animations, in the order of the sheet");
    m_anims->setMinimumWidth(60);
    m_anims->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    connect(m_anims, &QComboBox::activated, this, [this](int i) { emit command(QString("anim:%1").arg(i)); });
    row->addWidget(m_anims, 1);
    row->addWidget(push(page, "New Animation", "Another animation for the same figure, such as Jump", "start"));
    all->addLayout(row);

    m_stage = new Stage(this);
    all->addWidget(m_stage, 3);

    row = new QHBoxLayout;
    auto tool = [&](const QString& icon, const QString& tip) {
        auto* b = new QToolButton(page);
        b->setText(icon);
        b->setToolTip(tip);
        b->setFocusPolicy(Qt::NoFocus);
        b->setAutoRaise(true);
        row->addWidget(b);
        return b;
    };
    connect(tool("◀", "Previous frame"), &QToolButton::clicked, this, send("previous"));
    m_play = tool("▶", "Play");
    connect(m_play, &QToolButton::clicked, this, [this] { setPlaying(!m_playing); });
    connect(tool("▶|", "Next frame"), &QToolButton::clicked, this, send("next"));
    row->addStretch();
    m_way = new QComboBox(page);
    m_way->setFocusPolicy(Qt::NoFocus);
    m_way->addItems({"Over and over", "Back and forth", "Once"});
    m_way->setToolTip("How the animation repeats");
    connect(m_way, &QComboBox::activated, this, [this](int i) { emit command(QString("way:%1").arg(i)); });
    row->addWidget(m_way);
    all->addLayout(row);

    row = new QHBoxLayout;
    m_speed = new ScrubField("Speed:", 1, 60, " fps", true, page);
    m_speed->setToolTip("Frames per second. Every animation has its own speed.");
    m_speed->setDefaultValue(12);
    connect(m_speed, &ScrubField::valueChanged, this, [this](int v) { m_timer->setInterval(1000 / std::max(1, v)); });
    connect(m_speed, &ScrubField::editingFinished, this, [this] { emit command(QString("speed:%1").arg(m_speed->value())); });
    row->addWidget(m_speed);
    row->addStretch();
    m_count = new ScrubField("Frames:", 1, 200, "", false, page);
    m_count->setToolTip("How many frames the animation has. More: empty ones are added at the end. Fewer: the last ones go away.");
    connect(m_count, &ScrubField::editingFinished, this, [this] {
        if (!m_filling)
            emit command(QString("count:%1").arg(m_count->value()));
    });
    row->addWidget(m_count);
    all->addLayout(row);

    m_strip = new Strip(this);
    m_strip->setViewMode(QListView::IconMode);
    m_strip->setFlow(QListView::LeftToRight);
    m_strip->setWrapping(true);
    m_strip->setResizeMode(QListView::Adjust);
    m_strip->setMovement(QListView::Snap);
    m_strip->setIconSize(QSize(kThumb, kThumb));
    m_strip->setGridSize(QSize(kThumb + 10, kThumb + 22));
    m_strip->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_strip->setDragDropMode(QAbstractItemView::InternalMove);
    m_strip->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_strip->setContextMenuPolicy(Qt::CustomContextMenu);
    m_strip->setMinimumHeight(kThumb + 28);
    m_strip->setStyleSheet("QListWidget { background: #262626; border: none; } QListWidget::item { color: #ccc; } QListWidget::item:selected { background: #3d5a80; }");
    connect(m_strip, &QListWidget::currentRowChanged, this, [this](int i) {
        if (!m_filling && i >= 0)
            emit command(QString("frame:%1").arg(i));
    });
    connect(m_strip, &QListWidget::itemSelectionChanged, this, [this] {
        if (m_filling)
            return;
        m_at = 0;
        updateTexts();
    });
    connect(m_strip, &QListWidget::customContextMenuRequested, this, [this, send](const QPoint& p) {
        QMenu m(this);
        m.addAction("New Frame", this, send("new"));
        m.addAction("Copy Frame", this, send("copy"));
        m.addAction("Delete Frame", this, send("delete"));
        m.addSeparator();
        m.addAction("New Animation from Selected Frames", this, send("fromFrames"));
        m.exec(m_strip->viewport()->mapToGlobal(p));
    });
    all->addWidget(m_strip, 4);
    m_note = new QLabel(page);
    m_note->setWordWrap(true);
    m_note->setEnabled(false);
    all->addWidget(m_note);
    row = new QHBoxLayout;
    row->addWidget(push(page, "New Frame", "An empty frame after this one", "new"));
    row->addWidget(push(page, "Copy", "A copy of the selected frames, to go on from", "copy"));
    row->addWidget(push(page, "Delete", "Takes the selected frames away", "delete"));
    all->addLayout(row);

    row = new QHBoxLayout;
    row->addWidget(new QLabel("Show behind:", page));
    m_behind = new QComboBox(page);
    m_behind->setFocusPolicy(Qt::NoFocus);
    m_behind->setToolTip("Which frames are seen faded behind the one you draw. They are only there to help and never part of the picture.");
    m_behind->setMinimumWidth(60);
    for (const BehindChoice& b : kBehind)
        m_behind->addItem(b.name);
    connect(m_behind, &QComboBox::activated, this, [this](int i) {
        Sprites::Behind b = Sprites::behind();
        b.before = kBehind[i].before;
        b.after = kBehind[i].after;
        Sprites::setBehind(b);
        showBehind();
        emit command("behind");
    });
    row->addWidget(m_behind, 1);
    m_strength = new ScrubField("", 5, 100, "%", true, page);
    m_strength->setToolTip("How strong they show");
    m_strength->setDefaultValue(35);
    connect(m_strength, &ScrubField::valueChanged, this, [this](int v) {
        Sprites::Behind b = Sprites::behind();
        b.strength = v;
        Sprites::setBehind(b);
        emit command("behind");
    });
    row->addWidget(m_strength);
    all->addLayout(row);
    all->addWidget(push(page, "Make Sprite Sheet…", "All animations on one sheet, a row for each", "sheet"));
    m_pages->addWidget(page);

    m_timer = new QTimer(this);
    m_timer->setTimerType(Qt::PreciseTimer);
    connect(m_timer, &QTimer::timeout, this, &SpritePanel::step);
    m_later = new QTimer(this);
    m_later->setSingleShot(true);
    m_later->setInterval(60);
    connect(m_later, &QTimer::timeout, this, &SpritePanel::refresh);
    showBehind();
    refresh();
}

void SpritePanel::setDocument(Document* doc)
{
    for (const auto& c : m_conns)
        disconnect(c);
    m_conns.clear();
    if (m_doc != doc) {
        setPlaying(false);
        m_pictures.clear();
        m_thumbs.clear();
        m_anim = 0;
    }
    m_doc = doc;
    if (doc) {
        m_conns << connect(doc, &Document::layersChanged, this, &SpritePanel::later);
        m_conns << connect(doc, &Document::activeLayerChanged, this, [this] {
            // Another frame's layer was picked (also by undo): that frame comes into view.
            if (m_doc)
                Sprites::follow(m_doc);
            later();
        });
    }
    refresh();
}

void SpritePanel::later()
{
    if (!m_later->isActive())
        m_later->start();
}

void SpritePanel::showEvent(QShowEvent* e)
{
    QWidget::showEvent(e);
    refresh();
    if (m_playing)
        m_timer->start();
}

void SpritePanel::hideEvent(QHideEvent* e)
{
    QWidget::hideEvent(e);
    m_timer->stop();
}

void SpritePanel::refresh()
{
    m_later->stop();
    const bool has = m_doc && Sprites::has(m_doc);
    m_pages->setCurrentIndex(has ? 1 : 0);
    if (!has) {
        for (auto* b : m_pages->widget(0)->findChildren<QPushButton*>())
            b->setEnabled(m_doc);
        m_useLayers->setEnabled(Sprites::canUseLayers(m_doc));
        setPlaying(false);
        m_shown = -1;
        m_ids.clear();
        m_strip->clear();
        return;
    }
    if (!isVisible())
        return;
    m_filling = true;
    const Sprites::Place p = Sprites::current(m_doc);
    const auto anims = Sprites::all(m_doc);
    QStringList names;
    for (const Layer* a : anims)
        names << a->name;
    QStringList had;
    for (int i = 0; i < m_anims->count(); ++i)
        had << m_anims->itemText(i);
    if (had != names) {
        m_anims->clear();
        m_anims->addItems(names);
    }
    m_anims->setCurrentIndex(int(std::find(anims.begin(), anims.end(), p.anim) - anims.begin()));
    m_speed->setValue(Sprites::speed(p.anim));
    m_timer->setInterval(1000 / Sprites::speed(p.anim));
    m_way->setCurrentIndex(Sprites::way(p.anim));

    const auto frames = Sprites::frames(p.anim);
    m_count->setValue(int(frames.size()));
    std::vector<quint64> ids;
    for (const Layer* f : frames)
        ids.push_back(f->id());
    if (ids != m_ids || m_anim != p.anim->id()) {
        if (m_anim != p.anim->id())
            m_at = 0;
        m_anim = p.anim->id();
        m_ids = ids;
        const int scroll = m_strip->verticalScrollBar()->value();
        m_strip->clear();
        m_thumbs.clear();
        for (size_t i = 0; i < ids.size(); ++i) {
            auto* item = new QListWidgetItem(QString::number(i + 1), m_strip);
            item->setTextAlignment(Qt::AlignHCenter);
        }
        m_strip->verticalScrollBar()->setValue(scroll);
    }
    for (size_t i = 0; i < ids.size(); ++i) {
        const quint64 key = Sprites::key(frames[i]);
        if (quint64& was = m_thumbs[ids[i]]; was != key) {
            was = key;
            m_strip->item(int(i))->setIcon(thumb(picture(int(i))));
        }
    }
    if (p.frame >= 0 && m_strip->currentRow() != p.frame) {
        m_strip->setCurrentRow(p.frame);
        m_strip->scrollToItem(m_strip->item(p.frame));
    }
    if (p.frame >= 0 && m_strip->selectedItems().isEmpty()) // (a new list has a current item that isn't selected)
        m_strip->item(p.frame)->setSelected(true);
    // Pictures of frames that are gone.
    std::set<quint64> alive;
    for (const Layer* a : anims)
        for (const Layer* f : Sprites::frames(a))
            alive.insert(f->id());
    for (auto it = m_pictures.begin(); it != m_pictures.end();)
        it = alive.count(it->first) ? std::next(it) : m_pictures.erase(it);
    if (!m_playing)
        m_shown = p.frame;
    else if (m_shown >= int(ids.size()))
        m_shown = 0;
    m_filling = false;
    updateTexts();
    m_stage->update();
}

const QImage& SpritePanel::picture(int frame)
{
    static const QImage none;
    if (!m_doc)
        return none;
    const auto list = Sprites::frames(Sprites::current(m_doc).anim);
    if (frame < 0 || frame >= int(list.size()))
        return none;
    const Layer* f = list[size_t(frame)];
    Kept& k = m_pictures[f->id()];
    if (const quint64 key = Sprites::key(f); k.key != key || k.image.isNull()) {
        k.image = Sprites::render(m_doc, f);
        if (std::max(k.image.width(), k.image.height()) > kStage)
            k.image = k.image.scaled(kStage, kStage, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        k.key = key;
    }
    return k.image;
}

std::vector<int> SpritePanel::selectedFrames() const
{
    std::vector<int> out;
    for (const QListWidgetItem* i : m_strip->selectedItems())
        out.push_back(m_strip->row(i));
    std::sort(out.begin(), out.end());
    if (out.empty() && m_doc)
        if (const int f = Sprites::current(m_doc).frame; f >= 0)
            out.push_back(f);
    return out;
}

std::vector<int> SpritePanel::played() const
{
    std::vector<int> chosen = selectedFrames();
    if (chosen.size() > 1)
        return chosen;
    chosen.clear();
    for (int i = 0; i < int(m_ids.size()); ++i)
        chosen.push_back(i);
    return chosen;
}

void SpritePanel::updateTexts()
{
    const size_t n = selectedFrames().size();
    m_note->setText(n > 1 ? QString("Only the %1 selected frames play.").arg(n) : QString("Hold Shift or Ctrl and click to play only some frames."));
}

void SpritePanel::setPlaying(bool on)
{
    if (on && (!m_doc || !Sprites::has(m_doc)))
        on = false;
    m_playing = on;
    m_play->setText(on ? "■" : "▶");
    m_play->setToolTip(on ? "Stop" : "Play");
    if (on) {
        m_at = -1;
        step();
        if (isVisible())
            m_timer->start();
    } else {
        m_timer->stop();
        if (m_doc)
            m_shown = Sprites::current(m_doc).frame;
        m_stage->update();
    }
}

void SpritePanel::step()
{
    if (!m_doc || !Sprites::has(m_doc)) {
        setPlaying(false);
        return;
    }
    const std::vector<int> list = played();
    const int i = Sprites::frameAt(++m_at, int(list.size()), Sprites::Way(m_way->currentIndex()));
    if (i < 0) { // played once
        setPlaying(false);
        return;
    }
    m_shown = list[size_t(i)];
    m_stage->update();
}

void SpritePanel::showBehind()
{
    const Sprites::Behind& b = Sprites::behind();
    int at = 0, i = 0;
    for (const BehindChoice& c : kBehind) {
        if (c.before == b.before && c.after == b.after)
            at = i;
        ++i;
    }
    m_behind->setCurrentIndex(at);
    m_strength->setValue(b.strength);
    m_strength->setEnabled(b.before > 0 || b.after > 0);
}

void SpritePanel::fillPanelMenu(QMenu* menu)
{
    const bool has = m_doc && Sprites::has(m_doc);
    auto add = [&](const QString& text, const QString& what, bool on = true) { menu->addAction(text, this, [this, what] { emit command(what); })->setEnabled(has && on); };
    add("Rename Animation…", "rename");
    add("Duplicate Animation", "duplicate");
    add("New Animation from Selected Frames", "fromFrames");
    add("Delete Animation", "remove");
    menu->addSeparator();
    const int at = m_anims->currentIndex();
    add("Move Up on the Sheet", "up", at > 0);
    add("Move Down on the Sheet", "down", at + 1 < m_anims->count());
    menu->addSeparator();
    menu->addAction("Add the Layers as an Animation", this, [this] { emit command("layers"); })->setEnabled(Sprites::canUseLayers(m_doc));
}
