// The Camera Raw window's newer parts: noise removal, Point Color, fringes, Geometry, Calibration, spot removal,
// subject and sky masks, presets, snapshots and the filmstrip. Settings: see CameraRawPrep.h and CameraRaw.h.
#include "CameraRaw.h"
#include "CameraRawPrep.h"
#include "CameraRawPresets.h"
#include "DepthTools.h"
#include "ExtraFormats.h"
#include "LensBlur.h"
#include "ai/AiCatalog.h"
#include "ai/AiClient.h"
#include "ai/AiEdit.h"
#include "dialogs/CameraRawDialog.h"

#include <QApplication>
#include <QBuffer>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace {

constexpr double kPi = 3.14159265358979323846;

QLabel* note(const QString& text, QWidget* parent)
{
    auto* l = new QLabel(text, parent);
    l->setWordWrap(true);
    l->setStyleSheet("color: #9a9a9a;");
    return l;
}

QString pngText(const QImage& mask)
{
    // 1600 px on the long side is plenty: the mask is smoothed back up when it is used.
    QImage m = mask;
    if (std::max(m.width(), m.height()) > 1600)
        m = m.scaled(1600, 1600, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    m = m.convertToFormat(QImage::Format_Grayscale8);
    QByteArray png;
    QBuffer b(&png);
    b.open(QIODevice::WriteOnly);
    m.save(&b, "PNG");
    return QString::fromLatin1(png.toBase64());
}

} // namespace

CameraRawDialog::~CameraRawDialog()
{
    m_timer->stop();
    m_watch.disconnect(this);
    m_watch.waitForFinished();
}

void CameraRawDialog::setPicture(const QImage& src, QPoint offset, QSize docSize, const QString& info)
{
    m_src = src;
    m_offset = offset;
    m_docSize = docSize;
    const int maxSide = 1400;
    m_smallScale = std::min(1.0, double(maxSide) / std::max({1, src.width(), src.height()}));
    m_small = m_smallScale < 1 ? src.scaled(src.size() * m_smallScale, Qt::KeepAspectRatio, Qt::SmoothTransformation) : src;
    m_smallScale = double(m_small.width()) / std::max(1, src.width());
    m_center = QPointF(src.width() / 2.0, src.height() / 2.0);
    m_shown = QImage();
    m_overlay = QImage();
    m_mask = m_comp = m_spot = m_point = -1;
    m_infoLabel->setText(info + QString("   %1 × %2 px%3").arg(src.width()).arg(src.height()).arg(src.depth() == 64 ? ", 16 bits" : ", 8 bits"));
}

QImage CameraRawDialog::base(bool full) const
{
    return full ? CameraRaw::prepare(m_src, m_params, 1.0, m_offset, m_docSize)
                : CameraRaw::prepare(m_small, m_params, m_smallScale, m_offset, m_docSize);
}

QColor CameraRawDialog::pickColor(QPointF pos) const
{
    const QPointF img = viewTransform().inverted().map(pos);
    const QImage b = base(m_actual);
    const double k = m_actual ? 1.0 : m_smallScale;
    // The average of a few pixels: single ones are noisy.
    double r = 0, g = 0, bl = 0;
    int n = 0;
    for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx) {
            const QPoint q(int(img.x() * k) + dx, int(img.y() * k) + dy);
            if (!b.rect().contains(q))
                continue;
            const QColor c = b.pixelColor(q);
            r += c.redF();
            g += c.greenF();
            bl += c.blueF();
            ++n;
        }
    return n ? QColor::fromRgbF(float(r / n), float(g / n), float(bl / n)) : QColor(Qt::gray);
}

// ---------------------------------------------------------------- noise
void CameraRawDialog::buildNoise(QVBoxLayout* l)
{
    slider(l, "denoise", "Remove Noise", 0, 100, 0);
    auto* row = new QHBoxLayout;
    m_noiseAi = new QPushButton("Use AI", this);
    m_noiseAi->setToolTip("Work out a clean version of this picture with the offline AI.\n"
                          "It keeps more detail than the quick method, but takes a while on large photos.");
    m_noiseLabel = note({}, this);
    row->addWidget(m_noiseAi);
    row->addWidget(m_noiseLabel, 1);
    l->addLayout(row);
    connect(m_noiseAi, &QPushButton::clicked, this, &CameraRawDialog::aiDenoise);
}

void CameraRawDialog::setAiDenoiseAllowed(bool on)
{
    m_aiDenoiseOk = on;
    syncNoise();
}

void CameraRawDialog::syncNoise()
{
    if (!m_noiseLabel)
        return;
    const bool has = AiClient::hasTask(AiCatalog::kDenoise);
    m_noiseAi->setEnabled(m_aiDenoiseOk && has);
    if (!m_aiDenoiseOk)
        m_noiseLabel->setText("Smart Filters use the quick method.");
    else if (!has)
        m_noiseLabel->setText("The AI version needs the add-on in Preferences > Local Models.");
    else if (m_params.value("denoiseAi").toBool())
        m_noiseLabel->setText(CameraRaw::hasDenoised(m_src) ? "AI version in use." : "The AI version is made when you click OK.");
    else
        m_noiseLabel->setText("Quick method in use.");
}

void CameraRawDialog::aiDenoise()
{
    if (!CameraRaw::hasDenoised(m_src)) {
        m_watch.waitForFinished();
        QString why;
        const QImage clean = AiEdit::denoise(m_src, this, &why);
        if (clean.isNull()) {
            if (why != "Cancelled.")
                QMessageBox::information(this, "Remove Noise", why);
            return;
        }
        CameraRaw::setDenoised(m_src, clean);
        CameraRaw::setDenoised(m_small, m_smallScale < 1 ? clean.scaled(m_small.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation) : clean);
    }
    m_params["denoiseAi"] = true;
    if (m_params.value("denoise").toDouble() <= 0) {
        m_params["denoise"] = 70;
        m_setters["denoise"](70);
    }
    syncNoise();
    changed();
}

// ---------------------------------------------------------------- Point Color
void CameraRawDialog::buildPointColor(QVBoxLayout* l)
{
    l->addSpacing(6);
    l->addWidget(new QLabel("<b>Point Color</b>", this));
    auto* row = new QHBoxLayout;
    m_pointPick = new QToolButton(this);
    m_pointPick->setText("Pick a Color");
    m_pointPick->setCheckable(true);
    m_pointPick->setToolTip("Click a color in the picture, then change just that color (up to eight)");
    row->addWidget(m_pointPick);
    m_pointRow = new QWidget(this);
    auto* sw = new QHBoxLayout(m_pointRow);
    sw->setContentsMargins(0, 0, 0, 0);
    sw->setSpacing(3);
    row->addWidget(m_pointRow, 1);
    l->addLayout(row);
    connect(m_pointPick, &QToolButton::toggled, this, [this](bool on) {
        if (on && m_guideBtn)
            m_guideBtn->setChecked(false);
        m_view->setCursor(on ? Qt::CrossCursor : Qt::ArrowCursor);
    });
    m_pointBox = new QWidget(this);
    auto* pl = new QVBoxLayout(m_pointBox);
    pl->setContentsMargins(0, 0, 0, 0);
    pl->setSpacing(1);
    m_extraSetters["pc:hue"] = makeSlider(pl, "Hue Shift", -100, 100, 0, 0, "#e03030, #e0e030, #30c0c0", [this](double v) { setPoint("hue", v); });
    m_extraSetters["pc:sat"] = makeSlider(pl, "Saturation Shift", -100, 100, 0, 0, "#888, #e04080", [this](double v) { setPoint("sat", v); });
    m_extraSetters["pc:lum"] = makeSlider(pl, "Luminance Shift", -100, 100, 0, 0, "#000, #fff", [this](double v) { setPoint("lum", v); });
    m_extraSetters["pc:range"] = makeSlider(pl, "Range", 0, 100, 50, 0, {}, [this](double v) { setPoint("range", v); });
    auto* r2 = new QHBoxLayout;
    m_pointShow = new QCheckBox("Show what changes", this);
    auto* del = new QPushButton("Remove", this);
    r2->addWidget(m_pointShow, 1);
    r2->addWidget(del);
    pl->addLayout(r2);
    l->addWidget(m_pointBox);
    connect(m_pointShow, &QCheckBox::toggled, this, [this] { changed(); });
    connect(del, &QPushButton::clicked, this, [this] {
        QJsonArray a = points();
        if (m_point < 0 || m_point >= a.size())
            return;
        a.removeAt(m_point);
        m_params["pointColors"] = a;
        m_point = std::min(m_point, int(a.size()) - 1);
        syncPoints();
        changed();
    });
}

void CameraRawDialog::setPoint(const QString& key, double v)
{
    QJsonArray a = points();
    if (m_loading || m_point < 0 || m_point >= a.size())
        return;
    QJsonObject o = a.at(m_point).toObject();
    o[key] = v;
    a[m_point] = o;
    m_params["pointColors"] = a;
    changed();
}

void CameraRawDialog::syncPoints()
{
    if (!m_pointRow)
        return;
    const QJsonArray a = points();
    if (m_point >= a.size() || (m_point < 0 && !a.isEmpty()))
        m_point = int(a.size()) - 1;
    auto* sw = static_cast<QHBoxLayout*>(m_pointRow->layout());
    while (QLayoutItem* it = sw->takeAt(0)) {
        if (it->widget())
            it->widget()->deleteLater();
        delete it;
    }
    for (int i = 0; i < a.size(); ++i) {
        const QJsonObject o = a.at(i).toObject();
        auto* b = new QToolButton(m_pointRow);
        b->setFixedSize(20, 20);
        b->setStyleSheet(QString("/*color*/background: %1; border: 2px solid %2; border-radius: 3px;")
                             .arg(QColor::fromRgbF(float(o.value("r").toDouble()), float(o.value("g").toDouble()), float(o.value("b").toDouble())).name(),
                                  i == m_point ? "#ffffff" : "#555555"));
        connect(b, &QToolButton::clicked, this, [this, i] {
            m_point = i;
            // The row is rebuilt, so not while its own button is still being clicked.
            QTimer::singleShot(0, this, [this] {
                syncPoints();
                changed();
            });
        });
        sw->addWidget(b);
    }
    sw->addStretch();
    const bool has = m_point >= 0;
    m_pointBox->setVisible(has);
    const bool was = m_loading;
    m_loading = true;
    const QJsonObject o = has ? a.at(m_point).toObject() : QJsonObject();
    m_extraSetters["pc:hue"](o.value("hue").toDouble());
    m_extraSetters["pc:sat"](o.value("sat").toDouble());
    m_extraSetters["pc:lum"](o.value("lum").toDouble());
    m_extraSetters["pc:range"](o.value("range").toDouble(50));
    m_loading = was;
}

// ---------------------------------------------------------------- fringes, calibration
void CameraRawDialog::buildFringes(QVBoxLayout* l)
{
    l->addWidget(new QLabel("<b>Defringe</b>", this));
    const QString hues = "#e03030, #e0e030, #30e030, #30e0e0, #3030e0, #e030e0, #e03030";
    slider(l, "fringePurple", "Purple Amount", 0, 20, 0);
    slider(l, "fringePurpleFrom", "Purple from", 200, 360, 250, 0, "#3080e0, #3030e0, #a030e0, #e030a0, #e03030");
    slider(l, "fringePurpleTo", "Purple to", 200, 360, 325, 0, "#3080e0, #3030e0, #a030e0, #e030a0, #e03030");
    slider(l, "fringeGreen", "Green Amount", 0, 20, 0);
    slider(l, "fringeGreenFrom", "Green from", 40, 200, 90, 0, "#e0a030, #a0e030, #30e030, #30e0a0, #30a0e0");
    slider(l, "fringeGreenTo", "Green to", 40, 200, 170, 0, "#e0a030, #a0e030, #30e030, #30e0a0, #30a0e0");
}

void CameraRawDialog::buildCalibration(QVBoxLayout* l)
{
    l->addWidget(new QLabel("<b>Shadows</b>", this));
    slider(l, "calShadowTint", "Tint", -100, 100, 0, 0, "#40b040, #c040c0");
    struct P { const char *title, *key, *hue, *sat; };
    for (const P& p : {P{"Red Primary", "calRed", "#e030a0, #e03030, #e0a030", "#808080, #e03030"},
                       P{"Green Primary", "calGreen", "#c0d030, #30c030, #30c0c0", "#808080, #30c030"},
                       P{"Blue Primary", "calBlue", "#30a0e0, #3040e0, #a030e0", "#808080, #3040e0"}}) {
        l->addWidget(new QLabel(QString("<b>%1</b>").arg(p.title), this));
        slider(l, QString(p.key) + "Hue", "Hue", -100, 100, 0, 0, p.hue);
        slider(l, QString(p.key) + "Sat", "Saturation", -100, 100, 0, 0, p.sat);
    }
}

// ---------------------------------------------------------------- Geometry
void CameraRawDialog::buildGeometry(QVBoxLayout* l)
{
    auto* row = new QHBoxLayout;
    row->addWidget(new QLabel("Upright", this));
    m_upright = new QComboBox(this);
    m_upright->addItem("Off", "off");
    m_upright->addItem("Auto", "auto");
    m_upright->addItem("Level", "level");
    m_upright->addItem("Vertical", "vertical");
    m_upright->addItem("Full", "full");
    m_upright->addItem("Guided", "guided");
    m_upright->setToolTip("Auto: balanced correction\nLevel: turns only, for a tilted horizon\nVertical: also makes walls stand upright\n"
                          "Full: also turns a wall to face you\nGuided: you draw lines that should be upright or level");
    row->addWidget(m_upright, 1);
    m_guideBtn = new QToolButton(this);
    m_guideBtn->setText("Draw Guides");
    m_guideBtn->setCheckable(true);
    row->addWidget(m_guideBtn);
    l->addLayout(row);
    m_uprightNote = note({}, this);
    l->addWidget(m_uprightNote);
    slider(l, "tVertical", "Vertical", -100, 100, 0);
    slider(l, "tHorizontal", "Horizontal", -100, 100, 0);
    slider(l, "tRotate", "Rotate", -45, 45, 0, 1);
    slider(l, "tAspect", "Aspect", -100, 100, 0);
    slider(l, "tScale", "Scale", 50, 150, 100);
    slider(l, "tOffsetX", "Offset X", -100, 100, 0, 1);
    slider(l, "tOffsetY", "Offset Y", -100, 100, 0, 1);
    m_fill = new QCheckBox("Fill the frame", this);
    m_fill->setToolTip("Zoom in just enough that no empty corners show");
    m_fill->setChecked(true);
    l->addWidget(m_fill);
    connect(m_fill, &QCheckBox::toggled, this, [this](bool on) {
        if (m_loading)
            return;
        m_params["tFill"] = on ? 1 : 0;
        changed();
    });
    connect(m_upright, qOverload<int>(&QComboBox::activated), this, [this](int) { straighten(m_upright->currentData().toString()); });
    connect(m_guideBtn, &QToolButton::toggled, this, [this](bool on) {
        if (on) {
            m_pointPick->setChecked(false);
            if (m_params.value("uprightMode").toString() != "guided")
                straighten("guided");
        }
        m_view->setCursor(on ? Qt::CrossCursor : Qt::ArrowCursor);
        m_view->update();
    });
}

void CameraRawDialog::straighten(const QString& mode)
{
    m_params["uprightMode"] = mode;
    m_params.remove("upright");
    QString msg;
    if (mode != "off") {
        std::vector<QLineF> lines;
        if (mode == "guided") {
            for (const QJsonValue& v : m_params.value("guides").toArray()) {
                const QJsonArray g = v.toArray();
                lines.push_back(QLineF(g.at(0).toDouble() * m_docSize.width(), g.at(1).toDouble() * m_docSize.height(),
                                       g.at(2).toDouble() * m_docSize.width(), g.at(3).toDouble() * m_docSize.height()));
            }
            msg = lines.empty() ? "Click Draw Guides, then drag along edges that should be upright or level. Two to four lines work best."
                                : QString("%1 guide%2. Draw again to add one; Delete takes the last one away.").arg(lines.size()).arg(lines.size() == 1 ? "" : "s");
        } else {
            QApplication::setOverrideCursor(Qt::WaitCursor);
            QJsonObject lens = m_params;
            for (const char* k : {"tVertical", "tHorizontal", "tRotate", "tAspect", "tScale", "tOffsetX", "tOffsetY", "spots"})
                lens.remove(k);
            const QImage flat = CameraRaw::prepare(m_small, lens, m_smallScale, m_offset, m_docSize);
            for (const QLineF& q : CameraRaw::findLines(flat))
                lines.push_back(QLineF(q.p1() / m_smallScale + m_offset, q.p2() / m_smallScale + m_offset));
            QApplication::restoreOverrideCursor();
        }
        const double focal = m_params.value("lensFocal").toDouble() * m_params.value("lensCrop").toDouble() / 21.63;
        const QJsonArray h = lines.empty() ? QJsonArray() : CameraRaw::solveUpright(mode, lines, m_docSize, focal);
        if (!h.isEmpty())
            m_params["upright"] = h;
        else if (mode != "guided")
            msg = "No clear straight lines were found. Try Guided.";
    }
    m_uprightNote->setText(msg);
    m_uprightNote->setVisible(!msg.isEmpty());
    syncExtras();
    changed();
}

void CameraRawDialog::syncExtras()
{
    if (!m_upright)
        return;
    const bool was = m_loading;
    m_loading = true;
    m_fill->setChecked(m_params.value("tFill").toDouble(1) != 0);
    const QString mode = m_params.value("uprightMode").toString("off");
    m_upright->setCurrentIndex(std::max(0, m_upright->findData(mode)));
    if (mode == "off")
        m_uprightNote->setVisible(false);
    m_loading = was;
    syncPoints();
    syncSpots();
    syncNoise();
    fillSnapshots();
}

// ---------------------------------------------------------------- where spots and guides are
QPointF CameraRawDialog::toFlat(QPointF w) const
{
    const QPointF f = toDocFraction(w);
    const QPointF q = CameraRaw::transformFor(m_params, m_docSize).inverted().map(QPointF(f.x() * m_docSize.width(), f.y() * m_docSize.height()));
    return QPointF(q.x() / std::max(1, m_docSize.width()), q.y() / std::max(1, m_docSize.height()));
}

QPointF CameraRawDialog::fromFlat(QPointF f) const
{
    const QPointF q = CameraRaw::transformFor(m_params, m_docSize).map(QPointF(f.x() * m_docSize.width(), f.y() * m_docSize.height()));
    return fromDocFraction(QPointF(q.x() / std::max(1, m_docSize.width()), q.y() / std::max(1, m_docSize.height())));
}

QPolygonF CameraRawDialog::spotOutline(double x, double y, double r) const
{
    QPolygonF poly;
    const double ry = r * m_docSize.width() / std::max(1, m_docSize.height());
    for (int i = 0; i < 40; ++i) {
        const double a = 2 * kPi * i / 40;
        poly << fromFlat(QPointF(x + r * std::cos(a), y + ry * std::sin(a)));
    }
    return poly;
}

// ---------------------------------------------------------------- Spots
QWidget* CameraRawDialog::buildSpotPanel()
{
    auto* w = new QWidget(this);
    auto* l = new QVBoxLayout(w);
    l->setContentsMargins(6, 4, 10, 4);
    l->setSpacing(3);
    l->addWidget(new QLabel("<b>Spot Removal</b>", w));
    l->addWidget(note("Click a spot in the picture: it is covered with a matching place nearby. Drag the green circle to copy from somewhere "
                      "else. The [ and ] keys change the size.", w));
    auto* row = new QHBoxLayout;
    row->addWidget(new QLabel("Method", w));
    m_spotType = new QComboBox(w);
    m_spotType->addItem("Heal (blends in)", "heal");
    m_spotType->addItem("Clone (exact copy)", "clone");
    row->addWidget(m_spotType, 1);
    l->addLayout(row);
    connect(m_spotType, qOverload<int>(&QComboBox::activated), this, [this](int) { setSpot("type", m_spotType->currentData().toString()); });
    m_extraSetters["sp:size"] = makeSlider(l, "Size", 4, 800, m_spotSize, 0, {}, [this](double v) {
        m_spotSize = v;
        setSpot("r", v / 2 / std::max(1, m_docSize.width()));
        m_view->update();
    });
    m_extraSetters["sp:feather"] = makeSlider(l, "Feather", 0, 100, m_spotFeather, 0, {}, [this](double v) {
        m_spotFeather = v;
        setSpot("feather", v);
    });
    m_extraSetters["sp:opacity"] = makeSlider(l, "Opacity", 0, 100, m_spotOpacity, 0, {}, [this](double v) {
        m_spotOpacity = v;
        setSpot("opacity", v);
    });
    auto* b = new QHBoxLayout;
    auto* other = new QPushButton("Another Source", w);
    other->setToolTip("Look for a different place to copy from");
    auto* del = new QPushButton("Remove", w);
    auto* all = new QPushButton("Remove All", w);
    b->addWidget(other);
    b->addWidget(del);
    b->addWidget(all);
    l->addLayout(b);
    connect(other, &QPushButton::clicked, this, [this] {
        QJsonArray a = spots();
        if (m_spot < 0 || m_spot >= a.size())
            return;
        QJsonObject s = a.at(m_spot).toObject();
        // Its present source counts as taken, so the next best place is found.
        QJsonArray taken = a;
        taken.append(QJsonObject{{"x", s.value("sx")}, {"y", s.value("sy")}, {"r", s.value("r")}});
        const QPointF q = CameraRaw::findSpotSource(m_small, QPointF(s.value("x").toDouble(), s.value("y").toDouble()), s.value("r").toDouble(), taken);
        s["sx"] = q.x();
        s["sy"] = q.y();
        a[m_spot] = s;
        setSpots(a);
    });
    connect(del, &QPushButton::clicked, this, [this] {
        QJsonArray a = spots();
        if (m_spot < 0 || m_spot >= a.size())
            return;
        a.removeAt(m_spot);
        m_spot = std::min(m_spot, int(a.size()) - 1);
        setSpots(a);
    });
    connect(all, &QPushButton::clicked, this, [this] {
        m_spot = -1;
        setSpots({});
    });
    l->addSpacing(8);
    m_spotShow = new QCheckBox("Visualize Spots", w);
    m_spotShow->setToolTip("Shows the picture so that dust and marks light up");
    l->addWidget(m_spotShow);
    makeSlider(l, "Threshold", 0, 100, m_spotThreshold, 0, {}, [this](double v) {
        m_spotThreshold = v;
        changed();
    });
    connect(m_spotShow, &QCheckBox::toggled, this, [this] { changed(); });
    l->addStretch();
    return w;
}

void CameraRawDialog::setSpots(const QJsonArray& a)
{
    if (a.isEmpty())
        m_params.remove("spots");
    else
        m_params["spots"] = a;
    syncSpots();
    changed();
    m_view->update();
}

void CameraRawDialog::setSpot(const QString& key, const QJsonValue& v)
{
    QJsonArray a = spots();
    if (m_loading || m_spot < 0 || m_spot >= a.size())
        return;
    QJsonObject s = a.at(m_spot).toObject();
    s[key] = v;
    a[m_spot] = s;
    m_params["spots"] = a;
    changed();
    m_view->update();
}

void CameraRawDialog::syncSpots()
{
    if (!m_spotType)
        return;
    const QJsonArray a = spots();
    if (m_spot >= a.size())
        m_spot = int(a.size()) - 1;
    if (m_spot < 0)
        return;
    const bool was = m_loading;
    m_loading = true;
    const QJsonObject s = a.at(m_spot).toObject();
    m_spotSize = s.value("r").toDouble() * 2 * m_docSize.width();
    m_spotFeather = s.value("feather").toDouble(40);
    m_spotOpacity = s.value("opacity").toDouble(100);
    m_spotType->setCurrentIndex(s.value("type").toString() == "clone" ? 1 : 0);
    m_extraSetters["sp:size"](m_spotSize);
    m_extraSetters["sp:feather"](m_spotFeather);
    m_extraSetters["sp:opacity"](m_spotOpacity);
    m_loading = was;
}

// ---------------------------------------------------------------- mouse and keys for the extras
bool CameraRawDialog::extraPress(QMouseEvent* e)
{
    const QPointF pos = e->position();
    if (m_mode == EditMode && m_pointPick->isChecked()) {
        QJsonArray a = points();
        if (a.size() >= 8)
            a.removeAt(0);
        const QColor c = pickColor(pos);
        a.append(QJsonObject{{"r", c.redF()}, {"g", c.greenF()}, {"b", c.blueF()}, {"hue", 0}, {"sat", 0}, {"lum", 0}, {"range", 50}});
        m_params["pointColors"] = a;
        m_point = int(a.size()) - 1;
        m_pointPick->setChecked(false);
        syncPoints();
        changed();
        return true;
    }
    if (m_mode == EditMode && m_guideBtn->isChecked()) {
        m_spotDrag = 2;
        return true;
    }
    if (m_mode != SpotMode)
        return false;
    const QPointF f = toFlat(pos);
    const QJsonArray a = spots();
    auto inside = [&](double x, double y, double r) { return spotOutline(x, y, r).containsPoint(pos, Qt::OddEvenFill); };
    // The selected spot's circles first, then any other spot.
    if (m_spot >= 0 && m_spot < a.size()) {
        const QJsonObject s = a.at(m_spot).toObject();
        const double r = s.value("r").toDouble();
        if (inside(s.value("sx").toDouble(), s.value("sy").toDouble(), r)) {
            m_spotDrag = 1;
            m_spotGrab = QPointF(s.value("sx").toDouble(), s.value("sy").toDouble()) - f;
            return true;
        }
    }
    for (int i = int(a.size()) - 1; i >= 0; --i) {
        const QJsonObject s = a.at(i).toObject();
        if (inside(s.value("x").toDouble(), s.value("y").toDouble(), s.value("r").toDouble())) {
            m_spot = i;
            m_spotDrag = 0;
            m_spotGrab = QPointF(s.value("x").toDouble(), s.value("y").toDouble()) - f;
            syncSpots();
            m_view->update();
            return true;
        }
    }
    if (f.x() < 0 || f.y() < 0 || f.x() > 1 || f.y() > 1)
        return true;
    const double r = m_spotSize / 2 / std::max(1, m_docSize.width());
    const QPointF from = CameraRaw::findSpotSource(m_small, f, r, a);
    QJsonArray n = a;
    n.append(QJsonObject{{"x", f.x()}, {"y", f.y()}, {"sx", from.x()}, {"sy", from.y()}, {"r", r}, {"feather", m_spotFeather},
                         {"opacity", m_spotOpacity}, {"type", m_spotType->currentData().toString()}});
    m_spot = int(n.size()) - 1;
    m_spotDrag = -1;
    setSpots(n);
    return true;
}

bool CameraRawDialog::extraMove(QMouseEvent* e)
{
    const QPointF pos = e->position();
    if (m_mode == EditMode && (m_pointPick->isChecked() || m_guideBtn->isChecked())) {
        m_view->setCursor(Qt::CrossCursor);
        m_lastPos = pos;
        if (m_spotDrag == 2)
            m_view->update();
        return true;
    }
    if (m_mode != SpotMode)
        return false;
    if (!(e->buttons() & Qt::LeftButton) || m_spotDrag < 0 || m_spotDrag > 1 || m_spot < 0) {
        m_view->update();
        return true;
    }
    const QPointF f = toFlat(pos) + m_spotGrab;
    QJsonArray a = spots();
    if (m_spot >= a.size())
        return true;
    QJsonObject s = a.at(m_spot).toObject();
    if (m_spotDrag == 0) {
        s["sx"] = s.value("sx").toDouble() + f.x() - s.value("x").toDouble();
        s["sy"] = s.value("sy").toDouble() + f.y() - s.value("y").toDouble();
        s["x"] = f.x();
        s["y"] = f.y();
    } else {
        s["sx"] = f.x();
        s["sy"] = f.y();
    }
    a[m_spot] = s;
    m_params["spots"] = a;
    changed();
    m_view->update();
    return true;
}

bool CameraRawDialog::extraRelease(QMouseEvent* e)
{
    if (m_mode == EditMode && m_spotDrag == 2) {
        m_spotDrag = -1;
        const QPointF p0 = toFlat(m_pressPos), p1 = toFlat(e->position());
        if (QLineF(m_pressPos, e->position()).length() > 20) {
            QJsonArray g = m_params.value("guides").toArray();
            if (g.size() >= 4)
                g.removeAt(0);
            g.append(QJsonArray{p0.x(), p0.y(), p1.x(), p1.y()});
            m_params["guides"] = g;
            straighten("guided");
        }
        m_view->update();
        return true;
    }
    if (m_mode != SpotMode)
        return false;
    m_spotDrag = -1;
    m_view->update();
    return true;
}

bool CameraRawDialog::extraKey(QKeyEvent* e)
{
    if (e->key() == Qt::Key_B && !e->modifiers()) {
        setMode(SpotMode);
        return true;
    }
    if (e->key() == Qt::Key_P && e->modifiers() == Qt::ShiftModifier) {
        setMode(PresetMode);
        return true;
    }
    if (e->key() == Qt::Key_Escape && m_mode == EditMode && (m_pointPick->isChecked() || m_guideBtn->isChecked())) {
        m_pointPick->setChecked(false);
        m_guideBtn->setChecked(false);
        return true;
    }
    const bool del = e->key() == Qt::Key_Delete || e->key() == Qt::Key_Backspace;
    if (del && m_mode == EditMode && m_guideBtn->isChecked()) {
        QJsonArray g = m_params.value("guides").toArray();
        if (!g.isEmpty())
            g.removeLast();
        m_params["guides"] = g;
        straighten("guided");
        return true;
    }
    if (m_mode != SpotMode)
        return false;
    if (del) {
        QJsonArray a = spots();
        if (m_spot >= 0 && m_spot < a.size()) {
            a.removeAt(m_spot);
            m_spot = std::min(m_spot, int(a.size()) - 1);
            setSpots(a);
        }
        return true;
    }
    if (e->key() == Qt::Key_BracketLeft || e->key() == Qt::Key_BracketRight) {
        const double v = std::clamp(m_spotSize * (e->key() == Qt::Key_BracketRight ? 1.15 : 1 / 1.15), 4.0, 800.0);
        m_spotSize = v;
        m_extraSetters["sp:size"](v);
        setSpot("r", v / 2 / std::max(1, m_docSize.width()));
        m_view->update();
        return true;
    }
    return false;
}

void CameraRawDialog::paintExtras(QPainter& p)
{
    if (m_before)
        return;
    p.setBrush(Qt::NoBrush);
    if (m_mode == EditMode && m_guideBtn && m_guideBtn->isChecked()) {
        auto line = [&](QPointF a, QPointF b) {
            p.setPen(QPen(Qt::black, 4));
            p.drawLine(a, b);
            p.setPen(QPen(QColor(90, 220, 255), 2));
            p.drawLine(a, b);
        };
        for (const QJsonValue& v : m_params.value("guides").toArray()) {
            const QJsonArray g = v.toArray();
            line(fromFlat(QPointF(g.at(0).toDouble(), g.at(1).toDouble())), fromFlat(QPointF(g.at(2).toDouble(), g.at(3).toDouble())));
        }
        if (m_spotDrag == 2)
            line(m_pressPos, m_lastPos);
    }
    if (m_mode != SpotMode)
        return;
    auto ring = [&](const QPolygonF& poly, const QColor& c) {
        p.setPen(QPen(QColor(0, 0, 0, 160), 3));
        p.drawPolygon(poly);
        p.setPen(QPen(c, 1.5));
        p.drawPolygon(poly);
    };
    const QJsonArray a = spots();
    for (int i = 0; i < a.size(); ++i) {
        const QJsonObject s = a.at(i).toObject();
        const double r = s.value("r").toDouble();
        const QPolygonF spot = spotOutline(s.value("x").toDouble(), s.value("y").toDouble(), r);
        if (i == m_spot) {
            const QPolygonF from = spotOutline(s.value("sx").toDouble(), s.value("sy").toDouble(), r);
            const QPointF c0 = spot.boundingRect().center(), c1 = from.boundingRect().center(), d = c1 - c0;
            const double len = std::hypot(d.x(), d.y()), rad = spot.boundingRect().width() / 2;
            if (len > 2 * rad) {
                p.setPen(QPen(QColor(255, 255, 255, 180), 1.2));
                p.drawLine(c0 + d * (rad / len), c1 - d * (rad / len));
            }
            ring(from, QColor(90, 230, 110));
            ring(spot, QColor(255, 80, 70));
        } else {
            ring(spot, QColor(255, 255, 255, 190));
        }
    }
    if (m_hoverIn && m_spotDrag < 0) {
        const QPointF f = toFlat(m_hover);
        p.setPen(QPen(QColor(255, 255, 255, 170), 1, Qt::DashLine));
        p.drawPolygon(spotOutline(f.x(), f.y(), m_spotSize / 2 / std::max(1, m_docSize.width())));
    }
}

// ---------------------------------------------------------------- subject and sky masks
void CameraRawDialog::addAiMask(const QString& type, const QString& op, bool newMask)
{
    m_watch.waitForFinished();
    const QImage pic = base(false).convertToFormat(QImage::Format_ARGB32_Premultiplied);
    QString why;
    if (type == "depth") {
        QImage depth;
        if (AiClient::hasTask(AiCatalog::kDepth)) {
            const AiResult r = AiClient::runWithProgress(this, "Finding depth", AiCatalog::kDepth, pic.convertToFormat(QImage::Format_RGBA8888));
            if (r.ok)
                depth = LensBlur::refineDepth(r.image, pic).convertToFormat(QImage::Format_Grayscale8);
            else
                why = r.error;
            if (depth.isNull()) {
                if (why != "Cancelled.")
                    QMessageBox::information(this, "Masking", why);
                return;
            }
        } else {
            depth = DepthTools::flatGround(pic.size(), 0.45);
            QMessageBox::information(this, "Masking",
                                     "Depth is guessed here: flat ground that reaches the horizon in the middle of the picture. With a depth pack "
                                     "(Preferences > Local Models) the AI measures it, also behind trees, houses and people.");
        }
        if (std::max(depth.width(), depth.height()) > 1200)
            depth = depth.scaled(1200, 1200, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        placeRasterMask({{"type", type}, {"op", op}, {"lo", 0}, {"hi", 40}, {"smooth", 15}}, depth.scaled(pic.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation), "Depth Range", newMask);
        return;
    }
    const QImage part = type == "sky" ? AiEdit::skyMask(pic, this, &why) : AiEdit::subjectMask(pic, this, &why);
    if (part.isNull()) {
        if (why != "Cancelled.")
            QMessageBox::information(this, "Masking", why);
        return;
    }
    placeRasterMask({{"type", type}, {"op", op}, {"invert", type == "background"}}, part, type == "sky" ? "Sky" : type == "background" ? "Background" : "Subject", newMask);
}

// `c`: a part of a mask without its picture yet; `part`: that picture, as large as the preview.
void CameraRawDialog::placeRasterMask(QJsonObject c, const QImage& part, const QString& name, bool newMask)
{
    // The stored picture covers the whole document, whatever part of it this layer fills.
    QImage m = part;
    const QRect here(QPoint(int(m_offset.x() * m_smallScale), int(m_offset.y() * m_smallScale)), part.size());
    const QSize whole = (QSizeF(m_docSize) * m_smallScale).toSize();
    if (here.topLeft() != QPoint() || (whole - part.size()).width() > 1 || (whole - part.size()).height() > 1) {
        m = QImage(whole, QImage::Format_Grayscale8);
        m.fill(0);
        QPainter p(&m);
        p.drawImage(here.topLeft(), part);
    }
    if (m.size() != whole)
        m = m.scaled(whole, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    c["png"] = pngText(m);
    QJsonArray ms = masks();
    if (newMask) {
        ms.append(QJsonObject{{"name", name}, {"amount", 100},
                              {"components", QJsonArray{c}}, {"adj", QJsonObject{}}});
        m_mask = int(ms.size()) - 1;
        m_comp = 0;
    } else {
        QJsonObject mo = ms.at(m_mask).toObject();
        QJsonArray comps = mo.value("components").toArray();
        comps.append(c);
        mo["components"] = comps;
        ms[m_mask] = mo;
        m_comp = int(comps.size()) - 1;
    }
    setMasks(ms);
    refreshMaskList();
}

// ---------------------------------------------------------------- presets and snapshots
QWidget* CameraRawDialog::buildPresetPanel()
{
    auto* w = new QWidget(this);
    auto* l = new QVBoxLayout(w);
    l->setContentsMargins(6, 4, 10, 4);
    l->setSpacing(3);
    l->addWidget(new QLabel("<b>Presets</b>", w));
    l->addWidget(note("Point at a preset to try it, click to use it.", w));
    m_presets = new QTreeWidget(w);
    m_presets->setHeaderHidden(true);
    m_presets->setMouseTracking(true);
    m_presets->viewport()->installEventFilter(this);
    l->addWidget(m_presets, 3);
    connect(m_presets, &QTreeWidget::itemEntered, this, [this](QTreeWidgetItem* it) {
        const QJsonObject add = it->data(0, Qt::UserRole).toJsonObject();
        m_try = QJsonObject();
        if (!add.isEmpty()) {
            m_try = m_params;
            for (auto i = add.begin(); i != add.end(); ++i)
                m_try[i.key()] = i.value();
        }
        changed();
    });
    connect(m_presets, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* it) {
        const QJsonObject add = it->data(0, Qt::UserRole).toJsonObject();
        if (add.isEmpty()) {
            it->setExpanded(!it->isExpanded());
            return;
        }
        QJsonObject p = m_params;
        for (auto i = add.begin(); i != add.end(); ++i)
            p[i.key()] = i.value();
        m_try = QJsonObject();
        setAll(p);
    });
    auto* row = new QHBoxLayout;
    auto* save = new QPushButton("Save…", w);
    save->setToolTip("Keep the present settings as a preset");
    auto* imp = new QPushButton("Import…", w);
    imp->setToolTip("Add presets from .xmp files made by other photo programs");
    auto* del = new QPushButton("Delete", w);
    row->addWidget(save);
    row->addWidget(imp);
    row->addWidget(del);
    l->addLayout(row);
    connect(save, &QPushButton::clicked, this, &CameraRawDialog::savePreset);
    connect(imp, &QPushButton::clicked, this, [this] {
        const QStringList files = QFileDialog::getOpenFileNames(this, "Import Presets", {}, "Presets (*.xmp *.json)");
        QStringList bad;
        for (const QString& f : files) {
            QString why;
            if (CameraRawPresets::import(f, &why).isEmpty())
                bad << QFileInfo(f).fileName() + ": " + why;
        }
        fillPresets();
        if (!bad.isEmpty())
            QMessageBox::information(this, "Import Presets", "Some files could not be added:\n\n" + bad.join("\n"));
    });
    connect(del, &QPushButton::clicked, this, [this] {
        const QTreeWidgetItem* it = m_presets->currentItem();
        const QString file = it ? it->data(0, Qt::UserRole + 1).toString() : QString();
        if (file.isEmpty()) {
            QMessageBox::information(this, "Delete Preset", "Pick one of your own presets first. The built-in ones stay.");
            return;
        }
        if (QMessageBox::question(this, "Delete Preset", QString("Delete the preset \"%1\"?").arg(it->text(0))) != QMessageBox::Yes)
            return;
        CameraRawPresets::remove({{}, {}, {}, file});
        fillPresets();
    });

    l->addSpacing(6);
    l->addWidget(new QLabel("<b>Snapshots</b>", w));
    l->addWidget(note("Keep this version of the settings, try something else, and click to come back.", w));
    m_snapshots = new QListWidget(w);
    l->addWidget(m_snapshots, 1);
    auto* sr = new QHBoxLayout;
    auto* add = new QPushButton("New Snapshot", w);
    auto* rem = new QPushButton("Delete", w);
    sr->addWidget(add);
    sr->addWidget(rem);
    l->addLayout(sr);
    connect(m_snapshots, &QListWidget::itemClicked, this, [this](QListWidgetItem* it) {
        const QJsonArray snaps = m_params.value("snapshots").toArray();
        QJsonObject p = snaps.at(m_snapshots->row(it)).toObject().value("params").toObject();
        p["snapshots"] = snaps;
        // The list is filled again, so not from inside its own click.
        QTimer::singleShot(0, this, [this, p] { setAll(p); });
    });
    connect(add, &QPushButton::clicked, this, [this] {
        QJsonArray snaps = m_params.value("snapshots").toArray();
        QJsonObject p = m_params;
        p.remove("snapshots");
        bool ok = false;
        const QString name = QInputDialog::getText(this, "New Snapshot", "Name", QLineEdit::Normal, QString("Snapshot %1").arg(snaps.size() + 1), &ok);
        if (!ok)
            return;
        snaps.append(QJsonObject{{"name", name.trimmed().isEmpty() ? QString("Snapshot %1").arg(snaps.size() + 1) : name.trimmed()}, {"params", p}});
        m_params["snapshots"] = snaps;
        fillSnapshots();
    });
    connect(rem, &QPushButton::clicked, this, [this] {
        QJsonArray snaps = m_params.value("snapshots").toArray();
        const int r = m_snapshots->currentRow();
        if (r < 0 || r >= snaps.size())
            return;
        snaps.removeAt(r);
        m_params["snapshots"] = snaps;
        fillSnapshots();
    });
    fillPresets();
    return w;
}

bool CameraRawDialog::eventFilter(QObject* o, QEvent* e)
{
    if (m_presets && o == m_presets->viewport() && e->type() == QEvent::Leave && !m_try.isEmpty()) {
        m_try = QJsonObject();
        changed();
    }
    return QDialog::eventFilter(o, e);
}

void CameraRawDialog::fillPresets()
{
    m_presets->clear();
    std::map<QString, QTreeWidgetItem*> heads;
    auto put = [&](const CameraRawPresets::Preset& p, bool mine) {
        const QString key = (mine ? "1" : "0") + p.group;
        QTreeWidgetItem*& head = heads[key];
        if (!head) {
            head = new QTreeWidgetItem(m_presets, {p.group});
            QFont f = head->font(0);
            f.setBold(true);
            head->setFont(0, f);
            head->setExpanded(true);
        }
        auto* it = new QTreeWidgetItem(head, {p.name});
        it->setData(0, Qt::UserRole, p.params);
        it->setData(0, Qt::UserRole + 1, p.file);
    };
    for (const auto& p : CameraRawPresets::user())
        put(p, true);
    for (const auto& p : CameraRawPresets::builtIn())
        put(p, false);
}

void CameraRawDialog::fillSnapshots()
{
    if (!m_snapshots)
        return;
    m_snapshots->clear();
    for (const QJsonValue& v : m_params.value("snapshots").toArray())
        m_snapshots->addItem(v.toObject().value("name").toString());
}

bool CameraRawDialog::askGroups(const QString& title, const QString& okText, QStringList* groups, QString* name, QString* group)
{
    QDialog d(this);
    d.setWindowTitle(title);
    auto* l = new QVBoxLayout(&d);
    QLineEdit *n = nullptr, *g = nullptr;
    if (name) {
        auto* form = new QFormLayout;
        n = new QLineEdit("My Preset", &d);
        n->selectAll();
        g = new QLineEdit(group->isEmpty() ? QString("My Presets") : *group, &d);
        form->addRow("Name", n);
        form->addRow("Group", g);
        l->addLayout(form);
    }
    l->addWidget(new QLabel(name ? "Settings to keep in the preset:" : "Settings to copy:", &d));
    QList<QCheckBox*> boxes;
    for (const auto& gr : CameraRawPresets::groups()) {
        // Spots, crops and masks fit one picture only: offered when copying, off at first.
        const QString id = gr.id;
        const bool own = id == "spots" || id == "crop" || id == "masks" || id == "geometry";
        if (name && own)
            continue;
        auto* c = new QCheckBox(gr.label, &d);
        c->setProperty("id", id);
        c->setChecked(!own && (!name || !CameraRawPresets::pick(m_params, {id}).isEmpty()));
        l->addWidget(c);
        boxes << c;
    }
    auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &d);
    bb->button(QDialogButtonBox::Ok)->setText(okText);
    l->addWidget(bb);
    connect(bb, &QDialogButtonBox::accepted, &d, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    if (d.exec() != QDialog::Accepted)
        return false;
    groups->clear();
    for (const QCheckBox* c : std::as_const(boxes))
        if (c->isChecked())
            *groups << c->property("id").toString();
    if (name) {
        *name = n->text().trimmed();
        *group = g->text().trimmed();
        if (name->isEmpty())
            *name = "My Preset";
    }
    return true;
}

void CameraRawDialog::savePreset()
{
    QStringList groups;
    QString name, group, why;
    if (!askGroups("Save Preset", "Save", &groups, &name, &group))
        return;
    QJsonObject p = CameraRawPresets::withoutPictureSettings(CameraRawPresets::pick(m_params, groups));
    if (p.isEmpty())
        why = "There is nothing to save yet: every setting is at its default.";
    if (!why.isEmpty() || !CameraRawPresets::save(group, name, p, &why)) {
        QMessageBox::information(this, "Save Preset", why);
        return;
    }
    fillPresets();
}

// ---------------------------------------------------------------- filmstrip
CameraRawDialog* CameraRawDialog::forFiles(const QStringList& files, const Loader& load, QWidget* parent)
{
    QList<Photo> photos;
    for (const QString& f : files)
        photos.append({f, CameraRawPresets::recall(f), QFileInfo(f).fileName(), {}, {}, false});
    if (photos.isEmpty())
        return nullptr;
    QImage blank(64, 64, QImage::Format_ARGB32_Premultiplied);
    blank.fill(Qt::darkGray);
    auto* d = new CameraRawDialog(blank, {}, blank.size(), {}, {}, parent);
    d->m_loader = load;
    d->m_photos = photos;
    d->setCropAllowed(true);
    {
        const QSignalBlocker b(d->m_strip);
        for (const Photo& p : std::as_const(photos)) {
            auto* it = new QListWidgetItem(QFileInfo(p.path).fileName(), d->m_strip);
            QPixmap pm(96, 68);
            pm.fill(QColor(60, 60, 60));
            it->setIcon(pm);
            it->setToolTip(QFileInfo(p.path).fileName());
        }
        d->m_strip->setCurrentRow(0);
    }
    d->m_stripBox->show();
    auto* done = d->m_buttons->addButton("Done", QDialogButtonBox::ActionRole);
    done->setToolTip("Keep the settings of every photo without opening any");
    connect(done, &QPushButton::clicked, d, [d] {
        d->m_done = true;
        d->accept();
    });
    d->updateOpenText();
    // The strip's little pictures come in one by one while the window is already in use.
    auto* fill = new QTimer(d);
    connect(fill, &QTimer::timeout, d, [d, fill, i = 0]() mutable {
        if (i >= d->m_photos.size()) {
            fill->stop();
            return;
        }
        const QImage t = i == d->m_photo ? QImage() : ExtraFormats::thumbnail(d->m_photos.at(i).path, QSize(96, 68));
        if (!t.isNull())
            d->m_strip->item(i)->setIcon(QPixmap::fromImage(t));
        ++i;
    });
    fill->start(10);
    d->showPhoto(0);
    return d;
}

void CameraRawDialog::buildStrip(QVBoxLayout* left)
{
    m_stripBox = new QWidget(this);
    auto* row = new QHBoxLayout(m_stripBox);
    row->setContentsMargins(0, 0, 0, 0);
    m_strip = new QListWidget(m_stripBox);
    m_strip->setViewMode(QListView::IconMode);
    m_strip->setFlow(QListView::LeftToRight);
    m_strip->setWrapping(false);
    m_strip->setMovement(QListView::Static);
    m_strip->setIconSize(QSize(96, 68));
    m_strip->setGridSize(QSize(112, 92));
    m_strip->setFixedHeight(116);
    m_strip->setTextElideMode(Qt::ElideMiddle);
    m_strip->setSelectionMode(QAbstractItemView::ExtendedSelection);
    row->addWidget(m_strip, 1);
    auto* col = new QVBoxLayout;
    auto* all = new QPushButton("Select All", m_stripBox);
    auto* sync = new QPushButton("Copy Settings…", m_stripBox);
    sync->setToolTip("Copy this photo's settings to the other selected photos");
    col->addWidget(all);
    col->addWidget(sync);
    col->addStretch();
    row->addLayout(col);
    left->addWidget(m_stripBox);
    m_stripBox->hide();
    connect(all, &QPushButton::clicked, m_strip, &QListWidget::selectAll);
    connect(sync, &QPushButton::clicked, this, &CameraRawDialog::syncPhotos);
    connect(m_strip, &QListWidget::currentRowChanged, this, [this](int row) { showPhoto(row); });
    connect(m_strip, &QListWidget::itemSelectionChanged, this, &CameraRawDialog::updateOpenText);
}

void CameraRawDialog::updateOpenText()
{
    if (m_photos.isEmpty())
        return;
    const int n = std::max(1, int(m_strip->selectedItems().size()));
    setOkText(n == 1 ? QString("Open") : QString("Open %1 Photos").arg(n));
}

void CameraRawDialog::keepPhoto()
{
    if (m_photo < 0 || m_photo >= m_photos.size())
        return;
    m_photos[m_photo].params = m_params;
}

void CameraRawDialog::showPhoto(int i)
{
    if (i < 0 || i >= m_photos.size() || i == m_photo)
        return;
    m_watch.waitForFinished();
    keepPhoto();
    Photo& ph = m_photos[i];
    if (ph.src.isNull()) {
        QApplication::setOverrideCursor(Qt::WaitCursor);
        QString why;
        ph.src = m_loader(ph.path, &ph.info, &why);
        ph.shot = LensProfiles::fromFile(ph.path);
        QApplication::restoreOverrideCursor();
        if (ph.src.isNull()) {
            QMessageBox::warning(this, "Camera Raw", QString("\"%1\" could not be read.\n\n%2").arg(QFileInfo(ph.path).fileName(), why));
            ph.src = QImage(64, 64, QImage::Format_ARGB32_Premultiplied);
            ph.src.fill(Qt::darkGray);
        }
    }
    // Large pictures: only the last three stay in memory.
    m_seenOrder.removeAll(i);
    m_seenOrder.append(i);
    while (m_seenOrder.size() > 3)
        m_photos[m_seenOrder.takeFirst()].src = QImage();
    m_photo = i;
    ph.seen = true;
    m_try = QJsonObject();
    m_loading = true;
    m_params = QJsonObject();
    setPicture(ph.src, {}, ph.src.size(), ph.info);
    m_params = ph.params;
    setShot(ph.shot);
    m_loading = false;
    if (m_mode == CropMode)
        setMode(EditMode);
    setAll(m_params);
    if (m_strip->currentRow() != i)
        m_strip->setCurrentRow(i);
}

void CameraRawDialog::syncPhotos()
{
    QList<int> to;
    for (const QListWidgetItem* it : m_strip->selectedItems())
        if (const int r = m_strip->row(it); r != m_photo)
            to << r;
    if (to.isEmpty()) {
        QMessageBox::information(this, "Copy Settings", "Select more photos in the strip first (Ctrl+click, or Select All).");
        return;
    }
    QStringList groups;
    if (!askGroups("Copy Settings", QString("Copy to %1 Photo%2").arg(to.size()).arg(to.size() == 1 ? "" : "s"), &groups))
        return;
    keepPhoto();
    for (int r : std::as_const(to)) {
        QJsonObject from = m_params;
        // Each photo keeps its own lens, and Upright is worked out from its own lines.
        for (const char* k : {"lensModel", "lensAuto", "lensFocal", "lensAperture", "lensDistance", "lensCrop"}) {
            from.remove(k);
            if (m_photos[r].params.contains(k))
                from[k] = m_photos[r].params.value(k);
        }
        m_photos[r].params = CameraRawPresets::copyInto(m_photos[r].params, from, groups);
        m_photos[r].params["seed"] = 7;
        m_photos[r].seen = true;
        QListWidgetItem* it = m_strip->item(r);
        QPixmap pm = it->icon().pixmap(96, 68);
        QPainter p(&pm);
        p.setPen(Qt::white);
        p.fillRect(pm.width() - 18, pm.height() - 18, 18, 18, QColor(45, 95, 154));
        p.drawText(QRect(pm.width() - 18, pm.height() - 18, 18, 18), Qt::AlignCenter, "✓");
        p.end();
        it->setIcon(pm);
    }
}

QList<CameraRawDialog::Photo> CameraRawDialog::chosen() const
{
    QList<Photo> out;
    if (m_done)
        return out;
    for (int i = 0; i < m_photos.size(); ++i)
        if (m_strip->item(i)->isSelected() || i == m_photo) {
            Photo p = m_photos.at(i);
            if (i == m_photo)
                p.params = m_params;
            out << p;
        }
    return out;
}

// ---------------------------------------------------------------- checks
void CameraRawDialog::waitForTest()
{
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < 20000) {
        QApplication::processEvents(QEventLoop::AllEvents, 20);
        if (!m_timer->isActive() && !m_watch.isRunning() && !m_dirty && !m_shown.isNull())
            break;
    }
    QApplication::processEvents();
}

void CameraRawDialog::openSectionForTest(const QString& title)
{
    for (QToolButton* b : findChildren<QToolButton*>())
        if (b->isCheckable() && b->arrowType() != Qt::NoArrow)
            b->setChecked(b->text() == title);
}

QStringList CameraRawDialog::settingKeys() const
{
    QStringList out;
    for (const auto& s : m_setters)
        out << s.first;
    return out;
}
