#include "dialogs/MockupDialog.h"

#include "dialogs/MaskCanvas.h"

#include <QMutex>
#include <QPainter>

#include <algorithm>

namespace {
constexpr QSize kSizes[] = {{2400, 1800}, {1600, 1200}, {2000, 2000}, {1920, 1080}, {1600, 2000}, {4000, 3000}};

QImage together(const Mockup::Result& r)
{
    QImage out = r.object;
    QPainter p(&out);
    p.drawImage(0, 0, r.design);
    return out;
}
} // namespace

MockupDialog::MockupDialog(const QImage& picture, const QImage& layer, QWidget* parent)
    : PreviewDialog("Mockup", "mockup", parent), m_picture(picture), m_layer(layer)
{
    QStringList names, ids;
    for (const Mockup::Kind& k : Mockup::kinds()) {
        names << k.name;
        ids << k.id;
    }
    combo("kind", "Show It On", names, ids);
    if (!m_layer.isNull())
        choice("what", "Design", {"The whole picture", "The active layer"});
    color("color", "Its Color", QColor(Mockup::kinds()[0].color));
    color("paper", "Background", QColor("#e9e7e3"));
    choice("pixels", "Picture Size", {"2400 x 1800", "1600 x 1200", "2000 x 2000 (square)", "1920 x 1080 (wide)", "1600 x 2000 (tall)", "4000 x 3000 (large)"});
    heading("Design");
    check("fill", "Fill the whole area", false, "Off: all of the design shows. On: it covers the area, and its edges may be cut off.");
    slider("size", "Size", 10, 200, 100, " %");
    slider("x", "Left - Right", -100, 100, 0);
    slider("y", "Up - Down", -100, 100, 0);
    heading("Photo");
    slider("turn", "Turn", -100, 100, 0);
    slider("light", "Light From", -100, 100, -40, {}, "Left or right");
    slider("soft", "Soft Light", 0, 100, 50);
    note("The mockup becomes a new picture with the design on a layer of its own. Tip: hide the Background layer first if the design should be see-through around its shapes.");
    m_kind = text("kind");
    changed = [this](const QString& key) {
        if (key == "kind" || (key.isEmpty() && text("kind") != m_kind)) {
            // Each thing starts in its usual color.
            m_kind = text("kind");
            for (const Mockup::Kind& k : Mockup::kinds())
                if (m_kind == k.id) {
                    set("color", k.color);
                    set("fill", m_kind == "phone" || m_kind == "laptop" || m_kind == "book" || m_kind == "box" || m_kind == "cards");
                }
        }
    };
    connect(this, &PreviewDialog::aboutToRender, this, [this] {
        // The shape is kept while only colors or the design change.
        struct Kept {
            QMutex lock;
            QString key;
            Mockup::FramePtr frame;
        };
        static const auto kept = std::make_shared<Kept>();
        const double k = std::min(1.0, 960.0 / std::max(pixels().width(), pixels().height()));
        render = [design = design(), size = (QSizeF(pixels()) * k).toSize()](const QJsonObject& s) {
            const double shape = double(design.width()) / design.height();
            const QString key = QString("%1|%2|%3|%4|%5|%6x%7").arg(s.value("kind").toString()).arg(s.value("turn").toInt()).arg(s.value("light").toInt())
                                    .arg(s.value("soft").toInt()).arg(shape).arg(size.width()).arg(size.height());
            QMutexLocker l(&kept->lock);
            if (kept->key != key) {
                kept->frame = Mockup::shape(s, shape, size, 1);
                kept->key = key;
            }
            return together(Mockup::color(*kept->frame, design, s));
        };
    });
    finish("Make Mockup");
}

const QImage& MockupDialog::design() const { return num("what") > 0 && !m_layer.isNull() ? m_layer : m_picture; }

QSize MockupDialog::pixels() const { return kSizes[std::clamp(int(num("pixels")), 0, int(std::size(kSizes)) - 1)]; }

QString MockupDialog::kindName() const
{
    for (const Mockup::Kind& k : Mockup::kinds())
        if (text("kind") == k.id)
            return k.name;
    return "Mockup";
}

Mockup::Result MockupDialog::result() const
{
    const QImage& d = design();
    return Mockup::color(*Mockup::shape(values(), double(d.width()) / d.height(), pixels(), 2), d, values());
}
