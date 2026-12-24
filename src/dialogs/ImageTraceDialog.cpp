#include "dialogs/ImageTraceDialog.h"

#include "dialogs/MaskCanvas.h"
#include "dialogs/SelectDialogs.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QLabel>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QSettings>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtConcurrent>

namespace {

enum View { ResultView, ResultOutlines, OutlinesOnly, Original };

// The colors that were found.
class SwatchStrip : public QWidget
{
public:
    using QWidget::QWidget;
    std::vector<QColor> colors;
    QSize sizeHint() const override { return {200, 22}; }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        const int n = int(colors.size());
        if (!n)
            return;
        const double w = std::min(22.0, double(width()) / n);
        for (int i = 0; i < n; ++i) {
            const QRectF r(i * w, 1, std::max(1.0, w - (w > 6 ? 2 : 0)), height() - 2);
            p.fillRect(r, colors[size_t(i)]);
            if (w > 6) {
                p.setPen(QColor(120, 120, 120));
                p.drawRect(r.adjusted(0, 0, -1, -1));
            }
        }
    }
};

} // namespace

ImageTraceDialog::ImageTraceDialog(const QImage& picture, const QString& svgPath, QWidget* parent)
    : QDialog(parent), m_picture(picture.convertToFormat(QImage::Format_ARGB32_Premultiplied)), m_svgPath(svgPath)
{
    setWindowTitle("Image Trace");
    setWindowFlag(Qt::WindowMaximizeButtonHint, true);
    resize(1180, 780);

    m_timer = new QTimer(this);
    m_timer->setSingleShot(true);
    m_timer->setInterval(150);
    connect(m_timer, &QTimer::timeout, this, &ImageTraceDialog::start);
    connect(&m_watch, &QFutureWatcher<ImageTrace::Result>::finished, this, &ImageTraceDialog::finished);

    m_canvas = new MaskCanvas(this);
    m_canvas->setView(MaskCanvas::Picture);
    m_canvas->setPicture(m_picture);
    m_canvas->setPanMode(true);
    m_canvas->setPainter([this](QPainter& p) { paintShapes(p); });

    // Below the picture: view, zoom, and what came out.
    auto* bar = new QHBoxLayout;
    m_view = new QComboBox(this);
    m_view->addItems({"Result", "Result with Outlines", "Outlines", "Original"});
    m_view->setToolTip("What the preview shows. Hold the button beside it to compare with the original.");
    connect(m_view, &QComboBox::currentIndexChanged, this, [this] { showResult(); });
    auto* compare = new QToolButton(this);
    compare->setText("Compare");
    compare->setToolTip("Hold to see the original");
    connect(compare, &QToolButton::pressed, this, [this] {
        m_canvas->setPainter({});
        m_canvas->setPicture(m_picture);
        m_canvas->update();
    });
    connect(compare, &QToolButton::released, this, [this] {
        m_canvas->setPainter([this](QPainter& p) { paintShapes(p); });
        showResult();
    });
    auto* fit = new QToolButton(this);
    fit->setText("Fit");
    connect(fit, &QToolButton::clicked, m_canvas, &MaskCanvas::fit);
    auto* full = new QToolButton(this);
    full->setText("100%");
    connect(full, &QToolButton::clicked, this, [this] { m_canvas->setZoom(1); });
    auto* zoom = new QLabel(this);
    connect(m_canvas, &MaskCanvas::zoomChanged, zoom, [zoom](double z) { zoom->setText(QString("%1%").arg(z * 100, 0, 'f', z < 0.1 ? 1 : 0)); });
    m_status = new QLabel(this);
    m_status->setStyleSheet("color: #9a9a9a;");
    bar->addWidget(m_view);
    bar->addWidget(compare);
    bar->addSpacing(12);
    bar->addWidget(fit);
    bar->addWidget(full);
    bar->addWidget(zoom);
    bar->addStretch();
    bar->addWidget(m_status);
    auto* left = new QVBoxLayout;
    left->addWidget(m_canvas, 1);
    left->addLayout(bar);

    auto* side = new QWidget(this);
    side->setFixedWidth(330);
    auto* l = new QVBoxLayout(side);
    l->setContentsMargins(8, 0, 0, 0);
    auto heading = [&](const QString& t) {
        l->addSpacing(6);
        l->addWidget(new QLabel("<b>" + t + "</b>", side));
    };
    auto row = [&](SliderRow** out, const QString& name, int min, int max, int value, const QString& suffix, const QString& tip) {
        *out = new SliderRow(name, min, max, value, suffix, side);
        (*out)->setToolTip(tip);
        connect(*out, &SliderRow::valueChanged, this, &ImageTraceDialog::changed);
        l->addWidget(*out);
    };
    auto check = [&](QCheckBox** out, const QString& name, const QString& tip) {
        *out = new QCheckBox(name, side);
        (*out)->setToolTip(tip);
        connect(*out, &QCheckBox::toggled, this, &ImageTraceDialog::changed);
        l->addWidget(*out);
    };

    auto* top = new QFormLayout;
    m_preset = new QComboBox(side);
    m_preset->addItem("Custom");
    for (const ImageTrace::Preset& p : ImageTrace::presets()) {
        m_preset->addItem(p.name);
        m_preset->setItemData(m_preset->count() - 1, p.tip, Qt::ToolTipRole);
    }
    top->addRow("Preset:", m_preset);
    m_mode = new QComboBox(side);
    m_mode->addItems({"Color", "Grays", "Black and White", "Single Lines"});
    top->addRow("Mode:", m_mode);
    l->addLayout(top);
    connect(m_preset, &QComboBox::activated, this, [this](int i) {
        if (i > 0)
            show(ImageTrace::presets()[size_t(i - 1)].options);
    });
    connect(m_mode, &QComboBox::currentIndexChanged, this, &ImageTraceDialog::changed);

    heading("Colors");
    check(&m_auto, "Find the number of colors", "Looks how many different colors the picture really has");
    row(&m_colors, "Colors:", 2, 64, 6, "", "More colors follow the picture better, fewer give simpler shapes");
    row(&m_threshold, "Threshold:", 1, 255, 128, "", "Everything darker than this counts as black");
    m_swatches = new SwatchStrip(side);
    m_swatches->setFixedHeight(22);
    m_swatches->setToolTip("The colors of the result");
    l->addWidget(m_swatches);
    auto* back = new QFormLayout;
    m_background = new QComboBox(side);
    m_background->addItems({"Keep", "Leave Out Around the Picture", "Leave Out Everywhere"});
    m_background->setToolTip("The color along the edges of the picture. \"Everywhere\" also takes it out of holes, such as the inside of an O.");
    connect(m_background, &QComboBox::currentIndexChanged, this, &ImageTraceDialog::changed);
    back->addRow("Background:", m_background);
    l->addLayout(back);

    heading("Shapes");
    row(&m_detail, "Detail:", 0, 100, 70, "%", "Higher follows the picture more closely, lower gives smoother curves with fewer points");
    row(&m_corners, "Corners:", 0, 100, 60, "%", "Higher keeps more corners sharp, lower rounds them");
    row(&m_noise, "Ignore Below:", 1, 500, 10, " px", "Spots with fewer pixels than this are left out");
    row(&m_smooth, "Smooth First:", 0, 10, 0, "", "Evens out grain and paper texture before tracing");
    row(&m_thickest, "Thickest Line:", 1, 100, 12, " px", "Parts thicker than this become filled shapes instead of lines");
    check(&m_regular, "Exact lines, circles and ellipses", "What is nearly straight or round becomes exactly that");
    check(&m_overlap, "Overlap colors to avoid gaps", "Colors reach a little under the ones above them. Turn off to get shapes that lie side by side like a puzzle.");

    heading("Make");
    m_output = new QComboBox(side);
    m_output->addItems({"One Layer for Each Color", "One Layer for Each Shape", "A Path in the Paths Panel"});
    l->addWidget(m_output);
    connect(m_output, &QComboBox::currentIndexChanged, this, [this] { updateRows(); });
    m_hide = new QCheckBox("Hide the original layer", side);
    l->addWidget(m_hide);
    l->addStretch();

    auto* svg = new QPushButton("Save as SVG…", side);
    svg->setToolTip("Saves the result as a file for other drawing programs, cutting machines and web pages");
    svg->setAutoDefault(false);
    connect(svg, &QPushButton::clicked, this, &ImageTraceDialog::saveSvg);
    auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, side);
    connect(box, &QDialogButtonBox::accepted, this, &ImageTraceDialog::accept);
    connect(box, &QDialogButtonBox::rejected, this, &ImageTraceDialog::reject);
    auto* end = new QHBoxLayout;
    end->addWidget(svg);
    end->addWidget(box, 1);
    l->addLayout(end);

    auto* all = new QHBoxLayout(this);
    all->addLayout(left, 1);
    all->addWidget(side);

    QSettings s;
    const QJsonObject last = QJsonDocument::fromJson(s.value("imageTrace/options").toByteArray()).object();
    m_output->setCurrentIndex(std::clamp(s.value("imageTrace/output", 0).toInt(), 0, 2));
    m_hide->setChecked(s.value("imageTrace/hide", true).toBool());
    show(ImageTrace::Options::fromJson(last));
}

ImageTraceDialog::~ImageTraceDialog()
{
    if (m_stop)
        *m_stop = true;
    m_watch.disconnect(this);
    m_watch.waitForFinished();
}

ImageTrace::Options ImageTraceDialog::options() const
{
    ImageTrace::Options o;
    o.mode = m_mode->currentIndex();
    o.autoColors = m_auto->isChecked();
    o.colors = m_colors->value();
    o.threshold = m_threshold->value();
    o.detail = m_detail->value();
    o.corners = m_corners->value();
    o.noise = m_noise->value();
    o.smooth = m_smooth->value();
    o.background = m_background->currentIndex();
    o.overlap = m_overlap->isChecked();
    o.regular = m_regular->isChecked();
    o.thickest = m_thickest->value();
    return o;
}

int ImageTraceDialog::output() const { return m_output->currentIndex(); }
bool ImageTraceDialog::hideOriginal() const { return m_hide->isChecked(); }

void ImageTraceDialog::show(const ImageTrace::Options& o)
{
    m_filling = true;
    m_mode->setCurrentIndex(o.mode);
    m_auto->setChecked(o.autoColors);
    m_colors->setValue(o.colors);
    m_threshold->setValue(o.threshold);
    m_detail->setValue(o.detail);
    m_corners->setValue(o.corners);
    m_noise->setValue(o.noise);
    m_smooth->setValue(o.smooth);
    m_background->setCurrentIndex(o.background);
    m_overlap->setChecked(o.overlap);
    m_regular->setChecked(o.regular);
    m_thickest->setValue(int(std::lround(o.thickest)));
    m_filling = false;
    changed();
}

void ImageTraceDialog::changed()
{
    if (m_filling)
        return;
    const ImageTrace::Options o = options();
    int preset = 0;
    for (size_t i = 0; i < ImageTrace::presets().size(); ++i)
        if (ImageTrace::presets()[i].options == o)
            preset = int(i) + 1;
    m_preset->setCurrentIndex(preset);
    updateRows();
    m_timer->start();
}

void ImageTraceDialog::updateRows()
{
    const int mode = m_mode->currentIndex();
    const bool colors = mode == ImageTrace::Options::Color || mode == ImageTrace::Options::Gray, lines = mode == ImageTrace::Options::Lines;
    m_auto->setVisible(colors);
    m_colors->setVisible(colors);
    m_colors->setEnabled(!m_auto->isChecked());
    m_threshold->setVisible(!colors);
    m_thickest->setVisible(lines);
    m_background->setEnabled(!lines);
    m_overlap->setEnabled(!lines);
    m_hide->setEnabled(m_output->currentIndex() != OnePath);
    if (!m_result.isEmpty() && !m_watch.isRunning() && !m_timer->isActive())
        showResult();
}

void ImageTraceDialog::start()
{
    if (m_watch.isRunning()) { // the old settings aren't wanted any more
        *m_stop = true;
        m_dirty = true;
        return;
    }
    m_dirty = false;
    m_status->setText("Tracing…");
    m_stop = std::make_shared<std::atomic<bool>>(false);
    m_shown = options();
    m_watch.setFuture(QtConcurrent::run([pic = m_picture, o = m_shown, stop = m_stop] { return ImageTrace::trace(pic, o, stop.get()); }));
}

void ImageTraceDialog::finished()
{
    if (m_dirty) {
        start();
        return;
    }
    m_result = m_watch.result();
    m_paths.clear();
    for (const ImageTrace::Shape& s : m_result.shapes)
        m_paths.push_back(s.path.toPainterPath());
    static_cast<SwatchStrip*>(m_swatches)->colors = m_result.palette;
    m_swatches->update();
    showResult();
}

void ImageTraceDialog::showResult()
{
    const int view = m_view->currentIndex();
    if (view == Original) {
        m_canvas->setPicture(m_picture);
    } else {
        // Zoomed out, the canvas shows this picture; closer up, paintShapes() draws the curves themselves.
        QImage img(m_picture.size(), QImage::Format_ARGB32_Premultiplied);
        img.fill(view == OutlinesOnly ? Qt::white : Qt::transparent);
        if (view != OutlinesOnly) {
            QPainter p(&img);
            ImageTrace::draw(p, m_result);
        }
        m_canvas->setPicture(img);
    }
    m_canvas->update();
    if (m_result.isEmpty()) {
        m_status->setText("Nothing was found with these settings.");
        return;
    }
    const QLocale lc = QLocale::c();
    auto num = [&](int n, const QString& what) { return QString(lc.toString(n)).append(" " + what + (n == 1 ? "" : "s")); };
    QString text = num(m_result.pieces, m_shown.mode == ImageTrace::Options::Lines ? "line" : "shape") + ", " + num(m_result.points, "point");
    if (m_output->currentIndex() == LayerPerPiece && m_result.pieces > kMostLayers)
        text = QString("%1: too many for a layer each, there will be one for each color.").arg(num(m_result.pieces, "shape"));
    m_status->setText(text);
}

void ImageTraceDialog::paintShapes(QPainter& p)
{
    const int view = m_view->currentIndex();
    if (view == Original || m_result.isEmpty())
        return;
    const double z = m_canvas->zoom();
    const QPointF o = m_canvas->toWidget(QPointF(0, 0));
    const QRectF part(m_canvas->toPicture(QPointF(0, 0)), m_canvas->toPicture(QPointF(m_canvas->width(), m_canvas->height())));
    const QRectF page = QRectF(QPointF(0, 0), QSizeF(m_picture.size()));
    p.setRenderHint(QPainter::Antialiasing);
    p.translate(o);
    p.scale(z, z);
    if (z > 1.01 && view != OutlinesOnly) {
        // Over a fresh background, so that the soft edges of the picture below don't show.
        p.setRenderHint(QPainter::Antialiasing, false);
        const QRect cells = (part & page).toAlignedRect();
        for (int y = cells.top() / 8; y <= cells.bottom() / 8; ++y)
            for (int x = cells.left() / 8; x <= cells.right() / 8; ++x)
                p.fillRect(QRectF(x * 8, y * 8, 8, 8) & page, (x + y) & 1 ? Qt::white : QColor(204, 204, 204));
        p.setRenderHint(QPainter::Antialiasing);
        p.setClipRect(page);
        for (size_t i = 0; i < m_paths.size(); ++i) {
            const ImageTrace::Shape& s = m_result.shapes[i];
            if (s.stroke > 0)
                p.strokePath(m_paths[i], QPen(s.color, s.stroke, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            else
                p.fillPath(m_paths[i], s.color);
        }
        p.setClipping(false);
    }
    if (view == ResultView)
        return;
    QPen pen(QColor(0, 130, 255), 1);
    pen.setCosmetic(true);
    for (const QPainterPath& path : m_paths)
        p.strokePath(path, pen);
    // The points, when they aren't too crowded.
    const double share = std::min(1.0, part.width() * part.height() / std::max(1.0, page.width() * page.height()));
    if (m_result.points * share > 2500)
        return;
    const double r = 2.2 / z;
    for (const ImageTrace::Shape& s : m_result.shapes)
        for (const SubPath& sub : s.path.subs)
            for (const PathPoint& pt : sub.pts)
                if (part.contains(pt.p))
                    p.fillRect(QRectF(pt.p.x() - r, pt.p.y() - r, 2 * r, 2 * r), QColor(0, 90, 220));
}

void ImageTraceDialog::waitForTest()
{
    do {
        QApplication::processEvents(QEventLoop::AllEvents, 20);
        if (m_timer->isActive()) {
            m_timer->stop();
            start();
        }
    } while (m_watch.isRunning() || m_timer->isActive() || m_dirty);
    QApplication::processEvents();
}

void ImageTraceDialog::accept()
{
    if (m_watch.isRunning() || m_timer->isActive() || !(m_shown == options())) {
        QApplication::setOverrideCursor(Qt::WaitCursor);
        setEnabled(false);
        waitForTest();
        setEnabled(true);
        QApplication::restoreOverrideCursor();
    }
    if (m_result.isEmpty())
        return; // the status line says so
    QSettings s;
    s.setValue("imageTrace/options", QJsonDocument(options().toJson()).toJson(QJsonDocument::Compact));
    s.setValue("imageTrace/output", output());
    s.setValue("imageTrace/hide", m_hide->isChecked());
    QDialog::accept();
}

void ImageTraceDialog::saveSvg()
{
    QString path = QFileDialog::getSaveFileName(this, "Save as SVG", m_svgPath, "SVG (*.svg)");
    if (path.isEmpty())
        return;
    if (!path.endsWith(".svg", Qt::CaseInsensitive))
        path += ".svg";
    waitForTest();
    if (m_result.isEmpty())
        return;
    const QByteArray data = ImageTrace::svg(m_result);
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly) || f.write(data) != data.size()) {
        QMessageBox::warning(this, "Save as SVG", "The file could not be saved.\n\n" + f.errorString());
        return;
    }
    m_svgPath = path;
    m_status->setText("Saved " + QFileInfo(path).fileName());
}
