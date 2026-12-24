#include "panels/PixelArtPanel.h"

#include "Document.h"
#include "PixelArt.h"
#include "ToolSettings.h"
#include "looks/Look.h"

#include <QCheckBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QToolTip>
#include <QVBoxLayout>

#include <algorithm>

// The palette as small squares: click = paint with it, right-click = take it out.
class PixelArtPanel::Colors : public QWidget
{
public:
    explicit Colors(PixelArtPanel* p) : QWidget(p), m_panel(p)
    {
        setMouseTracking(true);
        QSizePolicy s(QSizePolicy::Preferred, QSizePolicy::Preferred);
        s.setHeightForWidth(true);
        setSizePolicy(s);
    }
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int w) const override
    {
        const int n = std::max(1, count()), cols = std::max(1, w / kSize);
        return (n + cols - 1) / cols * kSize + 1;
    }
    QSize sizeHint() const override { return {200, heightForWidth(std::max(width(), 200))}; }

protected:
    static constexpr int kSize = 18;
    int count() const { return int(PixelArt::of(m_panel->m_doc).palette.size()); }
    int at(const QPoint& p) const
    {
        const int cols = std::max(1, width() / kSize), i = p.y() / kSize * cols + p.x() / kSize;
        return p.x() / kSize < cols && i >= 0 && i < count() ? i : -1;
    }
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        const auto& pal = PixelArt::of(m_panel->m_doc).palette;
        if (pal.empty()) {
            p.setPen(Look::ui(QColor(150, 150, 150)));
            p.drawText(rect(), Qt::AlignCenter, "No palette yet");
            return;
        }
        const int cols = std::max(1, width() / kSize);
        for (int i = 0; i < int(pal.size()); ++i) {
            const QRect r(i % cols * kSize, i / cols * kSize, kSize - 1, kSize - 1);
            p.fillRect(r, QColor(pal[size_t(i)]));
            const bool now = QColor(pal[size_t(i)]).rgb() == m_panel->m_settings->foreground.rgb();
            p.setPen(now ? QColor(255, 255, 255) : QColor(0, 0, 0, 110));
            p.drawRect(r.adjusted(0, 0, -1, -1));
            if (now) {
                p.setPen(Qt::black);
                p.drawRect(r.adjusted(1, 1, -2, -2));
            }
        }
    }
    void mousePressEvent(QMouseEvent* e) override
    {
        const int i = at(e->pos());
        if (i < 0)
            return;
        if (e->button() == Qt::RightButton) {
            QMenu m(this);
            m.addAction("Remove from Palette", this, [this, i] { emit m_panel->command(QString("paletteRemove:%1").arg(i)); });
            m.exec(e->globalPosition().toPoint());
            return;
        }
        emit m_panel->colorPicked(QColor(PixelArt::of(m_panel->m_doc).palette[size_t(i)]));
        update();
    }
    void mouseMoveEvent(QMouseEvent* e) override
    {
        const int i = at(e->pos());
        if (i >= 0)
            QToolTip::showText(e->globalPosition().toPoint(), QColor(PixelArt::of(m_panel->m_doc).palette[size_t(i)]).name().toUpper(), this);
    }

private:
    PixelArtPanel* m_panel;
};

// The tiles: a click takes one, dragging takes a block of them.
class PixelArtPanel::Tiles : public QWidget
{
public:
    explicit Tiles(PixelArtPanel* p) : QWidget(p), m_panel(p)
    {
        QSizePolicy s(QSizePolicy::Preferred, QSizePolicy::Minimum);
        s.setHeightForWidth(true);
        setSizePolicy(s);
    }
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int w) const override
    {
        const int cols = columns(w);
        return (count() + cols - 1) / cols * (cell().height() + 1) + 2;
    }

protected:
    const PixelArt::Data& data() const { return PixelArt::of(m_panel->m_doc); }
    int count() const { return int(data().tiles.size()); }
    QSize cell() const
    {
        // Whole steps larger, so that every pixel stays a square.
        const QSize t = data().tile;
        const int big = std::max(t.width(), t.height());
        if (big > 48)
            return t.scaled(48, 48, Qt::KeepAspectRatio);
        return t * std::max(1, 34 / big);
    }
    int columns(int w) const { return std::clamp((w - 1) / (cell().width() + 1), 1, 16); }
    QPoint place(const QPoint& p) const
    {
        const QSize c = cell();
        const int cols = columns(width()), rows = std::max(1, (count() + cols - 1) / cols);
        return {std::clamp(p.x() / (c.width() + 1), 0, cols - 1), std::clamp(p.y() / (c.height() + 1), 0, rows - 1)};
    }
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        const PixelArt::Data& d = data();
        const QSize c = cell();
        const int cols = columns(width());
        const auto& chosen = m_panel->m_settings->tiles;
        for (int i = 0; i < count(); ++i) {
            const QRect r(1 + i % cols * (c.width() + 1), 1 + i / cols * (c.height() + 1), c.width(), c.height());
            for (int y = 0; y < r.height(); y += 6)
                for (int x = 0; x < r.width(); x += 6)
                    p.fillRect(QRect(r.x() + x, r.y() + y, std::min(6, r.width() - x), std::min(6, r.height() - y)), (x / 6 + y / 6) % 2 ? QColor(120, 120, 120) : QColor(90, 90, 90));
            p.drawImage(r, d.tiles[size_t(i)]);
            const bool on = m_drag ? QRect(m_from, m_to).normalized().contains(i % cols, i / cols)
                                   : std::any_of(chosen.begin(), chosen.end(), [&](quint32 t) { return (t & PixelArt::Index) == quint32(i + 1); });
            if (on) {
                p.setPen(QPen(QColor(0x3b, 0x9c, 0xff), 2));
                p.drawRect(r);
            }
        }
    }
    void mousePressEvent(QMouseEvent* e) override
    {
        if (e->button() != Qt::LeftButton || count() == 0)
            return;
        m_from = m_to = place(e->pos());
        m_drag = true;
        update();
    }
    void mouseMoveEvent(QMouseEvent* e) override
    {
        if (!m_drag)
            return;
        m_to = place(e->pos());
        update();
    }
    void mouseReleaseEvent(QMouseEvent*) override
    {
        if (!m_drag)
            return;
        m_drag = false;
        const QRect r = QRect(m_from, m_to).normalized();
        const int cols = columns(width());
        std::vector<quint32> t;
        for (int y = r.top(); y <= r.bottom(); ++y)
            for (int x = r.left(); x <= r.right(); ++x)
                t.push_back(y * cols + x < count() ? quint32(y * cols + x + 1) : 0);
        m_panel->m_settings->tiles = t;
        m_panel->m_settings->tilesWide = r.width();
        emit m_panel->tilesPicked();
        update();
    }

private:
    PixelArtPanel* m_panel;
    bool m_drag = false;
    QPoint m_from, m_to;
};

PixelArtPanel::PixelArtPanel(ToolSettings* settings, QWidget* parent) : QWidget(parent), m_settings(settings)
{
    auto* all = new QVBoxLayout(this);
    all->setContentsMargins(8, 8, 8, 8);
    all->setSpacing(6);
    auto heading = [&](const QString& t, QLabel** more) {
        auto* row = new QHBoxLayout;
        auto* l = new QLabel("<b>" + t + "</b>", this);
        *more = new QLabel(this);
        (*more)->setEnabled(false);
        row->addWidget(l);
        row->addStretch();
        row->addWidget(*more);
        all->addLayout(row);
    };
    auto button = [&](QHBoxLayout* row, const QString& text, const QString& tip, const QString& what) {
        auto* b = new QPushButton(text, this);
        b->setFocusPolicy(Qt::NoFocus);
        b->setToolTip(tip);
        b->setMinimumWidth(10);
        if (!what.isEmpty())
            connect(b, &QPushButton::clicked, this, [this, what] { emit command(what); });
        row->addWidget(b, int(text.size()));
        m_needDoc.push_back(b);
        return b;
    };
    auto check = [&](QHBoxLayout* row, const QString& text, const QString& tip, const QString& what) {
        auto* c = new QCheckBox(text, this);
        c->setFocusPolicy(Qt::NoFocus);
        c->setToolTip(tip);
        connect(c, &QCheckBox::clicked, this, [this, what] { emit command(what); });
        row->addWidget(c);
        m_needDoc.push_back(c);
        return c;
    };
    heading("Palette", &m_colorText);
    m_colors = new Colors(this);
    all->addWidget(m_colors);
    auto* row = new QHBoxLayout;
    QPushButton* choose = button(row, "Choose", "Ready-made palettes, the picture's own colors, or a palette file", {});
    auto* menu = new QMenu(choose);
    connect(menu, &QMenu::aboutToShow, this, [this, menu] {
        menu->clear();
        paletteMenu(menu);
    });
    choose->setMenu(menu);
    button(row, "Add Color", "Adds the foreground color to the palette", "paletteAdd");
    button(row, "Apply", "Brings the active layer to the colors of the palette", "snap");
    all->addLayout(row);
    row = new QHBoxLayout;
    m_lock = check(row, "Lock Colors", "Whatever you paint, paste or filter takes the nearest color of the palette", "lock");
    m_hard = check(row, "Hard Edges", "No half transparent pixels while the colors are locked", "hard");
    row->addStretch();
    all->addLayout(row);
    all->addSpacing(6);
    heading("Tiles", &m_tileText);
    row = new QHBoxLayout;
    button(row, "From Layer", "Cuts the active layer into tiles. Squares that look the same become one tile.", "tileCut");
    button(row, "New Map", "A new, empty tile layer", "tileMap");
    button(row, "Size", "Another tile size (starts a new set of tiles)", "tileSize");
    all->addLayout(row);
    m_together = nullptr;
    row = new QHBoxLayout;
    m_together = check(row, "Change All Copies", "On: painting on a tile changes it everywhere. Off: the place you paint on gets a tile of its own.", "together");
    row->addStretch();
    all->addLayout(row);
    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setMinimumHeight(70);
    m_tiles = new Tiles(this);
    scroll->setWidget(m_tiles);
    all->addWidget(scroll, 1);
    refresh();
}

void PixelArtPanel::paletteMenu(QMenu* m)
{
    for (int n : {8, 16, 32, 64})
        m->addAction(QString("From This Picture, %1 Colors").arg(n), this, [this, n] { emit command(QString("paletteFrom:%1").arg(n)); });
    m->addSeparator();
    const auto& list = PixelArt::palettes();
    for (int i = 0; i < int(list.size()); ++i) {
        QPixmap icon(48, 14);
        icon.fill(Qt::transparent);
        QPainter p(&icon);
        const int n = std::min(8, int(list[size_t(i)].colors.size()));
        for (int k = 0; k < n; ++k)
            p.fillRect(QRectF(48.0 * k / n, 1, 48.0 / n + 0.5, 12), QColor(list[size_t(i)].colors[size_t(k * int(list[size_t(i)].colors.size()) / n)]));
        p.end();
        m->addAction(QIcon(icon), list[size_t(i)].name, this, [this, i] { emit command(QString("palette:%1").arg(i)); });
    }
    m->addSeparator();
    m->addAction("Load Palette…", this, [this] { emit command("paletteLoad"); });
    m->addAction("Save Palette…", this, [this] { emit command("paletteSave"); })->setEnabled(!PixelArt::of(m_doc).palette.empty());
    m->addAction("Empty the Palette", this, [this] { emit command("paletteClear"); })->setEnabled(!PixelArt::of(m_doc).palette.empty());
}

void PixelArtPanel::fillPanelMenu(QMenu* menu)
{
    const bool tiles = !PixelArt::of(m_doc).tiles.empty();
    menu->addAction("Remove Unused Tiles", this, [this] { emit command("tileClean"); })->setEnabled(tiles);
    menu->addAction("Copy Tile", this, [this] { emit command("tileCopy"); })->setEnabled(tiles);
    menu->addAction("Export Tile Map…", this, [this] { emit command("tileExport"); })->setEnabled(tiles);
}

void PixelArtPanel::setDocument(Document* doc)
{
    for (const auto& c : m_conns)
        disconnect(c);
    m_conns.clear();
    m_doc = doc;
    if (doc)
        m_conns << connect(doc, &Document::layersChanged, this, &PixelArtPanel::refresh);
    refresh();
}

void PixelArtPanel::refresh()
{
    const PixelArt::Data& d = PixelArt::of(m_doc);
    for (QWidget* w : m_needDoc)
        w->setEnabled(m_doc);
    m_lock->setEnabled(m_doc && !d.palette.empty());
    m_hard->setEnabled(m_doc && d.lock);
    m_lock->setChecked(d.lock);
    m_hard->setChecked(d.hard);
    m_together->setChecked(d.together);
    m_together->setEnabled(!d.tiles.empty());
    m_colorText->setText(d.palette.empty() ? QString() : QString("%1 colors").arg(d.palette.size()));
    m_tileText->setText(QString("%1 x %2%3").arg(d.tile.width()).arg(d.tile.height()).arg(d.tiles.empty() ? QString() : QString(", %1 tiles").arg(d.tiles.size())));
    m_colors->updateGeometry();
    m_colors->update();
    m_tiles->updateGeometry();
    m_tiles->update();
}
