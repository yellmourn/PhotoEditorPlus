// Right-click menu of the Layers panel, laid out like the familiar editor's, plus the
// commands that live only there (Copy CSS / SVG, link layers, colour labels, shape attributes).
#include "MainWindow.h"
#include "Shortcuts.h"
#include "CanvasView.h"
#include "Document.h"
#include "Layer.h"
#include "LayerStyle.h"
#include "TextEngine.h"
#include "VectorPath.h"
#include "panels/LayersPanel.h"

#include <QApplication>
#include <QBuffer>
#include <QClipboard>
#include <QDockWidget>
#include <QMenu>
#include <QMenuBar>
#include <QStatusBar>
#include <functional>
#include <random>

namespace {

QString plain(QString t)
{
    t.remove('&');
    t.replace(QString::fromUtf8("…"), "...");
    return t.trimmed();
}

QAction* findIn(QMenu* menu, const QStringList& path, int depth)
{
    for (QAction* a : menu->actions()) {
        if (a->isSeparator() || plain(a->text()).compare(plain(path[depth]), Qt::CaseInsensitive) != 0)
            continue;
        if (depth + 1 == path.size())
            return a;
        if (a->menu())
            if (QAction* f = findIn(a->menu(), path, depth + 1))
                return f;
    }
    return nullptr;
}

QString cssColor(const QColor& c)
{
    return c.alpha() == 255 ? c.name() : QString("rgba(%1, %2, %3, %4)").arg(c.red()).arg(c.green()).arg(c.blue()).arg(c.alphaF(), 0, 'g', 3);
}

QString cssName(const QString& name)
{
    QString out;
    for (const QChar c : name.toLower())
        out += c.isLetterOrNumber() ? c : QChar('_');
    if (out.isEmpty() || out[0].isDigit())
        out.prepend('_');
    return out;
}

} // namespace

QAction* MainWindow::findMenuAction(const QString& path) const
{
    const QStringList parts = path.split('|');
    {
        // By the command's id first: workspace styles rename and move menus.
        QStringList clean;
        for (const QString& p : parts)
            clean << Shortcuts::cleanText(p);
        if (QAction* a = Shortcuts::findCommand(clean.join('/')))
            return a;
    }
    for (QAction* top : menuBar()->actions())
        if (top->menu() && plain(top->text()).compare(plain(parts[0]), Qt::CaseInsensitive) == 0)
            if (parts.size() > 1)
                if (QAction* a = findIn(top->menu(), parts, 1))
                    return a;
    return nullptr;
}

void MainWindow::showLayerContextMenu(const QPoint& globalPos, bool labelsOnly)
{
    CanvasView* v = currentView();
    if (!v)
        return;
    Document* d = v->document();
    Layer* l = d->activeLayer();
    QMenu menu(this);
    // Adds a copy of a menu bar command (same text, enabled state and shortcut hint).
    auto add = [&menu, this](const QString& path, const QString& label = QString(), bool enabled = true) {
        QAction* src = findMenuAction(path);
        QAction* a = menu.addAction(label.isEmpty() ? (src ? src->text() : path.section('|', -1)) : label);
        a->setEnabled(src && src->isEnabled() && enabled);
        if (src)
            connect(a, &QAction::triggered, src, &QAction::trigger);
        return a;
    };
    auto addLabels = [&] {
        static const char* names[8] = {"No Color", "Red", "Orange", "Yellow", "Green", "Blue", "Violet", "Gray"};
        for (int i = 0; i < 8; ++i)
            menu.addAction(names[i], this, [this, i] { setLayerColorLabel(i); })->setEnabled(l != nullptr);
    };
    if (labelsOnly || !l) {
        addLabels();
        menu.exec(globalPos);
        return;
    }
    const bool group = l->isGroup;
    const bool pixels = !group && !l->isSpecial();

    menu.addAction("Blending Options...", this, [this] { openLayerStyle(0); })->setEnabled(!l->isAdjustment());
    menu.addAction("Edit Adjustment...", this, [this] {
        showPanel(m_propertiesDock);
    })->setEnabled(l->isSpecial());
    menu.addSeparator();
    menu.addAction("Copy CSS", this, [this] { copyLayerCss(); });
    menu.addAction("Copy SVG", this, [this] { copyLayerSvg(); })->setEnabled(!l->isSpecial());
    add("Layer|Duplicate Layer", "Duplicate Layer...");
    add("Layer|Delete Layer");
    add("Layer|Group Layers", "Group from Layers...", !l->isBackground);
    if (l->isGroup)
        add("Layer|Ungroup Layers");
    add("Layer|Lock/Unlock Layers", l->locks ? "Unlock Layers" : "Lock Layers", !l->isBackground);
    menu.addSeparator();
    add("File|Export|Quick Export as PNG");
    add("File|Export|Export As...");
    menu.addSeparator();
    add("Layer|New|Artboard from Layers...");
    add("Layer|New|Frame from Layers...", QString(), pixels || group);
    add("Layer|Convert to Frame", QString(), pixels && !l->isBackground);
    menu.addSeparator();
    add("Layer|Smart Objects|Convert to Smart Object", QString(), !l->smart);
    menu.addSeparator();
    if (l->text) {
        add("Type|Rasterize Type Layer", "Rasterize Type");
    } else if (l->shape) {
        add("Layer|Rasterize|Shape", "Rasterize Layer");
    } else if (l->smart || l->fill) {
        add("Layer|Rasterize|Layer", "Rasterize Layer");
    } else {
        menu.addAction("Rasterize Layer")->setEnabled(false);
    }
    add("Layer|Rasterize|Layer Style", "Rasterize Layer Style", bool(l->style));
    menu.addSeparator();
    if (!l->mask.isNull() && !l->isSpecial())
        add("Layer|Layer Mask|Disable / Enable", l->mask.enabled ? "Disable Layer Mask" : "Enable Layer Mask");
    else
        menu.addAction("Enable Layer Mask")->setEnabled(false);
    if (l->vmask)
        add("Layer|Vector Mask|Disable / Enable", l->vmask->enabled ? "Disable Vector Mask" : "Enable Vector Mask");
    else
        menu.addAction("Enable Vector Mask")->setEnabled(false);
    add("Layer|Create/Release Clipping Mask", l->clipped ? "Release Clipping Mask" : "Create Clipping Mask", !l->isBackground);
    menu.addSeparator();
    const bool linked = l->linkId != 0;
    menu.addAction(linked && d->selectedLayers().size() <= 1 ? "Unlink Layers" : "Link Layers", this, [this] { linkLayers(); })
        ->setEnabled(linked || d->selectedLayers().size() > 1);
    menu.addAction("Select Linked Layers", this, [this] { selectLinkedLayers(); })->setEnabled(linked);
    menu.addSeparator();
    add("Layer|Layer Style|Copy Layer Style", QString(), bool(l->style));
    add("Layer|Layer Style|Paste Layer Style");
    add("Layer|Layer Style|Clear Layer Style", QString(), bool(l->style));
    menu.addSeparator();
    menu.addAction("Copy Shape Attributes", this, [this] { shapeAttributes(true); })->setEnabled(bool(l->shape));
    menu.addAction("Paste Shape Attributes", this, [this] { shapeAttributes(false); })->setEnabled(bool(l->shape) && m_copiedShape);
    menu.addSeparator();
    add("Layer|Merge Down", group ? "Merge Group" : "Merge Down");
    add("Layer|Merge Visible");
    add("Layer|Flatten Image");
    menu.addSeparator();
    addLabels();
    menu.exec(globalPos);
}

void MainWindow::setLayerColorLabel(int label)
{
    CanvasView* v = currentView();
    if (!v)
        return;
    Document* d = v->document();
    std::vector<Layer*> layers = d->selectedLayers();
    if (layers.empty() && d->activeLayer())
        layers.push_back(d->activeLayer());
    for (Layer* l : layers)
        l->colorLabel = label;
    d->commit("Layer Color");
}

void MainWindow::linkLayers()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    Document* d = v->document();
    std::vector<Layer*> layers = d->selectedLayers();
    Layer* active = d->activeLayer();
    if (!active)
        return;
    if (layers.size() <= 1) {
        // One linked layer selected: unlink it.
        active->linkId = 0;
        d->commit("Unlink Layers");
        return;
    }
    // A new link id; layers already linked to one of these join the new link too.
    static std::mt19937_64 rng{std::random_device{}()};
    quint64 id = 0;
    while (!id)
        id = rng();
    std::vector<quint64> old;
    for (Layer* l : layers)
        if (l->linkId)
            old.push_back(l->linkId);
    std::function<void(Layer*)> scan = [&](Layer* g) {
        for (const auto& c : g->children) {
            if (c->linkId && std::find(old.begin(), old.end(), c->linkId) != old.end())
                c->linkId = id;
            scan(c.get());
        }
    };
    scan(d->root());
    for (Layer* l : layers)
        l->linkId = id;
    d->commit("Link Layers");
}

void MainWindow::selectLinkedLayers()
{
    CanvasView* v = currentView();
    if (!v || !v->document()->activeLayer() || !v->document()->activeLayer()->linkId)
        return;
    Document* d = v->document();
    const quint64 id = d->activeLayer()->linkId;
    std::vector<Layer*> out;
    std::function<void(Layer*)> scan = [&](Layer* g) {
        for (const auto& c : g->children) {
            if (c->linkId == id)
                out.push_back(c.get());
            scan(c.get());
        }
    };
    scan(d->root());
    d->setSelectedLayers(out);
}

void MainWindow::copyLayerCss()
{
    CanvasView* v = currentView();
    if (!v || !v->document()->activeLayer())
        return;
    Document* d = v->document();
    std::vector<Layer*> layers = d->selectedLayers();
    if (layers.empty())
        layers.push_back(d->activeLayer());
    QString css;
    for (Layer* l : layers) {
        const QRect r = l->isGroup ? QRect() : l->contentBounds();
        css += QString(".%1 {\n").arg(cssName(l->name));
        if (!r.isEmpty()) {
            css += QString("  position: absolute;\n  left: %1px;\n  top: %2px;\n  width: %3px;\n  height: %4px;\n")
                       .arg(r.x()).arg(r.y()).arg(r.width()).arg(r.height());
        }
        if (l->opacity < 255)
            css += QString("  opacity: %1;\n").arg(l->opacity / 255.0, 0, 'g', 3);
        if (l->text && !l->text->runs.empty()) {
            const CharStyle& c = l->text->runs.front().style;
            css += QString("  font-family: \"%1\";\n  font-size: %2pt;\n  color: %3;\n").arg(c.family).arg(c.size).arg(cssColor(c.color));
        } else if (l->shape && l->shape->fillEnabled && l->shape->fill.type == FillData::Solid) {
            css += QString("  background-color: %1;\n").arg(cssColor(l->shape->fill.color));
            if (l->shape->kind == 1 && l->shape->radius > 0)
                css += QString("  border-radius: %1px;\n").arg(l->shape->radius);
            if (l->shape->kind == 2)
                css += "  border-radius: 50%;\n";
        } else if (l->fill && l->fill->type == FillData::Solid) {
            css += QString("  background-color: %1;\n").arg(cssColor(l->fill->color));
        }
        if (l->style && l->style->dropShadow.on) {
            const auto& s = l->style->dropShadow;
            const double a = s.angle * 3.14159265358979 / 180.0;
            QColor c = s.color;
            c.setAlphaF(s.opacity / 100.0);
            css += QString("  box-shadow: %1px %2px %3px %4;\n")
                       .arg(qRound(-std::cos(a) * s.distance)).arg(qRound(std::sin(a) * s.distance)).arg(s.size).arg(cssColor(c));
        }
        css += "}\n";
    }
    QApplication::clipboard()->setText(css);
    statusBar()->showMessage("CSS copied to the clipboard.", 3000);
}

void MainWindow::copyLayerSvg()
{
    CanvasView* v = currentView();
    if (!v || !v->document()->activeLayer())
        return;
    Document* d = v->document();
    Layer* l = d->activeLayer();
    const QSize sz = d->size();
    QString body;
    if (l->shape) {
        const ShapeData s = Shapes::current(*l);
        const QPainterPath path = s.path.toPainterPath();
        QString dstr;
        for (int i = 0; i < path.elementCount(); ++i) {
            const QPainterPath::Element e = path.elementAt(i);
            if (e.isMoveTo())
                dstr += QString("M%1 %2 ").arg(e.x, 0, 'f', 2).arg(e.y, 0, 'f', 2);
            else if (e.isLineTo())
                dstr += QString("L%1 %2 ").arg(e.x, 0, 'f', 2).arg(e.y, 0, 'f', 2);
            else if (e.isCurveTo() && i + 2 < path.elementCount()) {
                const auto c2 = path.elementAt(i + 1), p = path.elementAt(i + 2);
                dstr += QString("C%1 %2 %3 %4 %5 %6 ").arg(e.x, 0, 'f', 2).arg(e.y, 0, 'f', 2).arg(c2.x, 0, 'f', 2)
                            .arg(c2.y, 0, 'f', 2).arg(p.x, 0, 'f', 2).arg(p.y, 0, 'f', 2);
                i += 2;
            }
        }
        const QString fill = s.fillEnabled && s.fill.type == FillData::Solid ? s.fill.color.name() : QString("none");
        const QString stroke = s.stroke.enabled ? QString(" stroke=\"%1\" stroke-width=\"%2\"").arg(s.stroke.color.name()).arg(s.stroke.width) : QString();
        body = QString("  <path d=\"%1\" fill=\"%2\"%3/>\n").arg(dstr.trimmed(), fill, stroke);
    } else {
        // Pixels: an embedded PNG of the layer.
        const QRect r = l->contentBounds();
        if (r.isEmpty() || l->image.isNull())
            return;
        QByteArray png;
        QBuffer buf(&png);
        buf.open(QIODevice::WriteOnly);
        l->image.copy(r.translated(-l->offset)).save(&buf, "PNG");
        body = QString("  <image x=\"%1\" y=\"%2\" width=\"%3\" height=\"%4\" href=\"data:image/png;base64,%5\"/>\n")
                   .arg(r.x()).arg(r.y()).arg(r.width()).arg(r.height()).arg(QString::fromLatin1(png.toBase64()));
    }
    const QString svg = QString("<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"%1\" height=\"%2\" viewBox=\"0 0 %1 %2\">\n%3</svg>\n")
                            .arg(sz.width()).arg(sz.height()).arg(body);
    QApplication::clipboard()->setText(svg);
    statusBar()->showMessage("SVG copied to the clipboard.", 3000);
}

void MainWindow::shapeAttributes(bool copy)
{
    CanvasView* v = currentView();
    if (!v || !v->document()->activeLayer() || !v->document()->activeLayer()->shape)
        return;
    Document* d = v->document();
    Layer* l = d->activeLayer();
    if (copy) {
        m_copiedShape = std::make_shared<ShapeData>(*l->shape);
        return;
    }
    if (!m_copiedShape)
        return;
    ShapeData s = Shapes::current(*l);
    s.fillEnabled = m_copiedShape->fillEnabled;
    s.fill = m_copiedShape->fill;
    s.stroke = m_copiedShape->stroke;
    Shapes::render(l, s, d->size());
    d->commit("Paste Shape Attributes");
}
