#include "SwatchLibrary.h"

#include "Channels.h"

#include <QDataStream>
#include <QFile>
#include <QSettings>

#include <cmath>

namespace {
std::vector<SwatchLibrary::Swatch> defaults()
{
    std::vector<SwatchLibrary::Swatch> v;
    // Primaries and secondaries, then greys, then softer tints and earthy tones.
    const char* base[] = {"#ff0000", "#ffff00", "#00ff00", "#00ffff", "#0000ff", "#ff00ff", "#ff8000", "#80ff00",
                          "#00ff80", "#0080ff", "#8000ff", "#ff0080"};
    for (const char* c : base)
        v.push_back({QColor(c), {}});
    for (int i = 0; i <= 10; ++i) {
        const int g = 255 - i * 255 / 10;
        v.push_back({QColor(g, g, g), QString("%1% Gray").arg(i * 10)});
    }
    const char* tints[] = {"#f7977a", "#f9ad81", "#fdc68a", "#fff79a", "#c4df9b", "#a2d39c", "#82ca9d", "#7bcdc8",
                           "#6ecff6", "#7ea7d8", "#8493ca", "#8882be", "#a187be", "#bc8dbf", "#f49ac2", "#f6989d"};
    for (const char* c : tints)
        v.push_back({QColor(c), {}});
    const char* deep[] = {"#9e0b0f", "#a0410d", "#a3620a", "#aba000", "#598527", "#1a7b30", "#007236", "#00746b",
                          "#0076a3", "#004b80", "#003471", "#1b1464", "#440e62", "#630460", "#9e005d", "#9e0039"};
    for (const char* c : deep)
        v.push_back({QColor(c), {}});
    const char* earth[] = {"#c69c6d", "#a67c52", "#8c6239", "#754c24", "#603913", "#3c2415", "#998675", "#736357"};
    for (const char* c : earth)
        v.push_back({QColor(c), {}});
    return v;
}
} // namespace

SwatchLibrary* SwatchLibrary::instance()
{
    static SwatchLibrary* lib = new SwatchLibrary;
    return lib;
}

SwatchLibrary::SwatchLibrary()
{
    QSettings s;
    const QStringList list = s.value("swatches/list").toStringList();
    if (list.isEmpty() && !s.contains("swatches/list")) {
        m_swatches = defaults();
        return;
    }
    for (const QString& entry : list) {
        const int sep = entry.indexOf('|');
        const QColor c(sep < 0 ? entry : entry.left(sep));
        if (c.isValid())
            m_swatches.push_back({c, sep < 0 ? QString() : entry.mid(sep + 1)});
    }
}

void SwatchLibrary::persist()
{
    QStringList list;
    for (const Swatch& sw : m_swatches)
        list << sw.color.name() + (sw.name.isEmpty() ? QString() : "|" + sw.name);
    QSettings().setValue("swatches/list", list);
    emit changed();
}

void SwatchLibrary::add(const QColor& c, const QString& name)
{
    m_swatches.push_back({c.toRgb(), name});
    persist();
}

void SwatchLibrary::remove(int index)
{
    if (index < 0 || index >= int(m_swatches.size()))
        return;
    m_swatches.erase(m_swatches.begin() + index);
    persist();
}

void SwatchLibrary::rename(int index, const QString& name)
{
    if (index < 0 || index >= int(m_swatches.size()))
        return;
    m_swatches[size_t(index)].name = name;
    persist();
}

void SwatchLibrary::resetToDefaults()
{
    m_swatches = defaults();
    persist();
}

// .aco files: version 1 (colours) optionally followed by version 2 (colours with names).
bool SwatchLibrary::load(const QString& path, bool append, QString* error)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (error) *error = f.errorString();
        return false;
    }
    QDataStream in(&f);
    in.setByteOrder(QDataStream::BigEndian);
    std::vector<Swatch> result;
    auto readSection = [&](int version) -> bool {
        quint16 count = 0;
        in >> count;
        std::vector<Swatch> section;
        for (int i = 0; i < count; ++i) {
            quint16 space, w, x, y, z;
            in >> space >> w >> x >> y >> z;
            QColor c;
            switch (space) {
            case 0: c = QColor(w >> 8, x >> 8, y >> 8); break;                       // RGB
            case 1: c = QColor::fromHsvF(w / 65535.f, x / 65535.f, y / 65535.f); break; // HSB
            case 2: c = QColor::fromCmykF(1 - w / 65535.f, 1 - x / 65535.f, 1 - y / 65535.f, 1 - z / 65535.f).toRgb(); break;
            case 8: { const int g = 255 - int(w / 10000.0 * 255); c = QColor(g, g, g); break; } // grayscale
            case 7: c = Channels::photoshopColor(space, w, x, y, z); break; // Lab
            default: c = QColor(128, 128, 128); break;
            }
            QString name;
            if (version == 2) {
                quint32 len = 0;
                in >> len;
                for (quint32 k = 0; k < len; ++k) {
                    quint16 ch;
                    in >> ch;
                    if (ch)
                        name += QChar(ch);
                }
            }
            if (in.status() != QDataStream::Ok)
                return false;
            section.push_back({c, name});
        }
        result = section;
        return true;
    };
    quint16 version = 0;
    in >> version;
    if (version != 1 && version != 2) {
        if (error) *error = "This isn't a color swatch (.aco) file.";
        return false;
    }
    if (!readSection(version)) {
        if (error) *error = "The swatch file is damaged.";
        return false;
    }
    if (version == 1 && !in.atEnd()) {
        quint16 v2 = 0;
        in >> v2;
        if (v2 == 2) {
            auto v1 = result;
            if (!readSection(2))
                result = v1;
        }
    }
    if (!append)
        m_swatches.clear();
    m_swatches.insert(m_swatches.end(), result.begin(), result.end());
    persist();
    return true;
}

bool SwatchLibrary::save(const QString& path, QString* error) const
{
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly)) {
        if (error) *error = f.errorString();
        return false;
    }
    QDataStream out(&f);
    out.setByteOrder(QDataStream::BigEndian);
    for (quint16 version : {quint16(1), quint16(2)}) {
        out << version << quint16(m_swatches.size());
        for (const Swatch& sw : m_swatches) {
            out << quint16(0) << quint16(sw.color.red() * 257) << quint16(sw.color.green() * 257)
                << quint16(sw.color.blue() * 257) << quint16(0);
            if (version == 2) {
                const QString n = sw.name.isEmpty() ? sw.color.name() : sw.name;
                out << quint32(n.size() + 1);
                for (QChar ch : n)
                    out << quint16(ch.unicode());
                out << quint16(0);
            }
        }
    }
    return true;
}
