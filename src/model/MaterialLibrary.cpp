#include "MaterialLibrary.h"

#include "SurfaceMaterial.h"

#include <QBuffer>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QStandardPaths>
#include <QtConcurrent>

MaterialLibrary& MaterialLibrary::get()
{
    static MaterialLibrary* library = new MaterialLibrary; // (never deleted: a picture may still be on its way at the end)
    return *library;
}

MaterialLibrary::MaterialLibrary() { load(); }

QString MaterialLibrary::folder() { return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/Materials"; }

void MaterialLibrary::load()
{
    m_all.clear();
    const QDir dir(folder());
    for (const QString& name : dir.entryList({"*.json"}, QDir::Files, QDir::Name)) {
        QFile f(dir.filePath(name));
        if (!f.open(QIODevice::ReadOnly))
            continue;
        QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
        if (o.value("coats").toArray().isEmpty())
            continue;
        o["id"] = "own:" + QFileInfo(name).completeBaseName();
        o["group"] = "Mine";
        m_all << o;
    }
    QFile f(":/materials3d/materials.json");
    if (f.open(QIODevice::ReadOnly))
        for (const QJsonValue& v : QJsonDocument::fromJson(f.readAll()).object().value("materials").toArray())
            m_all << v.toObject();
}

QJsonObject MaterialLibrary::find(const QString& id) const
{
    for (const QJsonObject& o : m_all)
        if (o.value("id").toString() == id)
            return o;
    return {};
}

QStringList MaterialLibrary::groups() const
{
    QStringList out;
    for (const QJsonObject& o : m_all)
        if (const QString g = o.value("group").toString(); !out.contains(g))
            out << g;
    return out;
}

QString MaterialLibrary::save(QJsonObject material, const QString& name)
{
    const QString base = QString::fromLatin1(QCryptographicHash::hash(name.toUtf8(), QCryptographicHash::Sha1).toHex().left(12));
    material["name"] = name;
    material.remove("id");
    material.remove("group");
    if (!QDir().mkpath(folder()))
        return {};
    QSaveFile f(folder() + '/' + base + ".json");
    if (!f.open(QIODevice::WriteOnly) || f.write(QJsonDocument(material).toJson(QJsonDocument::Compact)) < 0 || !f.commit())
        return {};
    const QString id = "own:" + base;
    m_thumbs.remove(id);
    load();
    emit changed();
    return id;
}

bool MaterialLibrary::remove(const QString& id)
{
    if (!isOwn(id) || !QFile::remove(folder() + '/' + id.mid(4) + ".json"))
        return false;
    m_thumbs.remove(id);
    load();
    emit changed();
    return true;
}

QJsonObject MaterialLibrary::fromPicture(const QImage& picture, const QString& name)
{
    QImage img = picture.convertToFormat(QImage::Format_RGB32);
    if (std::max(img.width(), img.height()) > 1024)
        img = img.scaled(1024, 1024, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    QByteArray data;
    QBuffer buffer(&data);
    buffer.open(QIODevice::WriteOnly);
    img.save(&buffer, "PNG");
    const QJsonObject pattern{{"type", "picture"}, {"size", 0.5}, {"data", QString::fromLatin1(data.toBase64())}, {"bump", 0.25}};
    return QJsonObject{{"name", name}, {"coats", QJsonArray{QJsonObject{{"name", name}, {"color", "#808080"}, {"rough", 0.7}, {"metal", 0.0}, {"patterns", QJsonArray{pattern}}}}}};
}

QImage MaterialLibrary::thumb(const QString& id)
{
    const auto it = m_thumbs.constFind(id);
    if (it != m_thumbs.constEnd())
        return *it;
    if (!m_waiting.contains(id))
        m_waiting << id;
    drawNext();
    return {};
}

void MaterialLibrary::drawNext()
{
    if (m_drawing || m_waiting.isEmpty())
        return;
    m_drawing = true;
    const QString id = m_waiting.takeFirst();
    const QJsonObject material = find(id);
    auto* watch = new QFutureWatcher<QImage>(this);
    connect(watch, &QFutureWatcher<QImage>::finished, this, [this, watch, id] {
        m_thumbs.insert(id, watch->result());
        watch->deleteLater();
        m_drawing = false;
        emit thumbReady(id);
        drawNext();
    });
    watch->setFuture(QtConcurrent::run([material] { return material.isEmpty() ? QImage(1, 1, QImage::Format_ARGB32_Premultiplied) : SurfaceMaterial::thumbnail(material, kThumb); }));
}
