#pragma once

#include <QColor>
#include <QObject>
#include <QString>

#include <vector>

// The Swatches panel's colours, saved between sessions. Reads and writes .aco swatch files.
class SwatchLibrary : public QObject
{
    Q_OBJECT
public:
    struct Swatch {
        QColor color;
        QString name;
    };
    static SwatchLibrary* instance();
    const std::vector<Swatch>& swatches() const { return m_swatches; }
    void add(const QColor& c, const QString& name = {});
    void remove(int index);
    void rename(int index, const QString& name);
    void resetToDefaults();
    bool load(const QString& path, bool append, QString* error); // .aco
    bool save(const QString& path, QString* error) const;

signals:
    void changed();

private:
    SwatchLibrary();
    void persist();
    std::vector<Swatch> m_swatches;
};
