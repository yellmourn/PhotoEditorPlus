#include "panels/LibraryPanels.h"
#include "looks/Icons.h"

#include "Annotations.h"
#include "Document.h"
#include "ScrubField.h"
#include "ToolSettings.h"

#include <QApplication>
#include <QButtonGroup>
#include <QDoubleSpinBox>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDateTime>
#include <QFile>
#include <QFileDialog>
#include <QFontComboBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QPainter>
#include <QPushButton>
#include <QRawFont>
#include <QTableWidget>
#include <QTextEdit>
#include <QTextStream>
#include <QToolButton>
#include <QVBoxLayout>

#include <cmath>

namespace {

QToolButton* footButton(const QString& icon, const QString& tip, QWidget* parent)
{
    auto* b = new QToolButton(parent);
    b->setIcon(Icons::get(icon));
    b->setIconSize(QSize(16, 16));
    b->setAutoRaise(true);
    b->setToolTip(tip);
    return b;
}

} // namespace

// ------------------------------------------------------------------ preset grid

PresetGridPanel::PresetGridPanel(const QString& newTip, const QString& emptyText, QWidget* parent)
    : QWidget(parent)
{
    m_list = new QListWidget(this);
    m_list->setViewMode(QListView::IconMode);
    m_list->setIconSize(QSize(40, 40));
    m_list->setGridSize(QSize(50, 50));
    m_list->setResizeMode(QListView::Adjust);
    m_list->setMovement(QListView::Static);
    m_list->setUniformItemSizes(true);
    m_list->setContextMenuPolicy(Qt::CustomContextMenu);
    m_empty = new QLabel(emptyText, this);
    m_empty->setWordWrap(true);
    m_empty->setStyleSheet("color: #999;");
    m_empty->hide();
    auto* add = footButton(":/icons/layer-new.svg", newTip, this);
    auto* del = footButton(":/icons/trash.svg", "Delete preset", this);
    auto* view = new QToolButton(this);
    view->setText("☰");
    view->setAutoRaise(true);
    view->setToolTip("Thumbnail size");
    auto* menu = new QMenu(view);
    for (int s : {24, 40, 64}) {
        menu->addAction(s == 24 ? "Small Thumbnails" : s == 40 ? "Medium Thumbnails" : "Large Thumbnails", this, [this, s] {
            m_list->setIconSize(QSize(s, s));
            m_list->setGridSize(QSize(s + 10, s + 10));
        });
    }
    view->setMenu(menu);
    view->setPopupMode(QToolButton::InstantPopup);
    connect(add, &QToolButton::clicked, this, &PresetGridPanel::newRequested);
    connect(del, &QToolButton::clicked, this, [this] {
        if (m_list->currentRow() >= 0)
            emit deleteRequested(m_list->currentRow());
    });
    connect(m_list, &QListWidget::itemClicked, this, [this](QListWidgetItem* it) { emit chosen(m_list->row(it)); });
    connect(m_list, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* it) { emit activated(m_list->row(it)); });
    connect(m_list, &QListWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        QListWidgetItem* it = m_list->itemAt(pos);
        if (!it)
            return;
        const int row = m_list->row(it);
        QMenu m;
        m.addAction("Rename…", this, [this, row] { emit renameRequested(row); });
        m.addAction("Delete", this, [this, row] { emit deleteRequested(row); });
        m.exec(m_list->viewport()->mapToGlobal(pos));
    });
    auto* foot = new QHBoxLayout;
    foot->setContentsMargins(4, 0, 4, 2);
    foot->addWidget(view);
    foot->addStretch();
    foot->addWidget(add);
    foot->addWidget(del);
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(2, 2, 2, 2);
    lay->setSpacing(2);
    lay->addWidget(m_list, 1);
    lay->addWidget(m_empty);
    lay->addLayout(foot);
}

void PresetGridPanel::fillPanelMenu(QMenu* menu)
{
    menu->addAction("New…", this, &PresetGridPanel::newRequested);
    if (menuExtras)
        menuExtras(menu);
}

void PresetGridPanel::reload()
{
    const int keep = m_list->currentRow();
    m_list->clear();
    if (!items)
        return;
    for (const Item& i : items()) {
        auto* it = new QListWidgetItem(QIcon(QPixmap::fromImage(i.icon)), QString(), m_list);
        it->setToolTip(i.name);
    }
    m_empty->setVisible(m_list->count() == 0);
    if (keep >= 0 && keep < m_list->count())
        m_list->setCurrentRow(keep);
}

void PresetGridPanel::setCurrent(int index)
{
    if (index >= 0 && index < m_list->count())
        m_list->setCurrentRow(index);
}

int PresetGridPanel::current() const { return m_list->currentRow(); }

// ------------------------------------------------------------------ Notes

NotesPanel::NotesPanel(QWidget* parent)
    : QWidget(parent)
{
    m_header = new QLabel(this);
    m_text = new QTextEdit(this);
    m_text->setPlaceholderText("Choose the Note tool (I) and click the picture to add a note.");
    auto* prev = footButton(":/icons/arrow-left.svg", "Previous note", this);
    prev->setText("◀");
    auto* next = footButton(":/icons/arrow-right.svg", "Next note", this);
    next->setText("▶");
    auto* del = footButton(":/icons/trash.svg", "Delete note", this);
    connect(prev, &QToolButton::clicked, this, [this] { step(-1); });
    connect(next, &QToolButton::clicked, this, [this] { step(1); });
    connect(del, &QToolButton::clicked, this, [this] {
        if (!m_doc)
            return;
        Annotations::Data a = Annotations::load(m_doc);
        if (a.currentNote < 0 || a.currentNote >= int(a.notes.size()))
            return;
        a.notes.erase(a.notes.begin() + a.currentNote);
        a.currentNote = a.notes.empty() ? -1 : std::min(a.currentNote, int(a.notes.size()) - 1);
        Annotations::save(m_doc, a);
    });
    connect(m_text, &QTextEdit::textChanged, this, [this] {
        if (m_loading || !m_doc)
            return;
        Annotations::Data a = Annotations::load(m_doc);
        if (a.currentNote < 0 || a.currentNote >= int(a.notes.size()))
            return;
        a.notes[size_t(a.currentNote)].text = m_text->toPlainText();
        m_loading = true;
        Annotations::save(m_doc, a);
        m_loading = false;
    });
    auto* foot = new QHBoxLayout;
    foot->addWidget(prev);
    foot->addWidget(next);
    foot->addStretch();
    foot->addWidget(del);
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(4, 4, 4, 2);
    lay->addWidget(m_header);
    lay->addWidget(m_text, 1);
    lay->addLayout(foot);
    refresh();
}

void NotesPanel::setDocument(Document* doc)
{
    m_doc = doc;
    refresh();
}

void NotesPanel::step(int delta)
{
    if (!m_doc)
        return;
    Annotations::Data a = Annotations::load(m_doc);
    if (a.notes.empty())
        return;
    a.currentNote = (std::max(0, a.currentNote) + delta + int(a.notes.size())) % int(a.notes.size());
    Annotations::save(m_doc, a);
}

void NotesPanel::refresh()
{
    if (m_loading)
        return;
    m_loading = true;
    if (!m_doc) {
        m_header->setText("No document");
        m_text->clear();
        m_text->setEnabled(false);
        m_loading = false;
        return;
    }
    const Annotations::Data a = Annotations::load(m_doc);
    const bool has = a.currentNote >= 0 && a.currentNote < int(a.notes.size());
    m_text->setEnabled(has);
    if (has) {
        const auto& n = a.notes[size_t(a.currentNote)];
        m_header->setText(QString("%1 of %2%3").arg(a.currentNote + 1).arg(a.notes.size())
                              .arg(n.author.isEmpty() ? QString() : "  ·  " + n.author));
        if (m_text->toPlainText() != n.text)
            m_text->setPlainText(n.text);
    } else {
        m_header->setText(a.notes.empty() ? "No notes" : QString("%1 notes").arg(a.notes.size()));
        m_text->clear();
    }
    m_loading = false;
}

// ------------------------------------------------------------------ Measurement Log

static const QStringList kLogColumns = {"Label", "Date and Time", "Document", "Source", "Count", "Length", "Angle",
                                        "Width", "Height", "Area", "Perimeter"};

MeasurementLogPanel::MeasurementLogPanel(QWidget* parent)
    : QWidget(parent)
{
    m_table = new QTableWidget(this);
    m_table->setColumnCount(kLogColumns.size());
    m_table->setHorizontalHeaderLabels(kLogColumns);
    m_table->verticalHeader()->setVisible(false);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    auto* rec = new QPushButton("Record Measurements", this);
    rec->setToolTip("Measures the selection, the ruler line or the count marks");
    auto* exp = footButton(":/icons/export.svg", "Export the log as a text (CSV) file", this);
    exp->setText("⤓");
    auto* del = footButton(":/icons/trash.svg", "Delete the selected rows", this);
    connect(rec, &QPushButton::clicked, this, [this] {
        if (m_doc)
            record(m_doc, m_docName, QString());
    });
    connect(del, &QToolButton::clicked, this, [this] {
        if (!m_doc)
            return;
        Annotations::Data a = Annotations::load(m_doc);
        QList<int> rows;
        for (const auto& r : m_table->selectionModel()->selectedRows())
            rows << r.row();
        std::sort(rows.begin(), rows.end(), std::greater<int>());
        for (int r : rows)
            if (r < a.log.size())
                a.log.removeAt(r);
        Annotations::save(m_doc, a);
    });
    connect(exp, &QToolButton::clicked, this, [this] {
        const QString path = QFileDialog::getSaveFileName(this, "Export Measurements", "Measurements.csv", "CSV (*.csv)");
        if (path.isEmpty())
            return;
        QFile f(path);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Text))
            return;
        QTextStream out(&f);
        out << kLogColumns.join(',') << "\n";
        for (int r = 0; r < m_table->rowCount(); ++r) {
            QStringList cells;
            for (int c = 0; c < m_table->columnCount(); ++c)
                cells << "\"" + (m_table->item(r, c) ? m_table->item(r, c)->text() : QString()) + "\"";
            out << cells.join(',') << "\n";
        }
    });
    auto* foot = new QHBoxLayout;
    foot->addWidget(rec);
    foot->addStretch();
    foot->addWidget(exp);
    foot->addWidget(del);
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(2, 2, 2, 2);
    lay->addLayout(foot);
    lay->addWidget(m_table, 1);
}

void MeasurementLogPanel::setDocument(Document* doc, const QString& docName)
{
    m_doc = doc;
    m_docName = docName;
    refresh();
}

void MeasurementLogPanel::refresh()
{
    m_table->setRowCount(0);
    if (!m_doc)
        return;
    const Annotations::Data a = Annotations::load(m_doc);
    m_table->setRowCount(a.log.size());
    for (int r = 0; r < a.log.size(); ++r) {
        const QJsonObject o = a.log.at(r).toObject();
        for (int c = 0; c < kLogColumns.size(); ++c)
            m_table->setItem(r, c, new QTableWidgetItem(o.value(kLogColumns[c]).toVariant().toString()));
    }
    m_table->resizeColumnsToContents();
}

void MeasurementLogPanel::record(Document* doc, const QString& docName, const QString& source)
{
    Annotations::Data a = Annotations::load(doc);
    QJsonObject row;
    row["Label"] = QString("Measurement %1").arg(a.log.size() + 1);
    row["Date and Time"] = QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm:ss");
    row["Document"] = docName;
    const QString src = !source.isEmpty() ? source : doc->hasSelection() ? "Selection" : a.hasRuler ? "Ruler" : "Count";
    row["Source"] = src;
    if (src == "Selection") {
        const QRect b = doc->selectionBounds();
        long area = 0, edge = 0;
        const QImage& m = doc->selection();
        for (int y = b.top(); y <= b.bottom(); ++y) {
            const uchar* s = m.constScanLine(y);
            for (int x = b.left(); x <= b.right(); ++x) {
                if (s[x] < 128)
                    continue;
                ++area;
                const bool border = x == 0 || y == 0 || x == m.width() - 1 || y == m.height() - 1 || s[x - 1] < 128 ||
                                    s[x + 1] < 128 || m.constScanLine(y - 1)[x] < 128 || m.constScanLine(y + 1)[x] < 128;
                edge += border;
            }
        }
        row["Width"] = b.width();
        row["Height"] = b.height();
        row["Area"] = double(area);
        row["Perimeter"] = double(edge);
    } else if (src == "Ruler" && a.hasRuler) {
        row["Length"] = std::round(Annotations::rulerLength(a) * 10) / 10;
        row["Angle"] = std::round(Annotations::rulerAngle(a) * 10) / 10;
        row["Width"] = std::round((a.r1.x() - a.r0.x()) * 10) / 10;
        row["Height"] = std::round((a.r1.y() - a.r0.y()) * 10) / 10;
    } else {
        const auto& g = a.counts[size_t(a.currentCount)];
        row["Count"] = int(g.points.size());
        row["Label"] = g.name;
    }
    a.log.append(row);
    Annotations::save(doc, a);
}

// ------------------------------------------------------------------ Glyphs

GlyphsPanel::GlyphsPanel(QWidget* parent)
    : QWidget(parent)
{
    m_font = new QFontComboBox(this);
    m_range = new QComboBox(this);
    m_range->addItems({"Entire Font", "Basic Latin", "Latin Extended", "Punctuation", "Currency", "Arrows", "Math",
                       "Shapes", "Dingbats", "Greek", "Cyrillic"});
    m_grid = new QListWidget(this);
    m_grid->setViewMode(QListView::IconMode);
    m_grid->setGridSize(QSize(30, 30));
    m_grid->setResizeMode(QListView::Adjust);
    m_grid->setMovement(QListView::Static);
    m_grid->setUniformItemSizes(true);
    m_grid->setToolTip("Double-click a character to type it (or copy it when not typing)");
    connect(m_font, &QFontComboBox::currentFontChanged, this, [this] { fill(); });
    connect(m_range, &QComboBox::currentIndexChanged, this, [this] { fill(); });
    connect(m_grid, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* it) {
        emit glyphChosen(it->text(), m_font->currentFont().family());
    });
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(2, 2, 2, 2);
    lay->addWidget(m_font);
    lay->addWidget(m_range);
    lay->addWidget(m_grid, 1);
    fill();
}

void GlyphsPanel::fill()
{
    m_grid->clear();
    QFont f = m_font->currentFont();
    f.setPointSize(13);
    m_grid->setFont(f);
    const QRawFont raw = QRawFont::fromFont(f);
    static const std::vector<std::pair<uint, uint>> ranges = {
        {0x20, 0x2FFF}, {0x20, 0x7E}, {0xA0, 0x24F}, {0x2000, 0x206F}, {0x20A0, 0x20CF}, {0x2190, 0x21FF},
        {0x2200, 0x22FF}, {0x25A0, 0x25FF}, {0x2700, 0x27BF}, {0x370, 0x3FF}, {0x400, 0x4FF}};
    const auto [from, to] = ranges[size_t(std::max(0, m_range->currentIndex()))];
    int n = 0;
    for (uint c = from; c <= to && n < 2500; ++c) {
        if (c < 0x20 || (c >= 0x7F && c < 0xA0))
            continue;
        if (raw.isValid() && !raw.supportsCharacter(c))
            continue;
        auto* it = new QListWidgetItem(QString::fromUcs4(reinterpret_cast<const char32_t*>(&c), 1), m_grid);
        it->setTextAlignment(Qt::AlignCenter);
        it->setToolTip(QString("U+%1").arg(c, 4, 16, QChar('0')).toUpper());
        ++n;
    }
}

// ------------------------------------------------------------------ Clone Source

CloneSourcePanel::CloneSourcePanel(ToolSettings* settings, QWidget* parent)
    : QWidget(parent)
    , m_settings(settings)
{
    auto* slotRow = new QHBoxLayout;
    auto* group = new QButtonGroup(this);
    for (int i = 0; i < 5; ++i) {
        auto* b = new QToolButton(this);
        b->setIcon(Icons::get(":/icons/clone-stamp.svg"));
        b->setText(QString::number(i + 1));
        b->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        b->setCheckable(true);
        b->setToolTip(QString("Clone source %1 (Alt+click with the Clone Stamp sets it)").arg(i + 1));
        group->addButton(b, i);
        slotRow->addWidget(b);
    }
    slotRow->addStretch();
    connect(group, &QButtonGroup::idClicked, this, [this](int id) {
        m_settings->cloneSlot = id;
        refresh();
        emit changed();
    });
    m_sync.push_back([this, group] {
        if (auto* b = group->button(m_settings->cloneSlot))
            b->setChecked(true);
    });
    auto* source = new QLabel(this);
    m_sync.push_back([this, source] {
        const auto& s = m_settings->cloneSlots[m_settings->cloneSlot];
        source->setText(s.set ? QString("Source: X %1  Y %2").arg(qRound(s.point.x())).arg(qRound(s.point.y()))
                              : "Source: not set (Alt+click with the Clone Stamp)");
    });
    auto num = [this](const QString& label, double min, double max, double ToolSettings::CloneSlot::*field, const QString& suffix) {
        auto* row = new QHBoxLayout;
        row->addWidget(new QLabel(label, this));
        auto* spin = new QDoubleSpinBox(this);
        spin->setRange(min, max);
        spin->setDecimals(1);
        spin->setSuffix(suffix);
        connect(spin, &QDoubleSpinBox::valueChanged, this, [this, field](double v) {
            m_settings->cloneSlots[m_settings->cloneSlot].*field = v;
            emit changed();
        });
        m_sync.push_back([this, spin, field] {
            QSignalBlocker b(spin);
            spin->setValue(m_settings->cloneSlots[m_settings->cloneSlot].*field);
        });
        row->addWidget(spin, 1);
        return row;
    };
    auto flip = [this](const QString& text, bool ToolSettings::CloneSlot::*field) {
        auto* b = new QToolButton(this);
        b->setText(text);
        b->setCheckable(true);
        connect(b, &QToolButton::toggled, this, [this, field](bool on) {
            m_settings->cloneSlots[m_settings->cloneSlot].*field = on;
            emit changed();
        });
        m_sync.push_back([this, b, field] {
            QSignalBlocker bl(b);
            b->setChecked(m_settings->cloneSlots[m_settings->cloneSlot].*field);
        });
        return b;
    };
    auto* flips = new QHBoxLayout;
    flips->addWidget(flip("Flip Horizontal", &ToolSettings::CloneSlot::flipH));
    flips->addWidget(flip("Flip Vertical", &ToolSettings::CloneSlot::flipV));
    auto* reset = new QToolButton(this);
    reset->setText("Reset");
    reset->setToolTip("Reset scale, angle and flips");
    connect(reset, &QToolButton::clicked, this, [this] {
        auto& s = m_settings->cloneSlots[m_settings->cloneSlot];
        s.w = s.h = 100;
        s.angle = 0;
        s.flipH = s.flipV = false;
        refresh();
        emit changed();
    });
    flips->addWidget(reset);
    flips->addStretch();
    auto* overlay = new QCheckBox("Show Overlay", this);
    connect(overlay, &QCheckBox::toggled, this, [this](bool on) {
        m_settings->cloneOverlay = on;
        emit changed();
    });
    m_sync.push_back([this, overlay] {
        QSignalBlocker b(overlay);
        overlay->setChecked(m_settings->cloneOverlay);
    });
    auto* opacity = new ScrubField("Opacity:", 1, 100, "%", true, this);
    connect(opacity, &ScrubField::valueChanged, this, [this](int v) { m_settings->cloneOverlayOpacity = v; });
    m_sync.push_back([this, opacity] { opacity->setValue(m_settings->cloneOverlayOpacity); });

    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(6, 4, 6, 4);
    lay->addLayout(slotRow);
    lay->addWidget(source);
    lay->addLayout(num("W:", 1, 1000, &ToolSettings::CloneSlot::w, " %"));
    lay->addLayout(num("H:", 1, 1000, &ToolSettings::CloneSlot::h, " %"));
    lay->addLayout(num("Angle:", -180, 180, &ToolSettings::CloneSlot::angle, "°"));
    lay->addLayout(flips);
    auto* ov = new QHBoxLayout;
    ov->addWidget(overlay);
    ov->addWidget(opacity);
    lay->addLayout(ov);
    lay->addStretch();
    refresh();
}

void CloneSourcePanel::refresh()
{
    for (auto& f : m_sync)
        f();
}
