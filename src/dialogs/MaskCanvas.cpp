#include "dialogs/MaskCanvas.h"

#include <QApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

MaskCanvas::MaskCanvas(QWidget* parent) : QWidget(parent)
{
    setMouseTracking(true);
    setMinimumSize(320, 240);
    setFocusPolicy(Qt::ClickFocus);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    m_timer = startTimer(120);
    // Space works whatever has the keyboard in the window.
    qApp->installEventFilter(this);
}

namespace {
std::vector<QImage> halves(const QImage& img)
{
    std::vector<QImage> out;
    if (img.isNull())
        return out;
    out.push_back(img);
    while (std::max(out.back().width(), out.back().height()) > 700)
        out.push_back(out.back().scaled(std::max(1, out.back().width() / 2), std::max(1, out.back().height() / 2),
                                        Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(img.format()));
    return out;
}
} // namespace

void MaskCanvas::setPicture(const QImage& img)
{
    const bool same = img.size() == picture().size();
    m_levels = halves(img.convertToFormat(QImage::Format_ARGB32_Premultiplied));
    if (!same) {
        m_centre = QPointF(img.width() / 2.0, img.height() / 2.0);
        fit();
    }
    update();
}

void MaskCanvas::setMask(const QImage& mask)
{
    m_maskLevels = halves(mask);
    update();
}

void MaskCanvas::setBackdrop(const QImage& img)
{
    m_backLevels = halves(img.convertToFormat(QImage::Format_ARGB32_Premultiplied));
    update();
}

double MaskCanvas::fitZoom() const
{
    const QImage& p = picture();
    if (p.isNull())
        return 1;
    return std::min({(width() - 16.0) / p.width(), (height() - 16.0) / p.height(), 4.0});
}

void MaskCanvas::fit()
{
    m_fitted = true;
    m_zoom = std::max(0.005, fitZoom());
    m_centre = QPointF(picture().width() / 2.0, picture().height() / 2.0);
    emit zoomChanged(m_zoom);
    update();
}

void MaskCanvas::pan(QPointF by)
{
    m_centre += by / m_zoom;
    clampCentre();
    update();
}

void MaskCanvas::setZoom(double z, QPointF about)
{
    if (about.x() < 0)
        about = QPointF(width() / 2.0, height() / 2.0);
    const QPointF keep = toPicture(about);
    m_zoom = std::clamp(z, 0.01, 32.0);
    m_fitted = false;
    m_centre = keep - (about - QPointF(width() / 2.0, height() / 2.0)) / m_zoom;
    clampCentre();
    emit zoomChanged(m_zoom);
    update();
}

void MaskCanvas::clampCentre()
{
    m_centre.setX(std::clamp(m_centre.x(), 0.0, double(std::max(1, picture().width()))));
    m_centre.setY(std::clamp(m_centre.y(), 0.0, double(std::max(1, picture().height()))));
}

void MaskCanvas::setPanMode(bool on)
{
    m_pan = on;
    updateCursor();
}

void MaskCanvas::setZoomMode(bool on)
{
    m_zoomTool = on;
    updateCursor();
}

void MaskCanvas::setBrush(double d)
{
    m_brush = d;
    updateCursor();
    update();
}

void MaskCanvas::updateCursor()
{
    if (m_panning)
        setCursor(Qt::ClosedHandCursor);
    else if (m_pan || m_space)
        setCursor(Qt::OpenHandCursor);
    else if (m_zoomTool)
        setCursor(Qt::PointingHandCursor);
    else
        setCursor(m_brush > 0 && m_brush * m_zoom > 8 ? Qt::BlankCursor : Qt::CrossCursor);
}

QPointF MaskCanvas::toPicture(QPointF w) const
{
    return m_centre + (w - QPointF(width() / 2.0, height() / 2.0)) / m_zoom;
}

QPointF MaskCanvas::toWidget(QPointF p) const
{
    return (p - m_centre) * m_zoom + QPointF(width() / 2.0, height() / 2.0);
}

void MaskCanvas::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.fillRect(rect(), QColor(30, 30, 30));
    if (m_levels.empty())
        return;
    // The smallest copy that still has a pixel for every screen pixel, and only the part in view.
    size_t lv = 0;
    const double dpr = devicePixelRatioF();
    while (lv + 1 < m_levels.size() && double(m_levels[lv + 1].width()) / m_levels[0].width() >= m_zoom * dpr)
        ++lv;
    const QImage& img = m_levels[lv];
    const QImage mask = lv < m_maskLevels.size() && m_maskLevels[lv].size() == img.size() ? m_maskLevels[lv] : QImage();
    const double kx = double(img.width()) / m_levels[0].width(), ky = double(img.height()) / m_levels[0].height();
    const QPointF a = toPicture(QPointF(0, 0)), b = toPicture(QPointF(width(), height()));
    const QRect part = QRectF(QPointF(a.x() * kx, a.y() * ky), QPointF(b.x() * kx, b.y() * ky)).toAlignedRect().adjusted(-1, -1, 1, 1)
                       & img.rect();
    if (part.isEmpty())
        return;
    const QImage back = m_view == OnLayers && lv < m_backLevels.size() && m_backLevels[lv].size() == img.size() ? m_backLevels[lv] : QImage();
    QImage out(part.size(), QImage::Format_RGB32);
    const int full = int(std::clamp(m_strength, 0.0, 1.0) * 255);
    for (int y = 0; y < part.height(); ++y) {
        const QRgb* s = reinterpret_cast<const QRgb*>(img.constScanLine(part.top() + y)) + part.left();
        const uchar* m = mask.isNull() ? nullptr : mask.constScanLine(part.top() + y) + part.left();
        const QRgb* bl = back.isNull() ? nullptr : reinterpret_cast<const QRgb*>(back.constScanLine(part.top() + y)) + part.left();
        QRgb* o = reinterpret_cast<QRgb*>(out.scanLine(y));
        for (int x = 0; x < part.width(); ++x) {
            const int k = m ? m[x] : 255;
            const int check = (((part.left() + x) / 8 + (part.top() + y) / 8) & 1) ? 255 : 204;
            // Over a flat grey or the layers below.
            auto over = [&](QRgb c, int alpha, int br, int bg, int bb) {
                const int rest = 255 - qAlpha(c) * alpha / 255;
                return qRgb((qRed(c) * alpha + br * rest) / 255, (qGreen(c) * alpha + bg * rest) / 255, (qBlue(c) * alpha + bb * rest) / 255);
            };
            switch (m ? m_view : Picture) {
            case Onion:
                o[x] = over(s[x], k + (255 - k) * (255 - full) / 255, check, check, check);
                break;
            case OnBlack: {
                const QRgb c = over(s[x], 255, check, check, check);
                const int t = 255 - (255 - k) * full / 255;
                o[x] = qRgb(qRed(c) * t / 255, qGreen(c) * t / 255, qBlue(c) * t / 255);
                break;
            }
            case OnWhite: {
                const QRgb c = over(s[x], 255, check, check, check);
                const int t = 255 - (255 - k) * full / 255;
                o[x] = qRgb((qRed(c) * t + 255 * (255 - t)) / 255, (qGreen(c) * t + 255 * (255 - t)) / 255, (qBlue(c) * t + 255 * (255 - t)) / 255);
                break;
            }
            case BlackWhite:
                o[x] = qRgb(k, k, k);
                break;
            case Overlay: {
                const QRgb c = over(s[x], 255, check, check, check);
                const int t = (m_overlaySelected ? k : 255 - k) * full / 255;
                o[x] = qRgb((qRed(c) * (255 - t) + m_overlay.red() * t) / 255, (qGreen(c) * (255 - t) + m_overlay.green() * t) / 255,
                            (qBlue(c) * (255 - t) + m_overlay.blue() * t) / 255);
                break;
            }
            case OnLayers: {
                const QRgb u = bl ? over(bl[x], 255, check, check, check) : qRgb(check, check, check);
                o[x] = over(s[x], k, qRed(u), qGreen(u), qBlue(u));
                break;
            }
            default:
                o[x] = over(s[x], 255, check, check, check);
                break;
            }
        }
    }
    if (m_view == Ants && !mask.isNull()) {
        for (int y = 0; y < part.height(); ++y) {
            const uchar* m = mask.constScanLine(part.top() + y) + part.left();
            const uchar* up = part.top() + y > 0 ? mask.constScanLine(part.top() + y - 1) + part.left() : m;
            QRgb* o = reinterpret_cast<QRgb*>(out.scanLine(y));
            for (int x = 1; x < part.width(); ++x)
                if ((m[x] >= 128) != (m[x - 1] >= 128) || (m[x] >= 128) != (up[x] >= 128))
                    o[x] = ((part.left() + x + part.top() + y + m_ants) / 4) % 2 ? qRgb(255, 255, 255) : qRgb(0, 0, 0);
        }
    }
    p.setRenderHint(QPainter::SmoothPixmapTransform, m_zoom < 2);
    p.drawImage(QRectF(toWidget(QPointF(part.left() / kx, part.top() / ky)),
                       toWidget(QPointF((part.right() + 1) / kx, (part.bottom() + 1) / ky))), out);
    if (m_extra) {
        p.save();
        m_extra(p);
        p.restore();
    }
    if (m_brush > 0 && !m_panning && !m_pan && !m_space && !m_zoomTool && m_hover.x() > -1e8) {
        const double r = std::max(1.5, m_brush / 2 * m_zoom);
        p.setRenderHint(QPainter::Antialiasing);
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QColor(0, 0, 0, 200), 1));
        p.drawEllipse(m_hover, r + 0.5, r + 0.5);
        p.setPen(QPen(QColor(255, 255, 255, 220), 1));
        p.drawEllipse(m_hover, r - 0.5, r - 0.5);
        if (m_sign) {
            p.drawLine(m_hover + QPointF(-3, 0), m_hover + QPointF(3, 0));
            if (m_sign > 0)
                p.drawLine(m_hover + QPointF(0, -3), m_hover + QPointF(0, 3));
        }
    }
}

void MaskCanvas::mousePressEvent(QMouseEvent* e)
{
    m_last = e->position();
    if (e->button() == Qt::MiddleButton || (e->button() == Qt::LeftButton && (m_pan || m_space))) {
        m_panning = true;
        updateCursor();
        return;
    }
    if (e->button() != Qt::LeftButton)
        return;
    if (m_zoomTool) {
        setZoom(m_zoom * (e->modifiers() & Qt::AltModifier ? 0.5 : 2.0), e->position());
        return;
    }
    m_stroking = true;
    emit pressed(toPicture(e->position()), e->modifiers());
}

void MaskCanvas::mouseMoveEvent(QMouseEvent* e)
{
    m_hover = e->position();
    if (m_panning) {
        m_centre -= (e->position() - m_last) / m_zoom;
        m_fitted = false;
        clampCentre();
    } else if (m_stroking) {
        emit dragged(toPicture(e->position()));
    } else {
        emit hovered(toPicture(e->position()));
    }
    m_last = e->position();
    update();
}

void MaskCanvas::mouseReleaseEvent(QMouseEvent* e)
{
    if (m_panning) {
        m_panning = false;
        updateCursor();
        return;
    }
    if (m_stroking && e->button() == Qt::LeftButton) {
        m_stroking = false;
        emit released(toPicture(e->position()));
    }
}

void MaskCanvas::wheelEvent(QWheelEvent* e)
{
    setZoom(m_zoom * std::pow(1.2, e->angleDelta().y() / 120.0), e->position());
    e->accept();
}

void MaskCanvas::leaveEvent(QEvent*)
{
    m_hover = QPointF(-1e9, -1e9);
    emit left();
    update();
}

void MaskCanvas::resizeEvent(QResizeEvent*)
{
    if (m_fitted)
        fit();
}

void MaskCanvas::timerEvent(QTimerEvent*)
{
    if (m_view == Ants && isVisible()) {
        m_ants = (m_ants + 1) % 8;
        update();
    }
}

bool MaskCanvas::eventFilter(QObject* o, QEvent* e)
{
    if ((e->type() == QEvent::KeyPress || e->type() == QEvent::KeyRelease) && isVisible() && window()->isActiveWindow()) {
        auto* k = static_cast<QKeyEvent*>(e);
        // Not while typing in a field.
        if (k->key() == Qt::Key_Space && !(QApplication::focusWidget() && QApplication::focusWidget()->inherits("QLineEdit"))) {
            if (!k->isAutoRepeat()) {
                m_space = e->type() == QEvent::KeyPress;
                updateCursor();
                update();
            }
            return true;
        }
    }
    return QWidget::eventFilter(o, e);
}
