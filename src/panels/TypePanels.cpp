#include "panels/TypePanels.h"
#include "looks/Look.h"
#include "looks/Icons.h"

#include "dialogs/ColorPickerDialog.h"
#include "dialogs/FontBrowserDialog.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFontComboBox>
#include <QFontDatabase>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QRegularExpression>
#include <QToolButton>
#include <QVBoxLayout>

#include <cmath>
#include <functional>
#include <memory>

namespace TypeUi {

void fillStyles(QComboBox* combo, const QString& family, const QString& current)
{
    QSignalBlocker b(combo);
    combo->clear();
    QStringList styles = QFontDatabase::styles(family);
    if (styles.isEmpty())
        styles << "Regular";
    combo->addItems(styles);
    int i = int(styles.indexOf(current));
    if (i < 0)
        i = std::max<int>(0, int(styles.indexOf("Regular")));
    combo->setCurrentIndex(i);
}

QComboBox* makeSizeCombo(QWidget* parent)
{
    auto* c = new QComboBox(parent);
    c->setEditable(true);
    c->setInsertPolicy(QComboBox::NoInsert);
    for (int v : {6, 8, 9, 10, 11, 12, 14, 18, 24, 30, 36, 48, 60, 72})
        c->addItem(QString("%1 pt").arg(v));
    c->setMinimumWidth(74);
    return c;
}

void setSizeText(QComboBox* combo, double pt)
{
    QSignalBlocker b(combo);
    combo->setEditText(QString("%1 pt").arg(QString::number(pt, 'g', 4)));
}

double sizeFromText(const QString& text, double fallback)
{
    static const QRegularExpression num("[-+]?[0-9]*[.,]?[0-9]+");
    const auto m = num.match(text);
    if (!m.hasMatch())
        return fallback;
    QString s = m.captured(0);
    s.replace(',', '.');
    bool ok = false;
    const double v = s.toDouble(&ok);
    return ok ? v : fallback;
}

QIcon colorIcon(const QColor& c, const QSize& size)
{
    QPixmap pm(size);
    pm.fill(c);
    QPainter p(&pm);
    p.setPen(Look::ui(QColor(20, 20, 20)));
    p.drawRect(pm.rect().adjusted(0, 0, -1, -1));
    return QIcon(pm);
}

QStringList antiAliasNames()
{
    return {"None", "Sharp", "Crisp", "Strong", "Smooth"};
}

} // namespace TypeUi

namespace {
QDoubleSpinBox* spin(QWidget* parent, double min, double max, const QString& suffix, int decimals = 1)
{
    auto* s = new QDoubleSpinBox(parent);
    s->setRange(min, max);
    s->setDecimals(decimals);
    s->setSuffix(suffix);
    s->setKeyboardTracking(false);
    s->setButtonSymbols(QAbstractSpinBox::NoButtons);
    s->setMinimumWidth(64);
    return s;
}

QLabel* label(const QString& text, const QString& tip, QWidget* parent)
{
    auto* l = new QLabel(text, parent);
    l->setToolTip(tip);
    l->setStyleSheet("color: #a8a8a8;");
    return l;
}

QToolButton* flatButton(QWidget* parent)
{
    auto* b = new QToolButton(parent);
    b->setCheckable(true);
    b->setFocusPolicy(Qt::NoFocus);
    b->setFixedSize(26, 24);
    b->setStyleSheet("QToolButton { border: 1px solid transparent; border-radius: 2px; }"
                     "QToolButton:hover { background: #3a3a3a; }"
                     "QToolButton:checked { background: #1d1d1d; border-color: #5a5a5a; }");
    return b;
}
} // namespace

// ================================================================ Character

CharacterPanel::CharacterPanel(QWidget* parent) : QWidget(parent)
{
    m_family = new QFontComboBox(this);
    m_style = new QComboBox(this);
    m_size = TypeUi::makeSizeCombo(this);
    m_leading = new QComboBox(this);
    m_leading->setEditable(true);
    m_leading->setInsertPolicy(QComboBox::NoInsert);
    m_leading->addItem("(Auto)");
    for (int v : {6, 8, 9, 10, 11, 12, 14, 18, 24, 30, 36, 48, 60, 72})
        m_leading->addItem(QString("%1 pt").arg(v));
    m_kerning = new QComboBox(this);
    m_kerning->addItems({"0", "Metrics", "Optical"});
    m_tracking = new QComboBox(this);
    m_tracking->setEditable(true);
    m_tracking->setInsertPolicy(QComboBox::NoInsert);
    for (int v : {-100, -75, -50, -25, -10, -5, 0, 5, 10, 25, 50, 75, 100, 200})
        m_tracking->addItem(QString::number(v));
    m_vScale = spin(this, 1, 1000, " %");
    m_hScale = spin(this, 1, 1000, " %");
    m_baseline = spin(this, -1000, 1000, " pt");
    m_color = new QToolButton(this);
    m_color->setFixedSize(46, 22);
    m_color->setIconSize(QSize(38, 14));
    m_color->setToolTip("Text color");
    m_aa = new QComboBox(this);
    m_aa->addItems(TypeUi::antiAliasNames());

    auto* grid = new QGridLayout;
    grid->setHorizontalSpacing(6);
    grid->setVerticalSpacing(5);
    {
        auto* row = new QHBoxLayout;
        row->setSpacing(2);
        row->addWidget(m_family, 1);
        m_browse = new QToolButton(this);
        m_browse->setText(QString::fromUtf8("\u2026"));
        m_browse->setToolTip("Font Browser: see every font, search, and keep favorites");
        connect(m_browse, &QToolButton::clicked, this, [this] {
            const QString f = FontBrowserDialog::pick(m_family->currentFont().family(), this);
            if (!f.isEmpty())
                m_family->setCurrentFont(QFont(f));
        });
        row->addWidget(m_browse);
        grid->addLayout(row, 0, 0, 1, 4);
    }
    grid->addWidget(m_style, 1, 0, 1, 4);
    grid->addWidget(label("Size", "Font size", this), 2, 0);
    grid->addWidget(m_size, 2, 1);
    grid->addWidget(label("Leading", "Space between lines", this), 2, 2);
    grid->addWidget(m_leading, 2, 3);
    grid->addWidget(label("Kerning", "Space between letter pairs", this), 3, 0);
    grid->addWidget(m_kerning, 3, 1);
    grid->addWidget(label("Tracking", "Space between all letters (1/1000 em)", this), 3, 2);
    grid->addWidget(m_tracking, 3, 3);
    grid->addWidget(label("V Scale", "Vertical scale", this), 4, 0);
    grid->addWidget(m_vScale, 4, 1);
    grid->addWidget(label("H Scale", "Horizontal scale", this), 4, 2);
    grid->addWidget(m_hScale, 4, 3);
    grid->addWidget(label("Baseline", "Baseline shift", this), 5, 0);
    grid->addWidget(m_baseline, 5, 1);
    grid->addWidget(label("Color", "Text color", this), 5, 2);
    grid->addWidget(m_color, 5, 3, Qt::AlignLeft);

    // Style buttons: Faux Bold, Faux Italic, All Caps, Small Caps, Superscript, Subscript, Underline, Strikethrough.
    struct Flag {
        const char* text;
        const char* tip;
        CharField field;
    };
    const Flag flags[8] = {{"T", "Faux Bold (Shift+Ctrl+B)", CharField::FauxBold},
                           {"T", "Faux Italic (Shift+Ctrl+I)", CharField::FauxItalic},
                           {"TT", "All Caps (Shift+Ctrl+K)", CharField::AllCaps},
                           {"Tᴛ", "Small Caps (Shift+Ctrl+H)", CharField::SmallCaps},
                           {"T¹", "Superscript (Shift+Ctrl++)", CharField::Superscript},
                           {"T₁", "Subscript (Alt+Shift+Ctrl++)", CharField::Subscript},
                           {"T", "Underline (Shift+Ctrl+U)", CharField::Underline},
                           {"T", "Strikethrough (Shift+Ctrl+/)", CharField::Strike}};
    auto* flagRow = new QHBoxLayout;
    flagRow->setSpacing(2);
    for (int i = 0; i < 8; ++i) {
        auto* b = flatButton(this);
        b->setText(QString::fromUtf8(flags[i].text));
        b->setToolTip(flags[i].tip);
        QFont f = b->font();
        f.setBold(i == 0);
        f.setItalic(i == 1);
        f.setUnderline(i == 6);
        f.setStrikeOut(i == 7);
        b->setFont(f);
        const CharField field = flags[i].field;
        connect(b, &QToolButton::toggled, this, [this, field](bool on) { emit charEdited(int(field), on); });
        flagRow->addWidget(b);
        m_flags[i] = b;
    }
    flagRow->addStretch();
    grid->addLayout(flagRow, 6, 0, 1, 4);

    // OpenType buttons (the font must have the feature for it to change anything).
    struct Ot {
        const char* text;
        const char* tip;
    };
    const Ot ots[9] = {{"ﬁ", "Standard Ligatures"}, {"ơ", "Contextual Alternates"}, {"st", "Discretionary Ligatures"},
                       {"𝒜", "Swash"}, {"aa", "Stylistic Alternates"}, {"T", "Titling Alternates"},
                       {"1ˢᵗ", "Ordinals"}, {"½", "Fractions"}, {"123", "Oldstyle Figures"}};
    auto* otRow = new QHBoxLayout;
    otRow->setSpacing(2);
    for (int i = 0; i < 9; ++i) {
        auto* b = flatButton(this);
        b->setText(QString::fromUtf8(ots[i].text));
        b->setToolTip(QString("OpenType: %1").arg(ots[i].tip));
        connect(b, &QToolButton::toggled, this, [this, i](bool on) {
            int bits = m_state.openType;
            bits = on ? (bits | (1 << i)) : (bits & ~(1 << i));
            m_state.openType = bits;
            emit charEdited(int(CharField::OpenType), bits);
        });
        otRow->addWidget(b);
        m_ot[i] = b;
    }
    otRow->addStretch();
    grid->addLayout(otRow, 7, 0, 1, 4);
    m_ss = new QComboBox(this);
    m_ss->addItem("No Stylistic Set");
    for (int i = 1; i <= 20; ++i)
        m_ss->addItem(QString("Stylistic Set %1").arg(i));
    m_ss->setToolTip("OpenType stylistic set (ss01–ss20), if the font has them");
    connect(m_ss, &QComboBox::activated, this, [this](int i) { emit charEdited(int(CharField::StylisticSet), i); });
    m_axesBtn = new QToolButton(this);
    m_axesBtn->setText("Variable Font…");
    m_axesBtn->setToolTip("Weight, width, slant and other axes of variable fonts");
    connect(m_axesBtn, &QToolButton::clicked, this, [this] { showAxesPopup(); });
    grid->addWidget(m_ss, 8, 0, 1, 2);
    grid->addWidget(m_axesBtn, 8, 2, 1, 2, Qt::AlignLeft);
    if (!openTypeSupported()) {
        for (QToolButton* b : m_ot)
            b->setEnabled(false);
        m_ss->setEnabled(false);
        m_axesBtn->setEnabled(false);
        m_axesBtn->setToolTip("Needs a newer build of the app");
    }
    grid->addWidget(label("Anti-aliasing", "How smooth the letter edges are", this), 9, 0, 1, 2);
    grid->addWidget(m_aa, 9, 2, 1, 2);
    // Asian type.
    m_tsume = new QComboBox(this);
    for (int i = 0; i <= 10; ++i)
        m_tsume->addItem(QString("%1%").arg(i * 10), i * 10);
    m_tsume->setToolTip("Tsume: takes out the empty space around Chinese, Japanese and Korean characters");
    connect(m_tsume, &QComboBox::activated, this, [this](int i) { emit charEdited(int(CharField::Tsume), i * 10); });
    auto wide = [this](const QString& text, const QString& tip, CharField field) {
        QToolButton* b = flatButton(this);
        b->setText(text);
        b->setToolTip(tip);
        b->setFixedSize(34, 24);
        connect(b, &QToolButton::toggled, this, [this, field](bool on) { emit charEdited(int(field), on); });
        return b;
    };
    m_tcy = wide("12", "Tate-Chu-Yoko: selected characters stand side by side in one cell of vertical text", CharField::TateChuYoko);
    m_rotate = wide("A\u21bb", "Vertical Latin: Roman letters lie on their side in vertical text", CharField::RotateRoman);
    auto* asian = new QHBoxLayout;
    asian->setSpacing(4);
    asian->addWidget(m_tsume, 1);
    asian->addWidget(m_tcy);
    asian->addWidget(m_rotate);
    grid->addWidget(label("Asian type", "For Chinese, Japanese and Korean text", this), 10, 0, 1, 2);
    grid->addLayout(asian, 10, 2, 1, 2);
    grid->setColumnStretch(1, 1);
    grid->setColumnStretch(3, 1);

    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(8, 8, 8, 8);
    lay->addLayout(grid);
    lay->addStretch();
    // Everything in the V Scale row and below, except the colour.
    std::function<void(QLayoutItem*)> collect = [&](QLayoutItem* item) {
        if (item->widget())
            m_more.push_back(item->widget());
        else if (QLayout* inner = item->layout())
            for (int i = 0; i < inner->count(); ++i)
                collect(inner->itemAt(i));
    };
    for (int i = 0; i < grid->count(); ++i) {
        int row, col, rs, cs;
        grid->getItemPosition(i, &row, &col, &rs, &cs);
        if (row == 4 || (row == 5 && col < 2) || row >= 7)
            collect(grid->itemAt(i));
    }

    connect(m_family, &QFontComboBox::currentFontChanged, this, [this](const QFont& f) {
        TypeUi::fillStyles(m_style, f.family(), m_state.style);
        emit charEdited(int(CharField::Family), f.family());
        emit charEdited(int(CharField::Style), m_style->currentText());
    });
    connect(m_style, &QComboBox::currentTextChanged, this, [this](const QString& s) {
        if (!s.isEmpty())
            emit charEdited(int(CharField::Style), s);
    });
    auto sizeDone = [this] {
        const double v = TypeUi::sizeFromText(m_size->currentText(), m_state.size);
        if (v > 0)
            emit charEdited(int(CharField::Size), v);
    };
    connect(m_size->lineEdit(), &QLineEdit::editingFinished, this, sizeDone);
    connect(m_size, &QComboBox::activated, this, sizeDone);
    auto leadDone = [this] {
        const QString t = m_leading->currentText();
        emit charEdited(int(CharField::Leading), t.contains("Auto") ? 0.0 : TypeUi::sizeFromText(t, 0));
    };
    connect(m_leading->lineEdit(), &QLineEdit::editingFinished, this, leadDone);
    connect(m_leading, &QComboBox::activated, this, leadDone);
    connect(m_kerning, &QComboBox::activated, this, [this](int i) { emit charEdited(int(CharField::Kerning), i); });
    auto trackDone = [this] {
        emit charEdited(int(CharField::Tracking), int(std::lround(TypeUi::sizeFromText(m_tracking->currentText(), 0))));
    };
    connect(m_tracking->lineEdit(), &QLineEdit::editingFinished, this, trackDone);
    connect(m_tracking, &QComboBox::activated, this, trackDone);
    connect(m_vScale, &QDoubleSpinBox::valueChanged, this, [this](double v) { emit charEdited(int(CharField::VScale), v); });
    connect(m_hScale, &QDoubleSpinBox::valueChanged, this, [this](double v) { emit charEdited(int(CharField::HScale), v); });
    connect(m_baseline, &QDoubleSpinBox::valueChanged, this, [this](double v) { emit charEdited(int(CharField::Baseline), v); });
    connect(m_color, &QToolButton::clicked, this, [this] {
        const QColor c = ColorPickerDialog::getColor(m_state.color, this, "Color Picker (Text Color)");
        if (c.isValid())
            emit charEdited(int(CharField::Color), c);
    });
    connect(m_aa, &QComboBox::activated, this, [this](int i) { emit antiAliasEdited(i); });
    setState(CharStyle(), 2);
}

void CharacterPanel::setCompact(bool compact)
{
    layout()->setContentsMargins(0, 0, 0, 0);
    for (QWidget* w : m_more)
        w->setVisible(!compact);
}

void CharacterPanel::setState(const CharStyle& s, int antiAlias)
{
    m_state = s;
    {
        QSignalBlocker b(m_family);
        m_family->setCurrentFont(QFont(s.family));
    }
    TypeUi::fillStyles(m_style, s.family, s.style);
    TypeUi::setSizeText(m_size, s.size);
    {
        QSignalBlocker b(m_leading);
        m_leading->setEditText(s.leading > 0 ? QString("%1 pt").arg(QString::number(s.leading, 'g', 4)) : "(Auto)");
    }
    {
        QSignalBlocker b(m_kerning);
        m_kerning->setCurrentIndex(std::clamp(s.kerning, 0, 2));
    }
    {
        QSignalBlocker b(m_tracking);
        m_tracking->setEditText(QString::number(s.tracking));
    }
    for (auto [box, v] : {std::pair{m_vScale, s.vScale}, std::pair{m_hScale, s.hScale}, std::pair{m_baseline, s.baselineShift}}) {
        QSignalBlocker b(box);
        box->setValue(v);
    }
    m_color->setIcon(TypeUi::colorIcon(s.color, QSize(38, 14)));
    const bool flags[8] = {s.fauxBold, s.fauxItalic, s.allCaps, s.smallCaps, s.superscript, s.subscript, s.underline, s.strike};
    for (int i = 0; i < 8; ++i) {
        QSignalBlocker b(m_flags[i]);
        m_flags[i]->setChecked(flags[i]);
    }
    for (int i = 0; i < 9; ++i) {
        QSignalBlocker b(m_ot[i]);
        m_ot[i]->setChecked(s.openType & (1 << i));
    }
    {
        QSignalBlocker b(m_ss);
        m_ss->setCurrentIndex(std::clamp(s.stylisticSet, 0, 20));
    }
    m_axesBtn->setText(s.axes.isEmpty() ? QString("Variable Font…") : QString("Variable Font ✓"));
    {
        QSignalBlocker b1(m_tsume), b2(m_tcy), b3(m_rotate);
        m_tsume->setCurrentIndex(std::clamp(int(std::lround(s.tsume / 10.0)), 0, 10));
        m_tcy->setChecked(s.tcy);
        m_rotate->setChecked(s.rotateRoman);
    }
    QSignalBlocker b(m_aa);
    m_aa->setCurrentIndex(std::clamp(antiAlias, 0, 4));
}

void CharacterPanel::showAxesPopup()
{
    // Registered axes of variable fonts. A font that lacks an axis ignores it.
    struct Axis {
        const char* tag;
        const char* name;
        double lo, hi, def;
    };
    static const Axis axes[] = {{"wght", "Weight", 1, 1000, 400}, {"wdth", "Width", 25, 200, 100},
                                {"slnt", "Slant", -90, 90, 0},     {"ital", "Italic", 0, 1, 0},
                                {"opsz", "Optical Size", 6, 144, 12}};
    auto* pop = new QFrame(this, Qt::Popup);
    pop->setAttribute(Qt::WA_DeleteOnClose);
    pop->setFrameShape(QFrame::StyledPanel);
    auto* g = new QGridLayout(pop);
    g->setContentsMargins(10, 10, 10, 10);
    g->addWidget(new QLabel("<b>Variable font axes</b> (tick to set)", pop), 0, 0, 1, 3);
    const QMap<QString, double> cur = parseAxes(m_state.axes);
    struct Row {
        QString tag;
        QCheckBox* on;
        QDoubleSpinBox* v;
    };
    auto rows = std::make_shared<std::vector<Row>>();
    int r = 1;
    for (const Axis& a : axes) {
        auto* on = new QCheckBox(a.name, pop);
        auto* v = new QDoubleSpinBox(pop);
        v->setRange(a.lo, a.hi);
        v->setDecimals(a.hi - a.lo > 10 ? 0 : 2);
        v->setValue(cur.value(a.tag, a.def));
        on->setChecked(cur.contains(a.tag));
        g->addWidget(on, r, 0);
        g->addWidget(v, r, 1);
        g->addWidget(new QLabel(QString("(%1)").arg(a.tag), pop), r, 2);
        rows->push_back({a.tag, on, v});
        ++r;
    }
    auto emitAxes = [this, rows] {
        QMap<QString, double> m;
        for (const Row& row : *rows)
            if (row.on->isChecked())
                m.insert(row.tag, row.v->value());
        m_state.axes = formatAxes(m);
        emit charEdited(int(CharField::Axes), m_state.axes);
    };
    for (const Row& row : *rows) {
        QCheckBox* on = row.on;
        connect(row.on, &QCheckBox::toggled, pop, [emitAxes](bool) { emitAxes(); });
        connect(row.v, &QDoubleSpinBox::valueChanged, pop, [emitAxes, on](double) {
            if (!on->isChecked())
                on->setChecked(true); // toggled() emits
            else
                emitAxes();
        });
    }
    pop->adjustSize();
    pop->move(m_axesBtn->mapToGlobal(QPoint(0, m_axesBtn->height())));
    pop->show();
}

// ================================================================ Paragraph

ParagraphPanel::ParagraphPanel(QWidget* parent) : QWidget(parent)
{
    static const char* icons[7] = {"text-align-left", "text-align-center", "text-align-right", "text-justify-left",
                                   "text-justify-center", "text-justify-right", "text-justify-all"};
    static const char* tips[7] = {"Left align text", "Center text", "Right align text", "Justify last left",
                                  "Justify last centered", "Justify last right", "Justify all"};
    auto* group = new QButtonGroup(this);
    auto* alignRow = new QHBoxLayout;
    alignRow->setSpacing(2);
    for (int i = 0; i < 7; ++i) {
        auto* b = flatButton(this);
        b->setIcon(Icons::get(QString(":/icons/%1.svg").arg(icons[i])));
        b->setIconSize(QSize(18, 18));
        b->setToolTip(tips[i]);
        group->addButton(b, i);
        alignRow->addWidget(b);
        m_align[i] = b;
        if (i == 2)
            alignRow->addSpacing(8);
    }
    alignRow->addStretch();
    connect(group, &QButtonGroup::idClicked, this, [this](int id) { emit paraEdited(int(ParaField::Align), id); });

    m_left = spin(this, -1296, 1296, " pt");
    m_right = spin(this, -1296, 1296, " pt");
    m_first = spin(this, -1296, 1296, " pt");
    m_before = spin(this, 0, 1296, " pt");
    m_after = spin(this, 0, 1296, " pt");
    m_hyphenate = new QCheckBox("Hyphenate", this);
    m_list = new QComboBox(this);
    m_list->addItems({"No List", QString::fromUtf8("\u2022 Bullets"), "1. Numbers"});
    m_list->setToolTip("Bulleted or numbered list");
    m_direction = new QComboBox(this);
    m_direction->addItems({"Direction: Auto", "Left to Right", "Right to Left"});
    m_direction->setToolTip("Writing direction of the paragraph. Auto follows the first letters "
                            "(Arabic and Hebrew run right to left).");
    auto* grid = new QGridLayout;
    grid->setHorizontalSpacing(6);
    grid->setVerticalSpacing(5);
    grid->addLayout(alignRow, 0, 0, 1, 4);
    grid->addWidget(label("Indent left", "Indent left margin", this), 1, 0);
    grid->addWidget(m_left, 1, 1);
    grid->addWidget(label("Indent right", "Indent right margin", this), 1, 2);
    grid->addWidget(m_right, 1, 3);
    grid->addWidget(label("First line", "Indent first line", this), 2, 0);
    grid->addWidget(m_first, 2, 1);
    grid->addWidget(label("Space before", "Add space before paragraph", this), 3, 0);
    grid->addWidget(m_before, 3, 1);
    grid->addWidget(label("Space after", "Add space after paragraph", this), 3, 2);
    grid->addWidget(m_after, 3, 3);
    grid->addWidget(m_hyphenate, 4, 0, 1, 2);
    grid->addWidget(m_list, 4, 2, 1, 2);
    grid->addWidget(m_direction, 5, 0, 1, 4);
    m_kinsoku = new QComboBox(this);
    m_kinsoku->addItems({"Line breaks: None", "Line breaks: Loose", "Line breaks: Strict"});
    m_kinsoku->setToolTip("Kinsoku: which Asian punctuation may not start or end a line");
    m_mojikumi = new QComboBox(this);
    m_mojikumi->addItems({"Punctuation: Full Width", "Punctuation: Half Width"});
    m_mojikumi->setToolTip("Mojikumi: how much room Asian punctuation takes");
    grid->addWidget(m_kinsoku, 6, 0, 1, 2);
    grid->addWidget(m_mojikumi, 6, 2, 1, 2);
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(8, 8, 8, 8);
    lay->addLayout(grid);
    lay->addStretch();
    for (int i = 0; i < grid->count(); ++i) {
        int row, col, rs, cs;
        grid->getItemPosition(i, &row, &col, &rs, &cs);
        if (QWidget* w = grid->itemAt(i)->widget(); w && ((row >= 1 && row <= 3) || row >= 5))
            m_more.push_back(w);
    }
    const std::pair<QDoubleSpinBox*, ParaField> fields[] = {{m_left, ParaField::IndentLeft},
                                                            {m_right, ParaField::IndentRight},
                                                            {m_first, ParaField::IndentFirst},
                                                            {m_before, ParaField::SpaceBefore},
                                                            {m_after, ParaField::SpaceAfter}};
    for (const auto& [box, field] : fields) {
        const ParaField f = field;
        connect(box, &QDoubleSpinBox::valueChanged, this, [this, f](double v) { emit paraEdited(int(f), v); });
    }
    connect(m_hyphenate, &QCheckBox::toggled, this, [this](bool on) { emit paraEdited(int(ParaField::Hyphenate), on); });
    connect(m_list, &QComboBox::currentIndexChanged, this, [this](int i) { emit paraEdited(int(ParaField::List), i); });
    connect(m_direction, &QComboBox::currentIndexChanged, this, [this](int i) { emit paraEdited(int(ParaField::Direction), i); });
    connect(m_kinsoku, &QComboBox::activated, this, [this](int i) { emit paraEdited(int(ParaField::Kinsoku), i); });
    connect(m_mojikumi, &QComboBox::activated, this, [this](int i) { emit paraEdited(int(ParaField::Mojikumi), i); });
    setState(ParaStyle());
}

void ParagraphPanel::setCompact(bool compact)
{
    layout()->setContentsMargins(0, 0, 0, 0);
    for (QWidget* w : m_more)
        w->setVisible(!compact);
}

void ParagraphPanel::setState(const ParaStyle& s)
{
    for (int i = 0; i < 7; ++i) {
        QSignalBlocker b(m_align[i]);
        m_align[i]->setChecked(i == s.align);
    }
    for (auto [box, v] : {std::pair{m_left, s.indentLeft}, std::pair{m_right, s.indentRight}, std::pair{m_first, s.indentFirst},
                          std::pair{m_before, s.spaceBefore}, std::pair{m_after, s.spaceAfter}}) {
        QSignalBlocker b(box);
        box->setValue(v);
    }
    QSignalBlocker b(m_hyphenate);
    m_hyphenate->setChecked(s.hyphenate);
    QSignalBlocker lb(m_list);
    m_list->setCurrentIndex(std::clamp(s.list, 0, 2));
    QSignalBlocker db(m_direction);
    m_direction->setCurrentIndex(std::clamp(s.direction, 0, 2));
    m_kinsoku->setCurrentIndex(std::clamp(s.kinsoku, 0, 2));
    m_mojikumi->setCurrentIndex(std::clamp(s.mojikumi, 0, m_mojikumi->count() - 1));
}
