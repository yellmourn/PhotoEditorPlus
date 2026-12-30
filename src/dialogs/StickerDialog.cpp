#include "dialogs/StickerDialog.h"

#include "ExportFiles.h"
#include "FileFormats.h"
#include "SafeFile.h"
#include "dialogs/SheetCanvas.h"

#include <QApplication>
#include <QCheckBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QDragEnterEvent>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QLocale>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPageSize>
#include <QPainter>
#include <QPdfWriter>
#include <QPushButton>
#include <QScopedValueRollback>
#include <QSettings>
#include <QSpinBox>
#include <QThreadPool>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace {
constexpr double in = 25.4;
constexpr int kLargest = 3000; // pixels; more than a sticker needs
const QStringList kPictures{"Pictures (*.png *.jpg *.jpeg *.webp *.svg *.psd *.tif *.tiff *.gif *.bmp *.heic *.avif *.kra *.clip *.pdn *.xcf)", "All Files (*)"};
} // namespace

// The sheet with its stickers.
class StickerSheet : public QWidget
{
public:
    struct Cell {
        int item = 0;
        QTransform to;       // sticker millimeters to sheet millimeters
        const QImage* image = nullptr;
        double scale = 1;    // image pixels per millimeter
        QPainterPath line;
    };
    explicit StickerSheet(QWidget* parent) : QWidget(parent)
    {
        setMinimumSize(360, 300);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        setAcceptDrops(true);
    }
    QSizeF page{210, 297};
    QRectF usable;
    bool showUsable = false;
    std::vector<Cell> cells;
    int selected = -1;
    std::function<void(int)> clicked;
    std::function<void(const QStringList&)> dropped;

    QRectF pageRect() const
    {
        const double k = std::min((width() - 24.0) / page.width(), (height() - 24.0) / page.height());
        const QSizeF s = page * k;
        return QRectF(QPointF((width() - s.width()) / 2, (height() - s.height()) / 2), s);
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.fillRect(rect(), QColor(38, 38, 38));
        const QRectF r = pageRect();
        p.fillRect(r, QColor(222, 226, 230)); // not white, or white borders couldn't be seen
        const double k = r.width() / page.width();
        p.translate(r.topLeft());
        p.scale(k, k);
        if (showUsable) {
            p.setPen(QPen(QColor(150, 156, 164), 1 / k, Qt::DashLine));
            p.drawRect(usable);
        }
        for (const Cell& c : cells) {
            p.save();
            p.setTransform(c.to, true);
            if (c.image)
                p.drawImage(QRectF(QPointF(), QSizeF(c.image->size()) / c.scale), *c.image);
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(c.item == selected ? QColor("#4a9eff") : QColor(230, 0, 126), (c.item == selected ? 2.4 : 1.3) / k));
            p.drawPath(c.line);
            p.restore();
        }
        if (cells.empty()) {
            p.resetTransform();
            p.setPen(QColor(90, 90, 90));
            p.drawText(r, Qt::AlignCenter, "Add pictures, or drop them here");
        }
    }
    void mousePressEvent(QMouseEvent* e) override
    {
        const QRectF r = pageRect();
        const QPointF at = (e->position() - r.topLeft()) * (page.width() / r.width());
        for (const Cell& c : cells)
            if (c.line.contains(c.to.inverted().map(at)) && clicked) {
                const auto tell = clicked;
                tell(c.item);
                return;
            }
    }
    void dragEnterEvent(QDragEnterEvent* e) override
    {
        if (e->mimeData()->hasUrls())
            e->acceptProposedAction();
    }
    void dropEvent(QDropEvent* e) override
    {
        QStringList files;
        for (const QUrl& u : e->mimeData()->urls())
            if (u.isLocalFile())
                files << u.toLocalFile();
        if (!files.isEmpty() && dropped)
            dropped(files);
    }
};

StickerDialog::StickerDialog(const Layers& layers, const Subject& subject, QWidget* parent)
    : PreviewDialog("Sticker Maker", "stickers", parent), m_layers(layers), m_subject(subject)
{
    m_sheet = new StickerSheet(this);
    useCanvas(m_sheet);
    m_sheet->clicked = [this](int i) { m_list->setCurrentRow(i); };
    m_sheet->dropped = [this](const QStringList& f) { addFiles(f); };

    auto* buttons = new QWidget(this);
    auto* row = new QHBoxLayout(buttons);
    row->setContentsMargins(0, 0, 0, 0);
    auto* add = new QPushButton("Add Pictures…", buttons);
    auto* less = new QPushButton("Remove", buttons);
    less->setToolTip("Takes the marked picture out of the list");
    for (QPushButton* b : {add, less}) {
        b->setAutoDefault(false);
        row->addWidget(b);
    }
    widget(buttons);
    if (m_layers)
        button("Each Layer Is a Sticker", "Takes the layers of the open picture instead of the whole picture", [this] {
            QApplication::setOverrideCursor(Qt::WaitCursor);
            const std::vector<Picture> list = m_layers();
            QApplication::restoreOverrideCursor();
            if (list.empty()) {
                QMessageBox::information(this, windowTitle(), "The open picture has no layers that could be stickers. The background doesn't count.");
                return;
            }
            m_items.clear();
            for (const Picture& p : list)
                addPicture(p.image, p.name);
        });
    m_list = new QListWidget(this);
    m_list->setFixedHeight(112);
    m_list->setIconSize(QSize(40, 32));
    widget(m_list);
    connect(add, &QPushButton::clicked, this, [this] {
        QSettings s;
        const QStringList files = QFileDialog::getOpenFileNames(this, "Add Pictures", s.value("lastDir").toString(), kPictures.join(";;"));
        if (!files.isEmpty())
            s.setValue("lastDir", QFileInfo(files.first()).absolutePath());
        addFiles(files);
    });
    connect(less, &QPushButton::clicked, this, [this] {
        const int i = m_list->currentRow();
        if (i < 0 || i >= stickerCount())
            return;
        m_items.erase(m_items.begin() + i);
        listChanged(std::min(i, stickerCount() - 1));
    });

    auto* own = new QWidget(this);
    auto* form = new QVBoxLayout(own);
    form->setContentsMargins(0, 0, 0, 0);
    auto line = [&](const QString& label, QWidget* w) {
        auto* l = new QHBoxLayout;
        auto* name = new QLabel(label, own);
        name->setFixedWidth(112);
        l->addWidget(name);
        l->addWidget(w, 1);
        form->addLayout(l);
    };
    m_size = new QDoubleSpinBox(own);
    m_size->setToolTip("The longer side of this sticker, with its border");
    line("Size", m_size);
    m_copies = new QSpinBox(own);
    m_copies->setRange(0, 500);
    m_copies->setSpecialValueText("Fill the sheet");
    m_copies->setToolTip("How many of this sticker. All the way down: as many as fit on the sheet. Several of those share it evenly.");
    line("Copies", m_copies);
    m_plain = new QCheckBox("Leave out the plain background", own);
    m_plain->setToolTip("This picture stands on a background of one color");
    form->addWidget(m_plain);
    widget(own);
    if (m_subject)
        button("Cut Out the Subject", "Finds the main thing in the marked photo and leaves out the rest", [this] { cutOutSubject(); });
    choice("units", "Sizes in", {"Inches", "Millimeters"}, QLocale().measurementSystem() == QLocale::MetricSystem ? 1 : 0);

    heading("Border and Cut Line");
    choice("shape", "Shape", {"Around the picture", "Rounded rectangle", "Rectangle", "Oval", "Circle"});
    fineSlider("border", "Border", 0, 15, 3, " mm", "How far the cut line stays away from the picture");
    color("color", "Border Color", Qt::white);
    m_around = section();
    fineSlider("smooth", "Smoothness", 0, 10, 2, " mm", "Fills narrow gaps, so that the line is easy to cut and the sticker easy to peel off");
    check("onePiece", "Keep it in one piece", true, "Joins loose parts, such as the letters of a word");
    check("holes", "Cut out holes too", false, "For example the middle of a ring");
    end();
    m_corners = section();
    fineSlider("radius", "Corners", 0, 40, 6, " mm", "How round the corners are");
    end();

    heading("Sheet");
    QStringList names;
    for (const Sticker::Machine& m : Sticker::machines())
        names << m.name;
    choice("machine", "Cut With", names);
    names.clear();
    for (const Sticker::Paper& p : Sticker::papers())
        names << p.name;
    choice("paper", "Paper", names);
    m_turn = section();
    choice("lying", "Direction", {"Upright", "Lying"});
    end();
    m_edge = section();
    slider("margin", "Margin", 0, 40, 15, " mm", "Room at the edge of the paper, for the printer and for the marks that your cutting program adds");
    end();
    slider("gap", "Space Between", 1, 20, 3, " mm");
    m_pager = new QWidget(this);
    auto* pager = new QHBoxLayout(m_pager);
    pager->setContentsMargins(0, 0, 0, 0);
    for (const int step : {-1, 1}) {
        auto* b = new QToolButton(m_pager);
        b->setText(step < 0 ? "Previous Sheet" : "Next Sheet");
        pager->addWidget(b);
        connect(b, &QToolButton::clicked, this, [this, step] {
            m_page = std::clamp(m_page + step, 0, std::max(0, sheetCount() - 1));
            lay();
        });
    }
    widget(m_pager);
    m_state = note({});

    heading("Files for the Machine");
    check("png", "Picture, see-through around it (.png)", true, "The stickers without the paper. Cricut finds the cut line by itself.");
    check("svg", "Cut lines (.svg)", false, "Lines with smooth curves");
    check("dxf", "Cut lines (.dxf)", false, "For programs that can't open SVG files, such as the free edition of Silhouette Studio");
    check("pdf", "Sheet to print (.pdf)", false, "At its real size");
    m_save = button("Save the Files…", "Saves the ticked files. The window stays open.", [this] { askAndSave(); });
    m_saved = note({});
    m_saved->hide();
    m_steps = note({});
    m_steps->setTextFormat(Qt::RichText);

    changed = [this](const QString& key) { tick(key); };
    connect(m_list, &QListWidget::currentRowChanged, this, [this] {
        showItem();
        m_sheet->selected = m_list->currentRow();
        m_sheet->update();
    });
    connect(m_size, &QDoubleSpinBox::valueChanged, this, [this](double v) {
        if (!m_loading)
            setSize(m_list->currentRow(), num("units") > 0 ? v : v * in);
    });
    connect(m_copies, &QSpinBox::valueChanged, this, [this](int v) {
        if (!m_loading)
            setCopies(m_list->currentRow(), v);
    });
    connect(m_plain, &QCheckBox::toggled, this, [this](bool on) {
        const int i = m_list->currentRow();
        if (m_loading || i < 0)
            return;
        m_items[size_t(i)].leaveOut = on;
        listChanged(i);
    });
    // Outlines are worked out in another thread, from a copy of the list.
    connect(this, &PreviewDialog::aboutToRender, this, [this] {
        auto out = std::make_shared<std::vector<Made>>();
        render = [items = m_items, old = m_cuts, out](const QJsonObject& v) {
            const Sticker::Look l = lookFrom(v);
            const QString same = QString("%1|%2|%3|%4|%5|%6|%7").arg(l.shape).arg(l.border).arg(l.color.name()).arg(l.smooth).arg(l.radius).arg(l.holes).arg(l.onePiece);
            out->resize(items.size());
            // The curves are fitted by several threads at once, which this one waits for: its place in the pool is free
            // meanwhile. (One sticker after the other: threads that all wait for more threads would never finish.)
            QThreadPool::globalInstance()->releaseThread();
            for (int i = 0; i < int(items.size()); ++i) {
                const Item& it = items[size_t(i)];
                Made& m = (*out)[size_t(i)];
                m.key = QString("%1|%2|").arg(it.art().cacheKey()).arg(it.mm) + same;
                if (const auto o = std::find_if(old.begin(), old.end(), [&](const Made& x) { return x.key == m.key; }); o != old.end()) {
                    m = *o;
                    continue;
                }
                m.cut = Sticker::cut(it.art(), l, it.mm);
                m.scale = std::clamp(700 / it.mm, 1.0, 8.0);
                m.preview = Sticker::draw(it.art(), m.cut, l, m.scale);
            }
            QThreadPool::globalInstance()->reserveThread();
            return QImage();
        };
        rendered = [this, out](const QImage&) {
            if (out->size() != m_items.size())
                return; // the list changed in the meantime: it is worked out again
            m_cuts = *out;
            lay();
        };
    });
    finish("Make the Sheets");
    tick({});
    listChanged(-1);
}

// ------------------------------------------------------------------ the list

void StickerDialog::addFiles(const QStringList& files)
{
    if (files.isEmpty())
        return;
    QStringList bad;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    for (const QString& f : files) {
        const Sheet::Photo p = Sheet::load(f);
        const QImage img = p.load();
        if (img.isNull())
            bad << QFileInfo(f).fileName();
        else
            addPicture(img, QFileInfo(f).completeBaseName());
    }
    QApplication::restoreOverrideCursor();
    if (!bad.isEmpty())
        QMessageBox::information(this, windowTitle(), "These files can't be read:\n\n" + bad.mid(0, 10).join("\n"));
}

void StickerDialog::addPicture(const QImage& img, const QString& name)
{
    Item it;
    it.name = name;
    it.original = ExportFiles::trimmed(smaller(img.convertToFormat(QImage::Format_ARGB32_Premultiplied), kLargest, nullptr));
    if (ExportFiles::visibleRect(it.original).isEmpty())
        return;
    if (const QImage p = Sticker::withoutPlainBackground(it.original); !p.isNull())
        it.plain = ExportFiles::trimmed(p);
    // Like the one before.
    it.mm = m_items.empty() ? (num("units") > 0 ? 75 : 3 * in) : m_items.back().mm;
    it.copies = m_items.empty() ? 0 : m_items.back().copies;
    m_items.push_back(std::move(it));
    listChanged(stickerCount() - 1);
}

void StickerDialog::listChanged(int row)
{
    {
        const QSignalBlocker quiet(m_list);
        m_list->clear();
        for (const Item& it : m_items)
            m_list->addItem(new QListWidgetItem(QIcon(QPixmap::fromImage(it.art().scaled(80, 64, Qt::KeepAspectRatio, Qt::SmoothTransformation))), it.name));
        m_list->setCurrentRow(row);
    }
    m_sheet->selected = row;
    m_page = 0;
    if (m_cuts.size() != m_items.size()) { // (the preview points at these)
        m_sheet->cells.clear();
        m_sheets.clear();
        m_cuts.resize(m_items.size());
        m_sheet->update();
        okButton()->setEnabled(false);
        m_save->setEnabled(false);
    }
    showItem();
    again(0);
}

void StickerDialog::showItem()
{
    const QScopedValueRollback<bool> busy(m_loading, true);
    const int i = m_list->currentRow();
    const bool some = i >= 0 && i < stickerCount(), mm = num("units") > 0;
    m_size->setEnabled(some);
    m_copies->setEnabled(some);
    m_size->setDecimals(mm ? 1 : 2);
    m_size->setSingleStep(mm ? 5 : 0.25);
    m_size->setRange(mm ? 10 : 0.4, mm ? 480 : 19);
    m_size->setSuffix(mm ? " mm" : " in");
    m_plain->setVisible(some && !m_items[size_t(i)].plain.isNull() && m_items[size_t(i)].subject.isNull());
    if (!some)
        return;
    const Item& it = m_items[size_t(i)];
    m_size->setValue(mm ? it.mm : it.mm / in);
    m_copies->setValue(it.copies);
    m_plain->setChecked(it.leaveOut);
}

void StickerDialog::setSize(int i, double mm)
{
    if (i < 0 || i >= stickerCount())
        return;
    m_items[size_t(i)].mm = std::clamp(mm, 10.0, 483.0);
    showItem();
    again();
}

void StickerDialog::setCopies(int i, int copies)
{
    if (i < 0 || i >= stickerCount())
        return;
    m_items[size_t(i)].copies = copies;
    showItem();
    again();
}

void StickerDialog::cutOutSubject()
{
    const int i = m_list->currentRow();
    if (i < 0 || i >= stickerCount())
        return;
    QString why;
    const QImage mask = m_subject(m_items[size_t(i)].original, this, &why);
    if (mask.isNull()) {
        if (!why.isEmpty() && why != "Cancelled.")
            QMessageBox::information(this, windowTitle(), why);
        return;
    }
    QImage img = m_items[size_t(i)].original.copy();
    for (int y = 0; y < img.height(); ++y) {
        QRgb* l = reinterpret_cast<QRgb*>(img.scanLine(y));
        const uchar* m = mask.constScanLine(y);
        for (int x = 0; x < img.width(); ++x) {
            const int a = m[x];
            l[x] = qRgba(qRed(l[x]) * a / 255, qGreen(l[x]) * a / 255, qBlue(l[x]) * a / 255, qAlpha(l[x]) * a / 255);
        }
    }
    if (ExportFiles::visibleRect(img).isEmpty()) {
        QMessageBox::information(this, windowTitle(), "Nothing stands out clearly enough in this picture.");
        return;
    }
    m_items[size_t(i)].subject = ExportFiles::trimmed(img);
    listChanged(i);
}

// ------------------------------------------------------------------ the sheets

Sticker::Look StickerDialog::lookFrom(const QJsonObject& v)
{
    Sticker::Look l;
    l.shape = v.value("shape").toInt();
    l.border = v.value("border").toDouble();
    l.color = QColor(v.value("color").toString());
    l.smooth = v.value("smooth").toDouble();
    l.radius = v.value("radius").toDouble();
    l.holes = v.value("holes").toBool();
    l.onePiece = v.value("onePiece").toBool();
    return l;
}

Sticker::Look StickerDialog::look() const { return lookFrom(values()); }

const Sticker::Machine& StickerDialog::machine() const
{
    const auto& list = Sticker::machines();
    return list[size_t(std::clamp(int(num("machine")), 0, int(list.size()) - 1))];
}

bool StickerDialog::printsLines() const { return int(num("machine")) == Sticker::Machine::ByHand; }

QSizeF StickerDialog::paper() const
{
    const auto& list = Sticker::papers();
    const QSizeF s = list[size_t(std::clamp(int(num("paper")), 0, int(list.size()) - 1))].size;
    return num("lying") > 0 && !machine().isCricut ? s.transposed() : s;
}

QRectF StickerDialog::usable() const
{
    const QSizeF page = paper();
    if (!machine().isCricut) {
        const double m = num("margin");
        return QRectF(QPointF(), page).adjusted(m, m, -m, -m);
    }
    const Sticker::Paper& p = Sticker::papers()[size_t(num("paper"))];
    const QSizeF s = int(num("machine")) == Sticker::Machine::CricutJoy2 ? p.joy2 : p.cricut;
    return s.isEmpty() ? QRectF() : QRectF(QPointF((page.width() - s.width()) / 2, (page.height() - s.height()) / 2), s);
}

QRectF StickerDialog::frame(int sheet) const
{
    if (!machine().isCricut)
        return QRectF(QPointF(), paper());
    // Cricut puts the picture where it wants, so there is nothing around the stickers.
    QRectF r;
    for (const Collage::Placed& p : m_sheets[size_t(sheet)])
        r |= p.rect;
    return r;
}

// Colored borders are printed a little past the line, so that no paper shows when the cut is slightly off. Machines
// that look for the edge themselves need it exactly on the line.
double StickerDialog::bleed() const
{
    return !machine().isCricut && look().color != QColor(Qt::white) && num("border") > 0 ? std::min(1.0, num("gap") / 2) : 0;
}

void StickerDialog::tick(const QString& key)
{
    if (key == "machine") {
        const Sticker::Machine& m = machine();
        set("png", m.png);
        set("svg", m.svg);
        set("dxf", m.dxf);
        set("pdf", m.pdf);
        if (!m.isCricut)
            set("margin", m.margin);
    }
    m_around->setVisible(num("shape") == Sticker::Look::Around);
    m_corners->setVisible(num("shape") == Sticker::Look::Rounded);
    m_turn->setVisible(!machine().isCricut);
    m_edge->setVisible(!machine().isCricut);
    m_save->setEnabled(okButton()->isEnabled() && (on("png") || on("svg") || on("dxf") || on("pdf")));
    m_saved->hide();
    if (key == "units" || key.isEmpty())
        showItem();
}

void StickerDialog::lay()
{
    const QRectF area = usable();
    std::vector<Sticker::Want> wants;
    for (int i = 0; i < stickerCount(); ++i)
        wants.push_back({m_cuts[size_t(i)].cut.size, m_items[size_t(i)].copies});
    m_sheets = area.isEmpty() ? Sticker::Sheets() : Sticker::arrange(area.size(), 0, num("gap"), wants);
    size_t count = 0;
    std::vector<char> seen(m_items.size(), 0);
    for (auto& s : m_sheets)
        for (Collage::Placed& p : s) {
            p.rect.translate(area.topLeft());
            seen[size_t(p.item)] = 1;
            ++count;
        }
    m_page = std::clamp(m_page, 0, std::max(0, sheetCount() - 1));
    m_sheet->page = paper();
    m_sheet->usable = area;
    m_sheet->showUsable = !area.isEmpty();
    m_sheet->cells.clear();
    if (sheetCount() > 0)
        for (const Collage::Placed& p : m_sheets[size_t(m_page)]) {
            const Made& m = m_cuts[size_t(p.item)];
            m_sheet->cells.push_back({p.item, Sticker::placed(p, m.cut.size), &m.preview, m.scale, m.cut.area()});
        }
    m_sheet->update();
    m_pager->setVisible(sheetCount() > 1);

    auto length = [this](double v) { return num("units") > 0 ? QString::number(v, 'f', 1) : QString::number(v / in, 'f', 2); };
    const QString unit = num("units") > 0 ? " mm" : " in";
    auto size = [&](const QSizeF& s) { return length(s.width()) + " x " + length(s.height()) + unit; };
    QString t;
    if (m_items.empty()) {
        t = "Add one or more pictures. Best are drawings and logos with a see-through or plain background.";
    } else if (area.isEmpty()) {
        t = !machine().isCricut ? "The margin leaves no room on this paper."
            : int(num("machine")) == Sticker::Machine::CricutJoy2 ? "Cricut Joy 2 can't print and cut on this paper. Choose Letter or A4."
                                                                  : "Cricut machines can't print and cut on this paper. Choose Letter, A4, Legal, Tabloid or A3.";
    } else {
        t = QString("%1 on %2.").arg(count == 1 ? QString("One sticker") : QString("%1 stickers").arg(count))
                .arg(sheetCount() == 1 ? QString("one sheet") : QString("%1 sheets (this is number %2)").arg(sheetCount()).arg(m_page + 1));
        const auto missing = std::count(seen.begin(), seen.end(), 0);
        if (missing)
            t += missing == 1 ? QString(" One is too large for this paper: make it smaller.") : QString(" %1 are too large for this paper: make them smaller.").arg(missing);
        if (machine().isCricut) {
            t += " The dashed line is the largest area that Cricut can print and cut (" + size(area.size()) + ").";
            if (int(num("machine")) == Sticker::Machine::Cricut && num("paper") >= 2)
                t += " Joy Xtra only takes Letter and A4.";
        }
    }
    m_state->setText(t);
    m_steps->setText(count ? machine().steps.arg(size(frame(m_page).size())) : QString());
    okButton()->setEnabled(count > 0);
    m_save->setEnabled(count > 0 && (on("png") || on("svg") || on("dxf") || on("pdf")));
}

QImage StickerDialog::SheetOut::flat() const
{
    QImage img(size, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    QPainter p(&img);
    for (const Placed& s : stickers)
        p.drawImage(s.at, s.image);
    return img;
}

std::vector<StickerDialog::SheetOut> StickerDialog::sheets() const
{
    const double k = kDpi / in, over = bleed();
    const Sticker::Look l = look();
    std::vector<QImage> upright(m_items.size()), turned(m_items.size());
    std::vector<SheetOut> out;
    for (int s = 0; s < sheetCount(); ++s) {
        const QRectF f = frame(s);
        SheetOut o;
        o.size = QSize(int(std::ceil(f.width() * k - 0.01)), int(std::ceil(f.height() * k - 0.01)));
        for (const Collage::Placed& p : m_sheets[size_t(s)]) {
            const Sticker::Cut& c = m_cuts[size_t(p.item)].cut;
            QImage& up = upright[size_t(p.item)];
            if (up.isNull())
                up = Sticker::draw(m_items[size_t(p.item)].art(), c, l, k, over);
            QImage& side = turned[size_t(p.item)];
            if (p.turned && side.isNull())
                side = up.transformed(QTransform().rotate(90));
            Placed q;
            q.name = m_items[size_t(p.item)].name;
            q.image = p.turned ? side : up;
            q.at = ((p.rect.topLeft() - f.topLeft() - QPointF(over, over)) * k).toPoint();
            o.stickers.push_back(q);
            VectorPath line = c.path;
            line.transform(Sticker::placed(p, c.size) * QTransform::fromTranslate(-f.x(), -f.y()) * QTransform::fromScale(k, k));
            o.lines.push_back(std::move(line));
        }
        out.push_back(std::move(o));
    }
    return out;
}

// ------------------------------------------------------------------ files

QStringList StickerDialog::fileNames(const QString& base) const
{
    QStringList out;
    for (int s = 0; s < sheetCount(); ++s) {
        const QString b = sheetCount() > 1 ? QString("%1-%2").arg(base).arg(s + 1) : base;
        for (const char* e : {"png", "svg", "dxf", "pdf"})
            if (on(e))
                out << b + "." + e;
    }
    return out;
}

QStringList StickerDialog::saveFiles(const QString& base, QString* why) const
{
    QStringList out;
    const std::vector<SheetOut> all = sheets();
    for (const QString& path : fileNames(base)) {
        const int s = int(out.size() / std::max(1, int(on("png")) + on("svg") + on("dxf") + on("pdf")));
        const SheetOut& o = all[size_t(s)];
        const QRectF f = frame(s);
        std::vector<VectorPath> lines;
        for (const Collage::Placed& p : m_sheets[size_t(s)]) {
            const Sticker::Cut& c = m_cuts[size_t(p.item)].cut;
            lines.push_back(c.path);
            lines.back().transform(Sticker::placed(p, c.size));
        }
        bool ok = false;
        if (path.endsWith(".png")) {
            ok = ExportFiles::writeImage(o.flat(), path, 90, kDpi, why);
        } else if (path.endsWith(".svg")) {
            ok = SafeFile::write(path, Sticker::svg(lines, f), why);
        } else if (path.endsWith(".dxf")) {
            ok = SafeFile::write(path, Sticker::dxf(lines, f), why);
        } else {
            ok = SafeFile::replace(path, [&](const QString& file) {
                QPdfWriter pdf(file);
                pdf.setResolution(int(kDpi));
                pdf.setPageSize(QPageSize(f.size(), QPageSize::Millimeter, {}, QPageSize::ExactMatch));
                pdf.setPageMargins(QMarginsF(0, 0, 0, 0));
                pdf.setCreator("PhotoEditorPlus");
                QPainter p;
                if (!p.begin(&pdf)) {
                    *why = "Couldn't create the PDF file.";
                    return false;
                }
                p.drawImage(QRect(QPoint(0, 0), o.size), o.flat());
                if (printsLines()) {
                    p.setBrush(Qt::NoBrush);
                    p.setPen(QPen(QColor(150, 150, 150), 0.15 * kDpi / in));
                    for (const VectorPath& l : o.lines)
                        for (int i = 0; i < int(l.subs.size()); ++i)
                            p.drawPath(l.outline(i));
                }
                return p.end();
            }, why);
        }
        if (!ok)
            return out;
        out << path;
    }
    return out;
}

void StickerDialog::askAndSave()
{
    QSettings s;
    const QString name = m_items.size() == 1 ? ExportFiles::safeName(m_items.front().name) + " stickers" : QString("Stickers");
    QString base = QFileDialog::getSaveFileName(this, "Name for the Files", QDir(s.value("lastDir").toString()).filePath(name), "All Files (*)", nullptr, QFileDialog::DontConfirmOverwrite);
    if (base.isEmpty())
        return;
    for (const char* e : {".png", ".svg", ".dxf", ".pdf"})
        if (base.endsWith(e, Qt::CaseInsensitive)) {
            base.chop(4);
            break;
        }
    s.setValue("lastDir", QFileInfo(base).absolutePath());
    QStringList there;
    for (const QString& f : fileNames(base))
        if (QFileInfo::exists(f))
            there << QFileInfo(f).fileName();
    if (!there.isEmpty() && QMessageBox::question(this, windowTitle(), "These files are there already:\n\n" + there.join("\n") + "\n\nReplace them?") != QMessageBox::Yes)
        return;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    QString why;
    const QStringList done = saveFiles(base, &why);
    QApplication::restoreOverrideCursor();
    if (done.size() < fileNames(base).size()) {
        QMessageBox::warning(this, windowTitle(), "The files could not all be saved.\n\n" + why);
        return;
    }
    keepSettings();
    QStringList names;
    for (const QString& f : done)
        names << QFileInfo(f).fileName();
    m_saved->setText("Saved: " + names.join(", ") + ".");
    m_saved->show();
}
