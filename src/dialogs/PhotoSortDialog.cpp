#include "dialogs/PhotoSortDialog.h"

#include "PhotoLibrary.h"
#include "Portrait.h"
#include "ai/AiCatalog.h"
#include "ai/AiClient.h"
#include "ai/AiMake.h"

#include <QApplication>
#include <QCheckBox>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QKeyEvent>
#include <QLabel>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollBar>
#include <QSlider>
#include <QSpinBox>
#include <QThread>
#include <QThreadPool>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace {
constexpr int kCell = 168, kText = 38, kGap = 8, kRowGap = 14;
constexpr int kLook = 1600;
}

ShootView::ShootView(QWidget* parent) : QAbstractScrollArea(parent)
{
    setFrameShape(QFrame::NoFrame);
    setFocusPolicy(Qt::StrongFocus);
    verticalScrollBar()->setSingleStep(40);
}

void ShootView::setPicture(const QString& path, const QImage& img)
{
    m_pictures.insert(path, QPixmap::fromImage(img.scaled(QSize(kCell, kCell) * devicePixelRatioF(), Qt::KeepAspectRatio, Qt::SmoothTransformation)));
    viewport()->update();
}

void ShootView::layoutCells()
{
    m_cells.clear();
    m_rows.clear();
    int y = kGap;
    const int across = std::max(1, (viewport()->width() - 2 * kGap - 10) / (kCell + kGap));
    if (m_shots) {
        m_cells.resize(m_shots->size());
        // Groups of several get a row of their own; single photos share theirs.
        size_t i = 0;
        std::vector<bool> placed(m_shots->size(), false);
        int col = 0;
        auto newRow = [&] {
            if (col)
                y += kCell + kText + kRowGap;
            col = 0;
        };
        for (; i < m_shots->size(); ++i) {
            if (placed[i])
                continue;
            std::vector<size_t> in;
            for (size_t j = i; j < m_shots->size(); ++j)
                if ((*m_shots)[j].group == (*m_shots)[i].group)
                    in.push_back(j);
            if (in.size() > 1)
                newRow();
            const int top = y;
            for (size_t j : in) {
                if (col == across)
                    newRow();
                m_cells[j] = QRect(kGap + 5 + col * (kCell + kGap), y, kCell, kCell + kText);
                placed[j] = true;
                ++col;
            }
            if (in.size() > 1) {
                newRow();
                m_rows.push_back(QRect(kGap, top - 5, kGap + int(std::min<size_t>(in.size(), size_t(across))) * (kCell + kGap) - 4, y - top - kRowGap + 10));
            }
        }
        newRow();
    }
    verticalScrollBar()->setRange(0, std::max(0, y - viewport()->height()));
    verticalScrollBar()->setPageStep(viewport()->height());
    viewport()->update();
}

void ShootView::paintEvent(QPaintEvent*)
{
    QPainter p(viewport());
    p.fillRect(viewport()->rect(), QColor(38, 38, 38));
    if (!m_shots)
        return;
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    p.translate(0, -verticalScrollBar()->value());
    const QRect seen = viewport()->rect().translated(0, verticalScrollBar()->value());
    for (const QRect& r : m_rows)
        if (r.intersects(seen)) {
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(50, 50, 50));
            p.drawRoundedRect(r, 6, 6);
        }
    for (size_t i = 0; i < m_cells.size() && i < m_shots->size(); ++i) {
        const QRect& c = m_cells[i];
        if (!c.intersects(seen))
            continue;
        const PhotoSort::Shot& s = (*m_shots)[i];
        const QRectF pic(c.x(), c.y(), kCell, kCell);
        const QColor mark = s.verdict > 0 ? QColor(98, 184, 98) : s.verdict < 0 ? QColor(206, 82, 82) : QColor(150, 150, 150);
        const QPixmap pm = m_pictures.value(s.path);
        QRectF at = pic;
        p.setOpacity(s.verdict < 0 ? 0.4 : 1);
        if (!pm.isNull()) {
            const QSizeF z = QSizeF(pm.size()).scaled(pic.size(), Qt::KeepAspectRatio);
            at = QRectF(pic.center() - QPointF(z.width() / 2, z.height() / 2), z);
            p.drawPixmap(at, pm, QRectF(pm.rect()));
        } else {
            p.setPen(QColor(140, 140, 140));
            p.drawText(pic, Qt::AlignCenter, "…");
        }
        p.setOpacity(1);
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(int(i) == m_current ? QColor("#4a9eff") : mark, int(i) == m_current ? 3 : 2));
        p.drawRoundedRect(at.adjusted(1, 1, -1, -1), 2, 2);
        const QRectF badge(at.left() + 6, at.top() + 6, 22, 22);
        p.setPen(Qt::NoPen);
        p.setBrush(mark);
        p.drawEllipse(badge);
        p.setPen(Qt::white);
        p.drawText(badge, Qt::AlignCenter, s.verdict > 0 ? "✓" : s.verdict < 0 ? "✕" : "?");
        if (s.best) {
            const QRectF b(at.right() - 46, at.top() + 7, 40, 19);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(28, 100, 200));
            p.drawRoundedRect(b, 4, 4);
            p.setPen(Qt::white);
            p.drawText(b, Qt::AlignCenter, "Best");
        }
        p.setPen(QColor(215, 215, 215));
        p.drawText(QRect(c.x(), c.y() + kCell + 2, kCell, 17), Qt::AlignCenter, fontMetrics().elidedText(QFileInfo(s.path).fileName(), Qt::ElideMiddle, kCell));
        p.setPen(s.verdict < 0 ? QColor(226, 140, 130) : QColor(160, 160, 160));
        p.drawText(QRect(c.x(), c.y() + kCell + 19, kCell, 17), Qt::AlignCenter, fontMetrics().elidedText(s.why.isEmpty() ? QString("Sharpness %1").arg(int(s.sharp)) : s.why.join(", "), Qt::ElideRight, kCell));
    }
}

int ShootView::at(const QPoint& p) const
{
    const QPoint q = p + QPoint(0, verticalScrollBar()->value());
    for (size_t i = 0; i < m_cells.size(); ++i)
        if (m_cells[i].contains(q))
            return int(i);
    return -1;
}

void ShootView::select(int i)
{
    if (!m_shots || i < 0 || i >= int(m_cells.size()))
        return;
    m_current = i;
    const QRect c = m_cells[size_t(i)];
    QScrollBar* b = verticalScrollBar();
    if (c.top() < b->value())
        b->setValue(c.top() - kGap);
    else if (c.bottom() > b->value() + viewport()->height())
        b->setValue(c.bottom() - viewport()->height() + kGap);
    viewport()->update();
    emit currentChanged(i);
}

void ShootView::mousePressEvent(QMouseEvent* e)
{
    const int i = at(e->pos());
    if (i < 0)
        return;
    const QRect c = m_cells[size_t(i)];
    const QPoint in = e->pos() + QPoint(0, verticalScrollBar()->value()) - c.topLeft();
    // A click on the mark changes it, also a second click on the photo.
    if (i == m_current || (in.x() < 36 && in.y() < 60)) {
        int& v = (*m_shots)[size_t(i)].verdict;
        v = v > 0 ? -1 : 1;
        emit verdictChanged();
    }
    select(i);
}

void ShootView::keyPressEvent(QKeyEvent* e)
{
    if (!m_shots || m_shots->empty())
        return;
    const int n = int(m_shots->size());
    if (e->key() == Qt::Key_Right)
        select(std::min(n - 1, m_current + 1));
    else if (e->key() == Qt::Key_Left)
        select(std::max(0, m_current - 1));
    else if ((e->key() == Qt::Key_P || e->key() == Qt::Key_X || e->key() == Qt::Key_U) && m_current >= 0 && m_current < n) {
        (*m_shots)[size_t(m_current)].verdict = e->key() == Qt::Key_P ? 1 : e->key() == Qt::Key_X ? -1 : 0;
        emit verdictChanged();
        viewport()->update();
    } else
        QAbstractScrollArea::keyPressEvent(e);
}

// ------------------------------------------------------------------ the window

PhotoSortDialog::PhotoSortDialog(QWidget* parent) : QDialog(parent), m_round(std::make_shared<std::atomic<int>>(0))
{
    setWindowTitle("Sort a Photo Shoot");
    setWindowFlag(Qt::WindowMaximizeButtonHint, true);
    resize(1240, 780);
    m_pool = new QThreadPool(this);
    m_pool->setMaxThreadCount(std::clamp(QThread::idealThreadCount() - 1, 1, 6));
    m_faces = AiClient::hasTask(AiCatalog::kFaces);

    auto* all = new QHBoxLayout(this);
    auto* left = new QVBoxLayout;
    m_view = new ShootView(this);
    left->addWidget(m_view, 1);
    m_progress = new QProgressBar(this);
    m_progress->setTextVisible(false);
    m_progress->setFixedHeight(6);
    m_progress->hide();
    left->addWidget(m_progress);
    m_state = new QLabel(this);
    left->addWidget(m_state);
    all->addLayout(left, 1);

    auto* side = new QWidget(this);
    side->setFixedWidth(300);
    auto* l = new QVBoxLayout(side);
    l->setContentsMargins(6, 0, 0, 0);
    auto* row = new QHBoxLayout;
    auto button = [&](const QString& text, const QString& tip, QLayout* in) {
        auto* b = new QPushButton(text, side);
        b->setToolTip(tip);
        b->setAutoDefault(false);
        in->addWidget(b);
        return b;
    };
    connect(button("Folder…", "Sort all photos of a folder", row), &QPushButton::clicked, this, [this] {
        const QString dir = QFileDialog::getExistingDirectory(this, "Choose the Folder of the Shoot");
        if (dir.isEmpty())
            return;
        QStringList files;
        for (const QFileInfo& f : QDir(dir).entryInfoList(QDir::Files | QDir::Readable, QDir::Name))
            if (PhotoLibrary::isPhoto(f.filePath()))
                files << f.filePath();
        if (files.isEmpty())
            QMessageBox::information(this, "Sort a Photo Shoot", "There are no photos in this folder.");
        else
            setPhotos(files);
    });
    connect(button("Photos…", "Sort some photos", row), &QPushButton::clicked, this, [this] {
        const QStringList files = QFileDialog::getOpenFileNames(this, "Choose the Photos of the Shoot");
        if (!files.isEmpty())
            setPhotos(files);
    });
    l->addLayout(row);
    m_big = new QLabel(side);
    m_big->setFixedHeight(230);
    m_big->setAlignment(Qt::AlignCenter);
    m_big->setStyleSheet("background: #1f1f1f;");
    l->addWidget(m_big);
    m_text = new QLabel(side);
    m_text->setWordWrap(true);
    m_text->setMinimumHeight(56);
    m_text->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    l->addWidget(m_text);
    auto check = [&](const QString& text, const QString& tip) {
        auto* c = new QCheckBox(text, side);
        c->setChecked(true);
        c->setToolTip(tip);
        l->addWidget(c);
        connect(c, &QCheckBox::toggled, this, &PhotoSortDialog::judge);
        return c;
    };
    auto slider = [&](const QString& text, int def, const QString& tip) {
        auto* r = new QHBoxLayout;
        auto* n = new QLabel(text, side);
        n->setFixedWidth(120);
        auto* s = new QSlider(Qt::Horizontal, side);
        s->setRange(0, 100);
        s->setValue(def);
        s->setToolTip(tip);
        r->addWidget(n);
        r->addWidget(s, 1);
        l->addLayout(r);
        connect(s, &QSlider::valueChanged, this, &PhotoSortDialog::judge);
        return s;
    };
    m_blur = slider("Blurry photos", 35, "To the right, more photos count as blurry");
    m_eyes = check("Closed eyes", "Leaves out photos where somebody has their eyes closed");
    m_exposure = check("Much too dark or too bright", "Leaves out photos that have lost most of their detail");
    m_similar = check("Several photos of the same thing", "Keeps only the best of them");
    m_alike = slider("How similar", 50, "To the right, photos may differ more and still count as the same");
    auto* keepRow = new QHBoxLayout;
    keepRow->addWidget(new QLabel("Keep of each group:", side));
    m_keep = new QSpinBox(side);
    m_keep->setRange(1, 9);
    keepRow->addWidget(m_keep);
    keepRow->addStretch();
    l->addLayout(keepRow);
    connect(m_keep, &QSpinBox::valueChanged, this, &PhotoSortDialog::judge);
    if (!m_faces) {
        const QSignalBlocker quiet(m_eyes); // the buttons below don't exist yet
        m_eyes->setChecked(false);
        m_eyes->setEnabled(false);
        m_eyes->setToolTip("Needs the offline AI tools. Run setup again to add them.");
    }
    auto* hint = new QLabel("Click a photo to see it, click it again to change its mark. Keys: P keep, X leave out, arrows for the next one.", side);
    hint->setWordWrap(true);
    hint->setStyleSheet("color: #9a9a9a;");
    l->addWidget(hint);
    l->addStretch();
    m_mark = button("Save Marks", "Marks the photos as picked or rejected in the photo browser. No file is deleted.", l);
    m_openBest = button("Open the Ones to Keep", "Opens them in the editor", l);
    auto* close = button("Close", {}, l);
    connect(close, &QPushButton::clicked, this, &QDialog::reject);
    connect(m_mark, &QPushButton::clicked, this, &PhotoSortDialog::applyMarks);
    connect(m_openBest, &QPushButton::clicked, this, [this] {
        const int n = int(chosen(1).size());
        if (n > 12 && QMessageBox::question(this, "Sort a Photo Shoot", QString("Open %1 photos at once?").arg(n)) != QMessageBox::Yes)
            return;
        m_open = true;
        accept();
    });
    all->addWidget(side);
    connect(m_view, &ShootView::currentChanged, this, &PhotoSortDialog::showCurrent);
    connect(m_view, &ShootView::verdictChanged, this, [this] {
        if (const int i = m_view->current(); i >= 0 && i < int(m_shots.size()))
            m_byHand[m_shots[size_t(i)].path] = m_shots[size_t(i)].verdict;
        count();
    });
    count();
}

PhotoSortDialog::~PhotoSortDialog()
{
    ++*m_round;
    if (m_job >= 0)
        AiClient::instance()->cancel(m_job);
    m_pool->clear();
    m_pool->waitForDone();
}

void PhotoSortDialog::setPhotos(const QStringList& files)
{
    const int round = ++*m_round;
    m_pool->clear();
    m_shots.clear();
    m_byHand.clear();
    m_waiting.clear();
    m_total = int(files.size());
    m_progress->setRange(0, std::max(1, m_total));
    m_progress->setValue(0);
    m_progress->setVisible(m_total > 0);
    m_view->setShots(&m_shots);
    QPointer<PhotoSortDialog> self(this);
    for (const QString& f : files)
        m_pool->start([self, f, round, now = m_round] {
            if (*now != round)
                return;
            const QImage img = PhotoLibrary::thumbnail(f, kLook).convertToFormat(QImage::Format_RGB32);
            QDateTime taken = PhotoLibrary::facts(f).taken;
            if (!taken.isValid())
                taken = QFileInfo(f).lastModified();
            const PhotoSort::Shot s = PhotoSort::look(f, img, taken);
            QMetaObject::invokeMethod(qApp, [self, s, img, round] {
                if (self && *self->m_round == round)
                    self->got(round, s, img);
            }, Qt::QueuedConnection);
        });
    count();
}

void PhotoSortDialog::got(int round, PhotoSort::Shot s, const QImage& img)
{
    Q_UNUSED(round);
    m_view->setPicture(s.path, img);
    if (m_faces && s.readable) {
        m_waiting.push_back({std::move(s), img});
        if (m_job < 0)
            next();
        return;
    }
    m_shots.push_back(std::move(s));
    judge();
}

void PhotoSortDialog::next()
{
    if (m_waiting.empty()) {
        m_job = -1;
        return;
    }
    auto [shot, img] = std::move(m_waiting.front());
    m_waiting.erase(m_waiting.begin());
    const int round = *m_round;
    QPointer<PhotoSortDialog> self(this);
    m_job = AiClient::instance()->run(AiCatalog::kFaces, img.convertToFormat(QImage::Format_RGBA8888), {}, {{"mesh", true}},
        [self, round, shot = shot, img = img](const AiResult& r) mutable {
            if (!self)
                return;
            if (*self->m_round == round) {
                std::vector<PhotoSort::Face> faces;
                QString why;
                for (const AiMake::Face& f : AiMake::findFaces(img, [&](auto&&...) { return r; }, &why, true)) {
                    PhotoSort::Face o;
                    o.box = f.box;
                    if (!f.mesh.empty()) {
                        const Portrait::Marks m = Portrait::fromMesh(f.mesh, f.points);
                        o.open[0] = m.open[0];
                        o.open[1] = m.open[1];
                        o.measured = true;
                    }
                    faces.push_back(o);
                }
                PhotoSort::addFaces(shot, img, faces);
                self->m_shots.push_back(shot);
                self->judge();
            }
            // (not from inside the answer: a job that can't start answers at once)
            QMetaObject::invokeMethod(self, [self] { self->next(); }, Qt::QueuedConnection);
        });
}

void PhotoSortDialog::judge()
{
    PhotoSort::Rules r;
    r.blurry = m_blur->value();
    r.eyes = m_eyes->isChecked();
    r.exposure = m_exposure->isChecked();
    r.similar = m_similar->isChecked();
    r.alike = m_alike->value();
    r.keep = m_keep->value();
    m_alike->setEnabled(r.similar);
    m_keep->setEnabled(r.similar);
    PhotoSort::judge(m_shots, r);
    for (PhotoSort::Shot& s : m_shots)
        if (const auto it = m_byHand.constFind(s.path); it != m_byHand.constEnd())
            s.verdict = *it;
    m_view->layoutCells();
    count();
}

void PhotoSortDialog::count()
{
    const int keep = int(chosen(1).size()), out = int(chosen(-1).size()), done = int(m_shots.size());
    m_progress->setValue(done);
    if (done >= m_total)
        m_progress->hide();
    m_state->setText(m_total == 0 ? QString("Choose a folder or some photos on the right.")
                                  : (done < m_total ? QString("Looking at photo %1 of %2…  ").arg(done + 1).arg(m_total) : QString("%1 photos:  ").arg(done)) +
                                        QString("%1 to keep, %2 to leave out, %3 for you to decide").arg(keep).arg(out).arg(done - keep - out));
    m_mark->setEnabled(done > 0 && done >= m_total);
    m_openBest->setEnabled(keep > 0 && done >= m_total);
}

void PhotoSortDialog::showCurrent(int i)
{
    if (i < 0 || i >= int(m_shots.size()))
        return;
    const PhotoSort::Shot& s = m_shots[size_t(i)];
    const qreal d = devicePixelRatioF();
    const QImage img = PhotoLibrary::thumbnail(s.path, kLook);
    if (img.isNull()) {
        m_big->clear();
    } else {
        QPixmap pm = QPixmap::fromImage(img.scaled(m_big->size() * d, Qt::KeepAspectRatio, Qt::SmoothTransformation));
        pm.setDevicePixelRatio(d);
        m_big->setPixmap(pm);
    }
    QStringList t{"<b>" + QFileInfo(s.path).fileName().toHtmlEscaped() + "</b>", QString("Sharpness %1 of 100").arg(int(s.sharp))};
    if (s.faces)
        t << (s.faces == 1 ? QString("One face") : QString("%1 faces").arg(s.faces)) + (s.shut ? QString(", %1 with closed eyes").arg(s.shut) : QString());
    if (!s.why.isEmpty())
        t << s.why.join(", ");
    m_text->setText(t.join("<br>"));
}

QStringList PhotoSortDialog::chosen(int verdict) const
{
    QStringList l;
    for (const PhotoSort::Shot& s : m_shots)
        if (s.verdict == verdict)
            l << s.path;
    return l;
}

void PhotoSortDialog::applyMarks()
{
    auto& marks = PhotoLibrary::Marks::get();
    for (const PhotoSort::Shot& s : m_shots) {
        PhotoLibrary::Mark m = marks.of(s.path);
        m.flag = s.verdict;
        marks.set({s.path}, m);
    }
    m_state->setText(QString("%1 photos marked as picks and %2 as rejected in the photo browser. No file was changed or deleted.").arg(chosen(1).size()).arg(chosen(-1).size()));
}

void PhotoSortDialog::waitForTest()
{
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < 60000 && int(m_shots.size()) < m_total)
        QApplication::processEvents(QEventLoop::AllEvents, 20);
    QApplication::processEvents();
}
