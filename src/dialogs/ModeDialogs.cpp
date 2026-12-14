#include "dialogs/ModeDialogs.h"

#include "Channels.h"
#include "dialogs/ColorPickerDialog.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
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

bool duotone(QWidget* parent, QColor& ink)
{
    QDialog dlg(parent);
    dlg.setWindowTitle("Duotone Options");
    auto* form = new QFormLayout(&dlg);
    auto* type = new QComboBox(&dlg);
    type->addItem("Monotone");
    form->addRow("Type:", type);
    auto* sw = new QPushButton(&dlg);
    sw->setFixedSize(60, 24);
    QColor c = ink;
    auto paint = [sw, &c] { sw->setStyleSheet(QString("background: %1; border: 1px solid #111;").arg(c.name())); };
    paint();
    QObject::connect(sw, &QPushButton::clicked, &dlg, [&dlg, &c, paint] {
        const QColor n = ColorPickerDialog::getColor(c, &dlg, "Ink Color");
        if (n.isValid()) {
            c = n;
            paint();
        }
    });
    form->addRow("Ink 1:", sw);
    form->addRow(buttons(&dlg));
    if (dlg.exec() != QDialog::Accepted)
        return false;
    ink = c;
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
