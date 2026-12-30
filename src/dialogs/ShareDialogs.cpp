#include "dialogs/ShareDialogs.h"

#include "QrCode.h"
#include "Watermark.h"
#include "dialogs/MaskCanvas.h"

#include <QBuffer>
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFontComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSettings>
#include <QRandomGenerator>
#include <QScopedValueRollback>
#include <QSpinBox>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <numeric>

namespace {

// A logo file, small enough to be kept in the settings.
QString pictureText(QWidget* parent, const QString& title)
{
    const QString f = QFileDialog::getOpenFileName(parent, title, {}, "Pictures (*.png *.jpg *.jpeg *.webp *.gif *.bmp *.svg *.psd *.tif *.tiff);;All Files (*)");
    if (f.isEmpty())
        return {};
    QImage img = Sheet::load(f).load();
    if (img.isNull()) {
        QMessageBox::warning(parent, title, "This picture can't be read.");
        return {};
    }
    if (std::max(img.width(), img.height()) > 1200)
        img = img.scaled(1200, 1200, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    QByteArray png;
    QBuffer b(&png);
    b.open(QIODevice::WriteOnly);
    img.save(&b, "PNG");
    return QString::fromLatin1(png.toBase64());
}

const QStringList kPictures{"Pictures (*.jpg *.jpeg *.png *.tif *.tiff *.webp *.heic *.avif *.psd *.bmp *.gif *.dng *.cr2 *.cr3 *.nef *.arw *.raf *.orf *.rw2)", "All Files (*)"};

} // namespace

// ------------------------------------------------------------------ watermark

WatermarkDialog::WatermarkDialog(const QImage& picture, bool canPlace, QWidget* parent) : PreviewDialog("Watermark", {}, parent)
{
    if (picture.isNull()) { // no document: something to look at
        m_small = QImage(1200, 800, QImage::Format_ARGB32_Premultiplied);
        QPainter p(&m_small);
        QLinearGradient g(0, 0, 0, 800);
        g.setColorAt(0, QColor(90, 130, 180));
        g.setColorAt(1, QColor(60, 80, 60));
        p.fillRect(m_small.rect(), g);
    } else {
        m_small = smaller(picture.convertToFormat(QImage::Format_ARGB32_Premultiplied), 1600, nullptr);
    }
    check("auto", "Put it on every exported picture", false, "Quick Export, Export As, Save for Web and the Image Processor. Your own files stay without it.");
    choice("kind", "Watermark", {"Text", "Logo"});
    QWidget* text = section();
    line("text", "Text", QString(QChar(0xA9)) + " Your Name");
    auto* font = new QFontComboBox(this);
    font->setToolTip("Font");
    widget(font);
    check("bold", "Bold", false);
    color("color", "Color", Qt::white);
    end();
    QWidget* logo = section();
    button("Choose the Logo…", "Best a PNG with a see-through background", [this] {
        const QString png = pictureText(this, "Choose the Logo");
        if (!png.isEmpty()) {
            set("picture", png);
            again();
        }
    });
    end();
    heading("How It Looks");
    slider("size", "Size", 2, 100, 30, " %", "How much of the picture's width it takes");
    slider("opacity", "Opacity", 5, 100, 50, " %");
    slider("angle", "Angle", -90, 90, 0, QString(QChar(0xB0)));
    check("shadow", "Soft shadow", true, "Keeps it readable on bright pictures");
    heading("Where");
    choice("place", "Place", {"Top left", "Top", "Top right", "Left", "Middle", "Right", "Bottom left", "Bottom", "Bottom right", "All over the picture"}, 8);
    slider("margin", "Distance to Edge", 0, 30, 3, " %");
    const QJsonObject was = Watermark::settings();
    setAll(was);
    set("picture", was.value("picture"));
    font->setCurrentFont(QFont(was.value("font").toString("Arial")));
    set("font", font->currentFont().family());
    connect(font, &QFontComboBox::currentFontChanged, this, [this](const QFont& f) {
        set("font", f.family());
        again();
    });
    auto pages = [this, text, logo] {
        text->setVisible(num("kind") == 0);
        logo->setVisible(num("kind") == 1);
    };
    changed = [pages](const QString&) { pages(); };
    pages();
    if (canPlace)
        button("Add to This Picture as a Layer", "Puts it into the open picture instead", [this] {
            m_layer = true;
            accept();
        });
    setBefore(m_small);
    render = [img = m_small](const QJsonObject& s) { return Watermark::apply(img, s); };
    finish("Save", false);
}

// ------------------------------------------------------------------ QR codes

QrDialog::QrDialog(const QJsonObject& start, QWidget* parent) : PreviewDialog("QR Code", {}, parent)
{
    choice("kind", "It Holds", {"A link or text", "Wi-Fi access", "A contact", "An email", "A phone number", "A text message"});
    auto page = [this](const std::function<void()>& fill) {
        m_pages.push_back(section());
        fill();
        end();
    };
    page([this] { line("text", "Link or Text", "https://", "https://…"); });
    page([this] {
        line("network", "Network Name", "");
        line("password", "Password", "", "empty = open network");
        check("hidden", "The network is hidden", false);
    });
    page([this] {
        line("name", "Name", "");
        line("company", "Company", "");
        line("phone", "Phone", "");
        line("email", "Email", "");
        line("web", "Website", "");
    });
    page([this] {
        line("mailto", "Email", "");
        line("subject", "Subject", "");
        line("message", "Message", "");
    });
    page([this] { line("number", "Phone", "", "+1 555 0100"); });
    page([this] {
        line("sms", "Phone", "", "+1 555 0100");
        line("smsText", "Message", "");
    });
    m_state = note({});
    heading("How It Looks");
    choice("style", "Shapes", {"Squares", "Dots", "Rounded"});
    color("dark", "Color", Qt::black);
    color("light", "Background", Qt::white);
    check("clear", "See-through background", false);
    slider("border", "Edge", 0, 10, 4, {}, "Empty space around the code. Readers need some of it: 4 is the rule.");
    choice("safety", "Damage Allowed", {"7 %", "15 %", "25 %", "30 %"}, 1, "More makes the code finer, but it can still be read when a part is covered");
    button("Logo in the Middle…", "Covers a part of the code, so it needs a high Damage Allowed", [this] {
        const QString png = pictureText(this, "Choose the Logo");
        if (!png.isEmpty()) {
            set("logo", png);
            set("safety", 3);
            again();
        }
    });
    button("No Logo", {}, [this] {
        set("logo", QString());
        again();
    });
    if (!start.isEmpty()) {
        QJsonObject s = start;
        s["kind"] = start.value("qrKind"); // (the layer's own "kind" says that it is a QR code)
        setAll(s);
        set("logo", start.value("logo"));
    }
    changed = [this](const QString&) { pages(); };
    pages();
    rendered = [this](const QImage&) { showPicture(picture(900)); };
    render = [](const QJsonObject&) { return QImage(); };
    finish("OK", false);
}

void QrDialog::pages()
{
    for (int i = 0; i < int(m_pages.size()); ++i)
        m_pages[size_t(i)]->setVisible(i == int(num("kind")));
    const Qr::Code c = [this] {
        QJsonObject o = values();
        const int k = o.value("kind").toInt();
        if (k == 3)
            o["email"] = o.value("mailto");
        else if (k == 4)
            o["phone"] = o.value("number");
        else if (k == 5) {
            o["phone"] = o.value("sms");
            o["message"] = o.value("smsText");
        }
        return Qr::encode(Qr::content(o), o.value("logo").toString().isEmpty() ? o.value("safety").toInt() : 3);
    }();
    const auto light = [](const QColor& q) { return 0.299 * q.red() + 0.587 * q.green() + 0.114 * q.blue(); };
    const double contrast = light(QColor(text("light"))) - light(QColor(text("dark")));
    m_state->setText(!c.size ? "That is too much text for a QR code."
                     : !on("clear") && contrast < 80 ? "Many phones can't read this: the code must be clearly darker than its background."
                                                     : QString("%1 x %1 squares. Try it with your phone before you print it.").arg(c.size));
}

QImage QrDialog::picture(int px) const
{
    QJsonObject o = values();
    const int k = o.value("kind").toInt();
    if (k == 3)
        o["email"] = o.value("mailto");
    else if (k == 4)
        o["phone"] = o.value("number");
    else if (k == 5) {
        o["phone"] = o.value("sms");
        o["message"] = o.value("smsText");
    }
    return Qr::draw(Qr::encode(Qr::content(o), o.value("logo").toString().isEmpty() ? o.value("safety").toInt() : 3), o, px);
}

// ------------------------------------------------------------------ photos on a page

SheetDialog::SheetDialog(const QString& title, const QString& id, QWidget* parent) : PreviewDialog(title, id, parent)
{
    m_sheet = new SheetCanvas(this);
    m_sheet->photos = &m_photos;
    useCanvas(m_sheet);
    connect(m_sheet, &SheetCanvas::filesDropped, this, &SheetDialog::addPhotos);
}

void SheetDialog::photoButtons()
{
    auto* w = new QWidget(this);
    auto* row = new QHBoxLayout(w);
    row->setContentsMargins(0, 0, 0, 0);
    auto* add = new QPushButton("Add Photos…", w);
    auto* less = new QPushButton("Remove", w);
    less->setToolTip("Takes the marked photo off the page");
    for (QPushButton* b : {add, less}) {
        b->setAutoDefault(false);
        row->addWidget(b);
    }
    widget(w);
    connect(add, &QPushButton::clicked, this, [this] {
        QSettings s;
        const QStringList files = QFileDialog::getOpenFileNames(this, "Add Photos", s.value("lastDir").toString(), kPictures.join(";;"));
        if (!files.isEmpty())
            s.setValue("lastDir", QFileInfo(files.first()).absolutePath());
        addPhotos(files);
    });
    connect(less, &QPushButton::clicked, this, [this] {
        const int c = m_sheet->selected;
        if (c < 0 || c >= int(m_sheet->cells.size()))
            return;
        const int photo = m_sheet->cells[size_t(c)].photo;
        if (photo < 0 || photo >= int(m_photos.size()))
            return;
        m_photos.erase(m_photos.begin() + photo);
        if (photo < int(m_sheet->views.size()))
            m_sheet->views.erase(m_sheet->views.begin() + photo);
        m_sheet->selected = -1;
        removed(photo);
        photosChanged();
    });
}

void SheetDialog::addPhotos(const QStringList& files)
{
    if (files.isEmpty())
        return;
    QStringList bad;
    setCursor(Qt::WaitCursor);
    for (const QString& f : files) {
        Sheet::Photo p = Sheet::load(f);
        if (p.preview.isNull())
            bad << p.name;
        else {
            m_photos.push_back(std::move(p));
            m_sheet->views.push_back({});
        }
    }
    unsetCursor();
    photosChanged();
    if (!bad.isEmpty())
        QMessageBox::information(this, windowTitle(), "These files can't be read:\n\n" + bad.mid(0, 10).join("\n"));
}

void SheetDialog::addPicture(const QImage& img, const QString& name)
{
    Sheet::Photo p;
    p.name = name;
    p.full = img;
    p.preview = smaller(img, 1600, nullptr);
    m_photos.push_back(std::move(p));
    m_sheet->views.push_back({});
    photosChanged();
}

// ------------------------------------------------------------------ collage

namespace {
struct PageSize {
    const char* name;
    int w, h;
};
constexpr PageSize kPages[] = {{"Square, 2048 x 2048", 2048, 2048},   {"Portrait post 4:5", 2160, 2700}, {"Story 9:16", 2160, 3840},
                               {"Wide 16:9", 3840, 2160},             {"Photo 6 x 4 in", 1800, 1200},    {"Photo 4 x 6 in", 1200, 1800},
                               {"Print 10 x 8 in", 3000, 2400},       {"Print 8 x 10 in", 2400, 3000},   {"Letter, upright", 2550, 3300},
                               {"Letter, lying", 3300, 2550},         {"A4, upright", 2480, 3508},       {"A4, lying", 3508, 2480},
                               {"Poster 24 x 18 in", 7200, 5400}};
} // namespace

CollageDialog::CollageDialog(QWidget* parent) : SheetDialog("Collage", "collage", parent)
{
    photoButtons();
    QStringList names;
    for (const PageSize& p : kPages)
        names << p.name;
    choice("page", "Page", names);
    heading("Arrangement");
    m_choices = new QListWidget(this);
    m_choices->setViewMode(QListView::IconMode);
    m_choices->setIconSize(QSize(64, 64));
    m_choices->setResizeMode(QListView::Adjust);
    m_choices->setMovement(QListView::Static);
    m_choices->setSpacing(4);
    m_choices->setFixedHeight(236);
    widget(m_choices);
    button("Shuffle", "Puts the photos in another order", [this] {
        m_seed = QRandomGenerator::global()->bounded(1u, 1u << 30);
        std::shuffle(m_order.begin(), m_order.end(), *QRandomGenerator::global());
        arrange(true);
    });
    heading("Look");
    slider("gap", "Space Between", 0, 100, 12);
    slider("margin", "Edge", 0, 100, 12);
    slider("radius", "Round Corners", 0, 100, 0);
    color("paper", "Background", Qt::white);
    note("Drag a photo to move it inside its frame, turn the wheel to zoom in. Drag it onto another one to swap them.");
    changed = [this](const QString&) { arrange(true); };
    connect(m_choices, &QListWidget::currentRowChanged, this, [this] { arrange(true); });
    connect(m_sheet, &SheetCanvas::swapped, this, [this] {
        for (size_t i = 0; i < m_sheet->cells.size() && i < m_order.size(); ++i)
            m_order[i] = m_sheet->cells[i].photo;
    });
    finish("Make Collage");
    arrange(false);
}

QSize CollageDialog::pixels() const
{
    const PageSize& p = kPages[size_t(std::clamp(int(num("page")), 0, int(std::size(kPages)) - 1))];
    return {p.w, p.h};
}

void CollageDialog::arrange(bool)
{
    const int n = photoCount();
    // Photos keep their places; new ones go to the end.
    m_order.erase(std::remove_if(m_order.begin(), m_order.end(), [n](int i) { return i >= n; }), m_order.end());
    for (int i = 0; i < n; ++i)
        if (std::find(m_order.begin(), m_order.end(), i) == m_order.end())
            m_order.push_back(i);
    std::vector<double> shapes;
    for (int i : m_order) {
        const QSize s = m_photos[size_t(i)].preview.size();
        shapes.push_back(double(s.width()) / std::max(1, s.height()));
    }
    const QSize page = pixels();
    m_layouts = Collage::layouts(n, shapes, double(page.width()) / page.height(), m_seed);
    drawChoices();
    m_sheet->page = page;
    m_sheet->paper = QColor(text("paper"));
    m_sheet->cells.clear();
    const int row = std::clamp(m_choices->currentRow(), 0, std::max(0, int(m_layouts.size()) - 1));
    if (n > 0) {
        const Collage::Layout& l = m_layouts[size_t(row)];
        const double unit = std::min(page.width(), page.height()) / 1000.0;
        const double gap = num("gap") * unit, margin = num("margin") * unit;
        const bool loose = !l.angles.empty();
        const QRectF in(margin, margin, page.width() - 2 * margin, page.height() - 2 * margin);
        for (int i = 0; i < n; ++i) {
            const QRectF& r = l.cells[size_t(i)];
            Sheet::Cell c;
            c.photo = c.view = m_order[size_t(i)];
            if (loose) {
                c.rect = QRectF(r.x() * page.width(), r.y() * page.height(), r.width() * page.width(), r.height() * page.height());
                c.angle = l.angles[size_t(i)];
                c.border = unit * 14;
            } else {
                // Half a gap on every side that touches another photo.
                auto edge = [](double v, bool low) { return low ? v > 1e-6 : v < 1 - 1e-6; };
                c.rect = QRectF(QPointF(in.x() + r.left() * in.width() + (edge(r.left(), true) ? gap / 2 : 0), in.y() + r.top() * in.height() + (edge(r.top(), true) ? gap / 2 : 0)),
                                QPointF(in.x() + r.right() * in.width() - (edge(r.right(), false) ? gap / 2 : 0), in.y() + r.bottom() * in.height() - (edge(r.bottom(), false) ? gap / 2 : 0)));
                c.radius = num("radius") / 200 * std::min(c.rect.width(), c.rect.height());
            }
            m_sheet->cells.push_back(c);
        }
    }
    okButton()->setEnabled(n > 0);
    m_sheet->update();
}

void CollageDialog::drawChoices()
{
    const QSignalBlocker quiet(m_choices);
    const int row = std::max(0, m_choices->currentRow());
    m_choices->clear();
    const QSize page = pixels();
    const QSizeF s = QSizeF(page).scaled(60, 60, Qt::KeepAspectRatio);
    for (const Collage::Layout& l : m_layouts) {
        QPixmap pm(QSize(64, 64) * devicePixelRatioF());
        pm.setDevicePixelRatio(devicePixelRatioF());
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing);
        const QRectF at((64 - s.width()) / 2, (64 - s.height()) / 2, s.width(), s.height());
        p.fillRect(at, QColor(70, 70, 70));
        for (size_t i = 0; i < l.cells.size(); ++i) {
            const QRectF& c = l.cells[i];
            const QRectF r(at.x() + c.x() * s.width(), at.y() + c.y() * s.height(), c.width() * s.width(), c.height() * s.height());
            p.save();
            p.translate(r.center());
            if (!l.angles.empty())
                p.rotate(l.angles[i]);
            p.setPen(QPen(QColor(70, 70, 70), 1));
            p.setBrush(QColor(205, 205, 205));
            p.drawRect(r.translated(-r.center()).adjusted(0.5, 0.5, -0.5, -0.5));
            p.restore();
        }
        p.end();
        auto* it = new QListWidgetItem(QIcon(pm), {}, m_choices);
        it->setToolTip(l.name);
    }
    m_choices->setCurrentRow(std::min(row, m_choices->count() - 1));
}

std::vector<CollageDialog::Piece> CollageDialog::pieces() const
{
    std::vector<Piece> out;
    for (const Sheet::Cell& c : m_sheet->cells) {
        const Sheet::Photo& ph = m_photos[size_t(c.photo)];
        const Sheet::View& v = m_sheet->views[size_t(c.view)];
        const QImage full = ph.load().convertToFormat(QImage::Format_ARGB32_Premultiplied);
        Piece p;
        p.name = QFileInfo(ph.name).completeBaseName();
        if (c.angle != 0) { // a turned print with its white edge: drawn as it is
            const QRectF b = QTransform().rotate(c.angle).mapRect(c.rect.translated(-c.rect.center())).translated(c.rect.center());
            const QRect r = b.toAlignedRect().adjusted(-1, -1, 1, 1);
            p.image = QImage(r.size(), QImage::Format_ARGB32_Premultiplied);
            p.image.fill(Qt::transparent);
            QPainter q(&p.image);
            q.translate(-r.topLeft());
            Sheet::draw(q, c, v, full);
            p.at = r.topLeft();
            out.push_back(std::move(p));
            continue;
        }
        // The whole photo at the right size, its frame as a mask: it can still be moved inside later.
        const QRectF src = Sheet::source(c, v, full.size());
        const double k = c.rect.width() / src.width();
        const QSize size(std::max(1, int(std::lround(full.width() * k))), std::max(1, int(std::lround(full.height() * k))));
        p.image = full.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        p.at = QPointF(std::lround(c.rect.x() - src.x() * k), std::lround(c.rect.y() - src.y() * k));
        const QRect r = c.rect.toAlignedRect();
        p.mask = QImage(r.size(), QImage::Format_Grayscale8);
        p.mask.fill(0);
        QPainter q(&p.mask);
        q.setRenderHint(QPainter::Antialiasing);
        q.setPen(Qt::NoPen);
        q.setBrush(Qt::white);
        q.drawRoundedRect(c.rect.translated(-r.topLeft()), c.radius, c.radius);
        p.maskAt = r.topLeft();
        out.push_back(std::move(p));
    }
    return out;
}

// ------------------------------------------------------------------ print layout

namespace {
struct NamedSize {
    const char* name;
    double w, h;      // millimeters
    double head = 0;  // ID photos: how much of the height the head takes (hair to chin)
};
constexpr double in = 25.4;
constexpr NamedSize kPrints[] = {{"ID photo US, India 2 x 2 in", 2 * in, 2 * in, 0.60},
                                 {"ID photo Europe, UK, Australia 35 x 45 mm", 35, 45, 0.74},
                                 {"ID photo Canada 50 x 70 mm", 50, 70, 0.48},
                                 {"ID photo China 33 x 48 mm", 33, 48, 0.63},
                                 {"ID photo Brazil 30 x 40 mm", 30, 40, 0.72},
                                 {"Mini 1.5 x 2 in", 1.5 * in, 2 * in},
                                 {"Wallet 2.5 x 3.5 in", 2.5 * in, 3.5 * in},
                                 {"3.5 x 5 in", 3.5 * in, 5 * in},
                                 {"4 x 6 in", 4 * in, 6 * in},
                                 {"5 x 7 in", 5 * in, 7 * in},
                                 {"8 x 10 in", 8 * in, 10 * in},
                                 {"10 x 15 cm", 100, 150},
                                 {"13 x 18 cm", 130, 180},
                                 {"Own size", 60, 60}};
constexpr NamedSize kPapers[] = {{"Letter", 8.5 * in, 11 * in}, {"A4", 210, 297}, {"Photo paper 4 x 6 in", 4 * in, 6 * in}, {"Photo paper 5 x 7 in", 5 * in, 7 * in},
                                 {"Photo paper 8 x 10 in", 8 * in, 10 * in}, {"Photo paper 10 x 15 cm", 100, 150}, {"Photo paper 13 x 18 cm", 130, 180},
                                 {"Legal", 8.5 * in, 14 * in}, {"Tabloid 11 x 17 in", 11 * in, 17 * in}, {"A5", 148, 210}, {"A3", 297, 420}, {"13 x 19 in", 13 * in, 19 * in}};

const NamedSize* printSize(const QString& name)
{
    for (const NamedSize& s : kPrints)
        if (name == s.name)
            return &s;
    return nullptr;
}
} // namespace

PrintLayoutDialog::PrintLayoutDialog(const HeadFinder& heads, QWidget* parent) : SheetDialog("Print Layout", "printLayout", parent), m_heads(heads)
{
    photoButtons();
    m_list = new QListWidget(this);
    m_list->setFixedHeight(96);
    widget(m_list);
    auto* box = new QWidget(this);
    auto* form = new QVBoxLayout(box);
    form->setContentsMargins(0, 0, 0, 0);
    m_size = new QComboBox(box);
    m_size->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_size->setMinimumContentsLength(10);
    for (const NamedSize& s : kPrints)
        m_size->addItem(s.name);
    m_size->setToolTip("The size of each print of this photo");
    form->addWidget(m_size);
    auto* row = new QHBoxLayout;
    auto spin = [&](double v) {
        auto* s = new QDoubleSpinBox(box);
        s->setRange(5, 2000);
        s->setDecimals(1);
        s->setValue(v);
        s->setSuffix(" mm");
        row->addWidget(s);
        return s;
    };
    m_w = spin(50.8);
    row->addWidget(new QLabel("x", box));
    m_h = spin(50.8);
    form->addLayout(row);
    auto* row2 = new QHBoxLayout;
    row2->addWidget(new QLabel("Copies", box));
    m_copies = new QSpinBox(box);
    m_copies->setRange(0, 200);
    m_copies->setSpecialValueText("Fill the page");
    m_copies->setToolTip("How often this photo is printed. All the way down: as often as it fits on one sheet.");
    row2->addWidget(m_copies, 1);
    form->addLayout(row2);
    auto* face = new QPushButton("Place the Face", box);
    face->setToolTip("ID photos: makes the head as large as the rules ask for, and puts it in the middle");
    face->setAutoDefault(false);
    form->addWidget(face);
    widget(box);
    heading("Paper");
    QStringList names;
    for (const NamedSize& s : kPapers)
        names << s.name;
    choice("paper", "Paper", names);
    choice("lying", "Direction", {"Upright", "Lying"});
    slider("margin", "Margin", 0, 30, 6, " mm", "Most printers can't print the outer 4 to 6 mm");
    slider("gap", "Space Between", 0, 20, 2, " mm");
    slider("white", "White Edge", 0, 15, 0, " mm", "Inside each print");
    choice("cut", "Cutting Help", {"None", "Thin lines", "Marks at the corners"}, 1);
    choice("quality", "Resolution", {"300 dpi", "600 dpi", "150 dpi"});
    m_pager = new QWidget(this);
    auto* pager = new QHBoxLayout(m_pager);
    pager->setContentsMargins(0, 0, 0, 0);
    for (const int step : {-1, 1}) {
        auto* b = new QToolButton(m_pager);
        b->setText(step < 0 ? "Previous Sheet" : "Next Sheet");
        pager->addWidget(b);
        connect(b, &QToolButton::clicked, this, [this, step] {
            m_page = std::clamp(m_page + step, 0, std::max(0, sheetCount() - 1));
            pack();
        });
    }
    widget(m_pager);
    m_state = note({});
    button("Print…", "Puts the sheets into documents and opens the print window for the first one", [this] {
        m_print = true;
        accept();
    });
    changed = [this](const QString&) { pack(); };
    connect(m_list, &QListWidget::currentRowChanged, this, &PrintLayoutDialog::showItem);
    connect(m_sheet, &SheetCanvas::selectedChanged, this, [this](int c) {
        if (c >= 0)
            m_list->setCurrentRow(m_sheet->cells[size_t(c)].photo);
    });
    connect(m_sheet, &SheetCanvas::swapped, this, [this] { pack(); });
    connect(m_size, &QComboBox::activated, this, [this] { setSize(m_list->currentRow(), m_size->currentText()); });
    auto own = [this] {
        const int i = m_list->currentRow();
        if (m_loading || i < 0)
            return;
        m_items[size_t(i)].mm = QSizeF(m_w->value(), m_h->value());
        m_items[size_t(i)].size = "Own size";
        showItem(i);
        pack();
    };
    connect(m_w, &QDoubleSpinBox::valueChanged, this, own);
    connect(m_h, &QDoubleSpinBox::valueChanged, this, own);
    connect(m_copies, &QSpinBox::valueChanged, this, [this](int v) {
        const int i = m_list->currentRow();
        if (m_loading || i < 0)
            return;
        m_items[size_t(i)].copies = v;
        pack();
    });
    connect(face, &QPushButton::clicked, this, [this] {
        if (m_list->currentRow() >= 0)
            placeHead(m_list->currentRow());
        m_sheet->update();
    });
    m_sheet->extra = [this](QPainter& p) { drawCuts(p, m_page); };
    finish("Make the Sheets");
    pack();
}

QSizeF PrintLayoutDialog::paper() const
{
    const NamedSize& s = kPapers[size_t(std::clamp(int(num("paper")), 0, int(std::size(kPapers)) - 1))];
    return num("lying") > 0 ? QSizeF(s.h, s.w) : QSizeF(s.w, s.h);
}

void PrintLayoutDialog::photosChanged()
{
    while (int(m_items.size()) < photoCount()) {
        Item it;
        // Like the photo before it; the first one gets an everyday size.
        if (!m_items.empty()) {
            it = m_items.back();
            it.centered = false;
            if (it.copies == 0)
                it.copies = m_items.back().copies = 1;
        } else {
            it.size = kPrints[0].name;
        }
        m_items.push_back(it);
        if (const NamedSize* s = printSize(it.size); s && s->head > 0)
            placeHead(int(m_items.size()) - 1);
    }
    {
        const QSignalBlocker quiet(m_list);
        const int row = m_list->currentRow();
        m_list->clear();
        for (const Sheet::Photo& p : m_photos) {
            QPixmap pm = QPixmap::fromImage(p.preview.scaled(48, 32, Qt::KeepAspectRatio, Qt::SmoothTransformation));
            m_list->addItem(new QListWidgetItem(QIcon(pm), p.name));
        }
        m_list->setCurrentRow(row >= 0 && row < photoCount() ? row : photoCount() - 1);
    }
    showItem(m_list->currentRow());
    pack();
}

void PrintLayoutDialog::removed(int photo) { m_items.erase(m_items.begin() + photo); }

void PrintLayoutDialog::showItem(int i)
{
    if (i < 0 || i >= int(m_items.size()))
        return;
    const QScopedValueRollback<bool> busy(m_loading, true);
    const Item& it = m_items[size_t(i)];
    m_size->setCurrentText(it.size);
    m_w->setValue(it.mm.width());
    m_h->setValue(it.mm.height());
    m_copies->setValue(it.copies);
}

void PrintLayoutDialog::setSize(int i, const QString& name)
{
    const NamedSize* s = printSize(name);
    if (!s || i < 0 || i >= int(m_items.size()))
        return;
    Item& it = m_items[size_t(i)];
    it.size = name;
    it.mm = QSizeF(s->w, s->h);
    const QSize photo = m_photos[size_t(i)].preview.size();
    if (s->head <= 0 && (photo.width() > photo.height()) != (it.mm.width() > it.mm.height()))
        it.mm.transpose(); // lying photos get lying prints
    if (s->head > 0 && !it.centered)
        placeHead(i);
    showItem(i);
    pack();
}

void PrintLayoutDialog::placeHead(int i)
{
    const NamedSize* s = printSize(m_items[size_t(i)].size);
    const Sheet::Photo& ph = m_photos[size_t(i)];
    const QRectF head = m_heads ? m_heads(ph.preview) : QRectF();
    if (head.isEmpty())
        return;
    Item& it = m_items[size_t(i)];
    it.centered = true;
    const double W = ph.preview.width(), H = ph.preview.height();
    const double share = s && s->head > 0 ? s->head : 0.6;
    const double frameH = head.height() * H / share;
    // Zoom 1 fills the frame with the whole photo.
    const double whole = std::min(W / it.mm.width(), H / it.mm.height()) * it.mm.height();
    Sheet::View& v = m_sheet->views[size_t(i)];
    v.zoom = std::max(1.0, whole / frameH);
    // Above the head: about 40 % of the room that is left, the rest for the shoulders.
    const double top = head.top() * H - frameH * (1 - share) * 0.38;
    v.at = QPointF(head.center().x(), (top + frameH / 2) / H);
}

void PrintLayoutDialog::pack()
{
    const QSizeF page = paper();
    const double margin = num("margin"), gap = num("gap");
    std::vector<Collage::Print> prints;
    for (int i = 0; i < photoCount(); ++i) {
        const Item& it = m_items[size_t(i)];
        const int n = it.copies > 0 ? it.copies : std::max(1, Collage::fits(page, margin, gap, it.mm));
        for (int k = 0; k < n; ++k)
            prints.push_back({i, it.mm});
    }
    m_pages = Collage::pack(page, margin, gap, prints);
    size_t placed = 0;
    for (const auto& p : m_pages)
        placed += p.size();
    m_page = std::clamp(m_page, 0, std::max(0, sheetCount() - 1));
    m_sheet->page = page;
    m_sheet->cells.clear();
    if (!m_pages.empty())
        for (const Collage::Placed& p : m_pages[size_t(m_page)]) {
            Sheet::Cell c;
            c.rect = p.rect;
            c.turned = p.turned;
            c.photo = c.view = p.item;
            c.border = std::min(num("white"), std::min(p.rect.width(), p.rect.height()) * 0.4);
            m_sheet->cells.push_back(c);
        }
    m_sheet->selected = -1;
    m_pager->setVisible(sheetCount() > 1);
    QString t;
    if (photoCount() == 0)
        t = "Add one or more photos. Each can have its own size and number of copies.";
    else {
        t = QString("%1 prints on %2.").arg(placed).arg(sheetCount() == 1 ? QString("one sheet") : QString("%1 sheets (this is number %2)").arg(sheetCount()).arg(m_page + 1));
        if (placed < prints.size())
            t += QString(" %1 are too large for this paper.").arg(prints.size() - placed);
        t += " Print at 100 %, not \"fit to page\", or the sizes will be off.";
    }
    m_state->setText(t);
    okButton()->setEnabled(placed > 0);
    set("dpi", num("quality") == 1 ? 600 : num("quality") == 2 ? 150 : 300);
    m_sheet->update();
}

void PrintLayoutDialog::drawCuts(QPainter& p, int page) const
{
    const int cut = int(num("cut"));
    if (!cut || page >= sheetCount())
        return;
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(QColor(150, 150, 150), 0.15));
    for (const Collage::Placed& c : m_pages[size_t(page)]) {
        if (cut == 1) {
            p.drawRect(c.rect);
            continue;
        }
        const double a = 0.6, b = 3.2; // short lines just outside each corner
        for (const double x : {c.rect.left(), c.rect.right()})
            for (const double y : {c.rect.top(), c.rect.bottom()}) {
                const double sx = x == c.rect.left() ? -1 : 1, sy = y == c.rect.top() ? -1 : 1;
                p.drawLine(QPointF(x + sx * a, y), QPointF(x + sx * b, y));
                p.drawLine(QPointF(x, y + sy * a), QPointF(x, y + sy * b));
            }
    }
}

std::vector<QImage> PrintLayoutDialog::sheets() const
{
    std::vector<QImage> out;
    std::vector<QImage> full(m_photos.size());
    const double k = num("dpi") / 25.4;
    for (int s = 0; s < sheetCount(); ++s) {
        const QSizeF page = paper();
        QImage img(int(std::lround(page.width() * k)), int(std::lround(page.height() * k)), QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::white);
        QPainter p(&img);
        p.scale(k, k);
        for (const Collage::Placed& c : m_pages[size_t(s)]) {
            QImage& photo = full[size_t(c.item)];
            const Sheet::View& v = m_sheet->views[size_t(c.item)];
            Sheet::Cell cell;
            cell.rect = c.rect;
            cell.turned = c.turned;
            cell.border = std::min(num("white"), std::min(c.rect.width(), c.rect.height()) * 0.4);
            if (photo.isNull()) {
                // Once at the size it is printed, so that every copy is quick and smooth.
                const QImage whole = m_photos[size_t(c.item)].load();
                const QRectF src = Sheet::source(cell, v, whole.size());
                const double shrink = (cell.turned ? Sheet::inner(cell).height() : Sheet::inner(cell).width()) * k / src.width();
                photo = shrink < 0.95 ? whole.scaled(std::max(1, int(whole.width() * shrink)), std::max(1, int(whole.height() * shrink)), Qt::IgnoreAspectRatio, Qt::SmoothTransformation) : whole;
            }
            Sheet::draw(p, cell, v, photo);
        }
        drawCuts(p, s);
        p.end();
        out.push_back(img);
    }
    return out;
}
