#include "dialogs/MatchFontDialog.h"

#include "MatchFont.h"
#include "dialogs/MaskCanvas.h"

#include <QApplication>
#include <QDialogButtonBox>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPainterPath>
#include <QProgressBar>
#include <QPushButton>
#include <QVBoxLayout>

MatchFontDialog::MatchFontDialog(const QImage& picture, const QRect& area, QWidget* parent) : QDialog(parent), m_picture(picture)
{
    setWindowTitle("Match Font");
    m_canvas = new MaskCanvas(this);
    m_canvas->setPicture(picture);
    m_canvas->setView(MaskCanvas::Picture);
    m_canvas->setMinimumSize(420, 300);
    m_canvas->setPainter([this](QPainter& p) {
        if (m_area.isEmpty())
            return;
        const QRectF r(m_canvas->toWidget(m_area.topLeft()), m_canvas->toWidget(QPointF(m_area.topLeft()) + QPointF(m_area.width(), m_area.height())));
        QPainterPath shade;
        shade.addRect(QRectF(m_canvas->rect()));
        shade.addRect(r);
        p.fillPath(shade, QColor(0, 0, 0, 110));
        p.setPen(QPen(QColor(90, 170, 255), 1.5));
        p.setBrush(Qt::NoBrush);
        p.drawRect(r);
    });
    auto* hint = new QLabel("Drag a box around one line of lettering, type what it says, then press Find Fonts. "
                            "It works best with straight, level text.", this);
    hint->setWordWrap(true);
    hint->setStyleSheet("color: #a8a8a8;");
    m_text = new QLineEdit(this);
    m_text->setPlaceholderText("What the lettering says, with the same capitals");
    m_find = new QPushButton("Find Fonts", this);
    m_find->setAutoDefault(false);
    m_list = new QListWidget(this);
    m_list->setIconSize(QSize(290, 52));
    m_list->setMinimumWidth(330);
    m_list->setSpacing(2);
    m_progress = new QProgressBar(this);
    m_progress->setRange(0, 100);
    m_progress->hide();
    m_status = new QLabel(this);
    m_status->setWordWrap(true);
    m_status->setStyleSheet("color: #a8a8a8;");
    auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_ok = box->button(QDialogButtonBox::Ok);
    m_ok->setText("Use Font");
    m_ok->setEnabled(false);

    auto* left = new QVBoxLayout;
    left->addWidget(hint);
    left->addWidget(m_canvas, 1);
    auto* row = new QHBoxLayout;
    row->addWidget(new QLabel("Text:", this));
    row->addWidget(m_text, 1);
    row->addWidget(m_find);
    left->addLayout(row);
    auto* right = new QVBoxLayout;
    right->addWidget(new QLabel("Closest fonts on this computer:", this));
    right->addWidget(m_list, 1);
    right->addWidget(m_progress);
    right->addWidget(m_status);
    right->addWidget(box);
    auto* lay = new QHBoxLayout(this);
    lay->addLayout(left, 1);
    lay->addLayout(right);
    resize(900, 520);
    setArea(area);

    connect(m_canvas, &MaskCanvas::pressed, this, [this](QPointF at) {
        m_from = at;
        m_drawing = true;
    });
    connect(m_canvas, &MaskCanvas::dragged, this, [this](QPointF at) {
        if (m_drawing)
            setArea(QRectF(m_from, at).normalized().toAlignedRect());
    });
    connect(m_canvas, &MaskCanvas::released, this, [this] {
        m_drawing = false;
        m_text->setFocus();
    });
    auto sync = [this] { m_find->setEnabled(!m_searching && !m_area.isEmpty() && !m_text->text().simplified().isEmpty()); };
    connect(m_text, &QLineEdit::textChanged, this, sync);
    connect(m_text, &QLineEdit::returnPressed, this, &MatchFontDialog::search);
    connect(m_find, &QPushButton::clicked, this, &MatchFontDialog::search);
    connect(m_list, &QListWidget::currentItemChanged, this, [this](QListWidgetItem* it) {
        m_ok->setEnabled(it != nullptr);
        m_family = it ? it->data(Qt::UserRole).toString() : QString();
        m_style = it ? it->data(Qt::UserRole + 1).toString() : QString();
    });
    connect(m_list, &QListWidget::itemDoubleClicked, this, &QDialog::accept);
    connect(box, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(box, &QDialogButtonBox::rejected, this, &QDialog::reject);
    sync();
}

void MatchFontDialog::setArea(const QRect& r)
{
    m_area = r.intersected(m_picture.rect());
    m_find->setEnabled(!m_area.isEmpty() && !m_text->text().simplified().isEmpty());
    m_canvas->update();
}

void MatchFontDialog::search()
{
    if (m_searching || !m_find->isEnabled())
        return;
    const QImage ink = MatchFont::ink(m_picture.copy(m_area));
    m_list->clear();
    if (ink.isNull()) {
        m_status->setText("No lettering stands out in that box. Try drawing it a little closer around the letters.");
        return;
    }
    m_searching = true;
    m_find->setEnabled(false);
    m_status->clear();
    m_progress->show();
    const QString text = m_text->text().simplified();
    const auto found = MatchFont::find(ink, text, 20, [this](int pc) {
        m_progress->setValue(pc);
        QApplication::processEvents();
        return isVisible();
    });
    m_progress->hide();
    m_searching = false;
    m_find->setEnabled(true);
    for (const auto& m : found) {
        QImage img(m_list->iconSize() * 2, QImage::Format_ARGB32_Premultiplied);
        img.setDevicePixelRatio(2);
        img.fill(Qt::transparent);
        QPainter p(&img);
        QFont f = QFontDatabase::font(m.family, m.style, 20);
        f.setPixelSize(26);
        p.setFont(f);
        p.setPen(QColor(0xe6, 0xe6, 0xe6));
        p.drawText(QRectF(4, 0, m_list->iconSize().width() - 8, 34), Qt::AlignVCenter | Qt::AlignLeft, text);
        p.setFont(font());
        p.setPen(QColor(0xb4, 0xb4, 0xb4));
        p.drawText(QRectF(4, 34, m_list->iconSize().width() - 8, 16), Qt::AlignVCenter | Qt::AlignLeft,
                   QString("%1 %2").arg(m.family, m.style));
        p.end();
        auto* it = new QListWidgetItem(QIcon(QPixmap::fromImage(img)), QString(), m_list);
        it->setToolTip(QString("%1 %2 (%3% alike)").arg(m.family, m.style).arg(qRound(m.score)));
        it->setData(Qt::UserRole, m.family);
        it->setData(Qt::UserRole + 1, m.style);
    }
    if (m_list->count())
        m_list->setCurrentRow(0);
    else
        m_status->setText("No installed font has these letters in a similar shape. Check the text and the box.");
}
