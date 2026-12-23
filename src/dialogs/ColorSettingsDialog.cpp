#include "dialogs/ColorSettingsDialog.h"

#include "ColorProfiles.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QEvent>
#include <QFileInfo>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QRadioButton>
#include <QUrl>
#include <QVBoxLayout>

#include <iterator>

namespace ColorDialogs {

namespace CP = ColorProfiles;

namespace {

// Fills a combo with every profile of a colour space (data = key) and selects `key`.
void fillProfiles(QComboBox* box, CP::Space space, const QString& key)
{
    box->clear();
    int group = -1; // the usual profiles, our other built-ins, Photoshop's others, everything else
    for (const CP::Entry& e : CP::list(space)) {
        if (group >= 0 && e.rank / 1000 != group)
            box->insertSeparator(box->count());
        group = e.rank / 1000;
        box->addItem(e.name, e.key);
        box->setItemData(box->count() - 1, e.builtin ? QString("Built in")
                         : e.key.startsWith("profile:") ? QString("Installed by Photoshop") : e.key, Qt::ToolTipRole);
    }
    int i = box->findData(key);
    if (i < 0 && !key.isEmpty()) {
        // A profile that is no longer in the folders: keep showing it.
        box->addItem((key.startsWith("profile:") ? key.mid(8) : QFileInfo(key).completeBaseName()) + " (missing)", key);
        i = box->count() - 1;
    }
    box->setCurrentIndex(std::max(0, i));
}

QDialogButtonBox* okCancel(QDialog* dlg)
{
    auto* b = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, dlg);
    QObject::connect(b, &QDialogButtonBox::accepted, dlg, &QDialog::accept);
    QObject::connect(b, &QDialogButtonBox::rejected, dlg, &QDialog::reject);
    return b;
}

QLabel* note(const QString& text, QWidget* parent)
{
    auto* l = new QLabel(text, parent);
    l->setWordWrap(true);
    l->setStyleSheet("color: #9a9a9a;");
    return l;
}

// Ready-made settings, with the same working spaces as Photoshop's own for each region. A press that isn't on
// this PC (Photoshop brings the originals) is replaced by the built-in one made from public measurements.
struct Preset {
    const char* name;
    const char* rgb; // empty = the monitor's
    const char* cmyk; // empty = leave as it is
    const char* cmykElse;
    const char* gray;
    const char* spot;
    int rgbPolicy;
    int intent;
    int ask; // bits: 1 mismatch when opening, 2 when pasting, 4 missing profile
};
const char kSwop[] = "profile:U.S. Web Coated (SWOP) v2";
const char kFogra39[] = "profile:Coated FOGRA39 (ISO 12647-2:2004)";
const char kJapan[] = "profile:Japan Color 2001 Coated";
const Preset kPresets[] = {
    {"North America General Purpose", "builtin:srgb", kSwop, "builtin:swop5", "builtin:dotgain20", "builtin:dotgain20", 1, CP::RelativeColorimetric, 0},
    {"North America Prepress", "builtin:adobergb", kSwop, "builtin:swop5", "builtin:dotgain20", "builtin:dotgain20", 1, CP::RelativeColorimetric, 7},
    {"North America Web/Internet", "builtin:srgb", kSwop, "builtin:swop5", "builtin:gray22", "builtin:dotgain20", 2, CP::RelativeColorimetric, 3},
    {"North America Newspaper", "builtin:adobergb", "profile:US Newsprint (SNAP 2007)", "builtin:snap", "builtin:dotgain25", "builtin:dotgain25", 1, CP::RelativeColorimetric, 7},
    {"Europe General Purpose", "builtin:srgb", kFogra39, "builtin:fogra39", "builtin:dotgain15", "builtin:dotgain15", 1, CP::RelativeColorimetric, 0},
    {"Europe Prepress", "builtin:adobergb", kFogra39, "builtin:fogra39", "builtin:dotgain15", "builtin:dotgain15", 1, CP::RelativeColorimetric, 7},
    {"Europe Web/Internet", "builtin:srgb", kFogra39, "builtin:fogra39", "builtin:gray22", "builtin:dotgain15", 2, CP::RelativeColorimetric, 3},
    {"Japan General Purpose", "builtin:srgb", kJapan, "", "builtin:dotgain15", "builtin:dotgain15", 1, CP::RelativeColorimetric, 0},
    {"Japan Prepress", "builtin:adobergb", kJapan, "", "builtin:dotgain15", "builtin:dotgain15", 1, CP::RelativeColorimetric, 7},
    {"Japan Web/Internet", "builtin:srgb", kJapan, "", "builtin:gray22", "builtin:dotgain15", 2, CP::RelativeColorimetric, 3},
    {"Photography (ProPhoto RGB)", "builtin:prophoto", "", "", "builtin:gray22", "builtin:dotgain20", 1, CP::Perceptual, 0},
    {"Monitor Color", "", "", "", "builtin:gray22", "builtin:dotgain20", 1, CP::RelativeColorimetric, 0},
};

bool listed(CP::Space space, const QString& key)
{
    for (const CP::Entry& e : CP::list(space))
        if (e.key == key)
            return true;
    return false;
}

} // namespace

bool colorSettings(QWidget* parent)
{
    CP::Settings s = CP::settings();
    QDialog dlg(parent);
    dlg.setWindowTitle("Color Settings");
    dlg.setMinimumWidth(560);
    auto* outer = new QHBoxLayout(&dlg);
    auto* lay = new QVBoxLayout;
    outer->addLayout(lay, 1);

    auto* top = new QFormLayout;
    auto* preset = new QComboBox(&dlg);
    preset->addItem("Custom");
    for (int i = 0; i < int(std::size(kPresets)); ++i) {
        const Preset& p = kPresets[i];
        if (!*p.cmyk || *p.cmykElse || listed(CP::Space::Cmyk, p.cmyk))
            preset->addItem(p.name, i);
    }
    preset->setMaxVisibleItems(20);
    top->addRow("Settings:", preset);
    lay->addLayout(top);

    auto* spaces = new QGroupBox("Working Spaces", &dlg);
    auto* sf = new QFormLayout(spaces);
    auto* rgb = new QComboBox(spaces);
    auto* cmyk = new QComboBox(spaces);
    auto* gray = new QComboBox(spaces);
    auto* spot = new QComboBox(spaces);
    for (QComboBox* b : {rgb, cmyk, gray, spot}) {
        b->setMinimumContentsLength(30);
        b->setMaxVisibleItems(30);
    }
    sf->addRow("RGB:", rgb);
    sf->addRow("CMYK:", cmyk);
    sf->addRow("Gray:", gray);
    sf->addRow("Spot:", spot);
    lay->addWidget(spaces);

    auto* pol = new QGroupBox("Color Management Policies", &dlg);
    auto* pf = new QFormLayout(pol);
    auto* rgbPol = new QComboBox(pol);
    rgbPol->addItems({"Off", "Preserve Embedded Profiles", "Convert to Working RGB"});
    rgbPol->setCurrentIndex(s.rgbPolicy);
    pf->addRow("RGB:", rgbPol);
    auto* cmykPol = new QComboBox(pol);
    cmykPol->addItems({"Off", "Preserve Embedded Profiles", "Convert to Working CMYK"});
    cmykPol->setCurrentIndex(s.cmykPolicy);
    pf->addRow("CMYK:", cmykPol);
    auto* mm = new QHBoxLayout;
    auto* askOpen = new QCheckBox("Ask When Opening", pol);
    auto* askPaste = new QCheckBox("Ask When Pasting", pol);
    askOpen->setChecked(s.askMismatchOpen);
    askPaste->setChecked(s.askMismatchPaste);
    mm->addWidget(askOpen);
    mm->addWidget(askPaste);
    mm->addStretch(1);
    pf->addRow("Profile Mismatches:", mm);
    auto* askMissing = new QCheckBox("Ask When Opening", pol);
    askMissing->setChecked(s.askMissing);
    pf->addRow("Missing Profiles:", askMissing);
    lay->addWidget(pol);

    auto* conv = new QGroupBox("Conversion Options", &dlg);
    auto* cf = new QFormLayout(conv);
    cf->addRow("Engine:", new QLabel("Little CMS 2", conv));
    auto* intent = new QComboBox(conv);
    intent->addItems(CP::intentNames());
    intent->setCurrentIndex(s.intent);
    cf->addRow("Intent:", intent);
    auto* bpc = new QCheckBox("Use Black Point Compensation", conv);
    bpc->setChecked(s.blackPoint);
    cf->addRow(QString(), bpc);
    lay->addWidget(conv);

    auto* disp = new QGroupBox("Display", &dlg);
    auto* dl = new QVBoxLayout(disp);
    auto* monitor = new QCheckBox("Show colors through my monitor's profile", disp);
    monitor->setChecked(s.monitor);
    dl->addWidget(monitor);
    QString monName = "Your monitor is treated as sRGB (Windows reports no other profile).";
    const QByteArray mon = CP::systemMonitorProfile();
    if (!mon.isEmpty())
        monName = "Monitor profile: " + CP::describe(mon);
    dl->addWidget(note(monName, disp));
    lay->addWidget(disp);

    auto* desc = note("Point at an option for a description.", &dlg);
    desc->setMinimumHeight(48);
    lay->addWidget(desc);

    // Right-hand buttons, like the reference app.
    auto* side = new QVBoxLayout;
    auto* ok = new QPushButton("OK", &dlg);
    ok->setDefault(true);
    auto* cancel = new QPushButton("Cancel", &dlg);
    auto* load = new QPushButton("Load Profiles…", &dlg);
    auto* folder = new QPushButton("Profiles Folder", &dlg);
    auto* more = new QPushButton("Get Press Profiles…", &dlg);
    more->setVisible(!listed(CP::Space::Cmyk, kSwop)); // Photoshop's are on this PC already
    side->addWidget(ok);
    side->addWidget(cancel);
    side->addSpacing(12);
    side->addWidget(load);
    side->addWidget(folder);
    side->addWidget(more);
    side->addStretch(1);
    outer->addLayout(side);
    QObject::connect(ok, &QPushButton::clicked, &dlg, &QDialog::accept);
    QObject::connect(cancel, &QPushButton::clicked, &dlg, &QDialog::reject);

    auto refill = [rgb, cmyk, gray, spot](const QString& r, const QString& c, const QString& g, const QString& s) {
        fillProfiles(spot, CP::Space::Gray, s);
        fillProfiles(rgb, CP::Space::Rgb, r);
        fillProfiles(cmyk, CP::Space::Cmyk, c);
        fillProfiles(gray, CP::Space::Gray, g);
    };
    refill(s.rgb, s.cmyk, s.gray, s.spot);

    QObject::connect(load, &QPushButton::clicked, &dlg, [&dlg, rgb, cmyk, gray, spot, refill] {
        const QStringList files = QFileDialog::getOpenFileNames(&dlg, "Load Color Profiles", QString(),
                                                                "Color profiles (*.icc *.icm);;All files (*)");
        if (files.isEmpty())
            return;
        QStringList errors;
        const int n = CP::importFiles(files, &errors);
        refill(rgb->currentData().toString(), cmyk->currentData().toString(), gray->currentData().toString(),
               spot->currentData().toString());
        QString msg = QString("%1 profile(s) added. They are now in the lists (and in Assign / Convert to Profile).").arg(n);
        if (!errors.isEmpty())
            msg += "\n\nThese files are not color profiles:\n" + errors.join("\n");
        QMessageBox::information(&dlg, "Load Color Profiles", msg);
    });
    QObject::connect(folder, &QPushButton::clicked, &dlg, [] {
        QDir().mkpath(CP::userFolder());
        QDesktopServices::openUrl(QUrl::fromLocalFile(CP::userFolder()));
    });

    QObject::connect(more, &QPushButton::clicked, &dlg, [&dlg] {
        if (QMessageBox::information(&dlg, "Get Press Profiles",
                                     "Adobe gives away the press profiles that come with Photoshop (U.S. Web Coated SWOP, Japan Color, "
                                     "Coated FOGRA39 and others) on its website.\n\nDownload and unpack them there, then add the .icc "
                                     "files here with Load Profiles.", QMessageBox::Open | QMessageBox::Cancel) == QMessageBox::Open)
            QDesktopServices::openUrl(QUrl("https://www.adobe.com/support/downloads/iccprofiles/iccprofiles_win.html"));
    });

    QObject::connect(preset, qOverload<int>(&QComboBox::activated), &dlg, [=](int i) {
        if (i <= 0)
            return;
        const Preset& p = kPresets[preset->currentData().toInt()];
        QString r = p.rgb;
        if (r.isEmpty()) {
            const QString k = CP::keyFor(CP::systemMonitorProfile());
            r = k.isEmpty() ? QString("builtin:srgb") : k;
        }
        QString c = cmyk->currentData().toString();
        if (*p.cmyk)
            c = listed(CP::Space::Cmyk, p.cmyk) ? p.cmyk : p.cmykElse;
        refill(r, c, p.gray, p.spot);
        askOpen->setChecked(p.ask & 1);
        askPaste->setChecked(p.ask & 2);
        askMissing->setChecked(p.ask & 4);
        rgbPol->setCurrentIndex(p.rgbPolicy);
        intent->setCurrentIndex(p.intent);
        preset->setCurrentIndex(i);
    });
    for (QComboBox* b : {rgb, cmyk, gray, spot, rgbPol, cmykPol, intent})
        QObject::connect(b, qOverload<int>(&QComboBox::activated), preset, [preset] { preset->setCurrentIndex(0); });

    // Descriptions.
    struct Help { QWidget* w; const char* text; };
    const Help help[] = {
        {rgb, "The color space for new RGB documents and for files without a profile."},
        {cmyk, "The printing press to simulate when converting to CMYK and for Proof Colors. Load your printer's profile with Load Profiles…"},
        {gray, "The color space for Grayscale documents. Dot Gain shows how ink spreads on paper; Gray Gamma suits the screen."},
        {spot, "How much spot inks spread on paper. Used to show spot channels in the Channels panel."},
        {more, "Where to get the press profiles that come with Photoshop."},
        {rgbPol, "Preserve keeps a file's own profile; Convert changes its pixels to the working RGB; Off ignores profiles."},
        {cmykPol, "What to do with the profile inside CMYK files."},
        {askOpen, "Ask what to do when an opened file's profile differs from the working space."},
        {askPaste, "Ask before pasting colors from a document with a different profile."},
        {askMissing, "Ask what to do when an opened file has no profile."},
        {intent, "Relative Colorimetric keeps colors that fit and clips the rest; Perceptual squeezes all colors to fit (photos)."},
        {bpc, "Keeps the darkest shadows dark when converting between profiles."},
        {monitor, "Uses the profile Windows has for your monitor, so colors look right on wide-gamut screens."},
        {load, "Adds .icc / .icm profiles (for example from your printer's maker) to the lists."},
    };
    for (const Help& h : help)
        h.w->setToolTip(h.text);
    struct Hover : QObject {
        QLabel* target;
        explicit Hover(QLabel* t, QObject* p) : QObject(p), target(t) {}
        bool eventFilter(QObject* o, QEvent* e) override
        {
            if (e->type() == QEvent::Enter)
                if (auto* w = qobject_cast<QWidget*>(o))
                    target->setText(w->toolTip());
            return false;
        }
    };
    auto* hover = new Hover(desc, &dlg);
    for (const Help& h : help)
        h.w->installEventFilter(hover);

    if (dlg.exec() != QDialog::Accepted)
        return false;
    s.rgb = rgb->currentData().toString();
    s.cmyk = cmyk->currentData().toString();
    s.gray = gray->currentData().toString();
    s.spot = spot->currentData().toString();
    s.rgbPolicy = rgbPol->currentIndex();
    s.cmykPolicy = cmykPol->currentIndex();
    s.askMismatchOpen = askOpen->isChecked();
    s.askMismatchPaste = askPaste->isChecked();
    s.askMissing = askMissing->isChecked();
    s.intent = intent->currentIndex();
    s.blackPoint = bpc->isChecked();
    s.monitor = monitor->isChecked();
    CP::setSettings(s);
    return true;
}

bool assignProfile(QWidget* parent, const QByteArray& current, QByteArray& chosen, bool* dontManage)
{
    QDialog dlg(parent);
    dlg.setWindowTitle("Assign Profile");
    const bool press = CP::spaceOf(current) == CP::Space::Cmyk;
    auto* lay = new QVBoxLayout(&dlg);
    lay->addWidget(new QLabel(QString("Current profile: %1").arg(CP::describe(current)), &dlg));
    auto* group = new QGroupBox("Assign Profile:", &dlg);
    auto* gl = new QVBoxLayout(group);
    auto* off = new QRadioButton("Don't Color Manage This Document", group);
    const QString workingKey = press ? CP::settings().cmyk : CP::settings().rgb;
    off->setVisible(!press); // ink numbers always need a press
    auto* working = new QRadioButton(QString(press ? "Working CMYK: %1" : "Working RGB: %1").arg(CP::describe(CP::data(workingKey))), group);
    auto* other = new QRadioButton("Profile:", group);
    auto* list = new QComboBox(group);
    QString cur = CP::keyFor(current);
    fillProfiles(list, press ? CP::Space::Cmyk : CP::Space::Rgb, cur.isEmpty() ? workingKey : cur);
    other->setChecked(true);
    gl->addWidget(off);
    gl->addWidget(working);
    auto* row = new QHBoxLayout;
    row->addWidget(other);
    row->addWidget(list, 1);
    gl->addLayout(row);
    lay->addWidget(group);
    lay->addWidget(note("Assigning changes how the colors look, not the pixel values. To keep the look and change the "
                        "numbers, use Convert to Profile.", &dlg));
    QObject::connect(list, qOverload<int>(&QComboBox::activated), other, [other] { other->setChecked(true); });
    lay->addWidget(okCancel(&dlg));
    if (dlg.exec() != QDialog::Accepted)
        return false;
    if (dontManage)
        *dontManage = off->isChecked();
    if (off->isChecked())
        chosen.clear();
    else if (working->isChecked())
        chosen = CP::data(workingKey);
    else
        chosen = CP::data(list->currentData().toString());
    return true;
}

bool convertProfile(QWidget* parent, const QByteArray& current, Conversion& c)
{
    const CP::Settings st = CP::settings();
    QDialog dlg(parent);
    dlg.setWindowTitle("Convert to Profile");
    auto* lay = new QVBoxLayout(&dlg);
    auto* src = new QGroupBox("Source Space", &dlg);
    auto* sl = new QVBoxLayout(src);
    sl->addWidget(new QLabel(QString("Profile: %1").arg(CP::describe(current)), src));
    lay->addWidget(src);
    auto* dst = new QGroupBox("Destination Space", &dlg);
    auto* df = new QFormLayout(dst);
    auto* list = new QComboBox(dst);
    for (const CP::Entry& e : CP::list(CP::Space::Rgb))
        list->addItem(e.name, e.key);
    list->insertSeparator(list->count());
    for (const CP::Entry& e : CP::list(CP::Space::Cmyk))
        list->addItem(e.name + "  (CMYK)", "cmyk|" + e.key);
    int sel = list->findData(st.rgb);
    list->setCurrentIndex(std::max(0, sel));
    df->addRow("Profile:", list);
    lay->addWidget(dst);
    auto* opt = new QGroupBox("Conversion Options", &dlg);
    auto* of = new QFormLayout(opt);
    of->addRow("Engine:", new QLabel("Little CMS 2", opt));
    auto* intent = new QComboBox(opt);
    intent->addItems(CP::intentNames());
    intent->setCurrentIndex(st.intent);
    of->addRow("Intent:", intent);
    auto* bpc = new QCheckBox("Use Black Point Compensation", opt);
    bpc->setChecked(st.blackPoint);
    of->addRow(QString(), bpc);
    auto* flatten = new QCheckBox("Flatten Image to Preserve Appearance", opt);
    of->addRow(QString(), flatten);
    lay->addWidget(opt);
    lay->addWidget(okCancel(&dlg));
    if (dlg.exec() != QDialog::Accepted)
        return false;
    QString key = list->currentData().toString();
    c.toCmyk = key.startsWith("cmyk|");
    if (c.toCmyk)
        key = key.mid(5);
    c.destination = CP::data(key);
    c.intent = intent->currentIndex();
    c.blackPoint = bpc->isChecked();
    c.flatten = flatten->isChecked();
    return true;
}

int mismatch(QWidget* parent, const QString& fileName, const QByteArray& embedded)
{
    QDialog dlg(parent);
    dlg.setWindowTitle("Embedded Profile Mismatch");
    auto* lay = new QVBoxLayout(&dlg);
    lay->addWidget(new QLabel(QString("The document \"%1\" has an embedded color profile that does not match the "
                                      "current RGB working space.").arg(fileName), &dlg));
    auto* form = new QFormLayout;
    form->addRow("Embedded:", new QLabel(CP::describe(embedded), &dlg));
    form->addRow("Working:", new QLabel(CP::describe(CP::workingRgb()), &dlg));
    lay->addLayout(form);
    lay->addWidget(new QLabel("What would you like to do?", &dlg));
    auto* use = new QRadioButton("Use the embedded profile (instead of the working space)", &dlg);
    auto* conv = new QRadioButton("Convert document's colors to the working space", &dlg);
    auto* discard = new QRadioButton("Discard the embedded profile (don't color manage)", &dlg);
    use->setChecked(true);
    lay->addWidget(use);
    lay->addWidget(conv);
    lay->addWidget(discard);
    lay->addWidget(okCancel(&dlg));
    if (dlg.exec() != QDialog::Accepted)
        return 0;
    return conv->isChecked() ? 1 : discard->isChecked() ? 2 : 0;
}

int missing(QWidget* parent, const QString& fileName)
{
    QDialog dlg(parent);
    dlg.setWindowTitle("Missing Profile");
    auto* lay = new QVBoxLayout(&dlg);
    lay->addWidget(new QLabel(QString("The document \"%1\" does not have an embedded color profile.").arg(fileName), &dlg));
    auto* leave = new QRadioButton("Leave as is (shown as sRGB)", &dlg);
    auto* assign = new QRadioButton(QString("Assign working RGB: %1").arg(CP::describe(CP::workingRgb())), &dlg);
    auto* conv = new QRadioButton("Assign sRGB, then convert the document to the working RGB", &dlg);
    leave->setChecked(true);
    lay->addWidget(leave);
    lay->addWidget(assign);
    lay->addWidget(conv);
    lay->addWidget(okCancel(&dlg));
    if (dlg.exec() != QDialog::Accepted)
        return 0;
    return assign->isChecked() ? 1 : conv->isChecked() ? 2 : 0;
}

} // namespace ColorDialogs
