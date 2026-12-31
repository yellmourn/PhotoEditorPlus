#include "Document.h"
#include "model/MaterialLayers.h"
#include "XcfFormat.h"
#include "formats/LayeredFiles.h"
#include "ExtraFormats.h"
#include "Audio.h"
#include "Video.h"
#include "HighBit.h"
#include "HdrFormats.h"
#include "UltraHdr.h"
#include "Clones.h"

#include "Animation.h"
#include "GifWriter.h"
#include "FileFormats.h"
#include "Preferences.h"

#include "Channels.h"
#include "ColorProfiles.h"
#include <QFile>
#include "Compositor.h"
#include "Adjustments.h"
#include "RawMath.h"
#include "PhotoInfo.h"
#include "PixelArt.h"
#include "BoxFormats.h"
#include "PsdFormat.h"
#include "SafeFile.h"
#include "formats/Jpeg2000.h"

#include <algorithm>
#include <numeric>
#include <QColorSpace>
#include <QFileInfo>
#include <QTime>
#include <QImageReader>
#include <QImageWriter>
#include <QPainter>
#include <QRandomGenerator>

#include <functional>
#include <utility>

static std::vector<int> pathOf(const Layer* layer);

Document::Document(const QSize& size, QObject* parent)
    : QObject(parent)
    , m_size(size)
    , m_root(Layer::createGroup("root"))
{
    m_root->blend = BlendMode::Normal;
    m_composite = QImage(size, QImage::Format_ARGB32_Premultiplied);
    m_composite.fill(Qt::transparent);
    m_liveTimer.setSingleShot(true);
    m_liveTimer.setInterval(350);
    connect(&m_liveTimer, &QTimer::timeout, this, [this] { refresh(); });
}

Document::Document(const QImage& image, QObject* parent)
    : Document(image.size(), parent)
{
    auto bg = Layer::createPixelLayer("Background", image);
    bg->isBackground = !image.hasAlphaChannel();
    if (!bg->isBackground)
        bg->name = "Layer 0";
    m_root->addChild(bg);
    m_active = bg.get();
    if (image.dotsPerMeterX() > 0)
        m_dpi = image.dotsPerMeterX() * 0.0254;
    refresh();
}

Document* Document::createBlank(int width, int height, const QColor& fill, double dpi,
                                const QString& name, QObject* parent)
{
    QImage img(width, height, QImage::Format_ARGB32_Premultiplied);
    if (img.isNull())
        return nullptr;
    img.fill(fill);
    auto* doc = new Document(QSize(width, height), parent);
    auto layer = Layer::createPixelLayer(fill.alpha() == 255 ? "Background" : "Layer 1", img);
    layer->isBackground = fill.alpha() == 255;
    doc->m_root->addChild(layer);
    doc->m_active = layer.get();
    doc->m_dpi = dpi;
    doc->m_untitledName = name;
    doc->refresh();
    return doc;
}

Document* Document::load(const QString& path, QString* errorMessage, QObject* parent)
{
    Document* doc = nullptr;
    const QString suffix = QFileInfo(path).suffix().toLower();
    if (suffix == "psd" || suffix == "psb") {
        doc = Psd::read(path, errorMessage, parent);
    } else if (suffix == "xcf" || Xcf::isXcf(path)) {
        doc = Xcf::read(path, errorMessage, parent); // GIMP image with layers
    } else if (LayeredFiles::handles(path)) {
        doc = LayeredFiles::read(path, errorMessage, parent); // Krita, Paint.NET, Clip Studio Paint, Affinity...
    } else if (suffix == "gif" && (doc = Anim::loadAnimatedGif(path, errorMessage, parent))) {
        // animated GIF: one layer and one Timeline frame per GIF frame
    } else if (suffix == "c4d") {
        if (errorMessage)
            *errorMessage = "Cinema 4D files can only be opened by Cinema 4D itself. In Cinema 4D, choose File > Export > FBX or glTF, and open that file here.";
        return nullptr;
    } else if (LayeredFiles::needsMissingHelper(suffix)) {
        if (errorMessage)
            *errorMessage = "The part of the program that reads this kind of file is missing. Please install PhotoEditorPlus again.";
        return nullptr;
    } else if (VideoIO::readableSuffixes().contains(suffix)) {
        // video: a video layer on a video timeline
        std::vector<QImage> frames;
        double fps = 30;
        if (!VideoIO::read(path, 900, 0, &frames, &fps, errorMessage))
            return nullptr;
        doc = new Document(frames.front(), parent);
        Layer* bg = doc->m_root->children.front().get();
        Video::addVideoLayer(doc, QFileInfo(path).completeBaseName(), frames, fps);
        doc->m_root->takeChild(bg);
        doc->setActiveLayer(doc->m_root->children.back().get());
        QJsonObject anim = *doc->m_root->anim;
        QJsonObject video = anim.value("video").toObject();
        video["dur"] = double(frames.size()) / fps;
        anim["video"] = video;
        doc->m_root->anim = std::make_shared<const QJsonObject>(anim);
        // The video's sound as an audio clip linked to the video layer.
        if (Audio::hasSound(path))
            Audio::add(doc, path, 0, doc->m_root->children.back()->id(), nullptr, false);
        Video::apply(doc);
    } else {
        QImage img;
        QString why;
        if (ExtraFormats::handles(suffix)) {
            // TGA, DDS, BLP, camera RAW, HEIC/AVIF, JPEG XR, SVG
            img = ExtraFormats::read(path, &why);
        } else {
            QImageReader reader(path);
            reader.setAutoTransform(true); // respect camera EXIF orientation
            img = reader.read();
            if (img.isNull()) {
                why = reader.errorString();
                QString why2;
                img = ExtraFormats::read(path, &why2); // e.g. Windows' own decoders
            }
        }
        if (img.isNull()) {
            if (errorMessage)
                *errorMessage = why;
            return nullptr;
        }
        QImage first = img;
        if (HighBit::isFloatImage(img) || img.depth() > 32) {
            // An opaque HDR / 16-bit picture becomes a Background layer like any other opaque file.
            const QImage probe = img.convertToFormat(QImage::Format_ARGB32);
            bool opaque = true;
            for (int y = 0; y < probe.height() && opaque; ++y) {
                const QRgb* l = reinterpret_cast<const QRgb*>(probe.constScanLine(y));
                for (int x = 0; x < probe.width(); ++x)
                    if (qAlpha(l[x]) != 255) {
                        opaque = false;
                        break;
                    }
            }
            if (opaque && img.hasAlphaChannel())
                first = probe.convertToFormat(QImage::Format_RGB32);
        }
        doc = new Document(first, parent);
        QByteArray grayIcc;
        if (img.format() == QImage::Format_Grayscale8 || img.format() == QImage::Format_Grayscale16) {
            ColorSetup cs;
            cs.mode = ColorMode::Grayscale;
            doc->m_root->colorSetup = std::make_shared<const ColorSetup>(cs);
            grayIcc = ColorProfiles::readEmbedded(path);
            if (grayIcc.isEmpty() && img.colorSpace().isValid())
                grayIcc = img.colorSpace().iccProfile();
        } else {
            QByteArray icc = ColorProfiles::readEmbedded(path);
            if (icc.isEmpty() && img.colorSpace().isValid())
                icc = img.colorSpace().iccProfile();
            if (ColorProfiles::spaceOf(icc) == ColorProfiles::Space::Rgb || icc.isEmpty())
                Channels::applyOpenPolicy(doc, icc);
        }
        const bool hdr = HdrFormats::handles(suffix) || HighBit::isFloatImage(img);
        if (hdr || img.depth() > 32 || img.format() == QImage::Format_Grayscale16) {
            // 16-bit PNG/TIFF: keep the 16-bit values. HDR files (EXR, Radiance, PFM, float TIFF): 32 bits.
            Layer* bg = doc->m_root->children.front().get();
            if (hdr) {
                const QImage deep = HdrFormats::handles(suffix) ? img : HdrFormats::fromLinearStraight(img);
                HighBit::setHi(bg, deep, 32);
            } else {
                HighBit::set16(bg, img.convertToFormat(QImage::Format_RGBA64_Premultiplied));
            }
            ColorSetup cs = Channels::setup(doc);
            cs.depth = hdr ? 32 : 16;
            doc->m_root->colorSetup = std::make_shared<const ColorSetup>(cs);
            doc->refresh();
        }
        if (ColorProfiles::spaceOf(grayIcc) == ColorProfiles::Space::Gray)
            Channels::applyGrayOpen(doc, grayIcc); // the file's gray profile: show its greys
        if (auto info = PhotoInfo::read(path); !info.empty()) {
            auto keep = std::make_shared<PsdKeep>();
            keep->resources = PhotoInfo::withoutGlowNotes(std::move(info));
            keep->docSize = doc->size();
            doc->m_root->psdKeep = keep;
        }
        if (suffix.startsWith("jp"))
            UltraHdr::keep(doc, path);
    }
    if (doc)
        doc->m_filePath = QFileInfo(path).absoluteFilePath();
    return doc;
}

QImage Document::composite8() const
{
    // The canvas picture may be shown brighter or darker (32-bit preview exposure); files never are.
    if (Channels::setup(this).depth == 32 && Compositor::viewExposure() != 0.f) {
        QImage img = Compositor::render(*m_root, m_size);
        if (m_root->colorSetup)
            Channels::applyModeLook(*m_root->colorSetup, img, img.rect());
        return img;
    }
    return m_composite;
}

bool Document::save(const QString& path, int jpegQuality, QString* errorMessage, bool asCopy)
{
    const QString suffix = QFileInfo(path).suffix().toLower();
    bool ok = false;

    m_saveNotes.clear();
    if (suffix == "psd" || suffix == "psb") {
        ok = Psd::write(*this, path, errorMessage);
    } else if (suffix == "xcf") {
        ok = Xcf::write(*this, path, errorMessage, &m_saveNotes);
    } else if (suffix == "gif") {
        // Every Timeline frame when there is an animation.
        std::vector<double> delays;
        const std::vector<QImage> frames = Anim::renderAll(this, &delays);
        Gif::Options opt;
        opt.loops = Anim::loops(this);
        ok = Gif::write(path, frames, delays, opt, errorMessage);
    } else if (HdrFormats::handles(suffix)) {
        // OpenEXR / Radiance / PFM: the full-range composite in linear light.
        const int bits = Channels::setup(this).depth;
        const QImage deep = bits == 32 ? Compositor::render32(*m_root, m_size)
                                       : Compositor::render16(*m_root, m_size).convertToFormat(QImage::Format_RGBA32FPx4_Premultiplied);
        ok = HdrFormats::write(HdrFormats::toLinearStraight(deep), path, errorMessage);
    } else if (suffix == "tga") {
        ok = FileFormats::writeTga(composite8(), path, errorMessage);
    } else if (suffix == "pdf") {
        if (hasPages()) {
            std::vector<int> all(static_cast<size_t>(Pages::count(this)));
            std::iota(all.begin(), all.end(), 0);
            ok = Pages::writePdf(this, path, all, Pages::Layout::Single, errorMessage);
        } else {
            ok = FileFormats::writePdf(composite8(), m_dpi, path, errorMessage);
        }
    } else {
        const bool boxed = BoxFormats::handles(suffix); // HEIC, AVIF, JPEG XL
        QImage out;
        int quality = -1;
        if (suffix == "jpg" || suffix == "jpeg") {
            // JPEG has no transparency: flatten onto white like other editors do.
            out = QImage(m_size, QImage::Format_RGB32);
            out.fill(Qt::white);
            QPainter p(&out);
            p.drawImage(0, 0, composite8());
            p.end();
            quality = jpegQuality;
        } else {
            out = composite8().convertToFormat(hasAlpha() ? QImage::Format_ARGB32 : QImage::Format_RGB32);
            if (suffix == "webp")
                quality = jpegQuality;
        }
        const ColorSetup& cs = Channels::setup(this);
        const bool deep = cs.depth >= 16 && (boxed || suffix == "png" || suffix == "jp2" || suffix == "tif" || suffix == "tiff")
                          && (cs.mode == ColorMode::RGB || cs.mode == ColorMode::Grayscale);
        if (deep && cs.depth == 32 && suffix != "png" && suffix != "jp2" && !boxed && QImageWriter::supportedImageFormats().contains("tiff")) {
            // 32-bit TIFF: linear floats, like other editors write them.
            out = HdrFormats::toLinearStraight(Compositor::render32(*m_root, m_size));
            if (!hasAlpha())
                out = out.convertToFormat(QImage::Format_RGBX32FPx4);
        } else if (deep) {
            // 16-bit document: save 16 bits per channel.
            out = Compositor::render16(*m_root, m_size).convertToFormat(hasAlpha() ? QImage::Format_RGBA64 : QImage::Format_RGBX64);
            if (cs.mode == ColorMode::Grayscale && !hasAlpha())
                out = out.convertToFormat(QImage::Format_Grayscale16);
        }
        if ((cs.mode == ColorMode::Grayscale || cs.mode == ColorMode::Bitmap) && !out.hasAlphaChannel() && !deep)
            out = out.convertToFormat(QImage::Format_Grayscale8);
        // Grayscale with a gray profile: save the profile's grey numbers and embed it.
        QByteArray icc = cs.icc;
        if (cs.mode == ColorMode::Grayscale) {
            icc.clear();
            const bool grayFile = out.format() == QImage::Format_Grayscale8 || out.format() == QImage::Format_Grayscale16;
            if (const auto lut = grayFile ? ColorProfiles::grayLut(cs.grayIcc) : nullptr) {
                for (int y = 0; y < out.height(); ++y) {
                    if (out.format() == QImage::Format_Grayscale8) {
                        uchar* l = out.scanLine(y);
                        for (int x = 0; x < out.width(); ++x)
                            l[x] = lut->toDevice[l[x]];
                    } else {
                        quint16* l = reinterpret_cast<quint16*>(out.scanLine(y));
                        for (int x = 0; x < out.width(); ++x)
                            l[x] = lut->toDevice16[l[x]];
                    }
                }
                icc = cs.grayIcc;
            }
        }
        // PNG / JPEG: we add the profile to the file ourselves (Qt only writes simple ones).
        const bool ownIcc = !icc.isEmpty() && (suffix == "png" || suffix == "jpg" || suffix == "jpeg");
        if (!icc.isEmpty() && !ownIcc) {
            const QColorSpace space = QColorSpace::fromIccProfile(icc);
            if (space.isValid())
                out.setColorSpace(space);
        }
        const int dpm = qRound(m_dpi / 0.0254);
        out.setDotsPerMeterX(dpm);
        out.setDotsPerMeterY(dpm);
        if (suffix == "ico")
            out = FileFormats::forIcon(out);
        static const std::vector<PsdKeep::Resource> none;
        const std::vector<PsdKeep::Resource>& info = m_root->psdKeep ? m_root->psdKeep->resources : none;
        if (boxed) {
            const bool gray = ColorProfiles::spaceOf(icc) == ColorProfiles::Space::Gray;
            ok = BoxFormats::write(out, path, jpegQuality, {gray && suffix != "jxl" ? QByteArray() : icc, PhotoInfo::exif(info, m_size), PhotoInfo::xmp(info)}, errorMessage);
        } else if (suffix == "jp2") {
            ok = Jpeg2000::write(out, path, jpegQuality, icc, errorMessage);
        } else {
            // Everything goes into a new file first, which then takes the place of the old one.
            ok = SafeFile::replace(path, [&](const QString& file) {
                {
                    QImageWriter writer(file);
                    writer.setQuality(quality);
                    if (suffix == "jpg" || suffix == "jpeg") {
                        writer.setOptimizedWrite(true);
                        writer.setProgressiveScanWrite(true);
                    } else if (suffix == "png") {
                        writer.setCompression(6);
                    }
                    if (!writer.write(out)) {
                        if (errorMessage)
                            *errorMessage = writer.errorString();
                        return false;
                    }
                }
                if (ownIcc)
                    ColorProfiles::embedInFile(file, icc);
                if (!info.empty()) // author, copyright and camera details of the original file
                    PhotoInfo::embed(file, info, m_size);
                return true;
            }, errorMessage);
        }
    }

    if (!ok && errorMessage && errorMessage->isEmpty())
        *errorMessage = "The file could not be written.";
    if (ok && !asCopy) {
        m_filePath = QFileInfo(path).absoluteFilePath();
        setModified(false);
        if (Preferences::get().historySnapshotOnSave)
            newSnapshot(QTime::currentTime().toString("h:mm:ss AP"));
    }
    return ok;
}

QString Document::displayName() const
{
    if (m_filePath.isEmpty())
        return m_untitledName.isEmpty() ? QStringLiteral("Untitled") : m_untitledName;
    return QFileInfo(m_filePath).fileName();
}

bool Document::isPsd() const
{
    const QString s = QFileInfo(m_filePath).suffix().toLower();
    return s == "psd" || s == "psb";
}

void Document::setModified(bool modified)
{
    if (m_modified == modified)
        return;
    m_modified = modified;
    emit modifiedChanged(modified);
}

bool Document::hasAlpha() const
{
    // Opaque if there is an opaque background layer at the bottom.
    if (!m_root->children.empty()) {
        const Layer* bottom = m_root->children.front().get();
        if (bottom->visible && bottom->isBackground && bottom->opacity == 255)
            return false;
    }
    const int w = m_composite.width(), h = m_composite.height();
    for (int y = 0; y < h; ++y) {
        const QRgb* line = reinterpret_cast<const QRgb*>(m_composite.constScanLine(y));
        for (int x = 0; x < w; ++x)
            if (qAlpha(line[x]) != 255)
                return true;
    }
    return false;
}

QColor Document::sampleColor(int x, int y, int radius) const
{
    if (!m_composite.rect().contains(x, y))
        return QColor();
    qint64 r = 0, g = 0, b = 0, a = 0, n = 0;
    for (int yy = y - radius; yy <= y + radius; ++yy) {
        for (int xx = x - radius; xx <= x + radius; ++xx) {
            if (!m_composite.rect().contains(xx, yy))
                continue;
            const QColor c = m_composite.pixelColor(xx, yy);
            r += c.red(); g += c.green(); b += c.blue(); a += c.alpha();
            ++n;
        }
    }
    if (n == 0)
        return QColor();
    return QColor(int(r / n), int(g / n), int(b / n), int(a / n));
}

// ------------------------------------------------------------------ layers

void Document::notifyChannelsChanged()
{
    const int n = int(Channels::list(this).list.size());
    if (m_activeChannel >= Channels::kAlphaBase + n)
        m_activeChannel = Channels::kComposite;
    const int nc = Channels::colorChannelNames(Channels::setup(this).mode).size();
    if (m_activeChannel >= nc && m_activeChannel < Channels::kAlphaBase)
        m_activeChannel = Channels::kComposite;
    m_shownAlpha.erase(std::remove_if(m_shownAlpha.begin(), m_shownAlpha.end(), [n](int i) { return i >= n; }),
                       m_shownAlpha.end());
    m_hiddenColor.erase(std::remove_if(m_hiddenColor.begin(), m_hiddenColor.end(), [nc](int i) { return i >= nc; }),
                        m_hiddenColor.end());
    emit channelsChanged();
}

void Document::setActiveChannel(int c)
{
    const int nc = Channels::colorChannelNames(Channels::setup(this).mode).size();
    m_activeChannel = c;
    m_hiddenColor.clear();
    m_shownAlpha.clear();
    if (c >= Channels::kAlphaBase) {
        for (int i = 0; i < nc; ++i)
            m_hiddenColor.push_back(i);
        m_shownAlpha.push_back(c - Channels::kAlphaBase);
    } else if (c >= 0) {
        for (int i = 0; i < nc; ++i)
            if (i != c)
                m_hiddenColor.push_back(i);
    }
    emit channelsChanged();
}

bool Document::channelVisible(int c) const
{
    if (c >= Channels::kAlphaBase)
        return std::find(m_shownAlpha.begin(), m_shownAlpha.end(), c - Channels::kAlphaBase) != m_shownAlpha.end();
    return std::find(m_hiddenColor.begin(), m_hiddenColor.end(), c) == m_hiddenColor.end();
}

void Document::setChannelVisible(int c, bool on)
{
    std::vector<int>& v = c >= Channels::kAlphaBase ? m_shownAlpha : m_hiddenColor;
    const int key = c >= Channels::kAlphaBase ? c - Channels::kAlphaBase : c;
    const bool want = c >= Channels::kAlphaBase ? on : !on;
    v.erase(std::remove(v.begin(), v.end(), key), v.end());
    if (want)
        v.push_back(key);
    emit channelsChanged();
}

bool Document::showsSingleChannels() const
{
    return !m_hiddenColor.empty() || !m_shownAlpha.empty();
}

int Document::editingAlpha() const
{
    return m_activeChannel >= Channels::kAlphaBase ? m_activeChannel - Channels::kAlphaBase : -1;
}

void Document::refresh(const QRect& rect)
{
    QRect want = rect;
    if (!rect.isNull() && m_active && m_active->mask.feather > 0 && !m_active->mask.image.isNull()) {
        const int reach = int(m_active->mask.feather * 3) + 4; // a feathered mask spreads what is painted on it
        want.adjust(-reach, -reach, reach, reach);
    }
    // Live filters and live masks spread a change; ones that look at the whole picture wait for a pause.
    const int live = rect.isNull() ? 0 : Compositor::liveReach(*m_root);
    if (live > 0)
        want.adjust(-live, -live, live, live);
    const QRect r = rect.isNull() ? m_composite.rect() : want.intersected(m_composite.rect());
    if (r.isEmpty())
        return;
    // Clear the area first, then render the layers into it.
    for (int y = r.top(); y <= r.bottom(); ++y)
        std::fill_n(reinterpret_cast<QRgb*>(m_composite.scanLine(y)) + r.left(), r.width(), QRgb(0));
    Compositor::setQuick(live < 0);
    Compositor::renderView(*m_root, m_composite, r);
    const bool later = Compositor::quickLeftWork();
    Compositor::setQuick(false);
    if (!later)
        m_liveTimer.stop();
    else
        m_liveTimer.start();
    if (m_root->colorSetup)
        Channels::applyModeLook(*m_root->colorSetup, m_composite, r);
    if (m_maskView && m_active && !m_active->mask.isNull()) {
        // Show the mask itself in black and white.
        for (int y = r.top(); y <= r.bottom(); ++y) {
            QRgb* line = reinterpret_cast<QRgb*>(m_composite.scanLine(y));
            for (int x = r.left(); x <= r.right(); ++x) {
                const int v = m_active->mask.valueAt(x, y);
                line[x] = qRgb(v, v, v);
            }
        }
    }
    m_changedRect = rect.isNull() ? QRect() : r;
    emit imageChanged();
    m_changedRect = QRect();
}

static Layer* findLayerIn(Layer* l, quint64 id)
{
    if (l->id() == id)
        return l;
    for (const auto& c : l->children)
        if (Layer* f = findLayerIn(c.get(), id))
            return f;
    return nullptr;
}

bool Document::refusesEdit(const Layer* layer)
{
    if (!layer || !layer->isLocked(Layer::LockAll))
        return false;
    const Layer* by = layer;
    while (by->parent && !(by->locks & Layer::LockAll))
        by = by->parent;
    const Layer* master = layer;
    while (master && !master->masterOf)
        master = master->parent;
    if (master)
        emit notice(QString("\"%1\" belongs to the master page. Double-click the master in the Pages panel to change it on every page.").arg(layer->name));
    else if (by == layer)
        emit notice(QString("\"%1\" is locked. Right-click it in the Layers panel and choose Unlock Layer to edit it.").arg(layer->name));
    else
        emit notice(QString("\"%1\" is inside the locked group \"%2\". Right-click the group in the Layers panel and choose Unlock Layer.")
                        .arg(layer->name, by->name));
    return true;
}

namespace {
bool samePixels(const QImage& a, const QImage& b)
{
    return a.cacheKey() == b.cacheKey() || (a.isNull() && b.isNull()) || a == b;
}

// Everything a lock protects. `placed` = position and opacity count too (an animation or video moves them itself).
bool sameContent(const Layer& a, const Layer& b, bool placed)
{
    if (placed && (a.opacity != b.opacity || a.offset != b.offset || a.mask.offset != b.mask.offset || a.hiOffset != b.hiOffset))
        return false;
    if (a.fillOpacity != b.fillOpacity || a.blend != b.blend || a.clipped != b.clipped || a.linearBlend != b.linearBlend ||
        a.frameShape != b.frameShape || a.frameRect != b.frameRect || a.text != b.text || a.adjustment != b.adjustment ||
        a.fill != b.fill || a.style != b.style || a.smart != b.smart || a.shape != b.shape || a.vmask != b.vmask || a.recipe != b.recipe || a.liveMask != b.liveMask ||
        a.blendThis != b.blendThis || a.blendUnder != b.blendUnder || a.artboard != b.artboard || a.artboardColor != b.artboardColor)
        return false;
    const LayerMask &m = a.mask, &n = b.mask;
    return m.enabled == n.enabled && m.defaultColor == n.defaultColor && m.density == n.density && m.feather == n.feather &&
           samePixels(m.image, n.image) && samePixels(a.image, b.image) && samePixels(a.hi, b.hi);
}

void putBack(Layer& to, const Layer& from, bool placed)
{
    const QPoint offset = to.offset, maskOffset = to.mask.offset, hiOffset = to.hiOffset;
    const int opacity = to.opacity;
    to.image = from.image;
    to.offset = from.offset;
    to.hi = from.hi;
    to.hiOffset = from.hiOffset;
    to.opacity = from.opacity;
    to.fillOpacity = from.fillOpacity;
    to.blend = from.blend;
    to.clipped = from.clipped;
    to.linearBlend = from.linearBlend;
    to.frameShape = from.frameShape;
    to.frameRect = from.frameRect;
    to.mask = from.mask;
    to.text = from.text;
    to.adjustment = from.adjustment;
    to.liveMask = from.liveMask;
    to.fill = from.fill;
    to.style = from.style;
    to.smart = from.smart;
    to.shape = from.shape;
    to.vmask = from.vmask;
    to.recipe = from.recipe;
    to.blendThis = from.blendThis;
    to.blendUnder = from.blendUnder;
    to.artboard = from.artboard;
    to.artboardColor = from.artboardColor;
    if (!placed) {
        to.offset = offset;
        to.mask.offset = maskOffset;
        to.hiOffset = hiOffset;
        to.opacity = opacity;
    }
}
} // namespace

// The safety net behind the locks: whatever command, panel or script made the change, a layer that was fully locked
// before it and still is keeps its contents.
bool Document::keepLockedLayers()
{
    if (m_wholeDocument > 0 || m_historyIndex < 0)
        return false;
    std::vector<Layer*> locked;
    std::function<void(Layer*, bool)> find = [&](Layer* g, bool inside) {
        for (const auto& c : g->children) {
            const bool on = inside || (c->locks & Layer::LockAll);
            if (on)
                locked.push_back(c.get());
            find(c.get(), on);
        }
    };
    find(m_root.get(), false);
    if (locked.empty())
        return false;
    const HistoryEntry* before = stateAt(m_historyIndex, m_activeSnapshot);
    // A new size, resolution or color mode is a change to the whole document.
    if (!before || !before->root || before->size != m_size || before->dpi != m_dpi || before->root->colorSetup != m_root->colorSetup)
        return false;
    const bool placed = !m_root->anim;
    const Layer* first = nullptr;
    for (Layer* l : locked) {
        const Layer* old = findLayerIn(before->root.get(), l->id());
        if (!old || !old->isLocked(Layer::LockAll) || l->cloneOf || old->cloneOf) // (clones follow their source)
            continue;
        if (sameContent(*l, *old, placed))
            continue;
        putBack(*l, *old, placed);
        first = first ? first : l;
    }
    refusesEdit(first);
    return first != nullptr;
}

void Document::structureChanged(const QString& historyName)
{
    keepLockedLayers();
    if (m_wholeDocument == 0 && m_historyIndex >= 0 && PixelArt::watches(this))
        if (const HistoryEntry* before = stateAt(m_historyIndex, m_activeSnapshot))
            PixelArt::afterChange(this, before->root.get());
    Clones::sync(this); // clone layers follow their sources
    followMaterials(historyName);
    refresh();
    setModified(true);
    pushHistory(historyName);
    emit layersChanged();
    if (std::exchange(m_pagesFollowed, false))
        emit pagesChanged();
}

void Document::followMaterials(const QString& historyName)
{
    if (!m_model || !m_pages)
        return;
    const HistoryEntry* before = m_historyIndex >= 0 ? stateAt(m_historyIndex, m_activeSnapshot) : nullptr;
    if (const PageSetPtr set = MaterialLayers::follow(this, before ? before->root.get() : nullptr, historyName)) {
        m_pages = set;
        m_pagesFollowed = true;
    }
}

void Document::commitRegion(const QString& historyName, const QRect& rect, bool strokePixels)
{
    const Layer* painted = strokePixels && m_stroke.historyRoot ? findLayer(m_stroke.layerId) : nullptr;
    if (painted)
        m_stroke.rect = rect.translated(-painted->offset);
    else
        m_stroke = StrokeRegion();
    bool clones = false, clarity = false;
    std::function<void(const Layer*)> walk = [&](const Layer* g) {
        for (const auto& c : g->children) {
            // Clone layers and layer styles (shadows reach outside the stroke) need the whole image redrawn.
            clones = clones || c->cloneOf || c->style;
            clarity = clarity || (c->adjustment && c->adjustment->kind == AdjKind::ClarityDehaze);
            if (c->isGroup)
                walk(c.get());
        }
    };
    walk(m_root.get());
    if (PixelArt::watches(this)) { // the palette and the tiles can change more than the painted part
        m_stroke = StrokeRegion();
        structureChanged(historyName);
        return;
    }
    if (keepLockedLayers() || clones || rect.isEmpty() || Compositor::liveReach(*m_root) < 0) {
        structureChanged(historyName);
        return;
    }
    // Clarity layers look at a blurred copy of what's below: the stroke changes the picture a little
    // way around it too (as far as that blur reaches).
    const int reach = clarity ? int(RawMath::clarityRadius(width(), height()) * 3) + 12 : 0;
    refresh(rect.adjusted(-reach, -reach, reach, reach)); // cheap: the painted part only
    followMaterials(historyName);
    setModified(true);
    pushHistory(historyName);
    emit layersChanged();
    if (std::exchange(m_pagesFollowed, false))
        emit pagesChanged();
}

void Document::setActiveLayer(Layer* layer)
{
    if (m_active == layer)
        return;
    // Remember the selected layer in the current history step so undo returns to it.
    if (m_historyIndex >= 0)
        m_history[size_t(m_historyIndex)].activePath = pathOf(layer);
    m_active = layer;
    // Adjustment and fill layers are edited through their masks; other layers start on pixels.
    const bool wantMask = layer && (layer->isSpecial() || (MaterialLayers::is(layer) && !layer->mask.isNull()));
    if (m_maskEditing != wantMask) {
        m_maskEditing = wantMask;
        emit maskEditingChanged(m_maskEditing);
    }
    if (m_maskView) {
        m_maskView = false;
        refresh();
    }
    emit activeLayerChanged(layer);
}

bool Document::maskEditing() const
{
    return m_maskEditing && m_active && (!m_active->isGroup || MaterialLayers::is(m_active)) && (m_active->isSpecial() || !m_active->mask.isNull());
}

void Document::setMaskEditing(bool on)
{
    if (m_maskEditing == on)
        return;
    m_maskEditing = on;
    emit maskEditingChanged(on);
}

void Document::setMaskView(bool on)
{
    if (m_maskView == on)
        return;
    m_maskView = on;
    refresh();
}

int Document::layerCount() const
{
    int n = 0;
    std::function<void(const Layer*)> count = [&](const Layer* l) {
        for (const auto& c : l->children) {
            ++n;
            count(c.get());
        }
    };
    count(m_root.get());
    return n;
}

LayerPtr Document::sharedLayer(Layer* layer) const
{
    if (!layer || !layer->parent)
        return nullptr;
    const int i = layer->indexInParent();
    return i >= 0 ? layer->parent->children[size_t(i)] : nullptr;
}

QString Document::nextLayerName(const QString& base) const
{
    int highest = 0;
    std::function<void(const Layer*)> scan = [&](const Layer* l) {
        for (const auto& c : l->children) {
            if (c->name.startsWith(base + " ")) {
                bool ok = false;
                const int n = c->name.mid(base.size() + 1).toInt(&ok);
                if (ok)
                    highest = std::max(highest, n);
            }
            scan(c.get());
        }
    };
    scan(m_root.get());
    return QString("%1 %2").arg(base).arg(highest + 1);
}

// Where new layers go: just above the active layer, in the same group.
static void insertionPoint(Layer* root, Layer* active, Layer*& parent, int& index)
{
    if (active && active->isGroup && active->expanded) {
        parent = active;
        index = int(active->children.size());
        return;
    }
    if (active && active->parent) {
        parent = active->parent;
        index = active->indexInParent() + 1;
        return;
    }
    parent = root;
    index = int(root->children.size());
}

Layer* Document::addLayer(const QString& name)
{
    QImage img(m_size, QImage::Format_ARGB32_Premultiplied);
    if (img.isNull())
        return nullptr;
    img.fill(Qt::transparent);
    auto layer = Layer::createPixelLayer(name.isEmpty() ? nextLayerName() : name, img);
    Layer* parent;
    int index;
    insertionPoint(m_root.get(), m_active, parent, index);
    parent->addChild(layer, index);
    m_active = layer.get();
    structureChanged("New Layer");
    emit activeLayerChanged(m_active);
    return layer.get();
}

Layer* Document::insertLayer(const LayerPtr& layer)
{
    Layer* parent;
    int index;
    insertionPoint(m_root.get(), m_active, parent, index);
    parent->addChild(layer, index);
    m_active = layer.get();
    refresh(layer->bounds());
    emit layersChanged();
    emit activeLayerChanged(m_active);
    return layer.get();
}

Layer* Document::findLayer(quint64 id) const
{
    return findLayerIn(m_root.get(), id);
}

void Document::revertToCurrentState()
{
    if (m_historyIndex >= 0 && m_historyIndex < int(m_history.size()))
        restoreState(m_history[size_t(m_historyIndex)]);
}

void Document::replaceWith(const Document* other, const QString& historyName)
{
    if (!other)
        return;
    restoreState(other->currentState());
    takeExtras(*other);
    pushHistory(historyName);
    emit pagesChanged();
    setModified(false);
    emit annotationsChanged();
}

Layer* Document::addGroup(const QString& name)
{
    auto group = Layer::createGroup(name.isEmpty() ? nextLayerName("Group") : name);
    Layer* parent;
    int index;
    insertionPoint(m_root.get(), m_active, parent, index);
    parent->addChild(group, index);
    m_active = group.get();
    structureChanged("New Group");
    emit activeLayerChanged(m_active);
    return group.get();
}

Layer* Document::groupLayers(Layer* layer)
{
    if (!layer || !layer->parent || layer->isBackground)
        return nullptr;
    Layer* parent = layer->parent;
    const int index = layer->indexInParent();
    LayerPtr taken = parent->takeChild(layer);
    auto group = Layer::createGroup(nextLayerName("Group"));
    group->addChild(taken);
    parent->addChild(group, index);
    m_active = group.get();
    structureChanged("Group Layers");
    emit activeLayerChanged(m_active);
    return group.get();
}

Layer* Document::duplicateLayer(Layer* layer)
{
    if (!layer || !layer->parent)
        return nullptr;
    LayerPtr copy = layer->clone();
    copy->name = layer->name + " copy";
    if (copy->isBackground)
        copy->locks = 0; // the copy of a locked Background is there to be worked on
    copy->isBackground = false;
    layer->parent->addChild(copy, layer->indexInParent() + 1);
    m_active = copy.get();
    structureChanged("Duplicate Layer");
    emit activeLayerChanged(m_active);
    return copy.get();
}

Layer* Document::findBelow(Layer* layer) const
{
    if (!layer || !layer->parent)
        return nullptr;
    const int i = layer->indexInParent();
    return i > 0 ? layer->parent->children[size_t(i - 1)].get() : nullptr;
}

void Document::deleteLayer(Layer* layer)
{
    if (!layer || !layer->parent || layerCount() <= 1 || refusesEdit(layer))
        return;
    Layer* parent = layer->parent;
    const int index = layer->indexInParent();
    parent->takeChild(layer);
    // Pick a sensible new active layer.
    if (!parent->children.empty())
        m_active = parent->children[size_t(std::max(0, std::min(index, int(parent->children.size())) - 1))].get();
    else
        m_active = parent == m_root.get() ? nullptr : parent;
    if (!m_active && !m_root->children.empty())
        m_active = m_root->children.back().get();
    structureChanged("Delete Layer");
    emit activeLayerChanged(m_active);
}

bool Document::moveLayer(Layer* layer, Layer* newParent, int index)
{
    if (!layer || !layer->parent || !newParent || layer == newParent || layer->isAncestorOf(newParent))
        return false;
    if (!newParent->isGroup)
        return false;
    Layer* oldParent = layer->parent;
    const int oldIndex = layer->indexInParent();
    LayerPtr taken = oldParent->takeChild(layer);
    if (oldParent == newParent && oldIndex < index)
        --index;
    index = std::clamp(index, 0, int(newParent->children.size()));
    newParent->addChild(taken, index);
    if (layer->isBackground && (newParent != m_root.get() || index != 0))
        layer->isBackground = false; // a moved background becomes a normal layer
    structureChanged("Move Layer");
    return true;
}

void Document::raiseLayer(Layer* layer)
{
    if (!layer || !layer->parent)
        return;
    const int i = layer->indexInParent();
    if (i < int(layer->parent->children.size()) - 1)
        moveLayer(layer, layer->parent, i + 2);
}

void Document::lowerLayer(Layer* layer)
{
    if (!layer || !layer->parent)
        return;
    const int i = layer->indexInParent();
    if (i > 0)
        moveLayer(layer, layer->parent, i - 1);
}

Layer* Document::mergeDown(Layer* layer)
{
    Layer* below = findBelow(layer);
    if (!layer || !below || below->isGroup || refusesEdit(layer) || refusesEdit(below))
        return nullptr;
    // Render the two layers together, baking the lower layer's opacity and mask
    // into its pixels. The lower layer keeps its blend mode.
    auto temp = Layer::createGroup("temp");
    temp->blend = BlendMode::Normal;
    LayerPtr belowCopy = below->clone();
    belowCopy->visible = true;
    belowCopy->blend = BlendMode::Normal;
    belowCopy->clipped = false;
    temp->addChild(belowCopy);
    LayerPtr upper = layer->clone();
    upper->visible = true;
    temp->addChild(upper);
    below->image = Compositor::render(*temp, m_size);
    below->offset = QPoint(0, 0);
    below->opacity = 255;
    below->fillOpacity = 255;
    below->mask = LayerMask();
    // The result is plain pixels: effects, type, smart object and fill content are baked in.
    below->text.reset();
    below->smart.reset();
    below->shape.reset();
    below->style.reset();
    below->adjustment.reset();
    below->fill.reset();
    layer->parent->takeChild(layer);
    m_active = below;
    structureChanged("Merge Down");
    emit activeLayerChanged(m_active);
    return below;
}

void Document::mergeVisible()
{
    QImage merged = m_composite.copy();
    // Remove every visible layer, insert the merged result at the bottom.
    std::function<void(Layer*)> strip = [&](Layer* g) {
        for (int i = int(g->children.size()) - 1; i >= 0; --i) {
            Layer* c = g->children[size_t(i)].get();
            if (c->visible)
                g->takeChild(c);
        }
    };
    strip(m_root.get());
    auto layer = Layer::createPixelLayer(nextLayerName("Merged"), merged);
    m_root->addChild(layer, 0);
    m_active = layer.get();
    structureChanged("Merge Visible");
    emit activeLayerChanged(m_active);
}

void Document::flatten()
{
    QImage flat(m_size, QImage::Format_ARGB32_Premultiplied);
    flat.fill(Qt::white);
    QPainter p(&flat);
    p.drawImage(0, 0, m_composite);
    p.end();
    m_root->children.clear();
    auto bg = Layer::createPixelLayer("Background", flat);
    bg->isBackground = true;
    m_root->addChild(bg);
    m_active = bg.get();
    structureChanged("Flatten Image");
    emit activeLayerChanged(m_active);
}

void Document::setLayerVisible(Layer* layer, bool visible)
{
    if (!layer || layer->visible == visible)
        return;
    layer->visible = visible;
    structureChanged("Layer Visibility");
}

void Document::setLayerOpacity(Layer* layer, int opacity)
{
    if (!layer || layer->opacity == opacity)
        return;
    layer->opacity = std::clamp(opacity, 0, 255);
    if (layer->isBackground && opacity < 255)
        layer->isBackground = false;
    structureChanged("Layer Opacity");
}

void Document::setLayerBlendMode(Layer* layer, BlendMode mode)
{
    if (!layer || layer->blend == mode)
        return;
    if (mode == BlendMode::PassThrough && !layer->isGroup)
        return;
    layer->blend = mode;
    if (layer->isBackground && mode != BlendMode::Normal)
        layer->isBackground = false;
    structureChanged("Blend Mode");
}

void Document::setLayerName(Layer* layer, const QString& name)
{
    if (!layer || layer->name == name || name.trimmed().isEmpty())
        return;
    layer->name = name.trimmed();
    if (layer->isBackground && layer->name != "Background")
        layer->isBackground = false;
    setModified(true);
    pushHistory("Rename Layer");
    emit layersChanged();
}

void Document::setLayerClipped(Layer* layer, bool clipped)
{
    if (!layer || layer->clipped == clipped || layer->isBackground || refusesEdit(layer))
        return;
    layer->clipped = clipped;
    structureChanged("Clipping Mask");
}

// ------------------------------------------------------------------ selection

QRect Document::selectionBounds() const
{
    if (m_selection.isNull())
        return QRect(QPoint(0, 0), m_size);
    int minX = m_size.width(), minY = m_size.height(), maxX = -1, maxY = -1;
    for (int y = 0; y < m_selection.height(); ++y) {
        const uchar* line = m_selection.constScanLine(y);
        for (int x = 0; x < m_selection.width(); ++x) {
            if (line[x]) {
                if (x < minX) minX = x;
                if (x > maxX) maxX = x;
                if (y < minY) minY = y;
                maxY = y;
            }
        }
    }
    return maxX < 0 ? QRect() : QRect(QPoint(minX, minY), QPoint(maxX, maxY));
}

void Document::setSelection(const QImage& mask, const QString& historyName, bool record)
{
    QImage m = mask;
    if (!m.isNull()) {
        // An empty mask means nothing is selected.
        bool any = false;
        for (int y = 0; y < m.height() && !any; ++y) {
            const uchar* line = m.constScanLine(y);
            for (int x = 0; x < m.width(); ++x)
                if (line[x]) { any = true; break; }
        }
        if (!any && !m_quickMask)
            m = QImage();
    }
    if (!m_selection.isNull())
        m_lastSelection = m_selection;
    m_selection = m;
    emit selectionChanged();
    if (record)
        pushHistory(m.isNull() ? QStringLiteral("Deselect") : historyName);
}

void Document::setQuickMask(bool on)
{
    if (m_quickMask == on)
        return;
    m_quickMask = on;
    if (!on && !m_selection.isNull()) {
        // A mask painted fully black means nothing is selected.
        bool any = false;
        for (int y = 0; y < m_selection.height() && !any; ++y) {
            const uchar* line = m_selection.constScanLine(y);
            for (int x = 0; x < m_selection.width(); ++x)
                if (line[x]) { any = true; break; }
        }
        if (!any)
            m_selection = QImage();
    }
    emit quickMaskChanged(on);
    emit selectionChanged();
}

QImage& Document::editableSelection()
{
    if (m_selection.isNull()) {
        m_selection = QImage(m_size, QImage::Format_Grayscale8);
        m_selection.fill(255);
    }
    return m_selection;
}

void Document::selectAll()
{
    QImage m(m_size, QImage::Format_Grayscale8);
    m.fill(255);
    setSelection(m, "Select All");
}

void Document::deselect()
{
    if (m_selection.isNull())
        return;
    setSelection(QImage(), "Deselect");
}

void Document::reselect()
{
    if (!m_lastSelection.isNull() && m_lastSelection.size() == m_size)
        setSelection(m_lastSelection, "Reselect");
}

void Document::invertSelection()
{
    if (m_selection.isNull())
        return;
    QImage m = m_selection.copy();
    m.invertPixels();
    setSelection(m, "Select Inverse");
}

void Document::setCanvasSize(const QSize& size)
{
    m_size = size;
    m_composite = QImage(size, QImage::Format_ARGB32_Premultiplied);
    m_composite.fill(Qt::transparent);
    if (!m_selection.isNull() && m_selection.size() != size)
        m_selection = QImage();
    m_lastSelection = QImage();
    emit sizeChanged();
    emit selectionChanged();
}

// ------------------------------------------------------------------ history

int Document::historyLimit()
{
    return std::clamp(Preferences::get().historyStates, 1, 1000);
}

static std::vector<int> pathOf(const Layer* layer)
{
    std::vector<int> path;
    for (const Layer* l = layer; l && l->parent; l = l->parent)
        path.insert(path.begin(), l->indexInParent());
    return path;
}

static Layer* layerAtPath(Layer* root, const std::vector<int>& path)
{
    Layer* l = root;
    for (int i : path) {
        if (!l || i < 0 || i >= int(l->children.size()))
            return nullptr;
        l = l->children[size_t(i)].get();
    }
    return l == root ? nullptr : l;
}

Document::HistoryEntry Document::captureState(const QString& name) const
{
    HistoryEntry e;
    e.name = name;
    e.root = m_root->shallowClone();
    e.activePath = pathOf(m_active);
    e.size = m_size;
    e.selection = m_selection;
    e.dpi = m_dpi;
    e.pages = m_pages;
    e.page = e.changedOn = m_livePage;
    return e;
}

void Document::restoreState(const HistoryEntry& packedState)
{
    for (const auto& [id, pixels] : packedState.packed) {
        HistoryPixels::makeWhole(pixels);
        pixels->liveKey = pixels->whole().cacheKey(); // the layer shares it from here
    }
    const HistoryEntry e = unpacked(packedState);
    const bool resized = e.size != m_size;
    const bool otherPages = e.pages != m_pages || e.page != m_livePage;
    if (e.page != m_livePage)
        switchExtras(e.page, e.pages);
    m_pages = e.pages;
    m_livePage = e.page;
    m_pageChanged = true;
    m_liveRev.clear();
    m_root = e.root->shallowClone();
    m_active = layerAtPath(m_root.get(), e.activePath);
    if (!m_active && !m_root->children.empty())
        m_active = m_root->children.back().get();
    m_dpi = e.dpi;
    if (resized)
        setCanvasSize(e.size);
    m_selection = e.selection;
    refresh();
    setModified(true);
    emit selectionChanged();
    emit layersChanged();
    emit activeLayerChanged(m_active);
    emit pathsChanged();
    notifyChannelsChanged();
    if (otherPages) {
        emit guidesChanged();
        emit annotationsChanged();
        emit pagesChanged();
    }
}

void Document::resetHistory(const QString& firstStateName)
{
    m_history.clear();
    m_history.push_back(captureState(firstStateName));
    m_historyIndex = 0;
    m_historySource = 0;
    m_snapshots.clear();
    m_activeSnapshot = -1;
    m_sourceSnapshot = -1;
    if (Preferences::get().historyFirstSnapshot) {
        // Like the reference app: a snapshot of the document as it was opened, named after it.
        QString n = displayName();
        if (n.isEmpty())
            n = "Snapshot 1";
        m_snapshots.push_back({n, unpacked(m_history.front())});
        m_sourceSnapshot = 0;
    }
    emit historyChanged();
}

void Document::holdHistory()
{
    if (m_hold++ == 0) {
        m_heldChange = false;
        m_heldWasModified = m_modified;
    }
}

void Document::releaseHistory(const QString& name, bool keep)
{
    if (m_hold == 0 || --m_hold > 0)
        return;
    if (!std::exchange(m_heldChange, false))
        return;
    if (keep) {
        structureChanged(name);
    } else {
        revertToCurrentState();
        setModified(m_heldWasModified);
    }
}

void Document::touchHeld(const QRect& rect)
{
    m_heldChange = true;
    refresh(rect);
    setModified(true);
}

void Document::pushHistory(const QString& name)
{
    if (m_hold > 0) {
        m_heldChange = true;
        m_pageChanged = true;
        m_liveRev.clear();
        m_stroke = StrokeRegion();
        return;
    }
    m_pageChanged = true;
    m_liveRev.clear();
    const StrokeRegion stroke = std::exchange(m_stroke, StrokeRegion());
    if (m_historyIndex < 0) {
        resetHistory(name);
        return;
    }
    const bool nonLinear = Preferences::get().historyNonLinear;
    if (m_activeSnapshot >= 0 && !nonLinear) {
        // Working from a snapshot: the old steps no longer lead here, so start a new list from it.
        HistoryEntry base = unpacked(m_snapshots[size_t(m_activeSnapshot)].state);
        base.name = m_snapshots[size_t(m_activeSnapshot)].name;
        m_history.clear();
        m_history.push_back(base);
        m_historySource = 0;
    } else if (m_activeSnapshot >= 0) {
        HistoryEntry base = unpacked(m_snapshots[size_t(m_activeSnapshot)].state);
        base.name = m_snapshots[size_t(m_activeSnapshot)].name;
        m_history.push_back(base);
    } else if (!nonLinear) {
        m_history.resize(size_t(m_historyIndex + 1)); // drop redo steps
    }
    // Non-linear history keeps the later steps: the new step is simply added at the end.
    const bool followsStep = m_activeSnapshot < 0;
    m_activeSnapshot = -1;
    m_history.push_back(captureState(name));
    if (followsStep)
        packHistory(size_t(m_historyIndex), stroke);
    // Keep the first state (so the document can always be reverted) plus the most recent steps.
    while (int(m_history.size()) > historyLimit() + 1) {
        m_history.erase(m_history.begin() + 1);
        if (m_historySource >= 1)
            m_historySource = std::max(0, m_historySource - 1);
    }
    joinHistory();
    if (m_historySource >= int(m_history.size()))
        m_historySource = 0;
    m_historyIndex = int(m_history.size()) - 1;
    emit historyChanged();
}

void Document::setHistorySource(int index)
{
    m_sourceSnapshot = -1;
    m_historySource = std::clamp(index, 0, int(m_history.size()) - 1);
    emit historyChanged();
}

static const Layer* findLayerById(const Layer* l, quint64 id)
{
    if (!l)
        return nullptr;
    if (l->id() == id)
        return l;
    for (const auto& c : l->children)
        if (const Layer* f = findLayerById(c.get(), id))
            return f;
    return nullptr;
}

const Layer* Document::historySourceLayer(quint64 id) const
{
    const HistoryEntry* e = stateAt(m_historySource, m_sourceSnapshot);
    return e ? findLayerById(e->root.get(), id) : nullptr;
}

// ------------------------------------------------------------------ painted layers in the history

Document::HistoryEntry Document::unpacked(const HistoryEntry& e)
{
    HistoryEntry out = e;
    out.root = e.root->shallowClone(); // its own layers: packing a step empties the images in its tree
    out.packed.clear();
    for (const auto& [id, pixels] : e.packed)
        if (Layer* l = findLayerIn(out.root.get(), id))
            l->image = pixels->pixels();
    return out;
}

QImage Document::beginStrokePixels(const Layer* layer)
{
    m_stroke = StrokeRegion();
    if (!layer->hi.isNull() || m_activeSnapshot >= 0 || m_historyIndex < 0 || m_historyIndex >= int(m_history.size()))
        return layer->image;
    // Only when the current step has exactly these pixels can the next one be stored as a difference.
    const HistoryEntry& cur = m_history[size_t(m_historyIndex)];
    const qint64 key = layer->image.cacheKey();
    auto it = cur.packed.find(layer->id());
    if (it != cur.packed.end()) {
        if (it->second->liveKey != key || !it->second->isWhole())
            return layer->image;
        m_stroke.historyRoot = cur.root.get();
        m_stroke.layerId = layer->id();
        return it->second->whole();
    }
    const Layer* old = findLayerById(cur.root.get(), layer->id());
    if (old && old->image.cacheKey() == key) {
        m_stroke.historyRoot = cur.root.get();
        m_stroke.layerId = layer->id();
    }
    return layer->image;
}

// The newest step was just added after step `prev`.
void Document::packHistory(size_t prev, const StrokeRegion& stroke)
{
    HistoryEntry& before = m_history[prev];
    HistoryEntry& now = m_history.back();
    // Packed layers that didn't change: both steps use the same pixels.
    for (const auto& [id, pixels] : before.packed) {
        Layer* l = findLayerIn(now.root.get(), id);
        if (l && l->image.cacheKey() == pixels->liveKey) {
            l->image = QImage();
            now.packed[id] = pixels;
        }
    }
    if (!stroke.historyRoot || stroke.historyRoot != before.root.get() || now.packed.count(stroke.layerId))
        return;
    Layer* l = findLayerIn(now.root.get(), stroke.layerId);
    Layer* old = findLayerIn(before.root.get(), stroke.layerId);
    if (!l || !old || !l->hi.isNull())
        return;
    auto it = before.packed.find(stroke.layerId);
    const QImage& oldImage = it != before.packed.end() ? it->second->whole() : old->image;
    if (oldImage.isNull() || oldImage.size() != l->image.size() || oldImage.format() != l->image.format())
        return;
    if (it == before.packed.end()) {
        it = before.packed.emplace(stroke.layerId, HistoryPixels::create(old->image)).first;
        old->image = QImage();
    }
    const HistoryPixels::Ptr pixels = HistoryPixels::advance(it->second, l->image, stroke.rect);
    pixels->liveKey = l->image.cacheKey();
    now.packed[stroke.layerId] = pixels;
    l->image = QImage();
}

void Document::joinHistory()
{
    for (const HistoryEntry& e : m_history)
        for (const auto& [id, pixels] : e.packed)
            HistoryPixels::joinUnused(pixels);
    if (m_unpackedFor.expired())
        m_unpacked = HistoryEntry();
}

void Document::undo()
{
    if (m_activeSnapshot >= 0) { // back from a snapshot to the step that was current
        jumpToHistory(m_historyIndex);
        return;
    }
    if (canUndo())
        jumpToHistory(m_historyIndex - 1);
}

void Document::redo()
{
    if (canRedo())
        jumpToHistory(m_historyIndex + 1);
}

void Document::jumpToHistory(int index)
{
    if (index < 0 || index >= int(m_history.size()) || (index == m_historyIndex && m_activeSnapshot < 0))
        return;
    // With pages, the page where something is undone or done again comes into view.
    const quint64 where = index < m_historyIndex ? m_history[size_t(index + 1)].changedOn : m_history[size_t(index)].changedOn;
    m_historyIndex = index;
    m_activeSnapshot = -1;
    HistoryEntry& step = m_history[size_t(index)];
    if (step.pages && step.page != where && step.pages->find(where)) {
        const quint64 changedOn = step.changedOn;
        step = onPage(step, where);
        step.changedOn = changedOn;
    }
    restoreState(step);
    emit historyChanged();
}

void Document::joinHistorySince(int index, const QString& name)
{
    if (index < 0 || m_historyIndex <= index)
        return;
    const HistoryEntry now = currentState();
    jumpToHistory(index);
    restoreState(now);
    pushHistory(name);
}

Document* Document::fromState(const HistoryEntry& e, const QString& name, QObject* parent, bool render)
{
    auto* d = new Document(e.size, parent);
    d->m_root = unpacked(e).root;
    d->m_dpi = e.dpi;
    d->m_pages = e.pages;
    d->m_livePage = e.page;
    d->m_pageChanged = true;
    if (e.selection.size() == e.size)
        d->m_selection = e.selection;
    d->m_active = layerAtPath(d->m_root.get(), e.activePath);
    if (!d->m_active && !d->m_root->children.empty())
        d->m_active = d->m_root->children.back().get();
    d->setUntitledName(name);
    if (render)
        d->refresh();
    d->setModified(true);
    return d;
}

QString Document::nextSnapshotName() const
{
    for (int n = 1;; ++n) {
        const QString name = QString("Snapshot %1").arg(n);
        bool used = false;
        for (const auto& s : m_snapshots)
            used = used || s.name == name;
        if (!used)
            return name;
    }
}

int Document::newSnapshot(const QString& name, int fromStep, bool mergedOnly)
{
    HistoryEntry e;
    if (fromStep >= 0 && fromStep < int(m_history.size()))
        e = unpacked(m_history[size_t(fromStep)]);
    else
        e = captureState(name);
    if (mergedOnly) {
        // Merged Layers: one layer holding what you see.
        const QImage flat = Compositor::render(*e.root, e.size);
        LayerPtr root = e.root->shallowClone();
        while (!root->children.empty())
            root->takeChild(root->children.back().get());
        root->addChild(Layer::createPixelLayer("Merged", flat));
        e.root = root;
        e.activePath = {0};
    }
    e.name = name;
    m_snapshots.push_back({name.isEmpty() ? nextSnapshotName() : name, e});
    emit historyChanged();
    return int(m_snapshots.size()) - 1;
}

void Document::restoreSnapshot(int index)
{
    if (index < 0 || index >= int(m_snapshots.size()))
        return;
    m_activeSnapshot = index;
    restoreState(m_snapshots[size_t(index)].state);
    emit historyChanged();
}

void Document::deleteSnapshot(int index)
{
    if (index < 0 || index >= int(m_snapshots.size()))
        return;
    m_snapshots.erase(m_snapshots.begin() + index);
    if (m_activeSnapshot == index)
        m_activeSnapshot = -1;
    else if (m_activeSnapshot > index)
        --m_activeSnapshot;
    if (m_sourceSnapshot == index)
        m_sourceSnapshot = -1;
    else if (m_sourceSnapshot > index)
        --m_sourceSnapshot;
    emit historyChanged();
}

void Document::renameSnapshot(int index, const QString& name)
{
    if (index < 0 || index >= int(m_snapshots.size()) || name.trimmed().isEmpty())
        return;
    m_snapshots[size_t(index)].name = name.trimmed();
    emit historyChanged();
}

void Document::setHistorySourceSnapshot(int index)
{
    m_sourceSnapshot = (index >= 0 && index < int(m_snapshots.size())) ? index : -1;
    emit historyChanged();
}

void Document::deleteHistoryStep(int index)
{
    if (index <= 0 || index >= int(m_history.size()))
        return; // the first state stays
    const bool nonLinear = Preferences::get().historyNonLinear;
    const bool currentGone = nonLinear ? index == m_historyIndex : index <= m_historyIndex;
    if (nonLinear)
        m_history.erase(m_history.begin() + index);
    else
        m_history.resize(size_t(index));
    if (m_historySource >= int(m_history.size()) || (nonLinear && m_historySource == index))
        m_historySource = 0;
    else if (nonLinear && m_historySource > index)
        --m_historySource;
    if (currentGone) {
        m_historyIndex = std::min(index - 1, int(m_history.size()) - 1);
        if (m_activeSnapshot < 0)
            restoreState(m_history[size_t(m_historyIndex)]);
    } else if (m_historyIndex > index) {
        --m_historyIndex;
    }
    joinHistory();
    emit historyChanged();
}

void Document::clearHistory()
{
    HistoryEntry cur = captureState(m_activeSnapshot >= 0 ? m_snapshots[size_t(m_activeSnapshot)].name
                                                          : m_history[size_t(m_historyIndex)].name);
    m_history.clear();
    m_history.push_back(cur);
    m_historyIndex = 0;
    m_historySource = 0;
    m_activeSnapshot = -1;
    emit historyChanged();
}

const Document::HistoryEntry* Document::stateAt(int step, int snapshot) const
{
    if (snapshot >= 0 && snapshot < int(m_snapshots.size()))
        return &m_snapshots[size_t(snapshot)].state;
    if (step < 0 || step >= int(m_history.size()))
        return nullptr;
    const HistoryEntry& e = m_history[size_t(step)];
    // (With pages: how the page being worked on was then.)
    const bool other = e.pages && e.page != m_livePage && e.pages->find(m_livePage);
    if (e.packed.empty() && !other)
        return &e;
    if (m_unpackedFor.lock() != e.root || m_unpackedPage != (other ? m_livePage : e.page)) {
        m_unpacked = other ? onPage(e, m_livePage) : unpacked(e);
        m_unpackedFor = e.root;
        m_unpackedPage = m_unpacked.page;
    }
    return &m_unpacked;
}


// ------------------------------------------------------------------ multiple selected layers

std::vector<Layer*> Document::selectedLayers() const
{
    std::vector<Layer*> out;
    const bool extrasValid = m_active && m_extraFor == m_active->id();
    std::function<void(Layer*)> walk = [&](Layer* g) {
        for (const auto& c : g->children) {
            if (c.get() == m_active
                || (extrasValid && std::find(m_extraSelected.begin(), m_extraSelected.end(), c->id()) != m_extraSelected.end()))
                out.push_back(c.get());
            walk(c.get());
        }
    };
    walk(m_root.get());
    return out;
}

void Document::setSelectedLayers(const std::vector<Layer*>& layers)
{
    m_extraSelected.clear();
    for (Layer* l : layers)
        if (l && l != m_active)
            m_extraSelected.push_back(l->id());
    m_extraFor = m_active ? m_active->id() : 0;
    emit layerSelectionChanged();
}

bool Document::isLayerSelected(const Layer* layer) const
{
    if (!layer)
        return false;
    if (layer == m_active)
        return true;
    return m_active && m_extraFor == m_active->id()
           && std::find(m_extraSelected.begin(), m_extraSelected.end(), layer->id()) != m_extraSelected.end();
}

namespace {
// Drops layers whose parent group is also in the list.
std::vector<Layer*> topLevelOnly(const std::vector<Layer*>& in)
{
    std::vector<Layer*> out;
    for (Layer* l : in) {
        bool inside = false;
        for (Layer* o : in)
            if (o != l && o->isAncestorOf(l))
                inside = true;
        if (!inside)
            out.push_back(l);
    }
    return out;
}
} // namespace

std::vector<Layer*> Document::selectedTopLayers() const { return topLevelOnly(selectedLayers()); }

void Document::duplicateSelectedLayers()
{
    const std::vector<Layer*> sel = selectedTopLayers();
    if (sel.size() <= 1) {
        duplicateLayer(m_active);
        return;
    }
    // The copies go together, just above the top-most selected layer.
    Layer* top = sel.back();
    Layer* parent = top->parent;
    int at = top->indexInParent() + 1;
    std::vector<quint64> ids;
    for (Layer* l : sel) {
        LayerPtr copy = l->clone();
        copy->name = l->name + " copy";
        if (copy->isBackground)
            copy->locks = 0; // the copy of a locked Background is there to be worked on
        copy->isBackground = false;
        parent->addChild(copy, at++);
        ids.push_back(copy->id());
        m_active = copy.get();
    }
    m_extraSelected = ids;
    m_extraFor = m_active->id();
    structureChanged("Duplicate Layers");
    emit activeLayerChanged(m_active);
    emit layerSelectionChanged();
}

void Document::setSelectedBlendMode(BlendMode mode)
{
    bool changed = false, locked = false;
    for (Layer* l : selectedLayers()) {
        if (l->blend == mode || (mode == BlendMode::PassThrough && !l->isGroup) || (l->isBackground && selectedLayers().size() > 1))
            continue;
        if (l->isLocked(Layer::LockAll)) {
            locked = true;
            continue;
        }
        l->blend = mode;
        if (l->isBackground)
            l->isBackground = false;
        changed = true;
    }
    if (locked)
        emit notice("A locked layer keeps its blend mode. Right-click it in the Layers panel to unlock it.");
    if (changed)
        structureChanged("Blend Mode");
}

void Document::previewSelectedOpacity(int value, bool fill)
{
    const auto sel = selectedLayers();
    bool locked = false;
    for (Layer* l : sel) {
        if (l->isBackground && sel.size() > 1)
            continue; // the Background stays opaque
        if (l->isLocked(Layer::LockAll)) {
            locked = true;
            continue;
        }
        if (fill && l->isGroup)
            continue;
        (fill ? l->fillOpacity : l->opacity) = std::clamp(value, 0, 255);
        if (l->isBackground && value < 255)
            l->isBackground = false;
    }
    if (locked)
        emit notice("A locked layer keeps its opacity. Right-click it in the Layers panel to unlock it.");
    refresh();
}

bool Document::moveLayers(const std::vector<Layer*>& layers, Layer* newParent, int index)
{
    if (!newParent || !newParent->isGroup)
        return false;
    std::vector<Layer*> move = topLevelOnly(layers);
    move.erase(std::remove_if(move.begin(), move.end(), [&](Layer* l) {
        return !l || !l->parent || l == newParent || l->isAncestorOf(newParent);
    }), move.end());
    if (move.empty())
        return false;
    if (move.size() == 1)
        return moveLayer(move.front(), newParent, index);
    std::vector<LayerPtr> taken;
    for (Layer* l : move) {
        if (l->parent == newParent && l->indexInParent() < index)
            --index;
        taken.push_back(l->parent->takeChild(l));
    }
    index = std::clamp(index, 0, int(newParent->children.size()));
    for (size_t i = 0; i < taken.size(); ++i) {
        newParent->addChild(taken[i], index + int(i));
        if (taken[i]->isBackground && (newParent != m_root.get() || index + int(i) != 0))
            taken[i]->isBackground = false;
    }
    structureChanged("Move Layers");
    return true;
}

void Document::arrangeSelected(Arrange how)
{
    std::vector<Layer*> sel = selectedTopLayers();
    sel.erase(std::remove_if(sel.begin(), sel.end(), [](Layer* l) { return l->isBackground || !l->parent; }), sel.end());
    if (sel.empty()) {
        emit notice("The Background layer always stays at the bottom. Double-click it to make it a normal layer.");
        return;
    }
    // Each layer moves inside its own group and the selected ones keep their order.
    const bool up = how == Arrange::Forward || how == Arrange::Front;
    std::vector<Layer*> order = sel;
    if (how == Arrange::Forward || how == Arrange::Back)
        std::reverse(order.begin(), order.end());
    bool changed = false;
    for (Layer* l : order) {
        Layer* p = l->parent;
        const int count = int(p->children.size());
        const int from = l->indexInParent();
        const int floor = p->children.front()->isBackground ? 1 : 0;
        int to = from;
        switch (how) {
        case Arrange::Forward: to = from + 1; break;
        case Arrange::Backward: to = from - 1; break;
        case Arrange::Front: to = count - 1; break;
        case Arrange::Back: to = floor; break;
        }
        to = std::clamp(to, floor, count - 1);
        if (to == from)
            continue;
        // Selected neighbours that can't move any further don't swap places.
        if ((how == Arrange::Forward || how == Arrange::Backward) &&
            std::find(sel.begin(), sel.end(), p->children[size_t(to)].get()) != sel.end())
            continue;
        LayerPtr taken = p->takeChild(l);
        p->addChild(taken, to);
        changed = true;
    }
    if (!changed)
        return;
    structureChanged(how == Arrange::Forward ? "Bring Forward" : how == Arrange::Backward ? "Send Backward"
                                             : up ? "Bring to Front" : "Send to Back");
}

void Document::ungroupSelected()
{
    std::vector<Layer*> groups;
    for (Layer* l : selectedTopLayers())
        if (l->isGroup && l->parent)
            groups.push_back(l);
    if (groups.empty()) {
        emit notice("Select a group to ungroup it.");
        return;
    }
    for (Layer* g : groups)
        if (g->isLocked(Layer::LockAll)) {
            emit notice(QString("\"%1\" is locked. Right-click it in the Layers panel and choose Unlock Layer to ungroup it.").arg(g->name));
            return;
        }
    std::vector<quint64> ids;
    Layer* active = nullptr;
    for (Layer* g : groups) {
        Layer* p = g->parent;
        int at = g->indexInParent();
        LayerPtr keep = p->takeChild(g);
        const std::vector<LayerPtr> inside = keep->children;
        for (const LayerPtr& c : inside) {
            keep->takeChild(c.get());
            if (!keep->visible)
                c->visible = false; // stays hidden, like the group was
            p->addChild(c, at++);
            ids.push_back(c->id());
            active = c.get();
        }
    }
    if (!active)
        active = m_root->children.empty() ? nullptr : m_root->children.back().get();
    m_active = active;
    m_extraSelected = ids;
    m_extraFor = active ? active->id() : 0;
    structureChanged("Ungroup Layers");
    emit activeLayerChanged(m_active);
    emit layerSelectionChanged();
}

void Document::setSelectedVisible(bool visible)
{
    bool changed = false;
    for (Layer* l : selectedLayers())
        if (l->visible != visible) {
            l->visible = visible;
            changed = true;
        }
    if (changed)
        structureChanged(visible ? "Show Layers" : "Hide Layers");
}

void Document::layerFromBackground(Layer* layer)
{
    if (!layer || !layer->isBackground || refusesEdit(layer))
        return;
    layer->isBackground = false;
    layer->name = "Layer 0";
    commit("Layer From Background");
}

void Document::setSelectedLocks(int flags, bool on)
{
    bool changed = false, background = false;
    for (Layer* l : selectedLayers()) {
        int use = flags;
        if (l->isBackground) {
            // The Background never moves and has no transparency: it is locked completely or not at all.
            use = on ? flags & Layer::LockAll : flags;
            if (!use) {
                background = true;
                continue;
            }
        }
        const int now = on ? l->locks | use : l->locks & ~use;
        if (now != l->locks) {
            l->locks = now;
            changed = true;
        }
    }
    if (background && !changed)
        emit notice("The Background layer can only be locked completely, with the padlock button.");
    if (changed)
        structureChanged(on ? "Lock Layers" : "Unlock Layers");
}

void Document::deleteSelectedLayers()
{
    std::vector<Layer*> sel = topLevelOnly(selectedLayers());
    for (Layer* l : sel)
        if (l->isLocked(Layer::LockAll)) {
            emit notice(QString("\"%1\" is locked. Right-click it in the Layers panel and choose Unlock Layer to delete it.").arg(l->name));
            return;
        }
    if (sel.size() <= 1) {
        deleteLayer(m_active);
        return;
    }
    if (int(sel.size()) >= layerCount())
        sel.pop_back(); // keep one layer
    Layer* parent = sel.front()->parent;
    const int index = sel.front()->indexInParent();
    for (Layer* l : sel)
        l->parent->takeChild(l);
    m_active = nullptr;
    if (parent && !parent->children.empty())
        m_active = parent->children[size_t(std::clamp(index - 1, 0, int(parent->children.size()) - 1))].get();
    if (!m_active && !m_root->children.empty())
        m_active = m_root->children.back().get();
    m_extraSelected.clear();
    structureChanged("Delete Layers");
    emit activeLayerChanged(m_active);
}

Layer* Document::groupSelectedLayers()
{
    std::vector<Layer*> sel = topLevelOnly(selectedLayers());
    sel.erase(std::remove_if(sel.begin(), sel.end(), [](Layer* l) { return l->isBackground; }), sel.end());
    if (sel.size() <= 1)
        return groupLayers(sel.empty() ? m_active : sel.front());
    // The group goes where the top-most selected layer was.
    Layer* top = sel.back();
    Layer* parent = top->parent;
    auto group = Layer::createGroup(nextLayerName("Group"));
    parent->addChild(group, top->indexInParent() + 1);
    for (Layer* l : sel) {
        LayerPtr taken = l->parent->takeChild(l);
        group->addChild(taken);
    }
    m_active = group.get();
    m_extraSelected.clear();
    structureChanged("Group Layers");
    emit activeLayerChanged(m_active);
    return group.get();
}

Layer* Document::mergeSelectedLayers()
{
    std::vector<Layer*> sel = topLevelOnly(selectedLayers());
    if (sel.size() <= 1)
        return mergeDown(m_active);
    for (const Layer* l : sel)
        if (refusesEdit(l))
            return nullptr;
    auto temp = Layer::createGroup("temp");
    temp->blend = BlendMode::Normal;
    for (Layer* l : sel) {
        LayerPtr c = l->clone();
        c->visible = l->visible;
        temp->addChild(c);
    }
    QImage merged = Compositor::render(*temp, m_size);
    Layer* top = sel.back();
    Layer* parent = top->parent;
    auto layer = Layer::createPixelLayer(top->name, merged);
    parent->addChild(layer, top->indexInParent() + 1);
    for (Layer* l : sel)
        l->parent->takeChild(l);
    m_active = layer.get();
    m_extraSelected.clear();
    structureChanged("Merge Layers");
    emit activeLayerChanged(m_active);
    return layer.get();
}

// ------------------------------------------------------------------ pages

// The page set of a state with its own page filled in from the state's layers.
PageSetPtr Document::withLivePage(const PageSetPtr& set, const HistoryEntry& live, bool changed) const
{
    if (!set || !changed)
        return set;
    auto out = std::make_shared<PageSet>(*set);
    for (auto* list : {&out->pages, &out->masters})
        for (DocPagePtr& p : *list) {
            if (p->id != live.page)
                continue;
            auto now = std::make_shared<DocPage>(*p);
            now->setTree(live.packed.empty() ? live.root : unpacked(live).root);
            now->size = live.size;
            now->dpi = live.dpi;
            now->activePath = live.activePath;
            now->selection = live.selection;
            now->codes = Pages::hasPageCodes(*live.root);
            if (now->master && live.page == m_livePage) {
                if (m_liveRev.isEmpty())
                    m_liveRev = QString::number(QRandomGenerator::global()->generate64(), 36);
                now->rev = m_liveRev;
            }
            p = now;
        }
    return out;
}

PageSetPtr Document::pages() const
{
    return withLivePage(m_pages, m_pageChanged ? captureState(QString()) : HistoryEntry(), m_pageChanged);
}

DocPagePtr Document::preparedPage(quint64 id) const
{
    if (!m_pages)
        return nullptr;
    if (id == m_livePage)
        return pages()->find(id);
    const DocPagePtr had = m_pages->find(id);
    if (!had || had->master)
        return had;
    // (Only a changed master page needs the live page looked at.)
    const bool fromLive = had->usesMaster == m_livePage && m_pageChanged;
    const DocPagePtr p = Pages::prepared(*this, fromLive ? *pages() : *m_pages, had);
    if (p != had) {
        auto set = std::make_shared<PageSet>(*m_pages);
        for (DocPagePtr& slot : set->pages)
            if (slot->id == id)
                slot = p;
        m_pages = set;
    }
    return p;
}

PageSetPtr Document::preparedPages() const
{
    if (m_pages)
        for (const DocPagePtr& p : std::vector<DocPagePtr>(m_pages->pages))
            preparedPage(p->id);
    return pages();
}

Document::HistoryEntry Document::onPage(const HistoryEntry& e, quint64 id) const
{
    HistoryEntry out = e;
    if (!e.pages || e.page == id)
        return out;
    auto set = std::make_shared<PageSet>(*withLivePage(e.pages, e, true));
    DocPagePtr to = set->find(id);
    to = to ? Pages::prepared(*this, *set, to) : nullptr;
    const LayerPtr tree = to ? to->tree() : nullptr;
    if (!tree)
        return out;
    for (auto* list : {&set->pages, &set->masters})
        for (DocPagePtr& p : *list)
            if (p->id == id)
                p = to;
    out.packed.clear();
    out.root = tree->shallowClone();
    out.activePath = to->activePath;
    out.size = to->size;
    out.dpi = to->dpi;
    out.selection = to->selection;
    out.pages = set;
    out.page = id;
    return out;
}

// Guides and notes aren't part of the history: they are put aside for the page that goes and fetched for the one that comes.
void Document::switchExtras(quint64 to, const PageSetPtr& set)
{
    m_pageExtras[m_livePage] = {m_meta, m_guides};
    DocPage::Extras next;
    const auto it = m_pageExtras.find(to);
    if (it != m_pageExtras.end())
        next = it->second;
    else if (const DocPagePtr p = set ? set->find(to) : nullptr)
        next = p->extras();
    // Notes about the whole document go along.
    for (const char* key : {"timeLapse", "imageAssets", "recoveredFrom"}) {
        next.meta.remove(key);
        if (m_meta.contains(key))
            next.meta[key] = m_meta.value(key);
    }
    m_pageExtras.erase(to);
    m_meta = next.meta;
    m_guides = next.guides;
}

DocPage::Extras Document::extrasOf(quint64 id) const
{
    if (id == m_livePage)
        return {m_meta, m_guides};
    const auto it = m_pageExtras.find(id);
    if (it != m_pageExtras.end())
        return it->second;
    const DocPagePtr p = m_pages ? m_pages->find(id) : nullptr;
    return p ? p->extras() : DocPage::Extras();
}

void Document::takeExtras(const Document& from)
{
    m_meta = from.m_meta;
    m_pageExtras = from.m_pageExtras;
    setGuides(from.m_guides);
    setModel(from.m_model);
}

void Document::setModel(const std::shared_ptr<const Model3d>& model)
{
    if (model == m_model)
        return;
    m_model = model;
    emit modelChanged();
}

void Document::showPage(quint64 id)
{
    if (!m_pages || id == m_livePage || !m_pages->find(id))
        return;
    const quint64 from = m_livePage;
    const bool wasModified = m_modified;
    HistoryEntry e = captureState(QString());
    const bool changed = m_pageChanged;
    e.pages = pages();
    // The page that goes keeps its picture for the Pages panel.
    if (const DocPagePtr old = e.pages->find(from)) {
        if (old->thumb().isNull() && !m_composite.isNull())
            old->setThumb(Pages::thumbnail(this, from));
        if (e.pages->facing)
            Pages::rememberPicture(old, m_composite);
    }
    {
        // Same as onPage(), without making a new entry for a page that didn't change.
        auto set = std::make_shared<PageSet>(*e.pages);
        const DocPagePtr to = Pages::prepared(*this, *set, set->find(id));
        const LayerPtr tree = to ? to->tree() : nullptr;
        if (!tree) {
            emit notice("This page could not be read.");
            return;
        }
        for (auto* list : {&set->pages, &set->masters})
            for (DocPagePtr& p : *list)
                if (p->id == id)
                    p = to;
        e.packed.clear();
        e.root = tree->shallowClone();
        e.activePath = to->activePath;
        e.size = to->size;
        e.dpi = to->dpi;
        e.selection = to->selection;
        e.pages = set;
        e.page = id;
    }
    restoreState(e);
    m_pageChanged = false;
    if (!changed) {
        const DocPagePtr old = m_pages->find(from);
        const auto kept = m_pageExtras.find(from);
        const DocPage::Extras had = old->extras();
        if (kept != m_pageExtras.end() && kept->second.meta == had.meta && kept->second.guides.empty() && had.guides.empty()) {
            m_pageExtras.erase(kept);
            old->letGo(); // nothing was changed: its layers can be read again when they are needed
        }
    }
    // The current step stays the same step, now seen from this page.
    if (m_activeSnapshot >= 0) {
        HistoryEntry& s = m_snapshots[size_t(m_activeSnapshot)].state;
        const QString name = s.name;
        s = captureState(name);
    } else if (m_historyIndex >= 0) {
        HistoryEntry& step = m_history[size_t(m_historyIndex)];
        const QString name = step.name;
        const quint64 changedOn = step.changedOn;
        step = captureState(name);
        step.changedOn = changedOn;
    }
    setModified(wasModified);
    emit historyChanged();
}

void Document::setPages(const PageSetPtr& set, quint64 show, const QString& historyName)
{
    // One page and nothing else is an ordinary document again.
    const bool plain = !set || (set->pages.size() <= 1 && set->masters.empty() && !set->facing);
    HistoryEntry e = captureState(historyName);
    const DocPagePtr to = set ? Pages::prepared(*this, *set, set->find(show)) : nullptr;
    if (to) {
        const LayerPtr tree = to->tree();
        if (!tree)
            return;
        e.root = tree->shallowClone();
        e.activePath = to->activePath;
        e.size = to->size;
        e.dpi = to->dpi;
        e.selection = to->selection;
        e.page = show;
        auto now = std::make_shared<PageSet>(*set);
        for (auto* list : {&now->pages, &now->masters})
            for (DocPagePtr& p : *list)
                if (p->id == show)
                    p = to;
        e.pages = now;
    }
    if (plain)
        e.pages = nullptr;
    // An ordinary document gets its first step here, so that going back to it works.
    if (m_historyIndex < 0)
        resetHistory("Open");
    m_quickMask = false;
    setMaskEditing(false);
    restoreState(e);
    m_pageChanged = false;
    pushHistory(historyName);
    m_history.back().changedOn = 0; // (undo shows the page that was there before)
    m_pageChanged = false;
    setModified(true);
    emit pagesChanged();
}

void Document::adoptPages(const PageSetPtr& set, quint64 live)
{
    m_pages = set;
    m_livePage = live;
    m_pageChanged = true;
    emit pagesChanged();
}

std::unique_ptr<Document> Document::pageDocument(const PageSet& set, const DocPagePtr& page) const
{
    const DocPagePtr p = page ? Pages::prepared(*this, set, page) : nullptr;
    const LayerPtr tree = p ? p->tree() : nullptr;
    if (!tree)
        return nullptr;
    auto d = std::make_unique<Document>(p->size);
    d->m_root = tree->shallowClone();
    d->m_active = Pages::layerAt(d->m_root.get(), p->activePath);
    if (!d->m_active && !d->m_root->children.empty())
        d->m_active = d->m_root->children.back().get();
    d->m_dpi = p->dpi;
    const DocPage::Extras extras = extrasOf(p->id);
    d->m_meta = extras.meta;
    d->m_guides = extras.guides;
    d->m_model = m_model;
    d->m_filePath = m_filePath;
    d->m_untitledName = m_untitledName;
    const int at = set.indexOf(p->id);
    d->setPageNumbers(at < 0 ? 1 : at + 1, int(set.pages.size()));
    return d;
}

int Document::pageNumber() const
{
    if (!m_pages)
        return m_pageNumber;
    const int at = m_pages->indexOf(m_livePage);
    return at < 0 ? 1 : at + 1;
}

int Document::pageTotal() const { return m_pages ? int(m_pages->pages.size()) : m_pageTotal; }
