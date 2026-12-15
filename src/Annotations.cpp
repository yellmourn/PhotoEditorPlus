#include "Annotations.h"

#include "CanvasView.h"
#include "Document.h"

#include <QJsonObject>
#include <QPainter>
#include <QPainterPath>

#include <cmath>

namespace Annotations {

namespace {
QJsonArray pt(const QPointF& p) { return QJsonArray{p.x(), p.y()}; }
QPointF toPt(const QJsonValue& v)
{
    const QJsonArray a = v.toArray();
    return {a.at(0).toDouble(), a.at(1).toDouble()};
}
} // namespace

Data load(const Document* doc)
{
    Data d;
    const QJsonObject o = doc->meta().value("annotations").toObject();
    for (const auto& v : o.value("samplers").toArray())
        d.samplers.push_back(toPt(v));
    for (const auto& v : o.value("notes").toArray()) {
        const QJsonObject n = v.toObject();
        d.notes.push_back({toPt(n.value("pos")), n.value("author").toString(), n.value("text").toString(),
                           QColor(n.value("color").toString("#ffd63c"))});
    }
    const QJsonArray groups = o.value("counts").toArray();
    if (!groups.isEmpty())
        d.counts.clear();
    for (const auto& v : groups) {
        const QJsonObject g = v.toObject();
        CountGroup c;
        c.name = g.value("name").toString();
        c.color = QColor(g.value("color").toString("#2a8cff"));
        c.visible = g.value("visible").toBool(true);
        c.markerSize = g.value("marker").toInt(3);
        c.labelSize = g.value("label").toInt(10);
        for (const auto& q : g.value("points").toArray())
            c.points.push_back(toPt(q));
        d.counts.push_back(c);
    }
    if (d.counts.empty())
        d.counts.push_back(CountGroup());
    d.currentCount = std::clamp(o.value("currentCount").toInt(), 0, int(d.counts.size()) - 1);
    d.currentNote = o.value("currentNote").toInt(-1);
    if (o.contains("ruler")) {
        const QJsonArray r = o.value("ruler").toArray();
        d.hasRuler = true;
        d.r0 = toPt(r.at(0));
        d.r1 = toPt(r.at(1));
        d.r2 = toPt(r.at(2));
        d.protractor = o.value("protractor").toBool();
    }
    d.log = doc->meta().value("measureLog").toArray();
    return d;
}

void save(Document* doc, const Data& d)
{
    QJsonObject o;
    QJsonArray s;
    for (const QPointF& p : d.samplers)
        s.append(pt(p));
    if (!s.isEmpty())
        o["samplers"] = s;
    QJsonArray notes;
    for (const Note& n : d.notes)
        notes.append(QJsonObject{{"pos", pt(n.pos)}, {"author", n.author}, {"text", n.text}, {"color", n.color.name()}});
    if (!notes.isEmpty())
        o["notes"] = notes;
    QJsonArray groups;
    bool anyCount = d.counts.size() > 1;
    for (const CountGroup& c : d.counts) {
        QJsonArray pts;
        for (const QPointF& p : c.points)
            pts.append(pt(p));
        anyCount = anyCount || !pts.isEmpty();
        groups.append(QJsonObject{{"name", c.name}, {"color", c.color.name()}, {"visible", c.visible},
                                  {"marker", c.markerSize}, {"label", c.labelSize}, {"points", pts}});
    }
    if (anyCount) {
        o["counts"] = groups;
        o["currentCount"] = d.currentCount;
    }
    if (d.currentNote >= 0)
        o["currentNote"] = d.currentNote;
    if (d.hasRuler) {
        o["ruler"] = QJsonArray{pt(d.r0), pt(d.r1), pt(d.r2)};
        o["protractor"] = d.protractor;
    }
    if (o.isEmpty())
        doc->meta().remove("annotations");
    else
        doc->meta()["annotations"] = o;
    if (d.log.isEmpty())
        doc->meta().remove("measureLog");
    else
        doc->meta()["measureLog"] = d.log;
    emit doc->annotationsChanged();
}

double rulerAngle(const Data& d)
{
    if (d.protractor) {
        const double a1 = std::atan2(-(d.r1.y() - d.r0.y()), d.r1.x() - d.r0.x());
        const double a2 = std::atan2(-(d.r2.y() - d.r0.y()), d.r2.x() - d.r0.x());
        double a = (a2 - a1) * 180 / 3.14159265358979;
        while (a > 180) a -= 360;
        while (a < -180) a += 360;
        return std::fabs(a);
    }
    return std::atan2(-(d.r1.y() - d.r0.y()), d.r1.x() - d.r0.x()) * 180 / 3.14159265358979;
}

double rulerLength(const Data& d, int which)
{
    const QPointF e = which == 2 ? d.r2 : d.r1;
    return std::hypot(e.x() - d.r0.x(), e.y() - d.r0.y());
}

void draw(QPainter& p, const CanvasView* view, const Data& d, bool showRuler)
{
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    // Colour samplers: a target with its number.
    QFont f = p.font();
    f.setPixelSize(10);
    f.setBold(true);
    p.setFont(f);
    for (size_t i = 0; i < d.samplers.size(); ++i) {
        const QPointF v = view->imageToView(d.samplers[i] + QPointF(0.5, 0.5));
        for (int pass = 0; pass < 2; ++pass) {
            p.setPen(QPen(pass ? Qt::white : Qt::black, pass ? 1 : 3));
            p.setBrush(Qt::NoBrush);
            p.drawEllipse(v, 5, 5);
            p.drawLine(v + QPointF(-9, 0), v + QPointF(-3, 0));
            p.drawLine(v + QPointF(3, 0), v + QPointF(9, 0));
            p.drawLine(v + QPointF(0, -9), v + QPointF(0, -3));
            p.drawLine(v + QPointF(0, 3), v + QPointF(0, 9));
        }
        QPainterPath t;
        t.addText(v + QPointF(8, 16), f, QString::number(i + 1));
        p.strokePath(t, QPen(Qt::black, 3));
        p.fillPath(t, Qt::white);
    }
    // Notes: small folded-paper icons.
    for (size_t i = 0; i < d.notes.size(); ++i) {
        const QPointF v = view->imageToView(d.notes[i].pos);
        const QRectF r(v.x(), v.y() - 18, 16, 18);
        QPainterPath page;
        page.moveTo(r.topLeft());
        page.lineTo(r.right() - 5, r.top());
        page.lineTo(r.right(), r.top() + 5);
        page.lineTo(r.bottomRight());
        page.lineTo(r.bottomLeft());
        page.closeSubpath();
        p.setPen(QPen(int(i) == d.currentNote ? QColor(0x2a, 0x8c, 0xff) : QColor(0, 0, 0, 160), int(i) == d.currentNote ? 2 : 1));
        p.setBrush(d.notes[i].color);
        p.drawPath(page);
        p.setPen(QColor(0, 0, 0, 120));
        for (int k = 0; k < 3; ++k)
            p.drawLine(QPointF(r.left() + 3, r.top() + 6 + k * 4), QPointF(r.right() - 3, r.top() + 6 + k * 4));
    }
    // Count marks: numbered dots per group.
    for (const CountGroup& g : d.counts) {
        if (!g.visible)
            continue;
        QFont lf = p.font();
        lf.setPixelSize(std::max(6, g.labelSize + 2));
        lf.setBold(true);
        for (size_t i = 0; i < g.points.size(); ++i) {
            const QPointF v = view->imageToView(g.points[i]);
            const double r = 1.5 + g.markerSize * 1.2;
            p.setPen(Qt::NoPen);
            p.setBrush(g.color);
            p.drawEllipse(v, r, r);
            QPainterPath t;
            t.addText(v + QPointF(r + 2, -r - 1), lf, QString::number(i + 1));
            p.strokePath(t, QPen(QColor(255, 255, 255, 200), 2.5));
            p.fillPath(t, g.color);
        }
    }
    // Ruler line (and protractor).
    if (showRuler && d.hasRuler) {
        const QPointF a = view->imageToView(d.r0), b = view->imageToView(d.r1);
        p.setRenderHint(QPainter::Antialiasing, false);
        for (int pass = 0; pass < 2; ++pass) {
            p.setPen(QPen(pass ? Qt::white : Qt::black, 1, pass ? Qt::DashLine : Qt::SolidLine));
            p.drawLine(a, b);
            if (d.protractor)
                p.drawLine(a, view->imageToView(d.r2));
        }
        p.setPen(QPen(Qt::black, 1));
        p.setBrush(Qt::white);
        for (const QPointF& e : {a, b})
            p.drawLine(e + QPointF(-4, 0), e + QPointF(4, 0)), p.drawLine(e + QPointF(0, -4), e + QPointF(0, 4));
    }
    p.restore();
}

} // namespace Annotations
