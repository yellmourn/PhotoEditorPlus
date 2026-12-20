// Image › Apply Image, Image › Calculations, Image › Adjustments › Match Color.
#include "MainWindow.h"
#include "DocArea.h"

#include "CanvasView.h"
#include "Channels.h"
#include "Document.h"
#include "ImageCalc.h"
#include "ImageOps.h"
#include "Layer.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QSlider>
#include <QSpinBox>
#include <QStatusBar>
#include <QTimer>
#include <QVBoxLayout>

namespace {

// A source picker: document, layer, channel, invert.
struct SourceRow {
    QComboBox* doc = nullptr;
    QComboBox* layer = nullptr;
    QComboBox* channel = nullptr;
    QCheckBox* invert = nullptr;
    std::vector<Document*> docs;
    bool composite = true;

    Document* document() const { return doc->currentIndex() >= 0 && doc->currentIndex() < int(docs.size()) ? docs[size_t(doc->currentIndex())] : nullptr; }
    quint64 layerId() const { return layer->currentData().toULongLong(); }
    int channelId() const { return channel->currentData().toInt(); }

    void fillLayers()
    {
        layer->clear();
        channel->clear();
        Document* d = document();
        if (!d)
            return;
        layer->addItem("Merged", QVariant::fromValue<quint64>(0));
        std::vector<Layer*> list;
        ImageOps::forEachLayer(d->root(), [&](Layer* l) {
            if (!l->isGroup && !l->isSpecial())
                list.push_back(l);
        });
        for (auto it = list.rbegin(); it != list.rend(); ++it)
            layer->addItem((*it)->name, QVariant::fromValue<quint64>((*it)->id()));
        for (const ImageCalc::ChannelChoice& c : ImageCalc::channelsOf(d, composite))
            channel->addItem(c.name, c.id);
    }

    void build(QWidget* parent, QFormLayout* form, const std::vector<Document*>& list, Document* current, bool withComposite,
               const QString& title = {})
    {
        docs = list;
        composite = withComposite;
        doc = new QComboBox(parent);
        layer = new QComboBox(parent);
        channel = new QComboBox(parent);
        invert = new QCheckBox("Invert", parent);
        for (Document* d : docs)
            doc->addItem(d->displayName());
        const auto it = std::find(docs.begin(), docs.end(), current);
        doc->setCurrentIndex(it == docs.end() ? 0 : int(it - docs.begin()));
        if (!title.isEmpty())
            form->addRow(new QLabel("<b>" + title + "</b>", parent));
        form->addRow("Source:", doc);
        form->addRow("Layer:", layer);
        auto* row = new QHBoxLayout;
        row->addWidget(channel, 1);
        row->addWidget(invert);
        form->addRow("Channel:", row);
        fillLayers();
        QObject::connect(doc, &QComboBox::currentIndexChanged, parent, [this] { fillLayers(); });
    }
};

std::vector<Document*> sameSize(const std::vector<Document*>& all, const QSize& size)
{
    std::vector<Document*> out;
    for (Document* d : all)
        if (d->size() == size)
            out.push_back(d);
    return out;
}

} // namespace

std::vector<Document*> MainWindow::openDocuments() const
{
    std::vector<Document*> out;
    for (int i = 0; i < m_tabs->count(); ++i)
        if (auto* v = qobject_cast<CanvasView*>(m_tabs->widget(i)))
            out.push_back(v->document());
    return out;
}

void MainWindow::createCalcActions(QMenu* image)
{
    m_docActions << image->addAction("Apply Image…", this, [this] { applyImageDialog(); });
    m_docActions << image->addAction("Calculations…", this, [this] { calculationsDialog(); });
    {
        QMenu* vars = image->addMenu("Variables");
        m_docActions << vars->addAction("Data Sets…", this, [this] { variablesDialog(); });
        m_docActions << vars->menuAction();
    }
}

// Target of Apply Image / Match Color: the active pixel layer, made to cover the whole canvas.
static bool pixelTarget(QWidget* parent, Document* d, const QString& title)
{
    Layer* l = d->activeLayer();
    if (!l || l->isGroup || l->isSpecial() || l->text || l->shape || l->smart) {
        QMessageBox::information(parent, title, "Select a pixel layer first (type, shape and smart object layers need to be rasterized).");
        return false;
    }
    return true;
}

void MainWindow::applyImageDialog()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    const int alpha = d->editingAlpha();
    if (alpha < 0 && !pixelTarget(this, d, "Apply Image"))
        return;
    Layer* l = d->activeLayer();
    const QImage origImage = alpha < 0 ? l->image : QImage();
    const QPoint origOffset = alpha < 0 ? l->offset : QPoint();
    const ChannelList origChannels = Channels::list(d);

    QDialog dlg(this);
    dlg.setWindowTitle("Apply Image");
    auto* form = new QFormLayout;
    SourceRow src;
    src.build(&dlg, form, sameSize(openDocuments(), d->size()), d, true);
    form->addRow(new QLabel(QString("Target: <b>%1</b>").arg(alpha >= 0 ? origChannels.list[size_t(alpha)].name : l->name), &dlg));
    auto* mode = new QComboBox(&dlg);
    mode->addItems(ImageCalc::blendNames());
    mode->setCurrentIndex(2); // Multiply, the usual starting point
    auto* opacity = new QSpinBox(&dlg);
    opacity->setRange(0, 100);
    opacity->setValue(100);
    opacity->setSuffix(" %");
    auto* preserve = new QCheckBox("Preserve Transparency", &dlg);
    auto* scale = new QDoubleSpinBox(&dlg);
    scale->setRange(1, 2);
    scale->setDecimals(3);
    scale->setValue(1);
    auto* offset = new QSpinBox(&dlg);
    offset->setRange(-255, 255);
    form->addRow("Blending:", mode);
    form->addRow("Opacity:", opacity);
    form->addRow("", preserve);
    form->addRow("Scale (Add/Subtract):", scale);
    form->addRow("Offset (Add/Subtract):", offset);
    auto* useMask = new QCheckBox("Mask", &dlg);
    form->addRow("", useMask);
    auto* maskForm = new QFormLayout;
    SourceRow mask;
    mask.build(&dlg, maskForm, sameSize(openDocuments(), d->size()), d, false);
    auto* maskBox = new QGroupBox(&dlg);
    maskBox->setLayout(maskForm);
    maskBox->setVisible(false);
    auto* preview = new QCheckBox("Preview", &dlg);
    preview->setChecked(true);
    auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(box, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(box, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    auto* lay = new QVBoxLayout(&dlg);
    lay->addLayout(form);
    lay->addWidget(maskBox);
    lay->addWidget(preview);
    lay->addWidget(box);
    connect(useMask, &QCheckBox::toggled, maskBox, [maskBox, &dlg](bool on) {
        maskBox->setVisible(on);
        dlg.adjustSize();
    });

    auto restore = [&] {
        if (alpha < 0) {
            l->image = origImage;
            l->offset = origOffset;
        } else {
            Channels::setList(d, origChannels);
        }
    };
    auto run = [&] {
        restore();
        Document* sd = src.document();
        if (!sd)
            return;
        ImageCalc::Blend b;
        b.mode = mode->currentIndex();
        b.opacity = opacity->value() / 100.0;
        b.scale = scale->value();
        b.offset = offset->value();
        const bool gray = src.channelId() != ImageCalc::Composite;
        const QImage s = gray ? ImageCalc::channel(sd, src.layerId(), src.channelId(), src.invert->isChecked())
                              : [&] {
                                    QImage c = ImageCalc::layerPixels(sd, src.layerId());
                                    if (src.invert->isChecked())
                                        c.invertPixels(QImage::InvertRgb);
                                    return c;
                                }();
        QImage m;
        if (useMask->isChecked() && mask.document())
            m = ImageCalc::channel(mask.document(), mask.layerId(), mask.channelId(), mask.invert->isChecked());
        // Inside an active selection only.
        if (d->hasSelection()) {
            const QImage sel = d->selection();
            if (m.isNull())
                m = sel.copy();
            else
                for (int y = 0; y < m.height(); ++y) {
                    uchar* mm = m.scanLine(y);
                    const uchar* ss = sel.constScanLine(y);
                    for (int x = 0; x < m.width(); ++x)
                        mm[x] = uchar(mm[x] * ss[x] / 255);
                }
        }
        if (alpha >= 0) {
            ChannelList cl = origChannels;
            QImage t = cl.list[size_t(alpha)].image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
            ImageCalc::applyImage(t, QPoint(), s, gray, b, m, true);
            cl.list[size_t(alpha)].image = t.convertToFormat(QImage::Format_Grayscale8);
            Channels::setList(d, cl);
        } else {
            const QRect area = (origImage.isNull() ? QRect() : QRect(origOffset, origImage.size())).united(QRect(QPoint(), d->size()));
            QImage t(area.size(), QImage::Format_ARGB32_Premultiplied);
            t.fill(Qt::transparent);
            {
                QPainter p(&t);
                p.drawImage(origOffset - area.topLeft(), origImage);
            }
            ImageCalc::applyImage(t, area.topLeft(), s, gray, b, m, preserve->isChecked() || l->isBackground);
            l->image = t;
            l->offset = area.topLeft();
        }
    };
    QTimer timer;
    timer.setSingleShot(true);
    timer.setInterval(120);
    connect(&timer, &QTimer::timeout, &dlg, [&] {
        QApplication::setOverrideCursor(Qt::WaitCursor);
        if (preview->isChecked())
            run();
        else
            restore();
        d->refresh();
        QApplication::restoreOverrideCursor();
    });
    auto again = [&timer] { timer.start(); };
    for (QComboBox* c : {src.doc, src.layer, src.channel, mask.doc, mask.layer, mask.channel, mode})
        connect(c, &QComboBox::currentIndexChanged, &dlg, again);
    for (QCheckBox* c : {src.invert, mask.invert, preserve, useMask, preview})
        connect(c, &QCheckBox::toggled, &dlg, again);
    connect(opacity, qOverload<int>(&QSpinBox::valueChanged), &dlg, again);
    connect(offset, qOverload<int>(&QSpinBox::valueChanged), &dlg, again);
    connect(scale, qOverload<double>(&QDoubleSpinBox::valueChanged), &dlg, again);
    again();
    const int res = dlg.exec();
    timer.stop();
    if (res != QDialog::Accepted) {
        restore();
        d->refresh();
        return;
    }
    QApplication::setOverrideCursor(Qt::WaitCursor);
    run();
    QApplication::restoreOverrideCursor();
    d->refresh();
    d->commit("Apply Image");
}

void MainWindow::calculationsDialog()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    const std::vector<Document*> docs = sameSize(openDocuments(), d->size());

    QDialog dlg(this);
    dlg.setWindowTitle("Calculations");
    auto* form = new QFormLayout;
    SourceRow a, b;
    a.build(&dlg, form, docs, d, false, "Source 1");
    b.build(&dlg, form, docs, d, false, "Source 2");
    if (b.channel->count() > 1)
        b.channel->setCurrentIndex(1);
    auto* mode = new QComboBox(&dlg);
    mode->addItems(ImageCalc::blendNames());
    mode->setCurrentIndex(2);
    auto* opacity = new QSpinBox(&dlg);
    opacity->setRange(0, 100);
    opacity->setValue(100);
    opacity->setSuffix(" %");
    auto* scale = new QDoubleSpinBox(&dlg);
    scale->setRange(1, 2);
    scale->setDecimals(3);
    scale->setValue(1);
    auto* offset = new QSpinBox(&dlg);
    offset->setRange(-255, 255);
    auto* result = new QComboBox(&dlg);
    result->addItems({"New Channel", "Selection", "New Document"});
    form->addRow(new QLabel("<b>Blending</b>", &dlg));
    form->addRow("Blending:", mode);
    form->addRow("Opacity:", opacity);
    form->addRow("Scale (Add/Subtract):", scale);
    form->addRow("Offset (Add/Subtract):", offset);
    form->addRow("Result:", result);
    auto* thumb = new QLabel(&dlg);
    thumb->setFixedSize(240, 180);
    thumb->setAlignment(Qt::AlignCenter);
    thumb->setStyleSheet("background: #1e1e1e; border: 1px solid #444;");
    auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(box, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(box, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    auto* body = new QHBoxLayout;
    body->addLayout(form, 1);
    body->addWidget(thumb, 0, Qt::AlignTop);
    auto* lay = new QVBoxLayout(&dlg);
    lay->addLayout(body);
    lay->addWidget(box);

    auto compute = [&] {
        ImageCalc::Blend bl;
        bl.mode = mode->currentIndex();
        bl.opacity = opacity->value() / 100.0;
        bl.scale = scale->value();
        bl.offset = offset->value();
        if (!a.document() || !b.document())
            return QImage();
        const QImage ia = ImageCalc::channel(a.document(), a.layerId(), a.channelId(), a.invert->isChecked());
        const QImage ib = ImageCalc::channel(b.document(), b.layerId(), b.channelId(), b.invert->isChecked());
        return ImageCalc::calculate(ia, ib, bl, QImage());
    };
    auto refreshThumb = [&] {
        const QImage r = compute();
        thumb->setPixmap(r.isNull() ? QPixmap() : QPixmap::fromImage(r.scaled(thumb->size() - QSize(4, 4), Qt::KeepAspectRatio, Qt::SmoothTransformation)));
    };
    QTimer timer;
    timer.setSingleShot(true);
    timer.setInterval(120);
    connect(&timer, &QTimer::timeout, &dlg, refreshThumb);
    auto again = [&timer] { timer.start(); };
    for (QComboBox* c : {a.doc, a.layer, a.channel, b.doc, b.layer, b.channel, mode})
        connect(c, &QComboBox::currentIndexChanged, &dlg, again);
    for (QCheckBox* c : {a.invert, b.invert})
        connect(c, &QCheckBox::toggled, &dlg, again);
    connect(opacity, qOverload<int>(&QSpinBox::valueChanged), &dlg, again);
    connect(offset, qOverload<int>(&QSpinBox::valueChanged), &dlg, again);
    connect(scale, qOverload<double>(&QDoubleSpinBox::valueChanged), &dlg, again);
    refreshThumb();
    if (dlg.exec() != QDialog::Accepted)
        return;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const QImage r = compute();
    QApplication::restoreOverrideCursor();
    if (r.isNull())
        return;
    switch (result->currentIndex()) {
    case 0: {
        ChannelList cl = Channels::list(d);
        AlphaChannel ch;
        ch.name = QString("Alpha %1").arg(cl.list.size() + 1);
        ch.image = r;
        cl.list.push_back(ch);
        Channels::setList(d, cl);
        d->commit("Calculations");
        statusBar()->showMessage("The result is a new channel in the Channels panel.", 5000);
        break;
    }
    case 1:
        d->setSelection(r, "Calculations");
        break;
    default: {
        auto* nd = new Document(r.convertToFormat(QImage::Format_RGB32), this);
        nd->setUntitledName(QString("Untitled-%1").arg(++m_untitledCounter));
        ColorSetup cs;
        cs.mode = ColorMode::Grayscale;
        Channels::setSetup(nd, cs);
        addDocument(nd, true);
        break;
    }
    }
}

void MainWindow::matchColorDialog()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    if (!pixelTarget(this, d, "Match Color"))
        return;
    Layer* l = d->activeLayer();
    const QImage orig = l->image;
    const QImage targetSel = d->hasSelection() ? d->selection().copy(QRect(l->offset, orig.size())) : QImage();

    QDialog dlg(this);
    dlg.setWindowTitle("Match Color");
    auto slider = [&dlg](int lo, int hi, int val) {
        auto* s = new QSlider(Qt::Horizontal, &dlg);
        s->setRange(lo, hi);
        s->setValue(val);
        auto* n = new QSpinBox(&dlg);
        n->setRange(lo, hi);
        n->setValue(val);
        QObject::connect(s, &QSlider::valueChanged, n, &QSpinBox::setValue);
        QObject::connect(n, qOverload<int>(&QSpinBox::valueChanged), s, &QSlider::setValue);
        auto* row = new QHBoxLayout;
        row->addWidget(s, 1);
        row->addWidget(n);
        return std::make_pair(s, row);
    };
    auto [lum, lumRow] = slider(1, 200, 100);
    auto [inten, intRow] = slider(1, 200, 100);
    auto [fade, fadeRow] = slider(0, 100, 0);
    auto* neutral = new QCheckBox("Neutralize", &dlg);
    auto* ignoreSel = new QCheckBox("Ignore Selection when Applying Adjustment", &dlg);
    ignoreSel->setEnabled(d->hasSelection());
    auto* opts = new QFormLayout;
    opts->addRow(new QLabel(QString("Target: <b>%1</b> (%2)").arg(d->displayName(), l->name), &dlg));
    opts->addRow("Luminance:", lumRow);
    opts->addRow("Color Intensity:", intRow);
    opts->addRow("Fade:", fadeRow);
    opts->addRow("", neutral);
    opts->addRow("", ignoreSel);

    auto* stats = new QFormLayout;
    auto* useSrcSel = new QCheckBox("Use Selection in Source to Calculate Colors", &dlg);
    auto* useTgtSel = new QCheckBox("Use Selection in Target to Calculate Adjustment", &dlg);
    useTgtSel->setEnabled(d->hasSelection());
    useTgtSel->setChecked(d->hasSelection());
    stats->addRow("", useSrcSel);
    stats->addRow("", useTgtSel);
    const std::vector<Document*> docs = openDocuments();
    auto* srcDoc = new QComboBox(&dlg);
    srcDoc->addItem("None");
    for (Document* od : docs)
        srcDoc->addItem(od->displayName());
    auto* srcLayer = new QComboBox(&dlg);
    stats->addRow("Source:", srcDoc);
    stats->addRow("Layer:", srcLayer);
    auto fillLayers = [&] {
        srcLayer->clear();
        const int i = srcDoc->currentIndex() - 1;
        if (i < 0)
            return;
        srcLayer->addItem("Merged", QVariant::fromValue<quint64>(0));
        std::vector<Layer*> list;
        ImageOps::forEachLayer(docs[size_t(i)]->root(), [&](Layer* x) {
            if (!x->isGroup && !x->isSpecial())
                list.push_back(x);
        });
        for (auto it = list.rbegin(); it != list.rend(); ++it)
            srcLayer->addItem((*it)->name, QVariant::fromValue<quint64>((*it)->id()));
    };
    // The most likely source: another open document.
    for (size_t i = 0; i < docs.size(); ++i)
        if (docs[i] != d) {
            srcDoc->setCurrentIndex(int(i) + 1);
            break;
        }
    fillLayers();
    connect(srcDoc, &QComboBox::currentIndexChanged, &dlg, [&] { fillLayers(); });

    auto* imgBox = new QGroupBox("Image Options", &dlg);
    imgBox->setLayout(opts);
    auto* statBox = new QGroupBox("Image Statistics", &dlg);
    statBox->setLayout(stats);
    auto* preview = new QCheckBox("Preview", &dlg);
    preview->setChecked(true);
    auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(box, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(box, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    auto* lay = new QVBoxLayout(&dlg);
    lay->addWidget(imgBox);
    lay->addWidget(statBox);
    lay->addWidget(preview);
    lay->addWidget(box);

    auto run = [&] {
        ImageCalc::MatchOptions o;
        o.luminance = lum->value();
        o.intensity = inten->value();
        o.fade = fade->value();
        o.neutralize = neutral->isChecked();
        QImage source, sourceSel;
        const int i = srcDoc->currentIndex() - 1;
        if (i >= 0) {
            Document* sd = docs[size_t(i)];
            source = ImageCalc::layerPixels(sd, srcLayer->currentData().toULongLong());
            if (useSrcSel->isChecked() && sd->hasSelection())
                sourceSel = sd->selection();
        }
        QImage out = ImageCalc::matchColor(orig, useTgtSel->isChecked() ? targetSel : QImage(), source, sourceSel, o);
        // Only inside the selection, unless told to ignore it.
        if (!targetSel.isNull() && !ignoreSel->isChecked()) {
            const QImage o8 = orig.convertToFormat(QImage::Format_ARGB32_Premultiplied);
            for (int y = 0; y < out.height(); ++y) {
                QRgb* po = reinterpret_cast<QRgb*>(out.scanLine(y));
                const QRgb* pi = reinterpret_cast<const QRgb*>(o8.constScanLine(y));
                const uchar* m = targetSel.constScanLine(y);
                for (int x = 0; x < out.width(); ++x) {
                    const int w = m[x];
                    po[x] = qRgba((qRed(po[x]) * w + qRed(pi[x]) * (255 - w)) / 255, (qGreen(po[x]) * w + qGreen(pi[x]) * (255 - w)) / 255,
                                  (qBlue(po[x]) * w + qBlue(pi[x]) * (255 - w)) / 255, qAlpha(pi[x]));
                }
            }
        }
        return out;
    };
    QTimer timer;
    timer.setSingleShot(true);
    timer.setInterval(150);
    connect(&timer, &QTimer::timeout, &dlg, [&] {
        QApplication::setOverrideCursor(Qt::WaitCursor);
        l->image = preview->isChecked() ? run() : orig;
        d->refresh();
        QApplication::restoreOverrideCursor();
    });
    auto again = [&timer] { timer.start(); };
    for (QSlider* s : {lum, inten, fade})
        connect(s, &QSlider::valueChanged, &dlg, again);
    for (QCheckBox* c : {neutral, ignoreSel, useSrcSel, useTgtSel, preview})
        connect(c, &QCheckBox::toggled, &dlg, again);
    connect(srcDoc, &QComboBox::currentIndexChanged, &dlg, again);
    connect(srcLayer, &QComboBox::currentIndexChanged, &dlg, again);
    again();
    const int res = dlg.exec();
    timer.stop();
    if (res != QDialog::Accepted) {
        l->image = orig;
        d->refresh();
        return;
    }
    QApplication::setOverrideCursor(Qt::WaitCursor);
    l->image = run();
    QApplication::restoreOverrideCursor();
    d->refresh();
    d->commit("Match Color");
}
