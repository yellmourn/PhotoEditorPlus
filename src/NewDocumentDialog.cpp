#include "NewDocumentDialog.h"

#include <QCheckBox>
#include <QSpinBox>
#include "looks/Look.h"
#include "looks/Icons.h"
#include "ColorProfiles.h"
#include "Channels.h"

#include <QApplication>
#include <QClipboard>
#include <QImageReader>
#include <QUrl>
#include "dialogs/ColorPickerDialog.h"
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMenu>
#include <QMimeData>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSettings>
#include <QStandardItemModel>
#include <QTabBar>
#include <QToolButton>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

namespace {
enum Unit { Pixels = 0, Inches, Centimeters, Millimeters, Points, Picas };
const char* kUnitNames[] = {"Pixels", "Inches", "Centimeters", "Millimeters", "Points", "Picas"};
const char* kUnitShort[] = {"px", "in", "cm", "mm", "pt", "pica"};
constexpr int kMaxPixels = 30000;
constexpr int kMaxRecent = 16;

enum Category { Recent = 0, Saved, Photo, Print, Art, Web, Mobile, Film };
const char* kCategoryNames[] = {"Recent", "Saved", "Photo", "Print", "Art & Illustration", "Web", "Mobile", "Film & Video"};

using Preset = NewDocumentDialog::Preset;

enum PresetIcon {
    IconPage = 0, IconPhoto, IconPrint, IconGrid, IconCanvas, IconBrowser,
    IconPhoneIsland, IconPhoneNotch, IconPhoneHome, IconPhonePunch, IconFoldable,
    IconTablet, IconTabletHome, IconSurface, IconWatch, IconWatchRound, IconVideo, IconVideoWide
};

QVector<Preset> builtInPresets(int category)
{
    switch (category) {
    case Photo:
        return {{"Default Photo Size", 7, 5, Inches, 300, IconPhoto},
                {"Landscape, 3 x 2", 3, 2, Inches, 300, IconPhoto},   {"Landscape, 6 x 4", 6, 4, Inches, 300, IconPhoto},
                {"Landscape, 7 x 5", 7, 5, Inches, 300, IconPhoto},   {"Landscape, 10 x 8", 10, 8, Inches, 300, IconPhoto},
                {"Portrait, 2 x 3", 2, 3, Inches, 300, IconPhoto},    {"Portrait, 4 x 6", 4, 6, Inches, 300, IconPhoto},
                {"Portrait, 5 x 7", 5, 7, Inches, 300, IconPhoto},    {"Portrait, 8 x 10", 8, 10, Inches, 300, IconPhoto},
                {"Square, 8 x 8", 8, 8, Inches, 300, IconPhoto},      {"Square, 12 x 12", 12, 12, Inches, 300, IconPhoto}};
    case Print:
        return {{"Letter", 8.5, 11, Inches, 300, IconPrint},     {"Legal", 8.5, 14, Inches, 300, IconPrint},
                {"Tabloid", 11, 17, Inches, 300, IconPrint},     {"A3", 297, 420, Millimeters, 300, IconPrint},
                {"A4", 210, 297, Millimeters, 300, IconPrint},   {"A5", 148, 210, Millimeters, 300, IconPrint},
                {"A6", 105, 148, Millimeters, 300, IconPrint},   {"B4", 250, 353, Millimeters, 300, IconPrint},
                {"B5", 176, 250, Millimeters, 300, IconPrint},   {"Business Card", 3.5, 2, Inches, 300, IconPrint},
                {"Postcard", 6, 4, Inches, 300, IconPrint},      {"Flyer, Half Letter", 5.5, 8.5, Inches, 300, IconPrint},
                {"Flyer, Two Sides, Letter", 8.5, 11, Inches, 300, IconPrint, "2", false, 2},
                {"Flyer, Two Sides, A5", 148, 210, Millimeters, 300, IconPrint, "2", false, 2},
                {"Booklet, Half Letter", 5.5, 8.5, Inches, 300, IconPrint, "8", false, 8, true},
                {"Booklet, A5", 148, 210, Millimeters, 300, IconPrint, "8", false, 8, true},
                {"Booklet, A4", 210, 297, Millimeters, 300, IconPrint, "8", false, 8, true},
                {"Folded Brochure, Letter", 11, 8.5, Inches, 300, IconPrint, "2", false, 2, false, 3},
                {"Folded Brochure, A4", 297, 210, Millimeters, 300, IconPrint, "2", false, 2, false, 3},
                {"Greeting Card, Folded", 10, 7, Inches, 300, IconPrint, "2", false, 2, false, 2}};
    case Art:
        return {{"1000 pixel grid", 1000, 1000, Pixels, 300, IconGrid},  {"2000 pixel grid", 2000, 2000, Pixels, 300, IconGrid},
                {"4000 pixel grid", 4000, 4000, Pixels, 300, IconGrid},  {"Poster", 18, 24, Inches, 300, IconCanvas},
                {"Postcard", 4, 6, Inches, 300, IconCanvas},             {"Comic Page", 6.625, 10.25, Inches, 600, IconCanvas},
                {"4K Illustration", 3840, 2160, Pixels, 300, IconCanvas}, {"1080p", 1920, 1080, Pixels, 300, IconCanvas},
                {"720p", 1280, 720, Pixels, 300, IconCanvas},            {"Texture 2K", 2048, 2048, Pixels, 72, IconGrid},
                {"Texture 4K", 4096, 4096, Pixels, 72, IconGrid}};
    case Web:
        return {{"Web Most Common", 1920, 1080, Pixels, 72, IconBrowser}, {"Web Large", 2560, 1440, Pixels, 72, IconBrowser},
                {"Web Medium", 1440, 900, Pixels, 72, IconBrowser},       {"Web Small", 1366, 768, Pixels, 72, IconBrowser},
                {"Web Minimum", 1024, 768, Pixels, 72, IconBrowser},      {"Desktop HD Design", 1440, 1024, Pixels, 72, IconBrowser},
                {"MacBook Air 13 in", 2560, 1664, Pixels, 72, IconBrowser}, {"MacBook Air 15 in", 2880, 1864, Pixels, 72, IconBrowser},
                {"MacBook Pro 14 in", 3024, 1964, Pixels, 72, IconBrowser}, {"MacBook Pro 16 in", 3456, 2234, Pixels, 72, IconBrowser},
                {"iMac 24 in", 4480, 2520, Pixels, 72, IconBrowser},      {"4K Monitor", 3840, 2160, Pixels, 72, IconBrowser},
                {"Social Square Post", 1080, 1080, Pixels, 72, IconBrowser}, {"Social Portrait Post", 1080, 1350, Pixels, 72, IconBrowser},
                {"Social Link Image", 1200, 630, Pixels, 72, IconBrowser}};
    case Mobile:
        return {{"iPhone 17 Pro Max", 1320, 2868, Pixels, 72, IconPhoneIsland},
                {"iPhone 17 Pro / 17", 1206, 2622, Pixels, 72, IconPhoneIsland},
                {"iPhone Air", 1260, 2736, Pixels, 72, IconPhoneIsland},
                {"iPhone 16 Plus / 15 Plus", 1290, 2796, Pixels, 72, IconPhoneIsland},
                {"iPhone 16 / 15", 1179, 2556, Pixels, 72, IconPhoneIsland},
                {"iPhone 16e / 14 / 13", 1170, 2532, Pixels, 72, IconPhoneNotch},
                {"iPhone X / XS / 11 Pro", 1125, 2436, Pixels, 72, IconPhoneNotch},
                {"iPhone 8/7/6 Plus", 1242, 2208, Pixels, 72, IconPhoneHome},
                {"iPhone SE / 8/7/6", 750, 1334, Pixels, 72, IconPhoneHome},
                {"iPhone 5", 640, 1136, Pixels, 72, IconPhoneHome},
                {"iPad Pro 13 in (M4/M5)", 2064, 2752, Pixels, 72, IconTablet},
                {"iPad Pro 11 in (M4/M5)", 1668, 2420, Pixels, 72, IconTablet},
                {"iPad Air 13 in / Pro 12.9 in", 2048, 2732, Pixels, 72, IconTablet},
                {"iPad Air 11 in / iPad", 1640, 2360, Pixels, 72, IconTablet},
                {"iPad mini", 1488, 2266, Pixels, 72, IconTablet},
                {"iPad Pro 10.5 in", 1668, 2224, Pixels, 72, IconTabletHome},
                {"iPad Retina", 1536, 2048, Pixels, 72, IconTabletHome},
                {"Galaxy S26 Ultra", 1440, 3120, Pixels, 72, IconPhonePunch},
                {"Galaxy S26", 1080, 2340, Pixels, 72, IconPhonePunch},
                {"Pixel 10 Pro XL", 1344, 2992, Pixels, 72, IconPhonePunch},
                {"Pixel 10", 1080, 2424, Pixels, 72, IconPhonePunch},
                {"Galaxy Z Fold7 (open)", 1968, 2184, Pixels, 72, IconFoldable},
                {"Android 1080p", 1080, 1920, Pixels, 72, IconPhonePunch},
                {"Surface Pro 13 in", 2880, 1920, Pixels, 72, IconSurface},
                {"Surface Pro 12 in", 2196, 1464, Pixels, 72, IconSurface},
                {"Surface Pro 4", 2736, 1824, Pixels, 72, IconSurface},
                {"Surface Pro 3", 2160, 1440, Pixels, 72, IconSurface},
                {"Apple Watch 46mm", 416, 496, Pixels, 72, IconWatch},
                {"Apple Watch 42mm", 374, 446, Pixels, 72, IconWatch},
                {"Apple Watch Ultra 49mm", 422, 514, Pixels, 72, IconWatch},
                {"Apple Watch 42mm (Original)", 312, 390, Pixels, 72, IconWatch},
                {"Galaxy Watch 44mm", 480, 480, Pixels, 72, IconWatchRound},
                {"Android Watch (round)", 454, 454, Pixels, 72, IconWatchRound}};
    case Film:
        return {{"HDTV 1080p", 1920, 1080, Pixels, 72, IconVideo},     {"HDV/HDTV 720p", 1280, 720, Pixels, 72, IconVideo},
                {"HDV 1080p", 1440, 1080, Pixels, 72, IconVideo},      {"DVCPRO HD 720p", 960, 720, Pixels, 72, IconVideo},
                {"DVCPRO HD 1080p", 1280, 1080, Pixels, 72, IconVideo}, {"DCI 2K 1080p", 2048, 1080, Pixels, 72, IconVideo, "2K"},
                {"UHDTV/4K 2160p", 3840, 2160, Pixels, 72, IconVideo, "4K"}, {"DCI 4K 2160p", 4096, 2160, Pixels, 72, IconVideo, "4K"},
                {"UHDTV/8K 4320p", 7680, 4320, Pixels, 72, IconVideo, "8K"}, {"DCI 8K 4320p", 8192, 4320, Pixels, 72, IconVideo, "8K"},
                {"NTSC DV", 720, 480, Pixels, 72, IconVideo},          {"NTSC DV Widescreen", 720, 480, Pixels, 72, IconVideoWide},
                {"NTSC D1", 720, 486, Pixels, 72, IconVideo},          {"PAL D1/DV", 720, 576, Pixels, 72, IconVideo},
                {"PAL D1/DV Widescreen", 720, 576, Pixels, 72, IconVideoWide},
                {"Vertical Video 1080p", 1080, 1920, Pixels, 72, IconVideo},
                {"Vertical Video 4K", 2160, 3840, Pixels, 72, IconVideo, "4K"},
                {"Square Video", 1080, 1080, Pixels, 72, IconVideo},
                {"Cinemascope 2.39", 1920, 804, Pixels, 72, IconVideoWide}};
    default:
        return {};
    }
}

QString encodePreset(const Preset& p)
{
    const QString s = QString("%1|%2|%3|%4|%5").arg(p.name).arg(p.w, 0, 'g', 10).arg(p.h, 0, 'g', 10).arg(p.unit).arg(p.dpi, 0, 'g', 10);
    return p.pages > 1 ? s + QString("|%1|%2|%3").arg(p.pages).arg(int(p.facing)).arg(p.panels) : s;
}

bool decodePreset(const QString& s, Preset* p)
{
    const QStringList f = s.split('|');
    if (f.size() != 5 && f.size() != 8)
        return false;
    if (f.size() == 8) {
        p->pages = std::clamp(f[5].toInt(), 1, 500);
        p->facing = f[6].toInt() != 0;
        p->panels = std::clamp(f[7].toInt(), 1, 12);
        p->badge = QString::number(p->pages);
    }
    p->name = f[0];
    p->w = f[1].toDouble();
    p->h = f[2].toDouble();
    p->unit = std::clamp(f[3].toInt(), 0, 5);
    p->dpi = f[4].toDouble();
    return p->w > 0 && p->h > 0 && p->dpi > 0;
}

QVector<Preset> loadList(const char* key)
{
    QVector<Preset> out;
    for (const QString& s : QSettings().value(key).toStringList()) {
        Preset p;
        if (decodePreset(s, &p))
            out.push_back(p);
    }
    return out;
}

void saveList(const char* key, const QVector<Preset>& list)
{
    QStringList l;
    for (const Preset& p : list)
        l << encodePreset(p);
    QSettings().setValue(key, l);
}

QString fmt(double v)
{
    return QLocale().toString(v, 'g', 6);
}

QString describe(const Preset& p)
{
    const QString size = QString("%1 x %2 %3 @ %4 ppi").arg(fmt(p.w), fmt(p.h), kUnitShort[p.unit], fmt(p.dpi));
    return p.pages > 1 ? size + QString(", %1 pages").arg(p.pages) : size;
}

QRectF fitRect(double aspect, double maxW, double maxH, double cx = 36, double cy = 36)
{
    double w = maxW, h = maxW / aspect;
    if (h > maxH) {
        h = maxH;
        w = maxH * aspect;
    }
    w = std::max(w, 10.0);
    h = std::max(h, 10.0);
    return QRectF(cx - w / 2, cy - h / 2, w, h);
}

void drawPlay(QPainter& g, QPointF c, double s)
{
    QPolygonF tri;
    tri << QPointF(c.x() - s * 0.4, c.y() - s * 0.5) << QPointF(c.x() + s * 0.55, c.y())
        << QPointF(c.x() - s * 0.4, c.y() + s * 0.5);
    g.drawPolygon(tri);
}

void drawPhone(QPainter& g, const Preset& p)
{
    const double aspect = std::clamp(p.w / p.h, 0.42, 0.62);
    const bool home = p.icon == IconPhoneHome;
    const double h = 56, w = h * aspect + (home ? 2 : 0);
    const QRectF r(36 - w / 2, 36 - h / 2, w, h);
    g.drawRoundedRect(r, home ? 5 : 6, home ? 5 : 6);
    switch (p.icon) {
    case IconPhoneIsland: // pill-shaped cut-out
        g.drawRoundedRect(QRectF(36 - 4, r.top() + 3.5, 8, 2.6), 1.3, 1.3);
        break;
    case IconPhoneNotch: {
        QPainterPath n;
        n.moveTo(36 - 7, r.top());
        n.lineTo(36 - 6, r.top() + 3);
        n.lineTo(36 + 6, r.top() + 3);
        n.lineTo(36 + 7, r.top());
        g.drawPath(n);
        break;
    }
    case IconPhoneHome:
        g.drawLine(QPointF(36 - 3, r.top() + 4), QPointF(36 + 3, r.top() + 4));
        g.drawEllipse(QPointF(36, r.bottom() - 4.5), 2.4, 2.4);
        g.drawLine(QPointF(r.left(), r.top() + 8), QPointF(r.right(), r.top() + 8));
        g.drawLine(QPointF(r.left(), r.bottom() - 9), QPointF(r.right(), r.bottom() - 9));
        break;
    default: // punch-hole camera
        g.drawEllipse(QPointF(36, r.top() + 4.5), 1.4, 1.4);
        break;
    }
}

void drawTablet(QPainter& g, const Preset& p)
{
    const double aspect = std::clamp(p.w / p.h, 0.6, 0.8);
    const double h = p.name.contains("mini") ? 50 : (p.h >= 2700 ? 62 : 58);
    const double w = h * aspect;
    const QRectF r(36 - w / 2, 36 - h / 2, w, h);
    g.drawRoundedRect(r, 4, 4);
    if (p.icon == IconTabletHome) {
        g.drawEllipse(QPointF(36, r.top() + 3.5), 0.9, 0.9);
        g.drawEllipse(QPointF(36, r.bottom() - 4.5), 2.4, 2.4);
        g.drawRect(r.adjusted(3, 7.5, -3, -9.5));
    } else {
        g.drawEllipse(QPointF(36, r.top() + 2.8), 0.8, 0.8);
        g.drawRoundedRect(r.adjusted(2.5, 5, -2.5, -2.5), 2, 2);
    }
}

void drawWatch(QPainter& g, bool round, double k, bool rugged)
{
    // Strap stubs, body and crown; k scales the body so bigger watches look bigger.
    g.save();
    g.translate(36, 36);
    g.scale(k, k);
    g.drawRoundedRect(QRectF(-10, -27, 20, 10), 2, 2);
    g.drawRoundedRect(QRectF(-10, 17, 20, 10), 2, 2);
    g.setBrush(Look::ui(QColor(0x2a, 0x2a, 0x2a)));
    if (round)
        g.drawEllipse(QPointF(0, 0), 17, 17);
    else
        g.drawRoundedRect(QRectF(-14, -17, 28, 34), rugged ? 5 : 8, rugged ? 5 : 8);
    g.setBrush(Qt::NoBrush);
    if (round)
        g.drawEllipse(QPointF(0, 0), 13.5, 13.5);
    g.drawRoundedRect(QRectF(round ? 16.5 : 13.5, -5, 3.5, 8), 1.2, 1.2);
    if (rugged) // side guard and action button
        g.drawLine(QPointF(-15.5, -6), QPointF(-15.5, 4));
    g.restore();
}

// Simple outline drawings in the style of the familiar editor's preset gallery.
QIcon presetIcon(const Preset& p, bool recent, qreal dpr)
{
    const int box = 72;
    QPixmap pm(QSize(box, box) * dpr);
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);
    QPainter g(&pm);
    g.setRenderHint(QPainter::Antialiasing);
    g.setPen(QPen(Look::ui(QColor(205, 205, 205)), 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    g.setBrush(Qt::NoBrush);
    const double aspect = p.w / p.h;

    if (p.clipboard) {
        // Clipboard: board, a clip across the top edge and the ring it hangs from.
        const QRectF board(19, 14, 34, 50);
        QPainterPath b;
        b.addRoundedRect(board, 3, 3);
        QPainterPath clip;
        clip.addRoundedRect(QRectF(27, 10, 18, 9), 2, 2);
        g.drawPath(b.subtracted(clip));
        g.drawPath(clip);
        g.drawEllipse(QPointF(36, 8), 2.6, 2.6);
        return QIcon(pm);
    }

    switch (recent ? IconPage : p.icon) {
    case IconPhoto: {
        const QRectF r = fitRect(aspect, 56, 56);
        g.drawRect(r);
        const double s = std::min(r.width(), r.height());
        g.drawEllipse(QPointF(r.right() - s * 0.22, r.top() + s * 0.22), s * 0.08, s * 0.08);
        QPolygonF m;
        m << QPointF(r.left() + r.width() * 0.08, r.bottom() - s * 0.12)
          << QPointF(r.left() + r.width() * 0.38, r.bottom() - s * 0.52)
          << QPointF(r.left() + r.width() * 0.62, r.bottom() - s * 0.25)
          << QPointF(r.left() + r.width() * 0.74, r.bottom() - s * 0.38)
          << QPointF(r.right() - r.width() * 0.08, r.bottom() - s * 0.12);
        g.drawPolyline(m);
        break;
    }
    case IconPrint: {
        const QRectF r = fitRect(aspect, 50, 58);
        g.drawRect(r);
        const double step = r.height() / 7;
        for (int i = 1; i <= 4; ++i) {
            const double y = r.top() + step * (i + 0.6);
            g.drawLine(QPointF(r.left() + r.width() * 0.18, y),
                       QPointF(r.right() - r.width() * (i == 4 ? 0.45 : 0.18), y));
        }
        break;
    }
    case IconGrid: {
        const double s = std::clamp(28 + std::log2(std::max(p.w, 1000.0) / 1000.0) * 14, 28.0, 58.0);
        const QRectF r(36 - s / 2, 36 - s / 2, s, s);
        g.drawRoundedRect(r, 2, 2);
        const int n = s > 50 ? 10 : (s > 38 ? 8 : 6);
        g.setPen(Qt::NoPen);
        g.setBrush(Look::ui(QColor(205, 205, 205)));
        for (int y = 1; y < n; ++y)
            for (int x = 1; x < n; ++x)
                g.drawEllipse(QPointF(r.left() + x * s / n, r.top() + y * s / n), 0.9, 0.9);
        break;
    }
    case IconCanvas: {
        const QRectF r = fitRect(aspect, 60, 60);
        g.drawRoundedRect(r, 2, 2);
        const QPointF c = r.center();
        const double s = std::min(r.width(), r.height()) * 0.5;
        // brush: handle + ferrule + rounded tip
        g.drawLine(c + QPointF(s * 0.55, -s * 0.6), c + QPointF(-s * 0.05, s * 0.05));
        g.drawLine(c + QPointF(s * 0.65, -s * 0.5), c + QPointF(s * 0.05, s * 0.15));
        QPainterPath tip;
        tip.moveTo(c + QPointF(-s * 0.05, s * 0.05));
        tip.cubicTo(c + QPointF(-s * 0.35, s * 0.05), c + QPointF(-s * 0.45, s * 0.45), c + QPointF(-s * 0.55, s * 0.6));
        tip.cubicTo(c + QPointF(-s * 0.2, s * 0.55), c + QPointF(s * 0.1, s * 0.45), c + QPointF(s * 0.05, s * 0.15));
        g.drawPath(tip);
        break;
    }
    case IconBrowser: {
        const double maxW = std::clamp(30 + std::sqrt(p.w * p.h) / 90.0, 36.0, 62.0);
        const QRectF r = fitRect(aspect, maxW, maxW * 0.9);
        g.drawRoundedRect(r, 2, 2);
        g.drawLine(QPointF(r.left(), r.top() + 6), QPointF(r.right(), r.top() + 6));
        g.drawLine(QPointF(r.left() + 3, r.top() + 3), QPointF(r.left() + 6, r.top() + 3));
        break;
    }
    case IconPhoneIsland:
    case IconPhoneNotch:
    case IconPhoneHome:
    case IconPhonePunch:
        drawPhone(g, p);
        break;
    case IconFoldable: {
        const QRectF r(36 - 26, 36 - 28, 52, 56);
        g.drawRoundedRect(r, 5, 5);
        g.setPen(QPen(Look::ui(QColor(205, 205, 205)), 1.0, Qt::DashLine));
        g.drawLine(QPointF(36, r.top() + 2), QPointF(36, r.bottom() - 2));
        g.setPen(QPen(Look::ui(QColor(205, 205, 205)), 1.5));
        g.drawEllipse(QPointF(r.right() - 7, r.top() + 5), 1.3, 1.3);
        break;
    }
    case IconTablet:
    case IconTabletHome:
        drawTablet(g, p);
        break;
    case IconSurface: {
        const QRectF r = fitRect(std::max(aspect, 1.3), 54, 40, 33, 36);
        g.drawRoundedRect(r, 3, 3);
        g.drawRect(r.adjusted(3, 3, -3, -3));
        g.drawEllipse(QPointF(r.center().x(), r.top() + 1.6), 0.7, 0.7);
        // pen beside it
        g.drawRoundedRect(QRectF(r.right() + 4, r.top() + 2, 3, r.height() - 6), 1.5, 1.5);
        g.drawLine(QPointF(r.right() + 5.5, r.bottom() - 4), QPointF(r.right() + 5.5, r.bottom() - 1));
        break;
    }
    case IconWatch:
    case IconWatchRound:
        drawWatch(g, p.icon == IconWatchRound, std::clamp(0.55 + p.h / 1100.0, 0.8, 1.05), p.name.contains("Ultra"));
        break;
    case IconVideo:
    case IconVideoWide: {
        const double maxW = std::clamp(34 + std::sqrt(p.w * p.h) / 120.0, 40.0, 60.0);
        const QRectF r = fitRect(aspect, maxW, 52);
        g.drawRoundedRect(r, 2, 2);
        if (p.icon == IconVideoWide) {
            g.drawLine(QPointF(r.left() + 6, r.top() + 3), QPointF(r.left() + 6, r.bottom() - 3));
            g.drawLine(QPointF(r.right() - 6, r.top() + 3), QPointF(r.right() - 6, r.bottom() - 3));
        }
        drawPlay(g, r.center(), std::min(r.width(), r.height()) * 0.36);
        if (!p.badge.isEmpty()) {
            QFont f = g.font();
            f.setPixelSize(8);
            f.setBold(true);
            g.setFont(f);
            g.drawText(QRectF(r.right() - 18, r.top() + 1, 16, 10), Qt::AlignRight | Qt::AlignVCenter, p.badge);
        }
        break;
    }
    default: {
        // Plain page with a folded corner (recent sizes, saved presets).
        const QRectF r = fitRect(aspect, 46, 46, 40, 40);
        const double fold = std::min(10.0, std::min(r.width(), r.height()) / 3);
        QPainterPath path;
        path.moveTo(r.topLeft());
        path.lineTo(r.right() - fold, r.top());
        path.lineTo(r.right(), r.top() + fold);
        path.lineTo(r.bottomRight());
        path.lineTo(r.bottomLeft());
        path.closeSubpath();
        g.drawPath(path);
        g.drawLine(QPointF(r.right() - fold, r.top()), QPointF(r.right() - fold, r.top() + fold));
        g.drawLine(QPointF(r.right() - fold, r.top() + fold), QPointF(r.right(), r.top() + fold));
        if (recent) {
            g.drawLine(QPointF(r.left() - 12, r.top()), QPointF(r.left() - 4, r.top()));
            g.drawLine(QPointF(r.left(), r.top() - 12), QPointF(r.left(), r.top() - 4));
        }
        break;
    }
    }
    return QIcon(pm);
}

QDoubleSpinBox* numberBox(QWidget* parent)
{
    auto* s = new QDoubleSpinBox(parent);
    s->setButtonSymbols(QAbstractSpinBox::NoButtons);
    s->setFixedHeight(30);
    s->setMinimumWidth(90);
    return s;
}

QComboBox* combo(QWidget* parent, const QStringList& items)
{
    auto* c = new QComboBox(parent);
    c->addItems(items);
    c->setFixedHeight(30);
    return c;
}

void disableItem(QComboBox* c, int index, const QString& tip)
{
    if (auto* m = qobject_cast<QStandardItemModel*>(c->model())) {
        QStandardItem* it = m->item(index);
        it->setFlags(it->flags() & ~Qt::ItemIsEnabled);
        it->setToolTip(tip);
    }
}

QLabel* caption(const QString& text, QWidget* parent)
{
    auto* l = new QLabel(text, parent);
    l->setStyleSheet("color: #bdbdbd; font-size: 12px;");
    return l;
}
} // namespace

NewDocumentDialog::NewDocumentDialog(const QString& defaultName, const QColor& backgroundColor, QWidget* parent)
    : QDialog(parent)
    , m_bgColor(backgroundColor)
{
    setWindowTitle("New Document");
    resize(1080, 720);
    setMinimumSize(880, 600);
    setStyleSheet("NewDocumentDialog { background: #262626; }");

    // ---------------------------------------------------------------- left: gallery
    auto* left = new QWidget(this);
    auto* leftLay = new QVBoxLayout(left);
    leftLay->setContentsMargins(24, 8, 12, 16);
    leftLay->setSpacing(10);

    m_tabs = new QTabBar(left);
    m_tabs->setDrawBase(false);
    m_tabs->setExpanding(false);
    m_tabs->setFocusPolicy(Qt::NoFocus);
    m_tabs->setStyleSheet("QTabBar::tab { background: transparent; border: none; color: #a8a8a8; padding: 10px 12px;"
                          " font-size: 13px; margin-right: 4px; }"
                          "QTabBar::tab:hover { color: #e0e0e0; }"
                          "QTabBar::tab:selected { color: #ffffff; border-bottom: 2px solid #ffffff; }");
    for (const char* n : kCategoryNames)
        m_tabs->addTab(QString(n).replace("&", "&&"));
    leftLay->addWidget(m_tabs);
    auto* line = new QFrame(left);
    line->setFrameShape(QFrame::HLine);
    line->setStyleSheet("color: #3a3a3a;");
    leftLay->addWidget(line);

    m_header = new QLabel(left);
    m_header->setStyleSheet("color: #cfcfcf; font-size: 12px; font-weight: 600; margin-top: 6px;");
    leftLay->addWidget(m_header);

    m_list = new QListWidget(left);
    m_list->setViewMode(QListView::IconMode);
    m_list->setMovement(QListView::Static);
    m_list->setResizeMode(QListView::Adjust);
    m_list->setWrapping(true);
    m_list->setIconSize(QSize(72, 72));
    m_list->setGridSize(QSize(176, 168));
    m_list->setWordWrap(true);
    m_list->setUniformItemSizes(true);
    m_list->setSelectionMode(QAbstractItemView::SingleSelection);
    m_list->setContextMenuPolicy(Qt::CustomContextMenu);
    m_list->setStyleSheet("QListWidget { background: transparent; border: none; font-size: 12px; }"
                          "QListWidget::item { color: #d8d8d8; border: 2px solid transparent; padding: 10px 4px; }"
                          "QListWidget::item:hover { background: #2f2f2f; }"
                          "QListWidget::item:selected { background: #2f2f2f; border: 2px solid #2d7de0; color: #ffffff; }");
    leftLay->addWidget(m_list, 1);
    auto* templates = new QPushButton("Start from a template instead…", left);
    templates->setAutoDefault(false);
    templates->setToolTip("Ready-made posts, posters, cards, thumbnails and photo layouts");
    connect(templates, &QPushButton::clicked, this, [this] { done(BrowseTemplates); });
    leftLay->addWidget(templates, 0, Qt::AlignLeft);

    // ---------------------------------------------------------------- right: details
    auto* right = new QWidget(this);
    right->setObjectName("details");
    right->setFixedWidth(310);
    right->setStyleSheet("#details { background: #323232; }");
    auto* r = new QVBoxLayout(right);
    r->setContentsMargins(20, 22, 20, 20);
    r->setSpacing(6);

    auto* detailsTitle = new QLabel("PRESET DETAILS", right);
    detailsTitle->setStyleSheet("color: #cfcfcf; font-size: 11px; font-weight: 600;");
    r->addWidget(detailsTitle);
    auto* nameRow = new QHBoxLayout;
    m_name = new QLineEdit(defaultName, right);
    m_name->setFixedHeight(30);
    m_name->setStyleSheet("QLineEdit { background: transparent; border: none; border-bottom: 1px solid #555; font-size: 13px; }");
    auto* saveBtn = new QToolButton(right);
    saveBtn->setIcon(Icons::get(":/icons/save-preset.svg"));
    saveBtn->setIconSize(QSize(20, 20));
    saveBtn->setAutoRaise(true);
    saveBtn->setToolTip("Save these settings as a preset (shows under Saved)");
    connect(saveBtn, &QToolButton::clicked, this, &NewDocumentDialog::savePreset);
    nameRow->addWidget(m_name, 1);
    nameRow->addWidget(saveBtn);
    r->addLayout(nameRow);
    r->addSpacing(8);

    auto* grid = new QGridLayout;
    grid->setHorizontalSpacing(10);
    grid->setVerticalSpacing(4);
    int row = 0;

    grid->addWidget(caption("Width", right), row++, 0, 1, 2);
    m_width = numberBox(right);
    m_units = combo(right, {});
    for (const char* u : kUnitNames)
        m_units->addItem(u);
    grid->addWidget(m_width, row, 0);
    grid->addWidget(m_units, row++, 1);

    grid->addWidget(caption("Height", right), row, 0);
    grid->addWidget(caption("Orientation", right), row++, 1);
    m_height = numberBox(right);
    grid->addWidget(m_height, row, 0);
    auto* orient = new QHBoxLayout;
    orient->setSpacing(4);
    auto makeOrient = [&](const char* icon, const char* tip) {
        auto* b = new QToolButton(right);
        b->setIcon(Icons::get(icon));
        b->setIconSize(QSize(22, 22));
        b->setCheckable(true);
        b->setToolTip(tip);
        b->setStyleSheet("QToolButton { border: 1px solid #555; border-radius: 2px; padding: 2px; background: #3a3a3a; }"
                         "QToolButton:checked { background: #2d7de0; border-color: #2d7de0; }");
        orient->addWidget(b);
        return b;
    };
    m_portrait = makeOrient(":/icons/portrait.svg", "Portrait (taller than wide)");
    m_landscape = makeOrient(":/icons/landscape.svg", "Landscape (wider than tall)");
    orient->addStretch();
    grid->addLayout(orient, row++, 1);

    grid->addWidget(caption("Resolution", right), row++, 0, 1, 2);
    m_resolution = numberBox(right);
    m_resolution->setRange(1, 9999);
    m_resolution->setDecimals(0);
    m_resUnits = combo(right, {"Pixels/Inch", "Pixels/Centimeter"});
    grid->addWidget(m_resolution, row, 0);
    grid->addWidget(m_resUnits, row++, 1);

    grid->addWidget(caption("Color Mode", right), row++, 0, 1, 2);
    m_mode = combo(right, {"RGB Color", "Grayscale", "CMYK Color", "Lab Color", "Bitmap"});
    m_depth = combo(right, {"8 bit", "16 bit", "32 bit"});
    disableItem(m_depth, 1, "Images are edited at 8 bits per channel");
    disableItem(m_depth, 2, "Images are edited at 8 bits per channel");
    grid->addWidget(m_mode, row, 0);
    grid->addWidget(m_depth, row++, 1);

    grid->addWidget(caption("Background Contents", right), row++, 0, 1, 2);
    m_background = combo(right, {"White", "Black", "Background Color", "Transparent", "Custom…"});
    m_bgSwatch = new QToolButton(right);
    m_bgSwatch->setFixedSize(30, 30);
    m_bgSwatch->setToolTip("Pick a custom color");
    auto* bgRow = new QHBoxLayout;
    bgRow->addWidget(m_background, 1);
    bgRow->addWidget(m_bgSwatch);
    grid->addLayout(bgRow, row++, 0, 1, 2);

    grid->addWidget(caption("Pages", right), row++, 0, 1, 2);
    m_pages = new QSpinBox(right);
    m_pages->setRange(1, 500);
    m_pages->setToolTip("Several pages in one file, for booklets and flyers");
    m_facing = new QCheckBox("Facing Pages", right);
    m_facing->setToolTip("Pages lie side by side, like in a booklet");
    m_facing->setEnabled(false);
    grid->addWidget(m_pages, row, 0);
    grid->addWidget(m_facing, row++, 1);
    connect(m_pages, qOverload<int>(&QSpinBox::valueChanged), this, [this](int n) {
        m_facing->setEnabled(n > 1);
        updateSizeLabel();
    });
    grid->setColumnStretch(0, 1);
    grid->setColumnStretch(1, 1);
    r->addLayout(grid);

    // Advanced options (collapsed by default)
    auto* advToggle = new QToolButton(right);
    advToggle->setText("Advanced Options");
    advToggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    advToggle->setArrowType(Qt::RightArrow);
    advToggle->setCheckable(true);
    advToggle->setAutoRaise(true);
    advToggle->setStyleSheet("QToolButton { border: none; color: #cfcfcf; padding: 6px 0; }");
    r->addWidget(advToggle);
    m_advanced = new QWidget(right);
    auto* adv = new QVBoxLayout(m_advanced);
    adv->setContentsMargins(0, 0, 0, 0);
    adv->setSpacing(4);
    adv->addWidget(caption("Color Profile", m_advanced));
    m_profile = combo(m_advanced, {});
    auto fillProfiles = [this] { // the profiles that fit the color mode
        const ColorMode mode = ColorMode(colorMode());
        const ColorProfiles::Settings st = ColorProfiles::settings();
        m_profile->clear();
        const auto add = [this](ColorProfiles::Space space) {
            for (const ColorProfiles::Entry& e : ColorProfiles::list(space))
                m_profile->addItem(e.name, e.key);
        };
        if (mode == ColorMode::RGB)
            add(ColorProfiles::Space::Rgb);
        else if (mode == ColorMode::CMYK)
            add(ColorProfiles::Space::Cmyk);
        else if (mode == ColorMode::Grayscale)
            add(ColorProfiles::Space::Gray);
        if (mode != ColorMode::CMYK) // ink numbers always need a press
            m_profile->addItem("Don't Color Manage", QString("none"));
        m_profile->setEnabled(m_profile->count() > 1);
        const QString key = mode == ColorMode::CMYK ? st.cmyk : mode == ColorMode::Grayscale ? st.gray : st.rgb;
        m_profile->setCurrentIndex(std::max(0, m_profile->findData(key)));
    };
    fillProfiles();
    connect(m_mode, qOverload<int>(&QComboBox::currentIndexChanged), this, fillProfiles);
    adv->addWidget(m_profile);
    adv->addWidget(caption("Pixel Aspect Ratio", m_advanced));
    adv->addWidget(combo(m_advanced, {"Square Pixels"}));
    m_advanced->hide();
    r->addWidget(m_advanced);
    connect(advToggle, &QToolButton::toggled, this, [this, advToggle](bool on) {
        advToggle->setArrowType(on ? Qt::DownArrow : Qt::RightArrow);
        m_advanced->setVisible(on);
    });

    r->addSpacing(6);
    m_sizeLabel = new QLabel(right);
    m_sizeLabel->setStyleSheet("color: #9a9a9a; font-size: 11px;");
    m_sizeLabel->setWordWrap(true);
    r->addWidget(m_sizeLabel);
    r->addStretch();

    auto* create = new QPushButton("Create", right);
    auto* close = new QPushButton("Close", right);
    create->setDefault(true);
    create->setStyleSheet("QPushButton { background: #2d7de0; color: white; border: none; border-radius: 15px;"
                          " padding: 6px 26px; font-size: 13px; } QPushButton:hover { background: #3b8cf0; }");
    close->setStyleSheet("QPushButton { background: transparent; color: #e0e0e0; border: 2px solid #bdbdbd;"
                         " border-radius: 15px; padding: 5px 24px; font-size: 13px; } QPushButton:hover { background: #3a3a3a; }");
    auto* buttons = new QHBoxLayout;
    buttons->addStretch();
    buttons->addWidget(create);
    buttons->addWidget(close);
    r->addLayout(buttons);
    connect(create, &QPushButton::clicked, this, &QDialog::accept);
    connect(close, &QPushButton::clicked, this, &QDialog::reject);

    auto* main = new QHBoxLayout(this);
    main->setContentsMargins(0, 0, 0, 0);
    main->setSpacing(0);
    main->addWidget(left, 1);
    main->addWidget(right);

    // ---------------------------------------------------------------- behaviour
    auto bindEdit = [this](QDoubleSpinBox* s) {
        connect(s, &QDoubleSpinBox::valueChanged, this, [this] { sizeEdited(); });
    };
    bindEdit(m_width);
    bindEdit(m_height);
    bindEdit(m_resolution);
    connect(m_units, &QComboBox::currentIndexChanged, this, [this] { unitsChanged(); });
    connect(m_resUnits, &QComboBox::currentIndexChanged, this, [this] { resolutionUnitChanged(); });
    connect(m_portrait, &QToolButton::clicked, this, [this] {
        if (m_wPx > m_hPx) { std::swap(m_wPx, m_hPx); applyPreset({QString(), toUnit(m_wPx, m_unit), toUnit(m_hPx, m_unit), m_unit, m_dpi}); }
        updateOrientation();
    });
    connect(m_landscape, &QToolButton::clicked, this, [this] {
        if (m_hPx > m_wPx) { std::swap(m_wPx, m_hPx); applyPreset({QString(), toUnit(m_wPx, m_unit), toUnit(m_hPx, m_unit), m_unit, m_dpi}); }
        updateOrientation();
    });
    connect(m_background, &QComboBox::currentIndexChanged, this, [this](int i) {
        if (i == 4 && !m_updating) {
            const QColor c = ColorPickerDialog::getColor(m_customColor, this, "Background Color");
            if (c.isValid())
                m_customColor = c;
        }
        updateBackgroundSwatch();
    });
    connect(m_bgSwatch, &QToolButton::clicked, this, [this] {
        const QColor c = ColorPickerDialog::getColor(fillColor().alpha() ? fillColor() : m_customColor, this, "Background Color");
        if (!c.isValid())
            return;
        m_customColor = c;
        m_updating = true;
        m_background->setCurrentIndex(4);
        m_updating = false;
        updateBackgroundSwatch();
    });

    connect(m_tabs, &QTabBar::currentChanged, this, &NewDocumentDialog::showCategory);
    connect(m_list, &QListWidget::currentRowChanged, this, [this](int row) {
        if (row >= 0 && row < m_shown.size())
            applyPreset(m_shown[row]);
    });
    connect(m_list, &QListWidget::itemDoubleClicked, this, [this] { accept(); });
    connect(m_list, &QListWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        QListWidgetItem* it = m_list->itemAt(pos);
        if (!it || (m_tabs->currentIndex() != Saved && m_tabs->currentIndex() != Recent))
            return;
        const int row = m_list->row(it);
        if (m_shown[row].clipboard || m_shown[row].name == "Default Size")
            return;
        QMenu menu(this);
        QAction* del = menu.addAction("Remove");
        if (menu.exec(m_list->viewport()->mapToGlobal(pos)) != del)
            return;
        const char* key = m_tabs->currentIndex() == Saved ? "newDoc/saved" : "newDoc/recent";
        QVector<Preset> list = loadList(key);
        const QString enc = encodePreset(m_shown[row]);
        list.erase(std::remove_if(list.begin(), list.end(), [&](const Preset& p) { return encodePreset(p) == enc; }),
                   list.end());
        saveList(key, list);
        showCategory(m_tabs->currentIndex());
    });
    connect(this, &QDialog::accepted, this, &NewDocumentDialog::rememberRecent);

    QSettings s;
    m_updating = true;
    m_background->setCurrentIndex(std::clamp(s.value("newDoc/background", 0).toInt(), 0, 4));
    m_customColor = s.value("newDoc/customColor", QColor(Qt::white)).value<QColor>();
    m_updating = false;
    updateBackgroundSwatch();
    m_tabs->setCurrentIndex(Recent);
    showCategory(Recent);
}

void NewDocumentDialog::showCategory(int index)
{
    m_shown.clear();
    if (index == Recent) {
        const QClipboard* cb = QApplication::clipboard();
        QSize clipSize;
        if (const QMimeData* md = cb->mimeData()) {
            if (md->hasImage()) {
                clipSize = cb->image().size();
            } else if (md->hasUrls()) {
                // An image file copied in File Explorer: use the file's size.
                for (const QUrl& u : md->urls()) {
                    if (!u.isLocalFile())
                        continue;
                    QImageReader r(u.toLocalFile());
                    if (r.canRead() && r.size().isValid()) {
                        clipSize = r.size();
                        break;
                    }
                }
            }
        }
        if (clipSize.width() > 0 && clipSize.height() > 0) {
            Preset p{"Clipboard", double(clipSize.width()), double(clipSize.height()), Pixels, 72};
            p.clipboard = true;
            m_shown.push_back(p);
        }
        m_shown += loadList("newDoc/recent");
        m_shown.push_back({"Default Size", 1920, 1080, Pixels, 72, IconPhoto});
    } else if (index == Saved) {
        m_shown = loadList("newDoc/saved");
    } else {
        m_shown = builtInPresets(index);
    }

    if (index == Recent)
        m_header->setText(QString("YOUR RECENT ITEMS (%1)").arg(m_shown.size()));
    else if (index == Saved)
        m_header->setText(m_shown.isEmpty() ? QString("SAVED PRESETS (0): use the save button next to the name to add one")
                                            : QString("SAVED PRESETS (%1)").arg(m_shown.size()));
    else
        m_header->setText(QString("BLANK DOCUMENT PRESETS (%1)").arg(m_shown.size()));

    QSignalBlocker b(m_list);
    m_list->clear();
    const qreal dpr = devicePixelRatioF();
    for (const Preset& p : m_shown) {
        auto* it = new QListWidgetItem(presetIcon(p, index == Recent && !p.clipboard && p.name != "Default Size", dpr),
                                       QString("%1\n%2").arg(p.name, describe(p)));
        it->setTextAlignment(Qt::AlignHCenter | Qt::AlignTop);
        it->setSizeHint(QSize(170, 160));
        m_list->addItem(it);
    }
    if (!m_shown.isEmpty()) {
        m_list->setCurrentRow(0);
        applyPreset(m_shown[0]);
    }
}

double NewDocumentDialog::toUnit(double px, int unit) const
{
    switch (unit) {
    case Inches: return px / m_dpi;
    case Centimeters: return px / m_dpi * 2.54;
    case Millimeters: return px / m_dpi * 25.4;
    case Points: return px / m_dpi * 72.0;
    case Picas: return px / m_dpi * 6.0;
    default: return px;
    }
}

double NewDocumentDialog::fromUnit(double v, int unit) const
{
    switch (unit) {
    case Inches: return v * m_dpi;
    case Centimeters: return v / 2.54 * m_dpi;
    case Millimeters: return v / 25.4 * m_dpi;
    case Points: return v / 72.0 * m_dpi;
    case Picas: return v / 6.0 * m_dpi;
    default: return v;
    }
}

void NewDocumentDialog::applyPreset(const Preset& p)
{
    m_updating = true;
    m_dpi = p.dpi;
    m_unit = p.unit;
    m_wPx = fromUnit(p.w, p.unit);
    m_hPx = fromUnit(p.h, p.unit);
    m_units->setCurrentIndex(p.unit);
    const bool perCm = m_resUnits->currentIndex() == 1;
    m_resolution->setValue(perCm ? m_dpi / 2.54 : m_dpi);
    const int decimals = m_unit == Pixels ? 0 : 2;
    for (auto* s : {m_width, m_height}) {
        s->setDecimals(decimals);
        s->setRange(m_unit == Pixels ? 1 : 0.001, toUnit(kMaxPixels, m_unit));
    }
    m_width->setValue(p.w);
    m_height->setValue(p.h);
    if (!p.name.isEmpty()) { // (not when only the orientation is turned)
        m_pages->setValue(p.pages);
        m_facing->setChecked(p.facing);
        m_panels = p.panels;
    }
    m_updating = false;
    updateOrientation();
    updateSizeLabel();
}

void NewDocumentDialog::unitsChanged()
{
    if (m_updating)
        return;
    const int unit = m_units->currentIndex();
    applyPreset({QString(), toUnit(m_wPx, unit), toUnit(m_hPx, unit), unit, m_dpi});
}

void NewDocumentDialog::resolutionUnitChanged()
{
    m_updating = true;
    const bool perCm = m_resUnits->currentIndex() == 1;
    m_resolution->setDecimals(perCm ? 2 : 0);
    m_resolution->setValue(perCm ? m_dpi / 2.54 : m_dpi);
    m_updating = false;
}

void NewDocumentDialog::sizeEdited()
{
    if (m_updating)
        return;
    const bool perCm = m_resUnits->currentIndex() == 1;
    const double newDpi = perCm ? m_resolution->value() * 2.54 : m_resolution->value();
    if (m_unit == Pixels) {
        m_dpi = newDpi;
    } else if (std::abs(newDpi - m_dpi) > 1e-6) {
        // Changing resolution keeps the physical size, so the pixel count changes.
        m_dpi = newDpi;
    }
    m_wPx = fromUnit(m_width->value(), m_unit);
    m_hPx = fromUnit(m_height->value(), m_unit);
    // Editing makes it a custom size: drop the gallery highlight.
    {
        QSignalBlocker b(m_list);
        m_list->clearSelection();
    }
    updateOrientation();
    updateSizeLabel();
}

void NewDocumentDialog::updateOrientation()
{
    m_portrait->setChecked(m_hPx >= m_wPx);
    m_landscape->setChecked(m_wPx > m_hPx);
}

void NewDocumentDialog::updateSizeLabel()
{
    const qint64 bytes = qint64(pixelWidth()) * pixelHeight() * 4;
    m_sizeLabel->setText(QString("%1 x %2 pixels · %3")
                             .arg(pixelWidth())
                             .arg(pixelHeight())
                             .arg(QLocale().formattedDataSize(bytes)));
}

void NewDocumentDialog::updateBackgroundSwatch()
{
    const QColor c = fillColor();
    if (c.alpha() == 0)
        m_bgSwatch->setStyleSheet("QToolButton { border: 1px solid #777; background: qlineargradient(x1:0, y1:0, x2:1, y2:1,"
                                  " stop:0 #fff, stop:0.49 #fff, stop:0.5 #bbb, stop:1 #bbb); }");
    else
        m_bgSwatch->setStyleSheet(QString("/*color*/QToolButton { border: 1px solid #777; background: %1; }").arg(c.name()));
}

void NewDocumentDialog::savePreset()
{
    Preset p{documentName(), m_width->value(), m_height->value(), m_unit, m_dpi};
    p.pages = pages();
    p.facing = facingPages();
    p.panels = m_panels;
    QVector<Preset> list = loadList("newDoc/saved");
    list.erase(std::remove_if(list.begin(), list.end(), [&](const Preset& q) { return q.name == p.name; }), list.end());
    list.push_front(p);
    saveList("newDoc/saved", list);
    m_tabs->setCurrentIndex(Saved);
}

void NewDocumentDialog::rememberRecent()
{
    Preset p{"Custom", m_width->value(), m_height->value(), m_unit, m_dpi};
    p.pages = pages();
    p.facing = facingPages();
    p.panels = m_panels;
    QVector<Preset> list = loadList("newDoc/recent");
    const QString key = describe(p);
    list.erase(std::remove_if(list.begin(), list.end(), [&](const Preset& q) { return describe(q) == key; }), list.end());
    list.push_front(p);
    while (list.size() > kMaxRecent)
        list.pop_back();
    saveList("newDoc/recent", list);
    QSettings s;
    s.setValue("newDoc/background", m_background->currentIndex());
    s.setValue("newDoc/customColor", m_customColor);
}

int NewDocumentDialog::pages() const { return m_pages->value(); }
bool NewDocumentDialog::facingPages() const { return m_pages->value() > 1 && m_facing->isChecked(); }

QString NewDocumentDialog::documentName() const
{
    const QString n = m_name->text().trimmed();
    return n.isEmpty() ? QStringLiteral("Untitled") : n;
}

int NewDocumentDialog::pixelWidth() const { return std::clamp(int(std::lround(m_wPx)), 1, kMaxPixels); }
int NewDocumentDialog::pixelHeight() const { return std::clamp(int(std::lround(m_hPx)), 1, kMaxPixels); }
double NewDocumentDialog::resolution() const { return m_dpi; }

QColor NewDocumentDialog::fillColor() const
{
    switch (m_background->currentIndex()) {
    case 1: return Qt::black;
    case 2: return m_bgColor;
    case 3: return Qt::transparent;
    case 4: return m_customColor;
    default: return Qt::white;
    }
}

int NewDocumentDialog::colorMode() const
{
    static const ColorMode modes[] = {ColorMode::RGB, ColorMode::Grayscale, ColorMode::CMYK, ColorMode::Lab, ColorMode::Bitmap};
    return int(modes[std::clamp(m_mode->currentIndex(), 0, 4)]);
}

QByteArray NewDocumentDialog::profile() const
{
    if (!m_profile)
        return ColorProfiles::workingRgb();
    const QString key = m_profile->currentData().toString();
    return key == "none" ? QByteArray() : ColorProfiles::data(key);
}
