// Image > Mode, Edit > Color Settings / profiles, View > Proof Colors, Select > Save / Load Selection,
// and the Channels panel.
#include "MainWindow.h"

#include "CanvasView.h"
#include "Channels.h"
#include "Document.h"
#include "Layer.h"
#include "dialogs/ModeDialogs.h"
#include "panels/ChannelsPanel.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QDockWidget>
#include <QMenu>
#include <QMessageBox>
#include <QStatusBar>

#include <algorithm>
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
    if (QMessageBox::question(parent, "PhotoEditorPlus", "Flatten image? This colour mode keeps a single layer.",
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
        a->setEnabled(false);
        a->setToolTip("Images are edited at 8 bits per channel. 16 and 32-bit files open converted to 8 bits.");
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
        ColorSetup s = Channels::setup(d);
        QColor ink = s.duotone;
        if (!ModeDialogs::duotone(this, ink))
            break;
        if (!Channels::convertMode(d, ColorMode::Duotone, this, &why)) {
            QMessageBox::information(this, "PhotoEditorPlus", why);
            break;
        }
        s = Channels::setup(d);
        s.duotone = ink;
        d->root()->colorSetup = std::make_shared<const ColorSetup>(s);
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
    edit->addAction("Color Settings…", QKeySequence("Shift+Ctrl+K"), this, [this] { ModeDialogs::colorSettings(this); });
    m_docActions << edit->addAction("Assign Profile…", this, [this] { profileCommand(false); });
    m_docActions << edit->addAction("Convert to Profile…", this, [this] { profileCommand(true); });
}

void MainWindow::profileCommand(bool convert)
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    ColorSetup s = Channels::setup(d);
    QByteArray chosen;
    bool cmyk = false;
    if (!ModeDialogs::profile(this, convert, s.icc, chosen, &cmyk))
        return;
    if (cmyk) {
        changeMode(int(ColorMode::CMYK));
        return;
    }
    if (convert) {
        QApplication::setOverrideCursor(Qt::WaitCursor);
        Channels::convertPixels(d, s.icc, chosen);
        QApplication::restoreOverrideCursor();
    }
    s.icc = chosen;
    d->root()->colorSetup = std::make_shared<const ColorSetup>(s);
    d->refresh();
    d->commit(convert ? "Convert to Profile" : "Assign Profile");
    statusBar()->showMessage(QString("Profile: %1").arg(Channels::profileName(chosen)), 4000);
}

void MainWindow::createProofActions(QMenu* view)
{
    QMenu* setup = view->addMenu("Proof Setup");
    QAction* cmyk = setup->addAction("Working CMYK");
    cmyk->setCheckable(true);
    cmyk->setChecked(true);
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
