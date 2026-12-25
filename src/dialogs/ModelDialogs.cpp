#include "ModelDialogs.h"

#include "../TextureSet.h"
#include "ColorPickerDialog.h"

#include "../model/ModelConvert.h"
#include "../model/ModelUnwrap.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFontComboBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QVBoxLayout>

namespace {

// Room for the pictures in memory: the texture as shown, the background and the paint layer.
double megabytes(int materials, int size) { return double(materials) * size * size * 12 / (1024 * 1024); }

int usualSize(const Model3d& m)
{
    int size = QSettings().value("model/size", 2048).toInt();
    while (size > 512 && megabytes(int(m.materials.size()), size) > 1500)
        size /= 2;
    return size;
}

} // namespace

ModelOpenDialog::Choice ModelOpenDialog::defaults(const Model3d& model)
{
    Choice c;
    c.options.size = usualSize(model);
    c.tiles = model.looksLikeTiles();
    return c;
}

void ModelOpenDialog::turnModel(Model3d& model, int turn)
{
    for (int i = 0; i < (turn == 1 ? 1 : turn == 2 ? 3 : 0); ++i)
        model.zUpToYUp();
}

ModelOpenDialog::ModelOpenDialog(const std::shared_ptr<Model3d>& model, const QString& fileName, const QString& program, QWidget* parent)
    : QDialog(parent), m_model(model)
{
    setWindowTitle("Open 3D Model");
    auto* all = new QHBoxLayout(this);
    all->setSpacing(16);
    m_picture = new QLabel(this);
    m_picture->setFixedSize(320, 340);
    all->addWidget(m_picture, 0, Qt::AlignTop);
    auto* side = new QVBoxLayout;
    all->addLayout(side, 1);

    const QLocale l = locale();
    auto count = [&](qsizetype n, const QString& one, const QString& many) { return l.toString(qlonglong(n)) + " " + (n == 1 ? one : many); };
    auto* head = new QLabel("<b>" + fileName.toHtmlEscaped() + "</b><br>" + count(model->triangles.size(), "triangle", "triangles") + ", " +
                            count(model->materials.size(), "material", "materials"), this);
    side->addWidget(head);
    auto* form = new QFormLayout;
    side->addLayout(form);
    m_size = new QComboBox(this);
    for (int s : {512, 1024, 2048, 4096, 8192})
        m_size->addItem(QString("%1 × %1 pixels").arg(s), s);
    m_size->setCurrentIndex(std::max(0, m_size->findData(usualSize(*model))));
    form->addRow("New textures:", m_size);
    int came = 0;
    for (const Model3d::Material& m : model->materials)
        came += m.maps[Model3d::Color].found || !m.maps[Model3d::Color].data.isEmpty();
    m_own = new QCheckBox("Keep the size of textures that came with the model", this);
    m_own->setChecked(true);
    m_own->setVisible(came > 0);
    form->addRow(QString(), m_own);

    const QSet<int> needed = ModelUnwrap::needed(*model);
    m_layout = new QComboBox(this);
    m_layout->addItem("Keep the model's own", Keep);
    if (!needed.isEmpty())
        m_layout->addItem(needed.size() == model->materials.size() ? "Make a new one" : "New for materials without one", Missing);
    if (needed.size() < model->materials.size())
        m_layout->addItem("Make a new one for everything", All);
    m_layout->setCurrentIndex(needed.isEmpty() ? 0 : m_layout->findData(Missing));
    m_layout->setToolTip("The layout says which place of the texture belongs to which place on the model (\"UVs\").\n"
                         "With a new layout the painted model has to be exported: the original file doesn't know it.");
    form->addRow("Texture layout:", m_layout);
    if (!needed.isEmpty()) {
        auto* n = new QLabel(needed.size() == model->materials.size() ? "This model has no texture layout yet, so one is made for it."
                                                                      : "Some materials have no texture layout yet, so one is made for them.", this);
        n->setWordWrap(true);
        form->addRow(QString(), n);
    } else {
        int doubled = 0;
        for (int m = 0; m < model->materials.size(); ++m)
            doubled += ModelUnwrap::shared(*model, m) > 0.05f;
        if (doubled) {
            auto* n = new QLabel("Several places on this model share the same spot of the texture (often the left and right side). "
                                 "Paint there shows up in all of them, unless you make a new layout.", this);
            n->setWordWrap(true);
            form->addRow(QString(), n);
        }
    }
    if (model->looksLikeTiles()) {
        m_tiles = new QCheckBox("One texture for each UDIM tile", this);
        m_tiles->setChecked(true);
        form->addRow(QString(), m_tiles);
    }
    m_up = new QComboBox(this);
    m_up->addItems({"As shown", "Turn it upright (Z points up)", "Turn it the other way"});
    form->addRow("Which way is up:", m_up);
    m_memory = new QLabel(this);
    form->addRow(QString(), m_memory);

    if (!model->needsProgram.isEmpty()) {
        const QString name = ModelConvert::programName(model->needsProgram);
        auto* n = new QLabel(this);
        n->setWordWrap(true);
        n->setText("Some parts of this file are only worked out by " + name + " itself: " + model->needsWhy.join(", ") + ". " +
                   (program.isEmpty() ? "They are shown without that. To get them exactly right, export the model from " + name + " as FBX or OBJ and open that."
                                      : name + " is on this computer and can do it (it runs for a moment without a window)."));
        side->addWidget(n);
        if (!program.isEmpty()) {
            auto* b = new QPushButton("Read It with " + name, this);
            b->setAutoDefault(false);
            side->addWidget(b, 0, Qt::AlignLeft);
            connect(b, &QPushButton::clicked, this, [this] {
                m_wantsProgram = true;
                accept();
            });
        }
    }
    if (!model->notes.isEmpty()) {
        QStringList notes = model->notes.mid(0, 5);
        if (model->notes.size() > 5)
            notes << "…";
        auto* n = new QLabel("• " + notes.join("\n• "), this);
        n->setTextFormat(Qt::PlainText);
        n->setWordWrap(true);
        side->addWidget(n);
    }
    side->addStretch(1);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Open | QDialogButtonBox::Cancel, this);
    buttons->button(QDialogButtonBox::Open)->setDefault(true);
    side->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        QSettings().setValue("model/size", m_size->currentData().toInt());
        accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_up, &QComboBox::currentIndexChanged, this, &ModelOpenDialog::updatePicture);
    connect(m_size, &QComboBox::currentIndexChanged, this, &ModelOpenDialog::updateMemory);
    setMinimumWidth(780);
    updatePicture();
    updateMemory();
}

ModelOpenDialog::Choice ModelOpenDialog::choice() const
{
    Choice c;
    c.options.size = m_size->currentData().toInt();
    c.options.ownSize = m_own->isChecked();
    c.layout = m_layout->currentData().toInt();
    c.tiles = m_tiles && m_tiles->isChecked();
    c.turn = m_up->currentIndex();
    return c;
}

void ModelOpenDialog::updateMemory()
{
    const int n = int(m_model->materials.size());
    const double mb = megabytes(n, m_size->currentData().toInt());
    m_memory->setText(mb < 700 ? QString() : QString("%1 textures of this size need about %2 GB of memory.").arg(n).arg(mb / 1024, 0, 'f', 1));
    m_memory->setVisible(mb >= 700);
}

void ModelOpenDialog::updatePicture()
{
    auto turned = std::make_shared<Model3d>(*m_model);
    turnModel(*turned, m_up->currentIndex());
    m_render.setModel(turned);
    ModelCamera camera;
    camera.frame(*turned);
    const double dpr = devicePixelRatioF();
    const QSize size = m_picture->size() * dpr * 2;
    m_render.trace(ModelProjection(camera, size));
    QImage img(size, QImage::Format_RGB32);
    m_render.shade(img, QVector<ModelRender::Surface>(turned->materials.size()), ModelRender::Look(), img.rect());
    QPixmap p = QPixmap::fromImage(img.scaled(size / 2, Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
    p.setDevicePixelRatio(dpr);
    m_picture->setPixmap(p);
}

// ------------------------------------------------------------------ textures

ModelTexturesDialog::ModelTexturesDialog(const QString& folder, int pictures, bool bump, bool packable, QWidget* parent) : QDialog(parent)
{
    setWindowTitle("Export Textures");
    const QSettings s;
    auto* all = new QVBoxLayout(this);
    all->addWidget(new QLabel(pictures == 1 ? QString("One painted texture") : QString("%1 painted textures, one file for each").arg(pictures), this));
    auto* form = new QFormLayout;
    all->addLayout(form);
    auto* row = new QHBoxLayout;
    m_folder = new QLineEdit(QDir::toNativeSeparators(folder), this);
    m_folder->setMinimumWidth(320);
    auto* browse = new QPushButton("Browse…", this);
    browse->setAutoDefault(false);
    row->addWidget(m_folder);
    row->addWidget(browse);
    form->addRow("Folder:", row);
    m_program = new QComboBox(this);
    m_program->setObjectName("ModelTexturesFor");
    m_program->addItem("Any program: one file for each texture", QString("separate"));
    for (const TextureSet::Program& p : TextureSet::programs())
        if (QByteArray(p.id) != "files")
            m_program->addItem(p.name, QString(p.id));
    m_program->setCurrentIndex(std::max(0, m_program->findData(s.value("model/program", "separate"))));
    form->addRow("For:", m_program);
    m_note = new QLabel(this);
    m_note->setWordWrap(true);
    m_note->setEnabled(false);
    form->addRow(QString(), m_note);
    connect(browse, &QPushButton::clicked, this, [this] {
        const QString f = QFileDialog::getExistingDirectory(this, "Export Textures", m_folder->text());
        if (!f.isEmpty())
            m_folder->setText(QDir::toNativeSeparators(f));
    });
    m_format = new QComboBox(this);
    m_format->addItem("PNG", "png");
    m_format->addItem("JPEG", "jpg");
    m_format->addItem("Targa", "tga");
    m_format->addItem("TIFF", "tif");
    m_format->setCurrentIndex(std::max(0, m_format->findData(s.value("model/format", "png"))));
    form->addRow("Format:", m_format);
    m_size = new QComboBox(this);
    m_size->addItem("As painted", 1);
    m_size->addItem("Half", 2);
    m_size->addItem("Quarter", 4);
    form->addRow("Size:", m_size);
    m_normals = new QCheckBox("Also a normal map made from the bump map", this);
    m_normals->setChecked(s.value("model/normals", true).toBool());
    m_normals->setVisible(bump);
    form->addRow(QString(), m_normals);
    m_packed = new QCheckBox("Also roughness and metal in one picture, as games use it", this);
    m_packed->setToolTip("Roughness in green, metal in blue (red stays white)");
    m_packed->setChecked(s.value("model/packed", false).toBool());
    m_packed->setVisible(packable);
    form->addRow(QString(), m_packed);
    m_shade = new QCheckBox("Ambient occlusion: the soft shade in corners of the model", this);
    m_shade->setChecked(s.value("model/shade", true).toBool());
    form->addRow(QString(), m_shade);
    auto change = [this, bump, packable] {
        const QString id = program();
        m_normals->setVisible(id.isEmpty() && bump);
        m_packed->setVisible(id.isEmpty() && packable);
        m_shade->setVisible(!id.isEmpty());
        m_note->setVisible(!id.isEmpty());
        for (const TextureSet::Program& p : TextureSet::programs())
            if (id == p.id)
                m_note->setText(p.note);
        if (!id.isEmpty())
            m_note->setMinimumHeight(m_note->heightForWidth(m_folder->minimumWidth()));
        adjustSize();
    };
    connect(m_program, &QComboBox::currentIndexChanged, this, change);
    change();
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttons->button(QDialogButtonBox::Ok)->setText("Export");
    all->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        QSettings t;
        t.setValue("model/format", format());
        t.setValue("model/normals", m_normals->isChecked());
        t.setValue("model/packed", m_packed->isChecked());
        t.setValue("model/shade", m_shade->isChecked());
        t.setValue("model/program", m_program->currentData());
        accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
}

QString ModelTexturesDialog::folder() const { return QDir::fromNativeSeparators(m_folder->text().trimmed()); }
QString ModelTexturesDialog::format() const { return m_format->currentData().toString(); }
int ModelTexturesDialog::shrink() const { return m_size->currentData().toInt(); }
bool ModelTexturesDialog::normals() const { return m_normals->isVisibleTo(this) && m_normals->isChecked(); }
bool ModelTexturesDialog::packed() const { return m_packed->isVisibleTo(this) && m_packed->isChecked(); }

QString ModelTexturesDialog::program() const
{
    const QString id = m_program->currentData().toString();
    return id == "separate" ? QString() : id;
}
bool ModelTexturesDialog::shade() const { return m_shade->isChecked(); }

// ------------------------------------------------------------------ another layout, detail

namespace {

QLabel* explain(const QString& text, QWidget* parent)
{
    auto* l = new QLabel(text, parent);
    l->setWordWrap(true);
    l->setFixedWidth(400);
    l->setMinimumHeight(l->heightForWidth(400));
    return l;
}

QComboBox* materialsBox(const Model3d& model, int current, QWidget* parent)
{
    auto* box = new QComboBox(parent);
    box->addItem(QString("All materials (%1)").arg(model.materials.size()), "all");
    if (current >= 0)
        box->addItem(QString("Only \"%1\"").arg(model.materials[current].name), "one");
    return box;
}

QSet<int> chosen(const QComboBox* box, int count, int current, const QSet<int>& needed = {})
{
    const QString what = box->currentData().toString();
    if (what == "one")
        return {current};
    if (what == "needed")
        return needed;
    QSet<int> all;
    for (int i = 0; i < count; ++i)
        all << i;
    return all;
}

} // namespace

ModelLayoutDialog::ModelLayoutDialog(const Model3d& model, int current, QWidget* parent)
    : QDialog(parent), m_needed(ModelUnwrap::needed(model)), m_count(int(model.materials.size())), m_current(current)
{
    setWindowTitle("New Texture Layout");
    auto* all = new QVBoxLayout(this);
    all->addWidget(explain("Every place on the model gets a spot of its own in the texture. Your paint is carried over, and the result opens in a tab of its own: this one stays as it is.", this));
    auto* form = new QFormLayout;
    m_which = materialsBox(model, current, this);
    if (!m_needed.isEmpty() && m_needed.size() < m_count) {
        m_which->insertItem(0, QString("Materials where places share their paint (%1)").arg(m_needed.size()), "needed");
        m_which->setCurrentIndex(0);
    }
    form->addRow("For:", m_which);
    all->addLayout(form);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttons->button(QDialogButtonBox::Ok)->setText("Make Layout");
    all->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
}

QSet<int> ModelLayoutDialog::materials() const { return chosen(m_which, m_count, m_current, m_needed); }

ModelDetailDialog::ModelDetailDialog(const Model3d& simple, const Model3d& fine, float apart, int current, QWidget* parent)
    : QDialog(parent), m_count(int(simple.materials.size())), m_current(current)
{
    setWindowTitle("Detail from a Finer Model");
    auto* all = new QVBoxLayout(this);
    QString text = QString("\"%1\" has %L2 triangles, your model %L3. What it shows more is drawn into a normal map, so your model looks as fine under any light.")
                       .arg(fine.name).arg(fine.triangles.size()).arg(simple.triangles.size());
    if (apart > 0.05f)
        text += "\n\nThe two models don't lie on each other well. Parts that are too far apart stay smooth.";
    all->addWidget(explain(text, this));
    auto* form = new QFormLayout;
    m_reach = new QDoubleSpinBox(this);
    m_reach->setRange(0.1, 30);
    m_reach->setSingleStep(0.5);
    m_reach->setDecimals(1);
    m_reach->setSuffix(" % of the model's size");
    m_reach->setValue(std::clamp(double(apart) * 300, 2.0, 10.0));
    m_reach->setToolTip("How far from the surface to look for detail. More when deep shapes are missing, less when parts next to each other get mixed up.");
    form->addRow("Distance:", m_reach);
    m_which = materialsBox(simple, current, this);
    form->addRow("For:", m_which);
    m_color = new QCheckBox("Also its colors, as a layer of its own", this);
    form->addRow(QString(), m_color);
    m_smooth = new QCheckBox("Smooth edges (takes four times as long)", this);
    m_smooth->setChecked(true);
    form->addRow(QString(), m_smooth);
    all->addLayout(form);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    all->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
}

float ModelDetailDialog::reach() const { return float(m_reach->value() / 100); }
bool ModelDetailDialog::color() const { return m_color->isChecked(); }
bool ModelDetailDialog::smooth() const { return m_smooth->isChecked(); }
QSet<int> ModelDetailDialog::materials() const { return chosen(m_which, m_count, m_current); }

// ------------------------------------------------------------------ text

ModelTextDialog::ModelTextDialog(const QColor& color, QWidget* parent) : QDialog(parent), m_color(color)
{
    setWindowTitle("Text on Model");
    auto* all = new QVBoxLayout(this);
    m_text = new QPlainTextEdit(this);
    m_text->setPlaceholderText("Type the text here");
    m_text->setTabChangesFocus(true);
    m_text->setMinimumSize(360, 70);
    m_text->setMaximumHeight(100);
    all->addWidget(m_text);
    auto* row = new QHBoxLayout;
    m_font = new QFontComboBox(this);
    m_font->setFontFilters(QFontComboBox::ScalableFonts);
    m_font->setMinimumWidth(180);
    const QString family = QSettings().value("model/textFont").toString();
    if (!family.isEmpty())
        m_font->setCurrentFont(QFont(family));
    m_bold = new QCheckBox("Bold", this);
    m_bold->setChecked(QSettings().value("model/textBold", true).toBool());
    m_italic = new QCheckBox("Italic", this);
    m_ink = new QPushButton("Color", this);
    row->addWidget(m_font, 1);
    row->addWidget(m_bold);
    row->addWidget(m_italic);
    row->addWidget(m_ink);
    all->addLayout(row);
    m_preview = new QLabel(this);
    m_preview->setFixedHeight(110);
    m_preview->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    m_preview->setAlignment(Qt::AlignCenter);
    all->addWidget(m_preview);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttons->button(QDialogButtonBox::Ok)->setText("Next");
    buttons->button(QDialogButtonBox::Ok)->setToolTip("Then you choose the place on the model");
    all->addWidget(buttons);
    connect(m_text, &QPlainTextEdit::textChanged, this, &ModelTextDialog::update);
    connect(m_font, &QFontComboBox::currentFontChanged, this, &ModelTextDialog::update);
    connect(m_bold, &QCheckBox::toggled, this, &ModelTextDialog::update);
    connect(m_italic, &QCheckBox::toggled, this, &ModelTextDialog::update);
    connect(m_ink, &QPushButton::clicked, this, [this] {
        const QColor c = ColorPickerDialog::getColor(m_color, this, "Color of the Text");
        if (c.isValid())
            m_color = c;
        update();
    });
    connect(this, &QDialog::finished, this, [this](int result) {
        if (result == Accepted) {
            QSettings().setValue("model/textFont", m_font->currentFont().family());
            QSettings().setValue("model/textBold", m_bold->isChecked());
        }
    });
    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        if (!text().trimmed().isEmpty())
            accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    update();
    m_text->setFocus();
}

QString ModelTextDialog::text() const { return m_text->toPlainText(); }

QImage ModelTextDialog::draw(const QString& text, QFont font, const QColor& color, int pixels)
{
    font.setPixelSize(pixels);
    font.setHintingPreference(QFont::PreferNoHinting);
    const QFontMetricsF metrics(font);
    QStringList lines = text.split('\n');
    while (!lines.isEmpty() && lines.last().trimmed().isEmpty())
        lines.removeLast();
    QPainterPath path;
    path.setFillRule(Qt::WindingFill);
    double y = 0;
    for (const QString& line : std::as_const(lines)) {
        path.addText(-metrics.horizontalAdvance(line) / 2, y, font, line);
        y += metrics.lineSpacing();
    }
    const QRectF box = path.boundingRect();
    if (box.isEmpty())
        return {};
    // (very long text gets smaller letters instead of a giant picture)
    const double k = std::min(1.0, 4000.0 / std::max(box.width(), box.height()));
    QImage out((box.size() * k).toSize() + QSize(12, 12), QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    QPainter p(&out);
    p.setRenderHint(QPainter::Antialiasing);
    p.translate(6, 6);
    p.scale(k, k);
    p.translate(-box.topLeft());
    p.fillPath(path, color);
    return out;
}

QImage ModelTextDialog::picture() const
{
    QFont f = m_font->currentFont();
    f.setBold(m_bold->isChecked());
    f.setItalic(m_italic->isChecked());
    return draw(text(), f, m_color);
}

void ModelTextDialog::resizeEvent(QResizeEvent* e)
{
    QDialog::resizeEvent(e);
    update();
}

void ModelTextDialog::update()
{
    QPixmap ink(16, 16);
    ink.fill(m_color);
    m_ink->setIcon(ink);
    const QImage img = picture();
    // On grey that both light and dark letters stand out from
    QImage sheet((QSizeF(std::max(80, m_preview->width()), m_preview->height()) * devicePixelRatioF()).toSize(), QImage::Format_RGB32);
    sheet.fill(qGray(m_color.rgb()) > 128 ? QColor(60, 60, 60) : QColor(190, 190, 190));
    if (!img.isNull()) {
        const QImage small = img.scaled(sheet.size() - QSize(16, 16), Qt::KeepAspectRatio, Qt::SmoothTransformation);
        QPainter p(&sheet);
        p.drawImage((sheet.width() - small.width()) / 2, (sheet.height() - small.height()) / 2, small);
    }
    sheet.setDevicePixelRatio(devicePixelRatioF());
    m_preview->setPixmap(QPixmap::fromImage(sheet));
}
