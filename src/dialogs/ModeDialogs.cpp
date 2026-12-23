#include "dialogs/ModeDialogs.h"

#include "Channels.h"
#include "dialogs/ColorPickerDialog.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QPainter>
#include <QHBoxLayout>
#include <QDoubleSpinBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QSettings>
#include <QSpinBox>
#include <QToolButton>
#include <QVBoxLayout>

namespace ModeDialogs {

namespace {
QDialogButtonBox* buttons(QDialog* dlg)
{
    auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, dlg);
    QObject::connect(bb, &QDialogButtonBox::accepted, dlg, &QDialog::accept);
    QObject::connect(bb, &QDialogButtonBox::rejected, dlg, &QDialog::reject);
    return bb;
}

QComboBox* opCombo(QWidget* parent, bool newChannel)
{
    auto* c = new QComboBox(parent);
    c->addItems({newChannel ? "New Selection" : "Replace Channel", newChannel ? "Add to Selection" : "Add to Channel",
                 newChannel ? "Subtract from Selection" : "Subtract from Channel",
                 newChannel ? "Intersect with Selection" : "Intersect with Channel"});
    return c;
}
} // namespace

bool indexed(QWidget* parent, IndexedOptions& o)
{
    QDialog dlg(parent);
    dlg.setWindowTitle("Indexed Color");
    auto* form = new QFormLayout(&dlg);
    auto* pal = new QComboBox(&dlg);
    pal->addItems({"Exact", "Web (216 colors)", "Local (Adaptive)"});
    pal->setCurrentIndex(o.palette);
    form->addRow("Palette:", pal);
    auto* colors = new QSpinBox(&dlg);
    colors->setRange(2, 256);
    colors->setValue(o.colors);
    form->addRow("Colors:", colors);
    auto* dither = new QComboBox(&dlg);
    dither->addItems({"None", "Diffusion"});
    dither->setCurrentIndex(o.dither ? 1 : 0);
    form->addRow("Dither:", dither);
    auto sync = [pal, colors] { colors->setEnabled(pal->currentIndex() == 2); };
    QObject::connect(pal, qOverload<int>(&QComboBox::currentIndexChanged), &dlg, sync);
    sync();
    form->addRow(new QLabel("The image is flattened: indexed color images have a single layer.", &dlg));
    form->addRow(buttons(&dlg));
    if (dlg.exec() != QDialog::Accepted)
        return false;
    o.palette = pal->currentIndex();
    o.colors = colors->value();
    o.dither = dither->currentIndex() == 1;
    return true;
}

bool bitmap(QWidget* parent, int& method)
{
    QDialog dlg(parent);
    dlg.setWindowTitle("Bitmap");
    auto* form = new QFormLayout(&dlg);
    auto* m = new QComboBox(&dlg);
    m->addItems({"50% Threshold", "Pattern Dither", "Diffusion Dither"});
    m->setCurrentIndex(method);
    form->addRow("Use:", m);
    form->addRow(buttons(&dlg));
    if (dlg.exec() != QDialog::Accepted)
        return false;
    method = m->currentIndex();
    return true;
}

namespace {
QPixmap curveIcon(const DuotoneInk& ink, int size)
{
    QPixmap pm(size, size);
    pm.fill(QColor(250, 250, 250));
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(QColor(200, 200, 200), 1));
    p.drawLine(0, size - 1, size - 1, 0);
    p.setPen(QPen(Qt::black, 1.4));
    QPolygonF poly;
    for (int i = 0; i <= 32; ++i) {
        const double t = i / 32.0;
        poly << QPointF(t * (size - 1), (1 - Channels::inkAmount(ink, t)) * (size - 1));
    }
    p.drawPolyline(poly);
    return pm;
}

QPixmap ramp(const std::vector<DuotoneInk>& inks, int w, int h)
{
    QImage img(w, h, QImage::Format_RGB32);
    for (int x = 0; x < w; ++x) {
        const QRgb c = Channels::duotoneColor(inks, 255 - x * 255 / std::max(1, w - 1));
        for (int y = 0; y < h; ++y)
            img.setPixel(x, y, c);
    }
    return QPixmap::fromImage(img);
}

bool curveDialog(QWidget* parent, DuotoneInk& ink)
{
    QDialog dlg(parent);
    dlg.setWindowTitle("Duotone Curve");
    auto* lay = new QHBoxLayout(&dlg);
    auto* graph = new QLabel(&dlg);
    graph->setFixedSize(200, 200);
    lay->addWidget(graph);
    auto* grid = new QGridLayout;
    const auto& in = Channels::duotoneInputs();
    std::vector<QDoubleSpinBox*> boxes;
    DuotoneInk work = ink;
    work.curve.resize(in.size(), -1);
    for (size_t i = 0; i < in.size(); ++i) {
        auto* b = new QDoubleSpinBox(&dlg);
        b->setRange(-1, 100);
        b->setDecimals(1);
        b->setSpecialValueText(" ");
        b->setSuffix("%");
        b->setValue(work.curve[i]);
        grid->addWidget(new QLabel(QString("%1:").arg(in[i]), &dlg), int(i % 7), int(i / 7) * 2);
        grid->addWidget(b, int(i % 7), int(i / 7) * 2 + 1);
        boxes.push_back(b);
    }
    auto refresh = [&] {
        for (size_t i = 0; i < boxes.size(); ++i)
            work.curve[i] = boxes[i]->value();
        graph->setPixmap(curveIcon(work, 200));
    };
    for (auto* b : boxes)
        QObject::connect(b, qOverload<double>(&QDoubleSpinBox::valueChanged), &dlg, refresh);
    refresh();
    auto* right = new QVBoxLayout;
    right->addLayout(grid);
    auto* reset = new QPushButton("Straight Line", &dlg);
    QObject::connect(reset, &QPushButton::clicked, &dlg, [&] {
        for (auto* b : boxes)
            b->setValue(-1);
    });
    right->addWidget(reset);
    right->addWidget(new QLabel("Ink percentage for each gray level.\nLeave a box empty to skip that point.", &dlg));
    right->addWidget(buttons(&dlg));
    lay->addLayout(right);
    if (dlg.exec() != QDialog::Accepted)
        return false;
    refresh();
    bool any = false;
    for (double v : work.curve)
        any = any || v >= 0;
    if (!any)
        work.curve.clear();
    ink = work;
    return true;
}
} // namespace

bool duotone(QWidget* parent, std::vector<DuotoneInk>& inks)
{
    QDialog dlg(parent);
    dlg.setWindowTitle("Duotone Options");
    auto* lay = new QVBoxLayout(&dlg);
    auto* form = new QFormLayout;
    auto* type = new QComboBox(&dlg);
    type->addItems({"Monotone", "Duotone", "Tritone", "Quadtone"});
    form->addRow("Type:", type);
    lay->addLayout(form);
    std::vector<DuotoneInk> work = inks;
    // Usual starting inks: black, then warm brown, blue, and a light yellow.
    const DuotoneInk defaults[4] = {{"Black", QColor(0, 0, 0), {}},
                                    {"Warm Brown", QColor(140, 90, 50), {}},
                                    {"Steel Blue", QColor(70, 110, 160), {}},
                                    {"Pale Yellow", QColor(240, 220, 150), {}}};
    if (work.empty())
        work.push_back(defaults[0]);
    const int startCount = int(work.size());
    while (work.size() < 4)
        work.push_back(defaults[work.size()]);
    auto* grid = new QGridLayout;
    QToolButton* curveBtn[4];
    QPushButton* swatch[4];
    QLineEdit* name[4];
    QLabel* label[4];
    auto* rampLabel = new QLabel(&dlg);
    auto update = [&] {
        const int n = type->currentIndex() + 1;
        std::vector<DuotoneInk> used(work.begin(), work.begin() + n);
        for (int i = 0; i < 4; ++i) {
            const bool on = i < n;
            for (QWidget* w : {static_cast<QWidget*>(curveBtn[i]), static_cast<QWidget*>(swatch[i]),
                               static_cast<QWidget*>(name[i]), static_cast<QWidget*>(label[i])})
                w->setEnabled(on);
            curveBtn[i]->setIcon(curveIcon(work[size_t(i)], 22));
            swatch[i]->setStyleSheet(QString("/*color*/background: %1; border: 1px solid #111;").arg(work[size_t(i)].color.name()));
        }
        rampLabel->setPixmap(ramp(used, 320, 18));
    };
    for (int i = 0; i < 4; ++i) {
        label[i] = new QLabel(QString("Ink %1:").arg(i + 1), &dlg);
        curveBtn[i] = new QToolButton(&dlg);
        curveBtn[i]->setIconSize(QSize(22, 22));
        curveBtn[i]->setToolTip("Edit how much of this ink each gray level gets");
        swatch[i] = new QPushButton(&dlg);
        swatch[i]->setFixedSize(40, 24);
        name[i] = new QLineEdit(work[size_t(i)].name, &dlg);
        grid->addWidget(label[i], i, 0);
        grid->addWidget(curveBtn[i], i, 1);
        grid->addWidget(swatch[i], i, 2);
        grid->addWidget(name[i], i, 3);
        QObject::connect(curveBtn[i], &QToolButton::clicked, &dlg, [&, i] {
            if (curveDialog(&dlg, work[size_t(i)]))
                update();
        });
        QObject::connect(swatch[i], &QPushButton::clicked, &dlg, [&, i] {
            const QColor c = ColorPickerDialog::getColor(work[size_t(i)].color, &dlg, "Ink Color");
            if (c.isValid()) {
                work[size_t(i)].color = c;
                update();
            }
        });
        QObject::connect(name[i], &QLineEdit::textChanged, &dlg, [&, i](const QString& t) { work[size_t(i)].name = t; });
    }
    lay->addLayout(grid);
    lay->addWidget(new QLabel("Result from white to black:", &dlg));
    lay->addWidget(rampLabel);
    lay->addWidget(buttons(&dlg));
    type->setCurrentIndex(std::clamp(startCount, 1, 4) - 1);
    QObject::connect(type, &QComboBox::currentIndexChanged, &dlg, update);
    update();
    if (dlg.exec() != QDialog::Accepted)
        return false;
    work.resize(size_t(type->currentIndex() + 1));
    inks = work;
    return true;
}

bool colorTable(QWidget* parent, std::vector<QRgb>& palette)
{
    QDialog dlg(parent);
    dlg.setWindowTitle("Color Table");
    auto* lay = new QVBoxLayout(&dlg);
    auto* grid = new QGridLayout;
    grid->setSpacing(1);
    std::vector<QRgb> pal = palette;
    for (int i = 0; i < int(pal.size()); ++i) {
        auto* b = new QToolButton(&dlg);
        b->setFixedSize(16, 16);
        auto paint = [b, &pal, i] { b->setStyleSheet(QString("/*color*/background: %1; border: none;").arg(QColor(pal[size_t(i)]).name())); };
        paint();
        QObject::connect(b, &QToolButton::clicked, &dlg, [&dlg, &pal, i, paint] {
            const QColor n = ColorPickerDialog::getColor(QColor(pal[size_t(i)]), &dlg, "Color Table");
            if (n.isValid()) {
                pal[size_t(i)] = n.rgb();
                paint();
            }
        });
        grid->addWidget(b, i / 16, i % 16);
    }
    lay->addLayout(grid);
    lay->addWidget(new QLabel("Click a color to change it.", &dlg));
    lay->addWidget(buttons(&dlg));
    if (dlg.exec() != QDialog::Accepted)
        return false;
    palette = pal;
    return true;
}


bool saveSelection(QWidget* parent, const QStringList& alphaNames, SaveSelectionOptions& o)
{
    QDialog dlg(parent);
    dlg.setWindowTitle("Save Selection");
    auto* form = new QFormLayout(&dlg);
    auto* channel = new QComboBox(&dlg);
    channel->addItem("New");
    channel->addItems(alphaNames);
    form->addRow("Channel:", channel);
    auto* name = new QLineEdit(&dlg);
    form->addRow("Name:", name);
    auto* op = opCombo(&dlg, false);
    form->addRow("Operation:", op);
    auto sync = [channel, name, op] {
        name->setEnabled(channel->currentIndex() == 0);
        op->setEnabled(channel->currentIndex() != 0);
    };
    QObject::connect(channel, qOverload<int>(&QComboBox::currentIndexChanged), &dlg, sync);
    sync();
    form->addRow(buttons(&dlg));
    if (dlg.exec() != QDialog::Accepted)
        return false;
    o.channel = channel->currentIndex() - 1;
    o.name = name->text().trimmed();
    o.op = op->currentIndex();
    return true;
}

bool loadSelection(QWidget* parent, const QStringList& sources, bool hasSelection, LoadSelectionOptions& o)
{
    QDialog dlg(parent);
    dlg.setWindowTitle("Load Selection");
    auto* form = new QFormLayout(&dlg);
    auto* channel = new QComboBox(&dlg);
    channel->addItems(sources);
    form->addRow("Channel:", channel);
    auto* invert = new QCheckBox("Invert", &dlg);
    form->addRow("", invert);
    auto* op = opCombo(&dlg, true);
    op->setEnabled(hasSelection);
    form->addRow("Operation:", op);
    form->addRow(buttons(&dlg));
    if (dlg.exec() != QDialog::Accepted)
        return false;
    o.channel = channel->currentIndex();
    o.invert = invert->isChecked();
    o.op = hasSelection ? op->currentIndex() : 0;
    return true;
}

bool hdrDown(QWidget* parent, int bits, double startExposure, double* exposure, double* gamma)
{
    QDialog dlg(parent);
    dlg.setWindowTitle(QString("Convert to %1 Bits/Channel").arg(bits));
    auto* lay = new QVBoxLayout(&dlg);
    auto* info = new QLabel("Colors brighter than white can't be kept at this bit depth. Choose how bright the "
                            "picture should be first; anything still brighter than white becomes white.", &dlg);
    info->setWordWrap(true);
    lay->addWidget(info);
    auto* form = new QFormLayout;
    auto* method = new QComboBox(&dlg);
    method->addItems({"Exposure and Gamma", "Clip (keep as shown at exposure 0)"});
    form->addRow("Method:", method);
    auto* exp = new QDoubleSpinBox(&dlg);
    exp->setRange(-20.0, 20.0);
    exp->setSingleStep(0.1);
    exp->setDecimals(2);
    exp->setValue(startExposure);
    exp->setSuffix(" stops");
    form->addRow("Exposure:", exp);
    auto* gam = new QDoubleSpinBox(&dlg);
    gam->setRange(0.1, 9.99);
    gam->setSingleStep(0.05);
    gam->setDecimals(2);
    gam->setValue(1.0);
    form->addRow("Gamma:", gam);
    lay->addLayout(form);
    QObject::connect(method, &QComboBox::currentIndexChanged, &dlg, [exp, gam](int i) {
        exp->setEnabled(i == 0);
        gam->setEnabled(i == 0);
    });
    auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    QObject::connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    QObject::connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    lay->addWidget(bb);
    if (dlg.exec() != QDialog::Accepted)
        return false;
    *exposure = method->currentIndex() == 0 ? exp->value() : 0.0;
    *gamma = method->currentIndex() == 0 ? gam->value() : 1.0;
    return true;
}

} // namespace ModeDialogs
