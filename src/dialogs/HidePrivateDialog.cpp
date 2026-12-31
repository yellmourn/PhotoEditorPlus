#include "dialogs/HidePrivateDialog.h"

#include "ai/AiCatalog.h"
#include "dialogs/ColorPickerDialog.h"
#include "dialogs/MaskCanvas.h"
#include "dialogs/SelectDialogs.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QProgressBar>
#include <QPushButton>
#include <QRandomGenerator>
#include <QSettings>
#include <QSignalBlocker>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

using Privacy::Kind;

namespace {
const char* const kNames[4] = {"Faces", "License plates", "Words", "Drawn by you"};
const char* const kOne[4] = {"Face", "License plate", "", "Area"};
} // namespace

HidePrivateDialog::HidePrivateDialog(const QImage& picture, QWidget* parent, Finder finder)
    : QDialog(parent), m_finder(std::move(finder)), m_standIn(bool(m_finder)), m_picture(picture.convertToFormat(QImage::Format_ARGB32_Premultiplied)),
      m_seed(QRandomGenerator::global()->generate())
{
    m_ai = new AiMake::Quiet(this);
    if (!m_finder)
        m_finder = [this](Kind kind, const QImage& pic, QList<Privacy::Thing>* out, QString* why) { return Privacy::find(kind, pic, m_ai->runner(), out, why); };
    setWindowTitle("Hide Private Things");
    setWindowFlag(Qt::WindowMaximizeButtonHint, true);
    resize(1120, 740);

    auto* all = new QHBoxLayout(this);
    auto* left = new QVBoxLayout;
    all->addLayout(left, 1);
    m_canvas = new MaskCanvas(this);
    m_canvas->setPicture(m_picture);
    m_canvas->setView(MaskCanvas::Picture);
    m_canvas->setPainter([this](QPainter& p) { paint(p); });
    left->addWidget(m_canvas, 1);
    auto* zoom = new QHBoxLayout;
    auto* fit = new QToolButton(this);
    fit->setText("Fit");
    connect(fit, &QToolButton::clicked, m_canvas, &MaskCanvas::fit);
    auto* full = new QToolButton(this);
    full->setText("100%");
    connect(full, &QToolButton::clicked, m_canvas, [this] { m_canvas->setZoom(1); });
    m_status = new QLabel(this);
    m_status->setObjectName("status");
    m_status->setStyleSheet("color: #9a9a9a;");
    zoom->addWidget(fit);
    zoom->addWidget(full);
    zoom->addStretch();
    zoom->addWidget(m_status);
    left->addLayout(zoom);

    auto* side = new QWidget(this);
    side->setFixedWidth(300);
    all->addWidget(side);
    auto* right = new QVBoxLayout(side);
    right->setContentsMargins(0, 0, 0, 0);
    right->addWidget(new QLabel("<b>What should nobody see?</b>", side));
    auto hint = [side](const QString& t) {
        auto* l = new QLabel(t, side);
        l->setWordWrap(true);
        l->setStyleSheet("color: #9a9a9a;");
        return l;
    };
    right->addWidget(hint("Click something in the picture to hide it or to show it again. Drag a box around anything that wasn't found."));
    m_bar = new QProgressBar(side);
    m_bar->setRange(0, 100);
    m_bar->setTextVisible(false);
    m_bar->setFixedHeight(6);
    m_bar->hide();
    connect(m_ai, &AiMake::Quiet::progress, this, [this](double v) { m_bar->setValue(int(v * 100)); });
    m_message = new QLabel(side);
    m_message->setObjectName("message");
    m_message->setWordWrap(true);
    connect(m_message, &QLabel::linkActivated, this, [this] {
        m_wantsWords = true;
        reject();
    });
    right->addWidget(m_bar);
    right->addWidget(m_message);
    m_list = new QTreeWidget(side);
    m_list->setObjectName("found");
    m_list->setHeaderHidden(true);
    m_list->setColumnCount(1);
    right->addWidget(m_list, 1);

    const QSettings st;
    auto* row = new QHBoxLayout;
    row->addWidget(new QLabel("Hide with:", side));
    m_style = new QComboBox(side);
    m_style->setObjectName("style");
    m_style->addItems({"Blur", "Large pixels", "Solid color"});
    m_style->setCurrentIndex(std::clamp(st.value("hidePrivate/style").toInt(), 0, 2));
    m_style->setToolTip("All three leave nothing to work out. A solid color shows most clearly that something is missing.");
    row->addWidget(m_style, 1);
    right->addLayout(row);
    m_strength = new SliderRow("Strength:", 0, 100, std::clamp(st.value("hidePrivate/strength", 50).toInt(), 0, 100), "", side);
    m_strength->setObjectName("strength");
    right->addWidget(m_strength);
    m_colorRow = new QWidget(side);
    auto* cr = new QHBoxLayout(m_colorRow);
    cr->setContentsMargins(0, 0, 0, 0);
    cr->addWidget(new QLabel("Color:", m_colorRow));
    m_colorButton = new QToolButton(m_colorRow);
    m_colorButton->setFixedSize(46, 22);
    m_colorButton->setToolTip("Click to choose a color");
    cr->addWidget(m_colorButton);
    cr->addStretch();
    right->addWidget(m_colorRow);
    if (const QColor c(st.value("hidePrivate/color").toString()); c.isValid())
        m_color = c;
    right->addWidget(hint("The photo itself stays as it is, below a new layer. So share a JPEG or PNG, not the PSD file: there the layer can be taken off again."));
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, side);
    m_ok = buttons->button(QDialogButtonBox::Ok);
    m_ok->setText("Hide");
    right->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    connect(m_style, &QComboBox::currentIndexChanged, this, &HidePrivateDialog::lookChanged);
    connect(m_strength, &SliderRow::valueChanged, this, &HidePrivateDialog::lookChanged);
    connect(m_colorButton, &QToolButton::clicked, this, [this] {
        if (const QColor c = ColorPickerDialog::getColor(m_color, this, "Color"); c.isValid()) {
            m_color = c;
            lookChanged();
        }
    });
    connect(m_list, &QTreeWidget::itemChanged, this, [this] {
        for (Piece& p : m_pieces) // (a click on a heading changes all below it)
            if (p.item)
                p.thing.on = p.item->checkState(0) == Qt::Checked;
        refresh();
    });
    connect(m_list, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* it) {
        m_hover = -1;
        for (size_t i = 0; it && i < m_pieces.size(); ++i)
            if (m_pieces[i].item == it)
                m_hover = int(i);
        m_canvas->update();
    });
    connect(m_canvas, &MaskCanvas::pressed, this, [this](QPointF at) {
        m_from = m_to = at;
        m_pressed = true;
        m_drawing = false;
    });
    connect(m_canvas, &MaskCanvas::dragged, this, [this](QPointF at) {
        if (!m_pressed)
            return;
        m_to = at;
        m_drawing = m_drawing || (m_canvas->toWidget(at) - m_canvas->toWidget(m_from)).manhattanLength() > 8;
        m_canvas->update();
    });
    connect(m_canvas, &MaskCanvas::released, this, [this](QPointF at) {
        if (!m_pressed)
            return;
        m_pressed = false;
        if (m_drawing) {
            m_drawing = false;
            const QRectF r = QRectF(m_from, at).normalized() & QRectF(m_picture.rect());
            if (r.width() >= 2 && r.height() >= 2)
                add({Privacy::Own, {r.topLeft(), r.topRight(), r.bottomRight(), r.bottomLeft()}, {}, 1, true});
            m_canvas->update();
        } else if (const int i = pieceAt(m_from); i >= 0) {
            QTreeWidgetItem* it = m_pieces[size_t(i)].item;
            it->setCheckState(0, m_pieces[size_t(i)].thing.on ? Qt::Unchecked : Qt::Checked); // itemChanged does the rest
            m_list->scrollToItem(it);
        }
    });
    connect(m_canvas, &MaskCanvas::hovered, this, [this](QPointF at) {
        if (const int h = pieceAt(at); h != m_hover) {
            m_hover = h;
            m_canvas->update();
        }
    });
    connect(m_canvas, &MaskCanvas::left, this, [this] {
        m_hover = -1;
        m_canvas->update();
    });
    m_message->hide();
    lookChanged();
}

void HidePrivateDialog::showEvent(QShowEvent* e)
{
    QDialog::showEvent(e);
    if (!m_started) {
        m_started = true;
        QTimer::singleShot(0, this, &HidePrivateDialog::look);
    }
}

void HidePrivateDialog::done(int r)
{
    m_closing = true;
    m_ai->cancel();
    if (r == QDialog::Accepted) {
        QSettings st;
        st.setValue("hidePrivate/style", m_style->currentIndex());
        st.setValue("hidePrivate/strength", m_strength->value());
        st.setValue("hidePrivate/color", m_color.name());
    }
    QDialog::done(r);
}

void HidePrivateDialog::look()
{
    m_looking = true;
    QStringList problems;
    QList<Privacy::Thing> found;
    bool any = false, words = true;
    m_message->setTextFormat(Qt::RichText);
    for (const Kind kind : {Privacy::Face, Privacy::Plate, Privacy::Words}) {
        if (!m_standIn && !Privacy::canFind(kind)) {
            words = words && kind != Privacy::Words;
            continue;
        }
        any = true;
        m_bar->setValue(0);
        m_bar->show();
        m_message->setText(QString("Looking for %1…").arg(QString(kNames[kind]).toLower()));
        m_message->show();
        QString why;
        QList<Privacy::Thing> some;
        const bool ok = m_finder(kind, m_picture, &some, &why);
        if (m_closing)
            return;
        if (!ok) {
            problems << QString("Looking for %1 didn't work: %2").arg(QString(kNames[kind]).toLower(), why.toHtmlEscaped());
            continue;
        }
        // What was found so far shows right away. Boxes drawn meanwhile stay.
        found += some;
        Privacy::tidy(&found);
        std::vector<Piece> now;
        for (const Privacy::Thing& t : std::as_const(found)) {
            const auto old = std::find_if(m_pieces.begin(), m_pieces.end(), [&](const Piece& p) { return p.thing.kind == t.kind && p.thing.shape == t.shape; });
            if (old != m_pieces.end())
                now.push_back(std::move(*old)); // (it may have been clicked already)
            else
                now.push_back({t, Privacy::outline(t), {}, nullptr});
        }
        for (Piece& p : m_pieces)
            if (p.thing.kind == Privacy::Own)
                now.push_back(std::move(p));
        m_pieces = std::move(now);
        fillList();
    }
    m_looking = false;
    m_bar->hide();
    QStringList say = problems;
    if (!any)
        say << "Finding things needs the offline AI tools, which aren't installed. You can still drag boxes around what you want to hide.";
    else if (!words)
        say << "To find words as well, get the pack <a href=\"words\">\"Words in photos\"</a> (about 31 MB).";
    if (any && problems.isEmpty() && found.isEmpty())
        say.prepend("Nothing was found. Drag a box around what you want to hide.");
    else if (any)
        say << "Look over the whole photo yourself too: something can be missed.";
    m_message->setText(say.join("<br><br>"));
    m_message->setVisible(!say.isEmpty());
    refresh();
}

void HidePrivateDialog::fillList()
{
    {
        const QSignalBlocker b(m_list);
        std::array<bool, 4> open{true, true, true, true};
        for (size_t k = 0; k < 4; ++k)
            if (m_groups[k])
                open[k] = m_groups[k]->isExpanded();
        m_list->clear();
        m_groups = {};
        std::array<int, 4> count{};
        for (Piece& p : m_pieces) {
            const size_t k = size_t(p.thing.kind);
            QTreeWidgetItem*& group = m_groups[k];
            if (!group) {
                group = new QTreeWidgetItem(m_list);
                group->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable | Qt::ItemIsAutoTristate);
                group->setToolTip(0, "The box here hides or shows all of them");
            }
            p.item = new QTreeWidgetItem(group);
            ++count[k];
            p.item->setText(0, p.thing.kind == Privacy::Words ? "\"" + p.thing.text + "\"" : QString("%1 %2").arg(kOne[k]).arg(count[k]));
            p.item->setToolTip(0, p.item->text(0));
            p.item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
            p.item->setCheckState(0, p.thing.on ? Qt::Checked : Qt::Unchecked);
        }
        for (size_t k = 0; k < 4; ++k)
            if (m_groups[k]) {
                m_groups[k]->setText(0, QString("%1 (%2)").arg(kNames[k]).arg(count[k]));
                m_groups[k]->setExpanded(open[k]);
            }
        m_hover = -1;
    }
    refresh();
}

void HidePrivateDialog::add(Privacy::Thing t)
{
    const QPainterPath o = Privacy::outline(t);
    m_pieces.push_back({std::move(t), o, {}, nullptr});
    fillList();
    m_list->scrollToItem(m_pieces.back().item);
}

Privacy::Look HidePrivateDialog::settings() const
{
    return {Privacy::Style(m_style->currentIndex()), m_strength->value(), m_color, m_seed};
}

void HidePrivateDialog::lookChanged()
{
    const bool solid = m_style->currentIndex() == Privacy::Solid;
    m_strength->setVisible(!solid);
    m_colorRow->setVisible(solid);
    m_colorButton->setStyleSheet(QString("/*color*/QToolButton { background: %1; border: 1px solid #6a6a6a; }").arg(m_color.name()));
    for (Piece& p : m_pieces)
        p.cover = {};
    refresh();
}

void HidePrivateDialog::refresh()
{
    for (Piece& p : m_pieces)
        if (p.thing.on && p.cover.image.isNull())
            p.cover = Privacy::cover(m_picture, p.thing, settings());
    const int n = hidden();
    m_ok->setEnabled(n > 0);
    m_status->setText(m_pieces.empty() ? QString() : QString("%1 of %2 hidden").arg(n).arg(m_pieces.size()));
    m_canvas->update();
}

int HidePrivateDialog::hidden() const
{
    return int(std::count_if(m_pieces.begin(), m_pieces.end(), [](const Piece& p) { return p.thing.on; }));
}

Privacy::Cover HidePrivateDialog::result() const
{
    QList<Privacy::Cover> on;
    for (const Piece& p : m_pieces)
        if (p.thing.on)
            on << (p.cover.image.isNull() ? Privacy::cover(m_picture, p.thing, settings()) : p.cover);
    return Privacy::together(on);
}

int HidePrivateDialog::pieceAt(QPointF at) const
{
    // Where things cover each other, the smaller one: the big one can be clicked elsewhere.
    int best = -1;
    double size = 0;
    for (size_t i = 0; i < m_pieces.size(); ++i) {
        if (!m_pieces[i].outline.contains(at))
            continue;
        const QRectF b = m_pieces[i].outline.boundingRect();
        if (const double s = b.width() * b.height(); best < 0 || s < size) {
            best = int(i);
            size = s;
        }
    }
    return best;
}

void HidePrivateDialog::paint(QPainter& p)
{
    p.save();
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    for (const Piece& one : m_pieces)
        if (one.thing.on && !one.cover.image.isNull())
            p.drawImage(QRectF(m_canvas->toWidget(one.cover.rect.topLeft()), m_canvas->toWidget(QPointF(one.cover.rect.x() + one.cover.rect.width(), one.cover.rect.y() + one.cover.rect.height()))),
                        one.cover.image);
    const QPointF zero = m_canvas->toWidget({0, 0});
    const QTransform t = QTransform::fromScale(m_canvas->zoom(), m_canvas->zoom()) * QTransform::fromTranslate(zero.x(), zero.y());
    p.setBrush(Qt::NoBrush);
    auto draw = [&p](const QPainterPath& path, const QColor& c, bool hot, bool dashes) {
        p.setPen(QPen(QColor(0, 0, 0, 130), hot ? 5 : 3.5)); // seen on every picture
        p.drawPath(path);
        p.setPen(QPen(c, hot ? 3 : 1.5, dashes ? Qt::DashLine : Qt::SolidLine));
        p.drawPath(path);
    };
    for (size_t i = 0; i < m_pieces.size(); ++i)
        draw(t.map(m_pieces[i].outline), m_pieces[i].thing.on ? QColor(235, 40, 170) : QColor(90, 180, 255), int(i) == m_hover, !m_pieces[i].thing.on);
    if (m_drawing) {
        QPainterPath box;
        box.addRect(QRectF(m_canvas->toWidget(m_from), m_canvas->toWidget(m_to)).normalized());
        draw(box, QColor(235, 40, 170), true, false);
    }
    p.restore();
}
