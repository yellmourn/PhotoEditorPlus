#pragma once

#include <QHash>
#include <QImage>
#include <QJsonObject>
#include <QObject>
#include <QStringList>
#include <QVector>

#include <functional>

// The materials for 3D models (SurfaceMaterial.h): the ones that come with the program and the person's own.
class MaterialLibrary : public QObject {
    Q_OBJECT
public:
    static MaterialLibrary& get();

    const QVector<QJsonObject>& all() const { return m_all; }
    QJsonObject find(const QString& id) const; // empty = there is none
    QStringList groups() const; // "Mine" first when there are own ones
    static bool isOwn(const QString& id) { return id.startsWith("own:"); }

    // Keeps a material under this name; gives its id, or nothing when it can't be written.
    QString save(QJsonObject material, const QString& name);
    bool remove(const QString& id);
    static QString folder();
    // A material made of one picture (seamless ones look best).
    static QJsonObject fromPicture(const QImage& picture, const QString& name);

    // The ball for the library. Null while it is being drawn; thumbReady() tells when it is there.
    QImage thumb(const QString& id);
    static constexpr int kThumb = 128;

signals:
    void changed();
    void thumbReady(const QString& id);

private:
    MaterialLibrary();
    void load();
    QVector<QJsonObject> m_all;
    QHash<QString, QImage> m_thumbs;
    QStringList m_waiting;
    bool m_drawing = false;
    void drawNext();
};
