#include "tools/PhotoTextTool.h"

#include "CanvasView.h"
#include "Channels.h"
#include "Compositor.h"
#include "Document.h"
#include "ai/AiCatalog.h"
#include "ai/AiEdit.h"
#include "tools/TextTool.h"

#include <QApplication>
#include <QKeyEvent>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QProgressDialog>

#include <algorithm>
#include <cmath>

namespace {

std::function<AiResult(const QImage&)> s_reader;

constexpr int kLook = 2000; // the picture is read at most this large; a closer look is for smaller print

QPointF middle(const QPolygonF& q) { return (q[0] + q[1] + q[2] + q[3]) / 4; }

double away(const PhotoText::Line& l, const QPointF& p) // from the line's box, 0 = inside
{
    if (l.quad.containsPoint(p, Qt::OddEvenFill))
        return 0;
    double best = 1e12;
    for (int i = 0; i < 4; ++i) {
        const QPointF a = l.quad[i], b = l.quad[(i + 1) % 4], ab = b - a;
        const double t = std::clamp(QPointF::dotProduct(p - a, ab) / std::max(1e-9, QPointF::dotProduct(ab, ab)), 0.0, 1.0);
        const QPointF d = p - (a + ab * t);
        best = std::min(best, std::hypot(d.x(), d.y()));
    }
    return best;
}

} // namespace

PhotoTextTool::PhotoTextTool(CanvasView* view, ToolSettings* settings) : Tool(view, settings)
{
    m_wait.setSingleShot(true);
    m_wait.setInterval(150);
    QObject::connect(&m_wait, &QTimer::timeout, &m_wait, [this] { look(); });
}

PhotoTextTool::~PhotoTextTool() { *m_alive = false; }

bool PhotoTextTool::ready() { return s_reader || AiClient::hasTask(AiCatalog::kRead); }

void PhotoTextTool::setReader(std::function<AiResult(const QImage&)> reader) { s_reader = std::move(reader); }

bool PhotoTextTool::looked() const { return m_key && m_key == doc()->image().cacheKey(); }

QCursor PhotoTextTool::cursor() const { return m_later ? Qt::WaitCursor : m_hover >= 0 ? Qt::PointingHandCursor : Qt::CrossCursor; }

void PhotoTextTool::deactivate()
{
    m_wait.stop();
    m_dragging = m_later = false;
    m_hover = -1;
    updateView();
}

void PhotoTextTool::leave()
{
    if (m_hover < 0)
        return;
    m_hover = -1;
    updateView();
}

int PhotoTextTool::typeAbove() const
{
    const auto& all = doc()->root()->children;
    int i = int(all.size());
    while (i > 0 && all[size_t(i - 1)]->text)
        --i;
    return i;
}

QImage PhotoTextTool::picture() const
{
    Document* d = doc();
    const auto& all = d->root()->children;
    std::vector<Layer*> hidden;
    for (size_t i = size_t(typeAbove()); i < all.size(); ++i)
        if (all[i]->visible)
            hidden.push_back(all[i].get());
    if (hidden.empty())
        return d->composite8();
    for (Layer* l : hidden)
        l->visible = false;
    QImage img = Compositor::render(*d->root(), d->size());
    if (d->root()->colorSetup)
        Channels::applyModeLook(*d->root()->colorSetup, img, img.rect());
    for (Layer* l : hidden)
        l->visible = true;
    return img;
}

void PhotoTextTool::look()
{
    if (m_asking || looked() || !ready() || m_view->currentTool() != this)
        return;
    m_askedKey = doc()->image().cacheKey();
    m_asking = true;
    m_failed = false;
    const QImage all = picture();
    const double scale = std::min(1.0, double(kLook) / std::max(all.width(), all.height()));
    const QImage shrunk = scale < 1 ? all.scaled(std::max(1, qRound(all.width() * scale)), std::max(1, qRound(all.height() * scale)), Qt::IgnoreAspectRatio, Qt::SmoothTransformation) : all;
    status("Looking for words in the picture…");
    std::weak_ptr<bool> alive = m_alive;
    auto done = [this, alive, scale](const AiResult& r) {
        if (!alive.lock())
            return;
        m_asking = false;
        m_failed = !r.ok;
        m_key = m_askedKey;
        m_hover = -1;
        m_lines = r.ok ? PhotoText::linesFrom(r.info, {}, scale) : QVector<PhotoText::Line>();
        if (m_view->currentTool() == this) {
            const int n = int(m_lines.size());
            status(!r.ok ? r.error
                   : n   ? n == 1 ? QString("Found one line of text. Click it to edit its words.") : QString("Found %1 lines of text. Click one to edit its words.").arg(n)
                         : QString("No words found. Drag a box around small print to look closer."));
            if (m_later && looked()) {
                m_later = false;
                take(m_laterBox, m_laterAt);
            }
        }
        m_later = m_later && !looked();
        updateView();
    };
    if (s_reader)
        done(s_reader(shrunk));
    else
        AiClient::instance()->run(AiCatalog::kRead, shrunk, QImage(), {}, done);
}

void PhotoTextTool::press(const ToolEvent& e)
{
    if (e.button != Qt::LeftButton || m_later)
        return;
    m_dragging = true;
    m_start = m_end = e.pos;
    updateView();
}

void PhotoTextTool::move(const ToolEvent& e)
{
    if (m_dragging) {
        m_end = e.pos;
        updateView();
        return;
    }
    if (e.buttons != Qt::NoButton)
        return;
    if (!looked()) {
        if (!m_asking && !m_wait.isActive())
            m_wait.start();
        return;
    }
    int now = -1;
    for (int i = 0; i < m_lines.size(); ++i)
        if (away(m_lines[i], e.pos) == 0 && (now < 0 || m_lines[i].height() < m_lines[now].height()))
            now = i;
    if (now != m_hover) {
        m_hover = now;
        updateView();
    }
}

bool PhotoTextTool::key(QKeyEvent* e)
{
    if (e->key() != Qt::Key_Escape || (!m_dragging && !m_later))
        return false;
    m_dragging = m_later = false;
    updateView();
    return true;
}

void PhotoTextTool::release(const ToolEvent& e)
{
    if (!m_dragging)
        return;
    m_dragging = false;
    m_end = e.pos;
    updateView();
    QRectF box = QRectF(m_start, m_end).normalized();
    const double least = 5 / std::max(0.01, m_view->screenZoom());
    if (box.width() < least || box.height() < least)
        box = {};
    if (box.isEmpty()) {
        // Words that are text already: just edit them.
        if (Layer* l = m_view->textTool()->textLayerAt(m_end)) {
            doc()->setActiveLayer(l);
            emit m_view->toolCommand("phototext:type");
            return;
        }
        if (!QRectF(QPointF(), QSizeF(doc()->size())).contains(m_end))
            return;
    }
    if (!ready()) {
        emit m_view->toolCommand("phototext:pack");
        return;
    }
    if (looked() && !m_failed) {
        take(box, m_end);
        return;
    }
    // Still looking: as soon as it is done.
    m_key = 0;
    m_later = true;
    m_laterBox = box;
    m_laterAt = m_end;
    look();
    updateView();
}

QVector<PhotoText::Line> PhotoTextTool::hit(const QVector<PhotoText::Line>& lines, const QRectF& box, const QPointF& at) const
{
    QVector<PhotoText::Line> out;
    if (!box.isEmpty()) {
        for (const PhotoText::Line& l : lines)
            if (box.contains(middle(l.quad)))
                out << l;
        return out;
    }
    const PhotoText::Line* best = nullptr;
    double least = 0;
    for (const PhotoText::Line& l : lines) {
        const double d = away(l, at);
        if (d > l.height() * 0.4)
            continue;
        const double rank = d * 1000 + l.height(); // (the smaller of two that lie over each other)
        if (!best || rank < least) {
            best = &l;
            least = rank;
        }
    }
    if (best)
        out << *best;
    return out;
}

QVector<PhotoText::Line> PhotoTextTool::closer(const QRectF& box, const QPointF& at, QString* why)
{
    const QImage all = picture();
    QRect part;
    if (box.isEmpty()) {
        const int side = std::clamp(std::max(all.width(), all.height()) / 4, 300, 1400);
        part = QRect(int(at.x()) - side / 2, int(at.y()) - side / 2, side, side);
    } else {
        const int more = int(std::min(box.width(), box.height()) * 0.15) + 4;
        part = box.toAlignedRect().adjusted(-more, -more, more, more);
    }
    part &= all.rect();
    if (part.width() < 4 || part.height() < 4)
        return {};
    // Small print is easier to read enlarged.
    const double scale = std::clamp(1400.0 / std::max(part.width(), part.height()), 0.1, 4.0);
    const QImage img = all.copy(part).scaled(std::max(1, qRound(part.width() * scale)), std::max(1, qRound(part.height() * scale)), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    const AiResult r = s_reader ? s_reader(img) : AiClient::runWithProgress(m_view, "Looking closer…", AiCatalog::kRead, img);
    if (!r.ok) {
        *why = r.error;
        return {};
    }
    return hit(PhotoText::linesFrom(r.info, part.topLeft(), scale), box, at);
}

void PhotoTextTool::take(const QRectF& box, const QPointF& at)
{
    QVector<PhotoText::Line> chosen = hit(m_lines, box, at);
    QString why;
    if (chosen.isEmpty())
        chosen = closer(box, at, &why);
    if (chosen.isEmpty()) {
        if (why == "Cancelled.")
            return;
        if (!why.isEmpty())
            QMessageBox::information(m_view, "Edit Text in Photo", why);
        else
            status(box.isEmpty() ? "No words found there. Drag a box around them to look closer." : "No words found in the box.");
        return;
    }
    const bool one = chosen.size() == 1;
    if (rebuild(chosen, &why)) {
        if (one)
            emit m_view->toolCommand("phototext:type");
        else
            status(QString("%1 lines are text now, each on its own layer. Click one to change its words.").arg(chosen.size()));
    } else if (!why.isEmpty() && why != "Cancelled.") {
        QMessageBox::information(m_view, "Edit Text in Photo", why);
    }
}

bool PhotoTextTool::rebuild(QVector<PhotoText::Line> lines, QString* why)
{
    Document* d = doc();
    std::sort(lines.begin(), lines.end(), [](const auto& a, const auto& b) { return middle(a.quad).y() < middle(b.quad).y(); });
    PhotoText::Options options;
    options.matchFont = m_settings->photoTextFont;
    options.soften = m_settings->photoTextSoft;
    options.family = m_settings->typeStyle.family;
    options.style = m_settings->typeStyle.style;

    // Everything is worked out first, so Cancel leaves the document as it was. Each line sees the picture without
    // the ones before it.
    QImage pic = picture().convertToFormat(QImage::Format_ARGB32_Premultiplied);
    std::vector<TextData> texts;
    std::vector<AiEdit::Patch> patches;
    QRect all;
    QProgressDialog wait("Turning the words into text…", "Cancel", 0, int(lines.size()) * 100, m_view);
    wait.setWindowTitle("Edit Text in Photo");
    wait.setWindowModality(Qt::WindowModal);
    wait.setMinimumDuration(300);
    wait.setAutoReset(false);
    for (int i = 0; i < lines.size(); ++i) {
        PhotoText::Lifted l;
        QString problem;
        const bool ok = PhotoText::lift(pic, lines[i], d->dpi(), options, &l, &problem, [&](int v) {
            wait.setValue(i * 100 + v * 9 / 10);
            QApplication::processEvents(QEventLoop::ExcludeSocketNotifiers);
            return !wait.wasCanceled();
        });
        AiEdit::Patch patch{l.behind, l.area};
        if (ok && patch.image.isNull()) {
            QImage hole(pic.size(), QImage::Format_Grayscale8);
            hole.fill(0);
            {
                QPainter p(&hole);
                p.drawImage(l.area.topLeft(), l.hole);
            }
            patch = AiEdit::removalPatch(pic, hole, m_view, &problem);
        }
        if (!ok || patch.image.isNull()) {
            *why = problem;
            if (problem == "Cancelled." || lines.size() == 1)
                return false;
            continue; // the other lines may still work out
        }
        QPainter p(&pic);
        p.drawImage(patch.rect.topLeft(), patch.image);
        p.end();
        texts.push_back(l.text);
        patches.push_back(patch);
        all |= patch.rect;
    }
    wait.close();
    if (texts.empty())
        return false;
    why->clear();
    QImage behind(all.size(), QImage::Format_ARGB32_Premultiplied);
    behind.fill(Qt::transparent);
    {
        QPainter p(&behind);
        for (const AiEdit::Patch& q : patches)
            p.drawImage(q.rect.topLeft() - all.topLeft(), q.image);
    }

    // The filled-in background goes on top of the picture, but below type that is there already.
    const auto& layers = d->root()->children;
    const int top = typeAbove();
    Layer* below = top > 0 ? layers[size_t(top - 1)].get() : nullptr;
    const bool open = below && below->isGroup && below->expanded;
    if (open)
        below->expanded = false; // (a new layer would go into it)
    if (below)
        d->setActiveLayer(below);
    QString name = texts.front().layerName();
    if (texts.size() > 1)
        name += "…";
    d->insertLayer(Layer::createPixelLayer("Behind " + name, behind, all.topLeft()));
    if (open)
        below->expanded = true;
    if (!layers.empty() && layers.back()->text)
        d->setActiveLayer(layers.back().get());
    for (TextData& t : texts) {
        QImage px(1, 1, QImage::Format_ARGB32_Premultiplied);
        px.fill(Qt::transparent);
        auto l = Layer::createPixelLayer(t.layerName(), px, all.topLeft());
        l->text = std::make_shared<TextData>(t);
        Layer* put = d->insertLayer(l);
        TextTool::renderInto(d, put, t);
        put->text = std::make_shared<TextData>(t);
    }
    d->commit("Edit Text in Photo");
    return true;
}

void PhotoTextTool::paintOverlay(QPainter& p)
{
    if (!looked() && !m_asking && !m_wait.isActive() && ready())
        m_wait.start();
    p.setRenderHint(QPainter::Antialiasing);
    if (looked() && !m_dragging)
        for (int i = 0; i < m_lines.size(); ++i) {
            QPolygonF q;
            for (const QPointF& c : m_lines[i].quad)
                q << m_view->imageToView(c);
            p.setBrush(i == m_hover ? QColor(30, 140, 235, 60) : QColor(0, 0, 0, 0));
            p.setPen(QPen(QColor(0, 0, 0, 130), 3.4));
            p.drawPolygon(q);
            p.setPen(QPen(i == m_hover ? QColor(190, 230, 255) : QColor(90, 190, 255), i == m_hover ? 2.0 : 1.5));
            p.drawPolygon(q);
        }
    if (m_dragging) {
        const QRectF r(m_view->imageToView(m_start), m_view->imageToView(m_end));
        p.setRenderHint(QPainter::Antialiasing, false);
        p.setBrush(QColor(30, 140, 235, 40));
        p.setPen(QPen(QColor(30, 140, 235), 1, Qt::DashLine));
        p.drawRect(r.normalized());
    }
}
