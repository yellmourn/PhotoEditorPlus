#include "ModelDialogs.h"

#include "../model/ModelConvert.h"
#include "../model/ModelUnwrap.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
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
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttons->button(QDialogButtonBox::Ok)->setText("Export");
    all->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        QSettings t;
        t.setValue("model/format", format());
        t.setValue("model/normals", m_normals->isChecked());
        t.setValue("model/packed", m_packed->isChecked());
        accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
}

QString ModelTexturesDialog::folder() const { return QDir::fromNativeSeparators(m_folder->text().trimmed()); }
QString ModelTexturesDialog::format() const { return m_format->currentData().toString(); }
int ModelTexturesDialog::shrink() const { return m_size->currentData().toInt(); }
bool ModelTexturesDialog::normals() const { return m_normals->isVisibleTo(this) && m_normals->isChecked(); }
bool ModelTexturesDialog::packed() const { return m_packed->isVisibleTo(this) && m_packed->isChecked(); }
