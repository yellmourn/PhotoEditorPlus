#include "panels/ChannelsPanel.h"
#include "looks/Look.h"

#include "Channels.h"
#include "ColorProfiles.h"
#include "Document.h"
#include "Layer.h"
#include "dialogs/ColorPickerDialog.h"
#include "QuickThumb.h"

#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include "dialogs/InkLibraryDialog.h"

#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QRadioButton>
#include <QSpinBox>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace {
constexpr int kChannelRole = Qt::UserRole + 1;
constexpr int kThumb = 34;

QIcon eyeIcon(bool on)
{
    QPixmap pm(20, 20);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    const QPointF c(10, 10);
    if (on) {
        QPainterPath eye;
        eye.moveTo(c.x() - 7, c.y());
        eye.quadTo(c.x(), c.y() - 7.5, c.x() + 7, c.y());
        eye.quadTo(c.x(), c.y() + 7.5, c.x() - 7, c.y());
        p.setPen(QPen(QColor(0x1c, 0x1c, 0x1c), 1.0));
        p.setBrush(QColor(0xec, 0xec, 0xec));
        p.drawPath(eye);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0x2a, 0x2a, 0x2a));
        p.drawEllipse(c, 2.6, 2.6);
    } else {
        p.setPen(QPen(Look::ui(QColor(0x6a, 0x6a, 0x6a)), 1.0));
        p.drawRect(QRectF(c.x() - 5.5, c.y() - 5.5, 11, 11));
    }
    p.end();
    QIcon icon(pm);
    icon.addPixmap(pm, QIcon::Selected); // no blue tint on the selected row
    return icon;
}

QIcon thumbIcon(const QImage& img)
{
    QPixmap pm(kThumb, kThumb);
    pm.fill(QColor(0x30, 0x30, 0x30));
    if (!img.isNull()) {
        QPainter p(&pm);
        const QSize s = img.size().scaled(kThumb - 2, kThumb - 2, Qt::KeepAspectRatio);
        p.drawImage(QRect((kThumb - s.width()) / 2, (kThumb - s.height()) / 2, s.width(), s.height()), img);
    }
    QIcon icon(pm);
    icon.addPixmap(pm, QIcon::Selected);
    return icon;
}

// The Channel Options dialog (also used for New Channel).
bool editOptions(QWidget* parent, AlphaChannel& c, const QString& title)
{
    QDialog dlg(parent);
    dlg.setWindowTitle(title);
    auto* form = new QFormLayout(&dlg);
    auto* name = new QLineEdit(c.name, &dlg);
    form->addRow("Name:", name);
    auto* masked = new QRadioButton("Masked Areas", &dlg);
    auto* selected = new QRadioButton("Selected Areas", &dlg);
    auto* spot = new QRadioButton("Spot Color", &dlg);
    (c.spot ? spot : c.colorMasked ? masked : selected)->setChecked(true);
    auto* box = new QVBoxLayout;
    box->addWidget(masked);
    box->addWidget(selected);
    box->addWidget(spot);
    form->addRow("Color Indicates:", box);
    const bool isNew = c.image.isNull();
    QColor color = c.color;
    auto* swatch = new QPushButton(&dlg);
    swatch->setFixedSize(40, 22);
    auto paintSwatch = [swatch, &color] { swatch->setStyleSheet(QString("/*color*/background: %1; border: 1px solid #111;").arg(color.name())); };
    paintSwatch();
    QObject::connect(swatch, &QPushButton::clicked, &dlg, [&dlg, &color, paintSwatch] {
        const QColor n = ColorPickerDialog::getColor(color, &dlg, "Channel Color");
        if (n.isValid()) {
            color = n;
            paintSwatch();
        }
    });
    auto* opacity = new QSpinBox(&dlg);
    opacity->setRange(0, 100);
    opacity->setSuffix(" %");
    opacity->setValue(c.opacity);
    auto* row = new QHBoxLayout;
    row->addWidget(swatch);
    auto* strength = new QLabel(&dlg);
    row->addWidget(strength);
    row->addWidget(opacity);
    auto* libraries = new QPushButton("Color Libraries…", &dlg);
    libraries->setToolTip("Pick a printing ink by its number (HKS, DIC, Pantone books and others)");
    row->addWidget(libraries);
    row->addStretch();
    form->addRow("Color:", row);
    QObject::connect(libraries, &QPushButton::clicked, &dlg, [&dlg, &color, paintSwatch, name] {
        InkLibraries::Ink ink;
        if (!InkLibraryDialog::pick(&dlg, color, ink))
            return;
        color = ink.color;
        paintSwatch();
        name->setText(ink.name); // the print shop goes by the name
    });
    auto* printed = new QLabel(QString("Printed with %1 (Edit > Color Management > Color Settings > Spot).")
                                   .arg(ColorProfiles::describe(ColorProfiles::workingSpot())), &dlg);
    printed->setStyleSheet("color: #9a9a9a;");
    form->addRow(QString(), printed);
    auto kindChanged = [=] {
        const bool on = spot->isChecked();
        strength->setText(on ? "Solidity:" : "Opacity:");
        opacity->setToolTip(on ? "How much the ink hides what is printed below it: 0% = clear ink, 100% = covers completely"
                               : "How strongly the color shows on screen");
        libraries->setVisible(on);
        printed->setVisible(on);
    };
    kindChanged();
    QObject::connect(spot, &QRadioButton::toggled, &dlg, [=](bool on) {
        if (isNew) {
            opacity->setValue(on ? 0 : 50); // inks are clear unless told otherwise
            const QString was = on ? "Alpha " : "Spot Color ", now = on ? "Spot Color " : "Alpha ";
            if (name->text().startsWith(was))
                name->setText(now + name->text().mid(was.size()));
        }
        kindChanged();
    });
    auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    QObject::connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    QObject::connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    form->addRow(bb);
    if (dlg.exec() != QDialog::Accepted)
        return false;
    c.name = name->text().trimmed().isEmpty() ? c.name : name->text().trimmed();
    c.spot = spot->isChecked();
    c.colorMasked = masked->isChecked();
    c.color = color;
    c.opacity = opacity->value();
    return true;
}
} // namespace

ChannelsPanel::ChannelsPanel(QWidget* parent)
    : QWidget(parent)
{
    m_tree = new QTreeWidget(this);
    m_tree->setColumnCount(3);
    m_tree->setHeaderHidden(true);
    m_tree->setRootIsDecorated(false);
    m_tree->setIconSize(QSize(kThumb, kThumb));
    m_tree->header()->setStretchLastSection(false);
    m_tree->header()->setSectionResizeMode(0, QHeaderView::Fixed);
    m_tree->header()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_tree->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    m_tree->setColumnWidth(0, 26);
    m_tree->setStyleSheet("QTreeWidget { background: #262626; border: none; } QTreeWidget::item { padding: 2px; }"
                          "QTreeWidget::item:selected { background: #4a4a4a; }");
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    m_tree->setSelectionMode(QAbstractItemView::SingleSelection);

    m_thumbTimer = new QTimer(this);
    m_thumbTimer->setSingleShot(true);
    m_thumbTimer->setInterval(400);
    connect(m_thumbTimer, &QTimer::timeout, this, &ChannelsPanel::refreshThumbs);

    auto mk = [this](const QString& text, const QString& tip, const std::function<void()>& fn) {
        auto* b = new QToolButton(this);
        b->setText(text);
        b->setToolTip(tip);
        b->setAutoRaise(true);
        connect(b, &QToolButton::clicked, this, fn);
        return b;
    };
    auto* bottom = new QHBoxLayout;
    bottom->setContentsMargins(4, 2, 4, 2);
    bottom->addStretch();
    bottom->addWidget(mk("⬚", "Load channel as selection", [this] {
        if (m_doc && m_doc->activeChannel() >= Channels::kComposite)
            loadAsSelection(m_doc->activeChannel() >= Channels::kAlphaBase ? m_doc->activeChannel() - Channels::kAlphaBase
                                                                            : -2 - std::max(0, m_doc->activeChannel()));
    }));
    bottom->addWidget(mk("◙", "Save selection as channel", [this] { saveSelection(); }));
    bottom->addWidget(mk("+", "Create new channel", [this] { newChannel(); }));
    bottom->addWidget(mk("🗑", "Delete current channel", [this] { deleteChannel(); }));
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(0);
    lay->addWidget(m_tree, 1);
    lay->addLayout(bottom);

    connect(m_tree, &QTreeWidget::itemPressed, this, [this](QTreeWidgetItem* it, int column) {
        if (!m_doc || m_updating)
            return;
        const int c = channelOf(it);
        const Qt::KeyboardModifiers mods = QApplication::keyboardModifiers();
        if (column == 0) {
            if (c == Channels::kComposite) {
                const int n = Channels::colorChannelNames(Channels::setup(m_doc).mode).size();
                bool all = true;
                for (int i = 0; i < n; ++i)
                    all = all && m_doc->channelVisible(i);
                for (int i = 0; i < n; ++i)
                    m_doc->setChannelVisible(i, !all || n == 1 ? true : false);
                if (all && n > 1)
                    m_doc->setChannelVisible(0, true);
            } else {
                m_doc->setChannelVisible(c, !m_doc->channelVisible(c));
            }
            return;
        }
        if (column == 1 && (mods & Qt::ControlModifier)) {
            // Ctrl-click the thumbnail: load as selection (Shift adds, Alt subtracts, Shift+Alt intersects).
            int op = 0;
            if ((mods & Qt::ShiftModifier) && (mods & Qt::AltModifier))
                op = 3;
            else if (mods & Qt::ShiftModifier)
                op = 1;
            else if (mods & Qt::AltModifier)
                op = 2;
            if (c >= Channels::kAlphaBase)
                loadAsSelection(c - Channels::kAlphaBase, op);
            else if (c >= 0)
                loadAsSelection(-2 - c, op);
            else
                loadAsSelection(-1, op);
            rebuild();
            return;
        }
        if ((mods & Qt::ShiftModifier) && c >= 0) {
            // Shift-click adds the channel to the ones shown.
            m_doc->setChannelVisible(c, true);
            return;
        }
        m_doc->setActiveChannel(c);
    });
    connect(m_tree, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* it, int column) {
        const int c = channelOf(it);
        if (column != 0 && c >= Channels::kAlphaBase)
            channelOptions(c - Channels::kAlphaBase);
    });
    connect(m_tree, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        if (!m_doc)
            return;
        QTreeWidgetItem* it = m_tree->itemAt(pos);
        const int c = it ? channelOf(it) : Channels::kComposite;
        if (it)
            m_doc->setActiveChannel(c);
        QMenu menu(this);
        menu.addAction("New Channel…", this, [this] { newChannel(); });
        QAction* dup = menu.addAction("Duplicate Channel…", this, [this] { duplicateChannel(); });
        QAction* del = menu.addAction("Delete Channel", this, [this] { deleteChannel(); });
        menu.addSeparator();
        QAction* opt = menu.addAction("Channel Options…", this, [this, c] { channelOptions(c - Channels::kAlphaBase); });
        dup->setEnabled(c >= 0);
        del->setEnabled(c >= Channels::kAlphaBase);
        opt->setEnabled(c >= Channels::kAlphaBase);
        menu.exec(m_tree->viewport()->mapToGlobal(pos));
    });
    rebuild();
}

void ChannelsPanel::setDocument(Document* doc)
{
    for (const auto& c : m_conns)
        disconnect(c);
    m_conns.clear();
    m_doc = doc;
    if (doc) {
        m_conns << connect(doc, &Document::channelsChanged, this, &ChannelsPanel::rebuild);
        m_conns << connect(doc, &Document::imageChanged, m_thumbTimer, qOverload<>(&QTimer::start));
    }
    rebuild();
}

int ChannelsPanel::channelOf(QTreeWidgetItem* it) const
{
    return it ? it->data(0, kChannelRole).toInt() : Channels::kComposite;
}

void ChannelsPanel::rebuild()
{
    m_updating = true;
    m_tree->clear();
    if (m_doc) {
        const ColorMode mode = Channels::setup(m_doc).mode;
        const QStringList names = Channels::colorChannelNames(mode);
        auto add = [this](int c, const QString& name, const QString& key) {
            auto* it = new QTreeWidgetItem(m_tree);
            it->setData(0, kChannelRole, c);
            it->setText(1, name);
            it->setText(2, key);
            it->setForeground(2, Look::ui(QColor(0x90, 0x90, 0x90)));
            it->setIcon(0, eyeIcon(c == Channels::kComposite ? !m_doc->showsSingleChannels() || [this] {
                const int n = Channels::colorChannelNames(Channels::setup(m_doc).mode).size();
                for (int i = 0; i < n; ++i)
                    if (!m_doc->channelVisible(i))
                        return false;
                return true;
            }() : m_doc->channelVisible(c)));
            if (m_doc->activeChannel() == c || (c >= 0 && c < Channels::kAlphaBase && m_doc->activeChannel() == Channels::kComposite))
                it->setSelected(true);
            return it;
        };
        if (names.size() > 1)
            add(Channels::kComposite, Channels::compositeName(mode), "Ctrl+2");
        for (int i = 0; i < names.size(); ++i)
            add(names.size() > 1 ? i : 0, names[i], QString("Ctrl+%1").arg(names.size() > 1 ? i + 3 : 2));
        const auto& alphas = Channels::list(m_doc).list;
        for (int i = 0; i < int(alphas.size()); ++i) {
            QTreeWidgetItem* it = add(Channels::kAlphaBase + i, alphas[size_t(i)].name,
                                      names.size() + 3 + i <= 9 ? QString("Ctrl+%1").arg(names.size() + 3 + i) : QString());
            if (alphas[size_t(i)].spot) {
                QFont f = it->font(1);
                f.setItalic(true);
                it->setFont(1, f);
            }
        }
    }
    m_updating = false;
    refreshThumbs();
}

void ChannelsPanel::refreshThumbs()
{
    if (!m_doc || m_doc->size().isEmpty())
        return;
    // Thumbnails from a small copy of the image.
    const QSize small = m_doc->size().scaled(kThumb * 2, kThumb * 2, Qt::KeepAspectRatio).expandedTo(QSize(1, 1));
    const QImage comp = quickThumb(m_doc->image(), small)
                            .convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const ColorMode mode = Channels::setup(m_doc).mode;
    const auto& alphas = Channels::list(m_doc).list;
    for (int r = 0; r < m_tree->topLevelItemCount(); ++r) {
        QTreeWidgetItem* it = m_tree->topLevelItem(r);
        const int c = channelOf(it);
        QImage thumb;
        if (c == Channels::kComposite) {
            thumb = QImage(comp.size(), QImage::Format_ARGB32_Premultiplied);
            thumb.fill(Qt::white);
            QPainter p(&thumb);
            p.drawImage(0, 0, comp);
        } else if (c >= Channels::kAlphaBase) {
            const int i = c - Channels::kAlphaBase;
            if (i < int(alphas.size()))
            {
                thumb = quickThumb(alphas[size_t(i)].image, small);
                if (!alphas[size_t(i)].colorMasked)
                    thumb.invertPixels(); // shown as ink: dark = selected
            }
        } else {
            thumb = QImage(comp.size(), QImage::Format_Grayscale8);
            for (int y = 0; y < comp.height(); ++y) {
                const QRgb* s = reinterpret_cast<const QRgb*>(comp.constScanLine(y));
                uchar* o = thumb.scanLine(y);
                for (int x = 0; x < comp.width(); ++x) {
                    const int a = qAlpha(s[x]);
                    o[x] = uchar(Channels::channelValue(mode, qRgb(qRed(s[x]) + 255 - a, qGreen(s[x]) + 255 - a, qBlue(s[x]) + 255 - a), c));
                }
            }
        }
        it->setIcon(1, thumbIcon(thumb));
    }
}

void ChannelsPanel::loadAsSelection(int alphaIndex, int op)
{
    if (!m_doc)
        return;
    // alphaIndex >= 0: alpha channel; -1: composite (luminosity); <= -2: colour channel (-2 - index).
    QImage mask;
    if (alphaIndex >= 0) {
        const auto& alphas = Channels::list(m_doc).list;
        if (alphaIndex >= int(alphas.size()))
            return;
        mask = alphas[size_t(alphaIndex)].image;
    } else {
        // Colour channel or composite: the lighter, the more selected.
        const int c = alphaIndex == -1 ? -1 : -2 - alphaIndex;
        if (c < 0) {
            mask = QImage(m_doc->size(), QImage::Format_Grayscale8);
            const QImage& comp = m_doc->image();
            for (int y = 0; y < comp.height(); ++y) {
                const QRgb* s = reinterpret_cast<const QRgb*>(comp.constScanLine(y));
                uchar* o = mask.scanLine(y);
                for (int x = 0; x < comp.width(); ++x) {
                    const int a = qAlpha(s[x]);
                    o[x] = uchar(Channels::luminance(qRgb(qRed(s[x]) + 255 - a, qGreen(s[x]) + 255 - a, qBlue(s[x]) + 255 - a)));
                }
            }
        } else {
            mask = Channels::channelImage(m_doc, c);
        }
    }
    if (op != 0 && m_doc->hasSelection()) {
        const QImage& cur = m_doc->selection();
        QImage out(mask.size(), QImage::Format_Grayscale8);
        for (int y = 0; y < out.height(); ++y) {
            const uchar* a = cur.constScanLine(y);
            const uchar* b = mask.constScanLine(y);
            uchar* o = out.scanLine(y);
            for (int x = 0; x < out.width(); ++x)
                o[x] = uchar(op == 1 ? std::max(a[x], b[x]) : op == 2 ? a[x] * (255 - b[x]) / 255 : a[x] * b[x] / 255);
        }
        mask = out;
    } else if (op == 2 || op == 3) {
        return;
    }
    m_doc->setSelection(mask, "Load Selection");
}

void ChannelsPanel::saveSelection()
{
    if (!m_doc)
        return;
    ChannelList l = Channels::list(m_doc);
    AlphaChannel c;
    c.name = QString("Alpha %1").arg(l.list.size() + 1);
    c.image = Channels::selectionOrAll(m_doc).convertToFormat(QImage::Format_Grayscale8);
    if (!m_doc->hasSelection()) {
        c.image.fill(0);
    }
    l.list.push_back(c);
    Channels::setList(m_doc, l);
    m_doc->commit("Save Selection");
}

void ChannelsPanel::newChannel()
{
    if (!m_doc)
        return;
    ChannelList l = Channels::list(m_doc);
    AlphaChannel c;
    c.name = QString("Alpha %1").arg(l.list.size() + 1);
    if (!editOptions(this, c, "New Channel"))
        return;
    c.image = QImage(m_doc->size(), QImage::Format_Grayscale8);
    c.image.fill(0); // nothing selected / no ink yet
    if (c.spot)
        c.colorMasked = false;
    l.list.push_back(c);
    Channels::setList(m_doc, l);
    m_doc->commit("New Channel");
    m_doc->setActiveChannel(Channels::kAlphaBase + int(l.list.size()) - 1);
}

void ChannelsPanel::duplicateChannel()
{
    if (!m_doc)
        return;
    const int c = m_doc->activeChannel();
    ChannelList l = Channels::list(m_doc);
    AlphaChannel dup;
    if (c >= Channels::kAlphaBase) {
        dup = l.list[size_t(c - Channels::kAlphaBase)];
        dup.name += " copy";
    } else if (c >= 0) {
        dup.name = Channels::colorChannelNames(Channels::setup(m_doc).mode).value(c) + " copy";
        dup.image = Channels::channelImage(m_doc, c);
    } else {
        return;
    }
    l.list.push_back(dup);
    Channels::setList(m_doc, l);
    m_doc->commit("Duplicate Channel");
}

void ChannelsPanel::deleteChannel()
{
    if (!m_doc)
        return;
    const int c = m_doc->activeChannel();
    if (c < Channels::kAlphaBase)
        return;
    ChannelList l = Channels::list(m_doc);
    l.list.erase(l.list.begin() + (c - Channels::kAlphaBase));
    m_doc->setActiveChannel(Channels::kComposite);
    Channels::setList(m_doc, l);
    m_doc->commit("Delete Channel");
}

void ChannelsPanel::channelOptions(int i)
{
    if (!m_doc)
        return;
    ChannelList l = Channels::list(m_doc);
    if (i < 0 || i >= int(l.list.size()))
        return;
    AlphaChannel& c = l.list[size_t(i)];
    if (!editOptions(this, c, "Channel Options"))
        return;
    if (c.spot)
        c.colorMasked = false;
    Channels::setList(m_doc, l);
    m_doc->commit("Channel Options");
}
