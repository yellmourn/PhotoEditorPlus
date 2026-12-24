#include "panels/SwatchesPanel.h"
#include "looks/Icons.h"

#include "SwatchLibrary.h"

#include <QFileDialog>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollArea>
#include <QSettings>
#include <QTimer>
#include <QToolButton>
#include <QToolTip>
#include <QVBoxLayout>

class SwatchGrid : public QWidget
{
public:
    explicit SwatchGrid(SwatchesPanel* panel) : QWidget(panel), m_panel(panel)
    {
        setMouseTracking(true);
        connect(SwatchLibrary::instance(), &SwatchLibrary::changed, this, [this] { updateGeometry(); update(); });
    }
    static constexpr int kCell = 16, kGap = 2;
    int columns() const { return std::max(1, (width() - kGap) / (kCell + kGap)); }
    int indexAt(const QPoint& p) const
    {
        const int c = (p.x() - kGap) / (kCell + kGap), r = (p.y() - kGap) / (kCell + kGap);
        if (c < 0 || c >= columns() || r < 0)
            return -1;
        const int i = r * columns() + c;
        return i < int(SwatchLibrary::instance()->swatches().size()) ? i : -1;
    }
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int w) const override
    {
        const int cols = std::max(1, (w - kGap) / (kCell + kGap));
        const int n = int(SwatchLibrary::instance()->swatches().size());
        return kGap + ((n + cols - 1) / cols) * (kCell + kGap);
    }
    QSize sizeHint() const override { return QSize(200, heightForWidth(200)); }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        const auto& sw = SwatchLibrary::instance()->swatches();
        const int cols = columns();
        for (int i = 0; i < int(sw.size()); ++i) {
            const QRect r(kGap + (i % cols) * (kCell + kGap), kGap + (i / cols) * (kCell + kGap), kCell, kCell);
            p.fillRect(r, sw[size_t(i)].color);
            p.setPen(i == m_hover ? QColor(230, 230, 230) : QColor(20, 20, 20));
            p.drawRect(r.adjusted(0, 0, -1, -1));
        }
    }
    void mouseMoveEvent(QMouseEvent* e) override
    {
        const int i = indexAt(e->position().toPoint());
        if (i != m_hover) {
            m_hover = i;
            update();
            if (i >= 0) {
                const auto& s = SwatchLibrary::instance()->swatches()[size_t(i)];
                QToolTip::showText(e->globalPosition().toPoint(), s.name.isEmpty() ? s.color.name().toUpper() : s.name, this);
            }
        }
    }
    void leaveEvent(QEvent*) override { m_hover = -1; update(); }
    void mousePressEvent(QMouseEvent* e) override
    {
        const int i = indexAt(e->position().toPoint());
        auto* lib = SwatchLibrary::instance();
        if (e->button() == Qt::RightButton) {
            QMenu menu(this);
            if (i >= 0) {
                menu.addAction("Rename Swatch…", [this, i, lib] {
                    bool ok = false;
                    const QString n = QInputDialog::getText(this, "Rename Swatch", "Name:", QLineEdit::Normal,
                                                            lib->swatches()[size_t(i)].name, &ok);
                    if (ok)
                        lib->rename(i, n);
                });
                menu.addAction("Delete Swatch", [lib, i] { lib->remove(i); });
            }
            menu.exec(e->globalPosition().toPoint());
            return;
        }
        if (i < 0)
            return;
        const QColor c = lib->swatches()[size_t(i)].color;
        if (e->modifiers() & (Qt::ControlModifier | Qt::AltModifier))
            emit m_panel->backgroundPicked(c);
        else
            emit m_panel->foregroundPicked(c);
    }

private:
    SwatchesPanel* m_panel;
    int m_hover = -1;
};

// One row of recently used foreground colours (newest first), saved in QSettings swatches/recent.
class RecentRow : public QWidget
{
public:
    explicit RecentRow(SwatchesPanel* panel) : QWidget(panel), m_panel(panel)
    {
        setMouseTracking(true);
        setFixedHeight(SwatchGrid::kCell + 2 * SwatchGrid::kGap);
        setToolTip("Recently used colors");
        for (const QString& n : QSettings().value("swatches/recent").toStringList()) {
            const QColor c(n);
            if (c.isValid())
                m_colors.push_back(c);
        }
    }
    static constexpr int kMax = 16;
    void push(const QColor& c)
    {
        const QColor k = c.toRgb();
        if (!m_colors.isEmpty() && m_colors.front().rgb() == k.rgb())
            return;
        for (int i = int(m_colors.size()) - 1; i >= 0; --i)
            if (m_colors[i].rgb() == k.rgb())
                m_colors.removeAt(i);
        m_colors.prepend(k);
        while (m_colors.size() > kMax)
            m_colors.removeLast();
        QStringList names;
        for (const QColor& x : m_colors)
            names << x.name();
        QSettings().setValue("swatches/recent", names);
        update();
    }
    void clear()
    {
        m_colors.clear();
        QSettings().remove("swatches/recent");
        update();
    }
    const QList<QColor>& colors() const { return m_colors; }

protected:
    int indexAt(const QPoint& p) const
    {
        const int i = (p.x() - SwatchGrid::kGap) / (SwatchGrid::kCell + SwatchGrid::kGap);
        return (p.x() >= SwatchGrid::kGap && i >= 0 && i < int(m_colors.size())) ? i : -1;
    }
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        const int k = SwatchGrid::kCell, g = SwatchGrid::kGap;
        for (int i = 0; i < int(m_colors.size()); ++i) {
            const QRect r(g + i * (k + g), g, k, k);
            if (r.right() > width())
                break;
            p.fillRect(r, m_colors[i]);
            p.setPen(i == m_hover ? QColor(230, 230, 230) : QColor(20, 20, 20));
            p.drawRect(r.adjusted(0, 0, -1, -1));
        }
        if (m_colors.isEmpty()) {
            p.setPen(QColor(120, 120, 120));
            p.drawText(rect().adjusted(4, 0, 0, 0), Qt::AlignVCenter | Qt::AlignLeft, "Recent colors appear here");
        }
    }
    void mouseMoveEvent(QMouseEvent* e) override
    {
        const int i = indexAt(e->position().toPoint());
        if (i != m_hover) {
            m_hover = i;
            update();
            if (i >= 0)
                QToolTip::showText(e->globalPosition().toPoint(), m_colors[i].name().toUpper(), this);
        }
    }
    void leaveEvent(QEvent*) override { m_hover = -1; update(); }
    void mousePressEvent(QMouseEvent* e) override
    {
        const int i = indexAt(e->position().toPoint());
        if (i < 0)
            return;
        const QColor c = m_colors[i];
        if (e->button() == Qt::RightButton) {
            QMenu menu(this);
            menu.addAction("Add to Swatches", [c] { SwatchLibrary::instance()->add(c); });
            menu.addAction("Clear Recent Colors", [this] { clear(); });
            menu.exec(e->globalPosition().toPoint());
            return;
        }
        if (e->modifiers() & (Qt::ControlModifier | Qt::AltModifier))
            emit m_panel->backgroundPicked(c);
        else
            emit m_panel->foregroundPicked(c);
    }

private:
    SwatchesPanel* m_panel;
    QList<QColor> m_colors;
    int m_hover = -1;
};

SwatchesPanel::SwatchesPanel(QWidget* parent) : QWidget(parent)
{
    m_grid = new SwatchGrid(this);
    m_recent = new RecentRow(this);
    // A colour counts as "used" once it has stayed the foreground colour for a moment
    // (dragging in the colour picker would otherwise fill the row with in-between shades).
    m_recentTimer = new QTimer(this);
    m_recentTimer->setSingleShot(true);
    m_recentTimer->setInterval(1200);
    connect(m_recentTimer, &QTimer::timeout, this, [this] { m_recent->push(m_fg); });
    auto* scroll = new QScrollArea(this);
    scroll->setWidget(m_grid);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setStyleSheet("QScrollArea { background: #262626; } QWidget#qt_scrollarea_viewport { background: #262626; }");

    auto button = [this](const QString& icon, const QString& text, const QString& tip) {
        auto* b = new QToolButton(this);
        if (!icon.isEmpty())
            b->setIcon(Icons::get(icon));
        else
            b->setText(text);
        b->setToolTip(tip);
        b->setAutoRaise(true);
        return b;
    };
    auto* add = button(":/icons/layer-new.svg", "", "Add the foreground color as a swatch");
    auto* menuBtn = button("", "☰", "Swatch options");
    menuBtn->setPopupMode(QToolButton::InstantPopup);
    auto* menu = new QMenu(menuBtn);
    menu->addAction("Load Swatches…", this, [this] {
        const QString f = QFileDialog::getOpenFileName(this, "Load Swatches", {}, "Color Swatches (*.aco)");
        QString err;
        if (!f.isEmpty() && !SwatchLibrary::instance()->load(f, true, &err))
            QMessageBox::warning(this, "Load Swatches", err);
    });
    menu->addAction("Replace Swatches…", this, [this] {
        const QString f = QFileDialog::getOpenFileName(this, "Replace Swatches", {}, "Color Swatches (*.aco)");
        QString err;
        if (!f.isEmpty() && !SwatchLibrary::instance()->load(f, false, &err))
            QMessageBox::warning(this, "Replace Swatches", err);
    });
    menu->addAction("Save Swatches…", this, [this] {
        QString f = QFileDialog::getSaveFileName(this, "Save Swatches", "Swatches.aco", "Color Swatches (*.aco)");
        QString err;
        if (!f.isEmpty() && !SwatchLibrary::instance()->save(f, &err))
            QMessageBox::warning(this, "Save Swatches", err);
    });
    menu->addSeparator();
    menu->addAction("Clear Recent Colors", this, [this] { m_recent->clear(); });
    menu->addAction("Reset Swatches", this, [] { SwatchLibrary::instance()->resetToDefaults(); });
    menuBtn->setMenu(menu);
    connect(add, &QToolButton::clicked, this, [this] { SwatchLibrary::instance()->add(m_fg); });

    auto* bottom = new QHBoxLayout;
    bottom->addStretch();
    bottom->addWidget(menuBtn);
    bottom->addWidget(add);
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(4, 4, 4, 4);
    lay->setSpacing(3);
    lay->addWidget(m_recent);
    lay->addWidget(scroll, 1);
    lay->addLayout(bottom);
}

void SwatchesPanel::setForeground(const QColor& c)
{
    if (c == m_fg)
        return;
    m_fg = c;
    m_recentTimer->start();
}

void SwatchesPanel::noteColorUsed(const QColor& c)
{
    m_recent->push(c);
}

QList<QColor> SwatchesPanel::recentColors() const
{
    return m_recent->colors();
}
