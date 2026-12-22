// Edit > Paste Special and Layer > Matting.
#include "MainWindow.h"
#include <QVBoxLayout>
#include <QGridLayout>
#include <QDialogButtonBox>
#include <QCheckBox>
#include <QGroupBox>
#include <QRadioButton>

#include "CanvasView.h"
#include "Document.h"
#include "ImageOps.h"
#include "Layer.h"
#include "tools/Tool.h"
#include "dialogs/PerspectiveWarpDialog.h"

#include <QMessageBox>
#include <QPainter>

#include <QApplication>
#include <QClipboard>
#include <QInputDialog>
#include <QStatusBar>

#include <algorithm>
#include <cmath>
#include <deque>

void MainWindow::pasteSpecial(int kind)
{
    CanvasView* v = currentView();
    QImage img = QApplication::clipboard()->image();
    if (!v || img.isNull()) {
        statusBar()->showMessage("The clipboard doesn't contain an image.", 3000);
        return;
    }
    v->finishTool();
    Document* d = v->document();
    const QImage sel = d->hasSelection() ? d->selection().copy() : QImage();
    QPoint at = m_pasteOrigin;
    if (kind > 0 && !sel.isNull()) {
        // Into / outside a selection: centre the picture on it.
        const QRect b = d->selectionBounds();
        at = b.center() - QPoint(img.width() / 2, img.height() / 2);
    } else if (kind == 0 && img.size() != m_pasteSize) {
        at = (v->visibleImageRect().center() - QPointF(img.width() / 2.0, img.height() / 2.0)).toPoint();
    }
    if (!pasteColors(img, d))
        return;
    ImageOps::pasteAsLayer(d, img.convertToFormat(QImage::Format_ARGB32_Premultiplied), at);
    if (kind == 0 || sel.isNull())
        return;
    Layer* l = d->activeLayer();
    if (!l)
        return;
    l->mask = LayerMask();
    l->mask.image = sel;
    if (kind == 2)
        l->mask.image.invertPixels();
    d->commit(kind == 1 ? "Paste Into" : "Paste Outside");
}

void MainWindow::layerMatting(int kind)
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    Layer* l = d->activeLayer();
    if (!l || l->isGroup || l->isSpecial() || l->image.isNull()) {
        statusBar()->showMessage("Select a pixel layer first.", 3000);
        return;
    }
    if (kind == 3 && l->mask.isNull()) {
        statusBar()->showMessage("Color Decontaminate works on a layer with a layer mask (for example after Select and Mask).", 5000);
        return;
    }
    int width = 1;
    if (kind == 0 || kind == 3) {
        bool ok = false;
        width = kind == 0 ? QInputDialog::getInt(this, "Defringe", "Width (pixels):", 1, 1, 200, 1, &ok)
                          : QInputDialog::getInt(this, "Color Decontaminate", "Amount (%):", 100, 0, 100, 1, &ok);
        if (!ok)
            return;
    }
    QImage img = l->image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const int w = img.width(), h = img.height();
    if (kind == 1 || kind == 2) {
        // The edge was blended with black or white: take that colour back out.
        for (int y = 0; y < h; ++y) {
            QRgb* o = reinterpret_cast<QRgb*>(img.scanLine(y));
            for (int x = 0; x < w; ++x) {
                const int a = qAlpha(o[x]);
                if (a == 0 || a == 255)
                    continue;
                const double af = a / 255.0;
                auto fix = [&](int pre) {
                    const double c = pre / 255.0 / af; // colour as seen
                    double f = kind == 1 ? c / af : (c - (1 - af)) / af;
                    f = std::clamp(f, 0.0, 1.0);
                    return int(std::round(f * af * 255));
                };
                o[x] = qRgba(fix(qRed(o[x])), fix(qGreen(o[x])), fix(qBlue(o[x])), a);
            }
        }
    } else {
        // Defringe / decontaminate: edge pixels take the colour of the nearest solid pixel inside.
        std::vector<float> alpha(size_t(w) * h);
        const LayerMask baked = l->mask.baked();
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const float a = qAlpha(img.pixel(x, y)) / 255.f;
                alpha[size_t(y) * w + x] = kind == 3 ? a * baked.valueAt(x + l->offset.x(), y + l->offset.y()) / 255.f : a;
            }
        const int maxDist = kind == 0 ? width : 64;
        std::vector<int> src(size_t(w) * h, -1), dist(size_t(w) * h, INT32_MAX);
        std::deque<int> queue;
        for (int i = 0; i < w * h; ++i)
            if (alpha[size_t(i)] >= 0.98f) {
                src[size_t(i)] = i;
                dist[size_t(i)] = 0;
                queue.push_back(i);
            }
        while (!queue.empty()) {
            const int i = queue.front();
            queue.pop_front();
            if (dist[size_t(i)] >= maxDist)
                continue;
            const int x = i % w, y = i / w;
            const int nb[4] = {x > 0 ? i - 1 : -1, x < w - 1 ? i + 1 : -1, y > 0 ? i - w : -1, y < h - 1 ? i + w : -1};
            for (int n : nb)
                if (n >= 0 && dist[size_t(n)] == INT32_MAX) {
                    dist[size_t(n)] = dist[size_t(i)] + 1;
                    src[size_t(n)] = src[size_t(i)];
                    queue.push_back(n);
                }
        }
        const double amount = kind == 3 ? width / 100.0 : 1.0;
        const QImage orig = img.copy();
        for (int y = 0; y < h; ++y) {
            QRgb* o = reinterpret_cast<QRgb*>(img.scanLine(y));
            for (int x = 0; x < w; ++x) {
                const int i = y * w + x;
                const int a = qAlpha(o[x]);
                if (a == 0 || alpha[size_t(i)] >= 0.98f || src[size_t(i)] < 0)
                    continue;
                const QRgb s = qUnpremultiply(orig.pixel(src[size_t(i)] % w, src[size_t(i)] / w));
                const QRgb c = qUnpremultiply(o[x]);
                auto mix = [amount](int from, int to) { return int(std::round(from + (to - from) * amount)); };
                o[x] = qPremultiply(qRgba(mix(qRed(c), qRed(s)), mix(qGreen(c), qGreen(s)), mix(qBlue(c), qBlue(s)), a));
            }
        }
    }
    l->image = img;
    static const char* names[] = {"Defringe", "Remove Black Matte", "Remove White Matte", "Color Decontaminate"};
    d->commit(names[kind]);
}

void MainWindow::perspectiveWarp()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    Layer* l = d->activeLayer();
    if (!l || l->isGroup || l->isSpecial() || l->smart || l->text || l->shape) {
        QMessageBox::information(this, "Perspective Warp", "Select a pixel layer (rasterize type, shapes and smart objects first).");
        return;
    }
    const QRect area = l->bounds().united(QRect(QPoint(), d->size()));
    QImage img(area.size(), QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    {
        QPainter p(&img);
        p.drawImage(l->offset - area.topLeft(), l->image);
    }
    PerspectiveWarpDialog dlg(img, this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    l->image = dlg.result();
    l->offset = area.topLeft();
    d->commit("Perspective Warp");
}

// Image > Trim: cuts away empty (transparent) or plain-coloured edges of the whole picture.
void MainWindow::trimDocument(Document* d)
{
    QDialog dlg(this);
    dlg.setWindowTitle("Trim");
    auto* lay = new QVBoxLayout(&dlg);
    auto* basedBox = new QGroupBox("Based On", &dlg);
    auto* bl = new QVBoxLayout(basedBox);
    auto* transparent = new QRadioButton("Transparent Pixels", basedBox);
    auto* topLeft = new QRadioButton("Top Left Pixel Color", basedBox);
    auto* bottomRight = new QRadioButton("Bottom Right Pixel Color", basedBox);
    bl->addWidget(transparent);
    bl->addWidget(topLeft);
    bl->addWidget(bottomRight);
    const QImage& img = d->image();
    const bool anyClear = d->hasAlpha();
    transparent->setEnabled(anyClear);
    (anyClear ? transparent : topLeft)->setChecked(true);
    auto* awayBox = new QGroupBox("Trim Away", &dlg);
    auto* al = new QGridLayout(awayBox);
    auto* top = new QCheckBox("Top", awayBox);
    auto* bottom = new QCheckBox("Bottom", awayBox);
    auto* left = new QCheckBox("Left", awayBox);
    auto* right = new QCheckBox("Right", awayBox);
    for (QCheckBox* c : {top, bottom, left, right})
        c->setChecked(true);
    al->addWidget(top, 0, 0);
    al->addWidget(left, 0, 1);
    al->addWidget(bottom, 1, 0);
    al->addWidget(right, 1, 1);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    lay->addWidget(basedBox);
    lay->addWidget(awayBox);
    lay->addWidget(buttons);
    if (dlg.exec() != QDialog::Accepted || img.isNull())
        return;
    const int mode = transparent->isChecked() ? 0 : topLeft->isChecked() ? 1 : 2;
    const QRgb ref = mode == 1 ? img.pixel(0, 0) : img.pixel(img.width() - 1, img.height() - 1);
    auto empty = [&](int x, int y) {
        const QRgb p = img.pixel(x, y);
        return mode == 0 ? qAlpha(p) == 0 : p == ref;
    };
    QRect keep;
    for (int y = 0; y < img.height(); ++y)
        for (int x = 0; x < img.width(); ++x)
            if (!empty(x, y))
                keep |= QRect(x, y, 1, 1);
    if (keep.isEmpty()) {
        statusBar()->showMessage("Nothing would be left after trimming.", 4000);
        return;
    }
    QRect r = img.rect();
    if (top->isChecked())
        r.setTop(keep.top());
    if (bottom->isChecked())
        r.setBottom(keep.bottom());
    if (left->isChecked())
        r.setLeft(keep.left());
    if (right->isChecked())
        r.setRight(keep.right());
    if (r == img.rect()) {
        statusBar()->showMessage("There is nothing to trim.", 4000);
        return;
    }
    ImageOps::crop(d, r, true, m_settings.background, "Trim");
}
