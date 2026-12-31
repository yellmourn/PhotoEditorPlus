#include "dialogs/GameDialogs.h"

#include "dialogs/MaskCanvas.h"

#include <QFileDialog>
#include <QFileInfo>
#include <QImageReader>
#include <QLabel>
#include <QPainter>
#include <QPointer>
#include <QPushButton>

#include <algorithm>

namespace {
// Pictures with see-through places on a quiet checkerboard, larger if they are tiny.
QImage onBoard(const QImage& img, int* scale)
{
    const int k = std::clamp(900 / std::max(1, std::max(img.width(), img.height())), 1, 12);
    if (scale)
        *scale = k;
    QImage out(img.size() * k, QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < out.height(); ++y) {
        QRgb* o = reinterpret_cast<QRgb*>(out.scanLine(y));
        for (int x = 0; x < out.width(); ++x)
            o[x] = (x / 8 + y / 8) % 2 ? qRgb(70, 71, 74) : qRgb(58, 59, 62);
    }
    QPainter p(&out);
    p.drawImage(out.rect(), img);
    return out;
}
} // namespace

// ------------------------------------------------------------------ textures

TextureSetDialog::TextureSetDialog(const QImage& photo, QWidget* parent) : PreviewDialog("Texture Set", "textureSet", parent), m_photo(photo)
{
    double k = 1;
    m_small = smaller(photo, 640, &k);
    const QJsonObject d = TextureSet::defaults();
    auto def = [&](const char* key) { return d.value(QLatin1String(key)).toInt(); };
    choice("show", "Preview", {"On a ball", "On a cube", "On the floor", "All maps", "Color", "Height", "Normal", "Roughness", "Metal", "Ambient Occlusion", "Repeated, 3 x 3"});
    slider("light", "Light", -100, 100, -45, {}, "Where the light of the preview comes from");
    slider("repeat", "Repeat", 1, 8, 2, {}, "How often the texture repeats in the preview");
    heading("Texture");
    choice("size", "Size", {"As the picture", "512 x 512", "1024 x 1024", "2048 x 2048", "4096 x 4096"});
    check("tile", "Edges fit together", true, "The texture can be repeated without a visible seam");
    slider("blend", "Blend Edges", 2, 45, def("blend"), " %", "How wide the crossfade at the edges is");
    slider("even", "Even Light", 0, 100, def("even"), " %", "Takes away the light and shade the photo was taken in");
    heading("Height and Normal");
    slider("normal", "Strength", 0, 200, def("normal"), " %");
    slider("detail", "Fine Detail", 0, 100, def("detail"));
    slider("shape", "Large Shapes", 0, 100, def("shape"));
    slider("contrast", "Contrast", -100, 100, 0);
    slider("soften", "Soften", 0, 100, def("soften"));
    check("invert", "Dark parts stick out", false);
    heading("Surface");
    slider("rough", "Roughness", 0, 100, def("rough"), " %", "Low: polished. High: dull.");
    slider("roughVary", "Variation", 0, 100, def("roughVary"), " %");
    check("roughInvert", "Raised parts are rougher", false);
    slider("shade", "Shade in Cracks", 0, 100, def("shade"), " %", "The strength of the ambient occlusion map");
    slider("shadeSize", "Shade Size", 0, 100, def("shadeSize"));
    choice("metal", "Metal", {"Nothing is metal", "All of it is metal", "Only one color is metal"});
    color("metalColor", "Metal Color", QColor(d.value("metalColor").toString()));
    slider("metalReach", "Similar Colors", 0, 100, def("metalReach"));
    heading("Result");
    choice("goal", "Make", {"Files", "A picture with layers"});
    QStringList names, ids;
    for (const TextureSet::Program& p : TextureSet::programs()) {
        names << p.name;
        ids << p.id;
    }
    combo("program", "For", names, ids);
    m_note = note("");
    changed = [this](const QString& key) {
        if (key.isEmpty() || key == "program" || key == "goal") {
            for (const TextureSet::Program& p : TextureSet::programs())
                if (text("program") == p.id)
                    m_note->setText(p.note);
            if (okButton())
                okButton()->setText(wantsFiles() ? "Save Files…" : "Make Picture");
        }
    };
    connect(this, &PreviewDialog::aboutToRender, this, [this] {
        render = [photo = m_small, kept = m_kept](const QJsonObject& v) {
            QJsonObject s = v;
            const int show = s.value("show").toInt();
            const double light = s.value("light").toDouble() / 100, repeat = s.value("repeat").toDouble();
            for (const char* k : {"show", "light", "repeat", "goal", "program"})
                s.remove(QLatin1String(k));
            QMutexLocker lock(&kept->lock);
            // A square size: the same part of the picture, small.
            s["size"] = s.value("size").toInt() > 0 ? 512 : 0;
            if (kept->key != s || kept->maps.isNull()) {
                kept->maps = TextureSet::make(photo, s);
                kept->key = s;
            }
            const TextureSet::Maps& m = kept->maps;
            switch (show) {
            case 0: case 1: case 2: return TextureSet::lit(m, show, light, repeat, QSize(760, 620));
            case 3: return TextureSet::overview(m, QSize(1100, 800));
            case 4: return m.color;
            case 5: return m.height.convertToFormat(QImage::Format_Grayscale8).convertToFormat(QImage::Format_RGB32);
            case 6: return m.normal;
            case 7: return m.rough.convertToFormat(QImage::Format_RGB32);
            case 8: return m.metal.convertToFormat(QImage::Format_RGB32);
            case 9: return m.shade.convertToFormat(QImage::Format_RGB32);
            default: break;
            }
            QImage all(m.color.size(), QImage::Format_RGB32);
            QPainter p(&all);
            p.setRenderHint(QPainter::SmoothPixmapTransform);
            const QImage one = m.color.scaled(all.width() / 3, all.height() / 3, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
            p.fillRect(all.rect(), QBrush(one));
            p.end();
            return all.copy(0, 0, one.width() * 3, one.height() * 3);
        };
    });
    finish("Save Files…");
    changed({});
}

TextureSet::Maps TextureSetDialog::result() const
{
    static constexpr int kSizes[] = {0, 512, 1024, 2048, 4096};
    QJsonObject s = values();
    s["size"] = kSizes[std::clamp(int(num("size")), 0, 4)];
    if (wantsFiles())
        for (const TextureSet::Program& p : TextureSet::programs())
            if (text("program") == p.id)
                s["directx"] = p.directx;
    return TextureSet::make(m_photo, s);
}

// ------------------------------------------------------------------ making a sheet

bool SpritePackDialog::withAnimations(const std::vector<Source>& sources)
{
    return !sources.empty() && !sources[0].second.empty() && !sources[0].second[0].animation.isEmpty();
}

SpritePackDialog::SpritePackDialog(const std::vector<Source>& sources, QWidget* parent) :
    // (a sheet of animations has settings of its own: rows, and nothing between the frames, so that a game can count them off)
    PreviewDialog("Sprite Sheet", withAnimations(sources) ? "spriteSheetAnimations" : "spriteSheet", parent), m_sources(sources)
{
    const bool rows = withAnimations(sources);
    m_sources.push_back({"Picture files", {}});
    QStringList names;
    for (const Source& s : m_sources)
        names << s.first;
    choice("from", "Pictures From", names, 0);
    button("Add Files…", "Puts picture files on the sheet", [this] {
        const QStringList files = QFileDialog::getOpenFileNames(this, "Add Pictures", {}, "Pictures (*.png *.jpg *.jpeg *.gif *.webp *.bmp *.tif *.tiff *.tga);;All files (*)");
        if (!files.isEmpty())
            addFiles(files);
    });
    heading("Sheet");
    choice("order", "Arrange", QStringList{"As small as possible", "In rows and columns"} + (rows ? QStringList{"A row for each animation"} : QStringList()), rows ? 2 : 0, "Rows and columns keep the order and give each picture the same room, for animations");
    m_columns = section();
    slider("columns", "Columns", 0, 64, 0, {}, "In rows and columns; 0 = by itself");
    end();
    slider("gap", "Space Between", 0, 64, rows ? 0 : 2, " px");
    slider("edge", "Repeat Edges", 0, 8, 0, " px", "Repeats the outermost pixels around each picture, against thin lines between them in games");
    m_trim = section();
    check("trim", "Cut off empty edges", true, "The list says how much was cut, so that games can put the pictures back in place");
    end();
    check("power", "Size 256, 512, 1024…", false, "Some game engines want sizes like these");
    check("square", "Square", false);
    heading("Result");
    choice("goal", "Make", {"A PNG file", "A new picture"});
    combo("list", "With a List", {"JSON (most game engines)", "XML (Starling, Phaser)", "CSS (web pages)", "None"}, {"json", "xml", "css", "none"});
    m_note = note("");
    changed = [this](const QString&) {
        if (num("from") >= double(m_sources.size()))
            set("from", int(m_sources.size()) - 1);
        m_columns->setVisible(num("order") == 1);
        m_trim->setVisible(num("order") == 0); // (the others give every picture the same room)
        if (okButton())
            okButton()->setText(wantsFile() ? "Save…" : "Make Picture");
    };
    connect(this, &PreviewDialog::aboutToRender, this, [this] {
        render = [list = sprites(), note = QPointer<QLabel>(m_note)](const QJsonObject& s) {
            const SpriteSheet::Sheet sheet = SpriteSheet::pack(list, s);
            const QString say = list.empty() ? QString("Nothing here yet. Add picture files, or choose another source.")
                              : sheet.image.isNull() ? QString("This would be too large for one sheet.")
                              : QString("%1 pictures on %2 x %3 pixels").arg(sheet.places.size()).arg(sheet.image.width()).arg(sheet.image.height())
                                    + (s.value("order").toInt() > 0 ? QString("\nEach one: %1 x %2 pixels").arg(sheet.places[0].at.width()).arg(sheet.places[0].at.height()) : QString())
                                    + (sheet.places[0].animation.isEmpty() || s.value("list").toString() != "json" ? QString() : QString("\nThe list also names the animations and their speed."));
            if (note)
                QMetaObject::invokeMethod(note, [note, say] {
                    if (note)
                        note->setText(say);
                }, Qt::QueuedConnection);
            if (sheet.image.isNull()) {
                QImage none(400, 300, QImage::Format_RGB32);
                none.fill(QColor(58, 59, 62));
                return none;
            }
            int k = 1;
            QImage out = onBoard(sheet.image, &k);
            QPainter p(&out);
            p.setPen(QColor(0x3b, 0x9c, 0xff, 200));
            for (const SpriteSheet::Place& pl : sheet.places)
                p.drawRect(QRect(pl.at.topLeft() * k, pl.at.size() * k).adjusted(0, 0, -1, -1));
            return out;
        };
    });
    finish("Save…");
    if (m_sources.size() > 1 && num("from") == double(m_sources.size()) - 1)
        set("from", 0); // (the files of last time are gone)
    changed({});
}

void SpritePackDialog::addFiles(const QStringList& files)
{
    for (const QString& f : files) {
        QImageReader r(f);
        r.setAutoTransform(true);
        const QImage img = r.read();
        if (!img.isNull())
            m_sources.back().second.push_back({QFileInfo(f).completeBaseName(), img});
    }
    set("from", int(m_sources.size()) - 1);
    again();
}

const std::vector<SpriteSheet::Sprite>& SpritePackDialog::sprites() const { return m_sources[size_t(std::clamp(int(num("from")), 0, int(m_sources.size()) - 1))].second; }
SpriteSheet::Sheet SpritePackDialog::result() const { return SpriteSheet::pack(sprites(), values()); }

// ------------------------------------------------------------------ taking one apart

SpriteSplitDialog::SpriteSplitDialog(const QImage& sheet, QWidget* parent)
    : PreviewDialog("Split Sprite Sheet", "splitSheet", parent), m_sheet(sheet.convertToFormat(QImage::Format_ARGB32_Premultiplied)),
      m_clear(SpriteSheet::withoutBackground(sheet))
{
    choice("how", "Find Pictures", {"By themselves", "In a grid, by size", "In a grid, by number"});
    m_size = section();
    slider("w", "Width", 1, 1024, 32, " px");
    slider("h", "Height", 1, 1024, 32, " px");
    end();
    m_number = section();
    slider("cols", "Columns", 1, 64, 4);
    slider("rows", "Rows", 1, 64, 4);
    end();
    m_grid = section();
    slider("margin", "Edge of the Sheet", 0, 128, 0, " px");
    slider("space", "Space Between", 0, 128, 0, " px");
    check("skip", "Leave out empty places", true);
    end();
    m_auto = section();
    slider("join", "Join Parts Within", 0, 64, 2, " px", "Parts of one picture that don't touch, like a sword beside a hand");
    end();
    check("background", "Take away the background color", true, "When the sheet has one color behind the pictures instead of see-through places");
    m_note = note("");
    heading("Result");
    choice("goal", "Make", {"A layer for each", "An animation", "PNG files", "Sprite animations"}, 0,
           "Sprite animations: ready for the Sprite Animation panel, to play them, change them and put them on a sheet again");
    m_anim = section();
    slider("speed", "Speed", 1, 60, 12, " frames per second");
    end();
    m_rows = section();
    choice("rows", "Each Row Is", {"An animation of its own", "Part of one animation"});
    end();
    changed = [this](const QString&) {
        m_grid->setVisible(num("how") > 0);
        m_size->setVisible(num("how") == 1);
        m_number->setVisible(num("how") == 2);
        m_auto->setVisible(num("how") == 0);
        m_anim->setVisible(goal() == Frames || goal() == Sprites);
        m_rows->setVisible(goal() == Sprites);
        if (okButton())
            okButton()->setText(goal() == Files ? "Save Files…" : "Split");
        const size_t n = parts(picture(), values()).size();
        m_note->setText(n == 0 ? QString("No pictures found with these settings.") : n == 1 ? QString("1 picture") : QString("%1 pictures").arg(n));
        if (okButton())
            okButton()->setEnabled(n > 0);
    };
    connect(this, &PreviewDialog::aboutToRender, this, [this] {
        render = [sheet = picture()](const QJsonObject& s) {
            int k = 1;
            QImage out = onBoard(sheet, &k);
            QPainter p(&out);
            QFont f = p.font();
            f.setPixelSize(std::clamp(out.width() / 60, 10, 22));
            p.setFont(f);
            int n = 0;
            for (const QRect& r : parts(sheet, s)) {
                const QRect a(r.topLeft() * k, r.size() * k);
                p.setPen(QPen(QColor(0x3b, 0x9c, 0xff), std::max(1, out.width() / 900)));
                p.drawRect(a.adjusted(0, 0, -1, -1));
                const QString t = QString::number(++n);
                const QRect tag(a.topLeft(), QSize(QFontMetrics(f).horizontalAdvance(t) + 6, f.pixelSize() + 3));
                p.fillRect(tag, QColor(0x3b, 0x9c, 0xff, 210));
                p.setPen(Qt::white);
                p.drawText(tag, Qt::AlignCenter, t);
            }
            return out;
        };
    });
    finish("Split");
    changed({});
}

QImage SpriteSplitDialog::picture() const { return on("background") ? m_clear : m_sheet; }

std::vector<QRect> SpriteSplitDialog::parts(const QImage& sheet, const QJsonObject& s)
{
    const int how = s.value("how").toInt(), margin = s.value("margin").toInt(), space = s.value("space").toInt();
    if (how == 0)
        return SpriteSheet::pieces(sheet, s.value("join").toInt());
    QSize cell(s.value("w").toInt(), s.value("h").toInt());
    if (how == 2) {
        const int c = std::max(1, s.value("cols").toInt()), r = std::max(1, s.value("rows").toInt());
        cell = QSize((sheet.width() - 2 * margin - (c - 1) * space) / c, (sheet.height() - 2 * margin - (r - 1) * space) / r);
    }
    return SpriteSheet::grid(sheet, cell, margin, space, s.value("skip").toBool());
}

std::vector<QImage> SpriteSplitDialog::result() const
{
    std::vector<QImage> out;
    const QImage img = picture();
    for (const QRect& r : parts(img, values()))
        out.push_back(img.copy(r));
    return out;
}

std::vector<std::vector<QImage>> SpriteSplitDialog::animations() const
{
    if (num("rows") > 0)
        return {result()};
    std::vector<std::vector<QImage>> out;
    const QImage img = picture();
    for (const auto& row : SpriteSheet::rows(parts(img, values()))) {
        out.emplace_back();
        for (const QRect& r : row)
            out.back().push_back(img.copy(r));
    }
    return out;
}
