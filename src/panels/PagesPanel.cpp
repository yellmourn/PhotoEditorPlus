#include "PagesPanel.h"

#include "Document.h"
#include "Pages.h"
#include "looks/Icons.h"
#include "looks/Look.h"

#include <QAbstractScrollArea>
#include <QCheckBox>
#include <QContextMenuEvent>
#include <QHBoxLayout>
#include <QHelpEvent>
#include <QLabel>
#include <QMenu>
#include <QPainter>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QTimer>
#include <QToolButton>
#include <QToolTip>
#include <QVBoxLayout>

#include <algorithm>
#include <set>

namespace {

constexpr int kCell = 84;    // room for one page
constexpr int kTall = 104;
constexpr int kText = 18;
constexpr int kGap = 14;

} // namespace

class PagesPanel::Grid : public QAbstractScrollArea
{
public:
    explicit Grid(PagesPanel* panel) : QAbstractScrollArea(panel), m_panel(panel)
    {
        setFrameShape(QFrame::NoFrame);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setFocusPolicy(Qt::NoFocus);
        viewport()->setMouseTracking(true);
        m_draw.setInterval(30);
        connect(&m_draw, &QTimer::timeout, this, [this] { drawNext(); });
        m_live.setSingleShot(true);
        m_live.setInterval(350);
        connect(&m_live, &QTimer::timeout, this, [this] {
            if (m_doc)
                m_liveThumb = Pages::thumbnail(m_doc, m_doc->livePage());
            viewport()->update();
        });
    }

    void setDocument(Document* d)
    {
        if (d != m_doc) {
            m_selected.clear();
            m_liveThumb = {};
            verticalScrollBar()->setValue(0);
        }
        m_doc = d;
        relayout();
    }

    void pagesChanged()
    {
        // The page being worked on is always among the highlighted ones.
        if (m_doc) {
            const quint64 live = m_doc->livePage();
            const PageSetPtr set = m_doc->pageList();
            for (auto it = m_selected.begin(); it != m_selected.end();)
                it = set && set->find(*it) ? std::next(it) : m_selected.erase(it);
            if (live != m_shown || !m_selected.count(live))
                m_selected = {live};
            if (live != m_shown)
                m_liveThumb = {};
            m_shown = live;
        }
        relayout();
        show(m_shown);
        pictureChanged();
    }

    void pictureChanged()
    {
        if (isVisible() && !m_live.isActive())
            m_live.start();
    }

    std::vector<quint64> selected() const
    {
        std::vector<quint64> out;
        for (const Item& i : m_items)
            if (m_selected.count(i.id))
                out.push_back(i.id);
        if (out.empty() && m_doc)
            out.push_back(m_doc->livePage());
        return out;
    }

    bool ready() const { return !m_draw.isActive() && !m_live.isActive(); }

protected:
    struct Item {
        quint64 id;
        int index;            // place among the pages; -1 = a master page
        QRectF cell;          // everything, with the number below
        QRectF page;          // the picture
        QString text;
    };

    void relayout()
    {
        m_items.clear();
        m_masterTop = -1;
        int y = 10;
        if (m_doc) {
            const PageSetPtr set = m_doc->pageList();
            const int width = viewport()->width();
            // Pages of a spread touch each other; what stands in a row otherwise has a gap.
            const auto flow = [&](const std::vector<std::vector<int>>& groups, const std::vector<DocPagePtr>& pages, bool masters) {
                const int wide = masters || !set || !set->facing ? kCell : 2 * kCell;
                const int perRow = std::max(1, (width - kGap) / (wide + kGap));
                const int left = std::max(4, (width - perRow * wide - (perRow - 1) * kGap) / 2);
                int column = 0;
                for (const auto& group : groups) {
                    if (column == perRow) {
                        column = 0;
                        y += kTall + kText + kGap;
                    }
                    const double x = left + column * (wide + kGap);
                    for (size_t k = 0; k < group.size(); ++k) {
                        if (group[k] < 0)
                            continue;
                        const DocPagePtr p = pages.empty() ? nullptr : pages[size_t(group[k])];
                        const bool live = !p || p->id == m_doc->livePage();
                        const QSizeF s = QSizeF(live ? m_doc->size() : p->size).scaled(kCell, kTall, Qt::KeepAspectRatio);
                        Item it;
                        it.id = p ? p->id : m_doc->livePage();
                        it.index = masters ? -1 : group[k];
                        it.cell = QRectF(x + k * kCell, y, kCell, kTall + kText);
                        // Facing pages lie against the fold.
                        const double px = group.size() < 2 ? it.cell.center().x() - s.width() / 2 : k == 0 ? it.cell.right() - s.width() : it.cell.left();
                        it.page = QRectF(px, y + kTall - s.height(), s.width(), s.height());
                        it.text = masters ? p->name : QString::number(group[k] + 1);
                        m_items.push_back(it);
                    }
                    ++column;
                }
                y += kTall + kText + kGap;
            };
            if (!set) {
                flow({{0}}, {}, false);
            } else {
                std::vector<std::vector<int>> groups;
                if (set->facing)
                    groups = set->spreads();
                else
                    for (int i = 0; i < int(set->pages.size()); ++i)
                        groups.push_back({i});
                flow(groups, set->pages, false);
                if (!set->masters.empty()) {
                    m_masterTop = y;
                    y += 26;
                    groups.clear();
                    for (int i = 0; i < int(set->masters.size()); ++i)
                        groups.push_back({i});
                    flow(groups, set->masters, true);
                }
            }
        }
        verticalScrollBar()->setRange(0, std::max(0, y - viewport()->height()));
        verticalScrollBar()->setPageStep(viewport()->height());
        verticalScrollBar()->setSingleStep(30);
        viewport()->update();
        if (m_doc && !m_draw.isActive())
            m_draw.start();
    }

    void show(quint64 id)
    {
        for (const Item& i : m_items) {
            if (i.id != id)
                continue;
            QScrollBar* bar = verticalScrollBar();
            if (i.cell.top() < bar->value())
                bar->setValue(int(i.cell.top()) - 8);
            else if (i.cell.bottom() > bar->value() + viewport()->height())
                bar->setValue(int(i.cell.bottom()) + 8 - viewport()->height());
        }
    }

    // One small picture at a time, those that can be seen first, so the program stays quick.
    void drawNext()
    {
        if (!m_doc || !isVisible()) {
            m_draw.stop();
            return;
        }
        const Item* next = nullptr;
        for (const Item& i : m_items) {
            if (Pages::hasThumbnail(m_doc, i.id))
                continue;
            const QRectF r = i.cell.translated(0, -verticalScrollBar()->value());
            if (r.bottom() > 0 && r.top() < viewport()->height()) {
                next = &i;
                break;
            }
            if (!next)
                next = &i;
        }
        if (!next) {
            m_draw.stop();
            return;
        }
        const quint64 id = next->id;
        if (Pages::thumbnail(m_doc, id).isNull())
            m_draw.stop(); // can't be read
        viewport()->update();
    }

    void showEvent(QShowEvent* e) override
    {
        QAbstractScrollArea::showEvent(e);
        relayout();
        pictureChanged();
    }

    void resizeEvent(QResizeEvent* e) override
    {
        QAbstractScrollArea::resizeEvent(e);
        relayout();
    }

    void paintEvent(QPaintEvent*) override
    {
        QPainter p(viewport());
        p.fillRect(viewport()->rect(), Look::ui(QColor(0x26, 0x26, 0x26)));
        if (!m_doc)
            return;
        p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
        p.translate(0, -verticalScrollBar()->value());
        const PageSetPtr set = m_doc->pageList();
        QFont f = p.font();
        f.setPixelSize(11);
        p.setFont(f);
        const QColor words = Look::ui(QColor(0xc8, 0xc8, 0xc8));
        if (m_masterTop >= 0) {
            p.setPen(Look::ui(QColor(0x3c, 0x3c, 0x3c)));
            p.drawLine(QPointF(8, m_masterTop + 0.5), QPointF(viewport()->width() - 8, m_masterTop + 0.5));
            p.setPen(words);
            p.drawText(QRectF(10, m_masterTop + 4, viewport()->width() - 20, 18), Qt::AlignVCenter, "Master Pages");
        }
        for (const Item& i : m_items) {
            const bool live = i.id == m_doc->livePage(), marked = m_selected.count(i.id) > 0;
            QImage img = live ? m_liveThumb : QImage();
            const DocPagePtr page = set ? set->find(i.id) : nullptr;
            if (!live && page)
                img = page->thumb();
            p.fillRect(i.page.translated(1.5, 1.5), QColor(0, 0, 0, 70));
            p.fillRect(i.page, Qt::white);
            if (!img.isNull())
                p.drawImage(i.page, img);
            if (live || marked) {
                p.setPen(QPen(Look::accent(), live ? 2.5 : 1.5));
                p.setBrush(Qt::NoBrush);
                p.drawRect(i.page.adjusted(-1, -1, 1, 1));
            }
            // The number, on the color of the highlight for the page being worked on.
            const QRectF line(i.cell.left(), i.cell.top() + kTall + 3, i.cell.width(), kText - 3);
            const QString text = p.fontMetrics().elidedText(i.text, Qt::ElideRight, int(line.width()) - 8);
            if (live) {
                const double w = p.fontMetrics().horizontalAdvance(text) + 12;
                p.setPen(Qt::NoPen);
                p.setBrush(Look::accent());
                p.drawRoundedRect(QRectF(line.center().x() - w / 2, line.top(), w, line.height()), 7, 7);
            }
            p.setPen(live ? Look::accentText() : words);
            p.drawText(line, Qt::AlignCenter, text);
            // The master page it uses, in the outer top corner.
            const DocPagePtr master = page && page->usesMaster ? set->find(page->usesMaster) : nullptr;
            if (master) {
                const QString mark = master->name.section(' ', -1).left(2);
                const QRectF tag(i.page.right() - 17, i.page.top() + 3, 14, 14);
                p.setPen(Qt::NoPen);
                p.setBrush(QColor(0, 0, 0, 150));
                p.drawRoundedRect(tag, 3, 3);
                p.setPen(Qt::white);
                p.drawText(tag, Qt::AlignCenter, mark);
            }
        }
        if (m_dragging && m_before >= 0) {
            const QLineF l = markerAt(m_before);
            p.setPen(QPen(Look::accent(), 3));
            p.drawLine(l);
        }
    }

    const Item* itemAt(const QPointF& pos) const
    {
        const QPointF at = pos + QPointF(0, verticalScrollBar()->value());
        for (const Item& i : m_items)
            if (i.cell.contains(at))
                return &i;
        return nullptr;
    }

    // Where dragged pages would land: in front of which page.
    int dropAt(const QPointF& pos) const
    {
        const QPointF at = pos + QPointF(0, verticalScrollBar()->value());
        int best = -1;
        double far = 1e9;
        for (const Item& i : m_items) {
            if (i.index < 0)
                continue;
            const double dy = std::max({0.0, i.cell.top() - at.y(), at.y() - i.cell.bottom()});
            for (int side = 0; side < 2; ++side) {
                const double d = dy * 4 + std::fabs((side ? i.cell.right() : i.cell.left()) - at.x());
                if (d < far) {
                    far = d;
                    best = i.index + side;
                }
            }
        }
        return best;
    }

    QLineF markerAt(int before) const
    {
        const Item* last = nullptr;
        for (const Item& i : m_items) {
            if (i.index < 0)
                continue;
            if (i.index == before)
                return QLineF(i.cell.left() - 1, i.cell.top(), i.cell.left() - 1, i.cell.top() + kTall);
            last = &i;
        }
        return last ? QLineF(last->cell.right() + 1, last->cell.top(), last->cell.right() + 1, last->cell.top() + kTall) : QLineF();
    }

    void mousePressEvent(QMouseEvent* e) override
    {
        const Item* hit = itemAt(e->position());
        m_pressed = 0;
        if (!hit || !m_doc)
            return;
        const quint64 id = hit->id;
        const bool masterHit = hit->index < 0;
        if (e->button() == Qt::RightButton) {
            if (!m_selected.count(id))
                m_selected = {id};
            viewport()->update();
            return;
        }
        if (e->button() != Qt::LeftButton)
            return;
        m_pressAt = e->position();
        if (e->modifiers() & Qt::ControlModifier) {
            if (m_selected.count(id) && m_selected.size() > 1 && id != m_doc->livePage())
                m_selected.erase(id);
            else
                m_selected.insert(id);
        } else if ((e->modifiers() & Qt::ShiftModifier) && !masterHit) {
            const int from = std::max(0, Pages::current(m_doc));
            m_selected.clear();
            for (const Item& i : m_items)
                if (i.index >= std::min(from, hit->index) && i.index <= std::max(from, hit->index))
                    m_selected.insert(i.id);
        } else {
            m_pressed = id;
            if (m_selected.count(id) && m_selected.size() > 1)
                return; // maybe the whole group is dragged: looked at when the button comes up
            m_selected = {id};
        }
        viewport()->update();
    }

    void mouseMoveEvent(QMouseEvent* e) override
    {
        if (!(e->buttons() & Qt::LeftButton) || !m_pressed || !m_doc)
            return;
        if (!m_dragging && (e->position() - m_pressAt).manhattanLength() > 8) {
            const PageSetPtr set = m_doc->pageList();
            m_dragging = set && set->indexOf(m_pressed) >= 0 && set->pages.size() > 1;
        }
        if (!m_dragging)
            return;
        viewport()->setCursor(Qt::ClosedHandCursor);
        const double y = e->position().y();
        if (y < 16 || y > viewport()->height() - 16)
            verticalScrollBar()->setValue(verticalScrollBar()->value() + (y < 16 ? -12 : 12));
        m_before = dropAt(e->position());
        viewport()->update();
    }

    void mouseReleaseEvent(QMouseEvent* e) override
    {
        if (e->button() != Qt::LeftButton)
            return;
        const quint64 id = m_pressed;
        const bool dragged = m_dragging;
        const int before = m_before;
        m_pressed = 0;
        m_dragging = false;
        m_before = -1;
        viewport()->unsetCursor();
        viewport()->update();
        if (!id || !m_doc)
            return;
        if (dragged) {
            std::vector<quint64> ids;
            for (const Item& i : m_items)
                if (i.index >= 0 && m_selected.count(i.id))
                    ids.push_back(i.id);
            if (!ids.empty() && before >= 0)
                emit m_panel->movePages(ids, before);
            return;
        }
        m_selected = {id};
        emit m_panel->openPage(id);
    }

    void mouseDoubleClickEvent(QMouseEvent* e) override
    {
        const Item* hit = itemAt(e->position());
        if (hit && hit->index < 0 && e->position().y() + verticalScrollBar()->value() > hit->cell.top() + kTall)
            emit m_panel->command("renameMaster");
    }

    void contextMenuEvent(QContextMenuEvent* e) override
    {
        if (!m_doc)
            return;
        QMenu menu(this);
        m_panel->fillPanelMenu(&menu);
        menu.exec(e->globalPos());
    }

    bool viewportEvent(QEvent* e) override
    {
        if (e->type() == QEvent::ToolTip) {
            auto* he = static_cast<QHelpEvent*>(e);
            const Item* hit = itemAt(he->pos());
            QString text;
            if (hit && m_doc) {
                const PageSetPtr set = m_doc->pageList();
                const DocPagePtr page = set ? set->find(hit->id) : nullptr;
                const DocPagePtr master = page && page->usesMaster ? set->find(page->usesMaster) : nullptr;
                text = hit->index < 0 ? hit->text + ": what is on it shows on every page that uses it"
                                      : Pages::label(m_doc, hit->id) + (master ? ", uses " + master->name : QString());
            }
            QToolTip::showText(he->globalPos(), text, viewport());
            return true;
        }
        return QAbstractScrollArea::viewportEvent(e);
    }

private:
    PagesPanel* m_panel;
    QPointer<Document> m_doc;
    std::vector<Item> m_items;
    std::set<quint64> m_selected;
    quint64 m_shown = 0;
    int m_masterTop = -1;
    QImage m_liveThumb;
    QTimer m_draw, m_live;
    quint64 m_pressed = 0;
    QPointF m_pressAt;
    bool m_dragging = false;
    int m_before = -1;
};

PagesPanel::PagesPanel(QWidget* parent) : QWidget(parent)
{
    m_grid = new Grid(this);
    m_facing = new QCheckBox("Facing Pages", this);
    m_facing->setToolTip("Pages lie side by side, like in a booklet: you see both, and work on the one you click");
    m_where = new QLabel(this);
    m_where->setStyleSheet("color: #a0a0a0;");
    auto* top = new QHBoxLayout;
    top->setContentsMargins(8, 6, 8, 6);
    top->addWidget(m_facing);
    top->addStretch();
    top->addWidget(m_where);

    m_hint = new QLabel("Add pages to make a booklet, a flyer with two sides or a brochure. All of them stay in one file.", this);
    m_hint->setWordWrap(true);
    m_hint->setStyleSheet("color: #a0a0a0; padding: 6px 10px;");

    const auto button = [this](const char* icon, const char* tip, const char* what) {
        auto* b = new QToolButton(this);
        b->setIcon(Icons::get(QString(":/icons/%1.svg").arg(icon)));
        b->setToolTip(tip);
        b->setAutoRaise(true);
        connect(b, &QToolButton::clicked, this, [this, what] { emit command(what); });
        return b;
    };
    m_master = button("master-new", "New master page: what is on it shows on every page that uses it", "newMaster");
    m_copy = button("duplicate", "Duplicate the highlighted pages", "duplicate");
    m_add = button("layer-new", "Add a page after this one", "add");
    m_remove = button("trash", "Delete the highlighted pages", "remove");
    auto* bottom = new QHBoxLayout;
    bottom->setContentsMargins(4, 2, 4, 2);
    bottom->addStretch();
    for (QToolButton* b : {m_master, m_copy, m_add, m_remove})
        bottom->addWidget(b);

    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(0);
    lay->addLayout(top);
    lay->addWidget(m_grid, 1);
    lay->addWidget(m_hint);
    lay->addLayout(bottom);
    connect(m_facing, &QCheckBox::toggled, this, [this] { emit command("facing"); });
    refresh();
}

void PagesPanel::setDocument(Document* doc)
{
    if (doc == m_doc)
        return;
    for (const auto& c : m_conns)
        disconnect(c);
    m_conns.clear();
    m_doc = doc;
    if (doc) {
        m_conns << connect(doc, &Document::pagesChanged, this, [this] {
            refresh();
            m_grid->pagesChanged();
        });
        m_conns << connect(doc, &Document::imageChanged, this, [this] { m_grid->pictureChanged(); });
        m_conns << connect(doc, &Document::sizeChanged, this, [this] { m_grid->pagesChanged(); });
    }
    m_grid->setDocument(doc);
    m_grid->pagesChanged();
    refresh();
}

std::vector<quint64> PagesPanel::selected() const { return m_grid->selected(); }

bool PagesPanel::sizesReady() const { return m_grid->ready(); }

void PagesPanel::refresh()
{
    const bool many = m_doc && m_doc->hasPages();
    const int at = Pages::current(m_doc), n = Pages::count(m_doc);
    m_where->setText(!m_doc ? QString() : at >= 0 ? QString("%1 of %2").arg(at + 1).arg(n) : Pages::label(m_doc, m_doc->livePage()));
    const QSignalBlocker quiet(m_facing);
    m_facing->setChecked(many && m_doc->pageList()->facing);
    m_facing->setEnabled(m_doc);
    m_hint->setVisible(m_doc && !many);
    for (QToolButton* b : {m_master, m_copy, m_add})
        b->setEnabled(m_doc);
    m_remove->setEnabled(many && (n > 1 || at < 0));
}

void PagesPanel::fillPanelMenu(QMenu* menu)
{
    const bool many = m_doc && m_doc->hasPages();
    const PageSetPtr set = many ? m_doc->pageList() : nullptr;
    const auto ids = selected();
    const bool masters = many && std::any_of(ids.begin(), ids.end(), [&](quint64 id) { return set->indexOf(id) < 0; });
    const auto add = [&](const QString& text, const QString& what, bool on = true) {
        QAction* a = menu->addAction(text, this, [this, what] { emit command(what); });
        a->setEnabled(m_doc && on);
        return a;
    };
    add("Add Page", "add");
    add("Add Pages…", "addMany");
    add("Insert Pages from File…", "insertFile");
    add(ids.size() > 1 ? "Duplicate Pages" : "Duplicate Page", "duplicate");
    add(masters ? "Delete Master Page" : ids.size() > 1 ? "Delete Pages" : "Delete Page", "remove", many && (masters || int(ids.size()) < Pages::count(m_doc)));
    menu->addSeparator();
    if (masters) {
        add("Rename Master Page…", "renameMaster");
        add("Use on All Pages", "masterAll");
        add("Use on Left Pages", "masterLeft", set->facing);
        add("Use on Right Pages", "masterRight", set->facing);
    } else {
        QMenu* use = menu->addMenu("Master Page");
        use->setEnabled(many && !set->masters.empty());
        if (many) {
            const DocPagePtr first = set->find(ids.empty() ? 0 : ids.front());
            const auto pick = [&](const QString& name, quint64 id) {
                QAction* a = use->addAction(name, this, [this, id] { emit command("useMaster:" + QString::number(id)); });
                a->setCheckable(true);
                a->setChecked(first && first->usesMaster == id);
            };
            pick("None", 0);
            for (const DocPagePtr& m : set->masters)
                pick(m->name, m->id);
        }
        add("Unlink from Master Page", "detach", many && set->find(m_doc->livePage()) && set->find(m_doc->livePage())->usesMaster);
    }
    add("New Master Page", "newMaster");
    add("New Master from This Page", "masterFromPage");
    menu->addSeparator();
    QAction* facing = add("Facing Pages", "facing");
    facing->setCheckable(true);
    facing->setChecked(many && set->facing);
    QAction* cover = add("First Page Is a Cover", "cover", many && set->facing);
    cover->setCheckable(true);
    cover->setChecked(!many || set->cover);
    menu->addSeparator();
    add("Export Pages…", "export");
}
