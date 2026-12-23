#include "dialogs/NeuralDialog.h"

#include "ai/AiCatalog.h"
#include "ai/AiClient.h"
#include "dialogs/MaskCanvas.h"
#include "dialogs/SelectDialogs.h"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QImageReader>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPainter>
#include <QProgressBar>
#include <QPushButton>
#include <QSettings>
#include <QStackedWidget>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QCoreApplication>

#include <algorithm>
#include <cmath>

using AiMake::Neural;

namespace {

constexpr double kPreviewPixels = 1.5e6; // more would make every change slow on the processor

QLabel* hintLabel(const QString& t, QWidget* parent)
{
    auto* l = new QLabel(t, parent);
    l->setWordWrap(true);
    l->setStyleSheet("color: #9a9a9a;");
    return l;
}

} // namespace

NeuralDialog::NeuralDialog(const QImage& picture, QWidget* parent) : QDialog(parent)
{
    setWindowTitle("Neural Filters");
    setWindowFlag(Qt::WindowMaximizeButtonHint, true);
    resize(1180, 740);
    const double pixels = double(picture.width()) * picture.height();
    m_k = std::min(1.0, std::sqrt(kPreviewPixels / pixels));
    m_picture = m_k < 1 ? picture.scaled(QSize(std::max(1, int(picture.width() * m_k)), std::max(1, int(picture.height() * m_k))), Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                        : picture;
    m_picture = m_picture.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    m_shown = m_picture;
    m_ai = new AiMake::Quiet(this);

    m_entries = {
        {Neural::Skin, "Skin Smoothing", AiCatalog::kFaces, "Evens out skin on faces and necks. Eyes, lips and hair stay sharp."},
        {Neural::FaceChange, "Face and Expression", AiCatalog::kFace,
         "Changes a smile, where someone looks and how the head is turned. Small changes look most natural. Click a face to choose it."},
        {Neural::Colorize, "Colorize", AiCatalog::kColorize, "Gives a black and white photo colors. The colors are a guess, not a record of the real ones."},
        {Neural::Style, "Style Transfer", AiCatalog::kStyle, "Paints the picture in the look of another one."},
        {Neural::Restore, "Photo Restoration", AiCatalog::kRestoreFace,
         "Clears up blurred faces, grain and JPEG blocks. The AI makes up lost detail in faces, so check that people still look like themselves."},
    };

    // Left: the filters.
    m_list = new QListWidget(this);
    m_list->setFixedWidth(190);
    m_list->setSpacing(2);
    for (const Entry& e : std::as_const(m_entries)) {
        auto* it = new QListWidgetItem(e.name, m_list);
        it->setSizeHint(QSize(170, 34));
        if (!installed(e)) {
            it->setText(e.name + "\n(needs a model pack)");
            it->setSizeHint(QSize(170, 44));
            it->setForeground(QColor(140, 140, 140));
        }
    }

    // Middle: the preview.
    m_canvas = new MaskCanvas(this);
    m_canvas->setView(MaskCanvas::Picture);
    m_canvas->setPicture(m_picture);
    m_canvas->setPainter([this](QPainter& p) { showFaces(p); });
    connect(m_canvas, &MaskCanvas::pressed, this, [this](QPointF at) {
        if (m_s.kind != Neural::FaceChange)
            return;
        for (int i = 0; i < m_faces.size(); ++i)
            if (m_faces[i].box.adjusted(-8, -8, 8, 8).contains(at)) {
                m_face = i;
                loadFace();
            }
    });
    auto* middle = new QVBoxLayout;
    middle->addWidget(m_canvas, 1);
    auto* bar = new QHBoxLayout;
    auto* fit = new QToolButton(this);
    fit->setText("Fit");
    connect(fit, &QToolButton::clicked, m_canvas, &MaskCanvas::fit);
    auto* full = new QToolButton(this);
    full->setText("100%");
    connect(full, &QToolButton::clicked, m_canvas, [this] { m_canvas->setZoom(1); });
    m_before = new QCheckBox("Show Original", this);
    connect(m_before, &QCheckBox::toggled, this, [this](bool on) { m_canvas->setPicture(on ? m_picture : m_shown); });
    m_status = new QLabel(this);
    m_status->setStyleSheet("color: #9a9a9a;");
    m_bar = new QProgressBar(this);
    m_bar->setRange(0, 100);
    m_bar->setTextVisible(false);
    m_bar->setFixedSize(120, 8);
    m_bar->hide();
    bar->addWidget(fit);
    bar->addWidget(full);
    bar->addSpacing(8);
    bar->addWidget(m_before);
    bar->addStretch();
    bar->addWidget(m_status);
    bar->addWidget(m_bar);
    middle->addLayout(bar);

    // Right: settings.
    auto* side = new QWidget(this);
    side->setFixedWidth(330);
    auto* sv = new QVBoxLayout(side);
    sv->setContentsMargins(0, 0, 0, 0);
    m_hint = hintLabel(QString(), side);
    m_pages = new QStackedWidget(side);
    buildPages(m_pages);
    sv->addWidget(m_hint);
    sv->addSpacing(6);
    sv->addWidget(m_pages, 1);
    if (m_k < 1)
        sv->addWidget(hintLabel("The preview is a smaller copy of the picture. OK works on the full size, which takes longer.", side));
    sv->addWidget(hintLabel("The result goes on a new layer.", side));
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, side);
    m_ok = buttons->button(QDialogButtonBox::Ok);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    sv->addWidget(buttons);

    auto* lay = new QHBoxLayout(this);
    lay->addWidget(m_list);
    lay->addLayout(middle, 1);
    lay->addWidget(side);

    m_timer = new QTimer(this);
    m_timer->setSingleShot(true);
    m_timer->setInterval(180);
    connect(m_timer, &QTimer::timeout, this, &NeuralDialog::preview);
    connect(m_ai, &AiMake::Quiet::progress, this, [this](double v) { m_bar->setValue(int(v * 100)); });
    connect(m_list, &QListWidget::currentRowChanged, this, [this] { chosen(); });
    int start = QSettings().value("ai/neural", 0).toInt();
    if (start < 0 || start >= m_entries.size() || !installed(m_entries[start]))
        start = 0;
    m_list->setCurrentRow(start);
}

NeuralDialog::~NeuralDialog() = default;

bool NeuralDialog::installed(const Entry& e) const { return AiClient::hasTask(e.task); }

QString NeuralDialog::filterName() const { return m_entries.value(m_list->currentRow()).name; }

void NeuralDialog::buildPages(QStackedWidget* pages)
{
    auto page = [pages] {
        auto* w = new QWidget(pages);
        auto* v = new QVBoxLayout(w);
        v->setContentsMargins(0, 0, 0, 0);
        pages->addWidget(w);
        return v;
    };
    auto slider = [this](QVBoxLayout* v, const QString& name, int min, int max, int value, const QString& tip = QString()) {
        auto* s = new SliderRow(name, min, max, value, min < 0 ? "" : "%", v->parentWidget());
        s->setToolTip(tip);
        v->addWidget(s);
        connect(s, &SliderRow::valueChanged, this, [this] { later(); });
        return s;
    };
    // Skin Smoothing
    QVBoxLayout* v = page();
    m_blur = slider(v, "Blur:", 0, 100, m_s.blur, "How big the spots and lines are that disappear");
    m_smooth = slider(v, "Smoothness:", 0, 100, m_s.smooth, "How strong it is; high values also take away fine skin texture");
    v->addStretch();
    // Face and Expression
    v = page();
    m_which = new QLabel(pages);
    v->addWidget(m_which);
    const struct { const char *key, *name; } moves[] = {{"smile", "Smile:"}, {"surprise", "Surprise:"}, {"anger", "Anger:"}, {"eyes", "Eyes Open:"},
                                                       {"gazeX", "Look Sideways:"}, {"gazeY", "Look Up:"}, {"mouth", "Mouth Open:"}, {"brows", "Eyebrows:"},
                                                       {"turn", "Turn Head:"}, {"nod", "Nod:"}, {"lean", "Lean Head:"}};
    for (const auto& m : moves) {
        const bool oneWay = QByteArray(m.key) == "surprise" || QByteArray(m.key) == "anger";
        auto* s = new SliderRow(m.name, oneWay ? 0 : -100, 100, 0, "", v->parentWidget());
        v->addWidget(s);
        m_moves << QPair<QString, SliderRow*>(m.key, s);
        const QString key = m.key;
        connect(s, &SliderRow::valueChanged, this, [this, key](int value) {
            if (m_loading)
                return;
            m_s.faces[m_face][key] = value;
            later();
        });
    }
    auto* reset = new QPushButton("Reset This Face", pages);
    connect(reset, &QPushButton::clicked, this, [this] {
        m_s.faces.erase(m_face);
        loadFace();
        later();
    });
    v->addWidget(reset, 0, Qt::AlignLeft);
    v->addStretch();
    // Colorize
    v = page();
    m_colorStrength = slider(v, "Strength:", 0, 100, 100);
    m_saturation = slider(v, "Saturation:", -100, 100, 0);
    m_warmth = slider(v, "Warmth:", -100, 100, 0);
    v->addStretch();
    // Style Transfer
    v = page();
    m_looks = new QListWidget(pages);
    m_looks->setViewMode(QListView::IconMode);
    m_looks->setIconSize(QSize(88, 88));
    m_looks->setGridSize(QSize(100, 112));
    m_looks->setResizeMode(QListView::Adjust);
    m_looks->setMovement(QListView::Static);
    m_looks->setMinimumHeight(240);
    v->addWidget(m_looks, 1);
    auto* own = new QPushButton("Add a Picture as Style…", pages);
    connect(own, &QPushButton::clicked, this, [this] {
        const QString f = QFileDialog::getOpenFileName(this, "Picture to Take the Style From", QString(), "Pictures (*.jpg *.jpeg *.png *.webp *.bmp *.tif *.tiff)");
        if (f.isEmpty())
            return;
        if (!QImageReader(f).canRead()) {
            QMessageBox::information(this, "Style Transfer", "This picture couldn't be opened.");
            return;
        }
        QSettings st;
        QStringList mine = st.value("ai/styles").toStringList();
        mine.removeAll(f);
        mine.prepend(f);
        st.setValue("ai/styles", QStringList(mine.mid(0, 12)));
        fillLooks(f);
    });
    v->addWidget(own);
    m_styleStrength = slider(v, "Strength:", 0, 100, 100);
    m_strokes = slider(v, "Brush Size:", 0, 100, m_s.strokes);
    m_keepColors = new QCheckBox("Keep the Picture's Own Colors", pages);
    connect(m_keepColors, &QCheckBox::toggled, this, [this] { later(); });
    v->addWidget(m_keepColors);
    fillLooks(QSettings().value("ai/style").toString());
    connect(m_looks, &QListWidget::currentItemChanged, this, [this] { later(); });
    // Photo Restoration
    v = page();
    m_clear = slider(v, "Clear Up Faces:", 0, 100, m_s.clearFaces);
    m_noise = slider(v, "Remove Grain:", 0, 100, 0);
    m_jpeg = slider(v, "Repair JPEG:", 0, 100, 0);
    if (!AiClient::hasTask(AiCatalog::kDenoise)) {
        m_noise->setEnabled(false);
        m_noise->setToolTip("Needs the \"Photo helpers\" pack (Preferences > Local Models)");
    }
    m_alsoColor = new QCheckBox("Colorize As Well", pages);
    connect(m_alsoColor, &QCheckBox::toggled, this, [this] { later(); });
    v->addWidget(m_alsoColor);
    v->addStretch();
    // The sliders of a page start at the same place.
    for (int i = 0; i < pages->count(); ++i) {
        int width = 0;
        const QList<SliderRow*> rows = pages->widget(i)->findChildren<SliderRow*>();
        for (const SliderRow* r : rows)
            width = std::max(width, r->findChild<QLabel*>()->sizeHint().width());
        for (const SliderRow* r : rows)
            r->findChild<QLabel*>()->setFixedWidth(width);
    }
}

// The built-in styles, then the person's own pictures.
void NeuralDialog::fillLooks(const QString& select)
{
    const QSignalBlocker block(m_looks);
    m_looks->clear();
    auto add = [this, &select](const QString& path, const QString& name) {
        QImageReader r(path);
        r.setAutoTransform(true);
        QImage i = r.read();
        if (i.isNull())
            return;
        const int s = std::min(i.width(), i.height());
        i = i.copy((i.width() - s) / 2, (i.height() - s) / 2, s, s).scaled(88, 88, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        auto* it = new QListWidgetItem(QIcon(QPixmap::fromImage(i)), name, m_looks);
        it->setData(Qt::UserRole, path);
        if (path == select)
            m_looks->setCurrentItem(it);
    };
    const QList<QPair<QString, QString>> builtIn = {{"oil", "Oil Paint"}, {"watercolor", "Watercolor"}, {"ink", "Ink Drawing"}, {"swirl", "Swirling Night"},
                                                    {"mosaic", "Mosaic"}, {"pop", "Pop Art"}, {"pencil", "Colored Pencil"}, {"wave", "Woodblock"}};
    for (const auto& [file, name] : builtIn)
        add(":/ai/styles/" + file + ".jpg", name);
    for (const QString& f : QSettings().value("ai/styles").toStringList())
        add(f, QFileInfo(f).completeBaseName());
    if (m_looks->currentRow() < 0 && m_looks->count())
        m_looks->setCurrentRow(0);
    if (m_looks->currentItem())
        m_looks->scrollToItem(m_looks->currentItem());
    if (m_canvas && isVisible())
        later();
}

void NeuralDialog::chosen()
{
    const Entry e = m_entries.value(m_list->currentRow());
    m_s.kind = e.kind;
    m_pages->setCurrentIndex(m_list->currentRow());
    m_pages->setEnabled(installed(e));
    m_hint->setText(installed(e) ? e.hint
                                 : e.hint + "<br><br>This filter needs the <b>Neural Filters</b> pack. Add it in Edit &gt; Preferences &gt; Local Models.");
    m_ok->setEnabled(installed(e));
    loadFace();
    later();
}

void NeuralDialog::loadFace()
{
    m_loading = true;
    const QJsonObject o = m_s.faces.count(m_face) ? m_s.faces.at(m_face) : QJsonObject();
    for (const auto& [key, s] : std::as_const(m_moves))
        s->setValue(o.value(key).toInt());
    m_loading = false;
    m_which->setText(m_faces.size() > 1 ? QString("Face %1 of %2 (click another one in the picture)").arg(m_face + 1).arg(m_faces.size()) : QString());
    m_canvas->update();
}

void NeuralDialog::showFaces(QPainter& p)
{
    if (m_s.kind != Neural::FaceChange || m_faces.size() < 2)
        return;
    p.setRenderHint(QPainter::Antialiasing);
    for (int i = 0; i < m_faces.size(); ++i) {
        const QRectF b(m_canvas->toWidget(m_faces[i].box.topLeft()), m_canvas->toWidget(m_faces[i].box.bottomRight()));
        p.setPen(QPen(QColor(0, 0, 0, 120), 3));
        p.drawRoundedRect(b, 6, 6);
        p.setPen(QPen(i == m_face ? QColor(80, 170, 255) : QColor(255, 255, 255, 160), 1.5));
        p.drawRoundedRect(b, 6, 6);
    }
}

Neural NeuralDialog::settings() const
{
    Neural s = m_s;
    s.blur = m_blur->value();
    s.smooth = m_smooth->value();
    s.strength = s.kind == Neural::Style ? m_styleStrength->value() : m_colorStrength->value();
    s.saturation = m_saturation->value();
    s.warmth = m_warmth->value();
    if (s.kind == Neural::Style && m_looks->currentItem()) {
        QImageReader r(m_looks->currentItem()->data(Qt::UserRole).toString());
        r.setAutoTransform(true);
        s.look = r.read();
        const int side = std::min(s.look.width(), s.look.height());
        if (side > 512)
            s.look = s.look.scaled(512, 512, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
    }
    s.strokes = m_strokes->value();
    s.keepColors = m_keepColors->isChecked();
    s.clearFaces = m_clear->value();
    s.noise = m_noise->isEnabled() ? m_noise->value() : 0;
    s.jpeg = m_jpeg->value();
    s.alsoColor = m_alsoColor->isChecked();
    return s;
}

QList<AiMake::Face> NeuralDialog::faces() const
{
    QList<AiMake::Face> out = m_faces;
    for (AiMake::Face& f : out) {
        f.box = QRectF(f.box.topLeft() / m_k, f.box.size() / m_k);
        for (QPointF& p : f.points)
            p /= m_k;
    }
    return out;
}

void NeuralDialog::later()
{
    if (m_loading)
        return;
    m_again = true;
    m_status->setText("Working…");
    m_timer->start();
}

// One preview at a time; what changed meanwhile is previewed right after.
void NeuralDialog::preview()
{
    if (m_running || m_closing)
        return;
    m_running = true;
    while (m_again && !m_closing) {
        m_again = false;
        QString why;
        const Entry e = m_entries.value(m_list->currentRow());
        const bool wantsFaces = e.kind == Neural::Skin || e.kind == Neural::FaceChange || e.kind == Neural::Restore;
        if (!installed(e)) {
            m_shown = m_picture;
        } else {
            m_bar->setValue(0);
            m_bar->show();
            if (wantsFaces && !m_facesKnown) {
                m_faces = AiMake::findFaces(m_picture, m_ai->runner(), &why);
                m_facesKnown = !m_faces.isEmpty() || why.startsWith("No face");
                if (e.kind == Neural::FaceChange && !m_closing)
                    loadFace();
            }
            const Neural s = settings();
            QImage now;
            if (wantsFaces && m_faces.isEmpty() && e.kind != Neural::Restore) {
                now = QImage();
                why = m_facesKnown ? QString("No face was found in this picture.") : why;
            } else {
                why.clear();
                if (s.kind == Neural::Restore && m_faces.isEmpty() && s.clearFaces > 0)
                    why = "No face was found; the other settings still work.";
                now = s.idle() ? m_picture : AiMake::neural(m_picture, s, m_faces, m_ai->runner(), &why);
            }
            if (m_closing)
                break;
            m_shown = now.isNull() ? m_picture : now;
        }
        if (!m_again) {
            m_canvas->setPicture(m_before->isChecked() ? m_picture : m_shown);
            m_status->setText(why == "Cancelled." ? QString() : why);
        }
    }
    m_bar->hide();
    m_running = false;
}

void NeuralDialog::done(int r)
{
    m_closing = true;
    m_timer->stop();
    m_ai->cancel();
    if (r == QDialog::Accepted) {
        QSettings st;
        st.setValue("ai/neural", m_list->currentRow());
        if (m_looks->currentItem())
            st.setValue("ai/style", m_looks->currentItem()->data(Qt::UserRole).toString());
    }
    QDialog::done(r);
}

bool NeuralDialog::waitForTest(int ms)
{
    QElapsedTimer t;
    t.start();
    while ((m_timer->isActive() || m_running || m_again) && t.elapsed() < ms)
        QCoreApplication::processEvents(QEventLoop::AllEvents | QEventLoop::WaitForMoreEvents, 50);
    return !m_running && !m_again;
}

void NeuralDialog::chooseForTest(int filter, const Neural& s)
{
    m_list->setCurrentRow(filter);
    m_blur->setValue(s.blur);
    m_smooth->setValue(s.smooth);
    m_colorStrength->setValue(s.strength);
    m_styleStrength->setValue(s.strength);
    m_saturation->setValue(s.saturation);
    m_strokes->setValue(s.strokes);
    m_clear->setValue(s.clearFaces);
    m_jpeg->setValue(s.jpeg);
    m_s.faces = s.faces;
    loadFace();
    later();
}
