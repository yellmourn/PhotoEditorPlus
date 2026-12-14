#include "dialogs/GuideLayoutDialog.h"

#include "Document.h"

#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QGridLayout>
#include <QGroupBox>
#include <QLabel>
#include <QSettings>
#include <QSpinBox>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace GuideLayoutDialog {

bool run(Document* doc, QWidget* parent)
{
    if (!doc)
        return false;
    const std::vector<Guide> before = doc->guides();
    QSettings st;
    st.beginGroup("guideLayout");

    QDialog dlg(parent);
    dlg.setWindowTitle("New Guide Layout");
    auto px = [&dlg](double v, double max = 100000) {
        auto* s = new QDoubleSpinBox(&dlg);
        s->setRange(0, max);
        s->setDecimals(1);
        s->setSuffix(" px");
        s->setValue(v);
        return s;
    };
    auto count = [&dlg](int v) {
        auto* s = new QSpinBox(&dlg);
        s->setRange(1, 1000);
        s->setValue(v);
        return s;
    };
    auto* colOn = new QGroupBox("Columns", &dlg);
    colOn->setCheckable(true);
    colOn->setChecked(st.value("colOn", true).toBool());
    auto* colN = count(st.value("colN", 8).toInt());
    auto* colW = px(st.value("colW", 0).toDouble());
    auto* colG = px(st.value("colG", 20).toDouble());
    auto* cg = new QGridLayout(colOn);
    cg->addWidget(new QLabel("Number", &dlg), 0, 0);
    cg->addWidget(colN, 0, 1);
    cg->addWidget(new QLabel("Width", &dlg), 1, 0);
    cg->addWidget(colW, 1, 1);
    cg->addWidget(new QLabel("Gutter", &dlg), 2, 0);
    cg->addWidget(colG, 2, 1);
    colW->setSpecialValueText("Auto");

    auto* rowOn = new QGroupBox("Rows", &dlg);
    rowOn->setCheckable(true);
    rowOn->setChecked(st.value("rowOn", false).toBool());
    auto* rowN = count(st.value("rowN", 4).toInt());
    auto* rowH = px(st.value("rowH", 0).toDouble());
    auto* rowG = px(st.value("rowG", 20).toDouble());
    rowH->setSpecialValueText("Auto");
    auto* rg = new QGridLayout(rowOn);
    rg->addWidget(new QLabel("Number", &dlg), 0, 0);
    rg->addWidget(rowN, 0, 1);
    rg->addWidget(new QLabel("Height", &dlg), 1, 0);
    rg->addWidget(rowH, 1, 1);
    rg->addWidget(new QLabel("Gutter", &dlg), 2, 0);
    rg->addWidget(rowG, 2, 1);

    auto* marOn = new QGroupBox("Margin", &dlg);
    marOn->setCheckable(true);
    marOn->setChecked(st.value("marOn", false).toBool());
    auto* mt = px(st.value("mt", 40).toDouble());
    auto* ml = px(st.value("ml", 40).toDouble());
    auto* mb = px(st.value("mb", 40).toDouble());
    auto* mr = px(st.value("mr", 40).toDouble());
    auto* mg = new QGridLayout(marOn);
    mg->addWidget(new QLabel("Top", &dlg), 0, 0);
    mg->addWidget(mt, 0, 1);
    mg->addWidget(new QLabel("Left", &dlg), 0, 2);
    mg->addWidget(ml, 0, 3);
    mg->addWidget(new QLabel("Bottom", &dlg), 1, 0);
    mg->addWidget(mb, 1, 1);
    mg->addWidget(new QLabel("Right", &dlg), 1, 2);
    mg->addWidget(mr, 1, 3);

    auto* center = new QCheckBox("Center Columns", &dlg);
    center->setChecked(st.value("center", false).toBool());
    auto* clear = new QCheckBox("Clear Existing Guides", &dlg);
    clear->setChecked(st.value("clear", true).toBool());
    auto* preview = new QCheckBox("Preview", &dlg);
    preview->setChecked(true);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    auto* lay = new QVBoxLayout(&dlg);
    lay->addWidget(colOn);
    lay->addWidget(rowOn);
    lay->addWidget(marOn);
    lay->addWidget(center);
    lay->addWidget(clear);
    lay->addWidget(preview);
    lay->addWidget(buttons);

    auto build = [&]() {
        std::vector<Guide> out = clear->isChecked() ? std::vector<Guide>() : before;
        const double W = doc->width(), H = doc->height();
        const bool margins = marOn->isChecked();
        const double L = margins ? ml->value() : 0, R = W - (margins ? mr->value() : 0);
        const double T = margins ? mt->value() : 0, B = H - (margins ? mb->value() : 0);
        auto add = [&out](bool vertical, double pos) {
            for (const Guide& g : out)
                if (g.vertical == vertical && std::fabs(g.pos - pos) < 0.01)
                    return;
            out.push_back({vertical, pos});
        };
        if (margins) {
            add(true, L);
            add(true, R);
            add(false, T);
            add(false, B);
        }
        auto lines = [&](bool vertical, int n, double size, double gutter, double from, double to, bool centered) {
            const double room = to - from;
            if (room <= 0)
                return;
            const double w = size > 0 ? size : std::max(0.0, (room - (n - 1) * gutter) / n);
            const double total = n * w + (n - 1) * gutter;
            const double start = centered ? from + (room - total) / 2 : from;
            for (int i = 0; i < n; ++i) {
                const double a = start + i * (w + gutter);
                add(vertical, a);
                add(vertical, a + w);
            }
        };
        if (colOn->isChecked())
            lines(true, colN->value(), colW->value(), colG->value(), L, R, center->isChecked());
        if (rowOn->isChecked())
            lines(false, rowN->value(), rowH->value(), rowG->value(), T, B, false);
        return out;
    };
    auto update = [&]() { doc->setGuides(preview->isChecked() ? build() : before); };
    for (QGroupBox* g : {colOn, rowOn, marOn})
        QObject::connect(g, &QGroupBox::toggled, &dlg, update);
    for (QDoubleSpinBox* s : {colW, colG, rowH, rowG, mt, ml, mb, mr})
        QObject::connect(s, &QDoubleSpinBox::valueChanged, &dlg, update);
    for (QSpinBox* s : {colN, rowN})
        QObject::connect(s, &QSpinBox::valueChanged, &dlg, update);
    for (QCheckBox* c : {center, clear, preview})
        QObject::connect(c, &QCheckBox::toggled, &dlg, update);
    update();

    if (dlg.exec() != QDialog::Accepted) {
        doc->setGuides(before);
        return false;
    }
    doc->setGuides(build());
    st.setValue("colOn", colOn->isChecked());
    st.setValue("colN", colN->value());
    st.setValue("colW", colW->value());
    st.setValue("colG", colG->value());
    st.setValue("rowOn", rowOn->isChecked());
    st.setValue("rowN", rowN->value());
    st.setValue("rowH", rowH->value());
    st.setValue("rowG", rowG->value());
    st.setValue("marOn", marOn->isChecked());
    st.setValue("mt", mt->value());
    st.setValue("ml", ml->value());
    st.setValue("mb", mb->value());
    st.setValue("mr", mr->value());
    st.setValue("center", center->isChecked());
    st.setValue("clear", clear->isChecked());
    return true;
}

} // namespace GuideLayoutDialog
