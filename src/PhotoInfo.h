#pragma once

#include "PsdKeep.h"

#include <QSize>
#include <QString>
#include <QStringList>

#include <functional>
#include <map>
#include <vector>

class QXmlStreamWriter;

// Author, copyright and camera details inside picture files. They are held the way Photoshop files
// store them (image resources), so they go from a JPEG into a PSD and back.
namespace PhotoInfo {

constexpr int kIptc = 1028;      // captions, author, keywords
constexpr int kCopyright = 1034; // "copyrighted" flag
constexpr int kUrl = 1035;
constexpr int kExif = 1058;      // camera settings
constexpr int kXmp = 1060;       // the newer form of all of them

// From a picture file: JPEG, PNG, TIFF, WebP, HEIC, AVIF, JPEG XL and camera RAW; empty when there are
// none. The picture is taken to be turned upright already, so the stored camera orientation is reset.
std::vector<PsdKeep::Resource> read(const QString& path);
// Adds them to a file just written (JPEG, PNG, TIFF, WebP). `size` = the saved picture's size.
// HEIC, AVIF and JPEG XL get theirs while being written (see xmp / exif). Other formats can't hold any.
bool embed(const QString& path, const std::vector<PsdKeep::Resource>& info, QSize size = {});
bool canHold(const QString& suffix);
QByteArray exif(const std::vector<PsdKeep::Resource>& info, QSize size = {});
QByteArray xmp(const std::vector<PsdKeep::Resource>& info);

// Every property of an XMP packet; and a copy without some of them (names or beginnings of names) that `add` can write new ones into.
std::map<QString, QStringList> xmpValues(const QByteArray& packet);
QByteArray xmpWith(const QByteArray& packet, const QStringList& without, const std::function<void(QXmlStreamWriter&)>& add);
// Notes that say "a brighter version of this photo (UltraHdr) or a short film follows in this file". They go when a photo is
// opened: what is saved later has neither, unless it is added again.
QStringList glowNotes();
std::vector<PsdKeep::Resource> withoutGlowNotes(std::vector<PsdKeep::Resource> info);

// What File > File Info shows and changes.
struct Details {
    QString title, author, description, notice, url, city, state, country;
    QStringList keywords;
    int copyright = -1; // -1 not said, 0 public domain, 1 copyrighted
    int rating = 0;     // 0..5 stars
    bool operator==(const Details& o) const
    {
        return title == o.title && author == o.author && description == o.description && notice == o.notice && url == o.url
               && city == o.city && state == o.state && country == o.country && keywords == o.keywords
               && copyright == o.copyright && rating == o.rating;
    }
};
Details details(const std::vector<PsdKeep::Resource>& info);
// Writes them into every form the information is kept in; what they don't cover stays.
std::vector<PsdKeep::Resource> withDetails(std::vector<PsdKeep::Resource> info, const Details& d);
// 360-degree photos carry a note that makes viewers let you look around in them.
bool is360(const std::vector<PsdKeep::Resource>& info);
std::vector<PsdKeep::Resource> with360(std::vector<PsdKeep::Resource> info, QSize size, bool on);
std::vector<PsdKeep::Resource> withoutLocation(const std::vector<PsdKeep::Resource>& info);
// Without the small copies of the photo that cameras and other programs put in (they show what was there before a change).
std::vector<PsdKeep::Resource> withoutPreviews(const std::vector<PsdKeep::Resource>& info);
// Only author and copyright (for pictures that go on the web).
std::vector<PsdKeep::Resource> copyrightOnly(const std::vector<PsdKeep::Resource>& info);

} // namespace PhotoInfo
