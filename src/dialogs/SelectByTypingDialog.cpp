#include "dialogs/SelectByTypingDialog.h"

#include "Document.h"
#include "dialogs/MaskCanvas.h"
#include "dialogs/SelectDialogs.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QSignalBlocker>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

SelectByTypingDialog::SelectByTypingDialog(Document* doc, QWidget* parent, Finder finder) : QDialog(parent), m_finder(std::move(finder))
{
    if (!m_finder)
        m_finder = [this](const QImage& picture, const QStringList& phrases, QList<AiEdit::Match>* out, QString* why) {
            return AiEdit::findByWords(picture, phrases, this, out, why);
        };
    setWindowTitle("Select by Typing");
    setWindowFlag(Qt::WindowMaximizeButtonHint, true);
    resize(1120, 740);
    m_picture = doc->composite8().convertToFormat(QImage::Format_ARGB32_Premultiplied);
    auto within = [this](int most) {
        const double k = std::min(1.0, double(most) / std::max(m_picture.width(), m_picture.height()));
        return QSize(std::max(1, int(std::lround(m_picture.width() * k))), std::max(1, int(std::lround(m_picture.height() * k))));
    };
    m_overlaySize = within(1024);
    // The AI looks at about 1000 x 1000 pixels: no need to send it more than twice that. Empty places are white to it.
    m_look = QImage(within(2016), QImage::Format_RGB32);
    m_look.fill(Qt::white);
    {
        QPainter p(&m_look);
        p.drawImage(0, 0, m_look.size() == m_picture.size() ? m_picture : m_picture.scaled(m_look.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
    }

    auto* all = new QHBoxLayout(this);
    auto* left = new QVBoxLayout;
    all->addLayout(left, 1);
    m_canvas = new MaskCanvas(this);
    m_canvas->setPicture(m_picture);
    m_canvas->setView(MaskCanvas::Picture);
    m_canvas->setPainter([this](QPainter& p) {
        if (!m_overlay.isNull())
            p.drawImage(QRectF(m_canvas->toWidget(QPointF(0, 0)), m_canvas->toWidget(QPointF(m_picture.width(), m_picture.height()))), m_overlay);
    });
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
    right->addWidget(new QLabel("<b>What do you want to select?</b>", side));
    auto* row = new QHBoxLayout;
    m_text = new QLineEdit(side);
    m_text->setObjectName("words");
    m_text->setPlaceholderText("the red car");
    m_text->setMaxLength(200);
    m_find = new QPushButton("Find", side);
    m_find->setObjectName("find");
    row->addWidget(m_text, 1);
    row->addWidget(m_find);
    right->addLayout(row);
    auto hint = [side](const QString& t) {
        auto* l = new QLabel(t, side);
        l->setWordWrap(true);
        l->setStyleSheet("color: #9a9a9a;");
        return l;
    };
    right->addWidget(hint("A few words in English work best: \"windows\", \"man with a hat\", \"yellow flowers\". Put a comma between different things."));
    m_message = new QLabel(side);
    m_message->setObjectName("message");
    m_message->setWordWrap(true);
    right->addWidget(m_message);
    m_list = new QListWidget(side);
    m_list->setObjectName("found");
    m_list->setStyleSheet("QListWidget::indicator { width: 13px; height: 13px; border: 1px solid #8a8a8a; border-radius: 2px; background: #1f1f1f; }"
                          "QListWidget::indicator:checked { background: #eb28aa; border-color: #ff8ad6; }");
    right->addWidget(m_list, 1);
    right->addWidget(hint("Pink things get selected. Click one in the picture to take it out or put it back."));
    m_sure = new SliderRow("How sure:", 25, 95, 50, " %", side);
    m_sure->setObjectName("sure");
    m_sure->setToolTip("Lower shows more things, also ones that only look a bit like it. Higher keeps just the clear ones.");
    right->addWidget(m_sure);
    auto* form = new QFormLayout;
    m_mode = new QComboBox(side);
    m_mode->setObjectName("mode");
    m_mode->addItem("New selection", int(SelectionMode::New));
    if (doc->hasSelection()) {
        m_mode->addItem("Add to selection", int(SelectionMode::Add));
        m_mode->addItem("Take away from selection", int(SelectionMode::Subtract));
        m_mode->addItem("Only inside selection", int(SelectionMode::Intersect));
    }
    m_mode->setEnabled(doc->hasSelection());
    form->addRow("Make:", m_mode);
    right->addLayout(form);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, side);
    m_ok = buttons->button(QDialogButtonBox::Ok);
    m_ok->setText("Select");
    buttons->button(QDialogButtonBox::Cancel)->setAutoDefault(false);
    right->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    connect(m_find, &QPushButton::clicked, this, &SelectByTypingDialog::find);
    connect(m_text, &QLineEdit::textChanged, this, [this] { readyFor(false); });
    connect(m_sure, &SliderRow::valueChanged, this, [this] { fillList(); });
    connect(m_list, &QListWidget::itemChanged, this, [this](QListWidgetItem* it) {
        for (Piece& p : m_pieces)
            if (p.item == it)
                p.on = it->checkState() == Qt::Checked;
        redraw();
    });
    connect(m_list, &QListWidget::currentItemChanged, this, [this](QListWidgetItem* it) {
        m_hover = -1;
        for (size_t i = 0; it && i < m_pieces.size(); ++i)
            if (m_pieces[i].item == it)
                m_hover = int(i);
        redraw();
    });
    connect(m_canvas, &MaskCanvas::pressed, this, [this](QPointF at) {
        if (const int i = pieceAt(at); i >= 0)
            m_pieces[size_t(i)].item->setCheckState(m_pieces[size_t(i)].on ? Qt::Unchecked : Qt::Checked); // itemChanged does the rest
    });
    connect(m_canvas, &MaskCanvas::hovered, this, [this](QPointF at) {
        if (const int h = pieceAt(at); h != m_hover) {
            m_hover = h;
            redraw();
        }
    });
    m_text->setFocus();
    readyFor(false);
    redraw();
}

void SelectByTypingDialog::readyFor(bool select)
{
    m_find->setEnabled(!AiEdit::phrases(m_text->text()).isEmpty());
    (select ? m_ok : m_find)->setDefault(true);
}

void SelectByTypingDialog::find()
{
    const QStringList phrases = AiEdit::phrases(m_text->text());
    if (phrases.isEmpty())
        return;
    QString why;
    QList<AiEdit::Match> found;
    if (!m_finder(m_look, phrases, &found, &why)) {
        if (!why.isEmpty() && why != "Cancelled.")
            QMessageBox::information(this, windowTitle(), why);
        return;
    }
    m_asked = phrases;
    m_pieces.clear();
    m_hover = -1;
    for (const AiEdit::Match& m : std::as_const(found))
        m_pieces.push_back({m, m.small.scaled(m_overlaySize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_Grayscale8)});
    fillList();
    m_text->setFocus();
    m_text->selectAll();
    readyFor(m_list->count() > 0);
}

void SelectByTypingDialog::fillList()
{
    {
        const QSignalBlocker b(m_list);
        m_list->clear();
        m_hover = -1;
        QHash<QString, int> count;
        for (Piece& p : m_pieces) {
            p.item = nullptr;
            if (p.match.score * 100 < m_sure->value())
                continue;
            p.item = new QListWidgetItem(QString("%1 %2").arg(p.match.phrase).arg(++count[p.match.phrase]), m_list);
            p.item->setToolTip(QString("%1 % sure").arg(int(std::lround(p.match.score * 100))));
            p.item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
            p.item->setCheckState(p.on ? Qt::Checked : Qt::Unchecked);
        }
    }
    // What wasn't found, and whether a lower "How sure" would show something.
    QStringList none, unsure;
    for (const QString& a : std::as_const(m_asked)) {
        bool shown = false, any = false;
        for (const Piece& p : m_pieces)
            if (p.match.phrase == a) {
                any = true;
                shown = shown || p.item;
            }
        if (!shown)
            (any ? unsure : none) << "\"" + a + "\"";
    }
    QStringList say;
    if (!none.isEmpty())
        say << "Nothing found for " + none.join(", ") + ". Try another word for it.";
    if (!unsure.isEmpty())
        say << "Not sure about " + unsure.join(", ") + ". Lower \"How sure\" to see what it could be.";
    m_message->setTextFormat(Qt::PlainText);
    m_message->setText(say.join("\n"));
    m_message->setVisible(!say.isEmpty());
    redraw();
}

int SelectByTypingDialog::pieceAt(QPointF at) const
{
    const int x = int(std::floor(at.x() * m_overlaySize.width() / m_picture.width())), y = int(std::floor(at.y() * m_overlaySize.height() / m_picture.height()));
    if (x < 0 || y < 0 || x >= m_overlaySize.width() || y >= m_overlaySize.height())
        return -1;
    // Where things cover each other, the smaller one: the big one can be clicked elsewhere.
    int best = -1;
    double size = 0;
    for (size_t i = 0; i < m_pieces.size(); ++i) {
        const Piece& p = m_pieces[i];
        if (!p.item || p.small.constScanLine(y)[x] <= 127)
            continue;
        const double s = p.match.box.width() * p.match.box.height();
        if (best < 0 || s < size) {
            best = int(i);
            size = s;
        }
    }
    return best;
}

void SelectByTypingDialog::redraw()
{
    m_overlay = QImage(m_overlaySize, QImage::Format_ARGB32_Premultiplied);
    m_overlay.fill(Qt::transparent);
    int on = 0, shown = 0;
    // What is taken last, so that it is seen where things cover each other.
    for (const bool taken : {false, true})
        for (size_t i = 0; i < m_pieces.size(); ++i) {
            const Piece& p = m_pieces[i];
            if (!p.item || p.on != taken)
                continue;
            ++shown;
            on += p.on;
            const bool hot = int(i) == m_hover;
            const int a = p.on ? (hot ? 175 : 130) : (hot ? 130 : 70);
            const QRgb c = p.on ? qRgba(235 * a / 255, 40 * a / 255, 170 * a / 255, a) : qRgba(40 * a / 255, 140 * a / 255, 235 * a / 255, a);
            for (int y = 0; y < m_overlay.height(); ++y) {
                const uchar* s = p.small.constScanLine(y);
                QRgb* o = reinterpret_cast<QRgb*>(m_overlay.scanLine(y));
                for (int x = 0; x < m_overlay.width(); ++x)
                    if (s[x] > 127)
                        o[x] = c;
            }
        }
    m_ok->setEnabled(on > 0);
    m_status->setText(m_asked.isEmpty() ? QString() : shown ? QString("%1 of %2 taken").arg(on).arg(shown) : QString("Nothing found"));
    m_canvas->update();
}

SelectionMode SelectByTypingDialog::mode() const { return SelectionMode(m_mode->currentData().toInt()); }

QImage SelectByTypingDialog::mask() const
{
    QList<QImage> on;
    for (const Piece& p : m_pieces)
        if (p.item && p.on)
            on << p.match.small;
    return AiEdit::fittedMask(on, m_picture);
}
