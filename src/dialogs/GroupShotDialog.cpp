#include "dialogs/GroupShotDialog.h"

#include "dialogs/MaskCanvas.h"

#include <QApplication>
#include <QCheckBox>
#include <QContextMenuEvent>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHelpEvent>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QProgressDialog>
#include <QPushButton>
#include <QScrollBar>
#include <QSettings>
#include <QSlider>
#include <QSplitter>
#include <QToolTip>
#include <QVBoxLayout>
#include <QtConcurrent>

#include <algorithm>
#include <cmath>

namespace {
constexpr int kFace = 104, kWords = 18, kGap = 8, kLeft = 30, kHead = 92;
const QColor kBlue("#4a9eff");
}

// ------------------------------------------------------------------ the faces

FaceTable::FaceTable(QWidget* parent) : QAbstractScrollArea(parent)
{
    setFrameShape(QFrame::NoFrame);
    setFocusPolicy(Qt::StrongFocus);
    verticalScrollBar()->setSingleStep(30);
    horizontalScrollBar()->setSingleStep(30);
}

int FaceTable::widthFor(int photos) { return kLeft + photos * (kFace + kGap) + kGap + 32; }

void FaceTable::setPhotos(const std::vector<QPixmap>& photos, const QStringList& names, int mainPhoto)
{
    m_photos = photos;
    m_names = names;
    m_main = mainPhoto;
    ranges();
}

void FaceTable::setRows(std::vector<std::vector<Cell>> rows, const std::vector<int>& chosen)
{
    m_rows = std::move(rows);
    m_chosen = chosen;
    if (m_current >= int(m_rows.size()))
        m_current = int(m_rows.size()) - 1;
    ranges();
}

void FaceTable::ranges()
{
    const int w = widthFor(int(m_photos.size())) - 32, h = kHead + int(m_rows.size()) * (kFace + kWords + kGap) + kGap;
    horizontalScrollBar()->setRange(0, std::max(0, w - viewport()->width()));
    horizontalScrollBar()->setPageStep(viewport()->width());
    verticalScrollBar()->setRange(0, std::max(0, h - viewport()->height()));
    verticalScrollBar()->setPageStep(viewport()->height() - kHead);
    viewport()->update();
}

QRect FaceTable::headRect(int photo) const
{
    return QRect(kLeft + photo * (kFace + kGap) - horizontalScrollBar()->value(), kGap, kFace, kHead - 2 * kGap);
}

QRect FaceTable::cellRect(int person, int photo) const
{
    return QRect(kLeft + photo * (kFace + kGap) - horizontalScrollBar()->value(), kHead + person * (kFace + kWords + kGap) - verticalScrollBar()->value(), kFace, kFace + kWords);
}

void FaceTable::setCurrent(int person)
{
    if (person == m_current || person >= int(m_rows.size()))
        return;
    m_current = person;
    if (person >= 0 && isVisible()) {
        const QRect r = cellRect(person, 0);
        QScrollBar* b = verticalScrollBar();
        if (r.top() < kHead)
            b->setValue(b->value() + r.top() - kHead);
        else if (r.bottom() > viewport()->height())
            b->setValue(b->value() + r.bottom() - viewport()->height() + kGap);
    }
    viewport()->update();
    emit currentChanged(person);
}

void FaceTable::paintEvent(QPaintEvent*)
{
    QPainter p(viewport());
    p.fillRect(viewport()->rect(), QColor(38, 38, 38));
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    // The main photo's column stands out a little.
    if (m_main < int(m_photos.size()))
        p.fillRect(QRect(headRect(m_main).x() - kGap / 2, 0, kFace + kGap, viewport()->height()), QColor(50, 50, 50));
    p.save();
    p.setClipRect(0, kHead, viewport()->width(), viewport()->height());
    for (int i = 0; i < int(m_rows.size()); ++i) {
        const QRect first = cellRect(i, 0);
        if (first.bottom() < kHead || first.top() > viewport()->height())
            continue;
        if (i == m_current)
            p.fillRect(QRect(0, first.top() - kGap / 2, viewport()->width(), kFace + kWords + kGap), QColor(74, 158, 255, 34));
        p.setPen(i == m_current ? QColor(Qt::white) : QColor(170, 170, 170));
        p.drawText(QRect(2 - horizontalScrollBar()->value(), first.top(), kLeft - 4, kFace), Qt::AlignCenter, QString::number(i + 1));
        for (int k = 0; k < int(m_rows[size_t(i)].size()); ++k) {
            const Cell& c = m_rows[size_t(i)][size_t(k)];
            const QRect r = cellRect(i, k), face(r.topLeft(), QSize(kFace, kFace));
            if (c.picture.isNull()) {
                p.setPen(QPen(QColor(85, 85, 85), 1, Qt::DashLine));
                p.setBrush(Qt::NoBrush);
                p.drawRoundedRect(QRectF(face).adjusted(1, 1, -1, -1), 4, 4);
                p.setPen(QColor(120, 120, 120));
                p.drawText(face, Qt::AlignCenter | Qt::TextWordWrap, "Not in\nthis photo");
                continue;
            }
            p.drawPixmap(face, c.picture);
            const bool on = i < int(m_chosen.size()) && m_chosen[size_t(i)] == k;
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(on ? kBlue : QColor(90, 90, 90), on ? 4 : 1));
            p.drawRoundedRect(QRectF(face).adjusted(1, 1, -1, -1), 3, 3);
            auto badge = [&](const QRectF& at, const QColor& color, const QString& text) {
                p.setPen(Qt::NoPen);
                p.setBrush(color);
                p.drawRoundedRect(at, at.width() == at.height() ? at.width() / 2 : 4, at.width() == at.height() ? at.width() / 2 : 4);
                p.setPen(Qt::white);
                p.drawText(at, Qt::AlignCenter, text);
            };
            if (on)
                badge(QRectF(face.left() + 6, face.top() + 6, 21, 21), kBlue, "✓");
            if (c.best)
                badge(QRectF(face.right() - 40, face.top() + 7, 34, 18), QColor(52, 134, 70), "Best");
            if (c.warn)
                badge(QRectF(face.right() - 26, face.bottom() - 26, 20, 20), QColor(208, 140, 30), "!");
            p.setPen(c.bad ? QColor(232, 150, 138) : QColor(165, 165, 165));
            p.drawText(QRect(r.x(), face.bottom() + 1, kFace, kWords), Qt::AlignCenter, fontMetrics().elidedText(c.words, Qt::ElideRight, kFace));
        }
    }
    p.restore();
    for (int k = 0; k < int(m_photos.size()); ++k) {
        const QRect r = headRect(k);
        const QPixmap& pm = m_photos[size_t(k)];
        const QRect pic(r.x(), r.y(), r.width(), r.height() - 18);
        const QSizeF z = QSizeF(pm.size()).scaled(pic.size(), Qt::KeepAspectRatio);
        const QRectF at(QPointF(pic.center()) - QPointF(z.width() / 2, z.height() / 2), z);
        p.drawPixmap(at, pm, QRectF(pm.rect()));
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(k == m_main ? QColor(Qt::white) : QColor(90, 90, 90), k == m_main ? 2 : 1));
        p.drawRect(at);
        p.setPen(k == m_main ? QColor(Qt::white) : QColor(165, 165, 165));
        p.drawText(QRect(r.x(), pic.bottom() + 2, r.width(), 17), Qt::AlignCenter, k == m_main ? QString("Main photo") : QString("Photo %1").arg(k + 1));
    }
}

bool FaceTable::at(const QPoint& p, int* person, int* photo) const
{
    for (int k = 0; k < int(m_photos.size()); ++k) {
        if (headRect(k).contains(p)) {
            *person = -1;
            *photo = k;
            return true;
        }
        if (p.y() < kHead)
            continue;
        for (int i = 0; i < int(m_rows.size()); ++i)
            if (cellRect(i, k).contains(p)) {
                *person = i;
                *photo = k;
                return true;
            }
    }
    return false;
}

void FaceTable::mousePressEvent(QMouseEvent* e)
{
    int person, photo;
    if (e->button() != Qt::LeftButton || !at(e->pos(), &person, &photo))
        return;
    if (person < 0) {
        emit mainPicked(photo);
        return;
    }
    setCurrent(person);
    if (!m_rows[size_t(person)][size_t(photo)].picture.isNull())
        emit picked(person, photo);
}

void FaceTable::contextMenuEvent(QContextMenuEvent* e)
{
    int person, photo;
    if (!at(e->pos(), &person, &photo) || person >= 0)
        return;
    QMenu m(this);
    m.addAction("Use as the Main Photo", this, [this, photo] { emit mainPicked(photo); })->setEnabled(photo != m_main);
    m.addAction("Leave Out This Photo", this, [this, photo] { emit leaveOut(photo); })->setEnabled(m_photos.size() > 2);
    m.exec(e->globalPos());
}

void FaceTable::keyPressEvent(QKeyEvent* e)
{
    const int n = int(m_rows.size());
    if (!n)
        return QAbstractScrollArea::keyPressEvent(e);
    const int now = std::clamp(m_current, 0, n - 1);
    if (e->key() == Qt::Key_Up)
        setCurrent(std::max(0, m_current - 1));
    else if (e->key() == Qt::Key_Down)
        setCurrent(std::min(n - 1, m_current + 1));
    else if (e->key() == Qt::Key_Left || e->key() == Qt::Key_Right) {
        setCurrent(now);
        const int d = e->key() == Qt::Key_Left ? -1 : 1;
        for (int k = m_chosen[size_t(now)] + d; k >= 0 && k < int(m_photos.size()); k += d)
            if (!m_rows[size_t(now)][size_t(k)].picture.isNull()) {
                emit picked(now, k);
                break;
            }
    } else
        QAbstractScrollArea::keyPressEvent(e);
}

bool FaceTable::viewportEvent(QEvent* e)
{
    if (e->type() == QEvent::ToolTip) {
        const auto* h = static_cast<QHelpEvent*>(e);
        int person, photo;
        QString t;
        if (at(h->pos(), &person, &photo))
            t = person >= 0 ? m_rows[size_t(person)][size_t(photo)].tip
                            : m_names.value(photo) + (photo == m_main ? "\nThe other faces are laid onto this photo." : "\nClick to make this the main photo. Right-click for more.");
        QToolTip::showText(h->globalPos(), t, this);
        return true;
    }
    return QAbstractScrollArea::viewportEvent(e);
}

// ------------------------------------------------------------------ the window

GroupShotDialog::GroupShotDialog(const Loader& load, const Finder& find, QWidget* parent) : QDialog(parent), m_load(load), m_find(find)
{
    setWindowTitle("Best Faces for Group Photo");
    setWindowFlag(Qt::WindowMaximizeButtonHint, true);
    resize(1320, 820);
    auto* all = new QVBoxLayout(this);
    auto* split = new QSplitter(this);
    split->setChildrenCollapsible(false);
    m_canvas = new MaskCanvas(split);
    m_canvas->setView(MaskCanvas::Picture);
    m_canvas->setMinimumWidth(420);
    split->addWidget(m_canvas);

    auto* side = new QWidget(split);
    auto* l = new QVBoxLayout(side);
    l->setContentsMargins(6, 0, 0, 0);
    auto* hint = new QLabel("Click the best face of each person. Click a photo at the top to make it the main photo.", side);
    hint->setWordWrap(true);
    l->addWidget(hint);
    m_table = new FaceTable(side);
    l->addWidget(m_table, 1);
    auto button = [&](const QString& text, const QString& tip, QLayout* in) {
        auto* b = new QPushButton(text, side);
        b->setToolTip(tip);
        b->setAutoDefault(false);
        in->addWidget(b);
        return b;
    };
    auto* row = new QHBoxLayout;
    m_bestButton = button("Pick the Best Ones", "Open eyes, a smile, looking at the camera and sharp. Faces that wouldn't fit well are left out.", row);
    m_back = button("Main Photo Only", "Everybody gets the face of the main photo again", row);
    l->addLayout(row);
    auto* row2 = new QHBoxLayout;
    m_mark = button("Mark a Face", "For a face that wasn't found: draw around it in the picture. It is looked for in the other photos.", row2);
    m_mark->setCheckable(true);
    auto* add = button("Add Photos…", "More shots of the same people", row2);
    l->addLayout(row2);
    m_who = new QLabel(side);
    l->addWidget(m_who);
    auto* r = new QHBoxLayout;
    r->addWidget(new QLabel("Area around the face:", side));
    m_around = new QSlider(Qt::Horizontal, side);
    m_around->setRange(60, 160);
    m_around->setValue(100);
    m_around->setToolTip("How much of the other photo comes along at most. The edge runs where both photos look the same.");
    r->addWidget(m_around, 1);
    l->addLayout(r);
    m_colors = new QCheckBox("Match brightness and colors", side);
    m_colors->setChecked(true);
    l->addWidget(m_colors);
    split->addWidget(side);
    split->setStretchFactor(0, 1);
    split->setStretchFactor(1, 0);
    all->addWidget(split, 1);

    auto* bottom = new QHBoxLayout;
    m_state = new QLabel(this);
    bottom->addWidget(m_state, 1);
    m_compare = new QPushButton("Hold to Compare", this);
    m_compare->setToolTip("Shows the main photo as it was");
    m_compare->setAutoDefault(false);
    bottom->addWidget(m_compare);
    m_ok = new QPushButton("Create Photo", this);
    m_ok->setToolTip("Opens the result as a new document. Every face is a layer with a mask.");
    m_ok->setDefault(true);
    bottom->addWidget(m_ok);
    auto* cancel = new QPushButton("Cancel", this);
    cancel->setAutoDefault(false);
    bottom->addWidget(cancel);
    all->addLayout(bottom);

    connect(m_table, &FaceTable::picked, this, &GroupShotDialog::pick);
    connect(m_table, &FaceTable::mainPicked, this, &GroupShotDialog::setMain);
    connect(m_table, &FaceTable::leaveOut, this, &GroupShotDialog::leaveOut);
    connect(m_table, &FaceTable::currentChanged, this, [this] { updateState(); });
    connect(m_bestButton, &QPushButton::clicked, this, &GroupShotDialog::pickBest);
    connect(m_back, &QPushButton::clicked, this, [this] {
        std::fill(m_chosen.begin(), m_chosen.end(), m_main);
        fillTable();
        showResult();
    });
    connect(add, &QPushButton::clicked, this, [this] {
        QSettings st;
        const QStringList files = QFileDialog::getOpenFileNames(this, "Add Photos of the Same People", st.value("lastDir").toString());
        if (!files.isEmpty())
            addPhotos(files);
    });
    connect(m_mark, &QPushButton::toggled, this, [this](bool on) {
        m_marking = on;
        updateState();
    });
    connect(m_around, &QSlider::valueChanged, this, [this](int v) {
        const int who = m_table->current();
        if (m_filling || who < 0 || who >= int(m_area.size()))
            return;
        m_area[size_t(who)] = v / 5 * 5;
        startWork();
    });
    connect(m_colors, &QCheckBox::toggled, this, [this] { startWork(); });
    connect(m_compare, &QPushButton::pressed, this, [this] {
        if (!m_photos.empty())
            m_canvas->setPicture(m_photos[size_t(m_main)].image);
    });
    connect(m_compare, &QPushButton::released, this, [this] { showResult(); });
    connect(m_ok, &QPushButton::clicked, this, &QDialog::accept);
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(&m_watch, &QFutureWatcher<GroupShot::Swap>::finished, this, [this] {
        m_done[m_working] = m_watch.result();
        fillTable();
        showResult();
        startWork();
    });
    m_canvas->setPainter([this](QPainter& p) { paintCanvas(p); });
    connect(m_canvas, &MaskCanvas::pressed, this, [this](QPointF at, Qt::KeyboardModifiers) {
        if (m_marking) {
            m_from = m_to = at;
            m_drawing = true;
            return;
        }
        int best = -1;
        double least = 1e18;
        for (int i = 0; i < people(); ++i)
            if (const GroupShot::Face* f = faceOf(i, m_main)) {
                const double d = std::hypot(at.x() - f->box.center().x(), at.y() - f->box.center().y()) / f->size();
                if (d < 0.9 && d < least) {
                    least = d;
                    best = i;
                }
            }
        if (best >= 0)
            m_table->setCurrent(best);
    });
    connect(m_canvas, &MaskCanvas::dragged, this, [this](QPointF at) {
        m_to = at;
        if (m_drawing)
            m_canvas->update();
    });
    connect(m_canvas, &MaskCanvas::released, this, [this](QPointF at) {
        if (!m_drawing)
            return;
        m_drawing = false;
        const QRectF r = QRectF(m_from, at).normalized();
        m_canvas->update();
        if (r.width() * m_canvas->zoom() > 12 && r.height() * m_canvas->zoom() > 12)
            markFace(r);
    });
    updateState();
}

GroupShotDialog::~GroupShotDialog()
{
    m_watch.disconnect(this);
    m_watch.waitForFinished();
}

bool GroupShotDialog::addPhotos(const QStringList& files)
{
    QStringList list, problems;
    for (const QString& f : files)
        if (std::none_of(m_photos.begin(), m_photos.end(), [&](const Photo& p) { return p.path == f; }))
            list << f;
    if (int(m_photos.size() + list.size()) > kMostPhotos) {
        problems << QString("At most %1 photos fit in here, so the last ones were left out.").arg(kMostPhotos);
        list = list.mid(0, kMostPhotos - int(m_photos.size()));
    }
    QProgressDialog progress("Opening the photos…", "Cancel", 0, int(list.size()) * 2, isVisible() ? static_cast<QWidget*>(this) : parentWidget());
    progress.setWindowTitle(windowTitle());
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(300);
    double pixels = 0;
    for (const Photo& p : m_photos)
        pixels += double(p.image.width()) * p.image.height();
    std::vector<Photo> photos;
    std::vector<GroupShot::Shot> shots;
    for (const QString& f : list) {
        progress.setLabelText(QString("Opening %1…").arg(QFileInfo(f).fileName()));
        progress.setValue(progress.value() + 1);
        if (progress.wasCanceled())
            return m_photos.size() > 1;
        QString why;
        Photo p = m_load(f, &why);
        if (p.image.isNull()) {
            problems << QString("%1 could not be opened. %2").arg(QFileInfo(f).fileName(), why);
            continue;
        }
        pixels += double(p.image.width()) * p.image.height();
        if (pixels > 600e6) {
            problems << QString("%1 and those after it were left out: together the photos are too large.").arg(p.name);
            break;
        }
        std::vector<GroupShot::Face> faces;
        if (m_find) {
            progress.setLabelText(QString("Looking for faces in %1…").arg(QFileInfo(f).fileName()));
            QApplication::processEvents();
            why.clear();
            faces = m_find(p, &why);
        }
        progress.setValue(progress.value() + 1);
        if (progress.wasCanceled())
            return m_photos.size() > 1;
        shots.push_back(GroupShot::makeShot(f, p.image, std::move(faces)));
        photos.push_back(std::move(p));
    }
    progress.reset();
    if (!problems.isEmpty())
        QMessageBox::information(isVisible() ? static_cast<QWidget*>(this) : parentWidget(), windowTitle(), problems.join("\n\n"));
    if (m_photos.size() + photos.size() < 2)
        return false;
    if (photos.empty())
        return true;
    const bool first = m_photos.empty();
    // Faces marked by hand are looked for in the new photos too.
    m_watch.waitForFinished();
    QApplication::setOverrideCursor(Qt::WaitCursor);
    for (size_t i = 0; i < photos.size(); ++i) {
        m_photos.push_back(std::move(photos[i]));
        m_shots.push_back(std::move(shots[i]));
        if (!first)
            for (const GroupShot::Face& f : std::vector<GroupShot::Face>(m_shots[size_t(m_main)].faces))
                if (f.byHand) {
                    GroupShot::Face there = GroupShot::follow(m_shots[size_t(m_main)], f, m_shots.back(), GroupShot::camera(m_shots[size_t(m_main)], m_shots.back()));
                    if (there.box.isValid()) {
                        GroupShot::addLook(m_shots.back(), there);
                        m_shots.back().faces.push_back(there);
                    }
                }
    }
    again();
    if (first) {
        // The photo that needs the fewest other faces.
        double best = -1;
        for (int i = 0; i < int(m_photos.size()); ++i) {
            double sum = 0;
            for (int p = 0; p < people(); ++p)
                if (const GroupShot::Face* f = faceOf(p, i))
                    sum += 40 + f->score;
            if (sum > best + 1) {
                best = sum;
                m_main = i;
            }
        }
    }
    newMain();
    if (first)
        if (auto* split = findChild<QSplitter*>())
            split->setSizes({width() - 30 - FaceTable::widthFor(std::clamp(int(m_photos.size()), 2, 4)), FaceTable::widthFor(std::clamp(int(m_photos.size()), 2, 4))});
    QApplication::restoreOverrideCursor();
    if (m_people.empty())
        m_mark->setChecked(true);
    else if (first)
        pickBest();
    return true;
}

// The people anew; what was chosen for them stays.
void GroupShotDialog::again()
{
    struct Was {
        int photo, face, chosen, area;
    };
    std::vector<Was> was;
    for (size_t i = 0; i < m_people.size(); ++i)
        for (int k = 0; k < int(m_people[i].face.size()); ++k)
            if (m_people[i].face[size_t(k)] >= 0)
                was.push_back({k, m_people[i].face[size_t(k)], m_chosen[i], m_area[i]});
    m_people = GroupShot::people(m_shots);
    m_chosen.assign(m_people.size(), m_main);
    m_area.assign(m_people.size(), 100);
    for (size_t i = 0; i < m_people.size(); ++i) {
        GroupShot::judge(m_shots, m_people[i]);
        for (const Was& w : was)
            if (m_people[i].face[size_t(w.photo)] == w.face) {
                m_chosen[i] = w.chosen;
                m_area[i] = w.area;
            }
    }
    m_done.clear();
}

void GroupShotDialog::newMain()
{
    m_camera.clear();
    for (const GroupShot::Shot& s : m_shots)
        m_camera.push_back(&s == &m_shots[size_t(m_main)] ? QTransform() : GroupShot::camera(s, m_shots[size_t(m_main)]));
    std::vector<QPixmap> pics;
    QStringList names;
    for (size_t i = 0; i < m_photos.size(); ++i) {
        pics.push_back(QPixmap::fromImage(m_shots[i].small.scaled(QSize(kFace, kHead) * devicePixelRatioF(), Qt::KeepAspectRatio, Qt::SmoothTransformation)));
        names << m_photos[i].name;
    }
    m_table->setPhotos(pics, names, m_main);
    for (size_t i = 0; i < m_chosen.size(); ++i)
        if (!possible(int(i), m_chosen[i]))
            m_chosen[i] = m_main;
    fillTable();
    showResult();
    startWork();
}

void GroupShotDialog::setMain(int photo)
{
    if (photo == m_main || photo < 0 || photo >= int(m_photos.size()))
        return;
    m_watch.waitForFinished();
    QApplication::setOverrideCursor(Qt::WaitCursor);
    // Who had no other face takes the one of the new main photo.
    std::replace(m_chosen.begin(), m_chosen.end(), m_main, photo);
    m_main = photo;
    newMain();
    QApplication::restoreOverrideCursor();
}

void GroupShotDialog::leaveOut(int photo)
{
    if (m_photos.size() < 3)
        return;
    m_watch.waitForFinished();
    m_photos.erase(m_photos.begin() + photo);
    m_shots.erase(m_shots.begin() + photo);
    for (size_t i = 0; i < m_people.size(); ++i) {
        m_people[i].face.erase(m_people[i].face.begin() + photo);
        m_chosen[i] = m_chosen[i] == photo ? -1 : m_chosen[i] - (m_chosen[i] > photo);
    }
    m_main = m_main == photo ? 0 : m_main - (m_main > photo);
    for (int& c : m_chosen)
        if (c < 0)
            c = m_main;
    again();
    newMain();
}

const GroupShot::Face* GroupShotDialog::faceOf(int person, int photo) const
{
    const int f = m_people[size_t(person)].face[size_t(photo)];
    return f < 0 ? nullptr : &m_shots[size_t(photo)].faces[size_t(f)];
}

bool GroupShotDialog::possible(int person, int photo) const { return photo == m_main || (faceOf(person, photo) && faceOf(person, m_main)); }

GroupShotDialog::Key GroupShotDialog::key(int person, int photo) const { return {person, photo, m_main, m_area[size_t(person)], m_colors->isChecked()}; }

GroupShotDialog::Job GroupShotDialog::job(int person, int photo) const
{
    Job j;
    j.key = key(person, photo);
    j.main = m_photos[size_t(m_main)].image;
    j.other = m_photos[size_t(photo)].image;
    j.face = *faceOf(person, m_main);
    j.there = *faceOf(person, photo);
    for (int i = 0; i < people(); ++i) {
        if (i == person)
            continue;
        if (const GroupShot::Face* f = faceOf(i, m_main))
            j.others.push_back(*f);
        if (const GroupShot::Face* f = faceOf(i, photo))
            j.othersThere.push_back(*f);
    }
    j.camera = m_camera[size_t(photo)];
    j.options.area = m_area[size_t(person)] / 100.0;
    j.options.colors = m_colors->isChecked();
    return j;
}

GroupShot::Swap GroupShotDialog::work(const Job& j)
{
    return GroupShot::swap(j.main, j.face, j.others, j.other, j.there, j.othersThere, j.camera, j.options);
}

void GroupShotDialog::startWork()
{
    if (m_watch.isRunning())
        return;
    // The person in front first.
    std::vector<int> order;
    if (m_table->current() >= 0)
        order.push_back(m_table->current());
    for (int i = 0; i < people(); ++i)
        order.push_back(i);
    for (const int i : order) {
        const int k = m_chosen[size_t(i)];
        if (k == m_main || !possible(i, k) || m_done.count(key(i, k)))
            continue;
        m_working = key(i, k);
        m_watch.setFuture(QtConcurrent::run(&GroupShotDialog::work, job(i, k)));
        break;
    }
    updateState();
    if (!m_watch.isRunning())
        showResult();
}

void GroupShotDialog::pick(int person, int photo)
{
    if (person < 0 || person >= people() || photo < 0 || photo >= int(m_photos.size()))
        return;
    if (!possible(person, photo)) {
        m_state->setText("This person isn't in the main photo, so there is no place for the face. Choose another main photo.");
        return;
    }
    m_chosen[size_t(person)] = photo;
    m_table->setCurrent(person);
    fillTable();
    startWork();
}

void GroupShotDialog::pickBest()
{
    if (m_people.empty())
        return;
    m_watch.waitForFinished();
    QProgressDialog progress("Trying the best faces…", "Cancel", 0, people(), isVisible() ? static_cast<QWidget*>(this) : parentWidget());
    progress.setWindowTitle(windowTitle());
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(500);
    for (int i = 0; i < people(); ++i) {
        progress.setValue(i);
        if (progress.wasCanceled())
            break;
        const GroupShot::Face* now = faceOf(i, m_main);
        if (!now)
            continue;
        std::vector<std::pair<double, int>> better;
        for (int k = 0; k < int(m_photos.size()); ++k)
            // A face from the same photo always fits: another one has to be clearly better.
            if (const GroupShot::Face* f = faceOf(i, k); f && f->measured && k != m_main && f->score > now->score + 9)
                better.push_back({-f->score, k});
        std::sort(better.begin(), better.end());
        m_chosen[size_t(i)] = m_main;
        for (size_t n = 0; n < better.size() && n < 4; ++n) {
            const int k = better[n].second;
            if (!m_done.count(key(i, k))) {
                QFutureWatcher<GroupShot::Swap> w;
                QEventLoop loop;
                connect(&w, &QFutureWatcher<GroupShot::Swap>::finished, &loop, &QEventLoop::quit);
                w.setFuture(QtConcurrent::run(&GroupShotDialog::work, job(i, k)));
                if (!w.isFinished())
                    loop.exec();
                m_done[key(i, k)] = w.result();
            }
            const GroupShot::Swap& s = m_done[key(i, k)];
            if (!s.image.isNull() && s.misfit < GroupShot::kPoor) {
                m_chosen[size_t(i)] = k;
                break;
            }
        }
    }
    progress.reset();
    fillTable();
    showResult();
    startWork();
}

void GroupShotDialog::markFace(const QRectF& box)
{
    m_watch.waitForFinished();
    QApplication::setOverrideCursor(Qt::WaitCursor);
    GroupShot::Shot& here = m_shots[size_t(m_main)];
    GroupShot::Face f = GroupShot::faceByHand(box);
    GroupShot::addLook(here, f);
    here.faces.push_back(f);
    GroupShot::Person who{std::vector<int>(m_shots.size(), -1)};
    who.face[size_t(m_main)] = int(here.faces.size()) - 1;
    for (size_t i = 0; i < m_shots.size(); ++i) {
        if (int(i) == m_main)
            continue;
        // (a face that was found there but belongs to nobody here is the better answer)
        const QTransform to = m_camera[i].inverted();
        const QPointF should = to.map(box.center());
        int own = -1, whose = -1;
        for (int p = 0; p < people(); ++p)
            if (const GroupShot::Face* o = faceOf(p, int(i)); o && !faceOf(p, m_main) && std::hypot(o->box.center().x() - should.x(), o->box.center().y() - should.y()) < o->size() * 0.8) {
                own = m_people[size_t(p)].face[i];
                whose = p;
            }
        if (own >= 0) {
            who.face[i] = own;
            m_people[size_t(whose)].face[i] = -1;
            continue;
        }
        GroupShot::Face there = GroupShot::follow(here, f, m_shots[i], to);
        if (there.box.isValid()) {
            GroupShot::addLook(m_shots[i], there);
            m_shots[i].faces.push_back(there);
            who.face[i] = int(m_shots[i].faces.size()) - 1;
        }
    }
    m_people.push_back(who);
    m_chosen.push_back(m_main);
    m_area.push_back(100);
    for (int p = people() - 2; p >= 0; --p) // whoever was only a leftover
        if (std::all_of(m_people[size_t(p)].face.begin(), m_people[size_t(p)].face.end(), [](int v) { return v < 0; })) {
            m_people.erase(m_people.begin() + p);
            m_chosen.erase(m_chosen.begin() + p);
            m_area.erase(m_area.begin() + p);
        }
    GroupShot::judge(m_shots, m_people.back());
    m_done.clear();
    QApplication::restoreOverrideCursor();
    m_mark->setChecked(false);
    fillTable();
    m_table->setCurrent(people() - 1);
    startWork();
}

void GroupShotDialog::fillTable()
{
    std::vector<std::vector<FaceTable::Cell>> rows;
    for (int i = 0; i < people(); ++i) {
        std::vector<FaceTable::Cell> row;
        double best = -1, least = 1e9;
        int top = -1; // (of equally good ones, the one that is chosen)
        for (int k = 0; k < int(m_photos.size()); ++k)
            if (const GroupShot::Face* f = faceOf(i, k); f && f->measured) {
                if (f->score > best + 0.5 || (f->score > best - 0.5 && k == m_chosen[size_t(i)]))
                    top = k;
                best = std::max(best, f->score);
                least = std::min(least, f->score);
            }
        for (int k = 0; k < int(m_photos.size()); ++k) {
            FaceTable::Cell c;
            const GroupShot::Face* f = faceOf(i, k);
            if (!f) {
                c.tip = k == m_main ? "This person isn't in the main photo, so there is no place for another face." : "This person wasn't found in this photo.";
                row.push_back(c);
                continue;
            }
            const GroupShot::Shot& s = m_shots[size_t(k)];
            const double side = f->size() * 1.45 * s.scale;
            const QPointF mid = f->box.center() * s.scale;
            QPixmap pm(QSize(kFace, kFace) * devicePixelRatioF());
            pm.fill(QColor(30, 30, 30));
            {
                QPainter p(&pm);
                p.setRenderHint(QPainter::SmoothPixmapTransform);
                p.drawImage(QRectF(pm.rect()), s.small, QRectF(mid.x() - side / 2, mid.y() - side / 2, side, side));
            }
            pm.setDevicePixelRatio(devicePixelRatioF());
            c.picture = pm;
            c.words = f->why.join(", ");
            c.bad = !f->why.isEmpty();
            c.best = k == top && best - least > 6;
            c.tip = m_photos[size_t(k)].name + (c.words.isEmpty() ? QString() : "\n" + c.words);
            if (const auto done = m_done.find(key(i, k)); k != m_main && done != m_done.end() && (done->second.image.isNull() || done->second.misfit > GroupShot::kPoor)) {
                c.warn = true;
                c.tip += "\n" + (done->second.image.isNull() ? done->second.error : QString("The edge may be visible here, because too much moved between the photos. Look closely, or take another face."));
            }
            row.push_back(c);
        }
        rows.push_back(std::move(row));
    }
    m_table->setRows(std::move(rows), m_chosen);
    if (m_table->current() < 0 && people() > 0)
        m_table->setCurrent(0);
    updateState();
}

void GroupShotDialog::showResult()
{
    if (m_photos.empty())
        return;
    QImage img = m_photos[size_t(m_main)].image;
    for (const Part& p : parts())
        GroupShot::put(img, p.swap);
    m_canvas->setPicture(img);
}

std::vector<GroupShotDialog::Part> GroupShotDialog::parts()
{
    std::vector<Part> list;
    for (int i = 0; i < people(); ++i) {
        const int k = m_chosen[size_t(i)];
        if (k == m_main || !possible(i, k))
            continue;
        const auto it = m_done.find(key(i, k));
        if (it != m_done.end() && !it->second.image.isNull())
            list.push_back({QString("Person %1 from %2").arg(i + 1).arg(m_photos[size_t(k)].name), it->second});
    }
    return list;
}

void GroupShotDialog::updateState()
{
    const int who = m_table->current();
    const bool any = who >= 0 && who < people();
    int swapped = 0;
    for (int i = 0; i < people(); ++i)
        swapped += m_chosen[size_t(i)] != m_main;
    m_filling = true;
    m_around->setEnabled(any && m_chosen[size_t(who)] != m_main);
    if (any)
        m_around->setValue(m_area[size_t(who)]);
    m_filling = false;
    m_who->setText(any ? QString("<b>Person %1</b>").arg(who + 1) : QString());
    m_ok->setEnabled(swapped > 0 && !m_watch.isRunning());
    m_bestButton->setEnabled(std::any_of(m_shots.begin(), m_shots.end(), [](const GroupShot::Shot& s) { return std::any_of(s.faces.begin(), s.faces.end(), [](const GroupShot::Face& f) { return f.measured; }); }));
    m_back->setEnabled(swapped > 0);
    m_mark->setEnabled(!m_photos.empty());
    m_canvas->setCursor(m_marking ? Qt::CrossCursor : Qt::ArrowCursor);
    QString t;
    if (m_marking)
        t = m_people.empty() && m_find ? "No faces were found. Draw around the first face, from the hair to the chin." : "Draw around a face in the picture, from the hair to the chin.";
    else if (m_watch.isRunning())
        t = "Putting the face in…";
    else if (swapped)
        t = swapped == 1 ? QString("One face comes from another photo.") : QString("%1 faces come from other photos.").arg(swapped);
    else
        t = "All faces are those of the main photo.";
    if (any && !m_marking && !m_watch.isRunning() && m_chosen[size_t(who)] != m_main)
        if (const auto it = m_done.find(key(who, m_chosen[size_t(who)])); it != m_done.end()) {
            if (it->second.image.isNull())
                t = it->second.error;
            else if (it->second.misfit > GroupShot::kPoor)
                t += QString(" Look closely at person %1: too much moved there, so the edge may be visible.").arg(who + 1);
        }
    m_state->setText(t);
    m_canvas->update();
}

void GroupShotDialog::paintCanvas(QPainter& p)
{
    if (m_compare->isDown())
        return;
    p.setRenderHint(QPainter::Antialiasing);
    p.setBrush(Qt::NoBrush);
    for (int i = 0; i < people(); ++i)
        if (const GroupShot::Face* f = faceOf(i, m_main)) {
            const QRectF b(m_canvas->toWidget(f->box.topLeft()), m_canvas->toWidget(f->box.bottomRight()));
            const bool on = i == m_table->current();
            const QRectF tag(b.center().x() - 11, b.top() - b.height() * 0.45 - 22, 22, 20);
            p.setPen(Qt::NoPen);
            p.setBrush(on ? kBlue : QColor(0, 0, 0, 130));
            p.drawRoundedRect(tag, 5, 5);
            p.setPen(Qt::white);
            p.drawText(tag, Qt::AlignCenter, QString::number(i + 1));
        }
    if (m_drawing) {
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(kBlue, 2));
        p.drawEllipse(QRectF(m_canvas->toWidget(m_from), m_canvas->toWidget(m_to)).normalized());
    }
}

void GroupShotDialog::waitForTest()
{
    QElapsedTimer t;
    t.start();
    do
        QApplication::processEvents(QEventLoop::AllEvents, 20);
    while (t.elapsed() < 60000 && m_watch.isRunning());
    QApplication::processEvents();
}
