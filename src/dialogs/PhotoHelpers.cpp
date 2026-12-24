#include "dialogs/PhotoHelpers.h"

#include "DepthTools.h"
#include "FilmNegative.h"
#include "FilterUtil.h"
#include "PhotoRepair.h"
#include "dialogs/MaskCanvas.h"

#include <QApplication>
#include <QComboBox>
#include <QLabel>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>

#include <algorithm>
#include <cmath>

// ------------------------------------------------------------------ portraits

PortraitDialog::PortraitDialog(const QImage& picture, const std::vector<Portrait::Marks>& faces, QWidget* parent)
    : PreviewDialog("Portrait Touch-Up", "portrait", parent), m_picture(picture.convertToFormat(QImage::Format_ARGB32_Premultiplied))
{
    m_small = smaller(m_picture, 2400, &m_scale);
    for (const Portrait::Marks& m : faces)
        m_faces.push_back({Portrait::scaled(m, m_scale), {}, false});
    m_who = new QComboBox(this);
    widget(m_who);
    m_note = note({});
    button("Mark a Face by Hand", "Adds five points to drag onto the eyes, the nose and the corners of the mouth", [this] { addByHand(); });
    heading("Eyes and Mouth");
    slider("teeth", "Whiter Teeth", 0, 100, 40);
    slider("whites", "Whites of the Eyes", 0, 100, 30);
    slider("iris", "Iris", 0, 100, 25, {}, "Brings out the color and pattern of the eyes");
    slider("circles", "Dark Circles", 0, 100, 40, {}, "Lightens the skin under the eyes");
    heading("Skin");
    slider("blemishes", "Blemishes", 0, 100, 40, {}, "Takes away small spots. To the right, fainter ones too.");
    slider("shine", "Shine", 0, 100, 40, {}, "Softens glossy patches from flash or sweat");
    slider("skin", "Smooth Skin", 0, 100, 15);
    note("Click a spot in the picture to keep it, for example a beauty mark. Click it again to let it go.");
    for (Face& f : m_faces)
        f.set = values();
    setBefore(m_small);
    connect(m_who, &QComboBox::currentIndexChanged, this, [this](int i) {
        if (m_switching)
            return;
        m_switching = true;
        const int f = m_who->itemData(i).toInt();
        if (f >= 0 && f < int(m_faces.size())) {
            setAll(m_faces[size_t(f)].set);
            showFace(f);
        }
        m_switching = false;
        canvas()->update();
    });
    changed = [this](const QString&) {
        if (m_switching)
            return;
        const int f = m_who->currentData().toInt();
        for (int i = 0; i < int(m_faces.size()); ++i)
            if (f < 0 || f == i)
                m_faces[size_t(i)].set = values();
    };
    canvas()->setPainter([this](QPainter& p) {
        p.setRenderHint(QPainter::Antialiasing);
        const int now = m_who->currentData().toInt();
        const double s = canvas()->zoom();
        for (int i = 0; i < int(m_faces.size()); ++i) {
            const Face& f = m_faces[size_t(i)];
            if (m_faces.size() > 1 || f.byHand) {
                const QRectF b = f.marks.oval.boundingRect();
                const QPointF at = canvas()->toWidget(b.topLeft());
                p.setPen(QPen(now == i || now < 0 ? QColor("#4a9eff") : QColor(255, 255, 255, 110), 1.2));
                p.setBrush(Qt::NoBrush);
                p.drawRoundedRect(QRectF(at, b.size() * s), 6, 6);
                p.drawText(at + QPointF(4, -4), QString("Face %1").arg(i + 1));
            }
            if (f.byHand)
                for (const QPointF& q : f.marks.points) {
                    p.setPen(QPen(Qt::white, 1.5));
                    p.setBrush(QColor("#4a9eff"));
                    p.drawEllipse(canvas()->toWidget(q), 5, 5);
                }
        }
        p.setBrush(Qt::NoBrush);
        for (const QPointF& k : m_keep) {
            p.setPen(QPen(QColor(255, 210, 60), 1.5));
            p.drawEllipse(canvas()->toWidget(k), 7, 7);
        }
    });
    connect(canvas(), &MaskCanvas::pressed, this, [this](QPointF at, Qt::KeyboardModifiers) {
        const double reach = 10 / std::max(0.01, canvas()->zoom());
        m_grabFace = -1;
        for (int i = 0; i < int(m_faces.size()); ++i)
            for (int k = 0; k < 5 && m_faces[size_t(i)].byHand; ++k)
                if (std::hypot(m_faces[size_t(i)].marks.points[size_t(k)].x() - at.x(), m_faces[size_t(i)].marks.points[size_t(k)].y() - at.y()) < reach) {
                    m_grabFace = i;
                    m_grabPoint = k;
                }
        if (m_grabFace >= 0)
            return;
        const auto old = std::find_if(m_keep.begin(), m_keep.end(), [&](const QPointF& k) { return std::hypot(k.x() - at.x(), k.y() - at.y()) < reach; });
        if (old != m_keep.end())
            m_keep.erase(old);
        else if (std::any_of(m_faces.begin(), m_faces.end(), [&](const Face& f) { return f.marks.oval.boundingRect().contains(at); }))
            m_keep.push_back(at);
        again();
        canvas()->update();
    });
    connect(canvas(), &MaskCanvas::dragged, this, [this](QPointF at) {
        if (m_grabFace < 0)
            return;
        Face& f = m_faces[size_t(m_grabFace)];
        auto pts = f.marks.points;
        pts[size_t(m_grabPoint)] = at;
        f.marks = Portrait::fromPoints(pts);
        again();
        canvas()->update();
    });
    connect(canvas(), &MaskCanvas::released, this, [this] { m_grabFace = -1; });
    faceList();
    finish();
    // The faces are read by the other thread: it gets its own copy each time.
    connect(this, &PreviewDialog::aboutToRender, this, [this] {
        render = [small = m_small, faces = m_faces, keep = m_keep](const QJsonObject&) { return make(small, faces, keep, 1); };
    });
    showPicture(m_small);
    if (m_faces.empty())
        addByHand();
    else if (m_faces.size() == 1)
        QMetaObject::invokeMethod(this, [this] { showFace(0); }, Qt::QueuedConnection);
}

void PortraitDialog::faceList()
{
    m_switching = true;
    m_who->clear();
    if (m_faces.size() != 1)
        m_who->addItem("All Faces", -1);
    for (int i = 0; i < int(m_faces.size()); ++i)
        m_who->addItem(QString("Face %1").arg(i + 1), i);
    m_who->setVisible(m_faces.size() > 1);
    const bool hand = std::any_of(m_faces.begin(), m_faces.end(), [](const Face& f) { return f.byHand; });
    m_note->setText(hand ? "Drag the five points onto the eyes, the tip of the nose and the corners of the mouth."
                         : m_faces.size() == 1 ? QString("One face found.") : QString("%1 faces found. Settings count for all of them, or for the one chosen above.").arg(m_faces.size()));
    m_switching = false;
}

void PortraitDialog::showFace(int i)
{
    const QRectF b = m_faces[size_t(i)].marks.oval.boundingRect();
    const double z = std::min({canvas()->width() / (b.width() * 1.9), canvas()->height() / (b.height() * 1.5), 3.0});
    if (z <= canvas()->zoom())
        return;
    // Zooms about the face: twice, as the first time the edges of the picture may push it aside.
    for (int k = 0; k < 2; ++k) {
        canvas()->setZoom(z * (k ? 1 : 0.98), canvas()->toWidget(b.center()));
        const QPointF off = canvas()->toWidget(b.center()) - QPointF(canvas()->width() / 2.0, canvas()->height() / 2.0);
        canvas()->pan(off);
    }
}

void PortraitDialog::addByHand()
{
    Face f;
    const QPointF c = canvas()->isVisible() ? canvas()->toPicture(QPointF(canvas()->width() / 2.0, canvas()->height() / 2.0)) : QPointF(m_small.width() / 2.0, m_small.height() / 2.0);
    const double s = std::min(m_small.width(), m_small.height()) * 0.09;
    f.marks = Portrait::fromPoints({c + QPointF(-s, -s * 0.8), c + QPointF(s, -s * 0.8), c + QPointF(0, s * 0.3), c + QPointF(-s * 0.75, s * 1.2), c + QPointF(s * 0.75, s * 1.2)});
    f.set = values();
    f.byHand = true;
    m_faces.push_back(f);
    faceList();
    again();
    canvas()->update();
}

QImage PortraitDialog::make(const QImage& picture, const std::vector<Face>& faces, const std::vector<QPointF>& keep, double scale)
{
    QImage img = picture;
    std::vector<QPointF> k = keep;
    for (QPointF& p : k)
        p *= scale;
    for (const Face& f : faces)
        img = Portrait::retouch(img, scale == 1 ? f.marks : Portrait::scaled(f.marks, scale), f.set, k);
    return img;
}

QImage PortraitDialog::result(QRect* rect) const
{
    const QImage after = make(m_picture, m_faces, m_keep, 1 / m_scale).convertToFormat(QImage::Format_ARGB32_Premultiplied);
    QRect r;
    for (const Face& f : m_faces)
        r |= Portrait::scaled(f.marks, 1 / m_scale).area();
    r &= m_picture.rect();
    QImage out(r.size(), QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    QRect used;
    for (int y = 0; y < r.height(); ++y) {
        const QRgb* a = reinterpret_cast<const QRgb*>(m_picture.constScanLine(y + r.y())) + r.x();
        const QRgb* b = reinterpret_cast<const QRgb*>(after.constScanLine(y + r.y())) + r.x();
        QRgb* o = reinterpret_cast<QRgb*>(out.scanLine(y));
        for (int x = 0; x < r.width(); ++x)
            if (a[x] != b[x]) {
                o[x] = b[x];
                used |= QRect(x, y, 1, 1);
            }
    }
    *rect = used.translated(r.topLeft());
    return used.isEmpty() ? QImage() : out.copy(used);
}

// ------------------------------------------------------------------ fog

FogDialog::FogDialog(const QImage& picture, const DepthFor& depth, bool ai, QWidget* parent)
    : PreviewDialog("Fog with Depth", "fog", parent), m_picture(picture.convertToFormat(QImage::Format_ARGB32_Premultiplied)), m_depthFor(depth)
{
    m_small = smaller(m_picture, 1500, &m_scale);
    heading("How Far Away Things Are");
    QStringList names{"From the AI (exact)", "Flat ground up to the horizon"}, data{"ai", "ground"};
    if (!ai) {
        names.removeFirst();
        data.removeFirst();
    }
    combo("source", {}, names, data);
    if (!ai)
        note("With a depth pack (Preferences > Local Models), fog also goes behind trees, houses and people.");
    slider("horizon", "Horizon", 0, 100, 45, " %", "How far down the picture the horizon is");
    heading("Fog");
    slider("density", "Density", 0, 100, 60);
    slider("start", "Begins", 0, 100, 10, {}, "0 = right in front of the camera, 100 = far away");
    slider("low", "Near the Ground", 0, 100, 20, {}, "To the right, the fog lies low and leaves the sky clear");
    slider("patches", "Patches", 0, 100, 35, {}, "From even fog to drifting swaths");
    slider("size", "Patch Size", 0, 100, 50);
    slider("glow", "Glow", 0, 100, 25, {}, "Bright things light up the fog around them");
    color("color", "Color", QColor("#d8dde4"));
    slider("seed", "Pattern", 1, 100, 1);
    button("Color from the Picture", "Takes the color of the light far away", [this] {
        // The brightest part of the band around the horizon.
        const int y0 = int(m_small.height() * num("horizon") / 100.0);
        double r = 0, g = 0, b = 0, n = 0;
        for (int y = std::max(0, y0 - m_small.height() / 12); y < std::min(m_small.height(), y0 + m_small.height() / 40 + 1); ++y)
            for (int x = 0; x < m_small.width(); x += 2) {
                const QRgb c = m_small.pixel(x, y);
                const double w = std::pow(qGray(c) / 255.0, 3);
                r += qRed(c) * w, g += qGreen(c) * w, b += qBlue(c) * w, n += w;
            }
        if (n > 0) {
            QColor c = QColor::fromRgb(int(r / n), int(g / n), int(b / n)).toHsv();
            c.setHsv(std::max(0, c.hue()), c.saturation() * 2 / 3, std::max(200, c.value()));
            set("color", c.name());
        }
    });
    setBefore(m_small);
    changed = [this](const QString& key) {
        if ((key.isEmpty() || key == "source") && !useDepth(text("source")) && text("source") != "ground")
            set("source", "ground");
        if (key == "horizon" && m_source == "ground")
            m_depth = DepthTools::flatGround(m_small.size(), num("horizon") / 100);
    };
    connect(this, &PreviewDialog::aboutToRender, this, [this] {
        render = [small = m_small, depth = m_depth](const QJsonObject& s) {
            const QImage f = DepthTools::fog(small, depth, s);
            QImage out = small;
            QPainter p(&out);
            p.drawImage(0, 0, f);
            return out;
        };
    });
    finish();
    showPicture(m_small);
    if (!useDepth(text("source")))
        set("source", "ground");
}

bool FogDialog::useDepth(const QString& source)
{
    if (source == m_source)
        return true;
    if (source == "ground") {
        m_depth = DepthTools::flatGround(m_small.size(), num("horizon") / 100);
        m_source = source;
        return true;
    }
    QString why;
    const QImage d = m_depthFor(source, isVisible() ? this : parentWidget(), &why);
    if (d.isNull()) {
        if (!why.isEmpty() && why != "Cancelled.")
            QMessageBox::information(isVisible() ? this : parentWidget(), windowTitle(), why);
        return false;
    }
    m_depth = d;
    m_source = source;
    return true;
}

QImage FogDialog::result() const { return DepthTools::fog(m_picture, m_depth, values()); }

// ------------------------------------------------------------------ old photos

RepairDialog::RepairDialog(const QImage& picture, QWidget* parent) : PreviewDialog("Repair Old Photo", "repair", parent), m_picture(picture.convertToFormat(QImage::Format_ARGB32_Premultiplied))
{
    m_painted = QImage(m_picture.size(), QImage::Format_Grayscale8);
    m_painted.fill(0);
    m_erased = m_painted.copy();
    heading("Find Damage");
    slider("sensitivity", "Sensitivity", 0, 100, 50, {}, "To the right, fainter scratches are found too");
    slider("width", "Widest Scratch", 1, 20, 6, {}, "In thousandths of the picture's longer side");
    check("light", "Light scratches, dust and cracks", true);
    check("dark", "Dark scratches and spots", false);
    heading("Mark by Hand");
    choice("brush", "Brush", {"Mark damage", "Keep as it is"}, 0, "Paint over tears and holes; the red areas are repaired");
    slider("size", "Brush Size", 2, 300, 30, " px");
    button("Clear What I Painted", {}, [this] {
        m_painted.fill(0);
        m_erased.fill(0);
        again(0);
    });
    heading("Picture");
    check("preview", "Show the repaired picture", false, "Large holes are filled when you click Repair");
    slider("unfade", "Faded Colors", 0, 100, 0, " %", "Brings back the colors and contrast of a faded print");
    canvas()->setView(MaskCanvas::Overlay);
    canvas()->setOverlayColor(QColor(255, 40, 40), true);
    canvas()->setStrength(0.7);
    canvas()->setBrush(num("size"));
    setBefore(m_picture);
    changed = [this](const QString& key) {
        if (key.isEmpty() || key == "sensitivity" || key == "width" || key == "light" || key == "dark")
            m_stale = true;
        canvas()->setBrush(num("size"));
        canvas()->setBrushSign(num("brush") > 0 ? -1 : 1);
    };
    connect(this, &PreviewDialog::aboutToRender, this, [this] {
        struct Out {
            QImage found, mask;
        };
        auto out = std::make_shared<Out>();
        render = [out, pic = m_picture, found = m_stale ? QImage() : m_found, painted = m_painted, erased = m_erased](const QJsonObject& s) {
            out->found = found.isNull() ? PhotoRepair::findDamage(pic, s.value("sensitivity").toInt(), s.value("width").toInt(), s.value("light").toBool(), s.value("dark").toBool()) : found;
            out->mask = out->found.copy();
            for (int y = 0; y < pic.height(); ++y) {
                uchar* m = out->mask.scanLine(y);
                const uchar *a = painted.constScanLine(y), *b = erased.constScanLine(y);
                for (int x = 0; x < pic.width(); ++x)
                    m[x] = uchar(std::max<int>(m[x], a[x]) * (255 - b[x]) / 255);
            }
            QImage img = pic;
            if (s.value("preview").toBool())
                img = PhotoRepair::fillNarrow(pic, out->mask, PhotoRepair::narrowReach(pic.size()) * 3, nullptr);
            if (const int u = s.value("unfade").toInt())
                img = PhotoRepair::unfade(img, u, out->mask);
            return img;
        };
        rendered = [this, out](const QImage& img) {
            m_found = out->found;
            m_mask = out->mask;
            canvas()->setPicture(img);
            canvas()->setMask(m_mask);
            canvas()->setView(on("preview") ? MaskCanvas::Picture : MaskCanvas::Overlay);
        };
        m_stale = false;
    });
    connect(canvas(), &MaskCanvas::pressed, this, [this](QPointF at, Qt::KeyboardModifiers) {
        m_last = at;
        paint(at);
    });
    connect(canvas(), &MaskCanvas::dragged, this, [this](QPointF at) { paint(at); });
    connect(canvas(), &MaskCanvas::released, this, [this] { again(0); });
    finish("Repair");
    showPicture(m_picture);
}

void RepairDialog::paint(QPointF at)
{
    const bool keep = num("brush") > 0;
    for (int pass = 0; pass < 3; ++pass) {
        // Marked by hand and kept by hand: the later one counts. (The third is what the canvas shows.)
        QImage& img = pass == 0 ? m_painted : pass == 1 ? m_erased : m_mask;
        if (img.isNull())
            continue;
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing);
        const bool white = pass == 1 ? keep : !keep;
        p.setPen(QPen(white ? Qt::white : Qt::black, num("size"), Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QLineF(m_last, at + QPointF(0.01, 0)));
    }
    m_last = at;
    canvas()->setMask(m_mask);
}

// ------------------------------------------------------------------ negatives

NegativeDialog::NegativeDialog(const QImage& picture, const QJsonObject& params, QWidget* parent)
    : PreviewDialog("Film Negative", {}, parent)
{
    m_small = smaller(picture.convertToFormat(QImage::Format_ARGB32_Premultiplied), 1600, &m_scale);
    choice("kind", "Film", {"Color negative", "Black-and-white negative"}, 0);
    color("base", "Film Color", FilmNegative::findBase(m_small), "The clear part of the film, usually orange");
    auto* pick = button("Pick the Film Color in the Picture", "Click the clear edge between two frames", [this] { m_picking = true; });
    Q_UNUSED(pick);
    button("Measure Again", "Works out black, white and the colors from the whole picture", [this] {
        measure();
        again();
    });
    heading("Print");
    slider("brightness", "Brightness", -100, 100, 0);
    slider("contrast", "Contrast", -100, 100, 0);
    slider("warmth", "Cooler - Warmer", -100, 100, 0);
    slider("tint", "Green - Magenta", -100, 100, 0);
    slider("saturation", "Saturation", -100, 100, 0);
    note("Tip: crop away the film holder first, or leave a bit of the clear film at the edge: it shows the film's own color.");
    setBefore(m_small);
    changed = [this](const QString& key) {
        if (key.isEmpty() || key == "kind" || key == "base")
            measure();
    };
    connect(this, &PreviewDialog::aboutToRender, this, [this] {
        render = [small = m_small, p = this->params()](const QJsonObject&) {
            auto f = Filters::util::toF(small);
            FilmNegative::run(f, p);
            QImage out = small;
            Filters::util::fromF(f, out);
            return out;
        };
    });
    connect(canvas(), &MaskCanvas::pressed, this, [this](QPointF at, Qt::KeyboardModifiers) {
        if (!m_picking)
            return;
        m_picking = false;
        const QRect r = QRect(at.toPoint() - QPoint(3, 3), QSize(7, 7)) & m_small.rect();
        if (r.isEmpty())
            return;
        int s[3] = {0, 0, 0}, n = 0;
        for (int y = r.top(); y <= r.bottom(); ++y)
            for (int x = r.left(); x <= r.right(); ++x, ++n) {
                const QRgb c = m_small.pixel(x, y);
                s[0] += qRed(c), s[1] += qGreen(c), s[2] += qBlue(c);
            }
        set("base", QColor(s[0] / n, s[1] / n, s[2] / n).name());
    });
    finish();
    if (params.contains("low")) {
        setAll(params);
        m_measured = {{"low", params.value("low")}, {"high", params.value("high")}};
        again(0);
    } else {
        measure();
    }
}

void NegativeDialog::measure()
{
    const QJsonObject m = FilmNegative::measured(m_small, {{"kind", num("kind")}, {"base", text("base")}});
    m_measured = {{"low", m.value("low")}, {"high", m.value("high")}};
}

QJsonObject NegativeDialog::params() const
{
    QJsonObject p = values();
    p["low"] = m_measured.value("low");
    p["high"] = m_measured.value("high");
    return p;
}
