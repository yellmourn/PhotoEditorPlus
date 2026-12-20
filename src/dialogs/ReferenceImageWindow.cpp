#include "dialogs/ReferenceImageWindow.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QImageReader>
#include <QLabel>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QSettings>
#include <QSlider>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

class RefView : public QWidget
{
public:
    explicit RefView(ReferenceImageWindow* win) : QWidget(win), m_win(win)
    {
        setMinimumSize(160, 120);
        setMouseTracking(true);
        setFocusPolicy(Qt::StrongFocus);
    }
    void fit()
    {
        const QImage& img = m_win->m_image;
        if (img.isNull() || width() < 2 || height() < 2) {
            m_zoom = 1;
            m_offset = {};
        } else {
            m_zoom = std::min(double(width()) / img.width(), double(height()) / img.height());
            m_offset = QPointF((width() - img.width() * m_zoom) / 2, (height() - img.height() * m_zoom) / 2);
        }
        m_fitted = true;
        update();
    }
    QPoint imagePos(const QPointF& p) const
    {
        return QPoint(int(std::floor((p.x() - m_offset.x()) / m_zoom)), int(std::floor((p.y() - m_offset.y()) / m_zoom)));
    }
    bool pick(const QPointF& p, bool background)
    {
        const QImage& img = m_win->m_image;
        const QPoint ip = imagePos(p);
        if (!img.rect().contains(ip))
            return false;
        const QColor c = QColor::fromRgba(img.pixel(ip));
        emit background ? m_win->backgroundPicked(QColor(c.rgb())) : m_win->foregroundPicked(QColor(c.rgb()));
        return true;
    }

protected:
    void resizeEvent(QResizeEvent*) override
    {
        if (m_fitted)
            fit();
    }
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.fillRect(rect(), QColor(40, 40, 40));
        const QImage& img = m_win->m_image;
        if (img.isNull()) {
            p.setPen(QColor(150, 150, 150));
            p.drawText(rect(), Qt::AlignCenter | Qt::TextWordWrap, "Open or drop a picture here");
            return;
        }
        p.setRenderHint(QPainter::SmoothPixmapTransform, m_zoom < 2);
        p.setOpacity(m_win->m_opacity->value() / 100.0);
        p.drawImage(QRectF(m_offset, QSizeF(img.width() * m_zoom, img.height() * m_zoom)), img);
    }
    void wheelEvent(QWheelEvent* e) override
    {
        if (m_win->m_image.isNull())
            return;
        const double f = std::pow(1.0015, e->angleDelta().y());
        const double nz = std::clamp(m_zoom * f, 0.02, 32.0);
        const QPointF at = e->position();
        m_offset = at - (at - m_offset) * (nz / m_zoom);
        m_zoom = nz;
        m_fitted = false;
        update();
    }
    void mousePressEvent(QMouseEvent* e) override
    {
        const bool alt = e->modifiers() & Qt::AltModifier;
        if (e->button() == Qt::LeftButton && (alt || m_pickMode)) {
            pick(e->position(), alt && (e->modifiers() & Qt::ControlModifier));
            m_picking = true;
            return;
        }
        m_drag = e->position();
        m_dragging = true;
        setCursor(Qt::ClosedHandCursor);
    }
    void mouseMoveEvent(QMouseEvent* e) override
    {
        if (m_picking) {
            pick(e->position(), (e->modifiers() & Qt::ControlModifier) && (e->modifiers() & Qt::AltModifier));
            return;
        }
        if (m_dragging) {
            m_offset += e->position() - m_drag;
            m_drag = e->position();
            m_fitted = false;
            update();
        }
    }
    void mouseReleaseEvent(QMouseEvent*) override
    {
        m_dragging = m_picking = false;
        unsetCursor();
    }
    void mouseDoubleClickEvent(QMouseEvent*) override { fit(); }
    void keyPressEvent(QKeyEvent* e) override
    {
        if (e->key() == Qt::Key_I) {
            m_pickMode = !m_pickMode;
            setCursor(m_pickMode ? Qt::CrossCursor : Qt::ArrowCursor);
        } else if (e->key() == Qt::Key_0 || e->key() == Qt::Key_F) {
            fit();
        } else if (e->key() == Qt::Key_1) {
            m_zoom = 1;
            m_fitted = false;
            update();
        } else {
            QWidget::keyPressEvent(e);
        }
    }

public:
    bool m_pickMode = false;

private:
    ReferenceImageWindow* m_win;
    double m_zoom = 1;
    QPointF m_offset, m_drag;
    bool m_fitted = true, m_dragging = false, m_picking = false;
};

ReferenceImageWindow::ReferenceImageWindow(QWidget* parent) : QWidget(parent, Qt::Tool)
{
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowTitle("Reference Image");
    setAcceptDrops(true);
    resize(360, 300);

    m_opacity = new QSlider(Qt::Horizontal, this);
    m_opacity->setRange(10, 100);
    m_opacity->setValue(100);
    m_opacity->setFixedWidth(80);
    m_opacity->setToolTip("Opacity of the reference picture");
    m_view = new RefView(this);
    connect(m_opacity, &QSlider::valueChanged, m_view, qOverload<>(&QWidget::update));

    auto* open = new QToolButton(this);
    open->setText("Open…");
    open->setAutoRaise(true);
    connect(open, &QToolButton::clicked, this, [this] {
        const QString dir = QSettings().value("reference/lastDir").toString();
        const QString f = QFileDialog::getOpenFileName(this, "Open Reference Image", dir,
                                                       "Images (*.png *.jpg *.jpeg *.bmp *.gif *.tif *.tiff *.webp);;All files (*)");
        if (!f.isEmpty())
            loadFile(f);
    });
    auto* paste = new QToolButton(this);
    paste->setText("Paste");
    paste->setAutoRaise(true);
    paste->setToolTip("Use the picture on the clipboard");
    connect(paste, &QToolButton::clicked, this, [this] {
        const QImage img = QApplication::clipboard()->image();
        if (!img.isNull())
            setImage(img, "Clipboard");
    });
    auto* pickBtn = new QToolButton(this);
    pickBtn->setText("Pick");
    pickBtn->setCheckable(true);
    pickBtn->setAutoRaise(true);
    pickBtn->setToolTip("Click the picture to take its colour (I). Alt+click also works.");
    connect(pickBtn, &QToolButton::toggled, this, [this](bool on) {
        m_view->m_pickMode = on;
        m_view->setCursor(on ? Qt::CrossCursor : Qt::ArrowCursor);
    });
    auto* top = new QCheckBox("On top", this);
    top->setChecked(true);
    top->setToolTip("Keep this window above the main window");
    connect(top, &QCheckBox::toggled, this, [this](bool on) {
        const bool vis = isVisible();
        setWindowFlag(Qt::WindowStaysOnTopHint, on);
        if (vis)
            show();
    });
    setWindowFlag(Qt::WindowStaysOnTopHint, true);
    m_info = new QLabel(this);
    m_info->setStyleSheet("color: #999;");

    auto* bar = new QHBoxLayout;
    bar->setContentsMargins(4, 2, 4, 2);
    bar->addWidget(open);
    bar->addWidget(paste);
    bar->addWidget(pickBtn);
    bar->addWidget(top);
    bar->addStretch();
    bar->addWidget(m_opacity);
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(0);
    lay->addLayout(bar);
    lay->addWidget(m_view, 1);
    lay->addWidget(m_info);
}

bool ReferenceImageWindow::loadFile(const QString& path)
{
    QImageReader r(path);
    r.setAutoTransform(true);
    const QImage img = r.read();
    if (img.isNull())
        return false;
    QSettings().setValue("reference/lastDir", QFileInfo(path).absolutePath());
    QSettings().setValue("reference/lastFile", path);
    setImage(img, QFileInfo(path).fileName());
    return true;
}

void ReferenceImageWindow::setImage(const QImage& img, const QString& title)
{
    m_image = img.convertToFormat(QImage::Format_ARGB32);
    setWindowTitle("Reference: " + title);
    m_info->setText(QString("  %1 × %2 px   wheel = zoom, drag = move, double-click = fit").arg(img.width()).arg(img.height()));
    m_view->fit();
}

void ReferenceImageWindow::dragEnterEvent(QDragEnterEvent* e)
{
    if (e->mimeData()->hasUrls() || e->mimeData()->hasImage())
        e->acceptProposedAction();
}

void ReferenceImageWindow::dropEvent(QDropEvent* e)
{
    if (e->mimeData()->hasImage()) {
        setImage(qvariant_cast<QImage>(e->mimeData()->imageData()), "Dropped picture");
    } else {
        for (const QUrl& u : e->mimeData()->urls())
            if (u.isLocalFile() && loadFile(u.toLocalFile()))
                break;
    }
    e->acceptProposedAction();
}
