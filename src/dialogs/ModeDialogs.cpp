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
    form->addRow(new QLabel("The image is flattened: indexed colour images have a single layer.", &dlg));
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
    right->addWidget(new QLabel("Ink percentage for each grey level.\nLeave a box empty to skip that point.", &dlg));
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
            swatch[i]->setStyleSheet(QString("background: %1; border: 1px solid #111;").arg(work[size_t(i)].color.name()));
        }
        rampLabel->setPixmap(ramp(used, 320, 18));
    };
    for (int i = 0; i < 4; ++i) {
        label[i] = new QLabel(QString("Ink %1:").arg(i + 1), &dlg);
        curveBtn[i] = new QToolButton(&dlg);
        curveBtn[i]->setIconSize(QSize(22, 22));
        curveBtn[i]->setToolTip("Edit how much of this ink each grey level gets");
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
        auto paint = [b, &pal, i] { b->setStyleSheet(QString("background: %1; border: none;").arg(QColor(pal[size_t(i)]).name())); };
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
    lay->addWidget(new QLabel("Click a colour to change it.", &dlg));
    lay->addWidget(buttons(&dlg));
    if (dlg.exec() != QDialog::Accepted)
        return false;
    palette = pal;
    return true;
}

bool colorSettings(QWidget* parent)
{
    QDialog dlg(parent);
    dlg.setWindowTitle("Color Settings");
    auto* lay = new QVBoxLayout(&dlg);
    auto* spaces = new QGroupBox("Working Spaces", &dlg);
    auto* sf = new QFormLayout(spaces);
    auto* rgb = new QComboBox(spaces);
    rgb->addItems(Channels::rgbSpaceNames());
    rgb->setCurrentIndex(Channels::workingRgb());
    sf->addRow("RGB:", rgb);
    auto* cmyk = new QComboBox(spaces);
    cmyk->addItem("Generic Coated Press (built in)");
    sf->addRow("CMYK:", cmyk);
    auto* gray = new QComboBox(spaces);
    gray->addItem("Gray Gamma 2.2");
    sf->addRow("Gray:", gray);
    lay->addWidget(spaces);
    auto* pol = new QGroupBox("Color Management Policies", &dlg);
    auto* pf = new QFormLayout(pol);
    auto* rgbPol = new QComboBox(pol);
    rgbPol->addItems({"Off", "Preserve Embedded Profiles", "Convert to Working RGB"});
    rgbPol->setCurrentIndex(Channels::rgbPolicy());
    pf->addRow("RGB:", rgbPol);
    lay->addWidget(pol);
    auto* note = new QLabel("New documents use the working RGB space. Your screen is treated as sRGB.", &dlg);
    note->setWordWrap(true);
    note->setStyleSheet("color: #9a9a9a;");
    lay->addWidget(note);
    lay->addWidget(buttons(&dlg));
    if (dlg.exec() != QDialog::Accepted)
        return false;
    QSettings st;
    st.setValue("color/workingRgb", rgb->currentIndex());
    st.setValue("color/rgbPolicy", rgbPol->currentIndex());
    return true;
}

bool profile(QWidget* parent, bool convert, const QByteArray& current, QByteArray& chosen, bool* cmyk)
{
    QDialog dlg(parent);
    dlg.setWindowTitle(convert ? "Convert to Profile" : "Assign Profile");
    auto* lay = new QVBoxLayout(&dlg);
    lay->addWidget(new QLabel(QString("Current profile: %1").arg(Channels::profileName(current)), &dlg));
    auto* list = new QComboBox(&dlg);
    const QStringList names = Channels::rgbSpaceNames();
    for (const QString& n : names)
        list->addItem(n);
    if (convert)
        list->addItem("Working CMYK - Generic Coated Press");
    if (!convert) {
        auto* off = new QRadioButton("Don't Color Manage This Document (use sRGB)", &dlg);
        auto* working = new QRadioButton(QString("Working RGB: %1").arg(names[Channels::workingRgb()]), &dlg);
        auto* other = new QRadioButton("Profile:", &dlg);
        other->setChecked(true);
        lay->addWidget(off);
        lay->addWidget(working);
        auto* row = new QHBoxLayout;
        row->addWidget(other);
        row->addWidget(list, 1);
        lay->addLayout(row);
        QObject::connect(off, &QRadioButton::toggled, list, [list](bool on) { if (on) list->setCurrentIndex(0); });
        QObject::connect(working, &QRadioButton::toggled, list, [list](bool on) { if (on) list->setCurrentIndex(Channels::workingRgb()); });
    } else {
        auto* row = new QFormLayout;
        row->addRow("Destination:", list);
        lay->addLayout(row);
    }
    lay->addWidget(buttons(&dlg));
    if (dlg.exec() != QDialog::Accepted)
        return false;
    if (cmyk)
        *cmyk = convert && list->currentIndex() == names.size();
    chosen = Channels::rgbSpaceProfile(std::min(list->currentIndex(), int(names.size()) - 1));
    if (cmyk && *cmyk)
        chosen = current;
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

} // namespace ModeDialogs
