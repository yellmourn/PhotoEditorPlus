// Image > Mode, Edit > Color Settings / profiles, View > Proof Colors, Select > Save / Load Selection,
// and the Channels panel.
#include "MainWindow.h"
#include "tools/Tool.h"
#include "HighBit.h"

#include "CanvasView.h"
#include "Channels.h"
#include "Compositor.h"
#include "Document.h"
#include "Layer.h"
#include "Adjustments.h"
#include "dialogs/AdjustmentDialogs.h"
#include "dialogs/ModeDialogs.h"
#include "dialogs/ColorSettingsDialog.h"
#include "ColorProfiles.h"
#include "Actions.h"
#include "ImageOps.h"
#include "panels/ChannelsPanel.h"

#include <QDialog>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QLabel>
#include <QVBoxLayout>
#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QDockWidget>
#include <QMenu>
#include <QMessageBox>
#include <QStatusBar>

#include <QJsonArray>

#include <algorithm>
#include <array>
#include <cmath>

namespace {
// Ordered dither matrix for Bitmap > Pattern Dither.
int bayer8(int x, int y)
{
    static const int m[8][8] = {{0, 32, 8, 40, 2, 34, 10, 42},   {48, 16, 56, 24, 50, 18, 58, 26},
                                {12, 44, 4, 36, 14, 46, 6, 38},  {60, 28, 52, 20, 62, 30, 54, 22},
                                {3, 35, 11, 43, 1, 33, 9, 41},   {51, 19, 59, 27, 49, 17, 57, 25},
                                {15, 47, 7, 39, 13, 45, 5, 37},  {63, 31, 55, 23, 61, 29, 53, 21}};
    return m[y & 7][x & 7];
}

bool needsFlatten(Document* d)
{
    const Layer* root = d->root();
    return root->children.size() > 1 || (!root->children.empty() && !root->children.front()->isBackground)
           || (!root->children.empty() && (root->children.front()->isGroup || root->children.front()->isSpecial()));
}

bool askFlatten(QWidget* parent, Document* d)
{
    if (!needsFlatten(d))
        return true;
    if (QMessageBox::question(parent, "PhotoEditorPlus", "Flatten image? This color mode keeps a single layer.",
                              QMessageBox::Ok | QMessageBox::Cancel, QMessageBox::Ok) != QMessageBox::Ok)
        return false;
    d->flatten();
    return true;
}
} // namespace

void MainWindow::createModeMenu(QMenu* mode)
{
    struct Item { const char* text; ColorMode m; };
    const Item items[] = {{"Bitmap…", ColorMode::Bitmap},       {"Grayscale", ColorMode::Grayscale},
                          {"Duotone…", ColorMode::Duotone},     {"Indexed Color…", ColorMode::Indexed},
                          {"RGB Color", ColorMode::RGB},        {"CMYK Color", ColorMode::CMYK},
                          {"Lab Color", ColorMode::Lab}};
    for (const Item& it : items) {
        QAction* a = mode->addAction(it.text);
        a->setCheckable(true);
        a->setData(int(it.m));
        const ColorMode m = it.m;
        connect(a, &QAction::triggered, this, [this, m] { changeMode(int(m)); });
        m_modeActions << a;
        m_docActions << a;
    }
    mode->addSeparator();
    for (int bits : {8, 16, 32}) {
        QAction* a = mode->addAction(QString("%1 Bits/Channel").arg(bits));
        a->setCheckable(true);
        a->setChecked(bits == 8);
        a->setData(bits);
        a->setToolTip(bits == 32 ? "High dynamic range: colors brighter than white are kept (OpenEXR, Radiance HDR, 32-bit TIFF/PSD)."
                      : bits == 16 ? "Smoother gradients and adjustments without banding; files save at 16 bits."
                                   : "Standard 8 bits per channel.");
        connect(a, &QAction::triggered, this, [this, bits] {
            CanvasView* v = currentView();
            if (!v)
                return;
            v->finishTool();
            Document* d = v->document();
            const int from = Channels::setup(d).depth;
            if (from == bits) {
                updateColorActions();
                return;
            }
            double exposure = 0.0, gamma = 1.0;
            if (from == 32 && !ModeDialogs::hdrDown(this, bits, Compositor::viewExposure(), &exposure, &gamma)) {
                updateColorActions();
                return;
            }
            HighBit::convert(d, bits, exposure, gamma);
            d->commit(QString("%1 Bits/Channel").arg(bits));
            updateColorActions();
            updateStatusInfo();
        });
        m_docActions << a;
        m_bitsActions << a;
    }
    mode->setToolTipsVisible(true);
    mode->addSeparator();
    m_colorTableAction = mode->addAction("Color Table…", this, [this] {
        CanvasView* v = currentView();
        if (!v)
            return;
        Document* d = v->document();
        ColorSetup s = Channels::setup(d);
        if (s.mode != ColorMode::Indexed || !ModeDialogs::colorTable(this, s.palette))
            return;
        // Pixels follow the edited table: map each one to its entry's new colour.
        const std::vector<QRgb> old = Channels::setup(d).palette;
        Layer* bg = d->root()->children.empty() ? nullptr : d->root()->children.front().get();
        if (bg && !bg->image.isNull()) {
            QHash<QRgb, QRgb> map;
            for (size_t i = 0; i < old.size() && i < s.palette.size(); ++i)
                map.insert(old[i] | 0xff000000u, s.palette[i] | 0xff000000u);
            for (int y = 0; y < bg->image.height(); ++y) {
                QRgb* l = reinterpret_cast<QRgb*>(bg->image.scanLine(y));
                for (int x = 0; x < bg->image.width(); ++x) {
                    const QRgb u = qUnpremultiply(l[x]);
                    auto it = map.find(u | 0xff000000u);
                    if (it != map.end())
                        l[x] = qPremultiply(qRgba(qRed(it.value()), qGreen(it.value()), qBlue(it.value()), qAlpha(u)));
                }
            }
        }
        d->root()->colorSetup = std::make_shared<const ColorSetup>(s);
        d->commit("Color Table");
    });
    connect(mode, &QMenu::aboutToShow, this, &MainWindow::updateColorActions);
}

void MainWindow::updateColorActions()
{
    CanvasView* v = currentView();
    const ColorMode m = v ? Channels::setup(v->document()).mode : ColorMode::RGB;
    for (QAction* a : m_modeActions) {
        a->setChecked(v && a->data().toInt() == int(m));
        const ColorMode am = ColorMode(a->data().toInt());
        if (am == ColorMode::Bitmap || am == ColorMode::Duotone)
            a->setEnabled(v && (m == ColorMode::Grayscale || m == am));
        else
            a->setEnabled(v != nullptr);
    }
    if (m_colorTableAction)
        m_colorTableAction->setEnabled(v && m == ColorMode::Indexed);
    const int depth = v ? Channels::setup(v->document()).depth : 8;
    for (QAction* a : m_bitsActions)
        a->setChecked(a->data().toInt() == depth);
    if (m_proofAction)
        m_proofAction->setChecked(v && v->proofColors());
    if (m_gamutAction)
        m_gamutAction->setChecked(v && v->gamutWarning());
}

void MainWindow::changeMode(int target)
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    const ColorMode to = ColorMode(target);
    const ColorMode from = Channels::setup(d).mode;
    if (to == from && to == ColorMode::Duotone) {
        // Already duotone: edit the inks.
        ColorSetup s = Channels::setup(d);
        std::vector<DuotoneInk> inks = Channels::duotoneInks(s);
        if (ModeDialogs::duotone(this, inks)) {
            s.inks = inks;
            s.duotone = inks.empty() ? QColor(Qt::black) : inks.front().color;
            d->root()->colorSetup = std::make_shared<const ColorSetup>(s);
            d->refresh();
            d->commit("Duotone Options");
        }
        updateColorActions();
        return;
    }
    if (to == from) {
        updateColorActions();
        return;
    }
    QString why;
    switch (to) {
    case ColorMode::Indexed: {
        ModeDialogs::IndexedOptions o;
        if (!askFlatten(this, d) || !ModeDialogs::indexed(this, o))
            break;
        QApplication::setOverrideCursor(Qt::WaitCursor);
        Layer* bg = d->root()->children.front().get();
        ColorSetup s = Channels::setup(d);
        if (from == ColorMode::Bitmap || from == ColorMode::Duotone)
            Channels::applyModeLook(s, bg->image, bg->image.rect());
        const QImage flat = bg->image.convertToFormat(QImage::Format_ARGB32);
        s.palette = Channels::buildPalette(flat, o.palette, o.colors);
        bg->image = Channels::mapToPalette(flat, s.palette, o.dither).convertToFormat(QImage::Format_ARGB32_Premultiplied);
        s.mode = ColorMode::Indexed;
        d->root()->colorSetup = std::make_shared<const ColorSetup>(s);
        d->commit("Indexed Color");
        d->notifyChannelsChanged();
        QApplication::restoreOverrideCursor();
        break;
    }
    case ColorMode::Bitmap: {
        int method = 2;
        if (!askFlatten(this, d) || !ModeDialogs::bitmap(this, method))
            break;
        Layer* bg = d->root()->children.front().get();
        QImage& img = bg->image;
        const int w = img.width();
        std::vector<float> err(size_t(w) + 2, 0.f), next(size_t(w) + 2, 0.f);
        for (int y = 0; y < img.height(); ++y) {
            QRgb* l = reinterpret_cast<QRgb*>(img.scanLine(y));
            std::fill(next.begin(), next.end(), 0.f);
            for (int x = 0; x < w; ++x) {
                const QRgb u = qUnpremultiply(l[x]);
                float g = float(Channels::luminance(u));
                int v;
                if (method == 0) {
                    v = g >= 128 ? 255 : 0;
                } else if (method == 1) {
                    v = g > (bayer8(x, y) + 0.5f) * 4 ? 255 : 0;
                } else {
                    g += err[size_t(x + 1)];
                    v = g >= 128 ? 255 : 0;
                    const float e = g - v;
                    err[size_t(x + 2)] += e * 7 / 16;
                    next[size_t(x)] += e * 3 / 16;
                    next[size_t(x + 1)] += e * 5 / 16;
                    next[size_t(x + 2)] += e * 1 / 16;
                }
                l[x] = qPremultiply(qRgba(v, v, v, qAlpha(u)));
            }
            std::swap(err, next);
        }
        if (!Channels::convertMode(d, ColorMode::Bitmap, this, &why))
            QMessageBox::information(this, "PhotoEditorPlus", why);
        break;
    }
    case ColorMode::Duotone: {
        std::vector<DuotoneInk> inks;
        if (!ModeDialogs::duotone(this, inks))
            break;
        // The inks go in first so the conversion's history step includes them.
        ColorSetup s = Channels::setup(d);
        s.inks = inks;
        s.duotone = inks.empty() ? QColor(Qt::black) : inks.front().color;
        const auto before = d->root()->colorSetup;
        d->root()->colorSetup = std::make_shared<const ColorSetup>(s);
        if (!Channels::convertMode(d, ColorMode::Duotone, this, &why)) {
            d->root()->colorSetup = before;
            QMessageBox::information(this, "PhotoEditorPlus", why);
            break;
        }
        d->refresh();
        break;
    }
    case ColorMode::Grayscale:
        if ((from == ColorMode::RGB || from == ColorMode::CMYK || from == ColorMode::Lab || from == ColorMode::Indexed)
            && QMessageBox::question(this, "PhotoEditorPlus", "Discard color information?",
                                     QMessageBox::Ok | QMessageBox::Cancel, QMessageBox::Ok) != QMessageBox::Ok)
            break;
        if (!Channels::convertMode(d, to, this, &why))
            QMessageBox::information(this, "PhotoEditorPlus", why);
        break;
    default:
        if (!Channels::convertMode(d, to, this, &why))
            QMessageBox::information(this, "PhotoEditorPlus", why);
        break;
    }
    updateColorActions();
    updateWindowTitle();
    if (CanvasView* cv = currentView())
        updateTabTitle(cv);
}

void MainWindow::createColorEditActions(QMenu* edit)
{
    edit->addAction("Color Settings…", QKeySequence("Shift+Ctrl+K"), this, [this] {
        if (ColorDialogs::colorSettings(this))
            colorSettingsChanged();
    });
    m_docActions << edit->addAction("Assign Profile…", this, [this] { profileCommand(false); });
    m_docActions << edit->addAction("Convert to Profile…", this, [this] { profileCommand(true); });
}

void MainWindow::colorSettingsChanged()
{
    for (CanvasView* v : findChildren<CanvasView*>())
        v->viewport()->update();
    statusBar()->showMessage(QString("Working spaces: %1, %2")
                                 .arg(ColorProfiles::describe(ColorProfiles::workingRgb()),
                                      ColorProfiles::describe(ColorProfiles::workingCmyk())), 5000);
}

void MainWindow::profileCommand(bool convert)
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    ColorSetup s = Channels::setup(d);
    if (s.mode == ColorMode::Grayscale) {
        // Gray profiles: Assign changes how the saved grey numbers look, Convert keeps the look.
        QDialog dlg(this);
        dlg.setWindowTitle(convert ? "Convert to Profile" : "Assign Profile");
        auto* lay = new QVBoxLayout(&dlg);
        auto* info = new QLabel(convert ? "Keep how the image looks and save its grays for this gray profile."
                                        : "Show the image's gray numbers the way this gray profile describes them.", &dlg);
        info->setWordWrap(true);
        lay->addWidget(info);
        auto* box = new QComboBox(&dlg);
        box->addItem("None (gray numbers used as they are)", QString());
        int cur = 0;
        for (const ColorProfiles::Entry& e : ColorProfiles::list(ColorProfiles::Space::Gray)) {
            box->addItem(e.name, e.key);
            if (!s.grayIcc.isEmpty() && ColorProfiles::sameColors(ColorProfiles::data(e.key), s.grayIcc))
                cur = box->count() - 1;
        }
        box->setCurrentIndex(cur);
        lay->addWidget(box);
        auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
        connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
        connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
        lay->addWidget(bb);
        if (dlg.exec() != QDialog::Accepted)
            return;
        const QString key = box->currentData().toString();
        const QByteArray chosen = key.isEmpty() ? QByteArray() : ColorProfiles::data(key);
        if (!convert) {
            Channels::mapGray(d, s.grayIcc, false); // back to the grey numbers
            Channels::mapGray(d, chosen, true);     // shown through the new profile
        }
        s.grayIcc = chosen;
        d->root()->colorSetup = std::make_shared<const ColorSetup>(s);
        d->refresh();
        d->commit(convert ? "Convert to Profile" : "Assign Profile");
        statusBar()->showMessage(QString("Gray profile: %1").arg(chosen.isEmpty() ? QString("None") : ColorProfiles::describe(chosen)), 4000);
        return;
    }
    if (s.mode != ColorMode::RGB && s.mode != ColorMode::CMYK) {
        QMessageBox::information(this, "PhotoEditorPlus", QString("%1 only works on RGB, CMYK and Grayscale documents.")
                                                              .arg(convert ? "Convert to Profile" : "Assign Profile"));
        return;
    }
    if (!convert) {
        QByteArray chosen;
        if (s.mode == ColorMode::CMYK) {
            // The ink amounts stay, another press prints them: the pixels show the new result.
            const QByteArray old = s.cmykIcc.isEmpty() ? ColorProfiles::workingCmyk() : s.cmykIcc;
            if (!ColorDialogs::assignProfile(this, old, chosen, nullptr) || chosen.isEmpty() || chosen == old)
                return;
            QApplication::setOverrideCursor(Qt::WaitCursor);
            Channels::reprint(d, old, chosen);
            QApplication::restoreOverrideCursor();
            s.cmykIcc = chosen;
            d->root()->colorSetup = std::make_shared<const ColorSetup>(s);
            d->refresh();
            d->commit("Assign Profile");
            statusBar()->showMessage(QString("Profile: %1").arg(ColorProfiles::describe(chosen)), 4000);
            return;
        }
        if (!ColorDialogs::assignProfile(this, s.icc, chosen, nullptr))
            return;
        s.icc = chosen;
        d->root()->colorSetup = std::make_shared<const ColorSetup>(s);
        d->refresh();
        d->commit("Assign Profile");
        statusBar()->showMessage(QString("Profile: %1").arg(Channels::profileName(chosen)), 4000);
        return;
    }
    const QByteArray source = s.mode == ColorMode::CMYK
                                  ? (s.cmykIcc.isEmpty() ? ColorProfiles::workingCmyk() : s.cmykIcc) : s.icc;
    ColorDialogs::Conversion c;
    if (!ColorDialogs::convertProfile(this, source, c))
        return;
    if (c.flatten && d->root()->children.size() > 1) {
        d->flatten();
    }
    QApplication::setOverrideCursor(Qt::WaitCursor);
    if (c.toCmyk) {
        QString why;
        if (s.mode == ColorMode::CMYK) {
            // CMYK -> another CMYK: the sRGB pixels go through the new press.
            const auto ink = ColorProfiles::cmyk(c.destination);
            ImageOps::forEachLayer(d->root(), [&ink](Layer* l) {
                if (l->isGroup || l->image.isNull() || l->isSpecial())
                    return;
                for (int y = 0; y < l->image.height(); ++y) {
                    QRgb* line = reinterpret_cast<QRgb*>(l->image.scanLine(y));
                    for (int x = 0; x < l->image.width(); ++x) {
                        if (!qAlpha(line[x]))
                            continue;
                        const QRgb u = qUnpremultiply(line[x]);
                        int cc, m, yy, k;
                        ink->toCmyk(qRed(u), qGreen(u), qBlue(u), cc, m, yy, k);
                        const QRgb q = ink->toRgb(cc, m, yy, k);
                        line[x] = qPremultiply(qRgba(qRed(q), qGreen(q), qBlue(q), qAlpha(u)));
                    }
                }
            });
            s.cmykIcc = c.destination == ColorProfiles::workingCmyk() && c.destination == ColorProfiles::builtinCmyk() ? QByteArray() : c.destination;
            d->root()->colorSetup = std::make_shared<const ColorSetup>(s);
            d->refresh();
            d->commit("Convert to Profile");
        } else if (!Channels::convertMode(d, ColorMode::CMYK, this, &why, c.destination)) {
            QApplication::restoreOverrideCursor();
            QMessageBox::information(this, "PhotoEditorPlus", why);
            return;
        }
    } else {
        if (s.mode == ColorMode::CMYK) {
            QString why;
            Channels::convertMode(d, ColorMode::RGB, this, &why);
            s = Channels::setup(d);
        }
        Channels::convertPixels(d, s.icc, c.destination, c.intent, c.blackPoint ? 1 : 0);
        s.icc = c.destination;
        d->root()->colorSetup = std::make_shared<const ColorSetup>(s);
        d->refresh();
        d->commit("Convert to Profile");
    }
    QApplication::restoreOverrideCursor();
    d->notifyChannelsChanged();
    updateColorActions();
    updateWindowTitle();
    statusBar()->showMessage(QString("Converted to %1").arg(Channels::profileName(c.destination)), 4000);
}

void MainWindow::askAboutProfile(Document* d)
{
    const int q = d->property("pepProfileQuestion").toInt();
    d->setProperty("pepProfileQuestion", QVariant());
    if (!q || m_quietOpen > 0 || ActionManager::get().playing())
        return;
    ColorSetup s = Channels::setup(d);
    const QString name = d->displayName();
    if (q == 1) {
        const QByteArray embedded = s.icc;
        const int choice = ColorDialogs::mismatch(this, name, embedded);
        if (choice == 1) {
            const QByteArray working = ColorProfiles::workingRgb();
            QApplication::setOverrideCursor(Qt::WaitCursor);
            Channels::convertPixels(d, embedded, working);
            QApplication::restoreOverrideCursor();
            s.icc = working;
        } else if (choice == 2) {
            s.icc.clear();
        } else {
            return;
        }
    } else {
        const int choice = ColorDialogs::missing(this, name);
        const QByteArray working = ColorProfiles::workingRgb();
        if (choice == 1) {
            s.icc = working;
        } else if (choice == 2) {
            QApplication::setOverrideCursor(Qt::WaitCursor);
            Channels::convertPixels(d, QByteArray(), working);
            QApplication::restoreOverrideCursor();
            s.icc = working;
        } else {
            return;
        }
    }
    d->root()->colorSetup = std::make_shared<const ColorSetup>(s);
    d->refresh();
    d->resetHistory("Open");
}

void MainWindow::createProofActions(QMenu* view)
{
    QMenu* setup = view->addMenu("Proof Setup");
    connect(setup, &QMenu::aboutToShow, this, [this, setup] {
        setup->clear();
        CanvasView* v = currentView();
        const QByteArray current = v ? v->proofProfile() : QByteArray();
        auto* group = new QActionGroup(setup);
        QAction* working = setup->addAction("Working CMYK - " + ColorProfiles::describe(ColorProfiles::workingCmyk()));
        working->setCheckable(true);
        working->setChecked(current.isEmpty());
        group->addAction(working);
        connect(working, &QAction::triggered, this, [this] {
            if (auto* cv = currentView())
                cv->setProofProfile(QByteArray());
        });
        setup->addSeparator();
        for (const ColorProfiles::Entry& e : ColorProfiles::list(ColorProfiles::Space::Cmyk)) {
            QAction* a = setup->addAction(e.name);
            a->setCheckable(true);
            const QByteArray bytes = ColorProfiles::data(e.key);
            a->setChecked(!current.isEmpty() && current == bytes);
            group->addAction(a);
            connect(a, &QAction::triggered, this, [this, bytes] {
                if (auto* cv = currentView()) {
                    cv->setProofProfile(bytes);
                    if (!cv->proofColors()) {
                        cv->setProofColors(true);
                        updateColorActions();
                    }
                }
            });
        }
        setup->addSeparator();
        setup->addAction("Load Profiles…", this, [this] {
            if (ColorDialogs::colorSettings(this))
                colorSettingsChanged();
        });
    });
    setup->addAction("Working CMYK"); // replaced when the menu opens
    m_proofAction = view->addAction("Proof Colors", QKeySequence("Ctrl+Y"), this, [this](bool on) {
        if (auto* v = currentView())
            v->setProofColors(on);
    });
    m_proofAction->setCheckable(true);
    m_gamutAction = view->addAction("Gamut Warning", QKeySequence("Shift+Ctrl+Y"), this, [this](bool on) {
        if (auto* v = currentView())
            v->setGamutWarning(on);
    });
    m_gamutAction->setCheckable(true);
    m_docActions << m_proofAction << m_gamutAction;
    connect(view, &QMenu::aboutToShow, this, &MainWindow::updateColorActions);
}

void MainWindow::createChannelSelectActions(QMenu* select)
{
    m_docActions << select->addAction("Load Selection…", this, [this] {
        CanvasView* v = currentView();
        if (!v)
            return;
        Document* d = v->document();
        const auto& alphas = Channels::list(d).list;
        QStringList sources;
        for (const AlphaChannel& c : alphas)
            sources << c.name;
        sources << "Layer Transparency";
        ModeDialogs::LoadSelectionOptions o;
        if (!ModeDialogs::loadSelection(this, sources, d->hasSelection(), o))
            return;
        QImage mask(d->size(), QImage::Format_Grayscale8);
        if (o.channel < int(alphas.size())) {
            mask = alphas[size_t(o.channel)].image.copy();
        } else {
            mask.fill(0);
            if (Layer* l = d->activeLayer(); l && !l->image.isNull()) {
                for (int y = 0; y < mask.height(); ++y) {
                    uchar* m = mask.scanLine(y);
                    const int ly = y - l->offset.y();
                    if (ly < 0 || ly >= l->image.height())
                        continue;
                    const QRgb* s = reinterpret_cast<const QRgb*>(l->image.constScanLine(ly));
                    for (int x = 0; x < mask.width(); ++x) {
                        const int lx = x - l->offset.x();
                        if (lx >= 0 && lx < l->image.width())
                            m[x] = uchar(qAlpha(s[lx]));
                    }
                }
            }
        }
        if (o.invert)
            mask.invertPixels();
        if (o.op != 0 && d->hasSelection()) {
            const QImage& cur = d->selection();
            for (int y = 0; y < mask.height(); ++y) {
                const uchar* a = cur.constScanLine(y);
                uchar* b = mask.scanLine(y);
                for (int x = 0; x < mask.width(); ++x)
                    b[x] = uchar(o.op == 1 ? std::max(a[x], b[x]) : o.op == 2 ? a[x] * (255 - b[x]) / 255 : a[x] * b[x] / 255);
            }
        }
        d->setSelection(mask, "Load Selection");
    });
    m_docActions << select->addAction("Save Selection…", this, [this] {
        CanvasView* v = currentView();
        if (!v)
            return;
        Document* d = v->document();
        if (!d->hasSelection()) {
            statusBar()->showMessage("Make a selection first.", 3000);
            return;
        }
        ChannelList l = Channels::list(d);
        QStringList names;
        for (const AlphaChannel& c : l.list)
            names << c.name;
        ModeDialogs::SaveSelectionOptions o;
        if (!ModeDialogs::saveSelection(this, names, o))
            return;
        const QImage& sel = d->selection();
        if (o.channel < 0) {
            AlphaChannel c;
            c.name = o.name.isEmpty() ? QString("Alpha %1").arg(l.list.size() + 1) : o.name;
            c.image = sel.copy();
            l.list.push_back(c);
        } else {
            QImage& img = l.list[size_t(o.channel)].image;
            for (int y = 0; y < img.height(); ++y) {
                const uchar* a = sel.constScanLine(y);
                uchar* b = img.scanLine(y);
                for (int x = 0; x < img.width(); ++x)
                    b[x] = uchar(o.op == 0 ? a[x] : o.op == 1 ? std::max(a[x], b[x]) : o.op == 2 ? b[x] * (255 - a[x]) / 255 : a[x] * b[x] / 255);
            }
        }
        Channels::setList(d, l);
        d->commit("Save Selection");
    });
}

void MainWindow::createChannelsDock(const std::function<QDockWidget*(const QString&, const QString&, QWidget*)>& makeDock)
{
    m_channels = new ChannelsPanel(this);
    m_channelsDock = makeDock("Channels", "ChannelsDock", m_channels);
    // Ctrl+2 composite, Ctrl+3.. colour channels and then alpha channels (like the familiar editor).
    for (int k = 2; k <= 9; ++k) {
        auto* a = new QAction(this);
        a->setShortcut(QKeySequence(QString("Ctrl+%1").arg(k)));
        a->setShortcutContext(Qt::ApplicationShortcut);
        connect(a, &QAction::triggered, this, [this, k] {
            CanvasView* v = currentView();
            if (!v)
                return;
            Document* d = v->document();
            const int nc = Channels::colorChannelNames(Channels::setup(d).mode).size();
            const int na = int(Channels::list(d).list.size());
            int c;
            if (nc == 1)
                c = k == 2 ? Channels::kComposite : (k - 3 < na ? Channels::kAlphaBase + k - 3 : -2);
            else if (k == 2)
                c = Channels::kComposite;
            else if (k - 3 < nc)
                c = k - 3;
            else
                c = k - 3 - nc < na ? Channels::kAlphaBase + k - 3 - nc : -2;
            if (c != -2)
                d->setActiveChannel(c);
        });
        addAction(a);
    }
}

void MainWindow::createAutoActions(QMenu* image)
{
    m_docActions << image->addAction("Auto Tone", QKeySequence("Shift+Ctrl+L"), this, [this] { autoAdjust(0); });
    m_docActions << image->addAction("Auto Contrast", QKeySequence("Alt+Shift+Ctrl+L"), this, [this] { autoAdjust(1); });
    m_docActions << image->addAction("Auto Color", QKeySequence("Shift+Ctrl+B"), this, [this] { autoAdjust(2); });
}

void MainWindow::autoAdjust(int which)
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    if (!AdjustmentDialog::canAdjust(d, this))
        return;
    const LayerPtr grey = ToolUtil::greyTarget(d); // a mask or an alpha channel
    Layer* l = grey ? grey.get() : d->activeLayer();
    // Histograms of the layer (red, green, blue, and all together).
    std::array<std::array<qint64, 256>, 4> hist{};
    qint64 n = 0;
    double sum[3] = {0, 0, 0};
    for (int y = 0; y < l->image.height(); ++y) {
        const QRgb* s = reinterpret_cast<const QRgb*>(l->image.constScanLine(y));
        for (int x = 0; x < l->image.width(); ++x) {
            if (qAlpha(s[x]) < 128)
                continue;
            const QRgb u = qUnpremultiply(s[x]);
            const int c[3] = {qRed(u), qGreen(u), qBlue(u)};
            for (int k = 0; k < 3; ++k) {
                ++hist[size_t(k)][size_t(c[k])];
                ++hist[3][size_t(c[k])];
                sum[k] += c[k];
            }
            ++n;
        }
    }
    if (n == 0)
        return;
    // Clip 0.1% at each end, like the familiar defaults.
    auto ends = [](const std::array<qint64, 256>& h, qint64 total, int& lo, int& hi) {
        const qint64 clip = std::max<qint64>(1, total / 1000);
        qint64 acc = 0;
        for (lo = 0; lo < 255; ++lo)
            if ((acc += h[size_t(lo)]) > clip)
                break;
        acc = 0;
        for (hi = 255; hi > 0; --hi)
            if ((acc += h[size_t(hi)]) > clip)
                break;
        if (hi <= lo)
            hi = std::min(255, lo + 1);
    };
    AdjustmentData a{AdjKind::Levels, Adjustments::defaults(AdjKind::Levels)};
    const char* keys[3] = {"r", "g", "b"};
    if (which == 1) {
        int lo, hi;
        ends(hist[3], n * 3, lo, hi);
        a.params["rgb"] = QJsonArray({lo, hi, 1.0, 0, 255});
    } else {
        const double meanAll = (sum[0] + sum[1] + sum[2]) / (3.0 * n);
        for (int k = 0; k < 3; ++k) {
            int lo, hi;
            ends(hist[size_t(k)], n, lo, hi);
            double gamma = 1.0;
            if (which == 2) {
                // Auto Color: also pull each channel's midtone towards neutral grey.
                const double mean = sum[k] / n;
                const double t = std::clamp((mean - lo) / double(hi - lo), 0.02, 0.98);
                const double target = std::clamp((meanAll - lo) / double(hi - lo), 0.02, 0.98);
                // Levels maps x to x^(1/gamma): pick gamma so this channel's mean lands on the overall mean.
                gamma = std::clamp(std::log(t) / std::log(target), 0.5, 2.0);
            }
            a.params[keys[k]] = QJsonArray({lo, hi, gamma, 0, 255});
        }
    }
    if (grey) {
        ToolUtil::setGreyTarget(d, Adjustments::apply(l->image, a, l, d));
    } else {
        l->image = Adjustments::apply(l->image, a, l, d);
        HighBit::adopt(l);
    }
    d->commit(which == 0 ? "Auto Tone" : which == 1 ? "Auto Contrast" : "Auto Color");
}
