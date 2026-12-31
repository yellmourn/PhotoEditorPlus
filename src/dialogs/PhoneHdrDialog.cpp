#include "dialogs/PhoneHdrDialog.h"

#include "PhotoInfo.h"
#include "dialogs/Background.h"

#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QLabel>
#include <QMessageBox>
#include <QMutex>
#include <QPushButton>

#include <cmath>

struct PhoneHdrDialog::Last {
    QMutex lock;
    double share = 0, full = 0;
};

PhoneHdrDialog::PhoneHdrDialog(const UltraHdr::Photo& photo, const std::vector<PsdKeep::Resource>& info, double dpi, const QString& folder,
                               const QString& name, QWidget* parent)
    : PreviewDialog("HDR Photo for Phones", "phonehdr", parent), m_info(info), m_dpi(dpi), m_folder(folder), m_name(name),
      m_photo(std::make_shared<UltraHdr::Photo>(photo)), m_last(std::make_shared<Last>())
{
    const QImage small = smaller(photo.sdr, 1400, nullptr);
    setBefore(small);
    note("Lights, sun and sparkles shine brighter than white on phones and screens with HDR. Everywhere else the photo looks as it does now.");
    choice("look", "Show", {"Where it glows (orange)", "On an HDR screen (imitated)", "On a normal screen"}, 0,
           "A normal screen can't show the glow. The imitated picture is darker as a whole, so that there is room for it");
    heading("Glow");
    QStringList names, data;
    if (!photo.kept.isNull()) {
        names << "As in the opened photo";
        data << "kept";
    }
    if (!photo.deep.isNull()) {
        names << "What is brighter than white (32 bits)";
        data << "range";
    }
    names << "Bright parts of the photo";
    data << "glow";
    combo("source", "Comes from", names, data);
    set("source", data.first()); // (the best there is for this photo, whatever was used last)
    QWidget* amount = section();
    fineSlider("times", "Up to", 1.5, 8, 4, QString::fromUtf8(" ×"), "How many times as bright as white the brightest places get. How much of it you see depends on the screen");
    QWidget* bright = section();
    slider("start", "Starts at", 20, 98, 75, " %", "Places brighter than this begin to glow. Raise it when white walls or skin glow too");
    check("colored", "Strong colors glow too", false, "For neon signs, colored lamps and sunsets");
    end();
    QWidget* chosen = section();
    check("inside", "Only inside the selection", true, "Only what you selected glows");
    end();
    chosen->setVisible(!photo.selection.isNull());
    m_told = note({});
    heading("File");
    combo("size", "Size", {"As it is", "4096 px (longer side)", "2048 px (longer side)", "1350 px (longer side)"}, {"0", "4096", "2048", "1350"});
    slider("quality", "Quality", 50, 100, 92, " %");
    choice("notes", "Metadata", {"None", "Author and Copyright", "All"}, 1, "Which of the photo's notes go into the file. \"All\" includes camera details and, if noted, where it was taken.");
    note("Send the file itself to your phone, for example by cable or cloud storage. Some chat apps and websites make a new copy of every picture, and the glow is lost.");

    auto fit = [this, amount, bright] {
        const QString from = text("source");
        amount->setVisible(from != "kept");
        bright->setVisible(from == "glow");
    };
    fit();
    changed = [fit](const QString&) { fit(); };
    render = [photo = m_photo, small, last = m_last](const QJsonObject& v) {
        const UltraHdr::GainMap g = UltraHdr::make(*photo, v, std::min(UltraHdr::mapSize(photo->sdr.size()), 700));
        {
            QMutexLocker l(&last->lock);
            last->share = UltraHdr::share(g);
            last->full = g.glows() ? g.full : 0;
        }
        const int look = v.value("look").toInt();
        return look == 2 ? small : look == 1 ? UltraHdr::imitated(small, g) : UltraHdr::marked(small, g);
    };
    rendered = [this](const QImage& img) {
        if (!img.isNull())
            showPicture(img);
        QMutexLocker l(&m_last->lock);
        const bool any = m_last->full > 0;
        if (any)
            m_told->setText(QString::fromUtf8("%1 of the photo glows, up to %2 × as bright as white.")
                                .arg(m_last->share < 0.01 ? QString("Less than 1 %") : QString("%1 %").arg(qRound(m_last->share * 100)))
                                .arg(std::exp2(m_last->full), 0, 'f', 1));
        else
            m_told->setText(text("source") == "glow" ? "Nothing here is bright enough to glow. Lower \"Starts at\"."
                                                     : "Nothing here is brighter than white. Choose \"Bright parts of the photo\" above.");
        okButton()->setEnabled(any);
    };
    finish(QString::fromUtf8("Save…"));
}

bool PhoneHdrDialog::save(const QString& path, QString* error)
{
    struct Out {
        bool ok = false;
        QString error;
    };
    const auto out = std::make_shared<Out>();
    UltraHdr::Options o;
    o.quality = int(num("quality"));
    o.longest = text("size").toInt();
    o.dpi = m_dpi;
    o.info = num("notes") == 2 ? m_info : num("notes") == 1 ? PhotoInfo::copyrightOnly(m_info) : std::vector<PsdKeep::Resource>();
    const bool done = Background::run(this, QString::fromUtf8("Saving the photo…"), [out, photo = m_photo, v = values(), path, o](const std::shared_ptr<Background::Progress>& p) {
        try {
            const UltraHdr::GainMap g = UltraHdr::make(*photo, v, UltraHdr::mapSize(photo->sdr.size()));
            if (p->stop)
                return;
            if (!g.glows())
                out->error = "Nothing in this photo glows with these settings.";
            else
                out->ok = UltraHdr::save(*photo, g, path, o, &out->error);
        } catch (const std::bad_alloc&) {
            out->error = "There isn't enough memory for a photo of this size.";
        }
    });
    if (!done)
        return false;
    if (!out->ok)
        *error = out->error.isEmpty() ? QString("The file could not be written.") : out->error;
    return out->ok;
}

void PhoneHdrDialog::accept()
{
    QString path = QFileDialog::getSaveFileName(this, "Save HDR Photo", QDir(m_folder).filePath(m_name + "-hdr.jpg"), "JPEG with HDR (*.jpg)");
    if (path.isEmpty())
        return; // the window stays
    if (const QString ending = QFileInfo(path).suffix().toLower(); ending != "jpg" && ending != "jpeg") {
        path += ".jpg";
        if (QFileInfo::exists(path)
            && QMessageBox::question(this, "Save HDR Photo", QString("\"%1\" is there already. Replace it?").arg(QFileInfo(path).fileName())) != QMessageBox::Yes)
            return;
    }
    QString error;
    if (!save(path, &error)) {
        if (!error.isEmpty())
            QMessageBox::warning(this, "Save HDR Photo", "The photo could not be saved.\n\n" + error);
        return;
    }
    m_saved = path;
    PreviewDialog::accept();
}
