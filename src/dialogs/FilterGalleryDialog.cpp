#include "dialogs/FilterGalleryDialog.h"
#include "dialogs/FilterDialog.h"

#include <QApplication>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QHash>
#include <QHeaderView>
#include <QJsonObject>
#include <QLabel>
#include <QListWidget>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QSplitter>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <cmath>

namespace {

const QStringList kGroups = {"Artistic", "Brush Strokes", "Distort", "Sketch", "Stylize", "Texture"};

// A small built-in picture for the effect thumbnails.
const QImage& sampleImage()
{
    static QImage img;
    if (img.isNull()) {
        img = QImage(84, 60, QImage::Format_ARGB32_Premultiplied);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing);
        QLinearGradient sky(0, 0, 0, 60);
        sky.setColorAt(0, QColor(70, 130, 210));
        sky.setColorAt(0.6, QColor(190, 210, 235));
        sky.setColorAt(0.61, QColor(90, 150, 70));
        sky.setColorAt(1, QColor(40, 90, 40));
        p.fillRect(img.rect(), sky);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(255, 210, 60));
        p.drawEllipse(QPointF(62, 16), 9, 9);
        p.setBrush(QColor(170, 60, 50));
        p.drawRect(14, 26, 24, 18);
        p.setBrush(QColor(110, 40, 40));
        p.drawPolygon(QPolygonF({QPointF(11, 27), QPointF(26, 15), QPointF(41, 27)}));
        p.setBrush(QColor(240, 230, 200));
        p.drawRect(23, 33, 6, 11);
    }
    return img;
}

QIcon thumbnail(const QString& id)
{
    static QHash<QString, QIcon> cache;
    auto it = cache.find(id);
    if (it != cache.end())
        return *it;
    QImage img = sampleImage().copy();
    Filters::run(id, img, {}, Filters::Context{img.size(), QPoint(), Qt::black, Qt::white});
    QPixmap pm = QPixmap::fromImage(img);
    QIcon icon;
    icon.addPixmap(pm, QIcon::Normal);
    icon.addPixmap(pm, QIcon::Selected);
    return cache[id] = icon;
}

} // namespace

// Large preview of the result; drag to look around when zoomed in.
class GalleryPreview : public QWidget
{
public:
    explicit GalleryPreview(QWidget* parent) : QWidget(parent) { setMinimumSize(420, 360); setCursor(Qt::OpenHandCursor); }
    QImage image;           // result to show (already at display scale)
    double zoom = 1.0;      // 0 = fit
    QPointF centre;         // source point shown in the middle (zoom >= 1)
    std::function<void()> moved;

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.fillRect(rect(), QColor(40, 40, 40));
        if (image.isNull())
            return;
        const QImage& img = image;
        QSizeF s = img.size();
        if (s.width() > width() || s.height() > height())
            s.scale(size(), Qt::KeepAspectRatio);
        const QRectF r((width() - s.width()) / 2, (height() - s.height()) / 2, s.width(), s.height());
        p.setRenderHint(QPainter::SmoothPixmapTransform, zoom < 1);
        p.drawImage(r, img);
    }
    void mousePressEvent(QMouseEvent* e) override { m_last = e->position(); setCursor(Qt::ClosedHandCursor); }
    void mouseMoveEvent(QMouseEvent* e) override
    {
        if (!(e->buttons() & Qt::LeftButton) || zoom < 1)
            return;
        centre -= (e->position() - m_last) / zoom;
        m_last = e->position();
        if (moved)
            moved();
    }
    void mouseReleaseEvent(QMouseEvent*) override { setCursor(Qt::OpenHandCursor); }

private:
    QPointF m_last;
};

bool FilterGalleryDialog::isGalleryEffect(const QString& id)
{
    const Filters::Def* d = Filters::find(id);
    return d && d->menu.startsWith("Gallery/");
}

FilterGalleryDialog::FilterGalleryDialog(const QImage& source, const QPoint& sourceOffset, const Filters::Context& ctx,
                                         const QJsonArray& stack, const QString& selectId, QWidget* parent)
    : QDialog(parent)
    , m_source(source)
    , m_sourceOffset(sourceOffset)
    , m_ctx(ctx)
    , m_stack(stack)
{
    setWindowTitle("Filter Gallery");
    setSizeGripEnabled(true);
    m_timer = new QTimer(this);
    m_timer->setSingleShot(true);
    m_timer->setInterval(150);
    connect(m_timer, &QTimer::timeout, this, &FilterGalleryDialog::updatePreview);

    // Preview + zoom
    m_preview = new GalleryPreview(this);
    m_preview->centre = QPointF(source.width() / 2.0, source.height() / 2.0);
    m_preview->moved = [this] { schedulePreview(); };
    m_zoom = new QComboBox(this);
    m_zoom->addItems({"Fit in View", "25%", "50%", "100%", "200%"});
    m_zoom->setCurrentIndex(3);
    connect(m_zoom, qOverload<int>(&QComboBox::currentIndexChanged), this, [this] { schedulePreview(); });
    auto* left = new QWidget(this);
    auto* ll = new QVBoxLayout(left);
    ll->setContentsMargins(0, 0, 0, 0);
    ll->addWidget(m_preview, 1);
    auto* zl = new QHBoxLayout;
    zl->addWidget(new QLabel("Zoom:", this));
    zl->addWidget(m_zoom);
    zl->addStretch();
    ll->addLayout(zl);

    // Effects by group, with thumbnails.
    m_tree = new QTreeWidget(this);
    m_tree->setHeaderHidden(true);
    m_tree->setIconSize(QSize(84, 60));
    m_tree->setIndentation(8);
    m_tree->setMinimumWidth(230);
    m_effectCombo = new QComboBox(this);
    for (const QString& g : kGroups) {
        auto* gi = new QTreeWidgetItem(m_tree, {g});
        gi->setFlags(Qt::ItemIsEnabled);
        for (const Filters::Def& d : Filters::all())
            if (d.menu == "Gallery/" + g) {
                auto* it = new QTreeWidgetItem(gi, {d.name});
                it->setData(0, Qt::UserRole, d.id);
                it->setIcon(0, thumbnail(d.id));
                m_effectCombo->addItem(d.name, d.id);
            }
    }
    connect(m_tree, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* it) {
        const QString id = it->data(0, Qt::UserRole).toString();
        if (!id.isEmpty())
            selectEffect(id);
        else
            it->setExpanded(!it->isExpanded());
    });
    connect(m_effectCombo, qOverload<int>(&QComboBox::activated), this, [this](int i) { selectEffect(m_effectCombo->itemData(i).toString()); });

    // Settings + effect layers
    auto* right = new QWidget(this);
    right->setMinimumWidth(320);
    auto* rl = new QVBoxLayout(right);
    rl->setContentsMargins(0, 0, 0, 0);
    rl->addWidget(m_effectCombo);
    m_paramBox = new QVBoxLayout;
    rl->addLayout(m_paramBox);
    rl->addStretch();
    rl->addWidget(new QLabel("Effect layers (applied from the bottom up):", this));
    m_layers = new QListWidget(this);
    m_layers->setMinimumHeight(130);
    rl->addWidget(m_layers);
    auto* addBtn = new QToolButton(this);
    addBtn->setText("New effect layer");
    auto* delBtn = new QToolButton(this);
    delBtn->setText("Delete effect layer");
    auto* bl = new QHBoxLayout;
    bl->addStretch();
    bl->addWidget(addBtn);
    bl->addWidget(delBtn);
    rl->addLayout(bl);
    connect(m_layers, &QListWidget::currentRowChanged, this, [this](int row) {
        if (row >= 0)
            showLayer(int(m_stack.size()) - 1 - row);
    });
    connect(m_layers, &QListWidget::itemChanged, this, [this](QListWidgetItem* it) {
        const int i = int(m_stack.size()) - 1 - m_layers->row(it);
        QJsonObject o = m_stack.at(i).toObject();
        o["hidden"] = it->checkState() != Qt::Checked;
        m_stack[i] = o;
        schedulePreview();
    });
    connect(addBtn, &QToolButton::clicked, this, [this] {
        // A copy of the current effect goes on top, like the familiar gallery.
        m_stack.insert(m_current + 1, m_stack.at(m_current));
        m_current += 1;
        rebuildLayerList();
        showLayer(m_current);
        schedulePreview();
    });
    connect(delBtn, &QToolButton::clicked, this, [this] {
        if (m_stack.size() <= 1)
            return;
        m_stack.removeAt(m_current);
        m_current = std::clamp(m_current - 1, 0, int(m_stack.size()) - 1);
        rebuildLayerList();
        showLayer(m_current);
        schedulePreview();
    });

    auto* split = new QSplitter(this);
    split->addWidget(left);
    split->addWidget(m_tree);
    split->addWidget(right);
    split->setStretchFactor(0, 1);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto* lay = new QVBoxLayout(this);
    lay->addWidget(split, 1);
    lay->addWidget(buttons);
    resize(1180, 720);

    if (m_stack.isEmpty())
        m_stack.append(QJsonObject{{"id", isGalleryEffect(selectId) ? selectId : QString("dryBrush")}, {"params", QJsonObject()}});
    m_current = int(m_stack.size()) - 1;
    if (isGalleryEffect(selectId) && m_stack.at(m_current).toObject().value("id").toString() != selectId)
        m_stack[m_current] = QJsonObject{{"id", selectId}, {"params", QJsonObject()}};
    rebuildLayerList();
    showLayer(m_current);
    schedulePreview();
}

void FilterGalleryDialog::rebuildLayerList()
{
    const QSignalBlocker b(m_layers);
    m_layers->clear();
    for (int i = int(m_stack.size()) - 1; i >= 0; --i) {
        const QJsonObject o = m_stack.at(i).toObject();
        const Filters::Def* d = Filters::find(o.value("id").toString());
        auto* it = new QListWidgetItem(d ? d->name : o.value("id").toString(), m_layers);
        it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
        it->setCheckState(o.value("hidden").toBool() ? Qt::Unchecked : Qt::Checked);
    }
    m_layers->setCurrentRow(int(m_stack.size()) - 1 - m_current);
}

void FilterGalleryDialog::showLayer(int index)
{
    m_current = std::clamp(index, 0, int(m_stack.size()) - 1);
    const QJsonObject o = m_stack.at(m_current).toObject();
    const QString id = o.value("id").toString();
    const Filters::Def* d = Filters::find(id);
    if (!d)
        return;
    m_effectCombo->setCurrentIndex(m_effectCombo->findData(id));
    for (QTreeWidgetItemIterator it(m_tree); *it; ++it)
        if ((*it)->data(0, Qt::UserRole).toString() == id) {
            const QSignalBlocker b(m_tree);
            m_tree->setCurrentItem(*it);
            (*it)->parent()->setExpanded(true);
        }
    delete m_panel;
    m_panel = new FilterParamPanel(*d, o.value("params").toObject(), this);
    m_paramBox->addWidget(m_panel);
    connect(m_panel, &FilterParamPanel::changed, this, [this] {
        QJsonObject cur = m_stack.at(m_current).toObject();
        cur["params"] = m_panel->params();
        m_stack[m_current] = cur;
        schedulePreview();
    });
}

void FilterGalleryDialog::selectEffect(const QString& id)
{
    QJsonObject cur = m_stack.at(m_current).toObject();
    if (cur.value("id").toString() == id)
        return;
    cur["id"] = id;
    cur["params"] = QJsonObject();
    m_stack[m_current] = cur;
    rebuildLayerList();
    showLayer(m_current);
    schedulePreview();
}

void FilterGalleryDialog::schedulePreview() { m_timer->start(); }

void FilterGalleryDialog::updatePreview()
{
    if (m_source.isNull())
        return;
    static const double zooms[] = {0, 0.25, 0.5, 1.0, 2.0};
    double zoom = zooms[std::clamp(m_zoom->currentIndex(), 0, 4)];
    const QSize view = m_preview->size();
    if (zoom == 0)
        zoom = std::min(1.0, std::min(view.width() / double(m_source.width()), view.height() / double(m_source.height())));
    m_preview->zoom = zoom;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    QImage work;
    Filters::Context c = m_ctx;
    if (zoom < 1) {
        // Smaller than 100%: the filters run on a scaled-down copy (sizes look a bit stronger).
        work = m_source.scaled(m_source.size() * zoom, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        c.docSize = m_ctx.docSize * zoom;
        c.offset = m_sourceOffset * zoom;
    } else {
        const QSizeF want(view.width() / zoom, view.height() / zoom);
        QPointF& ce = m_preview->centre;
        ce.setX(std::clamp(ce.x(), want.width() / 2, std::max(want.width() / 2, m_source.width() - want.width() / 2)));
        ce.setY(std::clamp(ce.y(), want.height() / 2, std::max(want.height() / 2, m_source.height() - want.height() / 2)));
        const QRect r = QRect(QPoint(int(ce.x() - want.width() / 2), int(ce.y() - want.height() / 2)), want.toSize()) & m_source.rect();
        work = m_source.copy(r);
        c.offset = m_sourceOffset + r.topLeft();
    }
    Filters::run("filterGallery", work, QJsonObject{{"stack", m_stack}}, c);
    if (zoom > 1)
        work = work.scaled(work.size() * zoom);
    QImage shown(work.size(), QImage::Format_ARGB32_Premultiplied);
    {
        // Checkerboard under transparent parts.
        QPainter p(&shown);
        for (int y = 0; y < shown.height(); y += 8)
            for (int x = 0; x < shown.width(); x += 8)
                p.fillRect(x, y, 8, 8, ((x + y) / 8) % 2 ? QColor(204, 204, 204) : Qt::white);
        p.drawImage(0, 0, work);
    }
    m_preview->image = shown;
    m_preview->update();
    QApplication::restoreOverrideCursor();
}
