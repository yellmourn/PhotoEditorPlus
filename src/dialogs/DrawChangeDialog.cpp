#include "dialogs/DrawChangeDialog.h"

#include "ai/AiCatalog.h"
#include "dialogs/AiModelBox.h"
#include "dialogs/ColorPickerDialog.h"
#include "dialogs/MaskCanvas.h"
#include "dialogs/SelectDialogs.h"
#include "looks/Icons.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

using AiDraw::Mark;

static QLabel* gray(const QString& text, QWidget* parent)
{
    auto* l = new QLabel(text, parent);
    l->setWordWrap(true);
    l->setStyleSheet("color: #9a9a9a;");
    return l;
}

DrawChangeDialog::DrawChangeDialog(const QImage& picture, bool canFinish, QWidget* parent) : QDialog(parent), m_canFinish(canFinish)
{
    setWindowTitle("Draw a Change");
    setWindowFlag(Qt::WindowMaximizeButtonHint, true);
    resize(1080, 720);
    m_unit = std::max(picture.width(), picture.height()) / 1000.0;

    m_canvas = new MaskCanvas(this);
    m_canvas->setPicture(picture);
    m_canvas->setPainter([this](QPainter& p) {
        AiDraw::paint(p, m_marks, [this](QPointF at) { return m_canvas->toWidget(at); }, m_canvas->zoom());
    });
    connect(m_canvas, &MaskCanvas::pressed, this, [this](QPointF at) {
        Mark m;
        m.kind = Mark::Kind(m_tools->checkedId());
        m.line << at;
        m.color = m_ink;
        m.width = lineWidth();
        m_marks << m;
        m_undone.clear();
        m_drawing = true;
        m_canvas->update();
    });
    connect(m_canvas, &MaskCanvas::dragged, this, [this](QPointF at) {
        if (!m_drawing)
            return;
        m_marks.last().line << at;
        m_canvas->update();
    });
    connect(m_canvas, &MaskCanvas::released, this, [this] {
        if (!m_drawing)
            return;
        m_drawing = false;
        // A click without a drag is no arrow and crosses nothing out.
        const Mark& m = m_marks.last();
        const QRectF r = m.line.boundingRect();
        if ((m.kind == Mark::Move || m.kind == Mark::Remove) && std::hypot(r.width(), r.height()) * m_canvas->zoom() < 8)
            m_marks.removeLast();
        changed();
    });

    auto* left = new QVBoxLayout;
    left->addWidget(m_canvas, 1);
    auto* bar = new QHBoxLayout;
    auto* fit = new QToolButton(this);
    fit->setText("Fit");
    connect(fit, &QToolButton::clicked, m_canvas, &MaskCanvas::fit);
    auto* full = new QToolButton(this);
    full->setText("100%");
    connect(full, &QToolButton::clicked, m_canvas, [this] { m_canvas->setZoom(1); });
    m_status = gray(QString(), this);
    m_status->setWordWrap(false);
    bar->addWidget(fit);
    bar->addWidget(full);
    bar->addStretch();
    bar->addWidget(m_status);
    left->addLayout(bar);

    auto* side = new QVBoxLayout;
    side->addWidget(new QLabel("<b>Draw on the picture</b>", this));
    m_tools = new QButtonGroup(this);
    const struct {
        Mark::Kind kind;
        const char *name, *icon, *tip;
    } tools[] = {
        {Mark::Move, "Move with an Arrow", "move", "Draw an arrow from a thing to where it should go (M)"},
        {Mark::Color, "New Color", "bucket", "Scribble over a thing with its new color (C)"},
        {Mark::Remove, "Cross Out", "remove-tool", "Cross out or circle what should go away (X)"},
        {Mark::Draw, "Draw Something New", "pencil", "Draw roughly what should be there (D)"},
    };
    for (const auto& t : tools) {
        auto* b = new QToolButton(this);
        b->setObjectName(QString("mark%1").arg(int(t.kind)));
        b->setText(t.name);
        b->setIcon(Icons::get(QString(":/icons/%1.svg").arg(t.icon)));
        b->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        b->setCheckable(true);
        b->setToolTip(t.tip);
        b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        b->setStyleSheet("QToolButton { padding: 5px; text-align: left; } QToolButton:checked { background: #2d5f9a; border-radius: 3px; }");
        if (t.kind == Mark::Draw && !canFinish) {
            b->setEnabled(false);
            b->setToolTip("This needs an image model: FLUX.2 or Qwen Image Edit (Edit > Preferences > Local Models)");
        }
        m_tools->addButton(b, int(t.kind));
        side->addWidget(b);
    }
    connect(m_tools, &QButtonGroup::idToggled, this, [this](int, bool on) {
        if (on)
            toolChanged();
    });
    m_how = gray(QString(), this);
    m_how->setMinimumHeight(fontMetrics().lineSpacing() * 4);
    m_how->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    side->addWidget(m_how);

    m_colors = new QWidget(this);
    auto* colors = new QHBoxLayout(m_colors);
    colors->setContentsMargins(0, 0, 0, 0);
    colors->setSpacing(4);
    for (const char* c : {"#e1282d", "#f28c28", "#f5d327", "#2fa84f", "#2563eb", "#8b45c4", "#7a4a2b", "#ffffff", "#808080", "#141414"}) {
        auto* b = new QToolButton(m_colors);
        b->setFixedSize(21, 21);
        b->setStyleSheet(QString("QToolButton { background: /*%1*/%1; border: 1px solid #777; border-radius: 3px; }").arg(c));
        connect(b, &QToolButton::clicked, this, [this, color = QColor(c)] { setColor(color); });
        colors->addWidget(b);
    }
    m_color = new QPushButton(m_colors);
    m_color->setObjectName("ink");
    m_color->setFixedSize(40, 24);
    m_color->setToolTip("The color you draw with. Click for any other color.");
    m_color->setAutoDefault(false);
    connect(m_color, &QPushButton::clicked, this, [this] {
        const QColor c = ColorPickerDialog::getColor(m_ink, this, "Color to Draw With");
        if (c.isValid())
            setColor(c);
    });
    colors->addStretch();
    colors->addWidget(m_color);
    side->addWidget(m_colors);
    m_size = new SliderRow("Pen Size:", 2, 100, 16, QString(), this);
    connect(m_size, &SliderRow::valueChanged, this, [this] { m_canvas->setBrush(lineWidth()); });
    side->addWidget(m_size);

    auto* steps = new QHBoxLayout;
    m_undo = new QPushButton("Undo", this);
    m_redo = new QPushButton("Redo", this);
    m_clear = new QPushButton("Clear All", this);
    for (QPushButton* b : {m_undo, m_redo, m_clear}) {
        b->setAutoDefault(false);
        steps->addWidget(b);
    }
    connect(m_undo, &QPushButton::clicked, this, &DrawChangeDialog::undo);
    connect(m_redo, &QPushButton::clicked, this, &DrawChangeDialog::redo);
    connect(m_clear, &QPushButton::clicked, this, [this] {
        m_marks.clear();
        m_undone.clear();
        changed();
    });
    side->addLayout(steps);
    side->addSpacing(12);

    QSettings st;
    m_form = new QFormLayout;
    m_what = new QLineEdit(this); // starts empty every time: what is typed is not kept
    m_what->setObjectName("drawing");
    m_what->setPlaceholderText("e.g. a red ball");
    m_what->setToolTip("What the drawing shows. With several things, name them all: \"a red ball and a straw hat\".\nSay the color too when it matters.");
    connect(m_what, &QLineEdit::textChanged, this, &DrawChangeDialog::changed);
    m_form->addRow("You drew:", m_what);
    m_finish = new QCheckBox("Let the AI model finish it", this);
    m_finish->setObjectName("finish");
    m_finish->setChecked(st.value("ai/drawFinish", true).toBool());
    m_finish->setToolTip("Adds shadows and repairs what was behind the things you moved. Without it you get the plain result, which is much quicker.");
    m_form->addRow(m_finish);
    m_model = new AiModelBox(AiCatalog::kEdit, this);
    m_form->addRow("AI model:", m_model);
    m_count = new QSpinBox(this);
    m_count->setRange(1, 4);
    m_count->setValue(std::clamp(st.value("ai/variations", 1).toInt(), 1, 4));
    m_form->addRow("Variations:", m_count);
    m_quality = new QComboBox(this);
    m_quality->addItem("Fast (512 pixels)", 512);
    m_quality->addItem("Balanced (768 pixels)", 768);
    m_quality->addItem("Best (1024 pixels)", 1024);
    m_quality->setCurrentIndex(std::clamp(st.value("ai/quality", 1).toInt(), 0, 2));
    m_quality->setToolTip("How big the picture is that the AI works on. Bigger shows finer detail and takes longer.");
    m_form->addRow("Quality:", m_quality);
    connect(m_finish, &QCheckBox::toggled, this, &DrawChangeDialog::changed);
    side->addLayout(m_form);
    side->addStretch();
    side->addWidget(gray("Works offline on this PC. The result goes on a new layer; your picture stays as it is below.", this));

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_ok = buttons->button(QDialogButtonBox::Ok);
    m_ok->setText("Make the Change");
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    side->addWidget(buttons);
    auto* column = new QWidget(this);
    column->setLayout(side);
    column->setFixedWidth(320);
    side->setContentsMargins(0, 0, 0, 0);
    auto* lay = new QHBoxLayout(this);
    lay->addLayout(left, 1);
    lay->addWidget(column);

    setColor(m_ink);
    chooseTool(Mark::Move);
    changed();
}

double DrawChangeDialog::lineWidth() const { return std::max(1.0, m_size->value() * m_unit); }
QString DrawChangeDialog::drawing() const { return m_what->text().simplified(); }
int DrawChangeDialog::quality() const { return m_quality->currentData().toInt(); }
int DrawChangeDialog::variations() const { return finish() ? m_count->value() : 1; }

bool DrawChangeDialog::has(Mark::Kind k) const
{
    return std::any_of(m_marks.begin(), m_marks.end(), [k](const Mark& m) { return m.kind == k; });
}

bool DrawChangeDialog::finishGaps() const { return m_canFinish && m_finish->isChecked(); }

bool DrawChangeDialog::finish() const
{
    return m_canFinish && (has(Mark::Draw) || (m_finish->isChecked() && (has(Mark::Move) || has(Mark::Remove))));
}

void DrawChangeDialog::remember() const
{
    QSettings st;
    if (m_canFinish && m_finish->isEnabled())
        st.setValue("ai/drawFinish", m_finish->isChecked());
    if (!finish())
        return;
    m_model->remember();
    st.setValue("ai/quality", m_quality->currentIndex());
    st.setValue("ai/variations", m_count->value());
}

void DrawChangeDialog::chooseTool(Mark::Kind k)
{
    if (QAbstractButton* b = m_tools->button(int(k)); b && b->isEnabled())
        b->setChecked(true);
}

void DrawChangeDialog::addMark(const Mark& m)
{
    m_marks << m;
    m_undone.clear();
    changed();
}

void DrawChangeDialog::setColor(const QColor& c)
{
    m_ink = c;
    m_color->setStyleSheet(QString("QPushButton { background: /*%1*/%1; border: 1px solid #999; border-radius: 3px; }").arg(c.name()));
}

void DrawChangeDialog::toolChanged()
{
    const auto k = Mark::Kind(m_tools->checkedId());
    const bool inks = k == Mark::Color || k == Mark::Draw;
    m_colors->setEnabled(inks);
    m_size->setEnabled(inks);
    m_canvas->setBrush(inks ? lineWidth() : 0);
    m_how->setText(k == Mark::Move     ? "Start in the middle of the thing and draw to the place where its middle should be."
                   : k == Mark::Color  ? "Choose a color and scribble over the thing. A few lines are enough: the program finds its outline."
                   : k == Mark::Remove ? "Draw an X over the whole thing, from corner to corner, or a circle around it."
                                       : "Draw it roughly, in its colors and as large as it should be, and write below what it is.");
}

void DrawChangeDialog::changed()
{
    const bool drew = has(Mark::Draw), gap = has(Mark::Move) || has(Mark::Remove);
    m_undo->setEnabled(!m_marks.isEmpty());
    m_redo->setEnabled(!m_undone.isEmpty());
    m_clear->setEnabled(!m_marks.isEmpty());
    m_ok->setEnabled(!m_marks.isEmpty() && (!drew || !drawing().isEmpty()));
    m_ok->setToolTip(drew && drawing().isEmpty() ? "Write next to \"You drew\" what your drawing shows" : "");
    m_what->setEnabled(drew);
    m_form->setRowVisible(m_what, m_canFinish);
    m_form->setRowVisible(m_finish, m_canFinish);
    m_finish->setEnabled(gap); // a rough drawing always needs the model, a new color never does
    for (QWidget* w : {static_cast<QWidget*>(m_model), static_cast<QWidget*>(m_count), static_cast<QWidget*>(m_quality)}) {
        m_form->setRowVisible(w, m_canFinish);
        w->setEnabled(finish());
    }
    m_status->setText(m_marks.isEmpty() ? QString("Wheel zooms, Space moves the picture") : m_marks.size() == 1 ? QString("1 mark") : QString("%1 marks").arg(m_marks.size()));
    m_canvas->update();
}

void DrawChangeDialog::undo()
{
    if (m_marks.isEmpty() || m_drawing)
        return;
    m_undone << m_marks.takeLast();
    changed();
}

void DrawChangeDialog::redo()
{
    if (m_undone.isEmpty() || m_drawing)
        return;
    m_marks << m_undone.takeLast();
    changed();
}

void DrawChangeDialog::keyPressEvent(QKeyEvent* e)
{
    if (e->matches(QKeySequence::Redo) || (e->key() == Qt::Key_Z && e->modifiers() == (Qt::ControlModifier | Qt::ShiftModifier)))
        redo();
    else if (e->key() == Qt::Key_Z && e->modifiers() == Qt::ControlModifier)
        undo();
    else if (e->modifiers() == Qt::NoModifier && e->key() == Qt::Key_M)
        chooseTool(Mark::Move);
    else if (e->modifiers() == Qt::NoModifier && e->key() == Qt::Key_C)
        chooseTool(Mark::Color);
    else if (e->modifiers() == Qt::NoModifier && e->key() == Qt::Key_X)
        chooseTool(Mark::Remove);
    else if (e->modifiers() == Qt::NoModifier && e->key() == Qt::Key_D)
        chooseTool(Mark::Draw);
    else
        QDialog::keyPressEvent(e);
}
