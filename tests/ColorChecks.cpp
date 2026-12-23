// Self-checks for the color profile lists, spot inks and ink libraries. With PEP_REAL_PROFILES=<folder> and
// PEP_REAL_BOOKS=<folder> (Photoshop's own files, never in this repository) they are read as well.
#include "Channels.h"
#include "ColorProfiles.h"
#include "Document.h"
#include "InkLibraries.h"
#include "Layer.h"
#include "Theme.h"
#include "dialogs/ColorPickerDialog.h"
#include "dialogs/ColorSettingsDialog.h"
#include "dialogs/InkLibraryDialog.h"
#include "panels/ChannelsPanel.h"

#include <lcms2.h>

#include <QAbstractItemView>
#include <QApplication>
#include <QComboBox>
#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QRadioButton>
#include <QTemporaryDir>
#include <QTextStream>
#include <QTimer>

#include <cmath>
#include <functional>

namespace CP = ColorProfiles;

namespace {
int failures = 0;
#define CHECK(cond) do { if (!(cond)) { QTextStream(stdout) << "FAIL ColorChecks line " << __LINE__ << ": " #cond "\n"; ++failures; } } while (0)

QStringList names(CP::Space s)
{
    QStringList out;
    for (const CP::Entry& e : CP::list(s))
        out << e.name;
    return out;
}

void put(const QString& path, const QByteArray& b)
{
    QFile f(path);
    if (f.open(QIODevice::WriteOnly))
        f.write(b);
}

QByteArray renamed(const QByteArray& icc, const char* name)
{
    cmsHPROFILE h = cmsOpenProfileFromMem(icc.constData(), cmsUInt32Number(icc.size()));
    cmsMLU* mlu = cmsMLUalloc(nullptr, 1);
    cmsMLUsetASCII(mlu, "en", "US", name);
    // Read everything first: lcms writes tags it has not touched as they are.
    cmsWriteTag(h, cmsSigProfileDescriptionTag, mlu);
    cmsMLUfree(mlu);
    cmsUInt32Number n = 0;
    cmsSaveProfileToMem(h, nullptr, &n);
    QByteArray out(int(n), 0);
    cmsSaveProfileToMem(h, out.data(), &n);
    cmsCloseProfile(h);
    return out;
}

// Luminance (0..1) that a gray profile gives a gray number.
double grayY(const QByteArray& icc, int v)
{
    cmsHPROFILE h = cmsOpenProfileFromMem(icc.constData(), cmsUInt32Number(icc.size())), x = cmsCreateXYZProfile();
    cmsHTRANSFORM t = cmsCreateTransform(h, TYPE_GRAY_8, x, TYPE_XYZ_DBL, INTENT_RELATIVE_COLORIMETRIC, cmsFLAGS_NOOPTIMIZE);
    const uchar in = uchar(v);
    cmsCIEXYZ o{0, 0, 0};
    if (t) {
        cmsDoTransform(t, &in, &o, 1);
        cmsDeleteTransform(t);
    }
    cmsCloseProfile(h);
    cmsCloseProfile(x);
    return o.Y;
}

QRgb inkOnPaper(const QByteArray& icc, int c, int m, int y, int k)
{
    const auto t = CP::cmyk(icc);
    return t ? t->toRgb(c, m, y, k) : 0;
}

void text16(QDataStream& out, const QString& s)
{
    out << quint32(s.size());
    for (QChar c : s)
        out << quint16(c.unicode());
}

// Opens a window with `run`, lets `act` use it and keeps a picture.
void shot(const QString& file, const std::function<void()>& run, const std::function<void(QWidget*)>& act = {})
{
    QTimer::singleShot(300, [&] {
        QWidget* d = QApplication::activeModalWidget();
        if (!d)
            return;
        if (act)
            act(d);
        QTimer::singleShot(200, [d, file] {
            QWidget* top = QApplication::activeModalWidget();
            (top ? top : d)->grab().save(file);
            while (auto* m = qobject_cast<QDialog*>(QApplication::activeModalWidget())) {
                m->reject();
                if (m == d)
                    break;
            }
        });
    });
    run();
}

// PEP_COLOR_SHOTS=<folder>: pictures of the windows (with PEP_PS_PROFILES / PEP_PS_BOOKS as set).
void pictures(const QString& dir)
{
    Theme::apply(*qApp);
    QDir().mkpath(dir);
    auto list = [&](int box, const QString& name) {
        shot(dir + "/" + name + "-window.png", [] { ColorDialogs::colorSettings(nullptr); }, [&](QWidget* d) {
            auto* c = d->findChildren<QComboBox*>().value(box);
            c->showPopup();
            QApplication::processEvents();
            c->view()->window()->grab().save(dir + "/" + name + ".png");
            c->hidePopup();
        });
    };
    list(0, "settings");
    list(1, "rgb");
    list(2, "cmyk");
    list(3, "gray");
    list(4, "spot");
    InkLibraries::Ink ink;
    shot(dir + "/inks.png", [&] { InkLibraryDialog::pick(nullptr, QColor(230, 30, 40), ink); });
    shot(dir + "/picker.png", [&] { ColorPickerDialog::getColor(Qt::red, nullptr, "Color Picker"); });
    QImage img(300, 200, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::white);
    Document doc(img);
    ChannelsPanel panel;
    panel.setDocument(&doc);
    shot(dir + "/spot-channel.png", [&] { panel.newChannel(); }, [](QWidget* d) {
        for (QRadioButton* r : d->findChildren<QRadioButton*>())
            if (r->text() == "Spot Color")
                r->click();
    });
}
} // namespace

int runColorChecks()
{
    failures = 0;
    if (qEnvironmentVariableIsSet("PEP_COLOR_SHOTS")) {
        pictures(qEnvironmentVariable("PEP_COLOR_SHOTS"));
        return 0;
    }
    const CP::Settings before = CP::settings();
    qunsetenv("PEP_PS_PROFILES");
    CP::rescan();

    // ---- what every PC has
    {
        const QStringList rgb = names(CP::Space::Rgb), cmyk = names(CP::Space::Cmyk), gray = names(CP::Space::Gray);
        for (const char* n : {"sRGB IEC61966-2.1", "Display P3", "ProPhoto RGB", "ColorMatch RGB", "Apple RGB"})
            CHECK(rgb.contains(n));
        CHECK(rgb.value(1) == "Adobe RGB (1998) compatible");
        for (const char* n : {"SWOP 2006 Coated Grade 3", "SWOP 2006 Coated Grade 5", "GRACoL 2006 Coated", "FOGRA39 Coated",
                              "FOGRA29 Uncoated", "SNAP 2007 Newsprint"})
            CHECK(cmyk.contains(n));
        for (const char* n : {"Dot Gain 10%", "Dot Gain 15%", "Dot Gain 20%", "Dot Gain 25%", "Dot Gain 30%", "Gray Gamma 2.2",
                              "Gray Gamma 1.8", "Gray Gamma 1.0 (Linear)", "Gray Lightness (Lab L*)"})
            CHECK(gray.contains(n));
        for (CP::Space s : {CP::Space::Rgb, CP::Space::Cmyk, CP::Space::Gray})
            for (const CP::Entry& e : CP::list(s)) {
                const QByteArray b = CP::data(e.key);
                CHECK(CP::isValid(b) && CP::spaceOf(b) == s);
            }
        // No two of ours are mistaken for each other.
        for (CP::Space s : {CP::Space::Rgb, CP::Space::Cmyk, CP::Space::Gray}) {
            const QList<CP::Entry> l = CP::list(s);
            for (int i = 0; i < l.size(); ++i)
                for (int j = i + 1; j < l.size(); ++j)
                    if (l[i].builtin && l[j].builtin)
                        CHECK(!CP::sameColors(CP::data(l[i].key), CP::data(l[j].key)));
        }
    }

    // ---- the curves
    for (int g : {10, 15, 20, 25, 30}) { // 50% ink prints as 50 + g percent
        const double y = (grayY(CP::builtinDotGain(g), 127) + grayY(CP::builtinDotGain(g), 128)) / 2;
        CHECK(std::abs((1 - y) - (0.5 + g / 100.0)) < 0.005);
    }
    CHECK(std::abs(grayY(CP::builtinGray(1.0), 51) - 0.2) < 0.003);
    CHECK(std::abs(grayY(CP::builtinGrayLab(), 128) - 0.1866) < 0.004); // L* 50 = 18.4% of the light

    // ---- the presses: paper is white, solid inks look like themselves, black is black
    for (const char* id : {"swop3", "swop5", "gracol", "fogra39", "fogra29", "snap"}) {
        const QByteArray icc = CP::builtinPress(id);
        const QRgb paper = inkOnPaper(icc, 0, 0, 0, 0), c = inkOnPaper(icc, 255, 0, 0, 0), m = inkOnPaper(icc, 0, 255, 0, 0),
                   y = inkOnPaper(icc, 0, 0, 255, 0), k = inkOnPaper(icc, 0, 0, 0, 255);
        CHECK(qRed(paper) > 250 && qGreen(paper) > 250 && qBlue(paper) > 250);
        CHECK(qBlue(c) > qRed(c) + 80 && qRed(m) > qGreen(m) + 80 && qRed(y) > qBlue(y) + 80);
        CHECK(qGray(k) < 100);
        int ci, mi, yi, ki;
        CP::cmyk(icc)->toCmyk(0, 0, 0, ci, mi, yi, ki);
        CHECK(ki > 180 && ci + mi + yi + ki < 860); // black uses the black ink, within what the paper takes
        CP::cmyk(icc)->toCmyk(255, 255, 255, ci, mi, yi, ki);
        CHECK(ci + mi + yi + ki <= 6);
    }

    // ---- profiles that Photoshop installed: the originals take over, and stay when Photoshop goes
    {
        QTemporaryDir ps;
        QDir(ps.path()).mkpath("Recommended");
        put(ps.filePath("Recommended/AdobeRGB1998.icc"), renamed(CP::builtinRgb("adobergb"), "Adobe RGB (1998)"));
        put(ps.filePath("Recommended/USWebCoatedSWOP.icc"), renamed(CP::builtinPress("swop5"), "U.S. Web Coated (SWOP) v2"));
        put(ps.filePath("Other.icc"), renamed(CP::builtinPress("snap"), "Some Other Press"));
        const QString keep = CP::userFolder() + "/Photoshop";
        const bool hadKeep = QDir(keep).exists();
        qputenv("PEP_PS_PROFILES", ps.path().toUtf8());
        CP::rescan();
        CHECK(!names(CP::Space::Rgb).contains("Adobe RGB (1998) compatible") && names(CP::Space::Rgb).value(1) == "Adobe RGB (1998)");
        CHECK(CP::describe(CP::data("builtin:adobergb")) == "Adobe RGB (1998)"); // what saved files get
        const QStringList cmyk = names(CP::Space::Cmyk);
        CHECK(cmyk.first() == "U.S. Web Coated (SWOP) v2" && cmyk.last() == "Some Other Press");
        CHECK(CP::describe(CP::data("profile:U.S. Web Coated (SWOP) v2")) == "U.S. Web Coated (SWOP) v2");
        if (!hadKeep) {
            CP::keepPhotoshopProfiles();
            qputenv("PEP_PS_PROFILES", "/nowhere");
            CP::rescan();
            CHECK(names(CP::Space::Cmyk).first() == "U.S. Web Coated (SWOP) v2");
            CHECK(CP::spaceOf(CP::data("profile:U.S. Web Coated (SWOP) v2")) == CP::Space::Cmyk);
            QDir(keep).removeRecursively();
        }
        qunsetenv("PEP_PS_PROFILES");
        CP::rescan();
        CHECK(names(CP::Space::Rgb).value(1) == "Adobe RGB (1998) compatible");
    }

    // ---- spot inks
    {
        CP::Settings s = before;
        s.spot = "builtin:dotgain20";
        s.monitor = false;
        CP::setSettings(s);
        const auto cover = CP::spotCoverage();
        CHECK(cover[0] < 0.001f && cover[255] > 0.999f && std::abs(cover[128] - 0.70f) < 0.01f);

        QImage img(4, 1, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::white);
        img.setPixel(3, 0, qRgb(255, 0, 0));
        Document doc(img);
        AlphaChannel ch;
        ch.name = "HKS 1 K";
        ch.spot = true;
        ch.colorMasked = false;
        ch.color = QColor(0, 0, 0);
        ch.opacity = 0; // a clear ink, Photoshop's usual setting
        ch.image = QImage(4, 1, QImage::Format_Grayscale8);
        const uchar ink[4] = {0, 128, 255, 255};
        for (int x = 0; x < 4; ++x)
            ch.image.scanLine(0)[x] = ink[x];
        auto shown = [&] {
            ChannelList l;
            l.list.push_back(ch);
            Channels::setList(&doc, l);
            doc.setChannelVisible(Channels::kAlphaBase, true);
            return Channels::displayImage(&doc, QRect(0, 0, 4, 1), QSize(4, 1), {});
        };
        const QImage a = shown();
        CHECK(a.pixel(0, 0) == qRgb(255, 255, 255));
        CHECK(a.pixel(2, 0) == qRgb(0, 0, 0)); // used to stay white at 0% solidity
        // Half a black ink looks exactly like the same gray in a Dot Gain 20% Grayscale picture.
        const auto lut = CP::grayLut(CP::builtinDotGain(20));
        CHECK(std::abs(qRed(a.pixel(1, 0)) - int(lut->toDisplay[127])) <= 2);
        // More dot gain, darker ink.
        s.spot = "builtin:dotgain30";
        CP::setSettings(s);
        CHECK(qRed(shown().pixel(1, 0)) < qRed(a.pixel(1, 0)) - 8);
        // Yellow over red: clear ink lets the red through, an opaque one hides it.
        ch.color = QColor(255, 230, 0);
        CHECK(shown().pixel(3, 0) == qRgb(255, 0, 0));
        ch.opacity = 100;
        CHECK(shown().pixel(3, 0) == qRgb(255, 230, 0));
    }

    // ---- colors in Photoshop files
    CHECK(Channels::photoshopColor(0, 0xffff, 0x8000, 0, 0) == QColor(255, 128, 0));
    {
        const QColor lab = Channels::photoshopColor(7, 5000, quint16(6000), quint16(-3000), 0);
        double L, A, B;
        Channels::rgbToLab(lab.red(), lab.green(), lab.blue(), L, A, B);
        CHECK(std::abs(L - 50) < 1 && std::abs(A - 60) < 1.5 && std::abs(B + 30) < 1.5);
        CHECK(qGray(Channels::photoshopColor(2, 65535, 65535, 65535, 65535).rgb()) > 245); // no ink
        CHECK(!Channels::photoshopColor(3, 0, 0, 0, 0).isValid());
    }

    // ---- the same ink amounts on another press
    {
        QImage img(2, 1, QImage::Format_ARGB32_Premultiplied);
        const QByteArray from = CP::builtinPress("gracol"), to = CP::builtinPress("snap");
        const QRgb solid = inkOnPaper(from, 90, 20, 0, 0); // a color the screen can show
        img.fill(solid);
        Document doc(img);
        Channels::reprint(&doc, from, to);
        const QRgb got = doc.root()->children.front()->image.pixel(0, 0), want = inkOnPaper(to, 90, 20, 0, 0);
        CHECK(got != solid && std::abs(qRed(got) - qRed(want)) < 14 && std::abs(qGreen(got) - qGreen(want)) < 14 && std::abs(qBlue(got) - qBlue(want)) < 14);
    }

    // ---- ink libraries
    {
        QTemporaryDir tmp;
        QByteArray acb;
        {
            QDataStream out(&acb, QIODevice::WriteOnly);
            out.writeRawData("8BCB", 4);
            out << quint16(1) << quint16(3000);
            text16(out, "$$$/colorbook/T/title=Test^R inks");
            text16(out, "$$$/colorbook/T/prefix=TI ");
            text16(out, "$$$/colorbook/T/postfix= K");
            text16(out, "");
            out << quint16(3) << quint16(9) << quint16(1) << quint16(7);
            text16(out, "12");
            out.writeRawData("   12 \x80\x80\x80", 9);
            text16(out, "");
            out.writeRawData("      \x00\x80\x80", 9);
            text16(out, "13");
            out.writeRawData("   13 \xff\x80\x80", 9);
            out.writeRawData("spflspot", 8);
        }
        put(tmp.filePath("t.acb"), acb);
        InkLibraries::Book b;
        CHECK(InkLibraries::read(tmp.filePath("t.acb"), b));
        CHECK(b.title == QString("Test") + QChar(0xae) + " inks" && b.inks.size() == 2);
        if (b.inks.size() == 2) {
            CHECK(b.inks[0].name == "TI 12 K" && b.inks[1].name == "TI 13 K");
            CHECK(std::abs(b.inks[0].color.red() - 119) <= 2 && b.inks[1].color == QColor(255, 255, 255));
        }
        QByteArray ase;
        {
            QDataStream out(&ase, QIODevice::WriteOnly);
            out.setFloatingPointPrecision(QDataStream::SinglePrecision);
            out.writeRawData("ASEF", 4);
            out << quint32(0x10000) << quint32(1) << quint16(1) << quint32(2 + 8 + 4 + 12 + 2) << quint16(4);
            for (char c : {'R', 'e', 'd', '\0'})
                out << quint16(c);
            out.writeRawData("RGB ", 4);
            out << 1.0f << 0.0f << 0.0f << quint16(1);
        }
        put(tmp.filePath("My inks.ase"), ase);
        CHECK(InkLibraries::read(tmp.filePath("My inks.ase"), b) && b.title == "My inks" && b.inks.size() == 1
              && b.inks[0].name == "Red" && b.inks[0].color == QColor(255, 0, 0));
        // Cut-short and foreign files: no crash, no colors made up.
        for (int n = 0; n < acb.size(); n += 7) {
            put(tmp.filePath("cut.acb"), acb.left(n));
            InkLibraries::read(tmp.filePath("cut.acb"), b);
        }
        for (int n = 0; n < ase.size(); n += 3) {
            put(tmp.filePath("cut.ase"), ase.left(n));
            CHECK(!InkLibraries::read(tmp.filePath("cut.ase"), b) || n >= ase.size() - 2);
        }
        put(tmp.filePath("press.icc"), CP::builtinPress("snap"));
        CHECK(!InkLibraries::read(tmp.filePath("press.icc"), b));
        // A named color profile, as ink makers hand out.
        cmsHPROFILE h = cmsCreateProfilePlaceholder(nullptr);
        cmsSetProfileVersion(h, 2.1);
        cmsSetDeviceClass(h, cmsSigNamedColorClass);
        cmsSetPCS(h, cmsSigLabData);
        cmsSetColorSpace(h, cmsSigCmykData);
        cmsNAMEDCOLORLIST* nc = cmsAllocNamedColorList(nullptr, 1, 4, "INK ", " U");
        cmsCIELab lab{50, 0, 0};
        cmsUInt16Number pcs[3], dev[cmsMAXCHANNELS] = {0};
        cmsFloat2LabEncoded(pcs, &lab);
        cmsAppendNamedColor(nc, "7", pcs, dev);
        cmsWriteTag(h, cmsSigNamedColor2Tag, nc);
        cmsFreeNamedColorList(nc);
        cmsSaveProfileToFile(h, tmp.filePath("named.icc").toLocal8Bit().constData());
        cmsCloseProfile(h);
        CHECK(InkLibraries::read(tmp.filePath("named.icc"), b) && b.inks.size() == 1 && b.inks[0].name == "INK 7 U"
              && std::abs(b.inks[0].color.red() - 119) <= 2);
    }

    // ---- Photoshop's own files, when someone has them
    if (const QString real = qEnvironmentVariable("PEP_REAL_PROFILES"); !real.isEmpty()) {
        qputenv("PEP_PS_PROFILES", real.toUtf8());
        CP::rescan();
        const QStringList cmyk = names(CP::Space::Cmyk), rgb = names(CP::Space::Rgb);
        for (const char* n : {"U.S. Web Coated (SWOP) v2", "U.S. Sheetfed Coated v2", "U.S. Sheetfed Uncoated v2", "Coated FOGRA39 (ISO 12647-2:2004)",
                              "Uncoated FOGRA29 (ISO 12647-2:2004)", "Japan Color 2001 Coated", "Japan Color 2001 Uncoated"})
            CHECK(cmyk.contains(n));
        for (const char* n : {"Adobe RGB (1998)", "ProPhoto RGB", "ColorMatch RGB", "Apple RGB"})
            CHECK(rgb.count(n) == 1 && CP::list(CP::Space::Rgb)[rgb.indexOf(n)].builtin);
        QTextStream(stdout) << "RGB: " << rgb.join(" | ") << "\nCMYK: " << cmyk.join(" | ") << "\nGray: " << names(CP::Space::Gray).join(" | ") << "\n";
        qunsetenv("PEP_PS_PROFILES");
        CP::rescan();
    }
    if (const QString real = qEnvironmentVariable("PEP_REAL_BOOKS"); !real.isEmpty())
        for (const QFileInfo& f : QDir(real).entryInfoList({"*.acb"}, QDir::Files)) {
            InkLibraries::Book b;
            const bool ok = InkLibraries::read(f.absoluteFilePath(), b);
            CHECK(ok);
            QTextStream(stdout) << b.title << ": " << b.inks.size();
            for (size_t i = 0; i < b.inks.size(); i += std::max<size_t>(1, b.inks.size() / 3))
                QTextStream(stdout) << "  " << b.inks[i].name << " " << b.inks[i].color.name();
            QTextStream(stdout) << "\n";
        }

    CP::setSettings(before);
    QTextStream(stdout) << "color checks: " << failures << " failures\n";
    return failures;
}
