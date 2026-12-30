#include "dialogs/LithophaneDialog.h"

#include "SafeFile.h"
#include "dialogs/Background.h"
#include "dialogs/MaskCanvas.h"

#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QLabel>
#include <QMessageBox>
#include <QMutex>
#include <QSettings>

#include <algorithm>

// The panel is kept while it is only turned, or the light is switched.
struct LithophaneDialog::Kept {
    QMutex lock;
    QJsonObject key;
    std::shared_ptr<const Lithophane::Preview> preview;
};

LithophaneDialog::LithophaneDialog(const QImage& photo, const QString& folder, const QString& name, QWidget* parent)
    : PreviewDialog("Photo to 3D Print (Lithophane)", "lithophane", parent), m_photo(photo), m_folder(folder), m_name(name), m_kept(std::make_shared<Kept>())
{
    m_small = smaller(photo, 1400, nullptr);
    note("A thin panel of white plastic that looks plain in daylight. With a light behind it, your photo appears.");
    choice("look", "Show", {"With a light behind it", "In daylight"});
    note("Drag the picture to turn the panel.");
    heading("Shape");
    combo("shape", "Shape", {"Flat panel", "Curved panel", "Lampshade (round)"}, {"flat", "curved", "lamp"});
    m_wide = section();
    slider("width", "Width", 40, 300, 120, " mm", "The whole panel with its frame. 25 mm are about 1 inch");
    m_curved = section();
    slider("curve", "Curve", 30, 180, 120, QString::fromUtf8("°"), "180 = half a circle");
    m_lamp = section();
    slider("across", "Diameter", 40, 250, 80, " mm", "25 mm are about 1 inch. The height follows from the shape of the photo");
    end();
    slider("frame", "Frame", 0, 15, 4, " mm", "A plain edge around the photo. 0 = none");
    m_flat = section();
    check("foot", "Add a base, so that it stands by itself", true);
    m_lay = section();
    check("lying", "Lay it flat on the print bed", false, "Off: it is printed standing up, which gives a much finer picture");
    end();
    heading("Photo");
    check("stretch", "Use the full range of the plastic", true, "The darkest place of the photo becomes the thickest, the lightest the thinnest. Off: a pale photo stays pale");
    slider("brightness", "Brightness", -100, 100, 0);
    slider("contrast", "Contrast", -100, 100, 0);
    slider("sharpen", "Sharpen", 0, 100, 30, {}, "Makes small things in the photo easier to see");
    slider("smooth", "Smooth", 0, 100, 0, {}, "Against grain and noise, which a printer turns into bumps");
    heading("Plastic");
    decimal("thin", "Thinnest", 0.4, 2, 0.8, 1, " mm", "Where the photo is white. Thinner lets more light through, but breaks more easily");
    decimal("thick", "Thickest", 1.6, 6, 3, 1, " mm", "Where the photo is black. Thicker gives darker shadows, but needs a stronger light");
    choice("detail", "Detail", {"Fine (large file)", "Normal", "Small file"}, 1);
    m_info = note({});
    m_info->setTextInteractionFlags(Qt::TextSelectableByMouse);
    note("Print it standing up, with white plastic, 100 % infill and thin layers (0.12 to 0.2 mm). Use an LED light: a candle or a hot bulb melts the plastic.");

    auto fit = [this] {
        const QString shape = text("shape");
        m_flat->setVisible(shape == "flat");
        m_lay->setVisible(shape == "flat" && !on("foot"));
        m_curved->setVisible(shape == "curved");
        m_wide->setVisible(shape != "lamp");
        m_lamp->setVisible(shape == "lamp");
    };
    fit();
    changed = [fit](const QString&) { fit(); };
    connect(canvas(), &MaskCanvas::pressed, this, [this](QPointF at) { m_last = canvas()->toWidget(at); });
    connect(canvas(), &MaskCanvas::dragged, this, [this](QPointF at) {
        const QPointF now = canvas()->toWidget(at);
        m_yaw -= (now.x() - m_last.x()) * 0.4;
        m_pitch = std::clamp(m_pitch + (now.y() - m_last.y()) * 0.4, -85., 85.);
        m_last = now;
        again(0);
    });
    connect(this, &PreviewDialog::aboutToRender, this, [this] {
        render = [photo = m_small, yaw = m_yaw, pitch = m_pitch, kept = m_kept](const QJsonObject& v) {
            QJsonObject key = v;
            key.remove("look");
            QMutexLocker l(&kept->lock);
            if (!kept->preview || kept->key != key) {
                kept->preview = std::make_shared<Lithophane::Preview>(photo, Lithophane::Settings::from(v));
                kept->key = key;
            }
            const auto preview = kept->preview;
            l.unlock();
            return preview->draw(yaw, pitch, v.value("look").toInt() == 0, QSize(1300, 1000));
        };
    });
    rendered = [this](const QImage& img) {
        if (!img.isNull())
            showPicture(img);
        describe();
    };
    finish(QString::fromUtf8("Save for Printing…"));
}

void LithophaneDialog::describe()
{
    QMutexLocker l(&m_kept->lock);
    if (!m_kept->preview)
        return;
    const Lithophane::Mesh& m = m_kept->preview->mesh();
    auto mm = [](double v) { return QString::number(qRound(v)); };
    auto inch = [](double v) { return QString::number(v / 25.4, 'f', 1); };
    QString t = QString::fromUtf8("<b>%1 × %2 × %3 mm</b> (%4 × %5 × %6 in), about %7 g of plastic.")
                    .arg(mm(m.size[0]), mm(m.size[1]), mm(m.size[2]), inch(m.size[0]), inch(m.size[1]), inch(m.size[2]))
                    .arg(std::max(1, qRound(m.grams())));
    if (std::max({m.size[0], m.size[1], m.size[2]}) > 220)
        t += " Many printers only reach about 220 mm (8.7 in), so check yours, or make it smaller.";
    m_info->setText(t);
}

bool LithophaneDialog::save(const QString& path, QString* error)
{
    struct Out {
        QByteArray data;
        QString error;
        bool full = false;
    };
    const auto out = std::make_shared<Out>();
    const QString ending = QFileInfo(path).suffix().toLower();
    const bool done = Background::run(this, QString::fromUtf8("Making the panel…"),
                                      [out, photo = m_photo, s = Lithophane::Settings::from(values()), ending](const std::shared_ptr<Background::Progress>& p) {
                                          try {
                                              const Lithophane::Mesh mesh = Lithophane::build(photo, s);
                                              if (!p->stop)
                                                  out->data = Lithophane::file(mesh, s, ending);
                                          } catch (const std::bad_alloc&) {
                                              out->data.clear();
                                              out->full = true;
                                          }
                                      });
    if (!done)
        return false;
    if (out->data.isEmpty()) {
        *error = "There isn't enough memory for this much detail. Choose \"Small file\" under Detail.";
        return false;
    }
    return SafeFile::write(path, out->data, error);
}

void LithophaneDialog::accept()
{
    const QString mf = "3MF, for all current slicers (*.3mf)", stl = "STL, for older programs (*.stl)";
    QString filter = QSettings().value("lithophane/stl", false).toBool() ? stl : mf;
    QString path = QFileDialog::getSaveFileName(this, "Save for Printing", QDir(m_folder).filePath(m_name + "-lithophane" + (filter == stl ? ".stl" : ".3mf")), mf + ";;" + stl, &filter);
    if (path.isEmpty())
        return; // the window stays
    QString ending = QFileInfo(path).suffix().toLower();
    if (ending != "3mf" && ending != "stl") {
        ending = filter == stl ? "stl" : "3mf";
        path += "." + ending;
        if (QFileInfo::exists(path)
            && QMessageBox::question(this, "Save for Printing", QString("\"%1\" is there already. Replace it?").arg(QFileInfo(path).fileName())) != QMessageBox::Yes)
            return;
    }
    QString error;
    if (!save(path, &error)) {
        if (!error.isEmpty())
            QMessageBox::warning(this, "Save for Printing", error);
        return;
    }
    QSettings().setValue("lithophane/stl", ending == "stl");
    m_saved = path;
    PreviewDialog::accept();
}
