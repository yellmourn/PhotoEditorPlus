// Edit > Content-Aware Fill, Edit > Fill (Content-Aware) and Edit > Content-Aware Scale.
#include "MainWindow.h"
#include "CanvasView.h"
#include "Channels.h"
#include "ContentAware.h"
#include "Document.h"
#include "ImageOps.h"
#include "Layer.h"
#include "dialogs/PhotoSelectDialogs.h"
#include "tools/Tool.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPainter>
#include <QSpinBox>
#include <QStatusBar>
#include <QTimer>
#include <QVBoxLayout>

namespace {

bool caPixelLayer(QWidget* parent, Document* d, const QString& title)
{
    Layer* l = d->activeLayer();
    if (!l || l->isGroup || l->isSpecial() || l->text || l->shape || l->smart) {
        QMessageBox::information(parent, title,
                                 "Select a pixel layer first (type, shape and smart object layers need to be rasterized).");
        return false;
    }
    return true;
}

struct CaFillSettings {
    int sampling = 0;   // 0 auto, 1 rectangle around the selection, 2 whole image
    int patch = 7;
    bool adapt = true;
    unsigned seed = 1;
};

// Fills the selected area of `src` (positioned at `offset` in the document). Returns null on failure.
QImage caFill(const QImage& src, const QPoint& offset, const QImage& docSel, const CaFillSettings& s)
{
    const QRect lr(offset, src.size());
    const QImage hole = ContentAware::maskForLayer(docSel, lr);
    QImage allowed;
    if (s.sampling == 1) {
        QRect b;
        for (int y = 0; y < hole.height(); ++y) {
            const uchar* m = hole.constScanLine(y);
            for (int x = 0; x < hole.width(); ++x)
                if (m[x])
                    b |= QRect(x, y, 1, 1);
        }
        const int m = std::max(24, std::max(b.width(), b.height()) / 2);
        allowed = QImage(hole.size(), QImage::Format_Grayscale8);
        allowed.fill(0);
        QPainter p(&allowed);
        p.fillRect(b.adjusted(-m, -m, m, m), Qt::white);
    }
    ContentAware::FillOptions o;
    o.patch = s.patch;
    o.colorAdapt = s.adapt;
    o.wholeLayer = s.sampling == 2;
    o.seed = s.seed;
    return ContentAware::fill(src, hole, allowed, o);
}

} // namespace

// Used by Edit > Fill with Contents: Content-Aware.
bool MainWindow::contentAwareFillLayer(Document* d, Layer* layer, double opacity, bool adapt)
{
    if (!d->hasSelection()) {
        QMessageBox::information(this, "Fill", "Content-Aware fill needs a selection around what should be replaced.");
        return false;
    }
    ToolUtil::ensureCoversCanvas(layer, d->size());
    CaFillSettings s;
    s.adapt = adapt;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    QImage out = caFill(layer->image, layer->offset, d->selection(), s);
    QApplication::restoreOverrideCursor();
    if (out.isNull()) {
        QMessageBox::information(this, "Fill", "There isn't enough of the picture outside the selection to fill it from.");
        return false;
    }
    if (opacity < 0.999) {
        // Blend with what was there.
        QPainter p(&out);
        p.setOpacity(1 - opacity);
        p.drawImage(0, 0, layer->image);
    }
    layer->image = out;
    d->refresh();
    return true;
}

void MainWindow::contentAwareFillDialog()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    if (!caPixelLayer(this, d, "Content-Aware Fill"))
        return;
    if (!d->hasSelection()) {
        QMessageBox::information(this, "Content-Aware Fill",
                                 "Select what you want to remove first (a loose selection around it works best).");
        return;
    }
    Layer* l = d->activeLayer();
    const QImage sel = d->selection().convertToFormat(QImage::Format_Grayscale8);
    // The layer's pixels over the whole canvas.
    QImage own(d->size(), QImage::Format_ARGB32_Premultiplied);
    own.fill(Qt::transparent);
    {
        QPainter p(&own);
        p.drawImage(l->offset, l->image);
    }
    ContentFillDialog dlg(own, d->composite8().convertToFormat(QImage::Format_ARGB32_Premultiplied), sel, this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    const QImage filled = dlg.result();
    if (filled.isNull()) {
        QMessageBox::information(this, "Content-Aware Fill", "There isn't enough of the picture to copy from. Try a larger sampling area.");
        return;
    }
    // Only the filled pixels, and where they are.
    QImage only(d->size(), QImage::Format_ARGB32_Premultiplied);
    only.fill(Qt::transparent);
    QRect box;
    for (int y = 0; y < only.height(); ++y) {
        const QRgb* s = reinterpret_cast<const QRgb*>(filled.constScanLine(y));
        const uchar* m = sel.constScanLine(y);
        QRgb* o = reinterpret_cast<QRgb*>(only.scanLine(y));
        int first = -1, last = -1;
        for (int x = 0; x < only.width(); ++x)
            if (m[x]) {
                o[x] = qRgba(qRed(s[x]) * m[x] / 255, qGreen(s[x]) * m[x] / 255, qBlue(s[x]) * m[x] / 255, qAlpha(s[x]) * m[x] / 255);
                if (first < 0)
                    first = x;
                last = x;
            }
        if (first >= 0)
            box |= QRect(QPoint(first, y), QPoint(last, y));
    }
    if (dlg.output() == 1) {
        d->insertLayer(Layer::createPixelLayer(d->nextLayerName(), only.copy(box), box.topLeft()));
    } else {
        Layer* target = l;
        if (dlg.output() == 2) {
            LayerPtr copy = l->clone();
            copy->name = l->name + " copy";
            copy->isBackground = false;
            target = d->insertLayer(copy);
        }
        if (dlg.allLayers()) {
            ToolUtil::ensureCoversCanvas(target, d->size());
            QPainter p(&target->image);
            p.drawImage(-target->offset, only);
        } else {
            ToolUtil::ensureCoversCanvas(target, d->size());
            // `filled` already holds the blend at soft edges.
            for (int y = box.top(); y <= box.bottom(); ++y) {
                const QRgb* s = reinterpret_cast<const QRgb*>(filled.constScanLine(y));
                const uchar* m = sel.constScanLine(y);
                QRgb* o = reinterpret_cast<QRgb*>(target->image.scanLine(y - target->offset.y())) - target->offset.x();
                for (int x = box.left(); x <= box.right(); ++x)
                    if (m[x])
                        o[x] = s[x];
            }
        }
    }
    d->refresh();
    d->commit("Content-Aware Fill");
}

void MainWindow::contentAwareScaleDialog()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    if (!caPixelLayer(this, d, "Content-Aware Scale"))
        return;
    Layer* l = d->activeLayer();
    const QImage origImage = l->image;
    const QPoint origOffset = l->offset;
    const bool wasBackground = l->isBackground;
    const QString origName = l->name;
    // What gets scaled: the selection's pixels, or the whole layer content.
    QRect area;
    if (d->hasSelection())
        area = d->selectionBounds().intersected(QRect(origOffset, origImage.size()));
    else {
        for (int y = 0; y < origImage.height(); ++y) {
            const QRgb* s = reinterpret_cast<const QRgb*>(origImage.constScanLine(y));
            for (int x = 0; x < origImage.width(); ++x)
                if (qAlpha(s[x]))
                    area |= QRect(x, y, 1, 1);
        }
        area.translate(origOffset);
    }
    if (area.width() < 4 || area.height() < 4) {
        QMessageBox::information(this, "Content-Aware Scale", "There is nothing on this layer to scale.");
        return;
    }
    const QImage piece = origImage.copy(area.translated(-origOffset));

    QDialog dlg(this);
    dlg.setWindowTitle("Content-Aware Scale");
    auto* wBox = new QSpinBox(&dlg);
    auto* hBox = new QSpinBox(&dlg);
    for (QSpinBox* b : {wBox, hBox}) {
        b->setRange(5, 300);
        b->setValue(100);
        b->setSuffix("%");
    }
    auto* protect = new QComboBox(&dlg);
    protect->addItem("None");
    const ChannelList& cl = Channels::list(d);
    for (const AlphaChannel& ch : cl.list)
        protect->addItem(ch.name);
    protect->setToolTip("Areas that are white in this alpha channel are kept as they are");
    auto* skin = new QCheckBox("Protect Skin Tones", &dlg);
    auto* sizeLabel = new QLabel(&dlg);
    auto* preview = new QCheckBox("Preview", &dlg);
    preview->setChecked(true);
    auto* form = new QFormLayout;
    form->addRow(new QLabel("Changes the size while keeping the important parts in shape.", &dlg));
    form->addRow("Width:", wBox);
    form->addRow("Height:", hBox);
    form->addRow("", sizeLabel);
    form->addRow("Protect:", protect);
    form->addRow("", skin);
    form->addRow("", preview);
    auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(box, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(box, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    auto* lay = new QVBoxLayout(&dlg);
    lay->addLayout(form);
    lay->addWidget(box);

    auto target = [&] {
        return QSize(std::max(1, int(std::lround(area.width() * wBox->value() / 100.0))),
                     std::max(1, int(std::lround(area.height() * hBox->value() / 100.0))));
    };
    auto run = [&] {
        QImage prot;
        const int pi = protect->currentIndex() - 1;
        if (pi >= 0 && pi < int(cl.list.size()))
            prot = cl.list[size_t(pi)].image.copy(area);
        return ContentAware::scale(piece, target(), prot, skin->isChecked());
    };
    // Put the scaled piece back, centred on where it was.
    auto place = [&](const QImage& scaled) {
        QImage base(d->size(), QImage::Format_ARGB32_Premultiplied);
        Layer tmp;
        tmp.image = origImage;
        tmp.offset = origOffset;
        ToolUtil::ensureCoversCanvas(&tmp, d->size());
        base = tmp.image;
        const QRect a = area.translated(-tmp.offset);
        {
            QPainter p(&base);
            p.setCompositionMode(QPainter::CompositionMode_Clear);
            p.fillRect(a, Qt::transparent);
            p.setCompositionMode(QPainter::CompositionMode_SourceOver);
            const QPoint c = a.center() + QPoint(1, 1);
            p.drawImage(c - QPoint(scaled.width() / 2, scaled.height() / 2), scaled);
        }
        l->image = base;
        l->offset = tmp.offset;
        if (wasBackground) {
            l->isBackground = false;
            l->name = "Layer 0";
        }
        d->refresh();
    };
    QTimer timer;
    timer.setSingleShot(true);
    timer.setInterval(250);
    connect(&timer, &QTimer::timeout, &dlg, [&] {
        const QSize t = target();
        sizeLabel->setText(QString("%1 × %2 px").arg(t.width()).arg(t.height()));
        if (!preview->isChecked()) {
            l->image = origImage;
            l->offset = origOffset;
            d->refresh();
            return;
        }
        QApplication::setOverrideCursor(Qt::WaitCursor);
        place(run());
        QApplication::restoreOverrideCursor();
    });
    auto again = [&timer] { timer.start(); };
    connect(wBox, qOverload<int>(&QSpinBox::valueChanged), &dlg, again);
    connect(hBox, qOverload<int>(&QSpinBox::valueChanged), &dlg, again);
    connect(protect, &QComboBox::currentIndexChanged, &dlg, again);
    connect(skin, &QCheckBox::toggled, &dlg, again);
    connect(preview, &QCheckBox::toggled, &dlg, again);
    again();
    const int res = dlg.exec();
    timer.stop();
    if (res != QDialog::Accepted || target() == area.size()) {
        l->image = origImage;
        l->offset = origOffset;
        l->isBackground = wasBackground;
        l->name = origName;
        d->refresh();
        return;
    }
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const QImage scaled = run();
    place(scaled);
    if (d->hasSelection()) {
        // The selection becomes the scaled area.
        const QPoint c = area.center() + QPoint(1, 1);
        QImage s(d->size(), QImage::Format_Grayscale8);
        s.fill(0);
        QPainter p(&s);
        p.fillRect(QRect(c - QPoint(scaled.width() / 2, scaled.height() / 2), scaled.size()), Qt::white);
        p.end();
        d->setSelection(s, "Content-Aware Scale", false);
    }
    QApplication::restoreOverrideCursor();
    d->commit("Content-Aware Scale");
}
