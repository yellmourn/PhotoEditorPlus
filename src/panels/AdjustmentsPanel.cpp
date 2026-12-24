#include "panels/AdjustmentsPanel.h"
#include "looks/Look.h"

#include "Document.h"
#include "QuickThumb.h"

#include <QApplication>
#include <QGridLayout>
#include <QJsonArray>
#include <QLabel>
#include <QPainter>
#include <QScrollArea>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

namespace {

constexpr int kThumbW = 76, kThumbH = 52;

QJsonArray arr(std::initializer_list<double> v)
{
    QJsonArray a;
    for (double d : v)
        a.append(d);
    return a;
}

AdjustmentData adj(AdjKind k, const QJsonObject& changes)
{
    QJsonObject p = Adjustments::defaults(k);
    for (auto it = changes.begin(); it != changes.end(); ++it)
        p[it.key()] = *it;
    return {k, p};
}

AdjustmentData curves(std::initializer_list<double> rgb)
{
    return adj(AdjKind::Curves, {{"rgb", arr(rgb)}});
}

QIcon thumbIcon(const QImage& img)
{
    QImage t(kThumbW, kThumbH, QImage::Format_ARGB32_Premultiplied);
    t.fill(Look::ui(QColor(40, 40, 40)));
    QPainter p(&t);
    if (!img.isNull()) {
        const QImage s = img.scaled(t.size(), Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
        p.drawImage(QPoint((t.width() - s.width()) / 2, (t.height() - s.height()) / 2), s);
    }
    p.setPen(Look::ui(QColor(20, 20, 20)));
    p.drawRect(t.rect().adjusted(0, 0, -1, -1));
    p.end();
    QIcon icon;
    icon.addPixmap(QPixmap::fromImage(t), QIcon::Normal);
    icon.addPixmap(QPixmap::fromImage(t), QIcon::Disabled);
    return icon;
}

// A simple sample picture for the thumbnails when no image is open.
QImage samplePicture()
{
    QImage img(kThumbW * 2, kThumbH * 2, QImage::Format_ARGB32_Premultiplied);
    QPainter p(&img);
    QLinearGradient sky(0, 0, 0, img.height());
    sky.setColorAt(0, QColor(80, 140, 210));
    sky.setColorAt(0.55, QColor(240, 190, 140));
    sky.setColorAt(1, QColor(70, 90, 60));
    p.fillRect(img.rect(), sky);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(255, 220, 120));
    p.drawEllipse(QPointF(img.width() * 0.7, img.height() * 0.45), 14, 14);
    p.setBrush(QColor(50, 70, 45));
    p.drawRect(QRectF(0, img.height() * 0.7, img.width(), img.height() * 0.3));
    return img;
}

} // namespace

const std::vector<AdjustmentsPanel::Preset>& AdjustmentsPanel::presets()
{
    static const std::vector<Preset> list = [] {
        std::vector<Preset> v;
        // Portrait
        v.push_back({"Portrait", "Warm Skin",
                     {adj(AdjKind::PhotoFilter, {{"color", "#ec8a00"}, {"density", 18}}),
                      adj(AdjKind::Vibrance, {{"vibrance", 12}})}});
        v.push_back({"Portrait", "Soft Glow",
                     {curves({0, 12, 128, 140, 255, 250}), adj(AdjKind::BrightnessContrast, {{"contrast", -12}})}});
        v.push_back({"Portrait", "Bright & Airy",
                     {adj(AdjKind::Exposure, {{"exposure", 0.35}, {"gamma", 1.05}}), adj(AdjKind::Vibrance, {{"saturation", -12}})}});
        // Landscape
        v.push_back({"Landscape", "Vivid",
                     {curves({0, 0, 64, 52, 192, 205, 255, 255}), adj(AdjKind::Vibrance, {{"vibrance", 40}, {"saturation", 8}})}});
        v.push_back({"Landscape", "Golden Hour",
                     {adj(AdjKind::ColorBalance, {{"midtones", arr({12, 0, -14})}, {"highlights", arr({18, 4, -20})}}),
                      adj(AdjKind::Vibrance, {{"vibrance", 15}})}});
        v.push_back({"Landscape", "Cool Morning",
                     {adj(AdjKind::ColorBalance, {{"midtones", arr({-12, 0, 16})}, {"shadows", arr({-6, 0, 10})}}),
                      curves({0, 10, 255, 255})}});
        // Photo repair
        v.push_back({"Photo Repair", "Lift Shadows", {curves({0, 0, 64, 92, 255, 255})}});
        v.push_back({"Photo Repair", "Fix Dull Photo",
                     {adj(AdjKind::Levels, {{"rgb", arr({14, 240, 1.05, 0, 255})}}), adj(AdjKind::Vibrance, {{"vibrance", 22}})}});
        v.push_back({"Photo Repair", "Remove Warm Cast",
                     {adj(AdjKind::PhotoFilter, {{"color", "#006dff"}, {"density", 22}})}});
        // Creative
        v.push_back({"Creative", "Faded Film",
                     {curves({0, 34, 128, 130, 255, 232}), adj(AdjKind::HueSaturation, {{"saturation", -22}})}});
        v.push_back({"Creative", "Cross Process",
                     {adj(AdjKind::Curves, {{"r", arr({0, 0, 64, 48, 192, 212, 255, 255})},
                                            {"g", arr({0, 0, 64, 58, 192, 205, 255, 255})},
                                            {"b", arr({0, 40, 255, 210})}})}});
        v.push_back({"Creative", "Dream Glow",
                     {adj(AdjKind::GradientMap, {{"color1", "#1d2a5c"}, {"color2", "#ffd9b0"}}),
                      adj(AdjKind::BrightnessContrast, {{"brightness", 10}})}});
        // Black & white
        v.push_back({"Black & White", "Neutral", {adj(AdjKind::BlackWhite, {})}});
        v.push_back({"Black & White", "High Contrast",
                     {adj(AdjKind::BlackWhite, {{"reds", 60}, {"blues", 0}}), curves({0, 0, 64, 40, 192, 215, 255, 255})}});
        v.push_back({"Black & White", "Sepia", {adj(AdjKind::BlackWhite, {{"tint", true}, {"tintColor", "#c9a46e"}})}});
        // Cinematic
        v.push_back({"Cinematic", "Teal & Orange",
                     {adj(AdjKind::ColorBalance, {{"shadows", arr({-18, 0, 16})}, {"highlights", arr({16, 2, -18})}}),
                      curves({0, 8, 64, 56, 192, 204, 255, 248})}});
        v.push_back({"Cinematic", "Moody",
                     {curves({0, 0, 80, 60, 200, 210, 255, 240}), adj(AdjKind::HueSaturation, {{"saturation", -28}})}});
        v.push_back({"Cinematic", "Night",
                     {adj(AdjKind::ColorBalance, {{"shadows", arr({-10, 0, 25})}, {"midtones", arr({-8, 0, 14})}}),
                      adj(AdjKind::Exposure, {{"exposure", -0.6}})}});
        return v;
    }();
    return list;
}

QImage AdjustmentsPanel::previewPreset(const QImage& img, const Preset& p)
{
    QImage out = img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    for (const AdjustmentData& a : p.layers)
        out = Adjustments::apply(out, a, nullptr, nullptr);
    return out;
}

AdjustmentsPanel::AdjustmentsPanel(QWidget* parent)
    : QWidget(parent)
{
    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* body = new QWidget(scroll);
    auto* lay = new QVBoxLayout(body);
    lay->setContentsMargins(8, 6, 8, 8);
    lay->setSpacing(4);

    auto header = [&](const QString& text, bool open) {
        auto* b = new QToolButton(body);
        b->setText(text);
        b->setCheckable(true);
        b->setChecked(open);
        b->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        b->setArrowType(open ? Qt::DownArrow : Qt::RightArrow);
        b->setAutoRaise(true);
        b->setStyleSheet("QToolButton { color: #e0e0e0; font-weight: bold; border: none; padding: 3px 0; }");
        lay->addWidget(b);
        return b;
    };

    // Single adjustments.
    QToolButton* singleHeader = header("Single Adjustments", true);
    auto* grid = new QWidget(body);
    auto* g = new QGridLayout(grid);
    g->setContentsMargins(0, 0, 0, 4);
    g->setSpacing(2);
    int n = 0;
    for (int k = 0; k < int(AdjKind::Count); ++k) {
        if (!Adjustments::canBeLayer(AdjKind(k)))
            continue;
        auto* b = new QToolButton(grid);
        b->setIcon(QIcon(QPixmap::fromImage(Adjustments::layerIcon(AdjKind(k), 40))));
        b->setIconSize(QSize(22, 22));
        b->setAutoRaise(true);
        b->setToolTip("Add a " + Adjustments::name(AdjKind(k)) + " adjustment layer");
        connect(b, &QToolButton::clicked, this, [this, k] { emit adjustmentRequested(k); });
        g->addWidget(b, n / 6, n % 6);
        ++n;
    }
    lay->addWidget(grid);
    connect(singleHeader, &QToolButton::toggled, grid, [singleHeader, grid](bool on) {
        grid->setVisible(on);
        singleHeader->setArrowType(on ? Qt::DownArrow : Qt::RightArrow);
    });

    // Presets, grouped by category.
    auto* presetsTitle = new QLabel("Adjustment Presets", body);
    presetsTitle->setStyleSheet("color: #9a9a9a; padding-top: 6px;");
    lay->addWidget(presetsTitle);
    QString lastCat;
    QWidget* catBox = nullptr;
    QGridLayout* catGrid = nullptr;
    int inCat = 0;
    const auto& list = presets();
    for (int i = 0; i < int(list.size()); ++i) {
        const Preset& p = list[size_t(i)];
        if (p.category != lastCat) {
            lastCat = p.category;
            QToolButton* h = header(p.category, i < 3);
            catBox = new QWidget(body);
            catGrid = new QGridLayout(catBox);
            catGrid->setContentsMargins(0, 0, 0, 2);
            catGrid->setSpacing(4);
            catBox->setVisible(i < 3);
            lay->addWidget(catBox);
            QWidget* box = catBox;
            connect(h, &QToolButton::toggled, box, [h, box](bool on) {
                box->setVisible(on);
                h->setArrowType(on ? Qt::DownArrow : Qt::RightArrow);
            });
            inCat = 0;
        }
        auto* b = new QToolButton(catBox);
        b->setText(p.name);
        b->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
        b->setIconSize(QSize(kThumbW, kThumbH));
        b->setAutoRaise(true);
        b->setToolTip("Add the " + p.name + " look as a group of adjustment layers (you can change or hide them later)");
        b->setStyleSheet("QToolButton { color: #c8c8c8; font-size: 8pt; padding: 2px; }"
                         "QToolButton:hover { background: #454545; border-radius: 3px; }");
        connect(b, &QToolButton::clicked, this, [this, i] { emit presetRequested(i); });
        catGrid->addWidget(b, inCat / 3, inCat % 3);
        ++inCat;
        m_presetButtons.push_back(b);
    }
    lay->addStretch();
    scroll->setWidget(body);
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->addWidget(scroll);

    m_thumbTimer = new QTimer(this);
    m_thumbTimer->setSingleShot(true);
    m_thumbTimer->setInterval(700);
    connect(m_thumbTimer, &QTimer::timeout, this, &AdjustmentsPanel::refreshThumbs);
    m_stepTimer = new QTimer(this);
    m_stepTimer->setInterval(15);
    connect(m_stepTimer, &QTimer::timeout, this, &AdjustmentsPanel::nextThumb);
    refreshThumbs();
}

void AdjustmentsPanel::setDocument(Document* doc)
{
    if (m_doc)
        disconnect(m_doc, nullptr, this, nullptr);
    m_doc = doc;
    if (m_doc)
        connect(m_doc, &Document::historyChanged, m_thumbTimer, qOverload<>(&QTimer::start));
    m_thumbTimer->start();
}

void AdjustmentsPanel::showEvent(QShowEvent* e)
{
    QWidget::showEvent(e);
    m_thumbTimer->start(50);
}

void AdjustmentsPanel::refreshThumbs()
{
    m_stepTimer->stop();
    if (!isVisible() && !m_presetButtons.front()->icon().isNull())
        return;
    if (QApplication::mouseButtons() != Qt::NoButton) { // painting or dragging: wait until it's done
        m_thumbTimer->start();
        return;
    }
    QImage src = m_doc ? m_doc->image() : samplePicture();
    if (src.isNull())
        src = samplePicture();
    src = quickThumb(src, src.size().scaled(QSize(kThumbW, kThumbH) * 2, Qt::KeepAspectRatioByExpanding));
    m_thumbSource = src;
    m_nextThumb = 0;
    m_stepTimer->start();
}

// One preset at a time: all of them together would freeze the app for a moment after every brush stroke.
void AdjustmentsPanel::nextThumb()
{
    if (QApplication::mouseButtons() != Qt::NoButton)
        return; // carries on when the button is released
    const auto& list = presets();
    if (m_nextThumb >= list.size() || m_nextThumb >= m_presetButtons.size()) {
        m_stepTimer->stop();
        m_thumbSource = QImage();
        return;
    }
    m_presetButtons[m_nextThumb]->setIcon(thumbIcon(previewPreset(m_thumbSource, list[m_nextThumb])));
    ++m_nextThumb;
}
